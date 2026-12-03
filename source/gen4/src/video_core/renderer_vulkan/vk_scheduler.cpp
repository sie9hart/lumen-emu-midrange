// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/assert.h"
#include "common/debug.h"
#include "common/scope_exit.h"
#include "common/thread.h"
#include "imgui/renderer/texture_manager.h"
#include "video_core/renderer_vulkan/render_end_attachment_barrier.h"
#include "video_core/renderer_vulkan/vk_baked_state.h"
#include "video_core/renderer_vulkan/vk_gpu_timing.h"
#include <cstdio>
#include <chrono>
#include <cstring>
#ifdef __ANDROID__
#include <android/log.h>
#endif
#include <cstdlib>
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_render_pass_cache.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

constexpr u64 MAX_IN_FLIGHT_SUBMISSIONS = 8;

std::mutex Scheduler::submit_mutex;

Scheduler::Scheduler(const Instance& instance)
    : instance{instance}, master_semaphore{instance}, command_pool{instance, &master_semaphore} {
    LOG_INFO(Render_Vulkan, "[RENDER_END_ATTACHMENT_BARRIER] enabled={} default=1",
             RenderEndAttachmentBarrierEnabled() ? 1 : 0);
#if TRACY_GPU_ENABLED
    profiler_scope = reinterpret_cast<tracy::VkCtxScope*>(std::malloc(sizeof(tracy::VkCtxScope)));
#endif
    if (GpuTiming::Enabled()) {
        const auto physical = instance.GetPhysicalDevice();
        const auto props = physical.getProperties();
        const auto families = physical.getQueueFamilyProperties();
        const u32 family = instance.GetGraphicsQueueFamilyIndex();
        const bool supported = family < families.size() && families[family].timestampValidBits > 0;
        if (supported) {
            const vk::QueryPoolCreateInfo pool_ci{
                .queryType = vk::QueryType::eTimestamp,
                .queryCount = TIMING_SLOTS * 2,
            };
            auto [result, pool] = instance.GetDevice().createQueryPool(pool_ci);
            if (result == vk::Result::eSuccess) {
                timing_pool = pool;
                timing_period_ns = props.limits.timestampPeriod;
            }
        }
        LOG_WARNING(Render_Vulkan, "GPU timing {} (timestamp period {} ns)",
                    timing_pool ? "timestamps" : "completion watcher", timing_period_ns);
        if (!timing_pool) {
            watch_thread = std::jthread(std::bind_front(&Scheduler::CompletionWatcher, this));
        }
    }
    AllocateWorkerCommandBuffers();
    priority_pending_ops_thread =
        std::jthread(std::bind_front(&Scheduler::PriorityPendingOpsThread, this));
}

Scheduler::~Scheduler() {
    if (timing_pool) {
        instance.GetDevice().destroyQueryPool(timing_pool);
    }
#if TRACY_GPU_ENABLED
    std::free(profiler_scope);
#endif
}

namespace {
// LUMEN_TRACE_PASSES=S: after S seconds, log the next 400 passes (one frame or more) to logcat
// tag LumenPass: size, colour formats and load ops, depth, draws, and the site that ended it.
bool TracePassesNow() {
    static const long start_after = [] {
        const char* value = std::getenv("LUMEN_TRACE_PASSES");
        return value != nullptr ? std::strtol(value, nullptr, 10) : -1L;
    }();
    if (start_after < 0) {
        return false;
    }
    static const auto started = std::chrono::steady_clock::now();
    static int logged = 0;
    if (logged >= 400 ||
        std::chrono::steady_clock::now() - started < std::chrono::seconds(start_after)) {
        return false;
    }
    ++logged;
    return true;
}
} // namespace

