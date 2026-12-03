// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/renderer_vulkan/vk_gpu_timing.h"
#include <algorithm>
#include <string>
#include <vector>
#include <boost/container/small_vector.hpp>
#include <fmt/format.h>

#include "common/alignment.h"
#include "common/assert.h"
#include "common/logging/log.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/bc_decoder.h"
#include "video_core/texture_cache/bc_formats.h"
#include "video_core/texture_cache/image.h"

#include "video_core/host_shaders/bc_decode_bc6_glsl.h"
#include "video_core/host_shaders/bc_decode_bc6_modes_glsl.h"
#include "video_core/host_shaders/bc_decode_bc7_glsl.h"
#include "video_core/host_shaders/bc_decode_comp.h"

namespace VideoCore {

namespace {

struct VariantInfo {
    u32 mode;
    u32 is_signed;
    const char* out_fmt; ///< storage format qualifier, matches BcFormats::StorageFormat
};

// Indexed by BcDecoder::Variant.
constexpr std::array<VariantInfo, 10> VariantInfos{{
    {1, 0, "rgba8"},
    {2, 0, "rgba8"},
    {3, 0, "rgba8"},
    {4, 0, "r8"},
    {4, 1, "r8_snorm"},
    {5, 0, "rg8"},
    {5, 1, "rg8_snorm"},
    {6, 0, "rgba16f"},
    {6, 1, "rgba16f"},
    {7, 0, "rgba8"},
}};

/// Storage formats that need shaderStorageImageExtendedFormats.
constexpr bool IsExtendedStorageFormat(vk::Format format) {
    return format == vk::Format::eR8Unorm || format == vk::Format::eR8Snorm ||
           format == vk::Format::eR8G8Unorm || format == vk::Format::eR8G8Snorm;
}

} // Anonymous namespace

BcDecoder::BcDecoder(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_)
    : instance{instance_}, scheduler{scheduler_},
      uses_push_descriptors{instance.IsPushDescriptorSupported()},
      extended_storage_formats{
          instance.GetPhysicalDevice().getFeatures().shaderStorageImageExtendedFormats == VK_TRUE},
      desc_heap{instance, scheduler.GetMasterSemaphore(), pool_sizes, 64} {
    const auto device = instance.GetDevice();
    const std::array<vk::DescriptorSetLayoutBinding, 2> bindings = {{
        {
            .binding = 0,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
        {
            .binding = 1,
            .descriptorType = vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
    }};
    const vk::DescriptorSetLayoutCreateInfo desc_layout_ci = {
        .flags = uses_push_descriptors ? vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR
                                       : vk::DescriptorSetLayoutCreateFlags{},
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    };
    auto desc_layout_result = device.createDescriptorSetLayoutUnique(desc_layout_ci);
    ASSERT_MSG(desc_layout_result.result == vk::Result::eSuccess,
               "BC decoder: descriptor set layout: {}", vk::to_string(desc_layout_result.result));
    desc_layout = std::move(desc_layout_result.value);

    const vk::PushConstantRange push_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset = 0,
        .size = sizeof(Params),
    };
    const vk::DescriptorSetLayout set_layout = *desc_layout;
    const vk::PipelineLayoutCreateInfo layout_info = {
        .setLayoutCount = 1U,
        .pSetLayouts = &set_layout,
        .pushConstantRangeCount = 1U,
        .pPushConstantRanges = &push_range,
    };
    auto [layout_result, layout] = device.createPipelineLayoutUnique(layout_info);
    ASSERT_MSG(layout_result == vk::Result::eSuccess, "BC decoder: pipeline layout: {}",
               vk::to_string(layout_result));
    pl_layout = std::move(layout);

    LOG_WARNING(Render_Vulkan,
                "BC decoder active: BCn textures are decoded on the GPU into uncompressed "
                "images (push descriptors {}, extended storage formats {})",
                uses_push_descriptors, extended_storage_formats);
}

BcDecoder::~BcDecoder() = default;

BcDecoder::Variant BcDecoder::VariantOf(vk::Format format) {
    using namespace BcFormats;
    switch (KindOf(format)) {
    case Kind::Bc1:
        return Bc1;
    case Kind::Bc2:
        return Bc2;
    case Kind::Bc3:
        return Bc3;
    case Kind::Bc4Unorm:
        return Bc4;
    case Kind::Bc4Snorm:
        return Bc4s;
    case Kind::Bc5Unorm:
        return Bc5;
    case Kind::Bc5Snorm:
        return Bc5s;
    case Kind::Bc6H:
        return IsSigned(format) ? Bc6s : Bc6;
    case Kind::Bc7:
        return Bc7;
    default:
        UNREACHABLE_MSG("BC decoder: {} is not a BCn format", vk::to_string(format));
    }
}

vk::Pipeline BcDecoder::GetPipeline(Variant variant, bool is_3d) {
    const u32 slot = (is_3d ? NumVariants : 0) + variant;
    if (pipelines[slot]) {
        return *pipelines[slot];
    }
    if (pipeline_failed[slot]) {
        return VK_NULL_HANDLE;
    }
    const VariantInfo& info = VariantInfos[variant];
    std::vector<std::string> defines = {
        fmt::format("BC_MODE={}", info.mode),
        fmt::format("IS_SIGNED={}", info.is_signed),
        fmt::format("IS_3D={}", is_3d ? 1 : 0),
        fmt::format("OUT_FMT={}", info.out_fmt),
    };
    // The decoder is split into pieces that each stay below compiler string-literal limits.
    std::string source{HostShaders::BC_DECODE_COMP};
    if (info.mode == 7) {
        source.append(HostShaders::BC_DECODE_BC7_GLSL);
    } else if (info.mode == 6) {
        source.append(HostShaders::BC_DECODE_BC6_GLSL);
        source.append(HostShaders::BC_DECODE_BC6_MODES_GLSL);
    }

    const auto device = instance.GetDevice();
    const auto module =
        Vulkan::Compile(source, vk::ShaderStageFlagBits::eCompute, device, std::move(defines));
    if (!module) {
        LOG_ERROR(Render_Vulkan, "BC decoder: shader for BC{} ({}) failed to compile", info.mode,
                  is_3d ? "3D" : "2D");
        pipeline_failed[slot] = true;
        return VK_NULL_HANDLE;
    }
    Vulkan::SetObjectName(device, module, "bc_decode BC{} {} {}", info.mode, info.out_fmt,
                          is_3d ? "3d" : "2d");
    const vk::PipelineShaderStageCreateInfo shader_ci = {
        .stage = vk::ShaderStageFlagBits::eCompute,
        .module = module,
        .pName = "main",
    };
    const vk::ComputePipelineCreateInfo compute_pipeline_ci = {
        .stage = shader_ci,
        .layout = *pl_layout,
    };
    auto [result, pipeline] =
        device.createComputePipelineUnique(VK_NULL_HANDLE, compute_pipeline_ci);
    device.destroyShaderModule(module);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "BC decoder: pipeline creation failed for BC{}: {}", info.mode,
                  vk::to_string(result));
        pipeline_failed[slot] = true;
        return VK_NULL_HANDLE;
    }
    pipelines[slot] = std::move(pipeline);
    return *pipelines[slot];
}

