// Tests for which GPUs take Windows' defaults for an Intel integrated GPU, and which of them each system gives
// (video::IntelIntegratedDefaults, runtime/video/scale_budget.h; GitHub #121). The choice by Vulkan device type x PCI
// vendor x driver x system, from the rules the game calls: an integrated GPU of vendor 0x8086 on Windows or desktop
// Linux, nothing else, whatever the driver. On desktop Linux such a GPU gets the renderer's part: the five pass toggles
// (NFSMW_PASS_MERGE 3, NFSMW_CLEAR_FLUSH_RECT, NFSMW_DIRECT_CUBE, NFSMW_FUSE_PARTIAL, NFSMW_UNTILED_AREA; the pass
// barrier stays at 0), NFSMW_SHADOW_COPY (gpu::ShadowCopyOn) and NFSMW_SHADOW_DEFER (gpu::ShadowDeferDefault), with
// Internal Resolution Auto's budget of 1 (video::DeviceScaleBudget) as before; every other Linux GPU (the Steam Deck,
// the Steam Machine, the Steam Frame, Intel Arc, NVIDIA, llvmpipe) gets what it had. Then, with the sources in argv[1]
// (runtime/gpu/renderer.cpp), argv[2] (runtime/video/presenter.cpp) and argv[3] (runtime/video/presenter.h): that the
// game takes the rule only there: the presenter sets integratedGpuDefaults from IntegratedGpuDefaults on Windows (AA Off
// and AF 2x with it, Windows only) and from IntelIntegratedDefaults on desktop Linux, the renderer's pass defaults, the
// shadow map's copy and its flag are compiled for Windows and desktop Linux only (macOS, iOS and Android keep their
// constants and never see the flag), each NFSMW_* variable still overrides, and the shadow defer rule gets the flag on
// desktop Linux.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/intel_defaults_test.cpp -o build/intel_defaults_test
//   build/intel_defaults_test runtime/gpu/renderer.cpp runtime/video/presenter.cpp runtime/video/presenter.h
#include <gpu/shadow_copy_default.h>
#include <gpu/shadow_defer_default.h>
#include <video/scale_budget.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using video::System;

// VkPhysicalDeviceType's values.
constexpr int kOther = 0, kIntegrated = 1, kDiscrete = 2, kVirtual = 3, kCpu = 4;
// PCI vendors.
constexpr uint32_t kIntel = 0x8086, kAmd = 0x1002, kNvidia = 0x10DE, kQualcomm = 0x5143, kArm = 0x13B5, kApple = 0x106B,
                   kMesa = 0x10005 /* llvmpipe */, kIntel8087 = 0x8087;
// VkDriverId's values (vulkan_core.h).
constexpr uint32_t kNoDriverId = 0, kAmdProprietary = 1, kAmdOpenSource = 2, kRadv = 3, kNvidiaProprietary = 4,
                   kIntelWindows = 5, kAnv = 6, kLlvmpipe = 13, kTurnip = 18, kVenus = 22, kNvk = 24;

static const char* SystemName(System s)
{
    return s == System::Windows ? "Windows" : s == System::Linux ? "Linux" : s == System::Android ? "Android" : s == System::MacOS ? "macOS" : "iOS";
}

// What desktop Linux gives a GPU, from the rules renderer.cpp and presenter.cpp call there (the source checks below
// tie them): the flag (presenter.cpp's Linux block), the five pass toggles when it is set (PassDefaultsForDevice
// returns first otherwise), the shadow map's copy (PassDefaultsForDevice: ShadowCopyOn(variable, true); else the
// declaration's ShadowCopyOn(variable, false)), deferred shadow resolves (ShadowDeferForDevice), Auto's budget
// (ReadRenderScale). No NFSMW_* variable set.
struct LinuxDefaults
{
    bool profile, passes, shadowCopy;
    int shadowDefer;
    uint32_t budget;
};

static LinuxDefaults Linux(int type, uint32_t vendor, uint32_t driver, bool steamDeck)
{
    const bool profile = video::IntelIntegratedDefaults(type, vendor, System::Linux);
    return { profile, profile, gpu::ShadowCopyOn(nullptr, profile), gpu::ShadowDeferDefault(driver, steamDeck, profile),
        video::DeviceScaleBudget(type, vendor, System::Linux) };
}

