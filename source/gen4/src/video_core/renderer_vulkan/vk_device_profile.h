// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

namespace Vulkan {

/// Mid-range tier: drivers below Vulkan 1.3 (PowerVR B-Series at 1.1, older Mali at 1.2).
/// The renderer takes what it needs from core 1.2/1.3 through the equivalent extensions, and
/// emulates what has no extension on these drivers (dynamic rendering, extended dynamic state).
/// On a 1.3 driver nothing here changes behaviour.
struct DeviceTier {
    u32 api_version{};          ///< Device version clamped to major.minor (no patch bits).
    bool below_13{};            ///< Core 1.3 structs and entry points are unavailable.
    bool below_12{};            ///< Core 1.2 structs and entry points are unavailable too.
    bool dynamic_rendering{true};
    bool extended_dynamic_state{true};
    bool extended_dynamic_state2{true};
    bool powervr{};    ///< Imagination PowerVR: gates driver workarounds, not missing features.
    bool tile_based{}; ///< PowerVR or Mali.
};

/// The lowest Vulkan version the renderer accepts. 1.1 unless LUMEN_VK11=0 (or a Metal build).
u32 MinimumVulkanApiVersion();

/// Installs the tier of the selected device. Called once per Instance before device creation.
void SetDeviceTier(const DeviceTier& tier);
const DeviceTier& GetDeviceTier();

/// True when the device is below Vulkan 1.3 and the mid-range paths are active.
bool UsingMidRangeTier();

/// Copies the KHR/EXT entry points over the empty core 1.2/1.3 slots of the default dispatcher.
/// Must run right after the dispatcher is initialised with the device.
void AliasCoreEntryPoints();

} // namespace Vulkan
