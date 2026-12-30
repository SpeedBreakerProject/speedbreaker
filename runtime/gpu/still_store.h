// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Geometry that doesn't change, kept where the GPU reads it. The game draws
// its world from the same vertices and index lists frame after frame. Each
// draw's were read from guest memory and copied into the upload ring every
// time, since the guest may reuse the memory before the GPU gets there: in a
// race 9 MB of vertices and 1 MB of index lists a frame, all but 1% of it the
// same bytes as the last time, and most of the time it took was the command
// processor waiting for guest memory to come out of RAM (a fifth of all it
// did on the Steam Machine).
//
// Here a range that is drawn often and has stopped changing is copied once
// into a place of its own behind the ring's slots, in the same buffer, and
// drawn from there until the guest writes to it. An index list is kept as the
// GPU wants it: byte-swapped, in 16 or 32 bits. Whether a range changed is the
// write watch's to say (kernel/write_watch.h): its pages are protected, so the
// first store to one faults and is noted; the copy is never compared with
// guest memory. A copy that no longer holds is left where it is, since the GPU
// may still read it, and the range goes the old way for a while: 64 frames,
// twice as long after each further time, so a range that shares its page with
// something the game keeps writing costs a fault now and then, no more.
//
// The room is a ring of segments. The one after the segment being filled is
// always given up in time: nothing is drawn from it any more, and once the GPU
// is done with the submissions that did, it's free. What it held is copied
// again when it's next drawn.
//
// Everything here runs on the command processor. The write watch comes as a
// template parameter, so that the test can bring its own.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace gpu::still
{
    constexpr uint32_t kSegments = 8;
    constexpr uint32_t kSegmentBytes = 4u << 20;
    constexpr uint64_t kBytes = uint64_t(kSegments) * kSegmentBytes;
    constexpr uint32_t kNowhere = UINT32_MAX;
    // The longest range and list kept.
    constexpr uint32_t kMaxVertexBytes = 64 * 1024;
    constexpr uint32_t kMaxIndices = 65535;

    // NFSMW_STILL=1|0 (`env`; unset or anything else: the default). Not on
    // Android: on a Pixel 7 Pro, where the graphics chip sets the pace, a race
    // ran the same with it (45.6 and 44.3 fps) as without (43.8 and 45.0).
    constexpr bool On(const char* env)
    {
        if (env && (env[0] == '0' || env[0] == '1') && !env[1])
            return env[0] == '1';
#ifdef __ANDROID__
        return false;
#else
        return true;
#endif
    }

    // A range of vertices (`base` and `size` in bytes, both whole words).
    constexpr uint64_t Vertices(uint32_t base, uint32_t size)
    {
        return uint64_t(1) << 60 | uint64_t(size) << 29 | (base & 0x1FFFFFFF);
    }

    // An index list as a draw reads it: all that decides what the GPU gets
    // (with `restart` the reset index is 0xFFFF, or the list isn't kept).
    constexpr uint64_t Indices(uint32_t base, uint32_t count, bool is32, uint32_t endian, bool restart)
    {
        return uint64_t(2) << 60 | uint64_t(is32) << 59 | uint64_t(endian & 3) << 57 | uint64_t(restart) << 56 | uint64_t(count) << 29 |
            (base & 0x1FFFFFFF);
    }

    // Since the start, for the log and the tests.
    struct Counts
    {
        uint64_t asked = 0, kept = 0, keptBytes = 0;  // `keptBytes`: of guest memory not read
        uint64_t copied = 0, copiedBytes = 0;         // copies made to keep
        uint64_t full = 0;                            // not kept: no room just then
        uint64_t changed = 0;                         // written while watched or kept
        uint64_t watched = 0, runs = 0;               // ranges put under watch, in so many runs of pages
        uint64_t crowded = 0;                         // no place in the table
        uint64_t givenUp = 0;                         // segments
        // Not kept, by the state the entry was in (kFree: there was none).
        uint64_t passed[6] = {}, passedBytes[6] = {};
    };

    // Watch: static uint64_t Current(); static void Watch(uint32_t base, uint32_t size);
    // static bool WrittenSince(uint32_t base, uint32_t size, uint64_t sequence), for
    // which a store anywhere in the pages the system protects counts: each such
    // store is a fault, and that costs more than reading the range again.
    template <class Watch>
    class Store
    {
    public:
        enum class State : uint8_t { kFree, kSeen, kQueued, kWatched, kKept, kRestless };

        struct alignas(32) Entry
        {
            uint64_t key = 0;     // 0: none
            uint64_t since = 0;   // the watch's sequence before the pages were protected
            uint32_t frame = 0;   // last asked for
            uint32_t when = 0;    // watched since, or left alone until, this frame
            uint32_t place = 0;   // of the copy
            State state = State::kFree;
            bool wide = false;    // the list's copy has 32-bit indices
            uint8_t count = 0;    // frames seen in
            uint8_t tries = 0;    // times it changed in short order
        };
        static_assert(sizeof(Entry) == 32);

        struct Found
        {
            Entry* entry;  // null: as if there were no store. Not kept: a copy made now may be (Keep)
            bool kept;     // the copy at entry->place holds
        };

        Store() : entries_(kEntries) { queue_.reserve(kQueue); }

        // What the range's or list's `bytes` at `base` are to this draw.
        Found Ask(uint64_t key, uint32_t base, uint32_t bytes)
        {
            counts_.asked++;
            Entry* const bucket = &entries_[Bucket(key)];
            for (uint32_t i = 0; i < kWays; i++)
                if (Entry& e = bucket[i]; e.key == key)
                {
                    if (e.state == State::kKept && !Watch::WrittenSince(base, bytes, e.since)) [[likely]]
                    {
                        e.frame = frame_;
                        counts_.kept++;
                        counts_.keptBytes += bytes;
                        return { &e, true };
                    }
                    return { Advance(e, base, bytes), false };
                }
            Begin(bucket, key);
            counts_.passed[0]++;
            counts_.passedBytes[0] += bytes;
            return { nullptr, false };
        }

        // Room for a copy of `bytes` of the entry Ask() gave, to be written
        // before anything else is asked: its place among the store's bytes, or
        // kNowhere. It holds for this draw and until Ask() says otherwise.
        uint32_t Keep(Entry* e, uint32_t bytes, bool wide = false)
        {
            const uint32_t room = (bytes + 63) & ~63u;
            if (used_ + room > kSegmentBytes)
            {
                const uint32_t next = (segment_ + 1) % kSegments;
                if (room > kSegmentBytes || !free_[next])
                {
                    counts_.full++;
                    return kNowhere;
                }
                segment_ = next;
                free_[next] = false;
                used_ = 0;
            }
            e->place = segment_ * kSegmentBytes + used_;
            e->wide = wide;
            e->state = State::kKept;
            used_ += room;
            counts_.copied++;
            counts_.copiedBytes += room;
            return e->place;
        }

        // Between two frames: the ranges asked for often enough go under
        // watch, and the next segment is emptied. `submission`: the one being
        // recorded; `completed`: the last one the GPU has finished.
        void EndFrame(uint32_t frame, uint64_t submission, uint64_t completed)
        {
            frame_ = frame;
            if (!queue_.empty())
                WatchQueued();
            const uint32_t next = (segment_ + 1) % kSegments;
            if (free_[next])
                return;
            if (!givenUpAt_[next])
            {
                for (Entry& e : entries_)
                    if (e.state == State::kKept && e.place / kSegmentBytes == next)
                        e.state = State::kWatched;  // still under watch: copied again when it's drawn
                givenUpAt_[next] = submission;
                counts_.givenUp++;
            }
            else if (completed >= givenUpAt_[next])
            {
                givenUpAt_[next] = 0;
                free_[next] = true;
            }
        }

        const Counts& GetCounts() const { return counts_; }
        // Entries by state, for the log.
        std::vector<uint32_t> States() const
        {
            std::vector<uint32_t> n(6);
            for (const Entry& e : entries_)
                n[size_t(e.state)]++;
            return n;
        }

        static constexpr uint32_t kWays = 4, kBuckets = 4096, kEntries = kWays * kBuckets;
        static constexpr uint32_t kSeenFrames = 3;     // asked for in so many before it's watched
        static constexpr uint32_t kStillFrames = 4;    // unwritten for so many before it's copied
        static constexpr uint32_t kRestFrames = 64;    // left alone for so many after a write, doubling
        static constexpr uint32_t kMostTries = 7;      // ... this often: 8,192 frames
        static constexpr uint32_t kQuietFrames = 1024; // held for so many: the next write counts as the first
        static constexpr uint32_t kRunsAFrame = 32;    // runs of pages protected in one
        static constexpr uint32_t kQueue = 1024;

    private:
        struct Want
        {
            uint64_t key;
            uint32_t entry, base, bytes;
        };

        static uint32_t Bucket(uint64_t key)
        {
            // (One multiplication crowds ranges that follow each other at
            // some distances: 5,600 of 8,000 find a place, with two 7,700.)
            key ^= key >> 29;
            key *= 0xBF58476D1CE4E5B9ull;
            key ^= key >> 32;
            key *= 0x94D049BB133111EBull;
            return uint32_t(key >> 52) * kWays;  // the top 12 bits: kBuckets
        }
        static_assert(kBuckets == 1u << 12);

        [[gnu::noinline]] void Begin(Entry* bucket, uint64_t key)
        {
            // A free place, or the one not asked for longest, if that wasn't
            // in this frame or the last.
            Entry* best = nullptr;
            for (uint32_t i = 0; i < kWays; i++)
            {
                Entry& e = bucket[i];
                if (e.state == State::kFree)
                {
                    best = &e;
                    break;
                }
                if (frame_ - e.frame >= 2 && (!best || frame_ - e.frame > frame_ - best->frame))
                    best = &e;
            }
            if (!best)
            {
                counts_.crowded++;
                return;
            }
            *best = {};
            best->key = key;
            best->state = State::kSeen;
            best->frame = frame_;
            best->count = 1;
        }

        // An entry whose copy isn't there, or no longer holds.
        [[gnu::noinline]] Entry* Advance(Entry& e, uint32_t base, uint32_t bytes)
        {
            const bool newFrame = e.frame != frame_;
            e.frame = frame_;
            counts_.passed[size_t(e.state)]++;
            counts_.passedBytes[size_t(e.state)] += bytes;
            switch (e.state)
            {
            case State::kSeen:
                if (newFrame && ++e.count >= kSeenFrames)
                    Queue(e, base, bytes);
                return nullptr;
            case State::kWatched:
                if (!Watch::WrittenSince(base, bytes, e.since))
                    return frame_ - e.when >= kStillFrames ? &e : nullptr;
                [[fallthrough]];
            case State::kKept:  // written since: Ask() has looked
                counts_.changed++;
                if (frame_ - e.when >= kQuietFrames)
                    e.tries = 0;
                e.when = frame_ + (kRestFrames << e.tries);
                e.tries = uint8_t(std::min(e.tries + 1u, kMostTries));
                e.state = State::kRestless;
                return nullptr;
            case State::kRestless:
                if (int32_t(frame_ - e.when) >= 0)
                    Queue(e, base, bytes);
                return nullptr;
            case State::kQueued:
            case State::kFree:
                return nullptr;
            }
            return nullptr;
        }

        void Queue(Entry& e, uint32_t base, uint32_t bytes)
        {
            if (queue_.size() >= kQueue)
                return;  // asked again in the next frame
            queue_.push_back({ e.key, uint32_t(&e - entries_.data()), base, bytes });
            e.state = State::kQueued;
        }

        void WatchQueued()
        {
            // Neighbours together: each run of pages is a protection change
            // for the system, and lots of ranges share pages.
            std::sort(queue_.begin(), queue_.end(), [](const Want& a, const Want& b) { return a.base < b.base; });
            const uint64_t since = Watch::Current();  // before the pages are protected: a write in between counts
            size_t done = 0;
            for (uint32_t runs = 0; done < queue_.size() && runs < kRunsAFrame; runs++)
            {
                const uint32_t first = queue_[done].base;
                uint32_t end = first + queue_[done].bytes;
                size_t last = done + 1;
                while (last < queue_.size() && queue_[last].base >> 12 <= ((end - 1) >> 12) + 1)
                {
                    end = std::max(end, queue_[last].base + queue_[last].bytes);
                    last++;
                }
                Watch::Watch(first, end - first);
                counts_.runs++;
                for (; done < last; done++)
                    if (Entry& e = entries_[queue_[done].entry]; e.key == queue_[done].key && e.state == State::kQueued)
                    {
                        e.state = State::kWatched;
                        e.since = since;
                        e.when = frame_;
                        counts_.watched++;
                    }
            }
            queue_.erase(queue_.begin(), queue_.begin() + ptrdiff_t(done));
        }

        std::vector<Entry> entries_;
        std::vector<Want> queue_;
        uint32_t frame_ = 0;
        uint32_t segment_ = 0, used_ = 0;  // being filled, and how far
        bool free_[kSegments] = { false, true, true, true, true, true, true, true };
        uint64_t givenUpAt_[kSegments] = {};  // the submission that may still read it (0: in use, or free)
        Counts counts_;
    };
}
