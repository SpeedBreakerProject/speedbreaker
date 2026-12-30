// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
//
// Does every recompiled function do the same in the form that
// scripts/local_registers.py gives it as in XenonRecomp's? (run.py writes the
// other sources, builds and runs this.)
//
// Every function runs three times from the same start: XenonRecomp's code twice
// (runs 0 and 1), then the rewritten code (run 2). The guest's memory and the
// registers which the script says the function reads of its caller's are the
// same in all three. Every other register and the unused stack hold rubbish,
// another in run 1. Each call is a stand-in that does what the script says of
// the called function: it looks at the registers that one may read and writes
// those it surely writes, now and then those it may write: sensible values where
// callers read them afterwards, rubbish elsewhere. A trace holds every store
// into the guest's memory, every label passed and every call with the registers
// handed over. What runs 0 and 1 agree on, in the traces and in the registers at
// the end, run 2 must have too. Where they don't agree, the function made
// something of a value it isn't supposed to look at: counted, not compared.
//
// So a function that passes keeps to what the script says about it, towards its
// callers and towards the functions it calls, as XenonRecomp's code does. With
// all of them passing, the whole program does.
//
//   registers_test <part> <parts> <seeds> [<first seed> [<file>]]
//       every <parts>-th function from <part> on; the places passed go to <file>
//   registers_test =<function> 1 <seeds> [<first seed>]
//       one function, with both traces up to the first difference
#include "table.h"
// (guest.h sends these to the test; here they are what they always are)
#undef memset
#undef longjmp
#undef setjmp
#undef simde_mm_store_si128
#undef __sync_bool_compare_and_swap

#include <sys/mman.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <csetjmp>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace
{

// --- The registers, by local_registers.py's numbers ---------------------------

constexpr int kF = 32, kV = 64, kCr = 192, kCtr = 200, kCarry = 201, kReserved = 202, kRegisters = 203;

#define R(n) &PPCContext::r##n
PPCRegister PPCContext::*const kR[32] = { R(0), R(1), R(2), R(3), R(4), R(5), R(6), R(7), R(8), R(9), R(10),
    R(11), R(12), R(13), R(14), R(15), R(16), R(17), R(18), R(19), R(20), R(21), R(22), R(23), R(24), R(25),
    R(26), R(27), R(28), R(29), R(30), R(31) };
#undef R
#define F(n) &PPCContext::f##n
PPCRegister PPCContext::*const kFloat[32] = { F(0), F(1), F(2), F(3), F(4), F(5), F(6), F(7), F(8), F(9), F(10),
    F(11), F(12), F(13), F(14), F(15), F(16), F(17), F(18), F(19), F(20), F(21), F(22), F(23), F(24), F(25),
    F(26), F(27), F(28), F(29), F(30), F(31) };
#undef F
PPCCRRegister PPCContext::*const kCondition[8] = { &PPCContext::cr0, &PPCContext::cr1, &PPCContext::cr2,
    &PPCContext::cr3, &PPCContext::cr4, &PPCContext::cr5, &PPCContext::cr6, &PPCContext::cr7 };

// (v0 to v127 lie in a row)
PPCVRegister& Vector(PPCContext& c, int n)
{
    return (&c.v0)[n];
}

// What a register holds; b is the second half of a vector.
struct Value
{
    uint64_t a, b;
    bool operator==(const Value&) const = default;
};

Value Get(PPCContext& c, int r)
{
    if (r < kF)
        return { (c.*kR[r]).u64, 0 };
    if (r < kV)
        return { (c.*kFloat[r - kF]).u64, 0 };
    if (r < kCr)
        return { Vector(c, r - kV).u64[0], Vector(c, r - kV).u64[1] };
    if (r < kCtr)
    {
        const PPCCRRegister& k = c.*kCondition[r - kCr];
        return { uint64_t(k.lt | k.gt << 8 | k.eq << 16 | k.so << 24), 0 };
    }
    return { r == kCtr ? c.ctr.u64 : r == kCarry ? c.xer.ca : c.reserved.u64, 0 };
}

void Set(PPCContext& c, int r, Value v)
{
    if (r < kF)
        (c.*kR[r]).u64 = v.a;
    else if (r < kV)
        (c.*kFloat[r - kF]).u64 = v.a;
    else if (r < kCr)
    {
        Vector(c, r - kV).u64[0] = v.a;
        Vector(c, r - kV).u64[1] = v.b;
    }
    else if (r < kCtr)
    {
        PPCCRRegister& k = c.*kCondition[r - kCr];
        k.lt = v.a & 1;
        k.gt = v.a >> 8 & 1;
        k.eq = v.a >> 16 & 1;
        k.so = 0;
    }
    else if (r == kCtr)
        c.ctr.u64 = v.a;
    else if (r == kCarry)
        c.xer.ca = v.a & 1;
    else
        c.reserved.u64 = v.a;
}

std::string NameOf(int r)
{
    if (r < kF)
        return "r" + std::to_string(r);
    if (r < kV)
        return "f" + std::to_string(r - kF);
    if (r < kCr)
        return "v" + std::to_string(r - kV);
    if (r < kCtr)
        return "cr" + std::to_string(r - kCr);
    return r == kCtr ? "ctr" : r == kCarry ? "xer" : "reserved";
}

bool Within(int r, int first, int last)
{
    return r >= first && r <= last;
}
bool Fixed(int r) // the stack pointer and the two that never change
{
    return r == 1 || r == 2 || r == 13;
}
bool Result(int r) // r3, f1, v1
{
    return r == 3 || r == kF + 1 || r == kV + 1;
}
bool Argument(int r) // r3-r10, f1-f13, v1-v13
{
    return Within(r, 3, 10) || Within(r, kF + 1, kF + 13) || Within(r, kV + 1, kV + 13);
}
bool Kept(int r) // r14-r31, f14-f31
{
    return Within(r, 14, 31) || Within(r, kF + 14, kF + 31);
}
bool KeptVector(int r) // v14-v31, v64-v127
{
    return Within(r, kV + 14, kV + 31) || Within(r, kV + 64, kV + 127);
}
bool KeptCondition(int r) // cr2-cr4
{
    return Within(r, kCr + 2, kCr + 4);
}
bool Volatile(int r) // what any call may change
{
    return !Fixed(r) && !Kept(r) && !KeptVector(r) && !KeptCondition(r);
}

// --- Random values ------------------------------------------------------------

uint64_t s_seed;
const Facts* s_facts; // the function that is running

uint64_t Mix(uint64_t x)
{
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ x >> 30) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ x >> 27) * 0x94D049BB133111EBull;
    return x ^ x >> 31;
}

