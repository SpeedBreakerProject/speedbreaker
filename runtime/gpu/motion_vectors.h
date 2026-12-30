// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Camera motion for motion vectors. The game's view setup (sub_8243EAC0,
// hooked in game/hfr.cpp) builds the player's view-projection once per
// picture; this keeps each picture's reprojection matrix for the renderer.
//
// A pixel of the picture has NDC (x, y) and a depth d (the game's depth
// buffer, z/w). Its clip position is proportional to (x, y, d, 1), so the
// same point in the previous picture is
//     (x, y, d, 1) * inverse(VP_now) * VP_before
// (the game's matrices are row-major and act on row vectors). That product,
// Reprojection, is all the shader needs: it divides by w and subtracts.
//
// The pictures are matched to the renderer's by count: the guest thread
// numbers its pictures by the VdSwaps it has made, the command processor by
// the XE_SWAPs it has run (gpu::FrameCount()), so a picture's draws are
// recorded under the number the swap that ends them will have been given.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include <game/hfr_blend.h>
#include <game/pause_menu_signal.h>

namespace motionvectors
{
    using Matrix = std::array<float, 16>;

    inline Matrix Identity()
    {
        return { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    }

    // m * n, row-major (row vectors: v * m * n).
    inline Matrix Multiply(const Matrix& m, const Matrix& n)
    {
        Matrix r{};
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
            {
                double s = 0;
                for (int k = 0; k < 4; k++)
                    s += double(m[i * 4 + k]) * double(n[k * 4 + j]);
                r[i * 4 + j] = float(s);
            }
        return r;
    }

    // The last column of m * n: the four entries the clip-matrix test reads (a world * view-projection
    // maps w to 1, so its last column is (0, 0, 0, 1)). Same double accumulation as Multiply.
    inline std::array<float, 4> MultiplyLastColumn(const Matrix& m, const Matrix& n)
    {
        std::array<float, 4> r{};
        for (int i = 0; i < 4; i++)
        {
            double s = 0;
            for (int k = 0; k < 4; k++)
                s += double(m[i * 4 + k]) * double(n[k * 4 + 3]);
            r[i] = float(s);
        }
        return r;
    }

    // The translation (row 3, columns 0-2) of m * n: the world origin of clip * inverse(view-projection).
    inline std::array<float, 3> MultiplyTranslation(const Matrix& m, const Matrix& n)
    {
        std::array<float, 3> r{};
        for (int j = 0; j < 3; j++)
        {
            double s = 0;
            for (int k = 0; k < 4; k++)
                s += double(m[12 + k]) * double(n[k * 4 + j]);
            r[j] = float(s);
        }
        return r;
    }

    // The inverse by Gauss-Jordan elimination in double; false when singular.
    inline bool Inverse(const Matrix& m, Matrix& out)
    {
        double a[4][8];
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
            {
                a[i][j] = m[i * 4 + j];
                a[i][4 + j] = i == j ? 1.0 : 0.0;
            }
        for (int c = 0; c < 4; c++)
        {
            int p = c;
            for (int r = c + 1; r < 4; r++)
                if (std::fabs(a[r][c]) > std::fabs(a[p][c]))
                    p = r;
            if (std::fabs(a[p][c]) < 1e-12)
                return false;
            if (p != c)
                for (int j = 0; j < 8; j++)
                    std::swap(a[p][j], a[c][j]);
            const double inv = 1.0 / a[c][c];
            for (int j = 0; j < 8; j++)
                a[c][j] *= inv;
            for (int r = 0; r < 4; r++)
                if (r != c)
                {
                    const double f = a[r][c];
                    for (int j = 0; j < 8; j++)
                        a[r][j] -= f * a[c][j];
                }
        }
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                out[i * 4 + j] = float(a[i][4 + j]);
        return true;
    }

    // The matrix that takes a point of this picture, as (NDC x, NDC y, depth,
    // 1), to its place in the picture before.
    inline Matrix Reprojection(const Matrix& viewProjection, const Matrix& previousViewProjection)
    {
        Matrix inverse;
        if (!Inverse(viewProjection, inverse))
            return Identity();
        return Multiply(inverse, previousViewProjection);
    }

    struct Vehicle
    {
        uint32_t id = 0;  // its render object: the same vehicle in every picture
        Matrix world = Identity();
        float center[3] = { 0.0f, 0.0f, 0.5f };  // its box, in its own space (metres): see BoxFromWheels
        float half[3] = { 2.4f, 1.0f, 0.8f };
        // Its four wheel hubs in its own space (metres), as the game's car object gives them (z = 0 there),
        // and whether they were usable (a vehicle without wheels keeps defaults). See WheelAtCarHub.
        float wheels[4][3] = {};
        bool hasWheels = false;
        // The game's own anti-strobe roll cap for this car's wheels, radians per picture
        // (CarRenderConn::mMaxWheelRenderDeltaAngle): 360 build offset 0x3C8 of the render object,
        // written by CarRenderConn::OnLoaded (sub_824EA540, vtable slot 0x14) as
        // DEG2RAD(360/(2*spokes) - 1) from the rim part's spoke count (SPOKE_COUNT attribute, or the
        // ecar WheelSpokeCount attribute; the constructor's default is 17 deg), and read by
        // UpdateTires (sub_824E8D00 at 0x824E9034) to clamp the roll step. Game data: aftermarket
        // rims BBS (all styles, incl. LM) 3 spokes -> 59 deg; the other 35 styles 7 -> 24.71; 10
        // spokes 17 deg, 8: 21.5, 6: 29, 5: 35, 4: 44, 2: 89. Zero when not read; only values in
        // [kWheelCapMinRadians, kWheelCapMaxRadians] are used.
        float wheelCap = 0.0f;
        // The address blocks (guest physical, sorted (low, high) pairs) of the models of the parts the car is built
        // from (its CarRenderInfo's part table): a draw whose vertex buffers are in them is a part of this car, and
        // nothing else (scenery, props) has them. Null when the table was not found.
        std::shared_ptr<const std::vector<uint32_t>> buffers;
        // The car's highest-addressed solid: its list ends at a sentinel link (not a solid), so its block has
        // no known end and CarPartBuffers leaves it out of `buffers` (the arrest cutscene car's wheel solid
        // is this). Its block starts at tailLow (guest physical, masked); the cutscene car's wheel vertex
        // buffer sits at tailLow + 0x3CFC, so kTailSpan = 0x4000 covers it. Only a narrow address hint used
        // with the wheel-hub test below, never a general ownership range (a guessed 512 KiB range once
        // reached a neighbouring model: roadside barriers took a car's motion). Zero when there is no such solid.
        static constexpr uint32_t kTailSpan = 0x4000;
        uint32_t tailLow = 0;
        uint32_t tailLimit = 0;
        // True when the world came from the body's +52 matrix instead of the render cache (+816)
        // HFR blends: the in-between picture reuses the current step's pose (the helicopter), so
        // its split pictures share the step's motion by pictureStep instead of showing a full step
        // then a repeat.
        bool unblended = false;
    };

    // A render list entry is a vehicle placement only when its matrix is finite, has a rigid
    // (unit-ish, orthogonal) basis and is away from the origin. An object not yet placed, or a
    // non-car render list entry read with the car layout, can carry a zero/near-zero, tiny-scale
    // or wildly scaled basis at the origin; publishing it let the at-origin ownership rule claim
    // static scenery draws whose local matrix sits at the origin (road chunks) as its parts,
    // giving them vehicle vectors.
    inline bool VehicleWorldPlaced(const Matrix& world)
    {
        for (float v : world)
            if (!std::isfinite(v))
                return false;
        float rows[3][3], lengths[3];
        for (int a = 0; a < 3; a++)
        {
            rows[a][0] = world[a * 4];
            rows[a][1] = world[a * 4 + 1];
            rows[a][2] = world[a * 4 + 2];
            lengths[a] = std::hypot(rows[a][0], rows[a][1], rows[a][2]);
            if (!(lengths[a] > 0.25f && lengths[a] < 4.0f))
                return false;
        }
        for (int a = 0; a < 3; a++)
            for (int b = a + 1; b < 3; b++)
            {
                const float dot = rows[a][0] * rows[b][0] + rows[a][1] * rows[b][1] + rows[a][2] * rows[b][2];
                if (std::fabs(dot) > 0.25f * lengths[a] * lengths[b])
                    return false;
            }
        return std::hypot(world[12], world[13], world[14]) > 1.0f;
    }

    // A vehicle's box from its wheels (four positions, x along the vehicle,
    // y across, z about the hub's height, and the wheel radius): its length
    // is the wheels' span plus an overhang each end (a trailer's, whose
    // origin is its hitch, reaches the hitch), its width the track plus a
    // tyre, its height from the ground (a radius below the hub) a multiple
    // of the radius (a car's 4.5, a truck's 6). False for a vehicle without
    // wheels (a helicopter): the caller keeps the default box.
    inline bool BoxFromWheels(const float wheels[4][3], float radius, Vehicle& v)
    {
        float lo = 1e9f, hi = -1e9f, side = 0.0f;
        for (int i = 0; i < 4; i++)
        {
            lo = std::min(lo, wheels[i][0]);
            hi = std::max(hi, wheels[i][0]);
            side = std::max(side, std::fabs(wheels[i][1]));
        }
        if (!(hi - lo > 0.5f) || !(side > 0.3f) || !(radius > 0.1f) || radius > 1.5f || hi - lo > 20.0f)
            return false;
        constexpr float kOverhang = 0.85f;
        lo = std::min(lo - kOverhang, 0.0f);
        hi = std::max(hi + kOverhang, 0.0f);
        const float height = radius * (radius < 0.45f ? 4.5f : 6.0f);
        v.center[0] = (lo + hi) * 0.5f;
        v.half[0] = (hi - lo) * 0.5f;
        v.center[1] = 0.0f;
        v.half[1] = side + 0.12f;
        v.center[2] = (height - 2.0f * radius) * 0.5f;
        v.half[2] = height * 0.5f;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 3; j++)
                v.wheels[i][j] = wheels[i][j];
        v.hasWheels = true;
        return true;
    }

    // The size of a rigid motion's two parts: how far it turns (radians) and how far it goes.
    struct RigidSize
    {
        float turn = 0.0f;
        float way = 0.0f;
    };

    inline RigidSize SizeOfRigid(const Matrix& t)
    {
        // The sine from the matrix's skew part: the cosine alone can't tell a turn under 0.0005 from none.
        const double x = double(t[6]) - t[9], y = double(t[8]) - t[2], z = double(t[1]) - t[4];
        const double sine = 0.5 * std::sqrt(x * x + y * y + z * z), cosine = 0.5 * (double(t[0]) + t[5] + t[10] - 1.0);
        return { float(std::atan2(sine, cosine)), std::hypot(t[12], t[13], t[14]) };
    }

    // A rigid motion (row vectors: p' = p * R + t, as a view matrix step is) scaled to a fraction
    // of itself: the rotation's angle times `turn`, the translation times `way`. For the small
    // steps of a camera between pictures this is the motion of a fraction of the step.
    inline Matrix ScaleRigid(const Matrix& t, float turn, float way)
    {
        double r[3][3];
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                r[i][j] = t[j * 4 + i];  // the column-vector form of the rotation
        const double theta = SizeOfRigid(t).turn;
        double scaled[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
        if (theta > 1e-7 && theta < 3.0)
        {
            const double sn = std::sin(theta);
            const double a[3] = { (r[2][1] - r[1][2]) / (2.0 * sn), (r[0][2] - r[2][0]) / (2.0 * sn), (r[1][0] - r[0][1]) / (2.0 * sn) };
            const double th = theta * double(turn), cs = std::cos(th), ss = std::sin(th);
            const double cross[3][3] = { { 0, -a[2], a[1] }, { a[2], 0, -a[0] }, { -a[1], a[0], 0 } };
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++)
                    scaled[i][j] = (i == j ? cs : 0.0) + (1.0 - cs) * a[i] * a[j] + ss * cross[i][j];
        }
        Matrix out = Identity();
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                out[i * 4 + j] = float(scaled[j][i]);
        for (int k = 0; k < 3; k++)
            out[12 + k] = t[12 + k] * way;
        return out;
    }

    inline Matrix ScaleRigid(const Matrix& t, float s)
    {
        return ScaleRigid(t, s, s);
    }

