// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// A register of the function that called us, for the runtime's own code.
//
// What the game calls finds its arguments in the PPCContext and leaves its
// results there. r14-r31 and f14-f31 are no arguments: they belong to the
// functions further up, and the calling function may keep its own in a C++
// variable (scripts/local_registers.py), so ctx.r31 can be anybody's. The few
// places that need one of the caller's say which call they mean:
//
//     if (ctx.lr == region::Addr(0x82441BBC))
//         HandOver(SB_CALLER_REGISTER(0x82441BBC, r27).u32);
//
// The address is where that call returns to in the USA release, written out:
// the script reads these places from the source and has the register in the
// context at that call, in every release. tests/local_registers_test.py
// refuses a plain ctx.r14 ... ctx.f31 anywhere in runtime/.
#pragma once

#define SB_CALLER_REGISTER(address, name) ctx.name
