// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The Xbox 360 achievements' data, header only (tests/achievements_test.cpp):
//   - the title's SPA: an XDBF file the XEX carries as a resource named by
//     the title ID ("454107D9"), with the achievements (XACH: id, strings,
//     image, gamerscore), their strings in each language (XSTR) and their
//     icons (64x64 PNGs). Read from the player's own default.xex; nothing of
//     it is in this repository;
//   - what the Blacklist position says was earned (the career sync);
//   - the file that keeps what was unlocked (achievements.txt).
#pragma once
#include <algorithm>
#include <bitset>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace achievements
{
    struct Achievement
    {
        uint16_t id = 0;
        uint16_t gamerscore = 0;
        uint32_t imageId = 0;
        std::string name;        // "Defeat Ho Seun "Sonny""
        std::string unlocked;    // what it says once earned
        std::string locked;      // what it says before
    };

    struct Spa
    {
        std::vector<Achievement> achievements;  // in the file's order (ids 1..15 for NFS: MW)
        // Image id -> PNG bytes (a copy).
        std::vector<std::pair<uint32_t, std::vector<uint8_t>>> images;

        const Achievement* Find(uint32_t id) const
        {
            for (const Achievement& a : achievements)
                if (a.id == id)
                    return &a;
            return nullptr;
        }
        std::span<const uint8_t> Image(uint32_t imageId) const
        {
            for (const auto& [i, png] : images)
                if (i == imageId)
                    return png;
            return {};
        }
    };

    namespace detail
    {
        inline uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
        inline uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
        inline uint64_t Be64(const uint8_t* p) { return uint64_t(Be32(p)) << 32 | Be32(p + 4); }
    }

    // XDBF namespaces and the metadata ids used.
    inline constexpr uint16_t kXdbfMetadata = 1, kXdbfImage = 2, kXdbfStringTable = 3;
    inline constexpr uint64_t kXach = 0x58414348;  // 'XACH'
    inline constexpr uint64_t kEnglish = 1;        // XDBF locale 1

    // Game indices (game/language.h) and XSTR ids differ. Only select
    // languages present in both the game menu and the USA SPA.
    constexpr uint64_t SpaLocale(int32_t gameLanguage)
    {
        switch (gameLanguage)
        {
        case 1: return 4;  // French
        case 2: return 3;  // German
        case 3: return 6;  // Italian
        case 4: return 5;  // Spanish
        default: return kEnglish;
        }
    }

    // The SPA's achievements with their localized strings and icons.
    // Nothing (std::nullopt) for data that isn't an XDBF with an XACH
    // section; an entry's out-of-range string is left empty.
    inline std::optional<Spa> ParseSpa(std::span<const uint8_t> file, int32_t gameLanguage = 0)
    {
        using namespace detail;
        if (file.size() < 24 || std::memcmp(file.data(), "XDBF", 4) != 0)
            return std::nullopt;
        const uint32_t tableLength = Be32(&file[8]), count = Be32(&file[12]);
        const uint32_t freeLength = Be32(&file[16]);
        if (count > tableLength || tableLength > 0x10000 || freeLength > 0x10000)
            return std::nullopt;
        const size_t dataStart = 24 + size_t(tableLength) * 18 + size_t(freeLength) * 8;
        if (dataStart > file.size())
            return std::nullopt;

        auto entry = [&](uint16_t ns, uint64_t id) -> std::span<const uint8_t> {
            for (uint32_t i = 0; i < count; i++)
            {
                const uint8_t* e = &file[24 + size_t(i) * 18];
                if (Be16(e) != ns || Be64(e + 2) != id)
                    continue;
                const size_t offset = dataStart + Be32(e + 10), length = Be32(e + 14);
                if (offset > file.size() || length > file.size() - offset)
                    return {};
                return file.subspan(offset, length);
            }
            return {};
        };

        // XSTR: 'XSTR', version, size, u16 count, then (u16 id, u16 length, UTF-8).
        // Search the selected table first, then English for each missing
        // string. If neither has the string, keep the field empty.
        std::vector<std::pair<uint16_t, std::string_view>> strings;
        auto addTable = [&](uint64_t id) {
            auto s = entry(kXdbfStringTable, id);
            if (s.size() < 14 || std::memcmp(s.data(), "XSTR", 4) != 0)
                return;
            const uint16_t n = Be16(&s[12]);
            size_t p = 14;
            for (uint16_t i = 0; i < n && p + 4 <= s.size(); i++)
            {
                const uint16_t sid = Be16(&s[p]), length = Be16(&s[p + 2]);
                if (p + 4 + length > s.size())
                    break;
                if (length)
                    strings.emplace_back(sid, std::string_view(reinterpret_cast<const char*>(s.data() + p + 4), length));
                p += 4 + length;
            }
        };
        const uint64_t locale = SpaLocale(gameLanguage);
        if (locale != kEnglish)
            addTable(locale);
        addTable(kEnglish);

        auto text = [&](uint16_t sid) -> std::string {
            for (const auto& [i, str] : strings)
                if (i == sid)
                    return std::string(str);
            return {};
        };

        // XACH: 'XACH', version, size, u16 count, then 0x24-byte entries:
        // u16 id, label, description, unachieved; u32 image; u16 gamerscore, ...
        auto a = entry(kXdbfMetadata, kXach);
        if (a.size() < 14 || std::memcmp(a.data(), "XACH", 4) != 0)
            return std::nullopt;
        Spa spa;
        const uint16_t n = Be16(&a[12]);
        for (uint16_t i = 0; i < n && 14 + (size_t(i) + 1) * 0x24 <= a.size(); i++)
        {
            const uint8_t* e = &a[14 + size_t(i) * 0x24];
            Achievement x;
            x.id = Be16(e);
            x.name = text(Be16(e + 2));
            x.unlocked = text(Be16(e + 4));
            x.locked = text(Be16(e + 6));
            x.imageId = Be32(e + 8);
            x.gamerscore = Be16(e + 12);
            if (auto png = entry(kXdbfImage, x.imageId); !png.empty())
                if (std::none_of(spa.images.begin(), spa.images.end(), [&](const auto& im) { return im.first == x.imageId; }))
                    spa.images.emplace_back(x.imageId, std::vector<uint8_t>(png.begin(), png.end()));
            spa.achievements.push_back(std::move(x));
        }
        return spa;
    }

    // The XEX's resource info (optional header 0x000002FF: u32 size, then
    // 16-byte entries: char name[8], u32 address, u32 size). The entry
    // named `name` ("454107D9"), else the first whose data starts with
    // XDBF; its address and size. `read` gives a resource's first bytes by
    // its address (the loaded image).
    struct Resource
    {
        uint32_t address = 0, size = 0;
    };
    template<typename Read>
    std::optional<Resource> FindSpaResource(std::span<const uint8_t> info, std::string_view name, Read&& read)
    {
        using namespace detail;
        if (info.size() < 4)
            return std::nullopt;
        const size_t total = std::min<size_t>(Be32(info.data()), info.size());
        std::optional<Resource> xdbf;
        for (size_t p = 4; p + 16 <= total; p += 16)
        {
            const char* entryName = reinterpret_cast<const char*>(&info[p]);
            const Resource r{ Be32(&info[p + 8]), Be32(&info[p + 12]) };
            const std::string_view n(entryName, strnlen(entryName, 8));
            if (n == name)
                return r;
            if (!xdbf && r.size >= 4 && read(r.address))
                xdbf = r;
        }
        return xdbf;
    }

    // Career sync: player 0's CareerSettings CurrentBin (the Blacklist spot
    // being raced for: 15 at Sonny, 1 at Razor) gives the rivals beaten so
    // far: achievements 1..15-bin. The game awards achievement 16-bin when
    // the bin drops (0x82385F38), Razor's (15) at the final race only
    // (0x822B6340), so a bin can't vouch for Razor: at most 14. Anything
    // outside 1..15 (a new career's prologue, a profile not loaded yet):
    // none.
    inline int BeatenFromBin(int bin)
    {
        if (bin < 1 || bin > 15)
            return 0;
        return std::min(15 - bin, 14);
    }

    // achievements.txt: one "<id> <unix seconds>" line per unlocked
    // achievement; '#' starts a comment. Unknown or repeated ids are kept
    // as they are read (the first time wins).
    struct Unlock
    {
        uint16_t id = 0;
        int64_t time = 0;
    };

    // The exact set the player is about to import. Bit i names achievement i.
    // The final race is never inferred from a Blacklist spot.
    struct CareerPreview
    {
        uint32_t player = 0;
        int bin = -1;
        std::bitset<15> missing;
        bool operator==(const CareerPreview&) const = default;
    };

    inline CareerPreview Preview(uint32_t player, int bin, const Spa& spa, std::span<const Unlock> unlocked)
    {
        if (!player)
            return {};
        CareerPreview result{ player, bin, {} };
        for (int id = 1; id <= BeatenFromBin(bin); ++id)
            if (spa.Find(id))
                result.missing.set(id);
        for (const Unlock& u : unlocked)
            if (u.id < result.missing.size())
                result.missing.reset(u.id);
        return result;
    }

    inline std::vector<Unlock> ParseStore(std::string_view text)
    {
        std::vector<Unlock> out;
        while (!text.empty())
        {
            size_t eol = text.find('\n');
            std::string_view line = text.substr(0, eol);
            text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
            if (size_t hash = line.find('#'); hash != std::string_view::npos)
                line = line.substr(0, hash);
            long long id = 0, time = 0;
            std::string copy(line);
            if (std::sscanf(copy.c_str(), "%lld %lld", &id, &time) < 1 || id <= 0 || id > 0xFFFF)
                continue;
            if (std::any_of(out.begin(), out.end(), [&](const Unlock& u) { return u.id == id; }))
                continue;
            out.push_back({ uint16_t(id), time });
        }
        return out;
    }
    inline std::string FormatStore(const std::vector<Unlock>& unlocks)
    {
        std::string s = "# SpeedBreaker: Xbox 360 achievements unlocked (id, unix time)\n";
        for (const Unlock& u : unlocks)
            s += std::to_string(u.id) + " " + std::to_string(u.time) + "\n";
        return s;
    }
}
