// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <type_traits>

#include "common/assert.h"
#include "common/logging/log.h"
#include "video_core/renderer_vulkan/vk_render_pass_cache.h"

namespace Vulkan {

namespace {

bool HasStencil(vk::Format format) {
    switch (format) {
    case vk::Format::eS8Uint:
    case vk::Format::eD16UnormS8Uint:
    case vk::Format::eD24UnormS8Uint:
    case vk::Format::eD32SfloatS8Uint:
        return true;
    default:
        return false;
    }
}

bool HasDepth(vk::Format format) {
    switch (format) {
    case vk::Format::eD16Unorm:
    case vk::Format::eX8D24UnormPack32:
    case vk::Format::eD32Sfloat:
    case vk::Format::eD16UnormS8Uint:
    case vk::Format::eD24UnormS8Uint:
    case vk::Format::eD32SfloatS8Uint:
        return true;
    default:
        return false;
    }
}

/// The layouts of the two aspects of a depth/stencil attachment. The renderer tracks one layout
/// per image; with separate depth/stencil layouts that layout can name a single aspect (for
/// example DEPTH_ATTACHMENT_OPTIMAL on a D24S8 image). A render pass needs both aspects spelled
/// out in that case, which only VkAttachmentDescriptionStencilLayout can express.
struct AspectLayouts {
    vk::ImageLayout depth;
    vk::ImageLayout stencil;
    bool separate;
};

AspectLayouts SplitLayout(vk::Format format, vk::ImageLayout layout) {
    if (!HasDepth(format) || !HasStencil(format)) {
        return {layout, layout, false};
    }
    switch (layout) {
    case vk::ImageLayout::eDepthAttachmentOptimal:
        return {layout, vk::ImageLayout::eStencilAttachmentOptimal, true};
    case vk::ImageLayout::eDepthReadOnlyOptimal:
        return {layout, vk::ImageLayout::eStencilReadOnlyOptimal, true};
    case vk::ImageLayout::eStencilAttachmentOptimal:
        return {vk::ImageLayout::eDepthAttachmentOptimal, layout, true};
    case vk::ImageLayout::eStencilReadOnlyOptimal:
        return {vk::ImageLayout::eDepthReadOnlyOptimal, layout, true};
    default:
        return {layout, layout, false};
    }
}

/// STORE_OP_NONE needs VK_KHR_load_store_op_none (core only in 1.3). It is only used for
/// read-only depth passes, whose contents a plain STORE writes back unchanged.
vk::AttachmentStoreOp TierStoreOp(vk::AttachmentStoreOp op) {
    return op == vk::AttachmentStoreOp::eNone ? vk::AttachmentStoreOp::eStore : op;
}

} // Anonymous namespace

bool RenderPassCache::RenderPassKey::operator==(const RenderPassKey& other) const noexcept {
    return std::memcmp(this, &other, sizeof(RenderPassKey)) == 0;
}

bool RenderPassCache::FramebufferKey::operator==(const FramebufferKey& other) const noexcept {
    return std::memcmp(this, &other, sizeof(FramebufferKey)) == 0;
}

RenderPassCache::RenderPassCache(vk::Device device_, const vk::PhysicalDeviceLimits& limits)
    : device{device_}, max_width{std::max(limits.maxFramebufferWidth, 1u)},
      max_height{std::max(limits.maxFramebufferHeight, 1u)},
      max_layers{std::max(limits.maxFramebufferLayers, 1u)} {
    // Both keys are hashed and compared as raw bytes.
    static_assert(std::has_unique_object_representations_v<RenderPassKey>);
    static_assert(std::has_unique_object_representations_v<FramebufferKey>);
    LOG_INFO(Render_Vulkan, "Mid-range tier: drawing through cached render passes ({})",
             VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateRenderPass2 ? "render pass 2"
                                                               : "render pass 1");
}

RenderPassCache::~RenderPassCache() = default;

u32 RenderPassCache::UsedColorCount(std::span<const vk::Format> formats) {
    u32 count = static_cast<u32>(std::min<size_t>(formats.size(), RenderPassBegin::MaxColors));
    while (count > 0 && formats[count - 1] == vk::Format::eUndefined) {
        --count;
    }
    return count;
}

RenderPassFormats RenderPassCache::Canonical(const RenderPassFormats& formats) {
    const auto samples_of = [](vk::SampleCountFlagBits samples) {
        return samples == vk::SampleCountFlagBits{} ? vk::SampleCountFlagBits::e1 : samples;
    };
    RenderPassFormats canonical{};
    const u32 num_colors = std::min(formats.num_colors, RenderPassBegin::MaxColors);
    canonical.num_colors = UsedColorCount(std::span{formats.colors.data(), num_colors});
    for (u32 i = 0; i < canonical.num_colors; ++i) {
        if (formats.colors[i] == vk::Format::eUndefined) {
            continue;
        }
        canonical.colors[i] = formats.colors[i];
        canonical.color_samples[i] = samples_of(formats.color_samples[i]);
    }
    if (formats.depth != vk::Format::eUndefined) {
        canonical.depth = formats.depth;
        canonical.depth_samples = samples_of(formats.depth_samples);
    }
    return canonical;
}

bool RenderPassCache::Compatible(const RenderPassFormats& a, const RenderPassFormats& b) {
    const RenderPassFormats ca = Canonical(a);
    const RenderPassFormats cb = Canonical(b);
    return std::memcmp(&ca, &cb, sizeof(RenderPassFormats)) == 0;
}

void RenderPassCache::ForgetView(vk::ImageView view) {
    if (!view) {
        return;
    }
    std::scoped_lock lock{mutex};
    const auto it = view_users.find(static_cast<VkImageView>(view));
    if (it == view_users.end()) {
        return;
    }
    const std::vector<FramebufferKey> keys = std::move(it->second);
    view_users.erase(it);
    for (const auto& key : keys) {
        EraseFramebuffer(key);
    }
}

void RenderPassCache::EraseFramebuffer(const FramebufferKey& key) {
    // mutex held by the caller
    for (const vk::ImageView view : key.views) {
        if (!view) {
            break;
        }
        const auto it = view_users.find(static_cast<VkImageView>(view));
        if (it == view_users.end()) {
            continue;
        }
        std::erase(it->second, key);
        if (it->second.empty()) {
            view_users.erase(it);
        }
    }
    framebuffers.erase(key);
}

RenderPassCache::RenderPassKey RenderPassCache::MakeKey(const RenderPassBegin& begin) {
    RenderPassKey key;
    std::memset(&key, 0, sizeof(key));
    const auto attachment_key = [](const RenderPassAttachment& a) {
        return AttachmentKey{
            .format = a.format,
            .samples = a.samples,
            .layout = a.layout,
            .load_op = a.load_op,
            .store_op = TierStoreOp(a.store_op),
            .stencil_load_op = a.stencil_load_op,
            .stencil_store_op = TierStoreOp(a.stencil_store_op),
        };
    };

    std::array<vk::Format, RenderPassBegin::MaxColors> formats{};
    const u32 num_colors = std::min(begin.num_colors, RenderPassBegin::MaxColors);
    for (u32 i = 0; i < num_colors; ++i) {
        formats[i] = begin.colors[i].format;
    }
    key.num_colors = UsedColorCount(std::span{formats.data(), num_colors});
    for (u32 i = 0; i < key.num_colors; ++i) {
        const auto& color = begin.colors[i];
        if (color.format == vk::Format::eUndefined) {
            // Unused slot: its other fields must not fragment the cache.
            key.colors[i] = AttachmentKey{.format = vk::Format::eUndefined};
            continue;
        }
        key.colors[i] = attachment_key(color);
        // Colour attachments have no stencil aspect; keep the key canonical.
        key.colors[i].stencil_load_op = vk::AttachmentLoadOp::eDontCare;
        key.colors[i].stencil_store_op = vk::AttachmentStoreOp::eDontCare;
    }

    if (begin.depth_stencil.format != vk::Format::eUndefined) {
        key.depth_stencil = attachment_key(begin.depth_stencil);
        if (!HasStencil(key.depth_stencil.format)) {
            key.depth_stencil.stencil_load_op = vk::AttachmentLoadOp::eDontCare;
            key.depth_stencil.stencil_store_op = vk::AttachmentStoreOp::eDontCare;
        }
        if (!HasDepth(key.depth_stencil.format)) {
            key.depth_stencil.load_op = vk::AttachmentLoadOp::eDontCare;
            key.depth_stencil.store_op = vk::AttachmentStoreOp::eDontCare;
        }
    } else {
        key.depth_stencil = AttachmentKey{.format = vk::Format::eUndefined};
    }
    return key;
}

vk::RenderPass RenderPassCache::GetCompatible(const RenderPassFormats& formats) {
    // Compatibility only looks at formats and sample counts; GENERAL is legal for both colour
    // and depth/stencil attachments.
    RenderPassBegin begin{};
    begin.num_colors = std::min(formats.num_colors, RenderPassBegin::MaxColors);
    for (u32 i = 0; i < begin.num_colors; ++i) {
        if (formats.colors[i] == vk::Format::eUndefined) {
            continue;
        }
        begin.colors[i] = RenderPassAttachment{
            .format = formats.colors[i],
            .samples = formats.color_samples[i],
            .layout = vk::ImageLayout::eGeneral,
        };
    }
    if (formats.depth != vk::Format::eUndefined) {
        begin.depth_stencil = RenderPassAttachment{
            .format = formats.depth,
            .samples = formats.depth_samples,
            .layout = vk::ImageLayout::eGeneral,
        };
    }
    const RenderPassKey key = MakeKey(begin);
    std::scoped_lock lock{mutex};
    return GetRenderPass(key);
}

vk::RenderPass RenderPassCache::GetRenderPass(const RenderPassKey& key) {
    // mutex held by the caller
    if (const auto it = render_passes.find(key); it != render_passes.end()) {
        return *it->second;
    }

    constexpr u32 MaxAttachments = RenderPassBegin::MaxColors + 1;
    std::array<vk::AttachmentDescription2, MaxAttachments> descriptions{};
    std::array<vk::AttachmentReference2, RenderPassBegin::MaxColors> color_refs{};
    vk::AttachmentDescriptionStencilLayout stencil_description{};
    vk::AttachmentReferenceStencilLayout stencil_reference{};
    vk::AttachmentReference2 depth_ref{
        .attachment = VK_ATTACHMENT_UNUSED,
        .layout = vk::ImageLayout::eUndefined,
    };

    u32 num_descriptions = 0;
    for (u32 i = 0; i < key.num_colors; ++i) {
        const auto& color = key.colors[i];
        if (color.format == vk::Format::eUndefined) {
            color_refs[i] = vk::AttachmentReference2{
                .attachment = VK_ATTACHMENT_UNUSED,
                .layout = vk::ImageLayout::eUndefined,
            };
            continue;
        }
        color_refs[i] = vk::AttachmentReference2{
            .attachment = num_descriptions,
            .layout = color.layout,
        };
        descriptions[num_descriptions++] = vk::AttachmentDescription2{
            .format = color.format,
            .samples = color.samples,
            .loadOp = color.load_op,
            .storeOp = color.store_op,
            .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
            .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
            .initialLayout = color.layout,
            .finalLayout = color.layout,
        };
    }

    const bool has_depth_stencil = key.depth_stencil.format != vk::Format::eUndefined;
    bool separate_layouts = false;
    if (has_depth_stencil) {
        const auto& ds = key.depth_stencil;
        const AspectLayouts layouts = SplitLayout(ds.format, ds.layout);
        separate_layouts = layouts.separate;
        if (separate_layouts) {
            stencil_description.stencilInitialLayout = layouts.stencil;
            stencil_description.stencilFinalLayout = layouts.stencil;
            stencil_reference.stencilLayout = layouts.stencil;
        }
        depth_ref = vk::AttachmentReference2{
            .pNext = separate_layouts ? &stencil_reference : nullptr,
            .attachment = num_descriptions,
            .layout = layouts.depth,
        };
        descriptions[num_descriptions++] = vk::AttachmentDescription2{
            .pNext = separate_layouts ? &stencil_description : nullptr,
            .format = ds.format,
            .samples = ds.samples,
            .loadOp = ds.load_op,
            .storeOp = ds.store_op,
            .stencilLoadOp = ds.stencil_load_op,
            .stencilStoreOp = ds.stencil_store_op,
            .initialLayout = layouts.depth,
            .finalLayout = layouts.depth,
        };
    }

    const vk::SubpassDescription2 subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = key.num_colors,
        .pColorAttachments = color_refs.data(),
        .pDepthStencilAttachment = has_depth_stencil ? &depth_ref : nullptr,
    };

