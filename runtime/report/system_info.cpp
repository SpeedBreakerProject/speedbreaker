// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See report.h.
//
// The system summary at the top of every log and in every report: enough to
// tell a tester's machine from another without asking them anything. The
// host facts are read here; the GPU, the display and the game install come
// from the modules that know them (SetSystemItem).
#include <stdafx.h>
#include "report.h"
#include "internal.h"
#include "linux_hardware.h"

#include <user/paths.h>
#include <user/settings.h>

#include <fstream>
#include <set>
#include <sstream>

#ifdef _WIN32
#include <intrin.h>
#else
#include <sys/utsname.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
#ifdef __ANDROID__
#include <sys/system_properties.h>

#include <cctype>
#endif

#ifndef _WIN32
extern char** environ;
#endif

namespace report
{
    namespace
    {
        std::mutex s_mutex;
        std::vector<std::pair<std::string, std::string>> s_items;  // in the order first set

        // The summary as last logged, for the crash handler (which can't build it).
        char s_logged[24 * 1024];
        std::atomic<bool> s_loggedReady{ false };

        std::string ReadFile(const char* path, size_t limit = 1 << 20)
        {
            std::ifstream in(path, std::ios::binary);
            std::string text;
            if (!in)
                return text;
            text.resize(limit);
            in.read(text.data(), std::streamsize(limit));
            text.resize(size_t(in.gcount()));
            return text;
        }

        std::string Trim(std::string s)
        {
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
                s.pop_back();
            size_t start = s.find_first_not_of(" \t");
            return start == std::string::npos ? std::string() : s.substr(start);
        }

        // KEY=value or KEY="value" from an os-release file.
        std::string OsReleaseValue(const std::string& text, const char* key)
        {
            std::istringstream in(text);
            std::string line;
            std::string prefix = std::string(key) + "=";
            while (std::getline(in, line))
                if (line.starts_with(prefix))
                {
                    std::string v = Trim(line.substr(prefix.size()));
                    if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front())
                        v = v.substr(1, v.size() - 2);
                    return v;
                }
            return {};
        }

        std::string OsReleaseName(const std::string& text)
        {
            std::string name = OsReleaseValue(text, "PRETTY_NAME");
            if (name.empty())
                name = OsReleaseValue(text, "NAME");
            std::string version = OsReleaseValue(text, "VERSION_ID");
            std::string build = OsReleaseValue(text, "BUILD_ID");
            if (!version.empty() && name.find(version) == std::string::npos)
                name += " " + version;
            if (!build.empty())
                name += " (build " + build + ")";
            return name;
        }

#ifdef __APPLE__
        std::string Sysctl(const char* name)
        {
            char value[256];
            size_t size = sizeof(value);
            if (sysctlbyname(name, value, &size, nullptr, 0) != 0 || size == 0)
                return {};
            return Trim(std::string(value, strnlen(value, size)));
        }

        int64_t SysctlInt(const char* name)
        {
            int64_t value = 0;
            size_t size = sizeof(value);
            if (sysctlbyname(name, &value, &size, nullptr, 0) != 0)
                return -1;
            if (size == sizeof(int32_t))
            {
                int32_t v32;
                memcpy(&v32, &value, sizeof(v32));
                return v32;
            }
            return value;
        }
#endif

#ifdef __ANDROID__
        // A system property ("ro.product.model"), empty if unset. As a C
        // string: the NDK's libc++ formats a char array whole, NULs and all.
        std::string Property(const char* name)
        {
            char value[PROP_VALUE_MAX] = {};
            if (__system_property_get(name, value) <= 0)
                return {};
            return Trim(std::string(static_cast<const char*>(value)));
        }

