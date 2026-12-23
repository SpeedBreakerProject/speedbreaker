// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#pragma once

#include <gpu/motion_vectors.h>

namespace motionvectors
{
    // Blur presentation only: never label the retained image as fresh temporal motion.
    class BlurPause
    {
        BlurMotion m_snapshot;
        uint64_t m_picture = ~0ull;
        uint64_t m_pauseEvent = 0;
        bool m_holding = false;

    public:
        uint64_t Picture() const { return m_picture; }
        bool Holding() const { return m_holding; }
        const BlurMotion& Snapshot() const { return m_snapshot; }

        bool CanSampleImage(uint64_t picture, uint64_t imagePicture) const
        {
            return imagePicture != ~0ull && (imagePicture == picture ||
                (m_holding && m_picture == picture && m_snapshot.picture == imagePicture));
        }

        void Reset()
        {
            m_snapshot = {};
            m_picture = ~0ull;
            m_pauseEvent = 0;
            m_holding = false;
        }

        // A pause is held on the FIRST PAUSED picture: its own motion metadata and its own velocity
        // image. The pause signal arrives after the game has stepped once past the last running picture
        // (the paused picture's depth is one running step ahead of the last unpaused one, then static).
        // Holding the last RUNNING picture put its vectors and reprojection one frame of motion behind
        // the paused geometry (the object vectors trailed the car by its per-frame displacement). From
        // the second paused picture on the scene's velocity draws go to the held-target scratch image
        // (HeldSceneVelocityTarget) so the first paused picture's image stays as the blur reads it.
        const char* BeginPicture(uint64_t picture, const BlurMotion* motion, uint64_t targetPicture, bool rawRequired)
        {
            const bool wasHolding = m_holding;
            m_picture = picture;
            const char* reason = nullptr;
            if (rawRequired)
                reason = "raw-consumer";
            else if (!motion || !motion->pauseMenu.event)
                reason = "missing-metadata";
            else if (!motion->pauseMenu.paused)
            {
                if (!wasHolding)
                {
                    m_snapshot = {};
                    return nullptr;
                }
                reason = "resume";
            }
            else if (m_snapshot.picture == ~0ull || targetPicture != m_snapshot.picture)
                reason = "no-matching-image";
            else if (motion->cut || hfr::blend::ViewCut(m_snapshot.view.data(), motion->view.data(), 8.0f, 30.0f))
                reason = "camera-cut";
            else if (!m_snapshot.pauseMenu.paused || (wasHolding ? motion->pauseMenu.event != m_pauseEvent :
                (m_snapshot.picture + 1 != picture || motion->pauseMenu.event != m_snapshot.pauseMenu.event)))
                reason = "picture-or-event-gap";
            if (reason)
            {
                m_snapshot = {};
                m_holding = false;
                return reason;
            }
            m_holding = true;
            m_pauseEvent = motion->pauseMenu.event;
            return wasHolding ? nullptr : "begin";
        }

        void NoteWrite()
        {
            if (m_snapshot.picture != ~0ull)
                m_snapshot = {};
        }

        // The pause candidate: only a paused picture (never a running one) whose velocity image is the
        // one it just wrote. Called from the blur/view draw constants before the combine.
        void Capture(const BlurMotion& motion, uint64_t targetPicture)
        {
            if (!m_holding && motion.pauseMenu.event && motion.pauseMenu.paused && targetPicture == motion.picture)
                m_snapshot = motion;
        }
    };
}
