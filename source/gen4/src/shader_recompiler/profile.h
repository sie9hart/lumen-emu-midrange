// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Shader {

struct Profile {
    u64 max_ubo_size{};
    u32 max_viewport_width{};
    u32 max_viewport_height{};
    u32 max_shared_memory_size{};
    u32 supported_spirv{0x00010000};
    u32 subgroup_size{};
    bool supports_group_shuffle{};
    bool supports_subgroup_lane{};
    bool support_int8{};
    bool support_int16{};
    bool support_int64{};
    bool support_float16{};
    bool support_float64{};
    bool supports_denorm_behavior_independence{};
    bool supports_rounding_mode_independence{};
    bool support_fp16_denorm_preserve{};
    bool support_fp16_denorm_flush{};
    bool support_fp16_round_to_zero{};
    bool support_fp32_denorm_preserve{};
    bool support_fp32_denorm_flush{};
    bool support_fp32_round_to_zero{};
    bool support_fp64_denorm_preserve{};
    bool support_fp64_denorm_flush{};
    bool support_fp64_round_to_zero{};
    bool support_fp16_signed_zero_inf_nan_preserve{};
    bool support_fp32_signed_zero_inf_nan_preserve{};
    bool support_fp64_signed_zero_inf_nan_preserve{};
    bool support_legacy_vertex_attributes{};
    bool supports_image_load_store_lod{};
    bool supports_storage_image_multisample{};
    bool supports_native_cube_calc{};
    bool supports_trinary_minmax{};
    bool supports_buffer_fp32_atomic_min_max{};
    bool supports_image_fp32_atomic_min_max{};
    bool supports_buffer_int64_atomics{};
    bool supports_shared_int64_atomics{};
    bool supports_workgroup_explicit_memory_layout{};
    bool supports_amd_shader_explicit_vertex_parameter{};
    bool supports_fragment_shader_barycentric{};
    bool supports_shader_subgroup_clock{};
    bool has_broken_spirv_clamp{};
    bool lower_left_origin_mode{};
    bool needs_manual_interpolation{};
    bool needs_lds_barriers{};
    bool needs_buffer_offsets{};
    bool needs_unorm_fixup{};
    bool needs_clip_distance_emulation{};
    bool needs_bit_preserving_buffer0_loads{};
    bool supports_shader_stencil_export{};
    bool supports_shader_cull_distance{true};
    u32 max_clip_distances{8};
    u32 max_cull_distances{8};
    u32 max_combined_clip_and_cull_distances{8};

    // Mid-range tier fields. They must stay last: the pipeline cache compares the bytes of
    // Profile, and outside the tier it compares only the bytes before them
    // (MidRangeProfileOffset), so caches saved before they existed stay valid on Vulkan 1.3.
    /// Mid-range tier: false emits OpKill for discards (no demote-to-helper on the device).
    bool supports_demote_to_helper_invocation{true};
    /// Mid-range tier: false means no SPV_KHR_float_controls (VK_KHR_shader_float_controls
    /// absent on a Vulkan 1.1 device), so no float-control execution modes are emitted.
    bool supports_float_controls{true};
    /// Mid-range tier: whether a vertex/tessellation stage may write Layer / ViewportIndex
    /// (core 1.2 shaderOutputLayer/ViewportIndex or VK_EXT_shader_viewport_index_layer).
    bool supports_layer_output{true};
    bool supports_viewport_index_output{true};
};

/// Size of the Profile prefix that existed before the mid-range tier fields.
inline constexpr std::size_t MidRangeProfileOffset =
    offsetof(Profile, supports_demote_to_helper_invocation);

} // namespace Shader
