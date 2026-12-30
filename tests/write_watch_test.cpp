// Tests for the write watch (runtime/kernel/write_watch.cpp) around CPU write
// faults on hosts whose pages hold several 4 KB guest pages (16 KB on Apple):
// NFSMW_WATCH_SUBPAGES=1 marks just the faulting guest page and compares the
// host page's others before anything reads their sequences. From the repo root:
//   clang++ -std=c++20 -O2 -pthread -Iruntime -Iruntime/kernel -Iruntime/thirdparty/o1heap -Ippc
//     -Itools/XenonRecomp/XenonUtils -Itools/XenonRecomp/thirdparty/simde tests/write_watch_test.cpp
//     runtime/kernel/write_watch.cpp runtime/cpu/guest_time.cpp -o build/write_watch_test
//   build/write_watch_test
// Started without NFSMW_WATCH_SUBPAGES, it checks the default (in use where
// host pages are over 4 KB, never on 4 KB hosts), then runs itself with it at
// 0 (a write fault marks every guest page of its host page, as before) and at
// 1 (in use only where host pages are over 4 KB: a 4 KB host, where a host
// page is a guest page, checks the old rule both times); with it set, it runs
// once. Physical memory is mapped as the runtime maps it (three windows of one
// shared object), and
// SIGSEGV and SIGBUS go to HandleFault as main.cpp sends them (Windows: a
// vectored exception handler, as platform/win32/fault.cpp does, and the
// runtime's own mapping, platform/win32/memory.cpp). Each of those runs also
// runs with NFSMW_EFFICIENCY=cpsync (PR #93's kCpSync: a store that waits for
// the GPU asks for its submission once and blocks until a completion), so
// every case is checked both ways; case 16 is the iPhone's "park storm", case 17
// the copy of guest memory on a graphics card (shadow mode), case 18 the stores
// past the watch (Memory::unwatched), with the GPU's copy and without, case 19
// the shorter way back from that copy, case 20 the question that a store
// anywhere in the host page answers. A few seconds.
#include <stdafx.h>
#include <kernel/write_watch.h>
#include <gpu/command_processor.h>
#include <cpu/efficiency.h>
#include <report/cpu_use.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <platform/memory.h>
#include <timeapi.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <linux/memfd.h>
#include <sys/syscall.h>
#endif

extern char** environ;
#endif

// The command processor's wake (PR #93's kCpSync): the write watch calls it when
// it asks for a submission (WaitForGpu); nothing parks in this test, the wakes
// are counted.
static std::atomic<int> s_wakes{ 0 };
namespace gpu
{
    void WakeCommandProcessor() { s_wakes++; }
}

// What write_watch.cpp needs of cpu/efficiency.cpp (efficiency.cpp is not
// linked): kCpSync on when NFSMW_EFFICIENCY names "cpsync", everything else
// off; and of report/cpu_use.cpp: the counters, always counting.
namespace efficiency::detail
{
    std::atomic<bool> g_on[kChanges];
    void Init()
    {
        static const bool once = [] {
            const char* v = std::getenv("NFSMW_EFFICIENCY");
            g_on[kCpSync].store(v && std::strstr(v, "cpsync"));
            return true;
        }();
        (void)once;
    }
}
namespace cpuuse
{
    std::atomic<uint64_t> g_counts[kCounters];
    bool On() { return true; }
}

// What write_watch.cpp needs of the runtime's memory: the base and the 0xE
// window's shift (memory.cpp is not linked).
Memory::Memory() {}
Memory g_memory;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

constexpr uint32_t kGuestPage = 0x1000;
constexpr size_t kPhysicalSize = 0x20000000;

static size_t s_hostPage = 0;
static bool s_subpages = false;  // NFSMW_WATCH_SUBPAGES in use (GuardStats)

// The 0xA0000000 window: what the game's stores (and HandleFault's addresses) use.
static uint8_t* Guest(uint32_t physical, uint32_t window = 0xA0000000)
{
    return g_memory.base + window + physical;
}

#ifdef _WIN32
static LONG CALLBACK FaultHandler(EXCEPTION_POINTERS* info)
{
    const EXCEPTION_RECORD* r = info->ExceptionRecord;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2)
        return EXCEPTION_CONTINUE_SEARCH;
    void* address = reinterpret_cast<void*>(r->ExceptionInformation[1]);
    if (writewatch::HandleFault(address, r->ExceptionInformation[0] == 1))
        return EXCEPTION_CONTINUE_EXECUTION;
    fprintf(stderr, "unexpected access violation at %p\n", address);
    _exit(2);
}
#else
static void FaultHandler(int sig, siginfo_t* info, void* context)
{
    bool isWrite = true;
#if defined(__APPLE__) && defined(__aarch64__)
    isWrite = (static_cast<ucontext_t*>(context)->uc_mcontext->__es.__esr >> 6) & 1;  // ESR WnR
#elif defined(__linux__) && defined(__x86_64__)
    isWrite = (static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_ERR] & 2) != 0;
#else
    (void)context;
#endif
    if (writewatch::HandleFault(info->si_addr, isWrite))
        return;
    fprintf(stderr, "unexpected signal %d at %p\n", sig, info->si_addr);
    _exit(2);
}
#endif