void Scheduler::BeginRendering(const RenderState& new_state) {
    if (is_rendering && render_state == new_state) {
        return;
    }
    EndRendering();
    is_rendering = true;
    render_state = new_state;
    if (GpuTiming::Enabled()) {
        auto& t = GpuTiming::Get();
        t.passes.fetch_add(1, std::memory_order_relaxed);
        for (u32 i = 0; i < render_state.num_color_attachments; ++i) {
            const auto& cb = render_state.color_attachments[i];
            if (cb.image_view && !cb.is_clear) {
                t.color_loads.fetch_add(1, std::memory_order_relaxed);
            }
        }
        const auto& db = render_state.depth_stencil_attachment;
        if (db.has_depth && !db.depth_clear) {
            t.depth_loads.fetch_add(1, std::memory_order_relaxed);
        }
        char size[32];
        std::snprintf(size, sizeof(size), "%ux%u", render_state.width, render_state.height);
        GpuTiming::NoteTag("pass", size);
        if (render_state.num_color_attachments > 0 && timing_last_ended &&
            render_state.color_attachments[0].image_view == timing_last_ended) {
            t.reopens.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (instance.RenderPasses()) {
        BeginRenderPass();
        return;
    }

    std::array<vk::RenderingAttachmentInfo, 8> color_attachments;
    for (u32 i = 0; i < render_state.num_color_attachments; ++i) {
        const auto& cb = render_state.color_attachments[i];
        color_attachments[i] = vk::RenderingAttachmentInfo{
            .imageView = cb.image_view,
            .imageLayout = cb.image_layout,
            .loadOp = cb.is_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{.color = vk::ClearColorValue{.uint32 = cb.clear_value}},
        };
    }

    const auto& db = render_state.depth_stencil_attachment;
    const vk::RenderingAttachmentInfo depth_attachment = {
        .imageView = db.image_view,
        .imageLayout = db.image_layout,
        .loadOp = db.depth_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = render_state.depth_store,
        .clearValue =
            vk::ClearValue{.depthStencil = vk::ClearDepthStencilValue{.depth = std::bit_cast<float>(
                                                                          db.clear_value[0])}},
    };
    const vk::RenderingAttachmentInfo stencil_attachment = {
        .imageView = db.image_view,
        .imageLayout = db.image_layout,
        .loadOp = db.stencil_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = render_state.stencil_store,
        .clearValue = vk::ClearValue{.depthStencil =
                                         vk::ClearDepthStencilValue{.stencil = db.clear_value[1]}},
    };

    const vk::RenderingInfo rendering_info = {
        .renderArea =
            {
                .offset = {0, 0},
                .extent = {render_state.width, render_state.height},
            },
        .layerCount = render_state.num_layers,
        .colorAttachmentCount = render_state.num_color_attachments,
        .pColorAttachments = color_attachments.data(),
        .pDepthAttachment = db.has_depth ? &depth_attachment : nullptr,
        .pStencilAttachment = db.has_stencil ? &stencil_attachment : nullptr,
    };

    current_cmdbuf.beginRendering(rendering_info);
}

void Scheduler::BeginRenderPass() {
    // Mid-range tier: the begin above, expressed as a cached render pass and framebuffer. The
    // load ops follow the same clear flags, and the layouts stay whatever the barrier tracker
    // left the images in, so the pass itself transitions nothing. There is no continuation
    // across command buffers: a submit ends the pass and the next BeginRendering reopens it
    // with the caller's flags, exactly like the dynamic rendering path.
    RenderPassBegin begin{};
    begin.num_colors = render_state.num_color_attachments;
    // Experiment (LUMEN_DONTCARE_LOAD_MAX_PIXELS=N): passes no larger than N pixels skip loading
    // their colour targets. Post effects (blur, glow) redraw the whole target, so on a tiler the
    // load is pure bandwidth. Off by default: a pass that blends onto old content would lose it.
    static const u64 small_load_limit = [] {
        const char* value = std::getenv("LUMEN_DONTCARE_LOAD_MAX_PIXELS");
        return value ? std::strtoull(value, nullptr, 10) : 0ull;
    }();
    const bool skip_small_load =
        small_load_limit != 0 &&
        u64{render_state.width} * render_state.height <= small_load_limit;
    for (u32 i = 0; i < begin.num_colors; ++i) {
        const auto& cb = render_state.color_attachments[i];
        if (!cb.image_view) {
            continue; // VK_ATTACHMENT_UNUSED
        }
        ASSERT_MSG(cb.format != vk::Format::eUndefined,
                   "Mid-range tier: colour attachment {} has no format", i);
        begin.colors[i] = RenderPassAttachment{
            .view = cb.image_view,
            .format = cb.format,
            .samples = cb.samples == vk::SampleCountFlagBits{} ? vk::SampleCountFlagBits::e1
                                                                : cb.samples,
            .layout = cb.image_layout,
            .load_op = cb.is_clear       ? vk::AttachmentLoadOp::eClear
                       : skip_small_load ? vk::AttachmentLoadOp::eDontCare
                                         : vk::AttachmentLoadOp::eLoad,
            .store_op = vk::AttachmentStoreOp::eStore,
            .clear = vk::ClearValue{.color = vk::ClearColorValue{.uint32 = cb.clear_value}},
        };
    }

    // Dynamic rendering takes depth and stencil as two attachments over one view; a render
    // pass has a single depth/stencil attachment whose aspects carry their own ops. An aspect
    // the pass does not use is loaded and stored, so it survives as with a null attachment.
    const auto& db = render_state.depth_stencil_attachment;
    if (db.image_view && (db.has_depth || db.has_stencil)) {
        ASSERT_MSG(db.format != vk::Format::eUndefined,
                   "Mid-range tier: depth attachment has no format");
        begin.depth_stencil = RenderPassAttachment{
            .view = db.image_view,
            .format = db.format,
            .samples = db.samples == vk::SampleCountFlagBits{} ? vk::SampleCountFlagBits::e1
                                                                : db.samples,
            .layout = db.image_layout,
            .load_op = db.has_depth && db.depth_clear ? vk::AttachmentLoadOp::eClear
                                                      : vk::AttachmentLoadOp::eLoad,
            .store_op = db.has_depth ? render_state.depth_store : vk::AttachmentStoreOp::eStore,
            .stencil_load_op = db.has_stencil && db.stencil_clear ? vk::AttachmentLoadOp::eClear
                                                                  : vk::AttachmentLoadOp::eLoad,
            .stencil_store_op =
                db.has_stencil ? render_state.stencil_store : vk::AttachmentStoreOp::eStore,
            .clear = vk::ClearValue{.depthStencil =
                                        vk::ClearDepthStencilValue{
                                            .depth = std::bit_cast<float>(db.clear_value[0]),
                                            .stencil = db.clear_value[1],
                                        }},
        };
    }
    begin.extent = vk::Extent2D{render_state.width, render_state.height};
    begin.layers = render_state.num_layers;

    instance.RenderPasses()->Begin(current_cmdbuf, begin);
    render_pass_pairing.OnBegin();
}

void Scheduler::EndRendering(std::source_location caller) {
    if (!is_rendering) {
        return;
    }
    is_rendering = false;
    if (TracePassesNow()) {
        char line[512];
        int n = std::snprintf(line, sizeof(line), "%ux%u draws=%u end=%s:%u |", render_state.width,
                              render_state.height, trace_pass_draws,
                              std::strrchr(caller.file_name(), '/') ? std::strrchr(caller.file_name(), '/') + 1
                                                                   : caller.file_name(),
                              caller.line());
        for (u32 i = 0; i < render_state.num_color_attachments && n > 0 && n < 480; ++i) {
            const auto& cb = render_state.color_attachments[i];
            if (cb.image_view) {
                n += std::snprintf(line + n, sizeof(line) - n, " c%u:f%d:%s:%llx", i, int(cb.format),
                                   cb.is_clear ? "clr" : "load",
                                   static_cast<unsigned long long>(
                                       reinterpret_cast<uintptr_t>(static_cast<VkImageView>(cb.image_view))) & 0xffffff);
            }
        }
        const auto& db = render_state.depth_stencil_attachment;
        if (db.image_view && n > 0 && n < 480) {
            std::snprintf(line + n, sizeof(line) - n, " d:f%d:%s:%s:%llx", int(db.format),
                          db.depth_clear ? "clr" : "load",
                          render_state.depth_store == vk::AttachmentStoreOp::eStore ? "store" : "nostore",
                          static_cast<unsigned long long>(
                              reinterpret_cast<uintptr_t>(static_cast<VkImageView>(db.image_view))) & 0xffffff);
        }
#ifdef __ANDROID__
        __android_log_write(ANDROID_LOG_INFO, "LumenPass", line);
#endif
    }
    trace_pass_draws = 0;
    if (GpuTiming::Enabled()) {
        GpuTiming::NoteEnd(caller.file_name(), caller.line());
        timing_last_ended = render_state.num_color_attachments > 0
                                ? render_state.color_attachments[0].image_view
                                : vk::ImageView{};
    }
    if (!instance.RenderPasses()) {
        current_cmdbuf.endRendering();
    } else if (render_pass_pairing.OnEnd()) {
        RenderPassCache::End(current_cmdbuf);
    } else {
        // Recording an end without a begin in this command buffer crashes some drivers.
        LOG_ERROR(Render_Vulkan, "Mid-range tier: render pass end without a begin dropped");
    }
    if (mobile_destination) {
        PublishMobileColorTarget();
    }
    if (!RenderEndAttachmentBarrierEnabled()) {
        return;
    }
    bool has_color = false;
    for (u32 i = 0; i < render_state.num_color_attachments; ++i) {
        has_color |= bool(render_state.color_attachments[i].image_view);
    }
    const auto& depth = render_state.depth_stencil_attachment;
    const bool has_depth_stencil = depth.image_view && (depth.has_depth || depth.has_stencil);
    if (const auto barrier = GetRenderEndAttachmentBarrier(has_color, has_depth_stencil)) {
        current_cmdbuf.pipelineBarrier2(vk::DependencyInfo{
            .memoryBarrierCount = 1,
            .pMemoryBarriers = &*barrier,
        });
    }
}

void Scheduler::Flush(SubmitInfo& info) {
    // When flushing, we only send data to the driver; no waiting is necessary.
    SubmitExecution(info);
}

void Scheduler::Flush() {
    SubmitInfo info{};
    Flush(info);
}

void Scheduler::Finish(std::source_location caller) {
    const bool timed = GpuTiming::Enabled();
    const auto start = timed ? std::chrono::steady_clock::now()
                             : std::chrono::steady_clock::time_point{};
    // When finishing, we need to wait for the submission to have executed on the device.
    const u64 presubmit_tick = CurrentTick();
    SubmitInfo info{};
    SubmitExecution(info);
    Wait(presubmit_tick);
    PopPendingOperations();
    if (timed) {
        const u64 ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                            std::chrono::steady_clock::now() - start)
                                            .count());
        GpuTiming::Get().finishes.fetch_add(1, std::memory_order_relaxed);
        GpuTiming::Get().finish_ns.fetch_add(ns, std::memory_order_relaxed);
        GpuTiming::NoteFinish(caller.file_name(), caller.line(), ns);
    }
}

