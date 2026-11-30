// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_driver_pipeline_cache_storage.h"

namespace Vulkan {

class Instance;

class DriverPipelineCache {
public:
    explicit DriverPipelineCache(const Instance& instance);
    ~DriverPipelineCache();

    vk::PipelineCache operator*() const {
        return *cache;
    }

    /// The cache compute pipelines are created with. On PowerVR it is a separate cache that is
    /// never seeded from disk and never saved: the driver faults creating a compute pipeline
    /// from a cache restored with saved data (graphics pipelines restore fine), so without it
    /// every launch after the first crashes. Elsewhere it is the main cache.
    /// LUMEN_COMPUTE_SEEDED_CACHE=1 forces the main cache, =0 the separate one.
    vk::PipelineCache Compute() const {
        return compute_cache ? *compute_cache : *cache;
    }

    [[nodiscard]] auto Lock() {
        return access.Lock();
    }

    void MarkDirty();
    void Stop();

private:
    bool Checkpoint() noexcept;

    vk::Device device;
    vk::UniquePipelineCache cache;
    vk::UniquePipelineCache compute_cache;
    DriverCacheStorage::Identity identity;
    std::filesystem::path path;
    std::size_t last_size{};
    std::uint64_t last_hash{};
    DriverCacheStorage::CacheAccess access;
    std::unique_ptr<DriverCacheStorage::CheckpointWorker> worker;
};

} // namespace Vulkan
