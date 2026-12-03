// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Settings > Controls > Controller (GitHub #27): the player's layout
// (game/controller_layout.h) given to the game as its own controller data.
// Built on feelbadinc's "Modern Gamepad Layouts" (PR #109): the bindings are
// attrib data (class "controller": one collection per control type, and the
// HUD's map), an input map is built from a collection by sub_8239D8F0 ->
// sub_8239E438, which asks the attribute lookup sub_8214B758 for each
// action's records, and while one of our builds runs, the lookup's answer for
// a remapped action is our node; the controls picture's labels are the
// game's own table, rewritten around each fill.
//
// With the layout at its default (every row the game's configuration 1),
// nothing here changes anything: each hook calls the original, after one
// cached settings check (sub_8239D8F0, the controls and loading screens'
// fills, the picture's choice) or one relaxed load (sub_8214B758). Otherwise:
//   - every control type's map (whichever the game's Options > Controller
//     has, both steering choices, every player's) is built from
//     configuration 1 with the layout's actions: steering on the left stick;
//   - the HUD's map is built from the stick types' with the layout's D-pad
//     actions; its Pause, Skip Cutscene and Next Song stay as they are;
//   - the menus' maps (another collection) are not touched: A, B and the rest
//     keep their menu meanings;
//   - a change applies at once: each map rebuilds at the game's next call
//     (the game asks every frame; its own early-out is kept, against the
//     caller's key);
//   - the keyboard and a wheel keep the game's own bindings: where the game
//     reads player 1's maps (sub_8239DB08), their part of the state is read
//     by the map the game builds itself for that player, the controller's
//     by the layout's (game/controller_split.h). With no layout of ours ever
//     in effect this run, that hook calls the original after one load.
//
// NFSMW_CONTROLLER_LOG=1 logs every controller collection the game builds
// (each action's key and records, and what replaced them); =all also builds
// every control type and both HUD maps once, at the first build (a
// diagnostic). Either, or
// =split alone, logs each action the keyboard's or wheel's part moves.
#include <stdafx.h>
#include <game/controller_layout.h>
#include <game/controller_split.h>
#include <game/fe.h>
#include <game/mods.h>
#include <hid/input.h>
#include <region/region.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <kernel/function.h>
#include <kernel/heap.h>
#include <kernel/memory.h>
#include <user/settings.h>

namespace
{
    namespace ctl = game::controller;

    // The control types' collections, in the game's own table's order
    // (0x8206247C: configuration * 2 + stick steering), feelbadinc's types
    // 6, 1, 7, 2, 8, 3, 9, 4, 10, 5; then the HUD's (D-pad, stick).
    constexpr uint32_t kTypeCollections[] = { 0x73928352, 0xAD37E45A, 0x35229E26, 0x58341EC2, 0xEAA1761D,
        0x58CB8BB8, 0xE7901ECC, 0xCFA829CC, 0x80D3785A, 0x2BC75215 };
    constexpr uint32_t kConfiguration1 = 0xAD37E45A;  // stick steering: the game's default, and the layout's base
    constexpr uint32_t kHudDpad = 0xCAAE372F;
    constexpr uint32_t kHudStick = 0x26190AC6;
    constexpr uint32_t kHolderDevice = 616;  // the map holder: its device...
    constexpr uint32_t kHolderKey = 628;     // ...and collection (sub_8239D8F0's early-out compares both)

    enum class Map : uint8_t { Other, Type, Hud };

