// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Most Wanted's spoken events (the police radio and the like): one read
// through an empty pointer (GitHub #46: a crash once in five hours of career).
// The hook is game/speech_record.cpp.
//
// The game's speech module ("AUD:GameSpeech", sub_824873C8) keeps a record of
// every event it knows (a sorted list at 0x8290A028, filled once at the
// start): when it was last said, how often, by whom. sub_821C6EB8 looks an
// event up and answers 0 for one that isn't listed. Everybody who asks checks for that
// and takes such an event as never said, except the first question of
// sub_82489E28, "may this event be said now?" (kUnchecked): it reads the
// record's count straight away (at 8248A0E0, #46's crash: a read at 00000004).
//
// Such an event has none of its attributes either, its longest age (0) among
// them: the next time it is asked about, the game itself drops it from the
// queue. So it only crashes in the very tick in which it was queued. The hook
// answers that one question with a record of an event never said; everything
// else stays the game's.
//
// tests/speech_record_test.cpp checks these facts against ppc/. NFS: Carbon has
// the same module with the same hole (game/carbon/speech_record.cpp).
#pragma once
#include <cstdint>

namespace game::speech_record
{
    constexpr uint32_t kUnchecked = 0x82489E60;  // where the unchecked question's lookup returns to

    // A record: the time (u32), the count (u16) and who said it (u16, bits).
    constexpr uint32_t kTime = 0, kCount = 4, kBy = 6, kRecordBytes = 8;

    // The lookup found nothing, and it's the one that isn't checked.
    constexpr bool NeedsRecord(uint32_t found, uint32_t returnsTo, uint32_t unchecked)
    {
        return found == 0 && returnsTo == unchecked;
    }
}
