// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See controller_remap.h.
//
// Combines GitHub #27 custom controller remapping (game/controller_layout.h)
// with per-context keyboard operation mapping (game/controller_keys.h):
//   - Physical controllers use the game's active Control Type (1-10) when
//     [controller] is at its default, or the player's #27 layout when modified.
//   - Keyboards resolve per map context (Driving, HUD, Menus) from holder + 628
//     without leaking across transitions; when #27 is active on player 1,
//     controller and keyboard/wheel read separate maps and merge by action
//     (game/controller_split.h).
#include <stdafx.h>
#include "controller_remap.h"
#include <game/controller_keys.h>
#include <game/controller_layout.h>
#include <game/controller_split.h>
#include <game/fe.h>
#include <game/mods.h>
#include <game/split_screen.h>
#include <hid/input.h>
#include <region/region.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <kernel/function.h>
#include <kernel/heap.h>
#include <kernel/memory.h>
#include <user/settings.h>

// Called by helpers above their hooks.
SB_ORIGINAL_AHEAD(sub_8239D8F0)
SB_ORIGINAL_AHEAD(sub_8239DB08)

namespace
{
    namespace ctl = game::controller;
    namespace keys = game::keys;
    namespace km = hid::keymap;
    namespace split = game::controller::split;

    constexpr uint32_t kConfiguration1 = 0xAD37E45A;  // stick steering: the game's default, and #27's base
    constexpr uint32_t kHolderDevice = 616;             // the map holder: its device...
    constexpr uint32_t kHolderKey = 628;                // ...and collection (sub_8239D8F0's early-out compares both)
    constexpr uint32_t kX360Stick = 0xEC3C0443;         // LOADING_CONTROLLER_X360; the D-pad one is +1
    constexpr uint32_t kLabelTable = 0x828FFBB0;        // 17 slots x 5 configurations, label hashes
    constexpr uint32_t kControlsPlayer = 0x82A2C518;    // the controls screen's player
    constexpr uint32_t kFeDatabase = 0x82A2C684;        // its +0x10: the players' settings
    constexpr uint32_t kGameFlowState = 0x82A39AD8;     // 3 = Frontend
    constexpr uint32_t kFindScreen = 0x822D7528;        // cFEng::FindScreen(const char*)
    constexpr uint32_t kPackageEnabledOffset = 40;      // nonzero when package accepts input
    constexpr uint32_t kWorldMapDrawerOpenOffset = 368; // nonzero while Icon Visibility drawer is open

    enum class Map : uint8_t { Other, Type, Hud };

    uint32_t FindScreenByName(const PPCContext& ctx, uint8_t* base, const char* name)
    {
        if (!base || !game::fe::FrontendSeen() || !name || ctx.r1.u32 < 0x200)
            return 0;
        const size_t len = std::strlen(name);
        if (len == 0 || len >= 48)
            return 0;
        const uint32_t nameAddr = ctx.r1.u32 - 0x40;
        std::array<uint8_t, 48> saved{};
        std::memcpy(saved.data(), base + nameAddr, len + 1);
        std::memcpy(base + nameAddr, name, len + 1);

        PPCContext call = ctx;
        call.r1.u32 = ctx.r1.u32 - 0x100;
        PPC_STORE_U32(call.r1.u32, ctx.r1.u32);
        call.r3.u64 = nameAddr;
        g_memory.FindFunction(region::Addr(kFindScreen))(call, base);

        std::memcpy(base + nameAddr, saved.data(), len + 1);
        return call.r3.u32;
    }

    bool ScreenAcceptsInput(uint8_t* base, uint32_t screen)
    {
        if (!game::split_screen::PlausibleObject(screen))
            return false;
        const uint32_t pkg = PPC_LOAD_U32(screen + game::fe::kScreenPackageOffset);
        return game::split_screen::PlausibleObject(pkg) && PPC_LOAD_U8(pkg + kPackageEnabledOffset) != 0;
    }

    keys::MenuScreen DetectMenuScreen(const PPCContext& ctx, uint8_t* base)
    {
        const uint32_t wm = FindScreenByName(ctx, base, "WorldMapMain.fng");
        if (ScreenAcceptsInput(base, wm) && PPC_LOAD_U8(wm + kWorldMapDrawerOpenOffset) == 0)
            return keys::MenuScreen::WorldMap;
        const uint32_t sc = FindScreenByName(ctx, base, "Showcase.fng");
        if (ScreenAcceptsInput(base, sc))
            return keys::MenuScreen::Showcase;
        return keys::MenuScreen::Normal;
    }

    Map MapOf(uint32_t collection)
    {
        if (collection == keys::kHudDpad || collection == keys::kHudStick)
            return Map::Hud;
        if (keys::ControlTypeFromCollectionHash(collection) > 0)
            return Map::Type;
        return Map::Other;
    }

    int LogLevel()
    {
        static const int level = [] {
            const char* v = std::getenv("NFSMW_CONTROLLER_LOG");
            if (!v || !*v || !strcmp(v, "0") || !strcmp(v, "split"))
                return 0;
            return !strcmp(v, "all") ? 2 : 1;
        }();
        return level;
    }