// Physical memory, mapped three times as memory.cpp maps it (the 0xE window
// shifted 4 KB where the host page size allows).
static bool MapMemory()
{
#ifdef _WIN32
    // The runtime's own: a view must fill its placeholder, so 0xE is unshifted.
    g_memory.base = platform::MapGuestSpace(&g_memory.unwatched);
    g_memory.eWindowShift = 0;
    return g_memory.base != nullptr && g_memory.unwatched != nullptr;
#else
    void* reserved = mmap(nullptr, size_t(1) << 32, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (reserved == MAP_FAILED)
        return false;
    g_memory.base = static_cast<uint8_t*>(reserved);
#ifdef __ANDROID__
    // Bionic has no shm_open: an anonymous memfd, as memory.cpp makes there.
    int fd = int(syscall(__NR_memfd_create, "ww-test", MFD_CLOEXEC));
    if (fd < 0)
        return false;
#else
    char name[64];
    snprintf(name, sizeof(name), "/ww-test-%d", int(getpid()));
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return false;
    shm_unlink(name);
#endif
    if (ftruncate(fd, off_t(kPhysicalSize)) != 0)
        return false;
    for (uint32_t window : { 0xA0000000u, 0xC0000000u, 0xE0000000u })
    {
        size_t offset = window == 0xE0000000u && s_hostPage == 0x1000 ? 0x1000 : 0;
        if (window == 0xE0000000u)
            g_memory.eWindowShift = uint32_t(offset);
        if (mmap(g_memory.base + window, kPhysicalSize - offset, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, off_t(offset)) == MAP_FAILED)
            return false;
    }
    void* view = mmap(nullptr, kPhysicalSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (view == MAP_FAILED)
        return false;
    g_memory.unwatched = static_cast<uint8_t*>(view);
    return true;
#endif
}

static writewatch::GuardStats Stats()
{
    return writewatch::GetGuardStats();
}

// A host page of four guest pages (16 KB hosts; on 4 KB hosts each is its
// own): j, a record the game rewrites every frame; k, a texture; l and m,
// more of either. `page` is host-page aligned.
struct Quad
{
    uint32_t page;
    uint32_t j() const { return page; }
    uint32_t k() const { return page + kGuestPage; }
    uint32_t l() const { return page + 2 * kGuestPage; }
    uint32_t m() const { return page + 3 * kGuestPage; }
};

// A texture's load: the sequence it is current at, then its watch.
static uint64_t Load(uint32_t physical, uint32_t size)
{
    writewatch::Settle(physical, size);
    uint64_t q = writewatch::Current();
    writewatch::Watch(physical, size);
    return q;
}

static void Store(uint32_t physical, uint8_t value)
{
    *reinterpret_cast<volatile uint8_t*>(Guest(physical) + 100) = value;
}

// The GPU, for a store that waits for it (WaitForGpu asks for a submit): a
// thread completes the submissions up to s_gpuTarget when asked, as the
// command processor's submit and the GPU would. Completions go through
// Complete, which never lowers what is published (SetCompleted stores).
static std::atomic<uint64_t> s_gpuTarget{ 0 };
static std::atomic<bool> s_gpuQuit{ false };
static std::mutex s_completeMutex;
static uint64_t s_completed = 0;  // under s_completeMutex

static void Complete(uint64_t submission)
{
    std::lock_guard lock(s_completeMutex);
    s_completed = std::max(s_completed, submission);
    writewatch::SetCompleted(s_completed);
}

static uint64_t Completed()
{
    std::lock_guard lock(s_completeMutex);
    return s_completed;
}

static std::atomic<int> s_takes{ 0 };  // the times the GPU thread took a submit request (SubmittedStall counts them)
static std::atomic<uint64_t> s_wanted{ 0 };  // g_submitWanted at the last of them

static void GpuThread()
{
    while (!s_gpuQuit.load())
    {
        uint64_t target = s_gpuTarget.load();  // before the request: one left from an earlier wait completes no newer target
        if (writewatch::g_submitRequested.exchange(false))
        {
            s_wanted = writewatch::g_submitWanted.load();
            s_takes++;
            Complete(target);
        }
        std::this_thread::sleep_for(std::chrono::microseconds(20));
    }
}

// From here on, a store that waits for the GPU gets `submission` completed
// (everything recorded so far, as a submit).
static void GpuAnswers(uint64_t submission)
{
    writewatch::g_submitRequested.store(false);  // (left by an earlier wait)
    s_gpuTarget.store(submission);
}

// 1) A store to the neighbouring guest page leaves the texture current (with
// subpages; else it is marked whenever the two share a host page).
static void NeighbourStore(Quad h)
{
    printf("neighbour store\n");
    uint64_t q = Load(h.k(), kGuestPage);
    auto before = Stats();
    Store(h.j(), 1);
    auto after = Stats();
    bool shared = s_hostPage > kGuestPage;  // (else j is a host page of its own, not watched: no fault)
    CHECK(after.faults == before.faults + shared, "%llu faults, want %d", (unsigned long long)(after.faults - before.faults), int(shared));
    bool expected = shared && !s_subpages;
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == expected, "texture written since its load: %d, want %d",
        int(!expected), int(expected));
    CHECK(writewatch::WrittenSince(h.j(), kGuestPage, q) == shared, "the faulting guest page isn't marked");
    if (s_subpages)
    {
        auto settled = Stats();
        CHECK(settled.snapOpened == before.snapOpened + 1, "%llu snapshots opened, want 1", (unsigned long long)(settled.snapOpened - before.snapOpened));
        CHECK(settled.snapClean == before.snapClean + 1, "%llu clean compares, want 1", (unsigned long long)(settled.snapClean - before.snapClean));
        // The compare protected the page again: the next store faults.
        Store(h.j(), 2);
        CHECK(Stats().faults == settled.faults + 1, "a store after the compare didn't fault");
        // Through the 0xC mirror too (protected in every window).
        writewatch::WrittenSince(h.k(), kGuestPage, q);  // compare that snapshot
        auto mirrored = Stats();
        *reinterpret_cast<volatile uint8_t*>(Guest(h.j(), 0xC0000000) + 200) = 3;
        CHECK(Stats().faults == mirrored.faults + 1, "a store through the 0xC window didn't fault");
        CHECK(!writewatch::WrittenSince(h.k(), kGuestPage, q), "texture marked by a neighbour store through the 0xC window");
    }
}

// 2) A store to the texture's own guest page while its host page is open
// (no fault) is found by the compare before its sequence is read.
static void StoreWhileOpen(Quad h)
{
    printf("store while open\n");
    uint64_t q = Load(h.k(), kGuestPage);
    auto before = Stats();
    Store(h.j(), 4);  // opens the host page
    Store(h.k(), 5);  // faults only without subpages, or on a 4 KB host
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q), "a store into the open page's texture isn't seen");
    if (s_subpages)
    {
        auto after = Stats();
        CHECK(after.faults == before.faults + 1, "%llu faults, want 1 (the second store lands in the open page)",
            (unsigned long long)(after.faults - before.faults));
        CHECK(after.snapChanged == before.snapChanged + 1, "%llu changed compares, want 1",
            (unsigned long long)(after.snapChanged - before.snapChanged));
        // Only the changed page: l and m are unchanged.
        CHECK(!writewatch::WrittenSince(h.l(), 2 * kGuestPage, q), "unchanged guest pages marked by the compare");
    }
}

// 3) Through WriteSequence (the texture cache's revalidation and the epoch
// rule): it compares too, so a store after it faults and moves the epoch.
static void EpochAfterRevalidation(Quad h)
{
    printf("epoch after a revalidation\n");
    uint64_t q = Load(h.k(), kGuestPage);
    Store(h.j(), 6);
    uint64_t epoch = writewatch::WriteEpoch();  // read before the check, as GetTexture does
    bool valid = writewatch::WriteSequence(h.k(), kGuestPage) <= q;
    CHECK(valid || (s_hostPage > kGuestPage && !s_subpages), "texture marked by a neighbour store");
    Store(h.k(), 7);
    // Found valid, it is cached at `epoch`: the store must move it on.
    CHECK(!valid || writewatch::WriteEpoch() != epoch, "a store after a revalidation left the epoch as it was: a cached validity would stay");
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q), "the texture's store isn't marked");
}

// 4) A fault while a GPU write to another guest page of the host page is
// pending marks the whole host page (its bytes change without a fault).
static void GpuWritePending(Quad h, uint64_t& submission)
{
    printf("GPU write pending\n");
    uint64_t q = Load(h.k(), kGuestPage);
    Complete(submission);
    writewatch::GpuWrite(h.m(), kGuestPage, ++submission, "test resolve");
    CHECK(!writewatch::CpuReadable(h.m(), kGuestPage), "a page with a GPU write pending reads as readable");
    auto before = Stats();
    Store(h.j(), 8);  // no GPU use of j itself: no wait
    auto after = Stats();
    bool shared = s_hostPage > kGuestPage;
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == shared, "texture written since: %d, want %d", int(!shared), int(shared));
    if (s_subpages)
    {
        CHECK(after.snapWhole == before.snapWhole + 1, "%llu whole-page fallbacks, want 1", (unsigned long long)(after.snapWhole - before.snapWhole));
        CHECK(after.snapOpened == before.snapOpened, "a snapshot opened with a GPU write pending");
    }
    Complete(submission);
    writewatch::Rearm();
}

// 5) A snapshot nothing compares for kSnapAge submissions closes unseen,
// marking every pending guest page, even with no rearm pending (Rearm's
// common case), and leaves the page open.
static void Eviction(Quad h)
{
    printf("eviction\n");
    uint64_t q = Load(h.k(), kGuestPage);
    writewatch::Rearm();  // nothing to rearm from here on
    auto before = Stats();
    Store(h.j(), 9);
    for (int i = 0; i < 40; i++)
        writewatch::Rearm();
    auto after = Stats();
    if (s_subpages)
    {
        CHECK(after.snapEvicted == before.snapEvicted + 1, "%llu evictions, want 1", (unsigned long long)(after.snapEvicted - before.snapEvicted));
        CHECK(writewatch::WrittenSince(h.l(), kGuestPage, q), "an evicted snapshot's unchanged pending page isn't marked");
        Store(h.k(), 10);
        CHECK(Stats().faults == after.faults, "the evicted snapshot's page isn't open");
    }
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == (s_hostPage > kGuestPage), "texture written since its load");
}

