// Tests for update/update_list.h: reading the update list strictly, and
// which file a build may update itself with. Self-contained. From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/update_list_test.cpp runtime/update/update_list.cpp runtime/update/check.cpp
//     runtime/update/json.cpp runtime/download/unpack.cpp runtime/download/inflate.cpp runtime/install/sha256.cpp -o build/update_list_test
#include <update/update_list.h>

#include <cstdio>
#include <string>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; \
    printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace update;

#ifdef SB_GAME_CARBON
static const std::string kThis = "carbon", kOther = "mw";
#else
static const std::string kThis = "mw", kOther = "carbon";
#endif
static const std::string kHash = "128cbf55e50ff3c821a77360729a4712b1b739c22bf310ded3ade78a9dce09c7";

static std::string File(const std::string& name, const char* platform, const char* arch, const char* more = "")
{
    return "{\"name\": \"" + name + "\", \"platform\": \"" + platform + "\", \"arch\": \"" + arch + "\", \"size\": 30976462, \"sha256\": \"" +
        kHash + "\", \"unpacked\": 92386233" + more + "}";
}

static std::string List(const std::string& tag, const std::string& version, const std::string& files)
{
    return "{\"format\": 1, \"game\": \"" + kThis + "\", \"repo\": \"" SB_GITHUB_REPO "\", \"tag\": \"" + tag + "\", \"version\": \"" + version +
        "\", \"commit\": \"f4ee078\", \"files\": [" + files + "]}\n";
}

static const std::string kMac = SB_ASSET_PREFIX "-macos.dmg", kDeck = SB_ASSET_PREFIX "-steamos-x86_64.tar.xz", kFrame = SB_ASSET_PREFIX "-steamos-arm64.tar.xz";

static std::string WholeRelease()
{
    return List("v0.2.13", "0.2.13", File(kMac, "macos", "arm64", ", \"min_os\": \"15.0\"") + "," + File(kDeck, "steamos", "x86_64") + "," + File(kFrame, "steamos", "arm64"));
}

static std::string With(std::string text, const std::string& from, const std::string& to)
{
    const size_t at = text.find(from);
    CHECK(at != std::string::npos, "no %s to change", from.c_str());
    return text.replace(at, from.size(), to);
}

static void Reading()
{
    UpdateList list;
    std::string error;
    CHECK(ParseUpdateList(WholeRelease(), list, error) && list.files.size() == 3 && list.tag == "v0.2.13" && list.files[0].minOs == "15.0" &&
        list.files[1].minOs.empty() && list.files[0].size == 30976462 && list.files[0].unpacked == 92386233 && list.files[0].sha256 == kHash, "%s", error.c_str());
    CHECK(ParseUpdateList(With(WholeRelease(), "\"format\": 1", "\"later\": {\"a\": [1]}, \"format\": 1"), list, error), "a member of a later version: %s", error.c_str());
    for (auto [from, to] : { std::pair<std::string, std::string>{ "\"format\": 1", "\"format\": 2" }, { "\"format\": 1", "\"format\": \"1\"" },
             { "\"format\": 1,", "" }, { "\"tag\": \"v0.2.13\"", "\"tag\": null" }, { "\"tag\": \"v0.2.13\"", "\"tag\": \"v0.2.13\", \"tag\": \"v9.0.0\"" },
             { "\"size\": 30976462", "\"size\": -1" }, { "\"size\": 30976462", "\"size\": 0" }, { "\"size\": 30976462", "\"size\": 3e7" },
             { "\"size\": 30976462", "\"size\": 99999999999" }, { "\"size\": 30976462", "\"size\": 30976462, \"size\": 1" }, { ", \"unpacked\": 92386233", "" },
             { kHash, kHash.substr(1) }, { kHash, kHash.substr(1) + "x" }, { kMac, "../" + kMac }, { kMac, kDeck }, { "\"files\": [", "\"files\": [1," }, { "\"files\"", "\"fils\"" } })
        CHECK(!ParseUpdateList(With(WholeRelease(), from, to), list, error) && !error.empty(), "%s -> %s", from.c_str(), to.c_str());
    for (const std::string& bad : { std::string(), std::string("[]"), std::string("{}"), WholeRelease() + "x", WholeRelease().substr(0, 200), List("v1.0.0", "1.0.0", ""), std::string(70000, ' ') })
        CHECK(!ParseUpdateList(bad, list, error) && !error.empty(), "%.40s", bad.c_str());
}