void BcDecoder::Decode(Image& image, vk::Buffer src, std::span<const vk::BufferImageCopy> copies) {
    Vulkan::GpuTiming::NoteTag("work", "bc_decode");
    using namespace BcFormats;
    const vk::Format format = image.info.pixel_format;
    const u32 block_bytes = BlockBytes(format);
    ASSERT_MSG(block_bytes != 0, "BC decoder: {} is not a BCn format", vk::to_string(format));
    // The image is consumed as decoded even when decoding is impossible below, so a failure is
    // reported once instead of on every bind.
    image.flags &= ~ImageFlagBits::Dirty;

    image.SetBackingSamples(image.info.num_samples, false);
    const vk::ImageType image_type = image.backing->image.image_ci.imageType;
    const vk::Format view_format = StorageFormat(format);
    const bool storage_ok =
        instance.IsFormatSupported(view_format, vk::FormatFeatureFlagBits2::eStorageImage) &&
        (!IsExtendedStorageFormat(view_format) || extended_storage_formats);
    const bool is_3d = image_type == vk::ImageType::e3D;
    const Variant variant = VariantOf(format);
    const vk::Pipeline pipeline =
        storage_ok && image_type != vk::ImageType::e1D ? GetPipeline(variant, is_3d)
                                                       : vk::Pipeline{};
    if (!pipeline) {
        if (!unsupported_warned) {
            unsupported_warned = true;
            LOG_ERROR(Render_Vulkan,
                      "BC decoder: cannot decode {} {}x{} (storage view {} supported {}, image "
                      "type {}); the texture stays undefined",
                      vk::to_string(format), image.info.size.width, image.info.size.height,
                      vk::to_string(view_format), storage_ok, vk::to_string(image_type));
        }
        return;
    }
    if (!(variants_logged & (1u << variant))) {
        variants_logged |= 1u << variant;
        LOG_WARNING(Render_Vulkan, "BC decoder: first {} image {}x{}x{} ({} mips, {} layers, {})",
                    vk::to_string(format), image.info.size.width, image.info.size.height,
                    image.info.size.depth, image.info.resources.levels,
                    image.info.resources.layers, is_3d ? "3D" : "2D");
    }

    const u64 storage_align = std::max<u64>(instance.StorageMinAlignment(), 4);
    struct Job {
        Params params;
        u64 src_begin;
        u64 src_size;
        u32 groups_x, groups_y, groups_z;
        u32 mip, base_layer, layers;
    };
    boost::container::small_vector<Job, 14> jobs;
    u64 range_begin = ~u64{0};
    u64 range_end = 0;
    for (const auto& copy : copies) {
        if (copy.bufferOffset % 4 != 0) {
            LOG_ERROR(Render_Vulkan, "BC decoder: block data offset {:#x} is not 4-aligned",
                      copy.bufferOffset);
            continue;
        }
        const u32 width = copy.imageExtent.width;
        const u32 height = copy.imageExtent.height;
        const u32 pitch_texels = copy.bufferRowLength ? copy.bufferRowLength : width;
        const u32 rows_texels = copy.bufferImageHeight ? copy.bufferImageHeight : height;
        const u32 pitch_blocks = (pitch_texels + 3) / 4;
        const u32 rows_blocks = (rows_texels + 3) / 4;
        const u32 slices = is_3d ? copy.imageExtent.depth : copy.imageSubresource.layerCount;
        if (width == 0 || height == 0 || slices == 0) {
            continue;
        }
        const u64 src_begin = Common::AlignDown(copy.bufferOffset, storage_align);
        const u64 src_size = (copy.bufferOffset - src_begin) +
                             u64(pitch_blocks) * rows_blocks * slices * block_bytes;
        range_begin = std::min(range_begin, src_begin);
        range_end = std::max(range_end, src_begin + src_size);
        jobs.push_back(Job{
            .params =
                Params{
                    .src_offset = static_cast<u32>((copy.bufferOffset - src_begin) / 4),
                    .pitch_blocks = pitch_blocks,
                    .slice_blocks = pitch_blocks * rows_blocks,
                    .width_blocks = (width + 3) / 4,
                    .height_blocks = (height + 3) / 4,
                    .width = width,
                    .height = height,
                    .slice_base = is_3d ? static_cast<u32>(copy.imageOffset.z) : 0u,
                },
            .src_begin = src_begin,
            .src_size = src_size,
            .groups_x = ((width + 3) / 4 + 7) / 8,
            .groups_y = ((height + 3) / 4 + 7) / 8,
            .groups_z = slices,
            .mip = copy.imageSubresource.mipLevel,
            .base_layer = is_3d ? 0u : copy.imageSubresource.baseArrayLayer,
            .layers = is_3d ? 1u : copy.imageSubresource.layerCount,
        });
    }
    if (jobs.empty()) {
        return;
    }

    scheduler.EndRendering();
    const auto device = instance.GetDevice();
    const auto cmdbuf = scheduler.CommandBuffer();
    const vk::BufferMemoryBarrier2 pre_barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
        .buffer = src,
        .offset = range_begin,
        .size = range_end - range_begin,
    };
    const auto image_barriers =
        image.GetBarriers(vk::ImageLayout::eGeneral, vk::AccessFlagBits2::eShaderWrite,
                          vk::PipelineStageFlagBits2::eComputeShader, {});
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &pre_barrier,
        .imageMemoryBarrierCount = static_cast<u32>(image_barriers.size()),
        .pImageMemoryBarriers = image_barriers.data(),
    });
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);

    for (const auto& job : jobs) {
        const vk::ImageViewUsageCreateInfo usage_ci{
            .usage = vk::ImageUsageFlagBits::eStorage,
        };
        const vk::ImageViewCreateInfo view_ci{
            .pNext = &usage_ci,
            .image = image.GetImage(),
            .viewType = is_3d ? vk::ImageViewType::e3D : vk::ImageViewType::e2DArray,
            .format = view_format,
            .subresourceRange{
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .baseMipLevel = job.mip,
                .levelCount = 1,
                .baseArrayLayer = job.base_layer,
                .layerCount = job.layers,
            },
        };
        const auto view_result = device.createImageView(view_ci);
        if (view_result.result != vk::Result::eSuccess) {
            LOG_ERROR(Render_Vulkan, "BC decoder: storage view of {} mip {}: {}",
                      vk::to_string(format), job.mip, vk::to_string(view_result.result));
            continue;
        }
        const vk::ImageView view = view_result.value;
        const vk::DescriptorBufferInfo buffer_info{
            .buffer = src,
            .offset = job.src_begin,
            .range = job.src_size,
        };
        const vk::DescriptorImageInfo image_info{
            .imageView = view,
            .imageLayout = vk::ImageLayout::eGeneral,
        };
        std::array<vk::WriteDescriptorSet, 2> writes{{
            {
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo = &buffer_info,
            },
            {
                .dstBinding = 1,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eStorageImage,
                .pImageInfo = &image_info,
            },
        }};
        if (uses_push_descriptors) {
            cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *pl_layout, 0, writes);
        } else {
            const auto descriptor = desc_heap.Commit(*desc_layout);
            for (auto& write : writes) {
                write.dstSet = descriptor;
            }
            device.updateDescriptorSets(writes, {});
            cmdbuf.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pl_layout, 0, descriptor,
                                      {});
        }
        cmdbuf.pushConstants(*pl_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(Params),
                             &job.params);
        cmdbuf.dispatch(job.groups_x, job.groups_y, job.groups_z);
        scheduler.DeferOperation([device, view] { device.destroyImageView(view); });
    }

    // Later writers of the source wait for the decode reads.
    const vk::BufferMemoryBarrier2 post_barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .srcAccessMask = vk::AccessFlagBits2::eShaderRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .buffer = src,
        .offset = range_begin,
        .size = range_end - range_begin,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &post_barrier,
    });
    image.Transit(vk::ImageLayout::eGeneral,
                  vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead, {});
}