uint64_t Random(uint64_t a, uint64_t b, uint64_t c = 0)
{
    return Mix(Mix(Mix(a) ^ b) ^ c);
}

// A number the function compares something with.
int Compared(uint64_t x)
{
    return compared[s_facts->numbers + x % s_facts->numberCount];
}

uint32_t Pointer(uint64_t x)
{
    return 0x40000000u | (uint32_t(x) & 0x0FFFFFF0u) | ((x >> 32 & 7) == 0 ? uint32_t(x >> 40 & 0xC) : 0);
}

// Pointers that lie close to each other, in one place for each seed.
uint32_t Near(uint64_t x)
{
    return (0x40000000u | (uint32_t(Mix(s_seed + 31)) & 0x0FFFFF00u)) + 4 * uint32_t(x % 24);
}

float SmallFloat(uint64_t x)
{
    return (x & 7) == 0 ? float(int(x >> 8 & 3) - 1) : float(int32_t(x >> 16 & 0xFFFFF) - 0x80000) / 1024.0f;
}

// A value of a kind that register may hold.
Value Sensible(int r, uint64_t x)
{
    const uint64_t y = Mix(x);
    if (r == kCarry)
        return { x & 1, 0 };
    if (r == kCtr)
        return { (x & 3) ? 1 + (y & 7) : Pointer(y), 0 };
    if (Within(r, kF, kV - 1))
    {
        PPCRegister f;
        f.f64 = (x & 31) == 0 ? double(int32_t(y >> 32)) * 1.000000001 : double(SmallFloat(y));
        return { f.u64, 0 };
    }
    if (Within(r, kV, kCr - 1))
    {
        PPCVRegister v;
        for (int i = 0; i < 4; i++)
        {
            const uint64_t z = Random(x, i);
            if ((x & 7) == 0)
                v.u32[i] = uint32_t(z);
            else
                v.f32[i] = SmallFloat(z);
        }
        return { v.u64[0], v.u64[1] };
    }
    if (Within(r, kCr, kCr + 7))
        return { x & 0x010101, 0 };
    switch (x % 16)
    {
    case 0:
        return { 0, 0 };
    case 1:
    case 2:
    case 3:
        return { uint64_t(int64_t(Compared(y))), 0 };
    case 4:
        return { y % 24, 0 };
    case 5:
        return { y & 0xFFFF, 0 };
    case 6:
        return { ~0ull, 0 };
    case 7:
        return { uint64_t(int64_t(int32_t(y))), 0 };
    case 8:
        return { y, 0 };
    case 9:
    case 10:
    case 11:
        return { Near(y), 0 };
    default:
        return { Pointer(y), 0 };
    }
}

// Rubbish. In run 1 every bit is another (of a float: the value), so whatever a
// function makes of it differs too. In run 2 it is run 0's: a yes or no made of
// rubbish on which runs 0 and 1 agree by chance would otherwise count against
// the rewritten code.
Value Rubbish(int r, uint64_t x, int run)
{
    if (Within(r, kF, kV - 1))
    {
        PPCRegister f;
        f.f64 = double(int64_t(x >> 11) - (int64_t(1) << 52)) / double(1 << 30) + (run == 1 ? 7000000.5 : 0.0);
        return { f.u64, 0 };
    }
    if (Within(r, kV, kCr - 1))
    {
        PPCVRegister v;
        for (int i = 0; i < 4; i++)
        {
            const float f = float(int32_t(Random(x, i) >> 8 & 0x3FFFFF) - 0x200000) / 1024.0f;
            v.f32[i] = run == 1 ? f + 5000.5f : f;
        }
        return { v.u64[0], v.u64[1] };
    }
    const uint64_t y = run == 1 ? ~x : x;
    return { r == kCarry ? y & 1 : Within(r, kCr, kCr + 7) ? y & 0x010101 : y, 0 };
}

// A word of the guest's memory.
uint32_t Word(uint64_t x)
{
    const uint64_t y = Mix(x);
    PPCRegister f;
    switch (x % 16)
    {
    case 0:
    case 1:
    case 2:
        return 0;
    case 3:
    case 4:
    case 5:
        return uint32_t(y % 20);
    case 6:
        return uint32_t(y);
    case 7:
    case 8:
    case 9:
        f.f32 = SmallFloat(y);
        return f.u32;
    case 10:
        return 0xFFFFFFFFu;
    default:
        return Pointer(y);
    }
}

// --- One run ------------------------------------------------------------------

struct Event
{
    uint32_t kind, id; // kind: LABEL ... of guest.h, with the size of a store << 8
    uint64_t value;
};
constexpr uint32_t kMaxEvents = 6000;

struct Run
{
    std::vector<Event> trace = std::vector<Event>(kMaxEvents);
    uint32_t events = 0, calls = 0, hooks = 0, times = 0;
    int end = 0; // 0: it returned; else why it stopped
    bool returnSaved = false;
    // It wrote over a register it had saved on its stack (a local array with an
    // impossible index), or read one there as something else: the rewritten code
    // keeps those elsewhere, so such a run says nothing.
    bool spoilt = false;
    PPCContext in, out;
    // A register that a call may change and this time didn't: nobody may count on
    // its value any more, but it may still be looked at as an argument.
    Value old[kCr];
    bool stale[kCr];
};
Run s_runs[3];
Run* s_run;
int s_number;            // which of the three
uint32_t s_stack;        // the stack pointer the function starts with
sigjmp_buf s_stop;
volatile sig_atomic_t s_inside;
volatile uint64_t s_started;

