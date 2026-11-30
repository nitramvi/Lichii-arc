// SPDX-FileCopyrightText: Copyright 2026 Lichii-arc contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdlib>

#include "common/common_types.h"
#include "video_core/surface.h"

namespace VideoCommon {

/// LICHII_TEXDECODE_EXACT=1 (off by default) takes Eglantine e8aa36a3de for every game and GPU:
/// ASTC decodes as the console's LDR profile (error colour for malformed blocks and HDR
/// endpoints, the spec's weight and sRGB rounding), and ETC2/EAC textures are decoded on the
/// host where the GPU can't sample them (AMD and some Intel drivers).
[[nodiscard]] inline bool TexDecodeExact() {
    static const bool enabled = [] {
        const char* value = std::getenv("LICHII_TEXDECODE_EXACT");
        return value != nullptr && value[0] == '1';
    }();
    return enabled;
}

/// The astc_mode push constant of astc_decoder.comp and astc_bc.comp: bit 0 exact, bit 1 sRGB.
[[nodiscard]] inline u32 AstcMode(VideoCore::Surface::PixelFormat format) {
    if (!TexDecodeExact()) {
        return 0;
    }
    return 1u | (VideoCore::Surface::IsPixelFormatSRGB(format) ? 2u : 0u);
}

} // namespace VideoCommon
