// Tests for install::OpenDiscImage (install/disc_source.h): a disc image read
// through a descriptor that is already open, as Android's file picker hands
// one over (platform/android.h's OpenDocument); here the descriptor of a
// plain file. The same listing and the same bytes as OpenDiscSource gives for
// the image's path, with the shown name in Path() and in every message; data
// past 4 GB (64-bit offsets, pread); the descriptor closed with the source and
// its last reader, and on every failure; a pipe (a cloud drive's stream)
// refused, saying why; an install through the descriptor, one whose image is
// deleted while it is open (it still reads), and one whose image is cut short
// after the check (ReadError, nothing left behind). And the free-space check's
// words (Android's own there, the old ones elsewhere). In the game the function
// is Android's only: this test builds it with SB_DISC_FD_TEST.
// From the repo root:
//   clang++ -std=c++20 -O2 -DSB_DISC_FD_TEST -Iruntime tests/disc_fd_test.cpp runtime/install/{placement,installer,locate,manifest,result,disc_source,sha256}.cpp runtime/user/portable.cpp runtime/platform/posix/file_io.cpp -o build/disc_fd_test
//   (on macOS add -framework CoreFoundation)
//   build/disc_fd_test [folder]
// No game files: the stand-in images are sparse files (about 5.3 GB each as
// listed, a few MB on disk) in a scratch folder under [folder].
#include <install/disc_source.h>
#include <install/installer.h>
#include <install/sha256.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#ifndef SB_DISC_FD_TEST
#error "build with -DSB_DISC_FD_TEST (install::OpenDiscImage is Android's only otherwise)"
#endif

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace fs = std::filesystem;
using namespace install;

namespace
{
    constexpr uint64_t kSector = 2048;
    // NFS/ZZDATA.BIN's sector: 5 GiB into the partition, past any 32-bit offset.
    constexpr uint32_t kBigSector = 0x280000;
    // Over one 4 MB chunk of the installer's and of HashFile's, and not a whole number of sectors.
    constexpr uint32_t kBigSize = (5u << 20) + 123;
    constexpr uint32_t kSmallSize = 5000;

    std::string Le16(uint16_t v) { return { char(v), char(v >> 8) }; }
    std::string Le32(uint32_t v) { return { char(v), char(v >> 8), char(v >> 16), char(v >> 24) }; }

    // A file's bytes, different at every offset (and from file to file).
    std::string Pattern(size_t size, uint32_t seed)
    {
        std::string data(size, '\0');
        uint32_t x = seed * 2654435761u + 1;
        for (size_t i = 0; i < size; i++)
        {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            data[i] = char(x >> 24);
        }
        return data;
    }

    struct Entry
    {
        std::string name;
        uint32_t sector, size;
        bool directory;
    };

    // An XDVDFS directory table: each entry's right sibling is the next one
    // (a tree that is a list), entries 4-byte aligned, 0xFF to the sector's end.
    std::string Table(const std::vector<Entry>& entries)
    {
        std::string table;
        for (size_t i = 0; i < entries.size(); i++)
        {
            const Entry& e = entries[i];
            size_t next = (table.size() + 14 + e.name.size() + 3) & ~size_t(3);
            uint16_t right = i + 1 < entries.size() ? uint16_t(next / 4) : 0;
            table += Le16(0) + Le16(right) + Le32(e.sector) + Le32(e.size) + char(e.directory ? 0x10 : 0x80)
                + char(e.name.size()) + e.name;
            table.resize(next, '\xFF');
        }
        table.resize(kSector, '\xFF');
        return table;
    }

    struct Disc
    {
        std::string xex = "stand-in default.xex of the descriptor test";
        std::string movies = Pattern(kSmallSize, 2);
        std::string big = Pattern(kBigSize, 3);
        std::string xexHash, moviesHash, bigHash;
        std::vector<ManifestFile> files;
        Manifest manifest{};