// The guest's 4 GB: one megabyte again and again, and a stack of its own.
uint8_t* s_base;
constexpr uint32_t kWindow = 1u << 20, kStackLow = 0x70000000, kStackHigh = 0x71000000, kStackTop = 0x70F00000;
constexpr uint32_t kBelow = 4096; // so much of the stack below the caller's is the function's own

bool OnStack(uint32_t a)
{
    return a >= kStackLow && a < kStackHigh;
}
bool OwnStack(uint32_t a)
{
    return a >= s_stack - kBelow && a < s_stack;
}

struct Undo
{
    uint32_t a, n;
    uint8_t was[16];
};
std::vector<Undo> s_undo;

struct Place
{
    uint32_t a, n;
};
std::vector<Place> s_slots;    // where this run saved registers of its caller's
std::vector<uint32_t> s_saved; // where run 0 saved r14-r31 and f14-f31

// What the stand-ins of run 0 wrote into the function's own stack frame; those
// of the other runs write the same.
struct Fill
{
    uint32_t call, a, n;
};
std::vector<Fill> s_fills;

std::unordered_set<uint32_t> s_places; // labels passed and calls made (their return addresses + 1)
bool s_notePlaces;

void Push(uint32_t kind, uint32_t id, uint64_t value)
{
    if (s_run->events >= kMaxEvents)
    {
        s_run->end = LIMIT;
        siglongjmp(s_stop, 1);
    }
    s_run->trace[s_run->events++] = { kind, id, value };
}

void KeepOld(uint32_t a, uint32_t n)
{
    Undo u;
    u.a = a;
    u.n = n;
    memcpy(u.was, s_base + a, n);
    s_undo.push_back(u);
}

// The words of the guest's memory this run has seen. Addresses that share a
// place in the window count as one.
struct Known
{
    std::vector<uint32_t> slot = std::vector<uint32_t>(1 << 16);
    std::vector<uint32_t> used;

    bool Add(uint32_t a) // -> whether it is the first time
    {
        const uint32_t word = (OnStack(a) ? a : a & (kWindow - 1)) >> 2;
        for (uint32_t h = (word * 2654435761u) >> 16;; h = (h + 1) & 0xFFFF)
        {
            if (slot[h] == word + 1)
                return false;
            if (slot[h] == 0)
            {
                if (used.size() > 40000)
                    return false;
                slot[h] = word + 1;
                used.push_back(h);
                return true;
            }
        }
    }
    void Clear()
    {
        for (uint32_t h : used)
            slot[h] = 0;
        used.clear();
    }
} s_known;

bool Touches(const Place& p, uint32_t a, uint32_t n)
{
    return a < p.a + p.n && p.a < a + n;
}

// A store that isn't a saved register of the caller's.
void Overwrites(uint32_t a, uint32_t n)
{
    if (OnStack(a))
        for (const Place& p : s_slots)
            if (Touches(p, a, n))
                s_run->spoilt = true;
}

void SavesRegister(uint32_t a, uint32_t n)
{
    for (const Place& p : s_slots)
        if (p.a == a)
            return;
    Overwrites(a, n);
    s_slots.push_back({ a, n });
}

void Written(uint32_t a, uint32_t n)
{
    if (!OwnStack(a))
        for (uint64_t o = a & ~3u; o < uint64_t(a) + n; o += 4)
            s_known.Add(uint32_t(o));
}

template <class T>
T Swapped(T v)
{
    if constexpr (sizeof(T) == 2)
        return __builtin_bswap16(v);
    else if constexpr (sizeof(T) == 4)
        return __builtin_bswap32(v);
    else if constexpr (sizeof(T) == 8)
        return __builtin_bswap64(v);
    else
        return v;
}

// The first look at a place of the guest's memory: now and then it holds a
// number the function compares with, or a pointer near the others. (The same in
// all three runs: it depends on the seed and the address.)
template <class T>
void FirstLook(uint32_t a)
{
    if (a >= kStackLow && a < s_stack)
        for (const Place& p : s_slots)
            if (Touches(p, a, sizeof(T)) && !(a == p.a && sizeof(T) == p.n))
                s_run->spoilt = true;
    if (OwnStack(a) || !s_known.Add(a))
        return;
    if (sizeof(T) == 8)
        s_known.Add(a + 4);
    const uint64_t x = Random(s_seed, 0x8888, (OnStack(a) ? a : a & (kWindow - 1)) >> 2), y = Mix(x);
    uint32_t v;
    switch (x % 8)
    {
    case 0:
    case 1:
    case 2:
        v = uint32_t(Compared(y));
        break;
    case 3:
        v = Near(y);
        break;
    case 4:
        v = uint32_t(y);
        break;
    default:
        return;
    }
    KeepOld(a, sizeof(T));
    *(T*)(s_base + a) = Swapped(T(int64_t(int32_t(v))));
}

template <class T>
T Load(uint32_t a)
{
    FirstLook<T>(a);
    return Swapped(*(volatile T*)(s_base + a));
}

template <class T>
void Store(uint32_t a, T v)
{
    Written(a, sizeof(T));
    KeepOld(a, sizeof(T));
    *(volatile T*)(s_base + a) = Swapped(v);
}

// Which floating point mode a function finds, and which one a called function
// leaves, nobody may count on: at random, the same in all three runs.
void SetMode(PPCContext& ctx, uint64_t x)
{
    if (x & 1)
        ctx.fpscr.enableFlushModeUnconditional();
    else
        ctx.fpscr.disableFlushModeUnconditional();
}

