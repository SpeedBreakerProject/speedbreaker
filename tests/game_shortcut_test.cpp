// Tests for the shortcut to SpeedBreaker.exe in the game folder (Windows;
// install/game_shortcut.h, GitHub #141):
//   - the decision (pure, on every system): a folder of the player's gets
//     one; the default install folder, portable mode, SpeedBreaker.exe's own
//     folder, an unknown exe and other systems don't; folders compared as
//     Windows does (case, a trailing separator, "."); the shortcut starts the
//     exe in the exe's folder;
//   - the finished screen's line (one line, the exe's folder in it, the
//     shortcut named only when there is one);
//   - a reinstall, through the real installer with a small manifest of its
//     own, in a scratch folder: a SpeedBreaker.lnk in the old install is
//     carried into the new one with the player's other files (never two),
//     nothing is left beside it, and the installer's checks (CheckSource,
//     Verify, CheckCopy, IsUsableInstall) pass with it there;
//   - Windows only: real .lnk files (platform/shortcut.h), read back: the
//     game folder's after an install and again after the reinstall (one,
//     to this test's own exe, starting in its folder), none in the default
//     folder or in portable mode, a file of that name replaced, and a
//     read-only one that can't be replaced reported, not thrown; at startup
//     (RefreshShortcuts) one to an older exe of the same name follows this
//     one, in the game folder and on a stand-in desktop (NFSMW_TEST_DESKTOP:
//     never the player's real desktop), one to another program is left, and
//     none is made where there is none.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/game_shortcut_test.cpp runtime/install/{game_shortcut,placement,installer,locate,manifest,result,disc_source,sha256}.cpp runtime/user/portable.cpp runtime/platform/posix/file_io.cpp -o build/game_shortcut_test
//   (on macOS add -framework CoreFoundation; Windows: ctest, with platform/win32's file_io, folders and shortcut)
//   build/game_shortcut_test [folder]
// The disk checks run in a new folder made inside [folder] (default: the
// current folder), and only that one is deleted afterwards.
#include <install/disc_source.h>
#include <install/game_shortcut.h>
#include <install/installer.h>
#include <install/locate.h>
#include <install/placement.h>
#include <install/sha256.h>
#include <user/paths.h>
#include <user/portable.h>

#ifdef _WIN32
#include <platform/os.h>
#include <platform/shortcut.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

static int g_failures = 0, g_checks = 0;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace fs = std::filesystem;
using namespace install;

static bool Has(const std::string& text, const char* part)
{
    return text.find(part) != std::string::npos;
}

// A folder on this system's kind of disk: C:\... on Windows, /... elsewhere.
static fs::path Root()
{
#ifdef _WIN32
    return fs::path("C:\\");
#else
    return fs::path("/");
#endif
}

