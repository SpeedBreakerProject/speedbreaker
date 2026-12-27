// Tests for gpu::ShadowDeferDefault, gpu::ShadowDeferWhy and gpu::ShadowDeferValue (runtime/gpu/shadow_defer_default.h):
// on desktop Linux, NFSMW_SHADOW_DEFER on by default with Turnip (VkDriverId 18), with RADV (VkDriverId 3) on a Steam
// Deck only, and on an Intel integrated GPU (the presenter's integratedGpuDefaults, GitHub #121) whatever its driver, the
// variable winning ("alt" 2, '1' 1, anything else 0), the log's reasons (Turnip's text as the Frame's first rule wrote it,
// the off reason as the Deck's rule wrote it); video/steam_device.h's Deck (Jupiter, Galileo) and not the Steam Machine
// (Fremont). Then, given renderer.cpp, that the game uses the rule there and nowhere else: the Linux (not Android)
// declaration starts from the build's default and ShadowDeferForDevice, called once in Initialize with the device's
// driver and the renderer's integratedGpuDefaults, applies the rule with video::ThisSteamDevice() == SteamDevice::Deck and
// logs the rule's reason; every other platform keeps v0.2.7's constant default (Apple, Android, Windows on; the rest off)
// and its old declaration; the rule's header is included on Linux (not Android) only.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/shadow_defer_default_test.cpp -o build/shadow_defer_default_test
//   build/shadow_defer_default_test runtime/gpu/renderer.cpp
#include <gpu/shadow_defer_default.h>
#include <video/steam_device.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void TestRule()
{
    using gpu::ShadowDeferDefault;
    using gpu::ShadowDeferValue;
    using gpu::ShadowDeferWhy;
    // The ids (vulkan_core.h): VK_DRIVER_ID_MESA_RADV = 3, VK_DRIVER_ID_MESA_TURNIP = 18.
    CHECK(gpu::kDriverMesaRadv == 3u, "RADV's VkDriverId is 3");
    CHECK(gpu::kDriverMesaTurnip == 18u, "Turnip's VkDriverId is 18");
    // Turnip: on, whatever the machine (the Frame; the first rule unchanged).
    CHECK(ShadowDeferDefault(18, false, false) == 1, "Turnip: on");
    CHECK(ShadowDeferDefault(18, true, false) == 1, "Turnip, a Deck flag set: still on");
    // RADV: on only on a Steam Deck.
    CHECK(ShadowDeferDefault(3, true, false) == 1, "RADV on a Steam Deck: on");
    CHECK(ShadowDeferDefault(3, false, false) == 0, "RADV elsewhere (the Steam Machine, other Linux x86-64): off");
    // A Deck on another driver: off.
    CHECK(ShadowDeferDefault(0, true, false) == 0, "a Deck with no driver id (Vulkan below 1.2): off");
    CHECK(ShadowDeferDefault(1, true, false) == 0, "a Deck with AMD's proprietary driver (1): off");
    CHECK(ShadowDeferDefault(4, true, false) == 0, "a Deck with AMDVLK (4): off");
    // Other drivers: off.
    CHECK(ShadowDeferDefault(0, false, false) == 0, "no driver id: off");
    CHECK(ShadowDeferDefault(6, false, false) == 0, "Intel's Mesa driver (6) without the Intel integrated flag (Arc): off");
    CHECK(ShadowDeferDefault(19, false, false) == 0, "V3DV (19, a Raspberry Pi): off");
    CHECK(ShadowDeferDefault(20, false, false) == 0, "PanVK (20, Mali): off");
    CHECK(ShadowDeferDefault(26, false, false) == 0, "Honeykrisp (26, Asahi): off");
    static_assert(gpu::ShadowDeferDefault(gpu::kDriverMesaTurnip, false, false) == 1 && gpu::ShadowDeferDefault(3, true, false) == 1 &&
        gpu::ShadowDeferDefault(3, false, false) == 0 && gpu::ShadowDeferDefault(6, false, true) == 1, "constexpr");
    // The log's reasons: Turnip's text byte for byte as the first rule logged it (the Frame's checks match it).
    CHECK(std::string(ShadowDeferWhy(18, false, false)) == "Turnip: on by default", "Turnip's reason unchanged: %s", ShadowDeferWhy(18, false, false));
    CHECK(std::string(ShadowDeferWhy(18, true, false)) == "Turnip: on by default", "Turnip's reason with a Deck flag: %s", ShadowDeferWhy(18, true, false));
    CHECK(std::string(ShadowDeferWhy(3, true, false)) == "a Steam Deck with RADV: on by default", "the Deck's reason: %s", ShadowDeferWhy(3, true, false));
    CHECK(std::string(ShadowDeferWhy(3, false, false)) == "not Turnip, not a Steam Deck with RADV: off by default", "RADV elsewhere: %s",
        ShadowDeferWhy(3, false, false));
    CHECK(std::string(ShadowDeferWhy(6, true, false)) == "not Turnip, not a Steam Deck with RADV: off by default", "a Deck on another driver: %s",
        ShadowDeferWhy(6, true, false));
    // Each reason says on exactly when the default is on.
    // An Intel integrated GPU (the presenter's integratedGpuDefaults: integrated, vendor 0x8086): on, whatever the driver
    // (#121: Mesa's ANV, VkDriverId 6) and the machine, with its own reason; Turnip's and the Deck's reasons first.
    CHECK(ShadowDeferDefault(6, false, true) == 1, "an Intel integrated GPU with ANV (6): on");
    CHECK(ShadowDeferDefault(0, false, true) == 1, "an Intel integrated GPU, no driver id: on");
    CHECK(ShadowDeferDefault(22, false, true) == 1, "an Intel integrated GPU through Venus (22): on");
    CHECK(ShadowDeferDefault(6, true, true) == 1, "an Intel integrated GPU, a Deck flag set: on");
    CHECK(ShadowDeferDefault(6, false, false) == 0, "ANV without the flag (Intel Arc, discrete): off, as before");
    CHECK(std::string(ShadowDeferWhy(6, false, true)) == "an Intel integrated GPU: on by default", "the Intel reason: %s", ShadowDeferWhy(6, false, true));
    CHECK(std::string(ShadowDeferWhy(6, true, true)) == "an Intel integrated GPU: on by default", "with a Deck flag (not RADV): %s",
        ShadowDeferWhy(6, true, true));
    CHECK(std::string(ShadowDeferWhy(6, false, false)) == "not Turnip, not a Steam Deck with RADV: off by default",
        "the off reason unchanged (Intel Arc, the Steam Machine): %s", ShadowDeferWhy(6, false, false));
    // Without the flag, every answer as before the Intel case (the table above, every driver and machine).
    for (uint32_t id : { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 13u, 18u, 19u, 20u, 22u, 24u, 26u })
        for (bool deck : { false, true })
            CHECK(ShadowDeferDefault(id, deck, false) == (id == 18 || (id == 3 && deck) ? 1 : 0), "without the flag: driver %u, deck %d as before",
                id, int(deck));
    // Each reason says on exactly when the default is on.
    for (uint32_t id : { 0u, 1u, 3u, 4u, 6u, 18u, 19u, 20u, 26u })
        for (bool deck : { false, true })
            for (bool intel : { false, true })
                CHECK((std::string(ShadowDeferWhy(id, deck, intel)).find(": on by default") != std::string::npos) ==
                          (ShadowDeferDefault(id, deck, intel) == 1),
                    "the reason and the default agree (driver %u, deck %d, Intel %d)", id, int(deck), int(intel));
    // The machine (video/steam_device.h): a Deck is Valve's Jupiter (LCD) or Galileo (OLED) on x86-64; the Steam Machine
    // (Fremont) and anything else is not; arm64 Linux is the Frame.
    using video::SteamDevice;
    using video::SteamDeviceFrom;
    CHECK(SteamDeviceFrom(false, "Valve", "Galileo") == SteamDevice::Deck, "Galileo (the OLED, measured): a Deck");
    CHECK(SteamDeviceFrom(false, "Valve", "Jupiter") == SteamDevice::Deck, "Jupiter (the LCD): a Deck");
    CHECK(SteamDeviceFrom(false, "Valve", "Fremont") == SteamDevice::Other, "Fremont (the Steam Machine): not a Deck");
    CHECK(SteamDeviceFrom(false, "LENOVO", "20S0") == SteamDevice::Other, "another PC: not a Deck");
    CHECK(SteamDeviceFrom(true, "Valve", "Galileo") == SteamDevice::Frame, "arm64 Linux: the Frame, never a Deck");
    // Unset: the device's default.
    CHECK(ShadowDeferValue(nullptr, 1) == 1, "unset with Turnip's default: on");
    CHECK(ShadowDeferValue(nullptr, 0) == 0, "unset with any other driver: off");
    // Set: the variable wins either way, as the old declaration read it.
    CHECK(ShadowDeferValue("0", 1) == 0, "=0 on Turnip: off");
    CHECK(ShadowDeferValue("1", 0) == 1, "=1 elsewhere: on");
    CHECK(ShadowDeferValue("1", 1) == 1, "=1 on Turnip: on");
    CHECK(ShadowDeferValue("alt", 0) == 2, "=alt: 2 (odd windows)");
    CHECK(ShadowDeferValue("alt", 1) == 2, "=alt on Turnip: 2");
    CHECK(ShadowDeferValue("", 1) == 0, "set but empty: off (not '1')");
    CHECK(ShadowDeferValue("yes", 1) == 0, "=yes: off (not '1')");
    CHECK(ShadowDeferValue("10", 0) == 1, "=10: on (the first character, as before)");
}