// 6) A host write (pread) into an open page closes its snapshot unseen: a
// compare would protect the page under the kernel's write.
static void HostWrite(Quad h)
{
    printf("host write\n");
    uint64_t q = Load(h.k(), kGuestPage);
    Store(h.j(), 11);
    auto before = Stats();
    writewatch::BeforeHostWrite(Guest(h.l()), 64);
    auto after = Stats();
    if (s_subpages)
        CHECK(after.snapEvicted == before.snapEvicted + 1, "%llu snapshots closed by the host write, want 1",
            (unsigned long long)(after.snapEvicted - before.snapEvicted));
    // A sequence reader now must not protect the page (the kernel may still be writing).
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == (s_hostPage > kGuestPage), "texture written since");
    memset(Guest(h.l()), 0x5A, 64);  // the kernel's write: no fault
    CHECK(Stats().faults == after.faults, "the host-written page was protected again");
}

// 7) A page protected only for a GPU read (vertex data, no texture) takes no
// snapshot: marking all its guest pages costs nothing there.
static void Unwatched(Quad h, uint64_t& submission)
{
    printf("unwatched page\n");
    uint64_t q = writewatch::Current();
    writewatch::GpuRead(h.k(), kGuestPage, ++submission, "test vertices");
    Complete(submission);
    auto before = Stats();
    Store(h.j(), 12);
    auto after = Stats();
    CHECK(after.faults == before.faults + (s_hostPage > kGuestPage ? 1 : 0), "%llu faults", (unsigned long long)(after.faults - before.faults));
    CHECK(after.snapOpened == before.snapOpened, "a snapshot opened on an unwatched page");
    CHECK(after.snapWhole == before.snapWhole, "an unwatched page counted as a whole-page fallback");
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == (s_hostPage > kGuestPage), "unwatched neighbour marked");
}

// 8) A GPU read is still pending on the texture's guest page when a store
// to the neighbouring one faults. Once the host page is open, stores to the
// texture's page stop waiting for the GPU, so the GPU may read bytes the CPU
// changes and then restores (dcbz and a copy, a clear and a redraw), which
// no compare can see. A texture's untile is waited for first: the store
// returns once it is done, and the texture's page is compared as any other.
// Another GPU read (vertex data) leaves its page marked at the fault, as the
// whole host page would be; with one on every other guest page, nothing is
// left to compare: the whole page.
static void AbaWhileGpuReads(Quad h, uint64_t& submission)
{
    printf("ABA while a GPU read is in flight\n");
    bool shared = s_hostPage > kGuestPage;
    auto flip = [&] {
        volatile uint8_t* texel = Guest(h.k()) + 100;
        uint8_t original = *texel;
        *texel = uint8_t(original ^ 0xFF);  // what the GPU can read
        *texel = original;  // the same bytes again
    };
    Complete(submission);
    uint64_t q = Load(h.k(), kGuestPage);
    uint64_t ql = Load(h.l(), kGuestPage);
    uint64_t untile = ++submission;
    writewatch::GpuRead(h.k(), kGuestPage, untile, "texture", true);  // as GuardGpu after a load: the untile runs later
    GpuAnswers(submission);
    auto before = Stats();
    Store(h.j(), 13);  // the per-bind record: no GPU use of j itself
    auto stored = Stats();
    if (s_subpages)
    {
        CHECK(Completed() >= untile, "the neighbour's store didn't wait for the texture's untile");
        CHECK(stored.snapWaits == before.snapWaits + 1, "%llu untile waits, want 1", (unsigned long long)(stored.snapWaits - before.snapWaits));
        CHECK(stored.snapOpened == before.snapOpened + 1, "%llu snapshots opened, want 1 (after the untile)",
            (unsigned long long)(stored.snapOpened - before.snapOpened));
    }
    else
        CHECK(Completed() < untile, "a store waited for an untile of another guest page");
    flip();  // (with subpages, after the untile: what it read stays right)
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == !s_subpages, "texture written since: %d, want %d", int(s_subpages), int(!s_subpages));
    CHECK(writewatch::WrittenSince(h.l(), kGuestPage, ql) == (shared && !s_subpages), "a neighbour without a GPU read marked");
    Complete(submission);
    writewatch::Rearm();

    q = Load(h.k(), kGuestPage);
    ql = Load(h.l(), kGuestPage);
    writewatch::GpuRead(h.k(), kGuestPage, ++submission, "test vertices");
    GpuAnswers(submission);  // (a 4 KB host's store to k waits for the read)
    before = Stats();
    Store(h.j(), 14);
    auto opened = Stats();
    flip();
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q), "the texture changed under its GPU read and isn't marked: it keeps what the GPU read");
    CHECK(writewatch::WrittenSince(h.l(), kGuestPage, ql) == (shared && !s_subpages), "a neighbour without a GPU read marked");
    if (s_subpages)
    {
        CHECK(opened.snapOpened == before.snapOpened + 1, "%llu snapshots opened, want 1 (for the guest pages without a GPU read)",
            (unsigned long long)(opened.snapOpened - before.snapOpened));
        CHECK(opened.snapReading == before.snapReading + 1, "%llu guest pages marked for a GPU read, want 1",
            (unsigned long long)(opened.snapReading - before.snapReading));
        CHECK(opened.snapWaits == before.snapWaits, "a store waited for a GPU read that isn't an untile");
        CHECK(opened.opened == before.opened + 1, "the page wasn't opened with its GPU hazard left (for a rearm)");
    }
    Complete(submission);
    writewatch::Rearm();

    for (bool untiles : { true, false })
    {
        uint64_t qj = Load(h.j(), kGuestPage);
        q = Load(h.k(), 3 * kGuestPage);
        writewatch::GpuRead(h.k(), 3 * kGuestPage, ++submission, untiles ? "textures" : "test vertices", untiles);  // k, l and m
        GpuAnswers(submission);
        before = Stats();
        Store(h.j(), 15);
        auto after = Stats();
        if (s_subpages)
        {
            CHECK(after.snapWhole == before.snapWhole + !untiles, "%llu whole-page fallbacks, want %d (%s)",
                (unsigned long long)(after.snapWhole - before.snapWhole), int(!untiles), untiles ? "untiles" : "no guest page left to compare");
            CHECK(after.snapOpened == before.snapOpened + untiles, "%llu snapshots opened, want %d", (unsigned long long)(after.snapOpened - before.snapOpened),
                int(untiles));
        }
        CHECK(writewatch::WrittenSince(h.j(), kGuestPage, qj), "the faulting guest page isn't marked");
        CHECK(writewatch::WrittenSince(h.k(), 3 * kGuestPage, q) == (shared && !(s_subpages && untiles)), "the textures beside it written since: want %d",
            int(shared && !(s_subpages && untiles)));
        Complete(submission);
        writewatch::Rearm();
    }
}

// 9) A compare that finds every pending guest page changed marks them all,
// and the watch ends there as at a fault that marks the whole host page: the
// next store takes no snapshot (a page the CPU rewrites every frame isn't
// copied and compared every frame). A reload watches the page again.
static void AllChanged(Quad h)
{
    printf("all pending pages changed\n");
    bool shared = s_hostPage > kGuestPage;
    uint64_t q = Load(h.k(), kGuestPage);
    Store(h.j(), 16);  // opens the host page
    Store(h.k(), 17);
    Store(h.l(), 18);
    Store(h.m(), 19);
    auto before = Stats();
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q), "the texture's store isn't marked");
    CHECK(writewatch::WrittenSince(h.l(), 2 * kGuestPage, q) == shared, "the other changed guest pages aren't marked");
    auto compared = Stats();
    Store(h.j(), 20);  // with subpages, the compare left the page read-only: a fault, no snapshot
    auto after = Stats();
    if (s_subpages)
    {
        CHECK(compared.snapChanged == before.snapChanged + 1, "%llu changed compares, want 1",
            (unsigned long long)(compared.snapChanged - before.snapChanged));
        CHECK(after.faults == compared.faults + 1, "%llu faults, want 1", (unsigned long long)(after.faults - compared.faults));
        CHECK(after.snapOpened == compared.snapOpened, "a snapshot opened on a page every guest page of which changed (its watch should have ended)");
        CHECK(after.snapWhole == compared.snapWhole, "an unwatched page counted as a whole-page fallback");
    }
    q = Load(h.k(), kGuestPage);
    auto reloaded = Stats();
    Store(h.j(), 21);
    if (s_subpages)
        CHECK(Stats().snapOpened == reloaded.snapOpened + 1, "a store after the reload took no snapshot");
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == (shared && !s_subpages), "texture marked by a neighbour store after its reload");
}

