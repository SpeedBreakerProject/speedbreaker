// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// gpu/slot_bits.h: a draw's texture slots by the set bits of their masks are
// the slots of a walk over all 96 numbers, in the same order; and the renderer
// goes through it for both of a draw's walks (the look-ups and the
// descriptors' writes).
#include <gpu/slot_bits.h>

#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

static int s_failed = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAILED %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); s_failed++; } } while (0)

namespace
{
    std::vector<uint32_t> Bits(const uint32_t (&m)[3])
    {
        std::vector<uint32_t> v;
        gpu::slots::ForEachSlot(m, [&](uint32_t d, uint32_t n) { v.push_back(d * 32 + n); });
        return v;
    }
    std::vector<uint32_t> Numbers(const uint32_t (&m)[3])
    {
        std::vector<uint32_t> v;
        gpu::slots::ForEachNumber(m, [&](uint32_t d, uint32_t n) { v.push_back(d * 32 + n); });
        return v;
    }
    size_t Count(const std::string& text, const char* what)
    {
        size_t n = 0;
        for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
            n++;
        return n;
    }
}

int main(int argc, char** argv)
{
    const uint32_t none[3] = {}, all[3] = { ~0u, ~0u, ~0u }, ends[3] = { 0x80000001u, 0x80000000u, 1u }, race[3] = { 0x0000802Fu, 0u, 0x10u };
    CHECK(Bits(none).empty() && Numbers(none).empty(), "no slot, no call");
    CHECK(Bits(all).size() == 96 && Bits(all).front() == 0 && Bits(all).back() == 95, "all 96 slots");
    CHECK((Bits(ends) == std::vector<uint32_t>{ 0, 31, 63, 64 }), "the masks' first and last bits");
    CHECK((Bits(race) == std::vector<uint32_t>{ 0, 1, 2, 3, 5, 15, 68 }), "lowest first, 2D before cube");
    std::mt19937 rng(11);
    for (int t = 0; t < 3000; t++)
    {
        const uint32_t m[3] = { uint32_t(rng()) & uint32_t(rng()), t % 3 ? 0u : uint32_t(rng()), t % 5 ? uint32_t(rng()) & 0x10101u : ~0u };
        CHECK(Bits(m) == Numbers(m), "trial %d: %08X %08X %08X", t, m[0], m[1], m[2]);
    }

    if (argc > 1)
    {
        std::ifstream f(argv[1], std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        const std::string text = s.str();
        CHECK(!text.empty(), "%s can't be read", argv[1]);
        CHECK(Count(text, "gpu::slots::ForEachSlot(slotMasks, ") == 2, "both of a draw's walks go by the set bits");
        CHECK(Count(text, "gpu::slots::ForEachNumber(slotMasks, ") == 2, "and both can go by the numbers (NFSMW_CP_TEXTURE_BITS=0)");
        CHECK(Count(text, "const uint32_t slotMasks[3] = { layout.vsMasks[0] | layout.psMasks[0], layout.vsMasks[1] | layout.psMasks[1],") == 1,
            "the masks are both stages', read once");
    }
    printf(s_failed ? "slot_bits_test: %d failed\n" : "slot_bits_test: ok\n", s_failed);
    return s_failed ? 1 : 0;
}
