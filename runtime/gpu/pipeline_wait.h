// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// How long a draw waits for its pipeline (gpu/renderer.cpp GetPipeline; header
// only, tests/pipeline_wait_test.cpp).
//
// Pipelines are compiled on worker threads. A draw whose pipeline isn't there
// yet waits a little (kFrameUs for all of a frame's draws, NFSMW_PIPELINE_WAIT_US:
// a disk cache's hits make it) and is then skipped until it is ready, as in
// Xenia. A skipped draw is missing from that frame, and what the game renders
// only once would be missing for good. So at boot, and for 2 s from a movie or
// a loading screen, a draw waits until its pipeline is there, however long
// that takes: scene setup is exact, and the last picture stays up meanwhile.
//
// A loading screen is a frame of under kLoadingDraws draws. Most have 6-58,
// as the movies; a Quick Race's (its track map and its text) 82-85, and the
// limit was 64 until v0.2.9: its first picture came with 400-1,400 draws
// missing on a Pixel 7 Pro, and the first race after installing began with
// 5-7 s of incomplete pictures, most of them black (that phone, and an M1
// Pro). The lightest menu has 394 draws and the world over 900.
//
// No limit on the wait: Intel's UHD 620 on Windows takes 0.2-0.3 s a pipeline
// while the game waits for it and three times that beside a running race. With
// 8 s of waiting its first Quick Race still had 7 s of black pictures and
// objects missing for half a minute, the race running on. In full it stands
// still for 13.5 s on the loading screen and for 7 and 2.5 s as the race
// opens, and every picture is complete (2026-12-23).
//
// A note says so meanwhile (Note; its text and the toast: renderer.cpp).
#pragma once
#include <algorithm>
#include <cstdint>

namespace gpu::pipeline_wait
{
    inline constexpr uint64_t kLoadingDraws = 128;  // a frame with fewer: a loading screen, a movie
    inline constexpr uint64_t kFrames = 120;        // for this many after it, wait in full
    inline constexpr int64_t kFrameUs = 3000;       // else: for all of a frame's draws

    // One renderer's; the command processor's thread only.
    class Rule
    {
    public:
        // `loadingDraws`: NFSMW_LOADING_DRAWS (tests; 64: as before v0.2.9).
        Rule(int64_t frameUs, uint64_t loadingDraws) : m_frameUs(frameUs), m_loadingDraws(loadingDraws) {}

        // After frame `frame`, of `draws` draws.
        void OnSwap(uint64_t frame, uint64_t draws)
        {
            m_frameLeftUs = m_frameUs;
            if (draws < m_loadingDraws)
                m_fullUntil = frame + kFrames;
        }

        // How long a draw of frame `frame` may wait for a pipeline: below 0,
        // until it is there. `outlasted`: it wasn't there after a frame's
        // short wait, so another short one isn't worth it (that cost 3 ms a
        // frame for as long as it compiled).
        int64_t BudgetUs(uint64_t frame, bool outlasted) const
        {
            if (frame < m_fullUntil)
                return -1;
            return outlasted ? 0 : std::max<int64_t>(m_frameLeftUs, 0);
        }

        // It waited `us` of a frame's.
        void Waited(int64_t us) { m_frameLeftUs -= us; }

    private:
        const int64_t m_frameUs;
        const uint64_t m_loadingDraws;
        uint64_t m_fullUntil = kFrames;  // boot
        int64_t m_frameLeftUs = 0;
    };

    // The note over a picture that stands still for its pipelines. It comes
    // once the draws of one frame have waited kNoteAfterUs in full: the usual
    // first race (0.7 s on an M1 Pro, at most 1.2 s a picture on a Steam
    // Machine) is over sooner. It stays kNoteKeepUs from the last long wait:
    // long enough to read if that ends as the note comes, and over the gap to
    // the next (that laptop's 13.5, 7 and 2.5 s are about 0.5 s apart), which
    // keeps it up from kNoteAgainUs on.
    inline constexpr int64_t kNoteAfterUs = 2'000'000;
    inline constexpr int64_t kNoteAgainUs = 500'000;
    inline constexpr int64_t kNoteKeepUs = 3'000'000;

    // The command processor's thread only; `nowUs`: any steady clock.
    class Note
    {
    public:
        // During a wait in full, now and then, and after it: this frame's
        // have lasted `waitedUs` in all. True: show the note until
        // kNoteKeepUs from now.
        bool Waiting(int64_t waitedUs, int64_t nowUs)
        {
            if (waitedUs < (m_up && nowUs < m_untilUs ? kNoteAgainUs : kNoteAfterUs))
                return false;
            m_up = true;
            m_untilUs = nowUs + kNoteKeepUs;
            return true;
        }

        // After a frame. True, once: its time is over, take it down.
        bool Over(int64_t nowUs)
        {
            if (!m_up || nowUs < m_untilUs)
                return false;
            m_up = false;
            return true;
        }

        bool Up() const { return m_up; }

    private:
        bool m_up = false;
        int64_t m_untilUs = 0;
    };
}