void Scheduler::Wait(u64 tick) {
    if (tick >= master_semaphore.CurrentTick()) {
        // Make sure we are not waiting for the current tick without signalling
        SubmitInfo info{};
        Flush(info);
    }
    master_semaphore.Wait(tick);
}

void Scheduler::Wait(vk::Event event, u64 tick) {
    if (tick >= master_semaphore.CurrentTick()) {
        Flush();
    }
    const auto start = std::chrono::steady_clock::now();
    const auto device = instance.GetDevice();
    while (device.getEventStatus(event) != vk::Result::eEventSet) {
        if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds{250}) {
            master_semaphore.Wait(tick);
            break;
        }
        std::this_thread::yield();
    }
}

void Scheduler::MaybeFlush() {
    if (pending_commands < 192 || is_rendering) {
        ++pending_commands;
        return;
    }
    Flush();
}

void Scheduler::PopPendingOperations() {
    std::scoped_lock lock{pending_ops_mutex};
    if (processing_pending_ops) {
        return;
    }
    ++processing_pending_ops;
    SCOPE_EXIT { --processing_pending_ops; };
    while (!pending_ops.empty() && master_semaphore.IsFree(pending_ops.front().gpu_tick)) {
        pending_ops.front().callback();
        pending_ops.pop();
    }
}