    struct Entry
    {
        uint64_t picture = ~0ull;
        Matrix reprojection = Identity();
        Matrix viewProjection = Identity();
        bool cut = true;  // no picture before, or the camera jumped: nothing moved
        std::vector<Vehicle> vehicles;  // the vehicles' world matrices as this picture draws them
        uint64_t serial = 0;  // which publish made it (a picture may be published again)
        // The camera's step to the picture before as a fraction of its last few steps (the
        // pictures' steps are uneven: 0.0006, 0.0032, 0.0006 in one second of steady driving,
        // and a near object's vector follows them): the reprojection, and the view-projection of
        // the picture before it goes to.
        Matrix smoothedReprojection = Identity();
        Matrix smoothedPrevious = Identity();
        bool nitrous = false;  // the camera anchor's engaged nitrous, not the input button
        game::PauseMenuState pauseMenu;
        Matrix view = Identity();
        double worldStep = -1.0;  // the game's simulation step counter at this picture (-1: unknown)
        double publishTime = 0.0;  // steady_clock seconds when published (fallback for frozen cutscene steps)
        float carSpeed = -1.0f;  // the followed car's speed in m/s (-1: not known, no speed gate)
        float pictureStep = 0.0f;  // steps since the picture before when Smooth Motion splits a step (0: one picture a step)
    };

    inline std::mutex g_mutex;
    // Bumped under g_mutex by every publish: LookupPictures' fast path uses it to know that no
    // entry changed since its cache was refreshed.
    inline std::atomic<uint64_t> g_publishCount{ 0 };
    inline std::array<Entry, 16> g_entries;
    inline std::array<Entry, 16> g_secondEntries;
    inline std::atomic<uint64_t> g_guestPictures{ 0 };  // VdSwaps made by the guest
    inline std::atomic<bool> g_captureRequired{ false };
    constexpr size_t kViewCount = 2;

    inline std::array<Entry, 16>& Entries(size_t view)
    {
        return view == 0 ? g_entries : g_secondEntries;
    }

    // Guest render thread, from VdSwap: the picture that was being drawn is done.
    inline void NoteGuestSwap()
    {
        g_guestPictures.fetch_add(1, std::memory_order_relaxed);
    }

    // The simulation steps one picture covers. The game steps at 60 Hz and draws a picture for a
    // step, but it also skips rendering steps on its own: it raises its render skip (0x82A2CC08)
    // when a step's budget is missed, so the next picture covers every step skipped meanwhile (and
    // HFR draws extra pictures inside one step). Motion is per unit time, so every threshold below
    // is applied to one step's worth and scaled by what the picture covers: a picture spanning
    // three steps legitimately moves three times as far as one spanning one, and is not a cut.
    // A stall (a load) and a restarted counter (a race, a cutscene) have no interval to trust.
    inline float StepCount(double worldStep, double worldStepBefore)
    {
        if (worldStep < 0.0 || worldStepBefore < 0.0)
            return 1.0f;
        const double steps = worldStep - worldStepBefore;
        if (steps < 0.0 || steps > 8.0)
            return 1.0f;
        return std::max(float(steps), 0.5f);  // two pictures of one step: half a step each
    }

    // The simulation steps between two published pictures, for how far a car may move across them:
    // the raw counter difference, unlike StepCount trusted past eight steps (a slow cutscene picture
    // covered fifteen simulation steps, moving its camera and cars that many times as far), capped so
    // a stall cannot make any placement pass. A cutscene never advances the game's step counter
    // (s_step stays frozen, so the difference is 0 every picture), so when the counter does not
    // advance the wall-clock time between the two publishes scaled to 60 Hz is used instead (a 30 fps
    // picture covers 2 steps). The time fallback never goes below one step: publish timing jitter
    // measured 0.7 steps (11.7 ms) for a 60 fps picture and halved the limit under a car moving
    // 4.49 m at 0.4 deg. 1 when neither is known.
    inline float PictureSteps(double nowStep, double beforeStep, double nowTime = 0.0, double beforeTime = 0.0)
    {
        if (nowStep > beforeStep && beforeStep >= 0.0)
            return std::clamp(float(nowStep - beforeStep), 0.5f, 32.0f);
        if (nowTime > beforeTime && beforeTime > 0.0)
            return std::clamp(float((nowTime - beforeTime) * 60.0), 1.0f, 32.0f);
        return 1.0f;
    }

    // Guest render thread, after a view setup of the player's view: its view
    // and view-projection matrices. A jump of the camera since the last
    // picture (a cut) shows no motion. `worldStep`: the game's world step the
    // picture was set up for (game/hfr.cpp's stepper count; -1: unknown), which
    // tells how many simulation steps it covers (StepCount).
    inline void Publish(const Matrix& view, const Matrix& viewProjection, std::vector<Vehicle> vehicles, bool nitrous,
        game::PauseMenuState pauseMenu, size_t viewIndex = 0, double worldStep = -1.0, float carSpeed = -1.0f, float pictureStep = 0.0f)
    {
        if (viewIndex >= kViewCount)
            return;
        // The picture before is the last one's final view; a picture that sets
        // its view up more than once compares each with that same one.
        struct History
        {
            uint64_t picture;
            Matrix view, viewProjection;
            bool cut;
            RigidSize size;  // the camera's step over the picture: its turning and its way
            float steps;     // the simulation steps that step covers
            Matrix smoothed;  // the reprojection the blur uses, after the temporal blend
        };
        struct ViewHistory
        {
            Matrix current = Identity(), before = Identity(), currentView = Identity(), beforeView = Identity();
            bool haveCurrent = false, haveBefore = false;
            uint64_t lastPicture = ~0ull, historyPicture = ~0ull;
            double lastWorldStep = -1.0;
            float lastSteps = 1.0f;
            // The camera's recent step per simulation step (see the spike rule in Publish). Negative:
            // not known yet - the first picture of a new camera sets it.
            float typicalStep = -1.0f;
            std::vector<History> history;
        };
        static std::array<ViewHistory, kViewCount> histories;
        ViewHistory& state = histories[viewIndex];
        const uint64_t picture = g_guestPictures.load(std::memory_order_relaxed);
        float steps = 1.0f;
        if (picture != state.lastPicture)
        {
            // Smooth Motion's pictures cover a fraction of a world step (pictureStep, 0 when
            // unsplit); otherwise the world step counter gives the steps since the last picture.
            steps = pictureStep > 0.0f ? pictureStep : StepCount(worldStep, state.lastWorldStep);
            state.lastSteps = steps;
            state.lastWorldStep = worldStep;
            state.before = state.current;
            state.beforeView = state.currentView;
            state.haveBefore = state.haveCurrent && state.lastPicture + 1 == picture;
            state.lastPicture = picture;
        }
        else
            steps = state.lastSteps;
        state.current = viewProjection;
        state.currentView = view;
        state.haveCurrent = true;
        // The thresholds are for a picture of one step: one of more steps is further and further
        // turned before it is a cut.
        bool cut = !state.haveBefore || hfr::blend::ViewCut(state.beforeView.data(), view.data(), 8.0f * steps, 30.0f * steps);
        Matrix reprojection = cut ? Identity() : Reprojection(viewProjection, state.before);
        // A camera that jumps far further than it has been moving (the finish line's cut to
        // another camera, which moves under the 8 m / 30 degree test) is a cut too: its one
        // picture of "motion" would smear the whole screen. Compared per step, so that the
        // uneven intervals of a frame that skipped steps are not a jump.
        float step = 0.0f;
        if (!cut)
        {
            const float pw = 0.99f * reprojection[11] + reprojection[15];
            step = std::fabs(pw) > 1e-6f ? std::hypot((0.99f * reprojection[8] + reprojection[12]) / pw,
                (0.99f * reprojection[9] + reprojection[13]) / pw) : 0.0f;
            const float perStep = step / steps;
            // The baseline is the camera's own: while it is unknown (the first picture after a cut, whose
            // camera is a different one - a cutscene's next shot) this picture sets it and is not judged.
            if (state.typicalStep >= 0.0f && perStep > 0.05f && perStep > 10.0f * state.typicalStep)
            {
                cut = true;
                reprojection = Identity();
                step = 0.0f;
            }
            else
                state.typicalStep = state.typicalStep < 0.0f ? std::max(0.0005f, perStep) :
                    std::max(0.0005f, 0.9f * state.typicalStep + 0.1f * perStep);
        }
        // A cut is a camera change (or a jump the spike rule refused): the baseline belonged to the old
        // camera, and a camera that keeps moving faster than it ever did would be a spike on every
        // picture, never updating the baseline it is judged by - a cutscene shot that tracks at 1.5 m a
        // picture was cut for its whole length. The next picture of the new camera sets the baseline.
        if (cut)
            state.typicalStep = -1.0f;
        // The camera's step smoothed in size first: the previous view is the current one stepped
        // back by the last picture's own step, scaled to the average size of the last few pictures'
        // steps (not across a cut). The pictures' steps are uneven in size, so their sizes are
        // averaged here; the temporal blend after this then damps the picture-to-picture swing of
        // the motion itself.
        // Its turning and its way are sized apart: a car at a steady speed drives evenly while its
        // camera shakes. One size for both (how far the middle of the picture moves, which is nearly all
        // turning) handed the shake on to the driving, and the blur beside the road swung between
        // sharp and smeared several times a second.
        auto& history = state.history;
        if (picture != state.historyPicture)
        {
            history.push_back({});
            if (history.size() > 8)
                history.erase(history.begin());
            state.historyPicture = picture;
        }
        RigidSize size;
        Matrix cameraStep = Identity();
        if (Matrix inverseView; !cut && Inverse(view, inverseView))
        {
            cameraStep = Multiply(inverseView, state.beforeView);
            size = SizeOfRigid(cameraStep);
        }
        history.back() = { picture, view, viewProjection, cut, size, steps, Identity() };
        Matrix smoothedPrevious = cut ? viewProjection : state.before;
        Matrix smoothedReprojection = reprojection;
        constexpr int kSmoothPictures = 6;
        // Averaged per simulation step, so that a picture covering more steps than its neighbours
        // (a frame that skipped some) is not read as a change in the camera's speed.
        const RigidSize perStep = steps > 0.0f ? RigidSize{ size.turn / steps, size.way / steps } : size;
        if (!cut && (perStep.turn > 1e-7f || perStep.way > 1e-6f))
        {
            const int count = int(history.size());
            RigidSize sum = perStep;
            int n = 1;
            while (n < kSmoothPictures && count - 1 - n >= 0 && !history[count - 1 - n].cut &&
                history[count - 1 - n].picture + uint64_t(n) == picture)
            {
                const History& older = history[count - 1 - n];
                const float covered = older.steps > 0.0f ? older.steps : 1.0f;
                sum.turn += older.size.turn / covered;
                sum.way += older.size.way / covered;
                n++;
            }
            Matrix inverseBeforeView;
            if (n >= 2 && Inverse(state.beforeView, inverseBeforeView))
            {
                const auto scale = [n](float all, float own) { return own > 0.0f ? std::clamp(all / float(n) / own, 0.25f, 4.0f) : 1.0f; };
                const Matrix previousView = Multiply(view, ScaleRigid(cameraStep, scale(sum.turn, perStep.turn), scale(sum.way, perStep.way)));
                const Matrix projectionBefore = Multiply(inverseBeforeView, state.before);
                smoothedPrevious = Multiply(previousView, projectionBefore);
                smoothedReprojection = Reprojection(viewProjection, smoothedPrevious);
            }
        }
        else if (cut)
            smoothedReprojection = Identity();
        // The per-picture step (even size-normalised) still follows the game's camera shake, which
        // at low speed swings in direction and size from one picture to the next: the vectors and
        // the blur flicker in step with it. A short exponential average of the reprojection damps
        // the swing; a cut restarts it, so the first picture after one keeps its own full motion.
        // The weight of the current picture is 0.5.
        constexpr float s_smoothEma = 0.5f;
        const int count = int(history.size());
        if (!cut && count >= 2 && !history[count - 2].cut &&
            history[count - 2].picture + 1 == picture)
        {
            const Matrix& older = history[count - 2].smoothed;
            for (size_t k = 0; k < smoothedReprojection.size(); k++)
                smoothedReprojection[k] = s_smoothEma * smoothedReprojection[k] + (1.0f - s_smoothEma) * older[k];
        }
        history.back().smoothed = smoothedReprojection;
        std::lock_guard lock(g_mutex);
        static uint64_t s_serial = 0;
        auto& entries = Entries(viewIndex);
        Entry& entry = entries[picture % entries.size()];
        // The first player-view setup follows the guest's wait for the preceding render.
        // Later setups must not let a newer frontend event relabel this picture.
        if (entry.picture == picture)
            pauseMenu = entry.pauseMenu;
        const double publishTime = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        entry = { picture, reprojection, viewProjection, cut, std::move(vehicles), ++s_serial,
            smoothedReprojection, smoothedPrevious, nitrous, pauseMenu, view, worldStep, publishTime, carSpeed, pictureStep };
        g_publishCount.fetch_add(1, std::memory_order_release);
    }

