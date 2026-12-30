// Tests for efficiency::Choose (runtime/cpu/efficiency_choice.h): which of item #71's waiting changes a run starts
// with. Without NFSMW_EFFICIENCY: all four on Apple, and PR #93's four there too; cpspin and lateguard on a Steam Deck (the DMI names
// video/steam_device.h reads), gpuwait and sleep0 off there; cpspin, sleep0 and lateguard on the Steam Machine (Valve
// "Fremont"), gpuwait off there; none on the Steam Frame, other Linux and the rest; PR #93's four (cpsync, d3dsync,
// regmemsync, yieldsync) on Apple and, alone, on Windows, off everywhere else. Android's own row (cpu/efficiency_android.h, added on top of Other's
// Choose on Android only): kAndroidDefaults (d3dsync, regmemsync, yieldsync) when NFSMW_EFFICIENCY is unset or starts
// with "+". With it: exactly what it names, on any machine ("0" none, "1"/"all" all, "sync" PR #93's four), or with a
// leading "+" the machine's defaults and what it names. The [efficiency] line's states
// (StateText): d3dsync says it has no effect with NFSMW_GPU_WAIT_BACKOFF=0, on any system. Then cpu/efficiency.cpp (the path in argv[1]) is read to check it takes its
// start state from Choose, the Deck from ThisSteamDevice and the Steam Machine from its DMI names, Android's row under
// __ANDROID__ only, and its line's states from StateText; and debug/d3d_waits.cpp and cpu/backoff.cpp beside it, that the
// block on an event doesn't hang on the back-off's short sleeps, which Windows has none of. From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/efficiency_choice_test.cpp -o build/efficiency_choice_test
//   build/efficiency_choice_test runtime/cpu/efficiency.cpp
#include <cpu/efficiency_choice.h>
#include <cpu/efficiency_android.h>
#include <video/steam_device.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace efficiency;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

// "cpspin+lateguard" style text of a choice, for messages and comparisons.
static std::string Text(const bool on[kChoiceCount])
{
    std::string t;
    for (int c = 0; c < kChoiceCount; c++)
        if (on[c])
            t += std::string(t.empty() ? "" : "+") + kChoiceNames[c];
    return t.empty() ? "none" : t;
}

static std::string Chosen(const char* setting, Machine m)
{
    bool on[kChoiceCount];
    for (bool& b : on)
        b = true;  // Choose must set every entry
    Choose(setting, m, on);
    return Text(on);
}

// What a run on Android starts with: cpu/efficiency.cpp's Choose with the machine Other, then Android's row.
static std::string ChosenAndroid(const char* setting)
{
    bool on[kChoiceCount];
    for (bool& b : on)
        b = true;
    Choose(setting, Machine::Other, on);
    AddAndroidDefaults(setting, on);
    return Text(on);
}

// The machine as cpu/efficiency.cpp decides it on Linux, from DMI names.
static Machine LinuxMachine(bool arm64, const char* vendor, const char* product)
{
    if (video::SteamDeviceFrom(arm64, vendor, product) == video::SteamDevice::Deck)
        return Machine::SteamDeck;
    return video::IsSteamMachineDmi(vendor, product) ? Machine::SteamMachine : Machine::Other;
}

