// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The update list: one small file in every release (<prefix>-update.json,
// made by scripts/release/make_update_list.py) that says which files the
// release has, with their sizes and SHA-256. It is signed with a key that is
// never on GitHub (<prefix>-update.json.sig; update/signature.h), and Update
// Now trusts nothing else: a file is installed only if a signed list names it
// for this game, this device and a version newer than the running one.
// Only logic here, no I/O: tests/update_list_test.cpp.
#pragma once
#include "check.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace update
{
    // A list is about 1 KB.
    inline constexpr size_t kMaxListBytes = 64 << 10;

    struct ListedFile
    {
        std::string name;      // "SpeedBreaker-macos.dmg"
        std::string platform;  // "macos", "steamos", "windows", "ios", "android"
        std::string arch;      // "arm64", "x86_64"
        std::string sha256;    // lower-case hex
        uint64_t size = 0;
        uint64_t unpacked = 0;  // its files' sizes together, once unpacked
        std::string minOs;      // "15.0": the oldest system it runs on ("" any)
    };

    struct UpdateList
    {
        std::string game;  // "mw", "carbon"
        std::string repo;  // SB_GITHUB_REPO
        std::string tag;   // "v0.2.13", "v0.2.13-windows-beta.16"
        std::string version, commit;
        std::vector<ListedFile> files;
    };

    // Strict: format 1, every member there once with the right type (min_os
    // may be missing), no file twice. Members this version doesn't know are
    // skipped, so a later list can say more.
    bool ParseUpdateList(std::string_view json, UpdateList& out, std::string& error);

    // The file `running` updates itself with from the release tagged `tag`
    // (the one the check found), or null with `error`: the list must be this
    // game's and that release's, and its version newer than the running one.
    const ListedFile* FileFor(const UpdateList& list, const Running& running, std::string_view tag, std::string& error);

    // "15.0" <= "26.1" ("" is older than everything); numbers, not text.
    bool OsAtLeast(std::string_view have, std::string_view need);

    std::string SignatureName(const Device& device);  // "<prefix>-update.json.sig"
    // Where a release's file is, `base` being "https://github.com/" or a
    // test's stand-in: <base><repo>/releases/download/<tag>/<name>.
    std::string ReleaseFileUrl(std::string_view base, std::string_view tag, std::string_view name);
}
