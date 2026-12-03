// Tests for mods/mods.h and mods/pack_list.h: SpeedBreaker's built-in pack
// list (its entries, the per-file lookup, the test download base that only
// takes https or a loopback http server), which Settings rows and page it
// offers (a mod's row only while its pack is listed, the Mods page only while
// one is), mod tags and VERSION files; then in
// a scratch folder the list's checks (a file that isn't listed, or has another
// size, is never opened, nor any file of a mod that isn't on the list; listed
// bytes that aren't the listed ones are refused;
// NFSMW_MODS_UNLISTED lets them in), the downloaded mod sets on disk (moving a
// set in, the swap and clean-up on start, which mods had textures), the state
// of each mod and the restart its Settings row asks for. From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime
//     -isystem tools/XenonRecomp/thirdparty/tomlplusplus/include
//     tests/mods_test.cpp runtime/mods/mods.cpp runtime/mods/pack_list.cpp
//     runtime/install/sha256.cpp runtime/download/unpack.cpp
//     runtime/update/json.cpp runtime/user/settings.cpp
//     runtime/platform/posix/file_io.cpp -o build/mods_test
//   build/mods_test <scratch folder>
// (Windows: win32/file_io.cpp and folders.cpp, shell32 and ole32 instead;
// tests/CMakeLists.txt.)
#include <install/sha256.h>
#include <mods/mods.h>
#include <mods/pack_list.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; \
    printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace fs = std::filesystem;
using namespace mods;
using settings::Id;

static void SetEnv(const char* name, const char* value)
{
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value)
        setenv(name, value, 1);
    else
        unsetenv(name);
#endif
}

static bool Hex64(const char* s)
{
    if (!s || std::strlen(s) != 64)
        return false;
    for (const char* c = s; *c; c++)
        if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f')))
            return false;
    return true;
}

