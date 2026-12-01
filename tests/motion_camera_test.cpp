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
}