// --- A call's stand-in --------------------------------------------------------

struct StandIn
{
    std::vector<uint8_t> looks, writes, spoils;
    bool made = false;
};
std::vector<StandIn> s_standIns;
StandIn s_anyFunction; // for a call through a pointer or into the kernel

const StandIn& StandInFor(int function)
{
    StandIn& s = s_standIns[function];
    if (s.made)
        return s;
    s.made = true;
    const Facts& f = facts[function];
    for (int r = 0; r < kRegisters; r++)
    {
        if (Fixed(r) || f.reads.has(r) || f.args.has(r))
            s.looks.push_back(r);
        if (f.changed.has(r))
            s.writes.push_back(r);
        else if (!Kept(r) && f.may.has(r))
            (Result(r) || f.expected.has(r) ? s.writes : s.spoils).push_back(r);
    }
    return s;
}

// A called function may write into a local variable whose address it is given.
void FillFrame(PPCContext& ctx, uint32_t call)
{
    if (s_number == 0)
        for (int r = 3; r <= 10; r++)
        {
            const uint32_t a = (ctx.*kR[r]).u32;
            if (a < ctx.r1.u32 + 8 || a >= s_stack)
                continue;
            uint32_t n = std::min<uint32_t>(64, s_stack - a) & ~3u;
            for (uint32_t s : s_saved)
                if (s >= a && s < a + n)
                    n = s - a;
                else if (s < a && s + 8 > a)
                    n = 0;
            const uint32_t returnAddress = s_stack - 8;
            if (a <= returnAddress && a + n > returnAddress)
                n = returnAddress - a;
            if (n)
                s_fills.push_back({ call, a, n });
        }
    for (const Fill& f : s_fills)
        if (f.call == call)
            for (uint32_t a = f.a; a + 4 <= f.a + f.n; a += 4)
                Store<uint32_t>(a, Word(Random(s_seed, 0x717171 + call, a)));
}

void Call(PPCContext& ctx, const StandIn& s, const Facts* f)
{
    const uint32_t call = s_run->calls++;
    for (int r : s.looks)
    {
        const Value v = Get(ctx, r);
        const bool stale = r < kCr && s_run->stale[r] && s_run->old[r] == v;
        Push(REG | (stale ? 1 << 8 : 0), r, v.a);
        if (Within(r, kV, kCr - 1))
            Push(REG | (stale ? 1 << 8 : 0), r | 0x100, v.b);
    }
    FillFrame(ctx, call);
    for (int r : s.writes)
        if (f == nullptr || f->must.has(r) || (Random(s_seed, 0x5150 + call, r) & 1))
        {
            Set(ctx, r, Sensible(r, Random(s_seed, 0x2222 + call, r)));
            if (r < kCr)
                s_run->stale[r] = false;
        }
        else if (r < kCr && Volatile(r))
        {
            s_run->old[r] = Get(ctx, r);
            s_run->stale[r] = true;
        }
    for (int r : s.spoils) // (also what it only may write: nobody may count on it afterwards)
        Set(ctx, r, Rubbish(r, Random(s_seed, 0x3333 + call, r), s_number));
    SetMode(ctx, Random(s_seed, 0x7777, s_run->calls));
}

void NoteCall(const PPCContext& ctx)
{
    if (s_notePlaces && uint32_t(ctx.lr) < 0x82FFF000)
        s_places.insert(uint32_t(ctx.lr) | 1);
}

} // namespace

// --- What the functions call (guest.h) ----------------------------------------

void h_step(uint32_t label)
{
    if (s_notePlaces)
        s_places.insert(label);
    Push(LABEL, label, 0);
}

uint8_t h_ld8(uint8_t*, uint32_t a)
{
    return Load<uint8_t>(a);
}
uint16_t h_ld16(uint8_t*, uint32_t a)
{
    return Load<uint16_t>(a);
}
uint32_t h_ld32(uint8_t*, uint32_t a)
{
    return Load<uint32_t>(a);
}
uint64_t h_ld64(uint8_t*, uint32_t a)
{
    return Load<uint64_t>(a);
}

void h_st8(uint8_t*, uint32_t a, uint8_t v)
{
    Push(STORE | 1 << 8, a, v);
    Overwrites(a, 1);
    Store(a, v);
}
void h_st16(uint8_t*, uint32_t a, uint16_t v)
{
    Push(STORE | 2 << 8, a, v);
    Overwrites(a, 2);
    Store(a, v);
}
void h_st32(uint8_t*, uint32_t a, uint32_t v)
{
    Push(STORE | 4 << 8, a, v);
    if (a == s_stack - 8 && v == uint32_t(s_run->in.lr)) // the return address
    {
        if (!s_run->returnSaved)
            s_slots.push_back({ a, 4 });
        s_run->returnSaved = true;
    }
    else
        Overwrites(a, 4);
    Store(a, v);
}
void h_st64(uint8_t*, uint32_t a, uint64_t v)
{
    bool saves = false;
    if (a >= kStackLow && a < s_stack)
        for (int r = 14; r < 32 && !saves; r++)
            saves = v == (s_run->in.*kR[r]).u64 || v == (s_run->in.*kFloat[r]).u64;
    if (saves)
    {
        if (s_number == 0)
            s_saved.push_back(a);
        SavesRegister(a, 8);
    }
    else if (a < s_stack)
        Overwrites(a, 8);
    Push(STORE | 8 << 8, a, v);
    Store(a, v);
}
void h_st128(uint8_t*, uint32_t a, simde__m128i v)
{
    uint64_t w[2];
    memcpy(w, &v, 16);
    bool saves = false;
    if (a >= kStackLow && a < s_stack)
        for (int n = 14; n < 128 && !saves; n = n == 31 ? 64 : n + 1)
            saves = memcmp(&Vector(s_run->in, n), w, 16) == 0;
    if (saves)
        SavesRegister(a, 16);
    else if (a < s_stack)
        Overwrites(a, 16);
    Push(STORE | 16 << 8, a, w[0]);
    Push(STORE | 17 << 8, a, w[1]);
    Written(a, 16);
    KeepOld(a, 16);
    memcpy(s_base + a, w, 16);
}
bool h_cas(uint8_t* base, uint32_t* p, uint32_t was, uint32_t now)
{
    const uint32_t a = uint32_t((uint8_t*)p - base);
    const bool same = *p == was;
    Push(STORE | 32 << 8, a, uint64_t(same) << 32 | now);
    if (same)
    {
        Overwrites(a, 4);
        KeepOld(a, 4);
        *p = now;
    }
    return same;
}
bool h_cas(uint8_t* base, uint64_t* p, uint64_t was, uint64_t now)
{
    const uint32_t a = uint32_t((uint8_t*)p - base);
    const bool same = *p == was;
    Push(STORE | 64 << 8, a, same ? now : ~now);
    if (same)
    {
        Overwrites(a, 8);
        KeepOld(a, 8);
        *p = now;
    }
    return same;
}
void h_zero(uint8_t* base, uint8_t* p, size_t n)
{
    if (size_t(p - base) < (size_t(1) << 32))
    {
        const uint32_t a = uint32_t(p - base);
        Push(STORE | 128 << 8, a, n);
        Overwrites(a, uint32_t(n));
        for (uint32_t o = 0; o < n; o += 16)
        {
            Written(a + o, 16);
            KeepOld(a + o, 16);
        }
    }
    memset(p, 0, n);
}

