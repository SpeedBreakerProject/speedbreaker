// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
#include <gpu/motion_vectors.h>
#include <gpu/motion_blur_pause.h>
#include <game/pause_menu_signal.h>
#include <game/skeletal_motion.h>
#include <gpu/skeletal_vectors.h>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <numeric>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

static void CheckSkeletalHistory()
{
    using namespace skeletal_vectors;
    History history;
    Sample sample;
    sample.id = { 1, 0x2000, 0x3000, 0x4000, 0x5000, 48, {} };
    sample.palette[0] = 123;
    uint32_t constants[256 * 4]{};
    constants[9 * 4] = 123;
    Constants previous;
    ViewState view{};
    auto draw = [&](uint64_t picture, bool cut = false) {
        return history.DrawPrevious(picture, 0x5000, 48, constants, view, cut, previous);
    };
    history.Submit(10, sample);
    assert(draw(10) == MatchResult::NoHistory);
    constants[0] = 42;
    history.Submit(11, sample);
    assert(draw(11) == MatchResult::Matched && previous[0] == 0);
    assert(draw(11, true) == MatchResult::Cut);
    auto other = sample;
    other.id.lifetime = 2;
    history.Submit(11, other);
    assert(draw(11) == MatchResult::Ambiguous);
    history.Submit(12, sample);
    assert(draw(12) == MatchResult::Ambiguous);
    history.Submit(13, sample);
    assert(draw(13) == MatchResult::Matched);
    history.Submit(14, sample);
    view[0] = 1;
    assert(draw(14) == MatchResult::ViewChanged);
    history.Submit(16, sample);
    assert(draw(16) == MatchResult::NoHistory);

    skeletal_motion::Lifetimes lifetimes;
    const uint64_t first = lifetimes.Begin(0x2000);
    assert(first && !lifetimes.Find(0x2000));
    assert(lifetimes.Commit(0x2000, first));
    assert(lifetimes.Retire(0x2000) == first);
    const uint64_t second = lifetimes.Begin(0x2000);
    assert(second != first && !lifetimes.Commit(0x2000, first));
    assert(lifetimes.Commit(0x2000, second));
    assert(skeletal_motion::QueueMatch(12, 13, 4000, 0x2000, 0x3000, 0x2000, 0x3000, 0x4000));
    assert(!skeletal_motion::QueueMatch(12, 14, 4000, 0x2000, 0x3000, 0x2000, 0x3000, 0x4000));
}

static void CheckPauseMenuSignals()
{
    game::PauseMenuSignal signal;
    assert(!signal.Enabled());
    assert(!signal.Apply(true, 0, 1));
    assert(signal.Snapshot() == game::PauseMenuState{});
    signal.SetEnabled(true);
    const uint64_t enabledEvent = signal.Snapshot().event;
    assert(!signal.Apply(false, 0, 1));  // a loading/error pause is not a pause-menu request
    assert(!signal.Snapshot().paused);
    assert(!signal.Apply(true, 0, 0));  // suppressed/out-of-game package operations do not pause
    assert(!signal.Apply(true, 1, 1));  // an existing pause request is not a new menu pause
    assert(!signal.Snapshot().paused);
    assert(!signal.Apply(false, 1, 0));
    assert(signal.Apply(true, 0, 1));
    assert(signal.Snapshot().paused && signal.Snapshot().event == enabledEvent + 1);
    assert(!signal.Apply(true, 1, 1));  // switching nested menus must not signal twice
    assert(!signal.Apply(false, 1, 2));  // nested frontend requests prolong the pause
    assert(!signal.Apply(false, 2, 1));
    assert(signal.Snapshot().paused && signal.Snapshot().event == enabledEvent + 1);
    assert(signal.Apply(false, 1, 0));
    assert(!signal.Snapshot().paused && signal.Snapshot().event == enabledEvent + 2);
    assert(!signal.Apply(false, 0, 0));
    assert(signal.Apply(true, 0, 1));
    assert(!signal.Apply(false, 1, 2));
    assert(signal.Apply(false, 2, 0));  // frontend reset, including restart/quit paths
    assert(!signal.Snapshot().paused && signal.Snapshot().event == enabledEvent + 4);
    assert(signal.Apply(true, 0, 1));
    const uint64_t pausedEvent = signal.Snapshot().event;
    signal.SetEnabled(false);
    assert(!signal.Enabled());
    assert(signal.Snapshot() == game::PauseMenuState{});
    assert(!signal.Apply(false, 1, 0));
    assert(!signal.Apply(true, 0, 1));
    signal.SetEnabled(true);
    assert(!signal.Snapshot().paused && signal.Snapshot().event > pausedEvent);
    const auto reenabled = signal.Snapshot();
    signal.SetEnabled(true);
    assert(signal.Snapshot() == reenabled);
    assert(!signal.Apply(true, 0, 1, pausedEvent));  // a hook straddling a mode change cannot apply its old request
    assert(signal.Snapshot() == reenabled);
    assert(signal.Apply(true, 0, 1, reenabled.event));
}

static void CheckPausePictureSnapshots()
{
    using namespace motionvectors;
    const Matrix identity = Identity();
    game::PauseMenuSignal signal;
    signal.SetEnabled(true);
    game::PauseMenuState state;
    g_guestPictures.store(300);
    assert(!LookupPauseMenu(300, state));
    Publish(identity, identity, {}, false, signal.Snapshot());
    const auto unpaused = signal.Snapshot();
    assert(signal.Apply(true, 0, 1));
    const auto paused = signal.Snapshot();

    // A newer event must not relabel an already prepared picture, even on republish.
    Publish(identity, identity, {}, false, paused);
    assert(LookupPauseMenu(300, state) && state == unpaused);
    for (int i = 0; i < 9; ++i)
    {
        NoteGuestSwap();
        Publish(identity, identity, {}, false, signal.Snapshot());
    }
    assert(signal.Apply(false, 1, 0));
    const auto resumed = signal.Snapshot();
    Publish(identity, identity, {}, false, resumed);
    assert(LookupPauseMenu(309, state) && state == paused);
    NoteGuestSwap();
    Publish(identity, identity, {}, false, resumed);

    // Simulate delayed command processing after the frontend has already resumed.
    assert(LookupPauseMenu(300, state) && state == unpaused);
    for (uint64_t picture = 301; picture <= 309; ++picture)
        assert(LookupPauseMenu(picture, state) && state == paused);
    assert(LookupPauseMenu(310, state) && state == resumed);
    Entry entry;
    assert(LookupEntry(301, entry) && entry.pauseMenu == paused);
    assert(LookupEntry(310, entry) && entry.pauseMenu == resumed);

    assert(signal.Apply(true, 0, 1));
    const auto longPause = signal.Snapshot();
    for (size_t i = 0; i < g_entries.size() * 2; ++i)
    {
        NoteGuestSwap();
        Publish(identity, identity, {}, false, signal.Snapshot());
        assert(LookupPauseMenu(g_guestPictures.load(), state) && state == longPause);
    }
    assert(!LookupPauseMenu(310, state));
    assert(state == game::PauseMenuState{});  // an overwritten record is unknown, not newer pause data
}

static void CheckPausedBlur()
{
    using namespace motionvectors;
    BlurPause hold;
    assert(!hold.CanSampleImage(50, ~0ull));
    assert(!hold.CanSampleImage(~0ull, ~0ull));
    assert(!hold.CanSampleImage(50, 49));
    assert(!hold.CanSampleImage(50, 51));
    assert(hold.CanSampleImage(50, 50));
    BlurMotion source;
    source.picture = 50;
    source.cut = false;
    source.pauseMenu = { false, 1 };
    source.reprojection[12] = 0.0125f;
    source.nitrous = true;
    source.carSpeed = 42.0f;
    // Running pictures are never held and never captured: the pause is taken on its first paused picture.
    assert(!hold.BeginPicture(50, &source, 49, false));
    hold.Capture(source, 49);
    assert(hold.Snapshot().picture == ~0ull);  // camera and image must belong to the same picture
    hold.Capture(source, 50);
    assert(hold.Snapshot().picture == ~0ull);
    // First paused picture (51): frozen geometry, its own motion and its own velocity image (written
    // during this picture). It is not held yet; that motion and image are kept as the pause candidate.
    BlurMotion paused = source;
    paused.picture = 51;
    paused.pauseMenu = { true, 2 };
    paused.reprojection[12] = 0.02f;
    hold.BeginPicture(51, &paused, 50, false);  // not held: this picture writes its own vectors
    assert(!hold.Holding() && hold.Snapshot().picture == ~0ull);
    hold.Capture(paused, 50);  // its image is 51, not 50: not a candidate
    assert(hold.Snapshot().picture == ~0ull);
    hold.Capture(paused, 51);
    assert(hold.Snapshot().picture == 51);
    assert(hold.CanSampleImage(51, 51));  // first paused picture still samples its own vectors
    // Second paused picture (52): held on picture 51's motion and image, not on the last running one.
    paused.picture = 52;
    assert(hold.BeginPicture(52, &paused, 51, false));
    assert(hold.Holding() && hold.Snapshot().picture == 51);
    float constants[kSlots * 4];
    VelocityConstants(hold.Snapshot(), constants);
    assert(constants[12] == 0.02f && constants[16] == 1.0f && constants[18] == 42.0f);
    assert(hold.CanSampleImage(52, 51) && !hold.CanSampleImage(52, 50));
    for (uint64_t picture = 53; picture < 200; ++picture)
    {
        paused.picture = picture;
        assert(!hold.BeginPicture(picture, &paused, 51, false));
        hold.Capture(paused, 51);
        assert(hold.Holding() && hold.Snapshot().picture == 51);
        assert(hold.CanSampleImage(picture, 51));
    }
    // Resume (200): the hold ends; the running picture samples its own vectors again.
    paused.picture = 200;
    paused.pauseMenu = { false, 3 };
    assert(hold.BeginPicture(200, &paused, 51, false));
    assert(!hold.Holding() && hold.Snapshot().picture == ~0ull);
    hold.Capture(paused, 200);
    assert(hold.Snapshot().picture == ~0ull);
    // Pause again (201): the candidate is the new first paused picture's motion (here stationary,
    // reprojection 0, nitrous off), replacing the old pause, and is held from picture 202.
    paused.picture = 201;
    paused.pauseMenu = { true, 4 };
    paused.reprojection[12] = 0.0f;
    paused.nitrous = false;
    hold.BeginPicture(201, &paused, 200, false);
    assert(!hold.Holding());
    hold.Capture(paused, 201);
    paused.picture = 202;
    assert(hold.BeginPicture(202, &paused, 201, false));
    assert(hold.Holding() && hold.Snapshot().picture == 201);
    VelocityConstants(hold.Snapshot(), constants);
    assert(constants[12] == 0.0f && constants[16] == 0.0f);

    auto seed = [&] {
        hold.Reset();
        paused = source;
        paused.picture = 51;
        paused.pauseMenu = { true, 2 };
        hold.BeginPicture(51, &paused, 50, false);
        hold.Capture(paused, 51);
        assert(hold.Snapshot().picture == 51 && !hold.Holding());
        paused.picture = 52;
    };
    // The hold begins on picture 52 from picture 51's snapshot and image; every rejection resets it.
    seed();
    hold.BeginPicture(52, nullptr, 51, false);
    assert(!hold.Holding() && hold.Snapshot().picture == ~0ull);
    paused.picture = 53;
    hold.BeginPicture(53, &paused, 51, false);
    assert(!hold.Holding());  // metadata returning cannot resurrect an old field mid-pause
    seed();
    hold.BeginPicture(52, &paused, 51, true);
    assert(!hold.Holding());  // raw consumers must receive current-picture vectors
    seed();
    hold.BeginPicture(52, &paused, 50, false);
    assert(!hold.Holding());  // the held image must be the candidate's picture
    seed();
    paused.cut = true;
    hold.BeginPicture(52, &paused, 51, false);
    assert(!hold.Holding());
    seed();
    paused.view[12] = 20.0f;
    hold.BeginPicture(52, &paused, 51, false);
    assert(!hold.Holding());  // a camera change between the paused pictures invalidates the hold
    seed();
    paused.pauseMenu.event = 4;
    hold.BeginPicture(52, &paused, 51, false);
    assert(!hold.Holding());  // off/on or missed pause transitions cannot reuse a candidate
    seed();
    paused.picture = 53;
    hold.BeginPicture(53, &paused, 51, false);
    assert(!hold.Holding());  // a gap between the candidate picture and this one
    seed();
    assert(hold.BeginPicture(52, &paused, 51, false));
    paused.picture = 53;
    paused.pauseMenu.event += 2;
    hold.BeginPicture(53, &paused, 51, false);
    assert(!hold.Holding());
    seed();
    assert(hold.BeginPicture(52, &paused, 51, false));
    assert(hold.CanSampleImage(52, 51));
    assert(!hold.CanSampleImage(52, 50));
    assert(!hold.CanSampleImage(53, 51));  // a hold must be validated for each new picture
    paused.picture = 53;
    hold.BeginPicture(53, &paused, 51, false);
    assert(hold.CanSampleImage(53, 51));
    paused.picture = 54;
    paused.pauseMenu = { false, 3 };
    hold.BeginPicture(54, &paused, 51, false);
    assert(!hold.CanSampleImage(54, 51));
    assert(hold.CanSampleImage(54, 54));  // current vectors recover immediately after resume
    seed();
    assert(hold.BeginPicture(52, &paused, 51, false));
    hold.Reset();  // render-scale/mode reset
    assert(!hold.Holding() && hold.Snapshot().picture == ~0ull);
    assert(!hold.CanSampleImage(52, 51));
    hold.BeginPicture(53, &paused, 51, false);
    assert(!hold.Holding());
    seed();
    hold.NoteWrite();  // a scene draw after the blur invalidates that image/constant pairing
    hold.BeginPicture(52, &paused, 51, false);
    assert(!hold.Holding());
}