// 10) A fault that finds every snapshot slot taken closes the oldest snapshot
// unseen (its pending guest pages marked, its page left open, as when it ages
// out) and takes its slot, instead of marking its own whole host page.
// `region`: free memory for 1,024 host pages.
static void PoolFull(uint32_t region)
{
    printf("snapshot pool full\n");
    for (int i = 0; i < 40; i++)
        writewatch::Rearm();  // what is open ages out
    bool shared = s_hostPage > kGuestPage;
    uint32_t stride = std::max<uint32_t>(uint32_t(s_hostPage), 4 * kGuestPage);
    auto quad = [&](uint32_t i) { return Quad{ region + i * stride }; };
    auto start = Stats();
    std::vector<uint64_t> loads;
    for (uint32_t i = 0; i < (s_subpages ? 1024u : 4u) && Stats().snapFull == start.snapFull; i++)
    {
        loads.push_back(Load(quad(i).k(), kGuestPage));
        Store(quad(i).j(), 22);
    }
    uint32_t n = uint32_t(loads.size());
    auto after = Stats();
    if (s_subpages)
    {
        printf("  the pool was full at fault %u\n", n);
        CHECK(after.snapFull == start.snapFull + 1, "no fault found the pool full in %u", n);
        CHECK(after.snapOpened == start.snapOpened + n, "%llu snapshots opened, want %u", (unsigned long long)(after.snapOpened - start.snapOpened), n);
        CHECK(after.snapEvicted == start.snapEvicted + 1, "%llu evictions, want 1", (unsigned long long)(after.snapEvicted - start.snapEvicted));
        CHECK(after.snapWhole == start.snapWhole, "a fault on a full pool marked the whole host page");
        CHECK(writewatch::WrittenSince(quad(0).k(), kGuestPage, loads[0]), "the oldest snapshot's pending guest page isn't marked");
        Store(quad(0).l(), 23);
        CHECK(Stats().faults == after.faults, "the oldest snapshot's page isn't open");
        uint32_t marked = 0;
        for (uint32_t i = 1; i < n; i++)
            marked += writewatch::WrittenSince(quad(i).k(), kGuestPage, loads[i]);
        CHECK(marked == 0, "%u textures beside the newer snapshots marked", marked);
    }
    else
        for (uint32_t i = 0; i < n; i++)
            CHECK(writewatch::WrittenSince(quad(i).k(), kGuestPage, loads[i]) == shared, "texture %u written since: want %d", i, int(shared));
}

// 11) Snapshots open on consecutive host pages are made read-only together:
// one mprotect per window for the run, from a settle as from a GPU read's
// guard (a compare waits for its run), not one per page.
static void Batched(uint32_t region, uint64_t& submission)
{
    printf("batched compares\n");
    if (!s_subpages)
        return;
    const uint32_t pages = 4;  // in one 256 KB block (`region` is aligned)
    const char* runs = std::getenv("NFSMW_PROTECT_RUNS");  // =0: a call per page, by design
    uint32_t calls = runs && runs[0] == '0' ? 3 * pages : 3;
    uint64_t q = Load(region, pages * uint32_t(s_hostPage));
    for (int pass = 0; pass < 2; pass++)
    {
        for (uint32_t i = 0; i < pages; i++)
            Store(region + i * uint32_t(s_hostPage), 24);
        auto before = Stats();
        if (pass == 0)
            writewatch::Settle(region, pages * uint32_t(s_hostPage));
        else
            writewatch::GpuRead(region, pages * uint32_t(s_hostPage), ++submission, "test vertices");
        auto after = Stats();
        CHECK(after.snapClean == before.snapClean + pages, "%llu clean compares, want %u", (unsigned long long)(after.snapClean - before.snapClean), pages);
        CHECK(after.protects - before.protects <= calls, "%llu mprotect calls for %u pages (%s), want %u",
            (unsigned long long)(after.protects - before.protects), pages, pass == 0 ? "settle" : "guard", calls);
    }
    Complete(submission);
    writewatch::Rearm();
    CHECK(!writewatch::WrittenSince(region + kGuestPage, kGuestPage, q), "an unchanged guest page marked");
}

// 12) The loop that marking a texture's guest page for its pending untile
// would make: texture k beside the per-bind record j, the GPU a submission
// behind. Each frame the game stores to j, then the command processor binds
// k (WrittenSince) and reloads it if marked, recording a new untile that is
// pending at the next frame's store, and so on. With subpages the first
// store waits for the load's untile and k stays current; without them, on
// 16 KB hosts, every store marks k (as before) and no store waits.
static void UntileLoop(Quad h, uint64_t& submission)
{
    printf("untile loop\n");
    bool shared = s_hostPage > kGuestPage;
    Complete(submission);
    uint64_t q = Load(h.k(), kGuestPage);
    writewatch::GpuRead(h.k(), kGuestPage, ++submission, "texture", true);  // the load's untile
    auto before = Stats();
    int reloads = 0;
    for (int frame = 0; frame < 20; frame++)
    {
        GpuAnswers(submission);
        Store(h.j(), uint8_t(frame));
        if (writewatch::WrittenSince(h.k(), kGuestPage, q))
        {
            reloads++;
            q = Load(h.k(), kGuestPage);
            writewatch::GpuRead(h.k(), kGuestPage, ++submission, "texture", true);
        }
        ++submission;  // the frame's submission
        Complete(submission - 2);  // the GPU a submission behind
        writewatch::Rearm();
    }
    auto after = Stats();
    int want = shared && !s_subpages ? 20 : 0;
    CHECK(reloads == want, "%d reloads in 20 frames, want %d", reloads, want);
    if (s_subpages)
    {
        CHECK(after.snapWaits == before.snapWaits + 1, "%llu untile waits, want 1 (the first store, for the load's untile)",
            (unsigned long long)(after.snapWaits - before.snapWaits));
        CHECK(after.snapReading == before.snapReading, "%llu guest pages marked for a GPU read", (unsigned long long)(after.snapReading - before.snapReading));
    }
    else
        CHECK(after.stalls == before.stalls, "%llu stalls: a store to the record waited", (unsigned long long)(after.stalls - before.stalls));
    Complete(submission);
    writewatch::Rearm();
}

// 13) The untile wait is bounded: the storing thread may hold what the
// command processor needs before it submits (a guest lock its interrupt
// handler takes). Here the untile's submission is never submitted: the
// store gives up after the bound and marks the texture's guest page instead
// (always correct: the texture reloads), and its neighbours are compared.
static void UntileGivesUp(Quad h, uint64_t& submission)
{
    printf("untile wait gives up\n");
    bool shared = s_hostPage > kGuestPage;
    Complete(submission);
    uint64_t q = Load(h.k(), kGuestPage);
    uint64_t ql = Load(h.l(), kGuestPage);
    uint64_t untile = ++submission;
    writewatch::GpuRead(h.k(), kGuestPage, untile, "texture", true);
    GpuAnswers(untile - 1);  // asked, the GPU completes everything but the untile
    auto before = Stats();
    auto start = std::chrono::steady_clock::now();
    Store(h.j(), 25);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    auto after = Stats();
    CHECK(Completed() < untile, "the untile completed");
    CHECK(ms < 1000, "the store took %.0f ms", ms);
    if (s_subpages)
    {
        CHECK(ms >= 100, "the store gave up after %.0f ms, want at least 100", ms);
        CHECK(after.snapWaits == before.snapWaits + 1 && after.snapGaveUp == before.snapGaveUp + 1, "%llu untile waits, %llu gave up; want 1 and 1",
            (unsigned long long)(after.snapWaits - before.snapWaits), (unsigned long long)(after.snapGaveUp - before.snapGaveUp));
        CHECK(after.snapReading == before.snapReading + 1, "%llu guest pages marked for a GPU read, want 1 (the untile's)",
            (unsigned long long)(after.snapReading - before.snapReading));
        CHECK(after.snapOpened == before.snapOpened + 1, "%llu snapshots opened, want 1 (for the other guest pages)",
            (unsigned long long)(after.snapOpened - before.snapOpened));
    }
    else
        CHECK(after.stalls == before.stalls, "a store waited for an untile of another guest page");
    CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == shared, "texture written since: %d, want %d", int(!shared), int(shared));
    CHECK(writewatch::WrittenSince(h.l(), kGuestPage, ql) == (shared && !s_subpages), "a neighbour without a GPU read marked");
    Complete(submission);
    writewatch::Rearm();
}