static void Row(const char* what, int type, uint32_t vendor, uint32_t driver, bool deck, bool profile, int defer, uint32_t budget)
{
    const LinuxDefaults d = Linux(type, vendor, driver, deck);
    CHECK(d.profile == profile && d.passes == profile && d.shadowCopy == profile && d.shadowDefer == defer && d.budget == budget,
        "%s: profile %d passes %d copy %d defer %d budget %u, want %d %d %d %d %u", what, int(d.profile), int(d.passes), int(d.shadowCopy),
        d.shadowDefer, d.budget, int(profile), int(profile), int(profile), defer, budget);
    printf("  %-58s passes %-3s copy %-3s defer %-3s budget %u  (%s)\n", what, d.passes ? "on" : "off", d.shadowCopy ? "on" : "off",
        d.shadowDefer ? "on" : "off", d.budget, gpu::ShadowDeferWhy(driver, deck, d.profile));
}

static void TestChoice()
{
    // The rule: integrated (1) and 0x8086 on Windows or desktop Linux; nothing else, on any system.
    const std::vector<int> types = { kOther, kIntegrated, kDiscrete, kVirtual, kCpu };
    const std::vector<uint32_t> vendors = { kIntel, kAmd, kNvidia, kQualcomm, kArm, kApple, kMesa, kIntel8087, 0 };
    const std::vector<System> systems = { System::Windows, System::Linux, System::Android, System::MacOS, System::IOS };
    size_t on = 0, all = 0;
    for (System s : systems)
        for (int t : types)
            for (uint32_t v : vendors)
            {
                const bool want = t == kIntegrated && v == kIntel && (s == System::Windows || s == System::Linux);
                CHECK(video::IntelIntegratedDefaults(t, v, s) == want, "%s, type %d, vendor 0x%x: %d", SystemName(s), t, v, int(want));
                // Auto's budget of 1 is exactly these GPUs' (DeviceScaleBudget, unchanged: 6 discrete, else 4).
                CHECK(video::DeviceScaleBudget(t, v, s) == (want ? 1u : t == kDiscrete ? 6u : 4u), "%s, type %d, vendor 0x%x: budget %u",
                    SystemName(s), t, v, video::DeviceScaleBudget(t, v, s));
                on += want;
                all++;
            }
    CHECK(on == 2, "the rule holds for 2 of the %zu combinations (Windows and Linux, Intel integrated): %zu", all, on);
    static_assert(video::IntelIntegratedDefaults(1, 0x8086, System::Linux) && !video::IntelIntegratedDefaults(2, 0x8086, System::Linux) &&
        !video::IntelIntegratedDefaults(1, 0x8086, System::Android), "constexpr");

    printf("Desktop Linux, no NFSMW_* variable set (vendor x device type x driver x the Deck's DMI):\n");
    // #121's laptop: Core Ultra 5 225U, Intel Graphics (ARL) 8086:7d41, Mesa 26.0.2's ANV.
    Row("Intel integrated, ANV (#121's Arrow Lake)", kIntegrated, kIntel, kAnv, false, true, 1, 1);
    // The rule asks for the GPU, not the driver, as Windows' does: any driver id on an Intel integrated GPU.
    Row("Intel integrated, no driver id (Vulkan 1.1)", kIntegrated, kIntel, kNoDriverId, false, true, 1, 1);
    Row("Intel integrated, Venus (a VM's passed-through GPU)", kIntegrated, kIntel, kVenus, false, true, 1, 1);
    // Every other GPU: what it had before (passes off on x86-64, copy off, defer by its own rule, budget 6 or 4).
    Row("Intel discrete (Arc), ANV", kDiscrete, kIntel, kAnv, false, false, 0, 6);
    Row("Intel virtual GPU", kVirtual, kIntel, kAnv, false, false, 0, 4);
    Row("Intel, CPU type", kCpu, kIntel, kAnv, false, false, 0, 4);
    Row("vendor 0x8087, integrated", kIntegrated, kIntel8087, kAnv, false, false, 0, 4);
    Row("AMD integrated, RADV, a Steam Deck", kIntegrated, kAmd, kRadv, true, false, 1, 4);
    Row("AMD integrated, RADV, not a Deck", kIntegrated, kAmd, kRadv, false, false, 0, 4);
    Row("AMD discrete, RADV (the Steam Machine)", kDiscrete, kAmd, kRadv, false, false, 0, 6);
    Row("AMD discrete, AMDVLK", kDiscrete, kAmd, kAmdOpenSource, false, false, 0, 6);
    Row("AMD discrete, AMD's proprietary driver", kDiscrete, kAmd, kAmdProprietary, false, false, 0, 6);
    Row("NVIDIA discrete, NVIDIA's driver", kDiscrete, kNvidia, kNvidiaProprietary, false, false, 0, 6);
    Row("NVIDIA discrete, NVK", kDiscrete, kNvidia, kNvk, false, false, 0, 6);
    Row("NVIDIA integrated", kIntegrated, kNvidia, kNvidiaProprietary, false, false, 0, 4);
    Row("Qualcomm integrated, Turnip (the Steam Frame)", kIntegrated, kQualcomm, kTurnip, false, false, 1, 4);
    Row("Arm integrated", kIntegrated, kArm, 0, false, false, 0, 4);
    Row("llvmpipe (CPU)", kCpu, kMesa, kLlvmpipe, false, false, 0, 4);
    // A machine that says it is a Deck but has an Intel integrated GPU: on (the Intel rule), its reason the Intel one.
    Row("Intel integrated, ANV, the Deck's DMI", kIntegrated, kIntel, kAnv, true, true, 1, 1);
    CHECK(std::string(gpu::ShadowDeferWhy(kAnv, false, true)) == "an Intel integrated GPU: on by default", "the Intel reason");
    // Windows' own driver id never appears on Linux; on Windows the profile doesn't depend on it either.
    CHECK(video::IntelIntegratedDefaults(kIntegrated, kIntel, System::Windows), "Windows: an Intel integrated GPU (driver %u)", kIntelWindows);

    // Each variable still overrides: the copy's and defer's own rules (their tests cover every value).
    CHECK(!gpu::ShadowCopyOn("0", true) && gpu::ShadowCopyOn("1", false), "NFSMW_SHADOW_COPY wins both ways");
    CHECK(gpu::ShadowDeferValue("0", gpu::ShadowDeferDefault(kAnv, false, true)) == 0, "NFSMW_SHADOW_DEFER=0 on #121's GPU: off");
    CHECK(gpu::ShadowDeferValue("1", gpu::ShadowDeferDefault(kRadv, false, false)) == 1, "NFSMW_SHADOW_DEFER=1 on the Steam Machine: on");
    CHECK(gpu::ShadowDeferValue("alt", gpu::ShadowDeferDefault(kAnv, false, true)) == 2, "=alt on #121's GPU: alt");
}