void Scheduler::AllocateWorkerCommandBuffers() {
    const vk::CommandBufferBeginInfo begin_info = {
        .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
    };

    current_cmdbuf = command_pool.Commit();
    render_pass_pairing.OnSwap();
    Check(current_cmdbuf.begin(begin_info));

    // Invalidate dynamic state so it gets applied to the new command buffer.
    dynamic_state.Invalidate();

    if (timing_pool) {
        timing_current = timing_next;
        timing_next = (timing_next + 1) % TIMING_SLOTS;
        timing_ticks[timing_current] = 0;
        current_cmdbuf.resetQueryPool(timing_pool, timing_current * 2, 2);
        current_cmdbuf.writeTimestamp(vk::PipelineStageFlagBits::eTopOfPipe, timing_pool,
                                      timing_current * 2);
    }

#if TRACY_GPU_ENABLED
    auto* profiler_ctx = instance.GetProfilerContext();
    if (profiler_ctx) {
        static const auto scope_loc =
            GPU_SCOPE_LOCATION("Guest Frame", MarkersPalette::GpuMarkerColor);
        new (profiler_scope) tracy::VkCtxScope{profiler_ctx, &scope_loc, current_cmdbuf, true};
    }
#endif
}

void Scheduler::SubmitExecution(SubmitInfo& info) {
    std::scoped_lock lk{submit_mutex};
    const u64 signal_value = master_semaphore.NextTick();
    if (signal_value > MAX_IN_FLIGHT_SUBMISSIONS) {
        if (GpuTiming::Enabled()) {
            const auto start = std::chrono::steady_clock::now();
            master_semaphore.Wait(signal_value - MAX_IN_FLIGHT_SUBMISSIONS);
            GpuTiming::Get().inflight_wait_ns.fetch_add(
                static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now() - start)
                                     .count()),
                std::memory_order_relaxed);
        } else {
            master_semaphore.Wait(signal_value - MAX_IN_FLIGHT_SUBMISSIONS);
        }
    }