// 14) A GPU write pending on the host page makes a store mark it whole
// (case 4): with an untile pending too, in the same submission or an
// earlier one, it marks it at once, without waiting for the untile first.
static void UntileAndGpuWrite(Quad h, uint64_t& submission)
{
    printf("untile and GPU write pending\n");
    bool shared = s_hostPage > kGuestPage;
    for (bool later : { true, false })
    {
        Complete(submission);
        uint64_t q = Load(h.k(), kGuestPage);
        uint64_t untile = ++submission;
        writewatch::GpuRead(h.k(), kGuestPage, untile, "texture", true);
        writewatch::GpuWrite(h.m(), kGuestPage, later ? ++submission : untile, "test resolve");
        GpuAnswers(untile);  // a waiting store would get the untile completed
        auto before = Stats();
        Store(h.j(), 26);
        auto after = Stats();
        CHECK(Completed() < untile, "the store waited for the untile (resolve %s)", later ? "later" : "in the same submission");
        CHECK(after.stalls == before.stalls, "%llu stalls", (unsigned long long)(after.stalls - before.stalls));
        if (s_subpages)
            CHECK(after.snapWhole == before.snapWhole + 1 && after.snapWaits == before.snapWaits && after.snapOpened == before.snapOpened,
                "%llu whole-page fallbacks, %llu untile waits, %llu snapshots opened; want 1, 0 and 0",
                (unsigned long long)(after.snapWhole - before.snapWhole), (unsigned long long)(after.snapWaits - before.snapWaits),
                (unsigned long long)(after.snapOpened - before.snapOpened));
        CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == shared, "texture written since: %d, want %d", int(!shared), int(shared));
        Complete(submission);
        writewatch::Rearm();
    }
}

// 15) An untile is waited for only while it is its guest page's newest GPU
// read. Behind a later one (vertex data in the texture's last page), the
// page would be marked after the wait anyway: it is marked at once. In the
// same submission, the wait completes both and the page is compared.
static void UntileBehindRead(Quad h, uint64_t& submission)
{
    printf("untile behind a later GPU read\n");
    bool shared = s_hostPage > kGuestPage;
    for (bool later : { true, false })
    {
        Complete(submission);
        uint64_t q = Load(h.k(), kGuestPage);
        uint64_t untile = ++submission;
        writewatch::GpuRead(h.k(), kGuestPage, untile, "texture", true);
        writewatch::GpuRead(h.k(), kGuestPage, later ? ++submission : untile, "test vertices");
        GpuAnswers(submission);
        auto before = Stats();
        Store(h.j(), 27);
        auto after = Stats();
        bool marked = shared && (later || !s_subpages);
        CHECK(writewatch::WrittenSince(h.k(), kGuestPage, q) == marked, "texture written since: %d, want %d (read %s)", int(!marked), int(marked),
            later ? "later" : "in the same submission");
        if (s_subpages)
        {
            CHECK((Completed() >= untile) == !later, "the store %s for the untile (read %s)", later ? "waited" : "didn't wait",
                later ? "later" : "in the same submission");
            CHECK(after.snapWaits == before.snapWaits + !later, "%llu untile waits, want %d", (unsigned long long)(after.snapWaits - before.snapWaits),
                int(!later));
            CHECK(after.snapReading == before.snapReading + later, "%llu guest pages marked for a GPU read, want %d",
                (unsigned long long)(after.snapReading - before.snapReading), int(later));
            CHECK(after.snapOpened == before.snapOpened + 1, "%llu snapshots opened, want 1", (unsigned long long)(after.snapOpened - before.snapOpened));
        }
        Complete(submission);
        writewatch::Rearm();
    }
}

// 16) The iPhone's "park storm": a store waits for GPU work that is already
// submitted (here it completes 30 ms later and nobody needs to ask; the race
// waited 12-16 ms a frame). With kCpSync the command processor parks: the
// store asks once (one wake) and blocks until the completion. The old loop
// (kCpSync off) asks at every 20 us poll, so each time the command processor
// has taken the request (the GPU thread here, every 20 us) the next poll wakes
// it again: with it parked, ~18,000 wakes a second on the phone. Off, that is
// still the loop (today's: it polls anyway). Either way the store goes on once
// the GPU is done, and a store whose work is NOT submitted yet still gets it
// submitted at once (every other case here, run both ways).
static void SubmittedStall(Quad h, uint64_t& submission)
{
    const bool sync = efficiency::On(efficiency::kCpSync);
    printf("store waiting for work already submitted (%s)\n", sync ? "kCpSync: one ask, then blocks" : "the old loop: asks at every poll");
    Complete(submission);
    uint64_t use = ++submission;
    writewatch::GpuRead(h.k(), kGuestPage, use, "test vertices");
    GpuAnswers(use - 1);  // asked, the GPU thread completes only what came before: the store's submission is already sent
    auto before = Stats();
    int wakes = s_wakes.load(), takes = s_takes.load();
    uint64_t blocks = cpuuse::g_counts[cpuuse::kStallBlock].load(), missed = cpuuse::g_counts[cpuuse::kStallMissed].load();
    std::thread late([&] { std::this_thread::sleep_for(std::chrono::milliseconds(30)); Complete(use); });
    auto start = std::chrono::steady_clock::now();
    Store(h.k(), 28);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    late.join();
    auto after = Stats();
    wakes = s_wakes.load() - wakes;
    takes = s_takes.load() - takes;
    blocks = cpuuse::g_counts[cpuuse::kStallBlock].load() - blocks;
    missed = cpuuse::g_counts[cpuuse::kStallMissed].load() - missed;
    printf("  %.1f ms, %d wakes of the command processor, %d takes of the request, %llu blocks, %llu missed\n", ms, wakes, takes,
        (unsigned long long)blocks, (unsigned long long)missed);
    CHECK(Completed() >= use, "the store went on before its submission completed");
    // Whoever takes the request can tell which submission it is for (gpu/pass_cut.h: this one needs no submit).
    CHECK(takes >= 1 && s_wanted.load() == use, "the request was for %llu, want %llu", (unsigned long long)s_wanted.load(), (unsigned long long)use);
    CHECK(ms >= 25 && ms < 1000, "the store took %.1f ms (the completion at 30 ms)", ms);
    CHECK(after.stalls == before.stalls + 1, "%llu stalls, want 1", (unsigned long long)(after.stalls - before.stalls));
    if (sync)
    {
        CHECK(wakes == 1, "%d wakes of the parked command processor, want 1 (asked once)", wakes);
        CHECK(blocks >= 1 && blocks <= 10 && missed == 0, "%llu blocks (want a few: the completions and the 20 ms backstop), %llu missed", (unsigned long long)blocks,
            (unsigned long long)missed);
    }
    else
    {
        // Each time the GPU thread took the request, the old loop's next poll asked again and woke it: at most the last
        // take (or one under way when the count began) goes without. Counted against the takes, so it holds at any sleep
        // granularity (the takes come every ~2 ms on Windows, every few tens of us on macOS and Linux).
        CHECK(wakes >= takes - 1 && takes >= 3, "the old loop woke it %d times for %d takes of the request: it should ask again after each",
            wakes, takes);
#ifndef _WIN32
        // And the old count of 10, kept off Windows: the stand-in takes every few tens of us here, so a loop that asked only
        // now and then (every 5 ms: 6-8 wakes) falls short.
        CHECK(wakes >= 10, "the old loop woke it %d times: it should ask at every poll", wakes);
#else
        // Not on Windows: at timeBeginPeriod(1) the stand-in's sleep_for(20 us) lasts ~1.9 ms, so the ~30 ms stall has
        // only ~15-17 takes, too near any count or rate threshold under load, and a loop that asked every 5 ms can't be
        // told apart there. The check above (every take asked again) is the one that holds at that granularity.
#endif
        CHECK(blocks == 0, "%llu blocks without kCpSync", (unsigned long long)blocks);
    }
    Complete(submission);
    writewatch::Rearm();
}

