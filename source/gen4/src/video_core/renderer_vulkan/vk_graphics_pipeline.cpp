// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef __ANDROID__
#include <android/log.h>
#endif
#include <cstdlib>
#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <utility>
#include <boost/container/small_vector.hpp>

#include "common/assert.h"
#include "shader_recompiler/backend/spirv/emit_spirv_quad_rect.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_baked_state.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_render_pass_cache.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Vulkan {

using Shader::Backend::SPIRV::AuxShaderType;

static constexpr std::array LogicalStageToStageBit = {
    vk::ShaderStageFlagBits::eFragment,
    vk::ShaderStageFlagBits::eTessellationControl,
    vk::ShaderStageFlagBits::eTessellationEvaluation,
    vk::ShaderStageFlagBits::eVertex,
    vk::ShaderStageFlagBits::eGeometry,
    vk::ShaderStageFlagBits::eCompute,
};

/// Mid-range tier: the depth/stencil state baked into the key when the driver cannot set it
/// dynamically. Depth bounds, stencil masks and references stay dynamic (core Vulkan 1.0).
static vk::PipelineDepthStencilStateCreateInfo BakedDepthStencilState(
    const GraphicsPipelineKey::BakedState& baked) {
    return {
        .depthTestEnable = baked.depth_test_enable,
        .depthWriteEnable = baked.depth_write_enable,
        .depthCompareOp = static_cast<vk::CompareOp>(baked.depth_compare_op),
        .depthBoundsTestEnable = baked.depth_bounds_test_enable,
        .stencilTestEnable = baked.stencil_test_enable,
        .front =
            {
                .failOp = static_cast<vk::StencilOp>(baked.front_fail_op),
                .passOp = static_cast<vk::StencilOp>(baked.front_pass_op),
                .depthFailOp = static_cast<vk::StencilOp>(baked.front_depth_fail_op),
                .compareOp = static_cast<vk::CompareOp>(baked.front_compare_op),
            },
        .back =
            {
                .failOp = static_cast<vk::StencilOp>(baked.back_fail_op),
                .passOp = static_cast<vk::StencilOp>(baked.back_pass_op),
                .depthFailOp = static_cast<vk::StencilOp>(baked.back_depth_fail_op),
                .compareOp = static_cast<vk::CompareOp>(baked.back_compare_op),
            },
        .minDepthBounds = 0.0f,
        .maxDepthBounds = 1.0f,
    };
}