static void Defaults()
{
    CHECK(Chosen(nullptr, Machine::Apple) == "cpspin+gpuwait+sleep0+lateguard+cpsync+d3dsync+regmemsync+yieldsync", "%s", Chosen(nullptr, Machine::Apple).c_str());
    CHECK(Chosen(nullptr, Machine::SteamDeck) == "cpspin+lateguard", "%s", Chosen(nullptr, Machine::SteamDeck).c_str());
    CHECK(Chosen(nullptr, Machine::SteamMachine) == "cpspin+sleep0+lateguard", "%s", Chosen(nullptr, Machine::SteamMachine).c_str());
    CHECK(Chosen(nullptr, Machine::Windows) == "cpsync+d3dsync+regmemsync+yieldsync", "%s", Chosen(nullptr, Machine::Windows).c_str());
    CHECK(Chosen(nullptr, Machine::Other) == "none", "%s", Chosen(nullptr, Machine::Other).c_str());
    // Android: its row, kAndroidDefaults read as NFSMW_EFFICIENCY would be: PR #93's waits without cpsync.
    CHECK(ChosenAndroid(nullptr) == "d3dsync+regmemsync+yieldsync", "Android: %s", ChosenAndroid(nullptr).c_str());
    CHECK(ChosenAndroid(nullptr) == Chosen(kAndroidDefaults, Machine::Other), "Android's row is kAndroidDefaults");
    // The machines by their DMI names (the Steam Machine and the Deck as read on them, 2026-11-15).
    CHECK(Chosen(nullptr, LinuxMachine(false, "Valve", "Galileo")) == "cpspin+lateguard", "Deck OLED");
    CHECK(Chosen(nullptr, LinuxMachine(false, "Valve", "Jupiter")) == "cpspin+lateguard", "Deck LCD");
    CHECK(Chosen(nullptr, LinuxMachine(false, "Valve", "Fremont")) == "cpspin+sleep0+lateguard", "Steam Machine");
    CHECK(Chosen(nullptr, LinuxMachine(false, "Valve", "Fremont\n")) == "none", "the names as read, newline cut first");
    CHECK(Chosen(nullptr, LinuxMachine(false, "valve", "Fremont")) == "none", "the vendor exactly");
    CHECK(video::SteamDeviceFrom(false, "Valve", "Fremont") == video::SteamDevice::Other, "the Steam Machine stays SteamDevice::Other (the renderer's rules)");
    CHECK(Chosen(nullptr, LinuxMachine(true, "", "")) == "none", "Steam Frame (arm64 Linux)");
    CHECK(Chosen(nullptr, LinuxMachine(true, "Valve", "Galileo")) == "none", "arm64 Linux is the Frame whatever its names");
    CHECK(Chosen(nullptr, LinuxMachine(false, "LENOVO", "20QV")) == "none", "another Linux PC");
    CHECK(Chosen(nullptr, LinuxMachine(false, "", "")) == "none", "no DMI to read");
}

static void Overrides()
{
    const Machine all[] = { Machine::Apple, Machine::SteamDeck, Machine::SteamMachine, Machine::Windows, Machine::Other };
    for (Machine m : all)
    {
        CHECK(Chosen("0", m) == "none", "0 on machine %d: %s", int(m), Chosen("0", m).c_str());
        CHECK(Chosen("1", m) == "cpspin+gpuwait+sleep0+lateguard+cpsync+d3dsync+regmemsync+yieldsync", "1 on machine %d", int(m));
        CHECK(Chosen("all", m) == "cpspin+gpuwait+sleep0+lateguard+cpsync+d3dsync+regmemsync+yieldsync", "all on machine %d", int(m));
        CHECK(Chosen("sync", m) == "cpsync+d3dsync+regmemsync+yieldsync", "sync on machine %d: %s", int(m), Chosen("sync", m).c_str());
        CHECK(Chosen("d3dsync,cpspin", m) == "cpspin+d3dsync", "d3dsync,cpspin on machine %d", int(m));
        CHECK(Chosen("syncx", m) == "none", "no exact group name on machine %d", int(m));
        CHECK(Chosen("gpuwait", m) == "gpuwait", "gpuwait on machine %d: %s", int(m), Chosen("gpuwait", m).c_str());
        CHECK(Chosen("sleep0,cpspin", m) == "cpspin+sleep0", "sleep0,cpspin on machine %d", int(m));
        CHECK(Chosen("cpspin,gpuwait,sleep0,lateguard", m) == "cpspin+gpuwait+sleep0+lateguard", "the four named on machine %d", int(m));
        CHECK(Chosen("", m) == "none", "set but empty on machine %d", int(m));
        CHECK(Chosen("cpspinx,gpu", m) == "none", "no exact name on machine %d", int(m));
    }
    // Android: a setting without "+" means exactly what it names there too.
    CHECK(ChosenAndroid("0") == "none", "0 on Android");
    CHECK(ChosenAndroid("1") == "cpspin+gpuwait+sleep0+lateguard+cpsync+d3dsync+regmemsync+yieldsync", "1 on Android");
    CHECK(ChosenAndroid("sync") == "cpsync+d3dsync+regmemsync+yieldsync", "sync on Android: %s", ChosenAndroid("sync").c_str());
    CHECK(ChosenAndroid("gpuwait") == "gpuwait", "gpuwait on Android: %s", ChosenAndroid("gpuwait").c_str());
    CHECK(ChosenAndroid("") == "none", "set but empty on Android");
}