static void CheckVehicleSnapshots()
{
    using namespace motionvectors;
    const Matrix identity = Identity();
    Vehicle vehicle;
    vehicle.id = 42;
    vehicle.world[0] = 2.0f;
    vehicle.world[5] = 1.5f;
    vehicle.world[10] = 0.75f;
    vehicle.world[12] = 10.0f;
    vehicle.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x1000, 0x2000 });
    const Matrix before = vehicle.world;
    g_guestPictures.store(200);
    Publish(identity, identity, { vehicle }, false, {});
    LookupPictures(200);

    NoteGuestSwap();
    vehicle.world[12] = 11.0f;
    Publish(identity, identity, { vehicle }, false, {});
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0x1008;
    Matrix reprojection, inverseClip;
    const PictureCache& pictures = LookupPictures(201);
    assert(AnyCarOwnsDraw(201, pictures));
    assert(NoteDraw(201, 123, vehicle.world, reprojection, pictures) == DrawMotion::Moving);
    assert(Inverse(vehicle.world, inverseClip));
    assert(reprojection == Multiply(inverseClip, before));
    const uint64_t serial = pictures.Find(201)->entry.serial;
    assert(LookupPictures(201).Find(201)->entry.serial == serial);

    // A repeated view setup must refresh both the vehicle inverse and the VP inverse,
    // as well as ownership; the previous picture must keep its original matrices.
    // (The car's step and the projection change stay plausible: a reprojection that moves a
    // part across the picture is not a car's motion and is refused.)
    Matrix vp = identity;
    vp[0] = vp[5] = 1.02f;
    vehicle.world[12] = 10.05f;
    vehicle.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x3000, 0x4000 });
    Publish(identity, vp, { vehicle }, false, {});
    const Matrix clip = Multiply(vehicle.world, vp);
    LookupPictures(201);
    assert(pictures.Find(201)->entry.serial != serial);
    assert(!AnyCarOwnsDraw(201, pictures));
    g_drawBuffers[0] = 0x3008;
    assert(AnyCarOwnsDraw(201, pictures));
    assert(NoteDraw(201, 123, clip, reprojection, pictures) == DrawMotion::Moving);
    assert(Inverse(clip, inverseClip));
    const Matrix expected = Multiply(inverseClip, before);
    assert(reprojection == expected);

    const Matrix world = vehicle.world;
    vehicle.world = {};
    Publish(identity, vp, { vehicle }, false, {});
    LookupPictures(201);
    assert(NoteDraw(201, 123, clip, reprojection, pictures) == DrawMotion::Static);
    vehicle.world = world;
    Publish(identity, {}, { vehicle }, false, {});
    LookupPictures(201);
    assert(!pictures.Find(201)->valid);
    assert(NoteDraw(201, 123, clip, reprojection, pictures) == DrawMotion::Static);
    Publish(identity, vp, { vehicle }, false, {});
    LookupPictures(201);
    assert(NoteDraw(201, 123, clip, reprojection, pictures) == DrawMotion::Moving);
    assert(reprojection == expected);

    // Reusing the guest's ring slots must invalidate cached snapshots, including
    // the previous picture used to reproject a matched part.
    g_guestPictures.store(216);
    Publish(identity, identity, {}, false, {});
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    LookupPictures(201);
    assert(!pictures.Find(200) && !pictures.Find(201));
    assert(!AnyCarOwnsDraw(201, pictures));
    assert(NoteDraw(201, 123, clip, reprojection, pictures) == DrawMotion::NotClip);

    // A match that would displace the picture across the screen is not a part of the car: scenery that a
    // car's block was taken to own must keep the camera's motion, not the car's.
    Vehicle fast;
    fast.id = 99;
    fast.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x7000, 0x8000 });
    fast.world[12] = -30.0f;
    g_guestPictures.store(500);
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0x7008;
    Publish(identity, identity, { fast }, false, {});
    NoteGuestSwap();
    fast.world[12] = 30.0f;  // 60 m in one picture
    Publish(identity, identity, { fast }, false, {});
    Matrix drawn;
    assert(NoteDraw(501, 9, fast.world, drawn, LookupPictures(501)) == DrawMotion::Static);
    fast.world[12] = 0.0f;
    NoteGuestSwap();
    Publish(identity, identity, { fast }, false, {});
    fast.world[12] = 0.5f;
    NoteGuestSwap();
    Publish(identity, identity, { fast }, false, {});
    assert(NoteDraw(503, 9, fast.world, drawn, LookupPictures(503)) == DrawMotion::Moving);

    // A wheel's local matrix turns about its hub from picture to picture. At the far corner of the clip
    // volume that turn alone would move the picture across the screen, so the gate must judge the car's
    // step (which here is 10 cm), not the wheel's own turn: the wheel keeps the car's motion.
    Vehicle car;
    car.id = 77;
    car.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x9000, 0xA000 });
    car.world[12] = 5.0f;
    auto wheel = [](float degrees) {
        Matrix l = Identity();
        l[12] = 1.2f;  // the hub
        l[13] = 0.3f;
        const float a = degrees * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
        l[0] = c; l[1] = s;
        l[4] = -s; l[5] = c;
        return l;
    };
    g_guestPictures.store(600);
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0x9008;
    Publish(identity, identity, { car }, false, {});  // the ring's first picture is a cut: nothing is recorded
    NoteGuestSwap();
    Publish(identity, identity, { car }, false, {});
    assert(NoteDraw(601, 9, Multiply(wheel(0.0f), car.world), drawn, LookupPictures(601)) == DrawMotion::Moving);
    NoteGuestSwap();
    car.world[12] = 5.1f;  // 10 cm step
    Publish(identity, identity, { car }, false, {});
    assert(NoteDraw(602, 9, Multiply(wheel(20.0f), car.world), drawn, LookupPictures(602)) == DrawMotion::Moving);

    // A cutscene's camera stands still while its cars drive through the shot: about a metre a picture
    // (200 km/h at 60 Hz) with a couple of degrees of yaw. The gate is in metres and degrees, so such a
    // car keeps its own motion. A picture corner is a point a metre in front of the camera, where that
    // same step reads 1.5-4 NDC: the corner test of 1 NDC refused the two driving cars of the opening
    // career cutscene's sixth shot on most pictures, and they flickered between their own vector and
    // the camera's until the next shot cut the camera.
    {
        Matrix vp{};
        vp[0] = vp[5] = 1.7f;  // the picture's scale: a view of about sixty degrees
        vp[11] = 1.0f;         // clip w = depth
        vp[14] = 1.0f;         // clip z = near plane: ndc z = 1 / depth
        auto carAt = [](float x, float z, float yawDegrees) {
            const float a = yawDegrees * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
            Matrix m = Identity();
            m[0] = c; m[2] = s;
            m[8] = -s; m[10] = c;
            m[12] = x; m[14] = z;
            return m;
        };
        // Also a kilometre out from the map origin, where the car's yaw turns its position around the
        // origin too: the translation of inverse(now) * before read 15 m for that 0.8 degree turn and
        // refused every turning car.
        Vehicle driving;
        driving.id = 55;
        driving.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0xB000, 0xC000 });
        driving.world = carAt(1076.0f, 30.0f, 170.0f);
        g_guestPictures.store(700);
        g_drawBufferCount = 1;
        g_drawBuffers[0] = 0xB008;
        Publish(identity, vp, { driving }, false, {});  // the ring's first picture is a cut: nothing is recorded
        NoteGuestSwap();
        for (int i = 0; i < 4; i++)
        {
            driving.world = carAt(1076.0f + 0.93f * float(i + 1), 30.0f - 0.15f * float(i + 1), 170.0f + 2.0f * float(i + 1));
            Publish(identity, vp, { driving }, false, {});
            const uint64_t picture = g_guestPictures.load();
            assert(NoteDraw(picture, 9, Multiply(driving.world, vp), drawn, LookupPictures(picture)) == DrawMotion::Moving);
            NoteGuestSwap();
        }
        // A scripted placement (a 318 m step) is still refused.
        driving.world = carAt(1076.0f + 0.93f * 5.0f + 318.0f, 30.0f - 0.15f * 5.0f, 180.0f);
        Publish(identity, vp, { driving }, false, {});
        assert(NoteDraw(g_guestPictures.load(), 9, Multiply(driving.world, vp), drawn, LookupPictures(g_guestPictures.load())) == DrawMotion::Static);
        // A slow picture covering fifteen simulation steps, in which a car at road speed crosses 10 m
        // (a cutscene picture did, and the fixed 6 m a picture refused it for six pictures). The limit
        // scales with the steps; the same 10 m over one step is still a placement.
        NoteGuestSwap();
        double worldStep = 100.0;
        Publish(identity, vp, { driving }, false, {}, 0, worldStep);
        NoteGuestSwap();
        worldStep += 15.0;
        driving.world = carAt(1076.0f + 0.93f * 5.0f + 318.0f + 10.0f, 30.0f - 0.15f * 5.0f, 186.0f);
        Publish(identity, vp, { driving }, false, {}, 0, worldStep);
        assert(NoteDraw(g_guestPictures.load(), 9, Multiply(driving.world, vp), drawn, LookupPictures(g_guestPictures.load())) == DrawMotion::Moving);
        NoteGuestSwap();
        worldStep += 1.0;
        driving.world = carAt(1076.0f + 0.93f * 5.0f + 318.0f + 20.0f, 30.0f - 0.15f * 5.0f, 192.0f);
        Publish(identity, vp, { driving }, false, {}, 0, worldStep);
        assert(NoteDraw(g_guestPictures.load(), 9, Multiply(driving.world, vp), drawn, LookupPictures(g_guestPictures.load())) == DrawMotion::Static);
    }
}

// AnyCarOwnsDraw asks the picture's merged part tables (PictureSnapshot::owned): the union of
// every listed car's ranges, overlapping and touching ones merged, rebuilt with the snapshot.
static void CheckMergedOwnership()
{
    using namespace motionvectors;
    const Matrix identity = Identity();
    Vehicle a, b, c, noTable;
    a.id = 81;
    a.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x5000, 0x6000, 0x8000, 0x9000 });
    a.world[12] = 10.0f;
    b.id = 82;
    b.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x5800, 0x9000, 0xA000, 0xA100 });
    b.world[12] = -10.0f;
    c.id = 84;
    c.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x6000, 0x7000 });
    c.world[12] = 30.0f;
    noTable.id = 83;
    noTable.world[12] = 20.0f;
    g_guestPictures.store(800);
    // Union: [0x5000, 0x9000) (a, b and c together) and [0xA000, 0xA100).
    Publish(identity, identity, { a, b, c, noTable }, false, {});
    const PictureCache& merged = LookupPictures(800);
    g_drawBufferCount = 2;
    g_drawBuffers[0] = 0x4FFC;
    g_drawBuffers[1] = 0x9000;  // past the end of the merged range
    assert(!AnyCarOwnsDraw(800, merged));
    g_drawBuffers[0] = 0x6000;  // the high end of a's first range, which only b and c own
    g_drawBuffers[1] = 0xA100;
    assert(AnyCarOwnsDraw(800, merged));
    g_drawBuffers[0] = 0xA100;  // one past the end of the last range
    g_drawBuffers[1] = 0x9FFC;  // the gap between [0x5000, 0x9000) and [0xA000, 0xA100)
    assert(!AnyCarOwnsDraw(800, merged));
    g_drawBuffers[0] = 0xA0FC;
    assert(AnyCarOwnsDraw(800, merged));
    g_drawBuffers[0] = 0x6FFC;  // c's range, touching a's
    assert(AnyCarOwnsDraw(800, merged));
    // A republished picture rebuilds the merged table.
    b.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0xC000, 0xC100 });
    Publish(identity, identity, { a, b, c, noTable }, false, {});
    LookupPictures(800);
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0xA0FC;
    assert(!AnyCarOwnsDraw(800, merged));
    g_drawBuffers[0] = 0x5004;
    assert(AnyCarOwnsDraw(800, merged));
    g_drawBuffers[0] = 0xC080;
    assert(AnyCarOwnsDraw(800, merged));
    // A picture whose ring slot is reused is gone from the cache, and owns nothing.
    g_guestPictures.store(816);
    Publish(identity, identity, {}, false, {});
    LookupPictures(816);
    assert(!merged.Find(800));
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0x5004;
    assert(!AnyCarOwnsDraw(800, merged));
    // The strict-shader skip asks ownership over the draw's picture and its two neighbours
    // (VehicleLocalMotion matches against frame-1, frame, frame+1).
    g_guestPictures.store(900);
    Publish(identity, identity, { a }, false, {});
    const PictureCache& nearCache = LookupPictures(900);
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0x5004;
    assert(AnyCarOwnsDrawNear(899, nearCache));
    assert(AnyCarOwnsDrawNear(900, nearCache));
    assert(AnyCarOwnsDrawNear(901, nearCache));
    assert(!AnyCarOwnsDrawNear(903, nearCache));
    assert(!AnyCarOwnsDrawNear(897, nearCache));
    g_drawBuffers[0] = 0xA0FC;
    assert(!AnyCarOwnsDrawNear(900, nearCache));
}

static void CheckIndependentViews()
{
    using namespace motionvectors;
    const Matrix identity = Identity();
    Matrix top = identity, bottom = identity;
    g_guestPictures.store(400);
    Publish(identity, top, {}, false, {}, 0);
    Publish(identity, bottom, {}, true, {}, 1);
    NoteGuestSwap();
    top[12] = 0.01f;
    bottom[13] = -0.02f;
    Publish(identity, top, {}, false, {}, 0);
    Publish(identity, bottom, {}, true, {}, 1);
    CameraMotion first, second;
    assert(LookupCameraMotion(401, first, 0) && !first.cut);
    assert(LookupCameraMotion(401, second, 1) && !second.cut);
    assert(first.reprojection == Reprojection(top, identity));
    assert(second.reprojection == Reprojection(bottom, identity));
    BlurMotion blur;
    assert(LookupBlurMotion(401, blur, 1) && blur.nitrous);
    assert(LookupPictures(401, 0).Find(401)->entry.viewProjection == top);
    assert(LookupPictures(401, 1).Find(401)->entry.viewProjection == bottom);
    assert(LookupPictures(401, 2).Find(401)->entry.viewProjection == top);  // out-of-range view falls back to 0

    // A view absent for a picture must not acquire either stale or other-view motion.
    NoteGuestSwap();
    Publish(identity, top, {}, false, {}, 0);
    assert(!LookupCameraMotion(402, second, 1));
    NoteGuestSwap();
    Publish(identity, bottom, {}, false, {}, 1);
    assert(LookupCameraMotion(403, second, 1) && second.cut);
    assert(second.reprojection == identity);
    assert(!LookupCameraMotion(403, second, 2));

    Vehicle car;
    car.id = 73;
    car.world[12] = 10.0f;
    car.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x1000, 0x2000 });
    const Matrix before = car.world;
    g_guestPictures.store(410);
    Publish(identity, identity, { car }, false, {}, 0);
    Publish(identity, bottom, { car }, false, {}, 1);
    NoteGuestSwap();
    car.world[12] = 11.0f;
    Publish(identity, identity, { car }, false, {}, 0);
    Publish(identity, bottom, { car }, false, {}, 1);
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0x1008;
    for (size_t i = 0; i < 2; ++i)
    {
        const Matrix vp = i == 0 ? identity : bottom;
        const Matrix clip = Multiply(car.world, vp);
        Matrix inverseClip, result;
        assert(Inverse(clip, inverseClip));
        assert(NoteDraw(411, 456, clip, result, LookupPictures(411, i)) == DrawMotion::Moving);
        assert(result == Multiply(inverseClip, Multiply(before, vp)));
    }
}

