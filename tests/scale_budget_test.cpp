// Tests for video::MobileScaleBudget (runtime/video/scale_budget.cpp): Auto
// internal resolution's budget on iPhones and iPads, chip by chip, and what
// it makes of the phones' screens with video::AutoRenderScale. Then
// video::DeviceScaleBudget (video/scale_budget.h): the budget by the GPU's
// Vulkan device type, PCI vendor and system (1 on an Intel integrated GPU on
// Windows and desktop Linux, else 6 discrete / 4 other; GitHub #121), what
// it makes of a laptop's screens: on Windows and desktop Linux a budget of 1
// takes the 1x entry's own rows (video::AutoIsOneXEntry, video::OneXRowsAuto:
// 1280x800 for 16:10), split screen's cap with it (video::AtMostScale);
// iPhones' budget of 1 doesn't. With the sources in argv[1]
// (runtime/gpu/renderer.cpp) and argv[2] (runtime/video/presenter.cpp):
// that only desktop Linux calls DeviceScaleBudget (the renderer's budget;
// the presenter's [video] line asks video::IntelIntegratedDefaults, the same
// GPUs: tests/intel_defaults_test.cpp), that Windows' own check is the same
// rule, and that the 1x-entry rule is compiled for Windows and desktop Linux
// only.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/scale_budget_test.cpp runtime/video/scale_budget.cpp runtime/video/picture_fit.cpp -o build/scale_budget_test
//   build/scale_budget_test runtime/gpu/renderer.cpp runtime/video/presenter.cpp
#include <video/picture_fit.h>
#include <video/scale_budget.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>

using video::AutoRenderScale;
using video::MobileScaleBudget;
using video::ScaleBudget;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void Budget(const char* gpu, unsigned want)
{
    ScaleBudget b = MobileScaleBudget(gpu);
    printf("\"%s\": %u (%s)\n", gpu, b.pixels, b.reason);
    CHECK(b.pixels == want, "\"%s\": budget %u, want %u", gpu, b.pixels, want);
    CHECK(b.reason && std::strlen(b.reason) > 0, "\"%s\": no reason for the log", gpu);
}

// The scale Auto picks for a phone filling its screen (Hor+: the picture is
// the whole swapchain) with the budget its GPU gets.
static void Phone(const char* gpu, unsigned w, unsigned h, unsigned wantX, unsigned wantY)
{
    unsigned sx = 0, sy = 0;
    AutoRenderScale(w, h, MobileScaleBudget(gpu).pixels, sx, sy);
    printf("\"%s\" on %ux%u: %ux%u\n", gpu, w, h, sx, sy);
    CHECK(sx == wantX && sy == wantY, "\"%s\" on %ux%u: %ux%u, want %ux%u", gpu, w, h, sx, sy, wantX, wantY);
}

// VkPhysicalDeviceType's values, and the PCI vendors of the GPUs below.
enum : int { kOther = 0, kIntegrated = 1, kDiscrete = 2, kVirtual = 3, kCpu = 4 };
enum : uint32_t { kIntel = 0x8086, kAmd = 0x1002, kNvidia = 0x10de, kQualcomm = 0x5143, kApple = 0x106b, kArm = 0x13b5, kMesa = 0x10005 };

static const char* SystemName(video::System s)
{
    switch (s)
    {
    case video::System::Windows: return "Windows";
    case video::System::Linux: return "Linux";
    case video::System::Android: return "Android";
    case video::System::MacOS: return "macOS";
    case video::System::IOS: return "iOS";
    }
    return "?";
}

static void Device(const char* what, int type, uint32_t vendor, video::System system, unsigned want)
{
    const unsigned got = video::DeviceScaleBudget(type, vendor, system);
    printf("%s, %s: %u\n", SystemName(system), what, got);
    CHECK(got == want, "%s, %s: budget %u, want %u", SystemName(system), what, got, want);
}