u64 BcDecoder::ScratchSize(const Image& dst, const Image& src) {
    const u32 levels = std::min(dst.info.resources.levels, src.info.resources.levels);
    const u32 layers = std::min(dst.info.resources.layers, src.info.resources.layers);
    const u32 texel_bytes = src.info.num_bits / 8;
    u64 size = 0;
    for (u32 mip = 0; mip < levels; ++mip) {
        const u32 width = std::max(src.info.size.width >> mip, 1u);
        const u32 height = std::max(src.info.size.height >> mip, 1u);
        const u32 depth =
            src.info.props.is_volume ? std::max(src.info.size.depth >> mip, 1u) : 1u;
        size = Common::AlignUp(size, 256) + u64(width) * height * depth * layers * texel_bytes;
    }
    return size;
}

Buffer& BcDecoder::GetScratch(u64 size) {
    if (!scratch || scratch->SizeBytes() < size) {
        auto replacement = std::make_unique<Buffer>(
            instance, scheduler, MemoryUsage::DeviceLocal, 0,
            vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eStorageBuffer,
            Common::AlignUp(size, 1_MB));
        if (scratch) {
            scheduler.DeferOperation([old = std::move(scratch)] {});
        }
        scratch = std::move(replacement);
    }
    return *scratch;
}

