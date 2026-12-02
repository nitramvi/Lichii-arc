// SPDX-FileCopyrightText: Copyright 2026 Lichii-arc contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>

#include "common/logging.h"
#include "common/shutdown_progress.h"

namespace Common {

/// A member that logs, when destroyed, how long the members destroyed since the previous stamp
/// (declared after it) took: placed between groups of a class's members, it splits the
/// destruction of that class in the log. Start() sets the clock at the start of the destructor.
class ShutdownStamp {
public:
    explicit ShutdownStamp(const char* what_) : what{what_} {}
    ~ShutdownStamp() {
        const auto now = Clock::now().time_since_epoch().count();
        const auto previous = last.exchange(now);
        if (previous != 0) {
            LOG_INFO(Render_Vulkan, "Shutdown: {} destroyed in {:.1f} s", what,
                     std::chrono::duration<double>(Clock::duration{now - previous}).count());
        }
        Common::NoteShutdownProgress();
    }

    static void Start() {
        last = Clock::now().time_since_epoch().count();
    }

private:
    using Clock = std::chrono::steady_clock;
    const char* what;
    static inline std::atomic<Clock::rep> last{};
};

} // namespace Common