static void CheckUnevenPacing()
{
    using namespace motionvectors;
    // How many simulation steps a picture covers: unknown (-1) is one, and a counter that restarted
    // (a race, a load) or a stall is one too; two pictures of one step are half each.
    assert(StepCount(-1.0, 5.0) == 1.0f && StepCount(5.0, -1.0) == 1.0f);
    assert(StepCount(5.0, 4.0) == 1.0f);
    assert(StepCount(8.0, 5.0) == 3.0f);
    assert(StepCount(5.0, 5.0) == 0.5f);
    assert(StepCount(4.0, 5.0) == 1.0f);   // the counter restarted
    assert(StepCount(100.0, 5.0) == 1.0f);  // a stall, not a picture
    // A car's motion limit scales by the raw steps between its two pictures, slow pictures past eight
    // included, bounded so a stall cannot pass any placement.
    assert(PictureSteps(10.0, 5.0) == 5.0f);
    assert(PictureSteps(115.0, 100.0) == 15.0f);
    assert(PictureSteps(5.0, 5.0) == 1.0f);  // frozen counter (a cutscene) with no time: one step
    assert(PictureSteps(4.0, 5.0) == 1.0f);
    assert(PictureSteps(-1.0, 5.0) == 1.0f);
    assert(PictureSteps(1000.0, 5.0) == 32.0f);
    // A cutscene freezes the step counter, so the time between pictures gives the steps (a 30 fps
    // picture covers 2 steps; the gate then allows 12 m / 120 deg there instead of 3 m / 30 deg).
    assert(std::fabs(PictureSteps(0.0, 0.0, 10.0 / 30.0, 10.0 / 30.0 - 1.0 / 30.0) - 2.0f) < 0.01f);
    assert(std::fabs(PictureSteps(0.0, 0.0, 10.0 + 1.0 / 60.0, 10.0) - 1.0f) < 0.01f);
    assert(PictureSteps(0.0, 0.0, 10.0 + 0.007, 10.0) == 1.0f);  // jitter never shrinks below one step
    assert(PictureSteps(0.0, 0.0, 33.0, 1.0) == 32.0f);

    // A camera moving at a steady 1 m a step, its pictures drawn every step or with steps skipped
    // (the game raises its render skip under load, so a picture then covers three steps and three
    // metres) and at a tenth of that (so the spike rule is quiet): neither is a cut, and the raw
    // step is the picture's own, because the intervals differ but the speed does not. The reprojection
    // the blur uses is the temporal blend of the last pictures' steps (Publish): it moves partway to
    // each picture's step and settles on the average speed instead of following the three-times swing.
    g_guestPictures.store(1000);
    {
        const Matrix view = Identity();
        Publish(view, view, {}, false, {}, 0, 0.0);
    }
    double worldStep = 0.0;
    float metres = 0.0f;
    float previousSmoothed = 0.0f;
    float rawSum = 0.0f, smoothedSum = 0.0f;
    for (int i = 1; i <= 10; i++)
    {
        const float steps = (i % 2) ? 3.0f : 1.0f;  // 3,1,3,1...: 30 and 60 pictures a second
        metres += 0.01f * steps;
        worldStep += double(steps);
        Matrix view = Identity();
        view[12] = metres;
        NoteGuestSwap();
        Publish(view, view, {}, false, {}, 0, worldStep);
        const uint64_t picture = g_guestPictures.load();
        CameraMotion camera;
        assert(LookupCameraMotion(picture, camera));
        assert(!camera.cut);  // the same speed in more steps is not a jump
        const float actual = camera.reprojection[12];
        assert(std::fabs(std::fabs(actual) - 0.01f * steps) < 1e-5f);
        const float smoothed = LookupSmoothed(picture)[12];
        // The blend moves from the previous smoothed value towards this picture's actual step, by
        // a fraction of the distance.
        assert((smoothed - previousSmoothed) * (actual - previousSmoothed) >= 0.0f);
        assert(std::fabs(smoothed - previousSmoothed) <= std::fabs(actual - previousSmoothed) + 1e-6f);
        previousSmoothed = smoothed;
        rawSum += actual;
        smoothedSum += smoothed;
    }
    // Over the ten pictures the blend keeps the average speed, not the alternating 3x steps.
    assert(std::fabs(smoothedSum - rawSum) / 10.0f < 5e-3f);

    // A car at a steady speed whose camera shakes: the road's blur is the driving's, and it stays even. The shake
    // must not swing it: sizing the whole step by how far the middle of the picture moved, which is nearly all
    // turning, made it up to twice as long or half as long from one picture to the next.
    g_guestPictures.store(1500);
    {
        // 50 m/s at 60 pictures a second; a yaw and pitch shake of a few thousandths of a radian, never the same
        // twice; a perspective view (near 0.5 m, 60 degrees across at 16:9).
        const float focal = 1.0f / std::tan(0.5f * 60.0f * 3.14159265f / 180.0f);
        Matrix projection{};
        projection[0] = focal;
        projection[5] = focal * 16.0f / 9.0f;
        projection[10] = 10000.0f / (10000.0f - 0.5f);
        projection[11] = 1.0f;
        projection[14] = -0.5f * projection[10];
        // Where a point the picture shows at (x, y), 25 m off, stood in the picture before: how far it moved, in pixels.
        const auto movedAt = [&](const Matrix& reprojection, float x, float y) {
            const float z = projection[10] + projection[14] / 25.0f;
            float q[4];
            for (int k = 0; k < 4; k++)
                q[k] = x * reprojection[k] + y * reprojection[4 + k] + z * reprojection[8 + k] + reprojection[12 + k];
            return std::hypot((q[0] / q[3] - x) * 640.0f, (q[1] / q[3] - y) * 360.0f);
        };
        std::vector<float> road;
        for (int i = 0; i < 120; i++)
        {
            const float yaw = 0.0016f * std::sin(float(i) * 1.9f) + 0.0011f * std::sin(float(i) * 0.77f);
            const float pitch = 0.0012f * std::sin(float(i) * 2.3f + 1.0f);
            const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
            const float way = float(i) * 50.0f / 60.0f;  // along z; the view moves the world the other way
            // world -> view: back by the way, then turned by the yaw and the pitch
            Matrix back = Identity(), turn = Identity(), nod = Identity();
            back[14] = -way;
            turn[0] = cy; turn[2] = sy; turn[8] = -sy; turn[10] = cy;
            nod[5] = cp; nod[6] = sp; nod[9] = -sp; nod[10] = cp;
            const Matrix view = Multiply(Multiply(back, turn), nod);
            NoteGuestSwap();
            Publish(view, Multiply(view, projection), {}, false, {}, 0, 5000.0 + i);
            if (i >= 20)
                road.push_back(movedAt(LookupSmoothed(g_guestPictures.load()), 0.7f, -0.35f));
        }
        const float mean = std::accumulate(road.begin(), road.end(), 0.0f) / float(road.size());
        float squares = 0.0f;
        for (float v : road)
            squares += (v - mean) * (v - mean);
        const float swing = std::sqrt(squares / float(road.size())) / mean;
        printf("steady driving with a shaking camera: the road beside the car blurs %.1f px, swinging by %.1f%%\n", mean, 100.0f * swing);
        assert(mean > 10.0f && mean < 25.0f);
        assert(swing < 0.08f);
    }

    // The same distance declared as one step is a jump: the scaling is what tells them apart.
    // (The view-projection stays put here, so only the physical jump can cut: 12 m in three steps
    // is 4 m a step and passes, 12 m in one step is over the 8 m a picture limt.)
    g_guestPictures.store(2000);
    worldStep = 100.0;
    {
        Matrix view = Identity();
        Publish(view, view, {}, false, {}, 0, worldStep);
    }
    NoteGuestSwap();
    worldStep += 3.0;
    {
        Matrix view = Identity();
        view[12] = 12.0f;  // 12 m over three steps
        Publish(view, Identity(), {}, false, {}, 0, worldStep);
        CameraMotion camera;
        assert(LookupCameraMotion(g_guestPictures.load(), camera));
        assert(!camera.cut);
    }
    NoteGuestSwap();
    worldStep += 1.0;
    {
        Matrix view = Identity();
        view[12] = 24.0f;  // 12 m over one step
        Publish(view, Identity(), {}, false, {}, 0, worldStep);
        CameraMotion camera;
        assert(LookupCameraMotion(g_guestPictures.load(), camera));
        assert(camera.cut);
    }
}

// Smooth Motion's in-between and real pictures split a world step: their fraction of the step
// scales the camera cut limit instead of StepCount's half step for an unchanged world counter.
static void CheckSmoothMotionCameraStep()
{
    using namespace motionvectors;
    g_guestPictures.store(3000);
    double worldStep = 100.0;
    auto publish = [&](float x, float pictureStep) {
        Matrix view = Identity();
        view[12] = x;
        Publish(view, Identity(), {}, false, {}, 0, worldStep, -1.0f, pictureStep);
        const uint64_t picture = g_guestPictures.load();
        NoteGuestSwap();
        return picture;
    };
    publish(0.0f, 0.0f);
    float x = 0.0f;
    for (int i = 0; i < 10; i++)
    {
        worldStep += 1.0;
        x += 4.0f;  // 4 m a step: the baseline
        const uint64_t picture = publish(x, 0.0f);
        CameraMotion camera;
        assert(LookupCameraMotion(picture, camera) && !camera.cut);
    }
    // A quarter step of the step counter (the in-between picture): 2.5 m over it is over the
    // quarter step's 2 m cut limit (8 m a step), while the unchanged world counter's half step
    // would allow 4 m and the baseline's 4 m a step does not make it a speed spike.
    const uint64_t between = publish(x + 2.5f, 0.25f);
    CameraMotion camera;
    assert(LookupCameraMotion(between, camera) && camera.cut);
}

// A camera change is a new camera, whose motion the old baseline knows nothing about. A cutscene
// shot tracks at 1.5 m a picture after a near-static shot: that is far more than ten times the old
// baseline, and while a picture the spike rule refuses does not update the baseline, every picture
// of the shot was refused and the shot stayed a cut for its whole length. Its first picture sets
// the new baseline (the picture of the camera change is the cut) and the rest is the shot's motion.
static void CheckNewCameraBaseline()
{
    using namespace motionvectors;
    g_guestPictures.store(5000);
    double worldStep = 1000.0;
    auto publish = [&](float x) {
        Matrix view = Identity();
        view[12] = x;
        Publish(view, view, {}, false, {}, 0, worldStep);
        const uint64_t picture = g_guestPictures.load();
        NoteGuestSwap();
        worldStep += 1.0;
        return picture;
    };
    CameraMotion camera;
    publish(0.0f);  // the ring's first picture: nothing before it
    uint64_t still = 0;
    for (int i = 0; i < 30; i++)
        still = publish(0.0f);  // a still camera: the baseline settles to its floor
    assert(LookupCameraMotion(still, camera) && !camera.cut);

    const uint64_t changed = publish(60.0f);  // the camera is 60 m away: a cut
    assert(LookupCameraMotion(changed, camera) && camera.cut);

    float x = 60.0f;
    for (int i = 0; i < 10; i++)
    {
        x += 1.5f;  // the new camera tracks at 1.5 m a picture
        const uint64_t picture = publish(x);
        assert(LookupCameraMotion(picture, camera));
        assert(!camera.cut);  // the shot's own motion, not a spike
    }
}

// Which car a part of a car belongs to, when the cars of its model are within reach of it. The
// engine's list is in the order the cars were made, so a part's place in it says nothing about which
// of them it is drawn at, and twelve of a jam's cars of one model (which owns the same buffers) are
// enough to fill a list taken in that order: the part must still find its own car.
static void CheckVehiclePartOwnership()
{
    using namespace motionvectors;
    auto at = [](float x, float y, float z) {
        Matrix m = Identity();
        m[12] = x;
        m[13] = y;
        m[14] = z;
        return m;
    };
    const auto model = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x800, 0x2000 });
    auto addCar = [](PictureCache& cache, uint64_t frame, uint32_t id, const Matrix& world, std::shared_ptr<const std::vector<uint32_t>> buffers) {
        PictureSnapshot& p = cache.pictures[frame % cache.pictures.size()];
        if (p.entry.picture != frame)
        {
            p = PictureSnapshot{};
            p.entry.picture = frame;
            p.valid = true;
        }
        Vehicle v;
        v.id = id;
        v.world = world;
        v.buffers = std::move(buffers);
        p.entry.vehicles.push_back(v);
        VehicleTransform transform{};
        assert(Inverse(world, transform.inverseWorld));
        transform.axisLengths[0] = transform.axisLengths[1] = transform.axisLengths[2] = 1.0f;
        transform.valid = true;
        p.vehicles.push_back(transform);
    };
    auto still = [](const Matrix& reprojection) {
        return std::fabs(reprojection[12]) < 1e-3f && std::fabs(reprojection[13]) < 1e-3f && std::fabs(reprojection[14]) < 1e-3f;
    };
    g_drawBuffers[0] = 0x1000;
    g_drawBufferCount = 1;

    // Fourteen cars of one model around the part (two rows of seven, all inside the eight metres a
    // part of a car can be from it), all of them moving, listed before the car the part is drawn at.
    // Nothing but the part's distance to each of them says which is its own, and its own is still.
    {
        PictureCache cache;
        cache.viewIndex = 0;
        for (const uint64_t frame : { 99ull, 100ull })
        {
            const float moved = frame == 99 ? 0.0f : 0.5f;
            for (int i = 0; i < 14; i++)
                addCar(cache, frame, uint32_t(100 + i), at(1.0f + float(i % 7) + moved, i < 7 ? 2.0f : -2.0f, 0.0f), model);
            addCar(cache, frame, 50, at(0.0f, 0.0f, 0.0f), model);
        }
        Matrix reprojection;
        assert(VehicleLocalMotion(100, 0x5000, at(0.4f, 0.0f, 0.0f), reprojection, cache));
        assert(still(reprojection));
    }
    // A render-list entry not placed (zero/near-zero matrix at the origin) is not a vehicle: its
    // at-origin ownership must not claim static scenery at the origin.
    {
        Matrix origin = Identity();
        assert(!VehicleWorldPlaced(origin));
        Matrix tiny = Identity();
        tiny[0] = tiny[5] = tiny[10] = 0.01f;
        assert(!VehicleWorldPlaced(tiny));
        Matrix bogusScale = Identity();
        bogusScale[0] = 7.87f;
        bogusScale[5] = 6.86f;
        bogusScale[10] = 31.03f;
        bogusScale[12] = 0.2f;
        bogusScale[13] = 0.1f;
        assert(!VehicleWorldPlaced(bogusScale));
        Matrix placed = at(1000.0f, -500.0f, 100.0f);
        assert(VehicleWorldPlaced(placed));
        Matrix nearOrigin = placed;
        nearOrigin[12] = 0.5f;
        nearOrigin[13] = nearOrigin[14] = 0.0f;
        assert(!VehicleWorldPlaced(nearOrigin));
    }
    g_drawBufferCount = 0;
}

// A car owns only the draws that use its part-table buffers: a prop or a smackable inside a passing
// car's box (or even at its origin) is not a part of the car, whatever its shader. A vehicle with no
// part table (the police helicopter: per-picture vertex data outside its model block) still owns a
// draw at its own origin, but only with a non-strict shader.
static void CheckVehicleOwnershipIsBuffersOnly()
{
    using namespace motionvectors;
    auto at = [](float x, float y, float z) {
        Matrix m = Identity();
        m[12] = x;
        m[13] = y;
        m[14] = z;
        return m;
    };
    const auto table = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x800, 0x2000 });
    auto add = [](PictureCache& cache, uint64_t frame, uint32_t id, const Matrix& world, std::shared_ptr<const std::vector<uint32_t>> buffers) {
        PictureSnapshot& p = cache.pictures[frame % cache.pictures.size()];
        Vehicle car;
        car.id = id;
        car.world = world;
        car.buffers = std::move(buffers);
        p.entry.vehicles.push_back(car);
        VehicleTransform transform{};
        assert(Inverse(world, transform.inverseWorld));
        transform.axisLengths[0] = transform.axisLengths[1] = transform.axisLengths[2] = 1.0f;
        transform.valid = true;
        p.vehicles.push_back(transform);
    };
    PictureCache cache;
    cache.viewIndex = 0;
    for (const uint64_t frame : { 100ull, 101ull })
    {
        PictureSnapshot& p = cache.pictures[frame % cache.pictures.size()];
        p = PictureSnapshot{};
        p.entry.picture = frame;
        p.valid = true;
        const float moved = frame == 100 ? 0.0f : 0.5f;
        add(cache, frame, 7, at(moved, 0.0f, 0.0f), table);             // a car with a part table
        add(cache, frame, 8, at(10.0f + moved, 0.0f, 0.0f), nullptr);   // the helicopter (no part table)
    }
    for (auto& cars : g_localCars)
        cars.clear();
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0x9000;  // in neither table
    Matrix reprojection;
    // Inside the moving car's box (1.1 m from its origin): neither an ordinary nor a strict (wheel/prop)
    // shader may claim it.
    for (const bool strict : { false, true })
    {
        g_strictOwnership = strict;
        assert(!VehicleLocalMotion(101, 0x5000, at(1.5f, 0.0f, 0.5f), reprojection, cache));
    }
    // At the car's own origin: the origin exception is the helicopter's, not a strict shader's.
    g_strictOwnership = false;
    assert(VehicleLocalMotion(101, 0x5000, at(0.5f, 0.0f, 0.0f), reprojection, cache));
    g_strictOwnership = true;
    assert(!VehicleLocalMotion(101, 0x5000, at(0.5f, 0.0f, 0.0f), reprojection, cache));
    // The helicopter (non-strict shader, no part table): owned at its origin, not from its box.
    g_strictOwnership = false;
    assert(VehicleLocalMotion(101, 0x5000, at(10.5f, 0.0f, 0.0f), reprojection, cache));
    assert(!VehicleLocalMotion(101, 0x5000, at(11.5f, 0.0f, 0.5f), reprojection, cache));
    g_strictOwnership = false;
    // The arrest cutscene's police car (a8d94fb0, 2026-12-22 17:20 run): its part table is known but does
    // not cover its wheels' vertex buffers. A wheel-like draw sitting on one of the car's own wheel hubs
    // (from the game's car object) is still its wheel; a prop in the car's box is not, whatever its hub.
    {
        Vehicle car;
        car.id = 9;
        car.world = Identity();
        car.buffers = table;
        car.tailLow = 0x9000;  // its highest solid has no known end; the wheels' buffer lies in its block
        car.tailLimit = car.tailLow + Vehicle::kTailSpan;
        // The car object's wheel positions: x/y at the wheels, z 0 (as the game reports them); the wheel
        // draws' local origins sit at the hubs below that (z -0.55 here).
        const float hubs[4][3] = { { -1.3f, 0.95f, 0.0f }, { -1.3f, -0.95f, 0.0f }, { 1.8f, 0.95f, 0.0f }, { 1.8f, -0.95f, 0.0f } };
        assert(BoxFromWheels(hubs, 0.35f, car));
        PictureCache hubCache;
        hubCache.viewIndex = 0;
        for (const uint64_t frame : { 200ull, 201ull })
        {
            PictureSnapshot& p = hubCache.pictures[frame % hubCache.pictures.size()];
            p = PictureSnapshot{};
            p.entry.picture = frame;
            p.valid = true;
            p.entry.vehicles.push_back(car);
            VehicleTransform t{};
            assert(Inverse(car.world, t.inverseWorld));
            t.axisLengths[0] = t.axisLengths[1] = t.axisLengths[2] = 1.0f;
            t.valid = true;
            p.vehicles.push_back(t);
        }
        for (auto& cars : g_localCars)
            cars.clear();
        g_drawBufferCount = 1;
        g_drawBuffers[0] = 0x9000;  // in neither table
        g_strictOwnership = false;
        assert(VehicleLocalMotion(201, 0x5000, at(1.8f, 0.95f, -0.55f), reprojection, hubCache));   // right front wheel hub
        assert(VehicleLocalMotion(201, 0x5000, at(-1.3f, -0.95f, -0.55f), reprojection, hubCache));  // left rear wheel hub
        assert(!VehicleLocalMotion(201, 0x5000, at(1.0f, 0.5f, 0.0f), reprojection, hubCache));      // wheel-like hub, not a wheel of the car
        assert(!VehicleLocalMotion(201, 0x5000, at(1.8f, 1.5f, -0.55f), reprojection, hubCache));    // 0.55 m off the hub
        assert(!VehicleLocalMotion(201, 0x5000, at(-0.5f, 0.95f, -0.55f), reprojection, hubCache));  // 0.8 m off the hub
        assert(!VehicleLocalMotion(201, 0x5000, at(1.8f, 0.95f, 0.5f), reprojection, hubCache));     // above the wheel, not at it
        g_strictOwnership = true;
        assert(!VehicleLocalMotion(201, 0x5000, at(1.8f, 0.95f, -0.55f), reprojection, hubCache));   // strict (scenery-drawing) shader: never
        g_strictOwnership = false;
        // A prop or smackable at the very same wheel hub, but its vertex buffer is in its own block (not
        // in the car's unbounded tail solid): never claimed.
        g_drawBuffers[0] = 0x30000;
        assert(!VehicleLocalMotion(201, 0x5000, at(1.8f, 0.95f, -0.55f), reprojection, hubCache));
        // A car without an unbounded tail solid (every solid bounded, tailLow 0) gets nothing from the hub
        // rule: the wheels were either owned by its ranges or are not its business.
        for (uint64_t frame : { 200ull, 201ull })
            hubCache.pictures[frame % hubCache.pictures.size()].entry.vehicles[0].tailLow = 0;
        g_drawBuffers[0] = 0x9000;
        assert(!VehicleLocalMotion(201, 0x5000, at(1.8f, 0.95f, -0.55f), reprojection, hubCache));
        for (auto& cars : g_localCars)
            cars.clear();
    }
    g_drawBufferCount = 0;
    for (auto& cars : g_localCars)
        cars.clear();
}