// cpu/efficiency.cpp uses this choice, with the Deck and the Steam Machine from video/steam_device.h.
// "+names": the machine's defaults and those (PR #93's switches over item #71's defaults).
static void Additions()
{
    CHECK(Chosen("+cpsync", Machine::Apple) == "cpspin+gpuwait+sleep0+lateguard+cpsync+d3dsync+regmemsync+yieldsync", "%s", Chosen("+cpsync", Machine::Apple).c_str());
    CHECK(Chosen("+sync", Machine::Apple) == "cpspin+gpuwait+sleep0+lateguard+cpsync+d3dsync+regmemsync+yieldsync", "+sync on Apple");
    CHECK(Chosen("+yieldsync,regmemsync", Machine::SteamDeck) == "cpspin+lateguard+regmemsync+yieldsync", "%s",
        Chosen("+yieldsync,regmemsync", Machine::SteamDeck).c_str());
    CHECK(Chosen("+d3dsync", Machine::Other) == "d3dsync", "+d3dsync elsewhere");
    CHECK(ChosenAndroid("+cpspin") == "cpspin+d3dsync+regmemsync+yieldsync", "+cpspin on Android: %s", ChosenAndroid("+cpspin").c_str());
    CHECK(ChosenAndroid("+cpsync") == "cpsync+d3dsync+regmemsync+yieldsync", "+cpsync on Android: %s", ChosenAndroid("+cpsync").c_str());
    CHECK(ChosenAndroid("+") == ChosenAndroid(nullptr), "+ alone on Android: its defaults");
    CHECK(Chosen("+", Machine::SteamMachine) == "cpspin+sleep0+lateguard", "+ alone: the defaults");
    CHECK(Chosen("+0", Machine::Apple) == "cpspin+gpuwait+sleep0+lateguard+cpsync+d3dsync+regmemsync+yieldsync", "+0 adds nothing");
    CHECK(Chosen("cpspin,gpuwait,sleep0,lateguard", Machine::Apple) == "cpspin+gpuwait+sleep0+lateguard", "Apple without PR #93's four: name #71's");
    CHECK(Chosen("+cpspin", Machine::Windows) == "cpspin+cpsync+d3dsync+regmemsync+yieldsync", "+cpspin on Windows");
    CHECK(Chosen("+all", Machine::Other) == "cpspin+gpuwait+sleep0+lateguard+cpsync+d3dsync+regmemsync+yieldsync", "+all");
}

// The [efficiency] line's states: d3dsync names its lack of effect where D3D's GPU waits spin throughout
// (NFSMW_GPU_WAIT_BACKOFF=0); every other state, and d3dsync elsewhere, is plain.
static void States()
{
    for (int c = 0; c < kChoiceCount; c++)
        for (bool spin : { false, true })
        {
            CHECK(std::string(StateText(c, false, spin)) == " off", "%s off (spin %d)", kChoiceNames[c], spin);
            const std::string on = StateText(c, true, spin);
            if (std::string(kChoiceNames[c]) == "d3dsync" && spin)
                CHECK(on == " on (no effect: NFSMW_GPU_WAIT_BACKOFF=0)", "d3dsync where the waits spin: '%s'", on.c_str());
            else
                CHECK(on == " on", "%s on (spin %d): '%s'", kChoiceNames[c], spin, on.c_str());
        }
}

