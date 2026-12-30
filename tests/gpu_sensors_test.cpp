// Tests for gpu::sensors (runtime/gpu/gpu_sensors.h): the GPU's clock and power
// from sysfs folders shaped like amdgpu's, i915's and xe's, and the mean that
// goes from the watchdog's thread to the [perf] line. From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/gpu_sensors_test.cpp -o build/gpu_sensors_test
//   build/gpu_sensors_test
// The amdgpu folder is a Steam Machine's (2026-12-29).
#include <gpu/gpu_sensors.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

using namespace gpu::sensors;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void Put(const std::filesystem::path& p, const char* text)
{
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

static bool Near(double a, double b) { return std::fabs(a - b) < 0.01; }

static void Amd(const std::filesystem::path& gpu)
{
    std::filesystem::path h = gpu / "hwmon" / "hwmon5";
    Put(h / "name", "amdgpu\n");
    Put(h / "freq1_input", "940000000\n");
    Put(h / "freq2_input", "1124000000\n");
    Put(h / "power1_average", "22000000\n");
    Files f = Find(gpu.string());
    CHECK(Near(f.MHz(), 940) && Near(f.Watts(), 22), "%.1f MHz %.1f W", f.MHz(), f.Watts());

    // A newer kernel names the power otherwise.
    std::filesystem::remove(h / "power1_average");
    Put(h / "power1_input", "15500000\n");
    f = Find(gpu.string());
    CHECK(Near(f.MHz(), 940) && Near(f.Watts(), 15.5), "%.1f MHz %.1f W", f.MHz(), f.Watts());

    // Read anew each time; a read that fails later (the card sleeps) is unknown, not 0.
    Put(h / "freq1_input", "2200000000\n");
    CHECK(Near(f.MHz(), 2200), "%.1f MHz", f.MHz());
    Put(h / "freq1_input", "\n");
    CHECK(f.MHz() < 0, "%.1f MHz from an empty file", f.MHz());
    std::filesystem::remove(h / "freq1_input");
    CHECK(f.MHz() < 0, "%.1f MHz without a file", f.MHz());
}

static void Intel(const std::filesystem::path& root)
{
    std::filesystem::path i915 = root / "i915";
    Put(i915 / "drm" / "card1" / "gt_act_freq_mhz", "300\n");
    Files f = Find(i915.string());
    CHECK(Near(f.MHz(), 300) && f.Watts() < 0, "older i915: %.1f MHz %.1f W", f.MHz(), f.Watts());
    Put(i915 / "drm" / "card1" / "gt" / "gt0" / "rps_act_freq_mhz", "1150\n");
    f = Find(i915.string());
    CHECK(Near(f.MHz(), 1150), "i915: %.1f MHz", f.MHz());
    // (A render node's folder beside the card's holds no clock.)
    Put(i915 / "drm" / "renderD128" / "gt_act_freq_mhz", "1\n");
    CHECK(Near(Find(i915.string()).MHz(), 1150), "i915 beside a render node");

    std::filesystem::path xe = root / "xe";
    Put(xe / "tile0" / "gt0" / "freq0" / "act_freq", "2050\n");
    Put(xe / "tile0" / "gt1" / "freq0" / "act_freq", "100\n");
    f = Find(xe.string());
    CHECK(Near(f.MHz(), 2050) && f.Watts() < 0, "xe: %.1f MHz %.1f W", f.MHz(), f.Watts());
}

static void Nothing(const std::filesystem::path& root)
{
    Put(root / "nvidia" / "vendor", "0x10de\n");
    Files f = Find((root / "nvidia").string());
    CHECK(f.clock.empty() && f.power.empty() && f.MHz() < 0 && f.Watts() < 0, "a card that says nothing");
    f = Find((root / "missing").string());
    CHECK(f.clock.empty() && f.power.empty(), "no such folder");
    CHECK(ReadNumber((root / "missing").string()) < 0, "no such file");
    Put(root / "text", "N/A\n");
    CHECK(ReadNumber((root / "text").string()) < 0, "not a number");
}

static void Means()
{
    Mean m;
    CHECK(m.Take() < 0, "nothing added");
    m.Add(1000);
    m.Add(2000);
    m.Add(-1);  // (a read that failed counts for nothing)
    CHECK(Near(m.Take(), 1500), "the mean of two");
    CHECK(m.Take() < 0, "taken");
    m.Add(0);
    CHECK(Near(m.Take(), 0), "a chip that stood still is 0, not unknown");
    for (int i = 0; i < 100000; i++)  // 14 hours at two a second
        m.Add(3000.5);
    CHECK(Near(m.Take(), 3000.5), "a long time");
    // From two threads: no sum without its count.
    std::thread add([&] { for (int i = 0; i < 200000; i++) m.Add(1234); });
    double lowest = 1e9, highest = 0;
    for (int i = 0; i < 20000; i++)
        if (double v = m.Take(); v >= 0)
        {
            lowest = std::min(lowest, v);
            highest = std::max(highest, v);
        }
    add.join();
    m.Take();
    CHECK(lowest > 1e8 || (Near(lowest, 1234) && Near(highest, 1234)), "%.2f to %.2f", lowest, highest);
}

int main()
{
    std::filesystem::path root = std::filesystem::temp_directory_path() / ("gpu_sensors_test_" + std::to_string(std::rand()) + std::to_string(uintptr_t(&g_failures) & 0xFFFF));
    std::filesystem::remove_all(root);
    Amd(root / "amd");
    Intel(root);
    Nothing(root);
    Means();
    std::filesystem::remove_all(root);
    if (g_failures)
    {
        printf("%d FAILED\n", g_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