// renderer.cpp's Draw, comments left out (as depth_only_test).
static std::string RendererDrawBody(const std::string& source)
{
    std::string code;
    std::istringstream in(source);
    for (std::string line; std::getline(in, line);)
    {
        size_t c = line.find("//");
        code += (c == std::string::npos ? line : line.substr(0, c)) + "\n";
    }
    size_t start = code.find("void Draw(uint32_t initiatorValue");
    if (start == std::string::npos)
        return {};
    size_t end = code.find("void Submit()", start);
    return code.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

static std::string SquashCode(const std::string& s)
{
    std::string r;
    for (char c : s)
        if (c != ' ' && c != '\n' && c != '\t' && c != '\r')
            r += c;
    return r;
}

// The camera's motion vectors must see the current world step even when Smooth Motion is off
// (s_step is only updated with s_render2); a stale step halves the cut limit.
static void CheckHfrCameraStep(const char* path)
{
    std::ifstream f(path);
    assert(f.good());
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string all = SquashCode(ss.str());
    assert(all.find("constdoubleworldStep=double(Step(base));") != std::string::npos);
    assert(all.find("AnchorCarSpeed(viewId-1,motionvectors::g_guestPictures.load(std::memory_order_relaxed),anchorId,anchorWorld,worldStep,pictureStep)") !=
        std::string::npos);
    assert(all.find("motionvectors::Publish(v,vp,std::move(vehicles),nitrous,game::g_pauseMenuSignal.Snapshot(),viewId-1,worldStep,carSpeed,pictureStep);") !=
        std::string::npos);
    // Smooth Motion blends each car updated before this frame's render, not only those whose
    // update happened after the step counter advanced (the player's car updates before it).
    assert(all.find("if(!car.updated)") != std::string::npos);
    assert(all.find("if(car.step!=s_step)continue;") == std::string::npos);
    assert(all.find("car.updated=true;") != std::string::npos);
    assert(all.find("car.updated=false;") != std::string::npos);
    // The vehicle list publishes the drawn render matrix (+816) for every picture, not +52 on
    // real pictures: HFR blends +816 and the render update derives it from +52, so mixing the two
    // across Smooth Motion pictures made parts miss their pose.
    assert(all.find("Load(base,object+kCarMatrix,car.world.data());") != std::string::npos);
    assert(all.find("car.unblended=!motionvectors::VehicleWorldPlaced(car.world);if(bodyMatrix&&car.unblended)Load(base,bodyMatrix,car.world.data());") !=
        std::string::npos);
    assert(all.find("if(!motionvectors::VehicleWorldPlaced(car.world))continue;") != std::string::npos);
    assert(all.find("between?object+kCarMatrix") == std::string::npos);
    // The helicopter's drawn matrix (+368) is copied from +52 by its render update
    // (sub_824EB188); HFR records and blends it like a car's +816, and the vehicle list
    // publishes the drawn (+368) matrix so motion vectors follow the interpolated pose.
    assert(all.find("kHeliDraw=0x824EB340") != std::string::npos);
    assert(all.find("kHeliVtableDraw=12") != std::string::npos);
    assert(all.find("SB_HOOK(sub_824EB188)") != std::string::npos);
    assert(all.find("heli.updated=true;") != std::string::npos);
    assert(all.find("Save(base,object+kHeliMatrix,64);Store(base,object+kHeliMatrix,blended);") != std::string::npos);
    assert(all.find("constuint32_tvtable=PPC_LOAD_U32(object);if(vtable&&GuestRange(vtable,kHeliVtableDraw+4)&&"
        "PPC_LOAD_U32(vtable+kHeliVtableDraw)==region::Addr(kHeliDraw))Load(base,object+kHeliMatrix,car.world.data());"
        "elseLoad(base,object+kCarMatrix,car.world.data());") != std::string::npos);
}

// A paused picture holds the velocity image the blur reads (BlurPause): its scene draws still attach
// a velocity target, of the same format, and keep the velocity shader variant, so they use the
// pipelines the running game already compiled instead of new plain ones skipped while they compile.
static void CheckRendererPausedVelocity(const char* path)
{
    std::ifstream f(path);
    assert(f.good());
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string source = ss.str();
    const std::string draw = SquashCode(RendererDrawBody(source));
    assert(!draw.empty());
    std::string code;
    {
        std::istringstream in(source);
        for (std::string line; std::getline(in, line);)
        {
            size_t c = line.find("//");
            code += (c == std::string::npos ? line : line.substr(0, c)) + "\n";
        }
    }
    const std::string all = SquashCode(code);
    // The blur spread loop tests the neighbour's object velocity before fetching its depth: most
    // probes are scenery, so the depth fetch is skipped there (both the pre-JFA and JFA loops).
    const std::string spreadDepth = "if(!(sbObjectN.x<100.0))continue;floatsbDepthN=textureLod(t2d_4,sbUvN,0.0).x;";
    const size_t firstSpread = all.find(spreadDepth);
    assert(firstSpread != std::string::npos && all.find(spreadDepth, firstSpread + 1) != std::string::npos);
    // The velocity attach/motion classification and its per-draw velocity data moved out of Draw into
    // AttachSceneVelocity / WriteVelocityDrawData (noinline helpers); the checks below read the file.
    assert(all.find("color[3]=velocityFrozen?HeldSceneVelocityTarget(depth->wide):SceneVelocityTarget(depth->wide);") !=
        std::string::npos);
    assert(all.find("color[3]==s_velocityTarget.get()||color[3]==s_heldVelocityTarget.get()") != std::string::npos);
    assert(draw.find("if(color[3]&&(color[3]==s_velocityTarget.get()||color[3]==s_heldVelocityTarget.get()))key.blend[3]=~0u;") !=
        std::string::npos);
    // The combine and cutscene composite fall back to their original pipeline while a blur
    // variant compiles or if it fails; motion-vector draws wait instead of skipping. Plain passes
    // rely on v0.2.9's pipeline wait rule (boot/loading frames wait in full).
    assert(all.find("constboolcombinePs=s_ps->hash==gpu::bloom::kCombinePs;") != std::string::npos);
    assert(draw.find("constboolcombineMotion=(combinePs||shotBlurDraw)&&(key.pad&kPipelineMotionMask)!=0;") != std::string::npos);
    assert(draw.find("constboolwaitPipeline=((key.pad&kPipelineMotionMask)!=0&&!combineMotion)||(sceneSurfaces&&motionBlurPerObject);") !=
        std::string::npos);
    assert(draw.find("if(combineMotion&&(pipelinePending||pipeline==VK_NULL_HANDLE))") != std::string::npos);
    assert(draw.find("key.pad&=~kPipelineMotionMask;") != std::string::npos);
    // Static opaque marker draws take the dedicated marker variant (writes only 1000): no
    // per-draw vehicle block and no forced constants upload. The vehicle velocity variant's
    // marker path (skeletal fallback) still shares its fixed block through markerCached.
    assert(all.find("constboolmarkerOnly=vehicleIndex>=0&&!haveVehicleReprojection&&!skeletalDraw&&velocityMarker&&!velocityDraw;") !=
        std::string::npos);
    assert(all.find("constboolstaticMarker=(motionVariant&kPipelineVariantVelocityMarker)!=0&&!haveVehicleReprojection&&!skeletalDraw&&velocityMarker&&!velocityDraw;") !=
        std::string::npos);
    assert(all.find("constexpruint32_tkPipelineVariantVelocityMarker=128;") != std::string::npos);
    assert(all.find("if(variant&kPipelineVariantVelocityMarker)patch(kVehicleVelocityFind,kVelocityMarkerReplace);") != std::string::npos);
    assert(draw.find("constboolmarkerCached=markerOnly&&s_lastConstMarkerOnly&&s_lastConstMarkerSplit==splitNow;") != std::string::npos);
    assert(draw.find("((velocityDraw||(vehicleIndex>=0&&!staticMarker))&&!markerCached)") != std::string::npos);
    assert(draw.find("if(velocityDraw||(vehicleIndex>=0&&!staticMarker)||skeletalDraw)") != std::string::npos);
    assert(draw.find("if(vehicleIndex>=0&&!markerOnly)") != std::string::npos);
    assert(all.find("if(blurSetting!=s_motionBlurSetting){s_motionBlurSetting=blurSetting;s_waitPipelinesUntil=s_frame+120;}") !=
        std::string::npos);
    const size_t held = all.find("RenderTarget*HeldSceneVelocityTarget(boolwide)");
    assert(held != std::string::npos);
    const std::string heldBody = all.substr(held, all.find("returnrt;", held) - held);
    assert(heldBody.find("CreateTarget(0,0,false,1280,wide,VK_FORMAT_R16G16_SFLOAT,720)") != std::string::npos);
    assert(heldBody.find("NoteWrite") == std::string::npos);  // the held image stays as the blur reads it
    // The camera's low-speed strength: only the static-scenery blur (not cutscene shots), applied
    // to the camera's translation only; its rotation (the far-plane flow) is not scaled by speed
    // but halved by a fixed factor (0.5), and above the threshold the blur is the motion alone.
    assert(all.find("sbVelocity=%ROT_STRENGTH%*sbRotation+sbStrength*(sbVelocity-sbRotation);") != std::string::npos);
    assert(all.find("vec2sbRotation=sbReprojectVelocity(sbNdc,1.0,sbSplit,sbBase);") != std::string::npos);
    assert(all.find("floatsbStrength=sbSpeed<0.0?1.0:mix(%SPEED_WEAK%,1.0,smoothstep(0.0,%SPEED_FULL%,sbSpeed));") != std::string::npos);
    assert(all.find("sbVelocityAt(sbUv,sbDepth0,sbIsObject,true)") != std::string::npos);
    assert(all.find("s=PutSpeedStrength(PutCameraKnee(std::move(s)));") != std::string::npos);
    assert(all.find("constexprfloatspeedFull=100.0f/3.6f;") != std::string::npos);
    assert(all.find("constexprfloatspeedWeak=0.35f;") != std::string::npos);
    assert(all.find("constexprfloatrotationStrength=0.5f;") != std::string::npos);
    assert(all.find("PutAll(s,\"%ROT_STRENGTH%\",rotationStrength);") != std::string::npos);
    // Velocities are clamped, not tested with isnan/isinf: Metal compiles its shaders with fast math
    // and may optimise those tests away. The clamp bounds a non-finite vector (the 40 px cap then
    // scales it down); the helper constant and the velocity-target literal are the same 16 pictures.
    assert(all.find("constfloatsbMaxVelocity=16.0;") != std::string::npos);
    assert(all.find("returnclamp(sbVelocity,vec2(-sbMaxVelocity),vec2(sbMaxVelocity));") != std::string::npos);
    assert(all.find("o_c3=vec4(clamp(sbVelocity,vec2(-16.0),vec2(16.0)),0.0,0.0);") != std::string::npos);
    assert(all.find("isnan(sbVelocity)") == std::string::npos && all.find("isinf(sbVelocity)") == std::string::npos);
    // A placeholder key is replaced wherever it appears, a GLSL comment as much as the code: one
    // left in the text is a syntax error when the shader compile runs (it blacked the composite).
    assert(all.find("pos=s.find(key,pos+text.size())") != std::string::npos);
    assert(all.find("PutAll(s,\"%SPEED_WEAK%\",speedWeak);") != std::string::npos);
    const size_t shotBlur = all.find("vec4sbShotBlur(");
    assert(shotBlur != std::string::npos);
    const std::string shotBlurBody = all.substr(shotBlur, all.find("returnsbWeight", shotBlur) - shotBlur);
    assert(shotBlurBody.find("sbStrength") == std::string::npos);
    assert(shotBlurBody.find("sbVelocityAt(sbUv,sbDepth0,sbIsObject,false)") != std::string::npos);
    // NFSMW_MV_JFA (default on): the JFA velocity dilation of the picture's object velocities
    // (640x360 grid, reach 1.0, perp 0.3, max trail 40 px, 5 flood passes) and the per-object blur
    // that reads it (kPipelineVariantJfaBlur: the dilated map's trail over the background, faked
    // transparency of the object gather at 0.5). One env switch turns all of it off for A/B runs
    // (NFSMW_MV_JFA=0): the blur then draws the pre-JFA variant (PerObjectBlur without the JFA
    // bit: the same shader, binding 31 only, the same pipeline) and no dilation runs at all.
    assert(all.find("constexpruint32_tkPipelineVariantJfaBlur=64;") != std::string::npos);
    assert(all.find("constexpruint32_tkPipelineMotionMask=0xFFu<<kPipelineMotionShift;") != std::string::npos);
    assert(all.find("key|=uint64_t(variant&0xFF)<<32;") != std::string::npos);
    assert(all.find("key|=uint64_t((bloomMask>>gpu::bloom::kSlotBits)&1)<<40;") != std::string::npos);
    assert(all.find("staticconstboolenabled=[]{constchar*v=std::getenv(\"NFSMW_MV_JFA\");constboolon=!v||v[0]!='0';") != std::string::npos);
    assert(all.find("constbooljfaBlurDraw=velocityViewDraw&&!shotBlurDraw&&JfaBlurEnabled();") != std::string::npos);
    assert(all.find("constuint32_textraPs2D=jfaBlurDraw?(1u<<kVelocityTextureBinding)|(1u<<kVelocityDilationBinding):velocityViewDraw?1u<<kVelocityTextureBinding:0u;") != std::string::npos);
    assert(all.find("if(jfaBlurDraw)motionVariant|=kPipelineVariantJfaBlur;") != std::string::npos);
    // The blur shader: only the JFA variant declares binding 30 and gets the JFA helpers and
    // replacement; the pre-JFA variant is patched exactly as before.
    assert(all.find("constbooljfaBlur=!shot&&(variant&kPipelineVariantJfaBlur)!=0;") != std::string::npos);
    assert(all.find("if(jfaBlur)glsl.insert(main,std::string(kVelocityTextureDeclaration)+std::string(kDilationTextureDeclaration));elseglsl.insert(main,kVelocityTextureDeclaration);") != std::string::npos);
    assert(all.find("std::stringhelpers=PerObjectBlurHelpers(shot);if(jfaBlur)helpers+=kJfaBlurHelpers;glsl.insert(main,helpers);") != std::string::npos);
    assert(all.find("elseif(jfaBlur)patch(kPerObjectBlurFind,JfaBlurReplacement((variant&kPipelineVariantLongShutter)!=0));elsepatch(kPerObjectBlurFind,PerObjectBlurReplacement((variant&kPipelineVariantLongShutter)!=0));") != std::string::npos);
    // The dilation map (binding 30) is bound like the velocity target (the held pause's map stays).
    assert(all.find("constexpruint32_tkVelocityDilationBinding=30;") != std::string::npos);
    assert(all.find("if(d==0&&n==kVelocityDilationBinding){ii.imageView=s_dilation.output.view&&s_velocityTarget&&s_blurPause[0].CanSampleImage(gpu::FrameCount(),s_velocityClearedPicture)?s_dilation.output.view:s_dummyVelocity.view;return;}") != std::string::npos);  // (a body for both ways through the slots, gpu/slot_bits.h)
    // The JFA compute shader: the squared seed score, the trail's reach and sideways cone.
    assert(all.find("constexpruint32_tkJfaGridDiv=2;constexprfloatkJfaReach=1.0f;constexprfloatkJfaPerp=0.3f;constexprfloatkJfaMaxTrail=40.0f;") != std::string::npos);
    assert(all.find("floatsbSeedScore(vec4seed,vec2pGuest)") != std::string::npos);
    assert(all.find("floatt=-dot(v,d)/v2;") != std::string::npos);
    assert(all.find("if(t<0.0||t>p.reach)return1e9;") != std::string::npos);
    assert(all.find("if(cr*cr>pt*pt*v2*v2)return1e9;") != std::string::npos);
    assert(all.find("push.step=int32_t(1u<<(s_dilation.passes-1-i));") != std::string::npos);
    // The dilation runs once per velocity picture, before the combine draw's pass starts.
    assert(all.find("if(s_dilation.picture==picture)return;") != std::string::npos);
    assert(all.find("if((motionVariant&kPipelineVariantJfaBlur)!=0&&((layout.psMasks[0]>>4u)&1u))RecordVelocityDilation(textureInfos[4]);") != std::string::npos);
    {
        const size_t dilationCall = draw.find("RecordVelocityDilation(textureInfos[4]);");
        const size_t beginPass = draw.find("BeginPass(color,depth,scissor);");
        assert(dilationCall != std::string::npos && beginPass != std::string::npos && dilationCall < beginPass);
    }
    // The JFA blur: a non-object pixel a covering object's trail reaches takes the object's colour
    // along its motion (sbTrailColor, kept taps only where the object's own velocity covers the
    // pixel back); the old spread runs only without a covering seed.
    assert(all.find("vec2sbDilated=sbDilatedAt(sbUv);") != std::string::npos);
    assert(all.find("boolsbTrail=!sbIsObject&&sbDilated.x<100.0;") != std::string::npos);
    assert(all.find("if(!sbIsObject&&!sbTrail)") != std::string::npos);
    // The trail is sampled symmetrically about the pixel like the object's own gather, only the taps
    // toward the silhouette count (sbF < 0.5), and the weight is softened by (2 - trans) to meet the
    // object's trans-blended rim without a step.
    assert(all.find("vec2sbS=sbClampView(sbUv+sbV*((sbF-0.5)*sbShutter),sbUv.y);") != std::string::npos);
    assert(all.find("if(sbF>=0.5||dot(sbAt*sbPictureSize,sbWn)<(1.0-2.0*sbF)*sbLen)continue;") != std::string::npos);
    assert(all.find("sbTrailWeight=min(1.0,sbTrailWeight*(2.0-sbTrans));") != std::string::npos);
    assert(all.find("vres.xyz=mix(vres.xyz,sbTrailColour,sbTrailWeight);") != std::string::npos);
    // Faked transparency (0.5): object pixels blend the static background behind them over their
    // own gather (taps further than the object, weighted by 10 x the relative nearness behind).
    assert(all.find("constfloatsbTrans=0.5;") != std::string::npos);
    assert(all.find("if(sbIsObject!=(sbObjectAt(sbS).x<100.0)){if(sbTrans>0.0&&sbIsObject&&sbDepth0>0.0&&sbDepthS>0.0&&sbDepthS>sbDepth0){") != std::string::npos);
    assert(all.find("floatsbBehind=clamp(10.0*(sbDepthS-sbDepth0)/(1.0-sbDepth0),0.0,1.0);") != std::string::npos);
    assert(all.find("sbBackSum+=textureLod(t2d_0,sbS,fetchLodBias(0u)).xyz*sbBehind;sbBackWeight+=sbBehind;") != std::string::npos);
    assert(all.find("if(sbBackWeight>0.0)vres.xyz=mix(vres.xyz,sbBackSum/sbBackWeight,sbTrans*sbBackWeight/float(sbN));") != std::string::npos);
    // Shutters: Short 0.4 (0.6 nitrous), Long 0.6 (1.0 nitrous), in both the per-object blur and shot blur.
    assert(all.find("constfloatshutter=longShutter?0.6f:0.4f;") != std::string::npos);
    assert(all.find("constfloatnitrousShutter=longShutter?1.0f:0.6f;") != std::string::npos);
    assert(all.find("longShutter?\"0.6\":\"0.4\"") != std::string::npos);
    assert(all.find("longShutter?\"1.0\":\"0.6\"") != std::string::npos);
    // The marker is the integer bit pattern 1, a subnormal float once bit-cast: compare the bits
    // (a float compare flushes it to zero on devices that flush subnormals: RADV lost every marker).
    assert(all.find("if(sbVehicleInfoBits(5u).x!=0u)") != std::string::npos);
    // The GPS direction arrow is drawn with a car wheel/prop shader (580d1cb7): its clip-matrix test
    // must come before the vehicle test, or the arrow is taken for a car part (NoteDraw) and falls
    // back to the camera's motion.
    const size_t arrowTest = all.find("if(arrow&&motionvectors::ArrowMotion(*arrow,clip(),reprojection))");
    const size_t vehicleTest = all.find("if(vehiclePart&&!skeletalDraw)");
    assert(arrowTest != std::string::npos && vehicleTest != std::string::npos && arrowTest < vehicleTest);
    // Strict (wheel/prop) shader draws only pass NoteDraw when a car of the picture or its neighbours
    // owns one of the draw's buffers; non-strict listed shaders keep the unconditional vehicle path.
    assert(all.find("constboolstrictShader=vertexShaderId==0x580d1cb7||vertexShaderId==0x4ad5b44a||vertexShaderId==0xabfb2daf;") !=
        std::string::npos);
    assert(all.find("constboolvehiclePart=listedShader?(!strictShader||motionvectors::AnyCarOwnsDrawNear(frame,pictures)):ownsCar;") !=
        std::string::npos);
    // Smackable props (barrels, fences, lightposts): a draw inside the ownership scope game/hfr.cpp's
    // sorted-playback hook brackets it with gets its own motion from NoteSmackableDraw, before the
    // vehicle path (the wheel shaders draw props and cars alike; the arrow test still comes first).
    const size_t smackableTest = all.find("constboolsmackable=initiator.source_select==xenos::SourceSelect::kDMA&&"
        "initiator.index_size==xenos::IndexFormat::kInt16&&"
        "motionvectors::SmackableScopeMatches(gpu::FrameCount(),dmaBase&0x1FFFFFFF,count);");
    const size_t smackableMotion = all.find("elseif(smackable)motion=motionvectors::NoteSmackableDraw(frame,"
        "s_vs->hash,dmaBase&0x1FFFFFFF,count,clip(),reprojection,pictures);");
    assert(smackableTest != std::string::npos && smackableMotion != std::string::npos);
    assert(arrowTest < smackableMotion && smackableMotion < vehicleTest);
}

// The GPS direction arrow (Gps::Render's own model): its draws are recognised by their clip matrix
// being the arrow matrix recorded for the picture times the picture's view-projection, and their
// motion is the arrow's own turn and pulse with the camera's: inverse(clip_now) * arrow_before * VP_before.
static void CheckArrowMotion()
{
    using namespace motionvectors;
    const Matrix identity = Identity();
    auto translate = [](float x, float y, float z) {
        Matrix m = Identity();
        m[12] = x; m[13] = y; m[14] = z;
        return m;
    };
    auto rotateZ = [](float degrees) {
        const float a = degrees * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
        Matrix m = Identity();
        m[0] = c; m[1] = s; m[4] = -s; m[5] = c;
        return m;
    };
    auto scaleXY = [](float sx, float sy) {
        Matrix m = Identity();
        m[0] = sx; m[5] = sy;
        return m;
    };
    NoteArrowModel(0x11223344u);
    // The arrow's own matrix: a fixed camera-space placement that turns and pulses.
    const Matrix arrow = translate(0.0f, 0.36f, 2.2f);
    const Matrix vp0 = translate(0.0f, 0.0f, 5.0f), vp1 = translate(0.2f, 0.1f, 5.0f);
    Matrix r;

    // First picture with the arrow: the draw is the arrow, but there is no picture before it to
    // compare with: anchored to the camera it has not moved on the screen (identity), and the
    // picture is recorded for the next one.
    g_guestPictures.store(900);
    Publish(identity, vp0, {}, false, {});
    NoteArrowRender(1, arrow);
    const Matrix clip0 = Multiply(arrow, vp0);
    assert(ArrowMotion(900, clip0, r, LookupPictures(900)) && r == identity);

    // Next picture: the arrow turned 12 degrees and pulsed, the camera moved. The draw's clip
    // matrix is its matrix times the picture's view-projection; its motion is its own and the
    // camera's together: inverse(clip_now) * arrow_before * VP_before.
    NoteGuestSwap();
    Publish(identity, vp1, {}, false, {});
    const Matrix turned = Multiply(Multiply(rotateZ(12.0f), scaleXY(1.15f, 0.85f)), arrow);
    NoteArrowRender(1, turned);
    const Matrix clip1 = Multiply(turned, vp1);
    assert(ArrowMotion(901, clip1, r, LookupPictures(901)));
    Matrix inverseClip1;
    assert(Inverse(clip1, inverseClip1));
    assert(r == Multiply(inverseClip1, Multiply(arrow, vp0)));

    // A point on the arrow's rim: through r, where the draw puts it now comes to where the arrow
    // put it in the picture before (the camera's motion included).
    const auto pointNdc = [](const Matrix& clip, float x, float y) {
        const float px = x * clip[0] + y * clip[4] + clip[12];
        const float py = x * clip[1] + y * clip[5] + clip[13];
        const float pw = x * clip[3] + y * clip[7] + clip[15];
        return std::array<float, 2>{ px / pw, py / pw };
    };
    const std::array<float, 2> now = pointNdc(clip1, 0.2f, 0.0f), before = pointNdc(clip0, 0.2f, 0.0f);
    const Matrix rim = Multiply(Matrix{ now[0], now[1], 0.0f, 1.0f }, r);
    assert(std::fabs(rim[0] - before[0]) < 1e-4f && std::fabs(rim[1] - before[1]) < 1e-4f);

    // Any other draw: a different matrix (the arrow's world matrix, but the camera's motion
    // only) is not the arrow's clip; nor is the right clip scaled or moved past the tolerance.
    assert(!ArrowMotion(901, Multiply(arrow, vp1), r, LookupPictures(901)));
    assert(!ArrowMotion(901, Multiply(scaleXY(2.0f, 2.0f), clip1), r, LookupPictures(901)));

    // The arrow not rendered in a picture (it is hidden): no record, so nothing is the arrow
    // there; drawn again in the next picture it has nothing to compare with (identity).
    NoteGuestSwap();
    Publish(identity, vp0, {}, false, {});
    const Matrix clip2 = Multiply(arrow, vp0);
    assert(!ArrowMotion(902, clip2, r, LookupPictures(902)));
    NoteGuestSwap();
    Publish(identity, vp1, {}, false, {});
    NoteArrowRender(1, turned);
    assert(ArrowMotion(903, Multiply(turned, vp1), r, LookupPictures(903)) && r == identity);
    NoteGuestSwap();
    Publish(identity, vp0, {}, false, {});
    NoteArrowRender(1, arrow);
    assert(ArrowMotion(904, clip2, r, LookupPictures(904)));
    Matrix inverseClip2;
    assert(Inverse(clip2, inverseClip2));
    assert(r == Multiply(inverseClip2, Multiply(turned, vp1)));

    // Across a camera cut the blur is off: the reprojection is the identity.
    NoteGuestSwap();
    const Matrix viewFar = translate(1000.0f, 0.0f, 0.0f);
    Publish(viewFar, vp1, {}, false, {});
    NoteArrowRender(1, turned);
    assert(ArrowMotion(905, Multiply(turned, vp1), r, LookupPictures(905)));
    assert(r == identity);

    // Split screen: a view's records are its own (the arrow renders only for view id 1, which is
    // view 0; view 1 has none).
    g_guestPictures.store(920);
    NoteArrowRender(2, arrow);
    Publish(identity, vp0, {}, false, {}, 1);
    NoteGuestSwap();
    NoteArrowRender(2, turned);
    Publish(identity, vp1, {}, false, {}, 1);
    assert(ArrowMotion(921, Multiply(turned, vp1), r, LookupPictures(921, 1)));
    assert(!ArrowMotion(921, Multiply(turned, vp1), r, LookupPictures(921, 0)));

    // ArrowMotion's per-picture cache: the first query of a picture builds it (under the lock), every
    // later candidate draw of the picture compares its clip against it; an arrow matrix recorded
    // after the first query of the same picture (the guest thread arriving late) is still seen.
    g_guestPictures.store(930);
    Publish(identity, vp0, {}, false, {});
    const Matrix clip6 = Multiply(arrow, vp0);
    Matrix r6;
    assert(!ArrowMotion(930, clip6, r6, LookupPictures(930)));   // no record yet: cached as "absent"
    assert(!ArrowMotion(930, clip6, r6, LookupPictures(930)));   // the rest of the picture's draws: absent
    NoteArrowRender(1, arrow);                                   // recorded after the first queries
    assert(ArrowMotion(930, clip6, r6, LookupPictures(930)));    // the cache saw the new record
    assert(r6 == identity);                                      // the first picture with the arrow: off
    NoteGuestSwap();
    Publish(identity, vp1, {}, false, {});
    NoteArrowRender(1, turned);
    const Matrix clip7 = Multiply(turned, vp1);
    assert(ArrowMotion(931, clip7, r6, LookupPictures(931)));    // the arrow
    Matrix inverseClip7;
    assert(Inverse(clip7, inverseClip7));
    assert(r6 == Multiply(inverseClip7, Multiply(arrow, vp0)));
    assert(!ArrowMotion(931, clip6, r6, LookupPictures(931)));   // another draw of the picture: not the arrow
    assert(ArrowMotion(931, clip7, r6, LookupPictures(931)));    // the arrow's draw again: still recognised
}

static motionvectors::SmackableScope MakeSmackable(uint64_t picture, uint64_t generation, uint32_t node, float x)
{
    motionvectors::SmackableScope scope;
    scope.picture = picture;
    scope.generation = generation;
    scope.node = node;
    scope.mesh = 0xA9CA1F80;
    scope.view = 0x82800000;
    scope.indices = 0x1000;
    scope.count = 6;
    scope.world[12] = x;
    return scope;
}

// The metadata packet the guest render thread writes into the D3D command buffer between a smackable's
// draw packets (game/hfr.cpp): past the soft flush trigger it asks for a new segment, and a packet
// that does not fit before the real command limit is refused without writing anything.
static void CheckSmackableCommandSpace()
{
    using namespace motionvectors;
    constexpr uint32_t device = 0x100, trigger = 0x2000, limit = trigger + 160;
    const auto packet = EncodeSmackableScope(MakeSmackable(10, 1, 0, 0.0f));
    for (const uint32_t cursor : { trigger - 120, trigger - 4, trigger, trigger + 4 })
    {
        std::unordered_map<uint32_t, uint32_t> memory = {
            { device, cursor }, { device + 4, limit }, { device + 8, trigger }, { cursor, 0xDEADBEEF }
        };
        uint32_t flushes = 0;
        const auto flush = [&] {
            ++flushes;
            const uint32_t alignedNext = (cursor + 35) & ~31u;
            const bool rollover = alignedNext > trigger;
            memory[device] = rollover ? 0x3000 : alignedNext - 4;
            memory[device + 4] = rollover ? 0x4000 : limit;
            memory[device + 8] = memory[device + 4] - 160;
        };
        assert(WriteSmackablePacket(device, packet,
            [&](uint32_t address) { return memory.at(address); },
            [&](uint32_t address, uint32_t word) { memory[address] = word; }, flush));
        assert(flushes == (cursor > trigger ? 1u : 0u));
        const uint32_t start = cursor > trigger ? 0x3000 : cursor;
        assert(memory.at(cursor) == 0xDEADBEEF);
        assert(memory.at(device) == start + sizeof(packet));
        assert(memory.at(device) < memory.at(device + 4));
        for (size_t i = 0; i < packet.size(); ++i)
            assert(memory.at(start + uint32_t(i + 1) * 4) == packet[i]);
    }

    for (const uint32_t cursor : { 0u, trigger - 1, 0xFFFFFFFCu })
    {
        uint32_t stores = 0;
        const auto load = [&](uint32_t address) { return address == device ? cursor : 0xFFFFFFFFu; };
        assert(!WriteSmackablePacket(device, packet, load, [&](uint32_t, uint32_t) { ++stores; }, [] {}));
        assert(!stores);
    }
    uint32_t stores = 0;
    assert(!WriteSmackablePacket(device, packet,
        [&](uint32_t address) { return address == device ? trigger : trigger + uint32_t(sizeof(packet)); },
        [&](uint32_t, uint32_t) { ++stores; }, [] {}));
    assert(!stores);
}

// Encode/decode round trip and the scope match: a draw matches inside the bracketed index span of the
// same picture only.
static void CheckSmackablePackets()
{
    using namespace motionvectors;
    const auto source = MakeSmackable(0x100000005ull, 0x200000007ull, 9, -12.5f);
    auto packet = EncodeSmackableScope(source);
    SmackableScope decoded;
    assert(DecodeSmackableScope(std::span(packet).subspan(1), decoded));
    assert(EncodeSmackableScope(decoded) == packet);
    SetSmackableScope(decoded);
    assert(SmackableScopeMatches(source.picture, 0x1002, 5));
    assert(!SmackableScopeMatches(source.picture + 1, 0x1000, 6));
    assert(!SmackableScopeMatches(source.picture, 0x1001, 1));
    assert(!SmackableScopeMatches(source.picture, 0x1000, 0));
    assert(!SmackableScopeMatches(source.picture, 0x1002, 6));
    assert(!SmackableScopeMatches(source.picture, 0x1000, 0xFFFFFFFF));
    packet[2] = 2;
    assert(!DecodeSmackableScope(std::span(packet).subspan(1), decoded));
    assert(!decoded.generation);
    assert(!DecodeSmackableScope(std::span(packet).subspan(2), decoded));
    packet = EncodeSmackableScope({});
    assert(DecodeSmackableScope(std::span(packet).subspan(1), decoded));
    SetSmackableScope(decoded);
    assert(!SmackableScopeMatches(source.picture, 0x1000, 6));
    SetSmackableScope(source);
    ClearSmackableScope();  // a swap clears the scope
    assert(!SmackableScopeMatches(source.picture, 0x1000, 6));
    // A closing packet that could not be written (no command space) taints the open scope: its draws
    // must not match it any more; the next picture's swap clears both the scope and the taint.
    SetSmackableScope(source);
    assert(SmackableScopeMatches(source.picture, 0x1002, 5));
    NoteSmackableScopeTainted();
    assert(!SmackableScopeMatches(source.picture, 0x1002, 5));
    ClearSmackableScope();
    SetSmackableScope(source);
    assert(SmackableScopeMatches(source.picture, 0x1002, 5));
    assert(IndexPhysicalAddress(0x897CAC00) == 0x097CAC00);
    assert(IndexPhysicalAddress(0xA97CAC00) == 0x097CAC00);
    assert(IndexPhysicalAddress(0xE97CAC00) == 0x097CBC00);
}

static motionvectors::DrawMotion DrawSmackable(const motionvectors::SmackableScope& scope,
    motionvectors::Matrix& reprojection, float cameraX = 0.0f, bool cut = false, float pictureStep = 0.0f)
{
    using namespace motionvectors;
    Entry& camera = g_entries[scope.picture % g_entries.size()];
    camera = {};
    camera.picture = scope.picture;
    camera.serial = scope.picture;
    camera.cut = cut;
    camera.pictureStep = pictureStep;
    camera.viewProjection[12] = cameraX;
    SetSmackableScope(scope);
    return NoteSmackableDraw(scope.picture, 0x580d1cb7, scope.indices, scope.count,
        Multiply(scope.world, camera.viewProjection), reprojection, LookupPictures(scope.picture));
}

// Smackable motion history: keyed by the object (generation, hierarchy node, mesh, view, shader,
// index span); its own motion is inverse(clip_now) * clip_before, an unchanged world matrix is
// stationary, and a new key, an older one not drawn in the picture before, a skinned draw or a camera
// cut falls back to the camera's motion.
static void CheckSmackableHistory()
{
    using namespace motionvectors;
    g_smackableHistory.clear();
    Matrix reprojection;
    assert(DrawSmackable(MakeSmackable(200, 1, 0, 0.0f), reprojection) == DrawMotion::NoPrevious);
    assert(DrawSmackable(MakeSmackable(200, 2, 0, 1.0f), reprojection) == DrawMotion::NoPrevious);
    assert(DrawSmackable(MakeSmackable(201, 2, 0, 0.0f), reprojection) == DrawMotion::Moving);
    assert(std::fabs(reprojection[12] - 1.0f) < 1e-5f);
    assert(DrawSmackable(MakeSmackable(201, 1, 0, 1.0f), reprojection) == DrawMotion::Moving);
    assert(std::fabs(reprojection[12] + 1.0f) < 1e-5f);
    assert(DrawSmackable(MakeSmackable(201, 1, 0, 1.0f), reprojection) == DrawMotion::Moving);
    assert(std::fabs(reprojection[12] + 1.0f) < 1e-5f);
    // A new generation is a new object; a gap (not drawn in the picture before) has no history.
    assert(DrawSmackable(MakeSmackable(202, 3, 0, 2.0f), reprojection) == DrawMotion::NoPrevious);
    assert(DrawSmackable(MakeSmackable(203, 1, 0, 2.0f), reprojection) == DrawMotion::NoPrevious);
    // An unchanged world matrix is stationary; a camera cut has nothing to compare with.
    assert(DrawSmackable(MakeSmackable(204, 1, 0, 2.0f), reprojection, 1.0f) == DrawMotion::Static);
    assert(DrawSmackable(MakeSmackable(205, 1, 0, 3.0f), reprojection, 1.0f, true) == DrawMotion::NoPrevious);

    // Identical props in a row: the hierarchy node tells them apart (same generation, same mesh).
    assert(DrawSmackable(MakeSmackable(210, 4, 0, 0.0f), reprojection) == DrawMotion::NoPrevious);
    assert(DrawSmackable(MakeSmackable(210, 4, 1, 1.0f), reprojection) == DrawMotion::NoPrevious);
    assert(DrawSmackable(MakeSmackable(211, 4, 1, 0.0f), reprojection) == DrawMotion::Moving);
    assert(std::fabs(reprojection[12] - 1.0f) < 1e-5f);
    assert(DrawSmackable(MakeSmackable(211, 4, 0, 1.0f), reprojection) == DrawMotion::Moving);
    assert(std::fabs(reprojection[12] + 1.0f) < 1e-5f);
    // Two different transforms for one key in one picture: ambiguous, never guessed.
    assert(DrawSmackable(MakeSmackable(211, 4, 0, 2.0f), reprojection) == DrawMotion::NoPrevious);
    assert(DrawSmackable(MakeSmackable(212, 4, 0, 3.0f), reprojection) == DrawMotion::NoPrevious);

    auto unsupported = MakeSmackable(213, 4, 0, 4.0f);
    unsupported.blendMatrices = 0xB0000000;
    assert(DrawSmackable(unsupported, reprojection) == DrawMotion::NoPrevious);
    unsupported.blendMatrices = 0;
    unsupported.world = {};
    assert(DrawSmackable(unsupported, reprojection) == DrawMotion::NoPrevious);

    // A turning prop: the rotation is in the clip matrices and comes through exactly.
    assert(DrawSmackable(MakeSmackable(300, 5, 0, 0.0f), reprojection) == DrawMotion::NoPrevious);
    auto rotating = MakeSmackable(301, 5, 0, 0.0f);
    rotating.world[0] = rotating.world[5] = 0.0f;
    rotating.world[1] = 1.0f;
    rotating.world[4] = -1.0f;
    assert(DrawSmackable(rotating, reprojection) == DrawMotion::Moving);
    assert(std::fabs(reprojection[1] + 1.0f) < 1e-5f && std::fabs(reprojection[4] - 1.0f) < 1e-5f);

    // Smooth Motion splits a step over two pictures drawn from the same world matrix: the
    // in-between picture measures the full step, the real picture repeats the pose. Both get
    // their share of the step instead of the real picture falling back to the camera.
    g_smackableHistory.clear();
    assert(DrawSmackable(MakeSmackable(400, 20, 0, 0.0f), reprojection, 0.0f, false, 0.5f) == DrawMotion::NoPrevious);
    assert(DrawSmackable(MakeSmackable(401, 20, 0, 1.0f), reprojection, 0.0f, false, 0.5f) == DrawMotion::Moving);
    assert(std::fabs(reprojection[12] + 0.5f) < 1e-5f);
    assert(DrawSmackable(MakeSmackable(402, 20, 0, 1.0f), reprojection, 0.0f, false, 0.5f) == DrawMotion::Moving);
    assert(std::fabs(reprojection[12] + 0.5f) < 1e-5f);
    assert(DrawSmackable(MakeSmackable(403, 20, 0, 2.0f), reprojection, 0.0f, false, 0.5f) == DrawMotion::Moving);
    assert(std::fabs(reprojection[12] + 0.5f) < 1e-5f);
    assert(DrawSmackable(MakeSmackable(404, 20, 0, 2.0f), reprojection, 0.0f, false, 0.5f) == DrawMotion::Moving);
    assert(std::fabs(reprojection[12] + 0.5f) < 1e-5f);
    assert(DrawSmackable(MakeSmackable(405, 20, 0, 2.0f), reprojection, 0.0f, false, 0.5f) == DrawMotion::Static);
    SetSmackableScope({});
}

// A vehicle whose world is not HFR-blended (the helicopter's +52 body matrix) is drawn at the
// same step's pose on both Smooth Motion pictures: the in-between picture measures the full step,
// the real picture repeats the pose. Split the measured car step across both by pictureStep.
static void CheckVehicleHfrSmoothing()
{
    using namespace motionvectors;
    g_strictOwnership = false;
    const auto table = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0xB000, 0xC000 });
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0xB008;
    for (auto& cars : g_localCars)
        cars.clear();
    auto vehicle = [&](float x) {
        Vehicle car;
        car.id = 88;
        car.buffers = table;
        car.unblended = true;
        car.world[12] = x;
        car.world[14] = 100.0f;
        return car;
    };
    const Matrix identity = Identity();
    Matrix drawn;
    g_guestPictures.store(2000);
    Publish(identity, identity, { vehicle(0.0f) }, false, {});
    auto step = [&](float x, float pictureStep) {
        NoteGuestSwap();
        Publish(identity, identity, { vehicle(x) }, false, {}, 0, -1.0, -1.0f, pictureStep);
        const uint64_t frame = g_guestPictures.load();
        return NoteDraw(frame, 0x5000, vehicle(x).world, drawn, LookupPictures(frame));
    };
    assert(step(1.0f, 0.5f) == DrawMotion::Moving);
    assert(std::fabs(drawn[12] + 0.5f) < 1e-5f);
    assert(step(1.0f, 0.5f) == DrawMotion::Moving);
    assert(std::fabs(drawn[12] + 0.5f) < 1e-5f);
    assert(step(2.0f, 0.5f) == DrawMotion::Moving);
    assert(std::fabs(drawn[12] + 0.5f) < 1e-5f);
    assert(step(2.0f, 0.5f) == DrawMotion::Moving);
    assert(std::fabs(drawn[12] + 0.5f) < 1e-5f);
    // A stopped car has no step to carry.
    assert(step(2.0f, 0.5f) == DrawMotion::Moving);
    assert(std::fabs(drawn[12]) < 1e-5f);
    g_drawBufferCount = 0;
    for (auto& cars : g_localCars)
        cars.clear();
}