#if TRACY_GPU_ENABLED
    auto* profiler_ctx = instance.GetProfilerContext();
    if (profiler_ctx) {
        profiler_scope->~VkCtxScope();
        TracyVkCollect(profiler_ctx, current_cmdbuf);
    }
#endif

    EndRendering();
    if (timing_pool) {
        current_cmdbuf.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, timing_pool,
                                      timing_current * 2 + 1);
        timing_ticks[timing_current] = signal_value;
    }
    Check<"end command buffer">(current_cmdbuf.end());
    pending_commands = 0;

    const vk::Semaphore timeline = master_semaphore.Handle();
    info.AddSignal(timeline, signal_value);

    const vk::TimelineSemaphoreSubmitInfo timeline_si = {
        .waitSemaphoreValueCount = info.num_wait_semas,
        .pWaitSemaphoreValues = info.wait_ticks.data(),
        .signalSemaphoreValueCount = info.num_signal_semas,
        .pSignalSemaphoreValues = info.signal_ticks.data(),
    };

    const vk::SubmitInfo submit_info = {
        .pNext = &timeline_si,
        .waitSemaphoreCount = info.num_wait_semas,
        .pWaitSemaphores = info.wait_semas.data(),
        .pWaitDstStageMask = info.wait_stages.data(),
        .commandBufferCount = 1U,
        .pCommandBuffers = &current_cmdbuf,
        .signalSemaphoreCount = info.num_signal_semas,
        .pSignalSemaphores = info.signal_semas.data(),
    };

    ImGui::Core::TextureManager::Submit();
    auto submit_result = instance.GetGraphicsQueue().submit(submit_info, info.fence);
    // Failed submissions never signal the timeline/fence. Surface every error
    // before allocating further work or waiting forever for its completion.
    Check<"submit command buffer">(submit_result);

    AllocateWorkerCommandBuffers();

    if (GpuTiming::Enabled()) {
        GpuTiming::Get().submits.fetch_add(1, std::memory_order_relaxed);
        if (!timing_pool && watch_thread.joinable()) {
            const u64 now = static_cast<u64>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
            {
                std::scoped_lock lock{watch_mutex};
                watch_queue.emplace(signal_value, now);
            }
            watch_cv.notify_one();
        }
        HarvestTimings();
        GpuTiming::MaybeReport();
    }

    // Apply pending operations
    PopPendingOperations();
}

