// Tests for gpu::ShadowCopyOn (runtime/gpu/shadow_copy_default.h): NFSMW_SHADOW_COPY's value, on by default only with the
// Intel integrated-GPU profile, the variable winning; then, given renderer.cpp and presenter.cpp, that the game uses the
// rule only there: Windows' PassDefaultsForDevice (which returns first unless the device took the profile) turns it on, the
// Windows declaration starts it off, every other platform keeps v0.2.7's declaration, and presenter.cpp gives the profile
// to an integrated GPU of vendor 0x8086 on Windows only.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/shadow_copy_default_test.cpp -o build/shadow_copy_default_test
//   build/shadow_copy_default_test runtime/gpu/renderer.cpp runtime/video/presenter.cpp
#include <gpu/shadow_copy_default.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void TestRule()
{
    using gpu::ShadowCopyOn;
    // Unset: the device's default.
    CHECK(ShadowCopyOn(nullptr, true), "unset with the Intel profile: on");
    CHECK(!ShadowCopyOn(nullptr, false), "unset without it: off (every other GPU and platform)");
    // Set: the variable wins either way ('1' on, anything else off, as before).
    CHECK(ShadowCopyOn("1", false), "=1 without the profile: on");
    CHECK(ShadowCopyOn("1", true), "=1 with the profile: on");
    CHECK(!ShadowCopyOn("0", true), "=0 with the profile: off");
    CHECK(!ShadowCopyOn("0", false), "=0 without it: off");
    CHECK(!ShadowCopyOn("", true), "set but empty: off (not '1')");
    CHECK(!ShadowCopyOn("yes", true), "=yes: off (not '1')");
    static_assert(gpu::ShadowCopyOn(nullptr, true) && !gpu::ShadowCopyOn("0", true), "constexpr");
}

static std::string Read(const char* path)
{
    std::ifstream f(path);
    CHECK(f.good(), "cannot read %s", path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// The source with // comments left out, each line squashed (no spaces or tabs), lines kept.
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

static void TestRenderer(const char* path)
{
    const std::string code = Code(Read(path));
    if (code.empty())
        return;
    const std::string windowsDecl = "\nbools_shadowCopy=gpu::ShadowCopyOn(std::getenv(\"NFSMW_SHADOW_COPY\"),false);\n";
    const std::string otherDecl = "\nconstbools_shadowCopy=[]{constchar*v=std::getenv(\"NFSMW_SHADOW_COPY\");returnv&&v[0]=='1';}();\n";
    const std::string turnOn = "\ns_shadowCopy=gpu::ShadowCopyOn(std::getenv(\"NFSMW_SHADOW_COPY\"),true);\n";
    // The declaration: #ifdef _WIN32, the rule with no profile yet; #else, v0.2.7's line unchanged; #endif.
    size_t win = code.find("#ifdef_WIN32" + windowsDecl);
    CHECK(win != std::string::npos, "the Windows declaration (off until PassDefaultsForDevice) under #ifdef _WIN32");
    CHECK(code.find("#ifdef_WIN32" + windowsDecl + "#else" + otherDecl + "#endif\n") != std::string::npos,
        "every other platform keeps the old declaration in the #else branch");
    CHECK(Count(code, "\ns_shadowCopy=") == 1, "s_shadowCopy is assigned once after its declaration (in PassDefaultsForDevice): %zu",
        Count(code, "\ns_shadowCopy="));
    // PassDefaultsForDevice: under #ifdef _WIN32, returns first unless the device took the profile, turns the copy on.
    size_t fn = code.find("\nvoidPassDefaultsForDevice()\n{\n");
    CHECK(fn != std::string::npos, "PassDefaultsForDevice found");
    if (fn == std::string::npos)
        return;
    size_t ifdef = code.rfind("\n#", fn);
    CHECK(ifdef != std::string::npos && code.compare(ifdef, 14, "\n#ifdef_WIN32\n") == 0, "PassDefaultsForDevice is Windows only");
    size_t end = code.find("\n#endif\n", fn);
    const std::string body = code.substr(fn, end == std::string::npos ? std::string::npos : end - fn);
    CHECK(body.find("{\nif(!s_vk->integratedGpuDefaults)\nreturn;\n") != std::string::npos,
        "PassDefaultsForDevice returns first unless the device took the Intel profile");
    CHECK(body.find(turnOn) != std::string::npos, "PassDefaultsForDevice turns the copy on through the rule (the variable wins)");
    CHECK(code.find("#ifdef_WIN32\n#include\"shadow_copy_default.h\"\n#endif\n") != std::string::npos,
        "the rule's header is included on Windows only");
    CHECK(Count(code, "PassDefaultsForDevice();") == 1, "PassDefaultsForDevice is called once (Initialize)");
}

static void TestPresenter(const char* path)
{
    const std::string code = Code(Read(path));
    if (code.empty())
        return;
    size_t fn = code.find("\nboolIntegratedGpuDefaults(constVkPhysicalDeviceProperties&props)\n{\n");
    CHECK(fn != std::string::npos, "IntegratedGpuDefaults found");
    if (fn == std::string::npos)
        return;
    const std::string body = code.substr(fn, 2000);
    CHECK(body.find("constexpruint32_tkIntel=0x8086;\nif(props.deviceType!=VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU||props.vendorID!=kIntel)\n") !=
        std::string::npos, "the profile only for an integrated GPU of vendor 0x8086");
    // The line right after #ifdef _WIN32, and that #if's #endif or an #elif next (the desktop Linux block for #121
    // follows it as #elif); never an #else, which would give what follows to every other platform.
    const std::string windowsLine = "#ifdef_WIN32\nconstboolintegratedGpuDefaults=IntegratedGpuDefaults(props);\n";
    const size_t windows = code.find(windowsLine);
    const size_t next = windows == std::string::npos ? std::string::npos : windows + windowsLine.size();
    CHECK(next != std::string::npos && (code.compare(next, 7, "#endif\n") == 0 || code.compare(next, 5, "#elif") == 0),
        "the profile is chosen on Windows only");
    CHECK(code.find("#ifdef_WIN32\ns_context.integratedGpuDefaults=integratedGpuDefaults;\n#endif\n") != std::string::npos,
        "the renderer is told on Windows only (elsewhere integratedGpuDefaults stays false)");
}

int main(int argc, char** argv)
{
    TestRule();
    if (argc > 2)
    {
        TestRenderer(argv[1]);
        TestPresenter(argv[2]);
    }
    else
        printf("(no renderer.cpp and presenter.cpp given: their checks skipped)\n");
    if (g_failures)
    {
        printf("shadow_copy_default_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("shadow_copy_default_test: all passed\n");
    return 0;
}