// A wheel's vector turns by its roll step between pictures (its local matrix's rotation about the car's
// lateral axis). The game's rendered spin of AI wheels flips between the anti-strobe cap and rolling
// every few pictures, so the vector step is averaged over pictures (kWheelSpinAlpha); a stopped wheel
// (step 0) is taken as is. A matched part turning further than a wheel can is refused as a mismatch.
static void CheckWheelSpinSmoothing()
{
    using namespace motionvectors;
    g_strictOwnership = false;
    constexpr float kDegrees = 3.14159265f / 180.0f;
    const Matrix identity = Identity();
    Vehicle car;
    car.id = 78;
    car.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0xB000, 0xC000 });
    g_drawBufferCount = 1;
    g_drawBuffers[0] = 0xB008;
    auto wheelRoll = [](float degrees) {
        Matrix l = RotationY(degrees * 3.14159265f / 180.0f);
        l[12] = 1.3f;  // hub: front, right, hub height
        l[13] = 0.8f;
        l[14] = 0.35f;
        return l;
    };
    // Roll of the drawn wheel each picture of a car standing still: steps of 17, 7, 17, 7, 24 (the
    // fastest genuine rolling step of the 8- and 10-spoke rims logged), 0 (the wheel back where it
    // was: at a standstill a ~0 step is a burnout stall of the game's rendered roll, not a lock, so
    // the step is held for kWheelStallHoldPictures = 4 pictures), 24, 35 (the anti-strobe cap of a
    // 5-spoke rim: a genuine wheel turns that far at its own hub, so it is averaged in), 0 (stall:
    // held), 24 (averaged on from the held step).
    const float roll[] = { 0.0f, 17.0f, 24.0f, 41.0f, 48.0f, 72.0f, 72.0f, 96.0f, 131.0f, 131.0f, 155.0f };
    const float effective[] = { 0.0f, 17.0f, 14.5f, 15.125f, 13.09375f, 15.8203125f, 15.8203125f, 17.865234375f, 22.14892578125f,
        22.14892578125f, 22.6116943359375f };
    g_guestPictures.store(700);
    Publish(identity, identity, { car }, false, {});  // the ring's first picture is a cut: nothing is recorded
    Matrix drawn;
    for (int i = 0; i < int(sizeof(roll) / sizeof(roll[0])); i++)
    {
        NoteGuestSwap();
        Publish(identity, identity, { car }, false, {});
        const uint64_t frame = 701 + uint64_t(i);
        assert(NoteDraw(frame, 9, Multiply(wheelRoll(roll[i]), car.world), drawn, LookupPictures(frame)) == DrawMotion::Moving);
        const float angle = RotationDegreesBetween(drawn, identity);
        assert(std::fabs(angle - effective[i]) < 0.15f);
    }
    // The measured rotation helper is checked against the vectors above.
    const float turn = RotationDegreesBetween(Multiply(wheelRoll(17.0f), car.world), Multiply(wheelRoll(0.0f), car.world));
    assert(std::fabs(turn - 17.0f) < 0.01f);
    assert(std::fabs(RotationYRadiansBetween(wheelRoll(17.0f), wheelRoll(0.0f)) / kDegrees - 17.0f) < 0.01f);
    assert(std::fabs(RotationYRadiansBetween(wheelRoll(0.0f), wheelRoll(17.0f)) / kDegrees + 17.0f) < 0.01f);

    // A part that shares a wheel's mesh key and sits 0.10 m inboard (the caliper/brake part): it is
    // not drawn on every picture. When it reappears, the only previous same-key part is the wheel
    // 0.10 m away, whose roll differs from the part's pose by far more than a wheel can turn in one
    // picture: the match is refused and the part keeps the car's rigid motion (no one-frame spin
    // spike); from the next picture on it matches itself.
    Vehicle car2;
    car2.id = 79;
    car2.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0xD000, 0xE000 });
    g_drawBuffers[0] = 0xD008;
    auto hubPart = [](float degrees, float y) {
        Matrix l = RotationY(degrees * 3.14159265f / 180.0f);
        l[12] = 1.3f;
        l[13] = y;
        l[14] = 0.35f;
        return l;
    };
    g_guestPictures.store(710);
    Publish(identity, identity, { car2 }, false, {});
    Matrix part;
    auto noteDraw = [&](uint64_t frame, float degrees, float y) {
        assert(NoteDraw(frame, 0x4242, Multiply(hubPart(degrees, y), car2.world), part, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part, identity);
    };
    NoteGuestSwap();
    Publish(identity, identity, { car2 }, false, {});
    assert(std::fabs(noteDraw(711, 0.0f, 0.8f) - 0.0f) < 0.15f);  // the wheel, first sighting
    NoteGuestSwap();
    Publish(identity, identity, { car2 }, false, {});
    assert(std::fabs(noteDraw(712, 17.0f, 0.8f) - 17.0f) < 0.15f);  // wheel spins 17 deg
    NoteGuestSwap();
    Publish(identity, identity, { car2 }, false, {});
    const float wheel713 = noteDraw(713, 34.0f, 0.8f);
    const float inboard713 = noteDraw(713, 137.0f, 0.7f);  // the inboard part reappears 0.10 m inboard
    assert(std::fabs(wheel713 - 17.0f) < 0.15f);
    assert(std::fabs(inboard713 - 0.0f) < 0.15f);  // refused wheel match: rigid motion, no ~120 deg spike
    NoteGuestSwap();
    Publish(identity, identity, { car2 }, false, {});
    const float wheel714 = noteDraw(714, 51.0f, 0.8f);
    const float inboard714 = noteDraw(714, 137.0f, 0.7f);
    assert(std::fabs(wheel714 - 17.0f) < 0.15f);  // the wheel still spins its 17 deg
    assert(std::fabs(inboard714 - 0.0f) < 0.15f);  // the inboard part now matches itself: static, no spin

    // The inboard part is drawn only every few pictures. When it comes back its pose is close enough
    // to the wheel's previous roll to pass the rotation test (30 deg here against a wheel at 17 deg),
    // so only remembering where the part was when it was last drawn tells it apart: it is not the
    // wheel, and keeps the car's rigid motion for that picture; the wheel is untouched.
    Vehicle car3;
    car3.id = 80;
    car3.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0xF000, 0xF800 });
    g_drawBuffers[0] = 0xF008;
    auto hubPart3 = [](float degrees, float y) {
        Matrix l = RotationY(degrees * 3.14159265f / 180.0f);
        l[12] = 1.3f;
        l[13] = y;
        l[14] = 0.35f;
        return l;
    };
    auto noteDraw3 = [&](uint64_t frame, float degrees, float y) {
        assert(NoteDraw(frame, 0x4343, Multiply(hubPart3(degrees, y), car3.world), part, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part, identity);
    };
    g_guestPictures.store(720);
    Publish(identity, identity, { car3 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car3 }, false, {});
    assert(std::fabs(noteDraw3(721, 0.0f, 0.8f) - 0.0f) < 0.15f);    // wheel
    assert(std::fabs(noteDraw3(721, 30.0f, 0.7f) - 0.0f) < 0.15f);   // inboard part drawn too
    NoteGuestSwap();
    Publish(identity, identity, { car3 }, false, {});
    assert(std::fabs(noteDraw3(722, 17.0f, 0.8f) - 17.0f) < 0.15f);  // wheel only
    NoteGuestSwap();
    Publish(identity, identity, { car3 }, false, {});
    const float wheel723 = noteDraw3(723, 34.0f, 0.8f);
    const float inboard723 = noteDraw3(723, 30.0f, 0.7f);  // back after a picture it was not drawn in
    assert(std::fabs(wheel723 - 17.0f) < 0.15f);
    assert(std::fabs(inboard723 - 0.0f) < 0.15f);  // recognised as the part itself, not the wheel 13 deg off
    NoteGuestSwap();
    Publish(identity, identity, { car3 }, false, {});
    const float wheel724 = noteDraw3(724, 51.0f, 0.8f);
    const float inboard724 = noteDraw3(724, 30.0f, 0.7f);
    assert(std::fabs(wheel724 - 17.0f) < 0.15f);
    assert(std::fabs(inboard724 - 0.0f) < 0.15f);

    // An AI car's rim can have fewer spokes than the player's 8 and the traffic's 10 that the 30 deg
    // limit was tuned on: the game caps the roll at 360/(2*spokes) - 1 deg per picture (6 spokes
    // 29 deg, 5 spokes 35 deg, 4 spokes 44 deg) and the measured step over-reads it (up to ~16 % raw,
    // ~3 % vector). A candidate at the wheel's own hub may turn that far; the wheel has hopped a few
    // centimetres at most. A turn beyond the largest cap, or a 35 deg turn of a candidate whose hub
    // is 0.10 m aside (the inboard part's offset), is still refused.
    Vehicle car4;
    car4.id = 81;
    car4.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x11000, 0x11800 });
    g_drawBuffers[0] = 0x11008;
    car4.wheelCap = 44.0f * 3.14159265f / 180.0f;  // a 4-spoke rim's cap as the game stores it: limit 44 * 1.25 = 55 deg
    auto wheel4 = [](float degrees, float dy) {
        Matrix l = RotationY(degrees * 3.14159265f / 180.0f);
        l[12] = 1.3f;
        l[13] = 0.86f + dy;
        l[14] = 0.35f;
        return l;
    };
    auto noteDraw4 = [&](uint64_t frame, float degrees, float dy) {
        assert(NoteDraw(frame, 0x4444, Multiply(wheel4(degrees, dy), car4.world), part, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part, identity);
    };
    g_guestPictures.store(730);
    Publish(identity, identity, { car4 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car4 }, false, {});
    assert(std::fabs(noteDraw4(731, 0.0f, 0.0f) - 0.0f) < 0.15f);      // first sighting
    NoteGuestSwap();
    Publish(identity, identity, { car4 }, false, {});
    assert(std::fabs(noteDraw4(732, 35.0f, 0.0f) - 35.0f) < 0.15f);    // 5-spoke cap step: accepted
    NoteGuestSwap();
    Publish(identity, identity, { car4 }, false, {});
    assert(std::fabs(noteDraw4(733, 70.0f, 0.0f) - 35.0f) < 0.15f);    // steady at the cap
    NoteGuestSwap();
    Publish(identity, identity, { car4 }, false, {});
    assert(std::fabs(noteDraw4(734, 114.0f, 0.0f) - 37.25f) < 0.15f);  // 44 deg (4-spoke cap): averaged to 37.25
    NoteGuestSwap();
    Publish(identity, identity, { car4 }, false, {});
    assert(std::fabs(noteDraw4(735, 174.0f, 0.0f) - 0.0f) < 0.15f);    // 60 deg: beyond any rim's cap, refused
    NoteGuestSwap();
    Publish(identity, identity, { car4 }, false, {});
    assert(std::fabs(noteDraw4(736, 198.0f, 0.0f) - 24.0f) < 0.15f);   // the wheel again: 24 deg, average restarts
    NoteGuestSwap();
    Publish(identity, identity, { car4 }, false, {});
    assert(std::fabs(noteDraw4(737, 233.0f, 0.03f) - 26.75f) < 0.15f); // cap step with a 3 cm hop: same hub, 24 + 0.25*(35-24)
    NoteGuestSwap();
    Publish(identity, identity, { car4 }, false, {});
    assert(std::fabs(noteDraw4(738, 268.0f, 0.10f) - 0.0f) < 0.15f);   // 35 deg with the hub 0.10 m aside: not this wheel

    // The inboard part (same mesh key, 0.10 m inboard) first seen at a roll 43 deg from the wheel's
    // previous pose: outside the 30 deg limit but inside the 55 deg hub limit, it must still be
    // refused (the 43.27 deg caliper false match the 30 deg guard was set for).
    Vehicle car5;
    car5.id = 82;
    car5.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x12000, 0x12800 });
    g_drawBuffers[0] = 0x12008;
    auto noteDraw5 = [&](uint64_t frame, float degrees, float y) {
        assert(NoteDraw(frame, 0x4545, Multiply(hubPart(degrees, y), car5.world), part, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part, identity);
    };
    g_guestPictures.store(740);
    Publish(identity, identity, { car5 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car5 }, false, {});
    assert(std::fabs(noteDraw5(741, 0.0f, 0.86f) - 0.0f) < 0.15f);    // the wheel
    NoteGuestSwap();
    Publish(identity, identity, { car5 }, false, {});
    const float wheel742 = noteDraw5(742, 17.0f, 0.86f);
    const float inboard742 = noteDraw5(742, 43.0f, 0.76f);           // first sighting, 43 deg off the wheel's last pose
    assert(std::fabs(wheel742 - 17.0f) < 0.15f);
    assert(std::fabs(inboard742 - 0.0f) < 0.15f);                    // refused: rigid motion, no 43 deg spike

    // Countdown burnout of a car standing still (user capture wheels.mp4, 2026-12-25 23:06): the
    // game's rendered roll of a spinning wheel snaps to a near stop for 3-4 pictures between slip
    // bursts (measured raw step ~0.2 deg), then turns at its cap again; the measured step is the
    // vector's rotation (degrees; the tests' wheel is at rest unless its world is moved).
    Vehicle car6;
    car6.id = 83;
    car6.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x13000, 0x13800 });
    g_drawBuffers[0] = 0x13008;
    auto wheel6 = [](float degrees) {
        Matrix l = RotationY(degrees * 3.14159265f / 180.0f);
        l[12] = 1.3f;
        l[13] = 0.86f;
        l[14] = 0.35f;
        return l;
    };
    auto noteDraw6 = [&](uint64_t frame, float degrees) {
        assert(NoteDraw(frame, 0x4646, Multiply(wheel6(degrees), car6.world), part, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part, identity);
    };
    g_guestPictures.store(750);
    Publish(identity, identity, { car6 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car6 }, false, {});
    assert(std::fabs(noteDraw6(751, 0.0f) - 0.0f) < 0.15f);            // first sighting
    NoteGuestSwap();
    Publish(identity, identity, { car6 }, false, {});
    assert(std::fabs(noteDraw6(752, 35.0f) - 35.0f) < 0.15f);           // spinning at the cap
    // A 4-picture stall (step 0.2 deg each): the step is held, the wheel keeps its full spin blur.
    const float stallRoll[] = { 35.2f, 35.4f, 35.6f, 35.8f };
    for (int i = 0; i < 4; i++)
    {
        NoteGuestSwap();
        Publish(identity, identity, { car6 }, false, {});
        assert(std::fabs(noteDraw6(753 + uint64_t(i), stallRoll[i]) - 35.0f) < 0.15f);
    }
    NoteGuestSwap();
    Publish(identity, identity, { car6 }, false, {});
    assert(std::fabs(noteDraw6(757, 70.8f) - 35.0f) < 0.15f);           // slip burst again: 35 deg, nothing lost
    // A stall that lasts (a wheel that has really stopped at a standstill): held 4 pictures, then
    // decays by the filter's weight (0.75 per picture) to nothing.
    const float stopRoll[] = { 71.0f, 71.2f, 71.4f, 71.6f, 71.8f, 72.0f };
    const float stopEffective[] = { 35.0f, 35.0f, 35.0f, 35.0f, 26.25f, 19.6875f };
    for (int i = 0; i < 6; i++)
    {
        NoteGuestSwap();
        Publish(identity, identity, { car6 }, false, {});
        assert(std::fabs(noteDraw6(758 + uint64_t(i), stopRoll[i]) - stopEffective[i]) < 0.15f);
    }
    NoteGuestSwap();
    Publish(identity, identity, { car6 }, false, {});
    assert(std::fabs(noteDraw6(764, 72.2f) - 14.765625f) < 0.15f);      // still stalled: decays by 0.75 again
    // A car that has come to a stop and does not spin again: the decay carries the step to ~0 within
    // the next pictures (19.7, 14.8, 11.1, 8.3, 6.2, 4.6, 3.5, 2.6, 2.0, 1.5, 1.1, 0.8, 0.6, 0.4 deg).
    {
        float roll = 72.2f;
        for (uint64_t f = 765; f < 779; f++)
        {
            roll += 0.2f;
            NoteGuestSwap();
            Publish(identity, identity, { car6 }, false, {});
            noteDraw6(f, roll);
        }
        NoteGuestSwap();
        Publish(identity, identity, { car6 }, false, {});
        assert(std::fabs(noteDraw6(779, roll + 0.2f) - 0.0f) < 0.45f);
    }

    // The same 0 step on a moving car is a brake lock: the wheel stops spinning at once.
    Vehicle car7;
    car7.id = 84;
    car7.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x14000, 0x14800 });
    g_drawBuffers[0] = 0x14008;
    auto noteDraw7 = [&](uint64_t frame, float degrees) {
        assert(NoteDraw(frame, 0x4747, Multiply(wheel6(degrees), car7.world), part, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part, identity);
    };
    g_guestPictures.store(770);
    Publish(identity, identity, { car7 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car7 }, false, {});
    assert(std::fabs(noteDraw7(771, 0.0f) - 0.0f) < 0.15f);
    NoteGuestSwap();
    car7.world[12] = 0.2f;                                             // the car moves 0.2 m per picture
    Publish(identity, identity, { car7 }, false, {});
    assert(std::fabs(noteDraw7(772, 35.0f) - 35.0f) < 0.15f);
    NoteGuestSwap();
    car7.world[12] = 0.4f;
    Publish(identity, identity, { car7 }, false, {});
    assert(std::fabs(noteDraw7(773, 35.0f) - 0.0f) < 0.15f);            // locked at speed: zero on the first picture
    NoteGuestSwap();
    car7.world[12] = 0.6f;
    Publish(identity, identity, { car7 }, false, {});
    assert(std::fabs(noteDraw7(774, 70.0f) - 35.0f) < 0.15f);           // rolling again: restarts at the measured step

    // The car's own anti-strobe cap, as the game stores it (Vehicle::wheelCap, read from the
    // CarRenderConn): the same-hub limit is the cap times the metric's over-read (1.25), not the
    // 55 deg fallback. An 8-spoke rim (cap 21.5 deg/picture, the player's) admits its fastest logged
    // raw step (24.92 deg, limit 26.875) and refuses a 34.9 deg turn of the same hub.
    Vehicle car8;
    car8.id = 85;
    car8.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x15000, 0x15800 });
    g_drawBuffers[0] = 0x15008;
    car8.wheelCap = 21.5f * 3.14159265f / 180.0f;
    auto noteDraw8 = [&](uint64_t frame, float degrees) {
        assert(NoteDraw(frame, 0x4848, Multiply(wheel6(degrees), car8.world), part, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part, identity);
    };
    g_guestPictures.store(790);
    Publish(identity, identity, { car8 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car8 }, false, {});
    assert(std::fabs(noteDraw8(791, 0.0f) - 0.0f) < 0.15f);              // first sighting
    NoteGuestSwap();
    Publish(identity, identity, { car8 }, false, {});
    assert(std::fabs(noteDraw8(792, 24.9f) - 24.9f) < 0.15f);            // 24.9 deg at the cap: accepted (limit 26.875)
    NoteGuestSwap();
    Publish(identity, identity, { car8 }, false, {});
    assert(std::fabs(noteDraw8(793, 59.8f) - 0.0f) < 0.15f);             // 34.9 deg from the same hub: beyond the cap, refused
    NoteGuestSwap();
    Publish(identity, identity, { car8 }, false, {});
    assert(std::fabs(noteDraw8(794, 72.0f) - 12.2f) < 0.15f);            // 12.2 deg: matched again, restarts at the measured step
    NoteGuestSwap();
    Publish(identity, identity, { car8 }, false, {});
    assert(std::fabs(noteDraw8(795, 89.0f) - 13.4f) < 0.15f);            // 17 deg: accepted, averaged on from 12.2 (12.2 + 0.25*4.8)
    // A value outside the plausible range is not a cap: the 55 deg fallback applies (a 34.9 deg step
    // from the same hub is then a genuine 4-spoke rim's).
    Vehicle car9;
    car9.id = 86;
    car9.buffers = car8.buffers;
    car9.wheelCap = 0.0f;                                                // never written / not a CarRenderConn
    auto noteDraw9 = [&](uint64_t frame, float degrees) {
        assert(NoteDraw(frame, 0x4949, Multiply(wheel6(degrees), car9.world), part, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part, identity);
    };
    g_guestPictures.store(800);
    Publish(identity, identity, { car9 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car9 }, false, {});
    assert(std::fabs(noteDraw9(801, 0.0f) - 0.0f) < 0.15f);
    NoteGuestSwap();
    Publish(identity, identity, { car9 }, false, {});
    assert(std::fabs(noteDraw9(802, 34.9f) - 34.9f) < 0.15f);            // fallback: accepted
    NoteGuestSwap();
    Publish(identity, identity, { car9 }, false, {});
    assert(std::fabs(noteDraw9(803, 95.0f) - 0.0f) < 0.15f);             // 60.1 deg: beyond even the fallback, refused
    // A 3-spoke BBS rim (all BBS styles in GLOBALB have 3 spokes; cap 59 deg/picture). The limit is
    // 59 * 1.25 = 73.75 deg, not clamped to the 55 deg fallback, so a wheel spinning at its cap keeps
    // its vector (the old ceiling refused every picture past 55 deg: BBS LM career log, RL 29 %, RR
    // 34 % of motion pictures refused).
    Vehicle car10;
    car10.id = 87;
    car10.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x16000, 0x16800 });
    g_drawBuffers[0] = 0x16008;
    car10.wheelCap = 59.0f * 3.14159265f / 180.0f;
    auto noteDraw10 = [&](uint64_t frame, float degrees) {
        assert(NoteDraw(frame, 0x4A4A, Multiply(wheel6(degrees), car10.world), part, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part, identity);
    };
    g_guestPictures.store(800);
    Publish(identity, identity, { car10 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car10 }, false, {});
    assert(std::fabs(noteDraw10(801, 0.0f) - 0.0f) < 0.15f);             // first sighting
    NoteGuestSwap();
    Publish(identity, identity, { car10 }, false, {});
    assert(std::fabs(noteDraw10(802, 59.0f) - 59.0f) < 0.15f);           // 59 deg: at the cap, accepted in one step (above the old 55 deg ceiling)
    NoteGuestSwap();
    Publish(identity, identity, { car10 }, false, {});
    assert(std::fabs(noteDraw10(803, 118.0f) - 59.0f) < 0.15f);          // 59 deg again: consecutive spin, averaged
    NoteGuestSwap();
    Publish(identity, identity, { car10 }, false, {});
    assert(std::fabs(noteDraw10(804, 187.5f) - 61.625f) < 0.15f);        // 69.5 deg raw: at the over-read limit, accepted; 59 + 0.25*10.5
    NoteGuestSwap();
    Publish(identity, identity, { car10 }, false, {});
    assert(std::fabs(noteDraw10(805, 267.5f) - 0.0f) < 0.15f);           // 80 deg: beyond the cap's 73.75 deg limit, refused
    NoteGuestSwap();
    Publish(identity, identity, { car10 }, false, {});
    assert(std::fabs(noteDraw10(806, 297.5f) - 30.0f) < 0.15f);          // 30 deg: matched again, restarts at the measured step
    // A rim LOD switch changes the rim's mesh keys between two pictures (career log 2026-12-26
    // 1046->1047: five rim keys swapped, the tyre key stayed). The new key has no same-key part in
    // the previous picture; its spin state (filtered step, frame, validity) is carried from the
    // wheel-like part at the same hub with another key, so the rim keeps its vector on the switch
    // picture instead of falling back to the car's rigid motion for one frame. A step beyond the
    // same-hub limit does not carry, and neither does a part at another hub (the 0.10 m inboard
    // caliper).
    Vehicle car11;
    car11.id = 88;
    car11.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x17000, 0x17800 });
    g_drawBuffers[0] = 0x17008;
    car11.wheelCap = 21.5f * 3.14159265f / 180.0f;
    auto hub11 = [](float degrees, float y, float z = 0.35f) {
        Matrix l = RotationY(degrees * 3.14159265f / 180.0f);
        l[12] = 1.3f;
        l[13] = y;
        l[14] = z;
        return l;
    };
    Matrix part11;
    auto noteDraw11 = [&](uint64_t frame, uint64_t key, float degrees, float y, float z = 0.35f) {
        assert(NoteDraw(frame, key, Multiply(hub11(degrees, y, z), car11.world), part11, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part11, identity);
    };
    g_guestPictures.store(810);
    Publish(identity, identity, { car11 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(811, 0x4B4B, 0.0f, 0.86f) - 0.0f) < 0.15f);    // key A first sighting
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(812, 0x4B4B, 20.0f, 0.86f) - 20.0f) < 0.15f);  // 20 deg: starts the average (previous step 0)
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(813, 0x4B4B, 40.0f, 0.86f) - 20.0f) < 0.15f);  // 20 deg: averaged
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(814, 0x4B4B, 60.0f, 0.86f) - 20.0f) < 0.15f);  // 20 deg: averaged
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(815, 0x4C4C, 80.0f, 0.86f) - 20.0f) < 0.15f);  // key B (LOD switch): carried from key A's 60 deg, not 0
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(816, 0x4C4C, 100.0f, 0.86f) - 20.0f) < 0.15f); // 20 deg: matched key B itself
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    // The rim keys alternate between two LOD sets, so a returning key is still in `earlier` (key A
    // was drawn 811-814). It is the same rim coming back: carried from key B's 100 deg, vector 20 deg.
    assert(std::fabs(noteDraw11(817, 0x4B4B, 120.0f, 0.86f) - 20.0f) < 0.15f);  // key A returns (in `earlier`): carried, not 0
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    // A hub hop of 0.07 m in the wheel's local z on the switch picture (2026-12-26 14:46 log, car
    // a8efc390 pic 4345->4346) is still the same wheel corner: carried from key A's 120 deg.
    assert(std::fabs(noteDraw11(818, 0x4C4C, 140.0f, 0.86f, 0.42f) - 20.0f) < 0.15f);  // key C at z+0.07: carried
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(819, 0x4B4B, 220.0f, 0.86f, 0.42f) - 0.0f) < 0.15f);  // key A 80 deg on from C: beyond the 26.875 deg limit, not carried
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(820, 0x4B4B, 240.0f, 0.86f, 0.42f) - 20.0f) < 0.15f); // 20 deg: matched key A itself, starts the average
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(821, 0x4D4D, 260.0f, 0.76f, 0.42f) - 0.0f) < 0.15f);  // 0.10 m inboard at the same angle: not carried
    NoteGuestSwap();
    Publish(identity, identity, { car11 }, false, {});
    assert(std::fabs(noteDraw11(822, 0x4D4D, 280.0f, 0.76f, 0.42f) - 20.0f) < 0.15f); // 20 deg: matched itself
    // A rim key switch right after a refused step (the wheel's previous key was refused by the
    // guard: career/quick-race log 2026-12-26 14:57 pic 2398 a8efde90, where pic 2397 was a refusal
    // and the new rim keys had no valid spin state to carry). The refused wheel draw's place is
    // still carried: the step is fresh and measured from the previous key's pose, so the rim turns
    // its real step on the switch picture instead of falling back to the car's rigid motion.
    Vehicle car12;
    car12.id = 89;
    car12.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x18000, 0x18800 });
    g_drawBuffers[0] = 0x18008;
    car12.wheelCap = 21.5f * 3.14159265f / 180.0f;
    Matrix part12;
    auto noteDraw12 = [&](uint64_t frame, uint64_t key, float degrees) {
        assert(NoteDraw(frame, key, Multiply(wheel6(degrees), car12.world), part12, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(part12, identity);
    };
    g_guestPictures.store(830);
    Publish(identity, identity, { car12 }, false, {});
    NoteGuestSwap();
    Publish(identity, identity, { car12 }, false, {});
    assert(std::fabs(noteDraw12(831, 0x5151, 0.0f) - 0.0f) < 0.15f);    // first sighting
    NoteGuestSwap();
    Publish(identity, identity, { car12 }, false, {});
    assert(std::fabs(noteDraw12(832, 0x5151, 20.0f) - 20.0f) < 0.15f);  // 20 deg: starts the average
    NoteGuestSwap();
    Publish(identity, identity, { car12 }, false, {});
    assert(std::fabs(noteDraw12(833, 0x5151, 40.0f) - 20.0f) < 0.15f);  // 20 deg: averaged
    NoteGuestSwap();
    Publish(identity, identity, { car12 }, false, {});
    assert(std::fabs(noteDraw12(834, 0x5151, 100.0f) - 0.0f) < 0.15f);  // 60 deg: refused, wheel state invalid
    NoteGuestSwap();
    Publish(identity, identity, { car12 }, false, {});
    assert(std::fabs(noteDraw12(835, 0x5252, 120.0f) - 20.0f) < 0.15f); // key B switch: carried fresh from key A's refused pose, raw 20 deg
    NoteGuestSwap();
    Publish(identity, identity, { car12 }, false, {});
    assert(std::fabs(noteDraw12(836, 0x5252, 140.0f) - 20.0f) < 0.15f); // 20 deg: matched key B itself, averaged

    // Smooth Motion (HFR) draws a step's in-between and real pictures with the same wheel roll:
    // the full 20 deg step appears on the in-between picture and the real picture repeats it. The
    // spin rate is spread over both half-step pictures instead of 20 deg then 0 (blur flapping).
    Vehicle car13;
    car13.id = 90;
    car13.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x1A000, 0x1B000 });
    g_drawBuffers[0] = 0x1A008;
    auto hfrDraw = [&](uint64_t frame, float degrees) {
        Matrix drawn;
        assert(NoteDraw(frame, 9, Multiply(wheelRoll(degrees), car13.world), drawn, LookupPictures(frame)) == DrawMotion::Moving);
        return RotationDegreesBetween(drawn, identity);
    };
    g_guestPictures.store(850);
    Publish(identity, identity, { car13 }, false, {}, 0, 10.0);
    const float hfrSteps[] = { 11.0, 11.0, 12.0, 12.0, 13.0, 13.0 };
    const float hfrRoll[] = { 0.0f, 0.0f, 20.0f, 20.0f, 40.0f, 40.0f };
    for (int i = 0; i < 6; i++)
    {
        NoteGuestSwap();
        Publish(identity, identity, { car13 }, false, {}, 0, hfrSteps[i], -1.0f, 0.5f);
        const float angle = hfrDraw(851 + uint64_t(i), hfrRoll[i]);
        if (i < 2)
            assert(std::fabs(angle - 0.0f) < 0.15f);
        else
            assert(std::fabs(angle - 10.0f) < 0.15f);
    }
}