// 17) Shadow mode: the renderer keeps a copy of guest memory. A resolve that is put
// off counts as a write to whoever cached its range, but the bytes are the old
// ones: a copy that was current isn't made again, however often it is put off. A
// store since is still copied, whether it came before or after, and so is what was
// never copied; what the GPU wrote stays the GPU's. (Last: nothing ends this mode.)
// 20) HostPagesWrittenSince: a store anywhere in the range's host pages counts,
// none outside them, and asking compares nothing, so that an open page stays open.
static void AnywhereInThePage(Quad h)
{
    printf("a store anywhere in the host page\n");
    // (The host page behind the four guest pages, which on a 4 KB host are a
    // host page each.)
    const uint32_t span = std::max<uint32_t>(uint32_t(s_hostPage), 4 * kGuestPage), next = (h.j() & ~(span - 1)) + span;
    const bool shared = s_hostPage > kGuestPage;
    uint64_t q = Load(h.k(), kGuestPage);
    writewatch::Watch(next, kGuestPage);
    CHECK(!writewatch::HostPagesWrittenSince(h.k() + 8, 16, q), "written, with no store");
    CHECK(!writewatch::HostPagesWrittenSince(h.k(), 0, 0), "an empty range has a write");
    Store(next, 1);
    CHECK(!writewatch::HostPagesWrittenSince(h.k() + 8, 16, q), "a store into the next host page counts");
    CHECK(writewatch::HostPagesWrittenSince(next - 4, 8, q), "a range that reaches into the written host page");
    CHECK(!writewatch::HostPagesWrittenSince(next - 4, 4, q), "one that ends before it");
    auto before = Stats();
    Store(h.j(), 1);  // (on a 4 KB host a page of its own, not watched)
    CHECK(writewatch::HostPagesWrittenSince(h.k() + 8, 16, q) == shared, "the neighbour's store: want %d", int(shared));
    if (s_subpages)
    {
        Store(h.j(), 2);
        Store(h.l(), 3);
        CHECK(writewatch::HostPagesWrittenSince(h.m(), 4, q), "asked again");
        const auto after = Stats();
        CHECK(after.faults == before.faults + 1 && after.snapOpened == before.snapOpened + 1 && after.snapClean == before.snapClean &&
                after.snapChanged == before.snapChanged,
            "asking protected the page again: %llu faults, want 1", (unsigned long long)(after.faults - before.faults));
        // Whoever keeps something of one guest page still gets his answer.
        CHECK(!writewatch::WrittenSince(h.k(), kGuestPage, q) && writewatch::WrittenSince(h.l(), kGuestPage, q), "the compare after it");
    }
    // Watched again, the stores so far are over and done with.
    q = Load(h.k(), kGuestPage);
    CHECK(!writewatch::HostPagesWrittenSince(h.k() + 8, 16, q), "written, watched again");
    Store(h.k(), 4);
    CHECK(writewatch::HostPagesWrittenSince(h.k() + 8, 16, q), "its own guest page's store");
    CHECK(!writewatch::HostPagesWrittenSince(0x1FFFFFFC, 4, writewatch::Current()), "the last word of memory");
}

// Case 18: a word the GPU never reads, stored past the watch
// (game/buffer_stamps.h) beside data it does read.
static void StoreUnwatched(uint32_t guest, uint8_t value)
{
    *reinterpret_cast<volatile uint8_t*>(g_memory.Unwatched(guest)) = value;
}

static void PastTheWatch(Quad h, uint64_t& submission)
{
    printf("stores past the watch\n");
    const uint32_t word = h.k() + 0x20;  // beside the data Store() writes
    CHECK(!g_memory.Unwatched(0x82000000) && !g_memory.Unwatched(0x9FFFFFFC) && !g_memory.Unwatched(0), "only physical memory has the view");
    CHECK(g_memory.Unwatched(0xA0000000 + word) == g_memory.unwatched + word && g_memory.Unwatched(0xC0000000 + word) == g_memory.unwatched + word &&
        g_memory.Unwatched(0xE0000000 + word - g_memory.eWindowShift) == g_memory.unwatched + word, "one word in the three windows");
    CHECK(g_memory.Unwatched(0xBFFFFFFC) == g_memory.unwatched + 0x1FFFFFFC && (g_memory.eWindowShift == 0 || !g_memory.Unwatched(0xFFFFFFFC)), "its end");
    CHECK(writewatch::MayStoreUnwatched(word), "without the GPU's copy anywhere");
    Store(h.k(), 1);
    const uint64_t loaded = Load(h.k(), kGuestPage);
    const auto before = Stats();
    StoreUnwatched(0xA0000000 + word, 7);
    CHECK(*Guest(word) == 7 && *Guest(word, 0xC0000000) == 7, "both see it");
    CHECK(Stats().faults == before.faults && !writewatch::WrittenSince(h.k(), kGuestPage, loaded), "neither a fault nor a write");
    // The GPU reads the page: an ordinary store waits for it, this one doesn't.
    writewatch::GpuRead(h.k(), kGuestPage, ++submission, "vertices");
    StoreUnwatched(0xC0000000 + word, 8);
    CHECK(*Guest(word) == 8 && Stats().stalls == before.stalls, "no wait for the GPU");
    CHECK(!writewatch::WrittenSince(h.k(), kGuestPage, loaded), "still not written");
    // An ordinary store beside it is seen as ever.
    GpuAnswers(submission);
    Store(h.k(), 2);
    CHECK(Stats().faults > before.faults && writewatch::WrittenSince(h.k(), kGuestPage, loaded), "a store to the data is seen");
    CHECK(*Guest(word) == 8, "and leaves the word");
}

// With the GPU's copy of guest memory (after PutOff, which switches it on).
static void PastTheWatchInCopy(uint8_t* copy, uint32_t base)
{
    const uint32_t word = base + 0x20, size = uint32_t(s_hostPage), apart = base + 4 * size;
    const auto sync = [&](uint32_t at) { CHECK(writewatch::SyncShadow(at, size, 0) == 0, "nothing is in flight"); };
    const auto count = [&](auto run) { const uint64_t b = Stats().uploadBytes; run(); return Stats().uploadBytes - b; };
    Store(base, 1);
    sync(base);
    CHECK(writewatch::MayStoreUnwatched(word), "no resolve was here");
    StoreUnwatched(0xA0000000 + word, 7);
    CHECK(count([&] { sync(base); }) == 0 && copy[word] == 0, "the copy doesn't have the word, and nothing reads it there");
    // A resolve into part of the page: the copy gets the word first, and comes back with it.
    writewatch::BeforeResolve(base + size - 64, 64);
    CHECK(!writewatch::MayStoreUnwatched(word) && !writewatch::MayStoreUnwatched(base + size - 4), "none here from now on");
    CHECK(writewatch::MayStoreUnwatched(base + size) && writewatch::MayStoreUnwatched(base - 4) && writewatch::MayStoreUnwatched(apart), "its neighbours may");
    CHECK(count([&] { sync(base); }) == size && copy[word] == 7, "the page is copied once more, the word is %d", copy[word]);
    writewatch::MarkWritten(base + size - 64, 64, writewatch::Writer::kResolve);
    copy[base + size - 64] = 9;  // the GPU
    writewatch::MarkGpuOwned(base + size - 64, 64);
    CHECK(*Guest(base + size - 64) == 9, "the CPU reads what the GPU wrote");
    CHECK(*Guest(word) == 7, "and the word as it was stored, not %d", *Guest(word));
    // The next resolve there costs nothing.
    CHECK(count([&] { writewatch::BeforeResolve(base + size - 64, 64); sync(base); }) == 0, "nothing new to copy");
    // Many pages at once, over more than one word of the bits, the ends exact.
    const uint32_t first = base + 8 * size, pages = 150;
    writewatch::BeforeResolve(first, pages * size);
    int wrong = 0;
    for (uint32_t p = 0; p < pages + 2; p++)
        wrong += writewatch::MayStoreUnwatched(first + (p - 1) * size) != (p == 0 || p == pages + 1);
    CHECK(wrong == 0, "%d of %u pages wrong", wrong, pages + 2);
    writewatch::BeforeResolve(first, 0);
}

