// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include <boost/container/static_vector.hpp>
#include <xxhash.h>

#include "shader_recompiler/frontend/fetch_shader.h"
#include "video_core/amdgpu/regs_color.h"
#include "video_core/amdgpu/regs_depth.h"
#include "video_core/amdgpu/regs_primitive.h"
#include "video_core/renderer_vulkan/vk_device_profile.h"
#include "video_core/renderer_vulkan/vk_pipeline_common.h"
#include "video_core/renderer_vulkan/vk_render_pass_cache.h"

namespace VideoCore {
class BufferCache;
class TextureCache;
} // namespace VideoCore

namespace Vulkan {

static constexpr u32 MaxShaderStages = static_cast<u32>(Shader::LogicalStage::NumLogicalStages);
static constexpr u32 MaxVertexBufferCount = 32;

class Instance;
class Scheduler;
class DescriptorHeap;

template <typename T>
using VertexInputs = boost::container::static_vector<T, MaxVertexBufferCount>;

struct GraphicsPipelineKey {
    std::array<size_t, MaxShaderStages> stage_hashes;
    std::array<vk::Format, MaxVertexBufferCount> vertex_buffer_formats;
    u32 patch_control_points;
    u32 num_color_attachments;
    std::array<Shader::PsColorBuffer, AmdGpu::NUM_COLOR_BUFFERS> color_buffers;
    std::array<AmdGpu::BlendControl, AmdGpu::NUM_COLOR_BUFFERS> blend_controls;
    std::array<vk::ColorComponentFlags, AmdGpu::NUM_COLOR_BUFFERS> write_masks;
    AmdGpu::ColorBufferMask cb_shader_mask;
    AmdGpu::ColorControl::LogicOp logic_op;
    u8 num_samples;
    u8 depth_samples;
    std::array<u8, AmdGpu::NUM_COLOR_BUFFERS> color_samples;
    u32 mrt_mask;
    struct {
        AmdGpu::DepthBuffer::ZFormat z_format : 2;
        AmdGpu::DepthBuffer::StencilFormat stencil_format : 1;
        u32 depth_clamp_enable : 1;
    };
    struct {
        AmdGpu::PrimitiveType prim_type : 5;
        AmdGpu::PolygonMode polygon_mode : 2;
        AmdGpu::ClipSpace clip_space : 1;
        AmdGpu::ProvokingVtxLast provoking_vtx_last : 1;
        u32 depth_clip_enable : 1;
        u32 lower_rect_quad : 1;
    };
    /// Mid-range tier: the state that VK_EXT_extended_dynamic_state(2) sets per draw, baked into
    /// the pipeline when the driver lacks the extension (see vk_baked_state.h). Filled by
    /// PipelineCache::RefreshGraphicsKey from the same registers as
    /// Rasterizer::UpdateDepthStencilState/UpdatePrimitiveState; keep the two in step.
    /// It is the last member and stays zero on other devices, where the hash and the on-disk key
    /// cover only the members above it (BaseSize), so their keys and caches are unchanged.
    struct alignas(8) BakedState {
        /// Vertex binding strides, by binding. One vertex shader can draw meshes of different
        /// strides; with static strides, a pipeline built for one stride would read the other
        /// meshes' vertices with it.
        std::array<u16, MaxVertexBufferCount> vertex_strides;
        // Without VK_EXT_extended_dynamic_state.
        u32 depth_test_enable : 1;
        u32 depth_write_enable : 1;
        u32 depth_compare_op : 3; ///< vk::CompareOp
        u32 depth_bounds_test_enable : 1;
        u32 stencil_test_enable : 1;
        u32 cull_mode : 2;  ///< vk::CullModeFlagBits
        u32 front_face : 1; ///< vk::FrontFace
        // Without VK_EXT_extended_dynamic_state2.
        u32 depth_bias_enable : 1;
        u32 rasterizer_discard_enable : 1;
        u32 primitive_restart_enable : 1;
        // Stencil operations (vk::StencilOp, vk::CompareOp), without extended dynamic state.
        u32 front_fail_op : 3;
        u32 front_pass_op : 3;
        u32 front_depth_fail_op : 3;
        u32 front_compare_op : 3;
        u32 back_fail_op : 3;
        u32 back_pass_op : 3;
        u32 back_depth_fail_op : 3;
        u32 back_compare_op : 3;
    } baked;

