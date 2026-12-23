// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See install/game_shortcut.h.
#include "game_shortcut.h"
#include "installer.h"
#include "placement.h"

#include <user/portable.h>

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <platform/folders.h>
#include <platform/shortcut.h>
#endif

namespace install
{
    namespace
    {
        // Writes the planned shortcut (Windows).
        void Write(ShortcutOutcome& outcome)
        {
#ifdef _WIN32
            platform::Shortcut shortcut;
            shortcut.target = outcome.plan.target;
            shortcut.workingDir = outcome.plan.workingDir;
            shortcut.icon = outcome.plan.target;
            outcome.error = platform::WriteShortcut(outcome.plan.link, shortcut);
#else
            outcome.error = "shortcuts are made on Windows only";
#endif
            outcome.made = outcome.error.empty();
        }

        // The running game's facts for PlanGameShortcut.
        ShortcutFacts Facts(const std::filesystem::path& gameDir)
        {
            ShortcutFacts facts;
            facts.gameDir = gameDir.empty() ? gameDir : ResolvedFolder(gameDir);
            facts.defaultDir = ResolvedFolder(DefaultInstallPath());
            facts.program = ProgramFile();
            facts.portable = portable::Current().Active();
#ifdef _WIN32
            facts.windows = true;
#endif
            return facts;
        }

#ifdef _WIN32
        // The desktop (Windows' known folder; it follows OneDrive's folder
        // backup), or NFSMW_TEST_DESKTOP=<folder> (automated runs).
        std::filesystem::path Desktop()
        {
            if (const char* test = std::getenv("NFSMW_TEST_DESKTOP"); test && *test)
                return test;
            return platform::GetKnownFolder(platform::KnownFolder::Desktop);
        }
#endif
    }

    std::filesystem::path ProgramFile()
    {
#ifdef _WIN32
        return platform::ProgramFile();
#else
        return {};
#endif
    }

    ShortcutOutcome MakeGameShortcut(const std::filesystem::path& gameDir)
    {
        ShortcutOutcome outcome;
        outcome.plan = PlanGameShortcut(Facts(gameDir));
        if (!outcome.plan.Make())
        {
            fprintf(stderr, "[installer] no shortcut in %s: %s\n", gameDir.string().c_str(), ShortcutSkipName(outcome.plan.skip));
            return outcome;
        }
        Write(outcome);
        if (outcome.made)
            fprintf(stderr, "[installer] shortcut %s -> %s (starts in %s)\n", outcome.plan.link.string().c_str(),
                outcome.plan.target.string().c_str(), outcome.plan.workingDir.string().c_str());
        else
            fprintf(stderr, "[installer] couldn't make the shortcut %s (the install is fine): %s\n",
                outcome.plan.link.string().c_str(), outcome.error.c_str());
        return outcome;
    }

    ShortcutOutcome MakeDesktopShortcut()
    {
        ShortcutOutcome outcome;
#ifdef _WIN32
        std::filesystem::path desktop = Desktop();
        std::filesystem::path program = ProgramFile();
        if (desktop.empty() || program.empty())
            outcome.error = desktop.empty() ? "the desktop folder is unknown" : "SpeedBreaker.exe's location is unknown";
        else
        {
            outcome.plan = ShortcutTo(desktop / kShortcutName, program);
            Write(outcome);
        }
#else
        outcome.error = "shortcuts are made on Windows only";
#endif
        if (outcome.made)
            fprintf(stderr, "[installer] desktop shortcut %s -> %s\n", outcome.plan.link.string().c_str(),
                outcome.plan.target.string().c_str());
        else
            fprintf(stderr, "[installer] couldn't make the desktop shortcut: %s\n", outcome.error.c_str());
        return outcome;
    }

    void RefreshShortcuts(const std::filesystem::path& gameDir)
    {
#ifdef _WIN32
        const ShortcutFacts facts = Facts(gameDir);
        if (facts.program.empty())
            return;
        std::vector<std::filesystem::path> links;
        if (ShortcutPlan plan = PlanGameShortcut(facts); plan.Make())
            links.push_back(plan.link);
        if (std::filesystem::path desktop = Desktop(); !desktop.empty())
            links.push_back(desktop / kShortcutName);
        for (const std::filesystem::path& link : links)
        {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(link, ec))
                continue;
            std::optional<platform::Shortcut> found = platform::ReadShortcut(link);
            if (!found || !ShortcutFollows(found->target, facts.program))
                continue;
            ShortcutOutcome outcome;
            outcome.plan = ShortcutTo(link, facts.program);
            Write(outcome);
            if (outcome.made)
                fprintf(stderr, "[installer] shortcut %s now starts %s (it started %s)\n", link.string().c_str(),
                    facts.program.string().c_str(), found->target.string().c_str());
            else
                fprintf(stderr, "[installer] couldn't point the shortcut %s at %s: %s\n", link.string().c_str(),
                    facts.program.string().c_str(), outcome.error.c_str());
        }
#else
        (void)gameDir;
#endif
    }
}
