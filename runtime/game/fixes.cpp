// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See fixes.h.
//
// Settings > Fixes: community-sourced fixes ported from PC,
// one option each (the [fixes] table).
#include <stdafx.h>
#include <game/fe.h>
#include <game/fixes.h>
#include <game/fixes_rules.h>
#include <region/region.h>

#include <bit>
#include <cstring>
#include <unordered_map>
#include <vector>

#include <SDL3/SDL.h>

#include <kernel/function.h>
#include <kernel/heap.h>
#include <kernel/memory.h>
#include <ui/quit_game.h>
#include <user/settings.h>

// Shared by several fixes.
namespace
{
    namespace fe = game::fe;
}

namespace
{
    // Fix Timebug: the sim clock (Sim::GetTime), a float each step is added to.
    constexpr uint32_t kSimClock = 0x82A153B8;
    bool s_fixTimebug = false;
    double s_simStep = 0.0;  // the step just added to it
    fixes::rules::ExactClock s_simClock, s_eventClock;
}

// Fix Timebug: as the float sim clock grows, each 1/60 s step added to it
// is rounded, so timers drift (5% faster after 5 hours). It's counted in
// double and stored rounded instead. Ported from WFP (OnSimStep).
void SimClockStepped(PPCRegister& f1)
{
    if (!s_fixTimebug)
        return;
    auto& clock = *static_cast<be<float>*>(g_memory.Translate(region::Addr(kSimClock)));
    s_simStep = f1.f64;
    clock = s_simClock.Stepped(clock, s_simStep);
}

// The scripted events of a scene (a car let go, an effect, an object taken
// away) run on a clock of their own: a second float, set to the first at a
// world's start, that gets the same steps after it. A scene notes its start
// on the first. With only the first counted exactly the two came apart, by
// 1.4 s after 25 minutes without a loading screen and 3.3 s after 34, and
// Earl's car fell from the sky at the start of his race (GitHub issue #156).
// f1: the second clock plus this step; the original steps every running
// scene up to it, then stores it.
SB_HOOK(sub_823A0288)
{
    if (s_fixTimebug)
        ctx.f1.f64 = s_eventClock.Stepped(float(ctx.f1.f64), s_simStep);
    SB_ORIGINAL(sub_823A0288)(ctx, base);
}

// Fix Speed Camera Signs: a sign's piece of road has loaded, and the original
// makes its model and glow at the place in its record (r3: u16 the type,
// floats at +16 x, +20 y, +24 the height). The two signs the game's data puts
// under a road and over a tunnel get the road's height first (issue #159).
namespace
{
    bool s_fixCameraSigns = false;
}

SB_HOOK(sub_823492F0)
{
    if (s_fixCameraSigns)
    {
        const uint32_t type = PPC_LOAD_U16(ctx.r3.u32);
        auto* place = static_cast<be<float>*>(g_memory.Translate(ctx.r3.u32 + 16));
        const float was = place[2];
        const float height = fixes::rules::SignHeight(type, place[0], place[1], was);
        if (height != was)
        {
            fprintf(stderr, "[fixes] Speed camera sign: from %.1f to %.1f m\n", was, height);
            place[2] = height;
        }
    }
    SB_ORIGINAL(sub_823492F0)(ctx, base);
}

// Fix Stuck Weather: cutscene time-of-day events set an overcast override
// (>= 0 replaces the cycle) that is rarely cleared. Cleared in the FE.
// Ported from X360 Stuff Pack (ResetOvercastOverrideAfterNIS).
namespace
{
    constexpr uint32_t kOvercastOverride = 0x82900CCC;  // float, < 0 = off
    constexpr uint32_t kGameFlowState = 0x82A39AD8;     // 3 = in FE
}

// Time-of-day lighting update (per frame).
SB_HOOK(sub_822265D0)
{
    if (settings::GetBool(settings::Id::FixStuckWeather)
        && PPC_LOAD_U32(region::Addr(kGameFlowState)) == 3)
    {
        const uint32_t at = region::Addr(kOvercastOverride);
        auto& overcast = *static_cast<be<float>*>(g_memory.Translate(at));
        if (overcast >= 0.0f)
        {
            fprintf(stderr, "[fixes] Stuck weather: cleared %.3f\n", float(overcast));
            overcast = -1.0f;
        }
    }
    SB_ORIGINAL(sub_822265D0)(ctx, base);
}