    GraphicsPipelineKey() {
        std::memset(this, 0, sizeof(*this));
    }

    bool operator==(const GraphicsPipelineKey& key) const noexcept {
        return std::memcmp(this, &key, sizeof(key)) == 0;
    }

    /// Size of the key without the baked state, which is its size before the mid-range tier.
    static constexpr size_t BaseSize() noexcept;

    /// Bytes that identify the key: all of it on the mid-range tier, BaseSize() elsewhere.
    size_t IdentitySize() const noexcept;

    void Serialize(Serialization::Archive& ar) const;
    bool Deserialize(Serialization::Archive& ar);
};

constexpr size_t GraphicsPipelineKey::BaseSize() noexcept {
    return offsetof(GraphicsPipelineKey, baked);
}

// The baked state must start where the key used to end, with nothing after it.
static_assert(GraphicsPipelineKey::BaseSize() % alignof(GraphicsPipelineKey) == 0);
static_assert(sizeof(GraphicsPipelineKey) ==
              GraphicsPipelineKey::BaseSize() + sizeof(GraphicsPipelineKey::BakedState));

inline size_t GraphicsPipelineKey::IdentitySize() const noexcept {
    return UsingMidRangeTier() ? sizeof(*this) : BaseSize();
}

class GraphicsPipeline : public Pipeline {
public:
    struct SerializationSupport {
        VertexInputs<vk::VertexInputAttributeDescription> vertex_attributes{};
        VertexInputs<vk::VertexInputBindingDescription> vertex_bindings{};
        VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors{};
        vk::PipelineMultisampleStateCreateInfo multisampling{};
        std::vector<u32> tcs{};
        std::vector<u32> tes{};

        void Serialize(Serialization::Archive& ar) const;
        bool Deserialize(Serialization::Archive& ar);
    };

    GraphicsPipeline(const Instance& instance, Scheduler& scheduler, DescriptorHeap& desc_heap,
                     const Shader::Profile& profile, const GraphicsPipelineKey& key,
                     vk::PipelineCache pipeline_cache,
                     std::span<const Shader::Info*, MaxShaderStages> stages,
                     std::span<const Shader::RuntimeInfo, MaxShaderStages> runtime_infos,
                     std::optional<const Shader::Gcn::FetchShaderData> fetch_shader,
                     std::span<const vk::ShaderModule> modules, SerializationSupport& sdata,
                     bool preloading, const RenderPassFormats* render_pass_override = nullptr);
    ~GraphicsPipeline();

    const std::optional<const Shader::Gcn::FetchShaderData>& GetFetchShader() const noexcept {
        return fetch_shader;
    }

    const GraphicsPipelineKey& GetGraphicsKey() const {
        return key;
    }

    /// Mid-range tier: the canonical attachment formats of the render pass the pipeline was
    /// created against (RenderPassCache::Canonical). A pass the scheduler opens must be
    /// compatible with them; unused (all zero) on devices with dynamic rendering.
    const RenderPassFormats& GetRenderPassFormats() const noexcept {
        return render_pass_formats;
    }

    /// Gets the attributes and bindings for vertex inputs.
    template <typename Attribute, typename Binding>
    void GetVertexInputs(VertexInputs<Attribute>& attributes, VertexInputs<Binding>& bindings,
                         VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors,
                         VertexInputs<AmdGpu::Buffer>& guest_buffers, u32 step_rate_0,
                         u32 step_rate_1) const;

private:
    void BuildDescSetLayout(bool preloading);

private:
    GraphicsPipelineKey key;
    std::optional<const Shader::Gcn::FetchShaderData> fetch_shader{};
    u32 vertex_input_mask{};
    RenderPassFormats render_pass_formats{};
};

} // namespace Vulkan

template <>
struct std::hash<Vulkan::GraphicsPipelineKey> {
    std::size_t operator()(const Vulkan::GraphicsPipelineKey& key) const noexcept {
        return XXH3_64bits(&key, key.IdentitySize());
    }
};
