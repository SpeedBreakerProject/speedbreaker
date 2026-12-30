// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Whether what earlier starts left in GetCachePath() may be used again: the
// finished pipelines (pipelines2.bin) and the compiled shaders (spirv/*.spv).
// A computer switched off while one was being written can leave a file with
// the right start and size and nothing, or old bytes, further in; a driver
// handed such a cache may crash, at every start. And a driver may not get on
// with a cache of its own (GitHub #154). Vulkan-free:
// tests/shader_store_test.cpp checks it alone; gpu/renderer.cpp writes the
// files.
//
// Versions up to v0.2.10 (Carbon's: v0.1.5) keep their store in pipelines.bin
// and know nothing of sums. It's taken over while there is none of our own, and otherwise left to
// them: a player who goes back to such a version and returns finds both stores
// as they were (in one file, the other version's save would have looked like
// damage here, and the shaders would have been built again).
//
// pipelines2.sum, beside pipelines2.bin: a line "1 <bytes> <hash>" for the save
// about to be made and one for the file it replaces, written before the save
// itself, so at any moment one of them is the file's. No such file: nothing is
// known, the store is used. One without a readable line was hit itself, and
// says nothing good about the store.
//
// pipelines2.start: how many starts in a row took the store and ended before
// they had drawn kFineFrames pictures, by a crash or killed. After two, the
// store is left out once and the shaders are built again. The file goes away
// at kFineFrames, or when the game ends as it should.
//
// A .spv needs no sum: its instructions have to add up to the file exactly.
#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace gpu::store
{
    constexpr uint64_t kFineFrames = 600;
    constexpr int kFailedStarts = 2;
    constexpr const char *kFile = "pipelines2.bin", *kSums = "pipelines2.sum", *kStarts = "pipelines2.start";
    constexpr const char* kFileBefore = "pipelines.bin";  // up to v0.2.10

    struct Loaded
    {
        std::vector<uint8_t> data;
        bool before = false;  // an earlier version's: no sums speak of it
    };

    // The store in `folder`: ours, or else an earlier version's; empty without either.
    inline Loaded Load(const std::filesystem::path& folder)
    {
        for (const char* name : { kFile, kFileBefore })
            if (FILE* f = std::fopen((folder / name).string().c_str(), "rb"))
            {
                Loaded store{ {}, name == kFileBefore };
                std::fseek(f, 0, SEEK_END);
                const long size = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                if (size > 0)
                {
                    store.data.resize(size_t(size));
                    if (std::fread(store.data.data(), 1, store.data.size(), f) != store.data.size())
                        store.data.clear();
                }
                std::fclose(f);
                if (!store.data.empty())
                    return store;
            }
        return {};
    }

    // Four lanes of eight bytes at a time: a store of tens of MB in a few ms.
    inline uint64_t Hash(const uint8_t* data, size_t bytes)
    {
        constexpr uint64_t kOdd = 0x9E3779B97F4A7C15ull;
        uint64_t lane[4] = { kOdd, kOdd * 3, kOdd * 5, kOdd * 7 };
        size_t i = 0;
        for (; i + 32 <= bytes; i += 32)
            for (size_t l = 0; l < 4; l++)
            {
                uint64_t v;
                std::memcpy(&v, data + i + 8 * l, 8);
                lane[l] = std::rotl(lane[l] ^ v, 29) * kOdd;
            }
        for (; i < bytes; i++)
            lane[0] = std::rotl(lane[0] ^ data[i], 29) * kOdd;
        uint64_t h = bytes;
        for (uint64_t v : lane)
        {
            h = std::rotl(h ^ v, 31) * kOdd;
            h ^= h >> 29;
        }
        return h;
    }

    struct Sum
    {
        uint64_t bytes = 0, hash = 0;
        bool operator==(const Sum&) const = default;
    };

    inline Sum SumOf(const std::vector<uint8_t>& data)
    {
        return { data.size(), Hash(data.data(), data.size()) };
    }

    // pipelines2.sum's text and back. A line that isn't one of ours ends it.
    inline std::string SumText(const std::vector<Sum>& sums)
    {
        std::string out;
        char line[64];
        for (const Sum& s : sums)
        {
            std::snprintf(line, sizeof(line), "1 %llu %016llx\n", (unsigned long long)s.bytes, (unsigned long long)s.hash);
            out += line;
        }
        return out;
    }

    inline std::vector<Sum> ReadSums(const std::string& text)
    {
        std::vector<Sum> out;
        for (size_t at = 0; at < text.size() && out.size() < 2;)
        {
            const size_t end = text.find('\n', at);
            if (end == std::string::npos)
                break;  // cut off
            unsigned long long bytes = 0, hash = 0;
            char after = 0;
            if (std::sscanf(text.substr(at, end - at).c_str(), "1 %llu %16llx%c", &bytes, &hash, &after) != 2)
                break;
            out.push_back({ bytes, hash });
            at = end + 1;
        }
        return out;
    }

    enum class Whole : uint8_t
    {
        Unknown,  // no pipelines2.sum
        Yes,
        No,  // the file isn't what the last saves wrote, or nothing can say so any more
    };

    // `mine` = the store's sum; `text` = pipelines2.sum's, or nothing if there is no such file.
    inline Whole Check(const Sum& mine, const std::optional<std::string>& text)
    {
        if (!text)
            return Whole::Unknown;
        for (const Sum& s : ReadSums(*text))
            if (s == mine)
                return Whole::Yes;
        return Whole::No;
    }

    // What to write before a save of `next` over the file `onDisk` (nothing:
    // there is none, or not a good one).
    inline std::string SumTextForSave(const Sum& next, const std::optional<Sum>& onDisk)
    {
        std::vector<Sum> sums{ next };
        if (onDisk && !(*onDisk == next))
            sums.push_back(*onDisk);
        return SumText(sums);
    }

    // pipelines2.start's number (0 for no file, or anything else in it).
    inline int ReadStarts(const std::string& text)
    {
        const int n = std::atoi(text.c_str());
        return n > 0 && n < 1000 ? n : 0;
    }

    struct Start
    {
        bool use = true;  // hand the store to the driver
        int starts = 0;   // what pipelines2.start says from now on (0: no file)
    };

    // A start with a store to use, after `failed` that ended early.
    inline Start Begin(int failed)
    {
        if (failed >= kFailedStarts)
            return { false, 0 };
        return { true, failed + 1 };
    }

    // SPIR-V as a compiler wrote it, to its end: the header, then instructions
    // whose lengths (the upper half of their first word) add up to the last
    // word, the last one OpFunctionEnd. A hole of zeros has a length of 0.
    inline bool SpirvWhole(const uint32_t* words, size_t count)
    {
        constexpr uint32_t kMagic = 0x07230203u, kFunctionEnd = 56;
        if (count < 6 || words[0] != kMagic || words[3] == 0 || words[4] != 0)
            return false;
        size_t at = 5;
        uint32_t op = 0;
        while (at < count)
        {
            const uint32_t length = words[at] >> 16;
            if (length == 0 || length > count - at)
                return false;
            op = words[at] & 0xFFFF;
            at += length;
        }
        return op == kFunctionEnd;
    }
}