// Fix Busted Scenes: the arrest-scene chooser (sub_82135F98) falls through from
// heat 2 and 3 into the next heat's pick, so heat 4+ scenes replace their
// ArrestM04/F23/M07/M14/F14 (and "b") scenes. Ported from NFSMWExOpts
// (BustedNISFix). The hooks (config/nfsmw.toml) end the chooser right after the
// heat 2 or 3 pick, so the next one doesn't overwrite it. r31 is the heat level,
// r30 the picked scene's name.
namespace
{
    bool KeepBustedScene(bool pickedEarlier, const PPCRegister& r31, const PPCRegister& r30)
    {
        if (!pickedEarlier || !settings::GetBool(settings::Id::FixBustedScenes))
            return false;
        fprintf(stderr, "[fixes] Busted scene: heat %u keeps %.32s\n", r31.u32,
            static_cast<const char*>(g_memory.Translate(r30.u32)));
        return true;
    }
}

bool BustedSceneBeforeHeat3Pick(PPCRegister& r31, PPCRegister& r30)
{
    return KeepBustedScene(r31.u32 < 3, r31, r30);
}

bool BustedSceneBeforeHeat4Pick(PPCRegister& r31, PPCRegister& r30)
{
    return KeepBustedScene(r31.u32 < 4, r31, r30);
}

