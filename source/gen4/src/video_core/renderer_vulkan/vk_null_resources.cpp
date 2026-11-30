// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstring>
#include <boost/container/static_vector.hpp>

#include "common/assert.h"
#include "common/logging/log.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_null_resources.h"

#include <vk_mem_alloc.h>

namespace Vulkan {

namespace {

constexpr vk::Format NullFormat = vk::Format::eR8G8B8A8Unorm;
constexpr vk::SampleCountFlagBits NullSamples = vk::SampleCountFlagBits::e4;

} // Anonymous namespace

NullResources::NullResources(const Instance& instance_) : instance{instance_} {
    const vk::Device device = instance.GetDevice();
    const vk::PhysicalDevice physical_device = instance.GetPhysicalDevice();
    const VmaAllocator allocator = instance.GetAllocator();

    // Buffers: host-visible, so they are zeroed from the CPU without a command buffer.
    const auto create_buffer = [&](VmaAllocation& allocation) {
        const VkBufferCreateInfo buffer_ci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = BufferBytes,
            .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                     VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                     VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        const VmaAllocationCreateInfo alloc_ci{
            .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                     VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO,
        };
        VkBuffer raw{};
        VmaAllocationInfo info{};
        const VkResult result =
            vmaCreateBuffer(allocator, &buffer_ci, &alloc_ci, &raw, &allocation, &info);
        ASSERT_MSG(result == VK_SUCCESS && info.pMappedData != nullptr,
                   "Null descriptor buffer creation failed: {}",
                   vk::to_string(vk::Result{result}));
        std::memset(info.pMappedData, 0, BufferBytes);
        vmaFlushAllocation(allocator, allocation, 0, VK_WHOLE_SIZE);
        return vk::Buffer{raw};
    };
    buffer = create_buffer(buffer_allocation);
    write_sink = create_buffer(write_sink_allocation);

    // Images: one per dimensionality a shader can declare, 1x1(x1), R8G8B8A8_UNORM.
    const auto supported = [&](vk::ImageType type, vk::ImageUsageFlags usage,
                               vk::SampleCountFlagBits samples) {
        const auto [result, props] = physical_device.getImageFormatProperties(
            NullFormat, type, vk::ImageTiling::eOptimal, usage, {});
        return result == vk::Result::eSuccess && bool(props.sampleCounts & samples);
    };
    const auto create_image = [&](vk::ImageType type, vk::SampleCountFlagBits samples,
                                  ImageSlot& slot) {
        vk::ImageUsageFlags usage =
            vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
        if (samples == vk::SampleCountFlagBits::e1 &&
            supported(type, usage | vk::ImageUsageFlagBits::eStorage, samples)) {
            usage |= vk::ImageUsageFlagBits::eStorage;
        }
        if (!supported(type, usage, samples)) {
            return false;
        }
        const vk::ImageCreateInfo image_ci{
            .imageType = type,
            .format = NullFormat,
            .extent = {1, 1, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = samples,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = usage,
            .sharingMode = vk::SharingMode::eExclusive,
            .initialLayout = vk::ImageLayout::eUndefined,
        };
        const VkImageCreateInfo raw_ci = static_cast<VkImageCreateInfo>(image_ci);
        const VmaAllocationCreateInfo alloc_ci{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        VkImage raw{};
        const VkResult result =
            vmaCreateImage(allocator, &raw_ci, &alloc_ci, &raw, &slot.allocation, nullptr);
        if (result != VK_SUCCESS) {
            LOG_WARNING(Render_Vulkan, "Null descriptor image ({}) creation failed: {}",
                        vk::to_string(type), vk::to_string(vk::Result{result}));
            slot.allocation = {};
            return false;
        }
        slot.image = vk::Image{raw};
        return true;
    };
    const bool has_1d = create_image(vk::ImageType::e1D, vk::SampleCountFlagBits::e1, image_1d);
    const bool has_2d = create_image(vk::ImageType::e2D, vk::SampleCountFlagBits::e1, image_2d);
    const bool has_3d = create_image(vk::ImageType::e3D, vk::SampleCountFlagBits::e1, image_3d);
    const bool has_msaa = create_image(vk::ImageType::e2D, NullSamples, image_2d_msaa);
    ASSERT_MSG(has_2d, "The null descriptor 2D image could not be created");

    const auto create_view = [&](const ImageSlot& slot, vk::ImageViewType type) {
        const vk::ImageViewCreateInfo view_ci{
            .image = slot.image,
            .viewType = type,
            .format = NullFormat,
            .subresourceRange{
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };
        auto [result, view] = device.createImageView(view_ci);
        ASSERT_MSG(result == vk::Result::eSuccess, "Null descriptor image view creation failed: {}",
                   vk::to_string(result));
        return view;
    };
    view_2d = create_view(image_2d, vk::ImageViewType::e2D);
    view_2d_array = create_view(image_2d, vk::ImageViewType::e2DArray);
    if (has_1d) {
        view_1d = create_view(image_1d, vk::ImageViewType::e1D);
        view_1d_array = create_view(image_1d, vk::ImageViewType::e1DArray);
    }
    if (has_3d) {
        view_3d = create_view(image_3d, vk::ImageViewType::e3D);
    }
    if (has_msaa) {
        view_2d_msaa = create_view(image_2d_msaa, vk::ImageViewType::e2D);
        view_2d_msaa_array = create_view(image_2d_msaa, vk::ImageViewType::e2DArray);
    }

    // One-time UNDEFINED -> TRANSFER_DST -> clear -> GENERAL on the graphics queue, before the
    // scheduler records anything.
    const vk::CommandPoolCreateInfo pool_ci{
        .flags = vk::CommandPoolCreateFlagBits::eTransient,
        .queueFamilyIndex = instance.GetGraphicsQueueFamilyIndex(),
    };
    auto [pool_result, pool] = device.createCommandPoolUnique(pool_ci);
    ASSERT_MSG(pool_result == vk::Result::eSuccess, "Null descriptor command pool: {}",
               vk::to_string(pool_result));
    const vk::CommandBufferAllocateInfo cmdbuf_ai{
        .commandPool = *pool,
        .level = vk::CommandBufferLevel::ePrimary,
        .commandBufferCount = 1,
    };
    auto [cmdbuf_result, cmdbufs] = device.allocateCommandBuffers(cmdbuf_ai);
    ASSERT_MSG(cmdbuf_result == vk::Result::eSuccess, "Null descriptor command buffer: {}",
               vk::to_string(cmdbuf_result));
    const vk::CommandBuffer cmdbuf = cmdbufs[0];
    const vk::CommandBufferBeginInfo begin_info{
        .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
    };
    const vk::Result begin_result = cmdbuf.begin(begin_info);
    ASSERT(begin_result == vk::Result::eSuccess);

    boost::container::static_vector<vk::Image, 4> images;
    for (const ImageSlot* slot : {&image_1d, &image_2d, &image_3d, &image_2d_msaa}) {
        if (slot->image) {
            images.push_back(slot->image);
        }
    }
    const vk::ImageSubresourceRange color_range{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };
    boost::container::static_vector<vk::ImageMemoryBarrier, 4> to_transfer;
    boost::container::static_vector<vk::ImageMemoryBarrier, 4> to_general;
    for (const vk::Image image : images) {
        to_transfer.push_back(vk::ImageMemoryBarrier{
            .srcAccessMask = {},
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eTransferDstOptimal,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange = color_range,
        });
        to_general.push_back(vk::ImageMemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite,
            .oldLayout = vk::ImageLayout::eTransferDstOptimal,
            .newLayout = vk::ImageLayout::eGeneral,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange = color_range,
        });
    }
    cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe,
                           vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, to_transfer);
    const vk::ClearColorValue zero{};
    for (const vk::Image image : images) {
        cmdbuf.clearColorImage(image, vk::ImageLayout::eTransferDstOptimal, zero, color_range);
    }
    cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                           vk::PipelineStageFlagBits::eAllCommands, {}, {}, {}, to_general);
    const vk::Result end_result = cmdbuf.end();
    ASSERT(end_result == vk::Result::eSuccess);

    const vk::SubmitInfo submit{
        .commandBufferCount = 1,
        .pCommandBuffers = &cmdbuf,
    };
    const vk::Queue queue = instance.GetGraphicsQueue();
    const vk::Result submit_result = queue.submit(submit);
    ASSERT_MSG(submit_result == vk::Result::eSuccess, "Null descriptor upload failed");
    const vk::Result wait_result = queue.waitIdle();
    ASSERT_MSG(wait_result == vk::Result::eSuccess, "Null descriptor upload wait failed");

    LOG_INFO(Render_Vulkan,
             "Mid-range tier: null descriptor stand-ins ready (2x {} KiB buffers, 1D {}, 3D {}, "
             "2D MSAA {})",
             BufferBytes / 1024, has_1d, has_3d, has_msaa);
}

NullResources::~NullResources() {
    const vk::Device device = instance.GetDevice();
    const VmaAllocator allocator = instance.GetAllocator();
    for (const vk::ImageView view : {view_1d, view_1d_array, view_2d, view_2d_array, view_3d,
                                     view_2d_msaa, view_2d_msaa_array}) {
        if (view) {
            device.destroyImageView(view);
        }
    }
    for (const ImageSlot* slot : {&image_1d, &image_2d, &image_3d, &image_2d_msaa}) {
        if (slot->image) {
            vmaDestroyImage(allocator, slot->image, slot->allocation);
        }
    }
    if (buffer) {
        vmaDestroyBuffer(allocator, buffer, buffer_allocation);
    }
    if (write_sink) {
        vmaDestroyBuffer(allocator, write_sink, write_sink_allocation);
    }
}

vk::ImageView NullResources::View(AmdGpu::ImageType type, bool is_storage) const noexcept {
    switch (type) {
    case AmdGpu::ImageType::Color1D:
        return view_1d ? view_1d : view_2d;
    case AmdGpu::ImageType::Color1DArray:
        return view_1d_array ? view_1d_array : view_2d_array;
    case AmdGpu::ImageType::Color3D:
        return view_3d ? view_3d : view_2d;
    case AmdGpu::ImageType::Color2DArray:
    case AmdGpu::ImageType::Cube:
        return view_2d_array;
    case AmdGpu::ImageType::Color2DMsaa:
        return view_2d_msaa && !is_storage ? view_2d_msaa : view_2d;
    case AmdGpu::ImageType::Color2DMsaaArray:
        return view_2d_msaa_array && !is_storage ? view_2d_msaa_array : view_2d_array;
    case AmdGpu::ImageType::Color2D:
    default:
        return view_2d;
    }
}

} // namespace Vulkan
