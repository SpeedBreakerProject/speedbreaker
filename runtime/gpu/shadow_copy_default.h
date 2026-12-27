// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// NFSMW_SHADOW_COPY: when a deferred shadow resolve's lent depth target is
// drawn into again (the cars' pass), the target goes on in a copy of its
// image and both resolves stay deferred (renderer.cpp LendTargetWrite),
// instead of running the deferred resolve first (gpu/shadow_lend.h).
//
// On by default only where the Intel integrated-GPU profile is chosen:
// Windows, an integrated GPU, vendor 0x8086 (video/presenter.cpp
// IntegratedGpuDefaults; renderer.cpp PassDefaultsForDevice). Measured there
// on a ThinkPad T14's UHD 620 (Intel's driver, 2026-11-28): in the race's HIGH
// scene, 5 runs an arm, GPU executing -1.33 ms (36.00 against 37.34 ms) and
// +0.96 fps (26.87 against 25.91), the runs' ranges apart, no added hitches;
// NFSMW_SHADOW_VERIFY's copy check 3,284 copies, 0 depth and 0 stencil texels
// differ (its control, NFSMW_SHADOW_COPY_VERIFY_MUTATE, fired). The race's
// LOW scene was not measured (the route didn't reach it). And desktop Linux
// on the same GPUs (video/scale_budget.h IntelIntegratedDefaults; the
// presenter's integratedGpuDefaults): measured there only with the six other
// Intel defaults together (GitHub #121, an Arrow Lake laptop with Mesa's
// ANV: GPU executing -1.3 to -2.6 ms a race frame; gpu/
// shadow_defer_default.h). Everywhere else it stays off: on an M1 Pro the
// copy cost what the resolve did; other Linux GPUs are unmeasured.
#pragma once

namespace gpu
{
    // Whether the copy is on. env: NFSMW_SHADOW_COPY's value (null when the
    // variable isn't set), which wins: '1' on, anything else off.
    // intelProfile: the device took the Intel integrated-GPU profile.
    constexpr bool ShadowCopyOn(const char* env, bool intelProfile)
    {
        return env ? env[0] == '1' : intelProfile;
    }
}
