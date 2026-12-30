// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The GPU's clock for the [perf] line, on Linux. It tells a GPU that is slower
// because it clocks down (heat, power) from one that is shared (the headset's
// compositor) or that waits for its memory.
// Where the kernel keeps the time spent at each frequency (devfreq's
// trans_stat: the Steam Frame's Adreno, under /sys/class/devfreq/<...>.gpu),
// the exact average; for AMD's and Intel's GPUs the mean of the clock twice a
// second (Sample, the watchdog's thread), AMD's with the power it draws
// (gpu/gpu_sensors.h).
#pragma once
#include <string>

namespace gpu::clock
{
    // The GPU in use: its PCI device's sysfs folder (gpu/pcie_link.h's
    // SysfsDir), once, as the device is chosen.
    void Use(const std::string& pciFolder);
    // Reads the clock and the power now: two small files, 12 us each on a
    // Steam Machine. Nothing before Use, and where the GPU's driver keeps none.
    void Sample();
    // The average clock since the previous call, in MHz; 0 where unknown
    // (macOS, NVIDIA's driver) and, with devfreq, on the first call.
    double AverageMHzSinceLast();
    // The average power since the previous call, in watts (an APU's: the whole
    // chip's); 0 where unknown.
    double AverageWattsSinceLast();
}
