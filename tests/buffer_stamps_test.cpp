// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// buffer_stamps_test <ppc dir>: Direct3D's SetStreamSource and SetIndices as
// the runtime runs them (game/buffer_stamps.h).
//   1. The game's own two functions are the ones the code was written from:
//      their instructions, one by one (another disc or recompiler that gives
//      others must fail here, not silently in a game). With those the two were
//      compared on 3 million random calls when this was written: memory the
//      same after each, 7% of them handed to the game's own.
//   2. What the rules say: the counts, the fence, what is a stamp and what
//      isn't, and when the game's own function has to run.
// Build by hand: c++ -std=c++20 -O2 -I runtime tests/buffer_stamps_test.cpp -o /tmp/buffer_stamps_test
#include <game/buffer_stamps.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace
{
    using namespace game::buffer_stamps;

    const char* const kSetStreamSource =
        "mflr r12; bl 0x826bdb20; stwu r1,-144(r1); mr r29,r5; mr r31,r3; mr r28,r4; mr r27,r6; mr r26,r7; lis r10,8; "
        "cmplwi cr6,r29,0; beq cr6,0x8258d7b8; lwz r9,0(r29); addi r11,r31,16; add r9,r9,r10; stw r9,0(r29); ld r9,32(r11); "
        "ori r9,r9,1024; std r9,32(r11); rlwinm r11,r28,3,0,28; add r11,r11,r31; addi r30,r11,12556; lwz r3,4(r30); "
        "cmplwi r3,0; beq 0x8258d7f4; lwz r11,0(r3); lwz r9,10396(r31); subf r11,r10,r11; clrlwi r10,r11,8; stw r9,4(r3); "
        "stw r11,0(r3); rlwinm. r10,r10,0,24,12; bne 0x8258d7f4; bl 0x82594a78; rlwinm r11,r26,30,2,31; stw r29,4(r30); "
        "add r10,r31,r28; stw r27,0(r30); stb r11,12688(r10); addi r1,r1,144; b 0x826bdb70; ";
    const char* const kSetIndices =
        "mflr r12; stw r12,-8(r1); std r30,-24(r1); std r31,-16(r1); stwu r1,-112(r1); mr r30,r4; mr r31,r3; lis r11,8; "
        "cmplwi cr6,r30,0; beq cr6,0x8258d89c; lwz r10,0(r30); add r10,r10,r11; stw r10,0(r30); lwz r3,12532(r31); "
        "cmplwi r3,0; beq 0x8258d8cc; lwz r10,0(r3); lwz r9,10396(r31); subf r11,r11,r10; clrlwi r10,r11,8; stw r9,4(r3); "
        "stw r11,0(r3); rlwinm. r10,r10,0,24,12; bne 0x8258d8cc; bl 0x82594a78; stw r30,12532(r31); addi r1,r1,112; "
        "lwz r12,-8(r1); mtlr r12; ld r30,-24(r1); ld r31,-16(r1); blr; ";

    // The PowerPC instructions of a recompiled function (its comments).
    std::string Listing(const std::filesystem::path& dir, const std::string& function)
    {
        for (const auto& e : std::filesystem::directory_iterator(dir))
        {
            if (e.path().filename().string().rfind("ppc_recomp.", 0) != 0 || e.path().extension() != ".cpp")
                continue;
            std::ifstream f(e.path(), std::ios::binary);
            std::stringstream ss;
            ss << f.rdbuf();
            const std::string text = ss.str();
            size_t at = text.find("PPC_FUNC_IMPL(__imp__" + function + ")");
            if (at == std::string::npos)
                continue;
            const size_t end = text.find("\n}\n", at);
            std::string out;
            while ((at = text.find("\n\t// ", at)) != std::string::npos && at < end)
            {
                const size_t stop = text.find('\n', at + 1);
                std::string line = text.substr(at + 5, stop - at - 5);
                while (!line.empty() && line.back() == ' ')
                    line.pop_back();
                out += line + "; ";
                at = stop - 1;
            }
            return out;
        }
        return {};
    }

    struct Guest
    {
        std::map<uint32_t, uint32_t> words;
        std::map<uint32_t, uint8_t> bytes;
        std::set<uint32_t> stamped;
        int stores = 0;
        uint32_t Load(uint32_t at) { return words[at]; }
        void Store(uint32_t at, uint32_t v) { words[at] = v; stores++; }
        uint64_t Load64(uint32_t at) { return uint64_t(words[at]) << 32 | words[at + 4]; }
        void Store64(uint32_t at, uint64_t v) { words[at] = uint32_t(v >> 32); words[at + 4] = uint32_t(v); stores++; }
        void Store8(uint32_t at, uint8_t v) { bytes[at] = v; stores++; }
        void Stamp(uint32_t at, uint32_t v) { words[at] = v; stamped.insert(at); stores++; }
    };

    constexpr uint32_t kDevice = 0x40000000, kA = 0xBAAD0000, kB = 0xBAAE0000;

    void Rules()
    {
        // In and out, for a stream and for the indices.
        for (const bool indices : { false, true })
        {
            const uint32_t place = kDevice + (indices ? kIndexBuffer : kStreams + 3 * 8 + 4);
            const auto set = [&](Guest& g, uint32_t buffer) {
                return indices ? SetIndices(g, kDevice, buffer) : SetStreamSource(g, kDevice, 3, buffer, 0x120, 36);
            };
            Guest g;
            g.words[kDevice + kFence] = 0x1234;
            g.words[kA] = 0x10000001;
            g.words[kB] = 0x10000001;
            CHECK(set(g, kA) && g.words[place] == kA && g.words[kA] == 0x10080001 && g.words[kA + 4] == 0, "put in: a use more, no fence");
            CHECK(g.stamped == std::set<uint32_t>{ kA }, "a header's word is a stamp, nothing else");
            if (!indices)
                CHECK(g.words[place - 4] == 0x120 && g.bytes[kDevice + kStrides + 3] == 9 && g.Load64(kDevice + kDirty) == kDirtyStreams, "the stream");
            g.stamped.clear();
            CHECK(set(g, kB) && g.words[place] == kB && g.words[kB] == 0x10080001 && g.words[kA] == 0x10000001 && g.words[kA + 4] == 0x1234,
                "another: a use less for the one taken out, and the fence");
            CHECK((g.stamped == std::set<uint32_t>{ kA, kA + 4, kB }), "its stamps");
            g.stamped.clear();
            g.words[kDevice + kFence] = 0x1235;
            CHECK(set(g, kB) && g.words[kB] == 0x10080001 && g.words[kB + 4] == 0x1235 && g.stamped == std::set<uint32_t>{ kB + 4 }, "the same again: just the fence");
            CHECK(set(g, 0) && g.words[place] == 0 && g.words[kB] == 0x10000001, "none");
            // The game has given it up: the last use ends with it, and Direct3D destroys it.
            g.words[kA] = 0x10000000;
            CHECK(set(g, kA), "in once more");
            const int stores = g.stores;
            const auto words = g.words;
            CHECK(!set(g, kB) && !set(g, 0) && g.stores == stores && g.words == words, "the last use: the game's own function runs, from the start");
            CHECK(set(g, kA), "not when it stays in");
            g.words[kA] = 0x10100000;
            CHECK(set(g, 0) && g.words[kA] == 0x10080000, "nor with a use elsewhere");
        }
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: buffer_stamps_test <ppc dir>\n");
        return 2;
    }
    const std::string stream = Listing(argv[1], "sub_8258D770"), indices = Listing(argv[1], "sub_8258D868");
    CHECK(stream == kSetStreamSource, "SetStreamSource is another: %s", stream.c_str());
    CHECK(indices == kSetIndices, "SetIndices is another: %s", indices.c_str());
    Rules();
    printf(g_failures ? "%d failure(s)\n" : "buffer_stamps_test: ok\n", g_failures);
    return g_failures ? 1 : 0;
}