void h_trap(uint32_t kind)
{
    Push(kind, 0, 0);
    s_run->end = kind;
    siglongjmp(s_stop, 1);
}

uint64_t h_time()
{
    return 1000 + 7 * ++s_run->times;
}

void h_icall(PPCContext& ctx, uint8_t*, uint32_t target)
{
    NoteCall(ctx);
    Push(ICALL, target, ctx.lr);
    Call(ctx, s_anyFunction, nullptr);
}
void h_call(PPCContext& ctx, uint8_t*, int function)
{
    NoteCall(ctx);
    Push(CALL, uint32_t(function), ctx.lr);
    if (function < 0)
        Call(ctx, s_anyFunction, nullptr);
    else
        Call(ctx, StandInFor(function), &facts[function]);
}

bool h_hook(uint32_t id, int n)
{
    Push(HOOK, id, n);
    return Random(s_seed, 0x4444, s_run->hooks++) & 1;
}
void h_given(PPCRegister& r, int n)
{
    Push(REG, 0x1000 + n, r.u64);
    if (r.u32 >= s_stack - 0x100000 && r.u32 <= s_stack)
        return; // the stack pointer, which no hook changes
    if (Random(s_seed, 0x5555 + s_run->hooks, n) & 1)
        r.u64 = Sensible(r.u64 >> 52 ? kF : 0, Random(s_seed, 0x6666 + s_run->hooks, n)).a;
}