    // Command processor: the reprojection of the picture whose draws are being run (picture = swaps run so far),
    // with the camera's step smoothed; the identity when none was recorded.
    inline Matrix LookupSmoothed(uint64_t picture)
    {
        std::lock_guard lock(g_mutex);
        const Entry& e = g_entries[picture % g_entries.size()];
        return e.picture == picture ? e.smoothedReprojection : Identity();
    }

    struct CameraMotion
    {
        Matrix reprojection = Identity();
        uint64_t serial = 0;
        bool cut = true;
    };

    // A raw camera snapshot without copying the vehicle list or inverting a matrix.
    inline bool LookupCameraMotion(uint64_t picture, CameraMotion& out, size_t viewIndex = 0)
    {
        out = {};
        if (viewIndex >= kViewCount)
            return false;
        std::lock_guard lock(g_mutex);
        const auto& entries = Entries(viewIndex);
        const Entry& e = entries[picture % entries.size()];
        if (e.picture != picture)
            return false;
        out = { e.reprojection, e.serial, e.cut };
        return true;
    }

    // The picture's record (false when none).
    inline bool LookupEntry(uint64_t picture, Entry& out)
    {
        std::lock_guard lock(g_mutex);
        const Entry& e = g_entries[picture % g_entries.size()];
        if (e.picture != picture)
            return false;
        out = e;
        return true;
    }

    inline bool LookupPauseMenu(uint64_t picture, game::PauseMenuState& out)
    {
        out = {};
        std::lock_guard lock(g_mutex);
        const Entry& entry = g_entries[picture % g_entries.size()];
        if (entry.picture != picture)
            return false;
        out = entry.pauseMenu;
        return true;
    }

    // The pixel shader constants the blur reads, from the slot of the
    // reprojection matrix (four slots), followed by the anchor's nitrous state.
    constexpr int kSlots = 5;
    struct BlurMotion
    {
        uint64_t picture = ~0ull;
        Matrix view = Identity();
        Matrix reprojection = Identity();
        bool nitrous = false;
        bool cut = true;
        game::PauseMenuState pauseMenu;
        float carSpeed = -1.0f;  // m/s; the blur's scenery gate starts at the game's own blur speed
    };

    inline bool LookupBlurMotion(uint64_t picture, BlurMotion& out, size_t viewIndex = 0)
    {
        out = {};
        if (viewIndex >= kViewCount)
            return false;
        std::lock_guard lock(g_mutex);
        const auto& entries = Entries(viewIndex);
        const Entry& entry = entries[picture % entries.size()];
        if (entry.picture != picture)
            return false;
        out = { picture, entry.view, entry.smoothedReprojection, entry.nitrous, entry.cut, entry.pauseMenu, entry.carSpeed };
        return true;
    }

    // Per view: reprojection matrix (slots 0..3), then slot 4: x nitrous, y split flag (set by the
    // renderer on the first view), z the followed car's speed in m/s (-1: unknown), w unused.
    inline void VelocityConstants(const BlurMotion& motion, float* out)
    {
        memcpy(out, motion.reprojection.data(), sizeof(Matrix));
        out[16] = motion.nitrous ? 1.0f : 0.0f;
        out[17] = 0.0f;
        out[18] = motion.carSpeed;
        out[19] = 0.0f;
    }

    inline void VelocityConstants(uint64_t picture, float* out)
    {
        std::lock_guard lock(g_mutex);
        const Entry& e = g_entries[picture % g_entries.size()];
        const bool found = e.picture == picture;
        const Matrix m = found ? e.smoothedReprojection : Identity();
        memcpy(out, m.data(), sizeof(Matrix));
        out[16] = found && e.nitrous ? 1.0f : 0.0f;
        out[17] = 0.0f;
        out[18] = found ? e.carSpeed : -1.0f;
        out[19] = 0.0f;
    }

    struct VehicleTransform
    {
        Matrix inverseWorld;
        float axisLengths[3];
        bool valid;
    };

    struct PictureSnapshot
    {
        Entry entry;
        Matrix inverseViewProjection = Identity();
        bool valid = false;
        std::vector<VehicleTransform> vehicles;
        // The union of every listed vehicle's part-table ranges (Vehicle::buffers), as sorted, merged
        // (low, high) pairs: the buffers any listed car owns. Built with the snapshot (MergeOwnedRanges),
        // so AnyCarOwnsDraw asks one range table instead of every car's.
        std::vector<uint32_t> owned;
    };

    struct PictureCache
    {
        std::array<PictureSnapshot, 16> pictures;
        size_t viewIndex = 0;
        uint64_t frame = ~0ull;   // the LookupPictures frame the cache was last refreshed for
        uint64_t publish = ~0ull;  // g_publishCount seen when it was refreshed

        const PictureSnapshot* Find(uint64_t picture) const
        {
            if (picture == ~0ull)
                return nullptr;
            const PictureSnapshot& p = pictures[picture % pictures.size()];
            return p.entry.picture == picture ? &p : nullptr;
        }
    };

    // Fills a snapshot's `owned` from its vehicles' part tables: every range of every listed car,
    // sorted by address and merged (overlapping or touching ranges become one).
    inline void MergeOwnedRanges(PictureSnapshot& p)
    {
        p.owned.clear();
        std::vector<uint64_t> all;
        for (const Vehicle& v : p.entry.vehicles)
        {
            if (!v.buffers)
                continue;
            const std::vector<uint32_t>& r = *v.buffers;
            for (size_t k = 0; k + 1 < r.size(); k += 2)
                if (r[k] < r[k + 1])
                    all.push_back((uint64_t(r[k]) << 32) | r[k + 1]);
        }
        std::sort(all.begin(), all.end());
        for (const uint64_t range : all)
        {
            const uint32_t low = uint32_t(range >> 32), high = uint32_t(range);
            if (!p.owned.empty() && low <= p.owned.back())
                p.owned.back() = std::max(p.owned.back(), high);
            else
            {
                p.owned.push_back(low);
                p.owned.push_back(high);
            }
        }
    }

    // Command processor only: take one coherent snapshot for a draw, copying only pictures
    // republished since the last draw. Inverses and axis lengths are computed once per serial,
    // outside the guest's lock; ownership and part matching use this same snapshot throughout.
    inline const PictureCache& LookupPictures(uint64_t frame, size_t viewIndex = 0)
    {
        if (viewIndex >= kViewCount)
            viewIndex = 0;
        static std::array<PictureCache, kViewCount> caches;
        PictureCache& cache = caches[viewIndex];
        // The cache is refreshed for one frame at a time: while the same frame is drawn and
        // nothing has been published since (g_publishCount, bumped under g_mutex by every
        // Publish), the loop below would find every entry already current. Skip the lock and the
        // scan. The count is read before locking: a publish racing with the refresh makes the
        // stamp older than the entries, so the next call refreshes again (never stale).
        const uint64_t publish = g_publishCount.load(std::memory_order_acquire);
        if (cache.frame == frame && cache.publish == publish)
            return cache;
        cache.viewIndex = viewIndex;
        PictureSnapshot* changed[6];
        size_t changedCount = 0;
        {
            std::lock_guard lock(g_mutex);
            for (const int offset : { 0, -1, 1, -2, 2, 3 })
            {
                if (int64_t(frame) + offset < 0)
                    continue;
                const uint64_t picture = frame + offset;
                const auto& entries = Entries(viewIndex);
                const Entry& e = entries[picture % entries.size()];
                PictureSnapshot& p = cache.pictures[picture % cache.pictures.size()];
                if (e.picture != picture)
                {
                    p.entry.picture = ~0ull;
                    p.valid = false;
                    p.owned.clear();
                }
                else if (p.entry.picture != picture || p.entry.serial != e.serial)
                {
                    p.entry = e;
                    changed[changedCount++] = &p;
                }
            }
        }
        for (size_t i = 0; i < changedCount; i++)
        {
            PictureSnapshot& p = *changed[i];
            p.valid = Inverse(p.entry.viewProjection, p.inverseViewProjection);
            p.vehicles.resize(p.entry.vehicles.size());
            for (size_t j = 0; j < p.vehicles.size(); j++)
            {
                const Matrix& world = p.entry.vehicles[j].world;
                VehicleTransform& v = p.vehicles[j];
                v.valid = !p.entry.cut && Inverse(world, v.inverseWorld);
                for (int a = 0; a < 3; a++)
                    v.axisLengths[a] = std::max(std::hypot(world[a * 4], world[a * 4 + 1], world[a * 4 + 2]), 1e-4f);
            }
            MergeOwnedRanges(p);
        }
        cache.frame = frame;
        cache.publish = publish;
        return cache;
    }

    // Motion by what a draw draws (command processor only). The vertex shaders
    // of the world's objects hold the draw's world * view-projection as columns
    // in c0-c3 ("clip"). The draw of the same mesh (its vertex streams, index
    // range and vertex shader: the caller's `mesh` key) in the picture before
    // has its own, and
    //     inverse(clip_now) * clip_before
    // takes a pixel, as (NDC x, NDC y, depth, 1), through the mesh's own space
    // to where it was: the object's motion and the camera's together, exact,
    // for a vehicle, a wheel turning on it, or a car in traffic, with no need
    // to know which object it is. Of a mesh drawn more than once (a mirror's
    // view, two cars of a model) the earlier draw nearest in the world is the
    // one. A draw that moves with the camera alone is static: the blur pass's
    // own camera reprojection covers it.
    enum class DrawMotion { NotClip, NoPrevious, Static, Moving };

    // ---- Smackables: the dynamic world props (barrels, fences, lightposts) ----
    //
    // Each is a persistent SmackableRenderConn owning a WorldModel. Its render goes through
    // eView::Render(model, matrix) and queues a per-picture scratch matrix; the sorted playback later
    // carries that record into the draw's PM4 packets. game/hfr.cpp follows the chain on the guest
    // render thread (SmackableRenderConn's constructor/attach/destructor, RenderNode's hierarchy node,
    // WorldModel::RenderModel, the queued model render and the sorted playback) and brackets the draw's
    // packets with PM4 NOP metadata packets (Encode/Write) holding the object's creation generation,
    // hierarchy node, mesh, view, index span and queued world matrix. The command processor decodes
    // them into g_smackableScope; the renderer matches a draw against the scope and calls
    // NoteSmackableDraw. The identity is the object itself (generation + node + mesh + view + shader +
    // index span), never proximity to a car or to another copy of the same mesh: a row of identical
    // fence sections keeps one history per section.
    inline uint32_t IndexPhysicalAddress(uint32_t address)
    {
        // D3D's index resource address conversion (sub_82593A58), including the E/F segment bias.
        return (address & 0x1FFFFFFF) + (((address >> 20) + 0x200) & 0x1000);
    }

    struct SmackableScope
    {
        uint64_t generation = 0, picture = 0;
        uint32_t node = ~0u, mesh = 0, view = 0, indices = 0, count = 0, blendMatrices = 0;
        Matrix world = Identity();
    };

    constexpr uint32_t kSmackablePacketMagic = 0x53424D56;  // 'SBMV', in a PM4 NOP
    constexpr size_t kSmackablePayloadWords = 28;
    using SmackablePacket = std::array<uint32_t, kSmackablePayloadWords + 1>;  // the header, then the payload
    static_assert(sizeof(SmackablePacket) < 160);