static void Decision()
{
    const fs::path user = Root() / "Users" / "p";
    const fs::path exe = user / "Downloads" / "SpeedBreaker-0.2.9-windows" / "SpeedBreaker.exe";
    const fs::path defaultDir = user / "AppData" / "Local" / "SpeedBreaker" / "game";
    const fs::path chosen = Root() / "Games" / "NFS";

    ShortcutFacts f;
    f.gameDir = chosen;
    f.defaultDir = defaultDir;
    f.program = exe;
    f.windows = true;

    ShortcutPlan plan = PlanGameShortcut(f);
    CHECK(plan.Make() && plan.skip == ShortcutSkip::None, "a chosen folder gets one: %s", ShortcutSkipName(plan.skip));
    CHECK(plan.link == chosen / "SpeedBreaker.lnk" && plan.link.filename() == kShortcutName, "in the game folder, named "
        "SpeedBreaker: %s", plan.link.string().c_str());
    CHECK(plan.target == exe, "to the running exe: %s", plan.target.string().c_str());
    CHECK(plan.workingDir == exe.parent_path(), "starting in the exe's folder: %s", plan.workingDir.string().c_str());

    // The installer's other folders of the player's: a drive's own, another
    // region's beside the default, a subfolder of a picked folder.
    for (const fs::path& dir : { fs::path(Root() / "SpeedBreaker" / "game"), defaultDir.parent_path() / "game PAL-ES",
                                 fs::path(Root() / "Games" / kPickedSubfolder) })
    {
        f.gameDir = dir;
        plan = PlanGameShortcut(f);
        CHECK(plan.Make() && plan.link == dir / kShortcutName, "%s: one: %s", dir.string().c_str(), ShortcutSkipName(plan.skip));
    }

    // The default folder however it is spelled (Windows doesn't tell case apart).
    f.gameDir = defaultDir;
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::DefaultFolder, "the default folder: none");
    f.gameDir = defaultDir / "";
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::DefaultFolder, "the default folder with a trailing separator: none");
    f.gameDir = defaultDir.parent_path() / "." / "GAME";
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::DefaultFolder, "the default folder as .\\GAME: none");
    f.gameDir = chosen;

    // Portable mode: never (the game is in SpeedBreaker's folder, and the folder moves).
    f.portable = true;
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::Portable && !PlanGameShortcut(f).Make(), "portable mode: none");
    f.gameDir = exe.parent_path() / "data" / "game";
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::Portable, "portable mode, data\\game: none");
    f.portable = false;
    f.gameDir = chosen;

    // Not beside the exe itself; not without knowing where the exe is.
    f.gameDir = exe.parent_path();
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::ProgramFolder, "SpeedBreaker.exe's own folder: none");
    f.gameDir = chosen;
    f.program.clear();
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::NoProgram, "no exe: none");
    f.program = "SpeedBreaker.exe";
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::NoProgram, "a relative exe: none");
    f.program = exe;
    f.gameDir.clear();
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::NoFolder, "no game folder: none");
    f.gameDir = chosen;

    // Other systems: never (the Mac app, SteamOS's launcher).
    f.windows = false;
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::NotWindows, "not Windows: none");
    f.portable = true;
    CHECK(PlanGameShortcut(f).skip == ShortcutSkip::NotWindows, "not Windows, portable: none");

    // The comparison.
    CHECK(FolderKey("/a/b/", false) == "/a/b" && FolderKey("/a/./b", false) == "/a/b" && FolderKey("/", false) == "/",
        "separators: %s", FolderKey("/a/b/", false).c_str());
    CHECK(FolderKey("/A/b", true) == "/a/b" && FolderKey("/A/b", false) == "/A/b", "case only on Windows");

    // Startup after an update unpacked elsewhere: a shortcut to another
    // SpeedBreaker.exe follows this one; this one, or another program, is left.
    const fs::path old = user / "Downloads" / "SpeedBreaker-0.2.8-windows" / "SpeedBreaker.exe";
    CHECK(ShortcutFollows(old, exe), "another SpeedBreaker.exe: follows");
    CHECK(ShortcutFollows(old.parent_path() / "SPEEDBREAKER.EXE", exe), "another, any case: follows");
    CHECK(!ShortcutFollows(exe, exe) && !ShortcutFollows(exe.parent_path() / "speedbreaker.exe", exe), "this one: left");
    CHECK(!ShortcutFollows(old.parent_path() / "notepad.exe", exe), "another program: left");
    CHECK(!ShortcutFollows(fs::path(), exe) && !ShortcutFollows(old, fs::path()), "unknown: left");

    // The desktop's: the same shortcut.
    plan = ShortcutTo(user / "Desktop" / kShortcutName, exe);
    CHECK(plan.Make() && plan.target == exe && plan.workingDir == exe.parent_path(), "desktop: to the exe, in its folder");
}

