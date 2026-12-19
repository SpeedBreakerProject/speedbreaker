// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
#include <gpu/motion_vectors.h>
#include <gpu/motion_blur_pause.h>
#include <game/pause_menu_signal.h>
#include <game/skeletal_motion.h>
#include <gpu/skeletal_vectors.h>
#include <cassert>
#include <fstream>
#include <sstream>
#include <string>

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
    assert(!hold.BeginPicture(50, &source, 49, false));
    hold.Capture(source, 49);
    assert(hold.Snapshot().picture == ~0ull);  // camera and image must belong to the same picture
    hold.Capture(source, 50);
    BlurMotion paused = source;
    paused.picture = 51;
    paused.reprojection = Identity();
    paused.nitrous = false;
    paused.pauseMenu = { true, 2 };
    assert(hold.BeginPicture(51, &paused, 50, false));
    assert(hold.Holding() && hold.Snapshot().picture == 50);
    float constants[kSlots * 4];
    VelocityConstants(hold.Snapshot(), constants);
    assert(constants[12] == 0.0125f && constants[16] == 1.0f && constants[18] == 42.0f);
    for (uint64_t picture = 52; picture < 200; ++picture)
    {
        paused.picture = picture;
        assert(!hold.BeginPicture(picture, &paused, 50, false));
        hold.Capture(paused, 50);
        assert(hold.Holding() && hold.Snapshot().picture == 50);
    }
    paused.picture = 200;
    paused.pauseMenu = { false, 3 };
    assert(hold.BeginPicture(200, &paused, 50, false));
    assert(!hold.Holding());
    hold.NoteWrite();
    hold.Capture(paused, 200);
    assert(hold.Snapshot().picture == 200);

    // A stationary picture replaces old motion, including engaged nitrous.
    paused.picture = 201;
    paused.pauseMenu = { true, 4 };
    hold.BeginPicture(201, &paused, 200, false);
    assert(hold.Holding());
    VelocityConstants(hold.Snapshot(), constants);
    assert(constants[12] == 0.0f && constants[16] == 0.0f);

    auto seed = [&] {
        hold.Reset();
        hold.BeginPicture(50, &source, 49, false);
        hold.Capture(source, 50);
        paused = source;
        paused.picture = 51;
        paused.pauseMenu = { true, 2 };
    };
    seed();
    hold.BeginPicture(51, nullptr, 50, false);
    assert(!hold.Holding() && hold.Snapshot().picture == ~0ull);
    paused.picture = 52;
    hold.BeginPicture(52, &paused, 50, false);
    assert(!hold.Holding());  // metadata returning cannot resurrect an old field mid-pause
    seed();
    hold.BeginPicture(51, &paused, 50, true);
    assert(!hold.Holding());  // raw consumers must receive current-picture vectors
    seed();
    hold.BeginPicture(51, &paused, 49, false);
    assert(!hold.Holding());
    seed();
    paused.cut = true;
    hold.BeginPicture(51, &paused, 50, false);
    assert(!hold.Holding());
    seed();
    hold.BeginPicture(51, &paused, 50, false);
    paused.picture = 52;
    paused.view[12] = 20.0f;
    hold.BeginPicture(52, &paused, 50, false);
    assert(!hold.Holding());  // cumulative camera changes also invalidate a long hold
    seed();
    paused.pauseMenu.event = 4;
    hold.BeginPicture(51, &paused, 50, false);
    assert(!hold.Holding());  // off/on or missed pause transitions cannot reuse a candidate
    seed();
    paused.picture = 52;
    hold.BeginPicture(52, &paused, 50, false);
    assert(!hold.Holding());
    seed();
    hold.BeginPicture(51, &paused, 50, false);
    paused.picture = 52;
    paused.pauseMenu.event += 2;
    hold.BeginPicture(52, &paused, 50, false);
    assert(!hold.Holding());
    seed();
    hold.BeginPicture(51, &paused, 50, false);
    assert(hold.CanSampleImage(51, 50));
    assert(!hold.CanSampleImage(51, 49));
    assert(!hold.CanSampleImage(52, 50));  // a hold must be validated for each new picture
    paused.picture = 52;
    hold.BeginPicture(52, &paused, 50, false);
    assert(hold.CanSampleImage(52, 50));
    paused.picture = 53;
    paused.pauseMenu = { false, 3 };
    hold.BeginPicture(53, &paused, 50, false);
    assert(!hold.CanSampleImage(53, 50));
    assert(hold.CanSampleImage(53, 53));  // current vectors recover immediately after resume
    seed();
    hold.BeginPicture(51, &paused, 50, false);
    hold.Reset();  // render-scale/mode reset
    assert(!hold.Holding() && hold.Snapshot().picture == ~0ull);
    assert(!hold.CanSampleImage(51, 50));
    hold.BeginPicture(51, &paused, 50, false);
    assert(!hold.Holding());
    seed();
    hold.NoteWrite();  // a scene draw after the blur invalidates that image/constant pairing
    hold.BeginPicture(51, &paused, 50, false);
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
    g_drawBufferCount = 0;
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
    assert(draw.find("color[3]=velocityFrozen?HeldSceneVelocityTarget(depth->wide):SceneVelocityTarget(depth->wide);") !=
        std::string::npos);
    assert(draw.find("color[3]==s_velocityTarget.get()||color[3]==s_heldVelocityTarget.get()") != std::string::npos);
    assert(draw.find("if(color[3]&&(color[3]==s_velocityTarget.get()||color[3]==s_heldVelocityTarget.get()))key.blend[3]=~0u;") !=
        std::string::npos);
    // The combine (plain in Original too) and the full-screen passes wait for their pipeline instead
    // of being skipped: a skipped combine or bloom pass blacked the frame. A Motion Blur mode change
    // waits in full for a moment, since the other mode's scene pipelines are all new.
    assert(draw.find("constboolpicturePass=FindShaderOverride(s_ps->hash)||s_ps->hash==gpu::bloom::kShotCombinePs||!depth||!depthControl.z_enable;") !=
        std::string::npos);
    assert(draw.find("constboolwaitPipeline=(key.pad&kPipelineMotionMask)!=0||picturePass;") != std::string::npos);
    const std::string all = SquashCode(code);
    assert(all.find("if(blurSetting!=s_motionBlurSetting){s_motionBlurSetting=blurSetting;s_waitPipelinesUntil=s_frame+120;}") !=
        std::string::npos);
    const size_t held = all.find("RenderTarget*HeldSceneVelocityTarget(boolwide)");
    assert(held != std::string::npos);
    const std::string heldBody = all.substr(held, all.find("returnrt;", held) - held);
    assert(heldBody.find("CreateTarget(0,0,false,1280,wide,VK_FORMAT_R16G16_SFLOAT,720)") != std::string::npos);
    assert(heldBody.find("NoteWrite") == std::string::npos);  // the held image stays as the blur reads it
    // The camera's low-speed strength: only the static-scenery blur (not cutscene shots), applied
    // to the camera's translation only; its rotation (the far-plane flow) is never scaled by speed,
    // and above the threshold the blur is the motion between pictures alone.
    assert(all.find("sbVelocity=sbRotation+sbStrength*(sbVelocity-sbRotation);") != std::string::npos);
    assert(all.find("vec2sbRotation=sbReprojectVelocity(sbNdc,1.0,sbSplit,sbBase);") != std::string::npos);
    assert(all.find("floatsbStrength=sbSpeed<0.0?1.0:mix(%SPEED_WEAK%,1.0,smoothstep(0.0,%SPEED_FULL%,sbSpeed));") != std::string::npos);
    assert(all.find("sbVelocityAt(sbUv,sbDepth0,sbIsObject,true)") != std::string::npos);
    assert(all.find("s=PutSpeedStrength(PutCameraKnee(std::move(s)));") != std::string::npos);
    assert(all.find("constexprfloatspeedFull=100.0f/3.6f;") != std::string::npos);
    assert(all.find("constexprfloatspeedWeak=0.35f;") != std::string::npos);
    // A placeholder key is replaced wherever it appears, a GLSL comment as much as the code: one
    // left in the text is a syntax error when the shader compile runs (it blacked the composite).
    assert(all.find("pos=s.find(key,pos+text.size())") != std::string::npos);
    assert(all.find("PutAll(s,\"%SPEED_WEAK%\",speedWeak);") != std::string::npos);
    const size_t shotBlur = all.find("vec4sbShotBlur(");
    assert(shotBlur != std::string::npos);
    const std::string shotBlurBody = all.substr(shotBlur, all.find("returnsbWeight", shotBlur) - shotBlur);
    assert(shotBlurBody.find("sbStrength") == std::string::npos);
    assert(shotBlurBody.find("sbVelocityAt(sbUv,sbDepth0,sbIsObject,false)") != std::string::npos);
    // Shutters: Short 0.4 (0.6 nitrous), Long 0.6 (1.0 nitrous), in both the per-object blur and shot blur.
    assert(all.find("constfloatshutter=longShutter?0.6f:0.4f;") != std::string::npos);
    assert(all.find("constfloatnitrousShutter=longShutter?1.0f:0.6f;") != std::string::npos);
    assert(all.find("longShutter?\"0.6\":\"0.4\"") != std::string::npos);
    assert(all.find("longShutter?\"1.0\":\"0.6\"") != std::string::npos);
    // The marker is the integer bit pattern 1, a subnormal float once bit-cast: compare the bits
    // (a float compare flushes it to zero on devices that flush subnormals: RADV lost every marker).
    assert(all.find("if(sbVehicleInfoBits(5u).x!=0u)") != std::string::npos);
}