    // Active Control Type (1-10) observed from player 1's map / JoystickSettings.
    std::atomic<int> s_detectedControlType{ 1 };
    std::atomic<bool> s_profileControlTypeSeen{ false };

    void ObserveControlType(int type, bool fromProfile)
    {
        const int t = keys::NormalizeControlType(type);
        s_detectedControlType.store(t, std::memory_order_relaxed);
        if (fromProfile)
            s_profileControlTypeSeen.store(true, std::memory_order_relaxed);
        if (settings::HasPendingLegacyKeys())
        {
            if (fromProfile)
                settings::ConfirmLegacyControlType(t);
            else if (t != settings::LegacyKeysControlType())
                settings::CarryLegacyKeysForControlType(t);
        }
    }

    uint32_t JoystickSettings(uint8_t* base, uint32_t player)
    {
        if (!base || player >= 4)
            return 0;
        const uint32_t db = PPC_LOAD_U32(region::Addr(kFeDatabase));
        if (!game::split_screen::PlausibleObject(db))
            return 0;
        const uint32_t players = PPC_LOAD_U32(db + 0x10);
        return game::split_screen::PlausibleObject(players) ? players + 20 * player + 136 : 0;
    }

    void SyncDetectedTypeFromJoystick(uint8_t* base, uint32_t player, bool fromProfile = true)
    {
        if (player != 0)
            return;
        const uint32_t js = JoystickSettings(base, player);
        if (!js)
            return;
        const uint8_t stick = PPC_LOAD_U8(js + 7);
        const uint32_t config = PPC_LOAD_U32(js + 8);
        if (config < 5)
        {
            const int type = (stick ? 1 : 6) + int(config);
            ObserveControlType(type, fromProfile || type != 1);
        }
    }

    bool FrontendActive(uint8_t* base)
    {
        if (!base)
            return false;
        return PPC_LOAD_U32(region::Addr(kGameFlowState)) == 3;
    }

    // #27 controller layout in effect, re-read when any setting changes. Any thread.
    struct State
    {
        uint64_t generation = ~0ull;
        ctl::Layout layout = ctl::DefaultLayout();
        ctl::SecondaryLayout secondary = ctl::DefaultSecondaryLayout();
        bool active = false;
    };
    std::atomic<bool> s_everActive = false;

    const State& Current()
    {
        thread_local State state;
        const uint64_t generation = settings::Generation();
        if (generation != state.generation)
        {
            state.generation = generation;
            state.layout = ctl::EffectiveLayout();
            state.secondary = ctl::EffectiveSecondaryLayout();
            state.active = !ctl::IsDefault(state.layout) || !ctl::IsSecondaryDefault(state.secondary);
            if (state.active && !s_everActive.exchange(true))
                fprintf(stderr, "[controller] a custom controller layout is in use\n");
        }
        return state;
    }

    // The map holders the game builds into, with the #27 layout each was built with.
    struct Holder
    {
        uint32_t at;
        ctl::Layout layout;
        ctl::SecondaryLayout secondary;
        bool active;
        uint32_t own = 0;  // our own-map holder with the game's Control Type bindings for split/merge
    };
    std::mutex s_holdersMutex;
    std::vector<Holder> s_holders;

    bool Stale(uint32_t at, const State& st)
    {
        std::lock_guard lock(s_holdersMutex);
        for (Holder& h : s_holders)
            if (h.at == at)
            {
                if (h.active == st.active && (!st.active || (h.layout == st.layout && h.secondary == st.secondary)))
                    return false;
                h.layout = st.layout;
                h.secondary = st.secondary;
                h.active = st.active;
                return true;
            }
        s_holders.push_back({ at, st.layout, st.secondary, st.active });
        return true;
    }

    bool LayoutHolder(uint32_t at, uint32_t& own)
    {
        std::lock_guard lock(s_holdersMutex);
        for (const Holder& h : s_holders)
            if (h.at == at)
            {
                own = h.own;
                return h.active;
            }
        return false;
    }

    void SetOwnHolder(uint32_t at, uint32_t own)
    {
        std::lock_guard lock(s_holdersMutex);
        for (Holder& h : s_holders)
            if (h.at == at)
                h.own = own;
    }

    void NotLayout(uint32_t at)
    {
        std::lock_guard lock(s_holdersMutex);
        for (Holder& h : s_holders)
            if (h.at == at)
                h.active = false;
    }

    constexpr uint32_t kRecordSize = 0x20;
    constexpr uint32_t kMaxRecords = 2;  // Look Back's two rows
    struct Attribute
    {
        uint32_t key = 0;
        bool hud = false;
        uint32_t node = 0, array = 0;
        uint32_t count = 0;
    };
    std::vector<Attribute> s_attributes;
    uint32_t s_names[ctl::kInputs] = {};
    std::mutex s_dataMutex;

    uint32_t GuestAlloc(size_t size)
    {
        void* p = g_userHeap.Alloc(size);
        memset(p, 0, size);
        return g_memory.MapVirtual(p);
    }

