// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Synchronisation exports on top of kernel/dispatcher. Signatures and
// return values follow Xenia's xboxkrnl_threading.cc.
#include <stdafx.h>
#include "dispatcher.h"
#include "function.h"
#include <cpu/caller_register.h>
#include <cpu/guest_thread.h>
#include <cpu/guest_time.h>
#include <cpu/backoff.h>
#include <cpu/host_cpu.h>
#include <cpu/efficiency.h>
#include <cpu/sync_wait.h>
#include <region/region.h>
#include <report/cpu_use.h>
#include "frame_sync.h"

using namespace dispatcher;

namespace
{
    constexpr uint32_t STATUS_OBJECT_TYPE_MISMATCH = 0xC0000024;

    template<typename T>
    T* FromHandle(uint32_t handle)
    {
        if (handle == GUEST_INVALID_HANDLE_VALUE || !IsKernelObject(handle))
            return nullptr;
        return dynamic_cast<T*>(GetKernelObject(handle));
    }

    // Named objects (OBJECT_ATTRIBUTES with a name) aren't supported yet;
    // make their first use visible instead of silently creating a new one.
    void CheckUnnamed(const XOBJECT_ATTRIBUTES* attributes, const char* who)
    {
        if (attributes != nullptr && attributes->Name.get() != 0)
            fprintf(stderr, "[sync] %s: named objects are not supported yet (creating an unnamed one)\n", who);
    }

    uint32_t WaitHandles(std::span<const be<uint32_t>> handles, bool waitAll, const be<int64_t>* timeout)
    {
        std::vector<Waitable*> objects;
        for (uint32_t h : handles)
        {
            Waitable* w = WaitableFromHandle(h);
            if (w == nullptr)
                return STATUS_INVALID_HANDLE;
            objects.push_back(w);
        }
        return WaitForObjects(objects, waitAll, Deadline(timeout));
    }
}

// ---- Events ------------------------------------------------------------------

uint32_t NtCreateEvent(be<uint32_t>* handle, XOBJECT_ATTRIBUTES* attributes, uint32_t eventType, uint32_t initialState)
{
    CheckUnnamed(attributes, "NtCreateEvent");
    // eventType: 0 = NotificationEvent (manual reset), 1 = SynchronizationEvent.
    *handle = GetKernelHandle(CreateKernelObject<EventObject>(eventType == 0, initialState != 0));
    return STATUS_SUCCESS;
}

uint32_t KeSetEvent(XKEVENT* event, uint32_t increment, uint32_t wait)
{
    return static_cast<EventObject*>(BindDispatcherHeader(*event))->Set();
}

uint32_t KeResetEvent(XKEVENT* event)
{
    return static_cast<EventObject*>(BindDispatcherHeader(*event))->Reset();
}

uint32_t KePulseEvent(XKEVENT* event, uint32_t increment, uint32_t wait)
{
    return static_cast<EventObject*>(BindDispatcherHeader(*event))->Pulse();
}

uint32_t NtSetEvent(uint32_t handle, be<uint32_t>* previousState)
{
    auto* e = FromHandle<EventObject>(handle);
    if (e == nullptr)
        return STATUS_INVALID_HANDLE;
    bool previous = e->Set();
    if (previousState)
        *previousState = previous;
    return STATUS_SUCCESS;
}

uint32_t NtClearEvent(uint32_t handle)
{
    auto* e = FromHandle<EventObject>(handle);
    if (e == nullptr)
        return STATUS_INVALID_HANDLE;
    e->Reset();
    return STATUS_SUCCESS;
}

uint32_t NtPulseEvent(uint32_t handle, be<uint32_t>* previousState)
{
    auto* e = FromHandle<EventObject>(handle);
    if (e == nullptr)
        return STATUS_INVALID_HANDLE;
    bool previous = e->Pulse();
    if (previousState)
        *previousState = previous;
    return STATUS_SUCCESS;
}

