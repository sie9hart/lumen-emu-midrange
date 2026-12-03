// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdlib>

namespace AmdGpu {

/// LUMEN_SINGLE_SAMPLE=1 draws every multisampled colour, depth and raster target with one
/// sample. Mid-range tier: the PowerVR BXM-8-256 cannot mix colour and depth sample counts, so a
/// single-sample colour target drawn with MSAA depth got an MSAA backing and was copied back
/// with a full-screen pass each time it was sampled (~27 copies per frame in CUSA07399).
inline bool ForceSingleSample() {
    static const bool enabled = [] {
        const char* value = std::getenv("LUMEN_SINGLE_SAMPLE");
        return value != nullptr && value[0] == '1';
    }();
    return enabled;
}

} // namespace AmdGpu