    void WriteData(uint8_t* base, const ctl::Layout& layout, const ctl::SecondaryLayout& sec)
    {
        if (s_attributes.empty())
        {
            for (size_t i = 0; i < ctl::kInputs; i++)
            {
                const char* name = ctl::kInputTable[i].attrib;
                const size_t len = strlen(name) + 1;
                s_names[i] = GuestAlloc(len);
                memcpy(base + s_names[i], name, len);
            }
            for (const ctl::ActionInfo& a : ctl::kActionTable)
            {
                const uint32_t key = ctl::hash::Key32(a.attrib);
                bool seen = false;
                for (const Attribute& at : s_attributes)
                    seen |= at.key == key;
                if (seen)
                    continue;
                Attribute at;
                at.key = key;
                at.hud = a.hud;
                at.node = GuestAlloc(16);
                at.array = GuestAlloc(8 + kRecordSize * kMaxRecords);
                s_attributes.push_back(at);
            }
        }
        for (Attribute& at : s_attributes)
        {
            at.count = 0;
            for (size_t i = 0; i < ctl::kActions; i++)
            {
                const ctl::ActionInfo& a = ctl::kActionTable[i];
                if (ctl::hash::Key32(a.attrib) != at.key || at.count >= kMaxRecords)
                    continue;
                auto append = [&](ctl::Input input) {
                    if (size_t(input) >= ctl::kInputs || at.count >= kMaxRecords)
                        return;
                    const char* name = ctl::Info(input).attrib;
                    const uint64_t h64 = ctl::hash::Key64(name);
                    const uint32_t r = at.array + 8 + kRecordSize * at.count++;
                    PPC_STORE_U32(r + 0, uint32_t(h64 >> 32));
                    PPC_STORE_U32(r + 4, uint32_t(h64));
                    PPC_STORE_U32(r + 8, ctl::hash::Key32(name));
                    PPC_STORE_U32(r + 12, s_names[size_t(input)]);
                    PPC_STORE_U32(r + 16, a.flag);
                    PPC_STORE_U32(r + 20, std::bit_cast<uint32_t>(ctl::RecordDeadzone(a, input)));
                    PPC_STORE_U32(r + 24, 0);
                    PPC_STORE_U32(r + 28, 0);
                };
                append(layout[i]);
                if (const size_t secIdx = ctl::SecondaryIndex(a.action);
                    secIdx < ctl::kSecondaryActions && sec[secIdx] != ctl::Input::Count && sec[secIdx] != layout[i])
                    append(sec[secIdx]);
            }
            PPC_STORE_U16(at.array + 0, uint16_t(at.count));
            PPC_STORE_U16(at.array + 2, uint16_t(at.count));
            PPC_STORE_U16(at.array + 4, uint16_t(kRecordSize));
            PPC_STORE_U16(at.array + 6, 0);
        }
    }

    std::atomic<int> s_builds = 0;
    thread_local Map t_building = Map::Other;
    thread_local bool t_logging = false;

    const char* GuestName(uint8_t* base, uint32_t at)
    {
        if (at == 0 || at >= 0xC0000000u)
            return "?";
        const char* s = reinterpret_cast<const char*>(base + at);
        return strnlen(s, 16) < 16 ? s : "?";
    }

    void LogRecord(uint8_t* base, uint32_t r, std::string& line)
    {
        char buf[160];
        const float dz = std::bit_cast<float>(uint32_t(PPC_LOAD_U32(r + 20)));
        const float f24 = std::bit_cast<float>(uint32_t(PPC_LOAD_U32(r + 24)));
        snprintf(buf, sizeof(buf), " [%s %08X %08X %08X flag %u dz %.3f f24 %.3f]", GuestName(base, PPC_LOAD_U32(r + 12)),
            PPC_LOAD_U32(r), PPC_LOAD_U32(r + 4), PPC_LOAD_U32(r + 8), PPC_LOAD_U32(r + 16), dz, f24);
        line += buf;
    }

    void LogLookup(uint8_t* base, uint32_t out, uint32_t key, const char* what)
    {
        const uint32_t node = PPC_LOAD_U32(out + 8);
        const uint32_t single = PPC_LOAD_U32(out + 12);
        if (!node && !single)
            return;
        char buf[160];
        const uint8_t flags = node ? PPC_LOAD_U8(node + 0xB) : 0;
        const uint32_t instance = PPC_LOAD_U32(out);
        const uint32_t rel = instance ? PPC_LOAD_U32(instance + 8) : 0;
        snprintf(buf, sizeof(buf), "[controller]   %08X node %08X flags %02X single %08X%s:", key, node, flags, single, what);
        std::string line = buf;
        if (single)
            LogRecord(base, single, line);
        else if (node && (flags & 0x02))
        {
            const uint32_t array = PPC_LOAD_U32(node + 4) + ((flags & 0x10) ? rel : 0);
            const uint32_t count = PPC_LOAD_U16(array + 2), size = PPC_LOAD_U16(array + 4);
            const uint32_t pad = (PPC_LOAD_U16(array + 6) & 0x8000) ? 8 : 0;
            snprintf(buf, sizeof(buf), " array %08X count %u size %u", array, count, size);
            line += buf;
            for (uint32_t i = 0; i < count && i < 8 && size; i++)
                LogRecord(base, array + 8 + pad + size * i, line);
        }
        else if (node)
        {
            const uint32_t value = (flags & 0x20) ? node + 4 : PPC_LOAD_U32(node + 4) + ((flags & 0x10) ? rel : 0);
            LogRecord(base, value, line);
        }
        fprintf(stderr, "%s\n", line.c_str());
    }