        bool StartsWithNoCase(const std::string& text, const std::string& prefix)
        {
            return text.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), text.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            });
        }

        // "Google Pixel 7 Pro" ("motorola edge 40", not "motorola motorola
        // edge 40"), from two properties.
        std::string MakerAndModel(const char* makerProperty, const char* modelProperty)
        {
            std::string maker = Property(makerProperty), model = Property(modelProperty);
            if (maker.empty() || StartsWithNoCase(model, maker))
                return model;
            return Trim(maker + " " + model);
        }

        // Arm's own cores by the part number in /proc/cpuinfo (Linux's
        // arch/arm64/include/asm/cputype.h): arm64 has no "model name" there.
        const char* ArmCoreName(unsigned long implementer, unsigned long part)
        {
            if (implementer != 0x41)
                return nullptr;
            switch (part)
            {
            case 0xd03: return "Cortex-A53";
            case 0xd04: return "Cortex-A35";
            case 0xd05: return "Cortex-A55";
            case 0xd07: return "Cortex-A57";
            case 0xd08: return "Cortex-A72";
            case 0xd09: return "Cortex-A73";
            case 0xd0a: return "Cortex-A75";
            case 0xd0b: return "Cortex-A76";
            case 0xd0d: return "Cortex-A77";
            case 0xd41: return "Cortex-A78";
            case 0xd44: return "Cortex-X1";
            case 0xd46: return "Cortex-A510";
            case 0xd47: return "Cortex-A710";
            case 0xd48: return "Cortex-X2";
            case 0xd4b: return "Cortex-A78C";
            case 0xd4c: return "Cortex-X1C";
            case 0xd4d: return "Cortex-A715";
            case 0xd4e: return "Cortex-X3";
            case 0xd80: return "Cortex-A520";
            case 0xd81: return "Cortex-A720";
            case 0xd82: return "Cortex-X4";
            case 0xd85: return "Cortex-X925";
            case 0xd87: return "Cortex-A725";
            }
            return nullptr;
        }
#endif

