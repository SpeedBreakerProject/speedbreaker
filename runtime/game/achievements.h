// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The Xbox 360's achievements, kept by SpeedBreaker (offline, for the
// player only). NFS: Most Wanted has 15, one per Blacklist rival, worth
// 1000 in all.
//   - When: the game's own call. Taking a rival's Blacklist spot, it calls
//     XUserWriteAchievements (sub_8262CE50, from sub_8245F428), which sends
//     XGI message 0x000B0008 (kernel/xmsg.cpp) once per signed-in player;
//     only player 0's count (the runtime reports players 1-3 as signed in
//     too: XamUserGetXUID's code isn't the HRESULT the game tests).
//   - What: the SPA in the player's own default.xex (achievements_data.h):
//     names, descriptions, gamerscore and the 64x64 icons.
//   - Kept in <user data>/achievements.txt, for every profile at once, as
//     the 360 kept them per gamer, not per save. Settings > Achievements
//     shows them and resets them (a new career earns them again).
//   - Sync from Career is a one-time import confirmed in Settings. It
//     uses player 0's Blacklist spot (CareerSettings +0xB8). Only the
//     game itself can award Razor's achievement.
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "achievements_data.h"

namespace achievements
{
    // Main thread, once the image is in guest memory (main.cpp): finds the
    // SPA among the XEX's resources (`resourceInfo`: optional header
    // 0x000002FF on the raw file; empty: none) and loads achievements.txt.
    void Load(std::span<const uint8_t> resourceInfo);

    // Any thread (the guest's, from XGI): the game wrote achievement `id`
    // for player `userIndex`.
    void WriteFromGame(uint32_t userIndex, uint32_t id);

    // UI thread. Retry a failed save even after leaving the menu.
    void RetryPendingSave();

    // Show what is missing, then apply only the preview the player confirmed.
    CareerPreview CurrentCareer();
    int SyncFromCareer(const CareerPreview& confirmed);

    // The SPA (empty without one: no achievements shown).
    const Spa& Data();
    // Unlocked, and when (unix seconds; 0: not known).
    bool IsUnlocked(uint32_t id, int64_t* time = nullptr);
    int UnlockedCount();
    int UnlockedScore();
    // Forgets every unlock (Settings > Achievements > Reset Achievements).
    void ResetAll();

    // The notifications waiting to be shown, oldest first (ui/achievement_toast.cpp).
    bool PopNotification(uint16_t& id);
    bool NotificationsWaiting();
}
