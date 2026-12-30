// Tests for a game copy set up by hand (install/locate.h): NFSMW_GAME_DIR and
// ./game/files (Documents/game/files on iOS) are used only when they hold
// every file of the manifest their default.xex matches, with its size
// (CheckCopy); one that doesn't is passed over, with what it lacks, for the
// log and the player's notice (DescribeIncompleteCopy), and the next location
// is looked at. First the pure texts (DescribeIncompleteCopy, ShownFolder),
// then made-up folders against a small made-up manifest in a scratch folder
// with a sandbox HOME: whole, extra files, missing, wrong size, both, no
// default.xex, names in another case, a linked folder, and the fall-through
// to the next location. From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/game_copy_test.cpp runtime/install/{placement,installer,locate,manifest,result,disc_source,sha256}.cpp runtime/user/portable.cpp runtime/platform/posix/file_io.cpp -o build/game_copy_test
//   (on macOS add -framework CoreFoundation)
//   build/game_copy_test [folder]
// The disk checks run in a new folder made inside [folder] (default: the
// current folder), and only that one is deleted afterwards.
#include <install/installer.h>
#include <install/locate.h>
#include <install/placement.h>
#include <user/paths.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace fs = std::filesystem;
using namespace install;

static bool Has(const std::string& text, const char* part)
{
    return text.find(part) != std::string::npos;
}

// A made-up disc: default.xex and three files in two folders, one nested.
static const ManifestFile s_files[] = {
    { "Movies/intro.wmv", 5, "00" },
    { "NFS/A.BIN", 10, "00" },
    { "NFS/SUB/B.BIN", 20, "00" },
    { "default.xex", 16, "00" },
};
static const Manifest s_manifest{ "test-copy-1", 0x454107D9, s_files, 51, "test", "Test" };

// --- Pure --------------------------------------------------------------------