static std::string Read(const char* path)
{
    std::ifstream f(path);
    CHECK(f.good(), "cannot read %s", path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// The source with // comments left out, each line squashed (no spaces or tabs); lines left empty by that dropped.
static std::string Code(const std::string& source)
{
    std::string code;
    std::istringstream in(source);
    for (std::string line; std::getline(in, line);)
    {
        size_t c = line.find("//");
        if (c != std::string::npos)
            line = line.substr(0, c);
        std::string s;
        for (char ch : line)
            if (ch != ' ' && ch != '\t' && ch != '\r')
                s += ch;
        if (!s.empty())
            code += s + "\n";
    }
    return code;
}

static size_t Count(const std::string& s, const std::string& what)
{
    size_t n = 0;
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1))
        n++;
    return n;
}

// Assignments: "\n<name>=" not followed by another '=' (a line starting "s_shadowDefer==2?..." is a comparison).
static size_t Assignments(const std::string& s, const std::string& name)
{
    size_t n = 0;
    const std::string what = "\n" + name + "=";
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1))
        if (at + what.size() < s.size() && s[at + what.size()] != '=')
            n++;
    return n;
}

static void TestRenderer(const char* path)
{
    const std::string code = Code(Read(path));
    if (code.empty())
        return;
    const std::string linuxArm64 = "#ifdefined(__linux__)&&!defined(__ANDROID__)\n";  // (desktop Linux: x86-64 and arm64)
    CHECK(Count(code, "#ifdefined(__linux__)&&defined(__aarch64__)&&!defined(__ANDROID__)\n") == 0,
        "no part of the rule is left behind the earlier arm64-only gate");
    // The build's constant default: unchanged (Apple, Android, Windows on; the rest, Linux arm64 included, off).
    CHECK(code.find("#ifdefined(__APPLE__)||defined(__ANDROID__)||defined(_WIN32)\nconstexprintkShadowDeferDefault=1;\n#else\n"
        "constexprintkShadowDeferDefault=0;\n#endif\n") != std::string::npos, "kShadowDeferDefault as in v0.2.7");
    // The declaration: on desktop Linux (not Android) the rule from the constant default; #else v0.2.7's lambda.
    const std::string decl = "ints_shadowDefer=gpu::ShadowDeferValue(std::getenv(\"NFSMW_SHADOW_DEFER\"),kShadowDeferDefault);\n";
    const std::string oldDecl = "#else\nconstints_shadowDefer=[]{\nconstchar*v=std::getenv(\"NFSMW_SHADOW_DEFER\");\n"
        "return!v?kShadowDeferDefault:std::strcmp(v,\"alt\")==0?2:v[0]=='1'?1:0;\n}();\n#endif\n";
    size_t at = code.find("#endif\n" + linuxArm64 + decl);
    CHECK(at != std::string::npos, "the Linux declaration right after kShadowDeferDefault, under the Linux (not Android) #if");
    size_t old = code.find(oldDecl, at == std::string::npos ? 0 : at);
    CHECK(old != std::string::npos, "every other platform keeps the old declaration in the #else branch");
    // ShadowDeferForDevice: between the two, it applies the rule with the driver's default and nothing else.
    if (at != std::string::npos && old != std::string::npos)
    {
        const std::string block = code.substr(at, old - at);
        CHECK(block.find("\nvoidShadowDeferForDevice(uint32_tdriverId,boolintelIntegrated)\n{\n"
            "constbooldeck=video::ThisSteamDevice()==video::SteamDevice::Deck;\n"
            "s_shadowDefer=gpu::ShadowDeferValue(std::getenv(\"NFSMW_SHADOW_DEFER\"),gpu::ShadowDeferDefault(driverId,deck,intelIntegrated));\n") !=
            std::string::npos,
            "ShadowDeferForDevice applies the rule with the driver, video::ThisSteamDevice() == Deck and the Intel flag (the variable wins)");
        CHECK(block.find("fprintf(stderr,\"[renderer]shadowdefer%s(%s;NFSMW_SHADOW_DEFERoverrides)\\n\",\n"
            "s_shadowDefer==2?\"alt\":s_shadowDefer?\"on\":\"off\",gpu::ShadowDeferWhy(driverId,deck,intelIntegrated));\n") != std::string::npos,
            "the log line keeps the Frame's log format and takes the rule's own reason");
        CHECK(Count(block, "deck") == 3, "the Deck flag: computed once from ThisSteamDevice(), used by the rule and its reason, nowhere else: %zu",
            Count(block, "deck"));
        CHECK(Count(block, "intelIntegrated") == 3, "the Intel flag: the parameter, given to the rule and its reason, nowhere else: %zu",
            Count(block, "intelIntegrated"));
    }
    CHECK(Assignments(code, "s_shadowDefer") == 1, "s_shadowDefer is assigned once after its declaration (ShadowDeferForDevice): %zu",
        Assignments(code, "s_shadowDefer"));
    // Initialize calls it once, on desktop Linux only, with the device's driver and the presenter's Intel flag, before the
    // first frame and after PassDefaultsForDevice.
    const std::string call = linuxArm64 + "{\nVkPhysicalDevicePropertiesprops;\nvkGetPhysicalDeviceProperties(s_vk->physical,&props);\n"
        "ShadowDeferForDevice(DriverId(props),s_vk->integratedGpuDefaults);\n}\n#endif\n";
    size_t init = code.find("\nboolInitialize(constuint32_t*regs)\n{\n");
    CHECK(init != std::string::npos, "Initialize found");
    size_t c = code.find(call);
    CHECK(c != std::string::npos && init != std::string::npos && c > init && c < init + 700,
        "Initialize calls ShadowDeferForDevice(DriverId(props), s_vk->integratedGpuDefaults) under the Linux (not Android) #if, at its start");
    size_t pd = code.find("\nPassDefaultsForDevice();\n");
    CHECK(pd != std::string::npos && init != std::string::npos && pd > init && pd < c, "after PassDefaultsForDevice (its lines first)");
    CHECK(Count(code, "ShadowDeferForDevice(") == 2, "ShadowDeferForDevice is defined once and called once: %zu",
        Count(code, "ShadowDeferForDevice("));
    CHECK(code.find(linuxArm64 + "#include\"shadow_defer_default.h\"\n#endif\n") != std::string::npos,
        "the rule's header is included on desktop Linux only");
    CHECK(Count(code, "shadow_defer_default.h") == 1, "and nowhere else");
}

int main(int argc, char** argv)
{
    TestRule();
    if (argc > 1)
        TestRenderer(argv[1]);
    else
        printf("(no renderer.cpp given: its checks skipped)\n");
    if (g_failures)
    {
        printf("shadow_defer_default_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("shadow_defer_default_test: all passed\n");
    return 0;
}