static void Wording()
{
    const std::string folder = "C:\\Users\\p\\Downloads\\SpeedBreaker-0.2.9-windows";
    const std::string with = ProgramLine(folder, true), without = ProgramLine(folder, false);
    for (const std::string* line : { &with, &without })
    {
        CHECK(Has(*line, folder.c_str()) && Has(*line, "SpeedBreaker.exe") && Has(*line, "keep that folder"),
            "where the exe is, and to keep it: %s", line->c_str());
        CHECK(!Has(*line, "\n") && line->size() < 200 + folder.size(), "one short line: %s", line->c_str());
    }
    CHECK(Has(with, "shortcut") && Has(with, "game folder"), "the shortcut named when there is one: %s", with.c_str());
    CHECK(!Has(without, "shortcut"), "and not when there isn't: %s", without.c_str());
    for (const char* text : { kDesktopShortcutButton, kDesktopShortcutMade, kDesktopShortcutFailed })
        CHECK(*text && !Has(text, "\n"), "one line: %s", text);
    CHECK(Has(kDesktopShortcutMade, "desktop") && Has(kDesktopShortcutFailed, "desktop"), "about the desktop");
}

// --- Through the disk ----------------------------------------------------------

static void Write(const fs::path& file, const std::string& text)
{
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

static std::string Read(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

static bool There(const fs::path& path)
{
    std::error_code ec;
    return fs::exists(fs::symlink_status(path, ec));
}

// The names in `dir` (not below it).
static std::vector<std::string> Names(const fs::path& dir)
{
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        names.push_back(it->path().filename().string());
    return names;
}

static int Count(const std::vector<std::string>& names, const std::string& name)
{
    int n = 0;
    for (const std::string& s : names)
        n += FolderKey(s, true) == FolderKey(name, true);
    return n;
}

// The installer's checks of an install, with the shortcut (or a file of its name) in it.
static void Checks(const fs::path& dir, const Manifest& manifest, const char* when)
{
    CHECK(IsUsableInstall(dir, true, manifest), "%s: usable (marker, every file)", when);
    CopyCheck copy = CheckCopy(dir, manifest);
    CHECK(copy.Whole() && copy.listed == manifest.files.size(), "%s: CheckCopy whole (%zu missing, %zu wrong size)", when,
        copy.missing.size(), copy.wrongSize.size());
    std::unique_ptr<DiscSource> source;
    Result r = OpenDiscSource(dir, source);
    CHECK(r.Ok(), "%s: opens as a source: %s", when, r.message.c_str());
    if (!r.Ok())
        return;
    r = CheckSource(*source, manifest);
    CHECK(r.Ok(), "%s: CheckSource ignores the shortcut: %s", when, r.message.c_str());
    r = Verify(*source, {}, nullptr, manifest);
    CHECK(r.Ok(), "%s: Verify ignores the shortcut: %s", when, r.message.c_str());
}

#ifdef _WIN32
// The shortcut's target, working folder and icon, as Windows reads them.
static void LinkIs(const fs::path& link, const fs::path& exe, const char* when)
{
    std::optional<platform::Shortcut> s = platform::ReadShortcut(link);
    CHECK(s.has_value(), "%s: %s reads as a shortcut", when, link.string().c_str());
    if (!s)
        return;
    CHECK(FolderKey(s->target, true) == FolderKey(exe, true), "%s: to %s: %s", when, exe.string().c_str(),
        s->target.string().c_str());
    CHECK(FolderKey(s->workingDir, true) == FolderKey(exe.parent_path(), true), "%s: starts in %s: %s", when,
        exe.parent_path().string().c_str(), s->workingDir.string().c_str());
    CHECK(FolderKey(s->icon, true) == FolderKey(exe, true), "%s: the exe's icon: %s", when, s->icon.string().c_str());
}
#endif

static void Reinstall(const fs::path& root)
{
    // A small disc of its own: default.xex is accepted by its hash, so no
    // XEX header is needed. A file in NFS/ for the folders.
    const std::string xex(4096, 'x'), data(70000, 'd');
    const fs::path disc = root / "disc";
    Write(disc / "default.xex", xex);
    Write(disc / "NFS" / "data.bin", data);
    static std::string xexHash, dataHash;
    xexHash = ToHex(Sha256Of(xex.data(), xex.size()));
    dataHash = ToHex(Sha256Of(data.data(), data.size()));
    static ManifestFile files[2];
    files[0] = { "default.xex", xex.size(), xexHash };
    files[1] = { "NFS/data.bin", data.size(), dataHash };
    const Manifest manifest{ "shortcut-test-1", 0x454107D9, files, uint64_t(xex.size() + data.size()) };

    const fs::path game = root / "Games" / "NFS";
    fs::create_directories(game);
    std::unique_ptr<DiscSource> source;
    Result r = OpenDiscSource(disc, source);
    CHECK(r.Ok(), "the stand-in disc opens: %s", r.message.c_str());
    if (!r.Ok())
        return;
    r = Install(*source, game, {}, nullptr, manifest);
    CHECK(r.Ok(), "first install: %s", r.message.c_str());
    if (!r.Ok())
        return;

#ifdef _WIN32
    const fs::path exe = platform::ProgramFile();
    CHECK(exe.is_absolute() && exe.filename() == "game_shortcut_test.exe", "this test's own exe: %s", exe.string().c_str());
    ShortcutOutcome made = MakeGameShortcut(game);
    CHECK(made.made && made.plan.link == ResolvedFolder(game) / kShortcutName, "first install: made %s (%s)",
        made.plan.link.string().c_str(), made.error.c_str());
    LinkIs(game / kShortcutName, exe, "first install");
#else
    // Elsewhere nothing is made: a file of the name stands in for one.
    ShortcutOutcome made = MakeGameShortcut(game);
    CHECK(!made.made && made.plan.skip == ShortcutSkip::NotWindows && !There(game / kShortcutName),
        "not Windows: none made (%s)", ShortcutSkipName(made.plan.skip));
    Write(game / kShortcutName, "a shortcut");
#endif
    const std::string before = Read(game / kShortcutName);
    Write(game / "notes.txt", "mine");
    Checks(game, manifest, "with the shortcut");

    // The reinstall: the shortcut and the notes go into the new install.
    r = Install(*source, game, {}, nullptr, manifest);
    CHECK(r.Ok(), "reinstall: %s", r.message.c_str());
    std::vector<std::string> names = Names(game);
    std::string listed;
    for (const std::string& n : names)
        listed += " " + n;
    CHECK(Count(names, kShortcutName) == 1 && Read(game / kShortcutName) == before, "reinstall: the one shortcut carried "
        "over:%s", listed.c_str());
    CHECK(Count(names, "notes.txt") == 1 && Read(game / "notes.txt") == "mine", "reinstall: the player's notes too");
    CHECK(names.size() == 5, "reinstall: default.xex, NFS, the marker, the shortcut and the notes, nothing else:%s",
        listed.c_str());
    std::vector<std::string> beside = Names(game.parent_path());
    CHECK(beside.size() == 1 && beside[0] == "NFS", "reinstall: no .previous or .partial left beside it: %zu", beside.size());
    Checks(game, manifest, "after the reinstall");

#ifdef _WIN32
    // The screen and --install then make it again: replaced, still one.
    made = MakeGameShortcut(game);
    CHECK(made.made, "reinstall: made again (%s)", made.error.c_str());
    names = Names(game);
    CHECK(Count(names, kShortcutName) == 1 && names.size() == 5, "reinstall: one shortcut");
    LinkIs(game / kShortcutName, exe, "after the reinstall");

    // A file of the name that isn't a shortcut: replaced.
    Write(game / kShortcutName, "not a shortcut");
    made = MakeGameShortcut(game);
    CHECK(made.made, "a file of the name: replaced (%s)", made.error.c_str());
    LinkIs(game / kShortcutName, exe, "replacing a file");

    // One that can't be replaced: reported (the install would carry on).
    const std::wstring link = (game / kShortcutName).wstring();
    SetFileAttributesW(link.c_str(), FILE_ATTRIBUTE_READONLY);
    made = MakeGameShortcut(game);
    CHECK(!made.made && made.plan.Make() && !made.error.empty(), "read-only: not made, said why: %s", made.error.c_str());
    SetFileAttributesW(link.c_str(), FILE_ATTRIBUTE_NORMAL);
    LinkIs(game / kShortcutName, exe, "the read-only one, left as it was");

    // The default folder: none (nothing is written there: the plan stops first).
    made = MakeGameShortcut(DefaultInstallPath());
    CHECK(!made.made && made.plan.skip == ShortcutSkip::DefaultFolder, "the default folder: none (%s)",
        ShortcutSkipName(made.plan.skip));

    // Portable mode: none.
    portable::CurrentLayout() = portable::Resolve(root / "portable", true, true);
    const fs::path other = root / "Other";
    fs::create_directories(other);
    made = MakeGameShortcut(other);
    CHECK(!made.made && made.plan.skip == ShortcutSkip::Portable && !There(other / kShortcutName), "portable mode: none (%s)",
        ShortcutSkipName(made.plan.skip));
    portable::CurrentLayout() = {};

    // Startup after an update unpacked into another folder (RefreshShortcuts).
    // A stand-in desktop: never the player's own.
    const fs::path desktop = root / "Desktop";
    fs::create_directories(desktop);
    _putenv_s("NFSMW_TEST_DESKTOP", desktop.string().c_str());
    const fs::path oldExe = root / "old" / exe.filename();
    Write(oldExe, "an older exe");
    const platform::Shortcut stale{ oldExe, oldExe.parent_path(), oldExe };
    CHECK(platform::WriteShortcut(game / kShortcutName, stale).empty() && platform::WriteShortcut(desktop / kShortcutName,
        stale).empty(), "shortcuts to the older exe");
    LinkIs(game / kShortcutName, oldExe, "the game folder's, before");
    RefreshShortcuts(game);
    LinkIs(game / kShortcutName, exe, "the game folder's, after: follows");
    LinkIs(desktop / kShortcutName, exe, "the desktop's, after: follows");
    const platform::Shortcut foreign{ root / "old" / "notepad.exe", root / "old", root / "old" / "notepad.exe" };
    CHECK(platform::WriteShortcut(game / kShortcutName, foreign).empty(), "a shortcut of the name to another program");
    RefreshShortcuts(game);
    LinkIs(game / kShortcutName, foreign.target, "another program's: left");
    const fs::path bare = root / "Bare";
    fs::create_directories(bare);
    fs::remove(desktop / kShortcutName);
    RefreshShortcuts(bare);
    CHECK(!There(bare / kShortcutName) && !There(desktop / kShortcutName), "none made where there is none");
    MakeDesktopShortcut();
    LinkIs(desktop / kShortcutName, exe, "MakeDesktopShortcut (the stand-in desktop)");
    _putenv_s("NFSMW_TEST_DESKTOP", "");

    // platform::WriteShortcut and ReadShortcut alone.
    platform::Shortcut s;
    s.target = exe;
    s.workingDir = exe.parent_path();
    s.icon = exe;
    const std::string error = platform::WriteShortcut(root / "alone.lnk", s);
    CHECK(error.empty(), "WriteShortcut: %s", error.c_str());
    LinkIs(root / "alone.lnk", exe, "WriteShortcut");
    CHECK(!platform::ReadShortcut(root / "notes-not-a-link.lnk").has_value(), "a missing file: not a shortcut");
    Write(root / "garbage.lnk", "garbage");
    CHECK(!platform::ReadShortcut(root / "garbage.lnk").has_value(), "garbage: not a shortcut");
#endif
}

int main(int argc, char** argv)
{
    SetProgramPath(argc > 0 ? argv[0] : nullptr);
    Decision();
    Wording();

    std::error_code ec;
    fs::path base = argc > 1 ? fs::path(argv[1]) : fs::current_path();
    fs::create_directories(base, ec);
    std::srand(unsigned(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path root = fs::weakly_canonical(base / ("game_shortcut_test." + std::to_string(std::rand())), ec);
    if (There(root) || !fs::create_directories(root, ec))
    {
        printf("can't make a new folder in %s: %s\n", base.string().c_str(), ec.message().c_str());
        return 2;
    }
    Reinstall(root);
    fs::remove_all(root, ec);

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
