// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The picture gets brighter and darker at the Xbox 360's pace at any frame
// rate (game/eye_adaptation.cpp hooks the game), and measuring how bright it
// is doesn't make the game wait for the GPU (game/hfr.cpp does).
// tests/eye_adaptation_test.cpp checks this header alone.
//
// Like an eye, the game gets used to the light: it measures how bright each
// picture is and moves the exposure it draws with toward that, by 2% of the
// difference a picture when the scene gets brighter and by 1.5% when it gets
// darker (sub_82223220), however long the picture took. Driving into a tunnel
// or out of one, half of the way takes 46 or 34 pictures: 1.5 and 1.1 s on
// the 360 with its 30 a second, but half of that at SpeedBreaker's 60.
//
// The fix leaves the game's code and its two shares alone and hands it a
// measured brightness that lies closer: so much closer that a picture's step
// is the part of the 360's which the picture's time is of the 360's (two
// pictures of 1/60 s make exactly one of its steps). At Frame Rate 30, and
// for slower pictures, the game's own value stays: nothing changes.
//
// To measure, the GPU draws each picture once more at 64x64 and the game adds
// that up on the CPU (sub_82223308). It has two such small pictures and takes
// them in turn: while it draws one, it reads the other, which belongs to the
// picture before. Where the GPU sets the pace, that one often isn't there yet.
// The game then stood still in the middle of its next picture, up to 25 ms,
// and the pictures came at uneven times; with it the GPU ran out of work now
// and then. Now it takes the small picture of one picture earlier, which is
// still in the other one's memory, or the last reading: the exposure goes 2%
// of the way a picture, and a reading that is a picture old doesn't show.
#pragma once
#include "map_cursor.h"

namespace game::eye_adaptation
{
    // The exposure's brightness (float), the last picture's measured one
    // (float), and a byte that makes the next step take that over whole.
    constexpr uint32_t kAdapted = 0x82908AB8, kMeasured = 0x82908ABC, kTakeOver = 0x828F4FFF;
    // The game's shares of the difference a picture.
    constexpr double kBrighter = 0.02, kDarker = 0.015;

    // The measured brightness to hand the game's step for a picture of
    // `frameMs` of game time.
    inline float Goal(float adapted, float measured, double frameMs)
    {
        const double part = map_cursor::StepScale(frameMs);
        if (part >= 1.0)
            return measured;
        const double share = measured > adapted ? kBrighter : kDarker;
        return float(double(adapted) + (double(measured) - double(adapted)) * (1.0 - std::pow(1.0 - share, part)) / share);
    }

    // The two small pictures: 64x64, 4 bytes each.
    constexpr uint32_t kSmallPictureBytes = 64 * 64 * 4;

    // How bright one is, 0 to nearly 1, as sub_82223308 has it: the average of
    // each pixel's last byte. (The game adds them up as floats, 128 bytes at a
    // time, and multiplies by 2^-20. No sum there needs more than the 24 bits
    // a float has, so this is the same number.)
    inline float Brightness(const uint8_t* picture)
    {
        uint32_t sum = 0;
        for (uint32_t i = 3; i < kSmallPictureBytes; i += 4)
            sum += picture[i];
        return float(sum) / float(1 << 20);
    }

    // Which one to read (one thread at a time).
    class Reading
    {
    public:
        enum class From
        {
            kAsked,  // the one the game asks for, even if it has to wait
            kOther,  // Other(): the one it read before
            kLast,   // neither is there: the last reading once more
        };
        // So many pictures in a row do with the last reading, then it waits.
        static constexpr int kMostLast = 3;

        // The game asks for `asked`. `now`: it must be this one (the
        // exposure takes it over whole). `pending(target)`: the GPU has yet
        // to write there.
        template <class Pending>
        From Choose(uint32_t asked, bool now, Pending&& pending)
        {
            if (asked != asked_)
            {
                other_ = asked_;
                asked_ = asked;
            }
            if (!now && pending(asked))
            {
                if (other_ && !pending(other_))
                {
                    last_ = 0;
                    return From::kOther;
                }
                if (last_ < kMostLast)
                {
                    last_++;
                    return From::kLast;
                }
            }
            last_ = 0;
            return From::kAsked;
        }

        uint32_t Other() const { return other_; }

    private:
        uint32_t asked_ = 0, other_ = 0;
        int last_ = 0;
    };
}