static void Choosing()
{
    UpdateList list;
    std::string error;
    CHECK(ParseUpdateList(WholeRelease(), list, error), "%s", error.c_str());
    auto running = [](const char* tag, Platform p, Arch a) {
        Running r;
        r.tag = tag;
        r.version = std::string(tag).substr(0, std::string(tag).find('-')).substr(tag[0] == 'v');
        r.devBuild = !*tag;
        r.device = { p, a, SB_ASSET_PREFIX };
        return r;
    };
    const Running mac = running("v0.2.12", Platform::MacOS, Arch::Arm64);
    const ListedFile* f = FileFor(list, mac, "v0.2.13", error);
    CHECK(f && f->name == kMac, "%s", error.c_str());
    f = FileFor(list, running("v0.2.12", Platform::Linux, Arch::X86_64), "v0.2.13", error);
    CHECK(f && f->name == kDeck, "%s", error.c_str());
    f = FileFor(list, running("v0.2.12", Platform::Linux, Arch::Arm64), "v0.2.13", error);
    CHECK(f && f->name == kFrame, "%s", error.c_str());
    // Never the same version again, an older one, another release's list, another game's.
    for (const char* tag : { "v0.2.13", "v0.2.14", "v1.0.0", "" })
        CHECK(!FileFor(list, running(tag, Platform::MacOS, Arch::Arm64), "v0.2.13", error) && !error.empty(), "running %s", tag);
    CHECK(!FileFor(list, mac, "v0.2.14", error), "another release's list");
    UpdateList other = list;
    other.game = kOther;
    CHECK(!FileFor(other, mac, "v0.2.13", error), "the other game's");
    other = list;
    other.repo = "someone/speedbreaker";
    CHECK(!FileFor(other, mac, "v0.2.13", error), "another repository's");
    other = list;
    other.version = "0.2.14";
    CHECK(!FileFor(other, mac, "v0.2.13", error), "a version that isn't the tag's");
    other = list;
    other.files[0].arch = "x86_64";
    CHECK(!FileFor(other, mac, "v0.2.13", error), "another processor's file");
    CHECK(!FileFor(list, running("v0.2.12", Platform::MacOS, Arch::X86_64), "v0.2.13", error), "an Intel Mac");
    CHECK(!FileFor(list, running("v0.2.12-windows-beta.15", Platform::Windows, Arch::X86_64), "v0.2.13", error), "no Windows file in it");

    // Windows: betas by number, and the release after them.
    const std::string zip = SB_ASSET_PREFIX "-0.2.13-windows-x64-beta.zip";
    CHECK(ParseUpdateList(List("v0.2.13-windows-beta.16", "0.2.13", File(zip, "windows", "x86_64")), list, error), "%s", error.c_str());
    for (const char* tag : { "v0.2.12-windows-beta.15", "v0.2.13-windows-beta.15", "v0.2.12" })
        CHECK((f = FileFor(list, running(tag, Platform::Windows, Arch::X86_64), "v0.2.13-windows-beta.16", error)) && f->name == zip, "from %s: %s", tag, error.c_str());
    for (const char* tag : { "v0.2.13-windows-beta.16", "v0.2.13-windows-beta.17", "v0.2.13" })
        CHECK(!FileFor(list, running(tag, Platform::Windows, Arch::X86_64), "v0.2.13-windows-beta.16", error), "from %s", tag);
}

static void Small()
{
    for (auto [have, need, yes] : { std::tuple{ "15.0", "15.0", true }, { "15.6.1", "15.0", true }, { "15", "15.0", true }, { "26.1", "15.0", true }, { "9.9", "15.0", false },
             { "15.0", "15.1", false }, { "14.7.2", "15.0", false }, { "27.0", "26.10", true }, { "26.9", "26.10", false }, { "", "15.0", false }, { "15.0", "", true } })
        CHECK(OsAtLeast(have, need) == yes, "%s for %s", have, need);
    Device d;
    d.prefix = "SpeedBreaker";
    CHECK(SignatureName(d) == "SpeedBreaker-update.json.sig", "%s", SignatureName(d).c_str());
    CHECK(ReleaseFileUrl("https://github.com/", "v0.2.13", "a.dmg") == "https://github.com/" SB_GITHUB_REPO "/releases/download/v0.2.13/a.dmg", "the address");
}

int main()
{
    Reading();
    Choosing();
    Small();
    printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures != 0;
}