GraphicsPipeline::GraphicsPipeline(
    const Instance& instance, Scheduler& scheduler, DescriptorHeap& desc_heap,
    const Shader::Profile& profile, const GraphicsPipelineKey& key_,
    vk::PipelineCache pipeline_cache, std::span<const Shader::Info*, MaxShaderStages> infos,
    std::span<const Shader::RuntimeInfo, MaxShaderStages> runtime_infos,
    std::optional<const Shader::Gcn::FetchShaderData> fetch_shader_,
    std::span<const vk::ShaderModule> modules, SerializationSupport& sdata, bool preloading,
    const RenderPassFormats* render_pass_override)
    : Pipeline{instance, scheduler, desc_heap, profile, pipeline_cache}, key{key_},
      fetch_shader{std::move(fetch_shader_)} {
    const vk::Device device = instance.GetDevice();
    std::ranges::copy(infos, stages.begin());
    const auto* vertex_info = stages[u32(Shader::LogicalStage::Vertex)];
    vertex_input_mask = vertex_info ? vertex_info->active_vertex_input_mask : 0;
    BuildDescSetLayout(preloading);
    const auto debug_str = GetDebugString();

    const vk::PushConstantRange push_constants = {
        .stageFlags = AllGraphicsStageBits,
        .offset = 0,
        .size = sizeof(Shader::PushData),
    };

    const vk::DescriptorSetLayout set_layout = *desc_layout;
    const vk::PipelineLayoutCreateInfo layout_info = {
        .setLayoutCount = 1U,
        .pSetLayouts = &set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_constants,
    };
    auto [layout_result, layout] = instance.GetDevice().createPipelineLayoutUnique(layout_info);
    ASSERT_MSG(layout_result == vk::Result::eSuccess,
               "Failed to create graphics pipeline layout: {}", vk::to_string(layout_result));
    pipeline_layout = std::move(layout);
    SetObjectName(device, *pipeline_layout, "Graphics PipelineLayout {}", debug_str);

    if (!preloading) {
        VertexInputs<AmdGpu::Buffer> guest_buffers;
        if (!instance.IsVertexInputDynamicState()) {
            const auto& vs_info = runtime_infos[u32(Shader::LogicalStage::Vertex)].vs_info;
            GetVertexInputs(sdata.vertex_attributes, sdata.vertex_bindings, sdata.divisors,
                            guest_buffers, vs_info.step_rate_0, vs_info.step_rate_1);
        }
    }

    // Mid-range tier: without extended dynamic state the strides are static, taken from the key
    // so that every stride gets its own pipeline.
    const bool bake_eds1 = BakesExtendedDynamicState();
    const bool bake_eds2 = BakesExtendedDynamicState2();
    if (bake_eds1) {
        for (auto& binding : sdata.vertex_bindings) {
            binding.stride = key.baked.vertex_strides[binding.binding];
        }
        // A stride of 0 (one value for every vertex) is valid Vulkan; suspected of crashing the
        // PowerVR BXM-8-256 driver in vkCreateGraphicsPipelines. A per-instance binding with a real stride reads the same element for every
        // vertex of instance 0, which is what stride 0 means for the usual single-instance draw.
        // Opt-in with LUMEN_ZERO_STRIDE_AS_INSTANCE=1: the CUSA07399 crash turned out to be the
        // driver pipeline cache (LUMEN_DRIVER_PIPELINE_CACHE=0), not the stride.
        static const bool zero_stride_as_instance = [] {
            const char* value = std::getenv("LUMEN_ZERO_STRIDE_AS_INSTANCE");
            return value != nullptr && value[0] == '1';
        }();
        if (zero_stride_as_instance) {
            for (auto& binding : sdata.vertex_bindings) {
                const bool has_divisor = std::ranges::any_of(sdata.divisors, [&](const auto& d) {
                    return d.binding == binding.binding;
                });
                if (binding.stride != 0 || has_divisor) {
                    continue;
                }
                binding.inputRate = vk::VertexInputRate::eInstance;
                binding.stride = 16; // the widest vertex format; only element 0 is read
            }
        }
    }

    const vk::PipelineVertexInputDivisorStateCreateInfo divisor_state = {
        .vertexBindingDivisorCount = static_cast<u32>(sdata.divisors.size()),
        .pVertexBindingDivisors = sdata.divisors.data(),
    };

    const vk::PipelineVertexInputStateCreateInfo vertex_input_info = {
        .pNext = sdata.divisors.empty() ? nullptr : &divisor_state,
        .vertexBindingDescriptionCount = static_cast<u32>(sdata.vertex_bindings.size()),
        .pVertexBindingDescriptions = sdata.vertex_bindings.data(),
        .vertexAttributeDescriptionCount = static_cast<u32>(sdata.vertex_attributes.size()),
        .pVertexAttributeDescriptions = sdata.vertex_attributes.data(),
    };
    static const bool trace_vertex_formats = [] {
        const char* value = std::getenv("LUMEN_GEN4_TRACE_VERTEX_FORMATS");
        return value && std::string_view(value) == "1";
    }();
    if (trace_vertex_formats && vertex_info) {
        for (const auto& attribute : sdata.vertex_attributes) {
            LOG_INFO(Render_Vulkan, "Vertex input vs={:#x} location={} binding={} format={} ({})",
                     vertex_info->pgm_hash, attribute.location, attribute.binding,
                     u32(attribute.format), vk::to_string(attribute.format));
        }
    }

    const auto topology = key.lower_rect_quad ? vk::PrimitiveTopology::eTriangleList
                                             : LiverpoolToVK::PrimitiveType(key.prim_type);
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly = {
        .topology = topology,
        .primitiveRestartEnable = bake_eds2 && key.baked.primitive_restart_enable,
    };

    const bool is_rect_list = key.prim_type == AmdGpu::PrimitiveType::RectList;
    const bool is_quad_list = key.prim_type == AmdGpu::PrimitiveType::QuadList;
    const vk::PipelineTessellationStateCreateInfo tessellation_state = {
        .patchControlPoints = is_rect_list ? 3U : (is_quad_list ? 4U : key.patch_control_points),
    };

    vk::StructureChain raster_chain = {
        vk::PipelineRasterizationStateCreateInfo{
            .depthClampEnable = key.depth_clamp_enable &&
                                (!key.depth_clip_enable || instance.IsDepthClipEnableSupported()),
            .rasterizerDiscardEnable = bake_eds2 && key.baked.rasterizer_discard_enable,
            .polygonMode = LiverpoolToVK::PolygonMode(key.polygon_mode),
            .cullMode = bake_eds1 ? static_cast<vk::CullModeFlags>(key.baked.cull_mode)
                                  : vk::CullModeFlags{},
            .frontFace = bake_eds1 ? static_cast<vk::FrontFace>(key.baked.front_face)
                                   : vk::FrontFace::eCounterClockwise,
            .depthBiasEnable = bake_eds2 && key.baked.depth_bias_enable,
            .lineWidth = 1.0f,
        },
        vk::PipelineRasterizationProvokingVertexStateCreateInfoEXT{
            .provokingVertexMode = key.provoking_vtx_last == AmdGpu::ProvokingVtxLast::First
                                       ? vk::ProvokingVertexModeEXT::eFirstVertex
                                       : vk::ProvokingVertexModeEXT::eLastVertex,
        },
        vk::PipelineRasterizationDepthClipStateCreateInfoEXT{
            .depthClipEnable = key.depth_clip_enable,
        },
    };

    if (!instance.IsProvokingVertexSupported()) {
        raster_chain.unlink<vk::PipelineRasterizationProvokingVertexStateCreateInfoEXT>();
    }
    if (!instance.IsDepthClipEnableSupported()) {
        raster_chain.unlink<vk::PipelineRasterizationDepthClipStateCreateInfoEXT>();
    }

    if (!preloading) {
        const auto& fs_info = runtime_infos[u32(Shader::LogicalStage::Fragment)].fs_info;
        sdata.multisampling = {
            .rasterizationSamples = LiverpoolToVK::NumSamples(
                key.num_samples, instance.GetColorSampleCounts() & instance.GetDepthSampleCounts()),
            .sampleShadingEnable =
                fs_info.addr_flags.persp_sample_ena || fs_info.addr_flags.linear_sample_ena,
        };
    }

    const vk::PipelineViewportDepthClipControlCreateInfoEXT clip_control = {
        .negativeOneToOne = key.clip_space == AmdGpu::ClipSpace::MinusWToW,
    };

    // Without extended dynamic state the viewport and scissor counts are static: one each.
    const vk::PipelineViewportStateCreateInfo viewport_info = {
        .pNext = instance.IsDepthClipControlSupported() ? &clip_control : nullptr,
        .viewportCount = bake_eds1 ? 1U : 0U,
        .scissorCount = bake_eds1 ? 1U : 0U,
    };

    boost::container::static_vector<vk::DynamicState, 32> dynamic_states = {
        vk::DynamicState::eViewportWithCount,  vk::DynamicState::eScissorWithCount,
        vk::DynamicState::eBlendConstants,     vk::DynamicState::eDepthTestEnable,
        vk::DynamicState::eDepthWriteEnable,   vk::DynamicState::eDepthCompareOp,
        vk::DynamicState::eDepthBiasEnable,    vk::DynamicState::eDepthBias,
        vk::DynamicState::eStencilTestEnable,  vk::DynamicState::eStencilReference,
        vk::DynamicState::eStencilCompareMask, vk::DynamicState::eStencilWriteMask,
        vk::DynamicState::eStencilOp,          vk::DynamicState::eCullMode,
        vk::DynamicState::eFrontFace,          vk::DynamicState::eRasterizerDiscardEnable,
        vk::DynamicState::eLineWidth,          vk::DynamicState::ePrimitiveRestartEnable,
    };

    if (instance.IsDepthBoundsSupported()) {
        dynamic_states.push_back(vk::DynamicState::eDepthBoundsTestEnable);
        dynamic_states.push_back(vk::DynamicState::eDepthBounds);
    }
    if (instance.IsDynamicColorWriteMaskSupported()) {
        dynamic_states.push_back(vk::DynamicState::eColorWriteMaskEXT);
    }
    if (instance.IsVertexInputDynamicState()) {
        dynamic_states.push_back(vk::DynamicState::eVertexInputEXT);
    } else if (!sdata.vertex_bindings.empty()) {
        dynamic_states.push_back(vk::DynamicState::eVertexInputBindingStride);
    }
    if (bake_eds1 || bake_eds2) {
        // Mid-range tier: what the driver cannot set dynamically comes from the key instead.
        const auto is_baked = [bake_eds1, bake_eds2](vk::DynamicState state) {
            switch (state) {
            case vk::DynamicState::eDepthTestEnable:
            case vk::DynamicState::eDepthWriteEnable:
            case vk::DynamicState::eDepthCompareOp:
            case vk::DynamicState::eDepthBoundsTestEnable:
            case vk::DynamicState::eStencilTestEnable:
            case vk::DynamicState::eStencilOp:
            case vk::DynamicState::eCullMode:
            case vk::DynamicState::eFrontFace:
            case vk::DynamicState::eVertexInputBindingStride:
                return bake_eds1;
            case vk::DynamicState::eDepthBiasEnable:
            case vk::DynamicState::eRasterizerDiscardEnable:
            case vk::DynamicState::ePrimitiveRestartEnable:
                return bake_eds2;
            default:
                return false;
            }
        };
        dynamic_states.erase(std::remove_if(dynamic_states.begin(), dynamic_states.end(), is_baked),
                             dynamic_states.end());
        if (bake_eds1) {
            std::ranges::replace(dynamic_states, vk::DynamicState::eViewportWithCount,
                                 vk::DynamicState::eViewport);
            std::ranges::replace(dynamic_states, vk::DynamicState::eScissorWithCount,
                                 vk::DynamicState::eScissor);
        }
    }

    const vk::PipelineDynamicStateCreateInfo dynamic_info = {
        .dynamicStateCount = static_cast<u32>(dynamic_states.size()),
        .pDynamicStates = dynamic_states.data(),
    };

    boost::container::static_vector<vk::PipelineShaderStageCreateInfo, MaxShaderStages>
        shader_stages;
    // Generated modules are needed only until pipeline creation finishes.
    vk::UniqueShaderModule auxiliary_tcs;
    vk::UniqueShaderModule auxiliary_tes;
    auto stage = u32(Shader::LogicalStage::Vertex);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex,
            .module = modules[stage],
            .pName = "main",
        });
    }
    stage = u32(Shader::LogicalStage::Geometry);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eGeometry,
            .module = modules[stage],
            .pName = "main",
        });
    }
    stage = u32(Shader::LogicalStage::TessellationControl);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eTessellationControl,
            .module = modules[stage],
            .pName = "main",
        });
    } else if ((is_rect_list || is_quad_list) && !key.lower_rect_quad) {
        const auto type = is_quad_list ? AuxShaderType::QuadListTCS : AuxShaderType::RectListTCS;
        if (!preloading) {
            const auto& fs_info = runtime_infos[u32(Shader::LogicalStage::Fragment)].fs_info;
            const auto* fragment = infos[u32(Shader::LogicalStage::Fragment)];
            const u32 used_inputs = fragment ? fragment->active_fragment_input_mask : 0;
            sdata.tcs = Shader::Backend::SPIRV::EmitAuxilaryTessShader(
                type, fs_info, used_inputs, std::min(profile.supported_spirv, 0x00010500U));
        }
        auxiliary_tcs = vk::UniqueShaderModule{CompileSPV(sdata.tcs, device), {device}};
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eTessellationControl,
            .module = *auxiliary_tcs,
            .pName = "main",
        });
    }
    stage = u32(Shader::LogicalStage::TessellationEval);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eTessellationEvaluation,
            .module = modules[stage],
            .pName = "main",
        });
    } else if ((is_rect_list || is_quad_list) && !key.lower_rect_quad) {
        if (!preloading) {
            const auto& fs_info = runtime_infos[u32(Shader::LogicalStage::Fragment)].fs_info;
            const auto* fragment = infos[u32(Shader::LogicalStage::Fragment)];
            const u32 used_inputs = fragment ? fragment->active_fragment_input_mask : 0;
            sdata.tes = Shader::Backend::SPIRV::EmitAuxilaryTessShader(
                AuxShaderType::PassthroughTES, fs_info, used_inputs,
                std::min(profile.supported_spirv, 0x00010500U));
        }
        auxiliary_tes = vk::UniqueShaderModule{CompileSPV(sdata.tes, device), {device}};
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eTessellationEvaluation,
            .module = *auxiliary_tes,
            .pName = "main",
        });
    }
    stage = u32(Shader::LogicalStage::Fragment);
    if (infos[stage]) {
        shader_stages.emplace_back(vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment,
            .module = modules[stage],
            .pName = "main",
        });
    }

    const auto depth_format =
        instance.GetSupportedFormat(LiverpoolToVK::DepthFormat(key.z_format, key.stencil_format),
                                    vk::FormatFeatureFlagBits2::eDepthStencilAttachment);
    std::array<vk::Format, Shader::IR::NumRenderTargets> color_formats;
    for (s32 i = 0; i < key.num_color_attachments; ++i) {
        const auto& col_buf = key.color_buffers[i];
        const auto format = LiverpoolToVK::SurfaceFormat(col_buf.data_format, col_buf.num_format);
        const auto color_format =
            instance.GetSupportedFormat(format, vk::FormatFeatureFlagBits2::eColorAttachment);
        if (!instance.IsFormatSupported(color_format,
                                        vk::FormatFeatureFlagBits2::eColorAttachment)) {
            LOG_WARNING(Render_Vulkan,
                        "color buffer format {} does not support COLOR_ATTACHMENT_BIT",
                        vk::to_string(color_format));
        }
        color_formats[i] = color_format;
    }

    std::array<vk::SampleCountFlagBits, AmdGpu::NUM_COLOR_BUFFERS> color_samples;
    std::ranges::transform(key.color_samples, color_samples.begin(), [&instance](u8 num_samples) {
        return num_samples ? LiverpoolToVK::NumSamples(num_samples, instance.GetColorSampleCounts())
                           : vk::SampleCountFlagBits::e1;
    });
    const vk::AttachmentSampleCountInfoAMD mixed_samples = {
        .colorAttachmentCount = key.num_color_attachments,
        .pColorAttachmentSamples = color_samples.data(),
        .depthStencilAttachmentSamples =
            LiverpoolToVK::NumSamples(key.depth_samples, instance.GetDepthSampleCounts()),
    };

    const vk::PipelineRenderingCreateInfo pipeline_rendering_ci = {
        .pNext = instance.IsMixedDepthSamplesSupported() ? &mixed_samples : nullptr,
        .colorAttachmentCount = key.num_color_attachments,
        .pColorAttachmentFormats = color_formats.data(),
        .depthAttachmentFormat = key.z_format != AmdGpu::DepthBuffer::ZFormat::Invalid
                                     ? depth_format
                                     : vk::Format::eUndefined,
        .stencilAttachmentFormat = key.stencil_format != AmdGpu::DepthBuffer::StencilFormat::Invalid
                                       ? depth_format
                                       : vk::Format::eUndefined,
    };

    // Mid-range tier: without dynamic rendering the pipeline is created against a render pass
    // compatible with the one the scheduler opens for these attachments (same formats and
    // sample counts, trailing unused colour slots dropped on both sides). The formats derived
    // from the key are a prediction: the pass uses the formats of the bound views, which the
    // texture cache may resolve differently (for example a depth image that also carries a
    // stencil aspect the key leaves out, or a different fallback for an unsupported format).
    // The rasterizer checks every draw against GetRenderPassFormats() and, on a mismatch,
    // creates a variant of this pipeline with `render_pass_override` set to the actual formats.
    vk::RenderPass render_pass{};
    u32 num_blend_attachments = key.num_color_attachments;
    if (auto* const render_passes = instance.RenderPasses()) {
        RenderPassFormats formats{};
        if (render_pass_override) {
            formats = *render_pass_override;
        } else {
            formats.num_colors = std::min<u32>(key.num_color_attachments, formats.colors.size());
            for (u32 i = 0; i < formats.num_colors; ++i) {
                formats.colors[i] = color_formats[i];
                formats.color_samples[i] = color_samples[i];
            }
            const bool has_depth_stencil =
                pipeline_rendering_ci.depthAttachmentFormat != vk::Format::eUndefined ||
                pipeline_rendering_ci.stencilAttachmentFormat != vk::Format::eUndefined;
            formats.depth = has_depth_stencil ? depth_format : vk::Format::eUndefined;
            formats.depth_samples = mixed_samples.depthStencilAttachmentSamples;
        }
        render_pass_formats = RenderPassCache::Canonical(formats);
        // The blend state covers exactly the subpass's colour attachments. Slots past the key's
        // colour count (possible only with an override) keep the default state: no blending,
        // empty write mask.
        num_blend_attachments = render_pass_formats.num_colors;
        render_pass = render_passes->GetCompatible(render_pass_formats);
    }

    std::array<vk::PipelineColorBlendAttachmentState, AmdGpu::NUM_COLOR_BUFFERS> attachments;
    for (u32 i = 0; i < key.num_color_attachments; i++) {
        const auto& control = key.blend_controls[i];

        const auto src_color = LiverpoolToVK::BlendFactor(control.color_src_factor);
        const auto dst_color = LiverpoolToVK::BlendFactor(control.color_dst_factor);
        const auto color_blend = LiverpoolToVK::BlendOp(control.color_func);

        const auto src_alpha = control.separate_alpha_blend
                                   ? LiverpoolToVK::BlendFactor(control.alpha_src_factor)
                                   : src_color;
        const auto dst_alpha = control.separate_alpha_blend
                                   ? LiverpoolToVK::BlendFactor(control.alpha_dst_factor)
                                   : dst_color;
        const auto alpha_blend =
            control.separate_alpha_blend ? LiverpoolToVK::BlendOp(control.alpha_func) : color_blend;

        const auto color_scaled_min_max =
            (color_blend == vk::BlendOp::eMin || color_blend == vk::BlendOp::eMax) &&
            (src_color != vk::BlendFactor::eOne || dst_color != vk::BlendFactor::eOne);
        const auto alpha_scaled_min_max =
            (alpha_blend == vk::BlendOp::eMin || alpha_blend == vk::BlendOp::eMax) &&
            (src_alpha != vk::BlendFactor::eOne || dst_alpha != vk::BlendFactor::eOne);
        if (color_scaled_min_max || alpha_scaled_min_max) {
            LOG_WARNING(
                Render_Vulkan,
                "Unimplemented use of min/max blend op with blend factor not equal to one.");
        }

        attachments[i] = vk::PipelineColorBlendAttachmentState{
            .blendEnable = control.enable,
            .srcColorBlendFactor = src_color,
            .dstColorBlendFactor = dst_color,
            .colorBlendOp = color_blend,
            .srcAlphaBlendFactor = src_alpha,
            .dstAlphaBlendFactor = dst_alpha,
            .alphaBlendOp = alpha_blend,
            .colorWriteMask =
                instance.IsDynamicColorWriteMaskSupported()
                    ? vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
                    : key.write_masks[i],
        };

        // On GCN GPU there is an additional mask which allows to control color components exported
        // from a pixel shader. A situation possible, when the game may mask out the alpha channel,
        // while it is still need to be used in blending ops. For such cases, HW will default alpha
        // to 1 and perform the blending, while shader normally outputs 0 in the last component.
        // Unfortunatelly, Vulkan doesn't provide any control on blend inputs, so below we detecting
        // such cases and override alpha value in order to emulate HW behaviour.
        const auto has_alpha_masked_out =
            (key.cb_shader_mask.GetMask(i) & AmdGpu::ColorBufferMask::ComponentA) == 0;
        const auto has_src_alpha_in_src_blend = src_color == vk::BlendFactor::eSrcAlpha ||
                                                src_color == vk::BlendFactor::eOneMinusSrcAlpha;
        const auto has_src_alpha_in_dst_blend = dst_color == vk::BlendFactor::eSrcAlpha ||
                                                dst_color == vk::BlendFactor::eOneMinusSrcAlpha;
        if (has_alpha_masked_out && has_src_alpha_in_src_blend) {
            attachments[i].srcColorBlendFactor = src_color == vk::BlendFactor::eSrcAlpha
                                                     ? vk::BlendFactor::eOne
                                                     : vk::BlendFactor::eZero; // 1-A
        }
        if (has_alpha_masked_out && has_src_alpha_in_dst_blend) {
            attachments[i].dstColorBlendFactor = dst_color == vk::BlendFactor::eSrcAlpha
                                                     ? vk::BlendFactor::eOne
                                                     : vk::BlendFactor::eZero; // 1-A
        }
    }

    const vk::PipelineColorBlendStateCreateInfo color_blending = {
        .logicOpEnable =
            instance.IsLogicOpSupported() && key.logic_op != AmdGpu::ColorControl::LogicOp::Copy,
        .logicOp = LiverpoolToVK::LogicOp(key.logic_op),
        .attachmentCount = num_blend_attachments,
        .pAttachments = attachments.data(),
        .blendConstants = std::array{1.0f, 1.0f, 1.0f, 1.0f},
    };

    // Required by spec unless VK_EXT_extended_dynamic_state3 is supported.
    // In practice, we use dynamic state for all of it, except on the mid-range tier without
    // extended dynamic state, where the tests and stencil operations come from the key.
    const vk::PipelineDepthStencilStateCreateInfo depth_stencil_info =
        bake_eds1 ? BakedDepthStencilState(key.baked) : vk::PipelineDepthStencilStateCreateInfo{};
    const bool needs_depth_stencil_info =
        bake_eds1 || !instance.IsExtendedDynamicState3Supported();

    const vk::GraphicsPipelineCreateInfo pipeline_info = {
        .pNext = render_pass ? nullptr : &pipeline_rendering_ci,
        .stageCount = static_cast<u32>(shader_stages.size()),
        .pStages = shader_stages.data(),
        .pVertexInputState = !instance.IsVertexInputDynamicState() ? &vertex_input_info : nullptr,
        .pInputAssemblyState = &input_assembly,
        .pTessellationState = key.lower_rect_quad ? nullptr : &tessellation_state,
        .pViewportState = &viewport_info,
        .pRasterizationState = &raster_chain.get(),
        .pMultisampleState = &sdata.multisampling,
        .pDepthStencilState = needs_depth_stencil_info ? &depth_stencil_info : nullptr,
        .pColorBlendState = &color_blending,
        .pDynamicState = &dynamic_info,
        .layout = *pipeline_layout,
        .renderPass = render_pass,
        .subpass = 0,
    };

