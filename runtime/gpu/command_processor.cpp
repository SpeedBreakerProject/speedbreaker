// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
// PM4 packet semantics follow Xenia (gpu/command_processor.cc, BSD license).
#include <stdafx.h>
#include <game/hfr.h>
#include "command_processor.h"

#include <kernel/vmem.h>
#include <cpu/guest_thread.h>
#include <cpu/host_cpu.h>
#include <cpu/guest_time.h>
#include <cpu/backoff.h>
#include <cpu/efficiency.h>
#include <kernel/function.h>
#include <video/presenter.h>
#include <video/frame_rate.h>
#include <video/vblank_lock.h>
#include <video/vblank_timer.h>
#include <video/display_gamma.h>
#include <platform/thermal.h>
#include <game/frame_time.h>
#include "renderer.h"
#include "motion_vectors.h"
#include "register_runs.h"
#include "gpu_clock.h"
#include "zpd_report.h"
#include <kernel/write_watch.h>
#include <debug/timeline.h>
#include <report/report.h>
#include <report/cpu_use.h>
#include <debug/d3d_waits.h>
#include <cpu/sync_wait.h>
#include <region/region.h>
#include <unordered_set>
#ifdef __ANDROID__
#include "cp_stats.h"
#include "cp_tune.h"
#endif

namespace gpu
{
    namespace
    {
        // Registers the sync logic touches (Xenia's register_table.inc).
        constexpr uint32_t REG_CP_RB_WPTR = 0x01C5;
        constexpr uint32_t REG_SCRATCH_UMSK = 0x01DC;
        constexpr uint32_t REG_SCRATCH_ADDR = 0x01DD;
        constexpr uint32_t REG_SCRATCH_REG0 = 0x0578;
        constexpr uint32_t REG_SCRATCH_REG7 = 0x057F;
        constexpr uint32_t REG_COHER_STATUS_HOST = 0x0A31;
        constexpr uint32_t REG_VGT_EVENT_INITIATOR = 0x21F9;
        constexpr uint32_t REG_RB_SAMPLE_COUNT_ADDR = 0x2325;
        constexpr uint32_t REG_PA_SC_VIZ_QUERY_STATUS_0 = 0x0C44;
        constexpr uint32_t REG_PA_SC_VIZ_QUERY_STATUS_1 = 0x0C45;

        enum Opcode : uint32_t
        {
            PM4_ME_INIT = 0x48, PM4_NOP = 0x10, PM4_INDIRECT_BUFFER = 0x3F, PM4_INDIRECT_BUFFER_PFD = 0x37,
            PM4_WAIT_FOR_IDLE = 0x26, PM4_WAIT_REG_MEM = 0x3C, PM4_REG_RMW = 0x21, PM4_REG_TO_MEM = 0x3E,
            PM4_MEM_WRITE = 0x3D, PM4_COND_WRITE = 0x45, PM4_EVENT_WRITE = 0x46, PM4_EVENT_WRITE_SHD = 0x58,
            PM4_EVENT_WRITE_EXT = 0x5A, PM4_EVENT_WRITE_ZPD = 0x5B, PM4_DRAW_INDX = 0x22, PM4_DRAW_INDX_2 = 0x36,
            PM4_VIZ_QUERY = 0x23, PM4_SET_CONSTANT = 0x2D, PM4_SET_CONSTANT2 = 0x55, PM4_SET_SHADER_CONSTANTS = 0x56,
            PM4_LOAD_ALU_CONSTANT = 0x2F, PM4_IM_LOAD = 0x27, PM4_IM_LOAD_IMMEDIATE = 0x2B,
            PM4_INVALIDATE_STATE = 0x3B, PM4_SET_BIN_MASK = 0x50, PM4_SET_BIN_SELECT = 0x51,
            PM4_CONTEXT_UPDATE = 0x5E, PM4_INTERRUPT = 0x54, PM4_XE_SWAP = 0x64,
            PM4_SET_BIN_MASK_LO = 0x60, PM4_SET_BIN_MASK_HI = 0x61, PM4_SET_BIN_SELECT_LO = 0x62, PM4_SET_BIN_SELECT_HI = 0x63,
        };

        // How long this thread polls with yields, after its last work or from
        // the start of a WAIT_REG_MEM, before it backs off to 100 us sleeps.
        // Every yield is a wake-up, so on an idle core the window is spent
        // spinning. 2 ms; on macOS 0.5 ms, where its 100 us sleeps are exact
        // (this thread is QoS user-interactive): M1 Pro, 1x, two interleaved
        // rounds, 1.50-1.60 -> 1.41-1.49 cores in races and 0.53 -> 0.43-0.47
        // in the menus, the same fps and no more late frames. iOS too (item
        // #71, cpu/efficiency.h's kCpSpin; NFSMW_EFFICIENCY=0 keeps 2 ms
        // there), and Linux and Android with kCpSpin on: by default on a Steam
        // Deck and the Steam Machine (cpu/efficiency_choice.h's rows). (Windows,
        // whose 100 us sleep takes 1-2 ms, keeps 2 ms until measured.)
        // NFSMW_CP_IDLE_SPIN_US (microseconds) overrides.
        std::chrono::microseconds IdleSpin()
        {
            static const int set = [] {
                const char* v = std::getenv("NFSMW_CP_IDLE_SPIN_US");
                return v && *v ? std::max(0, std::atoi(v)) : -1;
            }();
            if (set >= 0)
                return std::chrono::microseconds(set);
#if (defined(__APPLE__) && TARGET_OS_IOS) || defined(__linux__)
            return std::chrono::microseconds(efficiency::On(efficiency::kCpSpin) ? 500 : 2000);
#elif defined(__APPLE__)
            return std::chrono::microseconds(500);
#else
            return std::chrono::microseconds(2000);
#endif
        }

        // Page-aligned, as is s_history: where the hot arrays fall within a
        // 4 KB page otherwise depends on every global linked before them, and
        // loads that share their low 12 address bits with a recent store wait
        // for it (4K aliasing: ls_bad_status2.stli_other). The play-test
        // report code's buffers moved them and the command processor went
        // from 12.5 to 15 ms in the fly-in, the same instructions at an IPC
        // of 0.94 instead of 1.28.
        alignas(4096) uint32_t s_regs[REGISTER_COUNT];

        std::atomic<uint32_t> s_primaryBuffer{ 0 };  // physical
        uint32_t s_primarySize = 0;                  // bytes
        uint32_t s_readIndex = 0;                    // dwords
        std::atomic<uint32_t> s_readWriteback{ 0 };  // physical, 0 = off
        std::atomic<uint32_t> s_interruptCallback{ 0 };
        std::atomic<uint32_t> s_interruptData{ 0 };
        std::atomic<uint64_t> s_frames{ 0 };
        std::atomic<uint64_t> s_draws{ 0 };
        std::atomic<uint32_t> s_counter{ 0 };        // Xenia's counter_: swaps + vblanks (two threads count)
        uint64_t s_binMask = ~0ull, s_binSelect = ~0ull;
        std::atomic<bool> s_started{ false };
        std::atomic<uint32_t> s_vblanks{ 0 };        // guest vblank interrupts raised
        // The WAIT_REG_MEM being polled past its first check, for the hang
        // watchdog (WaitingSince, DescribeState): since when (steady clock,
        // ns; 0: none), and what it waits for.
        std::atomic<int64_t> s_waitSince{ 0 };
        std::atomic<uint32_t> s_waitInfo{ 0 }, s_waitPoll{ 0 }, s_waitRef{ 0 }, s_waitMask{ 0 };

        // PR #93's waits (cpu/efficiency.h's sync changes; Simonxdd).
        // kCpSync, the worker's park (Park): s_cpPark is 0 while it runs, 1
        // parked, 2 parked with a recording that waits for the GPU queue to
        // get shallower (renderer::SubmitIfDue). A waker publishes its work
        // first (the ring's write pointer, the submit request), then looks at
        // s_cpPark; the worker sets s_cpPark, then looks for work (a
        // sequentially consistent fence on each side): either the worker sees
        // the work, or the waker sees it parked and notifies under the
        // mutex (s_cpWake: it also carries what only the wake itself says, a
        // submission completed).
        std::atomic<int> s_cpPark{ 0 };
        syncwait::EventCount s_cpWake;
        // The longest park, a backstop: each wake source above wakes it, so a
        // park that ends here with work waiting is a wake that never came
        // (counted: cpuuse kCpParkMissed). Simon's 60 s was a test setting
        // (a missed wake shows as a freeze); 20 ms keeps one to about a frame
        // and costs at most 50 wake-ups a second when nothing at all happens.
        constexpr auto kParkBackstop = std::chrono::milliseconds(20);

        // kRegMemSync: the memory the vblank interrupt writes that WAIT_REG_MEMs
        // wait on (the vblank thread finds it: cpu/sync_wait.h), and the
        // interrupts that have run (counted after the handler returned, where
        // s_vblanks moves before it), which the waits on that memory block
        // on. Not only the vblank's: a picture the GPU finishes late, but
        // just after a vblank (within 10% of a refresh), goes on screen at
        // once, and D3D's swap callback, in the command processor's own
        // interrupt, writes what the vblank's writes otherwise. With the
        // vblank's alone counted, such a wait slept on to the next one.
        syncwait::VblankAddresses s_vblankAddresses;
        syncwait::EventCount s_interruptRuns;
        void NoteInterruptRan()
        {
            if (efficiency::On(efficiency::kRegMemSync) || s_interruptRuns.Waiting())
                s_interruptRuns.Notify();
        }
        // The longest one block: vblanks come every 8-33 ms, so this only
        // matters when they stop; the wait's stuck report (1 s) and the hang
        // watchdog still come.
        constexpr auto kVblankBlock = std::chrono::milliseconds(50);

        // Busy time (renderer::g_cpBusyNs) is ring execution not blocked in a
        // wait, accounted at each batch's end and at each swap (mid-batch),
        // so a frame's share of it is exact for hitch reports.
        std::chrono::steady_clock::time_point s_busyFrom;
        uint64_t s_busyWaitFrom = 0;
        void AccountBusy()
        {
            auto now = std::chrono::steady_clock::now();
            uint64_t ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now - s_busyFrom).count());
            renderer::g_cpBusyNs += ns - std::min(ns, renderer::g_cpWaitNs - s_busyWaitFrom);
            s_busyFrom = now;
            s_busyWaitFrom = renderer::g_cpWaitNs;
        }