static void Source(const char* path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string s = ss.str();
    CHECK(!s.empty(), "could not read %s", path);
    CHECK(s.find("Choose(std::getenv(\"NFSMW_EFFICIENCY\"), ThisMachine(), on);") != std::string::npos, "Init starts from Choose");
    CHECK(s.find("if (video::ThisSteamDevice() == video::SteamDevice::Deck)\n                return Machine::SteamDeck;") != std::string::npos,
        "the Deck by ThisSteamDevice");
    CHECK(s.find("video::IsSteamMachineDmi(video::ReadDmiLine(\"/sys/class/dmi/id/sys_vendor\"), video::ReadDmiLine(\"/sys/class/dmi/id/product_name\"))\n"
                 "                ? Machine::SteamMachine : Machine::Other;") != std::string::npos,
        "the Steam Machine by its DMI names");
    CHECK(s.find("#if defined(__APPLE__)\n            return Machine::Apple;") != std::string::npos, "Apple first");
    CHECK(s.find("#elif defined(_WIN32)\n            return Machine::Windows;") != std::string::npos, "Windows its own");
    CHECK(s.find("#elif defined(__linux__) && !defined(__ANDROID__)") != std::string::npos, "Linux but not Android");
    CHECK(s.find("Choose(std::getenv(\"NFSMW_EFFICIENCY\"), ThisMachine(), on);\n#if defined(__ANDROID__)\n"
                 "                AddAndroidDefaults(std::getenv(\"NFSMW_EFFICIENCY\"), on);") != std::string::npos,
        "Android's row added after Choose, on Android only");
    CHECK(s.find("#if defined(__ANDROID__)\n#include \"efficiency_android.h\"\n#endif") != std::string::npos,
        "efficiency_android.h included on Android only");
    CHECK(s.find("const bool gpuWaitsSpin = backoff::SwitchedOff(backoff::kGpuWait);") != std::string::npos
            && s.find("+ StateText(c, detail::g_on[c].load(std::memory_order_relaxed), gpuWaitsSpin);") != std::string::npos,
        "Describe gives each state by StateText, with the GPU wait's switch");
}

static std::string Read(const std::string& path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    CHECK(!ss.str().empty(), "could not read %s", path.c_str());
    return ss.str();
}

// D3D's GPU waits (debug/d3d_waits.cpp) block on an event wherever d3dsync is on and their switch doesn't say spin: the
// back-off's short sleeps (backoff::Enabled) are asked only without it. The switch is read on every system.
static void Waits(const std::string& runtime)
{
    const std::string w = Read(runtime + "/debug/d3d_waits.cpp"), b = Read(runtime + "/cpu/backoff.cpp");
    const size_t choice = w.find("const bool onEvent = efficiency::On(efficiency::kD3dSync) && !backoff::SwitchedOff(backoff::kGpuWait);\n"
                                 "        if (!onEvent && !backoff::Enabled(backoff::kGpuWait))\n            return;");
    CHECK(choice != std::string::npos, "the event before the back-off");
    const size_t block = w.find("if (onEvent)\n"), sleep = w.find("backoff::GpuWaitPoll(");
    CHECK(choice < block && block < w.find("d3dwaits::Block()") && w.find("d3dwaits::Block()") < sleep, "blocks on the event, else backs off");
    const size_t off = b.find("bool SwitchedOff(Kind kind)\n"), enabled = b.find("bool Enabled(Kind kind)\n");
    CHECK(off != std::string::npos && enabled != std::string::npos && off < enabled, "both there");
    CHECK(b.substr(off, enabled - off).find("#if") == std::string::npos, "the switch is read on every system");
}

int main(int argc, char** argv)
{
    Defaults();
    Overrides();
    Additions();
    States();
    if (argc > 1)
    {
        Source(argv[1]);
        const std::string path = argv[1];
        const size_t cpu = path.rfind("/cpu/efficiency.cpp");
        CHECK(cpu != std::string::npos, "the path ends in cpu/efficiency.cpp");
        if (cpu != std::string::npos)
            Waits(path.substr(0, cpu));
    }
    else
    {
        g_failures++;
        printf("  FAIL: give the path of runtime/cpu/efficiency.cpp\n");
    }
    if (g_failures)
    {
        printf("%d FAILED\n", g_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