    // Appends a packet to the guest's D3D command buffer at `device` (+0: the write cursor, +4: the
    // command limit, +8: D3D's soft flush trigger, 160 bytes below the limit). Past the trigger the
    // game's own reserve helper (`flush`) gets the next segment; the packet is only written when it
    // fits before the real limit at +4. False when there is no valid command space (full or bad
    // cursor): the caller skips this prop's vectors and the game keeps running (a throw here would
    // terminate the process from the guest-thread hook).
    template<class Load, class Store, class Flush>
    inline bool WriteSmackablePacket(uint32_t device, const SmackablePacket& packet,
        const Load& load, const Store& store, const Flush& flush)
    {
        uint32_t cursor = load(device);
        // D3D's +8 flush trigger leaves 160 bytes of packet headroom before the +4 limit.
        if (cursor > load(device + 8))
        {
            flush();
            cursor = load(device);
        }
        const uint32_t limit = load(device + 4);
        if (!cursor || (cursor & 3) || uint64_t(cursor) + sizeof(packet) >= limit)
        {
            static std::atomic<uint32_t> failures{ 0 };
            const uint32_t seen = failures.fetch_add(1, std::memory_order_relaxed);
            if (seen < 4)
                fprintf(stderr, "[smackgpu] no command space for metadata: device %08X cursor %08X trigger %08X limit %08X packet %zu bytes; prop vectors skipped\n",
                    device, cursor, load(device + 8), limit, sizeof(packet));
            return false;
        }
        for (const uint32_t word : packet)
        {
            cursor += 4;
            store(cursor, word);
        }
        store(device, cursor);
        return true;
    }

    inline SmackablePacket EncodeSmackableScope(const SmackableScope& scope)
    {
        SmackablePacket words = {
            (3u << 30) | (uint32_t(kSmackablePayloadWords - 1) << 16) | (0x10u << 8),  // a PM4 type 3 NOP, 28 words
            kSmackablePacketMagic, 1, uint32_t(scope.generation >> 32), uint32_t(scope.generation),
            uint32_t(scope.picture >> 32), uint32_t(scope.picture), scope.node, scope.mesh, scope.view,
            scope.indices, scope.count, scope.blendMatrices
        };
        for (size_t i = 0; i < scope.world.size(); ++i)
            words[13 + i] = std::bit_cast<uint32_t>(scope.world[i]);
        return words;
    }

    inline bool DecodeSmackableScope(std::span<const uint32_t> words, SmackableScope& scope)
    {
        scope = {};
        if (words.size() != kSmackablePayloadWords || words[0] != kSmackablePacketMagic || words[1] != 1)
            return false;
        scope.generation = (uint64_t(words[2]) << 32) | words[3];
        scope.picture = (uint64_t(words[4]) << 32) | words[5];
        scope.node = words[6];
        scope.mesh = words[7];
        scope.view = words[8];
        scope.indices = words[9];
        scope.count = words[10];
        scope.blendMatrices = words[11];
        for (size_t i = 0; i < scope.world.size(); ++i)
            scope.world[i] = std::bit_cast<float>(words[12 + i]);
        return !scope.generation || (scope.mesh && scope.view && scope.count && !(scope.indices & 1) &&
            uint64_t(scope.indices) + uint64_t(scope.count) * 2 <= 0x20000000ull &&
            std::all_of(scope.world.begin(), scope.world.end(), [](float v) { return std::isfinite(v); }));
    }

    // Command-processor state only: the begin/end packets, not guest thread state, delimit ownership.
    inline SmackableScope g_smackableScope;
    // Set by the guest thread when a scope's closing packet could not be written (no command space):
    // the scope open in the command processor must then not match any draw (it cannot be closed by a
    // packet). Cleared at the next picture swap, which also clears the scope.
    inline std::atomic<bool> g_smackableScopeTainted{ false };
    inline void NoteSmackableScopeTainted()
    {
        g_smackableScopeTainted.store(true, std::memory_order_release);
    }

    inline void SetSmackableScope(const SmackableScope& scope)
    {
        g_smackableScope = scope;
    }

    inline void ClearSmackableScope()
    {
        g_smackableScope = {};
        g_smackableScopeTainted.store(false, std::memory_order_relaxed);
    }

    inline bool SmackableScopeMatches(uint64_t picture, uint32_t indices, uint32_t count)
    {
        const auto& scope = g_smackableScope;
        if (!scope.generation || g_smackableScopeTainted.load(std::memory_order_acquire))
            return false;
        if (scope.picture != picture)
            return false;
        if (!count || indices < scope.indices || ((indices - scope.indices) & 1) ||
            uint64_t(indices) + uint64_t(count) * 2 > uint64_t(scope.indices) + uint64_t(scope.count) * 2)
            return false;
        return true;
    }

    struct SmackableHistory
    {
        uint64_t picture = ~0ull;
        Matrix clip{}, inverseClip{}, world{}, previousClip{}, previousWorld{};
        bool valid = false, previousValid = false;
        // Smooth Motion draws a step's in-between picture and its real picture from the same object
        // world matrix (smackables are not blended): the step is measured on the in-between picture
        // and repeated on the real one. Keep the measured full-step motion so both pictures get
        // their share (pictureStep) instead of alternating a full vector and the camera fallback.
        Matrix hfrStep = Identity();
        uint64_t hfrStepPicture = ~0ull;
        uint8_t hfrRepeated = 0;
        bool hfrStepValid = false;
    };
    inline std::map<std::array<uint64_t, 7>, SmackableHistory> g_smackableHistory;
    inline uint64_t g_smackableHistoryPicture = ~0ull;

    // The draw's motion from the object's clip matrix (its queued world matrix times the picture's
    // view-projection) in this picture and the one before: inverse(clip_now) * clip_before. A prop whose
    // world matrix did not change is stationary (the blur pass's camera reprojection covers it); one
    // seen for the first time, not drawn in the picture before (a gap), invalid, skinned, or under a
    // camera cut has no history to compare with and keeps the camera's motion.
    inline DrawMotion NoteSmackableDrawImpl(uint64_t picture, uint64_t shader, uint32_t indices, uint32_t count,
        const Matrix& clip, Matrix& reprojection, const PictureCache& pictures);

    inline DrawMotion NoteSmackableDraw(uint64_t picture, uint64_t shader, uint32_t indices, uint32_t count,
        const Matrix& clip, Matrix& reprojection, const PictureCache& pictures)
    {
        try
        {
            return NoteSmackableDrawImpl(picture, shader, indices, count, clip, reprojection, pictures);
        }
        catch (const std::exception&)
        {
            return DrawMotion::NoPrevious;
        }
    }

    inline DrawMotion NoteSmackableDrawImpl(uint64_t picture, uint64_t shader, uint32_t indices, uint32_t count,
        const Matrix& clip, Matrix& reprojection, const PictureCache& pictures)
    {
        const auto& scope = g_smackableScope;
        if (!SmackableScopeMatches(picture, indices, count) || scope.blendMatrices)
            return DrawMotion::NoPrevious;
        if (g_smackableHistoryPicture != picture)
        {
            std::erase_if(g_smackableHistory, [&](const auto& entry) {
                return entry.second.picture > picture || picture - entry.second.picture > 2;
            });
            g_smackableHistoryPicture = picture;
        }
        const std::array<uint64_t, 7> key = { scope.generation, scope.node, scope.mesh, scope.view, shader, indices, count };
        auto& history = g_smackableHistory[key];
        if (history.picture != picture)
        {
            history.previousValid = history.valid && history.picture != ~0ull && history.picture + 1 == picture;
            history.previousClip = history.clip;
            history.previousWorld = history.world;
            history.clip = clip;
            history.world = scope.world;
            history.picture = picture;
            history.valid = std::all_of(clip.begin(), clip.end(), [](float v) { return std::isfinite(v); }) &&
                Inverse(clip, history.inverseClip);
            if (!history.previousValid)
            {
                history.hfrStepValid = false;
                history.hfrRepeated = 0;
                history.hfrStepPicture = ~0ull;
            }
        }
        else if (history.clip != clip || history.world != scope.world)
            history.valid = false;  // ambiguous repeated instance: never guess which transform belongs here
        if (!history.valid)
            return DrawMotion::NoPrevious;
        const PictureSnapshot* camera = pictures.Find(picture);
        if (!history.previousValid || !camera || camera->entry.cut)
            return DrawMotion::NoPrevious;
        const bool worldChanged = history.world != history.previousWorld;
        const float pictureStep = camera->entry.pictureStep;
        if (pictureStep > 0.0f)
        {
            if (history.hfrStepPicture != picture)
            {
                history.hfrStepPicture = picture;
                if (worldChanged)
                {
                    Matrix inverseWorld;
                    if (!Inverse(history.world, inverseWorld))
                        return DrawMotion::NoPrevious;
                    history.hfrStep = Multiply(inverseWorld, history.previousWorld);
                    if (!std::all_of(history.hfrStep.begin(), history.hfrStep.end(), [](float v) { return std::isfinite(v); }))
                        return DrawMotion::NoPrevious;
                    history.hfrStepValid = true;
                    history.hfrRepeated = 0;
                }
                else if (history.hfrStepValid && history.hfrRepeated == 0)
                    history.hfrRepeated = 1;  // the real picture repeating the in-between picture's pose
                else
                {
                    history.hfrStepValid = false;
                    history.hfrRepeated = 2;
                }
            }
            if (!history.hfrStepValid)
                return DrawMotion::Static;
            Matrix inversePreviousWorld;
            if (!Inverse(history.previousWorld, inversePreviousWorld))
                return DrawMotion::NoPrevious;
            const Matrix viewProjectionBefore = Multiply(inversePreviousWorld, history.previousClip);
            const Matrix partialWorld = Multiply(history.world, ScaleRigid(history.hfrStep, pictureStep));
            reprojection = Multiply(history.inverseClip, Multiply(partialWorld, viewProjectionBefore));
        }
        else
        {
            history.hfrStepValid = false;
            history.hfrRepeated = 0;
            if (!worldChanged)
                return DrawMotion::Static;
            reprojection = Multiply(history.inverseClip, history.previousClip);
        }
        if (!std::all_of(reprojection.begin(), reprojection.end(), [](float v) { return std::isfinite(v); }))
            return DrawMotion::NoPrevious;
        return DrawMotion::Moving;
    }

