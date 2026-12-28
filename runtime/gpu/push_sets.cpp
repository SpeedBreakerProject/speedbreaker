// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#include "push_sets.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace gpu::pushsets
{
    namespace
    {
        // The most sets a pipeline layout with a pushed set has here: set 0
        // the game's memory and constants, set 1 the draw's textures.
        constexpr uint32_t kMaxSets = 2;
        // The most writes in one push: a draw's 96 texture slots and Sharper
        // UI's weights (renderer.cpp).
        constexpr uint32_t kMaxWrites = 128;

        VkDevice s_device = VK_NULL_HANDLE;
        bool s_emulated = false;
        PFN_vkCmdPushDescriptorSetKHR s_function = nullptr;

        // The command processor and the main thread both make layouts and
        // push: lookups share the lock, and each thread keeps its last answer.
        std::shared_mutex s_layoutMutex;
        std::unordered_map<VkPipelineLayout, std::array<VkDescriptorSetLayout, kMaxSets>> s_layouts;

        // Whose sets a command buffer takes. There are few (the renderer's
        // submissions, the presenter's frames), each noted once: read without
        // a lock, as every draw does.
        struct Note
        {
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            Arena* arena = nullptr;
        };
        constexpr uint32_t kMaxNotes = 64;
        Note s_notes[kMaxNotes];
        std::atomic<uint32_t> s_noteCount{ 0 };
        std::mutex s_noteMutex;

        Arena* ArenaOf(VkCommandBuffer cmd)
        {
            const uint32_t count = s_noteCount.load(std::memory_order_acquire);
            for (uint32_t i = 0; i < count; i++)
                if (s_notes[i].cmd == cmd)
                    return s_notes[i].arena;
            return nullptr;
        }

        VkDescriptorSetLayout SetLayoutOf(VkPipelineLayout layout, uint32_t set)
        {
            thread_local VkPipelineLayout last = VK_NULL_HANDLE;
            thread_local std::array<VkDescriptorSetLayout, kMaxSets> sets{};
            if (layout != last)
            {
                std::shared_lock lock(s_layoutMutex);
                auto it = s_layouts.find(layout);
                if (it == s_layouts.end())
                    return VK_NULL_HANDLE;
                sets = it->second;
                last = layout;
            }
            return set < kMaxSets ? sets[set] : VK_NULL_HANDLE;
        }

        void Complain(const char* what)
        {
            static std::atomic<int> s_left{ 8 };
            if (s_left.fetch_sub(1) > 0)
                fprintf(stderr, "[renderer] descriptor sets in place of pushes: %s; what they'd show is missing\n", what);
        }

        VKAPI_ATTR void VKAPI_CALL Push(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipelineLayout layout, uint32_t set,
            uint32_t count, const VkWriteDescriptorSet* writes)
        {
            const VkDescriptorSetLayout setLayout = SetLayoutOf(layout, set);
            Arena* const arena = ArenaOf(cmd);
            if (!setLayout || !arena || count > kMaxWrites)
                return Complain(!setLayout ? "an unknown layout" : !arena ? "an unknown command buffer" : "too many writes");
            const VkDescriptorSet to = arena->Allocate(setLayout);
            if (!to)
                return Complain("no memory for a set");
            VkWriteDescriptorSet copy[kMaxWrites];
            for (uint32_t i = 0; i < count; i++)
            {
                copy[i] = writes[i];
                copy[i].dstSet = to;
            }
            vkUpdateDescriptorSets(s_device, count, copy, 0, nullptr);
            vkCmdBindDescriptorSets(cmd, point, layout, set, 1, &to, 0, nullptr);
        }
    }

    bool Wanted()
    {
        const char* v = std::getenv("NFSMW_PUSH_DESCRIPTORS");
        return !(v && v[0] == '0');
    }

    void Init(VkDevice device, bool extension)
    {
        s_device = device;
        s_emulated = !extension;
        s_function = extension ? reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(vkGetDeviceProcAddr(device, "vkCmdPushDescriptorSetKHR"))
                               : &Push;
        if (s_emulated)
            fprintf(stderr, "[video] no VK_KHR_push_descriptor%s: ordinary descriptor sets instead\n",
                Wanted() ? "" : " (NFSMW_PUSH_DESCRIPTORS=0)");
    }

    bool Emulated() { return s_emulated; }

    VkDescriptorSetLayoutCreateFlags LayoutFlags()
    {
        return s_emulated ? 0 : VkDescriptorSetLayoutCreateFlags(VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR);
    }

    VkResult CreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* info, const VkAllocationCallbacks* allocator,
        VkPipelineLayout* layout)
    {
        const VkResult result = vkCreatePipelineLayout(device, info, allocator, layout);
        if (result == VK_SUCCESS && s_emulated)
        {
            std::array<VkDescriptorSetLayout, kMaxSets> sets{};
            for (uint32_t i = 0; i < info->setLayoutCount && i < kMaxSets; i++)
                sets[i] = info->pSetLayouts[i];
            std::unique_lock lock(s_layoutMutex);
            s_layouts[*layout] = sets;
        }
        return result;
    }

    PFN_vkCmdPushDescriptorSetKHR Function() { return s_function; }

    void Arena::Begin(VkCommandBuffer cmd)
    {
        if (!s_emulated)
            return;
        if (m_cmd != cmd)
        {
            std::lock_guard lock(s_noteMutex);
            const uint32_t count = s_noteCount.load(std::memory_order_relaxed);
            if (count == kMaxNotes)
                return Complain("too many command buffers");
            s_notes[count] = { cmd, this };
            s_noteCount.store(count + 1, std::memory_order_release);
            m_cmd = cmd;
        }
        // The pools it used last time, back to empty.
        for (size_t i = 0; i < m_pools.size() && i <= m_current; i++)
            vkResetDescriptorPool(s_device, m_pools[i], 0);
        m_current = 0;
#ifdef __ANDROID__
        m_given = false;
#endif
    }

    VkDescriptorSet Arena::Allocate(VkDescriptorSetLayout layout)
    {
        for (;; m_current++)
        {
            if (m_current == m_pools.size())
            {
                // A submission holds up to a few hundred draws, most with one
                // to eight textures; what doesn't fit goes into a pool more.
                constexpr uint32_t kSets = 512;
                const VkDescriptorPoolSize sizes[] = {
                    { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSets * 6 },
                    { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSets * 2 },
                    { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSets },
                    { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSets / 2 },
                };
                VkDescriptorPoolCreateInfo info{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
                info.maxSets = kSets;
                info.poolSizeCount = uint32_t(std::size(sizes));
                info.pPoolSizes = sizes;
                VkDescriptorPool pool = VK_NULL_HANDLE;
                if (vkCreateDescriptorPool(s_device, &info, nullptr, &pool) != VK_SUCCESS)
                    return VK_NULL_HANDLE;
                m_pools.push_back(pool);
            }
            VkDescriptorSetAllocateInfo info{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            info.descriptorPool = m_pools[m_current];
            info.descriptorSetCount = 1;
            info.pSetLayouts = &layout;
            VkDescriptorSet set = VK_NULL_HANDLE;
            const VkResult result = vkAllocateDescriptorSets(s_device, &info, &set);
#ifdef __ANDROID__
            // PowerVR's driver calls a full pool VK_ERROR_OUT_OF_DEVICE_MEMORY:
            // once a pool has given a set, any refusal means it's full.
            const bool given = m_given;
            m_given = result == VK_SUCCESS;
#else
            constexpr bool given = false;
#endif
            if (result == VK_SUCCESS)
                return set;
            // This pool is full: the next. An empty pool that can't hold even
            // one set, or no memory at all: give up on this push.
            if ((result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL && !given) || m_current + 1 > 64)
                return VK_NULL_HANDLE;
        }
    }
}