namespace
{

// --- Running and comparing ----------------------------------------------------

void Perform(int number, Fn* function, const Facts& f)
{
    s_number = number;
    s_facts = &f;
    s_known.Clear();
    s_slots.clear();
    s_undo.clear();
    s_run = &s_runs[number];
    s_run->events = s_run->calls = s_run->hooks = s_run->times = 0;
    s_run->end = 0;
    s_run->spoilt = s_run->returnSaved = false;
    memset(s_run->stale, 0, sizeof s_run->stale);
    s_started = s_started + 1;

    PPCContext& in = s_run->in;
    memset((void*)&in, 0, sizeof in);
    in.msr = 0x200A000;
    for (int r = 0; r < kRegisters; r++)
    {
        const uint64_t x = Random(s_seed, 0x1111, r);
        if (Fixed(r))
            Set(in, r, { r == 1 ? s_stack : Pointer(x), 0 });
        else
            Set(in, r, f.reads.has(r) || f.args.has(r) ? Sensible(r, x) : Rubbish(r, x, number));
    }
    in.lr = 0x82FFF000 + (s_seed & 0xFFC);
    for (uint32_t o = 0; o < kBelow; o += 16)
        KeepOld(s_stack - kBelow + o, 16);
    uint64_t* unused = (uint64_t*)(s_base + s_stack - kBelow);
    for (uint32_t i = 0; i < kBelow / 8; i++)
        unused[i] = Mix(Random(s_seed, 0x9999) + i) ^ (number == 1 ? ~0ull : 0);

    PPCContext& out = s_run->out;
    out = in;
    const uint32_t mode = in.fpscr.csr = out.fpscr.csr = out.fpscr.getcsr();
    if (sigsetjmp(s_stop, 0) == 0)
    {
        s_inside = 1;
        SetMode(out, Random(s_seed, 0x6161));
        function(out, s_base);
    }
    s_inside = 0;
    PPCFPSCRRegister ours;
    ours.setcsr(mode);
    for (size_t i = s_undo.size(); i--;)
        memcpy(s_base + s_undo[i].a, s_undo[i].was, s_undo[i].n);
}

struct Report
{
    int times = 0;
    std::string first;
};
typedef std::map<std::string, Report> Reports;
Reports s_differ, s_rubbish, s_nan;

struct Sums
{
    long long runs = 0, returned = 0, limit = 0, crashed = 0, stopped = 0, spoilt = 0, rubbishDecides = 0,
              rubbishHandedOn = 0, savesLeftOut = 0, nan = 0;
} s_sums;
long long s_compared; // runs of one function that were compared to the end
bool s_verbose;

std::string Text(const char* format, ...)
{
    char b[400];
    int n = snprintf(b, sizeof b, "seed %llu: ", (unsigned long long)s_seed);
    va_list l;
    va_start(l, format);
    vsnprintf(b + n, sizeof b - n, format, l);
    va_end(l);
    return b;
}

std::string Show(const Event& e)
{
    static const char* const kKinds[] = { "", "label", "store", "call", "register", "call through", "hook", "trap",
        "longjmp", "crash", "limit" };
    char b[120];
    const auto value = (unsigned long long)e.value;
    if ((e.kind & 255) == REG)
    {
        const std::string name = e.id < 0x100 ? NameOf(e.id)
            : e.id < 0x1000                   ? NameOf(e.id & 255) + " (second half)"
                                              : "hook's " + std::to_string(e.id - 0x1000);
        snprintf(b, sizeof b, "%s = %llx", name.c_str(), value);
    }
    else if ((e.kind & 255) == CALL)
        snprintf(b, sizeof b, "call %s", int(e.id) >= 0 ? facts[e.id].name : "import");
    else
        snprintf(b, sizeof b, "%s%u %x %llx", kKinds[e.kind & 255], e.kind >> 8, e.id, value);
    return b;
}

// Both traces up to a difference, XenonRecomp's on the left; "?" where its own
// two runs don't agree.
void ShowTraces(uint32_t at, uint32_t atNew)
{
    const Run &a = s_runs[0], &b = s_runs[1], &n = s_runs[2];
    at = std::min(at, a.events);
    for (uint32_t i = at > 60 ? at - 60 : 0; i < std::min(a.events, at + 6); i++)
    {
        const int j = int(i) + int(atNew) - int(at);
        const bool agree = i < b.events && a.trace[i].id == b.trace[i].id && a.trace[i].value == b.trace[i].value;
        printf("  %5u %c %-44s %-44s%s\n", i, agree ? ' ' : '?', Show(a.trace[i]).c_str(),
            j >= 0 && j < int(n.events) ? Show(n.trace[j]).c_str() : "", i == at ? "  <--" : "");
    }
}

void Note(Reports& reports, const Facts& f, const std::string& text)
{
    Report& r = reports[f.name];
    if (r.times++ == 0)
        r.first = text;
}

void Differs(const Facts& f, const std::string& text, uint32_t at = 0, uint32_t atNew = 0)
{
    Note(s_differ, f, text);
    if (s_verbose && s_differ[f.name].times == 1)
    {
        printf("%s\n", text.c_str());
        ShowTraces(at, atNew);
    }
}

// Not a number: which of two of them survives an operation, and whether loading
// one changes it, is up to the compiler and the processor. Such a run says
// nothing more and is only counted.
bool Nan32(uint64_t v)
{
    return (v & 0x7F800000) == 0x7F800000 && (v & 0x7FFFFF);
}
bool Nan64(uint64_t v)
{
    return (v & 0x7FF0000000000000ull) == 0x7FF0000000000000ull && (v & 0xFFFFFFFFFFFFFull);
}
bool BothNan(uint32_t size, uint64_t a, uint64_t b)
{
    if (size == 4)
        return Nan32(a) && Nan32(b);
    const bool low = Nan32(a) && Nan32(b), high = Nan32(a >> 32) && Nan32(b >> 32);
    return Nan64(a) && Nan64(b) || low && (high || a >> 32 == b >> 32) || high && uint32_t(a) == uint32_t(b);
}
uint64_t Floats(uint64_t v) // half a vector as it lies in the guest's memory -> its two floats
{
    return uint64_t(__builtin_bswap32(uint32_t(v >> 32))) << 32 | __builtin_bswap32(uint32_t(v));
}
// A vector stored in parts at an odd address has its bytes moved on (lvsr, vperm, stvewx): the sign of one that
// stands one or two bytes further on in this word.
bool MovedNan(uint32_t a, uint32_t b)
{
    for (int moved = 8; moved <= 16; moved += 8)
        if ((a ^ b) == 0x80000000u >> moved && (a & 0x7FC00000u >> moved) == 0x7FC00000u >> moved)
            return true;
    return false;
}
bool OnlyNan(const Event& x, const Event& z)
{
    const uint32_t kind = x.kind & 255, size = x.kind >> 8;
    if ((z.kind & 255) != kind || z.id != x.id)
        return false;
    if (kind == REG)
        return Within(x.id & 0xFF, kF, kCr - 1) && BothNan(8, z.value, x.value);
    if (kind != STORE || z.kind != x.kind)
        return false;
    if (size == 16 || size == 17)
        return BothNan(8, Floats(z.value), Floats(x.value));
    return (size == 4 || size == 8) && BothNan(size, z.value, x.value) ||
           size == 4 && MovedNan(uint32_t(z.value), uint32_t(x.value));
}

// Whether this store saves r14-r31 or f14-f31 of the caller's, which one. (They
// hold rubbish, so runs 0 and 1 store different values.)
int SavedRegister(const Event& x, const Event& y)
{
    if (x.kind != (STORE | 8 << 8) || x.id != y.id || x.value == y.value || x.id < kStackLow || x.id >= s_stack)
        return -1;
    for (int n = 14; n < 32; n++)
        for (int r : { n, kF + n })
            if (x.value == Get(s_runs[0].in, r).a && y.value == Get(s_runs[1].in, r).a)
                return r;
    return -1;
}

// -> false if the traces differ, or if there is nothing more to compare
bool CompareTraces(const Facts& f)
{
    Run &a = s_runs[0], &b = s_runs[1], &n = s_runs[2];
    uint32_t i = 0, j = 0;
    bool otherWays = false;
    for (; i < a.events && i < b.events; i++)
    {
        const Event &x = a.trace[i], &y = b.trace[i];
        const uint32_t kind = x.kind & 255;
        const bool sameKind = kind == REG ? (y.kind & 255) == REG : x.kind == y.kind;
        const bool otherAddress = (kind == STORE || kind == ICALL) && x.id != y.id;
        if (!sameKind || x.id != y.id && !otherAddress)
        {
            otherWays = true;
            break;
        }
        const int saved = SavedRegister(x, y);
        if (saved >= 0) // the rewritten code may leave that out
        {
            if (j < n.events && n.trace[j].kind == x.kind && n.trace[j].id == x.id &&
                n.trace[j].value == Get(n.in, saved).a)
                j++;
            else
                s_sums.savesLeftOut++;
            continue;
        }
        if (j >= n.events)
        {
            if (n.end == LIMIT || a.end == LIMIT)
                break;
            Differs(f, Text("step %u: ends (%d) before %s", i, n.end, Show(x).c_str()), i, j);
            return false;
        }
        const Event& z = n.trace[j++];
        const bool otherValue = x.value != y.value;
        const bool stale = kind == REG && x.kind >> 8 & 1 && (z.kind & 255) == REG && z.id == x.id;
        const bool kindDiffers = kind == REG ? (z.kind & 255) != REG : z.kind != x.kind;
        if (!stale && (kindDiffers || !otherValue && z.value != x.value) || !otherAddress && z.id != x.id)
        {
            uint32_t before = i;
            while (before && a.trace[before].kind != CALL && a.trace[before].kind != ICALL && a.trace[before].kind != LABEL)
                before--;
            const std::string text = Text("step %u: %s instead of %s (after %s)", i, Show(z).c_str(), Show(x).c_str(),
                Show(a.trace[before]).c_str());
            if (OnlyNan(x, z))
            {
                s_sums.nan++;
                Note(s_nan, f, text);
            }
            else
                Differs(f, text, i, j - 1);
            return false;
        }
        if (otherValue || otherAddress)
            s_sums.rubbishHandedOn++;
    }
    if (otherWays || a.end != b.end && a.end != LIMIT && b.end != LIMIT)
    {
        s_sums.rubbishDecides++;
        Note(s_rubbish, f,
            Text("step %u: %s or %s", i, i < a.events ? Show(a.trace[i]).c_str() : "end",
                i < b.events ? Show(b.trace[i]).c_str() : "end"));
        return false;
    }
    if (a.end || b.end || n.end)
    {
        const int end = a.end ? a.end : b.end;
        if (end == LIMIT || n.end == LIMIT)
        {
            s_sums.limit++;
            return false;
        }
        ((end & 255) == CRASHED ? s_sums.crashed : s_sums.stopped)++;
        if (n.end != end)
            Differs(f, Text("ends with %x instead of %x", n.end, end), i, j);
        return false;
    }
    if (j != n.events)
    {
        Differs(f, Text("%s more", Show(n.trace[j]).c_str()), i, j);
        return false;
    }
    return true;
}

void CompareRegisters(const Facts& f)
{
    Run &a = s_runs[0], &b = s_runs[1], &n = s_runs[2];
    for (int r = 0; r < kRegisters; r++)
    {
        const Value x = Get(a.out, r), y = Get(b.out, r), z = Get(n.out, r);
        const Value xIn = Get(a.in, r), yIn = Get(b.in, r), zIn = Get(n.in, r);
        const bool untouched = x == xIn && y == yIn;
        const char* what;
        if (Fixed(r) || KeptVector(r))
            what = "kept";
        else if (f.saved.has(r))
            what = "handed on";
        else if (!f.may.has(r))
        {
            if (!untouched && !KeptCondition(r) && !(f.flags & 1))
                return Differs(f, Text("writes %s, which the script doesn't know", NameOf(r).c_str()));
            if (z != zIn)
                return Differs(f, Text("leaves %s changed (%llx, was %llx)", NameOf(r).c_str(), (unsigned long long)z.a,
                                      (unsigned long long)zIn.a));
            continue;
        }
        else
        {
            const bool visible = r < kCr || r == kCtr || r == kReserved || a.calls == 0;
            if (f.must.has(r) && untouched && xIn != yIn && visible)
                return Differs(f, Text("doesn't write %s, which the script calls sure", NameOf(r).c_str()));
            if (!Result(r) && !f.expected.has(r))
                continue;
            what = "result";
        }
        // Runs 0 and 1 agree on it, or the function leaves it alone.
        if (x == y ? z != x : untouched && z != zIn)
        {
            const Value should = x == y ? x : zIn;
            const std::string text = Text("%s %s is %llx instead of %llx", what, NameOf(r).c_str(),
                (unsigned long long)z.a, (unsigned long long)should.a);
            if (Within(r, kF, kCr - 1) && (z.a == should.a || BothNan(8, z.a, should.a)) &&
                (z.b == should.b || BothNan(8, z.b, should.b)))
            {
                s_sums.nan++;
                return Note(s_nan, f, text);
            }
            return Differs(f, text);
        }
    }
    if (n.out.lr != a.out.lr)
        Differs(f, Text("another return address"));
    // (x86 keeps its status bits in the same register)
    if ((n.out.fpscr.csr ^ a.out.fpscr.csr) & uint32_t(PPCFPSCRRegister::RoundMask))
        Differs(f, Text("another rounding (%x instead of %x)", n.out.fpscr.csr, a.out.fpscr.csr));
}

void Compare(const Facts& f)
{
    s_sums.runs++;
    if (s_runs[0].spoilt || s_runs[1].spoilt)
        s_sums.spoilt++;
    else if (CompareTraces(f))
    {
        s_sums.returned++;
        s_compared++;
        CompareRegisters(f);
    }
}

// A loop without a label or a store is stopped after two to three seconds.
void OnTimer(int)
{
    static uint64_t was;
    static int same;
    if (was == s_started && s_inside)
        same++;
    else
    {
        same = 0;
        was = s_started;
    }
    if (same >= 3)
    {
        same = 0;
        s_run->end = LIMIT;
        siglongjmp(s_stop, 1);
    }
}

void OnSignal(int signal)
{
    s_run->end = CRASHED + (signal << 8);
    siglongjmp(s_stop, 1);
}

bool MakeMemory()
{
    char name[] = "/tmp/registers_testXXXXXX";
    const int file = mkstemp(name);
    if (file < 0 || ftruncate(file, kWindow))
        return false;
    unlink(name);
    constexpr size_t kAll = size_t(1) << 32;
    void* p = mmap(nullptr, kAll + 2 * kWindow, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED)
        return false;
    s_base = (uint8_t*)p;
    const int readWrite = PROT_READ | PROT_WRITE;
    for (size_t o = 0; o <= kAll; o += kWindow)
        if (!OnStack(uint32_t(std::min(o, kAll - 1))) &&
            mmap(s_base + o, kWindow, readWrite, MAP_SHARED | MAP_FIXED, file, 0) == MAP_FAILED)
            return false;
    if (mmap(s_base + kStackLow, kStackHigh - kStackLow, readWrite, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) ==
        MAP_FAILED)
        return false;
    for (uint32_t i = 0; i < kWindow / 4; i++)
        ((uint32_t*)s_base)[i] = __builtin_bswap32(Word(Random(4711, i)));
    for (uint32_t a = kStackTop - 65536; a < kStackTop + 65536; a += 4)
        *(uint32_t*)(s_base + a) = __builtin_bswap32(Word(Random(4712, a)));
    return true;
}

void CatchSignals()
{
    static uint8_t stack[262144];
    stack_t own{};
    own.ss_sp = stack;
    own.ss_size = sizeof stack;
    sigaltstack(&own, nullptr);
    struct sigaction action{};
    action.sa_handler = OnSignal;
    action.sa_flags = SA_ONSTACK | SA_NODEFER;
    for (int s : { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP })
        sigaction(s, &action, nullptr);
    action.sa_handler = OnTimer;
    sigaction(SIGALRM, &action, nullptr);
    const itimerval everySecond{ { 1, 0 }, { 1, 0 } };
    setitimer(ITIMER_REAL, &everySecond, nullptr);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 4 || !MakeMemory())
    {
        fprintf(stderr, argc < 4 ? "registers_test <part> <parts> <seeds> [<first seed> [<file>]]\n" : "no memory\n");
        return 2;
    }
    const char* one = argv[1][0] == '=' ? argv[1] + 1 : nullptr;
    const int part = atoi(argv[1]), parts = atoi(argv[2]), seeds = atoi(argv[3]);
    const uint64_t first = argc > 4 ? strtoull(argv[4], nullptr, 10) : 1;
    s_verbose = one != nullptr;
    CatchSignals();
    s_standIns.resize(functionCount);
    for (int r = 0; r < kRegisters; r++)
    {
        if (Fixed(r) || Argument(r))
            s_anyFunction.looks.push_back(r);
        if (Result(r))
            s_anyFunction.writes.push_back(r);
        else if (Volatile(r))
            s_anyFunction.spoils.push_back(r);
    }

