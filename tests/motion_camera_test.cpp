// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
#include <gpu/motion_vectors.h>
#include <gpu/motion_blur_pause.h>
#include <game/pause_menu_signal.h>
#include <game/skeletal_motion.h>
#include <gpu/skeletal_vectors.h>
#include <cassert>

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
    assert(constants[12] == 0.0125f && constants[16] == 1.0f);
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

    // A camera moving at a steady 1 m a step, its pictures drawn every step or with steps skipped
    // (the game raises its render skip under load, so a picture then covers three steps and three
    // metres) and at a tenth of that (so the spike rule is quiet): neither is a cut, and the
    // smoothed step is the picture's own, because the intervals differ but the speed does not.
    g_guestPictures.store(1000);
    {
        const Matrix view = Identity();
        Publish(view, view, {}, false, {}, 0, 0.0);
    }
    double worldStep = 0.0;
    float metres = 0.0f;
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
        assert(std::fabs(std::fabs(camera.reprojection[12]) - 0.01f * steps) < 1e-5f);
        assert(std::fabs(LookupSmoothed(picture)[12] - camera.reprojection[12]) < 2e-3f);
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

int main()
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
    assert(constants[17] == 0.0f && constants[18] == 0.0f && constants[19] == 0.0f);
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

    CheckVehicleSnapshots();
    CheckPauseMenuSignals();
    CheckSkeletalHistory();
    CheckPausePictureSnapshots();
    CheckPausedBlur();
    CheckIndependentViews();
    CheckUnevenPacing();
    CheckNewCameraBaseline();
    CheckVehiclePartOwnership();
}