    // The renderer synchronises attachments with its own barriers outside the pass (dynamic
    // rendering required the same). These two dependencies only order the pass against the
    // surrounding commands the way an explicit barrier pair would; neither is BY_REGION
    // because the commands around the pass are not framebuffer-local.
    constexpr auto attachment_stages = vk::PipelineStageFlagBits::eColorAttachmentOutput |
                                       vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                       vk::PipelineStageFlagBits::eLateFragmentTests;
    constexpr auto attachment_access = vk::AccessFlagBits::eColorAttachmentRead |
                                       vk::AccessFlagBits::eColorAttachmentWrite |
                                       vk::AccessFlagBits::eDepthStencilAttachmentRead |
                                       vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    const std::array<vk::SubpassDependency2, 2> dependencies{
        vk::SubpassDependency2{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = vk::PipelineStageFlagBits::eAllCommands,
            .dstStageMask = attachment_stages,
            .srcAccessMask = vk::AccessFlagBits::eMemoryWrite,
            .dstAccessMask = attachment_access,
        },
        vk::SubpassDependency2{
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = attachment_stages,
            .dstStageMask = vk::PipelineStageFlagBits::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite |
                             vk::AccessFlagBits::eDepthStencilAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
        },
    };

    vk::UniqueRenderPass render_pass;
    if (VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateRenderPass2) {
        const vk::RenderPassCreateInfo2 info{
            .attachmentCount = num_descriptions,
            .pAttachments = descriptions.data(),
            .subpassCount = 1,
            .pSubpasses = &subpass,
            .dependencyCount = static_cast<u32>(dependencies.size()),
            .pDependencies = dependencies.data(),
        };
        auto [result, value] = device.createRenderPass2Unique(info);
        ASSERT_MSG(result == vk::Result::eSuccess,
                   "Mid-range tier: vkCreateRenderPass2 failed: {} ({} colours, depth {})",
                   vk::to_string(result), key.num_colors,
                   vk::to_string(key.depth_stencil.format));
        render_pass = std::move(value);
    } else {
        // Without VK_KHR_create_renderpass2 the same pass goes through the 1.0 structures. A
        // single-aspect layout on a combined depth/stencil format cannot be expressed there.
        if (separate_layouts) {
            LOG_WARNING(Render_Vulkan,
                        "Mid-range tier: {} on {} needs render pass 2; using it for both aspects",
                        vk::to_string(depth_ref.layout), vk::to_string(key.depth_stencil.format));
        }
        std::array<vk::AttachmentDescription, MaxAttachments> descriptions1{};
        for (u32 i = 0; i < num_descriptions; ++i) {
            const auto& d = descriptions[i];
            descriptions1[i] = vk::AttachmentDescription{
                .format = d.format,
                .samples = d.samples,
                .loadOp = d.loadOp,
                .storeOp = d.storeOp,
                .stencilLoadOp = d.stencilLoadOp,
                .stencilStoreOp = d.stencilStoreOp,
                .initialLayout = d.initialLayout,
                .finalLayout = d.finalLayout,
            };
        }
        std::array<vk::AttachmentReference, RenderPassBegin::MaxColors> color_refs1{};
        for (u32 i = 0; i < key.num_colors; ++i) {
            color_refs1[i] = vk::AttachmentReference{
                .attachment = color_refs[i].attachment,
                .layout = color_refs[i].layout,
            };
        }
        const vk::AttachmentReference depth_ref1{
            .attachment = depth_ref.attachment,
            .layout = depth_ref.layout,
        };
        const vk::SubpassDescription subpass1{
            .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
            .colorAttachmentCount = key.num_colors,
            .pColorAttachments = color_refs1.data(),
            .pDepthStencilAttachment = has_depth_stencil ? &depth_ref1 : nullptr,
        };
        std::array<vk::SubpassDependency, 2> dependencies1{};
        for (size_t i = 0; i < dependencies.size(); ++i) {
            const auto& d = dependencies[i];
            dependencies1[i] = vk::SubpassDependency{
                .srcSubpass = d.srcSubpass,
                .dstSubpass = d.dstSubpass,
                .srcStageMask = d.srcStageMask,
                .dstStageMask = d.dstStageMask,
                .srcAccessMask = d.srcAccessMask,
                .dstAccessMask = d.dstAccessMask,
                .dependencyFlags = d.dependencyFlags,
            };
        }
        const vk::RenderPassCreateInfo info{
            .attachmentCount = num_descriptions,
            .pAttachments = descriptions1.data(),
            .subpassCount = 1,
            .pSubpasses = &subpass1,
            .dependencyCount = static_cast<u32>(dependencies1.size()),
            .pDependencies = dependencies1.data(),
        };
        auto [result, value] = device.createRenderPassUnique(info);
        ASSERT_MSG(result == vk::Result::eSuccess,
                   "Mid-range tier: vkCreateRenderPass failed: {} ({} colours, depth {})",
                   vk::to_string(result), key.num_colors,
                   vk::to_string(key.depth_stencil.format));
        render_pass = std::move(value);
    }

