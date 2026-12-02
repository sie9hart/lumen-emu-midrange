// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "core/emulator_settings.h"
#include "mobileVideoMode.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

inline bool UseMobile720p() {
#if defined(__ANDROID__) || defined(LUMEN_IOS_FEX_MODULE)
    const auto settings = EmulatorSettingsImpl::GetInstance();
    return MobileVideoMode::Is720p(settings->GetWindowWidth(), settings->GetWindowHeight());
#else
    return false;
#endif
}

void ScaleMobileViewportScissors(Viewports& viewports, Scissors& scissors, float scale);

/// Render scale: maps guest viewports and scissors onto a pass drawn at scale_x/scale_y.
void ScaleViewportScissors(Viewports& viewports, Scissors& scissors, float scale_x,
                           float scale_y, u32 limit_width, u32 limit_height);

} // namespace Vulkan
