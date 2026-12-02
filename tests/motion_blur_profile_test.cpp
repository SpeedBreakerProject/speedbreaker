// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
#include <gpu/motion_blur_profile.h>
#include <cassert>

int main()
{
    using namespace gpu::motionprofile;
    assert(TimestampNs(250, 5, 8, 2.0) == 22);
    assert(TimestampNs(~0ull - 4, 3, 64, 0.5) == 4);
    assert(TimestampNs(12, 12, 36, 1.0) == 0);
    assert(TimestampNs((1ull << 40) + 12, (1ull << 40) + 20, 36, 1.5) == 12);
    assert(UncoveredTimestampNs(110, 120, 100, true, 8, 1.0) == 10);
    assert(UncoveredTimestampNs(110, 120, 115, true, 8, 1.0) == 5);
    assert(UncoveredTimestampNs(110, 120, 125, true, 8, 1.0) == 0);
    assert(UncoveredTimestampNs(250, 8, 3, true, 8, 2.0) == 10);
    assert(UncoveredTimestampNs(110, 120, 115, false, 8, 1.0) == 10);
    assert(UncoveredTimestampNs(~0ull - 4, 3, ~0ull - 1, true, 64, 1.0) == 5);
    assert(UncoveredTimestampNs(110, 120, 120, true, 8, 1.0) == 0);

    GpuWindow window;
    GpuSample sample;
    sample.frame = 119;
    sample.modeMask = 1;
    sample.timed = true;
    sample.rendererNs = 100;
    sample.draws = 4;
    assert(!window.Add(sample));
    sample.frameEnd = true;
    sample.blurDraws = sample.blurTimedDraws = 1;
    sample.blurNs = 20;
    assert(!window.Add(sample));

    sample.frame = 120;
    sample.modeMask = 4;
    sample.vectorDraws = 3;
    sample.movingDraws = 1;
    sample.markerDraws = 2;
    sample.queryOverflow = 1;
    sample.blurDraws = 2;
    sample.timed = false;
    sample.queryFailures = 1;
    sample.rendererNs = 0;
    auto result = window.Add(sample);
    assert(result && result->firstFrame == 119 && result->lastFrame == 120);
    assert(result->frames == 2 && result->submissions == 3 && result->timedSubmissions == 2);
    assert(result->rendererNs == 200 && result->blurNs == 40 && result->draws == 12);
    assert(result->modeMask == 5 && result->vectorDraws == 3 && result->movingDraws == 1 && result->markerDraws == 2);
    assert(result->blurDraws == 3 && result->blurTimedDraws == 2 && result->queryOverflow == 1 && result->queryFailures == 1);

    sample = {};
    sample.frame = 240;
    sample.frameEnd = true;
    result = window.Add(sample);
    assert(result && result->firstFrame == 240 && result->lastFrame == 240);
    assert(result->frames == 1 && result->submissions == 1 && result->rendererNs == 0 && result->modeMask == 0);
}