static void PackList()
{
    namespace p = mods::packs;
    // The packs on this version's list, in packs.json's order: none
    // (NoPacks below).
    const std::vector<std::string> expected = {};
    std::vector<std::string> keys;
    for (const p::Pack& pack : p::All())
        keys.push_back(pack.key);
    CHECK(keys == expected, "%zu packs on the list", keys.size());
    for (const p::Pack& pack : p::All())
    {
        const std::string url = pack.url, file = pack.file;
        CHECK(ValidKey(pack.key) && FindMod(pack.key), "%s: a mod we know", pack.key);
        CHECK(url.starts_with("https://") && url.ends_with("/" + file), "%s: https, ends in the file", pack.key);
        CHECK(pack.size > 0 && Hex64(pack.sha256), "%s: pinned size and SHA-256", pack.key);
        CHECK(pack.version >= 1 && file == std::string(pack.key) + "-v" + std::to_string(pack.version) + ".zip",
            "%s: version and file name agree", pack.key);
        CHECK(*pack.title && *pack.credit && *pack.notice, "%s: title, credit and notice", pack.key);
        CHECK(pack.fileCount > 0, "%s: files", pack.key);
        bool sorted = true, hashes = true, paths = true;
        for (size_t i = 0; i < pack.fileCount; i++)
        {
            const std::string_view path = pack.files[i].path;
            hashes &= Hex64(pack.files[i].sha256);
            paths &= !path.empty() && path[0] != '/' && path.find('\\') == std::string_view::npos
                && path.find("..") == std::string_view::npos;
            if (i)
                sorted &= std::string_view(pack.files[i - 1].path) < path;
            CHECK(p::FindFile(pack, path) == &pack.files[i], "%s: finds %s", pack.key, pack.files[i].path);
        }
        CHECK(sorted && hashes && paths, "%s: sorted, unique, hex, relative paths", pack.key);
        CHECK(!p::FindFile(pack, "") && !p::FindFile(pack, "NOT/A/FILE.dds"), "%s: unknown paths", pack.key);
        CHECK((pack.platforms & p::ThisPlatform()) ? p::Find(pack.key) == &pack : !p::Find(pack.key),
            "%s: Find on this platform", pack.key);
    }
    CHECK(!p::Find("nope") && !p::Find(""), "not on the list");

    // The test download base: https, or http to the loopback only.
    bool http = true;
    SetEnv("NFSMW_MODS_DOWNLOAD_BASE", nullptr);
    CHECK(p::DownloadBase(http).empty() && !http, "unset");
    // The first pack on the list, or a stand-in if the list is empty (the
    // address is made the same way for any pack).
    static constexpr p::Pack kStandIn = { .key = "test_pack", .version = 1, .file = "test_pack-v1.zip",
        .url = "https://example.com/test_pack-v1.zip", .size = 1, .sha256 = "", .title = "", .credit = "",
        .notice = "", .platforms = 0, .files = nullptr, .fileCount = 0 };
    const p::Pack& any = p::All().empty() ? kStandIn : p::All()[0];
    CHECK(p::DownloadUrl(any, http) == any.url && !http, "the listed URL");
    SetEnv("NFSMW_MODS_DOWNLOAD_BASE", "http://127.0.0.1:8123/");
    CHECK(p::DownloadBase(http) == "http://127.0.0.1:8123" && http, "loopback http");
    CHECK(p::DownloadUrl(any, http) == std::string("http://127.0.0.1:8123/") + any.file && http, "loopback URL");
    for (const char* base : { "http://localhost:9", "http://[::1]:9", "http://127.0.0.1", "http://localhost/packs",
             "http://[::1]:8080/a/b", "http://127.0.0.1:65535/x" })
    {
        SetEnv("NFSMW_MODS_DOWNLOAD_BASE", base);
        CHECK(p::DownloadBase(http) == base && http, "'%s' accepted", base);
    }
    SetEnv("NFSMW_MODS_DOWNLOAD_BASE", "https://example.com/packs");
    CHECK(p::DownloadBase(http) == "https://example.com/packs" && !http, "any https");
    for (const char* bad : { "http://example.com", "http://127.0.0.1.example.com/", "http://localhostx",
             "ftp://127.0.0.1", "file:///tmp", "https://", "127.0.0.1:80",
             // A user part before the host (the request would go to example.com), and ports that aren't digits.
             "http://127.0.0.1:80@example.com", "http://localhost:x@example.com/packs", "http://[::1]:1@example.com",
             "http://127.0.0.1@example.com", "http://localhost:@example.com", "http://127.0.0.1:", "http://127.0.0.1:8a/",
             "http://127.0.0.1?@example.com", "http://127.0.0.1#@example.com", "http://[::1]:9@example.com:9/" })
    {
        SetEnv("NFSMW_MODS_DOWNLOAD_BASE", bad);
        CHECK(p::DownloadBase(http).empty() && !http, "'%s' refused", bad);
        CHECK(p::DownloadUrl(any, http) == any.url && !http, "'%s': the listed URL", bad);
    }
    SetEnv("NFSMW_MODS_DOWNLOAD_BASE", nullptr);
}

// What the Settings menu offers from the list (ui/settings_menu.cpp asks
// these): a mod's row only while its pack is on this platform's list, the
// Mods page only while one is. An empty list: no row and no page.
static void Offered()
{
    bool any = false;
    for (const Mod& m : kMods)
    {
        const bool listed = PackOf(m) != nullptr;
        any |= listed;
        CHECK(listed == (mods::packs::Find(m.key) != nullptr), "%s: its pack is the list's", m.key);
        CHECK(RowOffered(m.setting) == listed, "%s: a row %s", m.key, listed ? "(listed)" : "although not listed");
    }
    CHECK(Available() == any, "the Mods page %s", any ? "(a pack listed)" : "with nothing listed");
    CHECK(RowOffered(Id::AsyncShaders) && RowOffered(Id::FixTimebug), "rows that aren't a mod's");
}

// This version's list is empty (scripts/mods/packs.json: no pack). The game
// offers none: no Mods page (ui/settings_menu.cpp's PageShown is
// mods::Available, so the tab isn't there and LB/RB skip it), no row, nothing
// to download (OpenDownloadDialog finds no pack), and no pack's file loads
// (ListChecks' NotListed, for each mod).
static void NoPacks()
{
    namespace p = mods::packs;
    CHECK(p::All().empty(), "%zu packs on the list", p::All().size());
    CHECK(!Available(), "no Mods page with an empty list");
    for (const Mod& m : kMods)
        CHECK(!p::Find(m.key) && !PackOf(m) && !RowOffered(m.setting), "%s: not offered", m.key);
    CHECK(!p::Find("") && !p::Find("nope"), "nothing found");
}

