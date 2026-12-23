// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#pragma once
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace skeletal_motion
{
    inline bool GuestRange(uint32_t address, uint32_t bytes)
    {
        return address >= 0x1000 && bytes && uint64_t(address) + bytes <= 0x100000000ull;
    }

    inline bool QueueMatch(uint32_t before, uint32_t after, uint32_t limit, uint32_t section, uint32_t solid,
        uint32_t storedSection, uint32_t storedSolid, uint32_t palette)
    {
        return before < limit && after == before + 1 && section == storedSection &&
            solid == storedSolid && GuestRange(palette, 1024);
    }

    class Lifetimes
    {
        struct Entry { uint64_t id; bool ready; };
        std::unordered_map<uint32_t, Entry> entries;
        uint64_t next = 0;
    public:
        uint64_t Begin(uint32_t address)
        {
            entries.erase(address);
            if (next == std::numeric_limits<uint64_t>::max())
                return 0;
            const uint64_t id = ++next;
            entries.emplace(address, Entry{ id, false });
            return id;
        }

        bool Commit(uint32_t address, uint64_t id)
        {
            auto it = entries.find(address);
            if (!id || it == entries.end() || it->second.id != id || it->second.ready)
                return false;
            it->second.ready = true;
            return true;
        }

        uint64_t Find(uint32_t address) const
        {
            auto it = entries.find(address);
            return it == entries.end() || !it->second.ready ? 0 : it->second.id;
        }

        uint64_t Retire(uint32_t address)
        {
            auto it = entries.find(address);
            if (it == entries.end())
                return 0;
            const uint64_t id = it->second.id;
            entries.erase(it);
            return id;
        }
    };

    bool Enabled();
}