// ---- Semaphores ----------------------------------------------------------------

void KeInitializeSemaphore(XKSEMAPHORE* semaphore, uint32_t count, uint32_t limit)
{
    // Guest-embedded: initialise the header; the host object binds on first use.
    semaphore->Header.Type = 5;
    semaphore->Header.SignalState = count;
    semaphore->Header.WaitListHead.Flink = 0;
    semaphore->Header.WaitListHead.Blink = 0;
    semaphore->Limit = limit;
}

uint32_t KeReleaseSemaphore(XKSEMAPHORE* semaphore, uint32_t increment, uint32_t adjustment, uint32_t wait)
{
    int32_t previous = 0;
    auto* s = static_cast<SemaphoreObject*>(BindDispatcherHeader(semaphore->Header));
    uint32_t status = s->Release(int32_t(adjustment), &previous);
    assert(status == STATUS_SUCCESS && "KeReleaseSemaphore past its limit");
    return uint32_t(previous);
}

uint32_t NtCreateSemaphore(be<uint32_t>* handle, XOBJECT_ATTRIBUTES* attributes, uint32_t count, uint32_t limit)
{
    CheckUnnamed(attributes, "NtCreateSemaphore");
    *handle = GetKernelHandle(CreateKernelObject<SemaphoreObject>(int32_t(count), int32_t(limit)));
    return STATUS_SUCCESS;
}

uint32_t NtReleaseSemaphore(uint32_t handle, uint32_t releaseCount, be<uint32_t>* previousCount)
{
    auto* s = FromHandle<SemaphoreObject>(handle);
    if (s == nullptr)
        return STATUS_INVALID_HANDLE;
    int32_t previous = 0;
    uint32_t status = s->Release(int32_t(releaseCount), &previous);
    if (previousCount)
        *previousCount = uint32_t(previous);
    return status;
}

// ---- Mutants -------------------------------------------------------------------

uint32_t NtCreateMutant(be<uint32_t>* handle, XOBJECT_ATTRIBUTES* attributes, uint32_t initialOwner)
{
    CheckUnnamed(attributes, "NtCreateMutant");
    *handle = GetKernelHandle(CreateKernelObject<MutantObject>(initialOwner != 0));
    return STATUS_SUCCESS;
}

uint32_t NtReleaseMutant(uint32_t handle, be<uint32_t>* previousCount)
{
    auto* m = FromHandle<MutantObject>(handle);
    if (m == nullptr)
        return STATUS_INVALID_HANDLE;
    int32_t previous = 0;
    uint32_t status = m->Release(&previous);
    // Xenia notes the second argument is unused by titles it has seen.
    return status;
}

// ---- Timers --------------------------------------------------------------------

uint32_t NtCreateTimer(be<uint32_t>* handle, XOBJECT_ATTRIBUTES* attributes, uint32_t timerType)
{
    CheckUnnamed(attributes, "NtCreateTimer");
    *handle = GetKernelHandle(CreateKernelObject<TimerObject>(timerType));
    return STATUS_SUCCESS;
}

uint32_t NtSetTimerEx(uint32_t handle, be<int64_t>* dueTime, uint32_t apcRoutine, uint32_t apcMode,
    uint32_t apcContext, uint32_t resume, uint32_t periodMs, be<uint32_t>* previousState)
{
    auto* t = FromHandle<TimerObject>(handle);
    if (t == nullptr)
        return STATUS_INVALID_HANDLE;
    if (apcRoutine != 0)
    {
        // Timer APCs need an APC queue on the target thread; make the first
        // use loud rather than never calling the routine.
        fprintf(stderr, "[sync] NtSetTimerEx with an APC routine (%08X) is not supported yet\n", apcRoutine);
        assert(false && "timer APC routines are not implemented");
    }
    bool previous = t->Set(Deadline(dueTime), periodMs);
    if (previousState)
        *previousState = previous;
    return STATUS_SUCCESS;
}