        Disc()
        {
            xexHash = ToHex(Sha256Of(xex.data(), xex.size()));
            moviesHash = ToHex(Sha256Of(movies.data(), movies.size()));
            bigHash = ToHex(Sha256Of(big.data(), big.size()));
            files = { { "default.xex", xex.size(), xexHash }, { "NFS/MOVIES.BIN", movies.size(), moviesHash },
                { "NFS/ZZDATA.BIN", big.size(), bigHash } };
            manifest = Manifest{ "fd-test-1", 0x454107D9, files, xex.size() + movies.size() + big.size() };
        }

        // Where NFS/ZZDATA.BIN starts in an image whose partition is at `partition`.
        static uint64_t BigOffset(uint64_t partition) { return partition + uint64_t(kBigSector) * kSector; }

        // A sparse stand-in of the game's image, its XDVDFS partition at
        // `partition`: the volume descriptor in sector 32, the root directory
        // (default.xex, NFS/) in 33, default.xex in 34, NFS/ (MOVIES.BIN,
        // ZZDATA.BIN) in 35, MOVIES.BIN in 36, ZZDATA.BIN at kBigSector.
        // `cut`: bytes of ZZDATA.BIN the file keeps (all of it by default).
        void Write(const fs::path& file, uint64_t partition, uint64_t cut = UINT64_MAX) const
        {
            fs::create_directories(file.parent_path());
            {
                std::ofstream f(file, std::ios::binary | std::ios::trunc);
                auto at = [&](uint64_t sector, const std::string& data) {
                    f.seekp(std::streamoff(partition + sector * kSector));
                    f.write(data.data(), std::streamsize(data.size()));
                };
                at(32, "MICROSOFT*XBOX*MEDIA" + Le32(33) + Le32(uint32_t(kSector)));
                at(33, Table({ { "default.xex", 34, uint32_t(xex.size()), false }, { "NFS", 35, uint32_t(kSector), true } }));
                at(34, xex);
                at(35, Table({ { "MOVIES.BIN", 36, kSmallSize, false }, { "ZZDATA.BIN", kBigSector, kBigSize, false } }));
                at(36, movies);
                at(kBigSector, big.substr(0, size_t(std::min<uint64_t>(cut, big.size()))));
            }
            fs::resize_file(file, BigOffset(partition) + std::min<uint64_t>(cut, (big.size() + kSector - 1) / kSector * kSector));
        }
    };

    bool Closed(int fd)
    {
        errno = 0;
        return fcntl(fd, F_GETFD) == -1 && errno == EBADF;
    }

    int OpenRead(const fs::path& file)
    {
        int fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
        CHECK(fd >= 0, "open %s: %s", file.c_str(), strerror(errno));
        return fd;
    }

    // A file read whole through a reader, in pieces of `piece` bytes.
    std::string ReadAll(FileReader& reader, uint64_t size, size_t piece)
    {
        std::string data(size_t(size), '\0');
        std::string error;
        for (uint64_t at = 0; at < size; at += piece)
            if (!reader.Read(at, data.data() + at, size_t(std::min<uint64_t>(piece, size - at)), error))
            {
                printf("  read at %llu: %s\n", (unsigned long long)at, error.c_str());
                return {};
            }
        return data;
    }