static void Texts()
{
    CopyCheck c;
    c.path = "/home/p/nfsmw/game/files";
    c.manifest = &s_manifest;
    c.listed = 49;
    CHECK(DescribeIncompleteCopy(c, "~/nfsmw/game/files", true).empty(), "whole: nothing to say");

    c.missing = { "NFS/A.BIN" };
    std::string s = DescribeIncompleteCopy(c, "~/nfsmw/game/files", true);
    CHECK(s == "The game copy in ~/nfsmw/game/files is incomplete: 1 of the disc's 49 files is missing. Copy every file of the "
               "extracted disc there again, or install the game here.", "one missing, installer: %s", s.c_str());
    c.missing = { "NFS/A.BIN", "NFS/B.BIN" };
    s = DescribeIncompleteCopy(c, "~/g", true);
    CHECK(Has(s, "is incomplete: 2 of the disc's 49 files are missing."), "two missing: %s", s.c_str());
    c.wrongSize = { { "NFS/C.BIN", 1, 2 } };
    s = DescribeIncompleteCopy(c, "~/g", true);
    CHECK(Has(s, "is incomplete: 2 of the disc's 49 files are missing and 1 is the wrong size."), "missing and wrong: %s", s.c_str());
    c.missing.pop_back();
    s = DescribeIncompleteCopy(c, "~/g", true);
    CHECK(Has(s, "is incomplete: 1 of the disc's 49 files is missing and 1 is the wrong size."), "one missing and one wrong: %s", s.c_str());
    c.missing.clear();
    s = DescribeIncompleteCopy(c, "~/g", true);
    CHECK(Has(s, "is damaged: 1 of the disc's 49 files is the wrong size."), "wrong size only: damaged: %s", s.c_str());
    c.wrongSize.push_back({ "NFS/D.BIN", 3, 4 });
    s = DescribeIncompleteCopy(c, "~/g", true);
    CHECK(Has(s, "2 of the disc's 49 files are the wrong size"), "two the wrong size: %s", s.c_str());

    // The game started from its install instead: a toast.
    c.wrongSize.clear();
    c.missing = { "NFS/A.BIN" };
    s = DescribeIncompleteCopy(c, "~/g", false);
    CHECK(s == "The game copy in ~/g is incomplete (1 of the disc's 49 files is missing), so it wasn't used. Copy every "
               "file of the extracted disc there again to play from it.", "toast: %s", s.c_str());

    // No default.xex beside the disc's folders.
    CopyCheck noXex;
    noXex.missing = { "default.xex" };
    s = DescribeIncompleteCopy(noXex, "~/g", true);
    CHECK(Has(s, "The game copy in ~/g is incomplete: default.xex is missing. Copy every file"), "no default.xex: %s", s.c_str());

    // The folder as the player knows it.
    CHECK(ShownFolder("/home/p/nfsmw/game/files", "/home/p", false, "SpeedBreaker") == "~/nfsmw/game/files", "home: %s",
        ShownFolder("/home/p/nfsmw/game/files", "/home/p", false, "SpeedBreaker").c_str());
    CHECK(ShownFolder("/home/p/nfsmw/game/files", "/home/p/", false, "SpeedBreaker") == "~/nfsmw/game/files", "home with a trailing /");
    CHECK(ShownFolder("/home/pat/game/files", "/home/p", false, "SpeedBreaker") == "/home/pat/game/files", "not a prefix of a name: %s",
        ShownFolder("/home/pat/game/files", "/home/p", false, "SpeedBreaker").c_str());
    CHECK(ShownFolder("/srv/game/files", "/home/p", false, "SpeedBreaker") == "/srv/game/files", "elsewhere: as it is");
    CHECK(ShownFolder("/srv/game/files", "", false, "SpeedBreaker") == "/srv/game/files", "no HOME: as it is");
    CHECK(ShownFolder("/Users/p/Developer/x/game/files", "/Users/p", false, "SpeedBreaker") == "~/Developer/x/game/files", "macOS");
    const std::string ios = ShownFolder("/private/var/mobile/Containers/Data/Application/A2D0/Documents/game/files",
        "/var/mobile/Containers/Data/Application/A2D0", true, "SpeedBreaker");
    CHECK(ios == "game/files (SpeedBreaker's folder in the Files app)", "iOS (the container with and without /private): %s",
        ios.c_str());
    CHECK(ShownFolder("/var/mobile/Containers/Data/Application/A2D0/Documents/game/files",
              "/private/var/mobile/Containers/Data/Application/A2D0", true, "SpeedBreaker") == "game/files (SpeedBreaker's folder in the Files app)",
        "iOS, the other way round");
    CHECK(ShownFolder("/var/mobile/Containers/Data/Application/A2D0/Documents", "/var/mobile/Containers/Data/Application/A2D0",
              true, "SpeedBreaker") == "(SpeedBreaker's folder in the Files app)", "iOS, Documents itself");
    CHECK(ShownFolder("/var/mobile/Containers/Data/Application/A2D0/Library/x", "/var/mobile/Containers/Data/Application/A2D0",
              true, "SpeedBreaker") == "/var/mobile/Containers/Data/Application/A2D0/Library/x", "iOS, not in Documents: as it is");
    CHECK(ShownFolder("/var/mobile/Containers/Data/Application/A2D0/Documents/game/files",
              "/var/mobile/Containers/Data/Application/A2D0", true, "SB Test") == "game/files (SB Test's folder in the Files app)",
        "iOS: the app's own name");
}

// --- Through the disk --------------------------------------------------------

static void Write(const fs::path& file, uint64_t size)
{
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << std::string(size, 'x');
}

// Every file of `manifest` in `dir`, with its size.
static void WholeCopy(const fs::path& dir, const Manifest& manifest)
{
    for (const ManifestFile& f : manifest.files)
        Write(dir / fs::path(f.path), f.size);
}

static bool Contains(const std::vector<std::string>& list, const char* item)
{
    return std::find(list.begin(), list.end(), item) != list.end();
}