    int tested = 0, skipped = 0;
    long long places = 0;
    std::vector<std::string> never;
    for (int k = 0; k < fileCount; k++)
        for (int i = 0; i < files[k].count; i++)
        {
            const int number = files[k].first + i;
            const Facts& f = facts[number];
            if (one ? strcmp(one, f.name) != 0 : number % parts != part)
                continue;
            if (f.flags & 2)
            {
                skipped++;
                continue;
            }
            tested++;
            places += f.places;
            s_compared = 0;
            for (int s = 0; s < seeds; s++)
            {
                s_seed = (first + s) * 1000003ull + 17ull * number;
                s_stack = kStackTop - 16 * (s_seed % 64);
                s_fills.clear();
                s_saved.clear();
                s_notePlaces = true;
                Perform(0, files[k].before[i], f);
                s_notePlaces = false;
                Perform(1, files[k].before[i], f);
                Perform(2, files[k].after[i], f);
                Compare(f);
                if (s_verbose && s < 3)
                    printf("%s seed %llu: %u, %u, %u events, %u calls, end %d, %d, %d\n", f.name,
                        (unsigned long long)s_seed, s_runs[0].events, s_runs[1].events, s_runs[2].events, s_runs[0].calls,
                        s_runs[0].end, s_runs[1].end, s_runs[2].end);
                if (s_differ.count(f.name) && s_differ[f.name].times >= 5)
                    break;
            }
            if (s_compared == 0 && !s_differ.count(f.name))
                never.push_back(f.name);
        }

