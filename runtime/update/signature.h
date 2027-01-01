// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The update list's signature (<prefix>-update.json.sig): Ed25519 (RFC 8032)
// over the list's exact bytes, as 128 hex digits. The private key is the
// project owner's alone, under a password, never on GitHub and never on a
// build machine's disk unlocked; the public ones are built in
// (update/keys.inc). Whoever gets hold of the GitHub account can put files
// there, but none that Update Now would install.
//
// Two keys are trusted: the one in use and a spare that is kept offline, so
// that a lost key doesn't cut installed games off from updates.
// Checked with Monocypher (thirdparty/monocypher): tests/signature_test.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace update
{
    using PublicKey = std::array<uint8_t, 32>;

    // The keys built in. Empty: this build installs no updates (it shows the
    // download page, as before there was an Update Now).
    std::span<const PublicKey> UpdateKeys();
    // A build for tests trusts its own key only (-DSB_UPDATE_TEST_KEY=<hex>):
    // never published (scripts/release/make_update_list.py looks for it).
    bool TestKeyBuild();

    // `signature` is the .sig file's text. True only if one of `keys` made it
    // over exactly these bytes.
    bool Signed(std::string_view list, std::string_view signature, std::span<const PublicKey> keys);
}