static void Copies(const fs::path& root, const char* argv0)
{
    fs::path home = root / "home";
    fs::create_directories(home);
    setenv("HOME", home.c_str(), 1);
    unsetenv("XDG_DATA_HOME");
    unsetenv("NFSMW_GAME_DIR");
    SetProgramPath(argv0);
    fs::path work = root / "work";
    fs::create_directories(work);
    chdir(work.c_str());  // ./game/files is work/game/files
    const fs::path dev = work / "game/files";
    std::vector<CopyCheck> over;

    CHECK(!FindGameInstall(s_manifest, &over) && over.empty(), "nothing anywhere: not found, nothing passed over");

    // Whole: used, as today.
    WholeCopy(dev, s_manifest);
    CopyCheck c = CheckCopy(dev, s_manifest);
    CHECK(c.Whole() && c.listed == 4 && c.manifest == &s_manifest, "whole: %zu missing, %zu wrong", c.missing.size(), c.wrongSize.size());
    std::optional<GameInstall> found = FindGameInstall(s_manifest, &over);
    CHECK(found && found->origin == InstallOrigin::Development && found->path == fs::absolute(dev).lexically_normal() && over.empty(),
        "whole ./game/files: used (%s)", found ? found->path.c_str() : "nothing");

    // Files the disc doesn't have: ignored.
    Write(dev / "NFS/EXTRA.BIN", 3);
    Write(dev / "dlc/mod.bin", 3);
    Write(dev / ".DS_Store", 3);
    CHECK(CheckCopy(dev, s_manifest).Whole(), "extra files: still whole");
    CHECK(FindGameInstall(s_manifest).has_value(), "extra files: used");

    // A file missing (an interrupted copy): passed over, named.
    fs::rename(dev / "NFS/SUB/B.BIN", root / "B.BIN.aside");
    c = CheckCopy(dev, s_manifest);
    CHECK(!c.Whole() && c.missing.size() == 1 && Contains(c.missing, "NFS/SUB/B.BIN") && c.wrongSize.empty(), "one missing: %s",
        c.missing.empty() ? "-" : c.missing[0].c_str());
    over.clear();
    found = FindGameInstall(s_manifest, &over);
    CHECK(!found, "one missing: not used (the installer runs)");
    CHECK(over.size() == 1 && over[0].origin == InstallOrigin::Development && over[0].path == fs::absolute(dev).lexically_normal()
            && over[0].manifest == &s_manifest && Contains(over[0].missing, "NFS/SUB/B.BIN"),
        "one missing: passed over with what it lacks (%zu)", over.size());
    CHECK(IsUsableInstall(dev, false, s_manifest), "IsUsableInstall stays a default.xex check (the installer's own folders)");
    // A whole folder missing.
    fs::rename(dev / "Movies", root / "Movies.aside");
    c = CheckCopy(dev, s_manifest);
    CHECK(c.missing.size() == 2 && c.missing[0] == "Movies/intro.wmv" && c.missing[1] == "NFS/SUB/B.BIN",
        "two missing, in the manifest's order: %zu", c.missing.size());
    fs::rename(root / "Movies.aside", dev / "Movies");

    // The wrong size (cut off mid-copy): passed over, with both sizes.
    Write(dev / "NFS/SUB/B.BIN", 7);
    c = CheckCopy(dev, s_manifest);
    CHECK(c.missing.empty() && c.wrongSize.size() == 1 && c.wrongSize[0].path == "NFS/SUB/B.BIN" && c.wrongSize[0].size == 7
            && c.wrongSize[0].expected == 20, "wrong size: %zu", c.wrongSize.size());
    over.clear();
    CHECK(!FindGameInstall(s_manifest, &over) && over.size() == 1 && over[0].wrongSize.size() == 1, "wrong size: passed over");
    CHECK(Has(DescribeIncompleteCopy(over.empty() ? CopyCheck{} : over[0], "here", true), "is damaged"), "wrong size: damaged");
    // Both.
    fs::path a = dev / "NFS/A.BIN";
    fs::rename(a, root / "A.BIN.aside");
    c = CheckCopy(dev, s_manifest);
    CHECK(c.missing.size() == 1 && c.wrongSize.size() == 1, "missing and wrong size: %zu %zu", c.missing.size(), c.wrongSize.size());
    fs::rename(root / "A.BIN.aside", a);
    // A folder where a file should be: missing.
    fs::remove(dev / "NFS/SUB/B.BIN");
    fs::create_directories(dev / "NFS/SUB/B.BIN");
    c = CheckCopy(dev, s_manifest);
    CHECK(c.missing.size() == 1 && c.missing[0] == "NFS/SUB/B.BIN", "a folder in a file's place: missing");
    fs::remove(dev / "NFS/SUB/B.BIN");
    fs::rename(root / "B.BIN.aside", dev / "NFS/SUB/B.BIN");
    CHECK(CheckCopy(dev, s_manifest).Whole(), "put back: whole again");

    // Names in another case: the game's lookups ignore case, so whole (on a
    // case-sensitive file system through the folder's listing).
    fs::rename(dev / "NFS", dev / "nfs.tmp");
    fs::rename(dev / "nfs.tmp", dev / "nfs");
    fs::rename(dev / "nfs/SUB/B.BIN", dev / "nfs/SUB/b.bin");
    c = CheckCopy(dev, s_manifest);
    CHECK(c.Whole(), "nfs/SUB/b.bin for NFS/SUB/B.BIN: whole (%zu missing%s)", c.missing.size(),
        c.missing.empty() ? "" : (": " + c.missing[0]).c_str());
    fs::rename(dev / "nfs/SUB/b.bin", dev / "nfs/SUB/B.BIN");
    fs::rename(dev / "nfs", dev / "NFS.tmp");
    fs::rename(dev / "NFS.tmp", dev / "NFS");

    // A linked folder (NFS/ kept on another drive): followed.
    fs::rename(dev / "NFS", root / "NFS-elsewhere");
    fs::create_directory_symlink(root / "NFS-elsewhere", dev / "NFS");
    CHECK(CheckCopy(dev, s_manifest).Whole(), "NFS/ a link to the real folder: whole");
    fs::remove(dev / "NFS");
    fs::rename(root / "NFS-elsewhere", dev / "NFS");

    // No default.xex: beside the disc's folders, an incomplete copy (passed
    // over: default.xex missing); without them, not a copy at all.
    fs::rename(dev / "default.xex", root / "default.xex.aside");
    over.clear();
    CHECK(!FindGameInstall(s_manifest, &over), "no default.xex: not used");
    CHECK(over.size() == 1 && !over[0].manifest && over[0].missing.size() == 1 && over[0].missing[0] == "default.xex",
        "no default.xex beside NFS/ and Movies/: passed over, default.xex missing (%zu)", over.size());
    fs::path bare = work / "bare";
    fs::create_directories(bare / "game/files");
    Write(bare / "game/files/notes.txt", 3);
    chdir(bare.c_str());
    over.clear();
    CHECK(!FindGameInstall(s_manifest, &over) && over.empty(), "a game/files without default.xex or the disc's folders: not a copy");
    chdir(work.c_str());
    // Another default.xex (another size): not this game's copy, as today.
    Write(dev / "default.xex", 17);
    over.clear();
    CHECK(!FindGameInstall(s_manifest, &over) && over.empty(), "another default.xex: not a copy of this disc, nothing said");
    fs::remove(dev / "default.xex");
    fs::rename(root / "default.xex.aside", dev / "default.xex");

    // The next location is looked at: the installer's own install.
    fs::path user = DefaultInstallPath();
    WholeCopy(user, s_manifest);
    std::ofstream(user / kInstallMarker, std::ios::binary) << "manifest_version = \"test-copy-1\"\n";
    fs::rename(dev / "NFS/A.BIN", root / "A.BIN.aside");
    over.clear();
    found = FindGameInstall(s_manifest, &over);
    CHECK(found && found->origin == InstallOrigin::User && found->marker, "an incomplete ./game/files: the install is used");
    CHECK(over.size() == 1 && over[0].origin == InstallOrigin::Development, "and the copy passed over is said (%zu)", over.size());
    CHECK(Has(DescribeIncompleteCopy(over.empty() ? CopyCheck{} : over[0], "here", false), "so it wasn't used."),
        "the toast's text");
    // The installer's install isn't checked file by file (it was, as it was
    // copied): a file gone from it doesn't stop it, as before.
    fs::rename(user / "NFS/A.BIN", root / "A.BIN.user");
    CHECK(FindGameInstall(s_manifest).has_value(), "the installer's install: as before (default.xex and the marker)");
    fs::rename(root / "A.BIN.user", user / "NFS/A.BIN");

    // NFSMW_GAME_DIR first: incomplete, so ./game/files (whole again) is used.
    fs::rename(root / "A.BIN.aside", dev / "NFS/A.BIN");
    fs::path env = root / "env-copy";
    WholeCopy(env, s_manifest);
    setenv("NFSMW_GAME_DIR", env.c_str(), 1);
    found = FindGameInstall(s_manifest);
    CHECK(found && found->origin == InstallOrigin::Environment, "whole NFSMW_GAME_DIR: used");
    fs::remove(env / "Movies/intro.wmv");
    over.clear();
    found = FindGameInstall(s_manifest, &over);
    CHECK(found && found->origin == InstallOrigin::Development, "incomplete NFSMW_GAME_DIR: passed over, ./game/files used");
    CHECK(over.size() == 1 && over[0].origin == InstallOrigin::Environment && over[0].path == env.lexically_normal()
            && Contains(over[0].missing, "Movies/intro.wmv"), "NFSMW_GAME_DIR passed over with what it lacks (%zu)", over.size());
    // Both incomplete: both said, the install used.
    fs::rename(dev / "NFS/A.BIN", root / "A.BIN.aside");
    over.clear();
    found = FindGameInstall(s_manifest, &over);
    CHECK(found && found->origin == InstallOrigin::User && over.size() == 2 && over[0].origin == InstallOrigin::Environment
            && over[1].origin == InstallOrigin::Development, "both incomplete: both passed over, in order (%zu)", over.size());
    // NFSMW_GAME_DIR with another default.xex: ignored as before, not passed over.
    std::ofstream(env / "default.xex", std::ios::binary) << "short";
    over.clear();
    FindGameInstall(s_manifest, &over);
    CHECK(over.size() == 1 && over[0].origin == InstallOrigin::Development, "another default.xex in NFSMW_GAME_DIR: only ignored");
    unsetenv("NFSMW_GAME_DIR");
    fs::rename(root / "A.BIN.aside", dev / "NFS/A.BIN");

    // A real region's manifest stands for every compiled-in region: the copy
    // is checked against the one its default.xex's size says (a whole copy of
    // one isn't tried against another). Sparse files, no game data.
    const Manifest& usa = GameManifest();
    fs::path real = root / "real";
    for (const ManifestFile& f : usa.files)
    {
        fs::create_directories((real / fs::path(f.path)).parent_path());
        std::ofstream(real / fs::path(f.path), std::ios::binary).flush();
        fs::resize_file(real / fs::path(f.path), f.size);
    }
    c = CheckCopy(real, usa);
    CHECK(c.Whole() && c.listed == usa.files.size(), "a stand-in USA copy (sparse): whole, %zu files in %.2f ms", c.listed, c.milliseconds);
    setenv("NFSMW_GAME_DIR", real.c_str(), 1);
    found = FindGameInstall(usa);
    CHECK(found && found->origin == InstallOrigin::Environment && found->manifest == &usa, "used as the USA disc's copy");
    fs::resize_file(real / fs::path(usa.files[1].path), usa.files[1].size - 1);
    over.clear();
    found = FindGameInstall(usa, &over);
    CHECK(!(found && found->origin == InstallOrigin::Environment) && over.size() == 1 && over[0].manifest == &usa
            && over[0].wrongSize.size() == 1, "one byte short: passed over against the USA list");
    unsetenv("NFSMW_GAME_DIR");
}

int main(int argc, char** argv)
{
    Texts();

    std::error_code ec;
    fs::path base = argc > 1 ? fs::path(argv[1]) : fs::current_path();
    fs::create_directories(base, ec);
    base = fs::weakly_canonical(fs::absolute(base), ec);
    std::string pattern = (base / "game_copy_test.XXXXXX").string();
    if (!mkdtemp(pattern.data()))
    {
        printf("can't make a folder in %s: %s\n", base.c_str(), strerror(errno));
        return 2;
    }
    fs::path root = fs::canonical(pattern);
    Copies(root, argv[0]);
    chdir(base.c_str());
    fs::remove_all(root, ec);

    if (g_failures)
    {
        printf("game_copy_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("game_copy_test: all passed\n");
    return 0;
}
