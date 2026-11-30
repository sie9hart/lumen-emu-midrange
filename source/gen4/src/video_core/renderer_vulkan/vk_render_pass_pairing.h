// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <cstdint>

namespace Vulkan {

/// Mid-range tier: bookkeeping of the render passes recorded into the current command buffer.
/// vkCmdEndRenderPass without a matching vkCmdBeginRenderPass in the same command buffer makes
/// some drivers dereference a null subpass, so the scheduler asks OnEnd() before recording one
/// and drops (and reports) an end that has no begin. Pure logic, no Vulkan calls.
class RenderPassPairing {
public:
    /// A new command buffer starts with no open pass.
    void OnSwap() {
        depth.store(0, std::memory_order_relaxed);
    }

    /// A begin was recorded. Returns the new depth (> 0 means a pass is open).
    std::uint32_t OnBegin() {
        return depth.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    /// An end is about to be recorded. Returns false when the current command buffer has no
    /// open pass; the caller must then skip the end.
    bool OnEnd() {
        if (depth.load(std::memory_order_relaxed) == 0) {
            return false;
        }
        depth.fetch_sub(1, std::memory_order_relaxed);
        return true;
    }

    [[nodiscard]] std::uint32_t Depth() const {
        return depth.load(std::memory_order_relaxed);
    }

private:
    std::atomic<std::uint32_t> depth{0};
};

} // namespace Vulkan
