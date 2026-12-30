// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See achievements.h.
#include <stdafx.h>
#include "achievements.h"
#include "language.h"

#include <kernel/memory.h>
#include <platform/file_io.h>
#include <region/region.h>
#include <ui/ui.h>
#include <user/paths.h>
#include <user/settings.h>

#include <chrono>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>

namespace achievements
{
    namespace
    {
        constexpr const char* kTitleName = "454107D9";  // NFS: Most Wanted's title id, the SPA resource's name
        constexpr uint32_t kFeDatabase = 0x82A2C684;     // FEDatabase*; its +0x10: player 0's settings
        constexpr uint32_t kCurrentBin = 0xB8;           // CareerSettings::CurrentBin (byte), 0x82385F20

        std::mutex s_mutex;
        Spa s_spa;  // set once by Load, then read-only
        std::vector<Unlock> s_unlocks;
        std::deque<uint16_t> s_notifications;
        std::optional<std::chrono::steady_clock::time_point> s_retryAt;  // under s_mutex

        std::chrono::steady_clock::time_point s_nextSaveCheck{};

        std::filesystem::path StorePath()
        {
            return GetUserPath() / "achievements.txt";
        }

        int64_t Now()
        {
            return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }

        // Under s_mutex.
        void SaveLocked()
        {
            const auto target = StorePath();
            auto temp = target;
            temp += ".tmp";
            std::error_code ec;
            std::filesystem::create_directories(target.parent_path(), ec);
            const std::string text = FormatStore(s_unlocks);
            std::FILE* f = platform::OpenStdioFile(temp, "wb");
            const bool opened = f != nullptr;
            bool ok = opened && std::fwrite(text.data(), 1, text.size(), f) == text.size();
            if (f && std::fclose(f) != 0)
                ok = false;
            if (ok && platform::AtomicReplace(temp, target) == 0)
            {
                if (s_retryAt)
                    fprintf(stderr, "[achievements] saved pending changes\n");
                s_retryAt.reset();
                return;
            }
            if (opened)
                platform::RemoveFile(temp);
            if (!s_retryAt)
                fprintf(stderr, "[achievements] couldn't save achievements.txt, will retry\n");
            s_retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        }

        // Under s_mutex: true when it was new.
        bool UnlockLocked(uint16_t id, bool notify)
        {
            for (const Unlock& u : s_unlocks)
                if (u.id == id)
                    return false;
            s_unlocks.push_back({ id, Now() });
            if (notify && settings::GetBool(settings::Id::AchievementNotifications))
                s_notifications.push_back(id);
            return true;
        }

        const char* NameOf(uint32_t id)
        {
            const Achievement* a = s_spa.Find(id);
            return a ? a->name.c_str() : "?";
        }

        // Only while the player is viewing the page or confirming an import.
        // Under s_mutex, so a live award invalidates an out-of-date preview.
        CareerPreview ReadCareerLocked()
        {
            uint8_t* base = g_memory.base;
            if (!base)
                return {};
            const uint32_t db = PPC_LOAD_U32(region::Addr(kFeDatabase));
            if (db < 0x80000000u || db > UINT32_MAX - 0x13)
                return {};
            const uint32_t player = PPC_LOAD_U32(db + 0x10);
            if (player < 0x80000000u || player > UINT32_MAX - kCurrentBin)
                return {};
            return Preview(player, PPC_LOAD_U8(player + kCurrentBin), s_spa, s_unlocks);
        }
    }

    void Load(std::span<const uint8_t> resourceInfo)
    {
        auto startsXdbf = [](uint32_t address) {
            const auto* p = static_cast<const uint8_t*>(g_memory.Translate(address));
            return std::memcmp(p, "XDBF", 4) == 0;
        };
        if (auto r = FindSpaResource(resourceInfo, kTitleName, startsXdbf); r && r->size >= 24)
        {
            const auto* p = static_cast<const uint8_t*>(g_memory.Translate(r->address));
            if (auto spa = ParseSpa(std::span<const uint8_t>(p, r->size), game::language::LaunchLanguage()))
                s_spa = std::move(*spa);
        }
        int score = 0;
        for (const Achievement& a : s_spa.achievements)
            score += a.gamerscore;
        if (s_spa.achievements.empty())
            fprintf(stderr, "[achievements] no SPA in default.xex: achievements are off\n");
        else
            fprintf(stderr, "[achievements] %zu in the game's SPA (%d gamerscore, %zu icons)\n", s_spa.achievements.size(),
                score, s_spa.images.size());

        std::lock_guard lock(s_mutex);
        std::ifstream in(StorePath(), std::ios::binary);
        if (in)
        {
            const std::string text((std::istreambuf_iterator<char>(in)), {});
            s_unlocks = ParseStore(text);
            fprintf(stderr, "[achievements] %zu unlocked (%s)\n", s_unlocks.size(), StorePath().string().c_str());
        }
    }