// What Auto renders for a picture filling w x h with `budget` on `system`, as
// renderer.cpp's WantedRenderScale picks it without Smooth Motion (native
// shapes on): the 1x entry's own rows where video::AutoIsOneXEntry (Windows
// and desktop Linux at a budget of 1), else video::AutoNativeScale.
static gpu::RenderScale AutoScale(unsigned w, unsigned h, unsigned budget, video::System system)
{
    return video::AutoIsOneXEntry(budget, system) ? video::OneXRowsAuto(w, h) : video::AutoNativeScale(w, h, budget);
}

static void Screen(const char* what, unsigned w, unsigned h, unsigned budget, video::System system, unsigned wantW, unsigned wantH)
{
    const gpu::RenderScale s = AutoScale(w, h, budget, system);
    const unsigned gotW = s.x.Size(1280), gotH = s.y.Size(720);
    printf("%s on %ux%u, budget %u: %ux%u\n", what, w, h, budget, gotW, gotH);
    CHECK(gotW == wantW && gotH == wantH, "%s on %ux%u, budget %u: %ux%u, want %ux%u", what, w, h, budget, gotW, gotH, wantW, wantH);
}

// The 1x entry's scale (renderer.cpp WantedRenderScale for setting 2, native
// shapes on) for a picture filling w x h.
static gpu::RenderScale OneXEntry(unsigned w, unsigned h)
{
    return video::NativeShape(gpu::AxisFromHalves(2), w, h);
}

// Text from `from` up to (not including) the first `to` after it; "" if absent.
static std::string Between(const std::string& src, const std::string& from, const std::string& to)
{
    const size_t a = src.find(from);
    if (a == std::string::npos)
        return "";
    const size_t b = src.find(to, a + from.size());
    return b == std::string::npos ? "" : src.substr(a, b - a);
}

