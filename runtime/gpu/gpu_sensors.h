// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Where Linux keeps the GPU's clock and the power it draws, below the PCI
// device's sysfs folder (gpu/pcie_link.h's SysfsDir), for the [perf] line.
// Issue #121: a laptop's Radeon 660M raced at 44 fps where a Steam Deck, with
// as many shader cores, has its GPU done in half a frame. Whether the chip was
// held at a low clock (power mode, heat) or waited for its memory, the report
// could not say; the milliseconds alone never do.
//   amdgpu: hwmon/hwmon<n>/freq1_input (Hz, "sclk"), power1_average or, on
//           newer kernels, power1_input (microwatts; an APU's whole package)
//   i915:   drm/card<n>/gt/gt0/rps_act_freq_mhz, older gt_act_freq_mhz (MHz)
//   xe:     tile0/gt0/freq0/act_freq (MHz)
// NVIDIA's own driver keeps neither there: unknown. The Steam Frame's Adreno
// is no PCI device; its kernel counts the time at each clock (gpu_clock.cpp).
// Vulkan-free and header only: tests/gpu_sensors_test.cpp reads folders of
// these shapes.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace gpu::sensors
{
    // A file's first line as a number; -1 where there is none (no such file, a
    // card that sleeps: the read fails).
    inline double ReadNumber(const std::string& path)
    {
        std::ifstream f(path);
        std::string s;
        double v = -1.0;
        if (!f || !std::getline(f, s) || std::sscanf(s.c_str(), "%lf", &v) != 1 || v < 0.0)
            return -1.0;
        return v;
    }

    struct Files
    {
        std::string clock;        // empty: unknown
        double clockToMHz = 1.0;
        std::string power;        // empty: unknown
        double powerToWatts = 1.0;

        double MHz() const { double v = clock.empty() ? -1.0 : ReadNumber(clock); return v < 0.0 ? -1.0 : v * clockToMHz; }
        double Watts() const { double v = power.empty() ? -1.0 : ReadNumber(power); return v < 0.0 ? -1.0 : v * powerToWatts; }
    };

    // The folders in `dir` whose name starts with `prefix`, in order of name.
    inline std::vector<std::string> Folders(const std::string& dir, const std::string& prefix)
    {
        std::vector<std::string> out;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            if (it->path().filename().string().starts_with(prefix))
                out.push_back(it->path().string());
        std::sort(out.begin(), out.end());
        return out;
    }

    // The files of the GPU whose sysfs folder is `dir`: those that can be read now.
    inline Files Find(const std::string& dir)
    {
        Files files;
        for (const std::string& h : Folders(dir + "/hwmon", "hwmon"))
        {
            if (files.clock.empty() && ReadNumber(h + "/freq1_input") >= 0.0)
            {
                files.clock = h + "/freq1_input";
                files.clockToMHz = 1e-6;
            }
            for (const char* name : { "/power1_average", "/power1_input" })
                if (files.power.empty() && ReadNumber(h + name) >= 0.0)
                {
                    files.power = h + name;
                    files.powerToWatts = 1e-6;
                }
        }
        if (files.clock.empty())
        {
            std::vector<std::string> paths{ dir + "/tile0/gt0/freq0/act_freq" };
            for (const std::string& card : Folders(dir + "/drm", "card"))
            {
                paths.push_back(card + "/gt/gt0/rps_act_freq_mhz");
                paths.push_back(card + "/gt_act_freq_mhz");
            }
            for (const std::string& path : paths)
                if (files.clock.empty() && ReadNumber(path) >= 0.0)
                    files.clock = path;
        }
        return files;
    }

    // The mean of what one thread adds since another last took it: sum and
    // count in one word, so neither can be seen without the other.
    class Mean
    {
    public:
        void Add(double value)
        {
            if (value >= 0.0)
                m_word.fetch_add((uint64_t(value * 16.0 + 0.5) << 20) + 1, std::memory_order_relaxed);
        }
        // -1 when nothing was added.
        double Take()
        {
            uint64_t word = m_word.exchange(0, std::memory_order_relaxed);
            uint64_t count = word & 0xFFFFF;
            return count ? double(word >> 20) / 16.0 / double(count) : -1.0;
        }

    private:
        std::atomic<uint64_t> m_word{ 0 };
    };
}