    void Build(PPCContext& ctx, uint8_t* base, uint32_t collection, Map ours, const State* st)
    {
        PPCContext call = ctx;
        call.r5.u64 = collection;
        const bool log = LogLevel() != 0;
        if (log)
            fprintf(stderr, "[controller] build %08X for %08X (device %d, lr %08X)%s\n", collection, ctx.r5.u32, int(call.r4.s32),
                uint32_t(ctx.lr), ours == Map::Other ? "" : ours == Map::Type ? ": the layout's actions" : ": the layout's HUD actions");
        else if (ours != Map::Other)
            fprintf(stderr, "[controller] player %d's %s map: the layout (from %08X; the game asked for %08X)\n", int(call.r4.s32),
                ours == Map::Type ? "driving" : "HUD", collection, ctx.r5.u32);
        std::unique_lock lock(s_dataMutex, std::defer_lock);
        if (ours != Map::Other)
        {
            lock.lock();
            WriteData(base, st->layout, st->secondary);
        }
        t_building = ours;
        t_logging = log;
        s_builds.fetch_add(1, std::memory_order_relaxed);
        SB_ORIGINAL(sub_8239D8F0)(call, base);
        s_builds.fetch_sub(1, std::memory_order_relaxed);
        t_building = Map::Other;
        t_logging = false;
    }
}

namespace game::controller
{
    int DetectedControlType()
    {
        return s_detectedControlType.load(std::memory_order_relaxed);
    }

    bool ProfileControlTypeSeen()
    {
        return s_profileControlTypeSeen.load(std::memory_order_relaxed);
    }
}

// Builds an input map (r3: holder, r4: device, r5: collection key).
SB_HOOK(sub_8239D8F0)
{
    const uint32_t key = ctx.r5.u32;
    if (ctx.r4.s32 == 0)
        if (const int type = keys::ControlTypeFromCollectionHash(key); type > 0)
            ObserveControlType(type, true);

    const int log = LogLevel();
    if (log == 0 && !s_everActive.load(std::memory_order_relaxed) && !Current().active)
    {
        SB_ORIGINAL(sub_8239D8F0)(ctx, base);
        return;
    }
    const uint32_t holder = ctx.r3.u32;
    if (log == 2)
    {
        static std::atomic<bool> s_dumped = false;
        if (!s_dumped.exchange(true))
        {
            for (uint32_t c : keys::kTypeCollections)
                Build(ctx, base, c, Map::Other, nullptr);
            Build(ctx, base, keys::kHudDpad, Map::Other, nullptr);
            Build(ctx, base, keys::kHudStick, Map::Other, nullptr);
            fprintf(stderr, "[controller] (the dump's builds end; the game's own follows)\n");
            PPC_STORE_U32(holder + kHolderKey, 0);
        }
    }
    const Map map = key ? MapOf(key) : Map::Other;
    const State& st = Current();
    if (map == Map::Other)
    {
        if (s_everActive.load(std::memory_order_relaxed))
            NotLayout(holder);
        const bool builds = int32_t(ctx.r4.s32) != int32_t(PPC_LOAD_U32(holder + kHolderDevice)) || key != PPC_LOAD_U32(holder + kHolderKey);
        if (log && builds)
            Build(ctx, base, key, Map::Other, nullptr);
        else
            SB_ORIGINAL(sub_8239D8F0)(ctx, base);
        return;
    }
    if (s_everActive.load(std::memory_order_relaxed) && Stale(holder, st))
        PPC_STORE_U32(holder + kHolderKey, 0);
    if (!st.active)
    {
        const bool builds = int32_t(ctx.r4.s32) != int32_t(PPC_LOAD_U32(holder + kHolderDevice)) || key != PPC_LOAD_U32(holder + kHolderKey);
        if (log && builds)
            Build(ctx, base, key, Map::Other, nullptr);
        else
            SB_ORIGINAL(sub_8239D8F0)(ctx, base);
        return;
    }
    if (int32_t(ctx.r4.s32) == int32_t(PPC_LOAD_U32(holder + kHolderDevice)) && key == PPC_LOAD_U32(holder + kHolderKey))
        return;
    // Stick steering's HUD collection (`0x26190AC6` = keys::kHudDpad) is the base for #27 HUD maps.
    const uint32_t from = map == Map::Type ? kConfiguration1 : keys::kHudDpad;
    Build(ctx, base, from, map, &st);
    if (PPC_LOAD_U32(holder + kHolderKey) == from)
        PPC_STORE_U32(holder + kHolderKey, key);
}