    const std::pair<const char*, const Reports*> all[] = { { "DIFFERS", &s_differ }, { "rubbish", &s_rubbish },
        { "nan", &s_nan } };
    for (const auto& [what, reports] : all)
        for (const auto& [name, r] : *reports)
            printf("%s %s (%dx) %s\n", what, name.c_str(), r.times, r.first.c_str());
    for (const std::string& name : never)
        printf("never %s: no run that came to its end and could be compared\n", name.c_str());
    if (argc > 5)
        if (FILE* o = fopen(argv[5], "w"))
        {
            for (uint32_t p : s_places)
                fprintf(o, "%x\n", p);
            fclose(o);
        }
    printf("SUM {\"functions\": %d, \"skipped\": %d, \"runs\": %lld, \"compared to the end\": %lld, "
           "\"stopped at the limit\": %lld, \"crashed\": %lld, \"trapped\": %lld, \"stack spoilt\": %lld, "
           "\"rubbish decides the way\": %lld, \"rubbish handed on\": %lld, \"saves left out\": %lld, "
           "\"not a number\": %lld, \"never compared\": %zu, \"places\": %lld, \"differ\": %zu}\n",
        tested, skipped, s_sums.runs, s_sums.returned, s_sums.limit, s_sums.crashed, s_sums.stopped, s_sums.spoilt,
        s_sums.rubbishDecides, s_sums.rubbishHandedOn, s_sums.savesLeftOut, s_sums.nan, never.size(), places,
        s_differ.size());
    return s_differ.empty() ? 0 : 1;
}
