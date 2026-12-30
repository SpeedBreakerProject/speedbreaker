// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Waiting for the game's own mixer before a render callback, so that a mix
// that takes long doesn't crackle. Header only but for the hook
// (ea_mixer.cpp), so that tests/ea_mixer_test runs the rule and checks the
// generated code it names.
//
// All of NFSMW's sound is mixed by one thread of the game's sound library
// (EA SND, sub_825E3C30), 256 samples at a time (5.33 ms), into two buffers
// that it hands to one XAudio voice. XAudio plays one a callback and wakes
// the thread, which fills it again. So the game holds two callbacks' worth
// of sound, 10.7 ms: on the console, where the mixer has a hardware thread
// to itself, that is plenty. Here a block sometimes takes longer (the thread
// not run for a while; on a phone, sounds starting: apu/xma.cpp), XAudio
// finds neither buffer and plays 5.33 ms of silence on every channel, a
// crackle, although the output's own queue (apu/audio.cpp) still holds
// 30-50 ms of finished sound at that moment.
//
// So a callback that would find neither buffer waits for the mixer, as long
// as the output's queue can spare the time: never below half its target,
// which is at least one of the device's pulls. A mixer that isn't running,
// or whose buffers are there, is never waited for, so on a system that keeps
// up nothing changes. NFSMW_MIXER_WAIT=0: never wait.
//
// And a buffer that is played before the mixer has noted that it handed it
// over isn't lost (Handover, below).
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>

namespace apu::ea_mixer
{
    // The mixer thread's loop (r3: the mixer), hooked by ea_mixer.cpp. XAudio
    // wakes it at each pass over the voice (sub_825E4140), and as a buffer has
    // been played, which that callback frees first (sub_825E4160).
    inline constexpr uint32_t kThread = 0x825E3C30;

    // The mixer, as the thread uses it.
    inline constexpr uint32_t kMixing = 146;        // byte: it mixes (0: it only carries out sound commands)
    inline constexpr uint32_t kNextToHand = 12444;  // which buffer it hands over next
    inline constexpr uint32_t kNextToMix = 12448;   // and which it fills next
    inline constexpr uint32_t kBuffers = 12632;     // two words, a buffer's state each
    enum BufferState : uint32_t
    {
        Free = 0,       // played: to be mixed
        Mixed = 1,      // to be handed to the voice
        Submitted = 2,  // the voice has it
    };

    // Whether XAudio's next pass would find nothing to play.
    constexpr bool VoiceIsEmpty(bool mixing, uint32_t first, uint32_t second)
    {
        return mixing && first != Submitted && second != Submitted;
    }

    // The hand-over of a buffer. The mixer's loop gives the voice the packet
    // and only then marks the buffer Submitted; XAudio's callback marks it Free
    // once it has been played, as a rule a pass or two later. But when the
    // voice has nothing else to play and the thread is held up between the two
    // (another thread takes its core), the packet is played in between. The
    // mark then hides that the buffer is free, and the mixer, which fills its
    // two in turn, waits for that one for good: no sound from then on, and the
    // game freezes the next time it ends a sound and waits for the mixer to
    // have done so (sub_821BD920), as an event or a menu is left, say. On the
    // console the thread has a hardware thread to itself and is never held up
    // for the 5 ms that takes; on a computer whose cores are all busy it is.
    // (The same library in NFS: Carbon marks the buffer first and hands it over
    // then: sub_826C68E8.)
    // So the callback doesn't free a buffer still marked Mixed but notes it
    // (Played), and the mixer's own thread, whose mark is in place by then,
    // frees it at its next wait (Take). NFSMW_MIXER_HANDOVER=0: as the game
    // does it.
    class Handover
    {
    public:
        // XAudio's thread, once the voice has played `buffer`, marked `state`:
        // whether to free it now.
        bool Played(uint32_t buffer, uint32_t state)
        {
            if (state != Mixed)
                return true;
            m_played[buffer].store(true, std::memory_order_release);
            return false;
        }

        // The mixer's thread, at its wait: whether to free `buffer` now.
        bool Take(uint32_t buffer)
        {
            return m_played[buffer].load(std::memory_order_relaxed) && m_played[buffer].exchange(false, std::memory_order_acquire);
        }

        // Any thread: whether it is noted, whatever its mark says.
        bool Noted(uint32_t buffer) const { return m_played[buffer].load(std::memory_order_relaxed); }

        // The mixer's thread, as it starts.
        void Reset()
        {
            for (auto& played : m_played)
                played.store(false, std::memory_order_relaxed);
        }

    private:
        std::atomic<bool> m_played[2] = {};
    };

    // The queue a wait leaves the output (frames of 256 samples), for a queue
    // target of `target` frames: two of the device's pulls (audio.cpp), so at
    // least one.
    constexpr int QueueFloor(int target) { return (target + 1) / 2; }

    // Whether to wait (on), with `queued` frames in the output's queue and
    // `waitedNs` spent on this callback. The queue empties as it plays, so
    // that is what ends a long wait; the limit is for a device that has
    // stopped taking audio (audio_cadence.h).
    inline constexpr int64_t kMostNs = 60'000'000;
    constexpr bool Wait(bool voiceIsEmpty, int queued, int target, int64_t waitedNs)
    {
        return voiceIsEmpty && queued > QueueFloor(target) && waitedNs < kMostNs;
    }

    // Any thread: whether the voice is empty now (false before the game's
    // sound starts and once it has ended).
    bool VoiceIsEmpty();

    // Any thread, for a hang report: the state of the mixer's buffers, a line
    // (none before the game's sound starts and once it has ended).
    std::string Describe();
}
