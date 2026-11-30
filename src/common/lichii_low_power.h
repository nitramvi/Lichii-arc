// SPDX-FileCopyrightText: Copyright 2026 Lichii-arc contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdlib>

#include "common/common_types.h"

namespace Common {

/// LICHII_LOW_POWER=1 (off by default): for battery play on power-limited handhelds (any vendor),
/// threads that wait sleep sooner instead of polling. Every poll the emulator does to shave wake
/// latency (idle guest cores, the GPU split's ring and drain waits, the render follower, the
/// command list copier, the timer's precise waits and the frame limiter's last millisecond) burns
/// package power the GPU then can't use. Costs some latency; gives the watts to the GPU.
[[nodiscard]] inline bool LowPower() {
    static const bool enabled = [] {
        const char* value = std::getenv("LICHII_LOW_POWER");
        return value != nullptr && value[0] == '1';
    }();
    return enabled;
}

/// A poll's spin count, cut to 1/64 in low power mode.
[[nodiscard]] inline u32 SpinLimit(u32 spins) {
    return LowPower() ? spins / 64 : spins;
}

} // namespace Common