    Map MapOf(uint32_t collection)
    {
        if (collection == kHudDpad || collection == kHudStick)
            return Map::Hud;
        for (uint32_t c : kTypeCollections)
            if (c == collection)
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

    // The layout in effect, re-read when any setting changes. Any thread.
    struct State
    {
        uint64_t generation = ~0ull;
        ctl::Layout layout = ctl::DefaultLayout();
        bool active = false;  // not the default: ours replaces the game's
    };
    std::atomic<bool> s_everActive = false;  // a layout of ours was in effect at some point this run

    const State& Current()
    {
        thread_local State state;
        const uint64_t generation = settings::Generation();
        if (generation != state.generation)
        {
            state.generation = generation;
            state.layout = ctl::EffectiveLayout();
            state.active = !ctl::IsDefault(state.layout);
            if (state.active && !s_everActive.exchange(true))
                fprintf(stderr, "[controller] a layout of Settings > Controls > Controller is in use\n");
        }
        return state;
    }

    // The map holders the game builds into (one per map and player), with
    // the layout each was built with: a holder whose map is from another
    // layout (or from before one of ours was ever in effect) rebuilds.
    struct Holder
    {
        uint32_t at;
        ctl::Layout layout;
        bool active;
        uint32_t own = 0;  // a holder of ours with the game's own map for the same player (the split's; 0: none yet)
    };
    std::mutex s_holdersMutex;
    std::vector<Holder> s_holders;

    bool Stale(uint32_t at, const State& st)
    {
        std::lock_guard lock(s_holdersMutex);
        for (Holder& h : s_holders)
            if (h.at == at)
            {
                if (h.active == st.active && (!st.active || h.layout == st.layout))
                    return false;
                h.layout = st.layout;
                h.active = st.active;
                return true;
            }
        s_holders.push_back({ at, st.layout, st.active });
        return true;
    }

    // The holder has a map built with a layout of ours; `own`: its
    // own-map holder, if it has one yet.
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

    // A map that isn't ours goes into the holder (another collection's: a
    // menu's, say, in a holder the game made where a freed one of ours
    // was): from now on the address holds the game's own map.
    void NotLayout(uint32_t at)
    {
        std::lock_guard lock(s_holdersMutex);
        for (Holder& h : s_holders)
            if (h.at == at)
                h.active = false;
    }

    // Our attrib data, in guest memory, written for the layout at each
    // build: per attribute a node ({?, data, ?, flags at +0xB}) and an array
    // ({u16 count, u16 count, u16 record size, u16 0}, then the records:
    // {hash64 high, low, hash32, name, flag, deadzone, 0, 0}).
    constexpr uint32_t kRecordSize = 0x20;
    constexpr uint32_t kMaxRecords = 2;  // Look Back's two rows
    struct Attribute
    {
        uint32_t key = 0;
        bool hud = false;
        uint32_t node = 0, array = 0;
        uint32_t count = 0;
    };
    std::vector<Attribute> s_attributes;  // built once, on the game thread
    uint32_t s_names[ctl::kInputs] = {};
    std::mutex s_dataMutex;

    uint32_t GuestAlloc(size_t size)
    {
        void* p = g_userHeap.Alloc(size);
        memset(p, 0, size);
        return g_memory.MapVirtual(p);
    }

    // The attributes and their records for `layout`. Under s_dataMutex.
    void WriteData(uint8_t* base, const ctl::Layout& layout)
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
                const ctl::Input input = layout[i];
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
            }
            PPC_STORE_U16(at.array + 0, uint16_t(at.count));
            PPC_STORE_U16(at.array + 2, uint16_t(at.count));
            PPC_STORE_U16(at.array + 4, uint16_t(kRecordSize));
            PPC_STORE_U16(at.array + 6, 0);
        }
    }

    // A build of ours on this thread: which map's attributes it replaces.
    std::atomic<int> s_builds = 0;  // any thread's (the lookup's one test when there's none)
    thread_local Map t_building = Map::Other;
    thread_local bool t_logging = false;

    const char* GuestName(uint8_t* base, uint32_t at)
    {
        // Heap strings and the image's; anything else is not a name.
        if (at == 0 || at >= 0xC0000000u)
            return "?";
        const char* s = reinterpret_cast<const char*>(base + at);
        return strnlen(s, 16) < 16 ? s : "?";
    }

    // One record (see WriteData), as the map builder reads it.
    void LogRecord(uint8_t* base, uint32_t r, std::string& line)
    {
        char buf[160];
        const float dz = std::bit_cast<float>(uint32_t(PPC_LOAD_U32(r + 20)));
        const float f24 = std::bit_cast<float>(uint32_t(PPC_LOAD_U32(r + 24)));
        snprintf(buf, sizeof(buf), " [%s %08X %08X %08X flag %u dz %.3f f24 %.3f]", GuestName(base, PPC_LOAD_U32(r + 12)),
            PPC_LOAD_U32(r), PPC_LOAD_U32(r + 4), PPC_LOAD_U32(r + 8), PPC_LOAD_U32(r + 16), dz, f24);
        line += buf;
    }

    // The lookup's result (out: {instance, ?, node, single value}) as the
    // builder walks it (sub_82145E10's count, sub_8214EDA8's elements).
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

    void Build(PPCContext& ctx, uint8_t* base, uint32_t collection, Map ours, const State* st);
}