    void WriteFromGame(uint32_t userIndex, uint32_t id)
    {
        if (userIndex != 0)
        {
            fprintf(stderr, "[achievements] game wrote %u for player %u: only player 0's count\n", id, userIndex);
            return;
        }
        std::lock_guard lock(s_mutex);
        if (!s_spa.Find(id))
        {
            fprintf(stderr, "[achievements] game wrote %u: not in the SPA, ignored\n", id);
            return;
        }
        if (UnlockLocked(uint16_t(id), true))
        {
            fprintf(stderr, "[achievements] unlocked %u: %s\n", id, NameOf(id));
            SaveLocked();
        }
        else
        {
            fprintf(stderr, "[achievements] game wrote %u again (already unlocked)\n", id);
            if (s_retryAt)
                SaveLocked();
        }
    }

    void RetryPendingSave()
    {
        const auto now = std::chrono::steady_clock::now();
        if (now < s_nextSaveCheck)
            return;
        s_nextSaveCheck = now + std::chrono::milliseconds(500);
        std::lock_guard lock(s_mutex);
        if (s_retryAt && now >= *s_retryAt)
            SaveLocked();
    }

    CareerPreview CurrentCareer()
    {
        std::lock_guard lock(s_mutex);
        return ReadCareerLocked();
    }

    int SyncFromCareer(const CareerPreview& confirmed)
    {
        int added = 0;
        {
            std::lock_guard lock(s_mutex);
            if (confirmed.missing.none() || confirmed != ReadCareerLocked())
                return 0;
            const bool single = confirmed.missing.count() == 1;
            for (uint16_t id = 1; id < confirmed.missing.size(); ++id)
                if (confirmed.missing[id] && UnlockLocked(id, single))
                    ++added;
            if (added)
                SaveLocked();
        }
        fprintf(stderr, "[achievements] manual career sync: Blacklist spot %d, %d unlocked\n", confirmed.bin, added);
        if (added > 1 && settings::GetBool(settings::Id::AchievementNotifications))
            ui::Toast(std::to_string(added) + " achievements unlocked from your career's Blacklist progress");
        return added;
    }

    const Spa& Data()
    {
        return s_spa;
    }

    bool IsUnlocked(uint32_t id, int64_t* time)
    {
        std::lock_guard lock(s_mutex);
        for (const Unlock& u : s_unlocks)
            if (u.id == id)
            {
                if (time)
                    *time = u.time;
                return true;
            }
        return false;
    }

    int UnlockedCount()
    {
        std::lock_guard lock(s_mutex);
        int n = 0;
        for (const Unlock& u : s_unlocks)
            n += s_spa.Find(u.id) != nullptr;
        return n;
    }

    int UnlockedScore()
    {
        std::lock_guard lock(s_mutex);
        int score = 0;
        for (const Unlock& u : s_unlocks)
            if (const Achievement* a = s_spa.Find(u.id))
                score += a->gamerscore;
        return score;
    }

    void ResetAll()
    {
        std::lock_guard lock(s_mutex);
        fprintf(stderr, "[achievements] reset: %zu forgotten\n", s_unlocks.size());
        s_unlocks.clear();
        s_notifications.clear();
        SaveLocked();
    }

    bool PopNotification(uint16_t& id)
    {
        std::lock_guard lock(s_mutex);
        if (s_notifications.empty())
            return false;
        id = s_notifications.front();
        s_notifications.pop_front();
        return true;
    }

    bool NotificationsWaiting()
    {
        std::lock_guard lock(s_mutex);
        return !s_notifications.empty();
    }
}