static std::string Read(const char* path)
{
    std::ifstream f(path, std::ios::binary);
    CHECK(f.good(), "cannot read %s", path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static size_t Count(const std::string& s, const std::string& what)
{
    size_t n = 0;
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1))
        n++;
    return n;
}

// The preprocessor conditions in force at `pos`, outermost first: each #if/#ifdef/#ifndef line, replaced by its
// #elif/#else line in that branch; a #endif closes it.
static std::vector<std::string> Conditions(const std::string& src, size_t pos)
{
    std::vector<std::string> stack;
    std::istringstream in(src.substr(0, pos));
    for (std::string line; std::getline(in, line);)
    {
        size_t i = line.find_first_not_of(" \t");
        if (i == std::string::npos || line[i] != '#')
            continue;
        const std::string d = line.substr(i);
        if (d.compare(0, 3, "#if") == 0)
            stack.push_back(d);
        else if (d.compare(0, 5, "#elif") == 0 || d.compare(0, 5, "#else") == 0)
        {
            CHECK(!stack.empty(), "%s without an #if", d.c_str());
            if (!stack.empty())
                stack.back() = d;
        }
        else if (d.compare(0, 6, "#endif") == 0)
        {
            CHECK(!stack.empty(), "#endif without an #if");
            if (!stack.empty())
                stack.pop_back();
        }
    }
    return stack;
}

