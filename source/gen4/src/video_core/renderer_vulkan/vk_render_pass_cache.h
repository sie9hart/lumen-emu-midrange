// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <mutex>
#include <span>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

/// Mid-range tier (Vulkan 1.1 drivers without VK_KHR_dynamic_rendering): every begin/end
/// rendering pair of the renderer is expressed as a single-subpass render pass plus a
/// framebuffer, both cached here. The cache only exists when the device lacks dynamic rendering
/// (Instance::RenderPasses() is null otherwise), so Vulkan 1.3 devices never reach this code.
///
/// Attachment layouts are left exactly as the barrier tracker set them (initialLayout ==
/// subpass layout == finalLayout): the render pass transitions nothing and every barrier the
/// renderer already records keeps its meaning.

/// One attachment of a render pass begin. `format == eUndefined` marks an unused colour slot
/// (VK_ATTACHMENT_UNUSED) or "no depth/stencil attachment".
struct RenderPassAttachment {
    vk::ImageView view{};
    vk::Format format{vk::Format::eUndefined};
    vk::SampleCountFlagBits samples{vk::SampleCountFlagBits::e1};
    vk::ImageLayout layout{vk::ImageLayout::eUndefined};
    vk::AttachmentLoadOp load_op{vk::AttachmentLoadOp::eLoad};
    vk::AttachmentStoreOp store_op{vk::AttachmentStoreOp::eStore};
    /// Depth/stencil attachments only: the stencil aspect's ops. An aspect the pass does not
    /// use is loaded and stored, so its contents survive the pass as they do with dynamic
    /// rendering when pDepthAttachment or pStencilAttachment is null.
    vk::AttachmentLoadOp stencil_load_op{vk::AttachmentLoadOp::eLoad};
    vk::AttachmentStoreOp stencil_store_op{vk::AttachmentStoreOp::eStore};
    vk::ClearValue clear{};
};

/// Everything vkCmdBeginRenderPass needs.
struct RenderPassBegin {
    static constexpr u32 MaxColors = 8;
    std::array<RenderPassAttachment, MaxColors> colors{};
    u32 num_colors{};
    RenderPassAttachment depth_stencil{};
    vk::Extent2D extent{};
    u32 layers{1};
};

/// The part of a render pass a pipeline has to agree with. Render pass compatibility ignores
/// load/store ops and layouts, so a pipeline created against GetCompatible(formats) can be used
/// in every pass Begin() opens with the same formats and sample counts.
struct RenderPassFormats {
    std::array<vk::Format, RenderPassBegin::MaxColors> colors{};
    std::array<vk::SampleCountFlagBits, RenderPassBegin::MaxColors> color_samples{};
    u32 num_colors{};
    vk::Format depth{vk::Format::eUndefined};
    vk::SampleCountFlagBits depth_samples{vk::SampleCountFlagBits::e1};
};
static_assert(std::has_unique_object_representations_v<RenderPassFormats>);

class RenderPassCache {
public:
    explicit RenderPassCache(vk::Device device, const vk::PhysicalDeviceLimits& limits);
    ~RenderPassCache();

    RenderPassCache(const RenderPassCache&) = delete;
    RenderPassCache& operator=(const RenderPassCache&) = delete;

    /// Number of colour attachments once trailing unused slots (eUndefined) are dropped.
    /// Pipelines and passes both use it: some tiler drivers fault on trailing
    /// VK_ATTACHMENT_UNUSED colour references, and the two stay compatible because a shorter
    /// reference array is treated as padded with VK_ATTACHMENT_UNUSED.
    [[nodiscard]] static u32 UsedColorCount(std::span<const vk::Format> formats);

    /// The canonical form of `formats` under render pass compatibility: trailing unused colour
    /// slots dropped, a zero sample count read as one, and the sample counts of unused slots
    /// cleared. Two canonical forms are compatible exactly when they compare equal bytewise.
    [[nodiscard]] static RenderPassFormats Canonical(const RenderPassFormats& formats);

    /// True when a pipeline created against GetCompatible(a) may draw in a pass opened with
    /// the formats `b`.
    [[nodiscard]] static bool Compatible(const RenderPassFormats& a, const RenderPassFormats& b);

    /// A render pass compatible with every pass that uses these formats (pipeline creation).
    /// Thread-safe: pipelines are compiled on worker threads.
    [[nodiscard]] vk::RenderPass GetCompatible(const RenderPassFormats& formats);

    /// Records vkCmdBeginRenderPass (inline subpass contents) for `begin`, creating the render
    /// pass and the framebuffer on first use. Thread-safe.
    void Begin(vk::CommandBuffer cmdbuf, const RenderPassBegin& begin);

    static void End(vk::CommandBuffer cmdbuf) {
        cmdbuf.endRenderPass();
    }

    /// Destroys every cached framebuffer that references `view`. Must be called before the
    /// view is destroyed: a framebuffer holding a destroyed view is unusable, and the driver may
    /// hand the same handle value to the next view, which would then hit the stale entry.
    void ForgetView(vk::ImageView view);

private:
    struct AttachmentKey {
        vk::Format format;
        vk::SampleCountFlagBits samples;
        vk::ImageLayout layout;
        vk::AttachmentLoadOp load_op;
        vk::AttachmentStoreOp store_op;
        vk::AttachmentLoadOp stencil_load_op;
        vk::AttachmentStoreOp stencil_store_op;
    };
    struct RenderPassKey {
        std::array<AttachmentKey, RenderPassBegin::MaxColors> colors;
        AttachmentKey depth_stencil;
        u32 num_colors;
        bool operator==(const RenderPassKey& other) const noexcept;
    };
    struct FramebufferKey {
        vk::RenderPass render_pass;
        std::array<vk::ImageView, RenderPassBegin::MaxColors + 1> views;
        u32 width;
        u32 height;
        u32 layers;
        u32 pad;
        bool operator==(const FramebufferKey& other) const noexcept;
    };
    template <typename T>
    struct BytesHash {
        size_t operator()(const T& value) const noexcept {
            return std::hash<std::string_view>{}(
                std::string_view{reinterpret_cast<const char*>(&value), sizeof(T)});
        }
    };

    static RenderPassKey MakeKey(const RenderPassBegin& begin);
    vk::RenderPass GetRenderPass(const RenderPassKey& key);
    vk::Framebuffer GetFramebuffer(const FramebufferKey& key);
    void EraseFramebuffer(const FramebufferKey& key);

    vk::Device device;
    u32 max_width;
    u32 max_height;
    u32 max_layers;
    std::mutex mutex;
    std::unordered_map<RenderPassKey, vk::UniqueRenderPass, BytesHash<RenderPassKey>>
        render_passes;
    std::unordered_map<FramebufferKey, vk::UniqueFramebuffer, BytesHash<FramebufferKey>>
        framebuffers;
    /// Reverse index: which framebuffers reference a view, so ForgetView does not scan.
    std::unordered_map<VkImageView, std::vector<FramebufferKey>> view_users;
};

} // namespace Vulkan