    const vk::RenderPass handle = *render_pass;
    render_passes.emplace(key, std::move(render_pass));
    LOG_DEBUG(Render_Vulkan, "Mid-range tier: render pass #{} ({} colours, depth {})",
              render_passes.size(), key.num_colors, vk::to_string(key.depth_stencil.format));
    return handle;
}

vk::Framebuffer RenderPassCache::GetFramebuffer(const FramebufferKey& key) {
    // mutex held by the caller
    if (const auto it = framebuffers.find(key); it != framebuffers.end()) {
        return *it->second;
    }
    u32 num_views = 0;
    while (num_views < key.views.size() && key.views[num_views]) {
        ++num_views;
    }
    const vk::FramebufferCreateInfo info{
        .renderPass = key.render_pass,
        .attachmentCount = num_views,
        .pAttachments = key.views.data(),
        .width = key.width,
        .height = key.height,
        .layers = key.layers,
    };
    auto [result, framebuffer] = device.createFramebufferUnique(info);
    ASSERT_MSG(result == vk::Result::eSuccess,
               "Mid-range tier: vkCreateFramebuffer failed: {} ({} attachments, {}x{}x{})",
               vk::to_string(result), num_views, key.width, key.height, key.layers);
    const vk::Framebuffer handle = *framebuffer;
    framebuffers.emplace(key, std::move(framebuffer));
    for (u32 i = 0; i < num_views; ++i) {
        view_users[static_cast<VkImageView>(key.views[i])].push_back(key);
    }
    return handle;
}

