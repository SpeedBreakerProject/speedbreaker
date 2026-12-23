// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#pragma once
#include <array>
#include <cstdint>
#include <vulkan/vulkan_core.h>

namespace gpu::renderer
{
    // Borrowed renderer resources, not a dense scene-motion texture. Object texels
    // with x < 100 contain previous UV minus current UV (including camera motion).
    // Other texels are markers, not motion: 1000 means no object override.
    struct MotionVectorFrame
    {
        uint64_t picture = ~0ull;
        uint64_t cameraSerial = 0;
        bool cameraCut = true;
        // Row-major, row vectors: current view-local (NDC x, NDC y, depth, 1) to previous clip.
        // Raw camera motion: no blur smoothing, small-motion knee or shutter scale.
        std::array<float, 16> cameraReprojection{};
        // One full-frame view, or two equal-height views (player 1 top, player 2 bottom).
        // On split screen convert frame UV to view-local UV before reprojection and
        // scale the resulting vertical UV displacement by 0.5.
        uint32_t viewCount = 1;
        uint64_t secondCameraSerial = 0;
        bool secondCameraCut = true;
        std::array<float, 16> secondCameraReprojection{};
        VkImage objectImage = VK_NULL_HANDLE;
        VkImageView objectView = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkExtent2D textureExtent{};
        VkExtent2D viewportExtent{};  // top-left active area; the texture has padded rows
    };

    // Command-processor thread only. Global consumer demand, independent of blur.
    // Enabling while generation was off requires a new picture before querying.
    void SetMotionVectorsRequired(bool required);

    // No GPU commands, barriers, waits or allocations. False clears `out` when
    // the current picture's camera/texture is unavailable or still warming up.
    // Describes draws recorded so far, not scene completion. Query at the consuming
    // pass; synchronize reads on the renderer's queue and keep the image in GENERAL.
    // Do not retain handles across renderer work, resolution changes or shutdown.
    bool GetMotionVectorFrame(MotionVectorFrame& out);
}