    // A listed car's draws in the car's own space. A draw's clip is its model matrix times the
    // view-projection: clip = L * R * VP, R the car's matrix of the list (exact: the car's body
    // draws hold it, L the identity) and L the part's own (a wheel's, a mirror's, the body's).
    // L is what the draw puts on the car, so the part is found again in the picture before by
    // L alone (a car's metres of motion are not in it), and the part's place in the picture
    // before is exactly L(before) * R(before) * VP(before). No guessing from world positions.
    struct LocalPart
    {
        uint64_t key;
        Matrix l;
        float world[3] = {}, carPosition[3] = {};  // the part's origin and its car's, in the world
        // Wheel spin filter (see kWheelSpinAlpha): the filtered step used for this wheel's vector, the
        // measured step it came from, and whether the state is real (a matched previous wheel).
        float wheelSpin = 0.0f;
        float wheelRawSpin = 0.0f;
        float wheelRate = 0.0f;  // filtered wheel rotation per simulation step (Smooth Motion splits it)
        uint64_t wheelSpinFrame = ~0ull;
        bool wheelSpinValid = false;
        // Consecutive pictures whose measured step was ~0 while the car stood still (a burnout's
        // slip stall, see kWheelStallHoldPictures); 0 after any real step.
        uint8_t wheelZeroSteps = 0;
        // An owned wheel-shaped draw of its car, even when its match was refused this picture; a rim
        // LOD key switch carries from such a part's place (fresh step) as well as from a matched wheel.
        bool wheelDraw = false;
    };
    struct LocalCar
    {
        uint64_t frame = ~0ull;
        std::vector<LocalPart> now, before;
        // Last pose of parts that were drawn in the picture before `before` but not in `before` (up to 64).
        std::vector<LocalPart> earlier;
        // Smooth Motion split for an unblended vehicle (Vehicle::unblended): the in-between picture
        // measures the full step, the real picture repeats the pose. Keep the full-step car motion
        // so both get their pictureStep share instead of alternating full and zero motion.
        Matrix hfrStep = Identity();
        uint64_t hfrStepPicture = ~0ull;
        uint8_t hfrRepeated = 0;
        bool hfrStepValid = false;
    };
    inline std::array<std::unordered_map<uint32_t, LocalCar>, kViewCount> g_localCars;
    // Moves a car's local draws to the next picture: `before` becomes the picture just drawn (`now`), parts
    // of the picture before that which were not drawn in `now` move to `earlier`, and `earlier` drops parts
    // that were drawn again. Consecutive pictures only; a gap clears the history.
    inline void AdvanceLocalCar(LocalCar& car, uint64_t frame)
    {
        if (car.frame == frame)
            return;
        if (car.frame + 1 == frame)
        {
            auto samePart = [](const LocalPart& a, const LocalPart& b) {
                return a.key == b.key && std::hypot(a.l[12] - b.l[12], a.l[13] - b.l[13], a.l[14] - b.l[14]) < 0.03f;
            };
            for (auto it = car.earlier.begin(); it != car.earlier.end();)
            {
                bool redrawn = false;
                for (const LocalPart& q : car.now)
                    if (samePart(*it, q))
                    {
                        redrawn = true;
                        break;
                    }
                it = redrawn ? car.earlier.erase(it) : it + 1;
            }
            for (const LocalPart& p : car.before)
            {
                bool drawn = false, known = false;
                for (const LocalPart& q : car.now)
                    if (samePart(p, q))
                    {
                        drawn = true;
                        break;
                    }
                if (!drawn)
                    for (const LocalPart& e : car.earlier)
                        if (samePart(p, e))
                        {
                            known = true;
                            break;
                        }
                if (drawn || known)
                    continue;
                if (car.earlier.size() >= 64)
                    car.earlier.erase(car.earlier.begin());
                car.earlier.push_back(p);
            }
            car.before.swap(car.now);
        }
        else
        {
            car.before.clear();
            car.earlier.clear();
            car.hfrStepValid = false;
            car.hfrRepeated = 0;
            car.hfrStepPicture = ~0ull;
        }
        car.now.clear();
        if (car.now.capacity() < 64)
            car.now.reserve(64);
        car.frame = frame;
    }
    // Set by the caller for a vertex shader that also draws scenery (trees, smackables, props): its draws
    // only belong to a car when the car's part-table buffers own them; no origin exception either.
    inline bool g_strictOwnership = false;
    // The vertex buffers of the draw being noted (guest physical, masked), set by the caller: a car whose part
    // table is known only owns the draws that use one of its buffers.
    inline uint32_t g_drawBuffers[10];
    inline int g_drawBufferCount = 0;
    // (low, high) pairs of address blocks, sorted and not overlapping: the last range that starts at or
    // before the address is the only one that can hold it.
    inline bool InRanges(const std::vector<uint32_t>& r, uint32_t addr)
    {
        size_t lo = 0, hi = r.size() / 2;
        while (lo < hi)
        {
            const size_t mid = (lo + hi) / 2;
            if (r[mid * 2] <= addr)
                lo = mid + 1;
            else
                hi = mid;
        }
        return lo && addr < r[(lo - 1) * 2 + 1];
    }
    inline bool AnyDrawBufferInRanges(const std::vector<uint32_t>& r)
    {
        for (int i = 0; i < g_drawBufferCount; i++)
            if (InRanges(r, g_drawBuffers[i]))
                return true;
        return false;
    }
    // 1: the car's table is known and the draw uses one of its buffers; 0: known and it does not; -1: no table.
    // The table is (low, high) pairs of the blocks the car's solids occupy, sorted and not overlapping.
    inline int CarOwnsDraw(const Vehicle& v)
    {
        if (!v.buffers || v.buffers->empty())
            return -1;
        return AnyDrawBufferInRanges(*v.buffers) ? 1 : 0;
    }

    // A car's step between two pictures, as the list's own matrices give it: the car's rigid motion, so
    // its translation and its turn are read in metres and degrees rather than guessed from where they
    // land in the picture. A car at road speed covers about a metre a simulation step (200 km/h at
    // 60 Hz) and turns by a few degrees; a step beyond these bounds (times the simulation steps the two
    // pictures are apart) is not the car moving (the script placed it, it was teleported, the object was
    // reused) and the part's place in the picture before then says nothing about where the part is now.
    //
    // This replaced a test on the reprojection's displacement at a picture corner, limited to 1 NDC. A
    // corner is a point 1 m in front of the camera, so a car driving while the camera stands still
    // swings it by metres: the two driving cars of the opening career cutscene's sixth shot covered
    // 0.9 m a picture against a slow camera and scored 1.0-9.3 NDC, were refused on most pictures and
    // so flickered between their own vector and the camera's, recovering only in the next shot (the
    // 318 m step of a car the script placed showed what the test is actually for).
    //
    // The step is read from the two listed matrices themselves: the difference of their world positions
    // for the translation, the angle between their 3x3 blocks (a normalised Frobenius inner product, so
    // any scale cancels) for the turn. The translation of inverse(now) * before is not the car's step:
    // it is where the world origin went, so a car turning about its own origin at ~1000 m from it also
    // swings a lever arm the size of its position (0.8 degrees of yaw read 15 m) and every turning car
    // was refused.
    inline bool PlausibleCarStep(const Matrix& now, const Matrix& before, float steps, float& metres, float& degrees)
    {
        // Per simulation step (~360 m/s and 3600 deg/s at 60 Hz), scaled by the steps between the two
        // pictures, so a slow picture of fifteen steps is allowed fifteen steps of motion. 6 m and 60 deg
        // per picture was refusing a car at road speed (0.7 m a step) crossing a fifteen-step picture at
        // 10 m a picture, and would refuse any car in a 30 fps or hitchy picture past its first steps.
        constexpr float kMaxMetres = 6.0f;
        constexpr float kMaxDegrees = 60.0f;
        const float maxMetres = kMaxMetres * steps;
        const float maxDegrees = kMaxDegrees * steps;
        metres = std::hypot(now[12] - before[12], now[13] - before[13], now[14] - before[14]);
        double dot = 0.0, normNow = 0.0, normBefore = 0.0;
        bool finite = std::isfinite(metres);
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
            {
                const float a = now[r * 4 + c], b = before[r * 4 + c];
                finite = finite && std::isfinite(a) && std::isfinite(b);
                dot += double(a) * double(b);
                normNow += double(a) * double(a);
                normBefore += double(b) * double(b);
            }
        const double norm = std::sqrt(normNow * normBefore);
        const double trace = norm > 1e-12 ? dot / norm : 1.0;  // trace of the relative rotation / 3
        degrees = float(std::acos(std::clamp((3.0 * trace - 1.0) * 0.5, -1.0, 1.0)) * 57.29577951308232);
        return finite && std::isfinite(degrees) && metres <= maxMetres && degrees <= maxDegrees;
    }

    // A wheel hub's place in the car's own space (front/rear ~1.3 m, left/right ~0.8 m, low): the
    // geometry that tells a wheel draw from the rest of the car (at the origin), a prop or a tree.
    inline bool WheelLikeHub(const Matrix& l)
    {
        return std::fabs(l[12]) > 0.4f && std::fabs(l[12]) < 3.2f && std::fabs(l[13]) > 0.25f && std::fabs(l[13]) < 1.6f &&
            l[14] > -1.0f && l[14] < 1.5f;
    }

    // A rotation about the car's lateral (Y) axis, row vectors (v * RotationY(a) * T): the way the game
    // turns a wheel's local matrix (CarRenderConn::UpdateTires: rotateY(mRoll) * rotateZ(steer) * T).
    inline Matrix RotationY(float radians)
    {
        const float c = std::cos(radians), s = std::sin(radians);
        Matrix m = Identity();
        m[0] = c;
        m[2] = -s;
        m[8] = s;
        m[10] = c;
        return m;
    }

    // The signed Y rotation that takes b to a (row vectors: a = RotationY(angle) * b), in radians. The
    // 3x3 blocks only: D = Ra * Rb^T is Ry(angle) when b and a differ by a roll about Y.
    inline float RotationYRadiansBetween(const Matrix& a, const Matrix& b)
    {
        double d[3][3];
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
            {
                double s = 0.0;
                for (int k = 0; k < 3; k++)
                    s += double(a[i * 4 + k]) * double(b[j * 4 + k]);
                d[i][j] = s;
            }
        return float(std::atan2(d[2][0] - d[0][2], d[0][0] + d[2][2]));
    }

    // The rotation angle between two matrices' 3x3 blocks (normalised Frobenius inner product, any scale
    // cancels), in degrees.
    inline float RotationDegreesBetween(const Matrix& a, const Matrix& b)
    {
        double dot = 0.0, na = 0.0, nb = 0.0;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
            {
                const double x = a[r * 4 + c], y = b[r * 4 + c];
                dot += x * y;
                na += x * x;
                nb += y * y;
            }
        const double norm = std::sqrt(na * nb);
        const double cosine = norm > 1e-12 ? std::clamp(dot / norm, -1.0, 1.0) : 1.0;
        return float(std::acos(std::clamp((3.0 * cosine - 1.0) * 0.5, -1.0, 1.0)) * 57.29577951308232);
    }

    // True when a draw's place on the car (the origin of its local matrix, in the car's space) is one of
    // the car's own four wheels. The car object gives the wheel positions with z = 0 (traffic
    // (1.55, +/-1.05, 0.00)), while a wheel's local matrix origin is at its hub below that (z -0.4..-0.7):
    // compare x/y (within 0.2 m; observed 0.02-0.04 m) and require the draw below the wheel position
    // (dz -1.0..+0.1), so a roof or body part above a wheel is not taken for it.
    inline bool WheelAtCarHub(const Vehicle& v, const Matrix& l)
    {
        if (!v.hasWheels)
            return false;
        for (int i = 0; i < 4; i++)
        {
            const float dz = l[14] - v.wheels[i][2];
            if (std::hypot(l[12] - v.wheels[i][0], l[13] - v.wheels[i][1]) < 0.2f && dz > -1.0f && dz < 0.1f)
                return true;
        }
        return false;
    }

    // True when one of the draw's vertex buffers lies in the car's unbounded tail solid block (see
    // Vehicle::tailLow). This address evidence is required together with the wheel-hub test below, so a
    // prop or smackable (vertices in some other model's block) can never be claimed by it.
    inline bool DrawInTailBlock(const Vehicle& v)
    {
        if (!v.tailLow || !v.tailLimit)
            return false;
        for (int i = 0; i < g_drawBufferCount; i++)
            if (g_drawBuffers[i] >= v.tailLow && g_drawBuffers[i] < v.tailLimit)
                return true;
        return false;
    }

    // A wheel's vector carries its roll between pictures (its local matrix's rotation about the car's
    // lateral axis). The rendered spin of the AI cars is erratic at crawling speed: their wheelspin
    // physics switches on and off with the throttle every few pictures, so the spin flips between the
    // anti-strobe cap (~17 deg) and the rolling step (2-9 deg) and the wheel's vector flickers with it.
    // Average the step over pictures: alpha = weight of the new picture (0.25: a ~4-picture time
    // constant). A step of 0 (brake lock, stop), a direction reversal or a picture gap is taken as is
    // and restarts the average. A matched candidate that turns further than a wheel can between pictures
    // is not the same part at all: it is refused before this filter (see kMaxWheelMatchDegrees).
    inline constexpr float kWheelSpinAlpha = 0.25f;
    inline constexpr float kMaxWheelSpinRadians = 70.0f * 3.14159265f / 180.0f;  // backstop above kMaxWheelCapDegrees
    inline constexpr float kMinWheelSpinRadians = 0.5f * 3.14159265f / 180.0f;
    // A car standing still (its world origin moves less than this between pictures, 3 m/s at 60 Hz)
    // cannot have a brake-locked wheel roll: a ~0 step there is a slip stall of the game's rendered
    // roll, held for up to this many ~0 pictures, then decayed by (1 - alpha) per picture.
    inline constexpr uint8_t kWheelStallHoldPictures = 4;
    inline constexpr float kWheelRestStepMetres = 0.05f;
    // A matched previous part that turns more than this between pictures is not the same part. A
    // wheel's anti-strobe cap is 360/(2*spokes) - 1 deg/picture, from 17 deg (10 spokes) to 44 deg
    // (4 spokes). Observed on the self-matched wheel rows of the 2026-12-22 16:04 run (33,083 rows):
    // vector rotation <= 22.11 deg, signed Y step <= 24.92 deg -- but those were the 8-spoke player
    // (cap 21.5 deg) and 10-spoke traffic (17 deg) rims only. A part that shares a wheel's mesh key
    // but sits 0.10 m inboard (brake/caliper, almost static) that reappears and has no `earlier` pose
    // (first sighting) matched the wheel with a Y step of 43.3, 59.9, 84.5, 90.9, 158.7, 165.7 deg in
    // the runs (22.98 deg once, the one overlap), always nearL 0.087-0.100 m (the wheel). 30 deg sits
    // in the genuine gap of those rims and stays the limit for a candidate that is not at the same
    // hub; the same threshold applies to the rotation and to the signed Y step.
    inline constexpr float kMaxWheelMatchDegrees = 30.0f;
    // A wheel's hub only hops between pictures (suspension compression, tyre slip); it does not move
    // laterally on its car. The inboard part sits ~0.10 m further in (|y| 0.95-0.97 against the
    // wheel's ~0.85). A candidate within this lateral distance of the draw's hub is the same hub.
    inline constexpr float kWheelSameHubLateralMetres = 0.04f;
    // The limit for a candidate at the same hub. The measured vector rotation over-reads the roll a
    // little and the signed Y step by up to ~16 % (player: cap 21.5 deg, vector 22.11, raw 24.92), so
    // a rim at its cap reaches about cap + 25 % in the two metrics. With the car's own cap read from
    // the game (Vehicle::wheelCap, 2026-12-25) the limit is the cap times kWheelCapOverread (1.25:
    // the over-read plus margin; 8-spoke 21.5 -> 26.9 deg, 10-spoke 17 -> 21.25, 7-spoke 24.71 ->
    // 30.89, 6-spoke 29 -> 36.25, 5-spoke 35 -> 43.75, 4-spoke 44 -> 55, 3-spoke 59 -> 73.75). The
    // cap is NOT clamped to a global ceiling: the game's customization data gives all BBS rims
    // (BBS LM included) 3 spokes -> a 59 deg cap, and a wheelspin at that cap was refused on every
    // picture by the old 55 deg ceiling (2026-12-26 careers log: RL 29 %, RR 34 % of the pictures
    // in motion). Without a usable cap (not read, or outside the plausible range) it falls back to
    // kMaxWheelCapDegrees = 55. The false caliper matches (43.3..165.7 deg, 0.09-0.10 m inboard)
    // are not at the same hub: the 30 deg limit applies to them as to every other candidate in the
    // part match radius.
    inline constexpr float kMaxWheelCapDegrees = 55.0f;
    inline constexpr float kWheelCapOverread = 1.25f;
    // What the game's cap can be, radians: 360/(2*spokes) - 1 in degrees, from 179 (1 spoke) and 89
    // (2) through 59 (3, BBS), 44 (4), ... to 10.25 (16). Outside 2.9..183 deg the word is not a
    // cap (zero before OnLoaded ran, or the object is not a CarRenderConn).
    inline constexpr float kWheelCapMinRadians = 0.05f;
    inline constexpr float kWheelCapMaxRadians = 3.2f;