void BcDecoder::DecodeFromImage(Image& dst, Image& src) {
    Vulkan::GpuTiming::NoteTag("work", "bc_from_image");
    const u32 block_bytes = BcFormats::BlockBytes(dst.info.pixel_format);
    if (src.info.num_bits != block_bytes * 8 || src.info.num_samples != 1 ||
        src.info.props.is_depth || src.info.props.is_volume != dst.info.props.is_volume) {
        LOG_WARNING(Render_Vulkan,
                    "BC decoder: cannot take {} blocks from a {} image ({} bits per texel)",
                    vk::to_string(dst.info.pixel_format), vk::to_string(src.info.pixel_format),
                    src.info.num_bits);
        return;
    }
    const u64 scratch_size = ScratchSize(dst, src);
    if (scratch_size == 0) {
        return;
    }
    Buffer& blocks = GetScratch(scratch_size);

    const bool is_3d = dst.info.props.is_volume;
    const u32 levels = std::min(dst.info.resources.levels, src.info.resources.levels);
    const u32 layers = std::min(dst.info.resources.layers, src.info.resources.layers);
    boost::container::small_vector<vk::BufferImageCopy, 14> downloads;
    boost::container::small_vector<vk::BufferImageCopy, 14> decodes;
    u64 offset = 0;
    for (u32 mip = 0; mip < levels; ++mip) {
        const u32 width = std::max(src.info.size.width >> mip, 1u);
        const u32 height = std::max(src.info.size.height >> mip, 1u);
        const u32 depth = is_3d ? std::max(src.info.size.depth >> mip, 1u) : 1u;
        offset = Common::AlignUp(offset, 256);
        const vk::ImageSubresourceLayers subresource{
            .aspectMask = vk::ImageAspectFlagBits::eColor,
            .mipLevel = mip,
            .baseArrayLayer = 0,
            .layerCount = is_3d ? 1u : layers,
        };
        downloads.push_back(vk::BufferImageCopy{
            .bufferOffset = offset,
            .bufferRowLength = 0,
            .bufferImageHeight = 0,
            .imageSubresource = subresource,
            .imageOffset = {0, 0, 0},
            .imageExtent = {width, height, depth},
        });
        const u32 dst_width = std::max(dst.info.size.width >> mip, 1u);
        const u32 dst_height = std::max(dst.info.size.height >> mip, 1u);
        decodes.push_back(vk::BufferImageCopy{
            .bufferOffset = offset,
            .bufferRowLength = width * 4,
            .bufferImageHeight = height * 4,
            .imageSubresource = subresource,
            .imageOffset = {0, 0, 0},
            .imageExtent = {std::min(dst_width, width * 4), std::min(dst_height, height * 4),
                            depth},
        });
        offset += u64(width) * height * depth * (is_3d ? 1u : layers) * block_bytes;
    }

    src.SetBackingSamples(1);
    scheduler.EndRendering();
    src.Transit(vk::ImageLayout::eTransferSrcOptimal, vk::AccessFlagBits2::eTransferRead, {});
    const auto cmdbuf = scheduler.CommandBuffer();
    const vk::BufferMemoryBarrier2 pre_copy{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .buffer = blocks.Handle(),
        .offset = 0,
        .size = scratch_size,
    };
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &pre_copy,
    });
    cmdbuf.copyImageToBuffer(src.GetImage(), vk::ImageLayout::eTransferSrcOptimal,
                             blocks.Handle(), downloads);
    // Decode orders its reads after these transfer writes (its pre-barrier).
    Decode(dst, blocks.Handle(), decodes);
}

} // namespace VideoCore
