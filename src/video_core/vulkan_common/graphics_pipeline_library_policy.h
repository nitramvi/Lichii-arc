// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

// One descriptor set per graphics stage, including holes for absent stages.
constexpr u32 GraphicsPipelineLibraryDescriptorSetCount = 5;

// Only fragment inputs carry Flat or NoPerspective, so the libraries also need the driver to
// accept outputs of the last pre-rasterization stage without matching interpolation decorations.
constexpr bool CanUseGraphicsPipelineLibraries(bool feature, bool fast_linking, u32 max_sets,
                                               bool independent_interpolation) {
    return feature && fast_linking && max_sets >= GraphicsPipelineLibraryDescriptorSetCount &&
           independent_interpolation;
}

/// Upstream's own graphics pipeline library path (not used by lichii-arc, which keeps its own
/// EDEN_NX2_GPL libraries; see Device::IsExtGraphicsPipelineLibraryEnabled).
constexpr bool CanUseFastLinkedGraphicsPipelineLibrary(bool gpl_ext, bool pl_ext, bool feature,
                                                       bool fast_linking,
                                                       bool independent_interpolation,
                                                       VkDriverId driver_id) noexcept {
    if (!gpl_ext || !pl_ext || !feature || !fast_linking || !independent_interpolation) {
        return false;
    }
    return driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY ||
           driver_id == VK_DRIVER_ID_MESA_RADV ||
           driver_id == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA;
}

} // namespace Vulkan
