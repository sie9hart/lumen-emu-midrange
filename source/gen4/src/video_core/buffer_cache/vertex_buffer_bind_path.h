// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

namespace VideoCore {

enum class VertexBufferBindPath {
    Core,
    Extended,
};

/// Core vkCmdBindVertexBuffers when the strides live elsewhere: in setVertexInputEXT() with
/// vertex input dynamic state, or in the pipeline on the mid-range tier without extended dynamic
/// state (vkCmdBindVertexBuffers2 is null there). Otherwise vkCmdBindVertexBuffers2 with strides.
[[nodiscard]] constexpr VertexBufferBindPath
SelectVertexBufferBindPath(bool vertex_input_dynamic_state, bool extended_dynamic_state = true) {
    return vertex_input_dynamic_state || !extended_dynamic_state ? VertexBufferBindPath::Core
                                                                 : VertexBufferBindPath::Extended;
}

} // namespace VideoCore