#ifdef __ANDROID__
    // LUMEN_TRACE_PIPELINES=1: name each pipeline straight to logcat (not through the async
    // logger) before the driver sees it, so a crash inside the driver still names its shaders.
    static const bool trace_pipelines = [] {
        const char* value = std::getenv("LUMEN_TRACE_PIPELINES");
        return value != nullptr && value[0] == '1';
    }();
    if (trace_pipelines) {
        __android_log_print(ANDROID_LOG_WARN, "LumenPipe", "create %s stages=%u rp=%d",
                            debug_str.c_str(), static_cast<u32>(shader_stages.size()),
                            render_pass ? 1 : 0);
        for (const auto& attribute : sdata.vertex_attributes) {
            __android_log_print(ANDROID_LOG_WARN, "LumenPipe", "  attr loc=%u bind=%u off=%u %s",
                                attribute.location, attribute.binding, attribute.offset,
                                vk::to_string(attribute.format).c_str());
        }
        for (const auto& binding : sdata.vertex_bindings) {
            __android_log_print(ANDROID_LOG_WARN, "LumenPipe", "  bind %u stride=%u rate=%u",
                                binding.binding, binding.stride, u32(binding.inputRate));
        }
        __android_log_print(ANDROID_LOG_WARN, "LumenPipe", "  topology=%u divisors=%zu",
                            u32(topology), sdata.divisors.size());
    }