// Fix Leaderboard Refresh: the race leaderboard names/gaps countdown
// (+552, 90) ticks once per 1/30 s of real time, as on a 30 fps 360.
// Inspired by WFP (#1218). r26 = widget, before the game's decrement.
void LeaderboardCountdown(PPCRegister& r26)
{
    struct Pace { uint64_t lastNs; double carry; };
    static std::unordered_map<uint32_t, Pace> s_paces;  // per widget (split screen)
    if (!settings::GetBool(settings::Id::FixLeaderboardRefresh))
    {
        s_paces.clear();
        return;
    }
    uint64_t now = SDL_GetTicksNS();
    // widgets not ticked for 1 s are gone (or paused): their address can be reused
    std::erase_if(s_paces,
        [now](const auto& p) { return now - p.second.lastNs > 1'000'000'000; });
    Pace& pace = s_paces.try_emplace(r26.u32, Pace{ now, 0.0 }).first->second;
    pace.carry += std::min((now - pace.lastNs) / 1e9, 0.25);  // pauses don't burst
    pace.lastNs = now;
    int ticks = int(pace.carry * 30.0);
    pace.carry -= ticks / 30.0;

    uint8_t* base = g_memory.base;
    int32_t counter = int32_t(PPC_LOAD_U32(r26.u32 + 552));
    if (counter > 0)
        // the game takes 1 off next
        PPC_STORE_U32(r26.u32 + 552, uint32_t(std::max(1, counter - ticks + 1)));
}

namespace
{
    // Fix Cop Spoiler Damage: COPSPORTHENCH and COPSPORTGHOST spoilers never get
    // damaged, as the damage zone map lacks their slot (4). Four of its duplicate
    // entries become spoiler entries. Spotted in NFSMW Unlimiter, done from scratch.
    constexpr uint32_t kDamageZoneMap = 0x828F9E88;
    constexpr uint32_t kCopSpoilerSlot = 4;
    struct ZoneSlotEntry
    {
        uint32_t index;  // a duplicate entry: zone, slot
        uint32_t zone;
    };
    constexpr ZoneSlotEntry kCopSpoilerEntries[] = {
        { 5, 1 },   // FRONT, BODY (also entry 2)        -> REAR
        { 38, 6 },  // LEFT, slot 17 (also entry 30)     -> LREAR
        { 39, 7 },  // LEFT, slot 18 (also entry 29)     -> RREAR
        { 64, 8 },  // LFRONT, slot 18 (also entry 61)   -> TOP
    };
}

// Fix Pursuit Crashes: a roadblock is built from a list of cop cars, and
// a car wrecked or despawned meanwhile (back to its abstract vtable)
// gets called. Such cars are skiped. Ported from WFP (RoadblockCarHook).
namespace
{
    constexpr uint32_t kPureCall = 0x826B87F8;      // _purecall
    constexpr uint32_t kFeListeners = 0x82C6F08C;   // vector: begin +4, count +0xC
}

bool RoadblockCarLoaded(PPCRegister& r30)
{
    if (!settings::GetBool(settings::Id::FixPursuitCrashes))
        return false;
    uint8_t* base = g_memory.base;
    const uint32_t car = r30.u32;
    const uint32_t vtable = car ? PPC_LOAD_U32(car) : 0;
    if (vtable && PPC_LOAD_U32(vtable + 0x80) != region::Addr(kPureCall))
        return false;
    fprintf(stderr, "[fixes] Pursuit crash: roadblock skips a destroyed cop car\n");
    return true;
}

// Fix Pursuit Crashes: package-change listeners (pursuit HUD parts as well)
// can leave the list while it's notified, and the loop ran past its end.
// They're notified from a copy, each only while still listed.
// Ported from WFP (NotifyListeners).
SB_HOOK(sub_822AA780)
{
    if (!settings::GetBool(settings::Id::FixPursuitCrashes))
    {
        SB_ORIGINAL(sub_822AA780)(ctx, base);
        return;
    }
    const uint32_t list = region::Addr(kFeListeners);
    auto listed = [&](uint32_t listener) {
        const uint32_t begin = PPC_LOAD_U32(list + 4), count = PPC_LOAD_U32(list + 0xC);
        for (uint32_t i = 0; i < count; i++)
            if (PPC_LOAD_U32(begin + i * 4) == listener)
                return true;
        return false;
    };
    std::vector<uint32_t> listeners(PPC_LOAD_U32(list + 0xC));
    for (uint32_t i = 0; i < listeners.size(); i++)
        listeners[i] = PPC_LOAD_U32(PPC_LOAD_U32(list + 4) + i * 4);
    for (uint32_t listener : listeners)
    {
        if (!listener || !listed(listener))
            continue;
        PPCContext call = ctx;
        call.r3.u64 = listener;
        g_memory.FindFunction(PPC_LOAD_U32(PPC_LOAD_U32(listener) + 0xC))(call, base);
    }
    if (PPC_LOAD_U32(list + 0xC) < listeners.size())
        fprintf(stderr, "[fixes] Pursuit crash: FE listener left while notified\n");
}

// Intro Videos skip (ported from WFP): a skipped movie file is reported
// missing; the game then ends it itself, as it does for any missing movie.
namespace
{
    // Return addresses of sub_82282F18's two movie file probes.
    constexpr uint32_t kMovieProbe1 = 0x82282FAC;
    constexpr uint32_t kMovieProbe2 = 0x82282FD0;

    std::atomic<bool> s_titleReached = false;
    thread_local bool t_skipMovie = false;

    bool SkipMovie(const PPCContext& ctx, uint8_t* base)
    {
        using enum settings::IntroVideos;
        const auto mode = settings::IntroVideos(settings::GetInt(settings::Id::IntroVideos));
        const uint32_t event = ctx.r4.u32;
        if (mode == Original || s_titleReached || !event || PPC_LOAD_U32(event + 0x18) != 7)  // start movie
            return false;
        const uint32_t nameAddress = PPC_LOAD_U32(event + 0x24);  // pointer to the movie name
        if (!nameAddress)
            return false;
        const char* name = static_cast<const char*>(g_memory.Translate(nameAddress));
        return mode == SkipAll
            || (mode == EaLogoOnly && strncasecmp(name, "ealogo", 6) != 0)  // prefix for other locales
            || (mode == SkipEaHd && strcasecmp(name, "eahd_bumper") == 0);
    }
}

// The start movie handler.
SB_HOOK(sub_82282F18)
{
    t_skipMovie = SkipMovie(ctx, base);
    SB_ORIGINAL(sub_82282F18)(ctx, base);
    t_skipMovie = false;
}

// The file probe: 0 (missing) when the handler probes a skipped movie.
SB_HOOK(sub_823BCA60)
{
    const uint32_t lr = static_cast<uint32_t>(ctx.lr);
    if (t_skipMovie && (lr == region::Addr(kMovieProbe1) || lr == region::Addr(kMovieProbe2)))
        ctx.r3.u64 = 0;
    else
        SB_ORIGINAL(sub_823BCA60)(ctx, base);
}

// The title screen message handler.
SB_HOOK(sub_822B8988)
{
    s_titleReached = true;
    SB_ORIGINAL(sub_822B8988)(ctx, base);
}

// The boot sequence's next screen: a late movie-finished signal can arrive
// after the game deleted the sequence (r3 = 0). Ported from WFP NextScreen fix.
// Intro Videos at Original (the default) keeps the original's call.
SB_HOOK(sub_822B8458)
{
    const bool original = settings::IntroVideos(settings::GetInt(settings::Id::IntroVideos)) == settings::IntroVideos::Original;
    if (fixes::rules::BootNextScreenOriginal(original, ctx.r3.u32))
        SB_ORIGINAL(sub_822B8458)(ctx, base);
}

// Not in this build (PR #109's row kept out, SCOPE): Longer Alias Names (saves the original game can't list). Its
// [[midasm_hook]] stays in config/nfsmw.toml (and the PAL configs) as the
// original's behaviour, so the recompiled code and the region tables stay as
// they are.
void AliasNameLengthSet(PPCRegister&) {}
bool AliasListNameFits(PPCRegister&) { return false; }

// Modern Gamepad Layouts (PR #109's row) stays out (SCOPE); its attrib
// mechanism is game/controller_remap.cpp's (Settings > Controls > Controller),
// which also has its hooks of the controls and loading screens' pictures
// (with the Gamepad Prompts pack's "Xbox Guide" hiding) and the
// ControllerPictureChosen [[midasm_hook]]s.

// Skip EA Trax In-Game: in a race, Enter Shop / Engage Event (kActionEngage,
// default D-pad Up / L-Stick Up) plays the next song, and the race standings it
// showed move to Blacklist (kActionPadDown, default D-pad Down / L-Stick Down).
// Free roam Engage / Blacklist stays the original's, while Controls > Driving & HUD >
// Next Song (kActionNextSong, 0x33, default L-Stick Click) skips tracks in both free
// roam and races. It plays the next song through sub_822862A0 with its menu check
// bypassed, then shows the EA Trax banner at once. Off (default): every hook
// checks the setting before acting.
// Inspired by NFSMWExOpts (SkipTrackAnywhere); PR #109's row without Modern
// Gamepad Layouts (no RB skip) and without its free-roam part (a song skip
// when there was no event in reach, and a pursuit's standings on D-pad Down).
namespace
{
    constexpr uint32_t kNextSong = 0x822862A0;
    constexpr uint32_t kNotifyChyron = 0x82203438;    // shows the EA Trax banner
    constexpr uint32_t kTraxSlot = 0x150;             // the music object's slot ...
    constexpr uint32_t kSlotSongs = 0x82A327C0;       // ... its song: slot * 24 here

    // The banner screen waits 5s in game (ticks at 4000Hz) from its start time.
    constexpr uint32_t kTraxScreenName = 0x8206E47C;  // "EA_Trax.fng"
    constexpr uint32_t kFindScreen = 0x822D7528;
    constexpr uint32_t kScreenStart = 0x2C;
    constexpr uint32_t kTicksNow = 0x82A399AC;
    constexpr uint32_t kBannerWaitTicks = 5 * 4000;

    // Race status: nonzero +0x1A28 in a race (free roam: 0).
    constexpr uint32_t kRaceStatus = 0x82A2CB18;
    constexpr uint32_t kRaceStatusMode = 0x1A28;

    // What stops Engage Event in pursuits; in-race skip checks it too.
    constexpr uint32_t kPursuitCounts[] = { 0x82A2D848, 0x82A2D86C };
    constexpr uint32_t kEngageBlocked = 0x82C5A261;

    std::atomic<uint32_t> s_traxSong = 0;
    std::atomic<uint32_t> s_chyronBaseline = 0;
    std::atomic<bool> s_chyronPending = false;
    thread_local bool t_skipTrax = false;
    thread_local bool t_skippingTrax = false;

    bool TraxSkipOn() { return settings::GetBool(settings::Id::InGameTraxSkip); }

    bool InRace(uint8_t* base)
    {
        const uint32_t status = PPC_LOAD_U32(region::Addr(kRaceStatus));
        return status && PPC_LOAD_U32(status + kRaceStatusMode) != 0;
    }

    bool InPursuit(uint8_t* base)
    {
        for (uint32_t count : kPursuitCounts)
            if (int32_t(PPC_LOAD_U32(region::Addr(count))) > 0)
                return true;
        return PPC_LOAD_U8(region::Addr(kEngageBlocked)) != 0;
    }
}

// The HUD action handler's engage availability check (free roam's Engage
// Event): unused, free roam is the original's.
void EngageAvailabilityChecked(PPCRegister&) {}

// The HUD action handler's switch on the action (r11; the HUD in r28).
void HudActionDispatched(PPCRegister& r11, PPCRegister&)
{
    namespace rules = fixes::rules;
    if (!TraxSkipOn())
        return;
    if (r11.u32 != rules::kActionNextSong && r11.u32 != rules::kActionEngage && r11.u32 != rules::kActionPadDown)
        return;
    uint8_t* base = g_memory.base;
    const bool inRace = InRace(base);
    const rules::TraxChoice choice = rules::TraxSkip(true, r11.u32, inRace, inRace && InPursuit(base));
    if (choice.action == r11.u32 && !choice.nextSong)
        return;
    if (r11.u32 == rules::kActionNextSong)
        fprintf(stderr, "[fixes] Skip EA Trax In-Game: Next Song: the next song\n");
    else
        fprintf(stderr, "[fixes] Skip EA Trax In-Game: %s in a race: %s\n",
            r11.u32 == rules::kActionEngage ? "Engage Event" : "Blacklist / Pad Down",
            choice.action == rules::kActionEngage ? "the standings (Engage Event's)"
                : choice.nextSong ? "the next song" : "nothing (a pursuit)");
    r11.u64 = choice.action;
    t_skipTrax = choice.nextSong;
}

// The next-song function's "in the menus" result (r11), while we call it.
void NextSongInMenus(PPCRegister& r11)
{
    if (t_skippingTrax)
        r11.u64 = 1;
}

// HUD action handler (pause, Engage Event, D-pad left/right/down).
SB_HOOK(sub_822A9798)
{
    if (!TraxSkipOn())
    {
        SB_ORIGINAL(sub_822A9798)(ctx, base);
        return;
    }
    t_skipTrax = false;
    SB_ORIGINAL(sub_822A9798)(ctx, base);
    const bool skip = t_skipTrax;
    t_skipTrax = false;
    if (!skip)
        return;
    PPCContext call = ctx;
    t_skippingTrax = true;
    g_memory.FindFunction(region::Addr(kNextSong))(call, base);
    t_skippingTrax = false;
    s_chyronBaseline = s_traxSong.load();
    s_chyronPending = true;
}

// The EA Trax music object update (r3: the object). Once the skip
// happens, shows the banner at once, as LS in the menus does.
SB_HOOK(sub_82202968)
{
    const uint32_t trax = ctx.r3.u32;
    SB_ORIGINAL(sub_82202968)(ctx, base);
    if (!TraxSkipOn())
        return;
    const uint32_t slot = PPC_LOAD_U32(trax + kTraxSlot);
    const uint32_t songs = region::Addr(kSlotSongs);
    const uint32_t song = slot < 64 ? PPC_LOAD_U32(songs + slot * 24) : ~0u;
    s_traxSong = song;
    if (!s_chyronPending || song == s_chyronBaseline)
        return;
    s_chyronPending = false;
    PPCContext call = ctx;
    call.r3.u64 = trax;
    g_memory.FindFunction(region::Addr(kNotifyChyron))(call, base);
    call.r3.u64 = region::Addr(kTraxScreenName);
    g_memory.FindFunction(region::Addr(kFindScreen))(call, base);
    const uint32_t now = PPC_LOAD_U32(region::Addr(kTicksNow));
    if (const uint32_t screen = call.r3.u32)
        PPC_STORE_U32(screen + kScreenStart, now - kBannerWaitTicks);
}

// Not in this build (PR #109's rows kept out, SCOPE): Max Perf Button in Career
// and World Map During Events (game rules). Their [[midasm_hook]]s stay in
// config/nfsmw.toml (and the PAL configs) as the original's behaviour, so the
// recompiled code and the region tables stay as they are.
bool MaxPerformanceCareerCheck() { return false; }
bool WorldMapEventCheck() { return false; }

// Percent Complete in 1-Lap Races: a one-lap circuit shows LAP 1/1 the whole
// race. On, the race progress text (sub_8229FDD8) jumps to the branch it
// takes in a Sprint (config/nfsmw.toml), so the game draws its own COMPLETE %
// meter; races of two or more laps keep LAP x/y. Off (the default) returns at
// once. r3 = race type (0 = no race), r31 = the widget (+60: the lap total).
// Ported from NFSMWExOpts (ShowPercentOn1LapRaces), PR #109's row renamed.
bool RaceProgressLapText(PPCRegister& r3, PPCRegister& r31)
{
    if (!settings::GetBool(settings::Id::PercentComplete1Lap) || r3.u32 == 0)
        return false;
    uint8_t* base = g_memory.base;
    return fixes::rules::PercentInsteadOfLap(r3.u32, PPC_LOAD_U32(r31.u32 + 60));
}

// Main Menu Quit: Menus & Shops > Back (fe::kPadBack) on the main menu opens
// the Yes/No dialog with QUIT_GAME; Accept quits as Settings > Quit Game does.
namespace
{
    constexpr uint32_t kMainMenuScreen = 0x82079AAC;  // MainMenu's screen vtable
    constexpr uint32_t kQuitYes = fe::Hash("SB_QUIT_GAME_YES");

    uint32_t s_pressedScreen = 0;  // Menus & Shops > Back was pressed in the main menu root

    void NoteMainMenuBack(uint32_t message, uint32_t package)
    {
        if (message != fe::kPadBack)
            return;
        const uint32_t screen = fe::ScreenOf(package);
        if (fe::IsScreen(screen, region::Addr(kMainMenuScreen)))
            s_pressedScreen = screen;
    }
}

// The main menu's message handler (r3: the screen, r4: the message).
SB_HOOK(sub_82237498)
{
    fe::MarkFrontendSeen();
    const uint32_t screen = ctx.r3.u32;
    const uint32_t message = ctx.r4.u32;
    SB_ORIGINAL(sub_82237498)(ctx, base);
    if (screen == s_pressedScreen)
    {
        s_pressedScreen = 0;
        fe::ShowYesNoDialog(ctx, base, screen,
            fe::Hash("QUIT_GAME"), kQuitYes, fe::Hash("SB_QUIT_GAME_NO"));
    }
    else if (message == kQuitYes)
    {
        SDL_Event e{ .type = SDL_EVENT_QUIT };  // SDL stamps the time
        if (SDL_PushEvent(&e))
            fprintf(stderr, "[fixes] Main menu quit: quitting\n");
    }
}

// Hide Xbox Live Entry: the main menu builder (sub_82237900) skips
// the Xbox Live row. Inspired by NFSMWExOpts (ShowOnline).
bool HideXboxLiveEntry()
{
    return settings::GetBool(settings::Id::HideXboxLiveEntry);
}

namespace
{
    // Hide ESRB Disclaimer: the USA build splash screen (sub_822B8500) plays
    // "SHOW" on the "Game Experience May Change During Online Play" notice
    // object; the other builds don't. "On" skips that call on the USA build.
    // Matched by object name hash (FEObject +0x10), not return address: the
    // PAL builds changed the splash code.
    constexpr uint32_t kEsrbNoticeObject = 0xBDE7FA72;
    constexpr uint32_t kShowScriptHash = 0x1CA7C0;  // "SHOW"

    bool HideEsrbNotice(const PPCContext& ctx, uint8_t* base)
    {
        return region::Current() == region::Release::Usa
            && ctx.r4.u32 == kShowScriptHash
            && ctx.r3.u32 != 0
            && PPC_LOAD_U32(ctx.r3.u32 + 0x10) == kEsrbNoticeObject
            && settings::GetBool(settings::Id::HideEsrbDisclaimer);
    }
}

// Plays a script on a screen object (r4: the script's hash).
// Fixes that skip one of its calls check here.
SB_HOOK(sub_8227FF60)
{
    fe::MarkFrontendSeen();
    if (HideEsrbNotice(ctx, base))
        return;
    SB_ORIGINAL(sub_8227FF60)(ctx, base);
}

// Not in this build (PR #109's row kept out, SCOPE): Show HUD on Look Back (a
// HUD presentation from another game). Its [[midasm_hook]] stays in
// config/nfsmw.toml (and the PAL configs) as the original's behaviour, so the
// recompiled code and the region tables stay as they are.
void HudLookbackRead(PPCRegister&) {}

// Mirror in Chase Cams: the Xbox 360 game shows the rear-view mirror in every
// camera. Hidden takes the 3D mirror and the radar's mirror frame out of the
// two chase cameras; the bumper and hood cameras keep them. Shown (the
// default) is the original: both hooks check the setting before anything
// else, and do nothing when the game's own mirror option is off.
// Reverse of NFSMWExOpts (EnableCameras, the rearview mirror addition).
namespace
{
    constexpr uint32_t kFeDatabase = 0x82A2C684;  // its +0x10: player 0 settings
    constexpr uint32_t kSettingsCamera = 0x94;    // the camera (fixes_rules.h)

    bool HideMirrorForCamera(uint8_t* base)
    {
        if (settings::MirrorInChaseCams(settings::GetInt(settings::Id::MirrorInChaseCams))
            != settings::MirrorInChaseCams::Hidden)
            return false;
        const uint32_t db = PPC_LOAD_U32(region::Addr(kFeDatabase));
        const uint32_t player = db ? PPC_LOAD_U32(db + 0x10) : 0;
        return player && fixes::rules::HideMirror(true, PPC_LOAD_U32(player + kSettingsCamera));
    }
}

SB_HOOK(sub_822AA818)
{
    SB_ORIGINAL(sub_822AA818)(ctx, base);
    if (ctx.r3.u32 != 0 && HideMirrorForCamera(base))
        ctx.r3.u64 = 0;
}

// Radar update (sub_82297840), r10 = the mirror option. Drops the mirror
// frame when the mirror is hidden.
void RadarMirrorOptionRead(PPCRegister& r10)
{
    if (r10.u32 != 0 && HideMirrorForCamera(g_memory.base))
        r10.u64 = 0;
}

// Tips on Loading Screens: tip choice of the loading screen picker.
// 28 = plain Loading.fng (27 = controller picture, else a tip idx).
SB_HOOK(sub_822B9980)
{
    if (settings::TipsOnLoadscreens(settings::GetInt(settings::Id::TipsOnLoadscreens))
        == settings::TipsOnLoadscreens::Hidden)
        ctx.r3.u64 = 28;
    else
        SB_ORIGINAL(sub_822B9980)(ctx, base);
}

// Subtitles: sub_822874C8 loads a movie's subtitles only when the game language
// differs from the VO or the movie is a tutorial. The hooks (config/nfsmw.toml):
// Force On skips both checks (ported from NFSMWExOpts ShowSubs),
// Force Off the language one, so only tutorials keep them (ported from WFP).
static bool SubtitlesMode(settings::Subtitles mode)
{
    return settings::Subtitles(settings::GetInt(settings::Id::Subtitles)) == mode;
}

bool SubtitlesForceOn()
{
    return SubtitlesMode(settings::Subtitles::ForceOn);
}

bool SubtitlesForceOff()
{
    return SubtitlesMode(settings::Subtitles::ForceOff);
}

// Unlock All Content, a developer switch with no menu row and no settings.toml
// key: NFSMW_FIX_UNLOCK_ALL=1 sets the game's debug UnlockAllThings byte at
// launch, and the game's unlock checks pass while it's set (every car, part
// and race, in Career, Quick Race and split-screen). The byte is RAM only and
// never saved, but what is bought or won while it's on is saved as usual and
// stays in the profile after. Unset (or "0"), nothing is written.
// Ported from NFSMWExOpts (UnlockAllThings); PR #109's row, as a variable.
namespace
{
    constexpr uint32_t kUnlockAllThings = 0x82A2CE00;
}

// Fixes that don't log when they act: announced at boot when
// changed from the default, and whenever they are switched.
namespace
{
    constexpr settings::Id kAnnounced[] = {
        settings::Id::FixLeaderboardRefresh, settings::Id::InGameTraxSkip,
        settings::Id::PercentComplete1Lap, settings::Id::MirrorInChaseCams,
        settings::Id::TipsOnLoadscreens, settings::Id::Subtitles,
        settings::Id::FixBusDepotGlass,
    };

    const char* StateText(settings::Id id)
    {
        const settings::Option& o = settings::Info(id);
        if (o.type == settings::Type::Bool)
            return settings::GetBool(id) ? "on" : "off";
        for (const settings::EnumEntry& e : o.entries)
            if (e.value == settings::GetInt(id))
                return e.label;
        return "?";
    }

    void AnnounceFix(settings::Id id)
    {
        fprintf(stderr, "[fixes] %s: %s\n", settings::Info(id).label, StateText(id));
    }
}

namespace fixes
{
    void ApplyAtBoot()
    {
        static double announced[std::size(kAnnounced)];
        for (size_t i = 0; i < std::size(kAnnounced); i++)
        {
            announced[i] = settings::GetValue(kAnnounced[i]);
            if (announced[i] != settings::DefaultValue(kAnnounced[i]))
                AnnounceFix(kAnnounced[i]);
        }
        static const uint32_t announceListener = settings::Subscribe([](settings::Id id) {
            for (size_t i = 0; i < std::size(kAnnounced); i++)
                if (kAnnounced[i] == id && settings::GetValue(id) != announced[i])
                {
                    announced[i] = settings::GetValue(id);
                    AnnounceFix(id);
                }
        });
        (void)announceListener;
        if (settings::GetBool(settings::Id::FixTimebug))
        {
            s_fixTimebug = true;
            fprintf(stderr, "[fixes] Timebug: on\n");
        }
        if (settings::GetBool(settings::Id::FixSpeedCameraSigns))
        {
            s_fixCameraSigns = true;
            fprintf(stderr, "[fixes] Speed camera signs: on\n");
        }
        if (settings::GetBool(settings::Id::FixCopSpoilerDamage))
        {
            auto* map = static_cast<be<uint32_t>*>(g_memory.Translate(region::Addr(kDamageZoneMap)));
            for (const ZoneSlotEntry& e : kCopSpoilerEntries)
            {
                map[e.index * 2] = e.zone;
                map[e.index * 2 + 1] = kCopSpoilerSlot;
            }
            fprintf(stderr, "[fixes] Cop spoiler damage: on\n");
        }
        if (ui::quit::kOffered && settings::GetBool(settings::Id::MainMenuQuit))
        {
            fe::OnUnhandledButton(NoteMainMenuBack);
            fprintf(stderr, "[fixes] Main menu quit: on\n");
        }
        if (fixes::rules::EnvOn(std::getenv("NFSMW_FIX_UNLOCK_ALL")))
        {
            *static_cast<uint8_t*>(g_memory.Translate(region::Addr(kUnlockAllThings))) = 1;
            fprintf(stderr, "[fixes] DEVELOPER SWITCH NFSMW_FIX_UNLOCK_ALL is set: every car, part and race is "
                            "unlocked (the game's debug byte); what is bought or won meanwhile is saved to the profile\n");
        }
    }
}
