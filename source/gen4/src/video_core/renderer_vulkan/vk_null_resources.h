// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"
#include "video_core/amdgpu/resource.h"
#include "video_core/renderer_vulkan/vk_common.h"

VK_DEFINE_HANDLE(VmaAllocation)

namespace Vulkan {

class Instance;

/// Mid-range tier (vk_device_profile.h): stand-ins for unbound descriptors on devices without
/// VK_EXT_robustness2's nullDescriptor (PowerVR B-Series). The renderer writes VK_NULL_HANDLE
/// for unbound guest buffers, images and vertex buffers wherever nullDescriptor exists; here it
/// writes these real, zero-filled objects instead, so an unbound resource still reads as zero.
/// Images are left in GENERAL, which is valid for sampled and storage descriptors alike.
/// Created by Instance only when the tier is active and nullDescriptor is missing.
class NullResources {
public:
    explicit NullResources(const Instance& instance);
    ~NullResources();

    NullResources(const NullResources&) = delete;
    NullResources& operator=(const NullResources&) = delete;

    /// A buffer of zeros for read-only bindings (uniform, storage, vertex, index).
    [[nodiscard]] vk::Buffer Buffer() const noexcept {
        return buffer;
    }

    /// A separate buffer for written bindings, so stray writes never reach Buffer().
    [[nodiscard]] vk::Buffer WriteSink() const noexcept {
        return write_sink;
    }

    [[nodiscard]] static constexpr u64 BufferSize() noexcept {
        return BufferBytes;
    }

    /// A zero-filled R8G8B8A8_UNORM view of the dimensionality a shader declared
    /// (Shader::ImageResource::GetHostViewType). Multisampled types fall back to the
    /// single-sampled view when the device cannot create the multisampled stand-in, or for
    /// storage use (multisampled storage images are optional).
    [[nodiscard]] vk::ImageView View(AmdGpu::ImageType type, bool is_storage) const noexcept;

private:
    static constexpr u64 BufferBytes = 64 * 1024;

    struct ImageSlot {
        vk::Image image{};
        VmaAllocation allocation{};
    };

    const Instance& instance;
    vk::Buffer buffer{};
    VmaAllocation buffer_allocation{};
    vk::Buffer write_sink{};
    VmaAllocation write_sink_allocation{};
    ImageSlot image_1d{};
    ImageSlot image_2d{};
    ImageSlot image_3d{};
    ImageSlot image_2d_msaa{};
    vk::ImageView view_1d{};
    vk::ImageView view_1d_array{};
    vk::ImageView view_2d{};
    vk::ImageView view_2d_array{};
    vk::ImageView view_3d{};
    vk::ImageView view_2d_msaa{};
    vk::ImageView view_2d_msaa_array{};
};

} // namespace Vulkan
