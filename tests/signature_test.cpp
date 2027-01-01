// Tests for update/signature.h: signatures others made (RFC 8032's example,
// OpenSSL's), and that a single changed bit anywhere is refused. From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/signature_test.cpp runtime/update/signature.cpp
//     runtime/thirdparty/monocypher/*.c -o build/signature_test   (the .c files as C: cc -c)
#include <update/signature.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C"
{
#include <thirdparty/monocypher/monocypher-ed25519.h>
}

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; \
    printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace update;

static PublicKey Key(const char* hex)
{
    PublicKey k{};
    for (size_t i = 0; i < k.size(); i++)
        k[i] = uint8_t(std::strtoul(std::string(hex + 2 * i, 2).c_str(), nullptr, 16));
    return k;
}

static std::string Hex(const uint8_t* bytes, size_t size)
{
    std::string out;
    for (size_t i = 0; i < size; i++)
    {
        char two[3];
        std::snprintf(two, sizeof(two), "%02x", bytes[i]);
        out += two;
    }
    return out;
}

int main()
{
    // RFC 8032, 7.1, TEST 2: one byte, 0x72.
    const PublicKey rfc = Key("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c");
    const std::string rfcSig = "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
                               "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00";
    CHECK(Signed("\x72", rfcSig, { &rfc, 1 }), "RFC 8032's example");
    // OpenSSL 4.1.1: openssl pkeyutl -sign -rawin, a throwaway key.
    const PublicKey ssl = Key("1cd124449b0043acbcafa896def84bb6f987bf5368596ee37d6bbd351ee6a481");
    const std::string sslSig = "a0bc5ff70be14ad6b87cb8c8e086c53a653b9f8a3b5471321e1f059a471c5d04"
                               "eec8179f769977d63712187050c7996b61f2d8700354e60631d7a3034dca4405";
    const std::string text = "SpeedBreaker update list";
    CHECK(Signed(text, sslSig, { &ssl, 1 }), "OpenSSL's");
    CHECK(Signed(text, sslSig + "\n", { &ssl, 1 }) && Signed(text, sslSig + "\r\n", { &ssl, 1 }), "a line's end after it");
    std::string upper = sslSig;
    for (char& c : upper)
        c = char(std::toupper(c));
    CHECK(Signed(text, upper, { &ssl, 1 }), "capitals");

    // Either key, in either place; the wrong key, none.
    const PublicKey both[] = { rfc, ssl }, turned[] = { ssl, rfc };
    CHECK(Signed(text, sslSig, both) && Signed(text, sslSig, turned) && Signed("\x72", rfcSig, both), "one of two keys");
    CHECK(!Signed(text, sslSig, { &rfc, 1 }), "another key");
    CHECK(!Signed(text, sslSig, {}), "no key");

    // Every bit of the text, of the signature and of the key counts.
    int taken = 0;
    for (size_t i = 0; i < text.size() * 8; i++)
    {
        std::string t = text;
        t[i / 8] = char(t[i / 8] ^ (1 << (i % 8)));
        taken += Signed(t, sslSig, { &ssl, 1 });
    }
    for (size_t i = 0; i < 64 * 8; i++)
    {
        std::string s = sslSig;
        const size_t digit = i / 4;
        const int v = s[digit] <= '9' ? s[digit] - '0' : s[digit] - 'a' + 10;
        s[digit] = "0123456789abcdef"[v ^ (1 << (i % 4))];
        taken += Signed(text, s, { &ssl, 1 });
    }
    for (size_t i = 0; i < 32 * 8; i++)
    {
        PublicKey k = ssl;
        k[i / 8] ^= uint8_t(1 << (i % 8));
        taken += Signed(text, sslSig, { &k, 1 });
    }
    CHECK(taken == 0, "%d changed ones were taken", taken);
    // Not signatures.
    for (const std::string& bad : { std::string(), std::string("\n"), sslSig.substr(2), sslSig + "00", sslSig.substr(0, 127) + "g", " " + sslSig, sslSig + " ", sslSig + "\n\nx", std::string(128, '0') })
        CHECK(!Signed(text, bad, { &ssl, 1 }), "\"%s\"", bad.c_str());
    CHECK(!Signed(text + "\n", sslSig, { &ssl, 1 }) && !Signed(text.substr(1), sslSig, { &ssl, 1 }) && !Signed("", sslSig, { &ssl, 1 }), "longer, shorter, empty");
    // An all-zero key (the array's filler in signature.cpp) must sign for nothing.
    // (It would: a point of order four takes a zero signature for one text in four.)
    const PublicKey zero{};
    for (int i = 0; i < 32; i++)
        CHECK(!Signed(text + std::to_string(i), std::string(128, '0'), { &zero, 1 }), "a zero key, a zero signature");

    // Lists of every length around the hash's blocks, signed here.
    uint8_t seed[32] = { 1, 2, 3 }, secret[64], sig[64];
    PublicKey own;
    crypto_ed25519_key_pair(secret, own.data(), seed);
    for (size_t size = 1; size < 1200; size += size < 300 ? 1 : 97)
    {
        const std::string list(size, 'x');
        crypto_ed25519_sign(sig, secret, reinterpret_cast<const uint8_t*>(list.data()), list.size());
        CHECK(Signed(list, Hex(sig, 64), { &own, 1 }) && !Signed(list + "x", Hex(sig, 64), { &own, 1 }), "%zu bytes", size);
    }

    // What is built in: at most the two, no test key, neither of them zero or the same.
#ifdef SB_UPDATE_TEST_KEY
    CHECK(TestKeyBuild() && UpdateKeys().size() == 1, "a test build");
#else
    const auto keys = UpdateKeys();
    CHECK(!TestKeyBuild() && (keys.empty() || keys.size() == 2), "%zu keys built in", keys.size());
    for (const PublicKey& k : keys)
        CHECK(k != zero && k != rfc && k != ssl && k != own, "a key that isn't the owner's");
    CHECK(keys.size() < 2 || keys[0] != keys[1], "the same key twice");
    printf("%zu keys built in\n", keys.size());
#endif
    printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures != 0;
}
