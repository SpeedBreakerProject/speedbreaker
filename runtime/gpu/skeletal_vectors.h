// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace skeletal_vectors
{
    constexpr size_t kPaletteWords = 16 * 16;
    constexpr size_t kPreviousWords = 74 * 4; // c0-c72 and c255
    using Palette = std::array<uint32_t, kPaletteWords>;
    using Constants = std::array<uint32_t, kPreviousWords>;
    using ViewState = std::array<uint32_t, 9>;

    enum class MatchResult { Matched, NoSample, Ambiguous, NoHistory, Cut, Overflow, ViewChanged, Count };

    struct Identity
    {
        uint64_t lifetime = 0;
        uint32_t world = 0, section = 0, solid = 0, buffer = 0, bytes = 0;
        std::array<uint8_t, 16> remap{};
        bool operator==(const Identity&) const = default;
    };

    struct Sample
    {
        Identity id;
        Palette palette{};
    };

    // Producer samples and renderer history are keyed by the guest and GPU
    // swap counts respectively. Both threads share this bounded picture ring.
    class History
    {
        struct Draw
        {
            Identity id;
            Constants constants{};
            ViewState view{};
            bool ambiguous = false;
        };
        struct Picture
        {
            uint64_t number = ~uint64_t(0);
            bool overflow = false;
            std::vector<Sample> samples;
            std::vector<Draw> draws;
        };
        std::mutex mutex;
        std::array<Picture, 16> pictures;

        Picture& Slot(uint64_t picture)
        {
            Picture& slot = pictures[picture % pictures.size()];
            if (slot.number != picture)
            {
                slot.number = picture;
                slot.overflow = false;
                slot.samples.clear();
                slot.draws.clear();
            }
            return slot;
        }

    public:
        void Submit(uint64_t picture, const Sample& sample)
        {
            if (!sample.id.lifetime || !sample.id.bytes)
                return;
            std::lock_guard lock(mutex);
            Picture& p = Slot(picture);
            if (p.samples.size() >= 512)
            {
                p.overflow = true;
                return;
            }
            for (Draw& draw : p.draws)
                if (!(draw.id == sample.id) && draw.id.buffer == sample.id.buffer &&
                    draw.id.bytes == sample.id.bytes &&
                    std::memcmp(draw.constants.data() + 9 * 4, sample.palette.data(), sizeof(Palette)) == 0)
                    draw.ambiguous = true;
            p.samples.push_back(sample);
        }

        MatchResult DrawPrevious(uint64_t picture, uint32_t buffer, uint32_t bytes,
            const uint32_t* constants, const ViewState& view, bool cut, Constants& previous)
        {
            std::lock_guard lock(mutex);
            Picture& p = Slot(picture);
            if (p.overflow)
                return MatchResult::Overflow;
            const Sample* match = nullptr;
            for (const Sample& s : p.samples)
            {
                if (s.id.buffer != buffer || s.id.bytes != bytes ||
                    std::memcmp(s.palette.data(), constants + 9 * 4, sizeof(Palette)) != 0)
                    continue;
                if (match && !(match->id == s.id))
                    return MatchResult::Ambiguous;
                match = &s;
            }
            if (!match)
                return MatchResult::NoSample;
            Constants current;
            std::memcpy(current.data(), constants, 73 * 16);
            std::memcpy(current.data() + 73 * 4, constants + 255 * 4, 16);
            Draw* record = nullptr;
            for (Draw& d : p.draws)
                if (d.id == match->id)
                {
                    record = &d;
                    if (d.constants != current || d.view != view)
                        d.ambiguous = true;
                    break;
                }
            if (!record)
            {
                if (p.draws.size() >= 512)
                {
                    p.overflow = true;
                    return MatchResult::Overflow;
                }
                p.draws.push_back({ match->id, current, view, false });
                record = &p.draws.back();
            }
            if (record->ambiguous)
                return MatchResult::Ambiguous;
            if (cut)
                return MatchResult::Cut;
            if (!picture)
                return MatchResult::NoHistory;
            const Picture& before = pictures[(picture - 1) % pictures.size()];
            if (before.number != picture - 1 || before.overflow)
                return MatchResult::NoHistory;
            for (const Draw& d : before.draws)
                if (d.id == match->id)
                {
                    if (d.ambiguous)
                        return MatchResult::Ambiguous;
                    if (d.view != view)
                        return MatchResult::ViewChanged;
                    previous = d.constants;
                    return MatchResult::Matched;
                }
            return MatchResult::NoHistory;
        }
    };

    inline History g_history;
}
