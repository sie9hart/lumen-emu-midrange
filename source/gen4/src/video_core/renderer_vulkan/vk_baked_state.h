// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_device_profile.h"

namespace Vulkan {

/// Mid-range tier without VK_EXT_extended_dynamic_state: viewport/scissor counts, cull mode,
/// front face, depth/stencil test state and vertex binding strides are baked into each pipeline
/// (GraphicsPipelineKey::baked) and the vkCmdSet* entry points for them are never called; they
/// are null on such drivers. Always false on a Vulkan 1.3 device.
[[nodiscard]] inline bool BakesExtendedDynamicState() {
    return !GetDeviceTier().extended_dynamic_state;
}

/// Mid-range tier without VK_EXT_extended_dynamic_state2: depth bias enable, rasterizer discard
/// and primitive restart are baked into each pipeline. Always false on a Vulkan 1.3 device.
[[nodiscard]] inline bool BakesExtendedDynamicState2() {
    return !GetDeviceTier().extended_dynamic_state2;
}

/// Dynamic viewport/scissor states for a host pipeline that draws with one viewport.
[[nodiscard]] inline std::array<vk::DynamicState, 2> HostViewportDynamicStates() {
    if (BakesExtendedDynamicState()) {
        return {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    }
    return {vk::DynamicState::eViewportWithCount, vk::DynamicState::eScissorWithCount};
}

/// Viewport state of a host pipeline that draws with one viewport. The counts are part of the
/// pipeline when they cannot be set with the draw.
[[nodiscard]] inline vk::PipelineViewportStateCreateInfo HostViewportState() {
    if (BakesExtendedDynamicState()) {
        return {.viewportCount = 1U, .scissorCount = 1U};
    }
    return {};
}

/// Sets the single viewport and scissor of a pipeline built with HostViewportDynamicStates().
inline void SetHostViewport(const vk::CommandBuffer& cmdbuf, const vk::Viewport& viewport,
                            const vk::Rect2D& scissor) {
    if (BakesExtendedDynamicState()) {
        cmdbuf.setViewport(0, viewport);
        cmdbuf.setScissor(0, scissor);
        return;
    }
    cmdbuf.setViewportWithCount(viewport);
    cmdbuf.setScissorWithCount(scissor);
}

} // namespace Vulkan