uint32_t NtCancelTimer(uint32_t handle, be<uint32_t>* currentState)
{
    auto* t = FromHandle<TimerObject>(handle);
    if (t == nullptr)
        return STATUS_INVALID_HANDLE;
    bool state = t->Cancel();
    if (currentState)
        *currentState = state;
    return STATUS_SUCCESS;
}

// ---- Waits ---------------------------------------------------------------------

uint32_t KeWaitForSingleObject(XDISPATCHER_HEADER* object, uint32_t waitReason, uint32_t waitMode,
    uint32_t alertable, be<int64_t>* timeout)
{
    Waitable* w = BindDispatcherHeader(*object);
    if (w == nullptr)
        return STATUS_INVALID_PARAMETER;
    return WaitForObjects({ &w, 1 }, false, Deadline(timeout));
}

uint32_t KeWaitForMultipleObjects(uint32_t count, xpointer<XDISPATCHER_HEADER>* objects, uint32_t waitType,
    uint32_t waitReason, uint32_t waitMode, uint32_t alertable, be<int64_t>* timeout, void* waitBlocks)
{
    std::vector<Waitable*> list;
    for (uint32_t i = 0; i < count; i++)
    {
        Waitable* w = BindDispatcherHeader(*objects[i]);
        if (w == nullptr)
            return STATUS_INVALID_PARAMETER;
        list.push_back(w);
    }
    // waitType: 0 = WaitAll, 1 = WaitAny.
    return WaitForObjects(list, waitType == 0, Deadline(timeout));
}

uint32_t NtWaitForSingleObjectEx(uint32_t handle, uint32_t waitMode, uint32_t alertable, be<int64_t>* timeout)
{
    be<uint32_t> h = handle;
    return WaitHandles({ &h, 1 }, false, timeout);
}

uint32_t NtWaitForMultipleObjectsEx(uint32_t count, be<uint32_t>* handles, uint32_t waitType, uint32_t waitMode,
    uint32_t alertable, be<int64_t>* timeout)
{
    return WaitHandles({ handles, count }, waitType == 0, timeout);
}

uint32_t NtSignalAndWaitForSingleObjectEx(uint32_t signalHandle, uint32_t waitHandle, uint32_t alertable,
    uint32_t unknown, be<int64_t>* timeout)
{
    KernelObject* signal = IsKernelObject(signalHandle) ? GetKernelObject(signalHandle) : nullptr;
    if (auto* e = dynamic_cast<EventObject*>(signal))
        e->Set();
    else if (auto* s = dynamic_cast<SemaphoreObject*>(signal))
        s->Release(1, nullptr);
    else if (auto* m = dynamic_cast<MutantObject*>(signal))
        m->Release(nullptr);
    else
        return STATUS_OBJECT_TYPE_MISMATCH;
    be<uint32_t> h = waitHandle;
    return WaitHandles({ &h, 1 }, false, timeout);
}

// ---- Delays --------------------------------------------------------------------

uint32_t KeDelayExecutionThread(uint32_t waitMode, uint32_t alertable, be<int64_t>* interval)
{
    auto deadline = Deadline(interval);
    if (!deadline || *deadline <= guesttime::NowNs())
    {
        // While the game is suspended a polling loop would spin through it
        // (no guest time passes, so what it polls for can't come): park.
        guesttime::WaitWhileSuspended();

        // Sleep(0) polling loops: one game thread (g2) spent ~90% of a core
        // in them, 60% of it in sched_yield, and kept one of the Steam
        // Machine's two fast cores (see hostcpu::ReserveFastCore). After 1 ms
        // of back-to-back zero delays each one sleeps 100 us instead (a new
        // poll starts exact). Linux and Apple (see backoff.h).
        // NFSMW_SLEEP0_BACKOFF=0 always yields.
        backoff::ZeroDelay(backoff::kSleep0);
    }
    else
        guesttime::SleepUntil(*deadline);  // longer by any suspension
    return STATUS_SUCCESS;
}