#ifdef __ANDROID__
        // NFSMW_CP_STATS (gpu/cp_stats.h): the [cpstats] line, every 120
        // frames: the command processor's frame (busy, waits, the rest; CPU,
        // run delay, cycles), what its draws recorded, every thread's CPU.
        void CpStatsLine(uint64_t frame)
        {
            namespace cs = gpu::cpstats;
            constexpr double frames = 120.0;
            static auto lastWall = std::chrono::steady_clock::now();
            static uint64_t lastBusy = 0, lastWait[renderer::CP_WAIT_KINDS] = {}, lastDraws = 0, lastGameWait = 0;
            static cs::CpClocks::Reading lastClk{};
            static cs::Counts lastCounts{};
            static cs::Split lastSplit{};
            static std::vector<cs::ThreadTimes> lastThreads;
            static renderer::Stats lastStats{};
            static bool first = true;
            AccountBusy();
            const auto now = std::chrono::steady_clock::now();
            const cs::CpClocks::Reading clk = cs::g_clocks.Now();
            std::vector<cs::ThreadTimes> threads = cs::ReadThreads();
            const renderer::Stats st = renderer::GetStats();
            const cs::Counts& c = cs::g_counts;
            const cs::Split& sp = cs::g_split;
            const uint64_t draws = s_draws.load(), gameWait = timeline::g_gameWaitNs.load();
            if (!first)
            {
                auto per = [&](uint64_t a, uint64_t b) { return double(a - b) / frames; };
                auto ms = [&](uint64_t a, uint64_t b) { return double(a - b) / 1e6 / frames; };
                const double wallMs = std::chrono::duration<double, std::milli>(now - lastWall).count() / frames;
                double waits[renderer::CP_WAIT_KINDS], waitMs = 0;
                for (uint32_t k = 0; k < renderer::CP_WAIT_KINDS; k++)
                    waitMs += waits[k] = ms(renderer::g_cpWaitKindNs[k], lastWait[k]);
                const double busyMs = ms(renderer::g_cpBusyNs, lastBusy), cpuMs = ms(clk.cpuNs, lastClk.cpuNs);
                const double cycles = per(clk.cycles, lastClk.cycles), instr = per(clk.instructions, lastClk.instructions);
                const double ghz = cpuMs > 0 && cycles > 0 ? cycles / (cpuMs * 1e6) : 0.0;
                cs::Sched cp{}, mainThread{};
                const std::string threadText = cs::ThreadsText(threads, lastThreads, frames, 8, &cp, cs::g_clocks.tid, &mainThread);
                char clocks[200] = "cycles n/a";
                if (cycles > 0)
                    snprintf(clocks, sizeof(clocks), "%.2f Mcycles at %.3f GHz, busy %.2f Mcycles, %.2f M instructions (IPC %.2f)", cycles / 1e6, ghz,
                        busyMs * 1e6 * ghz / 1e6, instr / 1e6, cycles > 0 ? instr / cycles : 0.0);
                char split[240] = "";
                if (cs::Level() >= 2)
                {
                    const double batchMs = ms(sp.batchCpuNs, lastSplit.batchCpuNs), submitMs = ms(sp.submitCpuNs, lastSplit.submitCpuNs);
                    snprintf(split, sizeof(split), " | split: in batches %.2f ms CPU, %.2f Mcycles; submits between batches %.2f ms CPU, %.2f Mcycles; "
                        "the rest (idle loop) %.2f ms CPU", batchMs, per(sp.batchCycles, lastSplit.batchCycles) / 1e6, submitMs,
                        per(sp.submitCycles, lastSplit.submitCycles) / 1e6, cpuMs - batchMs - submitMs);
                }
                const double pushes = per(c.pushSets, lastCounts.pushSets);
                // The window's switches (gpu/cp_tune.h): the frames before this swap.
                namespace ct = gpu::cptune;
                char tune[480];
                static struct { uint64_t reused, reusedBytes, retried; } lastCopies{};
                const ct::CopyTable& cc = ct::g_copies;
                static uint64_t lastConstReused = 0, lastConstCompared = 0, lastNarrowed = 0, lastNarrowedBytes = 0;
                static uint64_t lastGuarded = 0, lastGuardedBytes = 0, lastLearnt = 0, lastTurned = 0;
                const ct::StaticTable& sv = ct::g_static;
                char verify[240] = "";
                if (ct::Verify())
                {
                    const ct::VerifyCounts& v = ct::g_verify;
                    snprintf(verify, sizeof(verify), " | NFSMW_CP_VERIFY: 16-bit choices %llu (%llu differ), conversions %llu (%llu differ), "
                        "texture draws %llu (%llu differ), register runs %llu (%llu differ), index ranges %llu (%llu differ)", (unsigned long long)v.choices,
                        (unsigned long long)v.choicesDiffer, (unsigned long long)v.conversions, (unsigned long long)v.conversionsDiffer,
                        (unsigned long long)v.textureDraws, (unsigned long long)v.textureDiffer, (unsigned long long)v.registerRuns,
                        (unsigned long long)v.registersDiffer, (unsigned long long)v.ranges, (unsigned long long)v.rangesDiffer);
                }
                char statics[440];
                snprintf(statics, sizeof(statics), " | static vertices %u (%.0f ranges guarded, %.0f KB not copied; %.1f learnt, %.2f turned dynamic; "
                    "%llu of %llu verified differ)", gpu::tiler::LevelAt(ct::StaticVertices(), frame - 1), per(sv.guarded, lastGuarded),
                    per(sv.guardedBytes, lastGuardedBytes) / 1024.0, per(sv.learnt, lastLearnt), per(sv.turnedDynamic, lastTurned),
                    (unsigned long long)sv.differed, (unsigned long long)sv.verified);
                strncat(statics, verify, sizeof(statics) - strlen(statics) - 1);
                lastGuarded = sv.guarded;
                lastGuardedBytes = sv.guardedBytes;
                lastLearnt = sv.learnt;
                lastTurned = sv.turnedDynamic;
                snprintf(tune, sizeof(tune), " | tune: const reuse %u (%.0f uploads reused of %.0f compared) | neon indices %u, texture bits %u, neon registers %u, copy reuse %u (%.0f copies, %.0f KB reused, %.2f retried, "
                    "%llu of %llu verified differ), index base %u, narrow copies %u (%.0f copies, %.0f KB not copied)", gpu::tiler::LevelAt(ct::ConstReuse(), frame - 1), per(ct::g_constReused, lastConstReused),
                    per(ct::g_constCompared, lastConstCompared), gpu::tiler::LevelAt(ct::NeonIndices(), frame - 1),
                    gpu::tiler::LevelAt(ct::TextureBits(), frame - 1), gpu::tiler::LevelAt(ct::NeonRegisters(), frame - 1),
                    gpu::tiler::LevelAt(ct::CopyReuse(), frame - 1),
                    per(cc.reused, lastCopies.reused), per(cc.reusedBytes, lastCopies.reusedBytes) / 1024.0, per(cc.retried, lastCopies.retried),
                    (unsigned long long)cc.differed, (unsigned long long)cc.verified, gpu::tiler::LevelAt(ct::IndexBase(), frame - 1),
                    gpu::tiler::LevelAt(ct::NarrowCopies(), frame - 1), per(ct::g_narrowedCopies, lastNarrowed), per(ct::g_narrowedBytes, lastNarrowedBytes) / 1024.0);
                lastNarrowed = ct::g_narrowedCopies;
                lastNarrowedBytes = ct::g_narrowedBytes;
                lastConstReused = ct::g_constReused;
                lastConstCompared = ct::g_constCompared;
                lastCopies.reused = cc.reused;
                lastCopies.reusedBytes = cc.reusedBytes;
                lastCopies.retried = cc.retried;
                fprintf(stderr, "[cpstats] per frame: wall %.2f ms | CP: busy %.2f ms, waits %.2f ms (throttle %.2f, regmem %.2f, shadow %.2f, flush %.2f, "
                    "slot %.2f, pipeline %.2f, suspended %.2f), the rest %.2f ms (idle loop, submits between batches) | CP thread: CPU %.2f ms, "
                    "run delay %.2f ms, %.1f slices, %s%s | recorded: %.1f batches, %.0f draws, %.0f draw calls, %.0f pipelines, %.0f viewports, "
                    "%.0f scissors, %.0f stencil sets, %.0f blend constants, %.0f depth biases, %.0f set 0 binds, %.0f texture sets pushed "
                    "(%.2f descriptors each), %.0f push constants, %.0f index buffers, %.1f passes, %.1f submits, %.0f constant uploads, "
                    "%.0f vertex copies (%.0f KB), %.0f index conversions (%.0f indices) | main: CPU %.2f ms, run delay %.2f ms, "
                    "D3D GPU waits %.2f ms | threads (CPU ms (run delay ms)): %s%s%s | mono %.3f-%.3f s\n",
                    wallMs, busyMs, waitMs, waits[renderer::CP_WAIT_THROTTLE], waits[renderer::CP_WAIT_REGMEM], waits[renderer::CP_WAIT_SHADOW],
                    waits[renderer::CP_WAIT_FLUSH], waits[renderer::CP_WAIT_SLOT], waits[renderer::CP_WAIT_PIPELINE],
                    waits[renderer::CP_WAIT_SUSPENDED], wallMs - busyMs - waitMs, cpuMs, double(cp.delay) / 1e6 / frames,
                    double(cp.slices) / frames, clocks, split, per(c.batches, lastCounts.batches), per(draws, lastDraws),
                    per(c.drawCalls, lastCounts.drawCalls), per(c.pipelines, lastCounts.pipelines), per(c.viewports, lastCounts.viewports),
                    per(c.scissors, lastCounts.scissors), per(c.stencils, lastCounts.stencils), per(c.blends, lastCounts.blends),
                    per(c.biases, lastCounts.biases), per(c.sets, lastCounts.sets), pushes,
                    pushes > 0 ? per(c.pushWrites, lastCounts.pushWrites) / pushes : 0.0, per(c.pushConstants, lastCounts.pushConstants),
                    per(c.indexBinds, lastCounts.indexBinds), per(st.passes, lastStats.passes), per(st.submits, lastStats.submits),
                    per(st.constantUploads, lastStats.constantUploads), per(c.copies, lastCounts.copies),
                    per(c.copyBytes, lastCounts.copyBytes) / 1024.0, per(c.conversions, lastCounts.conversions),
                    per(c.convertedIndices, lastCounts.convertedIndices), double(mainThread.run) / 1e6 / frames,
                    double(mainThread.delay) / 1e6 / frames, ms(gameWait, lastGameWait), threadText.c_str(), tune, statics,
                    std::chrono::duration<double>(lastWall.time_since_epoch()).count(), std::chrono::duration<double>(now.time_since_epoch()).count());
            }
            first = false;
            lastWall = now;
            lastBusy = renderer::g_cpBusyNs;
            std::copy(std::begin(renderer::g_cpWaitKindNs), std::end(renderer::g_cpWaitKindNs), lastWait);
            lastDraws = draws;
            lastGameWait = gameWait;
            lastClk = clk;
            lastCounts = c;
            lastSplit = sp;
            lastThreads = std::move(threads);
            lastStats = st;
        }
