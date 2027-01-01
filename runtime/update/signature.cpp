// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#include "signature.h"

#include <cstddef>
#include <iterator>

extern "C"
{
#include <thirdparty/monocypher/monocypher-ed25519.h>
}

namespace update
{
    namespace
    {
        constexpr int Digit(char c)
        {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        }

        template <size_t N>
        constexpr bool FromHex(std::string_view hex, std::array<uint8_t, N>& out)
        {
            if (hex.size() != 2 * N)
                return false;
            for (size_t i = 0; i < N; i++)
            {
                const int high = Digit(hex[2 * i]), low = Digit(hex[2 * i + 1]);
                if (high < 0 || low < 0)
                    return false;
                out[i] = uint8_t(high << 4 | low);
            }
            return true;
        }

        // Anything but 64 hex digits stops the build.
        consteval PublicKey Key(std::string_view hex)
        {
            PublicKey key{};
            if (!FromHex(hex, key) || key == PublicKey{})
                throw "not a public key";
            return key;
        }

#ifdef SB_UPDATE_TEST_KEY
        constexpr PublicKey kKeys[] = { Key(SB_UPDATE_TEST_KEY) };
        constexpr size_t kCount = 1;
#else
        constexpr PublicKey kKeys[] = {
#define SB_UPDATE_KEY(hex) Key(hex),
#include "keys.inc"
#undef SB_UPDATE_KEY
            PublicKey{},  // (an array can't be empty)
        };
        constexpr size_t kCount = std::size(kKeys) - 1;
#endif
    }

    std::span<const PublicKey> UpdateKeys()
    {
        return { kKeys, kCount };
    }

    bool TestKeyBuild()
    {
#ifdef SB_UPDATE_TEST_KEY
        return true;
#else
        return false;
#endif
    }

    bool Signed(std::string_view list, std::string_view signature, std::span<const PublicKey> keys)
    {
        while (!signature.empty() && (signature.back() == '\n' || signature.back() == '\r'))
            signature.remove_suffix(1);
        std::array<uint8_t, 64> s;
        if (list.empty() || !FromHex(signature, s))
            return false;
        for (const PublicKey& key : keys)
            // (A zero key is a point of order four: it takes forged signatures.)
            if (key != PublicKey{} && crypto_ed25519_check(s.data(), key.data(), reinterpret_cast<const uint8_t*>(list.data()), list.size()) == 0)
                return true;
        return false;
    }
}
