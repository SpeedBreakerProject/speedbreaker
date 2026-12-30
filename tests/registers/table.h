// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
//
// What table.cpp (written by sources.py) holds for registers_test.cpp.
#pragma once

#include "guest.h"

// A set of registers, by local_registers.py's numbers: r0-r31, f0-f31, v0-v127,
// cr0-cr7, ctr, xer, reserved.
struct Mask
{
    uint64_t w[4];
    bool has(int i) const { return w[i >> 6] >> (i & 63) & 1; }
};

// What the script says about one function.
struct Facts
{
    const char* name;
    Mask reads;    // what it may read of its caller's
    Mask args;     // ... and what it may be handed as an argument
    Mask must;     // what it surely writes
    Mask may;      // what it may write
    Mask expected; // what its callers read after it, besides the results
    Mask saved;    // r14-r31, f14-f31 it may read of its caller's or change
    Mask changed;  // ... or change
    int flags;     // 1: replaced by the runtime; 2: not tested (setjmp, a save/restore helper)
    int numbers, numberCount; // in compared[]: the numbers it compares with
    int places;    // its labels and calls
};

// One ppc_recomp.<n>.cpp: its functions as they were and as rewritten.
struct File
{
    Fn* const* before;
    Fn* const* after;
    int count, first;
};

extern const int compared[];
extern const Facts facts[];
extern const File files[];
extern const int fileCount, functionCount;