static void Write(const fs::path& p, const std::string& text);

// A mod whose pack isn't on this platform's list: nothing in its folder is
// opened, and only the developer switch lets the files in.
static void NotListed(const fs::path& data, const Mod& mod)
{
    CHECK(!mods::packs::Find(mod.key) && !PackOf(mod), "%s: not on the list", mod.key);
    const fs::path folder = data / "mods" / mod.key;
    const fs::path file = folder / "PACK" / "A.dds.zst";
    Write(file, "x");
    const uint64_t refusedBefore = RefusedFiles();
    const char* sha = nullptr;
    CHECK(!MayOpen(folder, file, sha) && !sha, "%s: not listed, never opened", mod.key);
    CHECK(RefusedFiles() > refusedBefore, "%s: refusal counted", mod.key);
    size_t found = 0;
    auto count = [&](const fs::path&, std::string, TextureFile) { found++; };
    ForEachTexture(folder, folder, count);
    CHECK(found == 0, "%s: %zu textures", mod.key, found);
    SetEnv("NFSMW_MODS_UNLISTED", "1");
    ForEachTexture(folder, folder, count);
    SetEnv("NFSMW_MODS_UNLISTED", nullptr);
    CHECK(found == 1, "%s: developer switch: %zu textures", mod.key, found);
}

// The list's checks on files in mods/<key>/ (real pack files aren't in the
// repo: listed paths with made-up bytes, and files the list doesn't have).
static void ListChecks(const fs::path& data)
{
    SetEnv("NFSMW_MODS_UNLISTED", nullptr);
    for (const Mod& m : kMods)
        if (!PackOf(m))
            NotListed(data, m);
    // A listed .dds.zst of the first pack on this platform's list that has
    // one (right size, wrong bytes), the same name in another size, and
    // files the list doesn't have.
    const mods::packs::Pack* pack = nullptr;
    const mods::packs::File* listed = nullptr;
    for (const mods::packs::Pack& p : mods::packs::All())
        for (size_t i = 0; i < p.fileCount && !listed && mods::packs::Find(p.key) == &p; i++)
            if (std::string_view(p.files[i].path).ends_with(".dds.zst"))
            {
                pack = &p;
                listed = &p.files[i];
            }
    if (!listed)
    {
        // Nothing listed here (NotListed covered every mod): no page either.
        CHECK(!Available(), "a pack on the list has a listed .dds.zst");
        return;
    }
    const fs::path folder = data / "mods" / pack->key;
    const fs::path right = folder / fs::path(listed->path);
    Write(right, std::string(size_t(listed->size), 'x'));
    const std::string other = std::string(listed->path).substr(0, std::string(listed->path).find('/'));
    Write(folder / other / "UNLISTED.dds", "not ours");
    Write(folder / "extra" / "NEW.dds.zst", "not ours");
    const uint64_t refusedBefore = RefusedFiles();

    const char* sha = nullptr;
    CHECK(MayOpen(folder, right, sha) && sha == listed->sha256, "listed name and size: may open, with its hash");
    CHECK(!MayOpen(folder, folder / other / "UNLISTED.dds", sha) && !sha, "not listed: never opened");
    CHECK(!MayOpen(folder, data / "elsewhere.dds", sha), "outside the pack folder");
    Write(right.parent_path() / "EMPTY.dds", "");  // not listed either
    {
        // The listed file with one byte more.
        Write(right, std::string(size_t(listed->size) + 1, 'x'));
        CHECK(!MayOpen(folder, right, sha), "listed name, another size: never opened");
        Write(right, std::string(size_t(listed->size), 'x'));
    }
    const std::string bytes(size_t(listed->size), 'x');
    CHECK(!BytesMatch(right, bytes.data(), bytes.size(), listed->sha256), "listed size, other bytes: refused");
    CHECK(BytesMatch(right, bytes.data(), bytes.size(),
              install::ToHex(install::Sha256Of(bytes.data(), bytes.size())).c_str()),
        "the right bytes pass");
    CHECK(BytesMatch(right, bytes.data(), bytes.size(), nullptr), "no hash: not checked");
    CHECK(RefusedFiles() > refusedBefore, "refusals counted");

    // The walk adds only what MayOpen lets in.
    std::vector<std::string> found;
    std::vector<const char*> hashes;
    auto walk = [&] {
        found.clear();
        hashes.clear();
        ForEachTexture(folder, folder, [&](const fs::path&, std::string name, TextureFile file) {
            found.push_back(std::move(name));
            hashes.push_back(file.sha256);
        });
    };
    walk();
    CHECK(found.size() == 1 && hashes.size() == 1 && hashes[0] == listed->sha256,
        "listed only: %zu textures", found.size());

    // The developer switch: everything loads, nothing is checked.
    SetEnv("NFSMW_MODS_UNLISTED", "1");
    CHECK(mods::packs::UnlistedAllowed(), "switch on");
    CHECK(MayOpen(folder, folder / other / "UNLISTED.dds", sha) && !sha, "unlisted allowed, unchecked");
    walk();
    CHECK(found.size() == 4 && std::ranges::all_of(hashes, [](const char* h) { return !h; }),
        "developer switch: %zu textures, none checked", found.size());
    SetEnv("NFSMW_MODS_UNLISTED", "0");
    CHECK(!mods::packs::UnlistedAllowed(), "0 is off");
    SetEnv("NFSMW_MODS_UNLISTED", nullptr);
}