// What the game reads back every frame comes through ordinary memory: the GPU
// copies it there too (`there`, here with other bytes than in its own copy, so
// that it shows where a page came from).
static void ComesBack(uint8_t* copy, uint32_t base, uint64_t submission)
{
    const uint32_t page = uint32_t(s_hostPage), size = 4 * page;
    std::vector<uint8_t> there(size, 60), other(size, 70);
    // A resolve into the range: `value` in the GPU's copy.
    const auto resolve = [&](uint8_t value, uint32_t at, uint32_t bytes) {
        writewatch::MarkWritten(at, bytes, writewatch::Writer::kResolve);
        memset(copy + at, value, bytes);
        writewatch::MarkGpuOwned(at, bytes);
    };
    const auto read = [](uint32_t at) { return int(*static_cast<volatile uint8_t*>(Guest(at))); };

    CHECK(!writewatch::ReadBackBefore(base, size), "nobody read it back yet");
    resolve(5, base, size);
    CHECK(!writewatch::ReadBackBefore(base, size) && !writewatch::BackCopy(base, size), "written, not read; and no copy of it");
    CHECK(read(base + page) == 5, "out of the GPU's copy: %d", read(base + page));
    CHECK(writewatch::ReadBackBefore(base, size) && writewatch::ReadBackBefore(base + page, 1), "one page came back");
    CHECK(!writewatch::ReadBackBefore(base, page) && !writewatch::ReadBackBefore(base + 2 * page, size), "its neighbours didn't");

    // From now on with a copy: in place, then page by page.
    resolve(6, base, size);
    writewatch::ComesBackAt(3, base, size, there.data());
    CHECK(writewatch::BackCopy(base, size) == there.data() && writewatch::BackCopy(base + page + 8, 16) == there.data() + page + 8, "to be read in place");
    CHECK(!writewatch::BackCopy(base, size + 1) && !writewatch::BackCopy(base - 1, 2) && !writewatch::BackCopy(base, 0), "only what it holds");
    CHECK(writewatch::AnyGpuOwned(base, size) && Stats().readbackBytes >= page, "that brought nothing back");
    const uint64_t before = Stats().readbackBytes;
    there[2 * page] = 61;
    CHECK(read(base + 2 * page) == 61 && read(base + 2 * page + 1) == 60, "a page out of ordinary memory: %d, %d", read(base + 2 * page), read(base + 2 * page + 1));
    CHECK(Stats().readbackBytes == before + page, "just that page");
    CHECK(!writewatch::BackCopy(base, size) && !writewatch::BackCopy(base + 2 * page, 1), "the CPU may write to that page now: not in place");
    CHECK(writewatch::BackCopy(base, 2 * page) == there.data(), "the others still are");

    // The GPU writes there again: the old copy doesn't count, whole or in part.
    resolve(7, base, size);
    CHECK(!writewatch::BackCopy(base, size) && read(base) == 7, "a resolve without a copy: %d", read(base));
    resolve(8, base, size);
    writewatch::ComesBackAt(3, base, size, there.data());
    resolve(9, base + 3 * page, 1);
    CHECK(!writewatch::BackCopy(base, page) && read(base) == 8 && read(base + 3 * page) == 9, "another one into its last page: %d, %d", read(base), read(base + 3 * page));
    resolve(8, base + page, 3 * page);
    writewatch::ComesBackAt(3, base + page, 3 * page, there.data());
    resolve(9, base, page + 1);
    CHECK(!writewatch::BackCopy(base + 2 * page, page) && read(base + page) == 9 && read(base + 2 * page) == 8, "one that reaches into it from below: %d, %d",
        read(base + page), read(base + 2 * page));

    // Only pages the copy holds whole.
    resolve(10, base, size);
    writewatch::ComesBackAt(3, base + 64, size - 64, there.data() + 64);
    CHECK(!writewatch::BackCopy(base + 64, 1) && writewatch::BackCopy(base + page, 1) == there.data() + page, "from the first whole page on");
    CHECK(read(base) == 10 && read(base + page) == 60, "%d, %d", read(base), read(base + page));

    // One range a slot; a null copy ends it; no such slot.
    resolve(11, base, size);
    writewatch::ComesBackAt(3, base, size, there.data());
    resolve(12, base + size, size);
    writewatch::ComesBackAt(3, base + size, size, other.data());
    CHECK(!writewatch::BackCopy(base, size) && read(base) == 11, "its slot went to another range: %d", read(base));
    CHECK(writewatch::BackCopy(base + size, size) == other.data() && read(base + size) == 70, "that one: %d", read(base + size));
    writewatch::ComesBackAt(3, base, size, nullptr);
    writewatch::ComesBackAt(writewatch::kBackSlots, base, size, there.data());
    CHECK(!writewatch::BackCopy(base + size + page, 1) && read(base + size + page) == 12, "ended: %d", read(base + size + page));

    // Not before the GPU is done.
    resolve(13, base, size);
    writewatch::GpuWrite(base, size, submission, "resolve");
    writewatch::ComesBackAt(0, base, size, there.data());
    CHECK(!writewatch::BackCopy(base, size), "it's still to be written");
    Complete(submission);
    CHECK(writewatch::BackCopy(base, size) == there.data() && read(base) == 60, "done: %d", read(base));
}