static std::string Join(const std::vector<std::string>& v)
{
    std::string s;
    for (const std::string& c : v)
        s += (s.empty() ? "" : " / ") + c;
    return s.empty() ? "(none)" : s;
}

static const std::string kGate = "#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))";
static const std::string kLinux = "#if defined(__linux__) && !defined(__ANDROID__)";
static const std::string kLinuxElif = "#elif defined(__linux__) && !defined(__ANDROID__)";

// `what` appears `count` times in `src`, each under exactly the conditions `want`.
static void Under(const char* file, const std::string& src, const std::string& what, const std::vector<std::string>& want, size_t count = 1)
{
    CHECK(Count(src, what) == count, "%s: \"%s\" %zu times, want %zu", file, what.c_str(), Count(src, what), count);
    for (size_t at = src.find(what); at != std::string::npos; at = src.find(what, at + 1))
    {
        const std::vector<std::string> c = Conditions(src, at);
        CHECK(c == want, "%s: \"%s\" under %s, want %s", file, what.c_str(), Join(c).c_str(), Join(want).c_str());
    }
}

static void TestRenderer(const std::string& r)
{
    printf("renderer.cpp:\n");
    // The build's constants: unchanged (fewer passes on Apple and arm64 Linux, the Frame and Android's phones; lighter
    // on Apple and Android (Mali: the Android port); shadow defer on Apple, Android and Windows), so macOS and iOS keep
    // their defaults.
    CHECK(r.find("#if defined(__APPLE__) || (defined(__linux__) && defined(__aarch64__))\n        constexpr bool kFewerPasses = true;\n"
                 "#else\n        constexpr bool kFewerPasses = false;\n#endif\n#if defined(__APPLE__) || defined(__ANDROID__)\n        constexpr bool kLighterPasses = true;\n"
                 "#else\n        constexpr bool kLighterPasses = false;\n#endif\n") != std::string::npos, "kFewerPasses / kLighterPasses as before");
    CHECK(r.find("#if defined(__APPLE__) || defined(__ANDROID__) || defined(_WIN32)\n        constexpr int kShadowDeferDefault = 1;\n#else\n"
                 "        constexpr int kShadowDeferDefault = 0;\n#endif\n") != std::string::npos, "kShadowDeferDefault as before");
    // The pass toggles writable on Windows and desktop Linux only; elsewhere const as before.
    Under("renderer.cpp", r, "#define PASS_CONST\n", { kGate });
    Under("renderer.cpp", r, "#define PASS_CONST const\n", { "#else" });
    for (const char* v : { "PASS_CONST uint32_t s_passMerge = [] {", "PASS_CONST bool s_clearFlushRect = [] {", "PASS_CONST bool s_directCube = [] {",
             "PASS_CONST bool s_fusePartial = [] {", "PASS_CONST uint32_t s_untiledArea = [] {", "PASS_CONST uint32_t s_resolvePush = " })
        Under("renderer.cpp", r, v, {});
    // The pass barrier is no pass toggle: const everywhere, 0 unless Apple's lighter passes (Windows' and Linux's Intel: 0).
    Under("renderer.cpp", r, "const uint32_t s_passBarrierLevel = [] { const char* v = std::getenv(\"NFSMW_PASS_BARRIER\"); return v ? "
                             "uint32_t(std::clamp(std::atoi(v), 0, 3)) : kLighterPasses ? 2u : 0u; }();", {});
    // The shadow map's copy: the rule's header and the writable declaration on Windows and desktop Linux; else as before.
    Under("renderer.cpp", r, "#include \"shadow_copy_default.h\"", { kGate });
    Under("renderer.cpp", r, "        bool s_shadowCopy = gpu::ShadowCopyOn(std::getenv(\"NFSMW_SHADOW_COPY\"), false);\n", { kGate });
    Under("renderer.cpp", r, "        const bool s_shadowCopy = [] { const char* v = std::getenv(\"NFSMW_SHADOW_COPY\"); return v && v[0] == '1'; }();\n",
        { "#else" });
    // PassDefaultsForDevice: Windows and desktop Linux, returns first without the flag, each toggle only where its
    // variable is unset, the copy through its rule, the log lines naming an Intel integrated GPU.
    const std::string fn = "        void PassDefaultsForDevice()\n        {\n            if (!s_vk->integratedGpuDefaults)\n                return;\n";
    Under("renderer.cpp", r, fn, { kGate });
    const size_t at = r.find(fn);
    const size_t end = at == std::string::npos ? std::string::npos : r.find("\n        }\n", at);
    const std::string body = end == std::string::npos ? "" : r.substr(at, end - at);
    for (const char* set : { "            if (unset(\"NFSMW_PASS_MERGE\"))\n                s_passMerge = 3;\n",
             "            if (unset(\"NFSMW_CLEAR_FLUSH_RECT\"))\n                s_clearFlushRect = true;\n",
             "            if (unset(\"NFSMW_DIRECT_CUBE\"))\n                s_directCube = true;\n",
             "            if (unset(\"NFSMW_FUSE_PARTIAL\"))\n                s_fusePartial = true;\n",
             "            if (unset(\"NFSMW_UNTILED_AREA\"))\n                s_untiledArea = 1;\n",
             "            s_resolvePush = s_fusePartial || s_directCube ? offsetof(ResolveConstants, hostWrite) : offsetof(ResolveConstants, texX);\n",
             "            s_shadowCopy = gpu::ShadowCopyOn(std::getenv(\"NFSMW_SHADOW_COPY\"), true);\n",
             "untiled area %s, barrier level %u (an Intel integrated GPU; NFSMW_* variables override)\\n\"",
             "\"[renderer] shadow copy %s (an Intel integrated GPU: a deferred shadow map drawn into again goes on in a copy; \"" })
        CHECK(body.find(set) != std::string::npos, "PassDefaultsForDevice: \"%s\"", set);
    // What it assigns: the five toggles, what follows from them, the copy (and its own lambda), nothing else; the
    // barrier level only logged.
    std::string assigned;
    {
        std::istringstream in(body);
        for (std::string line; std::getline(in, line);)
        {
            const size_t i = line.find_first_not_of(' '), eq = line.find(" = ");
            if (i != std::string::npos && eq != std::string::npos && line.find(' ', i) == eq)
                assigned += line.substr(i, eq - i) + " ";
        }
    }
    CHECK(assigned == "s_passMerge s_clearFlushRect s_directCube s_fusePartial s_untiledArea s_resolvePush s_shadowCopy ",
        "PassDefaultsForDevice assigns: %s", assigned.c_str());
    CHECK(body.find("auto unset = [](const char* name) { return !std::getenv(name); };") != std::string::npos, "unset: the variable isn't set");
    // Nothing else assigns them: every other "<name> = " is a declaration (PASS_CONST, or the copy's two).
    for (const char* v : { "s_passMerge", "s_clearFlushRect", "s_directCube", "s_fusePartial", "s_untiledArea", "s_resolvePush", "s_shadowCopy" })
    {
        const std::string what = std::string(v) + " = ";
        size_t outside = 0;
        for (size_t a = r.find(what); a != std::string::npos; a = r.find(what, a + 1))
        {
            const size_t ls = r.rfind('\n', a) + 1;
            const std::string head = r.substr(ls, a - ls);
            const bool decl = head.find("PASS_CONST ") != std::string::npos || head == "        bool " || head == "        const bool ";
            const bool inBody = at != std::string::npos && a > at && a < end;
            outside += !decl && !inBody;
        }
        CHECK(outside == 0, "%s: %zu assignments outside PassDefaultsForDevice and the declarations", v, outside);
    }
    Under("renderer.cpp", r, "        PassDefaultsForDevice();  // before anything reads them\n", { kGate });
    // Where the renderer reads the flag: Windows' Auto budget, PassDefaultsForDevice, the Linux shadow defer call, and
    // IntelIntegratedGpu for the shadow map's size below 1x (gpu/shadow_auto.h).
    Under("renderer.cpp", r, "            if (s_vk->integratedGpuDefaults)\n                s_scaleBudget = 1;\n", { "#ifdef _WIN32" });
    Under("renderer.cpp", r, "            ShadowDeferForDevice(DriverId(props), s_vk->integratedGpuDefaults);  // before the first frame\n", { kLinux });
    Under("renderer.cpp", r, "            return s_vk && s_vk->integratedGpuDefaults;\n", { kGate });
    CHECK(Count(r, "s_vk->integratedGpuDefaults") == 4, "s_vk->integratedGpuDefaults read in 4 places: %zu", Count(r, "s_vk->integratedGpuDefaults"));
    Under("renderer.cpp", r, "        void ShadowDeferForDevice(uint32_t driverId, bool intelIntegrated)\n", { kLinux });
    CHECK(r.find("gpu::ShadowDeferDefault(driverId, deck, intelIntegrated)") != std::string::npos &&
              r.find("gpu::ShadowDeferWhy(driverId, deck, intelIntegrated)") != std::string::npos,
        "ShadowDeferForDevice gives the flag to the rule and its reason");
}