static std::string ReadText(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

// The last #if / #ifdef / #elif / #else line before `pos` in `src`.
static std::string ConditionBefore(const std::string& src, size_t pos)
{
    for (size_t line = src.rfind('\n', pos); line != std::string::npos && line > 0; line = src.rfind('\n', line - 1))
    {
        const size_t start = line + 1;
        if (src.compare(start, 3, "#if") == 0 || src.compare(start, 5, "#elif") == 0 || src.compare(start, 5, "#else") == 0)
            return src.substr(start, src.find('\n', start) - start);
    }
    return "";
}

static size_t Count(const std::string& src, const std::string& what)
{
    size_t n = 0;
    for (size_t at = src.find(what); at != std::string::npos; at = src.find(what, at + 1))
        n++;
    return n;
}

// Every call of DeviceScaleBudget in `src` sits in a desktop-Linux block;
// `want` of them.
static void OnlyLinux(const char* file, const std::string& src, size_t want)
{
    const std::string call = "video::DeviceScaleBudget(props.deviceType, props.vendorID, video::System::Linux)";
    const size_t calls = Count(src, "DeviceScaleBudget(");  // (the comments name it without a parenthesis)
    CHECK(Count(src, call) == want, "%s: %zu calls as \"%s\", want %zu", file, Count(src, call), call.c_str(), want);
    CHECK(calls == want, "%s: %zu calls of DeviceScaleBudget, want %zu", file, calls, want);
    for (size_t at = src.find(call); at != std::string::npos; at = src.find(call, at + 1))
    {
        const std::string cond = ConditionBefore(src, at);
        CHECK(cond == "#elif defined(__linux__) && !defined(__ANDROID__)", "%s: a call under \"%s\"", file, cond.c_str());
    }
}

int main(int argc, char** argv)
{
    printf("Measured chips:\n");
    Budget("Apple A20 Pro GPU", 1);  // iPhone 18 Pro Max: serious thermal state at 1x1 within 6 minutes
    Budget("Apple A20 Pro", 1);      // the same chip without Metal's " GPU"
    Budget("Apple A17 Pro GPU", 1);  // iPhone 15 Pro Max: 2x2 is 36-40 ms of GPU a frame
    Budget("Apple A16 GPU", 1);
    Budget("Apple A15 GPU", 1);
    Budget("Apple M2 GPU", 1);       // iPad Pro M2: 43-50 fps at 2x2

    printf("Chips not measured (1x1 until they are):\n");
    Budget("Apple A20 GPU", 1);       // the iPhone 18's A20, not the Pro
    Budget("Apple A18 Pro GPU", 1);
    Budget("Apple A19 Pro GPU", 1);
    Budget("Apple A21 Pro GPU", 1);   // a newer chip: not "A20 or later"
    Budget("Apple A22 Pro GPU", 1);
    Budget("Apple M4 GPU", 1);
    Budget("Apple M5 Pro GPU", 1);

    printf("Names that only look alike:\n");
    Budget("Apple A2 Pro GPU", 1);       // "A2", not "A20"
    Budget("Apple A200 Pro GPU", 1);
    Budget("Apple A20 Pro Max GPU", 1);  // another tier
    Budget("Apple A20 Promax GPU", 1);
    Budget("Apple A20X Pro GPU", 1);
    Budget("Apple A Pro GPU", 1);
    Budget("Apple GPU", 1);
    Budget("Apple ", 1);
    Budget("", 1);
    Budget("AMD Radeon RX 7600 (RADV NAVI33)", 1);
    Budget("A20 Pro GPU", 1);            // not Metal's name
    Budget("Apple A20 Pro GPU (simulated)", 1);

    printf("The phones' screens:\n");
    Phone("Apple A20 Pro GPU", 2868, 1320, 1, 1);  // iPhone 18 Pro Max: 1280x720 (2x2 would be 2560x1440)
    Phone("Apple A17 Pro GPU", 2796, 1290, 1, 1);  // iPhone 15 Pro Max: 1280x720
    Phone("Apple A20 GPU", 2622, 1206, 1, 1);
    // Present Scale 75% (a smaller drawable).
    Phone("Apple A20 Pro GPU", 2151, 990, 1, 1);

    using video::System;
    printf("Desktop Linux (GitHub #121):\n");
    Device("Intel integrated (Arrow Lake's Intel Graphics, a UHD 620)", kIntegrated, kIntel, System::Linux, 1);
    Device("Intel discrete (Arc)", kDiscrete, kIntel, System::Linux, 6);
    Device("Intel virtual", kVirtual, kIntel, System::Linux, 4);
    Device("Intel, another kind", kOther, kIntel, System::Linux, 4);
    Device("Intel as a CPU device", kCpu, kIntel, System::Linux, 4);
    Device("AMD integrated (Steam Deck, Ryzen APUs)", kIntegrated, kAmd, System::Linux, 4);
    Device("AMD discrete (Steam Machine)", kDiscrete, kAmd, System::Linux, 6);
    Device("NVIDIA discrete", kDiscrete, kNvidia, System::Linux, 6);
    Device("NVIDIA integrated", kIntegrated, kNvidia, System::Linux, 4);
    Device("Qualcomm integrated (Steam Frame, Turnip)", kIntegrated, kQualcomm, System::Linux, 4);
    Device("Arm integrated", kIntegrated, kArm, System::Linux, 4);
    Device("llvmpipe (software)", kCpu, kMesa, System::Linux, 4);
    Device("a vendor ID one bit off Intel's", kIntegrated, kIntel ^ 1u, System::Linux, 4);

    printf("Windows (presenter.cpp IntegratedGpuDefaults decides it there; the same rule):\n");
    Device("Intel integrated (UHD 620)", kIntegrated, kIntel, System::Windows, 1);
    Device("Intel discrete (Arc)", kDiscrete, kIntel, System::Windows, 6);
    Device("AMD integrated", kIntegrated, kAmd, System::Windows, 4);
    Device("NVIDIA discrete", kDiscrete, kNvidia, System::Windows, 6);
    Device("llvmpipe (software)", kCpu, kMesa, System::Windows, 4);

    printf("Elsewhere (not called: the device type's 6 or 4, then the chips' own rules):\n");
    Device("Intel integrated", kIntegrated, kIntel, System::Android, 4);
    Device("Qualcomm integrated", kIntegrated, kQualcomm, System::Android, 4);
    Device("Intel integrated (an Intel Mac)", kIntegrated, kIntel, System::MacOS, 4);
    Device("Apple integrated", kIntegrated, kApple, System::MacOS, 4);
    Device("AMD discrete (an Intel Mac's)", kDiscrete, kAmd, System::MacOS, 6);
    Device("Apple integrated", kIntegrated, kApple, System::IOS, 4);
    Device("Intel integrated", kIntegrated, kIntel, System::IOS, 4);
    static_assert(video::DeviceScaleBudget(1, video::kIntelVendor, System::Linux) == 1, "usable in constant expressions");

    printf("Auto renders the 1x entry's rows (video::AutoIsOneXEntry):\n");
    {
        struct Row { unsigned budget; System system; bool want; };
        const Row rows[] = {
            { 1, System::Windows, true }, { 1, System::Linux, true },     // Intel integrated there
            { 1, System::IOS, false }, { 1, System::MacOS, false }, { 1, System::Android, false },
            { 4, System::Windows, false }, { 4, System::Linux, false }, { 6, System::Windows, false },
            { 6, System::Linux, false }, { 9, System::MacOS, false }, { 4, System::IOS, false }, { 2, System::Linux, false },
        };
        for (const Row& r : rows)
        {
            const bool got = video::AutoIsOneXEntry(r.budget, r.system);
            printf("%s, budget %u: %s\n", SystemName(r.system), r.budget, got ? "the 1x entry's rows" : "the budget's own Auto");
            CHECK(got == r.want, "%s, budget %u: %d, want %d", SystemName(r.system), r.budget, got, r.want);
        }
        static_assert(video::AutoIsOneXEntry(video::DeviceScaleBudget(1, video::kIntelVendor, System::Linux), System::Linux));
        static_assert(!video::AutoIsOneXEntry(video::DeviceScaleBudget(1, 0x1002, System::Linux), System::Linux));
        // Android's 1x and 0.75x are the scale both ways (a wide phone's 1x was 1.219x1); above 1x, and anywhere else, a step takes the picture's own shape.
        static_assert(video::StepIsSquare(1, 1, System::Android) && video::StepIsSquare(3, 4, System::Android));
        static_assert(!video::StepIsSquare(3, 2, System::Android) && !video::StepIsSquare(2, 1, System::Android) && !video::StepIsSquare(3, 1, System::Android));
        for (const System other : { System::Windows, System::Linux, System::MacOS, System::IOS })
            CHECK(!video::StepIsSquare(1, 1, other) && !video::StepIsSquare(3, 4, other), "only Android's steps are square");
    }

    printf("What Auto renders on a laptop's screen:\n");
    const unsigned linuxIntel = video::DeviceScaleBudget(kIntegrated, kIntel, System::Linux);
    const unsigned windowsIntel = video::DeviceScaleBudget(kIntegrated, kIntel, System::Windows);
    const unsigned linuxAmd = video::DeviceScaleBudget(kIntegrated, kAmd, System::Linux);
    // #121's 1920x1200 screen: 2x2 before (its log: "1x1.111 -> 2x2 (2560x1440,
    // auto for a 1920x1200 picture)"), now the 1x entry's 1x1.111 (its log:
    // "1x1.111 (1280x800, setting, the picture's own rows ...)").
    for (const System system : { System::Linux, System::Windows })
    {
        const unsigned b = system == System::Linux ? linuxIntel : windowsIntel;
        const char* name = system == System::Linux ? "Linux Intel integrated" : "Windows Intel integrated";
        Screen(name, 1920, 1200, b, system, 1280, 800);  // #121's
        Screen(name, 1280, 800, b, system, 1280, 800);
        Screen(name, 2560, 1600, b, system, 1280, 800);
        Screen(name, 2880, 1800, b, system, 1280, 800);
        Screen(name, 1920, 1080, b, system, 1280, 720);
        Screen(name, 1366, 768, b, system, 1280, 720);   // 16:9 within 0.5%
        Screen(name, 1920, 991, b, system, 1280, 720);   // Windows' maximized window (Hor+): 1x1 as before
        Screen(name, 2560, 1080, b, system, 1280, 720);  // an ultrawide (Hor+): 1x1 as before
        Screen(name, 1280, 1024, b, system, 1280, 1024); // 5:4: the 1x entry's rows too
        // Taller than 16:9 or 16:9: exactly the 1x entry's scale.
        for (const auto& wh : { std::pair{ 1920u, 1200u }, { 1280u, 800u }, { 2560u, 1600u }, { 1920u, 1080u }, { 1366u, 768u }, { 1280u, 1024u } })
            CHECK(AutoScale(wh.first, wh.second, b, system) == OneXEntry(wh.first, wh.second), "%s %ux%u: Auto = the 1x entry", name,
                wh.first, wh.second);
        // Wider than 16:9: the 1x entry's columns are NOT taken (budget 1's whole 1x1).
        CHECK(!(AutoScale(1920, 991, b, system) == OneXEntry(1920, 991)), "%s 1920x991: not the 1x entry's columns", name);
        CHECK(AutoScale(1920, 991, b, system) == video::AutoNativeScale(1920, 991, 1), "%s 1920x991: budget 1's Auto, as before", name);
    }
    // The same screens elsewhere: unchanged (video::AutoNativeScale, the budget's own Auto).
    Screen("Linux AMD integrated (as #121's had before)", 1920, 1200, linuxAmd, System::Linux, 2560, 1440);
    Screen("Linux AMD integrated", 1280, 800, linuxAmd, System::Linux, 1280, 800);  // the Deck's 1x10/9
    Screen("Linux AMD integrated", 1920, 1080, linuxAmd, System::Linux, 2560, 1440);
    Screen("Linux AMD integrated", 1366, 768, linuxAmd, System::Linux, 2560, 1440);
    Screen("iPhone (budget 1)", 2868, 1320, MobileScaleBudget("Apple A20 Pro GPU").pixels, System::IOS, 1280, 720);
    Screen("iPad (budget 1, 4:3)", 2732, 2048, MobileScaleBudget("Apple M2 GPU").pixels, System::IOS, 1280, 720);
    Screen("an Intel Mac (budget 4)", 2560, 1600, 4, System::MacOS, 2560, 1440);
    Screen("Android at budget 1, 16:10", 1920, 1200, 1, System::Android, 1280, 720);
    for (const System system : { System::IOS, System::MacOS, System::Android })
        for (unsigned budget : { 1u, 4u, 6u, 9u })
            for (const auto& wh : { std::pair{ 1920u, 1200u }, { 1280u, 800u }, { 2868u, 1320u }, { 2732u, 2048u }, { 1920u, 1080u } })
                CHECK(AutoScale(wh.first, wh.second, budget, system) == video::AutoNativeScale(wh.first, wh.second, budget),
                    "%s budget %u %ux%u: the budget's own Auto", SystemName(system), budget, wh.first, wh.second);

    printf("Split screen's cap with it (video::AtMostScale):\n");
    {
        const gpu::RenderScale oneX = video::OneXRowsAuto(1920, 1200);
        const gpu::RenderScale entry15 = video::NativeShape(gpu::AxisFromHalves(3), 1920, 1200);  // 1.5x: 1.5x1.667
        CHECK(video::AtMostScale(OneXEntry(1920, 1200), oneX) == OneXEntry(1920, 1200), "the 1x entry: not capped");
        CHECK(video::AtMostScale(entry15, oneX) == oneX, "1.5x: capped to the 1x entry's rows");
        CHECK(video::AtMostScale(gpu::RenderScale::Whole(1, 1), oneX) == gpu::RenderScale::Whole(1, 1), "1x1: kept");
        // Its rule is SplitScreenScale's with the cap given: the same answers where the cap is AutoNativeScale's.
        for (const auto& wh : { std::pair{ 1920u, 1200u }, { 3440u, 1440u }, { 1920u, 1080u }, { 1280u, 800u } })
            for (unsigned budget : { 1u, 4u, 6u })
                for (unsigned halves : { 2u, 3u, 4u, 6u })
                {
                    const gpu::RenderScale want = video::NativeShape(gpu::AxisFromHalves(halves), wh.first, wh.second);
                    CHECK(video::AtMostScale(want, video::AutoNativeScale(wh.first, wh.second, budget)) ==
                              video::SplitScreenScale(want, wh.first, wh.second, budget),
                        "AtMostScale = SplitScreenScale at %ux%u, budget %u, %u half steps", wh.first, wh.second, budget, halves);
                }
        printf("1920x1200: 1x entry kept, 1.5x -> %ux%u\n", video::AtMostScale(entry15, oneX).x.Size(1280), video::AtMostScale(entry15, oneX).y.Size(720));
    }

    printf("The sources:\n");
    if (argc < 3)
    {
        printf("  FAIL: pass runtime/gpu/renderer.cpp and runtime/video/presenter.cpp\n");
        g_failures++;
    }
    else
    {
        const std::string renderer = ReadText(argv[1]), presenter = ReadText(argv[2]);
        CHECK(!renderer.empty() && !presenter.empty(), "read %s and %s", argv[1], argv[2]);
        // The renderer: the budget from it on desktop Linux only, after the
        // device type's 6 or 4 and Windows' own 1.
        OnlyLinux("renderer.cpp", renderer, 1);
        const size_t base = renderer.find("s_scaleBudget = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 6 : 4;");
        const size_t windows = renderer.find("            if (s_vk->integratedGpuDefaults)\n                s_scaleBudget = 1;\n");
        const size_t linuxCall = renderer.find("s_scaleBudget = video::DeviceScaleBudget(props.deviceType, props.vendorID, video::System::Linux);");
        CHECK(base != std::string::npos && windows != std::string::npos && linuxCall != std::string::npos && base < windows && windows < linuxCall,
            "ReadRenderScale: 6 or 4, Windows' 1, then Linux's");
        CHECK(ConditionBefore(renderer, windows) == "#ifdef _WIN32", "Windows' 1 under #ifdef _WIN32");
        // The presenter: the [video] line on desktop Linux only, from the rule for the same GPUs (budget 1 exactly there:
        // tests/intel_defaults_test.cpp), no DeviceScaleBudget call of its own.
        OnlyLinux("presenter.cpp", presenter, 0);
        const std::string rule = "video::IntelIntegratedDefaults(props.deviceType, props.vendorID, video::System::Linux)";
        const size_t ruleAt = presenter.find(rule);
        CHECK(ruleAt != std::string::npos && Count(presenter, rule) == 1 && ConditionBefore(presenter, ruleAt) == "#elif defined(__linux__) && !defined(__ANDROID__)",
            "presenter.cpp: the rule once, on desktop Linux");
        const size_t line = presenter.find("and Internal Resolution Auto at 1x by default (a screen taller than 16:9 with the 1x entry's own rows)");
        CHECK(line != std::string::npos && ruleAt != std::string::npos && line > ruleAt, "presenter.cpp: the [video] line after the rule");
        CHECK(Count(presenter, "is an Intel integrated GPU: fewer and lighter render passes, the shadow map's copy, deferred shadow ") == 1,
            "one Linux [video] line");
        CHECK(Count(presenter, "#elif defined(__linux__) && !defined(__ANDROID__)\n#include \"scale_budget.h\"") == 1,
            "presenter.cpp includes scale_budget.h on desktop Linux only");
        // Windows' own rule is this one's: integrated and Intel, nothing else.
        CHECK(presenter.find("constexpr uint32_t kIntel = 0x8086;\n"
                             "            if (props.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU || props.vendorID != kIntel)\n")
                  != std::string::npos,
            "presenter.cpp IntegratedGpuDefaults: integrated and 0x8086, as DeviceScaleBudget's Windows rows");
        CHECK(Count(presenter, "s_context.integratedGpuDefaults = integratedGpuDefaults;") == 1, "the flag set in one place");

        // Android's 1x and 0.75x: the scale both ways, before the picture's own shape is asked for.
        const size_t square = renderer.find("                if (video::StepIsSquare(a.num, a.den, video::System::Android))\n                    return gpu::RenderScale{ a, a };\n");
        CHECK(square != std::string::npos && Count(renderer, "StepIsSquare(a") == 1 && ConditionBefore(renderer, square) == "#ifdef __ANDROID__" &&
                  renderer.find("return s_nativeShape ? video::NativeShape(a, regionW, regionH) : gpu::RenderScale{ a, a };", square) != std::string::npos,
            "WantedRenderScale: Android's 1x and 0.75x first, then the picture's own shape");

        // The 1x-entry rule: compiled for Windows and desktop Linux only, set
        // after the budget, taken by Auto after Smooth Motion's branch and by
        // split screen's cap.
        const std::string gate = "#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))";
        for (const char* use : { "bool s_autoOneX = false;", "s_autoOneX = video::AutoIsOneXEntry(s_scaleBudget, kDesktopSystem);",
                 "            if (s_autoOneX)\n                return OneXAuto(regionW, regionH);",
                 "gpu::RenderScale OneXAuto(uint32_t regionW, uint32_t regionH)",
                 "splitCap = s_autoOneX ? video::AtMostScale(want, OneXAuto(regionW, regionH))" })
        {
            const size_t at = renderer.find(use);
            CHECK(at != std::string::npos && Count(renderer, use) == 1, "renderer.cpp: one \"%s\"", use);
            if (at != std::string::npos)
                CHECK(ConditionBefore(renderer, at) == gate, "renderer.cpp: \"%s\" under \"%s\"", use, ConditionBefore(renderer, at).c_str());
        }
        CHECK(Count(renderer, "AutoIsOneXEntry(") == 1 && Count(renderer, "OneXRowsAuto(") == 1 && Count(renderer, "AtMostScale(") == 1,
            "renderer.cpp: the new helpers once each");
        CHECK(Count(renderer, "#ifdef _WIN32\n        constexpr video::System kDesktopSystem = video::System::Windows;\n#else\n"
                              "        constexpr video::System kDesktopSystem = video::System::Linux;\n#endif") == 1,
            "kDesktopSystem: Windows under _WIN32, else (desktop Linux, inside the gate) Linux");
        const std::string wanted = Between(renderer, "gpu::RenderScale WantedRenderScale(int32_t setting", "std::string ScaleReason(");
        const size_t hfrAt = wanted.find("if (hfr::Enabled() && video::HfrOffered())"), oneAt = wanted.find("if (s_autoOneX)"),
                     budgetAt = wanted.find("video::AutoRenderScale(regionW, regionH, s_scaleBudget, sx, sy);");
        CHECK(hfrAt != std::string::npos && oneAt != std::string::npos && budgetAt != std::string::npos && hfrAt < oneAt && oneAt < budgetAt,
            "WantedRenderScale: Smooth Motion's Auto, then the 1x entry's rows, then the budget's Auto");
        // Elsewhere split screen keeps its old two calls, in the gate's #else.
        const size_t old2 = renderer.find("            const bool splitCapped = split && !(video::SplitScreenScale(want, regionW, regionH, s_scaleBudget) == want);");
        CHECK(old2 != std::string::npos && ConditionBefore(renderer, old2) == "#else", "split screen's old cap under #else");
    }

    if (g_failures)
    {
        printf("%d FAILED\n", g_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
