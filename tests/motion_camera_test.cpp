// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
#include <gpu/motion_vectors.h>
#include <cassert>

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
}