// Attribute lookup hook for #27 custom controller map builds.
SB_HOOK(sub_8214B758)
{
    const uint32_t out = ctx.r3.u32;
    const uint32_t key = ctx.r5.u32;
    SB_ORIGINAL(sub_8214B758)(ctx, base);
    if (s_builds.load(std::memory_order_relaxed) == 0)
        return;
    const Map map = t_building;
    if (map == Map::Other)
    {
        if (t_logging)
            LogLookup(base, out, key, "");
        return;
    }
    for (const Attribute& at : s_attributes)
    {
        if (at.key != key || at.hud != (map == Map::Hud))
            continue;
        if (t_logging)
            LogLookup(base, out, key, " (the game's)");
        const uint32_t original = PPC_LOAD_U32(out + 8);
        for (uint32_t i = 0; i < 16; i += 4)
            if (i != 4)
                PPC_STORE_U32(at.node + i, original ? PPC_LOAD_U32(original + i) : (i == 0 ? key : 0));
        PPC_STORE_U8(at.node + 0xB, ((original ? PPC_LOAD_U8(original + 0xB) : 0) & ~0x30) | 0x02);
        PPC_STORE_U32(at.node + 4, at.array);
        PPC_STORE_U32(out + 8, at.node);
        PPC_STORE_U32(out + 12, 0);
        if (t_logging)
            LogLookup(base, out, key, " (the layout's)");
        return;
    }
    if (t_logging)
        LogLookup(base, out, key, "");
}

namespace
{
    constexpr uint32_t kHolderList = 624;
    constexpr uint32_t kHolderSize = 0x300;
    constexpr uint32_t kEntryAction = 20;
    constexpr uint32_t kEntryInput = 24;
    constexpr uint32_t kEntryValue = 32;
    constexpr uint32_t kDeviceInputArray = 24;
    constexpr uint32_t kDevicePort = 36;
    constexpr uint32_t kDeviceInputCount = 776;
    constexpr uint32_t kMaxDeviceInputs = 32;

    float LoadFloat(uint8_t* base, uint32_t at) { return std::bit_cast<float>(uint32_t(PPC_LOAD_U32(at))); }
    void StoreFloat(uint8_t* base, uint32_t at, float v) { PPC_STORE_U32(at, std::bit_cast<uint32_t>(v)); }

    template <typename F>
    void ForEachEntry(uint8_t* base, uint32_t holder, F f)
    {
        const uint32_t list = PPC_LOAD_U32(holder + kHolderList);
        const uint32_t end = list ? PPC_LOAD_U32(list + 4) : 0;
        if (!end)
            return;
        uint32_t n = 0;
        for (uint32_t e = PPC_LOAD_U32(end); e && e != end && n < 4096; e = PPC_LOAD_U32(e), n++)
            f(e);
    }

    const char* InputName(uint8_t* base, uint32_t device, uint32_t input)
    {
        if (input >= std::min<uint32_t>(PPC_LOAD_U32(device + kDeviceInputCount), kMaxDeviceInputs))
            return "?";
        const split::DeviceInput* in = split::Find(PPC_LOAD_U32(PPC_LOAD_U32(device + kDeviceInputArray) + 16 * input + 4));
        return in ? in->name : "?";
    }

    bool SplitLog()
    {
        static const bool on = [] {
            const char* v = std::getenv("NFSMW_CONTROLLER_LOG");
            return v && *v && strcmp(v, "0") != 0;
        }();
        return on;
    }

    // Prevents a single physical press that enters or leaves a menu from
    // double-firing on the newly active context while the key stays held.
    struct TransitionLatch
    {
        hid::KeyMask prevKeys;
        hid::KeyMask suppressMenu;
        hid::KeyMask suppressGameplay;
        std::vector<uint32_t> cycleHolders;
        bool cycleHadGameplay = false;
        bool gameplayWasActive = false;

        hid::KeyMask MaskFor(uint8_t* base, uint32_t holder, Map map, const hid::KeyMask& raw)
        {
            if (std::find(cycleHolders.begin(), cycleHolders.end(), holder) != cycleHolders.end())
            {
                gameplayWasActive = cycleHadGameplay && !FrontendActive(base);
                cycleHolders.clear();
                cycleHadGameplay = false;
            }
            cycleHolders.push_back(holder);
            if (map == Map::Type || map == Map::Hud)
                cycleHadGameplay = true;

            for (size_t w = 0; w < std::size(raw.words); w++)
            {
                prevKeys.words[w] &= raw.words[w];
                suppressMenu.words[w] &= raw.words[w];
                suppressGameplay.words[w] &= raw.words[w];
            }

            hid::KeyMask rising;
            bool anyRising = false;
            for (size_t w = 0; w < std::size(raw.words); w++)
            {
                rising.words[w] = raw.words[w] & ~prevKeys.words[w];
                anyRising |= rising.words[w] != 0;
                prevKeys.words[w] |= raw.words[w];
            }

            if (anyRising)
            {
                const bool inMenu = !gameplayWasActive || FrontendActive(base);
                auto hasBinding = [](keys::Context ctx, uint16_t code) {
                    for (const keys::Entry& e : keys::kEntries)
                        if (e.context == ctx &&
                            (settings::GetInt(e.id) == int(code) || settings::GetInt(e.id2) == int(code)))
                            return true;
                    return false;
                };
                for (uint16_t code = 1; code < hid::KeyMask::kMaxScancodes; code++)
                {
                    if (!rising.Down(code))
                        continue;
                    if (inMenu && hasBinding(keys::Context::Menu, code))
                        suppressGameplay.Set(code);
                    else if (!inMenu && (hasBinding(keys::Context::Driving, code) || hasBinding(keys::Context::Hud, code)))
                        suppressMenu.Set(code);
                }
            }

            hid::KeyMask out = raw;
            const hid::KeyMask& mask = map == Map::Other ? suppressMenu : suppressGameplay;
            for (size_t w = 0; w < std::size(out.words); w++)
                out.words[w] &= ~mask.words[w];
            return out;
        }
    };
    TransitionLatch s_latch;

