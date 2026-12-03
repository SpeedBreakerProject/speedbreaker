// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Settings > Mods (game/mods.cpp): what the rest of the game code calls.
#pragma once

#include <cstdint>

struct PPCContext;

namespace mods
{
    // Controls and loading screens, once they're built (r3 =
    // screen): hides the "Xbox Guide" text under the controller
    // picture for non-360 prompt sets. Called from the hooks on
    // those screens (controller_remap.cpp).
    void HideGuideText(PPCContext& ctx, uint8_t* base, uint32_t screen);
}
