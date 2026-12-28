// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// VK_KHR_push_descriptor, or the same calls without it. The renderer hands
// every draw its textures with vkCmdPushDescriptorSetKHR, and the compute
// passes and the presenter theirs. Desktop drivers, MoltenVK, Turnip,
// Qualcomm's and Samsung's have the extension; ARM's r44 driver (many phones
// and tablets with a MediaTek chip) and Huawei's don't. There Push() writes
// an ordinary descriptor set from a pool that lives as long as the command
// buffer, and binds it: the same bindings at the same place, so nothing else
// in the renderer changes. Every push in the game names all the bindings of
// its set (gpu/renderer.cpp, video/presenter.cpp), so nothing has to be
// carried over from the push before.
//
// With the extension, Function() is the driver's own entry point and nothing
// here runs. NFSMW_PUSH_DESCRIPTORS=0 leaves it off (to test the fallback).
#pragma once
#include <cstdint>
#include <vector>

#include <vulkan/vulkan.h>

namespace gpu::pushsets
{
    // Whether to enable the extension on a device that has it.
    bool Wanted();
    // Right after vkCreateDevice: `extension` says whether it was enabled.
    void Init(VkDevice device, bool extension);
    bool Emulated();
    // VkDescriptorSetLayoutCreateInfo::flags for a set that is pushed.
    VkDescriptorSetLayoutCreateFlags LayoutFlags();
    // vkCreatePipelineLayout, remembering the layout's sets for Push(). For
    // every pipeline layout with a pushed set.
    VkResult CreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* info, const VkAllocationCallbacks* allocator,
        VkPipelineLayout* layout);
    // vkCmdPushDescriptorSetKHR: the driver's, or Push. Null when the driver
    // names the extension but not the call.
    PFN_vkCmdPushDescriptorSetKHR Function();

    // The fallback's descriptor sets for one command buffer, which keeps its
    // arena for good. Begin() where the command buffer begins recording, once
    // the GPU has finished what it recorded before: the sets of then are gone,
    // and pushes into it take theirs from here, whichever thread they come
    // from. Without the fallback it does nothing.
    class Arena
    {
    public:
        void Begin(VkCommandBuffer cmd);
        VkDescriptorSet Allocate(VkDescriptorSetLayout layout);

    private:
        VkCommandBuffer m_cmd = VK_NULL_HANDLE;
        std::vector<VkDescriptorPool> m_pools;
        size_t m_current = 0;
#ifdef __ANDROID__
        bool m_given = false;  // the current pool has given a set
#endif
    };
}