int main(int argc, char** argv)
{
    using namespace motionvectors;
    constexpr uint64_t picture = 7;
    CameraMotion camera;
    assert(!LookupCameraMotion(picture, camera));
    assert(camera.cut && camera.serial == 0 && camera.reprojection == Identity());

    Entry& entry = g_entries[picture % g_entries.size()];
    entry.picture = picture;
    entry.reprojection[12] = 0.25f;
    entry.smoothedReprojection[12] = 0.0625f;
    entry.serial = 3;
    entry.cut = false;
    entry.vehicles.resize(2);
    assert(LookupCameraMotion(picture, camera));
    assert(camera.reprojection[12] == 0.25f && camera.serial == 3 && !camera.cut);
    assert(LookupSmoothed(picture)[12] == 0.0625f);
    BlurMotion blur;
    entry.view[12] = 12.0f;
    assert(LookupBlurMotion(picture, blur));
    assert(blur.picture == picture && blur.view[12] == 12.0f && blur.reprojection == entry.smoothedReprojection);
    assert(camera.reprojection == entry.reprojection);  // blur inputs never replace raw temporal motion
    float constants[kSlots * 4];
    entry.nitrous = true;
    VelocityConstants(picture, constants);
    assert(constants[12] == 0.0625f && constants[16] == 1.0f);
    assert(constants[17] == 0.0f && constants[18] == -1.0f && constants[19] == 0.0f);  // speed unknown: no gate
    entry.nitrous = false;
    VelocityConstants(picture, constants);
    assert(constants[16] == 0.0f);

    entry.reprojection[12] = 0.5f;
    entry.serial = 4;
    entry.cut = true;
    assert(camera.reprojection[12] == 0.25f && camera.serial == 3 && !camera.cut);
    assert(LookupCameraMotion(picture, camera));
    assert(camera.reprojection[12] == 0.5f && camera.serial == 4 && camera.cut);

    entry.picture += g_entries.size();
    assert(!LookupCameraMotion(picture, camera));
    assert(!LookupBlurMotion(picture, blur) && blur.picture == ~0ull);
    assert(camera.cut && camera.serial == 0 && camera.reprojection == Identity());
    assert(LookupCameraMotion(entry.picture, camera));
    assert(camera.serial == 4 && camera.cut);
    entry.nitrous = true;
    VelocityConstants(picture, constants);
    const Matrix identity = Identity();
    for (size_t i = 0; i < identity.size(); ++i)
        assert(constants[i] == identity[i]);
    assert(constants[16] == 0.0f);  // an overwritten picture must not inherit newer nitrous

    g_guestPictures.store(100);
    Publish(identity, identity, {}, true, {});
    VelocityConstants(100, constants);
    assert(constants[16] == 1.0f);
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    VelocityConstants(101, constants);
    assert(constants[16] == 0.0f);
    VelocityConstants(100, constants);
    assert(constants[16] == 1.0f);  // newer guest input must not change an older GPU picture
    Publish(identity, identity, {}, true, {});
    VelocityConstants(101, constants);
    assert(constants[16] == 1.0f);  // repeated view setups update that picture's state

    // The followed car's speed travels in the free field after nitrous/split, for the blur's gate.
    Publish(identity, identity, {}, false, {}, 0, -1.0, 31.5f);
    assert(LookupBlurMotion(101, blur) && blur.carSpeed == 31.5f);
    VelocityConstants(blur, constants);
    assert(constants[18] == 31.5f && constants[17] == 0.0f && constants[19] == 0.0f);
    VelocityConstants(101, constants);
    assert(constants[18] == 31.5f);

    CheckVehicleSnapshots();
    CheckMergedOwnership();
    CheckWheelSpinSmoothing();
    CheckPauseMenuSignals();
    CheckSkeletalHistory();
    CheckPausePictureSnapshots();
    CheckPausedBlur();
    CheckIndependentViews();
    CheckUnevenPacing();
    CheckSmoothMotionCameraStep();
    CheckNewCameraBaseline();
    CheckVehiclePartOwnership();
    CheckVehicleOwnershipIsBuffersOnly();
    CheckArrowMotion();
    CheckSmackableCommandSpace();
    CheckSmackablePackets();
    CheckSmackableHistory();
    CheckVehicleHfrSmoothing();
    if (argc > 1)
        CheckRendererPausedVelocity(argv[1]);
    if (argc > 2)
        CheckHfrCameraStep(argv[2]);
}
