// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The game's memset (sub_826BE420: r3 where, r4 the byte, r5 how many), whole.
// It ends with up to three single bytes,
//     stb r4,0(r6);  bdzlr;  stb r4,1(r6);  bdzlr;  stb r4,2(r6);  blr
// and XenonRecomp takes the first bdzlr, a return only when the counter has run
// out, for the end of the function. The rest became two functions of their own
// that nobody calls, so a block kept its last byte or its last two as they were
// whenever 2 or 3 were left after its whole words: a 63-byte string buffer, a
// 6-byte network address, a 254-byte record. 1,100 places in the game call it.
//
// The function override (the generated functions are weak; no ppc/
// regeneration) fills the block on the host. It leaves r3 alone, as the game's
// does; no caller reads anything else that one leaves behind.
// tests/cut_functions_check.py looks for others that were cut off like this.
#include <stdafx.h>
#include <region/region.h>
#include <kernel/function.h>

#include <cstring>

SB_HOOK(sub_826BE420)
{
    memset(base + ctx.r3.u32, ctx.r4.u8, ctx.r5.u32);
}
