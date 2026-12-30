// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// gpu/index_scan.h: the search for 0xFFFF in a draw's 16-bit indices, many at
// a time, finds what a search one at a time finds: at every length, place and
// alignment, not beside the list and not across two indices' halves; and it
// reads nothing beyond the list (the list ends where the memory does). The
// renderer goes through it on every platform.
#include <gpu/index_scan.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

static int s_failed = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAILED %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); s_failed++; } } while (0)

using gpu::indexscan::HasU16;
using gpu::indexscan::HasU16Ref;

namespace
{
    // `bytes` of memory whose neighbours on both sides can't be read.
    struct Fenced
    {
        uint8_t* begin = nullptr;
        size_t bytes = 0;
        explicit Fenced(size_t pages)
        {
#ifdef _WIN32
            SYSTEM_INFO info;
            GetSystemInfo(&info);
            const size_t page = info.dwPageSize;
            auto* all = static_cast<uint8_t*>(VirtualAlloc(nullptr, (pages + 2) * page, MEM_RESERVE, PAGE_NOACCESS));
            if (all && VirtualAlloc(all + page, pages * page, MEM_COMMIT, PAGE_READWRITE))
                begin = all + page;
#else
            const size_t page = size_t(sysconf(_SC_PAGESIZE));
            void* all = mmap(nullptr, (pages + 2) * page, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
            if (all != MAP_FAILED && mprotect(static_cast<uint8_t*>(all) + page, pages * page, PROT_READ | PROT_WRITE) == 0)
                begin = static_cast<uint8_t*>(all) + page;
#endif
            bytes = pages * page;
        }
        uint8_t* End() const { return begin + bytes; }
    };

    std::string ReadFile(const char* path)
    {
        std::ifstream f(path, std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }
    size_t Count(const std::string& text, const char* what)
    {
        size_t n = 0;
        for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
            n++;
        return n;
    }
}

int main(int argc, char** argv)
{
    const Fenced memory(1);
    if (!memory.begin)
    {
        printf("no memory\n");
        return 1;
    }
    const uint16_t v = 0xFFFF;
    // Every length up to 200 at both ends of the memory, with the value at
    // every place, and without it.
    for (uint32_t n = 0; n <= 200; n++)
        for (int side = 0; side < 2; side++)
        {
            uint16_t* p = reinterpret_cast<uint16_t*>(side ? memory.End() - n * 2 : memory.begin);
            for (uint32_t i = 0; i < n; i++)
                p[i] = uint16_t(i * 257);
            for (uint32_t i = 0; i < n; i++)
                if (p[i] == v)
                    p[i] = 0;
            CHECK(!HasU16(p, n, v) && !HasU16Ref(p, n, v), "%u values without it", n);
            for (uint32_t i = 0; i < n; i++)
            {
                const uint16_t was = p[i];
                p[i] = v;
                CHECK(HasU16(p, n, v) && HasU16Ref(p, n, v), "%u values, at %u", n, i);
                p[i] = was;
            }
        }
    // Values right beside the list don't count, nor two halves that touch
    // (bytes 34 FF | FF 12).
    uint16_t* p = reinterpret_cast<uint16_t*>(memory.begin);
    for (uint32_t offset = 1; offset <= 17; offset++)
        for (uint32_t n = 0; n <= 150; n++)
        {
            for (uint32_t i = 0; i < 200; i++)
                p[i] = v;
            for (uint32_t i = 0; i < n; i++)
                p[offset + i] = i % 2 ? 0x12FF : 0xFF34;
            CHECK(!HasU16(p + offset, n, v), "%u values at %u between neighbours that match", n, offset);
        }
    // Any value, at random.
    std::mt19937 rng(5);
    for (int t = 0; t < 20000; t++)
    {
        const uint32_t offset = rng() % 40, n = rng() % 300, range = t % 3 ? 65536u : 700u;
        for (uint32_t i = 0; i < n; i++)
            p[offset + i] = uint16_t(rng() % range);
        const uint16_t key = uint16_t(rng() % range);
        CHECK(HasU16(p + offset, n, key) == HasU16Ref(p + offset, n, key), "trial %d: %u values at %u, looking for %04X", t, n, offset, key);
    }

    // For the record: a draw's list of 900 indices, both ways.
    {
        std::vector<uint16_t> list(900);
        for (size_t i = 0; i < list.size(); i++)
            list[i] = uint16_t(i);
        auto time = [&](auto&& f) {
            uint32_t found = 0;
            const auto t0 = std::chrono::steady_clock::now();
            for (int k = 0; k < 20000; k++)
            {
                list[size_t(k) % list.size()] ^= 1;
                found += f(list.data(), uint32_t(list.size()), v);
            }
            const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 20000;
            CHECK(found == 0, "nothing to be found");
            return ns;
        };
        const double one = time([](const uint16_t* q, uint32_t n, uint16_t k) { return HasU16Ref(q, n, k); });
        const double many = time([](const uint16_t* q, uint32_t n, uint16_t k) { return HasU16(q, n, k); });
        printf("  900 indices: one at a time %.0f ns, many %.0f ns\n", one, many);
    }

    if (argc > 1)
    {
        const std::string text = ReadFile(argv[1]);
        CHECK(!text.empty(), "%s can't be read", argv[1]);
        CHECK(Count(text, "indices16 = !gpu::indexscan::HasU16(p, count, 0xFFFF);") == 1, "the renderer asks it, on every platform");
        CHECK(Count(text, "std::find(p, p + count, uint16_t(0xFFFF))") == 0, "and no longer one at a time");
    }
    printf(s_failed ? "index_scan_test: %d failed\n" : "index_scan_test: ok\n", s_failed);
    return s_failed ? 1 : 0;
}
