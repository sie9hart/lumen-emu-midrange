// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>
#include <utility>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

/**
 * @brief Creates a vulkan shader module from GLSL by converting it to SPIR-V using glslang.
 * @param code The string containing GLSL code.
 * @param stage The pipeline stage the shader will be used in.
 * @param device The vulkan device handle.
 */
vk::ShaderModule Compile(std::string_view code, vk::ShaderStageFlagBits stage, vk::Device device,
                         std::vector<std::string> defines = {});

/**
 * @brief Creates a vulkan shader module from SPIR-V bytecode.
 * @param code The SPIR-V bytecode data.
 * @param device The vulkan device handle
 */
vk::ShaderModule CompileSPV(std::span<const u32> code, vk::Device device);

/// True when driver compiles (vkCreateShaderModule, vkCreateGraphicsPipelines and
/// vkCreateComputePipelines) are serialised process-wide. The PowerVR B-Series shader compiler
/// is not thread-safe: concurrent pipeline creation faults inside the driver even with distinct
/// pipeline caches. On for PowerVR; LUMEN_PIPELINE_SERIAL=0/1 overrides on any device.
bool SerializeDriverCompiles();

/// Scoped lock around one driver compile; a no-op unless SerializeDriverCompiles().
/// Lock order: a caller that also needs DriverPipelineCache::Lock() takes that one first and
/// this guard inside it, never the reverse. The lock is recursive, so nesting is harmless.
class DriverCompileGuard {
public:
    DriverCompileGuard();
    ~DriverCompileGuard();
    DriverCompileGuard(const DriverCompileGuard&) = delete;
    DriverCompileGuard& operator=(const DriverCompileGuard&) = delete;

private:
    bool locked{};
};

/// Runs `create` (one shader module or pipeline creation call) under DriverCompileGuard and
/// returns its result.
template <typename Create>
decltype(auto) GuardedCompile(Create&& create) {
    DriverCompileGuard guard;
    return std::forward<Create>(create)();
}

} // namespace Vulkan