// Builds an input map (r3: its holder) for a device (r4) from a controller
// collection (r5: its key). The game calls it every frame for the player's
// map and the HUD's; it returns at once when the holder has that device and
// collection already.
SB_HOOK(sub_8239D8F0)
{
    const int log = LogLevel();
    const uint32_t key = ctx.r5.u32;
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
            for (uint32_t c : kTypeCollections)
                Build(ctx, base, c, Map::Other, nullptr);
            Build(ctx, base, kHudStick, Map::Other, nullptr);
            Build(ctx, base, kHudDpad, Map::Other, nullptr);
            fprintf(stderr, "[controller] (the dump's builds end; the game's own follows)\n");
            PPC_STORE_U32(holder + kHolderKey, 0);  // the game's own builds next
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
        PPC_STORE_U32(holder + kHolderKey, 0);  // built with another layout: build again
    if (!st.active)
    {
        const bool builds = int32_t(ctx.r4.s32) != int32_t(PPC_LOAD_U32(holder + kHolderDevice)) || key != PPC_LOAD_U32(holder + kHolderKey);
        if (log && builds)
            Build(ctx, base, key, Map::Other, nullptr);
        else
            SB_ORIGINAL(sub_8239D8F0)(ctx, base);
        return;
    }
    // The game's own early-out, against the caller's key (ours builds from another).
    if (int32_t(ctx.r4.s32) == int32_t(PPC_LOAD_U32(holder + kHolderDevice)) && key == PPC_LOAD_U32(holder + kHolderKey))
        return;
    const uint32_t from = map == Map::Type ? kConfiguration1 : kHudStick;
    Build(ctx, base, from, map, &st);
    if (PPC_LOAD_U32(holder + kHolderKey) == from)
        PPC_STORE_U32(holder + kHolderKey, key);
}

namespace
{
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
            WriteData(base, st->layout);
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

// The attribute lookup (r3: the result {instance, ?, node, single value},
// r5: the attribute key). While a build of ours runs on this thread, a
// remapped action's answer is our node: the original's fields, our array.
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
        PPC_STORE_U8(at.node + 0xB, ((original ? PPC_LOAD_U8(original + 0xB) : 0) & ~0x30) | 0x02);  // an array, at an address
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

// The keyboard and a wheel keep the game's own bindings (the split:
// game/controller_split.h has the rules).
namespace
{
    namespace split = ctl::split;

    // A map holder's entries (sub_8239E438 makes them, sub_8239DB08 reads
    // them): a list at +624 ({?, the end node, ...}; the end node's +0, the
    // first entry; each entry's +0, the next), each entry {next, prev, flag,
    // deadzone, ?, action, the device input's number, last value, value}.
    constexpr uint32_t kHolderList = 624;
    constexpr uint32_t kHolderSize = 0x300;   // past the last field the build touches (+648)
    constexpr uint32_t kEntryAction = 20;
    constexpr uint32_t kEntryInput = 24;
    constexpr uint32_t kEntryValue = 32;
    // The device (sub_823A3F28 sets it up, sub_823A4050 updates it): +24 its
    // inputs (16 bytes each: +4 the name's key, +12 where its value is), +36
    // the XInput port it reads, +776 how many inputs.
    constexpr uint32_t kDeviceInputArray = 24;
    constexpr uint32_t kDevicePort = 36;
    constexpr uint32_t kDeviceInputCount = 776;
    constexpr uint32_t kMaxDeviceInputs = 32;  // its value arrays hold 30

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

