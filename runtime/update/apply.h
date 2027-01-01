// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Update Now: from the press to the new version running (macOS, SteamOS and
// other Linux, Windows; an iPhone's and Android's app can't replace itself).
//
//   1. Download (UpdateTask, a job of download/download.h): the release's
//      update list and its signature (signature.h), the file the list names
//      for this device (update_list.h), its size and SHA-256.
//   2. Prepare, still on the job's thread: unpacked beside the program
//      (swap.h's folder), every file checked against the release's own
//      SHA256SUMS (a Mac's app: its code signature), and the new version
//      started once with --version, which shows that it runs here at all.
//      Nothing of the running version has been touched so far.
//   3. The player's Restart Now: the swap is decided (swap.h), the game
//      quits as it always does, and RestartIfAsked hands over:
//        Linux     becomes the launcher (exec: to Steam still the same game),
//                  which swaps the files before it starts the game
//        Windows   starts the new exe as a helper (--finish-update), which
//                  waits for this one to end, swaps, and starts the game
//        macOS     the two apps change places in one step, then `open`
//   4. AtStart, in the new version: finishes what was cut off, counts starts
//      that never showed a picture (two: the version before comes back), and
//      tells the player what happened.
#pragma once

#include "check.h"

#include <download/download.h>

#include <filesystem>
#include <string>

namespace update::apply
{
    // "SpeedBreaker v0.2.13 (f4ee078)": what --version prints, and what the
    // new version is asked before it is installed.
    std::string VersionLine();

    // Whether this build and platform install updates at all (the keys are
    // built in; not a phone).
    bool Supported();
    // Why this copy can't replace itself where it is, one line for the
    // player; "" if it can. Main thread.
    const std::string& Blocked();

    // The download of `result`'s release (Available, NoUpdateNow::None).
    download::Task UpdateTask(const Result& result);

    // The version that is downloaded and waits for a restart, as the player
    // reads it ("v0.2.13"), or "". Any thread.
    std::string ReadyLabel();
    std::string ReadyTag();
    // The version before, kept for Go Back, or "". Any thread.
    std::string PreviousLabel();

    // Main thread, on the press: decides the swap. False with a line for the
    // player, and nothing changed. The caller then quits the game.
    bool RestartToUpdate(std::string& message);
    bool RestartToGoBack(std::string& message);
    // The last thing before the process ends, after a clean shutdown: hands
    // over if one of the two was pressed (Linux: doesn't return then).
    // `argv`: what the game was started with.
    void RestartIfAsked(int argc, char** argv);

    // --after-update <pid>: waits (a few seconds at most) until the process
    // that made way has ended. AtStart does too; a game that lets only one
    // copy run per data folder asks for it before it claims the folder.
    void WaitForOldCopy(int argc, char** argv);

    // Early in main, once the log is open. Takes --after-update [<pid>] off
    // the arguments. True: this process must end now (the version before is
    // taking over).
    bool AtStart(int& argc, char**& argv);
    // What AtStart has to tell the player, once ("": nothing).
    std::string TakeNote();
    // Every UI frame: after a few seconds of them the new version counts as
    // working.
    void NoteFrame();

#ifdef _WIN32
    // The helper: SpeedBreaker.exe --finish-update <pid> [<the game's arguments>...]
    // from .update\\incoming. Its exit code.
    int FinishUpdate(int argc, char** argv);
#endif
}
