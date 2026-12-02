// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
#include <gpu/motion_vectors.h>
#include <cassert>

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
    Publish(identity, identity, { vehicle }, false);
    LookupPictures(200);

    NoteGuestSwap();
    vehicle.world[12] = 11.0f;
    Publish(identity, identity, { vehicle }, false);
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
    Matrix vp = identity;
    vp[0] = vp[5] = 2.0f;
    vehicle.world[12] = 12.0f;
    vehicle.buffers = std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{ 0x3000, 0x4000 });
    Publish(identity, vp, { vehicle }, false);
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
    Publish(identity, vp, { vehicle }, false);
    LookupPictures(201);
    assert(NoteDraw(201, 123, clip, reprojection, pictures) == DrawMotion::Static);
    vehicle.world = world;
    Publish(identity, {}, { vehicle }, false);
    LookupPictures(201);
    assert(!pictures.Find(201)->valid);
    assert(NoteDraw(201, 123, clip, reprojection, pictures) == DrawMotion::Static);
    Publish(identity, vp, { vehicle }, false);
    LookupPictures(201);
    assert(NoteDraw(201, 123, clip, reprojection, pictures) == DrawMotion::Moving);
    assert(reprojection == expected);

    // Reusing the guest's ring slots must invalidate cached snapshots, including
    // the previous picture used to reproject a matched part.
    g_guestPictures.store(216);
    Publish(identity, identity, {}, false);
    NoteGuestSwap();
    Publish(identity, identity, {}, false);
    LookupPictures(201);
    assert(!pictures.Find(200) && !pictures.Find(201));
    assert(!AnyCarOwnsDraw(201, pictures));
    assert(NoteDraw(201, 123, clip, reprojection, pictures) == DrawMotion::NotClip);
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
    Publish(identity, identity, {}, true);
    VelocityConstants(100, constants);
    assert(constants[16] == 1.0f);
    NoteGuestSwap();
    Publish(identity, identity, {}, false);
    VelocityConstants(101, constants);
    assert(constants[16] == 0.0f);
    VelocityConstants(100, constants);
    assert(constants[16] == 1.0f);  // newer guest input must not change an older GPU picture
    Publish(identity, identity, {}, true);
    VelocityConstants(101, constants);
    assert(constants[16] == 1.0f);  // repeated view setups update that picture's state

    CheckVehicleSnapshots();
}