static void Tags()
{
    CHECK(TagVersion("hd_hud", "hd_hud-v1") == 1, "v1");
    CHECK(TagVersion("hd_hud", "hd_hud-v123") == 123, "v123");
    for (const char* bad : { "hd_hud-v0", "hd_hud-v01", "hd_hud-v", "hd_hud-1",
             "hd_hud-v1 ", "hd_hud-v1a", "hd_hud_v1", "hd-v1", "hd_hud-v-1",
             "hd_hud-v1234567890123456789", "" })
        CHECK(TagVersion("hd_hud", bad) == 0, "'%s'", bad);
    CHECK(TagVersion("a-b", "a-b-v2") == 2, "keys with hyphens");
    CHECK(ValidKey("hd_hud") && ValidKey("button-packs2") && !ValidKey("")
        && !ValidKey("Hd") && !ValidKey("a/b") && !ValidKey("a.b")
        && !ValidKey(std::string(65, 'a')), "keys");

    CHECK(UpdateOffered(2, 1, 0) && UpdateOffered(1, 0, 0), "newer than installed");
    CHECK(!UpdateOffered(2, 1, 2) && !UpdateOffered(1, 1, 0) && !UpdateOffered(1, 2, 0)
        && !UpdateOffered(0, 0, 0), "not newer");
    CHECK(UpdateOffered(3, 1, 2), "newer than the waiting set too");
    CHECK(Classify(false, 0, 0, 1) == Status::Missing
        && Classify(false, 0, 0, 0) == Status::Missing, "missing");
    CHECK(Classify(true, 0, 0, 0) == Status::Installed
        && Classify(true, 2, 0, 2) == Status::Installed, "installed");
    CHECK(Classify(true, 0, 0, 1) == Status::UpdateAvailable,
        "unversioned files: any release is an update");
    CHECK(Classify(true, 1, 2, 2) == Status::Pending
        && Classify(false, 0, 1, 1) == Status::Pending, "waiting");
    CHECK(Classify(true, 1, 2, 3) == Status::UpdateAvailable,
        "newer than the waiting set");
}

static void VersionFile()
{
    CHECK(ParseVersionFile("hd_hud-v2\n", "hd_hud") == 2, "VERSION");
    CHECK(ParseVersionFile("  hd_hud-v7\r\n\n", "hd_hud") == 7, "trimmed");
    CHECK(ParseVersionFile("", "hd_hud") == 0
        && ParseVersionFile("garbage", "hd_hud") == 0
        && ParseVersionFile("other-v3", "hd_hud") == 0, "none");
    CHECK(ParseVersionFile(VersionFileText("hd_hud-v4"), "hd_hud") == 4
        && VersionFileText("x-v1") == "x-v1\n", "round trip");
}

static void Write(const fs::path& p, const std::string& text)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