#endif

        uint8_t* Physical(uint32_t address)
        {
            return static_cast<uint8_t*>(g_memory.Translate(vmem::Physical().Base() | (address & 0x1FFFFFFF)));
        }

        be<uint32_t>* MmioRegister(uint32_t index)
        {
            return static_cast<be<uint32_t>*>(g_memory.Translate(MMIO_BASE + index * 4));
        }

        uint32_t GpuSwap(uint32_t value, uint32_t endian)
        {
            switch (endian & 3)
            {
            case 1: return ((value << 8) & 0xFF00FF00) | ((value >> 8) & 0x00FF00FF);  // 8in16
            case 2: return ByteSwap(value);                                            // 8in32
            case 3: return (value >> 16) | (value << 16);                             // 16in32
            default: return value;
            }
        }

        // Stores `value` so that the guest (big-endian) reads it after the
        // GPU's endian swap, as xe::store(TranslatePhysical(...)) does in Xenia.
        // Guest stores by the command processor (and the completion thread)
        // go around the write-watch GPU guard: these threads never wait on
        // the GPU they feed.
        void GuestStore(uint32_t address, const void* data, size_t size)
        {
            writewatch::GpuThreadStore(Physical(address), data, size);
        }

        void StoreSwapped(uint32_t address, uint32_t value)
        {
            uint32_t v = GpuSwap(value, address & 3);
            GuestStore(address & ~3u, &v, 4);
        }

        uint32_t LoadSwapped(uint32_t address)
        {
            uint32_t v;
            memcpy(&v, Physical(address & ~3u), 4);
            return GpuSwap(v, address & 3);
        }

        // NFSMW_OCCLUSION_FAKE=<n> (diagnostic, never shipped): every
        // occlusion query END reports n samples passed, so nothing is ever
        // occluded (the sun glare's hypothesis test; 0 or unset: zeros). It
        // overrides NFSMW_OCCLUSION=1, whose [zpd] lines then count nothing:
        // logged.
        const uint32_t s_occlusionFake = [] {
            const char* v = std::getenv("NFSMW_OCCLUSION_FAKE");
            uint32_t samples = v ? uint32_t(std::strtoul(v, nullptr, 0)) : 0u;
            if (samples)
                fprintf(stderr, "[gpu] NFSMW_OCCLUSION_FAKE=%u: every occlusion query END reports %u samples (a diagnostic; "
                    "it overrides NFSMW_OCCLUSION=1)\n", samples, samples);
            return samples;
        }();

        // An END report of `samples`, in the order D3D's GetData needs
        // (gpu/zpd_report.h: B lanes, ZPass_A, then the other A lanes).
        void StoreZpdEnd(uint32_t address, uint32_t samples)
        {
            uint8_t* host = Physical(address);
            writewatch::GpuThreadWrite(host, 32, [host, samples] {
                zpd::StoreEnd(samples, [host](uint32_t offset, uint32_t value) { memcpy(host + offset, &value, 4); });
            });
        }

        // Memory stores of the command stream are deferred to GPU completion
        // (renderer::QueueWrite). The ones still pending are tracked, so that
        // a WAIT_REG_MEM on a value the stream itself will store (D3D's
        // pipeline-drain idiom: EVENT_WRITE_SHD then wait for it) can go on
        // at once: everything recorded after it executes after it in queue
        // order, and its CPU-visible effects are deferred behind it too.
        // Waiting instead drains the whole host GPU queue (5-10 ms, several
        // times a frame). NFSMW_SELF_WAITS=0 waits like the hardware.
        struct PendingStore { uint32_t value; uint64_t sequence; };
        std::mutex s_pendingMutex;
        std::unordered_map<uint32_t, PendingStore> s_pendingStores;  // by physical address
        uint64_t s_pendingSequence = 0;
        const bool s_selfWaits = [] { const char* v = std::getenv("NFSMW_SELF_WAITS"); return !v || v[0] != '0'; }();

        uint64_t AddPending(uint32_t address, uint32_t value)
        {
            std::lock_guard lock(s_pendingMutex);
            uint64_t sequence = ++s_pendingSequence;
            s_pendingStores[address & 0x1FFFFFFC] = { value, sequence };
            return sequence;
        }

        void ClearPending(uint32_t address, uint64_t sequence)
        {
            std::lock_guard lock(s_pendingMutex);
            auto it = s_pendingStores.find(address & 0x1FFFFFFC);
            if (it != s_pendingStores.end() && it->second.sequence == sequence)
                s_pendingStores.erase(it);
        }

        void QueueStores(uint32_t address, std::vector<uint32_t> values)
        {
            std::vector<uint64_t> sequences(values.size());
            {
                std::lock_guard lock(s_pendingMutex);
                for (size_t i = 0; i < values.size(); i++)
                {
                    sequences[i] = ++s_pendingSequence;
                    s_pendingStores[(address + uint32_t(i) * 4) & 0x1FFFFFFC] = { values[i], sequences[i] };
                }
            }
            renderer::QueueWrite([address, values = std::move(values), sequences = std::move(sequences)] {
                std::lock_guard lock(s_pendingMutex);
                for (size_t i = 0; i < values.size(); i++)
                {
                    uint32_t a = address + uint32_t(i) * 4;
                    StoreSwapped(a, values[i]);
                    auto it = s_pendingStores.find(a & 0x1FFFFFFC);
                    if (it != s_pendingStores.end() && it->second.sequence == sequences[i])
                        s_pendingStores.erase(it);
                }
                d3dwaits::NoteStore(address, uint32_t(values.size()) * 4);  // kD3dSync: a D3D wait may poll it (now visible)
            });
        }

        void QueueStore(uint32_t address, uint32_t value)
        {
            QueueStores(address, { value });
        }

        // The value the stream will have stored at `address` once the GPU
        // catches up, if a store to it is pending.
        std::optional<uint32_t> PendingValue(uint32_t address)
        {
            std::lock_guard lock(s_pendingMutex);
            auto it = s_pendingStores.find(address & 0x1FFFFFFC);
            if (it == s_pendingStores.end())
                return std::nullopt;
            return it->second.value;
        }

        // A WAIT_REG_MEM's test (func: info's low 3 bits), as ExecutePacket's.
        bool RegMemMet(uint32_t info, uint32_t value, uint32_t mask, uint32_t ref)
        {
            value &= mask;
            switch (info & 7)
            {
            case 1: return value < ref;
            case 2: return value <= ref;
            case 3: return value == ref;
            case 4: return value != ref;
            case 5: return value >= ref;
            case 6: return value > ref;
            case 7: return true;
            default: return false;
            }
        }

        // The vblank thread, before the interrupt: the memory WAIT_REG_MEM
        // the command processor is in, if one is published and unmet now.
        struct UnmetWait
        {
            bool any = false;
            uint32_t info = 0, poll = 0, ref = 0, mask = 0;
        };
        UnmetWait FindUnmetWait()
        {
            const int64_t since = s_waitSince.load(std::memory_order_acquire);
            if (!since)
                return {};
            UnmetWait w{ true, s_waitInfo.load(std::memory_order_acquire), s_waitPoll.load(std::memory_order_acquire),
                         s_waitRef.load(std::memory_order_acquire), s_waitMask.load(std::memory_order_acquire) };
            if (!(w.info & 0x10) || s_waitSince.load(std::memory_order_acquire) != since)
                return {};  // a register (only this thread changes those), or the fields of another wait
            if (RegMemMet(w.info, LoadSwapped(w.poll), w.mask, w.ref))
                return {};
            return w;
        }

        // kCpSync: whether the ring has commands the worker hasn't run.
        bool HasRingWork()
        {
            uint32_t primary = s_primaryBuffer;
            uint32_t writeIndex = *MmioRegister(REG_CP_RB_WPTR);
            return !(primary == 0 || writeIndex == s_readIndex || writeIndex * 4 >= s_primarySize);
        }

        // kCpSync: the idle worker parks until it is woken (the ring's write
        // pointer moved, a submission was asked for, a submission completed
        // while a recording waits), the recording is due by its age, or the
        // backstop passes. Its caller then does what the idle loop does.
        void Park()
        {
            uint64_t wakes = s_cpWake.Count();
            s_cpPark.store(renderer::RecordingDue() ? 2 : 1);
            std::atomic_thread_fence(std::memory_order_seq_cst);
            // After the flag: a submission that completed before it is seen
            // here, one that completes after it wakes the park.
            renderer::SubmitIfDue();
            const auto due = renderer::RecordingDue();
            if (!due)
                s_cpPark.store(1);
            const auto until = syncwait::ParkDeadline(std::chrono::steady_clock::now(), due, kParkBackstop);
            const uint64_t before = wakes;
            s_cpWake.WaitUntil(wakes, until, [] { return writewatch::g_submitRequested.load() || HasRingWork(); });
            s_cpPark.store(0);
            cpuuse::Count(cpuuse::kCpPark);
            // It ran to its deadline with work waiting that nobody woke it for.
            if (wakes == before && std::chrono::steady_clock::now() >= until && (HasRingWork() || writewatch::g_submitRequested.load()))
                cpuuse::Count(cpuuse::kCpParkMissed);
        }

        void WriteRegister(uint32_t index, uint32_t value)
        {
            if (index >= REGISTER_COUNT)
                return;
            s_regs[index] = value;
            if (index >= 0x4000 && index < 0x4928)  // float/fetch/bool/loop constants
                renderer::g_constantsDirty.store(true, std::memory_order_relaxed);
            if (index >= REG_SCRATCH_REG0 && index <= REG_SCRATCH_REG7)
            {
                // Scratch registers are fences: the CPU sees them (MMIO and
                // the optional memory copy) once the work before is done.
                uint32_t n = index - REG_SCRATCH_REG0;
                bool toMemory = ((1u << n) & s_regs[REG_SCRATCH_UMSK]) != 0;
                uint32_t address = s_regs[REG_SCRATCH_ADDR] + n * 4;
                uint64_t sequence = toMemory ? AddPending(address, value) : 0;
                renderer::QueueWrite([=] {
                    if (toMemory)
                    {
                        be<uint32_t> big = value;
                        GuestStore(address, &big, 4);
                        ClearPending(address, sequence);
                        d3dwaits::NoteStore(address);  // kD3dSync
                    }
                    *MmioRegister(index) = value;
                });
                return;
            }
            else if (index == REG_COHER_STATUS_HOST)
            {
#ifdef __ANDROID__
                gpu::cptune::Release();  // NFSMW_CP_COPY_REUSE: the guest polls it
#endif
                s_regs[index] |= 0x80000000u;
            }
            else if (video::display_gamma::IsLutRegister(index))
            {
                // The display gamma ramp (video/display_gamma.h): stored as
                // any register, and followed for the presenter.
                video::display_gamma::OnRegisterWrite(index, value);
            }
            if (index != REG_CP_RB_WPTR)  // the game owns that one
                *MmioRegister(index) = s_regs[index];
        }

        // A run of registers WriteRegister has nothing special for (it treats
        // only the scratch fences, COHER_STATUS_HOST, the write pointer and
        // the display gamma ramp's registers specially) can be written in bulk.
        bool BulkSafe(uint32_t base, uint32_t count)
        {
            uint32_t end = base + count;
            if (!(renderer::g_cpOpt & renderer::CP_OPT_BULK_REGISTERS) || end > REGISTER_COUNT)
                return false;
            auto hits = [&](uint32_t lo, uint32_t hi) { return base <= hi && end > lo; };
            return !hits(REG_CP_RB_WPTR, REG_CP_RB_WPTR) && !hits(REG_SCRATCH_REG0, REG_SCRATCH_REG7) &&
                !hits(REG_COHER_STATUS_HOST, REG_COHER_STATUS_HOST) &&
                !hits(video::display_gamma::kRegRwMode, video::display_gamma::kRegLutaControl);
        }

        // Runs from register 0x2000 on, which nobody reads where the CPU sees
        // the registers (register_runs.h), are written to s_regs alone.
        const bool s_plainRuns = (renderer::g_cpOpt & renderer::CP_OPT_PLAIN_REGISTERS) != 0;
        void WritePlain(uint32_t base, const uint8_t* src, uint32_t count)
        {
            gpu::runs::Swap(&s_regs[base], src, count);
            if (base < 0x4928 && base + count > 0x4000)  // float/fetch/bool/loop constants
                renderer::g_constantsDirty.store(true, std::memory_order_relaxed);
        }

        // WriteRegister for `count` registers from `src`, big-endian dwords
        // (the ring's or guest memory's bytes, which is also how the MMIO
        // mirror holds them). A heavy frame writes ~600k registers, mostly
        // shader constants in runs.
        void WriteRegistersBulk(uint32_t base, const uint8_t* src, uint32_t count)
        {
            if (s_plainRuns && base >= gpu::runs::kPlain)
                return WritePlain(base, src, count);
            memcpy(MmioRegister(base), src, size_t(count) * 4);
#ifdef __ANDROID__
            if (gpu::cptune::g_on.neonRegisters)  // NFSMW_CP_NEON_REGISTERS
            {
                gpu::cptune::SwapWordsNeon(&s_regs[base], src, count);
                if (gpu::cptune::Verify())  // NFSMW_CP_VERIFY: the registers as the one-at-a-time loop writes them
                {
                    static std::vector<uint32_t> was;
                    was.resize(count);
                    for (uint32_t m = 0; m < count; m++)
                    {
                        uint32_t v;
                        memcpy(&v, src + size_t(m) * 4, 4);
                        was[m] = ByteSwap(v);
                    }
                    gpu::cptune::g_verify.registerRuns++;
                    if (memcmp(was.data(), &s_regs[base], size_t(count) * 4) != 0)
                        gpu::cptune::g_verify.registersDiffer++;
                }
            }
            else
#endif
            for (uint32_t m = 0; m < count; m++)
            {
                uint32_t v;
                memcpy(&v, src + size_t(m) * 4, 4);
                s_regs[base + m] = ByteSwap(v);
            }
            if (base < 0x4928 && base + count > 0x4000)  // float/fetch/bool/loop constants
                renderer::g_constantsDirty.store(true, std::memory_order_relaxed);
        }

        // One host thread per interrupt source, each with its own guest
        // context, as Xenia runs the callback on the GPU/vsync threads.
        void DispatchInterrupt(PPCContext& ctx, uint32_t source, uint32_t cpu)
        {
            timeline::Mark(timeline::Interrupt, source | cpu << 8);
            uint32_t callback = s_interruptCallback;
            if (callback == 0)
                return;
            if (ImportTraceEnabled())
                fprintf(stderr, "[trace t%u] GPU interrupt source %u cpu %u -> %08X\n",
                    GuestThread::GetCurrentThreadId(), source, cpu, callback);
            // Run the handler "on" the target CPU, as Xenia's SetActiveCpu does:
            // the PCR's processor number (r13 + 0x10C) selects D3D's per-CPU state.
            *static_cast<uint8_t*>(g_memory.Translate(ctx.r13.u32 + 0x10C)) = uint8_t(cpu);
            ctx.r3.u64 = source;
            ctx.r4.u64 = s_interruptData;
            g_memory.FindFunction(callback)(ctx, g_memory.base);
        }

        struct Reader
        {
            uint8_t* base;
            uint32_t size;    // bytes (ring size for the primary buffer)
            uint32_t offset;  // bytes
            uint32_t end;     // bytes (write offset)

            uint32_t Available() const { return (end + size - offset) % size + (end == offset ? 0 : 0); }
            uint32_t Read()
            {
                uint32_t v;
                memcpy(&v, base + offset, 4);
                offset += 4;
                if (offset >= size)
                    offset = 0;
                return ByteSwap(v);
            }
            void Skip(uint32_t dwords) { offset = (offset + dwords * 4) % size; }
            uint8_t* Here() const { return base + offset; }
            // The next `dwords` as one contiguous run (nullptr if they wrap);
            // consumes them.
            const uint8_t* Take(uint32_t dwords)
            {
                if (offset + dwords * 4 > size)
                    return nullptr;
                const uint8_t* p = base + offset;
                offset += dwords * 4;
                if (offset >= size)
                    offset = 0;
                return p;
            }
        };

        void ExecuteBuffer(Reader& r, PPCContext& ctx);

        // NFSMW_DUMP_SHADERS=<dir>: save each distinct shader's microcode
        // (guest byte order) as <dir>/<vs|ps>_<hash>.bin for offline work.
        void DumpShader(uint32_t type, const uint32_t* words, uint32_t dwords)
        {
            static const char* dir = std::getenv("NFSMW_DUMP_SHADERS");
            if (dir == nullptr || dwords == 0)
                return;
            static std::mutex mutex;
            static std::unordered_set<uint64_t> seen;
            uint64_t h = 0xCBF29CE484222325ull ^ type;
            for (uint32_t i = 0; i < dwords; i++)
                h = (h ^ words[i]) * 0x100000001B3ull;
            std::lock_guard lock(mutex);
            if (!seen.insert(h).second)
                return;
            char path[512];
            snprintf(path, sizeof(path), "%s/%s_%016llx.bin", dir, type == 0 ? "vs" : "ps", (unsigned long long)h);
            if (FILE* f = fopen(path, "wb"))
            {
                fwrite(words, 4, dwords, f);
                fclose(f);
            }
        }

        // Last packets executed, for diagnosing stuck waits: each one's
        // header and the four words after it, as they stand in the buffer
        // (whether the packet has that many: FormatHistory looks).
        struct PacketRecord { uint32_t header; uint32_t args[4]; };
        alignas(4096) PacketRecord s_history[64];  // (see s_regs)
        uint32_t s_historyPos = 0;

        void Record(uint32_t header, const Reader& r)
        {
            PacketRecord& rec = s_history[s_historyPos++ % 64];
            rec.header = header;
            if (r.offset + sizeof(rec.args) <= r.end)
            {
                memcpy(rec.args, r.base + r.offset, sizeof(rec.args));
                return;
            }
            // Near the end, or where the ring wraps: not a word past the end
            // (the next page may be one the GPU still owes).
            Reader peek = r;
            for (uint32_t& word : rec.args)
                word = peek.offset == r.end ? 0 : ByteSwap(peek.Read());
        }

        // (Also read by a hang report on the watchdog's thread, racily: by
        // then this thread is stuck and the records hold still.)
        std::string FormatHistory()
        {
            std::string text = "[gpu] last packets (oldest first):\n";
            for (uint32_t i = 0; i < 64; i++)
            {
                const PacketRecord& rec = s_history[(s_historyPos + i) % 64];
                if (rec.header == 0)
                    continue;
                uint32_t type = rec.header >> 30, count = ((rec.header >> 16) & 0x3FFF) + 1;
                const auto word = [&](uint32_t n) { return n < count ? ByteSwap(rec.args[n]) : 0; };
                if (type == 3)
                    text += std::format("  type3 op {:02X} count {}: {:08X} {:08X} {:08X} {:08X}\n", (rec.header >> 8) & 0x7F,
                        count, word(0), word(1), word(2), word(3));
                else if (type == 0)
                    text += std::format("  type0 reg {:04X} count {}\n", rec.header & 0x7FFF, count);
            }
            return text;
        }

        void DumpHistory()
        {
            fputs(FormatHistory().c_str(), stderr);
        }

        bool ExecuteType3(Reader& r, uint32_t packet, PPCContext& ctx)
        {
            uint32_t opcode = (packet >> 8) & 0x7F;
            uint32_t count = ((packet >> 16) & 0x3FFF) + 1;

            if ((packet & 1) && ((s_binSelect & s_binMask) == 0 || opcode == PM4_XE_SWAP))
            {
                r.Skip(count);  // predicated packet that doesn't apply
                return true;
            }

            auto compare = [](uint32_t func, uint32_t value, uint32_t ref) {
                switch (func & 7)
                {
                case 1: return value < ref;
                case 2: return value <= ref;
                case 3: return value == ref;
                case 4: return value != ref;
                case 5: return value >= ref;
                case 6: return value > ref;
                case 7: return true;
                default: return false;
                }
            };

            switch (opcode)
            {
            case PM4_NOP:
            {
                // A smackable draw's ownership metadata (game/hfr.cpp, motion_vectors.h): a NOP whose first
                // payload word is 'SBMV'. Anything else is an ordinary NOP. A malformed payload clears
                // ownership rather than leaving the previous smackable's scope open.
                // The metadata is only emitted while motion-vector capture is on or while a scope is
                // still open (its closing packet): skip every other NOP's payload without reading it.
                if (!motionvectors::g_captureRequired.load(std::memory_order_acquire) && !motionvectors::g_smackableScope.generation)
                {
                    r.Skip(count);
                    return true;
                }
                const uint32_t magic = r.Read();
                if (magic != motionvectors::kSmackablePacketMagic)
                {
                    r.Skip(count - 1);
                    return true;
                }
                motionvectors::SmackableScope scope;
                if (count == motionvectors::kSmackablePayloadWords)
                {
                    std::array<uint32_t, motionvectors::kSmackablePayloadWords> words;
                    words[0] = magic;
                    for (size_t i = 1; i < words.size(); ++i)
                        words[i] = r.Read();
                    if (!motionvectors::DecodeSmackableScope(words, scope))
                        scope = {};
                }
                else
                    r.Skip(count - 1);
                motionvectors::SetSmackableScope(scope);
                return true;
            }

            case PM4_ME_INIT:
            case PM4_INVALIDATE_STATE:
            case PM4_CONTEXT_UPDATE:
            case PM4_WAIT_FOR_IDLE:  // we execute in order; idle is implied
                r.Skip(count);
                return true;

            case PM4_INTERRUPT:
            {
                // Raised when the GPU reaches this point: dispatched by the
                // renderer's completion thread (with a guest context of its
                // own) once the work before it has finished, not by draining.
                uint32_t cpuMask = r.Read();
                r.Skip(count - 1);
                renderer::QueueWrite([cpuMask] {
                    // Runs on the completion thread, or right here when the GPU
                    // is idle (this thread already has a guest context).
                    PPCContext* guest = GetPPCContext();
                    if (!guest)
                    {
                        static thread_local GuestThreadContext* interruptThread = new GuestThreadContext(2);
                        guest = &interruptThread->ppcContext;
                    }
                    for (uint32_t n = 0; n < 6; n++)
                        if (cpuMask & (1u << n))
                            DispatchInterrupt(*guest, 1, n);
                    NoteInterruptRan();
                });
                return true;
            }

            case PM4_XE_SWAP:
            {
                motionvectors::ClearSmackableScope();
                r.Read();  // 'SWAP'
                r.Read();  // front buffer (physical); also in the fetch constant
                uint32_t width = r.Read(), height = r.Read();
                // An in-between picture (game/hfr.h): 'HFRB' and its fraction of the
                // step; a step drawn only between: 'HFRR' and its own picture's.
                float between = 0.0f, shift = 0.0f;
                int64_t target = 0;  // the refresh it is for, on a grid that isn't a multiple of 60 Hz
                if (count >= 6)
                {
                    const uint32_t marker = r.Read(), bits = r.Read();
                    float f = 0.0f;
                    memcpy(&f, &bits, 4);
                    if (marker == 0x48465242)
                        between = f;
                    else if (marker == 0x48465252 && f > 0.0f && f < 1.0f)
                        shift = f - 1.0f;
                    if (count >= 8)
                    {
                        const uint64_t hi = r.Read(), lo = r.Read();
                        target = int64_t((hi << 32) | lo);
                        r.Skip(count - 8);
                    }
                    else
                        r.Skip(count - 6);
                }
                else
                    r.Skip(count - 4);
                // VdSwap wrote the front buffer's fetch constant into fetch slot 0.
                // Presented from the GPU without waiting; frame dumps (and the
                // headless case) take the CPU path, which needs the GPU idle
                // (and shows no in-between pictures).
                static const bool dumping = std::getenv("NFSMW_DUMP_FRAMES") != nullptr;
                hfr::NoteSwap(between);
                if (dumping || !renderer::PresentFrontBuffer(&s_regs[0x4800], width, height, between, shift, target))
                {
                    if (between == 0.0f)
                    {
                        renderer::Flush();
                        video::SubmitFrontBuffer(&s_regs[0x4800], width, height);
                    }
                }
                s_counter++;
                timeline::Mark(timeline::Swap);
                uint64_t frame = ++s_frames;
                renderer::OnSwap(frame);
                // Every 120 frames: frame rate and per-frame costs since the last line.
                // Frame times are guest time (guesttime::NowNs: the host's
                // on desktop), so a frame across a suspension isn't a hitch
                // and the frame rate counts only the time the game ran.
                static int64_t lastTime = guesttime::NowNs();
                static renderer::Stats last{};
                static uint64_t lastDraws = 0;
                static writewatch::GuardStats lastGuard{};
                // Stutter: the longest gap between two swaps in the window.
                static int64_t lastSwap = guesttime::NowNs();
                static int64_t overlayTime = guesttime::NowNs();  // the last 30-swap mark
                static double worstMs = 0;
                // HFR (M3): this picture's own cost, in-between and real apart.
                if (hfr::Enabled())
                {
                    static uint64_t pictureCpNs = 0, pictureDraws = 0, picturePasses = 0;
                    AccountBusy();
                    const uint64_t passes = renderer::GetStats().passes, draws = s_draws.load();
                    if (pictureCpNs)
                        hfr::NotePictureCost(between != 0.0f, double(renderer::g_cpBusyNs - pictureCpNs) / 1e6, draws - pictureDraws,
                            passes - picturePasses);
                    pictureCpNs = renderer::g_cpBusyNs;
                    pictureDraws = draws;
                    picturePasses = passes;
                }
                // HFR's load check (game/hfr.cpp): the command processor's
                // and the GPU's time since the last real picture's swap.
                {
                    static uint64_t lastCpNs = 0, lastGpuUs = 0;
                    static bool hadBetween = false;
                    if (between != 0.0f)
                        hadBetween = true;
                    else
                    {
                        AccountBusy();
                        const auto st = renderer::GetStats();
                        const uint64_t gpuUs = st.gpuExecUs;  // execution only (0 without timestamps: the CP's time alone)
                        if (lastCpNs)
                            hfr::NoteFrameCost(double(renderer::g_cpBusyNs - lastCpNs) / 1e6, double(gpuUs - lastGpuUs) / 1e3, hadBetween);
                        lastCpNs = renderer::g_cpBusyNs;
                        lastGpuUs = gpuUs;
                        hadBetween = false;
                    }
                }
                // Game frames: an in-between picture's swap isn't one (its frame is the real picture's).
                if (between == 0.0f)
                {
                    AccountBusy();
                    int64_t swapNow = guesttime::NowNs();
                    double frameMs = double(swapNow - lastSwap) / 1e6;
                    worstMs = std::max(worstMs, frameMs);
                    static uint32_t lastVblanks = 0;
                    uint32_t vblanks = s_vblanks.load();
                    renderer::HitchReport(frame, frameMs, vblanks - lastVblanks);
                    lastVblanks = vblanks;
                    lastSwap = swapNow;
                }
                if (frame % 30 == 0)
                {
                    static uint64_t overlayBusyNs = 0, overlayDraws = 0, overlayGpuUs = 0;
                    // GPU: execution time from timestamps where the device has them.
                    auto st = renderer::GetStats();
                    uint64_t gpuUs = st.gpuExecUs ? st.gpuExecUs : st.gpuBusyUs, draws = s_draws.load();
                    float cpMs = float(double(renderer::g_cpBusyNs - overlayBusyNs) / 1e6 / 30);
                    float gpuMs = float(double(gpuUs - overlayGpuUs) / 1000.0 / 30);
                    float drawsPerFrame = float(double(draws - overlayDraws) / 30);
                    renderer::PublishPerfNumbers({ cpMs, gpuMs, drawsPerFrame });
                    overlayBusyNs = renderer::g_cpBusyNs;
                    overlayDraws = draws;
                    overlayGpuUs = gpuUs;
                    // The same numbers, with the game time they took, for
                    // Frame Rate's Auto (every half second at 60).
                    int64_t costNow = guesttime::NowNs();
                    video::NoteFrameCosts({ double(costNow - overlayTime) / 1e9, 30, cpMs, gpuMs, drawsPerFrame });
                    overlayTime = costNow;
                }
                if (frame % 120 == 0)
                {
                    auto st = renderer::GetStats();
                    auto guard = writewatch::GetGuardStats();
                    // The scaled data path, and the presenter's GPU time per
                    // game frame it post-processed (NFSMW_GPU_TIMING=1): with
                    // the renderer's executing time, the whole GPU frame.
                    auto scaled = renderer::GetScaledStats();
                    auto memory = renderer::GetMemoryStats();
                    auto post = video::GetPostTiming();
                    static renderer::ScaledStats lastScaled{};
                    static renderer::MemoryStats lastMemory{};
                    static video::PostTiming lastPost{};
                    double postFrames = double(std::max<uint64_t>(post.frames - lastPost.frames, 1));
                    int64_t now = guesttime::NowNs();
                    double secs = double(now - lastTime) / 1e9;
                    // CP busy: time in ring batches not blocked on the GPU or the game.
                    static uint64_t lastBusyNs = 0;
                    double cpBusyMs = double(renderer::g_cpBusyNs - lastBusyNs) / 1e6 / 120;
                    double drawsPerFrame = double(s_draws.load() - lastDraws) / 120;
                    lastBusyNs = renderer::g_cpBusyNs;
                    // On screen: frames the presenter dropped or kept up
                    // past their vblanks; the world's steps per game frame.
                    static video::PresentStats lastShown{};
                    static game::FrameTimeStats lastWorld{};
                    auto shown = video::GetPresentStats();
                    auto world = game::GetFrameTimeStats();
                    // The GPU's average clock and power, where Linux says them.
                    double mhz = gpu::clock::AverageMHzSinceLast(), watts = gpu::clock::AverageWattsSinceLast();
                    std::string clockText = mhz > 0.0 ? std::format(", at {:.0f} MHz", mhz) : std::string();
                    if (watts > 0.0)
                        clockText += std::format(", {:.1f} W", watts);
                    // At the end, so parsers of the fields before are untouched:
                    // the device's thermal state (Apple, or NFSMW_THERMAL_SIM),
                    // and Frame Rate Auto's rate.
                    platform::thermal::State thermal = platform::thermal::Current();
                    std::string tailText = (thermal == platform::thermal::State::Unknown ? std::string()
                        : std::format(" | thermal {}", platform::thermal::Name(thermal))) + video::AutoFrameRatePerfText();
                    // Passes a submit cut (gpu/pass_cut.h).
                    if (st.cutPasses != last.cutPasses)
                        tailText += std::format(" | {:.2f} passes cut by a submit (asked {:.2f}, idle {:.2f}, full {:.2f})", double(st.cutPasses - last.cutPasses) / 120,
                            double(st.cutAsked - last.cutAsked) / 120, double(st.cutIdle - last.cutIdle) / 120, double(st.cutFull - last.cutFull) / 120);
                    // NFSMW_WATCH_SUBPAGES in use: its snapshots (write_watch.cpp).
                    // Pool-full evictions, whole-page fallbacks and guest pages
                    // marked for a GPU read are where it loses its gain (which,
                    // for a free-roam run); untile waits, what it costs instead
                    // (gave up: the wait hit its bound, see WaitForGpu).
                    std::string subpagesText = !guard.subpages ? std::string()
                        : std::format(", subpages: {:.1f} opened, {:.1f} clean, {:.1f} changed, {:.1f} evicted ({:.1f} pool full), {:.1f} whole (GPU),"
                            " {:.1f} marked (GPU read), {:.2f} untile waits ({:.2f} gave up)",
                            double(guard.snapOpened - lastGuard.snapOpened) / 120, double(guard.snapClean - lastGuard.snapClean) / 120,
                            double(guard.snapChanged - lastGuard.snapChanged) / 120, double(guard.snapEvicted - lastGuard.snapEvicted) / 120,
                            double(guard.snapFull - lastGuard.snapFull) / 120, double(guard.snapWhole - lastGuard.snapWhole) / 120,
                            double(guard.snapReading - lastGuard.snapReading) / 120, double(guard.snapWaits - lastGuard.snapWaits) / 120,
                            double(guard.snapGaveUp - lastGuard.snapGaveUp) / 120);
                    fprintf(stderr, "[perf] %.1f fps (worst frame %.1f ms) | CP busy %.1f ms/frame (%.2f us/draw) | per frame: %.0f draws (%.0f skipped as later tiles, %.0f constant uploads), %.1f passes, %.1f resolves, %.1f submits, %.1f uploads, GPU busy %.1f ms (executing %.1f ms%s) | guard: %.1f faults (%.1f opened), %.2f stalls, %.2f ms stalled%s | %.0f KB snapshots | shadow: %.0f KB up, %.0f KB back, %.2f waits"
                        " | scaled: %.1f loads, %.0f MB untiled, %.0f MB resolved, %.2f allocations, %.2f evictions, %.2f fallbacks, %.1f stored into textures | post-processing GPU %.2f ms (AA %.2f ms)"
                        " | display: %llu dropped, %llu repeated | world: %llu frames, %llu without a step, %llu with 2+ | late %llu"
                        " | memory: %.0f MB (targets %.0f in %u, textures %.0f in %u, scaled %.0f, front %.0f), device %.0f of %.0f MB,"
                        " image blocks %u (%.0f MB: %.0f MB in %u images), %u spare (%.0f MB), %u images alone (%.0f MB)"
                        " | images: %llu made (%.0f us each), %llu allocations (%.1f ms); blocks: %llu from the spare, %llu allocated here,"
                        " %llu by the memory thread (%.1f ms each), %llu freed%s\n",
                        120.0 / secs, worstMs, cpBusyMs, drawsPerFrame > 0 ? cpBusyMs * 1000.0 / drawsPerFrame : 0.0,
                        drawsPerFrame, double(st.tileSkips - last.tileSkips) / 120,
                        double(st.constantUploads - last.constantUploads) / 120,
                        double(st.passes - last.passes) / 120, double(st.resolves - last.resolves) / 120,
                        double(st.submits - last.submits) / 120, double(st.uploads - last.uploads) / 120,
                        double(st.gpuBusyUs - last.gpuBusyUs) / 1000.0 / 120, double(st.gpuExecUs - last.gpuExecUs) / 1000.0 / 120,
                        clockText.c_str(), double(guard.faults - lastGuard.faults) / 120, double(guard.opened - lastGuard.opened) / 120, double(guard.stalls - lastGuard.stalls) / 120,
                        double(guard.stallUs - lastGuard.stallUs) / 1000.0 / 120, subpagesText.c_str(),
                        double(st.snapshotBytes - last.snapshotBytes) / 1024.0 / 120,
                        double(guard.uploadBytes - lastGuard.uploadBytes) / 1024.0 / 120, double(guard.readbackBytes - lastGuard.readbackBytes) / 1024.0 / 120,
                        double(st.shadowWaits - last.shadowWaits) / 120, double(scaled.loads - lastScaled.loads) / 120,
                        double(scaled.untiledBytes - lastScaled.untiledBytes) / 1048576.0 / 120,
                        double(scaled.resolvedBytes - lastScaled.resolvedBytes) / 1048576.0 / 120,
                        double(scaled.allocations - lastScaled.allocations) / 120, double(scaled.evictions - lastScaled.evictions) / 120,
                        double(scaled.fallbacks - lastScaled.fallbacks) / 120, double(scaled.hosted - lastScaled.hosted) / 120, double(post.totalNs - lastPost.totalNs) / 1e6 / postFrames,
                        double(post.aaNs - lastPost.aaNs) / 1e6 / postFrames,
                        (unsigned long long)(shown.dropped - lastShown.dropped), (unsigned long long)(shown.repeated - lastShown.repeated),
                        (unsigned long long)(world.frames - lastWorld.frames), (unsigned long long)(world.noStep - lastWorld.noStep),
                        (unsigned long long)(world.multiStep - lastWorld.multiStep), (unsigned long long)(st.lateFrames - last.lateFrames),
                        double(memory.targets + memory.textures + memory.scaled + memory.front) / 1048576.0, double(memory.targets) / 1048576.0,
                        memory.targetCount, double(memory.textures) / 1048576.0, memory.textureCount, double(memory.scaled) / 1048576.0,
                        double(memory.front) / 1048576.0, double(memory.deviceUsed) / 1048576.0, double(memory.deviceBudget) / 1048576.0,
                        memory.blocks, double(memory.blockBytes) / 1048576.0, double(memory.rangeBytes) / 1048576.0, memory.ranges,
                        memory.spares, double(memory.spareBytes) / 1048576.0, memory.own, double(memory.ownBytes) / 1048576.0,
                        (unsigned long long)(memory.images - lastMemory.images),
                        memory.images > lastMemory.images ? double(memory.imageNs - lastMemory.imageNs) / 1000.0 / double(memory.images - lastMemory.images) : 0.0,
                        (unsigned long long)(memory.allocations - lastMemory.allocations), double(memory.allocationNs - lastMemory.allocationNs) / 1e6,
                        (unsigned long long)(memory.fromSpare - lastMemory.fromSpare), (unsigned long long)(memory.blocksHere - lastMemory.blocksHere),
                        (unsigned long long)(memory.spareBlocks - lastMemory.spareBlocks),
                        memory.spareBlocks > lastMemory.spareBlocks ? double(memory.spareNs - lastMemory.spareNs) / 1e6 / double(memory.spareBlocks - lastMemory.spareBlocks) : 0.0,
                        (unsigned long long)(memory.blocksFreed - lastMemory.blocksFreed), tailText.c_str());
#ifdef __ANDROID__
                    if (gpu::cpstats::Level())
                        CpStatsLine(frame);
#endif
                    lastMemory = memory;
                    lastShown = shown;
                    lastWorld = world;
                    lastGuard = guard;
                    lastScaled = scaled;
                    lastPost = post;
                    worstMs = 0;
                    lastTime = now;
                    last = st;
                    lastDraws = s_draws.load();
                }
                if (frame == 1 || frame % 300 == 0)
                {
                    auto st = renderer::GetStats();
                    fprintf(stderr, "[gpu] frame %llu (%llu draws so far; rendered %llu, skipped %llu, resolves %llu, "
                        "submits %llu, pipelines %llu, uploads %llu, shaders from cache %llu)\n", (unsigned long long)frame, (unsigned long long)s_draws.load(),
                        (unsigned long long)st.draws, (unsigned long long)st.skipped, (unsigned long long)st.resolves,
                        (unsigned long long)st.submits, (unsigned long long)st.pipelines, (unsigned long long)st.uploads,
                        (unsigned long long)st.shaderCacheHits);
                }
                return true;
            }

            case PM4_INDIRECT_BUFFER:
            case PM4_INDIRECT_BUFFER_PFD:
            {
                uint32_t ptr = r.Read() & 0x1FFFFFFF;
                uint32_t length = r.Read() & 0xFFFFF;
                r.Skip(count - 2);
                Reader ib{ Physical(ptr), length * 4 + 4, 0, length * 4 };  // +4: never wrap
                ExecuteBuffer(ib, ctx);
                return true;
            }

            case PM4_WAIT_REG_MEM:
            {
#ifdef __ANDROID__
                gpu::cptune::Release();  // NFSMW_CP_COPY_REUSE: the guest's own sync point
#endif
                uint32_t info = r.Read(), poll = r.Read(), ref = r.Read(), mask = r.Read(), wait = r.Read();
                r.Skip(count - 5);
                bool memory = (info & 0x10) != 0;
                const bool vblankSync = memory && efficiency::On(efficiency::kRegMemSync);  // PR #93
                std::optional<renderer::CpWaitTimer> waitTimer;  // from the first poll after the submit
                auto waitStart = std::chrono::steady_clock::now();
                // Suspensions so far: one that begins during the wait, even
                // one spent parked in the GPU gate inside Submit() (it closes
                // after the count moves), restarts the wait's clock.
                uint64_t waitEpoch = guesttime::Epoch();
                bool reported = false, submitted = false;
                // NFSMW_TEST_HANG: no wait passes (report/watchdog.cpp).
                if (memory && s_selfWaits && !report::g_testHang.load(std::memory_order_relaxed))
                    if (auto pending = PendingValue(poll); pending && compare(info, *pending & mask, ref))
                        return true;
                while (true)
                {
                    // kRegMemSync: the interrupts run before this look.
                    uint64_t interruptRun = vblankSync ? s_interruptRuns.Count() : 0;
                    uint32_t value = memory ? LoadSwapped(poll) : s_regs[poll % REGISTER_COUNT];
                    if (!memory && poll == REG_COHER_STATUS_HOST)
                    {
                        s_regs[poll] = 0;  // MakeCoherent: nothing to flush in a null GPU
                        value = 0;
                    }
                    if (compare(info, value & mask, ref) && !report::g_testHang.load(std::memory_order_relaxed))
                    {
                        if (submitted)
                        {
                            timeline::Mark(timeline::RegMemEnd, value);
                            s_waitSince.store(0, std::memory_order_relaxed);
                        }
                        break;
                    }
                    // Deferred fence writes may be what the CPU is waiting for
                    // before it produces what we wait for: get them moving.
                    // (Most of these waits, MakeCoherent's, pass at once and
                    // submitted nothing: ~30 command buffers a frame.)
                    if (!submitted)
                    {
                        submitted = true;
                        timeline::Mark(timeline::RegMemBegin, poll);
                        s_waitInfo.store(info, std::memory_order_relaxed);
                        s_waitPoll.store(poll, std::memory_order_relaxed);
                        s_waitRef.store(ref, std::memory_order_relaxed);
                        s_waitMask.store(mask, std::memory_order_relaxed);
                        s_waitSince.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                            waitStart.time_since_epoch()).count(), std::memory_order_release);
                        static const bool logWaits = std::getenv("NFSMW_LOG_REGMEM") != nullptr;
                        static int logged = 0;
                        if (logWaits && logged < 40)
                        {
                            logged++;
                            auto pending = PendingValue(poll);
                            fprintf(stderr, "[regmem] %s %08X func %u value %08X mask %08X ref %08X pending %s%08X | last packets:\n",
                                memory ? "mem" : "reg", poll, info & 7, value, mask, ref, pending ? "" : "none ", pending.value_or(0));
                            DumpHistory();
                        }
                        renderer::Submit();
                        waitTimer.emplace(renderer::CP_WAIT_REGMEM);
                        continue;
                    }
                    if (guesttime::Suspended() || guesttime::Epoch() != waitEpoch)
                    {
                        // What it waits for comes from game threads or the
                        // vblank, which stand still while the game is
                        // suspended: wait for the resume instead of polling,
                        // then count the wait (its stuck report, the hang
                        // watchdog's) from there.
                        waitTimer.reset();
                        {
                            renderer::CpWaitTimer held(renderer::CP_WAIT_SUSPENDED);
                            guesttime::WaitWhileSuspended();
                        }
                        waitEpoch = guesttime::Epoch();
                        waitTimer.emplace(renderer::CP_WAIT_REGMEM);
                        waitStart = std::chrono::steady_clock::now();
                        reported = false;
                        s_waitSince.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                            waitStart.time_since_epoch()).count(), std::memory_order_release);
                        continue;
                    }
                    if (!reported && std::chrono::steady_clock::now() - waitStart > std::chrono::seconds(1))
                    {
                        reported = true;
                        fprintf(stderr, "[gpu] WAIT_REG_MEM stuck >1s: %s %08X, func %u, value %08X & mask %08X vs ref %08X\n",
                            memory ? "memory" : "register", poll, info & 7, value, mask, ref);
                        DumpHistory();
                    }
                    // The guest's wait interval is a hint for hardware polling;
                    // sleeping whole milliseconds per poll added a millisecond
                    // or more to every wait. Spin with yields for IdleSpin()
                    // (2 ms; macOS 0.5 ms), then back off to short sleeps.
                    (void)wait;
                    if (vblankSync && s_vblankAddresses.Contains(poll))
                    {
                        // kRegMemSync (PR #93): memory the vblank interrupt
                        // writes. Block until an interrupt has run since the
                        // look above, at most kVblankBlock, then look again.
                        cpuuse::Count(cpuuse::kRegMemVblank);
                        s_interruptRuns.WaitFor(interruptRun, kVblankBlock);
                        continue;
                    }
                    if (std::chrono::steady_clock::now() - waitStart < IdleSpin())
                    {
                        cpuuse::Count(cpuuse::kCpWaitYield);
                        std::this_thread::yield();
                    }
                    else
                    {
                        cpuuse::Count(cpuuse::kCpWaitSleep);
                        std::this_thread::sleep_for(std::chrono::microseconds(100));
                    }
                }
                return true;
            }

            case PM4_REG_RMW:
            {
                uint32_t info = r.Read(), andMask = r.Read(), orMask = r.Read();
                r.Skip(count - 3);
                uint32_t value = s_regs[info & 0x1FFF];
                value &= (info >> 31) & 1 ? s_regs[andMask & 0x1FFF] : andMask;
                value |= (info >> 30) & 1 ? s_regs[orMask & 0x1FFF] : orMask;
                WriteRegister(info & 0x1FFF, value);
                return true;
            }

            case PM4_REG_TO_MEM:
            {
                uint32_t reg = r.Read(), address = r.Read();
                r.Skip(count - 2);
                uint32_t value = s_regs[reg % REGISTER_COUNT];
                QueueStore(address, value);
                return true;
            }

            case PM4_MEM_WRITE:
            {
                uint32_t address = r.Read();
                std::vector<uint32_t> values(count - 1);
                for (uint32_t& v : values)
                    v = r.Read();
                QueueStores(address, std::move(values));
                return true;
            }

            case PM4_COND_WRITE:
            {
                uint32_t info = r.Read(), poll = r.Read(), ref = r.Read(), mask = r.Read();
                uint32_t writeAddr = r.Read(), data = r.Read();
                r.Skip(count - 6);
                uint32_t value = (info & 0x10) ? LoadSwapped(poll) : s_regs[poll % REGISTER_COUNT];
                if (compare(info, value & mask, ref))
                {
                    if (info & 0x100)
                        QueueStore(writeAddr, data);
                    else
                        WriteRegister(writeAddr, data);
                }
                return true;
            }

            case PM4_EVENT_WRITE:
                WriteRegister(REG_VGT_EVENT_INITIATOR, r.Read() & 0x3F);
                r.Skip(count - 1);
                return true;

            case PM4_EVENT_WRITE_SHD:
            {
                uint32_t initiator = r.Read(), address = r.Read(), value = r.Read();
                r.Skip(count - 3);
                static const bool logFences = std::getenv("NFSMW_LOG_D3D_WAIT") != nullptr;
                if (logFences)
                {
                    static std::unordered_set<uint32_t> seen;
                    if (seen.insert(address).second)
                        fprintf(stderr, "[d3dwait] EVENT_WRITE_SHD fence address %08X (read pointer write-back %08X)\n",
                            address, uint32_t(s_readWriteback));
                }
                WriteRegister(REG_VGT_EVENT_INITIATOR, initiator & 0x3F);
                QueueStore(address, (initiator >> 31) & 1 ? s_counter.load() : value);
                return true;
            }

            case PM4_EVENT_WRITE_EXT:
            {
                uint32_t initiator = r.Read(), address = r.Read();
                r.Skip(count - 2);
                WriteRegister(REG_VGT_EVENT_INITIATOR, initiator & 0x3F);
                renderer::QueueWrite([=] {
                    // Screen extents (8in16): the whole 8192x8192 range, z 0..1.
                    const uint16_t extents[] = { 0, 8192 >> 3, 0, 8192 >> 3, 0, 1 };
                    be<uint16_t> out[6];
                    for (int i = 0; i < 6; i++)
                        out[i] = extents[i];
                    GuestStore(address & ~3u, out, sizeof(out));
                });
                return true;
            }

            case PM4_EVENT_WRITE_ZPD:
            {
                // Occlusion queries: report "finished" with zero samples,
                // unless they are counted.
                WriteRegister(REG_VGT_EVENT_INITIATOR, r.Read() & 0x3F);
                r.Skip(count - 1);
                uint32_t addr = s_regs[REG_RB_SAMPLE_COUNT_ADDR];
                // D3D's reports are 64-byte blocks: BEGIN at +0x20, END at +0.
                // NFSMW_OCCLUSION=1 counts them (an END's report is then the
                // renderer's, stored at GPU completion); the fake overrides it.
                if (addr != 0 && s_occlusionFake && zpd::Classify(addr) == zpd::Kind::End)
                    renderer::QueueWrite([=] { StoreZpdEnd(addr, s_occlusionFake); });
                else if (addr != 0 && (s_occlusionFake || !renderer::ZpassDone(addr)))
                    renderer::QueueWrite([=] {
                        const uint8_t zeros[32] = {};
                        GuestStore(addr, zeros, sizeof(zeros));
                    });
                return true;
            }

            case PM4_DRAW_INDX:
            case PM4_DRAW_INDX_2:
            {
                s_draws++;
                // DRAW_INDX: viz query id, VGT_DRAW_INITIATOR, then VGT_DMA_BASE
                // and VGT_DMA_SIZE for DMA indices. DRAW_INDX_2 has no viz dword.
                uint32_t used = 0;
                if (opcode == PM4_DRAW_INDX)
                {
                    r.Read();
                    used++;
                }
                uint32_t initiator = r.Read();
                used++;
                WriteRegister(0x21FC, initiator);  // VGT_DRAW_INITIATOR
                uint32_t dmaBase = 0, dmaSize = 0;
                if (((initiator >> 6) & 3) == 0 && count >= used + 2)  // SourceSelect::kDMA
                {
                    dmaBase = r.Read();
                    dmaSize = r.Read();
                    used += 2;
                    WriteRegister(0x21FA, dmaBase);  // VGT_DMA_BASE
                    WriteRegister(0x21FB, dmaSize);  // VGT_DMA_SIZE
                }
                r.Skip(count - used);
                renderer::Draw(initiator, dmaBase, dmaSize);
                return true;
            }

            case PM4_VIZ_QUERY:
            {
                uint32_t d = r.Read();
                r.Skip(count - 1);
                uint32_t id = d & 0x3F;
                if (d & 0x100)
                    s_regs[id < 32 ? REG_PA_SC_VIZ_QUERY_STATUS_0 : REG_PA_SC_VIZ_QUERY_STATUS_1] |= 1u << (id & 31);
                return true;
            }

            case PM4_SET_CONSTANT:
            case PM4_LOAD_ALU_CONSTANT:
            {
                uint32_t address = opcode == PM4_LOAD_ALU_CONSTANT ? (r.Read() & 0x3FFFFFFF) : 0;
                uint32_t offsetType = r.Read();
                uint32_t size = opcode == PM4_LOAD_ALU_CONSTANT ? (r.Read() & 0xFFF) : count - 1;
                uint32_t index = offsetType & 0x7FF;
                static constexpr uint32_t bases[] = { 0x4000, 0x4800, 0x4900, 0x4908, 0x2000 };
                uint32_t type = (offsetType >> 16) & 0xFF;
                if (type > 4)
                {
                    r.Skip(opcode == PM4_LOAD_ALU_CONSTANT ? count - 3 : count - 1);
                    return true;
                }
                index += bases[type];
                if (BulkSafe(index, size))
                {
                    if (opcode == PM4_LOAD_ALU_CONSTANT)
                    {
                        WriteRegistersBulk(index, Physical(address), size);
                        r.Skip(count - 3);
                        return true;
                    }
                    if (const uint8_t* run = r.Take(size))
                    {
                        WriteRegistersBulk(index, run, size);
                        return true;
                    }
                }
                for (uint32_t n = 0; n < size; n++, index++)
                    WriteRegister(index, opcode == PM4_LOAD_ALU_CONSTANT
                        ? uint32_t(*reinterpret_cast<be<uint32_t>*>(Physical(address + n * 4)))
                        : r.Read());
                if (opcode == PM4_LOAD_ALU_CONSTANT)
                    r.Skip(count - 3);
                return true;
            }

            case PM4_SET_CONSTANT2:
            case PM4_SET_SHADER_CONSTANTS:
            {
                uint32_t index = r.Read() & 0xFFFF;
                if (BulkSafe(index, count - 1))
                    if (const uint8_t* run = r.Take(count - 1))
                    {
                        WriteRegistersBulk(index, run, count - 1);
                        return true;
                    }
                for (uint32_t n = 0; n < count - 1; n++, index++)
                    WriteRegister(index, r.Read());
                return true;
            }

            case PM4_IM_LOAD:
            {
                uint32_t addrType = r.Read(), startSize = r.Read();
                r.Skip(count - 2);
                const auto* words = reinterpret_cast<const uint32_t*>(Physical(addrType & ~3u));
                DumpShader(addrType & 3, words, startSize & 0xFFFF);
                renderer::LoadShader(addrType & 3, words, startSize & 0xFFFF);
                return true;
            }
            case PM4_IM_LOAD_IMMEDIATE:
            {
                uint32_t type = r.Read(), startSize = r.Read();
                uint32_t size = startSize & 0xFFFF;
                std::vector<uint32_t> words(size);
                for (uint32_t i = 0; i < size; i++)
                {
                    uint32_t v = r.Read();
                    words[i] = ByteSwap(v);  // keep guest (big-endian) order, like IM_LOAD memory
                }
                r.Skip(count - 2 - size);
                DumpShader(type & 3, words.data(), size);
                renderer::LoadShader(type & 3, words.data(), size);
                return true;
            }

            case PM4_SET_BIN_MASK_LO: s_binMask = (s_binMask & ~0xFFFFFFFFull) | r.Read(); r.Skip(count - 1); return true;
            case PM4_SET_BIN_MASK_HI: s_binMask = (s_binMask & 0xFFFFFFFFull) | (uint64_t(r.Read()) << 32); r.Skip(count - 1); return true;
            case PM4_SET_BIN_SELECT_LO: s_binSelect = (s_binSelect & ~0xFFFFFFFFull) | r.Read(); r.Skip(count - 1); return true;
            case PM4_SET_BIN_SELECT_HI: s_binSelect = (s_binSelect & 0xFFFFFFFFull) | (uint64_t(r.Read()) << 32); r.Skip(count - 1); return true;
            case PM4_SET_BIN_MASK: { uint64_t hi = r.Read(); s_binMask = (hi << 32) | r.Read(); r.Skip(count - 2); return true; }
            case PM4_SET_BIN_SELECT: { uint64_t hi = r.Read(); s_binSelect = (hi << 32) | r.Read(); r.Skip(count - 2); return true; }
            }

            static uint32_t s_reported[128];
            if (!s_reported[opcode]++)
                fprintf(stderr, "[gpu] PM4 opcode %02X not handled (skipped, %u dwords)\n", opcode, count);
            r.Skip(count);
            return true;
        }

        void ExecuteBuffer(Reader& reader, PPCContext& ctx)
        {
            // (A reader of its own, which no store to the registers can
            // touch: the compiler needn't read it again after each.)
            Reader r = reader;
            struct Back
            {
                Reader& to;
                const Reader& from;
                ~Back() { to = from; }
            } back{ reader, r };
            while (r.offset != r.end)
            {
                uint32_t packet = r.Read();
                if (packet == 0)
                    continue;
                if ((packet >> 30) != 2)
                    Record(packet, r);
                switch (packet >> 30)
                {
                case 0:  // write `count` registers from `base` (or one register repeatedly)
                {
                    uint32_t count = ((packet >> 16) & 0x3FFF) + 1;
                    uint32_t base = packet & 0x7FFF;
                    if (s_plainRuns && gpu::runs::Plain(packet, base, count, REGISTER_COUNT))
                        if (const uint8_t* run = r.Take(count))
                        {
                            WritePlain(base, run, count);
                            break;
                        }
                    bool one = (packet >> 15) & 1;
                    if (!one && BulkSafe(base, count))
                        if (const uint8_t* run = r.Take(count))
                        {
                            WriteRegistersBulk(base, run, count);
                            break;
                        }
                    for (uint32_t m = 0; m < count; m++)
                        WriteRegister(one ? base : base + m, r.Read());
                    break;
                }
                case 1:  // two registers
                {
                    uint32_t a = r.Read(), b = r.Read();
                    WriteRegister(packet & 0x7FF, a);
                    WriteRegister((packet >> 11) & 0x7FF, b);
                    break;
                }
                case 2:  // filler
                    break;
                case 3:
                    ExecuteType3(r, packet, ctx);
                    break;
                }
            }
        }

        void Worker()
        {
#ifdef __APPLE__
            // The idle poll sleeps 100 us at a time; at the default QoS macOS
            // coalesces those timers into ~10 ms wake-ups, leaving the GPU
            // starved with recorded work pending.
            pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
            writewatch::t_gpuThread = true;
            renderer::t_commandProcessor = true;
            SetHostThreadName("nfsmw-cp");
#ifdef __ANDROID__
            if (gpu::cpstats::Level())
                gpu::cpstats::g_clocks.OpenOnThisThread();  // NFSMW_CP_STATS: this thread's counters
#endif
            // Dense scenes are limited by this thread. On the Steam Machine the
            // scheduler left it on a 3.5 GHz core, or on the sibling of a
            // spinning game thread, while those held the 4.8 GHz cores.
            hostcpu::UseReservedCore("command processor");
            GuestThreadContext thread(2);
            PPCContext& ctx = thread.ppcContext;
            renderer::Initialize(s_regs);
            (void)efficiency::On(efficiency::kCpSpin);  // reads NFSMW_EFFICIENCY now: its [efficiency] line at the start
            auto lastWork = std::chrono::steady_clock::now();
            while (true)
            {
                uint32_t primary = s_primaryBuffer;
                uint32_t writeIndex = *MmioRegister(REG_CP_RB_WPTR);
                if (primary == 0 || writeIndex == s_readIndex || writeIndex * 4 >= s_primarySize)
                {
                    // Kicks come in bursts and the game often waits on their
                    // results: poll with yields for IdleSpin() (2 ms; macOS
                    // 0.5 ms) after the last work, then back off to short
                    // sleeps.
                    // No new commands: whatever is recorded goes out now (the
                    // game may be waiting on a fence in it).
#ifdef __ANDROID__
                    const auto idleSubmitStart = gpu::cpstats::SplitStart();  // NFSMW_CP_STATS=2
#endif
                    renderer::SubmitRequested();  // a guest thread waits on recorded work
                    renderer::SubmitIfDue();
#ifdef __ANDROID__
                    gpu::cpstats::SplitEnd(idleSubmitStart, gpu::cpstats::g_split.submitCpuNs, gpu::cpstats::g_split.submitCycles);
#endif
                    // The game is suspended: its threads stand still, so
                    // wait for the resume rather than poll all the while.
                    if (guesttime::Suspended())
                    {
                        guesttime::WaitWhileSuspended();
                        lastWork = std::chrono::steady_clock::now();
                        continue;
                    }
                    if (efficiency::On(efficiency::kCpSync))
                    {
                        Park();  // PR #93: until woken, due or the backstop
                        continue;
                    }
                    if (std::chrono::steady_clock::now() - lastWork < IdleSpin())
                    {
                        cpuuse::Count(cpuuse::kCpIdleYield);
                        std::this_thread::yield();
                    }
                    else
                    {
                        cpuuse::Count(cpuuse::kCpIdleSleep);
                        std::this_thread::sleep_for(std::chrono::microseconds(100));
                    }
                    continue;
                }
                s_regs[REG_CP_RB_WPTR] = writeIndex;
                Reader r{ Physical(primary), s_primarySize, s_readIndex * 4, writeIndex * 4 };
                timeline::Mark(timeline::BatchBegin, (writeIndex - s_readIndex) & (s_primarySize / 4 - 1));
                s_busyFrom = std::chrono::steady_clock::now();
                s_busyWaitFrom = renderer::g_cpWaitNs;
#ifdef __ANDROID__
                gpu::cpstats::g_counts.batches++;
                const auto batchStart = gpu::cpstats::SplitStart();  // NFSMW_CP_STATS=2
#endif
                ExecuteBuffer(r, ctx);
                AccountBusy();
#ifdef __ANDROID__
                gpu::cptune::Release();  // NFSMW_CP_COPY_REUSE: the read pointer moves
                gpu::cpstats::SplitEnd(batchStart, gpu::cpstats::g_split.batchCpuNs, gpu::cpstats::g_split.batchCycles);
                const auto submitStart = gpu::cpstats::SplitStart();
#endif
                backoff::NoteGpuProgress();  // ring space freed, maybe idle: a D3D GPU wait may poll for it
                timeline::Mark(timeline::BatchEnd);
                renderer::SubmitRequested();
                renderer::SubmitIfIdle();
#ifdef __ANDROID__
                gpu::cpstats::SplitEnd(submitStart, gpu::cpstats::g_split.submitCpuNs, gpu::cpstats::g_split.submitCycles);
#endif
                s_readIndex = writeIndex;
                // The read pointer is fetch progress (as on the hardware), not
                // completion: everything the batch needs has been consumed or
                // copied, so its ring space is free now. D3D tracks resource
                // lifetimes with fences, which stay deferred to GPU completion.
                if (uint32_t wb = s_readWriteback)
                    *reinterpret_cast<be<uint32_t>*>(Physical(wb)) = writeIndex;
                d3dwaits::NoteReadPointer();  // kD3dSync: a D3D wait for ring space may poll it
                lastWork = std::chrono::steady_clock::now();
            }
        }

        // One line for the vblank lock's state (on changes, and each minute),
        // and how late the last minute's vblanks fired.
        void LogVblank(const video::VblankLock::Status& s, const video::VblankTiming& timing, const char* timer)
        {
            const video::RefreshEstimate& d = s.display;
            std::string line;
            if (s.locked && d.multiple >= 2)
            {
                // Every 2nd-4th refresh of a 120-240 Hz display (video/vblank_lock.h),
                // and how long new frames stayed on screen since the lock.
                const uint64_t frames = s.even + s.shorter + s.longer;
                line = std::format("locked to every {} refresh of the display: {:.4f} Hz, the vblank at {:.4f} Hz (fit {} presents over {:.1f} s, "
                    "rms {:.2f} ms, {} set aside); vblank {:.2f} ms before its refresh, error {:+.3f} ms; vblank to screen {:.1f} ms (median), "
                    "to ready {:.1f} ms (99%); new frames shown on the refresh {} after their vblank's ({}); on screen for {} refreshes "
                    "{:.2f}%, fewer {}, more {} (of {})",
                    d.multiple == 2 ? "2nd" : d.multiple == 3 ? "3rd" : "4th", 1e9 / d.periodNs, 1e9 / s.periodNs, d.samples, d.spanNs / 1e9,
                    d.rmsNs / 1e6, d.rejected, s.leadNs / 1e6, s.errorNs / 1e6, s.latencyNs / 1e6, s.readyNs / 1e6, d.multiple + s.extra,
                    s.extraChanges == 0 ? std::string("the next, as at first")
                        : s.extraMissed ? std::format("later: {} of the last 120 missed theirs", s.extraMissed)
                                        : std::string("earlier: the last 600 were ready in time for it"),
                    d.multiple, frames ? 100.0 * double(s.even) / double(frames) : 0.0, s.shorter, s.longer, frames);
            }
            else if (s.locked)
                line = std::format("locked to the display: {:.4f} Hz (fit {} presents over {:.1f} s, rms {:.2f} ms, {} set aside); "
                    "vblank {:.2f} ms before its refresh, error {:+.3f} ms; vblank to screen {:.1f} ms (median), to present {:.1f} ms (99%); {} slips",
                    1e9 / d.periodNs, d.samples, d.spanNs / 1e9, d.rmsNs / 1e6, d.rejected, s.leadNs / 1e6, s.errorNs / 1e6,
                    s.latencyNs / 1e6, s.readyNs / 1e6, s.slips);
            else if (s.follows)
                line = std::format("free-running every {:.3f} ms: the display follows the vblank (variable refresh?), "
                    "so there is no refresh to lock to", s.periodNs / 1e6);
            else if (d.samples)
                line = std::format("free-running every {:.3f} ms; display {}: {:.4f} Hz (fit {} presents over {:.1f} s, rms {:.2f} ms, {} set aside{})",
                    s.periodNs / 1e6, d.valid ? "measured (lock off)" : "not accepted", 1e9 / d.periodNs, d.samples, d.spanNs / 1e9,
                    d.rmsNs / 1e6, d.rejected, d.multiple >= 2 ? std::format("; fitted as {} refreshes a vblank", d.multiple) : std::string());
            else
                line = std::format("free-running every {:.3f} ms", s.periodNs / 1e6);
            if (video::VblankTiming::Summary t = timing.Summarize(); t.count)
                line += std::format("; timer {}: vblanks late {:.2f} ms (median), {:.2f} ms (99%), {:.2f} ms at most, handler {:.2f} ms (99%)",
                    timer, t.lateMedianNs / 1e6, t.late99Ns / 1e6, t.lateMaxNs / 1e6, t.handler99Ns / 1e6);
            fprintf(stderr, "[vblank] %s\n", line.c_str());
        }

        void Vsync()
        {
            SetHostThreadName("nfsmw-vsync");  // (Linux would give it its creator's name, nfsmw-main)
            // Woken on time (video/vblank_timer.h): on macOS an ordinary
            // thread's sleeps ran up to 9 ms late.
            const video::VblankTimer timer = video::ChosenVblankTimer();
            const bool realtime = video::PrepareVblankThread(timer, 16'666'667);
            const char* timerName = video::VblankTimerName(timer, realtime);
            video::VblankTiming timing;
            GuestThreadContext thread(2);
            using namespace std::chrono;
            video::VblankLock& clock = video::GuestVblank();
            auto now = [] { return int64_t(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count()); };
            // The time suspended that `next` has been moved on for. Kept
            // across vblanks and changed only with a shift, so a suspension
            // that begins and ends while this thread is elsewhere (in the
            // guest's interrupt handler, say) still moves the next vblank.
            // Both taken while running (a boot thread can start this one in
            // a suspension): `next` is a host time at which `paused` held.
            int64_t next, paused;
            do
            {
                guesttime::WaitWhileSuspended();
                paused = guesttime::PausedNs();
                next = now();
            } while (guesttime::Suspended() || guesttime::PausedNs() != paused);
            bool locked = false;
            uint64_t slips = 0, count = 0, holdChanges = 0;
            while (true)
            {
                next = clock.Next(next);
                for (int k = video::GuestVblankDivider(); k > 1; k--)  // Frame Rate 30: every other refresh
                    next = clock.Next(next);
                // To the vblank in guest time: a suspension before it moves
                // it on by exactly the time suspended, so the guest sees one
                // ordinary period across it, and no vblank fires, queues or
                // is replayed meanwhile.
                while (true)
                {
                    std::this_thread::sleep_until(steady_clock::time_point(nanoseconds(next)));
                    guesttime::WaitWhileSuspended();
                    int64_t nowPaused = guesttime::PausedNs();
                    if (nowPaused == paused)
                        break;
                    next += nowPaused - paused;
                    paused = nowPaused;
                    clock.Resumed();
                }
                const int64_t fired = now();
                video::NoteGuestVblank(fired);
                s_counter++;
                s_vblanks++;
                // kRegMemSync (PR #93): a memory wait unmet before the
                // interrupt and met after it waits on the vblank; the waits
                // blocked on vblanks go on once the interrupt has run.
                const bool vblankSync = efficiency::On(efficiency::kRegMemSync);
                const UnmetWait unmet = vblankSync ? FindUnmetWait() : UnmetWait{};
                DispatchInterrupt(thread.ppcContext, 0, 2);
                if (unmet.any && RegMemMet(unmet.info, LoadSwapped(unmet.poll), unmet.mask, unmet.ref) && s_vblankAddresses.NoteMet(unmet.poll))
                    fprintf(stderr, "[regmem] %08X is written by the vblank interrupt: waits on it block until an interrupt has run "
                        "(NFSMW_EFFICIENCY regmemsync)\n", unmet.poll & 0x1FFFFFFC);
                NoteInterruptRan();
                timing.Add(fired - next, now() - fired);
                auto status = clock.GetStatus();
                if (status.locked != locked || status.slips != slips || status.extraChanges != holdChanges || ++count % 3600 == 0)
                {
                    LogVblank(status, timing, timerName);
                    locked = status.locked;
                    slips = status.slips;
                    holdChanges = status.extraChanges;
                }
            }
        }

        void StartOnce()
        {
            if (s_started.exchange(true))
                return;
            // Registers Xenia returns fixed values for (GraphicsSystem::ReadRegister).
            WriteRegister(0x0F00, 0x08100748);  // RB_EDRAM_TIMING
            WriteRegister(0x0F01, 0x0000200E);  // RB_BC_CONTROL
            WriteRegister(0x194C, 0x000002D0);  // D1MODE_V_COUNTER
            WriteRegister(0x1951, 0x00000001);  // interrupt status: vblank
            WriteRegister(0x1961, 0x050002D0);  // D1MODE_VIEWPORT_SIZE
            std::thread(Worker).detach();
            std::thread(Vsync).detach();
        }
    }

    void InitializeRingBuffer(uint32_t guestAddress, uint32_t sizeLog2)
    {
        s_primarySize = 1u << (sizeLog2 + 3);
        s_readIndex = 0;
        s_primaryBuffer = guestAddress & 0x1FFFFFFF;
        fprintf(stderr, "[gpu] ring buffer %08X, %u bytes\n", guestAddress, s_primarySize);
        StartOnce();
    }

    void EnableReadPointerWriteBack(uint32_t guestAddress, uint32_t blockSizeLog2)
    {
        s_readWriteback = guestAddress & 0x1FFFFFFF;
    }

    void WakeCommandProcessor()
    {
        // The work is published before this call (the write pointer: a guest
        // store; the submit request): the fence orders it before the look at
        // s_cpPark, as Park orders its flag before its look for work.
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (s_cpPark.load() == 0)
            return;
        s_cpWake.Notify();
    }

    void NoteSubmissionDone()
    {
        if (s_cpPark.load() == 2)
            WakeCommandProcessor();
    }

    void SetInterruptCallback(uint32_t callback, uint32_t userData)
    {
        s_interruptData = userData;
        s_interruptCallback = callback;
        fprintf(stderr, "[gpu] interrupt callback %08X (data %08X)\n", callback, userData);
    }

    uint64_t FrameCount()
    {
        return s_frames;
    }

    int64_t WaitingSince()
    {
        return s_waitSince.load(std::memory_order_acquire);
    }

    std::string DescribeState()
    {
        std::string text;
        if (int64_t since = s_waitSince.load(std::memory_order_acquire))
        {
            uint32_t info = s_waitInfo.load(std::memory_order_relaxed), poll = s_waitPoll.load(std::memory_order_relaxed);
            bool memory = (info & 0x10) != 0;
            uint32_t value = memory ? LoadSwapped(poll) : s_regs[poll % REGISTER_COUNT];
            static const char* const kFunc[8] = { "never", "<", "<=", "==", "!=", ">=", ">", "always" };
            double seconds = double(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count() - since) / 1e9;
            text += std::format("In a WAIT_REG_MEM for {:.1f} s: {} {:08X}: value {:08X} & mask {:08X} {} ref {:08X}{}\n",
                seconds, memory ? "memory" : "register", poll, value, s_waitMask.load(), kFunc[info & 7], s_waitRef.load(),
                report::g_testHang.load() ? " (NFSMW_TEST_HANG)" : "");
        }
        else
            text += "Not in a WAIT_REG_MEM.\n";
        text += std::format("Frames {}, draws {}, guest vblanks {}; ring buffer {:08X} ({} bytes), read index {} of write index {}\n",
            s_frames.load(), s_draws.load(), s_vblanks.load(), s_primaryBuffer.load(), s_primarySize, s_readIndex,
            uint32_t(*MmioRegister(REG_CP_RB_WPTR)));
        text += FormatHistory();
        // Where the GPU is: what it was given and hasn't finished.
        if (std::string gpu = renderer::DescribeGpu(); !gpu.empty())
            text += "GPU:\n" + gpu;
        return text;
    }
}

// The game's ring buffer update (D3D's kick: the write pointer's store to the
// command processor's register). PR #93 (Simonxdd): with kCpSync the parked
// command processor is woken here, right after the store, instead of finding
// the new commands at its next poll.
SB_HOOK(sub_82596A20)
{
    SB_ORIGINAL(sub_82596A20)(ctx, base);
    gpu::WakeCommandProcessor();
}