#ifdef _WIN32
        std::string Utf8(const wchar_t* wide)
        {
            int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
            if (n <= 1)
                return {};
            std::string out(size_t(n - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), n, nullptr, nullptr);
            return out;
        }

        std::string RegistryString(const wchar_t* key, const wchar_t* value)
        {
            wchar_t buffer[256];
            DWORD size = sizeof(buffer);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
                return {};
            return Trim(Utf8(buffer));
        }

        DWORD RegistryNumber(const wchar_t* key, const wchar_t* value)
        {
            DWORD number = 0, size = sizeof(number);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_DWORD, nullptr, &number, &size) != ERROR_SUCCESS)
                return 0;
            return number;
        }

        // Windows 10 and 11 both report 10.0: the build tells them apart.
        std::string OsText()
        {
            RTL_OSVERSIONINFOW version{};
            version.dwOSVersionInfoSize = sizeof(version);
            using RtlGetVersionFn = LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
            if (auto get = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")))
                get(&version);
            const wchar_t* key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
            std::string display = RegistryString(key, L"DisplayVersion");
            std::string edition = RegistryString(key, L"EditionID");
            return std::format("Windows {}{}{}{} (build {}.{}), x64", version.dwBuildNumber >= 22000 ? 11 : 10,
                edition.empty() ? "" : " ", edition, display.empty() ? "" : " " + display, version.dwBuildNumber,
                RegistryNumber(key, L"UBR"));
        }

        std::string MachineText()
        {
            // Lenovo keeps the model's name in SystemVersion ("ThinkPad T14
            // Gen 1") and its type number in SystemProductName.
            const wchar_t* key = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
            std::string text = Trim(RegistryString(key, L"SystemManufacturer") + " " + RegistryString(key, L"SystemProductName"));
            std::string version = RegistryString(key, L"SystemVersion");
            if (!version.empty() && version != "None" && text.find(version) == std::string::npos)
                text += " (" + version + ")";
            return text;
        }

        std::string CpuText()
        {
            int r[4];
            char brand[49] = "";
            __cpuid(r, int(0x80000000));
            if (unsigned(r[0]) >= 0x80000004u)
                for (int i = 0; i < 3; i++)
                {
                    __cpuid(r, int(0x80000002 + i));
                    memcpy(brand + 16 * i, r, 16);
                }
            DWORD bytes = 0;
            GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
            std::vector<uint8_t> buffer(bytes);
            size_t cores = 0;
            if (bytes && GetLogicalProcessorInformationEx(RelationProcessorCore,
                    reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()), &bytes))
                for (DWORD at = 0; at < bytes;)
                {
                    auto* info = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + at);
                    cores++;
                    at += info->Size;
                }
            std::string model = Trim(brand);
            return std::format("{}, {} cores / {} threads", model.empty() ? "unknown CPU" : model, cores, std::thread::hardware_concurrency());
        }

        std::string MemoryText()
        {
            constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
            MEMORYSTATUSEX m{};
            m.dwLength = sizeof(m);
            GlobalMemoryStatusEx(&m);
            return std::format("{:.1f} GB ({:.1f} GB available at startup), commit limit {:.1f} GB", double(m.ullTotalPhys) / kGiB,
                double(m.ullAvailPhys) / kGiB, double(m.ullTotalPageFile) / kGiB);
        }

        // Mains or battery, and Windows' power mode (Settings > System >
        // Power): on the ThinkPad, Best performance ran a race 25% faster
        // than Balanced, on the same settings.
        std::string PowerText()
        {
            std::string text = "power source unknown";
            SYSTEM_POWER_STATUS status{};
            if (GetSystemPowerStatus(&status))
            {
                text = status.ACLineStatus == 1 ? "on AC power" : status.ACLineStatus == 0 ? "on battery" : "power source unknown";
                if (status.BatteryFlag != 128 && status.BatteryFlag != 255 && status.BatteryLifePercent <= 100)
                    text += std::format(", battery {}%", status.BatteryLifePercent);
                if (status.SystemStatusFlag == 1)
                    text += ", battery saver on";
            }
            // powrprof's PowerGetEffectiveOverlayScheme, looked up so that a
            // Windows without it still starts.
            using OverlayFn = DWORD(WINAPI*)(GUID*);
            if (HMODULE powrprof = LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
            {
                GUID overlay{};
                auto get = reinterpret_cast<OverlayFn>(GetProcAddress(powrprof, "PowerGetEffectiveOverlayScheme"));
                if (get && get(&overlay) == ERROR_SUCCESS)
                {
                    std::string id = std::format("{:08x}-{:04x}-{:04x}-{:02x}{:02x}-{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}", overlay.Data1,
                        overlay.Data2, overlay.Data3, overlay.Data4[0], overlay.Data4[1], overlay.Data4[2], overlay.Data4[3],
                        overlay.Data4[4], overlay.Data4[5], overlay.Data4[6], overlay.Data4[7]);
                    const char* mode = id == "00000000-0000-0000-0000-000000000000"   ? "Balanced"
                                       : id == "ded574b5-45a0-4f42-8737-46345c09c238" ? "Best performance"
                                       : id == "961cc777-2547-4f9d-8174-7d86181b8a7a" ? "Best power efficiency"
                                                                                        : nullptr;
                    text += mode ? std::format("; power mode {}", mode) : std::format("; power mode overlay {}", id);
                }
                FreeLibrary(powrprof);
            }
            return text;
        }

        // GPU resets Windows recorded in the last 14 days (GitHub #57, #99,
        // #101): Windows Error Reporting's LiveKernelEvent records in the
        // Application log (event 1001: P1 141 = a GPU engine that stopped
        // answering and was reset, 117 = one that recovered), each with its
        // fault bucket once WER has read the dump, which says why: on the
        // ThinkPad's UHD 620 (2026-11-14) LKD_0x141_Tdr:C_AppFault_IMAGE_
        // igdkmd64.sys_GEN9CFL_0_PAGEFAULT, a GPU page fault the app caused.
        // A device loss writes it ten seconds or so after the game has
        // ended, so the next session's log (and bug report) carries it. The
        // number and the newest three (UTC time, P1, bucket); nothing else
        // of the record (its file paths name the user's folders). wevtapi is
        // looked up, as powrprof above: a Windows without it still starts.
        std::string GpuResetsText()
        {
            HMODULE wevtapi = LoadLibraryExW(L"wevtapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!wevtapi)
                return "not read (no wevtapi.dll)";
            using QueryFn = HANDLE(WINAPI*)(HANDLE, LPCWSTR, LPCWSTR, DWORD);
            using NextFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE*, DWORD, DWORD, DWORD*);
            using RenderFn = BOOL(WINAPI*)(HANDLE, HANDLE, DWORD, DWORD, PVOID, DWORD*, DWORD*);
            using CloseFn = BOOL(WINAPI*)(HANDLE);
            auto query = reinterpret_cast<QueryFn>(GetProcAddress(wevtapi, "EvtQuery"));
            auto next = reinterpret_cast<NextFn>(GetProcAddress(wevtapi, "EvtNext"));
            auto render = reinterpret_cast<RenderFn>(GetProcAddress(wevtapi, "EvtRender"));
            auto close = reinterpret_cast<CloseFn>(GetProcAddress(wevtapi, "EvtClose"));
            std::string text;
            if (!query || !next || !render || !close)
                text = "not read (wevtapi without EvtQuery)";
            else
            {
                constexpr DWORD kChannelPath = 0x1, kReverse = 0x200, kRenderXml = 1;  // EvtQueryChannelPath, EvtQueryReverseDirection, EvtRenderEventXml
                HANDLE results = query(nullptr, L"Application",
                    L"*[System[Provider[@Name='Windows Error Reporting'] and (EventID=1001) and TimeCreated[timediff(@SystemTime) <= 1209600000]]]",
                    kChannelPath | kReverse);
                if (!results)
                    text = std::format("not read (EvtQuery error {})", GetLastError());
                else
                {
                    uint32_t resets = 0, read = 0;
                    std::vector<std::string> newest;
                    HANDLE events[16];
                    DWORD returned = 0;
                    std::wstring xml;
                    while (read < 400 && next(results, 16, events, 2000, 0, &returned))
                    {
                        for (DWORD i = 0; i < returned; i++, read++)
                        {
                            DWORD used = 0, props = 0;
                            xml.assign(4096, L'\0');
                            if (!render(nullptr, events[i], kRenderXml, DWORD(xml.size() * sizeof(wchar_t)), xml.data(), &used, &props) &&
                                GetLastError() == ERROR_INSUFFICIENT_BUFFER)
                            {
                                xml.assign(used / sizeof(wchar_t) + 1, L'\0');
                                render(nullptr, events[i], kRenderXml, DWORD(xml.size() * sizeof(wchar_t)), xml.data(), &used, &props);
                            }
                            close(events[i]);
                            const std::string x = Utf8(xml.c_str());
                            // EventData: bucket, its type, the event's name, the response, the cab, P1...
                            std::vector<std::string> data;
                            for (size_t at = x.find("<EventData>"); at != std::string::npos && data.size() < 6;)
                            {
                                size_t open = x.find("<Data", at);
                                if (open == std::string::npos)
                                    break;
                                size_t start = x.find('>', open), end = x.find("</Data>", open), empty = x.find("/>", open);
                                if (start == std::string::npos)
                                    break;
                                if (empty != std::string::npos && empty < start)  // <Data/>
                                {
                                    data.emplace_back();
                                    at = empty + 2;
                                    continue;
                                }
                                if (end == std::string::npos)
                                    break;
                                data.push_back(x.substr(start + 1, end - start - 1));
                                at = end + 7;
                            }
                            // (The first record of a reset, before WER has read its dump, has no bucket; other
                            // live kernel events (USB, Wi-Fi...) aren't the GPU's.)
                            if (data.size() < 6 || data[2] != "LiveKernelEvent" || data[0].empty() || (data[5] != "141" && data[5] != "117"))
                                continue;
                            resets++;
                            if (newest.size() < 3)
                            {
                                std::string when;
                                if (size_t t = x.find("SystemTime='"); t != std::string::npos && t + 31 <= x.size())
                                    when = x.substr(t + 12, 10) + " " + x.substr(t + 23, 8) + " UTC";
                                else if (size_t t2 = x.find("SystemTime=\""); t2 != std::string::npos && t2 + 31 <= x.size())
                                    when = x.substr(t2 + 12, 10) + " " + x.substr(t2 + 23, 8) + " UTC";
                                // (Only these few characters: a bucket names a driver and a reason.)
                                std::string bucket = data[0].substr(0, 120);
                                newest.push_back(std::format("{} {} {}", when, data[5].substr(0, 8), bucket));
                            }
                        }
                    }
                    close(results);
                    text = resets ? std::format("{} in the last 14 days; the newest: ", resets) : "none in the last 14 days";
                    for (size_t i = 0; i < newest.size(); i++)
                        text += (i ? "; " : "") + newest[i];
                }
            }
            FreeLibrary(wevtapi);
            return text;
        }
#else
        std::string OsText()
        {
            struct utsname u{};
            uname(&u);
            // As C strings: the NDK's libc++ formats a char array whole, NULs
            // and all (Android's logs and reports were cut at "OS: Linux,
            // Linux"); Apple's stops at the NUL.
            const char *sysname = u.sysname, *release = u.release, *machine = u.machine;
            std::string kernel = std::format("{} {} {}", sysname, release, machine);
#if defined(__APPLE__) && TARGET_OS_IOS
            return std::format("{} {} ({}), {}", Sysctl("hw.machine").starts_with("iPad") ? "iPadOS" : "iOS",
                Sysctl("kern.osproductversion"), Sysctl("kern.osversion"), kernel);
#elif defined(__APPLE__)
            return std::format("macOS {} ({}), {}", Sysctl("kern.osproductversion"), Sysctl("kern.osversion"), kernel);
#elif defined(__ANDROID__)
            // No os-release: the system's own properties, "Android 16 (API 36)".
            auto property = [](const char* name) {
                std::string value = Property(name);
                return value.empty() ? std::string("?") : value;
            };
            return std::format("Android {} (API {}), {}", property("ro.build.version.release"), property("ro.build.version.sdk"),
                kernel);
#else
            std::string os = OsReleaseName(ReadFile("/etc/os-release"));
            // A distrobox/toolbox container shows the host's root at /run/host:
            // the host (SteamOS) is what the tester knows, the container what
            // the game was built in.
            std::string host = OsReleaseName(ReadFile("/run/host/etc/os-release"));
            if (!host.empty() && host != os)
                return std::format("{}, {}; in a container: {}", host, kernel, os.empty() ? "Linux" : os);
            return std::format("{}, {}", os.empty() ? "Linux" : os, kernel);
#endif
        }

        std::string MachineText()
        {
#if defined(__APPLE__) && TARGET_OS_IOS
            return Sysctl("hw.machine");  // e.g. iPad14,6 (hw.model is the board name)
#elif defined(__APPLE__)
            return Sysctl("hw.model");
#elif defined(__ANDROID__)
            // No DMI on a phone: its maker and model as Android names them
            // ("Google Pixel 7 Pro"), and the device's code name ("cheetah").
            std::string text = MakerAndModel("ro.product.manufacturer", "ro.product.model");
            std::string device = Property("ro.product.device");
            if (!device.empty() && device != Property("ro.product.model"))
                text = text.empty() ? device : text + " (" + device + ")";
            return text;
#else
            std::string vendor = Trim(ReadFile("/sys/class/dmi/id/sys_vendor", 256));
            std::string product = Trim(ReadFile("/sys/class/dmi/id/product_name", 256));
            std::string text = Trim(vendor + " " + product);
            // Valve's code names.
            if (vendor == "Valve" && product == "Jupiter")
                text += " (Steam Deck LCD)";
            else if (vendor == "Valve" && product == "Galileo")
                text += " (Steam Deck OLED)";
            else if (vendor == "Valve" && product == "Fremont")
                text += " (Steam Machine)";
            return text;
#endif
        }

        std::string CpuText()
        {
            unsigned logical = std::thread::hardware_concurrency();
#ifdef __APPLE__
            std::string model = Sysctl("machdep.cpu.brand_string");
            int64_t perf = SysctlInt("hw.perflevel0.physicalcpu"), eff = SysctlInt("hw.perflevel1.physicalcpu");
            if (perf > 0 && eff > 0)
                return std::format("{}, {} performance + {} efficiency cores", model, perf, eff);
            return std::format("{}, {} cores / {} threads", model, SysctlInt("hw.physicalcpu"), logical);
#elif defined(__ANDROID__)
            // The chip from the system's properties (Android 12 and later),
            // else the kernel's Hardware line or the board's name; then the
            // cores by kind and top clock: "Google GS201, 8 cores: 4x
            // Cortex-A55 at 1.80 GHz + 2x Cortex-A78 at 2.35 GHz + 2x
            // Cortex-X1 at 2.85 GHz".
            std::string soc = MakerAndModel("ro.soc.manufacturer", "ro.soc.model");
            struct Core
            {
                unsigned long implementer = 0, part = 0;
                long maxKHz = 0;
                bool operator==(const Core&) const = default;
            };
            std::vector<std::pair<int, Core>> cores;  // (processor number, its kind)
            std::string hardware;
            std::istringstream in(ReadFile("/proc/cpuinfo", 4 << 20));
            std::string line;
            while (std::getline(in, line))
            {
                size_t colon = line.find(':');
                if (colon == std::string::npos)
                    continue;
                std::string key = Trim(line.substr(0, colon)), value = Trim(line.substr(colon + 1));
                if (key == "processor")
                    cores.push_back({ std::atoi(value.c_str()), Core{} });
                else if (key == "CPU implementer" && !cores.empty())
                    cores.back().second.implementer = std::strtoul(value.c_str(), nullptr, 0);
                else if (key == "CPU part" && !cores.empty())
                    cores.back().second.part = std::strtoul(value.c_str(), nullptr, 0);
                else if (key == "Hardware" && hardware.empty())
                    hardware = value;
            }
            if (soc.empty())
                soc = !hardware.empty() ? hardware : Property("ro.board.platform");
            if (soc.empty())
                soc = "unknown SoC";
            if (cores.empty())
                return std::format("{}, {} threads", soc, logical);
            // Kinds in the order first seen (Android numbers the small cores first).
            std::vector<std::pair<Core, int>> kinds;
            for (auto& [number, core] : cores)
            {
                core.maxKHz = std::atol(ReadFile(std::format("/sys/devices/system/cpu/cpu{}/cpufreq/cpuinfo_max_freq", number).c_str(), 64).c_str());
                auto kind = std::find_if(kinds.begin(), kinds.end(), [&](const auto& k) { return k.first == core; });
                if (kind == kinds.end())
                    kinds.push_back({ core, 1 });
                else
                    kind->second++;
            }
            std::string layout;
            for (const auto& [core, count] : kinds)
            {
                const char* name = ArmCoreName(core.implementer, core.part);
                layout += std::format("{}{}x {}{}", layout.empty() ? "" : " + ", count,
                    name ? std::string(name) : std::format("part {:#x}:{:#x}", core.implementer, core.part),
                    core.maxKHz > 0 ? std::format(" at {:.2f} GHz", double(core.maxKHz) / 1e6) : std::string());
            }
            return std::format("{}, {} cores: {}", soc, cores.size(), layout);
#else
            std::string info = ReadFile("/proc/cpuinfo", 4 << 20);
            std::string model;
            std::set<std::pair<std::string, std::string>> cores;
            std::string physical;
            std::istringstream in(info);
            std::string line;
            while (std::getline(in, line))
            {
                size_t colon = line.find(':');
                if (colon == std::string::npos)
                    continue;
                std::string key = Trim(line.substr(0, colon)), value = Trim(line.substr(colon + 1));
                if (key == "model name" && model.empty())
                    model = value;
                else if (key == "physical id")
                    physical = value;
                else if (key == "core id")
                    cores.insert({ physical, value });
            }
            if (cores.empty())
                return std::format("{}, {} threads", model.empty() ? "unknown CPU" : model, logical);
            return std::format("{}, {} cores / {} threads", model.empty() ? "unknown CPU" : model, cores.size(), logical);
#endif
        }

        std::string MemoryText()
        {
            constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
#ifdef __APPLE__
            return std::format("{:.1f} GB", double(SysctlInt("hw.memsize")) / kGiB);
#else
            std::string info = ReadFile("/proc/meminfo");
            auto field = [&](const char* key) -> double {
                size_t at = info.find(std::string(key) + ":");
                return at == std::string::npos ? -1.0 : std::atof(info.c_str() + at + strlen(key) + 1) * 1024.0;
            };
            double total = field("MemTotal"), available = field("MemAvailable"), swap = field("SwapTotal");
            std::string text = std::format("{:.1f} GB ({:.1f} GB available at startup), swap {:.1f} GB", total / kGiB, available / kGiB,
                std::max(swap, 0.0) / kGiB);
#ifndef __ANDROID__
            // An integrated GPU lives on them: one module is half the width of
            // two (issue #121). Read once: they don't change.
            static const std::string modules = linuxhw::MemoryModulesText();
            if (!modules.empty())
                text += "; modules: " + modules;
#endif
            return text;
#endif
        }
#endif

        // How it was launched: Game Mode, from Steam, in a container.
        std::string SessionText()
        {
            std::vector<std::string> parts;
            auto env = [](const char* name) -> std::string {
                const char* v = std::getenv(name);
                return v ? v : "";
            };
            // What the environment says; whether the game went with Game
            // Mode (NFSMW_GAME_MODE can say otherwise) is on the Display line.
            if (!env("GAMESCOPE_WAYLAND_DISPLAY").empty())
                parts.push_back("under gamescope (GAMESCOPE_WAYLAND_DISPLAY)");
            if (!env("XDG_CURRENT_DESKTOP").empty())
                parts.push_back("XDG_CURRENT_DESKTOP=" + env("XDG_CURRENT_DESKTOP"));
            if (!env("XDG_SESSION_TYPE").empty())
                parts.push_back(env("XDG_SESSION_TYPE") + " session");
            if (!env("SteamGameId").empty() || !env("SteamAppId").empty())
                parts.push_back("launched from Steam");
            if (env("SteamDeck") == "1")
                parts.push_back("SteamDeck=1");
            if (!env("CONTAINER_ID").empty())
                parts.push_back("container " + env("CONTAINER_ID"));
#ifndef _WIN32
            else if (access("/run/.containerenv", F_OK) == 0 || access("/.dockerenv", F_OK) == 0)
                parts.push_back("in a container");
#else
            DWORD sessionId = 0;
            if (ProcessIdToSessionId(GetCurrentProcessId(), &sessionId) && sessionId == 0)
                parts.push_back("session 0 (no desktop: a service or SSH)");
            if (GetSystemMetrics(SM_REMOTESESSION))
                parts.push_back("Remote Desktop");
#endif
            if (!env("NFSMW_LIFELINE_PID").empty())
                parts.push_back("scripts/steamos/speedbreaker.sh");
#ifdef __ANDROID__
            // An Android app (not "desktop"), by its package, which tells the
            // public beta from the test build: the process name Android gives
            // the app.
            std::string package = ReadFile("/proc/self/cmdline", 256).c_str();
            parts.insert(parts.begin(), package.empty() ? std::string("Android app") : "Android app " + package);
#endif
            std::string text;
            for (const std::string& p : parts)
                text += (text.empty() ? "" : "; ") + p;
            return text.empty() ? "desktop" : text;
        }

        std::string EnvironmentText()
        {
            std::vector<std::string> vars;
#ifdef _WIN32
            if (wchar_t* block = GetEnvironmentStringsW())
            {
                for (const wchar_t* e = block; *e; e += wcslen(e) + 1)
                    if (wcsncmp(e, L"NFSMW_", 6) == 0)
                        vars.push_back(Utf8(e));
                FreeEnvironmentStringsW(block);
            }
#else
            for (char** e = environ; e && *e; e++)
                if (strncmp(*e, "NFSMW_", 6) == 0)
                    vars.push_back(*e);
#endif
            std::sort(vars.begin(), vars.end());
            std::string text;
            for (const std::string& v : vars)
                text += (text.empty() ? "" : " ") + v;
            return text.empty() ? "(no NFSMW_* variables)" : text;
        }

        std::string SettingsText()
        {
            std::string text = std::format("Settings ({}):\n", settings::DefaultPath().string());
            for (const settings::Option& o : settings::Options())
            {
                text += std::format("  {}.{} = {}", o.table, o.key, settings::FormatValue(o.id, settings::GetValue(o.id)));
                if (const char* env = settings::EnvOverride(o.id))
                    text += std::format("  (from {}; saved: {})", env, settings::FormatValue(o.id, settings::GetStoredValue(o.id)));
                else if (settings::RestartPending(o.id))
                    text += std::format("  (saved: {}, from the next launch)", settings::FormatValue(o.id, settings::GetStoredValue(o.id)));
                text += '\n';
            }
            std::string error = settings::LastError();
            if (!error.empty())
                text += "  settings.toml: " + error + "\n";
            return text;
        }
    }

    void SetSystemItem(const char* key, std::string value)
    {
        std::lock_guard lock(s_mutex);
        for (auto& item : s_items)
            if (item.first == key)
            {
                item.second = std::move(value);
                return;
            }
        s_items.emplace_back(key, std::move(value));
    }

    std::string SystemSummary()
    {
        std::string text;
        text += "Build: SpeedBreaker " + std::string(BuildString()) + "\n";
        text += "OS: " + OsText() + "\n";
        if (std::string machine = MachineText(); !machine.empty())
            text += "Machine: " + machine + "\n";
        text += "CPU: " + CpuText() + "\n";
        text += "RAM: " + MemoryText() + "\n";
#ifdef _WIN32
        text += "Power: " + PowerText() + "\n";
        {
            // (Read once: the log's summary and the reports' are the same.)
            static const std::string resets = GpuResetsText();
            text += "GPU resets Windows recorded: " + resets + "\n";
        }
#elif defined(__linux__) && !defined(__ANDROID__)
        text += "Power: " + linuxhw::PowerText() + "\n";
#endif
        {
            std::lock_guard lock(s_mutex);
            for (const auto& [key, value] : s_items)
                text += key + ": " + value + "\n";
        }
        text += "Session: " + SessionText() + "\n";
        text += "Environment: " + EnvironmentText() + "\n";
        text += "Data: " + GetUserPath().string() + " (logs in logs/" + (portable::Current().Active() ? "; portable mode" : "")
            + "), caches: " + GetCachePath().string() + "\n";
        text += SettingsText();
        return text;
    }

    void LogSystemSummary()
    {
        std::string text = SystemSummary();
        std::istringstream in(text);
        std::string line;
        std::string logged;
        while (std::getline(in, line))
            logged += "[system] " + line + "\n";
        fputs(logged.c_str(), stderr);
        if (!s_loggedReady.load(std::memory_order_acquire))
        {
            snprintf(s_logged, sizeof(s_logged), "%s", text.c_str());
            s_loggedReady.store(true, std::memory_order_release);
        }
    }

    namespace detail
    {
        const char* LoggedSystemSummary()
        {
            return s_loggedReady.load(std::memory_order_acquire) ? s_logged : "";
        }
    }
}
