#pragma once

// PowerVR's shader compiler crashes, or builds wrong shaders, when two threads
// use it at once, shader modules included. PPSSPP measured it on a BXM-8-256:
// 9 bad runs in 250 without a lock, 9 in 250 with one around the pipelines
// only, none in 500 with one around both. The game's pipelines are built on
// the command processor there (renderer.cpp), but the presenter builds a few
// of its own on the main thread, in the same first seconds: they take turns.
// Everywhere else `on` stays false and nobody waits.
//
// Android only, for renderer.cpp and presenter.cpp: from here on the names
// below stand for the Vulkan calls taken in turn, so that none is missed (the
// pipeline cache's data too: it is read while the game builds).

#include <atomic>
#include <mutex>

#include <vulkan/vulkan.h>

namespace gpu::compiler_turns
{
    inline std::atomic<bool> on{ false };  // set before the first of them (presenter.cpp)
    inline std::mutex next, compiler;

    template <typename Call>
    auto Take(Call call)
    {
        if (!on.load(std::memory_order_relaxed))
            return call();
        // Through `next` first: the thread that waits comes before the one
        // that has just had its turn (the game builds hundreds in a row).
        std::unique_lock waiting(next);
        std::lock_guard turn(compiler);
        waiting.unlock();
        return call();
    }
}

#define vkCreateShaderModule(...) gpu::compiler_turns::Take([&] { return vkCreateShaderModule(__VA_ARGS__); })
#define vkCreateGraphicsPipelines(...) gpu::compiler_turns::Take([&] { return vkCreateGraphicsPipelines(__VA_ARGS__); })
#define vkCreateComputePipelines(...) gpu::compiler_turns::Take([&] { return vkCreateComputePipelines(__VA_ARGS__); })
#define vkGetPipelineCacheData(...) gpu::compiler_turns::Take([&] { return vkGetPipelineCacheData(__VA_ARGS__); })
