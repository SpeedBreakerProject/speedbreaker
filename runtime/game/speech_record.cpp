// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See speech_record.h.
//
// One function override (the generated functions are weak; no ppc/
// regeneration): sub_821C6EB8, the lookup of an event's record (r3 = the list,
// r4 = the event; answers r3 = its record or 0).
// NFSMW_SPEECH_GUARD=0 leaves the empty answer to the game (an A/B switch).
// NFSMW_TEST_NO_SPEECH_RECORD=1 gives the unchecked question the empty answer
// for every event (a test aid: with the guard off, #46's crash).
#include <stdafx.h>
#include <region/region.h>
#include "speech_record.h"

#include <kernel/heap.h>
#include <kernel/memory.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
    using namespace game::speech_record;

    const bool s_guard = [] {
        const char* v = std::getenv("NFSMW_SPEECH_GUARD");
        const bool on = !(v && v[0] == '0');
        if (!on)
            fprintf(stderr, "[speech] NFSMW_SPEECH_GUARD=0: an event without a record is the game's to read\n");
        return on;
    }();
    const bool s_testNone = [] {
        const char* v = std::getenv("NFSMW_TEST_NO_SPEECH_RECORD");
        return v && v[0] && v[0] != '0';
    }();

    // The record of an event never said: all zero. The question only reads it.
    uint32_t NeverSaid()
    {
        static const uint32_t record = [] {
            void* p = g_userHeap.Alloc(kRecordBytes);
            std::memset(p, 0, kRecordBytes);
            return g_memory.MapVirtual(p);
        }();
        return record;
    }
}

SB_HOOK(sub_821C6EB8)
{
    const uint32_t event = ctx.r4.u32, returnsTo = static_cast<uint32_t>(ctx.lr);
    SB_ORIGINAL(sub_821C6EB8)(ctx, base);
    if (ctx.r3.u32 && !s_testNone)
        return;
    if (!NeedsRecord(s_testNone ? 0 : ctx.r3.u32, returnsTo, region::Addr(kUnchecked)))
        return;

    static std::atomic<uint32_t> s_seen{ 0 };
    const uint32_t seen = s_seen.fetch_add(1, std::memory_order_relaxed);
    if (seen < 8 || (seen & (seen - 1)) == 0)
        fprintf(stderr, "[speech] event %08X has no record (%s, %u so far)%s\n", event, s_testNone ? "a test" : "the game doesn't know it", seen + 1,
            s_guard ? ": taken as never said" : "");
    ctx.r3.u64 = s_guard ? NeverSaid() : 0;
}