uint32_t NtYieldExecution()
{
    guesttime::WaitWhileSuspended();  // as KeDelayExecutionThread's polls
    // Only counted (NFSMW_BACKOFF_LOG): the career start's menus and race
    // made no such call (2026-10-25, M1 Pro), so it still just yields.
    backoff::CountYield();
    std::this_thread::yield();
    return STATUS_SUCCESS;
}

GUEST_FUNCTION_HOOK(__imp__NtCreateEvent, NtCreateEvent);
GUEST_FUNCTION_HOOK(__imp__KeSetEvent, KeSetEvent);
GUEST_FUNCTION_HOOK(__imp__KeResetEvent, KeResetEvent);
GUEST_FUNCTION_HOOK(__imp__KePulseEvent, KePulseEvent);
GUEST_FUNCTION_HOOK(__imp__NtSetEvent, NtSetEvent);
GUEST_FUNCTION_HOOK(__imp__NtClearEvent, NtClearEvent);
GUEST_FUNCTION_HOOK(__imp__NtPulseEvent, NtPulseEvent);
GUEST_FUNCTION_HOOK(__imp__KeInitializeSemaphore, KeInitializeSemaphore);
GUEST_FUNCTION_HOOK(__imp__KeReleaseSemaphore, KeReleaseSemaphore);
GUEST_FUNCTION_HOOK(__imp__NtCreateSemaphore, NtCreateSemaphore);
GUEST_FUNCTION_HOOK(__imp__NtReleaseSemaphore, NtReleaseSemaphore);
GUEST_FUNCTION_HOOK(__imp__NtCreateMutant, NtCreateMutant);
GUEST_FUNCTION_HOOK(__imp__NtReleaseMutant, NtReleaseMutant);
GUEST_FUNCTION_HOOK(__imp__NtCreateTimer, NtCreateTimer);
GUEST_FUNCTION_HOOK(__imp__NtSetTimerEx, NtSetTimerEx);
GUEST_FUNCTION_HOOK(__imp__NtCancelTimer, NtCancelTimer);
GUEST_FUNCTION_HOOK(__imp__KeWaitForSingleObject, KeWaitForSingleObject);
GUEST_FUNCTION_HOOK(__imp__KeWaitForMultipleObjects, KeWaitForMultipleObjects);
GUEST_FUNCTION_HOOK(__imp__NtWaitForSingleObjectEx, NtWaitForSingleObjectEx);
GUEST_FUNCTION_HOOK(__imp__NtWaitForMultipleObjectsEx, NtWaitForMultipleObjectsEx);
GUEST_FUNCTION_HOOK(__imp__NtSignalAndWaitForSingleObjectEx, NtSignalAndWaitForSingleObjectEx);
GUEST_FUNCTION_HOOK(__imp__KeDelayExecutionThread, KeDelayExecutionThread);
GUEST_FUNCTION_HOOK(__imp__NtYieldExecution, NtYieldExecution);

