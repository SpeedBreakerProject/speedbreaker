// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// A shortcut to SpeedBreaker.exe in the game folder (Windows; GitHub #141).
// The Windows download is a zip, unpacked anywhere, and SpeedBreaker.exe
// runs from there; the installer puts the game in a folder the player
// chooses. That folder then held only the game's files (Movies, NFS,
// default.xex), so a player looking there later for a way to start the game
// found none, and nothing said the unzipped folder still mattered. Now an
// install into a folder of the player's ends with a shortcut named
// SpeedBreaker in it, to the running SpeedBreaker.exe (the exe's folder as
// its working folder, the exe's icon), and the finished screen says where
// SpeedBreaker.exe is, with a button for a desktop shortcut (made only when
// pressed). No shortcut goes:
//   - in the default install folder (DefaultInstallPath(), in
//     %LOCALAPPDATA%, which nobody browses): the finished screen's line and
//     its button are the way back there;
//   - anywhere in portable mode (user/portable.h): the game folder is in
//     SpeedBreaker's own folder by default, next to the exe, and the whole
//     folder is meant to move, which a shortcut's absolute path to the exe
//     wouldn't follow (so none either for a game folder outside it);
//   - in the folder SpeedBreaker.exe itself is in;
//   - on other systems: the Mac app and the SteamOS folder's launcher are
//     what players start there, and .lnk files are Windows'.
// A shortcut that can't be made never fails the install: it is logged, and
// the finished screen doesn't mention one. An update doesn't go stale:
// README.txt's way to update is the new zip in a new folder (the old one may
// then be deleted) with the install left where it is, so at startup the
// game folder's shortcut and the desktop's, where they are, are pointed at
// the SpeedBreaker.exe that is running if they start another SpeedBreaker.exe
// (RefreshShortcuts; never one made there). A reinstall replaces it: Install
// carries it into the new install with the player's own files (it isn't a
// game file: installer.h), and the new one is written over it, so a folder
// never holds more than the one. The installer's checks don't see it:
// CheckSource, Verify, CheckCopy and FindGameInstall look only at the
// manifest's files and the marker.
//
// This header is pure (facts in, a plan or the screen's text out; tested in
// tests/game_shortcut_test.cpp). game_shortcut.cpp looks at the running game
// and makes the shortcuts (platform/shortcut.h).
#pragma once
#include <filesystem>
#include <format>
#include <string>

namespace install
{
    // The shortcut's file: Explorer shows it as "SpeedBreaker".
    inline constexpr const char* kShortcutName = "SpeedBreaker.lnk";

    // Why no shortcut goes in a game folder (ShortcutPlan::skip).
    enum class ShortcutSkip
    {
        None,           // one goes there
        NotWindows,
        Portable,       // portable mode (see above)
        DefaultFolder,  // DefaultInstallPath()
        ProgramFolder,  // the folder SpeedBreaker.exe is in
        NoProgram,      // where SpeedBreaker.exe is isn't known
        NoFolder,       // no game folder
    };

    inline const char* ShortcutSkipName(ShortcutSkip skip)
    {
        switch (skip)
        {
        case ShortcutSkip::None: return "made";
        case ShortcutSkip::NotWindows: return "not Windows";
        case ShortcutSkip::Portable: return "portable mode";
        case ShortcutSkip::DefaultFolder: return "the default install folder";
        case ShortcutSkip::ProgramFolder: return "SpeedBreaker.exe's own folder";
        case ShortcutSkip::NoProgram: return "SpeedBreaker.exe's location unknown";
        case ShortcutSkip::NoFolder: return "no game folder";
        }
        return "?";
    }

    // What the decision needs to know.
    struct ShortcutFacts
    {
        std::filesystem::path gameDir;      // where the game was just installed (absolute, links resolved)
        std::filesystem::path defaultDir;   // DefaultInstallPath(), the same way
        std::filesystem::path program;      // the running SpeedBreaker.exe (absolute; empty: unknown)
        bool portable = false;              // portable mode is on
        bool windows = false;
    };

    // A shortcut to make, or why not.
    struct ShortcutPlan
    {
        ShortcutSkip skip = ShortcutSkip::None;
        std::filesystem::path link;         // the .lnk file
        std::filesystem::path target;       // SpeedBreaker.exe
        std::filesystem::path workingDir;   // its folder
        bool Make() const { return skip == ShortcutSkip::None; }
    };

