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
#pragma once
#include <algorithm>
#include <cstdint>

namespace apu::ea_mixer
{
    // The mixer thread's loop (r3: the mixer), hooked by ea_mixer.cpp. XAudio
    // wakes it at each pass over the voice (sub_825E4140), and as a buffer has
    // been played, which that callback frees first (sub_825E4160).
    inline constexpr uint32_t kThread = 0x825E3C30;

    // The mixer, as the thread uses it.
    inline constexpr uint32_t kMixing = 146;     // byte: it mixes (0: it only carries out sound commands)
    inline constexpr uint32_t kBuffers = 12632;  // two words, a buffer's state each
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
}
