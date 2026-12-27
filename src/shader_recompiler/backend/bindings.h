// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_types.h"

namespace Shader::Backend {

struct Bindings {
    u32 unified{};
    u32 uniform_buffer{};
    u32 storage_buffer{};
    u32 texture{};
    u32 image{};
    u32 texture_scaling_index{};
    u32 image_scaling_index{};
    /// Descriptor set the stage's resources are declared in (SPIR-V). 0 everywhere except with
    /// graphics pipeline libraries (EDEN_NX2_GPL), where each stage has its own set.
    u32 descriptor_set{};
    /// Bindings in descriptor set 1 (Profile::separate_texture_arrays).
    u32 separate_texture{};
    /// lichii-arc: graphics pipeline libraries (EDEN_NX2_GPL) use set index = stage index, so set
    /// 1 is a stage's own: their large texture arrays stay in the stage's set.
    bool no_separate_texture_arrays{};

    bool operator==(const Bindings&) const = default;
};

} // namespace Shader::Backend
