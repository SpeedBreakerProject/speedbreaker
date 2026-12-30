// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// What Linux says about a machine's power and memory modules, for the logs'
// system summary and the bug reports. Issue #121: a laptop's GPU that shares
// the memory was slow, and nobody could see whether a low power mode or a
// single memory module held it back. All of it is readable by everyone; the
// udev database holds the modules' serial numbers too: never taken.
// Header only: tests/linux_hardware_test.cpp reads folders and texts of the
// same shape on any system.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace linuxhw
{
    inline std::string FirstLine(const std::string& path)
    {
        std::ifstream f(path);
        std::string s;
        if (f)
            std::getline(f, s);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\t'))
            s.pop_back();
        return s;
    }

    // "on AC power, battery 81% (Charging); power profile balanced; CPU governor
    // powersave (balance_performance)": what `sys` (/sys) says. A controller's or
    // a mouse's battery (scope Device) isn't the machine's.
    inline std::string PowerText(const std::string& sys = "/sys")
    {
        std::vector<std::string> supplies;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(sys + "/class/power_supply", ec), end; !ec && it != end; it.increment(ec))
            supplies.push_back(it->path().string());
        std::sort(supplies.begin(), supplies.end());
        bool charger = false, plugged = false;
        std::string battery;
        for (const std::string& s : supplies)
        {
            std::string type = FirstLine(s + "/type");
            if (type == "Battery")
            {
                // The scope first: for the other two the kernel may ask a mouse
                // or a controller itself, and wait 5 s for each answer that
                // doesn't come.
                if (FirstLine(s + "/scope") == "Device")
                    continue;
                std::string percent = FirstLine(s + "/capacity"), status = FirstLine(s + "/status");
                if (percent.empty())
                    continue;
                battery += (battery.empty() ? "battery " : " and ") + percent + "%" + (status.empty() ? std::string() : " (" + status + ")");
            }
            else if (!type.empty())  // (Mains, or USB for a USB-C charger)
            {
                charger = true;
                plugged |= FirstLine(s + "/online") == "1";
            }
        }
        std::string text = battery.empty() ? "no battery" : charger ? (plugged ? "on AC power, " : "on battery, ") + battery : battery;
        if (std::string profile = FirstLine(sys + "/firmware/acpi/platform_profile"); !profile.empty())
            text += "; power profile " + profile;
        const std::string cpu = sys + "/devices/system/cpu/cpu0/cpufreq/";
        if (std::string governor = FirstLine(cpu + "scaling_governor"); !governor.empty())
        {
            std::string wish = FirstLine(cpu + "energy_performance_preference");
            text += "; CPU governor " + governor + (wish.empty() ? std::string() : " (" + wish + ")");
        }
        return text;
    }

    // "2 x 16 GB DDR5 at 5600 MT/s", "1 x 16 GB DDR5 at 4800 MT/s in 2 slots",
    // "8 GB DDR5 at 4800 MT/s + 16 GB DDR5 at 5600 MT/s" from the udev
    // database's text for the machine (/run/udev/data/+dmi:id, systemd 248 or
    // later). Empty where it says nothing.
    inline std::string MemoryModulesText(const std::string& path = "/run/udev/data/+dmi:id")
    {
        struct Module { uint64_t size = 0; std::string type; int speed = 0, configured = 0; };
        std::map<int, Module> modules;
        int slots = 0;
        std::ifstream f(path);
        std::string line;
        while (std::getline(f, line))
        {
            int n = 0, used = 0;
            if (std::sscanf(line.c_str(), "E:MEMORY_ARRAY_NUM_DEVICES=%d", &n) == 1)
            {
                slots = n;
                continue;
            }
            if (std::sscanf(line.c_str(), "E:MEMORY_DEVICE_%d_%n", &n, &used) != 1 || used == 0)
                continue;
            size_t equals = line.find('=', size_t(used));
            if (equals == std::string::npos)
                continue;
            std::string key = line.substr(size_t(used), equals - size_t(used)), value = line.substr(equals + 1);
            if (key == "SIZE")
                modules[n].size = std::strtoull(value.c_str(), nullptr, 10);
            else if (key == "TYPE")
                modules[n].type = value.substr(0, 16);
            else if (key == "SPEED_MTS")
                modules[n].speed = std::atoi(value.c_str());
            else if (key == "CONFIGURED_SPEED_MTS")
                modules[n].configured = std::atoi(value.c_str());
        }
        std::vector<std::pair<std::string, int>> kinds;  // each kind once, with its number
        int count = 0;
        for (const auto& [n, m] : modules)
        {
            if (m.size == 0)
                continue;  // (an empty slot)
            count++;
            char size[32];
            std::snprintf(size, sizeof(size), "%.4g GB", double(m.size) / (1024.0 * 1024.0 * 1024.0));
            std::string text = size + (m.type.empty() ? std::string() : " " + m.type);
            if (int speed = m.configured > 0 ? m.configured : m.speed; speed > 0)
                text += " at " + std::to_string(speed) + " MT/s";
            auto it = std::find_if(kinds.begin(), kinds.end(), [&](const auto& k) { return k.first == text; });
            if (it == kinds.end())
                kinds.emplace_back(text, 1);
            else
                it->second++;
        }
        std::string out;
        for (const auto& [text, number] : kinds)
            out += (out.empty() ? "" : " + ") + (kinds.size() == 1 || number > 1 ? std::to_string(number) + " x " : std::string()) + text;
        if (!out.empty() && slots > count)
            out += " in " + std::to_string(slots) + " slots";
        return out;
    }
}
