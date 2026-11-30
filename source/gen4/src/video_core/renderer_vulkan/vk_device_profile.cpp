// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdlib>

#include "common/logging/log.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_device_profile.h"
#include "video_core/renderer_vulkan/vk_platform.h"

namespace Vulkan {

namespace {
DeviceTier current_tier{};
} // namespace

u32 MinimumVulkanApiVersion() {
#if defined(LUMEN_GEN4_NATIVE_METAL)
    return TargetVulkanApiVersion;
#else
    const char* env = std::getenv("LUMEN_VK11");
    if (env && env[0] == '0') {
        return TargetVulkanApiVersion;
    }
    return VK_API_VERSION_1_1;
#endif
}

void SetDeviceTier(const DeviceTier& tier) {
    current_tier = tier;
    if (tier.powervr) {
        LOG_WARNING(Render_Vulkan, "PowerVR driver: push descriptors off, descriptor pools rotate "
                                   "on out-of-memory");
    }
    if (tier.below_13) {
        LOG_INFO(Render_Vulkan,
                 "Mid-range tier: Vulkan {}.{} device, 1.2/1.3 features through extensions "
                 "(dynamic rendering {}, extended dynamic state {}/{})",
                 VK_API_VERSION_MAJOR(tier.api_version), VK_API_VERSION_MINOR(tier.api_version),
                 tier.dynamic_rendering, tier.extended_dynamic_state,
                 tier.extended_dynamic_state2);
    }
}

const DeviceTier& GetDeviceTier() {
    return current_tier;
}

bool UsingMidRangeTier() {
    return current_tier.below_13;
}

void AliasCoreEntryPoints() {
    if (!current_tier.below_13) {
        return;
    }
    auto& dispatch = VULKAN_HPP_DEFAULT_DISPATCHER;
    // A KHR/EXT alias of a core entry point has the same signature, so the pointer can be copied
    // into the core slot that the renderer calls.
    int aliased = 0;
    const auto fill = [&aliased](auto& core, auto extension) {
        if (!core && extension) {
            core = extension;
            ++aliased;
        }
    };
    fill(dispatch.vkCmdPipelineBarrier2, dispatch.vkCmdPipelineBarrier2KHR);
    fill(dispatch.vkCmdWriteTimestamp2, dispatch.vkCmdWriteTimestamp2KHR);
    fill(dispatch.vkQueueSubmit2, dispatch.vkQueueSubmit2KHR);
    fill(dispatch.vkCmdSetEvent2, dispatch.vkCmdSetEvent2KHR);
    fill(dispatch.vkCmdResetEvent2, dispatch.vkCmdResetEvent2KHR);
    fill(dispatch.vkCmdWaitEvents2, dispatch.vkCmdWaitEvents2KHR);
    fill(dispatch.vkCmdBeginRendering, dispatch.vkCmdBeginRenderingKHR);
    fill(dispatch.vkCmdEndRendering, dispatch.vkCmdEndRenderingKHR);
    fill(dispatch.vkGetDeviceBufferMemoryRequirements,
         dispatch.vkGetDeviceBufferMemoryRequirementsKHR);
    fill(dispatch.vkGetDeviceImageMemoryRequirements,
         dispatch.vkGetDeviceImageMemoryRequirementsKHR);
    fill(dispatch.vkGetDeviceImageSparseMemoryRequirements,
         dispatch.vkGetDeviceImageSparseMemoryRequirementsKHR);
    fill(dispatch.vkCmdSetCullMode, dispatch.vkCmdSetCullModeEXT);
    fill(dispatch.vkCmdSetFrontFace, dispatch.vkCmdSetFrontFaceEXT);
    fill(dispatch.vkCmdSetPrimitiveTopology, dispatch.vkCmdSetPrimitiveTopologyEXT);
    fill(dispatch.vkCmdSetViewportWithCount, dispatch.vkCmdSetViewportWithCountEXT);
    fill(dispatch.vkCmdSetScissorWithCount, dispatch.vkCmdSetScissorWithCountEXT);
    fill(dispatch.vkCmdSetDepthTestEnable, dispatch.vkCmdSetDepthTestEnableEXT);
    fill(dispatch.vkCmdSetDepthWriteEnable, dispatch.vkCmdSetDepthWriteEnableEXT);
    fill(dispatch.vkCmdSetDepthCompareOp, dispatch.vkCmdSetDepthCompareOpEXT);
    fill(dispatch.vkCmdSetDepthBoundsTestEnable, dispatch.vkCmdSetDepthBoundsTestEnableEXT);
    fill(dispatch.vkCmdSetStencilTestEnable, dispatch.vkCmdSetStencilTestEnableEXT);
    fill(dispatch.vkCmdSetStencilOp, dispatch.vkCmdSetStencilOpEXT);
    fill(dispatch.vkCmdBindVertexBuffers2, dispatch.vkCmdBindVertexBuffers2EXT);
    fill(dispatch.vkCmdSetRasterizerDiscardEnable, dispatch.vkCmdSetRasterizerDiscardEnableEXT);
    fill(dispatch.vkCmdSetDepthBiasEnable, dispatch.vkCmdSetDepthBiasEnableEXT);
    fill(dispatch.vkCmdSetPrimitiveRestartEnable, dispatch.vkCmdSetPrimitiveRestartEnableEXT);
    if (current_tier.below_12) {
        fill(dispatch.vkGetBufferDeviceAddress, dispatch.vkGetBufferDeviceAddressKHR);
        fill(dispatch.vkCmdDrawIndirectCount, dispatch.vkCmdDrawIndirectCountKHR);
        fill(dispatch.vkCmdDrawIndexedIndirectCount, dispatch.vkCmdDrawIndexedIndirectCountKHR);
        fill(dispatch.vkGetSemaphoreCounterValue, dispatch.vkGetSemaphoreCounterValueKHR);
        fill(dispatch.vkWaitSemaphores, dispatch.vkWaitSemaphoresKHR);
        fill(dispatch.vkSignalSemaphore, dispatch.vkSignalSemaphoreKHR);
        fill(dispatch.vkResetQueryPool, dispatch.vkResetQueryPoolEXT);
        fill(dispatch.vkCreateRenderPass2, dispatch.vkCreateRenderPass2KHR);
        fill(dispatch.vkCmdBeginRenderPass2, dispatch.vkCmdBeginRenderPass2KHR);
        fill(dispatch.vkCmdNextSubpass2, dispatch.vkCmdNextSubpass2KHR);
        fill(dispatch.vkCmdEndRenderPass2, dispatch.vkCmdEndRenderPass2KHR);
    }
    LOG_INFO(Render_Vulkan, "Mid-range tier: {} core entry points taken from KHR/EXT names",
             aliased);
}

} // namespace Vulkan
