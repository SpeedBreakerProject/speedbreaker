// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The swap: a downloaded version's files take the place of this one's, in
// the folder the game runs from (SteamOS, Linux, Windows; a Mac's app is one
// folder that changes places in a single step: platform/apple/update_app.mm).
//
// Everything happens in <folder>/.update, on the same drive, so that each
// step is a rename:
//   incoming/   the new version's files, unpacked and checked
//   ready       which version that is; from here on a restart is offered
//   swap        the plan, written when the player presses Restart Now: from
//               here on the swap is decided, and whoever starts next
//               finishes it
//   outgoing/   the old version's files, as they are replaced
//   previous/   the version before, kept for Go Back, with its plan `back`
//   trial       how often the new version was started without getting as far
//               as its picture (two: the old one comes back by itself); it
//               stays until that is done, so a way back that is cut off or
//               can't be carried out is tried again
//
// Who finishes: on SteamOS and Linux the launcher, before it starts the game
// (scripts/steamos/bundle/speedbreaker.sh, finish_swap, the same steps in the
// same order: tests/launcher_swap_test.sh); on Windows the new exe as a
// helper, once the old one has ended, or a start that finds it unfinished.
//
// Every step can be repeated: what is done is read from which files are
// where, never from a counter, so a power cut at any point is finished by
// the next start. Only names in the two versions' SHA256SUMS are moved;
// everything else in the folder is the player's (data/, cache/,
// portable.txt, an installed game, disc images, logs); a new version that
// brings a name the player already uses isn't installed (InTheWay). lib/ and
// licenses/ are the program's, whole: what someone adds inside them goes with
// the old version.
//
// A player can also update by hand, over this folder, while something of an
// update waits in it. So whatever is left is held against the version that
// runs (Tidy): a plan, a trial or a kept version of another one is dropped.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace update::swap
{
    inline constexpr const char kFolder[] = ".update";

    struct Entry
    {
        enum class Kind : uint8_t
        {
            File,    // the new one replaces the old one in one step
            Folder,  // the old one moves out, the new one moves in
            Gone,    // only the old version has it: moves out
        };
        Kind kind = Kind::File;
        std::string name;  // at the top of the folder: "lib", "README.md"
        bool operator==(const Entry&) const = default;
    };

    struct Plan
    {
        std::string from, to;  // release tags: "v0.2.12", "v0.2.13-windows-beta.16"
        // The version that leaves is kept for Go Back (an update), or not
        // (going back: the newer one can be downloaded again).
        bool keep = true;
        std::vector<Entry> entries;  // in this order
        bool operator==(const Plan&) const = default;
    };

    // A name the swap may move: a plain file name (letters, digits, '.',
    // '_', '-', not starting with '.') that isn't one of the player's.
    bool EntryName(std::string_view name);

    // The plan as a text of lines (the launcher reads it too):
    //   speedbreaker-swap 1 / from <tag> / to <tag> / keep|drop /
    //   dir <name> | file <name> | gone <name> ... / end
    std::string Format(const Plan& plan);
    bool Parse(std::string_view text, Plan& out, std::string& error);

    // --- SHA256SUMS ---
    struct Sum
    {
        std::string sha256;  // lower-case hex
        std::string path;    // "lib/SpeedBreaker"
    };
    // Strict: every line a checksum, two spaces (or " *") and a relative path
    // of plain names, none twice, at least one.
    bool ParseSums(std::string_view text, std::vector<Sum>& out, std::string& error);

    // What changes places, from both versions' lists. `program` is the file
    // a player starts (speedbreaker.sh, SpeedBreaker.exe): first in the plan
    // or last. `back` is the way back.
    bool MakePlans(const std::string& from, const std::string& to, const std::vector<Sum>& oldSums,
        const std::vector<Sum>& newSums, std::string_view program, bool programFirst,
        Plan& forward, Plan& back, std::string& error);

    // A name the plan brings that the old version's list doesn't have, and
    // that is in the folder all the same: the player's ("" none).
    std::string InTheWay(const std::filesystem::path& root, const Plan& forward, const std::vector<Sum>& oldSums);

    // Every file below `folder` against its list: each there with its
    // checksum, nothing else there, no links. "" when right, else what isn't.
    std::string CheckTree(const std::filesystem::path& folder, const std::vector<Sum>& sums);

    // --- On disk; `root` is the folder the game runs from ---

    // The player pressed Restart Now: the plans are written, the swap is
    // decided. False (nothing decided) with `error`.
    bool Begin(const std::filesystem::path& root, const Plan& forward, const Plan& back, std::string& error);
    // Go Back: the kept version becomes the incoming one.
    bool BeginGoBack(const std::filesystem::path& root, std::string& error);

    enum class Outcome : uint8_t
    {
        Nothing,  // no swap was decided
        Done,
        Failed,   // `detail`; the next start tries again, the game starts as it is
    };
    struct Finished
    {
        Outcome outcome = Outcome::Nothing;
        Plan plan;
        std::string detail;
    };
    // Carries a decided swap out, from wherever it stands. `cut` (tests):
    // called after each change on disk; true stops there, as a power cut would.
    Finished Finish(const std::filesystem::path& root, const std::function<bool()>& cut = {});
    // A swap was decided and isn't finished: incoming/ and outgoing/ are its.
    bool Pending(const std::filesystem::path& root);
    // A decided swap of which nothing has happened yet is called off: the
    // download stays ready (going back: the version before stays kept).
    // False when something has (Finish it then). `tried`: it couldn't be
    // carried out just now, so a version that doesn't start isn't taken back
    // at its very next start again, but at the one after.
    bool CallOff(const std::filesystem::path& root, bool tried = false);

    // At a start, before the rest: `running` is the tag of the version that
    // starts. Drops what belongs to another version (the player updated by
    // hand meanwhile), and puts a way back that was cut off between its two
    // steps right. What it did, for the log ("" nothing).
    std::string Tidy(const std::filesystem::path& root, const std::string& running);

    // The kept version's tag ("" none, or kept from another version than
    // `running`, or a swap is under way).
    std::string PreviousTag(const std::filesystem::path& root, const std::string& running);

    // At a start: counts the start of a version that hasn't shown its picture
    // yet. True: it was started twice without, so the way back was decided
    // (Finish carries it out), and `failed` is its tag.
    bool CountTrial(const std::filesystem::path& root, std::string& failed);
    // The new version works: its picture is up.
    void EndTrial(const std::filesystem::path& root);
    // The version that was taken back by itself, once ("" none): told to the
    // player, and then forgotten.
    std::string TakeRolledBack(const std::filesystem::path& root);
}