// A HUD piece drawn with the world's shaders (the GPS direction arrow) holds its place on the
// screen while the camera moves: it turns about its centre and pulses in size, and its vectors
// must be that motion, not the camera's. A draw of the same mesh whose local origin lands where
// the picture before put it is the same piece; one that moved across the screen is not.
static void CheckScreenLockedDraws()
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
    auto pointNdc = [](const Matrix& clip, float x, float y) {
        const float px = x * clip[0] + y * clip[4] + clip[12];
        const float py = x * clip[1] + y * clip[5] + clip[13];
        const float pw = x * clip[3] + y * clip[7] + clip[15];
        return std::array<float, 2>{ px / pw, py / pw };
    };
    // The arrow's clip: its origin at NDC (0, 0.36) and 1 m in front of the identity view (its
    // real matrix has clip w = 2.2: the same shape of test). It is placed at the origin, so a
    // turn or a pulse about its centre is a local matrix multiplied on the left.
    const Matrix arrow = translate(0.0f, 0.36f, 0.0f);
    const uint64_t arrowKey = 0x5C2E3E01ull, otherKey = 0x5C2E3E02ull;
    Matrix r;

    // First picture: nothing before it, so the piece is camera-static (recorded for the next).
    g_guestPictures.store(800);
    Publish(identity, identity, {}, false, {});
    assert(NoteDraw(800, arrowKey, arrow, r, LookupPictures(800)) == DrawMotion::Static);

    // Next picture: the same mesh, same place on the screen (same origin NDC and depth), turned
    // 12 degrees and pulsing: its own motion, inverse(clip now) * clip before.
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    const Matrix arrowTurned = Multiply(Multiply(rotateZ(12.0f), scaleXY(1.15f, 0.85f)), arrow);
    assert(NoteDraw(801, arrowKey, arrowTurned, r, LookupPictures(801)) == DrawMotion::Moving);
    Matrix inverseTurned;
    assert(Inverse(arrowTurned, inverseTurned));
    assert(r == Multiply(inverseTurned, arrow));
    // A point on the rim: through r, its place now comes to its place before.
    const std::array<float, 2> nowNdc = pointNdc(arrowTurned, 0.2f, 0.0f);
    const std::array<float, 2> beforeNdc = pointNdc(arrow, 0.2f, 0.0f);
    const Matrix rimPoint = { nowNdc[0], nowNdc[1], 0.0f, 1.0f };
    const Matrix moved = Multiply(rimPoint, r);
    assert(std::fabs(moved[0] - beforeNdc[0]) < 1e-4f && std::fabs(moved[1] - beforeNdc[1]) < 1e-4f);

    // The same mesh moved across the screen (origin NDC 0.2 further right): a different place,
    // not the piece; camera-static again and recorded for the picture after.
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    const Matrix arrowMoved = Multiply(translate(0.2f, 0.0f, 0.0f), arrow);
    assert(NoteDraw(802, arrowKey, arrowMoved, r, LookupPictures(802)) == DrawMotion::Static);

    // Back at its place, but the picture before drew it elsewhere: not matched.
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    assert(NoteDraw(803, arrowKey, arrow, r, LookupPictures(803)) == DrawMotion::Static);

    // A different mesh at the same place: not the arrow.
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    assert(NoteDraw(804, otherKey, arrowTurned, r, LookupPictures(804)) == DrawMotion::Static);

    // The arrow was not drawn in the picture before (only the other mesh was): nothing to match.
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    assert(NoteDraw(805, arrowKey, arrowTurned, r, LookupPictures(805)) == DrawMotion::Static);

    // Drawn again: matched, its own turn again.
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    const Matrix arrowTurnedBack = Multiply(rotateZ(-12.0f), arrow);
    assert(NoteDraw(806, arrowKey, arrowTurnedBack, r, LookupPictures(806)) == DrawMotion::Moving);
    Matrix inverseBack;
    assert(Inverse(arrowTurnedBack, inverseBack));
    assert(r == Multiply(inverseBack, arrowTurned));

    // The origin within kOriginNdc (0.02) of the picture before's is the same place; further is not.
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    const Matrix near = Multiply(translate(0.015f, 0.0f, 0.0f), arrow);
    assert(NoteDraw(807, arrowKey, near, r, LookupPictures(807)) == DrawMotion::Moving);
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    const Matrix far_ = Multiply(translate(0.045f, 0.0f, 0.0f), arrow);
    assert(NoteDraw(808, arrowKey, far_, r, LookupPictures(808)) == DrawMotion::Static);

    // A different depth (clip w) at the same origin NDC is not the same placement either: the
    // matrix doubled is no plain world transform (w = 2), and it is not matched as screen-locked.
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {});
    Matrix deep = arrow;
    for (float& v : deep)
        v *= 2.0f;
    assert(NoteDraw(809, arrowKey, deep, r, LookupPictures(809)) == DrawMotion::NotClip);

    // Split screen draws both views under one frame number: each view's pieces are its own.
    g_guestPictures.store(820);
    Publish(identity, identity, {}, false, {}, 1);
    assert(NoteDraw(820, 0x5C2E3E03ull, arrow, r, LookupPictures(820, 1)) == DrawMotion::Static);
    NoteGuestSwap();
    Publish(identity, identity, {}, false, {}, 1);
    assert(NoteDraw(821, 0x5C2E3E03ull, arrowTurned, r, LookupPictures(821, 1)) == DrawMotion::Moving);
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
    CheckPauseMenuSignals();
    CheckSkeletalHistory();
    CheckPausePictureSnapshots();
    CheckPausedBlur();
    CheckIndependentViews();
    CheckUnevenPacing();
    CheckNewCameraBaseline();
    CheckVehiclePartOwnership();
    if (argc > 1)
        CheckRendererPausedVelocity(argv[1]);
}