    void ReadDirect(uint8_t* base, uint32_t device, const hid::BasePad& basePad, const km::Resolved& key,
        const std::function<void()>& callOriginal)
    {
        const uint32_t count = std::min<uint32_t>(PPC_LOAD_U32(device + kDeviceInputCount), kMaxDeviceInputs);
        const uint32_t inputs = PPC_LOAD_U32(device + kDeviceInputArray);
        std::array<uint32_t, kMaxDeviceInputs> addrs{};
        std::array<float, kMaxDeviceInputs> saved{};

        for (uint32_t i = 0; i < count; i++)
        {
            const uint32_t nameKey = PPC_LOAD_U32(inputs + 16 * i + 4);
            const uint32_t valAddr = PPC_LOAD_U32(inputs + 16 * i + 12);
            if (!valAddr)
                continue;
            addrs[i] = valAddr;
            saved[i] = LoadFloat(base, valAddr);
            StoreFloat(base, valAddr, split::DeviceInputValue(split::Find(nameKey), basePad, key, saved[i]));
        }

        callOriginal();

        for (uint32_t i = count; i-- > 0;)
            if (addrs[i])
                StoreFloat(base, addrs[i], saved[i]);
    }

    // Reads #27 remapped map (`holder`) for controller and `own` (Control Type)
    // for keyboard + wheel, then merges per action into `holder`.
    void ReadSplit(PPCContext& ctx, uint8_t* base, uint32_t holder, uint32_t device, uint32_t own,
        const hid::Sources& src, const km::Resolved& keyPad)
    {
        if (!own)
        {
            own = GuestAlloc(kHolderSize);
            SetOwnHolder(holder, own);
            fprintf(stderr, "[controller] keyboard/wheel use native bindings alongside custom controller layout "
                            "(map %08X)\n", PPC_LOAD_U32(holder + kHolderKey));
        }
        PPCContext call = ctx;
        call.r3.u64 = own;
        call.r4.s64 = int32_t(PPC_LOAD_U32(holder + kHolderDevice));
        call.r5.u64 = PPC_LOAD_U32(holder + kHolderKey);
        SB_ORIGINAL(sub_8239D8F0)(call, base);
        if (!PPC_LOAD_U32(own + kHolderList))
        {
            SB_ORIGINAL(sub_8239DB08)(ctx, base);
            return;
        }

        const uint32_t count = std::min<uint32_t>(PPC_LOAD_U32(device + kDeviceInputCount), kMaxDeviceInputs);
        const uint32_t inputs = PPC_LOAD_U32(device + kDeviceInputArray);
        uint32_t at[kMaxDeviceInputs]{};
        float saved[kMaxDeviceInputs]{};
        const split::DeviceInput* what[kMaxDeviceInputs]{};
        for (uint32_t k = 0; k < count; k++)
        {
            at[k] = PPC_LOAD_U32(inputs + 16 * k + 12);
            what[k] = split::Find(PPC_LOAD_U32(inputs + 16 * k + 4));
            saved[k] = at[k] ? LoadFloat(base, at[k]) : 0.0f;
        }
        auto read = [&](uint32_t map, float (*part)(float, const hid::Sources&, const km::Resolved&, const split::DeviceInput*)) {
            for (uint32_t k = 0; k < count; k++)
                if (at[k])
                    StoreFloat(base, at[k], part(saved[k], src, keyPad, what[k]));
            PPCContext c = ctx;
            c.r3.u64 = map;
            c.r4.u64 = device;
            SB_ORIGINAL(sub_8239DB08)(c, base);
        };
        read(holder, split::ControllerValue);
        read(own, split::KeyboardAndWheelValue);
        for (uint32_t k = 0; k < count; k++)
            if (at[k])
                StoreFloat(base, at[k], saved[k]);

        thread_local std::vector<split::Entry> layoutEntries, ownEntries;
        thread_local std::vector<uint32_t> layoutAt;
        layoutEntries.clear();
        ownEntries.clear();
        layoutAt.clear();
        ForEachEntry(base, holder, [&](uint32_t e) {
            layoutEntries.push_back({ int32_t(PPC_LOAD_U32(e + kEntryAction)), LoadFloat(base, e + kEntryValue) });
            layoutAt.push_back(e);
        });
        ForEachEntry(base, own, [&](uint32_t e) {
            ownEntries.push_back({ int32_t(PPC_LOAD_U32(e + kEntryAction)), LoadFloat(base, e + kEntryValue) });
        });
        const size_t lost = split::Merge(layoutEntries, ownEntries);
        for (size_t i = 0; i < layoutAt.size(); i++)
            StoreFloat(base, layoutAt[i] + kEntryValue, layoutEntries[i].value);
        if (lost)
        {
            static std::atomic<bool> told = false;
            if (!told.exchange(true))
                fprintf(stderr, "[controller] keyboard press of an action unbound on layout map %08X\n",
                    PPC_LOAD_U32(holder + kHolderKey));
        }
        if (SplitLog())
        {
            thread_local std::vector<std::pair<uint64_t, float>> said;
            ForEachEntry(base, own, [&](uint32_t e) {
                const int32_t action = int32_t(PPC_LOAD_U32(e + kEntryAction));
                const float v = LoadFloat(base, e + kEntryValue);
                const uint64_t key = uint64_t(holder) << 32 | uint32_t(action) << 8 | (PPC_LOAD_U32(e + kEntryInput) & 0xFF);
                auto it = std::find_if(said.begin(), said.end(), [&](const auto& s) { return s.first == key; });
                const float before = it == said.end() ? 0.0f : it->second;
                if (std::max(v, 0.0f) == std::max(before, 0.0f))
                    return;
                if (it == said.end())
                    said.push_back({ key, v });
                else
                    it->second = v;
                std::string layoutOn;
                ForEachEntry(base, holder, [&](uint32_t l) {
                    if (int32_t(PPC_LOAD_U32(l + kEntryAction)) == action)
                        layoutOn += std::string(layoutOn.empty() ? "" : "+") + InputName(base, device, PPC_LOAD_U32(l + kEntryInput));
                });
                fprintf(stderr, "[controller] split: map %08X action %d on %s: %.2f -> %.2f (layout has %s)\n",
                    PPC_LOAD_U32(holder + kHolderKey), action, InputName(base, device, PPC_LOAD_U32(e + kEntryInput)),
                    std::max(before, 0.0f), std::max(v, 0.0f), layoutOn.empty() ? "nothing" : layoutOn.c_str());
            });
        }
    }