void Scheduler::CompletionWatcher(std::stop_token stoken) {
    Common::SetCurrentThreadName("Lumen:GpuTiming");
    const auto device = instance.GetDevice();
    u64 last_done = 0;
    while (!stoken.stop_requested()) {
        std::pair<u64, u64> item;
        {
            std::unique_lock lock{watch_mutex};
            watch_cv.wait(lock, stoken, [this] { return !watch_queue.empty(); });
            if (stoken.stop_requested()) {
                return;
            }
            item = watch_queue.front();
            watch_queue.pop();
        }
        const vk::Semaphore semaphore = master_semaphore.Handle();
        const vk::SemaphoreWaitInfo wait_info{
            .semaphoreCount = 1,
            .pSemaphores = &semaphore,
            .pValues = &item.first,
        };
        vk::Result result;
        do {
            result = device.waitSemaphores(&wait_info, 100'000'000);
        } while (result == vk::Result::eTimeout && !stoken.stop_requested());
        if (result != vk::Result::eSuccess) {
            continue;
        }
        const u64 done = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                              std::chrono::steady_clock::now().time_since_epoch())
                                              .count());
        const u64 began = std::max(item.second, last_done);
        if (done > began) {
            GpuTiming::Get().gpu_busy_ns.fetch_add(done - began, std::memory_order_relaxed);
        }
        last_done = done;
    }
}

void Scheduler::HarvestTimings() {
    if (!timing_pool) {
        return;
    }
    const auto device = instance.GetDevice();
    for (u32 slot = 0; slot < TIMING_SLOTS; ++slot) {
        const u64 tick = timing_ticks[slot];
        if (tick == 0 || slot == timing_current || !master_semaphore.IsFree(tick)) {
            continue;
        }
        timing_ticks[slot] = 0;
        u64 stamps[2]{};
        const auto result = device.getQueryPoolResults(timing_pool, slot * 2, 2, sizeof(stamps),
                                                       stamps, sizeof(u64),
                                                       vk::QueryResultFlagBits::e64);
        if (result == vk::Result::eSuccess && stamps[1] > stamps[0]) {
            GpuTiming::Get().gpu_busy_ns.fetch_add(
                static_cast<u64>(static_cast<double>(stamps[1] - stamps[0]) * timing_period_ns),
                std::memory_order_relaxed);
        }
    }
}

void Scheduler::PriorityPendingOpsThread(std::stop_token stoken) {
    Common::SetCurrentThreadName("Lumen:GpuSchedPriorityPendingOpsRunner");

    while (!stoken.stop_requested()) {
        PendingOp op;
        {
            std::unique_lock lk(priority_pending_ops_mutex);
            priority_pending_ops_cv.wait(lk, stoken,
                                         [this] { return !priority_pending_ops.empty(); });
            if (stoken.stop_requested()) {
                break;
            }

            op = std::move(priority_pending_ops.front());
            priority_pending_ops.pop();
        }

        master_semaphore.Wait(op.gpu_tick);
        if (stoken.stop_requested()) {
            break;
        }

        op.callback();
    }
}

