// SPDX-FileCopyrightText: Copyright 2026 PS4 Mid-range contributors
// SPDX-License-Identifier: GPL-2.0-only

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#ifdef __ANDROID__
#include <android/log.h>
#endif

#include "video_core/renderer_vulkan/vk_gpu_timing.h"

namespace Vulkan::GpuTiming {

namespace {
std::mutex g_sites_mutex;
std::map<std::string, std::pair<u64, u64>> g_sites; // site -> (count, ns)
std::map<std::string, u64> g_end_sites;              // site -> render passes ended there
std::map<std::string, u64> g_tags;                   // "group:tag" -> count

std::string SiteName(const char* file, unsigned line) {
    const char* base = std::strrchr(file, '/');
    return std::string(base ? base + 1 : file) + ":" + std::to_string(line);
}
std::atomic<u64> g_window_start{0};

u64 NowNs() {
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count());
}

void Print(const char* text) {
#ifdef __ANDROID__
    __android_log_write(ANDROID_LOG_INFO, "LumenPerf", text);
#else
    std::fprintf(stderr, "LumenPerf %s\n", text);
#endif
}
} // namespace

bool Enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("LUMEN_GPU_TIMING");
        return value && value[0] == '1';
    }();
    return enabled;
}

Counters& Get() {
    static Counters counters;
    return counters;
}

void NoteFinish(const char* file, unsigned line, u64 ns) {
    const char* base = std::strrchr(file, '/');
    std::string site = std::string(base ? base + 1 : file) + ":" + std::to_string(line);
    std::scoped_lock lock{g_sites_mutex};
    auto& entry = g_sites[site];
    ++entry.first;
    entry.second += ns;
}

void NoteEnd(const char* file, unsigned line) {
    std::scoped_lock lock{g_sites_mutex};
    ++g_end_sites[SiteName(file, line)];
}

void NoteTag(const char* group, const char* tag) {
    std::scoped_lock lock{g_sites_mutex};
    ++g_tags[std::string(group) + ":" + tag];
}

void MaybeReport() {
    const u64 now = NowNs();
    u64 start = g_window_start.load(std::memory_order_relaxed);
    if (start == 0) {
        g_window_start.compare_exchange_strong(start, now);
        return;
    }
    if (now - start < 1'000'000'000ull ||
        !g_window_start.compare_exchange_strong(start, now)) {
        return;
    }
    auto& c = Get();
    const double seconds = static_cast<double>(now - start) / 1e9;
    const auto ms = [&](std::atomic<u64>& v) { return static_cast<double>(v.exchange(0)) / 1e6 / seconds; };
    const double gpu = ms(c.gpu_busy_ns);
    const double wait = ms(c.cpu_wait_ns);
    const double inflight = ms(c.inflight_wait_ns);
    const double finish = ms(c.finish_ns);
    const u64 waits = c.waits.exchange(0);
    const u64 submits = c.submits.exchange(0);
    const u64 finishes = c.finishes.exchange(0);
    const u64 passes = c.passes.exchange(0);
    const u64 color_loads = c.color_loads.exchange(0);
    const u64 depth_loads = c.depth_loads.exchange(0);
    const u64 reopens = c.reopens.exchange(0);

    std::string sites;
    {
        std::scoped_lock lock{g_sites_mutex};
        for (const auto& [site, data] : g_sites) {
            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), " %s=%llux/%.1fms", site.c_str(),
                          static_cast<unsigned long long>(data.first),
                          static_cast<double>(data.second) / 1e6);
            sites += buffer;
        }
        g_sites.clear();
        if (!g_end_sites.empty()) {
            sites += " ends:";
            for (const auto& [site, count] : g_end_sites) {
                char buffer[96];
                std::snprintf(buffer, sizeof(buffer), " %s=%llu", site.c_str(),
                              static_cast<unsigned long long>(count));
                sites += buffer;
            }
            g_end_sites.clear();
        }
        for (const auto& [tag, count] : g_tags) {
            if (count < 5) {
                continue; // keep the line short: only what happens every second or so
            }
            char buffer[96];
            std::snprintf(buffer, sizeof(buffer), " %s=%llu", tag.c_str(),
                          static_cast<unsigned long long>(count));
            sites += buffer;
        }
        g_tags.clear();
    }
    char line[2048];
    std::snprintf(line, sizeof(line),
                  "per_s gpu_busy=%.1fms submits=%llu cpu_wait=%.1fms (%llu waits) "
                  "inflight_wait=%.1fms finish=%llu/%.1fms passes=%llu color_loads=%llu "
                  "depth_loads=%llu reopens=%llu%s",
                  gpu, static_cast<unsigned long long>(submits), wait,
                  static_cast<unsigned long long>(waits), inflight,
                  static_cast<unsigned long long>(finishes), finish,
                  static_cast<unsigned long long>(passes),
                  static_cast<unsigned long long>(color_loads),
                  static_cast<unsigned long long>(depth_loads),
                  static_cast<unsigned long long>(reopens), sites.c_str());
    Print(line);
}

} // namespace Vulkan::GpuTiming
