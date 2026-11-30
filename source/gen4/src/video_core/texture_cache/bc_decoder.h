// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <memory>
#include <span>

#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_resource_pool.h"

namespace Vulkan {
class Instance;
class Scheduler;
} // namespace Vulkan

namespace VideoCore {

class Buffer;
struct Image;

/// Fills the uncompressed images the texture cache creates for BCn textures on a device that
/// cannot sample BC formats (Instance::NeedsBcDecode, bc_formats.h). Replaces the buffer-to-image
/// copy for such images: one compute dispatch per mip reads linear (detiled) block data and
/// image-stores the texels through a storage view.
class BcDecoder {
public:
    explicit BcDecoder(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler);
    ~BcDecoder();

    BcDecoder(const BcDecoder&) = delete;
    BcDecoder& operator=(const BcDecoder&) = delete;

    /// `copies` describe the mips to fill: bufferOffset/bufferRowLength/bufferImageHeight locate
    /// the linear block data in `src` exactly as vkCmdCopyBufferToImage would read it (row length
    /// and image height in texels). Records into the current command buffer; clears Dirty.
    void Decode(Image& image, vk::Buffer src, std::span<const vk::BufferImageCopy> copies);

    /// Decodes into `dst` the block data held by `src`, an uncompressed image whose texels are
    /// the blocks (e.g. R32G32 written by a compute encoder, then viewed as BC1). The blocks go
    /// through a scratch buffer owned by the decoder.
    void DecodeFromImage(Image& dst, Image& src);

private:
    /// Scratch bytes DecodeFromImage needs for `src`.
    static u64 ScratchSize(const Image& dst, const Image& src);
    Buffer& GetScratch(u64 size);

    enum Variant : u32 { Bc1, Bc2, Bc3, Bc4, Bc4s, Bc5, Bc5s, Bc6, Bc6s, Bc7, NumVariants };

    struct Params {
        u32 src_offset;
        u32 pitch_blocks;
        u32 slice_blocks;
        u32 width_blocks;
        u32 height_blocks;
        u32 width;
        u32 height;
        u32 slice_base;
    };

    static Variant VariantOf(vk::Format format);
    vk::Pipeline GetPipeline(Variant variant, bool is_3d);

    const Vulkan::Instance& instance;
    Vulkan::Scheduler& scheduler;
    bool uses_push_descriptors{};
    bool extended_storage_formats{};
    // Pool sizes must outlive desc_heap (DescriptorHeap stores a span to it).
    static constexpr std::array<vk::DescriptorPoolSize, 2> pool_sizes{{
        {vk::DescriptorType::eStorageBuffer, 64},
        {vk::DescriptorType::eStorageImage, 64},
    }};
    Vulkan::DescriptorHeap desc_heap;
    vk::UniqueDescriptorSetLayout desc_layout;
    vk::UniquePipelineLayout pl_layout;
    std::array<vk::UniquePipeline, 2 * NumVariants> pipelines;
    std::array<bool, 2 * NumVariants> pipeline_failed{};
    std::unique_ptr<Buffer> scratch; ///< DecodeFromImage blocks, grown on demand
    u32 variants_logged{}; ///< one warning line per variant on first use
    bool unsupported_warned{};
};

} // namespace VideoCore