    inline bool VehicleLocalMotion(uint64_t frame, uint64_t key, const Matrix& clip, Matrix& reprojection, const PictureCache& pictures)
    {
        // How far a part's place on its car may move between pictures and still be the same part (wheel hop,
        // a spoiler's shake are centimetres). Anything that moves more relative to the car is not attached
        // to it: a sign or a cone beside the car, whose place on it changes by the car's own step. It was
        // 0.35 m, which let such things match and take the car's motion.
        constexpr float kPartMatch = 0.25f;
        // The pictures a draw may hold the list's matrices of. A car's draws mostly hold the
        // renderer's own picture's, but when the guest runs ahead some hold the next one's (or
        // the one before's): the car's list matrix is then off by a car's step, and the part
        // matrix worked out against it is too. L is a fingerprint (it does not change from
        // picture to picture), so the picture whose list gives the L the part had in the
        // picture before is the one the draw holds. With no earlier L, the renderer's own.
        static const int kPictures[3] = { 0, -1, 1 };
        struct Candidate
        {
            int k;
            const PictureSnapshot* picture;
            size_t vehicle;
            Matrix world;
            float distance;
            int owns;  // 1 the car's part table has the draw's buffers, -1 no table (the heuristics decide)
        };
        // The cars a part can belong to, nearest first. A part sits at most a couple of metres from its
        // car's origin (a wheel, a spoiler), so the near cars are the ones that can own the draw: keeping
        // the nearest rather than the first twelve the engine's list happens to hold is what stops a car
        // listed late -- a jam of one model around it, all of them owning the same buffers -- from losing
        // its own part to a neighbour before it is even looked at (the engine's own limit is 30 cars a
        // picture, MAX_CARS in Speed.hpp). Nearest first is also what settles a tie of the scores: the
        // car the part is drawn at is the first of them, and only a better score replaces it.
        constexpr int kMaxCandidates = 16;
        Candidate candidates[kMaxCandidates];
        int candidateCount = 0;
        for (const int k : kPictures)
        {
            if (int64_t(frame) + k < 0)
                continue;
            const PictureSnapshot* p = pictures.Find(frame + k);
            if (!p || !p->valid)
                continue;
            const std::array<float, 3> origin = MultiplyTranslation(clip, p->inverseViewProjection);
            Matrix w{};
            bool haveWorld = false;
            // Whether any car of this picture owns one of the draw's buffers (its merged part tables):
            // when none does no car can return 1, and only whether it has a table matters. Asked only
            // when a car with a table is near the draw.
            bool pictureOwnsKnown = false, pictureOwns = false;
            for (size_t i = 0; i < p->entry.vehicles.size(); i++)
            {
                const Vehicle& v = p->entry.vehicles[i];
                // The draw's origin is L's translation from the car's. 8 m is the widest a part of the
                // car can be from it (a car is 4.5 m long): anything further is not a candidate, so the
                // ownership test below is only asked about the cars around the draw.
                const float dx = origin[0] - v.world[12], dy = origin[1] - v.world[13], dz = origin[2] - v.world[14];
                const float d2 = dx * dx + dy * dy + dz * dz;
                if (!(d2 < 64.0f))
                    continue;
                const float d = std::sqrt(d2);
                // A car whose part table is known owns only the draws that use its parts' buffers.
                int owns;
                if (!v.buffers || v.buffers->empty())
                    owns = -1;
                else
                {
                    if (!pictureOwnsKnown)
                    {
                        pictureOwns = AnyDrawBufferInRanges(p->owned);
                        pictureOwnsKnown = true;
                    }
                    owns = pictureOwns ? CarOwnsDraw(v) : 0;
                }
                if (!(d < (owns == 1 ? 8.0f : 4.0f)))
                    continue;
                // With strict ownership only a buffer-owned car can take the draw (no origin or
                // wheel-hub fallback): a car that does not own the buffers can never win, so it is no
                // candidate at all (diagnostics still see every candidate).
                if (g_strictOwnership && owns != 1)
                    continue;
                if (!haveWorld)
                {
                    w = Multiply(clip, p->inverseViewProjection);
                    haveWorld = true;
                }
                int at = candidateCount;
                if (at == kMaxCandidates)
                {
                    if (!(d < candidates[at - 1].distance))
                        continue;
                    at = kMaxCandidates - 1;
                }
                else
                {
                    candidateCount++;
                }
                for (; at > 0 && d < candidates[at - 1].distance; at--)
                    candidates[at] = candidates[at - 1];
                candidates[at] = { k, p, i, w, d, owns };
            }
        }
        if (!candidateCount)
            return false;
        Matrix inverseClip;
        if (!Inverse(clip, inverseClip))
            return false;
        int chosen = -1;
        float chosenScore = 1e9f;
        Matrix local{};
        uint32_t declinedId = 0;
        float declinedDistance = 1e9f, chosenWorld[3] = {}, chosenCarPosition[3] = {}, declinedWorld[3] = {}, declinedCarPosition[3] = {};
        Matrix declinedLocal{};
        for (int i = 0; i < candidateCount; i++)
        {
            const Candidate& c = candidates[i];
            const Vehicle& vehicle = c.picture->entry.vehicles[c.vehicle];
            const VehicleTransform& transform = c.picture->vehicles[c.vehicle];
            if (!transform.valid)
                continue;
            const Matrix& carWorld = vehicle.world;
            const Matrix& w0 = c.world;
            const Matrix l = Multiply(w0, transform.inverseWorld);
            LocalCar& other = g_localCars[pictures.viewIndex][vehicle.id];
            if (other.frame != frame)
                AdvanceLocalCar(other, frame);
            float nearestL = kPartMatch;
            bool any = false, staticInWorld = false;
            for (const LocalPart& p : other.before)
                if (p.key == key)
                {
                    const float d = std::hypot(l[12] - p.l[12], l[13] - p.l[13], l[14] - p.l[14]);
                    // A part that stays where it was in the world while the car moved is not attached to it: a
                    // prop or a tree beside the car (whose place on the car changes by the car's own step, which
                    // a part's tolerance lets through at low speeds).
                    const float carStep = std::hypot(carWorld[12] - p.carPosition[0], carWorld[13] - p.carPosition[1], carWorld[14] - p.carPosition[2]);
                    if (carStep > 0.1f && std::hypot(w0[12] - p.world[0], w0[13] - p.world[1], w0[14] - p.world[2]) < 0.03f + 0.15f * carStep)
                        staticInWorld = true;
                    if (d < nearestL)
                    {
                        nearestL = d;
                        any = true;
                    }
                }
            if (c.k == 0 && c.distance < declinedDistance)
            {
                declinedDistance = c.distance;
                declinedId = vehicle.id;
                declinedLocal = l;
                memcpy(declinedWorld, &w0[12], sizeof(declinedWorld));
                memcpy(declinedCarPosition, &carWorld[12], sizeof(declinedCarPosition));
            }
            // Only a draw that uses the car's own part-table buffers is a part of that car: proximity
            // never grants ownership. The box-margin fallback this replaces let a prop or a smackable
            // inside a passing car's box take the car's vector. The one exception is a draw whose own
            // origin is the vehicle's origin (atOrigin, 0.5 m): the police helicopter's parts are drawn
            // from per-picture vertex data well away from its model block, and its box (from fields
            // that mean nothing for it) cannot hold its rotor. A wheel/prop shader (which also draws
            // smackables, trees and props) never claims a draw by its origin alone: a prop at a car's
            // origin in a collision is still not the car's part.
            // A wheel-like draw sitting on one of the car's own wheel hubs can still be that car's wheel when
            // its vertex buffers are not in the car's part table: the highest solid's block end is unknown
            // (see Vehicle::tailLow), and the cutscene car draws its wheels there. Only a table that does not
            // own the buffer, a non-strict shader, a draw not static in the world, one of the car's own wheel
            // hubs (x/y, below the wheel) and a vertex buffer inside that tail block qualify; ordinary parts
            // stay buffer-owned and a prop or smackable (vertices in another model's block) is never taken.
            const bool hubOwned = c.owns == 0 && !g_strictOwnership && !staticInWorld && WheelLikeHub(l) && WheelAtCarHub(vehicle, l) && DrawInTailBlock(vehicle);
            const bool owns = c.owns == 1 || hubOwned;
            const bool atOrigin = !g_strictOwnership && c.distance < 0.5f;
            const float score = owns ? (any ? nearestL + (c.k == 0 ? 0.0f : 0.001f) : 1000.0f + (c.k == 0 ? 0.0f : 10.0f) + c.distance) :
                staticInWorld || !atOrigin ? 1e8f :
                any ? nearestL + (c.k == 0 ? 0.0f : 0.001f) : 1000.0f + (c.k == 0 ? 0.0f : 10.0f) + c.distance;
            if (score < chosenScore)
            {
                chosenScore = score;
                chosen = i;
                local = l;
                memcpy(chosenWorld, &w0[12], sizeof(chosenWorld));
                memcpy(chosenCarPosition, &carWorld[12], sizeof(chosenCarPosition));
            }
        }
        if (chosen < 0 || chosenScore >= 1e8f)
        {
            // Remember where the part sat on the nearest car: a part that sits there again in the next
            // picture is attached to it (a prop or a sign beside the car moves by the car's own step), even
            // when it is outside the box (a wheel or a grille of a traffic car's the box is too small for).
            if (declinedId && !g_strictOwnership)
            {
                LocalCar& car = g_localCars[pictures.viewIndex][declinedId];
                if (car.frame == frame && car.now.size() < 256)
                {
                    LocalPart part{ key, declinedLocal };
                    memcpy(part.world, declinedWorld, sizeof(part.world));
                    memcpy(part.carPosition, declinedCarPosition, sizeof(part.carPosition));
                    car.now.push_back(part);
                }
            }
            return false;
        }
        const int bestK = candidates[chosen].k;
        const Candidate& best = candidates[chosen];
        const uint32_t bestId = best.picture->entry.vehicles[best.vehicle].id;
        Matrix carBefore{}, viewProjectionBefore{};
        double beforeWorldStep = -1.0, beforeTime = 0.0;
        bool haveBefore = false;
        {
            const uint64_t before = frame + bestK - 1;
            const PictureSnapshot* p = pictures.Find(before);
            if (p)
                for (const Vehicle& v : p->entry.vehicles)
                    if (v.id == bestId)
                    {
                        carBefore = v.world;
                        // The camera of that picture as it was: a car that moves with the camera (a chase
                        // camera's) has a relative motion of nearly nothing, and a smoothed camera step
                        // (scaled by up to 4) put its error there as a vector (up to 0.1 NDC in one picture).
                        viewProjectionBefore = p->entry.viewProjection;
                        beforeWorldStep = p->entry.worldStep;
                        beforeTime = p->entry.publishTime;
                        haveBefore = true;
                        break;
                    }
        }

        LocalCar& car = g_localCars[pictures.viewIndex][bestId];
        if (car.frame != frame)
            AdvanceLocalCar(car, frame);
        // The same part in the picture before: the same mesh at the same place on the car (a
        // car's four wheels are one mesh, a metre or more apart; a wheel's hop is centimetres).
        Matrix localBefore = local;
        float nearest = kPartMatch;
        const LocalPart* matched = nullptr;
        bool sameKeyInBefore = false;
        for (const LocalPart& p : car.before)
            if (p.key == key)
            {
                const float d = std::hypot(local[12] - p.l[12], local[13] - p.l[13], local[14] - p.l[14]);
                if (d < kPartMatch)
                    sameKeyInBefore = true;
                if (d < nearest)
                {
                    nearest = d;
                    localBefore = p.l;
                    matched = &p;
                }
            }
        // A part that shares its key with a wheel (an inboard brake/caliper part) that reappears after not
        // being drawn for a few pictures would match the wheel 0.10 m away and take its roll as a one-frame
        // bogus spin. If the part's last pose (in `earlier`) is where this draw is, it is that part coming
        // back: like a first sighting it keeps the car's rigid motion for this picture and matches itself
        // from the next one.
        const bool wheel = WheelLikeHub(local);
        if (wheel)
            for (const LocalPart& p : car.earlier)
                if (p.key == key)
                {
                    const float d = std::hypot(local[12] - p.l[12], local[13] - p.l[13], local[14] - p.l[14]);
                    if (d < 0.04f && (matched == nullptr || d + 0.02f < nearest))
                    {
                        matched = nullptr;
                        localBefore = local;
                        break;
                    }
                }
        const auto sameHubLimitDegrees = [&]() {
            const float cap = best.picture->entry.vehicles[best.vehicle].wheelCap;
            return cap >= kWheelCapMinRadians && cap <= kWheelCapMaxRadians ?
                cap * 57.2957795f * kWheelCapOverread : kMaxWheelCapDegrees;
        };
        // A matched candidate that turns further than a wheel can between pictures is not the same
        // part, and the draw keeps the car's rigid motion like a first sighting. How far a wheel can
        // turn is its rim's spoke count: the 30 deg limit holds for a candidate anywhere in the part
        // match radius (the inboard caliper, a re-sighting), but a candidate at the wheel's own hub
        // may turn up to the car's own anti-strobe cap as the game applies it (Vehicle::wheelCap,
        // read from its CarRenderConn) times the metric's over-read; without that cap, the 55 deg
        // fallback. The cap is not clamped to a ceiling (the BBS rims' 59 deg cap needs 73.75 deg
        // with the over-read), or a wheel at its cap was refused every picture it saturated and its
        // vector dropped out.
        if (wheel && matched != nullptr)
        {
            const bool sameHub = std::fabs(local[13] - matched->l[13]) < kWheelSameHubLateralMetres;
            float limitDegrees = kMaxWheelMatchDegrees;
            if (sameHub)
                limitDegrees = sameHubLimitDegrees();
            if (RotationDegreesBetween(local, matched->l) > limitDegrees ||
                std::fabs(RotationYRadiansBetween(local, matched->l)) > limitDegrees * 3.14159265f / 180.0f)
            {
                matched = nullptr;
                localBefore = local;
            }
        }
        // A rim's mesh key changes when the game switches its LOD (the career log swaps five rim keys
        // at the same hub between two pictures; the tyre key stays). The new key has no same-key part
        // in the previous picture, so without carrying the wheel's spin state the rim falls back to
        // the car's rigid motion for one picture (a car-coloured flash) and restarts its average.
        // Carry the state from the wheel-like part at the same hub in the previous picture (any other
        // key), with the same-hub rotation limit; a same-key match in the previous picture (accepted
        // or refused) or an implausible step does not carry. The rim keys alternate between LOD sets,
        // so a returning key is usually still in `earlier` — that is the same rim coming back, not the
        // inboard caliper (whose hub is 0.10 m away and fails the same-hub test).
        const LocalPart* carried = nullptr;
        if (wheel && matched == nullptr && !sameKeyInBefore && haveBefore)
        {
            const float limitDegrees = sameHubLimitDegrees();
            // A wheel's hub hop between pictures is mostly a few centimetres, but the 2026-12-26
            // 14:46 log has a switch where the rim's local z moved 0.07 m (other wheels 0.04-0.09 m
            // over the run); 0.12 m covers the hop and still cannot reach another wheel corner
            // (front/rear 2.5 m apart, sides ~2 m).
            float nearestHub = 0.12f;
            for (const LocalPart& p : car.before)
            {
                if (p.key == key || !p.wheelDraw || !WheelLikeHub(p.l))
                    continue;
                if (std::fabs(local[13] - p.l[13]) >= kWheelSameHubLateralMetres)
                    continue;
                const float d = std::hypot(local[12] - p.l[12], local[13] - p.l[13], local[14] - p.l[14]);
                if (d >= nearestHub)
                    continue;
                if (RotationDegreesBetween(local, p.l) > limitDegrees ||
                    std::fabs(RotationYRadiansBetween(local, p.l)) > limitDegrees * 3.14159265f / 180.0f)
                    continue;
                nearestHub = d;
                carried = &p;
            }
        }
        // A wheel's vector carries its roll between pictures (the rotation of its local matrix about
        // the car's lateral axis). Average that step over pictures so the game's spin flapping
        // (kWheelSpinAlpha) does not flip the wheel's vector; only the rotation is replaced, the
        // previous hub place (hop, compression) stays. Several draws of the same wheel in one picture
        // share the state of the first.
        float wheelSpin = 0.0f, wheelRawSpin = 0.0f, wheelRate = 0.0f;
        bool wheelSpinValid = false;
        uint8_t wheelZeroSteps = 0;
        if (wheel && (matched != nullptr || carried != nullptr))
        {
            const LocalPart* source = matched != nullptr ? matched : carried;
            const LocalPart* same = nullptr;
            for (const LocalPart& p : car.now)
                if (p.key == key && std::hypot(local[12] - p.l[12], local[13] - p.l[13], local[14] - p.l[14]) < 0.05f)
                {
                    same = &p;
                    break;
                }
            if (same != nullptr)
            {
                wheelSpin = same->wheelSpin;
                wheelRawSpin = same->wheelRawSpin;
                wheelRate = same->wheelRate;
                wheelSpinValid = same->wheelSpinValid;
                wheelZeroSteps = same->wheelZeroSteps;
            }
            else
            {
                wheelRawSpin = RotationYRadiansBetween(local, source->l);
                const float alpha = kWheelSpinAlpha;
                const bool consecutive = source->wheelSpinValid && source->wheelSpinFrame + 1 == frame;
                const float pictureStep = best.picture->entry.pictureStep;
                if (pictureStep > 0.0f)
                {
                    // Smooth Motion draws a step's in-between picture and its real picture from the
                    // same game wheel roll: the roll advances a full step before the in-between
                    // picture and the real picture repeats it. Spread the filtered spin rate over
                    // the time both pictures cover (half a step each at 120 Hz) instead of taking
                    // the full jump then resetting to zero every real picture (wheel blur flicker).
                    // The pictures' own worldStep is not reliable here (candidate matching may
                    // publish a neighbouring picture's entry), so the repeat is recognised by its
                    // ~0 measured step right after a spinning picture (wheelZeroSteps == 0).
                    const float sourceRate = source->wheelRate != 0.0f ? source->wheelRate : source->wheelSpin;
                    const bool spinMeasured = std::fabs(wheelRawSpin) > kMinWheelSpinRadians;
                    const bool repeatedPose = consecutive && !spinMeasured && source->wheelZeroSteps == 0;
                    if (repeatedPose)
                    {
                        wheelRate = sourceRate;
                        wheelZeroSteps = 1;
                    }
                    else if (consecutive && !spinMeasured && source->wheelZeroSteps > 0)
                    {
                        bool stall = false;
                        if (std::fabs(sourceRate) > kMinWheelSpinRadians)
                        {
                            const Matrix& carNow = best.picture->entry.vehicles[best.vehicle].world;
                            const float carStep = std::hypot(carNow[12] - carBefore[12], carNow[13] - carBefore[13], carNow[14] - carBefore[14]);
                            stall = haveBefore && carStep < kWheelRestStepMetres;
                        }
                        if (stall)
                        {
                            const uint8_t zeroSteps = uint8_t(std::min<int>(int(source->wheelZeroSteps) + 1, 255));
                            wheelRate = zeroSteps <= kWheelStallHoldPictures ? sourceRate : sourceRate * (1.0f - alpha);
                            wheelZeroSteps = zeroSteps;
                        }
                        else
                        {
                            wheelRate = 0.0f;  // a genuine zero step (lock, stop): the next pictures keep it
                            wheelZeroSteps = 2;
                        }
                    }
                    else
                    {
                        const float rate = wheelRawSpin;
                        const bool usable = consecutive && std::fabs(rate) < kMaxWheelSpinRadians &&
                            std::fabs(rate) > kMinWheelSpinRadians && rate * sourceRate > 0.0f;
                        wheelRate = usable ? sourceRate + alpha * (rate - sourceRate) : rate;
                        wheelZeroSteps = 0;
                    }
                    wheelSpin = wheelRate * pictureStep;
                }
                else
                {
                    const bool usable = consecutive && std::fabs(wheelRawSpin) < kMaxWheelSpinRadians &&
                        std::fabs(wheelRawSpin) > kMinWheelSpinRadians && wheelRawSpin * source->wheelSpin > 0.0f;
                    const bool zeroStep = std::fabs(wheelRawSpin) <= kMinWheelSpinRadians && std::fabs(source->wheelSpin) > kMinWheelSpinRadians;
                    bool stall = false;
                    if (!usable && consecutive && zeroStep)
                    {
                        // A ~0 step while the car stands still: a stall of the game's rendered roll between
                        // wheelspin bursts (see kWheelStallHoldPictures), hold the step, then let it decay.
                        const Matrix& carNow = best.picture->entry.vehicles[best.vehicle].world;
                        const float carStep = std::hypot(carNow[12] - carBefore[12], carNow[13] - carBefore[13], carNow[14] - carBefore[14]);
                        stall = haveBefore && carStep < kWheelRestStepMetres;
                    }
                    if (usable)
                    {
                        wheelSpin = source->wheelSpin + alpha * (wheelRawSpin - source->wheelSpin);
                    }
                    else if (stall)
                    {
                        const uint8_t zeroSteps = uint8_t(std::min<int>(int(source->wheelZeroSteps) + 1, 255));
                        wheelSpin = zeroSteps <= kWheelStallHoldPictures ? source->wheelSpin : source->wheelSpin * (1.0f - alpha);
                        wheelZeroSteps = zeroSteps;
                    }
                    else
                    {
                        wheelSpin = wheelRawSpin;  // first sighting, gap, reversal, lock on a moving car, stop
                    }
                    wheelRate = wheelSpin;
                }
                wheelSpinValid = true;
            }
            if (matched != nullptr)
            {
                if (wheelSpin != wheelRawSpin)
                    localBefore = Multiply(RotationY(wheelRawSpin - wheelSpin), localBefore);
            }
            else
            {
                // Across a key change the old part's matrix belongs to another mesh: turn this part's
                // own pose back by the smoothed spin instead.
                localBefore = Multiply(RotationY(-wheelSpin), local);
            }
        }
        if (car.now.size() < 256)
        {
            LocalPart part{ key, local };
            memcpy(part.world, chosenWorld, sizeof(part.world));
            memcpy(part.carPosition, chosenCarPosition, sizeof(part.carPosition));
            part.wheelSpin = wheelSpin;
            part.wheelRawSpin = wheelRawSpin;
            part.wheelRate = wheelRate;
            part.wheelSpinFrame = frame;
            part.wheelSpinValid = wheelSpinValid;
            part.wheelZeroSteps = wheelZeroSteps;
            part.wheelDraw = wheel;
            car.now.push_back(part);
        }
        if (!haveBefore)
            return false;
        // A vehicle whose world is the unblended +52 body matrix (the helicopter) is drawn at the
        // same step's pose on both Smooth Motion pictures: the in-between picture measures the full
        // step, the real picture repeats the pose. Split the step across both by pictureStep.
        Matrix carBeforeReprojection = carBefore;
        if (best.picture->entry.vehicles[best.vehicle].unblended && best.picture->entry.pictureStep > 0.0f)
        {
            const Matrix& carNow = best.picture->entry.vehicles[best.vehicle].world;
            if (car.hfrStepPicture != frame)
            {
                car.hfrStepPicture = frame;
                if (carNow != carBefore)
                {
                    Matrix inverseNow;
                    car.hfrStepValid = Inverse(carNow, inverseNow);
                    if (car.hfrStepValid)
                    {
                        car.hfrStep = Multiply(inverseNow, carBefore);
                        car.hfrStepValid = std::all_of(car.hfrStep.begin(), car.hfrStep.end(), [](float v) { return std::isfinite(v); });
                    }
                    car.hfrRepeated = 0;
                }
                else if (car.hfrStepValid && car.hfrRepeated == 0)
                    car.hfrRepeated = 1;  // the real picture repeating the in-between picture's pose
                else
                {
                    car.hfrStepValid = false;
                    car.hfrRepeated = 2;
                }
            }
            if (car.hfrStepValid)
                carBeforeReprojection = Multiply(carNow, ScaleRigid(car.hfrStep, best.picture->entry.pictureStep));
        }
        reprojection = Multiply(inverseClip, Multiply(Multiply(localBefore, carBeforeReprojection), viewProjectionBefore));
        // A part drawn on a car moves with it: the step between the car's two listed matrices is the motion
        // the part can have. When that step is not a car's own (see PlausibleCarStep) the part's place in the
        // picture before says nothing about this one, and the draw keeps the camera's motion instead. Only
        // the car's step is judged, not the part's own turn about its hub (a wheel turns 17-35 degrees a
        // picture) nor the camera's motion, and not the reprojection the blur then uses.
        float stepMetres = 0.0f, stepDegrees = 0.0f;
        const float steps = PictureSteps(best.picture->entry.worldStep, beforeWorldStep, best.picture->entry.publishTime, beforeTime);
        return PlausibleCarStep(best.picture->entry.vehicles[best.vehicle].world, carBefore, steps, stepMetres, stepDegrees);
    }

