// SPDX-FileCopyrightText: Copyright 2026 PS4 Mid-range contributors
// SPDX-License-Identifier: GPL-2.0-only

// libSceUlt: the waiting-queue pools and mutexes that games such as UbiArt titles use from
// ordinary threads. User-level threads themselves are not implemented. Behaviour and error codes
// follow open-source emulators (AnyPS5, fpPS4, sharpemu, RPCS3's Vita libult); the objects the
// game passes in are opaque 256-byte blocks, so all state lives in host tables keyed by their
// guest address and nothing is written into them.

#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "common/logging/log.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/kernel/sync/semaphore.h"
#include "core/libraries/libs.h"
#include "core/libraries/ult/ult.h"
#ifdef LUMEN_GEN4_ENABLE_FEX_GUEST_CPU
#include "core/guest_cpu/hle_call_adapter.h"
#endif

namespace Libraries::Ult {

constexpr s32 ORBIS_ULT_ERROR_NULL = static_cast<s32>(0x80810001);
constexpr s32 ORBIS_ULT_ERROR_ALIGNMENT = static_cast<s32>(0x80810002);
constexpr s32 ORBIS_ULT_ERROR_INVALID = static_cast<s32>(0x80810004);
constexpr s32 ORBIS_ULT_ERROR_PERMISSION = static_cast<s32>(0x80810005);
constexpr s32 ORBIS_ULT_ERROR_STATE = static_cast<s32>(0x80810006);

constexpr std::size_t kOptParamSize = 128;
constexpr u32 kOptMagic[3] = {0x6C696275, 0x6C746D61, 0x67696300}; // "libultmagic\0"
constexpr u32 kMutexAttrRecursive = 1;

namespace {

bool Readable(const void* p, std::size_t size) {
#ifdef LUMEN_GEN4_ENABLE_FEX_GUEST_CPU
    return Core::GuestCpu::ValidateHlePointer(p, size, false);
#else
    return p != nullptr;
#endif
}

bool Writable(void* p, std::size_t size) {
#ifdef LUMEN_GEN4_ENABLE_FEX_GUEST_CPU
    return Core::GuestCpu::ValidateHlePointer(p, size, true);
#else
    return p != nullptr;
#endif
}

bool Aligned8(const void* p) {
    return (reinterpret_cast<uintptr_t>(p) & 7) == 0;
}

std::string GuestName(const char* name) {
    if (!name || !Readable(name, 1)) {
        return {};
    }
    return std::string(name, strnlen(name, 31));
}

// Identity of the calling guest thread: every guest thread runs on its own host thread.
const void* Self() {
    thread_local char identity;
    return &identity;
}

struct UltMutex {
    explicit UltMutex(std::string n, bool r) : name(std::move(n)), recursive(r) {}
    Libraries::Kernel::Semaphore<1> sem{1};
    std::atomic<const void*> owner{nullptr};
    u32 depth = 0; // only touched by the owner
    std::string name;
    bool recursive;
};

std::mutex g_lock;
std::unordered_set<uintptr_t> g_pools;
std::unordered_map<uintptr_t, std::shared_ptr<UltMutex>> g_mutexes;

std::shared_ptr<UltMutex> FindMutex(const void* mutex) {
    std::scoped_lock lock{g_lock};
    const auto it = g_mutexes.find(reinterpret_cast<uintptr_t>(mutex));
    return it == g_mutexes.end() ? nullptr : it->second;
}

} // namespace

s32 PS4_SYSV_ABI sceUltInitialize() {
    LOG_INFO(Lib_Ult, "called");
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceUltFinalize() {
    LOG_INFO(Lib_Ult, "called");
    std::scoped_lock lock{g_lock};
    g_mutexes.clear();
    g_pools.clear();
    return ORBIS_OK;
}

// The work area is never touched; the size only has to be sane, since games allocate it.
u64 PS4_SYSV_ABI sceUltWaitingQueueResourcePoolGetWorkAreaSize(u32 num_threads,
                                                               u32 num_sync_objects) {
    const u64 size = 32ull * (u64{num_sync_objects} + 2ull * num_threads + 2ull);
    LOG_INFO(Lib_Ult, "threads={} sync_objects={} -> {:#x}", num_threads, num_sync_objects, size);
    return size;
}

s32 PS4_SYSV_ABI _sceUltWaitingQueueResourcePoolCreate(void* pool, const char* name,
                                                       u32 num_threads, u32 num_sync_objects,
                                                       void* work_area, const void* opt_param) {
    if (!pool || !name || !work_area) {
        return ORBIS_ULT_ERROR_NULL;
    }
    if (!Aligned8(pool) || !Aligned8(work_area) || (opt_param && !Aligned8(opt_param))) {
        return ORBIS_ULT_ERROR_ALIGNMENT;
    }
    if (num_threads == 0 || num_sync_objects == 0) {
        return ORBIS_ULT_ERROR_INVALID;
    }
    LOG_INFO(Lib_Ult, "pool={} name='{}' threads={} sync_objects={}", fmt::ptr(pool),
             GuestName(name), num_threads, num_sync_objects);
    std::scoped_lock lock{g_lock};
    g_pools.insert(reinterpret_cast<uintptr_t>(pool));
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceUltWaitingQueueResourcePoolDestroy(void* pool) {
    if (!pool) {
        return ORBIS_ULT_ERROR_NULL;
    }
    std::scoped_lock lock{g_lock};
    if (g_pools.erase(reinterpret_cast<uintptr_t>(pool)) == 0) {
        return ORBIS_ULT_ERROR_STATE;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI _sceUltMutexOptParamInitialize(void* opt_param, u32 build_version) {
    if (!opt_param) {
        return ORBIS_ULT_ERROR_NULL;
    }
    if (!Aligned8(opt_param)) {
        return ORBIS_ULT_ERROR_ALIGNMENT;
    }
    if (!Writable(opt_param, kOptParamSize)) {
        return ORBIS_ULT_ERROR_INVALID;
    }
    u32 words[kOptParamSize / 4] = {};
    words[0] = kOptMagic[0];
    words[1] = kOptMagic[1];
    words[2] = kOptMagic[2];
    words[3] = build_version;
    std::memcpy(opt_param, words, sizeof(words));
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI _sceUltMutexCreate(void* mutex, const char* name, void* pool,
                                    const void* opt_param) {
    if (!mutex || !name || !pool) {
        return ORBIS_ULT_ERROR_NULL;
    }
    if (!Aligned8(mutex) || !Aligned8(pool) || (opt_param && !Aligned8(opt_param))) {
        return ORBIS_ULT_ERROR_ALIGNMENT;
    }
    u32 attribute = 0;
    if (opt_param) {
        if (!Readable(opt_param, kOptParamSize)) {
            return ORBIS_ULT_ERROR_INVALID;
        }
        u32 words[kOptParamSize / 4];
        std::memcpy(words, opt_param, sizeof(words));
        if (words[0] != kOptMagic[0] || words[1] != kOptMagic[1] || words[2] != kOptMagic[2]) {
            return ORBIS_ULT_ERROR_INVALID;
        }
        attribute = words[4];
        if (attribute > kMutexAttrRecursive) {
            return ORBIS_ULT_ERROR_INVALID;
        }
    }
    const auto key = reinterpret_cast<uintptr_t>(mutex);
    std::scoped_lock lock{g_lock};
    if (!g_pools.contains(reinterpret_cast<uintptr_t>(pool))) {
        return ORBIS_ULT_ERROR_INVALID;
    }
    if (const auto it = g_mutexes.find(key); it != g_mutexes.end()) {
        if (it->second->owner.load() != nullptr) {
            return ORBIS_ULT_ERROR_STATE;
        }
        // Memory reused without a Destroy: start over with a fresh mutex.
        LOG_WARNING(Lib_Ult, "mutex {} created again without destroy", fmt::ptr(mutex));
    }
    g_mutexes[key] =
        std::make_shared<UltMutex>(GuestName(name), (attribute & kMutexAttrRecursive) != 0);
    LOG_DEBUG(Lib_Ult, "mutex={} name='{}' recursive={}", fmt::ptr(mutex), GuestName(name),
              attribute & kMutexAttrRecursive);
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceUltMutexDestroy(void* mutex) {
    if (!mutex) {
        return ORBIS_ULT_ERROR_NULL;
    }
    std::scoped_lock lock{g_lock};
    const auto it = g_mutexes.find(reinterpret_cast<uintptr_t>(mutex));
    if (it == g_mutexes.end() || it->second->owner.load() != nullptr) {
        return ORBIS_ULT_ERROR_STATE;
    }
    g_mutexes.erase(it);
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceUltMutexLock(void* mutex) {
    if (!mutex) {
        return ORBIS_ULT_ERROR_NULL;
    }
    const auto m = FindMutex(mutex);
    if (!m) {
        return ORBIS_ULT_ERROR_STATE;
    }
    const void* self = Self();
    if (m->owner.load(std::memory_order_acquire) == self) {
        if (!m->recursive) {
            return ORBIS_ULT_ERROR_STATE;
        }
        ++m->depth;
        return ORBIS_OK;
    }
    m->sem.acquire(); // FEX-aware wait; the map lock is not held here
    m->owner.store(self, std::memory_order_release);
    m->depth = 1;
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceUltMutexTryLock(void* mutex) {
    if (!mutex) {
        return ORBIS_ULT_ERROR_NULL;
    }
    const auto m = FindMutex(mutex);
    if (!m) {
        return ORBIS_ULT_ERROR_STATE;
    }
    const void* self = Self();
    if (m->owner.load(std::memory_order_acquire) == self) {
        if (!m->recursive) {
            return ORBIS_ULT_ERROR_STATE;
        }
        ++m->depth;
        return ORBIS_OK;
    }
    if (!m->sem.try_acquire()) {
        return static_cast<s32>(0x80810007); // BUSY
    }
    m->owner.store(self, std::memory_order_release);
    m->depth = 1;
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceUltMutexUnlock(void* mutex) {
    if (!mutex) {
        return ORBIS_ULT_ERROR_NULL;
    }
    const auto m = FindMutex(mutex);
    if (!m) {
        return ORBIS_ULT_ERROR_STATE;
    }
    if (m->owner.load(std::memory_order_acquire) != Self() || m->depth == 0) {
        return ORBIS_ULT_ERROR_PERMISSION;
    }
    if (--m->depth == 0) {
        m->owner.store(nullptr, std::memory_order_release);
        m->sem.release();
    }
    return ORBIS_OK;
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("hZIg1EWGsHM", "libSceUlt", 1, "libSceUlt", sceUltInitialize);
    LIB_FUNCTION("d-kSG2fLrvI", "libSceUlt", 1, "libSceUlt", sceUltFinalize);
    LIB_FUNCTION("WIWV1Qd7PFU", "libSceUlt", 1, "libSceUlt",
                 sceUltWaitingQueueResourcePoolGetWorkAreaSize);
    LIB_FUNCTION("YiHujOG9vXY", "libSceUlt", 1, "libSceUlt",
                 _sceUltWaitingQueueResourcePoolCreate);
    LIB_FUNCTION("or55417wcDk", "libSceUlt", 1, "libSceUlt",
                 sceUltWaitingQueueResourcePoolDestroy);
    LIB_FUNCTION("1+8t9aHLiz8", "libSceUlt", 1, "libSceUlt", _sceUltMutexOptParamInitialize);
    LIB_FUNCTION("mmt8Sa6tL6c", "libSceUlt", 1, "libSceUlt", _sceUltMutexCreate);
    LIB_FUNCTION("jW+HnafeS3Y", "libSceUlt", 1, "libSceUlt", sceUltMutexDestroy);
    LIB_FUNCTION("8hEGkR1pfr8", "libSceUlt", 1, "libSceUlt", sceUltMutexLock);
    LIB_FUNCTION("jOsUG0BJI-Y", "libSceUlt", 1, "libSceUlt", sceUltMutexTryLock);
    LIB_FUNCTION("h0XebKiMBtk", "libSceUlt", 1, "libSceUlt", sceUltMutexUnlock);
}

} // namespace Libraries::Ult