static void PutOff(uint64_t submission)
{
    constexpr uint32_t kBase = 0x00100000, kSize = 0x40000, kOther = kBase + kSize, kFresh = kOther + kSize, kEnd = kFresh + kSize;
    constexpr uint32_t kBeside = 0x400000;  // for PastTheWatchInCopy (up to 158 host pages) and ComesBack
    printf("put-off resolves and the copy of guest memory\n");
    static std::vector<uint8_t> copy(kEnd + kBeside);
    writewatch::EnableShadow(copy.data());
    uint64_t since = 0;
    const auto copied = [&](uint32_t base) {
        const uint64_t before = Stats().uploadBytes, sequence = writewatch::Current();
        CHECK(writewatch::SyncShadow(base, kSize, since) == 0, "nothing is in flight");
        since = sequence;
        return Stats().uploadBytes - before;
    };
    const auto at = [&](uint32_t physical) { return int(copy[physical + 100]); };
    const uint32_t page = kBase + 0x20000;

    Store(page, 1);
    CHECK(copied(kBase) == kSize && at(page) == 1, "the first copy is of everything");
    CHECK(copied(kBase) == 0, "nothing was written since");
    // The control: a resolve that did run (into the copy, which MarkGpuOwned
    // says and this doesn't) has every page copied again.
    writewatch::MarkWritten(kBase, kSize, writewatch::Writer::kResolve);
    CHECK(copied(kBase) == kSize, "after MarkWritten every page is copied");
    for (int i = 0; i < 3; i++)
    {
        const uint64_t sequence = writewatch::Current();
        const uint64_t written = writewatch::MarkPutOff(kBase, kSize, writewatch::Writer::kResolve);
        CHECK(writewatch::WrittenSince(kBase, kSize, sequence) && (written == 0 || written > sequence), "a put-off resolve counts as a write");
        CHECK(writewatch::RangeWrittenSince(kBase, kSize, sequence), "to the range check as well");
        const uint64_t again = copied(kBase);
        CHECK(again == 0, "put off, time %d: %llu bytes copied again", i + 1, (unsigned long long)again);
    }
    // The page is still watched: a store after it is seen and copied.
    Store(page, 2);
    CHECK(copied(kBase) == s_hostPage && at(page) == 2, "a store after a put-off resolve: just its page, now %d", at(page));
    // A store before it, not copied yet, isn't forgotten.
    Store(page, 3);
    writewatch::MarkPutOff(kBase, kSize, writewatch::Writer::kResolve);
    CHECK(copied(kBase) == s_hostPage && at(page) == 3, "a store before a put-off resolve: just its page, now %d", at(page));
    // Nor when somebody watches the page again in between (a texture there).
    Store(page, 6);
    writewatch::Watch(kBase, kSize);
    writewatch::MarkPutOff(kBase, kSize, writewatch::Writer::kResolve);
    CHECK(copied(kBase) == s_hostPage && at(page) == 6, "the same, the page watched again: just its page, now %d", at(page));
    // Never copied: put off or not, it has to be.
    since = 0;
    Store(kOther, 4);
    writewatch::MarkPutOff(kOther, kSize, writewatch::Writer::kResolve);
    CHECK(copied(kOther) == kSize && at(kOther) == 4, "what was never copied is, now %d", at(kOther));
    // Nor written, only watched: the same.
    since = 0;
    writewatch::Watch(kFresh, kSize);
    writewatch::MarkPutOff(kFresh, kSize, writewatch::Writer::kResolve);
    CHECK(copied(kFresh) == kSize, "what was never written or copied is");
    // Part of a host page's range: the pages around it are untouched.
    writewatch::MarkPutOff(kBase, kGuestPage, writewatch::Writer::kResolve);
    since = 0;
    CHECK(copied(kBase) == 0, "one guest page put off");
    // The GPU's own pages stay the newer ones, and the CPU reads them back.
    copy[page + 100] = 5;
    writewatch::MarkWritten(kBase, kSize, writewatch::Writer::kResolve);
    writewatch::MarkGpuOwned(kBase, kSize);
    writewatch::MarkPutOff(kBase, kSize, writewatch::Writer::kResolve);
    CHECK(writewatch::AnyGpuOwned(page, kGuestPage) && copied(kBase) == 0, "the GPU's pages aren't copied over");
    CHECK(*static_cast<volatile uint8_t*>(Guest(page) + 100) == 5, "the CPU reads what the GPU wrote");
    CHECK(!writewatch::AnyGpuOwned(page, kGuestPage) && copied(kBase) == 0, "and then both are the same");
    PastTheWatchInCopy(copy.data(), kEnd);
    ComesBack(copy.data(), kEnd + 0x300000, submission);
}

static int Run()
{
    s_subpages = Stats().subpages;
    printf("host pages %zu KB, NFSMW_WATCH_SUBPAGES %s, %s; kCpSync %s\n", s_hostPage / 1024,
        std::getenv("NFSMW_WATCH_SUBPAGES") ? std::getenv("NFSMW_WATCH_SUBPAGES") : "unset", s_subpages ? "in use" : "not in use",
        efficiency::On(efficiency::kCpSync) ? "on" : "off");
    CHECK(!s_subpages || s_hostPage > kGuestPage, "subpages in use with 4 KB host pages");
    // Edge calls: empty ranges must do nothing (Settle has no end before its start).
    writewatch::Settle(0, 0);
    CHECK(!writewatch::WrittenSince(0, 0, 0) && writewatch::WriteSequence(0, 0) == 0, "an empty range has a write");
    writewatch::Quiesce();
    std::thread gpu(GpuThread);

    uint64_t submission = 1;
    uint32_t page = 0x01000000;  // 16 MB, every test in a host page of its own (64 KB apart)
    NeighbourStore({ page });
    StoreWhileOpen({ page += 0x10000 });
    EpochAfterRevalidation({ page += 0x10000 });
    GpuWritePending({ page += 0x10000 }, submission);
    Eviction({ page += 0x10000 });
    HostWrite({ page += 0x10000 });
    Unwatched({ page += 0x10000 }, submission);
    AbaWhileGpuReads({ page += 0x10000 }, submission);
    AllChanged({ page += 0x10000 });
    PoolFull(0x04000000);  // (up to 64 MB of it)
    Batched(0x0C000000, submission);
    UntileLoop({ page += 0x10000 }, submission);
    UntileGivesUp({ page += 0x10000 }, submission);
    UntileAndGpuWrite({ page += 0x10000 }, submission);
    UntileBehindRead({ page += 0x10000 }, submission);
    SubmittedStall({ page += 0x10000 }, submission);
    PastTheWatch({ page += 0x10000 }, submission);
    AnywhereInThePage({ page += 0x20000 });
    s_gpuQuit.store(true);
    gpu.join();
    PutOff(submission + 1000);
    printf(g_failures ? "%d failure(s)\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}

#ifdef _WIN32
// As the game does first thing (platform/win32/timer.cpp): 1 ms sleeps, not
// the ~16 ms tick. Without it the stand-in command processor's 20 us sleeps
// (GpuThread) last ~11 ms each, and it takes the old loop's requests too
// seldom for SubmittedStall's count of wakes. Each process of the test
// (the children too) sets it for itself.
struct TimerResolution
{
    TimerResolution() { timeBeginPeriod(1); }
    ~TimerResolution() { timeEndPeriod(1); }
};
#endif

int main(int, char** argv)
{
#ifdef _WIN32
    const TimerResolution timer;
#endif
    s_hostPage = size_t(sysconf(_SC_PAGESIZE));
    if (!MapMemory())
    {
        perror("map physical memory");
        return 1;
    }
#ifdef _WIN32
    AddVectoredExceptionHandler(1, FaultHandler);
#else
    struct sigaction sa{};
    sa.sa_sigaction = FaultHandler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
#endif
    writewatch::Initialize();
    if (std::getenv("NFSMW_WATCH_SUBPAGES"))
        return Run();
    // Unset, it is in use exactly where a host page holds 2 to 32 guest pages
    // (16 KB on Apple and some Android and Linux hosts), never on 4 KB ones.
    int result = 0;
    bool wanted = s_hostPage > kGuestPage && s_hostPage <= 32 * kGuestPage;
    printf("host pages %zu KB, NFSMW_WATCH_SUBPAGES unset: %s by default\n", s_hostPage / 1024,
        Stats().subpages ? "in use" : "not in use");
    if (Stats().subpages != wanted)
    {
        printf("  FAIL: by default it should be %s on %zu KB host pages\n", wanted ? "in use" : "off", s_hostPage / 1024);
        result = 1;
    }
    printf("\n");
    fflush(stdout);
    // Off and on, each in a process of its own (the variable is read once, at
    // static initialization), each with kCpSync off and on.
    struct Child { const char* subpages; const char* sync; };
    for (const Child& c : { Child{ "0", "" }, Child{ "0", "cpsync" }, Child{ "1", "" }, Child{ "1", "cpsync" } })
    {
        const char* value = c.subpages;
        const char* sync = c.sync;
        setenv("NFSMW_WATCH_SUBPAGES", value, 1);
        setenv("NFSMW_EFFICIENCY", sync, 1);
#ifdef _WIN32
        // This executable again, with the variable in its environment.
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        fflush(stdout);
        if (!CreateProcessW(self, nullptr, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi))
        {
            fprintf(stderr, "CreateProcess: error %lu\n", GetLastError());
            return 1;
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (code != 0)
            result = 1;
#else
        pid_t child;
        if (posix_spawn(&child, argv[0], nullptr, nullptr, argv, environ) != 0)
        {
            perror("posix_spawn");
            return 1;
        }
        int status = 0;
        waitpid(child, &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            result = 1;
#endif
        printf("\n");
        fflush(stdout);
    }
    return result;
}
