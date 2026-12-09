// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// PR #93's frame hand-over (cpu/efficiency.h's kYieldSync; Simonxdd;
// kernel/imports_sync.cpp): the game's frame worker and its main thread block
// on each other instead of polling with Sleep(0).
#pragma once

// Ends the hand-over's blocks for good (they return at once and the game
// polls as before): the quit paths call it before the process ends, so no
// game thread is left blocked while the runtime shuts down.
void FrameSyncShutdown();