void RenderPassCache::Begin(vk::CommandBuffer cmdbuf, const RenderPassBegin& begin) {
    const RenderPassKey key = MakeKey(begin);

    FramebufferKey fb_key;
    std::memset(&fb_key, 0, sizeof(fb_key));
    std::array<vk::ClearValue, RenderPassBegin::MaxColors + 1> clear_values{};
    u32 num_attachments = 0;
    for (u32 i = 0; i < key.num_colors; ++i) {
        if (key.colors[i].format == vk::Format::eUndefined) {
            continue;
        }
        ASSERT_MSG(begin.colors[i].view,
                   "Mid-range tier: colour attachment {} has a format ({}) but no view", i,
                   vk::to_string(begin.colors[i].format));
        fb_key.views[num_attachments] = begin.colors[i].view;
        clear_values[num_attachments] = begin.colors[i].clear;
        ++num_attachments;
    }
    if (key.depth_stencil.format != vk::Format::eUndefined) {
        ASSERT_MSG(begin.depth_stencil.view,
                   "Mid-range tier: depth attachment has a format ({}) but no view",
                   vk::to_string(begin.depth_stencil.format));
        fb_key.views[num_attachments] = begin.depth_stencil.view;
        clear_values[num_attachments] = begin.depth_stencil.clear;
        ++num_attachments;
    }
    // A pass without attachments still needs a framebuffer; keep it inside the device limits.
    fb_key.width = std::clamp<u32>(begin.extent.width, 1, max_width);
    fb_key.height = std::clamp<u32>(begin.extent.height, 1, max_height);
    fb_key.layers = std::clamp<u32>(begin.layers, 1, max_layers);

    vk::RenderPass render_pass;
    vk::Framebuffer framebuffer;
    {
        std::scoped_lock lock{mutex};
        render_pass = GetRenderPass(key);
        fb_key.render_pass = render_pass;
        framebuffer = GetFramebuffer(fb_key);
    }

    const vk::RenderPassBeginInfo info{
        .renderPass = render_pass,
        .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {fb_key.width, fb_key.height}},
        .clearValueCount = num_attachments,
        .pClearValues = clear_values.data(),
    };
    cmdbuf.beginRenderPass(info, vk::SubpassContents::eInline);
}

} // namespace Vulkan
