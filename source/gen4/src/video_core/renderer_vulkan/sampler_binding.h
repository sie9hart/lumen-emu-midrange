// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <bit>
#include <span>
#include <utility>
#include "common/logging/log.h"
#include "shader_recompiler/info.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"

namespace Vulkan {

using ResolvedSamplers = boost::container::small_vector<vk::Sampler, Shader::NUM_SAMPLERS>;

inline bool UsesLinearFilter(const AmdGpu::Sampler& sharp) {
    return sharp.xy_mag_filter.Value() != AmdGpu::Filter::Point ||
           sharp.xy_min_filter.Value() != AmdGpu::Filter::Point ||
           sharp.mip_filter.Value() == AmdGpu::MipFilter::Linear;
}

inline void ForcePointFilter(AmdGpu::Sampler& sharp) {
    sharp.xy_mag_filter.Assign(AmdGpu::Filter::Point);
    sharp.xy_min_filter.Assign(AmdGpu::Filter::Point);
    if (sharp.mip_filter.Value() == AmdGpu::MipFilter::Linear) {
        sharp.mip_filter.Assign(AmdGpu::MipFilter::Point);
    }
}

// Resolve current shader data once, before buffer writes or image transitions are recorded.
// Empty handles reserve the shader's original binding number for an unused declaration.
// A linear (or anisotropic) read of an image whose format lacks SAMPLED_IMAGE_FILTER_LINEAR is
// undefined (some devices lack it for every depth format and R32_SFLOAT), so a sampler that
// reads such an image, as `is_filterable` reports it, point-samples.
template <typename GetSampler, typename IsFilterable>
bool ResolveSamplerBindings(std::span<const Shader::Info* const> stages, ResolvedSamplers& handles,
                            GetSampler&& get_sampler, IsFilterable&& is_filterable) {
    handles.clear();
    for (const auto* stage : stages) {
        if (!stage) {
            continue;
        }
        const auto reads_unfilterable = [&](size_t slot) {
            if (slot >= stage->sampler_images.size()) {
                return false;
            }
            for (u64 mask = stage->sampler_images[slot]; mask != 0; mask &= mask - 1) {
                const auto index = static_cast<size_t>(std::countr_zero(mask));
                if (index >= stage->images.size()) {
                    break;
                }
                const auto& image = stage->images[index];
                if (!is_filterable(image, image.GetSharp(*stage))) {
                    return true;
                }
            }
            return false;
        };
        for (size_t slot = 0; slot < stage->samplers.size(); ++slot) {
            if (!stage->IsSamplerUsed(slot)) {
                handles.emplace_back();
                continue;
            }
            const auto& resource = stage->samplers[slot];
            auto sharp = resource.GetSharp(*stage);
            // Depth comparison may filter linearly whether the bit is present or not.
            if (!resource.is_compare && UsesLinearFilter(sharp) && reads_unfilterable(slot)) {
                ForcePointFilter(sharp);
            }
            const auto mip_mode = LiverpoolToVK::MipFilter(sharp.mip_filter);
            const auto handle = mip_mode ? get_sampler(sharp, resource.is_compare, *mip_mode)
                                         : vk::Sampler{};
            if (!handle) {
                static std::atomic_flag reported_mip{};
                static std::atomic_flag reported_color{};
                auto& reported = mip_mode ? reported_color : reported_mip;
                if (!reported.test_and_set(std::memory_order_relaxed)) {
                    const char* reason = mip_mode ? "unreadable sampler border color"
                                                  : "unsupported sampler mip filter";
                    LOG_WARNING(Render_Vulkan,
                                "Skipping GPU command with {}: "
                                "stage={} shader={:#x} slot={} raw0={:#018x} raw1={:#018x}",
                                reason, stage->stage, stage->pgm_hash, slot, sharp.raw0, sharp.raw1);
                }
                handles.clear();
                return false;
            }
            handles.push_back(handle);
        }
    }
    return true;
}

template <typename GetSampler>
bool ResolveSamplerBindings(std::span<const Shader::Info* const> stages, ResolvedSamplers& handles,
                            GetSampler&& get_sampler) {
    return ResolveSamplerBindings(stages, handles, std::forward<GetSampler>(get_sampler),
                                  [](const auto&, const auto&) { return true; });
}

} // namespace Vulkan