    std::string FileText(const fs::path& file)
    {
        std::ifstream f(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    }
}

// The same image through its path and through a descriptor: the same files at
// the same offsets, the same bytes, past 4 GB too.
static void SameAsByPath(const fs::path& root, const Disc& disc, uint64_t partition)
{
    printf("partition at 0x%llx\n", (unsigned long long)partition);
    const fs::path image = root / (partition ? "xgd2.iso" : "plain.iso");
    disc.Write(image, partition);

    std::unique_ptr<DiscSource> byPath, byFd;
    Result p = OpenDiscSource(image, byPath);
    CHECK(p.Ok() && byPath, "by path: %s", p.message.c_str());
    const int fd = OpenRead(image);
    Result r = OpenDiscImage(fd, "picked disc.iso", byFd);
    CHECK(r.Ok() && byFd, "by descriptor: %s", r.message.c_str());
    if (!byPath || !byFd)
        return;
    CHECK(byFd->Kind() == SourceKind::Image && !byFd->Truncated(), "an image, whole");
    CHECK(byFd->Path() == "picked disc.iso", "shown as its name: %s", byFd->Path().c_str());
    CHECK(byPath->Path() == image, "by path: its path");
    CHECK(byFd->Files().size() == 3 && byPath->Files().size() == 3, "files: %zu and %zu", byFd->Files().size(), byPath->Files().size());
    for (size_t i = 0; i < std::min(byFd->Files().size(), byPath->Files().size()); i++)
    {
        const DiscFile &a = byFd->Files()[i], &b = byPath->Files()[i];
        CHECK(a.path == b.path && a.size == b.size && a.offset == b.offset, "%s at %llu (%llu bytes) / %s at %llu",
            a.path.c_str(), (unsigned long long)a.offset, (unsigned long long)a.size, b.path.c_str(), (unsigned long long)b.offset);
    }
    const DiscFile* big = byFd->Find("nfs/zzdata.bin");
    CHECK(big && big->offset == Disc::BigOffset(partition) && big->offset > 0xFFFFFFFFull && big->size == kBigSize,
        "ZZDATA.BIN past 4 GB: at %llu", big ? (unsigned long long)big->offset : 0ull);
    if (!big)
        return;

    // Read whole, in pieces that don't line up with sectors or chunks, and
    // a piece across the end refused.
    std::string error;
    std::unique_ptr<FileReader> a = byFd->Open(*big, error), b = byPath->Open(*byPath->Find("NFS/ZZDATA.BIN"), error);
    CHECK(a && b, "readers: %s", error.c_str());
    if (!a || !b)
        return;
    CHECK(ReadAll(*a, big->size, 1'000'003) == disc.big, "ZZDATA.BIN through the descriptor: the same bytes");
    CHECK(ReadAll(*b, big->size, 4 << 20) == disc.big, "ZZDATA.BIN through the path: the same bytes");
    char tail[200];
    CHECK(!a->Read(big->size - 100, tail, sizeof(tail), error) && error == "read past the end of the file",
        "past the file's end: refused (%s)", error.c_str());

    Sha256Digest d1{}, d2{};
    CHECK(HashFile(*byFd, *big, d1).Ok() && HashFile(*byPath, *big, d2).Ok() && ToHex(d1) == disc.bigHash && d1 == d2,
        "HashFile: %s", ToHex(d1).c_str());
    Result check = CheckSource(*byFd, disc.manifest);
    CHECK(check.Ok(), "CheckSource through the descriptor: %s", check.message.c_str());
    XexIdentity id;
    CHECK(IdentifyXex(*byFd, id).Ok() && ToHex(id.sha256) == disc.xexHash, "default.xex identified");

    // The descriptor is the source's and its readers': open while either
    // lives, closed with the last.
    byFd.reset();
    CHECK(!Closed(fd), "open while a reader lives");
    std::string again = ReadAll(*a, 4096, 4096);
    CHECK(again == disc.big.substr(0, 4096), "the reader reads after its source has gone");
    a.reset();
    CHECK(Closed(fd), "closed with the last reader");
}

// Whatever fails, the descriptor is closed, and the message names the file
// as shown.
static void Failures(const fs::path& root, const Disc& disc)
{
    printf("failures\n");
    std::unique_ptr<DiscSource> source;

    const fs::path zeros = root / "zeros.bin";
    {
        std::ofstream f(zeros, std::ios::binary);
    }
    fs::resize_file(zeros, 3 << 20);
    int fd = OpenRead(zeros);
    Result r = OpenDiscImage(fd, "Most Wanted.iso", source);
    CHECK(!source && r.error == Error::NotADiscImage && r.message.starts_with("Most Wanted.iso is not an Xbox 360 disc image. "),
        "zeros: %s", r.message.c_str());
    CHECK(Closed(fd), "zeros: the descriptor closed");

    // Cut inside ZZDATA.BIN (the usual way a copy goes wrong).
    const fs::path cut = root / "cut.iso";
    disc.Write(cut, 0, 1 << 20);
    fd = OpenRead(cut);
    r = OpenDiscImage(fd, "cut.iso", source);
    CHECK(!source && r.error == Error::TruncatedImage && r.message.starts_with("cut.iso is incomplete: it is ")
        && r.file == "NFS/ZZDATA.BIN", "cut: %s (%s)", r.message.c_str(), r.file.c_str());
    CHECK(Closed(fd), "cut: the descriptor closed");
    // Listed anyway when asked (as the disc image scan asks), still refused by CheckSource.
    fd = OpenRead(cut);
    OpenOptions listed;
    listed.allowTruncated = true;
    r = OpenDiscImage(fd, "cut.iso", source, listed);
    CHECK(source && source->Truncated() && r.error == Error::TruncatedImage, "cut, allowTruncated: listed");
    if (source)
        CHECK(CheckSource(*source, disc.manifest).error == Error::TruncatedImage, "cut: CheckSource refuses it");
    source.reset();
    CHECK(Closed(fd), "cut, allowTruncated: closed with the source");

    // A pipe: what a provider streaming the file (a cloud drive) may hand over.
    int pipeFds[2];
    CHECK(pipe(pipeFds) == 0, "pipe: %s", strerror(errno));
    r = OpenDiscImage(pipeFds[0], "Cloud copy.iso", source);
    CHECK(!source && r.error == Error::ReadError && r.file == "Cloud copy.iso" && r.message ==
        "Cloud copy.iso can't be read where it is: it comes as a stream, not as a file (a cloud drive may do that). Copy it "
        "onto this device first, into Downloads for example, and choose it there.", "pipe: %s", r.message.c_str());
    CHECK(Closed(pipeFds[0]), "pipe: its end closed");
    close(pipeFds[1]);

    r = OpenDiscImage(-1, "nothing.iso", source);
    CHECK(!source && r.error == Error::NotFound && r.message == "Cannot open nothing.iso.", "no descriptor: %s", r.message.c_str());
}

// Installs through a descriptor: whole; with the image deleted while open (a
// player deleting it in the Files app, or the picker's grant going: an open
// descriptor keeps reading); and with the image cut short after the check (a
// drive pulled out: ReadError, and nothing left at the destination).
static void Installs(const fs::path& root, const Disc& disc)
{
    printf("installs\n");
    auto installed = [&](const fs::path& dest) {
        return FileText(dest / "default.xex") == disc.xex && FileText(dest / "NFS/MOVIES.BIN") == disc.movies
            && FileText(dest / "NFS/ZZDATA.BIN") == disc.big && ReadInstallMarker(dest) == std::string("fd-test-1");
    };
    const fs::path image = root / "install.iso";
    disc.Write(image, 0);

    std::unique_ptr<DiscSource> source;
    int fd = OpenRead(image);
    Result r = OpenDiscImage(fd, "install.iso", source);
    CHECK(r.Ok() && source, "open: %s", r.message.c_str());
    if (source)
    {
        size_t reports = 0;
        r = Install(*source, root / "dest1" / "game", [&](const Progress&) { reports++; }, nullptr, disc.manifest);
        CHECK(r.Ok() && installed(root / "dest1" / "game") && reports > 3, "installed: %s (%zu reports)", r.message.c_str(), reports);
    }
    source.reset();
    CHECK(Closed(fd), "closed after the install");

    // Deleted while open: still reads to the end.
    const fs::path doomed = root / "deleted.iso";
    disc.Write(doomed, 0);
    fd = OpenRead(doomed);
    r = OpenDiscImage(fd, "deleted.iso", source);
    CHECK(r.Ok() && source, "open: %s", r.message.c_str());
    CHECK(unlink(doomed.c_str()) == 0, "unlink: %s", strerror(errno));
    if (source)
    {
        r = Install(*source, root / "dest2" / "game", {}, nullptr, disc.manifest);
        CHECK(r.Ok() && installed(root / "dest2" / "game"), "deleted while open: %s", r.message.c_str());
    }
    source.reset();
    CHECK(Closed(fd), "deleted.iso: closed");

    // Cut short after the check.
    const fs::path pulled = root / "pulled.iso";
    disc.Write(pulled, 0);
    fd = OpenRead(pulled);
    r = OpenDiscImage(fd, "pulled.iso", source);
    CHECK(r.Ok() && source && CheckSource(*source, disc.manifest).Ok(), "open and check: %s", r.message.c_str());
    CHECK(truncate(pulled.c_str(), off_t(Disc::BigOffset(0) + (1 << 20))) == 0, "truncate: %s", strerror(errno));
    if (source)
    {
        const fs::path dest = root / "dest3" / "game";
        r = Install(*source, dest, {}, nullptr, disc.manifest);
        CHECK(r.error == Error::ReadError && r.file == "NFS/ZZDATA.BIN" &&
            r.message.starts_with("Cannot read NFS/ZZDATA.BIN from the source: the data ends early"), "cut after the check: %s",
            r.message.c_str());
        std::error_code ec;
        CHECK(!fs::exists(dest, ec) && !fs::exists(root / "dest3" / "game.partial", ec), "nothing left behind");
    }
    source.reset();
    CHECK(Closed(fd), "pulled.iso: closed");
}

// The free-space check before any copying (the Confirm page's, and Install's
// own): Android's words (the app's storage is the only place; no folder named),
// everywhere else the words it had.
static void NotEnoughSpace(const fs::path& root)
{
    printf("not enough space\n");
    constexpr uint64_t kHuge = 1ull << 60;
    const ManifestFile huge[] = { { "default.xex", kHuge, "0000000000000000000000000000000000000000000000000000000000000000" } };
    const Manifest m{ "fd-test-huge", 0x454107D9, huge, kHuge };
    DestinationInfo info;
    Result r = CheckDestination(root / "space" / "game", &info, m);
    CHECK(r.error == Error::NotEnoughSpace && info.available != UINT64_MAX && info.available < info.required, "%s", r.message.c_str());
#ifdef __ANDROID__
    CHECK(r.message.starts_with("Not enough free space on this device: the game needs ") && r.message.ends_with(" free. Free up "
        + FormatSize(info.required - info.available) + " in Android's Settings > Storage, then choose Back and pick the image again.")
        && r.file.empty(), "Android: %s (%s)", r.message.c_str(), r.file.c_str());
#else
    CHECK(r.message.starts_with("Not enough disk space: the game needs ") && r.message.ends_with(" free. Free up "
        + FormatSize(info.required - info.available) + " or choose another drive.") && !r.file.empty(), "%s (%s)",
        r.message.c_str(), r.file.c_str());
#endif
}

int main(int argc, char** argv)
{
    fs::path base = argc > 1 ? fs::path(argv[1]) : fs::current_path();
    fs::create_directories(base);
    std::string tmpl = (base / "disc-fd-XXXXXX").string();
    if (!mkdtemp(tmpl.data()))
    {
        printf("FAIL: cannot make a scratch folder in %s\n", base.c_str());
        return 1;
    }
    fs::path root = fs::absolute(tmpl);
    // The installer's own folders (GetUserPath) in the scratch folder too.
    setenv("HOME", root.c_str(), 1);
    setenv("XDG_DATA_HOME", (root / "data").c_str(), 1);

    const Disc disc;
    SameAsByPath(root, disc, 0);
    SameAsByPath(root, disc, 0x0FD90000);  // XGD2's game partition
    Failures(root, disc);
    Installs(root, disc);
    NotEnoughSpace(root);

    chdir(base.c_str());
    std::error_code ec;
    fs::remove_all(root, ec);
    if (g_failures)
    {
        printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("disc_fd_test: all checks passed\n");
    return 0;
}