#endif
    auto [pipeline_result, pipe] =
        GuardedCompile([&] {
            // LUMEN_DRIVER_PIPELINE_CACHE=0: create without the driver's pipeline cache.
            static const bool use_cache = [] {
                const char* value = std::getenv("LUMEN_DRIVER_PIPELINE_CACHE");
                return value == nullptr || value[0] != '0';
            }();
            return device.createGraphicsPipelineUnique(use_cache ? pipeline_cache
                                                                 : vk::PipelineCache{},
                                                       pipeline_info);
        });
    ASSERT_MSG(pipeline_result == vk::Result::eSuccess, "Failed to create graphics pipeline: {}",
               vk::to_string(pipeline_result));
    pipeline = std::move(pipe);
    SetObjectName(device, *pipeline, "Graphics Pipeline {}", debug_str);
}

GraphicsPipeline::~GraphicsPipeline() = default;

template <typename Attribute, typename Binding>
void GraphicsPipeline::GetVertexInputs(
    VertexInputs<Attribute>& attributes, VertexInputs<Binding>& bindings,
    VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors,
    VertexInputs<AmdGpu::Buffer>& guest_buffers, u32 step_rate_0, u32 step_rate_1) const {
    using InstanceIdType = Shader::Gcn::VertexAttribute::InstanceIdType;
    if (!fetch_shader || fetch_shader->attributes.empty()) {
        return;
    }
    const auto& vs_info = GetStage(Shader::LogicalStage::Vertex);
    for (const auto& attrib : fetch_shader->attributes) {
        ASSERT(attrib.semantic < Shader::IR::NumParams);
        if ((vertex_input_mask & (u32{1} << attrib.semantic)) == 0) {
            continue;
        }
        const auto binding = static_cast<u32>(guest_buffers.size());
        const auto step_rate = attrib.GetStepRate();
        const auto buffer = attrib.GetSharp(vs_info);
        attributes.push_back(Attribute{
            .location = attrib.semantic,
            .binding = binding,
            .format = LiverpoolToVK::SurfaceFormat(buffer.GetDataFmt(), buffer.GetNumberFmt()),
            .offset = 0,
        });
        bindings.push_back(Binding{
            .binding = binding,
            .stride = buffer.GetStride(),
            .inputRate = step_rate == InstanceIdType::None ? vk::VertexInputRate::eVertex
                                                           : vk::VertexInputRate::eInstance,
        });
        // When VK_EXT_vertex_attribute_divisor is unsupported (e.g. Mali/Immortalis),
        // leave the default divisor=1 (per-vertex); instanced attributes degrade but the
        // binding/guest buffer are still recorded below.
        if (instance.IsVertexAttributeDivisorSupported()) {
            const u32 divisor =
                step_rate == InstanceIdType::OverStepRate0
                    ? step_rate_0
                    : (step_rate == InstanceIdType::OverStepRate1 ? step_rate_1 : 1);
            if constexpr (std::is_same_v<Binding, vk::VertexInputBindingDescription2EXT>) {
                bindings.back().divisor = divisor;
            } else if (step_rate != InstanceIdType::None) {
                divisors.push_back(vk::VertexInputBindingDivisorDescriptionEXT{
                    .binding = binding,
                    .divisor = divisor,
                });
            }
        }
        guest_buffers.emplace_back(buffer);
    }
}

