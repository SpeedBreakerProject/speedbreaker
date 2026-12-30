// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Included by the recompiled code as scripts/local_registers.py writes it, the
// guest's registers in C++ variables: the processor's floating point mode.
//
// The game's scalar code keeps very small numbers (denormals), its vector code
// takes them as zero, and the recompiled code switches the host processor's
// mode back and forth between the two. The compiler knows nothing about that:
// to it, a calculation gives the same anywhere, so it may move one across a
// switch or behind a call whose function switches. While every register lived
// in the context, in memory that such a call can read and write, it had no
// reason to. A value in a variable has to be tied: ppc_hold is an empty
// instruction that reads and writes it, so that whatever it is made of is
// calculated before, and whatever is made of it after.
//
// It matters: the game copies whole numbers through floating point registers
// too, and a small one becomes 0 when it is converted in the wrong mode.
// The answer of a comparison is held as well, right after it: knowing which way
// a branch went, the compiler may ask the same question again later, in
// another mode.
#pragma once

#include <ppc_context.h>  // (cpu/ppc_context.h is another one)

#if defined(__aarch64__) || defined(_M_ARM64)
#define PPC_FLOAT_REGISTER "w"
#else
#define PPC_FLOAT_REGISTER "x"
#endif
#define PPC_ALWAYS_INLINE inline __attribute__((always_inline))

PPC_ALWAYS_INLINE void ppc_hold(PPCRegister& f)
{
    double held = f.f64;
    __asm__ __volatile__("" : "+" PPC_FLOAT_REGISTER(held));
    f.f64 = held;
}

PPC_ALWAYS_INLINE void ppc_hold(PPCVRegister& v)
{
    simde__m128 held = simde_mm_load_ps(v.f32);
    __asm__ __volatile__("" : "+" PPC_FLOAT_REGISTER(held));
    simde_mm_store_ps(v.f32, held);
}

// One part of a condition register.
PPC_ALWAYS_INLINE void ppc_hold(uint8_t& part)
{
    __asm__ __volatile__("" : "+r"(part));
}

// The registers that stayed in the context.
PPC_ALWAYS_INLINE void ppc_hold(PPCContext& ctx)
{
    __asm__ __volatile__("" : "+m"(ctx));
}

template <class... Values>
PPC_ALWAYS_INLINE void ppc_holds(Values&... values)
{
    (ppc_hold(values), ...);
}

// The switches (PPCFPSCRRegister's, ppc_context.h) with the values that are
// alive tied to them: to scalar code's mode, to vector code's, and the
// rounding mode as the guest sets it.
template <class... Values>
PPC_ALWAYS_INLINE void ppc_scalar_now(PPCContext& ctx, Values&... values)
{
    ppc_holds(ctx, values...);
    ctx.fpscr.disableFlushModeUnconditional();
    ppc_holds(ctx, values...);
}

template <class... Values>
PPC_ALWAYS_INLINE void ppc_vector_now(PPCContext& ctx, Values&... values)
{
    ppc_holds(ctx, values...);
    ctx.fpscr.enableFlushModeUnconditional();
    ppc_holds(ctx, values...);
}

template <class... Values>
PPC_ALWAYS_INLINE void ppc_scalar(PPCContext& ctx, Values&... values)
{
    if ((ctx.fpscr.csr & PPCFPSCRRegister::FlushMask) != 0) [[unlikely]]
        ppc_scalar_now(ctx, values...);
}

template <class... Values>
PPC_ALWAYS_INLINE void ppc_vector(PPCContext& ctx, Values&... values)
{
    if ((ctx.fpscr.csr & PPCFPSCRRegister::FlushMask) != PPCFPSCRRegister::FlushMask) [[unlikely]]
        ppc_vector_now(ctx, values...);
}

template <class... Values>
PPC_ALWAYS_INLINE void ppc_rounding(PPCContext& ctx, uint32_t fpscr, Values&... values)
{
    ppc_holds(ctx, values...);
    ctx.fpscr.storeFromGuest(fpscr);
    ppc_holds(ctx, values...);
}

// A test build (local_registers.py --poison): before each call, every register
// that the called function may change and that isn't handed to it holds
// rubbish. A function that reads one after all, which the script would have
// missed, goes wrong at once instead of once in a while. One bit a register:
// r0-r31, f0-f31, v0-v63, then cr0-cr7, ctr, xer, reserved.
__attribute__((noinline)) inline void ppc_poison(PPCContext& ctx, uint32_t r, uint32_t f, uint64_t v, uint32_t rest)
{
    PPCRegister* const integers[13] = { &ctx.r0, nullptr, nullptr, &ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6,
        &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12 };
    for (uint32_t i = 0; i < 13; i++)
        if ((r >> i & 1) && integers[i])
            integers[i]->u64 = 0xDEAD0000BAD00001ull + i * 4;
    // f, v and cr stand in a row in the context.
    for (uint32_t i = 0; i < 32; i++)
        if (f >> i & 1)
            (&ctx.f0 + i)->u64 = 0x7FF8DEAD00000000ull + i;  // not a number
    for (uint32_t i = 0; i < 64; i++)
        if (v >> i & 1)
            for (uint32_t& part : (&ctx.v0 + i)->u32)
                part = 0x7FC0DEADu;
    for (uint32_t i = 0; i < 8; i++)
        if (rest >> i & 1)
            *(&ctx.cr0 + i) = { 1, 1, 1, { 1 } };
    if (rest >> 8 & 1)
        ctx.ctr.u64 = 0xBADC0DE1u;
    if (rest >> 9 & 1)
        ctx.xer.ca = 1;
    if (rest >> 10 & 1)
        ctx.reserved.u64 = 0xBADC0DE5u;
}
