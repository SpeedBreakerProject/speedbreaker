// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Windows shell shortcuts (.lnk files; Windows only): the one the installer
// puts in the game folder and the one it puts on the desktop when asked
// (install/game_shortcut.h), and reading one back (the tests).
#pragma once
#ifdef _WIN32
#include <filesystem>
#include <optional>
#include <string>

namespace platform
{
    // The running program's own file (GetModuleFileNameW): absolute; empty
    // if Windows can't say. Not argv[0], which is whatever the command line
    // said (a bare "SpeedBreaker.exe" typed in its folder).
    std::filesystem::path ProgramFile();

    struct Shortcut
    {
        std::filesystem::path target;       // the program it starts
        std::filesystem::path workingDir;   // the folder it starts in
        std::filesystem::path icon;         // the file its icon comes from (the first icon in it)
    };

    // Writes the shortcut `link` (a .lnk file), replacing one of that name.
    // "" when it's done; otherwise what failed (the call and its HRESULT),
    // for the log. COM is used on a thread of its own, so whatever the
    // caller's thread has set up (SDL's dialogs, nothing) doesn't matter.
    std::string WriteShortcut(const std::filesystem::path& link, const Shortcut& shortcut);

    // A .lnk file's target, working folder and icon, as stored (nothing is
    // resolved or searched for); nullopt if it can't be read as a shortcut.
    std::optional<Shortcut> ReadShortcut(const std::filesystem::path& link);
}
#endif
