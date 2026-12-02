// SPDX-FileCopyrightText: Copyright 2026 PS4 Mid-range contributors
// SPDX-License-Identifier: GPL-2.0-only

#pragma once

#include <atomic>

#include "common/types.h"

// Where each frame's time goes, once per second, when LUMEN_GPU_TIMING=1:
//   gpu_busy   time the GPU spent executing submitted command buffers (timestamps)
//   cpu_wait   time host threads blocked on the GPU timeline
//   finish     full CPU-GPU syncs (Scheduler::Finish), per call site
// Printed to logcat under the tag LumenPerf, independent of the log filter.
namespace Vulkan::GpuTiming {

bool Enabled();

struct Counters {
    std::atomic<u64> gpu_busy_ns{0};
    std::atomic<u64> cpu_wait_ns{0};
    std::atomic<u64> waits{0};
    std::atomic<u64> inflight_wait_ns{0};
    std::atomic<u64> submits{0};
    std::atomic<u64> finish_ns{0};
    std::atomic<u64> finishes{0};
    std::atomic<u64> passes{0};          // render passes begun
    std::atomic<u64> color_loads{0};     // colour attachments begun with LOAD (not clear)
    std::atomic<u64> depth_loads{0};     // depth begun with LOAD
    std::atomic<u64> reopens{0};         // pass begun on the same colour target the last one ended on
};

Counters& Get();

/// Records one Scheduler::Finish from `file:line` that took `ns`.
void NoteFinish(const char* file, unsigned line, u64 ns);

/// Records which call site ended a render pass.
void NoteEnd(const char* file, unsigned line);

/// Counts a named event (pass sizes "1920x1080", layout transitions "attachment>sampled").
void NoteTag(const char* group, const char* tag);

/// Prints and resets the counters when a second has passed.
void MaybeReport();

} // namespace Vulkan::GpuTiming