// Declare templated GetVertexInputs for necessary types.
template void GraphicsPipeline::GetVertexInputs(
    VertexInputs<vk::VertexInputAttributeDescription>& attributes,
    VertexInputs<vk::VertexInputBindingDescription>& bindings,
    VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors,
    VertexInputs<AmdGpu::Buffer>& guest_buffers, u32 step_rate_0, u32 step_rate_1) const;
template void GraphicsPipeline::GetVertexInputs(
    VertexInputs<vk::VertexInputAttributeDescription2EXT>& attributes,
    VertexInputs<vk::VertexInputBindingDescription2EXT>& bindings,
    VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors,
    VertexInputs<AmdGpu::Buffer>& guest_buffers, u32 step_rate_0, u32 step_rate_1) const;

void GraphicsPipeline::BuildDescSetLayout(bool preloading) {
    boost::container::small_vector<vk::DescriptorSetLayoutBinding, 32> bindings;
    u32 binding{};

    for (const auto* stage : stages) {
        if (!stage) {
            continue;
        }
        const auto stage_bit = LogicalStageToStageBit[u32(stage->l_stage)];
        for (const auto& buffer : stage->buffers) {
            const auto sharp =
                preloading ? AmdGpu::Buffer{}
                           : buffer.GetSharp(*stage); // See for the comment in compute PL creation
            bindings.push_back({
                .binding = binding++,
                .descriptorType = buffer.IsStorage(sharp) ? vk::DescriptorType::eStorageBuffer
                                                          : vk::DescriptorType::eUniformBuffer,
                .descriptorCount = 1,
                .stageFlags = stage_bit,
            });
        }
        for (const auto& image : stage->images) {
            const u32 num_bindings = image.NumBindings(*stage);
            bindings.push_back({
                .binding = binding,
                .descriptorType = image.is_written ? vk::DescriptorType::eStorageImage
                                                   : vk::DescriptorType::eSampledImage,
                .descriptorCount = num_bindings,
                .stageFlags = stage_bit,
            });
            binding += num_bindings;
        }
        for (const auto& sampler : stage->samplers) {
            bindings.push_back({
                .binding = binding++,
                .descriptorType = vk::DescriptorType::eSampler,
                .descriptorCount = 1,
                .stageFlags = stage_bit,
            });
        }
    }
    uses_push_descriptors =
        instance.IsPushDescriptorSupported() && binding < instance.MaxPushDescriptors();
    const auto flags = uses_push_descriptors
                           ? vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR
                           : vk::DescriptorSetLayoutCreateFlagBits{};
    const vk::DescriptorSetLayoutCreateInfo desc_layout_ci = {
        .flags = flags,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    };
    auto [layout_result, layout] =
        instance.GetDevice().createDescriptorSetLayoutUnique(desc_layout_ci);
    ASSERT_MSG(layout_result == vk::Result::eSuccess,
               "Failed to create graphics descriptor set layout: {}", vk::to_string(layout_result));
    desc_layout = std::move(layout);
}

} // namespace Vulkan
