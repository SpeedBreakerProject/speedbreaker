// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Finding things before any UI question is asked: an installed game (so
// startup can skip the installer), and disc images already on the machine
// (so a controller-only first run can offer "Install from <image>" instead of
// a file browser).
#pragma once
#include "manifest.h"
#include "result.h"

#include <user/portable.h>

#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace install
{
    enum class InstallOrigin
    {
        Environment,    // NFSMW_GAME_DIR
        Development,    // ./game/files, extracted by hand in a checkout
        User,           // GetUserPath()/game, made by Install
    };

    struct GameInstall
    {
        std::filesystem::path path;     // absolute; the directory holding default.xex
        // default.xex itself, as spelled on disk: a hand-extracted folder on
        // a case-sensitive file system may hold DEFAULT.XEX, which
        // path / "default.xex" would not open. Load the executable from here.
        std::filesystem::path xex;
        InstallOrigin origin = InstallOrigin::User;
        bool marker = false;            // holds Install's marker for the current manifest
        const Manifest* manifest = nullptr;  // the region it is (for a compiled-in manifest, the one whose default.xex size it has)
    };

    // A folder set up by hand (NFSMW_GAME_DIR, ./game/files: Documents/game/files
    // on iOS) checked against the manifest its default.xex matches by size:
    // every file the manifest lists is there with its size. Names and sizes
    // only, one stat a file (the folder is listed only when a name isn't
    // there as spelled, for a copy whose names differ in case on a
    // case-sensitive file system, which the game reads all the same): no
    // file is read, so a damaged file of the right size still passes (the
    // installer's hashes, or --verify, catch that). Files the manifest
    // doesn't list are ignored.
    struct CopyCheck
    {
        std::filesystem::path path;             // the folder
        InstallOrigin origin = InstallOrigin::Development;
        const Manifest* manifest = nullptr;     // the region its default.xex says; nullptr: no default.xex
        struct WrongSize
        {
            std::string path;                   // the manifest's spelling
            uint64_t size = 0, expected = 0;
        };
        std::vector<std::string> missing;       // manifest paths, in the manifest's order
        std::vector<WrongSize> wrongSize;
        size_t listed = 0;                      // the files the manifest lists
        double milliseconds = 0;                // what the check took

        bool Whole() const { return missing.empty() && wrongSize.empty(); }
    };

    // `dir` against `manifest` (as above).
    CopyCheck CheckCopy(const std::filesystem::path& dir, const Manifest& manifest);

    // The first usable game directory of:
    //   1. NFSMW_GAME_DIR, if set (skipped with a log line if it isn't usable)
    //   2. ./game/files (a development checkout)
    //   3. GetUserPath()/game (DefaultInstallPath(), where Install puts it)
    // Each needs default.xex with the manifest's size. The third also needs
    // Install's marker for the current manifest version: it is the one the
    // installer owns, and an old marker means the manifest changed since, so
    // reinstall. The first two were set up by hand and are trusted without a
    // marker, but must hold every file of the manifest their default.xex
    // matches, with its size (CheckCopy): one that doesn't is passed over
    // (the log names what is missing or the wrong size) instead of started
    // and crashing when the game reads a file that isn't there. So is one
    // whose default.xex is missing beside the disc's folders (NFS/, Movies/).
    // `passedOver`, if given, receives those (a notice for the player:
    // DescribeIncompleteCopy). nullopt: nothing usable, so run the installer.
    // Before looking at the third, finishes a reinstall a crash interrupted
    // (RecoverInterruptedInstall).
    // A compiled-in manifest (the default) finds any region's install: the
    // first location with one is used, and `manifest` says which it is.
    // Cheap: a few stat calls a location, one small read, and one stat per
    // file of a folder set up by hand; no hashing.
    std::optional<GameInstall> FindGameInstall(const Manifest& manifest = GameManifest(),
        std::vector<CopyCheck>* passedOver = nullptr);

    // Pure: the player's notice for a folder set up by hand that wasn't used
    // because files are missing or the wrong size, with the folder as the
    // player knows it (`shown`): what is wrong and what to do. `installer`:
    // the installer screen shows it (nothing else was found); otherwise the
    // game started from the next location found (FindGameInstall's order),
    // and a toast says the copy wasn't used.
    std::string DescribeIncompleteCopy(const CopyCheck& check, const std::string& shown, bool installer);

    // Pure: a folder as the player knows it. `home` (HOME) becomes ~ on a
    // computer; on iOS (`ios`) the app's Documents folder is the app's
    // folder in the Files app, which has the app's name (`app`):
    // "game/files (SpeedBreaker's folder in the Files app)".
    std::string ShownFolder(const std::filesystem::path& folder, const std::string& home, bool ios, std::string_view app);

    // The region of the installer's own install in `dir`: its marker (any
    // manifest version, current or not) beside a default.xex of a
    // compiled-in region's size. nullptr: no install of the installer's
    // there (nothing, another folder, a hand-extracted one, an unknown
    // default.xex). Install would replace such a folder whatever region it
    // is; install/placement.h's KeepOtherRegion uses this so a disc of
    // another region goes beside it instead. A few stat calls and one small read.
    const Manifest* InstalledRegion(const std::filesystem::path& dir);

    // The same check for one directory.
    bool IsUsableInstall(const std::filesystem::path& dir, bool requireMarker, const Manifest& manifest = GameManifest());

    // Where the player chose to install when it wasn't DefaultInstallPath()
    // (an SD card, a USB drive): recorded in GetUserPath()/game-location by
    // the installer, and searched by FindGameInstall after NFSMW_GAME_DIR and
    // ./game/files. Recording the default path removes the record. In
    // portable mode a folder inside SpeedBreaker's own is recorded relative to
    // it (user/portable.h), so the record moves with the folder.
    std::optional<std::filesystem::path> RecordedInstallPath();
    bool RecordInstallPath(const std::filesystem::path& dir);

    // The same for any record file, read as `layout` says (a relative record
    // only in portable mode), and a record's text written to one, atomically
    // (install/portable_switch.h, which moves records between data folders).
    std::optional<std::filesystem::path> ReadInstallRecord(const std::filesystem::path& file, const portable::Layout& layout);
    bool WriteInstallRecord(const std::filesystem::path& file, const std::string& text);

    struct InstallDestination
    {
        std::string label;              // "Internal storage", or the drive's name
        std::filesystem::path path;     // the game folder to install into
        bool removable = false;
    };

    // Where the installer offers to put the game: DefaultInstallPath() first,
    // then a folder on each mounted removable drive (<drive>/speedbreaker/game; SpeedBreaker on macOS).
    // In portable mode, only DefaultInstallPath() (in SpeedBreaker's folder).
    std::vector<InstallDestination> InstallDestinations();

    struct DiscImageCandidate
    {
        std::filesystem::path path;
        uint64_t size = 0;
        bool xexMatches = false;    // default.xex is the supported one (Install still checks every file)
        uint32_t titleId = 0;       // default.xex's title ID (0 if unreadable)
        Result status;              // Ok, or why it won't install: UnsupportedVersion, WrongGame, TruncatedImage, ReadError,
                                    // NotADiscImage, UnsupportedFormat (the message ends with NeededDisc() where it isn't the disc)
    };

    // Where FindDiscImages looks by default: the home folder, Downloads,
    // Desktop, Documents and Games in it, removable drives and SD cards
    // (/run/media/*, /run/media/$USER/*, /media/*, /media/$USER/* on Linux;
    // /Volumes/* except the startup disk on macOS). Only existing folders.
    std::vector<std::filesystem::path> DiscImageSearchFolders();

    // .iso files of at least `minSize` bytes directly in each folder or one
    // folder below it. One that holds an XDVDFS game partition with a
    // default.xex costs a directory read and hashing default.xex (a few MB);
    // any other costs a few small reads, and is listed (not installable, with
    // why: another console's or game's image, a video disc, not a disc image)
    // only when nothing found can be installed. Beside an image that can, it
    // is left out.
    // Sorted: installable images first, then by path. Blocks; run it off the
    // UI thread.
    // On macOS, reading Desktop, Documents, Downloads or a removable volume
    // makes the system ask the user for permission the first time.
    std::vector<DiscImageCandidate> FindDiscImages(const std::vector<std::filesystem::path>& folders = DiscImageSearchFolders(),
        uint64_t minSize = 1ull << 30, const std::atomic<bool>* cancel = nullptr, const Manifest& manifest = GameManifest());
}
