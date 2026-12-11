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
                    return nullptr;
                reason = "resume";
            }
            else if (m_snapshot.picture == ~0ull || targetPicture != m_snapshot.picture)
                reason = "no-matching-image";
            else if (motion->cut || hfr::blend::ViewCut(m_snapshot.view.data(), motion->view.data(), 8.0f, 30.0f))
                reason = "camera-cut";
            else if (wasHolding ? motion->pauseMenu.event != m_pauseEvent :
                (m_snapshot.picture + 1 != picture || motion->pauseMenu.event != m_snapshot.pauseMenu.event + 1))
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

        void Capture(const BlurMotion& motion, uint64_t targetPicture)
        {
            if (!m_holding && motion.pauseMenu.event && !motion.pauseMenu.paused && targetPicture == motion.picture)
                m_snapshot = motion;
        }
    };
}
