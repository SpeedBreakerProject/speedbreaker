// The render targets' images in the layouts for what is done with them: an
// attachment while a pass draws into it, read-only outside every pass, when
// resolves read it and draws sample a lent depth image. In
// VK_IMAGE_LAYOUT_GENERAL throughout (as before v0.2.11, and wherever this
// brings nothing) a driver has to keep an image ready for everything at once;
// Intel's Windows driver on a UHD 620 then needs 27.6 ms for a race's picture
// instead of 25.9 (two pairs of runs; the depth targets alone 26.1, the colour
// ones alone 27.3). Turnip on the Steam Frame and RADV on the Steam Machine
// measured no difference, and MoltenVK knows no layouts.
#pragma once
#include <vulkan/vulkan.h>

#include <cstdint>

namespace gpu::target_layouts
{
    enum : int { kNone = 0, kColour = 1, kDepth = 2, kBoth = 3 };

    // Which targets. NFSMW_TARGET_LAYOUTS=0..3 forces it (`env`, null if
    // unset). `generalOnly`: something runs that knows GENERAL only
    // (NFSMW_CUBE_AA=msaa's 4-sample images, the checking aids' copies and
    // twins).
    constexpr int Which(const char* env, bool intelIntegrated, bool generalOnly)
    {
        if (generalOnly)
            return kNone;
        if (env && env[0] >= '0' && env[0] <= '3' && !env[1])
            return env[0] - '0';
        return intelIntegrated ? kBoth : kNone;
    }

    constexpr bool On(int which, bool depth) { return which & (depth ? kDepth : kColour); }

    constexpr VkImageLayout Rest(int which, bool depth)  // outside a pass
    {
        return !On(which, depth) ? VK_IMAGE_LAYOUT_GENERAL
            : depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    constexpr VkImageLayout Draw(int which, bool depth)  // in a pass that draws into it
    {
        return !On(which, depth) ? VK_IMAGE_LAYOUT_GENERAL
            : depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    // What one barrier moves from a layout to another: a pass's targets (four
    // colour ones and a depth one), or the two images of a depth copy. From
    // UNDEFINED: the image's contents may go.
    struct Moves
    {
        int which;  // the targets that move at all
        uint32_t count = 0;
        VkImageMemoryBarrier list[5];

        Moves(int which = kNone) : which(which) {}

        void Add(VkImage image, bool depth, VkImageLayout from, VkImageLayout to)
        {
            if (!On(which, depth) || from == to || count == 5)
                return;
            VkImageMemoryBarrier& b = list[count++];
            b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
            b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            b.oldLayout = from;
            b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image;
            b.subresourceRange = { VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT),
                0, 1, 0, 1 };
        }
    };
}