    // True when a listed car of the picture has a part with one of the draw's buffers (g_drawBuffers).
    inline bool AnyCarOwnsDraw(uint64_t frame, const PictureCache& pictures)
    {
        const PictureSnapshot* p = pictures.Find(frame);
        if (!p)
            return false;
        // The picture's merged part tables (PictureSnapshot::owned): the same answer as CarOwnsDraw
        // over the listed cars, with one binary search per buffer instead of one per car and buffer.
        return AnyDrawBufferInRanges(p->owned);
    }

    // AnyCarOwnsDraw over the pictures VehicleLocalMotion matches a draw against (the renderer's
    // picture and its two neighbours): used to skip NoteDraw for a strict (wheel/prop) shader draw
    // when no listed car in any of them owns one of its buffers.
    inline bool AnyCarOwnsDrawNear(uint64_t frame, const PictureCache& pictures)
    {
        for (int k = -1; k <= 1; k++)
        {
            if (int64_t(frame) + k < 0)
                continue;
            const PictureSnapshot* p = pictures.Find(frame + k);
            if (p && p->valid && AnyDrawBufferInRanges(p->owned))
                return true;
        }
        return false;
    }

    // The HUD's GPS direction arrow: the game's Gps::Render (sub_8211D510) draws its own model
    // (MARKER_DIRECTION_AID, the model pointer the Gps singleton holds at +108) with the world's
    // own shaders, at a place fixed in the camera's space; it turns about its centre and pulses
    // in size when the player leaves the route. It is neither a car's part nor a prop, so the
    // velocity pass treated it as static and covered it with the "not written" marker; the blur
    // pass then gave it the camera's reprojection and dragged it across the screen as the car
    // drove (vector_gps_arrow.rdc, event 11325).
    //
    // The renderer learns the arrow model from Gps::Render and its model matrix each picture
    // from the model render call (sub_8243E1F0, both hooked in game/hfr.cpp). The arrow's vertex
    // shader holds its matrix times the picture's view-projection as the draw's clip matrix, so
    // a draw whose clip matrix is that product is the arrow; its motion is the change of its own
    // matrix and the camera's together:
    //     inverse(clip_now) * arrow_world_before * viewProjection_before
    // exactly as a car's part is inverse(clip_now) * local_before * car_before * VP_before.
    inline std::atomic<uint32_t> g_arrowModel{ 0 };
    // Bumped under g_arrowMutex by every NoteArrowRender: ArrowMotion's cache uses it to know
    // that the ring holds a newer matrix than the one it derived its expected clip from.
    inline std::atomic<uint64_t> g_arrowGeneration{ 0 };
    inline std::mutex g_arrowMutex;
    struct ArrowPicture
    {
        uint64_t picture = ~0ull;
        Matrix world = Identity();
    };
    // [view][picture % 8]: the guest thread records, the command processor reads its draws.
    inline std::array<std::array<ArrowPicture, 8>, kViewCount> g_arrowPictures;