static void TestPresenter(const std::string& p, const std::string& h)
{
    printf("presenter.cpp, presenter.h:\n");
    // The flag: compiled for Windows and desktop Linux only (macOS, iOS and Android never see it).
    Under("presenter.h", h, "        bool integratedGpuDefaults = false;\n", { kGate });
    Under("presenter.cpp", p, "        s_context.integratedGpuDefaults = integratedGpuDefaults;\n", { kGate });
    // Windows: IntegratedGpuDefaults, the same GPUs as IntelIntegratedDefaults' Windows rows, with AA Off and AF 2x.
    Under("presenter.cpp", p, "        const bool integratedGpuDefaults = IntegratedGpuDefaults(props);  // before anything reads those settings\n",
        { "#ifdef _WIN32" });
    CHECK(p.find("constexpr uint32_t kIntel = 0x8086;\n"
                 "            if (props.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU || props.vendorID != kIntel)\n") != std::string::npos,
        "IntegratedGpuDefaults: integrated and 0x8086");
    CHECK(Count(p, "settings::SetDeviceDefault(") == 2 && p.find("settings::SetDeviceDefault(settings::Id::AntiAliasing, 0, why);") != std::string::npos &&
              p.find("settings::SetDeviceDefault(settings::Id::Anisotropy, 2, why);") != std::string::npos,
        "AA Off and AF 2x: IntegratedGpuDefaults' two device defaults, nowhere else");
    Under("presenter.cpp", p, "        bool IntegratedGpuDefaults(const VkPhysicalDeviceProperties& props)\n", { "#ifdef _WIN32" });
    // Desktop Linux: the rule, and one [video] line saying what it gives and what it doesn't.
    Under("presenter.cpp", p, "        const bool integratedGpuDefaults = video::IntelIntegratedDefaults(props.deviceType, props.vendorID, video::System::Linux);\n",
        { kLinuxElif });
    CHECK(Count(p, "IntelIntegratedDefaults(") == 1, "presenter.cpp: one call of the rule");
    Under("presenter.cpp", p, "is an Intel integrated GPU: fewer and lighter render passes, the shadow map's copy, deferred shadow ", { kLinuxElif });
    Under("presenter.cpp", p, "Windows; Anti-Aliasing and Anisotropic Filtering as on other GPUs (settings.toml and NFSMW_* variables win)\\n\"", { kLinuxElif });
    CHECK(Count(p, "        if (integratedGpuDefaults)\n            fprintf(stderr, \"[video] %s is an Intel integrated GPU: fewer and lighter render passes,") == 1,
        "the Linux [video] line only with the flag");
}

int main(int argc, char** argv)
{
    TestChoice();
    if (argc > 3)
    {
        const std::string r = Read(argv[1]), p = Read(argv[2]), h = Read(argv[3]);
        if (!r.empty() && !p.empty() && !h.empty())
        {
            TestRenderer(r);
            TestPresenter(p, h);
        }
    }
    else
    {
        printf("  FAIL: pass runtime/gpu/renderer.cpp, runtime/video/presenter.cpp and runtime/video/presenter.h\n");
        g_failures++;
    }
    if (g_failures)
    {
        printf("intel_defaults_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("intel_defaults_test: all passed\n");
    return 0;
}
