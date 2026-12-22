// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#include <stdafx.h>
#include <region/region.h>
#include <game/hfr.h>
#include <gpu/motion_vectors.h>
#include <gpu/skeletal_vectors.h>
#include "skeletal_motion.h"

namespace
{
    constexpr uint32_t kQueueCount = 0x82a2d14c;
    constexpr uint32_t kQueue = 0x8297cda0;
    constexpr uint32_t kAlternateQueueCount = 0x829afa60;
    constexpr uint32_t kAlternateQueue = 0x829afa64;
    constexpr uint32_t kImmediate = 0x82a2cfb5;
    std::mutex s_mutex;
    skeletal_motion::Lifetimes s_lifetimes;

    struct Owner
    {
        uint32_t world, view, pose, nodePose;
        uint64_t lifetime;
    };
    thread_local const Owner* s_owner = nullptr;

    void WorldConstruction(PPCContext& ctx, uint8_t* base, void (*original)(PPCContext&, uint8_t*))
    {
        const uint32_t world = ctx.r3.u32;
        uint64_t lifetime;
        {
            std::lock_guard lock(s_mutex);
            lifetime = s_lifetimes.Begin(world);
            if (!lifetime)
                fprintf(stderr, "[skeletal] lifetime counter exhausted world=%08x\n", world);
        }
        original(ctx, base);
        std::lock_guard lock(s_mutex);
        if (!s_lifetimes.Commit(world, lifetime))
            fprintf(stderr, "[skeletal] lifetime initialization interrupted world=%08x lifetime=%llu\n",
                world, (unsigned long long)lifetime);
    }
}

bool skeletal_motion::Enabled()
{
    return motionvectors::g_captureRequired.load(std::memory_order_acquire) && !hfr::Render2();
}

SB_HOOK(sub_824F9438) { WorldConstruction(ctx, base, SB_ORIGINAL(sub_824F9438)); }
SB_HOOK(sub_824F91F0) { WorldConstruction(ctx, base, SB_ORIGINAL(sub_824F91F0)); }
SB_HOOK(sub_824F92C8) { WorldConstruction(ctx, base, SB_ORIGINAL(sub_824F92C8)); }

SB_HOOK(sub_824F9540)
{
    {
        std::lock_guard lock(s_mutex);
        s_lifetimes.Retire(ctx.r3.u32);
    }
    SB_ORIGINAL(sub_824F9540)(ctx, base);
}

namespace
{
    // Smackable prop motion vectors (game/hfr.cpp): remembers the smackable whose WorldModel is being
    // rendered for the duration of this call, across the early returns below.
    struct SmackableRenderScope
    {
        hfr::SmackableOrigin previous;
        SmackableRenderScope(uint32_t worldModel, uint32_t view) : previous(hfr::EnterSmackableModel(worldModel, view)) {}
        ~SmackableRenderScope() { hfr::LeaveSmackableModel(previous); }
        SmackableRenderScope(const SmackableRenderScope&) = delete;
        SmackableRenderScope& operator=(const SmackableRenderScope&) = delete;
    };
}

SB_HOOK(sub_824F9970)
{
    const SmackableRenderScope smackable(ctx.r3.u32, ctx.r5.u32);
    if (!skeletal_motion::Enabled() || !ctx.r7.u32)
        return SB_ORIGINAL(sub_824F9970)(ctx, base);
    const uint32_t world = ctx.r3.u32;
    if (!skeletal_motion::GuestRange(world, 52))
        return SB_ORIGINAL(sub_824F9970)(ctx, base);
    const uint32_t node = PPC_LOAD_U32(world + 48);
    if (!skeletal_motion::GuestRange(node, 252))
        return SB_ORIGINAL(sub_824F9970)(ctx, base);
    uint64_t lifetime;
    {
        std::lock_guard lock(s_mutex);
        lifetime = s_lifetimes.Find(world);
    }
    const Owner owner{ world, ctx.r5.u32, ctx.r7.u32, PPC_LOAD_U32(node + 248), lifetime };
    const Owner* previous = s_owner;
    s_owner = &owner;
    SB_ORIGINAL(sub_824F9970)(ctx, base);
    s_owner = previous;
}

SB_HOOK(sub_82452700)
{
    const Owner* owner = s_owner;
    if (!owner || !skeletal_motion::Enabled())
        return SB_ORIGINAL(sub_82452700)(ctx, base);

    const uint32_t section = ctx.r4.u32, solid = ctx.r5.u32, stack = ctx.r1.u32;
    if (!skeletal_motion::GuestRange(section, 96) || !skeletal_motion::GuestRange(stack, 96) ||
        PPC_LOAD_U32(stack + 92) != owner->pose || owner->pose != owner->nodePose ||
        !PPC_LOAD_U16(section + 40))
        return SB_ORIGINAL(sub_82452700)(ctx, base);

    const bool alternate = PPC_LOAD_U8(region::Addr(kImmediate)) != 0;
    const uint32_t countAddress = region::Addr(alternate ? kAlternateQueueCount : kQueueCount);
    const uint32_t queueAddress = region::Addr(alternate ? kAlternateQueue : kQueue);
    const uint32_t queueLimit = alternate ? 8000 : 4000;
    const uint64_t picture = motionvectors::g_guestPictures.load(std::memory_order_relaxed);
    const uint32_t before = PPC_LOAD_U32(countAddress);
    SB_ORIGINAL(sub_82452700)(ctx, base);
    const uint32_t after = PPC_LOAD_U32(countAddress);
    if (before >= queueLimit || after != before + 1)
        return;
    const uint32_t entry = queueAddress + before * 52;
    const uint32_t copy = PPC_LOAD_U32(entry + 28);
    if (!skeletal_motion::QueueMatch(before, after, queueLimit, section, solid,
        PPC_LOAD_U32(entry), PPC_LOAD_U32(entry + 4), copy))
        return;
    const uint32_t viewId = skeletal_motion::GuestRange(owner->view, 8) ? PPC_LOAD_U32(owner->view + 4) : 0xffffffffu;
    if (!skeletal_motion::Enabled() || viewId != 1 || !owner->lifetime)
        return;
    const uint32_t address = PPC_LOAD_U32(section + 64);
    const uint32_t fetch = PPC_LOAD_U32(section + 80);
    const uint32_t sizeWord = PPC_LOAD_U32(section + 84);
    const uint32_t bytes = PPC_LOAD_U32(section + 88);
    const uint32_t buffer = address & 0x1ffffffcu;
    bool alive;
    {
        std::lock_guard lock(s_mutex);
        alive = s_lifetimes.Find(owner->world) == owner->lifetime;
    }
    if (!alive || !buffer || !bytes || uint64_t(buffer) + bytes > 0x20000000ull ||
        (fetch & 0x1ffffffcu) != buffer || (fetch & 3) != 3 || (sizeWord & 3) != 2 ||
        (sizeWord & 0x03fffffcu) != bytes || PPC_LOAD_U32(section + 92) != 48)
        return;
    skeletal_vectors::Sample sample;
    sample.id = { owner->lifetime, owner->world, section, solid, buffer, bytes, {} };
    for (uint32_t i = 0; i < 16; ++i)
        sample.id.remap[i] = PPC_LOAD_U8(section + 48 + i);
    for (uint32_t m = 0; m < 16; ++m)
        for (uint32_t row = 0; row < 4; ++row)
            for (uint32_t col = 0; col < 4; ++col)
                sample.palette[m * 16 + col * 4 + row] = PPC_LOAD_U32(copy + (m * 16 + row * 4 + col) * 4);
    skeletal_vectors::g_history.Submit(picture, sample);
}
