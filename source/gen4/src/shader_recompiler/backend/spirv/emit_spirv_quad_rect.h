// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <vector>
#include "common/types.h"

namespace Shader {
struct FragmentRuntimeInfo;
}

namespace Shader::Backend::SPIRV {

enum class AuxShaderType : u32 {
    RectListTCS,
    QuadListTCS,
    PassthroughTES,
};

/// `spirv_version` stays 1.5 unless the device accepts less (the mid-range tier emits 1.3); the
/// module only uses Input/Output interfaces, so it is valid at either version.
[[nodiscard]] std::vector<u32> EmitAuxilaryTessShader(AuxShaderType type,
                                                      const FragmentRuntimeInfo& fs_info,
                                                      u32 used_input_mask,
                                                      u32 spirv_version = 0x00010500);

} // namespace Shader::Backend::SPIRV