void DynamicState::Commit(const Instance& instance, const vk::CommandBuffer& cmdbuf) {
    // Mid-range tier: the state extended dynamic state (2) would set here is baked into the
    // pipelines (GraphicsPipelineKey::baked) and its entry points are null. Its dirty flags are
    // still cleared; the values stay tracked for diagnostics and the masks that depend on them.
    const bool eds1 = !BakesExtendedDynamicState();
    const bool eds2 = !BakesExtendedDynamicState2();
    if (dirty_state.viewports) {
        dirty_state.viewports = false;
        if (eds1) {
            cmdbuf.setViewportWithCount(viewports);
        } else if (!viewports.empty()) {
            // Baked pipelines declare one viewport.
            cmdbuf.setViewport(0, viewports.front());
        }
    }
    if (dirty_state.scissors) {
        dirty_state.scissors = false;
        if (eds1) {
            cmdbuf.setScissorWithCount(scissors);
        } else if (!scissors.empty()) {
            cmdbuf.setScissor(0, scissors.front());
        }
    }
    if (dirty_state.depth_test_enabled) {
        dirty_state.depth_test_enabled = false;
        if (eds1) {
            cmdbuf.setDepthTestEnable(depth_test_enabled);
        }
    }
    if (dirty_state.depth_write_enabled) {
        dirty_state.depth_write_enabled = false;
        // Note that this must be set in a command buffer even if depth test is disabled.
        if (eds1) {
            cmdbuf.setDepthWriteEnable(depth_write_enabled);
        }
    }
    if (depth_test_enabled && dirty_state.depth_compare_op) {
        dirty_state.depth_compare_op = false;
        if (eds1) {
            cmdbuf.setDepthCompareOp(depth_compare_op);
        }
    }
    if (dirty_state.depth_bounds_test_enabled) {
        dirty_state.depth_bounds_test_enabled = false;
        if (eds1 && instance.IsDepthBoundsSupported()) {
            cmdbuf.setDepthBoundsTestEnable(depth_bounds_test_enabled);
        }
    }
    if (depth_bounds_test_enabled && dirty_state.depth_bounds) {
        dirty_state.depth_bounds = false;
        if (instance.IsDepthBoundsSupported()) {
            cmdbuf.setDepthBounds(depth_bounds_min, depth_bounds_max);
        }
    }
    if (dirty_state.depth_bias_enabled) {
        dirty_state.depth_bias_enabled = false;
        if (eds2) {
            cmdbuf.setDepthBiasEnable(depth_bias_enabled);
        }
    }
    if (depth_bias_enabled && dirty_state.depth_bias) {
        dirty_state.depth_bias = false;
        cmdbuf.setDepthBias(depth_bias_constant, depth_bias_clamp, depth_bias_slope);
    }
    if (dirty_state.stencil_test_enabled) {
        dirty_state.stencil_test_enabled = false;
        if (eds1) {
            cmdbuf.setStencilTestEnable(stencil_test_enabled);
        }
    }
    if (stencil_test_enabled) {
        if (!eds1) {
            dirty_state.stencil_front_ops = false;
            dirty_state.stencil_back_ops = false;
        } else if (dirty_state.stencil_front_ops && dirty_state.stencil_back_ops &&
                   stencil_front_ops == stencil_back_ops) {
            dirty_state.stencil_front_ops = false;
            dirty_state.stencil_back_ops = false;
            cmdbuf.setStencilOp(vk::StencilFaceFlagBits::eFrontAndBack, stencil_front_ops.fail_op,
                                stencil_front_ops.pass_op, stencil_front_ops.depth_fail_op,
                                stencil_front_ops.compare_op);
        } else {
            if (dirty_state.stencil_front_ops) {
                dirty_state.stencil_front_ops = false;
                cmdbuf.setStencilOp(vk::StencilFaceFlagBits::eFront, stencil_front_ops.fail_op,
                                    stencil_front_ops.pass_op, stencil_front_ops.depth_fail_op,
                                    stencil_front_ops.compare_op);
            }
            if (dirty_state.stencil_back_ops) {
                dirty_state.stencil_back_ops = false;
                cmdbuf.setStencilOp(vk::StencilFaceFlagBits::eBack, stencil_back_ops.fail_op,
                                    stencil_back_ops.pass_op, stencil_back_ops.depth_fail_op,
                                    stencil_back_ops.compare_op);
            }
        }
        if (dirty_state.stencil_front_reference && dirty_state.stencil_back_reference &&
            stencil_front_reference == stencil_back_reference) {
            dirty_state.stencil_front_reference = false;
            dirty_state.stencil_back_reference = false;
            cmdbuf.setStencilReference(vk::StencilFaceFlagBits::eFrontAndBack,
                                       stencil_front_reference);
        } else {
            if (dirty_state.stencil_front_reference) {
                dirty_state.stencil_front_reference = false;
                cmdbuf.setStencilReference(vk::StencilFaceFlagBits::eFront,
                                           stencil_front_reference);
            }
            if (dirty_state.stencil_back_reference) {
                dirty_state.stencil_back_reference = false;
                cmdbuf.setStencilReference(vk::StencilFaceFlagBits::eBack, stencil_back_reference);
            }
        }
        if (dirty_state.stencil_front_write_mask && dirty_state.stencil_back_write_mask &&
            stencil_front_write_mask == stencil_back_write_mask) {
            dirty_state.stencil_front_write_mask = false;
            dirty_state.stencil_back_write_mask = false;
            cmdbuf.setStencilWriteMask(vk::StencilFaceFlagBits::eFrontAndBack,
                                       stencil_front_write_mask);
        } else {
            if (dirty_state.stencil_front_write_mask) {
                dirty_state.stencil_front_write_mask = false;
                cmdbuf.setStencilWriteMask(vk::StencilFaceFlagBits::eFront,
                                           stencil_front_write_mask);
            }
            if (dirty_state.stencil_back_write_mask) {
                dirty_state.stencil_back_write_mask = false;
                cmdbuf.setStencilWriteMask(vk::StencilFaceFlagBits::eBack, stencil_back_write_mask);
            }
        }
        if (dirty_state.stencil_front_compare_mask && dirty_state.stencil_back_compare_mask &&
            stencil_front_compare_mask == stencil_back_compare_mask) {
            dirty_state.stencil_front_compare_mask = false;
            dirty_state.stencil_back_compare_mask = false;
            cmdbuf.setStencilCompareMask(vk::StencilFaceFlagBits::eFrontAndBack,
                                         stencil_front_compare_mask);
        } else {
            if (dirty_state.stencil_front_compare_mask) {
                dirty_state.stencil_front_compare_mask = false;
                cmdbuf.setStencilCompareMask(vk::StencilFaceFlagBits::eFront,
                                             stencil_front_compare_mask);
            }
            if (dirty_state.stencil_back_compare_mask) {
                dirty_state.stencil_back_compare_mask = false;
                cmdbuf.setStencilCompareMask(vk::StencilFaceFlagBits::eBack,
                                             stencil_back_compare_mask);
            }
        }
    }
    if (dirty_state.primitive_restart_enable) {
        dirty_state.primitive_restart_enable = false;
        if (eds2) {
            cmdbuf.setPrimitiveRestartEnable(primitive_restart_enable);
        }
    }
    if (dirty_state.rasterizer_discard_enable) {
        dirty_state.rasterizer_discard_enable = false;
        if (eds2) {
            cmdbuf.setRasterizerDiscardEnable(rasterizer_discard_enable);
        }
    }
    if (dirty_state.cull_mode) {
        dirty_state.cull_mode = false;
        if (eds1) {
            cmdbuf.setCullMode(cull_mode);
        }
    }
    if (dirty_state.front_face) {
        dirty_state.front_face = false;
        if (eds1) {
            cmdbuf.setFrontFace(front_face);
        }
    }
    if (dirty_state.blend_constants) {
        dirty_state.blend_constants = false;
        cmdbuf.setBlendConstants(blend_constants.data());
    }
    if (dirty_state.color_write_masks) {
        dirty_state.color_write_masks = false;
        if (instance.IsDynamicColorWriteMaskSupported()) {
            cmdbuf.setColorWriteMaskEXT(0, color_write_masks);
        }
    }
    if (dirty_state.line_width) {
        dirty_state.line_width = false;
        cmdbuf.setLineWidth(line_width);
    }
    if (dirty_state.feedback_loop_enabled && instance.IsAttachmentFeedbackLoopLayoutSupported()) {
        dirty_state.feedback_loop_enabled = false;
        cmdbuf.setAttachmentFeedbackLoopEnableEXT(feedback_loop_enabled
                                                      ? vk::ImageAspectFlagBits::eColor
                                                      : vk::ImageAspectFlagBits::eNone);
    }
}

} // namespace Vulkan