    uint32_t ControllerPicture(uint32_t picture)
    {
        return Current().active && (picture == kX360Stick || picture == kX360Stick + 1) ? kX360Stick : picture;
    }

    template <typename Fill>
    void WithLayoutLabels(uint8_t* base, uint32_t player, Fill fill)
    {
        const State& st = Current();
        const uint32_t js = st.active ? JoystickSettings(base, player) : 0;
        const uint32_t config = js ? PPC_LOAD_U32(js + 8) : ~0u;
        if (config > 4)
            return fill();
        const ctl::Picture picture = ctl::PictureOf(st.layout);
        const uint32_t table = region::Addr(kLabelTable);
        uint32_t first[ctl::kSlots];
        for (size_t s = 0; s < ctl::kSlots; s++)
            first[s] = PPC_LOAD_U32(table + 20 * s);
        static constexpr uint32_t kNotUsed = game::fe::Hash("BUTTON_NOT_USED");
        uint32_t labels[ctl::kSlots];
        for (size_t s = 0; s < ctl::kSlots; s++)
        {
            const ctl::Action a = picture.slots[s];
            const bool input = ctl::Slot(s) != ctl::Slot::LS && ctl::Slot(s) != ctl::Slot::Start;
            labels[s] = a != ctl::Action::Count ? first[size_t(ctl::Info(a).slot)] : input ? kNotUsed : first[s];
        }
        const uint32_t column = table + 4 * picture.shownAs;
        uint32_t saved[ctl::kSlots];
        for (size_t s = 0; s < ctl::kSlots; s++)
        {
            saved[s] = PPC_LOAD_U32(column + 20 * s);
            PPC_STORE_U32(column + 20 * s, labels[s]);
        }
        const uint8_t stick = PPC_LOAD_U8(js + 7);
        PPC_STORE_U8(js + 7, 1);
        PPC_STORE_U32(js + 8, picture.shownAs);
        fill();
        PPC_STORE_U8(js + 7, stick);
        PPC_STORE_U32(js + 8, config);
        for (size_t s = 0; s < ctl::kSlots; s++)
            PPC_STORE_U32(column + 20 * s, saved[s]);
    }
}

