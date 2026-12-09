// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Texture mods in <data>/mods/<key>: only the packs on SpeedBreaker's own
// built-in list (pack_list.h), downloaded only when the player presses
// Download. mods.cpp: sets on disk, mod state, texture files and the list's
// checks. download.cpp: the download. Details: README.md.
#pragma once
#include <mods/pack_list.h>
#include <user/settings.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mods
{
    // Version file of the installed set, written last.
    inline constexpr const char kVersionFile[] = "VERSION";

    // A folder name the game accepts as a mod key.
    bool ValidKey(std::string_view key);
    // "<key>-v<N>", N is a number from 1 with no leading zeros: N, else 0.
    uint64_t TagVersion(std::string_view key, std::string_view tag);

    // Text of a VERSION file: the tag, with whitespace around it trimmed. Gives
    // its N for `key`, or 0 (missing, empty or a tag of some other key).
    uint64_t ParseVersionFile(std::string_view text, std::string_view key);
    std::string VersionFileText(std::string_view tag);  // "hd_hud-v1\n"

    // The listed N is offered as an update when it's newer than both the
    // installed set and the one waiting to be swapped in (0 = none).
    inline bool UpdateOffered(uint64_t listed, uint64_t installed, uint64_t pending)
    {
        return listed > installed && listed > pending;
    }

    // Mod state, the way the Settings rows show it.
    enum class Status : uint8_t
    {
        Missing,          // no textures in mods/<key> and nothing waiting
        Installed,        // installed (version 0: no VERSION), nothing newer
        Pending,          // a newer set waits in mods_update/<key> for next start
        UpdateAvailable,  // the list has one newer than both
    };
    // `files`: mods/<key> has textures; `pending`: N of the waiting set (0: none).
    inline Status Classify(bool files, uint64_t installed, uint64_t pending,
        uint64_t listed)
    {
        if (!files && !pending)
            return Status::Missing;
        if (UpdateOffered(listed, installed, pending))
            return Status::UpdateAvailable;
        return pending > installed ? Status::Pending : Status::Installed;
    }

    // --- Sets on disk ---

    // <data>/mods and <data>/mods_update.
    std::filesystem::path ModsFolder(const std::filesystem::path& data);
    std::filesystem::path UpdateFolder(const std::filesystem::path& data);

    // N from a VERSION file for `key` (0: missing, unreadable or another key).
    uint64_t ReadVersion(const std::filesystem::path& file, std::string_view key);
    uint64_t InstalledVersion(const std::filesystem::path& data, std::string_view key);
    uint64_t PendingVersion(const std::filesystem::path& data, std::string_view key);

    // Any texture file under `dir` (.dds, .dds.zst,
    // .dds.sblink, same as ForEachTexture takes).
    bool HasTextures(const std::filesystem::path& dir);

    // Moves mods_update/<key> over mods/<key>: the installed set goes to
    // mods/_<key> until the new one is in, and back if it can't get in.
    // Returns false and why (mods_update/<key> is kept).
    bool MoveSet(const std::filesystem::path& data, std::string_view key,
        std::string& error);

    enum class Placed : uint8_t { Installed, Pending, Failed };
    // An unpacked set (VERSION already written): moved in now if mods/<key>
    // has no textures, otherwise left for the next start.
    Placed PlaceSet(const std::filesystem::path& data, std::string_view key,
        std::string& error);

    // On start, before mods are indexed: moves newer waiting sets in, drops
    // the rest, notes which mods have textures. Returns the keys moved in.
    std::vector<std::string> ApplyPendingAtBoot(const std::filesystem::path& data);
    // mods/<key> had textures when ApplyPendingAtBoot ran.
    bool PresentAtBoot(std::string_view key);

    // Removes mods_update/ if there's nothing left in it.
    void RemoveUpdateFolderIfEmpty(const std::filesystem::path& data);

    // --- Mod state ---

    struct Mod
    {
        const char* key;        // the folder in mods/
        settings::Id setting;   // its row in Settings
    };
    inline constexpr Mod kMods[] = {
        { "hd_hud", settings::Id::HdHudMod },
        { "button_packs", settings::Id::GamepadPrompts },
    };
    const Mod* FindMod(std::string_view key);
    const Mod* FindMod(settings::Id setting);
    // The mod's pack on the list for this platform, or null.
    const packs::Pack* PackOf(const Mod& mod);
    // The Settings row of `setting` is offered: it isn't a mod's, or its
    // mod's pack is on the list for this platform. A mod whose pack isn't
    // has no row: nothing to download, nothing it would load.
    bool RowOffered(settings::Id setting);
    // Any mod has a pack on the list for this platform (the Mods page shows).
    bool Available();

    struct State
    {
        Status status = Status::Missing;
        uint64_t installed = 0;  // N of mods/<key> (0: none, or no VERSION)
        uint64_t pending = 0;    // N of the waiting set (0: none)
        uint64_t available = 0;  // N on the list (0: not listed for this platform)
    };

    // On start, before mods are indexed: ApplyPendingAtBoot, then the state of
    // each mod. `data` is the folder used for the rest of the session.
    void StartSession(const std::filesystem::path& data);
    // Re-reads mods/<key> and mods_update/<key> (after a download).
    void Refresh(const std::filesystem::path& data, std::string_view key);
    State GetState(std::string_view key);

    // --- Texture files (.dds, .dds.zst, .dds.sblink; README.md) ---

    // mods/<key> as set by StartSession.
    std::filesystem::path Folder(std::string_view key);

    void ToUpper(std::string& s);
    // Extension of `p` is `ext` (in uppercase: ".DDS"), any case.
    bool HasExtension(const std::filesystem::path& p, std::string_view ext);

    // Rank among the forms of one texture: plain beats .zst, .zst beats a link.
    enum class Form : uint8_t { Link, Zst, Plain };
    struct TextureFile
    {
        std::filesystem::path path;  // for a link, its target
        Form form;
        // The list's SHA-256 of the file at `path` (hex); null with
        // NFSMW_MODS_UNLISTED (then nothing checks its bytes).
        const char* sha256 = nullptr;
    };

    // --- The list's checks (pack_list.h) ---

    // A file of the pack in `packFolder` (mods/<key>) may be opened: it's on
    // the list with this size, or NFSMW_MODS_UNLISTED is set. `sha256`: the
    // listed hash to check its bytes against (null: not checked).
    bool MayOpen(const std::filesystem::path& packFolder, const std::filesystem::path& path,
        const char*& sha256);
    // The bytes of a file match the listed SHA-256 (`sha256` null: true). The
    // first mismatch of a file is logged.
    bool BytesMatch(const std::filesystem::path& path, const void* data, size_t size,
        const char* sha256);
    // Files the checks turned away this session (the Mods page, the log).
    uint64_t RefusedFiles();

    // Calls add(file found, TEXTURE NAME, TextureFile)
    // for every texture file under `dir` (skips its top level `_` folders)
    // that MayOpen lets in (the others are counted and logged once);
    // links resolve under `root` (bad ones get logged and skipped).
    using AddTextureFn =
        std::function<void(const std::filesystem::path&, std::string, TextureFile)>;
    void ForEachTexture(const std::filesystem::path& root,
        const std::filesystem::path& dir, const AddTextureFn& add);

    // Into an index by key: the better form wins.
    template <typename Map, typename Key>
    void AddTexture(Map& index, Key key, TextureFile file)
    {
        auto [it, added] = index.try_emplace(key, file);
        if (!added && file.form > it->second.form)
            it->second = std::move(file);
    }

    // --- Downloads (download.cpp) ---

    // Settings > Mods, row of the mod: opens its download dialog. Nothing
    // goes online until its Download button.
    void OpenDownloadDialog(std::string_view key);
}
