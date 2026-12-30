// Tests for gpu::ring (runtime/gpu/ring_slots.h): what a shader's descriptor
// of the upload ring binds, and where it finds data in that; renderer.cpp is
// read to check that every shader's view of the ring goes through it. From the
// repo root:
//   clang++ -std=c++20 -O2 -UNDEBUG -Iruntime tests/ring_slots_test.cpp -o build/ring_slots_test
//   build/ring_slots_test runtime/gpu/renderer.cpp
#include <gpu/ring_slots.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace gpu::ring;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static constexpr uint64_t MB = 1ull << 20;
static constexpr uint64_t kSlots = 12;

static void Choice()
{
    // The ring: 192 MB (12 slots of 16), on Android 384 (12 of 32).
    CHECK(BySlot(nullptr, 128 * MB, 192 * MB), "Turnip on the Steam Frame, several phones: 128 MB");
    CHECK(BySlot(nullptr, 128 * MB, 384 * MB), "the same with Android's ring");
    CHECK(BySlot(nullptr, 192 * MB - 1, 192 * MB) && !BySlot(nullptr, 192 * MB, 192 * MB), "exactly as large as the ring is enough");
    CHECK(!BySlot(nullptr, 0xFFFFFFFFull, 384 * MB), "4 GB: RADV, MoltenVK");
    CHECK(BySlot("1", 0xFFFFFFFFull, 192 * MB) && !BySlot("0", 128 * MB, 192 * MB), "NFSMW_RING_BY_SLOT forces it");
    for (const char* other : { "", "2", "10", "on" })
        CHECK(BySlot(other, 128 * MB, 192 * MB) && !BySlot(other, 0xFFFFFFFFull, 192 * MB), "\"%s\" isn't a choice", other);
}

static void Places()
{
    for (uint64_t slot : { 16 * MB, 24 * MB, 32 * MB, 48 * MB, 64 * MB })
    {
        const uint64_t ring = kSlots * slot;
        for (uint64_t k = 0; k < kSlots; k++)
            for (uint64_t at : { uint64_t(0), uint64_t(256), 5 * MB + 768, slot - 256 })
            {
                const uint64_t offset = k * slot + at;
                const Range whole = Bound(false, offset, slot, ring), one = Bound(true, offset, slot, ring);
                CHECK(whole == (Range{ 0, ring }) && InBound(false, offset, slot) == offset, "bound whole, as before: %llu", (unsigned long long)offset);
                CHECK(one.base == k * slot && one.size == slot, "slot %llu's part", (unsigned long long)k);
                CHECK(one.base + InBound(true, offset, slot) == offset, "the shader reads the bytes the CPU wrote at %llu", (unsigned long long)offset);
                CHECK(InBound(true, offset, slot) < one.size && one.base + one.size <= ring, "inside what is bound, inside the ring");
                CHECK(one.base % 256 == 0, "a descriptor's offset must be aligned (at most 256 bytes)");
            }
        if (slot <= 128 * MB)
            CHECK(Bound(true, ring - 256, slot, ring).size <= 128 * MB, "never more than 128 MB");
    }
}

// What is wrong with a renderer's text: "" if every shader's view of the ring goes through RingInfo and RingForShader.
static std::string Wrong(const std::string& s)
{
    auto count = [&](const char* what) { size_t n = 0; for (size_t at = 0; (at = s.find(what, at)) != std::string::npos; at++) n++; return n; };
    for (const char* gone : { "s_ring, 0, kRingSize", "s_ring, 0, VK_WHOLE_SIZE", "uint32_t(staging / 4)", "uint32_t(list / 4)", "uint32_t(snapshot)",
             "uint32_t(reuseAt[i])", "constRing = uint32_t(" })
        if (count(gone))
            return std::string("still there: ") + gone;
    // Three ways into a descriptor: RingInfo, and the constants (the one set's, the slots' sets'), which are a slot's anyway.
    if (count("{ s_ring,") != 3)
        return "a descriptor names the ring outside RingInfo";
    if (count("return { s_ring, r.base, r.size };") != 1 || count("{ s_ring, 0, kConstantsSize }") != 1 || count("{ s_ring, VkDeviceSize(k) * kSlotSize, kConstantsSize }") != 1)
        return "RingInfo or the constants' descriptors changed";
    // Its users: texture levels (2), the scaled pool's page list, the one set, the slots' sets.
    if (count("RingInfo(staging)") != 2 || count("RingForShader(staging) / 4") != 2)
        return "a texture upload binds one thing and points into another";
    if (count("RingInfo(list)") != 1 || count("RingForShader(list) / 4") != 1)
        return "the scaled pool's page list binds one thing and points into another";
    if (count("RingInfo(0)") != 1 || count("RingInfo(VkDeviceSize(k) * kSlotSize)") != 1)
        return "set 0's ring";
    if (count("vfRedirect[i][2] = RingForShader(") != 2 || count("vfRedirect[i][2] = ") != 2)
        return "a vertex snapshot's place";
    if (count("constRing = RingForShader(constantsOffset)") != 2)
        return "the constants' place in the ring";
    // By the slot, the slot's own set must be bound.
    if (count("s_slotSets = s_ringBySlot;") != 1 || count("s_slotSets ? s_slotSet0[constantsOffset / kSlotSize] : s_set0") != 1)
        return "the slot's set";
    if (count("VK_PIPELINE_BIND_POINT_GRAPHICS, layout.pipeline, 0, 1, &set0") != 1 || count("&s_set0, 1, &dynamicOffset"))
        return "a draw binds the one set whatever the slot";
    // The device's limit is asked before the ring's sets are made.
    const size_t choice = s.find("s_ringBySlot = gpu::ring::BySlot("), sets = s.find("        CreateSet0();");
    if (choice == std::string::npos || sets == std::string::npos || choice > sets)
        return "the choice must come before CreateSet0";
    return "";
}

static void Renderer(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    std::string text = ss.str();
    CHECK(text.size() > 100000, "%s can't be read", path);
    const std::string wrong = Wrong(text);
    CHECK(wrong.empty(), "%s: %s", path, wrong.c_str());
    // The check sees each kind of slip.
    auto altered = [&](const char* from, const char* to) {
        std::string t = text;
        const size_t at = t.find(from);
        CHECK(at != std::string::npos, "not there to alter: %s", from);
        if (at != std::string::npos)
            t.replace(at, std::string(from).size(), to);
        return !Wrong(t).empty();
    };
    CHECK(altered("RingInfo(staging)", "{ s_ring, 0, kRingSize }"), "a texture's staging bound whole");
    CHECK(altered("RingForShader(staging) / 4", "uint32_t(staging / 4)"), "a texture's staging offset counted from the ring's start");
    CHECK(altered("RingForShader(list) / 4", "uint32_t(list) / 4"), "the page list's offset");
    CHECK(altered("RingForShader(snapshot)", "uint32_t(snapshot)"), "a vertex snapshot's offset");
    CHECK(altered("constRing = RingForShader(constantsOffset)", "constRing = uint32_t(constantsOffset)"), "the constants' offset");
    CHECK(altered("s_slotSets ? s_slotSet0[constantsOffset / kSlotSize] : s_set0", "s_set0"), "one set for all slots");
    CHECK(altered("s_slotSets = s_ringBySlot;", "s_slotSets = false;"), "no sets made for the slots");
}

int main(int argc, char** argv)
{
    Choice();
    Places();
    if (argc > 1)
        Renderer(argv[1]);
    printf("%s\n", g_failures ? "ring_slots_test: FAILED" : "ring_slots_test: ok");
    return g_failures != 0;
}
