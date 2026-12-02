#pragma once

#include <vulkan/vulkan.h>

// Private pNext handshake between the frame generator and the Gamescope WSI.
#define GAMESCOPE_FRAME_GENERATION_SWAPCHAIN_INFO 0x47534601u
#define GAMESCOPE_GENERATED_FRAME_INFO 0x47534602u

typedef struct GamescopeFrameGenerationSwapchainInfo {
    VkStructureType sType;
    const void *pNext;
    VkBool32 *pSourceTimingSupported;
} GamescopeFrameGenerationSwapchainInfo;

// Valid for a generated, single-swapchain present after a successful handshake.
// A relative target is cumulative from the previous source frame's scanout.
typedef struct GamescopeGeneratedFrameInfo {
    VkStructureType sType;
    const void *pNext;
    uint64_t targetTime;
    VkPresentTimingInfoFlagsEXT flags;
} GamescopeGeneratedFrameInfo;