    void ReadSplit(PPCContext& ctx, uint8_t* base, uint32_t holder, uint32_t device, uint32_t own, const hid::Sources& src);
}

// Reads an input map's values (r3: its holder) from a device (r4: its
// inputs' values, 0..1) into the map's entries; the game calls it every
// frame for each map (sub_8239DD68), then acts on what changed. With no
// layout of ours ever in effect this run, the original, after one load.
// PAL (Spanish): sub_8239DAE0 (survey/region_map.py, reloc-equal). PAL
// (German): the same address, INFERRED, not mapped: there is no German disc
// here to run the tool on, and all 152 rows the two PAL tables shared before
// this one are equal (runtime/region/pal_de_addresses.inc says so too).
SB_HOOK(sub_8239DB08)
{
    if (!s_everActive.load(std::memory_order_relaxed))
    {
        SB_ORIGINAL(sub_8239DB08)(ctx, base);
        return;
    }
    const uint32_t holder = ctx.r3.u32;
    const uint32_t device = ctx.r4.u32;
    uint32_t own = 0;
    const bool layoutMap = LayoutHolder(holder, own);
    const uint32_t port = device ? PPC_LOAD_U32(device + kDevicePort) : ~0u;
    const hid::Sources src = hid::PlayerOneSources();
    if (!split::Wanted(true, layoutMap, port, src))
    {
        SB_ORIGINAL(sub_8239DB08)(ctx, base);
        return;
    }
    ReadSplit(ctx, base, holder, device, own, src);
}

namespace
{
    // A read of one of player 1's maps built with a layout of ours, while
    // the keyboard or a wheel holds something: the controller's part by the
    // layout's map (the holder), the keyboard's and wheel's by the game's
    // own map for the same player (a holder of ours: `own`), merged into
    // the holder's entries, which the game then acts on as it always does.
    void ReadSplit(PPCContext& ctx, uint8_t* base, uint32_t holder, uint32_t device, uint32_t own, const hid::Sources& src)
    {
        if (!own)
        {
            own = GuestAlloc(kHolderSize);
            SetOwnHolder(holder, own);
            fprintf(stderr, "[controller] the keyboard's and the wheel's presses go by the game's own controls "
                            "(player 1's map %08X: its own map built beside it)\n", PPC_LOAD_U32(holder + kHolderKey));
        }
        // The game's own map for the holder's device and collection (the
        // caller's: whichever Control Type the player has), built by the
        // game's own code; its early-out keeps it while both stay.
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
        // The device's values (as the game read them from the merged state),
        // then each part's, each read by its map, then put back.
        const uint32_t count = std::min<uint32_t>(PPC_LOAD_U32(device + kDeviceInputCount), kMaxDeviceInputs);
        const uint32_t inputs = PPC_LOAD_U32(device + kDeviceInputArray);
        uint32_t at[kMaxDeviceInputs];
        float merged[kMaxDeviceInputs];
        const split::DeviceInput* what[kMaxDeviceInputs];
        for (uint32_t k = 0; k < count; k++)
        {
            at[k] = PPC_LOAD_U32(inputs + 16 * k + 12);
            what[k] = split::Find(PPC_LOAD_U32(inputs + 16 * k + 4));
            merged[k] = LoadFloat(base, at[k]);
        }
        auto read = [&](uint32_t map, float (*part)(float, const hid::Sources&, const split::DeviceInput*)) {
            for (uint32_t k = 0; k < count; k++)
                StoreFloat(base, at[k], part(merged[k], src, what[k]));
            PPCContext c = ctx;
            c.r3.u64 = map;
            c.r4.u64 = device;
            SB_ORIGINAL(sub_8239DB08)(c, base);
        };
        read(holder, split::ControllerValue);
        read(own, split::KeyboardValue);
        for (uint32_t k = 0; k < count; k++)
            StoreFloat(base, at[k], merged[k]);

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
            static std::atomic<bool> s_told = false;
            if (!s_told.exchange(true))
                fprintf(stderr, "[controller] the keyboard's press of an action the layout's map %08X doesn't bind: not passed on\n",
                    PPC_LOAD_U32(holder + kHolderKey));
        }
        if (SplitLog())
        {
            // NFSMW_CONTROLLER_LOG: each action the keyboard's (or the wheel's)
            // part moves, where the game's own map has it and the layout's.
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
                fprintf(stderr, "[controller] split: map %08X action %d, the game's own on %s: %.2f -> %.2f (the layout's map has it on %s)\n",
                    PPC_LOAD_U32(holder + kHolderKey), action, InputName(base, device, PPC_LOAD_U32(e + kEntryInput)),
                    std::max(before, 0.0f), std::max(v, 0.0f), layoutOn.empty() ? "nothing" : layoutOn.c_str());
            });
        }
    }
}

