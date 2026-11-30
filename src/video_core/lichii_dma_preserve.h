// SPDX-FileCopyrightText: Copyright 2026 Lichii-arc contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdlib>

namespace VideoCommon {

/// LICHII_DMA_PRESERVE=1 (off by default) takes Eglantine e723c9fa05's coherence fixes for every
/// game: shader code written by a CPU-side DMA copy is invalidated, a conditional render whose
/// query reports are still pending is resolved from guest memory, and accurate GPU mode doesn't
/// queue preemptive downloads of still-bound render targets.
[[nodiscard]] inline bool DmaPreserve() {
    static const bool enabled = [] {
        const char* value = std::getenv("LICHII_DMA_PRESERVE");
        return value != nullptr && value[0] == '1';
    }();
    return enabled;
}

} // namespace VideoCommon
