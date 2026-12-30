// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
//
// The frame around one guest function in the side-by-side test
// (registers_test.cpp; the sources that include this come from sources.py):
// every store into the guest's memory, every label passed, every call and
// every hook goes into a trace, and calls and hooks are stand-ins.
#pragma once

#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

struct PPCContext;

// What a line of a trace is, and why a run stopped.
enum : uint32_t { LABEL = 1, STORE, CALL, REG, ICALL, HOOK, TRAP, JUMP, CRASHED, LIMIT };

void h_step(uint32_t label);
uint8_t h_ld8(uint8_t* base, uint32_t a);
uint16_t h_ld16(uint8_t* base, uint32_t a);
uint32_t h_ld32(uint8_t* base, uint32_t a);
uint64_t h_ld64(uint8_t* base, uint32_t a);
void h_st8(uint8_t* base, uint32_t a, uint8_t v);
void h_st16(uint8_t* base, uint32_t a, uint16_t v);
void h_st32(uint8_t* base, uint32_t a, uint32_t v);
void h_st64(uint8_t* base, uint32_t a, uint64_t v);
void h_call(PPCContext& ctx, uint8_t* base, int index);
void h_icall(PPCContext& ctx, uint8_t* base, uint32_t target);
[[noreturn]] void h_trap(uint32_t kind);
uint64_t h_time();

// Division by zero, and the smallest number by -1, have no answer in C++: here
// they have one, the same in both versions.
template <class T>
static inline T h_div(T a, T b)
{
    if (b == 0)
        return T(0x5A5A5A5A);
    if constexpr (T(-1) < T(0))
        if (b == T(-1))
            return T(0 - uint64_t(a));
    return T(a / b);
}

#define PPC_LOAD_U8(x) h_ld8(base, (x))
#define PPC_LOAD_U16(x) h_ld16(base, (x))
#define PPC_LOAD_U32(x) h_ld32(base, (x))
#define PPC_LOAD_U64(x) h_ld64(base, (x))
#define PPC_STORE_U8(x, y) h_st8(base, (x), (y))
#define PPC_STORE_U16(x, y) h_st16(base, (x), (y))
#define PPC_STORE_U32(x, y) h_st32(base, (x), (y))
#define PPC_STORE_U64(x, y) h_st64(base, (x), (y))
#define PPC_CALL_INDIRECT_FUNC(x) h_icall(ctx, base, (x))
#define PPC_QUERY_TIMEBASE() h_time()
#include "ppc_config.h"
#include "ppc_context.h"
#include <cpu/local_registers.h>

// A vector stored: into the guest's memory, or into a register.
void h_st128(uint8_t* base, uint32_t a, simde__m128i v);
static inline __attribute__((always_inline)) void h_vector(void* p, simde__m128i v, uint8_t* base)
{
    if (size_t((uint8_t*)p - base) < (size_t(1) << 32))
        h_st128(base, uint32_t((uint8_t*)p - base), v);
    else
        simde_mm_store_si128((simde__m128i*)p, v);
}
bool h_cas(uint8_t* base, uint32_t* p, uint32_t was, uint32_t now);
bool h_cas(uint8_t* base, uint64_t* p, uint64_t was, uint64_t now);
void h_zero(uint8_t* base, uint8_t* p, size_t n);

// A mid-asm hook of the runtime: it may change whatever it is given.
bool h_hook(uint32_t id, int n);
void h_given(PPCRegister& r, int n);
template <class... Given>
static inline bool h_hooks(uint32_t id, Given&... given)
{
    int n = 0;
    const bool answer = h_hook(id, int(sizeof...(Given)));
    (h_given(given, n++), ...);
    return answer;
}

#define simde_mm_store_si128(p, v) h_vector((void*)(p), (v), base)
#define __sync_bool_compare_and_swap(p, a, b) h_cas(base, (p), (a), (b))
#define memset(p, v, n) h_zero(base, (p), (n))
#define longjmp(a, b) h_trap(JUMP)
#undef setjmp
#define setjmp(a) (h_trap(JUMP), 0)
#define __builtin_debugtrap() h_trap(TRAP)
#define __atomic_thread_fence(x) ((void)0)

typedef void Fn(PPCContext& __restrict ctx, uint8_t* base);