// The controls picture: the stick one while a layout of ours is in use
// (its steering is the left stick's), and the labels of its slots.
namespace
{
    constexpr uint32_t kX360Stick = 0xEC3C0443;      // LOADING_CONTROLLER_X360; the D-pad one is +1
    constexpr uint32_t kLabelTable = 0x828FFBB0;     // 17 slots x 5 configurations, label hashes
    constexpr uint32_t kControlsPlayer = 0x82A2C518; // the controls screen's player
    constexpr uint32_t kFeDatabase = 0x82A2C684;     // its +0x10: the players' settings

    uint32_t ControllerPicture(uint32_t picture)
    {
        return Current().active && (picture == kX360Stick || picture == kX360Stick + 1) ? kX360Stick : picture;
    }

    // The player's joystick settings: +7 stick steering, +8 configuration (0-4).
    uint32_t JoystickSettings(uint8_t* base, uint32_t player)
    {
        const uint32_t db = PPC_LOAD_U32(region::Addr(kFeDatabase));
        const uint32_t players = db ? PPC_LOAD_U32(db + 0x10) : 0;
        return players && player < 4 ? players + 20 * player + 136 : 0;
    }

    // Runs a controls picture's label fill with the layout's labels in the
    // game's table: each slot names the action on its input (with the label
    // configuration 1 gives that action), or "not used"; the left stick and
    // Start keep theirs. Drawn as the stick picture of the configuration
    // whose right-stick icons fit (ctl::PictureOf), then all put back.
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
        uint32_t first[ctl::kSlots];  // configuration 1's labels, as the game has them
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

// Where the controls screen (sub_8223F708, sub_8223FC68) and the loading
// screen (sub_822BAC70) pick the controller picture's texture hash
// (config/nfsmw.toml).
void ControllerPictureChosen(PPCRegister& picture)
{
    picture.u64 = ControllerPicture(picture.u32);
}

// ...and the controls screen's getter for it.
SB_HOOK(sub_8223FC18)
{
    SB_ORIGINAL(sub_8223FC18)(ctx, base);
    ctx.r3.u64 = ControllerPicture(ctx.r3.u32);
}

// Controls screen (Options > Controller): the picture's labels; then the
// Gamepad Prompts sets other than the 360's hide "Xbox Guide" (game/mods.cpp).
SB_HOOK(sub_8223F708)
{
    const uint32_t screen = ctx.r3.u32;
    WithLayoutLabels(base, PPC_LOAD_U32(region::Addr(kControlsPlayer)), [&] { SB_ORIGINAL(sub_8223F708)(ctx, base); });
    mods::HideGuideText(ctx, base, screen);
}

// The loading screen's controller picture (player 1's).
SB_HOOK(sub_822BA768)
{
    const uint32_t screen = ctx.r3.u32;
    WithLayoutLabels(base, 0, [&] { SB_ORIGINAL(sub_822BA768)(ctx, base); });
    mods::HideGuideText(ctx, base, screen);
}