// ---- The frame hand-over (PR #93, Simonxdd) ------------------------------------
// With the game rendering on two threads (races, cutscenes: game/hfr.cpp's
// kRenderThreaded) the game thread records each frame's passes and the XEX's
// entry thread plays them back, handing over with Sleep(0) loops (sub_8262D790:
// Sleep, here KeDelayExecutionThread's zero delay) on one word of .data
// (0x82A2CF40, hfr.cpp's kFramePlaying, where it is on every disc): the
// player (sub_82441B60, Sleep's call returning to 0x82441BBC) polls while it
// is 0, until the game thread sets it as it starts a frame (sub_82441EF0, which
// then calls sub_824454F8, returning to 0x82441FB8, for the rest of its work); the
// game thread's next frame (sub_82441DB0, returning to 0x82441E4C) polls while
// it is 1, until the player clears it (then calls sub_8262DC20, returning to
// 0x82441CC4, and comes back to its wait). With cpu/efficiency.h's
// kYieldSync each side blocks instead, until the other side's change:
// sub_8262DC20's hook at that call (the word just cleared) and the player's
// return to its wait, sub_824454F8's hook at that call (the word just set) and
// sub_82441EF0's return notify. A block
// lasts at most kHandOverBlock; then the game looks at the word again (one
// that ends there with the word changed is a notify that never came: cpuuse
// kYieldMissedPlayer, kYieldMissedGame). The return addresses go through
// region::Addr (the PAL discs' are their own); the word is found from the
// game's own register, as it does.
namespace
{
    constexpr auto kHandOverBlock = std::chrono::milliseconds(2);
    syncwait::EventCount s_handOver;
    std::atomic<bool> s_handOverShutdown{ false };

    uint32_t LoadWord(uint8_t* base, uint32_t ea)
    {
        return __atomic_load_n(reinterpret_cast<uint32_t*>(base + ea), __ATOMIC_ACQUIRE);
    }

    // The other side changed the word (a guest store just before): wake a
    // blocked side. The count moves either way while kYieldSync is on (a side
    // about to block sees it); with it off only a side still blocked from
    // before (NFSMW_EFFICIENCY_AB) is woken.
    void HandOverChanged()
    {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (efficiency::On(efficiency::kYieldSync) || s_handOver.Waiting())
            s_handOver.Notify();
    }

    void HandOverBlock(uint8_t* base, uint32_t ea, syncwait::HandOverSide side)
    {
        auto met = [&] { return s_handOverShutdown.load(std::memory_order_relaxed) || syncwait::HandOverMet(side, LoadWord(base, ea)); };
        uint64_t seen = s_handOver.Count();  // before the look: a notify after it ends the block at once
        if (met())
            return;
        cpuuse::Count(cpuuse::kYieldBlock);
        const uint64_t before = seen;
        if (s_handOver.WaitFor(seen, kHandOverBlock, met) && seen == before && met() && !s_handOverShutdown.load(std::memory_order_relaxed))
            cpuuse::Count(side == syncwait::HandOverSide::Worker ? cpuuse::kYieldMissedPlayer : cpuuse::kYieldMissedGame);  // changed, and nobody said so
    }
}

void FrameSyncShutdown()
{
    s_handOverShutdown.store(true);
    s_handOver.Notify();
}

// Sleep(ms): the hand-over's two polls block (kYieldSync); every other Sleep,
// and both with it off, are the game's own.
SB_HOOK(sub_8262D790)
{
    if (efficiency::On(efficiency::kYieldSync) && !s_handOverShutdown.load(std::memory_order_relaxed))
    {
        static const uint32_t playerWait = region::Addr(0x82441BBC), gameWait = region::Addr(0x82441E4C);
        if (ctx.lr == playerWait)  // the player, at its wait for the next frame
        {
            guesttime::WaitWhileSuspended();  // as KeDelayExecutionThread's polls
            HandOverChanged();                // back at its wait: it cleared the word
            HandOverBlock(base, SB_CALLER_REGISTER(0x82441BBC, r27).u32 - 12480, syncwait::HandOverSide::Worker);
            return;
        }
        if (ctx.lr == gameWait)  // the game thread, waiting for the frame before to be played
        {
            guesttime::WaitWhileSuspended();
            HandOverBlock(base, SB_CALLER_REGISTER(0x82441E4C, r31).u32 - 12480, syncwait::HandOverSide::Main);
            return;
        }
    }
    SB_ORIGINAL(sub_8262D790)(ctx, base);
}

// The game thread starts a frame: the word set, the player may go.
SB_HOOK(sub_82441EF0)
{
    SB_ORIGINAL(sub_82441EF0)(ctx, base);
    HandOverChanged();
}