static std::string Read(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

static std::string Tag(const std::string& key, int version)
{
    return VersionFileText(key + "-v" + std::to_string(version));
}

// mods_update/<key>/ with one texture and VERSION (0: none).
static void Unpacked(const fs::path& data, const std::string& key, int version,
    const std::string& text)
{
    Write(UpdateFolder(data) / key / "PACK" / "A.dds.zst", text);
    if (version)
        Write(UpdateFolder(data) / key / kVersionFile, Tag(key, version));
}

static void Installed(const fs::path& data, const std::string& key, int version,
    const std::string& text)
{
    Write(ModsFolder(data) / key / "PACK" / "A.dds.zst", text);
    Write(ModsFolder(data) / key / "OLD_ONLY.dds", "old");
    if (version)
        Write(ModsFolder(data) / key / kVersionFile, Tag(key, version));
}

static void SetsOnDisk(const fs::path& data)
{
    std::string error;

    // Versions and textures.
    CHECK(InstalledVersion(data, "hd_hud") == 0 && PendingVersion(data, "hd_hud") == 0,
        "nothing");
    Installed(data, "hd_hud", 2, "v2");
    CHECK(InstalledVersion(data, "hd_hud") == 2, "installed v2");
    Write(ModsFolder(data) / "x" / kVersionFile, "hd_hud-v3\n");
    CHECK(ReadVersion(ModsFolder(data) / "x" / kVersionFile, "button_packs") == 0,
        "tag of another key");
    CHECK(HasTextures(ModsFolder(data) / "hd_hud"), "textures");
    Write(ModsFolder(data) / "empty" / "readme.txt", "x");
    Write(ModsFolder(data) / "empty" / "a.dds.txt", "x");
    Write(ModsFolder(data) / "empty" / "NOTICE", "x");
    Write(ModsFolder(data) / "empty" / "LICENSE", "x");
    CHECK(!HasTextures(ModsFolder(data) / "empty") && !HasTextures(data / "missing"),
        "no textures");
    Write(ModsFolder(data) / "upper" / "deep" / "B.DDS.SBLINK", "x");
    CHECK(HasTextures(ModsFolder(data) / "upper"), "any case, any depth");

    // The walk skips NOTICE/LICENSE and top level `_` folders.
    const fs::path set = ModsFolder(data) / "set";
    Write(set / "NOTICE", "x");
    Write(set / "LICENSE", "x");
    Write(set / "PACK" / "A.dds", "x");
    Write(set / "_overrides" / "RUSSIAN" / "PACK" / "A.dds", "x");
    Write(set / "PACK" / "_sub" / "B.dds", "x");
    std::vector<std::string> found;
    // (A folder that isn't on the pack list: the walk itself, with the
    // developer switch; without it nothing of it is opened.)
    ForEachTexture(set, set, [&](const fs::path&, std::string name, TextureFile)
        { found.push_back(std::move(name)); });
    CHECK(found.empty(), "not on the pack list: %zu textures", found.size());
    SetEnv("NFSMW_MODS_UNLISTED", "1");
    ForEachTexture(set, set, [&](const fs::path&, std::string name, TextureFile)
        { found.push_back(std::move(name)); });
    SetEnv("NFSMW_MODS_UNLISTED", nullptr);
    std::ranges::sort(found);
    const std::vector<std::string> expected{ "A", "B" };
    CHECK(found == expected, "%zu textures", found.size());
    fs::remove_all(data);

    // Fresh install: moved in right away, mods_update/ gone with it.
    Unpacked(data, "hd_hud", 1, "new");
    CHECK(PlaceSet(data, "hd_hud", error) == Placed::Installed, "%s", error.c_str());
    CHECK(InstalledVersion(data, "hd_hud") == 1
        && Read(ModsFolder(data) / "hd_hud" / "PACK" / "A.dds.zst") == "new", "moved");
    CHECK(!fs::exists(UpdateFolder(data)), "mods_update/ removed");

    // A folder without textures is replaced too.
    fs::remove_all(data);
    Write(ModsFolder(data) / "hd_hud" / "notes.txt", "x");
    Unpacked(data, "hd_hud", 1, "new");
    CHECK(PlaceSet(data, "hd_hud", error) == Placed::Installed, "%s", error.c_str());
    CHECK(!fs::exists(ModsFolder(data) / "hd_hud" / "notes.txt"), "old folder replaced");

    // Update: waits, and download files next to it stay.
    fs::remove_all(data);
    Installed(data, "hd_hud", 1, "v1");
    Unpacked(data, "hd_hud", 2, "v2");
    Write(UpdateFolder(data) / "button_packs-v1.zip.part", "part");
    CHECK(PlaceSet(data, "hd_hud", error) == Placed::Pending, "pending");
    CHECK(PendingVersion(data, "hd_hud") == 2 && InstalledVersion(data, "hd_hud") == 1,
        "both there");
    // No VERSION: refused.
    Unpacked(data, "button_packs", 0, "x");
    CHECK(!MoveSet(data, "button_packs", error) && !error.empty(), "no VERSION");

    // Start: the newer set moves in (old files gone), the unversioned set,
    // junk and links get deleted, root files stay.
    Write(UpdateFolder(data) / "Bad Key" / "x.dds", "x");
    ApplyPendingAtBoot(data);
    CHECK(InstalledVersion(data, "hd_hud") == 2
        && Read(ModsFolder(data) / "hd_hud" / "PACK" / "A.dds.zst") == "v2", "swapped");
    CHECK(!fs::exists(ModsFolder(data) / "hd_hud" / "OLD_ONLY.dds"),
        "old set files gone");
    CHECK(!fs::exists(UpdateFolder(data) / "hd_hud")
        && !fs::exists(UpdateFolder(data) / "button_packs")
        && !fs::exists(UpdateFolder(data) / "Bad Key"), "subfolders purged");
    CHECK(Read(UpdateFolder(data) / "button_packs-v1.zip.part") == "part",
        "download kept");
    CHECK(PresentAtBoot("hd_hud") && !PresentAtBoot("button_packs"), "present at boot");

    // Not newer: deleted, installed set untouched.
    Unpacked(data, "hd_hud", 2, "same");
    ApplyPendingAtBoot(data);
    CHECK(Read(ModsFolder(data) / "hd_hud" / "PACK" / "A.dds.zst") == "v2"
        && !fs::exists(UpdateFolder(data) / "hd_hud"), "same version");
    // Unversioned installed set (version 0): any vN replaces it.
    fs::remove(ModsFolder(data) / "hd_hud" / kVersionFile);
    Unpacked(data, "hd_hud", 1, "v1 again");
    ApplyPendingAtBoot(data);
    CHECK(InstalledVersion(data, "hd_hud") == 1, "over version 0");

    // Crash in the middle of a swap (installed set removed,
    // the waiting one whole): finished on next start.
    Unpacked(data, "hd_hud", 3, "v3");
    fs::remove_all(ModsFolder(data) / "hd_hud");
    ApplyPendingAtBoot(data);
    CHECK(InstalledVersion(data, "hd_hud") == 3, "finished");

    // Empty mods_update/ goes; a folder with only a download stays.
    fs::remove(UpdateFolder(data) / "button_packs-v1.zip.part");
    ApplyPendingAtBoot(data);
    CHECK(!fs::exists(UpdateFolder(data)), "empty mods_update/ removed");
}

// No environment override for this run (settings::EnvOverride).
static void Unset(const char* name)
{
#ifdef _WIN32
    _putenv_s(name, "");  // "" removes it
#else
    unsetenv(name);
#endif
}

static void ModStates(const fs::path& data)
{
    for (const settings::Option& o : settings::Options())
        if (o.env)
            Unset(o.env);

    // HD HUD on but not downloaded, original icons; a v1 button pack set is
    // installed with v2 waiting (moved in on start).
    Write(data / "settings.toml", "[mods]\nhd_hud_mod = true\n");
    CHECK(settings::Load(data / "settings.toml"), "settings load");
    Write(data / "mods/button_packs/ps4/A.dds", "1");
    Write(data / "mods/button_packs/VERSION", "button_packs-v1\n");
    Write(data / "mods_update/button_packs/ps4/A.dds", "2");
    Write(data / "mods_update/button_packs/VERSION", "button_packs-v2\n");
    StartSession(data);

    // The list's versions (pack_list.inc; 0: not on it): nothing read from anywhere.
    const mods::packs::Pack* hudPack = mods::packs::Find("hd_hud");
    const mods::packs::Pack* packsPack = mods::packs::Find("button_packs");
    const uint64_t hudListed = hudPack ? hudPack->version : 0;
    const uint64_t packsListed = packsPack ? packsPack->version : 0;
    CHECK(hudListed <= 1 && packsListed <= 1, "v1 of each pack listed, or none");
    State hud = GetState("hd_hud"), packs = GetState("button_packs");
    CHECK(hud.status == Status::Missing && hud.available == hudListed, "HD HUD missing, v%llu on the list",
        (unsigned long long)hudListed);
    CHECK(packs.status == Status::Installed && packs.installed == 2 && !packs.pending
            && packs.available == packsListed,
        "packs v2 installed at the start (newer than the list's: no update)");
    CHECK(!settings::RestartPending(Id::HdHudMod)
        && !settings::RestartPending(Id::GamepadPrompts), "nothing to restart for");

    // HD HUD downloaded mid-session (in place):
    // on, but not active untill we restart.
    Write(data / "mods/hd_hud/a.dds.zst", "x");
    Write(data / "mods/hd_hud/VERSION", "hd_hud-v1\n");
    Refresh(data, "hd_hud");
    CHECK(GetState("hd_hud").status == Status::Installed, "HD HUD installed");
    CHECK(settings::RestartPending(Id::HdHudMod), "a restart turns it on");

    // Packs v3 waiting: original icons need no restart, until a pack is picked.
    Write(data / "mods_update/button_packs/ps4/A.dds", "3");
    Write(data / "mods_update/button_packs/VERSION", "button_packs-v3\n");
    Refresh(data, "button_packs");
    packs = GetState("button_packs");
    CHECK(packs.status == Status::Pending && packs.pending == 3, "packs v3 waiting");
    CHECK(!settings::RestartPending(Id::GamepadPrompts),
        "original icons: nothing to restart for");
    settings::Set(Id::GamepadPrompts, 4);
    CHECK(settings::RestartPending(Id::GamepadPrompts), "a pack picked");

    // A set still unpacking (no VERSION yet) isn't waiting.
    fs::remove(data / "mods_update/button_packs/VERSION");
    Refresh(data, "button_packs");
    CHECK(GetState("button_packs").status == Status::Installed,
        "unpacking: not waiting");
    // Files without a VERSION: the list's v1 is offered (nothing when the
    // pack isn't on the list).
    fs::remove(data / "mods/button_packs/VERSION");
    Refresh(data, "button_packs");
    CHECK(GetState("button_packs").status == (packsListed ? Status::UpdateAvailable : Status::Installed),
        "unversioned: the list's v%llu offered", (unsigned long long)packsListed);
    Write(data / "mods/button_packs/VERSION", "button_packs-v2\n");
    Refresh(data, "button_packs");

    // The next start: the HD HUD is active; a v2 waiting asks for a restart.
    CHECK(settings::Load(data / "settings.toml"), "settings reload");
    StartSession(data);
    CHECK(PresentAtBoot("hd_hud") && !settings::RestartPending(Id::HdHudMod),
        "HD HUD active");
    Write(data / "mods_update/hd_hud/a.dds.zst", "y");
    Write(data / "mods_update/hd_hud/VERSION", "hd_hud-v2\n");
    Refresh(data, "hd_hud");
    CHECK(GetState("hd_hud").status == Status::Pending, "HD HUD v2 waiting");
    CHECK(settings::RestartPending(Id::HdHudMod), "a restart swaps it in");

    CHECK(FindMod("hd_hud")->setting == Id::HdHudMod && !FindMod("nope"), "lookup");
}

int main(int argc, char** argv)
{
    const fs::path scratch = argc > 1 ? argv[1] : "mods_out";
    PackList();
    Offered();
    NoPacks();
    Tags();
    VersionFile();
    std::error_code ec;
    fs::remove_all(scratch, ec);
    ListChecks(scratch / "checks");
    SetsOnDisk(scratch / "disk");
    ModStates(scratch / "state");
    fs::remove_all(scratch, ec);
    printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "all passed", g_failures,
        g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