// Reads an input map's values (r3: holder, r4: device): combines #27 custom
// controller layout with context-isolated keyboard operations from holder + 628.
// PAL (Spanish & German, issue #133): sub_8239DAE0; PAL (UK): sub_8239DAF0.
SB_HOOK(sub_8239DB08)
{
    const uint32_t holder = ctx.r3.u32;
    const uint32_t device = ctx.r4.u32;
    const uint32_t port = device ? PPC_LOAD_U32(device + kDevicePort) : ~0u;
    if (!holder || !device || port != 0)
    {
        SB_ORIGINAL(sub_8239DB08)(ctx, base);
        return;
    }

    const uint32_t collection = PPC_LOAD_U32(holder + kHolderKey);
    const Map map = MapOf(collection);

    int controlType = game::controller::DetectedControlType();
    if (map == Map::Type)
    {
        if (const int type = keys::ControlTypeFromCollectionHash(collection); type > 0)
        {
            controlType = type;
            ObserveControlType(type, true);
        }
    }
    else if (map == Map::Hud)
    {
        controlType = collection == keys::kHudStick ? 6 : 1;
    }
    else
    {
        SyncDetectedTypeFromJoystick(base, 0, false);
        controlType = game::controller::DetectedControlType();
    }

    const hid::Sources src = hid::PlayerOneSources();
    const hid::KeyMask filtered = s_latch.MaskFor(base, holder, map, src.keys);
    km::Resolved keyPad;
    uint32_t own = 0;
    const State& st = Current();
    const bool layoutMap = s_everActive.load(std::memory_order_relaxed) && LayoutHolder(holder, own);
    bool hasPadPrimOverride = false;
    hid::BasePad effectiveBase = src.base;

    if (map == Map::Other)
    {
        const keys::MenuScreen screen = DetectMenuScreen(ctx, base);
        if (src.anyKey && filtered.Any())
            keyPad = keys::ResolveKeysForMenu(filtered, controlType, screen);
        // Changed controller buttons (Primary overrides and Secondaries) apply only
        // to a physical controller, never to a steering wheel (`src.wheel`).
        if (!src.wheel)
        {
            const km::Resolved padSec = keys::ResolvePadSecondariesForMenu(src.base, controlType, screen);
            if (padSec.Any())
                keyPad = km::Merge(keyPad, padSec);
            hasPadPrimOverride = keys::HasPadPrimaryOverridesForMenu(screen);
            if (hasPadPrimOverride)
                effectiveBase = keys::RemapPadBaseForMenu(src.base, controlType, screen, layoutMap, st.layout);
        }
    }
    else
    {
        const keys::Context kctx = map == Map::Type ? keys::Context::Driving : keys::Context::Hud;
        if (src.anyKey && (filtered.Any() || (kctx == keys::Context::Driving && src.rawKeys.Any())))
            keyPad = keys::ResolveKeys(filtered, src.rawKeys, controlType, kctx);
        // Changed controller buttons (Primary overrides and Secondaries) apply only
        // to a physical controller, never to a steering wheel (`src.wheel`).
        if (!src.wheel)
        {
            const km::Resolved padSec = keys::ResolvePadSecondaries(src.base, controlType, kctx);
            if (padSec.Any())
                keyPad = km::Merge(keyPad, padSec);
            hasPadPrimOverride = keys::HasPadPrimaryOverrides(kctx);
            if (hasPadPrimOverride)
                effectiveBase = keys::RemapPadBase(src.base, controlType, kctx, layoutMap, st.layout);
        }
    }
    if (split::NeedsSplitMerge(layoutMap, port, src.wheel, keyPad.Any()))
    {
        hid::Sources ctrlSrc = src;
        if (hasPadPrimOverride)
            ctrlSrc.base = effectiveBase;
        ReadSplit(ctx, base, holder, device, own, ctrlSrc, keyPad);
        return;
    }
    if (hasPadPrimOverride || (!layoutMap && keyPad.Any()))
    {
        ReadDirect(base, device, effectiveBase, keyPad, [&] { SB_ORIGINAL(sub_8239DB08)(ctx, base); });
        return;
    }
    SB_ORIGINAL(sub_8239DB08)(ctx, base);
}

void ControllerPictureChosen(PPCRegister& picture)
{
    picture.u64 = ControllerPicture(picture.u32);
}

SB_HOOK(sub_8223FC18)
{
    SB_ORIGINAL(sub_8223FC18)(ctx, base);
    ctx.r3.u64 = ControllerPicture(ctx.r3.u32);
}

SB_HOOK(sub_8223F708)
{
    game::fe::MarkFrontendSeen();
    const uint32_t screen = ctx.r3.u32;
    const uint32_t player = PPC_LOAD_U32(region::Addr(kControlsPlayer));
    WithLayoutLabels(base, player, [&] { SB_ORIGINAL(sub_8223F708)(ctx, base); });
    SyncDetectedTypeFromJoystick(base, player);
    mods::HideGuideText(ctx, base, screen);
}

SB_HOOK(sub_822BA768)
{
    game::fe::MarkFrontendSeen();
    const uint32_t screen = ctx.r3.u32;
    WithLayoutLabels(base, 0, [&] { SB_ORIGINAL(sub_822BA768)(ctx, base); });
    SyncDetectedTypeFromJoystick(base, 0);
    mods::HideGuideText(ctx, base, screen);
}