// The game thread has just set the word and calls this for the rest of its
// frame's work (the HFR passes among it): the player may go now, not when that
// returns.
SB_HOOK(sub_824454F8)
{
    static const uint32_t afterSet = region::Addr(0x82441FB8);
    if (ctx.lr == afterSet)
        HandOverChanged();
    SB_ORIGINAL(sub_824454F8)(ctx, base);
}

// The player has just cleared the word (its frame played) and calls this
// (a profiling marker: nothing it does touches the word) before it goes back
// to its wait: the game thread may go now, not at the player's next Sleep.
SB_HOOK(sub_8262DC20)
{
    static const uint32_t afterClear = region::Addr(0x82441CC4);
    if (ctx.lr == afterClear)
        HandOverChanged();
    SB_ORIGINAL(sub_8262DC20)(ctx, base);
}

// ---- Waiting for a file request ------------------------------------------------
// The game's file library does its work on threads of its own (sub_8261EA18).
// A thread that needs a request's result (sub_8261D610, sub_8261D6B0 and
// sub_8261D740: r3 the request, its status at +4, 0 until it's done) looks at
// the status and, at 0, takes a lock and waits for the library's condition. The
// file thread sets the status and signals the condition without that lock, so
// a request that ends between the look and the wait signals nobody, and the
// game waits for good: the next request's end would wake it, but the thread
// that would make one is this one. The console's waiting thread kept its core
// and was always there first. Here it can lose it in between: about one race
// in 2,500 of our test runs froze as it began to load (the menu's music being
// closed), on macOS, SteamOS and Windows. So wait here first, with a count
// that can't miss an end (cpu/sync_wait.h); the game's own look then finds the
// request done, and its wait is never reached.
namespace
{
    constexpr auto kRequestSlice = std::chrono::milliseconds(50);  // a backstop: every end notifies
    syncwait::EventCount s_requestEnded;

    void WaitForRequest(uint8_t* base, uint32_t request)
    {
        syncwait::BlockUntilDone(s_requestEnded, [&] { return LoadWord(base, request + 4) != 0; }, [] {},
            std::chrono::steady_clock::time_point::max(), kRequestSlice);
    }
}

SB_HOOK(sub_8261D610)  // r4: the time limit; 0 there: just look
{
    if (LoadWord(base, ctx.r4.u32) != 0)
        WaitForRequest(base, ctx.r3.u32);
    SB_ORIGINAL(sub_8261D610)(ctx, base);
}

SB_HOOK(sub_8261D6B0)
{
    WaitForRequest(base, ctx.r3.u32);
    SB_ORIGINAL(sub_8261D6B0)(ctx, base);
}

SB_HOOK(sub_8261D740)
{
    WaitForRequest(base, ctx.r3.u32);
    SB_ORIGINAL(sub_8261D740)(ctx, base);
}

// The library's condition signalled: a file thread ended a request (or was
// given one; a look too many costs nothing).
SB_HOOK(sub_8262BE68)
{
    SB_ORIGINAL(sub_8262BE68)(ctx, base);
    s_requestEnded.Notify();
}

// Critical regions disable normal kernel APC delivery. We don't deliver
// APCs yet (their first use asserts), so there is nothing to disable.
void KeEnterCriticalRegion() {}
void KeLeaveCriticalRegion() {}

GUEST_FUNCTION_HOOK(__imp__KeEnterCriticalRegion, KeEnterCriticalRegion);
GUEST_FUNCTION_HOOK(__imp__KeLeaveCriticalRegion, KeLeaveCriticalRegion);

// Ends the calling thread: unwinds to GuestThread::Start, which then marks the
// thread finished (waking waiters) and exits it.
void ExTerminateThread(uint32_t exitStatus)
{
    throw GuestThreadExit{ exitStatus };
}

GUEST_FUNCTION_HOOK(__imp__ExTerminateThread, ExTerminateThread);