    // A folder as the decision compares it: no trailing separator, "." and
    // ".." taken out, '/' separators, and on Windows ASCII letters in one
    // case (its file systems don't tell case apart).
    inline std::string FolderKey(const std::filesystem::path& folder, bool windows)
    {
        std::string key = folder.lexically_normal().generic_string();
        auto root = [&key] {
            return key == "/" || (key.size() == 3 && key[1] == ':' && key[2] == '/');
        };
        while (key.size() > 1 && key.back() == '/' && !root())
            key.pop_back();
        if (windows)
            for (char& c : key)
                if (c >= 'A' && c <= 'Z')
                    c = char(c - 'A' + 'a');
        return key;
    }

    // The shortcut to SpeedBreaker.exe at `link` (a desktop's or a game
    // folder's): the exe's folder to start in.
    inline ShortcutPlan ShortcutTo(const std::filesystem::path& link, const std::filesystem::path& program)
    {
        ShortcutPlan plan;
        plan.link = link;
        plan.target = program;
        plan.workingDir = program.parent_path();
        return plan;
    }

    // Pure: whether a shortcut goes in the game folder just installed, and
    // what it is (see the top of this file).
    inline ShortcutPlan PlanGameShortcut(const ShortcutFacts& facts)
    {
        ShortcutPlan plan;
        if (!facts.windows)
            plan.skip = ShortcutSkip::NotWindows;
        else if (facts.portable)
            plan.skip = ShortcutSkip::Portable;
        else if (facts.gameDir.empty())
            plan.skip = ShortcutSkip::NoFolder;
        else if (facts.program.empty() || !facts.program.is_absolute() || !facts.program.has_parent_path())
            plan.skip = ShortcutSkip::NoProgram;
        else if (!facts.defaultDir.empty() && FolderKey(facts.gameDir, true) == FolderKey(facts.defaultDir, true))
            plan.skip = ShortcutSkip::DefaultFolder;
        else if (FolderKey(facts.gameDir, true) == FolderKey(facts.program.parent_path(), true))
            plan.skip = ShortcutSkip::ProgramFolder;
        if (!plan.Make())
            return plan;
        return ShortcutTo(facts.gameDir / kShortcutName, facts.program);
    }

    // Pure: whether a shortcut found at startup (its target as stored) is
    // pointed at the running SpeedBreaker.exe (`program`) instead: when it
    // starts a program of the same name (any case: SpeedBreaker.exe) from
    // another place. A shortcut of that name to anything else is the
    // player's own, and left alone.
    inline bool ShortcutFollows(const std::filesystem::path& target, const std::filesystem::path& program)
    {
        if (target.empty() || program.empty() || !target.has_filename() || !program.has_filename())
            return false;
        return FolderKey(target.filename(), true) == FolderKey(program.filename(), true)
            && FolderKey(target, true) != FolderKey(program, true);
    }

    // The finished screen (Windows)
    // (#141): the line under "The game is in ...", with
    // SpeedBreaker.exe's folder as the player reads it, and whether the game
    // folder got its shortcut.
    inline std::string ProgramLine(const std::string& programFolder, bool gameFolderShortcut)
    {
        return gameFolderShortcut
            ? std::format("To play later, run SpeedBreaker.exe in {} (keep that folder), or the SpeedBreaker shortcut in "
                          "the game folder.", programFolder)
            : std::format("To play later, run SpeedBreaker.exe in {} (keep that folder).", programFolder);
    }

    // Its button, and the line after it is pressed (DRAFT, as above).
    inline constexpr const char* kDesktopShortcutButton = "Create a desktop shortcut";
    inline constexpr const char* kDesktopShortcutMade = "There's a SpeedBreaker shortcut on your desktop now.";
    inline constexpr const char* kDesktopShortcutFailed = "The desktop shortcut couldn't be made.";

    // What making one did (game_shortcut.cpp).
    struct ShortcutOutcome
    {
        ShortcutPlan plan;
        bool made = false;      // the .lnk is written
        std::string error;      // why it wasn't, when it was planned
    };

    // After a successful install into `gameDir` (the installer screen and
    // --install): PlanGameShortcut with the running game's facts, then the
    // shortcut made (replacing one of that name). Logged either way; never
    // fails the install.
    ShortcutOutcome MakeGameShortcut(const std::filesystem::path& gameDir);

    // The finished screen's button: SpeedBreaker.lnk on the desktop (Windows'
    // known folder; it follows OneDrive's folder backup), to the running exe.
    ShortcutOutcome MakeDesktopShortcut();

    // Startup (Windows), the game found at `gameDir` (the installer's
    // install): the game folder's shortcut (where MakeGameShortcut puts one)
    // and the desktop's, each only if it is there and reads as a shortcut,
    // rewritten to start the running SpeedBreaker.exe when ShortcutFollows
    // says so. Logged; never makes one, never fails the start.
    void RefreshShortcuts(const std::filesystem::path& gameDir);

    // The running SpeedBreaker.exe (Windows; empty elsewhere or if unknown).
    std::filesystem::path ProgramFile();
}