    inline void NoteArrowModel(uint32_t model)
    {
        if (model)
            g_arrowModel.store(model, std::memory_order_relaxed);
    }

    // Guest render thread, from sub_8243E1F0 when it renders the arrow model: the model matrix
    // the game passed (fixed camera-space pose, turn and pulse included) for the picture being
    // drawn. `viewId` is the eView's id (1: the player's view). Only called when the game actually
    // renders the arrow: Gps::Render is invoked by the HUD every gameplay picture but returns at
    // once unless the player is using the GPS (its state is not GPS_DOWN), and NoteArrowModel above
    // was already called by the hook before that check — so g_arrowModel is set for the rest of
    // the session even when the arrow is never drawn again.
    inline void NoteArrowRender(uint32_t viewId, const Matrix& world)
    {
        if (viewId < 1 || viewId > kViewCount)
            return;
        const uint64_t picture = g_guestPictures.load(std::memory_order_relaxed);
        std::lock_guard lock(g_arrowMutex);
        g_arrowPictures[viewId - 1][picture % 8] = { picture, world };
        g_arrowGeneration.fetch_add(1, std::memory_order_release);
    }

    // Command processor only: what the arrow's record says for one picture of one view, as the
    // cache ArrowMotion keeps. Built under g_arrowMutex on the first draw of a picture (or when a
    // new arrow matrix was recorded), then reused by every other candidate draw of the picture
    // without the lock, the ring copies or the 4x4 multiply.
    struct ArrowPictureInfo
    {
        uint64_t frame = ~0ull;
        uint64_t generation = ~0ull;
        bool present = false;       // the arrow was rendered for this picture and view
        float tolerance = 0.0f;     // 1e-3 * max(1, max |expected|)
        Matrix expected{};          // arrow world * picture's view-projection: the arrow's clip matrix
        bool reprojects = false;    // the arrow has its own motion (a usable picture before, no cut)
        Matrix beforeClip{};        // arrow world before * that picture's view-projection
    };

    // The arrow's record for this picture and view (the per-view cache, refreshed when the picture
    // or the generation moved), or null when the arrow was not rendered for it. Does not need the
    // draw's clip matrix: the renderer asks this first so that a picture without an arrow gathers
    // no clip matrix for the arrow test at all.
    inline const ArrowPictureInfo* ArrowRecord(uint64_t frame, const PictureCache& pictures)
    {
        if (!g_arrowModel.load(std::memory_order_relaxed))
            return nullptr;
        const uint64_t generation = g_arrowGeneration.load(std::memory_order_acquire);
        static std::array<ArrowPictureInfo, kViewCount> caches;
        ArrowPictureInfo& cache = caches[pictures.viewIndex % kViewCount];
        if (cache.frame != frame || cache.generation != generation)
        {
            ArrowPictureInfo fresh;
            fresh.frame = frame;
            fresh.generation = generation;
            std::lock_guard lock(g_arrowMutex);
            const auto& ring = g_arrowPictures[pictures.viewIndex % g_arrowPictures.size()];
            const ArrowPicture& now = ring[frame % ring.size()];
            if (now.picture == frame)
            {
                if (const PictureSnapshot* p = pictures.Find(frame); p && p->valid)
                {
                    // The draw's clip matrix is the arrow's matrix times the picture's view-projection.
                    fresh.expected = Multiply(now.world, p->entry.viewProjection);
                    float scale = 1.0f;
                    for (int i = 0; i < 16; i++)
                        scale = std::max(scale, std::fabs(fresh.expected[i]));
                    fresh.tolerance = 1e-3f * scale;
                    fresh.present = true;
                    if (frame > 0)
                    {
                        const ArrowPicture& before = ring[(frame - 1) % ring.size()];
                        const PictureSnapshot* previous = before.picture == frame - 1 ? pictures.Find(frame - 1) : nullptr;
                        if (previous && previous->valid && !p->entry.cut)
                        {
                            fresh.reprojects = true;
                            fresh.beforeClip = Multiply(before.world, previous->entry.viewProjection);
                        }
                    }
                }
            }
            cache = fresh;
        }
        return cache.present ? &cache : nullptr;
    }

    // With a record: is the draw with this clip matrix the arrow, and if so, where its pixels were
    // in the picture before. A draw only compares its clip matrix against the cached expectation
    // (first entry out on a mismatch).
    inline bool ArrowMotion(const ArrowPictureInfo& info, const Matrix& clip, Matrix& reprojection)
    {
        for (int i = 0; i < 16; i++)
            if (!(std::fabs(clip[i] - info.expected[i]) <= info.tolerance))
                return false;
        if (!info.reprojects)
        {
            // The arrow appeared in this picture, or the camera cut: the blur is off (or the arrow,
            // anchored to the camera, has not moved on the screen).
            reprojection = Identity();
            return true;
        }
        Matrix inverse;
        if (!Inverse(clip, inverse))
            return false;
        reprojection = Multiply(inverse, info.beforeClip);
        return true;
    }

    // The record and the clip test for a picture (tests, diagnostics).
    inline bool ArrowMotion(uint64_t frame, const Matrix& clip, Matrix& reprojection, const PictureCache& pictures)
    {
        const ArrowPictureInfo* info = ArrowRecord(frame, pictures);
        return info && ArrowMotion(*info, clip, reprojection);
    }

    inline DrawMotion NoteDraw(uint64_t frame, uint64_t looseMesh, const Matrix& clip, Matrix& reprojection, const PictureCache& pictures)
    {
        // The guest may be a picture or two off the renderer's: the view-projection
        // a draw holds is found among the neighbours'. A matrix that is no world *
        // view-projection of any of them (w = clip * inverse(VP) is not a plain
        // transform) is not a clip matrix.
        static const int kOffsets[6] = { 0, -1, 1, -2, 2, 3 };
        bool isClip = false;
        for (const int o : kOffsets)
        {
            if (int64_t(frame) + o < 0)
                continue;
            const PictureSnapshot* now = pictures.Find(frame + o);
            if (!now || !now->valid)
                continue;
            const std::array<float, 4> lastColumn = MultiplyLastColumn(clip, now->inverseViewProjection);
            if (std::fabs(lastColumn[3] - 1.0f) < 0.05f && std::fabs(lastColumn[0]) < 0.02f && std::fabs(lastColumn[1]) < 0.02f &&
                std::fabs(lastColumn[2]) < 0.02f)
            {
                isClip = true;
                break;
            }
        }
        if (!isClip)
            return DrawMotion::NotClip;

        // A listed car's part (found by the car's part table): its motion on the car, then the car's.
        if (VehicleLocalMotion(frame, looseMesh, clip, reprojection, pictures))
            return DrawMotion::Moving;
        // Anything else is static, or a prop: its vectors are not followed until the objects are found in memory, so
        // the blur pass gives it the camera's motion.
        return DrawMotion::Static;
    }
}
