// download/inflate.h against Python's zlib: reads the cases inflate_test.py
// wrote (streams zlib made at every level, and the same with bytes changed,
// cut off or added, with zlib's own verdict on each), or unpacks a zip:
//   inflate_test <cases>           inflate_test <zip> <root> <new folder>
#include <download/inflate.h>
#include <download/unpack.h>
#include <install/sha256.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

int main(int argc, char** argv)
{
    if (argc == 4)
    {
        download::ZipArchive zip;
        if (download::ZipCheck c = download::OpenZip(argv[1], argv[2], zip); c.error == download::ZipError::None)
        {
            printf("FAIL: a deflated zip was taken without being asked\n");
            return 1;
        }
        download::ZipCheck c = download::OpenZip(argv[1], argv[2], zip, true);
        if (c.error != download::ZipError::None)
        {
            printf("FAIL: %s\n", c.detail.c_str());
            return 1;
        }
        const auto start = std::chrono::steady_clock::now();
        download::Extracted x = download::ExtractZip(zip, argv[3], {}, {});
        printf("%llu files, %llu bytes, %.2f s, %s %s\n", (unsigned long long)zip.contents.files, (unsigned long long)zip.contents.unpackedSize,
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), x.result == download::Extract::Ok ? "ok" : "FAILED", x.detail.c_str());
        return x.result != download::Extract::Ok;
    }
    std::ifstream f(argc == 2 ? argv[1] : "", std::ios::binary);
    const std::string all{ std::istreambuf_iterator<char>(f), {} };
    size_t at = 0, cases = 0, good = 0, failures = 0;
    auto number = [&](int bytes) {
        uint64_t v = 0;
        for (int i = 0; i < bytes; i++)
            v |= uint64_t(uint8_t(all[at++])) << (8 * i);
        return v;
    };
    while (all.size() - at >= 45)  // packed size, size, zlib's verdict, SHA-256
    {
        const uint64_t packed = number(4), size = number(8), ok = number(1);
        const std::string want = all.substr(at, 32);
        at += 32;
        install::Sha256 hash;
        uint64_t total = 0;
        std::string error;
        const bool got = download::Inflate(std::string_view(all).substr(at, packed), size,
            [&](const char* p, size_t n) { hash.Update(p, n); total += n; return true; }, error);
        at += packed;
        const install::Sha256Digest digest = hash.Finish();
        const bool same = got && total == size && std::memcmp(digest.data(), want.data(), 32) == 0;
        if (got != bool(ok) || (ok && !same) || (!got && error.empty()) || total > size)
        {
            if (failures++ < 10)
                printf("  FAIL case %zu: zlib %s, here %s (%s), %llu of %llu bytes\n", cases, ok ? "takes it" : "refuses it", got ? "taken" : "refused",
                    error.c_str(), (unsigned long long)total, (unsigned long long)size);
        }
        cases++;
        good += ok;
    }
    // A full disk stops it.
    std::string error;
    if (download::Inflate(std::string("\x01\x01\x00\xfe\xff" "A", 6), 1, [](const char*, size_t) { return false; }, error) || error != "couldn't write")
        failures++;
    printf("%zu streams (%zu good ones), %zu failures\n", cases, good, failures);
    return failures || cases < 1000 || at != all.size();
}
