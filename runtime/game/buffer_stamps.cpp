// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See buffer_stamps.h.
//
// Two function overrides (the generated functions are weak; no ppc/
// regeneration): Direct3D's SetStreamSource and SetIndices.
// NFSMW_BUFFER_STAMPS=0: the game's own, through the write watch.
#include <stdafx.h>
#include <region/region.h>
#include <kernel/function.h>
#include <kernel/memory.h>
#include <kernel/write_watch.h>
#include "buffer_stamps.h"

#include <cstdio>
#include <cstdlib>

extern "C" PPC_FUNC(__imp__sub_8258D770);
extern "C" PPC_FUNC(__imp__sub_8258D868);

namespace
{
    using namespace game::buffer_stamps;

    const bool s_enabled = [] {
        const char* v = std::getenv("NFSMW_BUFFER_STAMPS");
        const bool on = !(v && v[0] == '0');
        if (!on)
            fprintf(stderr, "[stamps] NFSMW_BUFFER_STAMPS=0: Direct3D's stamps on vertex and index buffers go through the write watch\n");
        return on;
    }();

    struct Guest
    {
        uint8_t* base;
        uint32_t Load(uint32_t at) const { return PPC_LOAD_U32(at); }
        uint64_t Load64(uint32_t at) const { return PPC_LOAD_U64(at); }
        void Store(uint32_t at, uint32_t v) const { PPC_STORE_U32(at, v); }
        void Store64(uint32_t at, uint64_t v) const { PPC_STORE_U64(at, v); }
        void Store8(uint32_t at, uint8_t v) const { PPC_STORE_U8(at, v); }
        void Stamp(uint32_t at, uint32_t v) const
        {
            uint8_t* view = g_memory.Unwatched(at);
            if (view && writewatch::MayStoreUnwatched(uint32_t(view - g_memory.unwatched)))
                *reinterpret_cast<volatile uint32_t*>(view) = __builtin_bswap32(v);
            else
                PPC_STORE_U32(at, v);
        }
    };
}

SB_HOOK(sub_8258D770)
{
    Guest g{ base };
    if (!s_enabled || !SetStreamSource(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32))
        SB_ORIGINAL(sub_8258D770)(ctx, base);
}

SB_HOOK(sub_8258D868)
{
    Guest g{ base };
    if (!s_enabled || !SetIndices(g, ctx.r3.u32, ctx.r4.u32))
        SB_ORIGINAL(sub_8258D868)(ctx, base);
}
