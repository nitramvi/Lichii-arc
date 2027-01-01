// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <random>
#include <span>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#endif
#include "common/cityhash.h"
#include "common/fs/file_lock.h"
#include "common/settings.h"
#include "common/scm_rev.h"
#include "common/scope_exit.h"
#include "common/fs/fs.h"
#include "common/fs/fs_util.h"
#include "common/fs/host_path.h"
#include "common/fs/path_util.h"
#include "common/game_presets.h"
#include "common/host_memory.h"
#include "common/memory_detect.h"
#include "common/scope_exit.h"
#include "common/shutdown_progress.h"
#include "common/thread.h"
#include "common/thread_worker.h"
#include "common/zstd_compression.h"
#include "common/zstd_compression.h"
#include "core/core.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/exception.h"
#include "shader_recompiler/frontend/maxwell/control_flow.h"
#include "video_core/nx2_compute_writes.h"
#include "shader_recompiler/frontend/maxwell/translate_program.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/program_header.h"
#include "video_core/host_shaders/vulkan_occl_flag_frag_spv.h"
#include "video_core/lichii_occl_flag.h"
#include "video_core/engines/kepler_compute.h"
#include "video_core/engines/maxwell_3d.h"
#include "video_core/gpu_logging/gpu_logging.h"
#include "video_core/memory_manager.h"
#include "video_core/nx2_perf.h"
#include "video_core/nx2_profile.h"
#include "video_core/nx2_refused_shaders.h"
#include "video_core/nx2_render_progress.h"
#include "video_core/nx2_stutter_trace.h"
#include "video_core/oot_network.h"
#include "video_core/pipeline_cache_files.h"
#include "video_core/renderer_vulkan/async_draw_policy.h"
#include "shader_recompiler/info_serialize.h"
#include "common/zstd_compression.h"
#include "video_core/renderer_vulkan/disabled_color_aliases.h"
#include "video_core/renderer_vulkan/fixed_pipeline_state.h"
#include "video_core/renderer_vulkan/maxwell_to_vk.h"
#include "video_core/renderer_vulkan/mesh_fallback_limits.h"
#include "video_core/renderer_vulkan/pipeline_eviction_policy.h"
#include "video_core/renderer_vulkan/pipeline_helper.h"
#include "video_core/renderer_vulkan/legends_za_padding.h"
#include "video_core/renderer_vulkan/pipeline_shader_emission.h"
#include "video_core/renderer_vulkan/pipeline_statistics.h"
#include "video_core/renderer_vulkan/vertex_repack.h"
#include "video_core/renderer_vulkan/vk_compute_pipeline.h"
#include "video_core/renderer_vulkan/vk_cooperative_hmma_test.h"
#include "video_core/renderer_vulkan/vk_descriptor_pool.h"
#include "video_core/renderer_vulkan/vk_pipeline_binaries.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#include "common/game_file_trace.h"
#include "video_core/shader_provenance.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache_data.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache_records.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache_report.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_cache_v2.h"
#include "video_core/renderer_vulkan/vk_shader_pool_reuse.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/renderer_vulkan/vk_state_tracker.h"
#include "video_core/renderer_vulkan/vk_update_descriptor.h"
#include "video_core/shader_cache.h"
#include "video_core/shader_cache_v2/cache_file.h"
#include "video_core/shader_cache_v2/records.h"
#include "video_core/nx2_fast_draw.h"
#include "video_core/shader_environment.h"
#include "video_core/shader_notify.h"
#include "video_core/shader_warm/shader_warm_builder.h"
#include "video_core/shader_warm/warm_records.h"
#include "video_core/spirv_inline_control.h"
#include "video_core/surface.h"
#include "video_core/vulkan_common/push_descriptor_policy.h"
#include "video_core/vulkan_common/vk_enum_string_helper.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

#ifdef __ANDROID__
#include "../../android/app/src/main/jni/android_settings.h"
#endif

namespace Vulkan {

namespace {

/// lichii-arc LICHII_WARM_COMPUTE_SKIPPED: for each compute pipeline built while the game runs,
/// where its program stands in the precache (warm-compute-index.txt, written by the builder).
struct ComputeOriginIndex {
    std::mutex mutex;
    std::filesystem::path path;
    bool loaded{};
    bool present{};
    std::unordered_multimap<u64, std::array<u32, 5>> entries; // shared, workgroup, guessed
    std::unordered_set<u64> reported;
};

ComputeOriginIndex& OriginIndex() {
    static ComputeOriginIndex index;
    return index;
}

void SetComputeOriginIndexPath(const std::filesystem::path& path) {
    auto& index = OriginIndex();
    std::scoped_lock lock{index.mutex};
    index.path = path;
    index.loaded = false;
    index.present = false;
    index.entries.clear();
}

void ExplainRuntimeCompute(u64 unique_hash, u32 shared_memory,
                           const std::array<u32, 3>& workgroup) {
    auto& index = OriginIndex();
    std::scoped_lock lock{index.mutex};
    if (index.path.empty() || index.reported.size() >= 400 ||
        !index.reported.insert(unique_hash).second) {
        return;
    }
    if (!index.loaded) {
        index.loaded = true;
        std::ifstream in(index.path);
        index.present = static_cast<bool>(in);
        std::string hash_text;
        std::array<u32, 5> values{};
        while (in >> hash_text >> values[0] >> values[1] >> values[2] >> values[3] >> values[4]) {
            index.entries.emplace(std::strtoull(hash_text.c_str(), nullptr, 16), values);
        }
    }
    std::string verdict;
    if (!index.present) {
        verdict = "no precache index (build the precache with LICHII_WARM_COMPUTE_SKIPPED=1)";
    } else {
        const auto [first, last] = index.entries.equal_range(unique_hash);
        bool same = false;
        bool guessed = false;
        std::string others;
        size_t other_count = 0;
        for (auto it = first; it != last; ++it) {
            const auto& v = it->second;
            if (v[0] == shared_memory && v[1] == workgroup[0] && v[2] == workgroup[1] &&
                v[3] == workgroup[2]) {
                same = true;
                guessed = guessed || v[4] != 0;
            } else if (other_count++ < 4) {
                others += fmt::format(" {}x{}x{}/{}{}", v[1], v[2], v[3], v[0],
                                      v[4] != 0 ? "(guessed)" : "");
            }
        }
        if (same) {
            verdict = guessed ? "in the precache with this guessed workgroup (should be warm)"
                              : "in the precache with this key (should be warm)";
        } else if (first != last) {
            verdict = fmt::format("in the game files with other sizes (workgroup/shared):{}",
                                  others);
        } else {
            verdict = "not among the game files' compute programs";
        }
    }
    LOG_INFO(Render_Vulkan, "LICHII_COMPUTE_ORIGIN s6:{:016x} workgroup {}x{}x{} shared {}: {}",
             unique_hash, workgroup[0], workgroup[1], workgroup[2], shared_memory, verdict);
}
using Shader::Backend::SPIRV::EmitSPIRV;
using Shader::Maxwell::ConvertLegacyToGeneric;
using Shader::Maxwell::GenerateGeometryPassthrough;
using Shader::Maxwell::MergeDualVertexPrograms;
using Shader::Maxwell::TranslateProgram;
using VideoCommon::ComputeEnvironment;
using VideoCommon::FileEnvironment;
using VideoCommon::GenericEnvironment;
using VideoCommon::GuessMissing;
using VideoCommon::GraphicsEnvironment;

constexpr u32 CACHE_VERSION = VideoCommon::VulkanPipelineCacheVersion;
size_t VulkanCacheFlushPipelines() {
    static const size_t pipelines = []() -> size_t {
        if (const char* env = std::getenv("EDEN_NX2_VULKAN_CACHE_FLUSH")) {
            const std::string_view text{env};
            size_t value = 0;
            const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (ec == std::errc{} && end == text.data() + text.size() && value > 0) {
                return value;
            }
        }
        return 128;
    }();
    return pipelines;
}
constexpr size_t VULKAN_CACHE_FLUSH_MIN_SECONDS = 30;
constexpr auto& VULKAN_CACHE_MAGIC_NUMBER = VideoCommon::VulkanDriverPipelineCacheMagic;

template <typename Container>
auto MakeSpan(Container& container) {
    return std::span(container.data(), container.size());
}

Shader::OutputTopology MaxwellToOutputTopology(Maxwell::PrimitiveTopology topology) {
    switch (topology) {
    case Maxwell::PrimitiveTopology::Points:
        return Shader::OutputTopology::PointList;
    case Maxwell::PrimitiveTopology::LineStrip:
        return Shader::OutputTopology::LineStrip;
    default:
        return Shader::OutputTopology::TriangleStrip;
    }
}

Shader::CompareFunction MaxwellToCompareFunction(Maxwell::ComparisonOp comparison) {
    switch (comparison) {
    case Maxwell::ComparisonOp::Never_D3D:
    case Maxwell::ComparisonOp::Never_GL:
        return Shader::CompareFunction::Never;
    case Maxwell::ComparisonOp::Less_D3D:
    case Maxwell::ComparisonOp::Less_GL:
        return Shader::CompareFunction::Less;
    case Maxwell::ComparisonOp::Equal_D3D:
    case Maxwell::ComparisonOp::Equal_GL:
        return Shader::CompareFunction::Equal;
    case Maxwell::ComparisonOp::LessEqual_D3D:
    case Maxwell::ComparisonOp::LessEqual_GL:
        return Shader::CompareFunction::LessThanEqual;
    case Maxwell::ComparisonOp::Greater_D3D:
    case Maxwell::ComparisonOp::Greater_GL:
        return Shader::CompareFunction::Greater;
    case Maxwell::ComparisonOp::NotEqual_D3D:
    case Maxwell::ComparisonOp::NotEqual_GL:
        return Shader::CompareFunction::NotEqual;
    case Maxwell::ComparisonOp::GreaterEqual_D3D:
    case Maxwell::ComparisonOp::GreaterEqual_GL:
        return Shader::CompareFunction::GreaterThanEqual;
    case Maxwell::ComparisonOp::Always_D3D:
    case Maxwell::ComparisonOp::Always_GL:
        return Shader::CompareFunction::Always;
    }
    UNIMPLEMENTED_MSG("Unimplemented comparison op={}", comparison);
    return {};
}

Shader::AttributeType CastAttributeType(const FixedPipelineState::VertexAttribute& attr) {
    if (attr.enabled == 0) {
        return Shader::AttributeType::Disabled;
    }
    switch (attr.Type()) {
    case Maxwell::VertexAttribute::Type::UnusedEnumDoNotUseBecauseItWillGoAway:
        ASSERT_MSG(false, "Invalid vertex attribute type!");
        return Shader::AttributeType::Disabled;
    case Maxwell::VertexAttribute::Type::SNorm:
    case Maxwell::VertexAttribute::Type::UNorm:
    case Maxwell::VertexAttribute::Type::Float:
        return Shader::AttributeType::Float;
    case Maxwell::VertexAttribute::Type::SInt:
        return Shader::AttributeType::SignedInt;
    case Maxwell::VertexAttribute::Type::UInt:
        return Shader::AttributeType::UnsignedInt;
    case Maxwell::VertexAttribute::Type::UScaled:
        return Shader::AttributeType::UnsignedScaled;
    case Maxwell::VertexAttribute::Type::SScaled:
        return Shader::AttributeType::SignedScaled;
    }
    return Shader::AttributeType::Float;
}

Shader::AttributeType AttributeType(const FixedPipelineState& state, size_t index) {
    switch (state.DynamicAttributeType(index)) {
    case 0:
        return Shader::AttributeType::Disabled;
    case 1:
        return Shader::AttributeType::Float;
    case 2:
        return Shader::AttributeType::SignedInt;
    case 3:
        return Shader::AttributeType::UnsignedInt;
    }
    return Shader::AttributeType::Disabled;
}

// Switch 2 geometry shaders may write all 32 generic outputs next to Position and Layer: 133
// components where Vulkan devices allow 128 (maxGeometryOutputComponents). AMD's Windows driver
// closed the emulator compiling such a shader at the Mario Tennis Fever match start. Drop the
// outputs the fragment shader never reads; skipped where it can't tell (legacy, indexed, XFB) and
// for passthrough shaders the host runs natively (no IR writes the outputs there).
void PruneUnreadGeometryOutputs(Shader::IR::Program& geometry, const Shader::IR::Program& fragment,
                                const GraphicsPipelineCacheKey& key, bool native_passthrough) {
    const Shader::Info& fs{fragment.info};
    Shader::VaryingState& stores{geometry.info.stores};
    if (fragment.stage != Shader::Stage::Fragment || key.state.xfb_enabled ||
        (geometry.is_geometry_passthrough && native_passthrough) || fs.loads_indexed_attributes ||
        fs.loads.Legacy() || stores.Legacy()) {
        return;
    }
    for (size_t index = 0; index < Shader::IR::NUM_GENERICS; ++index) {
        if (!fs.loads.Generic(index)) {
            for (size_t element = 0; element < 4; ++element) {
                stores.Set(Shader::IR::Attribute::Generic0X + index * 4 + element, false);
            }
        }
    }
}

Shader::RuntimeInfo MakeRuntimeInfo(std::span<const Shader::IR::Program> programs,
                                    const GraphicsPipelineCacheKey& key,
                                    const Shader::IR::Program& program,
                                    const Shader::IR::Program* previous_program,
                                    const Vulkan::Device& device) {
    Shader::RuntimeInfo info;
    if (previous_program) {
        info.previous_stage_stores = previous_program->info.stores;
        info.previous_stage_legacy_stores_mapping = previous_program->info.legacy_stores_mapping;
        if (previous_program->is_geometry_passthrough) {
            info.previous_stage_stores.mask |= previous_program->info.passthrough.mask;
        }
    } else {
        info.previous_stage_stores.mask.set();
    }
    if (previous_program && previous_program->stage == Shader::Stage::Mesh) {
        for (const u32 line : previous_program->mesh.primitive_lines) {
            const auto attribute{static_cast<Shader::IR::Attribute>(line)};
            if (Shader::IR::IsGeneric(attribute)) {
                info.per_primitive_generics.set(Shader::IR::GenericAttributeIndex(attribute));
            }
        }
    }
    const Shader::Stage stage{program.stage};
    const bool has_geometry{key.unique_hashes[4] != 0 && !programs[4].is_geometry_passthrough};
    const bool gl_ndc{key.state.ndc_minus_one_to_one != 0};
    const float point_size{std::bit_cast<float>(key.state.point_size)};
    if (stage != Shader::Stage::Fragment && key.state.viewport_relative_layer != 0) {
        info.viewport_relative_layer = device.IsNvViewportArray2Supported() &&
                                       (program.info.stores[Shader::IR::Attribute::ViewportIndex] ||
                                        program.info.stores[Shader::IR::Attribute::ViewportMask]);
    }
    switch (stage) {
    case Shader::Stage::VertexB:
        if (!has_geometry) {
            if (key.state.topology == Maxwell::PrimitiveTopology::Points) {
                info.fixed_state_point_size = point_size;
            }
            if (key.state.xfb_enabled) {
                if (device.IsExtTransformFeedbackSupported()) {
                    auto [varyings, count] =
                        VideoCommon::MakeTransformFeedbackVaryings(key.state.xfb_state);
                    info.xfb_varyings = varyings;
                    info.xfb_count = count;
                } else {
                    LOG_WARNING(Render_Vulkan, "XFB requested in pipeline key but device lacks VK_EXT_transform_feedback; ignoring XFB decorations");
                }
            }
            info.convert_depth_mode = gl_ndc;
        }
        if (key.state.dynamic_vertex_input) {
            for (size_t index = 0; index < Maxwell::NumVertexAttributes; ++index) {
                info.generic_input_types[index] = AttributeType(key.state, index);
            }
        } else {
            std::ranges::transform(key.state.attributes, info.generic_input_types.begin(),
                                   &CastAttributeType);
        }
        break;
    case Shader::Stage::TessellationEval:
        info.tess_clockwise = key.state.tessellation_clockwise != 0;
        info.tess_primitive = [&key] {
            const u32 raw{key.state.tessellation_primitive.Value()};
            switch (static_cast<Maxwell::Tessellation::DomainType>(raw)) {
            case Maxwell::Tessellation::DomainType::Isolines:
                return Shader::TessPrimitive::Isolines;
            case Maxwell::Tessellation::DomainType::Triangles:
                return Shader::TessPrimitive::Triangles;
            case Maxwell::Tessellation::DomainType::Quads:
                return Shader::TessPrimitive::Quads;
            }
            ASSERT(false);
            return Shader::TessPrimitive::Triangles;
        }();
        info.tess_spacing = [&] {
            const u32 raw{key.state.tessellation_spacing};
            switch (static_cast<Maxwell::Tessellation::Spacing>(raw)) {
            case Maxwell::Tessellation::Spacing::Integer:
                return Shader::TessSpacing::Equal;
            case Maxwell::Tessellation::Spacing::FractionalOdd:
                return Shader::TessSpacing::FractionalOdd;
            case Maxwell::Tessellation::Spacing::FractionalEven:
                return Shader::TessSpacing::FractionalEven;
            }
            ASSERT(false);
            return Shader::TessSpacing::Equal;
        }();
        break;
    case Shader::Stage::Mesh:
        info.convert_depth_mode = gl_ndc;
        if (program.mesh.topology == 0) {
            info.fixed_state_point_size = point_size;
        }
        break;
    case Shader::Stage::Geometry:
        if (program.output_topology == Shader::OutputTopology::PointList) {
            info.fixed_state_point_size = point_size;
        }
        if (key.state.xfb_enabled != 0) {
            if (device.IsExtTransformFeedbackSupported()) {
                auto [varyings, count] =
                    VideoCommon::MakeTransformFeedbackVaryings(key.state.xfb_state);
                info.xfb_varyings = varyings;
                info.xfb_count = count;
            } else {
                LOG_WARNING(Render_Vulkan, "XFB requested in pipeline key but device lacks VK_EXT_transform_feedback; ignoring XFB decorations");
            }
        }
        info.convert_depth_mode = gl_ndc;
        break;
    case Shader::Stage::Fragment: {
        info.alpha_test_func = MaxwellToCompareFunction(
            key.state.UnpackComparisonOp(key.state.alpha_test_func.Value()));
        info.alpha_test_reference = std::bit_cast<float>(key.state.alpha_test_ref);

        info.dual_source_blend = key.state.attachment0_dual_source_blend != 0;

        const auto zeta_format{static_cast<Tegra::DepthFormat>(key.state.depth_format.Value())};
        info.quantize_frag_depth_d24 = key.state.depth_enabled != 0 &&
                                       !device.SupportsD24DepthBuffer() &&
                                       (zeta_format == Tegra::DepthFormat::Z24_UNORM_S8_UINT ||
                                        zeta_format == Tegra::DepthFormat::X8Z24_UNORM ||
                                        zeta_format == Tegra::DepthFormat::S8Z24_UNORM ||
                                        zeta_format == Tegra::DepthFormat::V8Z24_UNORM);

        if (device.IsMoltenVK()) {
            for (size_t i = 0; i < 8; ++i) {
                const auto format = static_cast<Tegra::RenderTargetFormat>(key.state.color_formats[i]);
                if (format == Tegra::RenderTargetFormat::NONE) {
                    info.color_output_types[i] = Shader::AttributeType::Float;
                    continue;
                }
                const auto pixel_format = VideoCore::Surface::PixelFormatFromRenderTargetFormat(format);
                if (VideoCore::Surface::IsPixelFormatInteger(pixel_format)) {
                    if (VideoCore::Surface::IsPixelFormatSignedInteger(pixel_format)) {
                        info.color_output_types[i] = Shader::AttributeType::SignedInt;
                    } else {
                        info.color_output_types[i] = Shader::AttributeType::UnsignedInt;
                    }
                } else {
                    info.color_output_types[i] = Shader::AttributeType::Float;
                }
            }
        }
        break;
    }
    default:
        break;
    }
    switch (key.state.topology) {
    case Maxwell::PrimitiveTopology::Points:
        info.input_topology = Shader::InputTopology::Points;
        break;
    case Maxwell::PrimitiveTopology::Lines:
    case Maxwell::PrimitiveTopology::LineLoop:
    case Maxwell::PrimitiveTopology::LineStrip:
        info.input_topology = Shader::InputTopology::Lines;
        break;
    case Maxwell::PrimitiveTopology::Triangles:
    case Maxwell::PrimitiveTopology::TriangleStrip:
    case Maxwell::PrimitiveTopology::TriangleFan:
    case Maxwell::PrimitiveTopology::Quads:
    case Maxwell::PrimitiveTopology::QuadStrip:
    case Maxwell::PrimitiveTopology::Polygon:
    case Maxwell::PrimitiveTopology::Patches:
        info.input_topology = Shader::InputTopology::Triangles;
        break;
    case Maxwell::PrimitiveTopology::LinesAdjacency:
    case Maxwell::PrimitiveTopology::LineStripAdjacency:
        info.input_topology = Shader::InputTopology::LinesAdjacency;
        break;
    case Maxwell::PrimitiveTopology::TrianglesAdjacency:
    case Maxwell::PrimitiveTopology::TriangleStripAdjacency:
        info.input_topology = Shader::InputTopology::TrianglesAdjacency;
        break;
    }
    info.force_early_z = key.state.early_z != 0;
    info.y_negate = key.state.y_negate != 0;
    // Transform feedback would capture the scaled values and indexed attribute reads in the
    // fragment stage don't undo the scaling, so both keep native noperspective interpolation. So
    // does a passthrough geometry shader the host runs natively (no IR writes its outputs). On AMD
    // drivers, whose clipped interpolation the scaling works around (OoT's red flashes over wet
    // ground and water), a lowered passthrough geometry shader scales at each EmitVertex and a
    // mesh program in its epilogue or the mesh emulation's vertex shader; other vendors keep those
    // native. Stages come from the programs: a task+mesh pipeline's mesh program sits in a
    // tessellation slot.
    if (key.unique_hashes[5] != 0) {
        bool has_tess{};
        bool has_mesh{};
        const Shader::IR::Program* geometry{};
        for (size_t index = 1; index + 1 < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] == 0) {
                continue;
            }
            switch (programs[index].stage) {
            case Shader::Stage::TessellationControl:
            case Shader::Stage::TessellationEval:
                has_tess = true;
                break;
            case Shader::Stage::Task:
            case Shader::Stage::Mesh:
                has_mesh = true;
                break;
            case Shader::Stage::Geometry:
                geometry = &programs[index];
                break;
            default:
                break;
            }
        }
        const VkDriverId driver{device.GetDriverID()};
        const bool amd{driver == VK_DRIVER_ID_AMD_PROPRIETARY ||
                       driver == VK_DRIVER_ID_AMD_OPEN_SOURCE || driver == VK_DRIVER_ID_MESA_RADV};
        const bool passthrough{geometry != nullptr && geometry->is_geometry_passthrough};
        const bool scales_passthrough{amd && !device.IsNvGeometryShaderPassthroughSupported()};
        const auto& fragment_info{programs[5].info};
        if ((!passthrough || scales_passthrough) && (!has_mesh || amd) &&
            !(has_mesh && (has_tess || geometry != nullptr)) && key.state.xfb_enabled == 0 &&
            !fragment_info.loads_indexed_attributes) {
            const bool geometry_last{geometry != nullptr};
            const bool last_pre_raster{
                (stage == Shader::Stage::VertexB && !has_tess && !geometry_last && !has_mesh) ||
                (stage == Shader::Stage::TessellationEval && !geometry_last) ||
                (stage == Shader::Stage::Geometry && geometry_last) ||
                stage == Shader::Stage::Mesh};
            if (stage == Shader::Stage::Fragment) {
                info.scaled_noperspective_inputs =
                    previous_program &&
                    (previous_program->stage == Shader::Stage::VertexB ||
                     previous_program->stage == Shader::Stage::TessellationEval ||
                     previous_program->stage == Shader::Stage::Geometry ||
                     previous_program->stage == Shader::Stage::Mesh);
            }
            if (last_pre_raster) {
                for (size_t index = 0; index < 32; ++index) {
                    if (fragment_info.interpolation[index] ==
                        Shader::Interpolation::NoPerspective) {
                        info.noperspective_outputs.set(index);
                    }
                }
                if (stage == Shader::Stage::Mesh) {
                    // Per-primitive generics reach the fragment stage flat, unscaled.
                    for (const u32 line : program.mesh.primitive_lines) {
                        const auto attribute{static_cast<Shader::IR::Attribute>(line)};
                        if (Shader::IR::IsGeneric(attribute)) {
                            info.noperspective_outputs.reset(
                                Shader::IR::GenericAttributeIndex(attribute));
                        }
                    }
                }
            }
        }
    }
    return info;
}

/// SPIR-V emission of run-time pipelines: graphics on the GPU thread, graphics on workers and
/// compute on workers (shader cache v2)
std::array<std::atomic<std::chrono::nanoseconds::rep>, 3> runtime_spirv_ns{};

/// Runtime pipelines built from precompiled infos, and those whose recorded answers differed
/// (by the first answer that did), since the last 10 s report.
std::atomic<u32> precompiled_drawn{};
std::atomic<u32> precompiled_failed{};
std::atomic<u32> precompiled_created{};
std::atomic<u32> precompiled_from_spirv{};
std::atomic<std::chrono::nanoseconds::rep> precompiled_gpu_ns{};
std::mutex precompiled_reasons_mutex;
std::map<std::string, u32> precompiled_reasons;

void CountPrecompiledReason(const char* reason) {
    std::scoped_lock lock{precompiled_reasons_mutex};
    ++precompiled_reasons[reason];
}

// NX2INFO3: storage buffer descriptors keep their write extent. A file of another version is
// prepared again.
constexpr std::string_view PrecompiledInfosMagic{"NX2INFO7"};

/// EDEN_NX2_PRECOMPILED_FAST=0: precompiled pipelines are translated on the GPU thread like the
/// others (their kept infos and SPIR-V unused), to compare.
bool PrecompiledFastPath() {
    static const bool enabled = [] {
        const char* value = std::getenv("EDEN_NX2_PRECOMPILED_FAST");
        const bool on = !(value && value[0] == '0');
        if (!on) {
            LOG_INFO(Render_Vulkan, "EDEN_NX2_PRECOMPILED_FAST=0: precompiled pipelines are "
                                    "translated at runtime");
        }
        return on;
    }();
    return enabled;
}

bool PrecompiledAudit() {
    static const bool enabled = [] {
        const char* value = std::getenv("EDEN_NX2_PRECOMPILED_AUDIT");
        return value != nullptr && value[0] == '1';
    }();
    return enabled;
}
std::atomic<u32> audit_same{};
std::atomic<u32> audit_differ{};

/// The words of a kept SPIR-V blob, on the GPU thread.
std::vector<u32> ReadKeptSpirv(std::ifstream& file, std::pair<u64, u32> blob) {
    std::vector<u8> compressed(blob.second);
    file.clear();
    file.seekg(static_cast<std::streamoff>(blob.first));
    file.read(reinterpret_cast<char*>(compressed.data()), blob.second);
    const std::vector<u8> bytes = Common::Compression::DecompressDataZSTD(compressed);
    std::vector<u32> words(bytes.size() / sizeof(u32));
    std::memcpy(words.data(), bytes.data(), words.size() * sizeof(u32));
    return words;
}

/// A shader stage from the SPIR-V the preparation step kept (precompiled_infos), on a worker.
/// Counts the loads of the kept infos: a pipeline made from one load reads its SPIR-V from that
/// load's file only, and each worker reopens its stream for a new load (the file is rewritten
/// under the same name when the step prepares again).
std::atomic<u64> kept_infos_generation{1};

std::vector<u32> ReadKeptSpirvWords(const std::filesystem::path& path, u64 generation,
                                    std::pair<u64, u32> blob, u64 pipeline_hash) {
    thread_local std::ifstream file;
    thread_local std::filesystem::path file_path;
    thread_local u64 file_generation{};
    thread_local std::vector<u8> compressed;
    if (generation != kept_infos_generation.load(std::memory_order_acquire)) {
        throw Shader::LogicError("Precompiled pipeline {:016x}: its kept SPIR-V was replaced",
                                 pipeline_hash);
    }
    if (!file.is_open() || file_path != path || file_generation != generation) {
        file.close();
        file.clear();
        file.open(path, std::ios::binary);
        file_path = path;
        file_generation = generation;
    }
    const auto [offset, size] = blob;
    compressed.resize(size);
    file.clear();
    file.seekg(static_cast<std::streamoff>(offset));
    file.read(reinterpret_cast<char*>(compressed.data()), size);
    const std::vector<u8> words =
        file ? Common::Compression::DecompressDataZSTD(compressed) : std::vector<u8>{};
    if (words.empty() || words.size() % sizeof(u32) != 0) {
        file.close();
        throw Shader::LogicError("Precompiled pipeline {:016x}: kept SPIR-V unreadable",
                                 pipeline_hash);
    }
    std::vector<u32> code(words.size() / sizeof(u32));
    std::memcpy(code.data(), words.data(), code.size() * sizeof(u32));
    return code;
}

constexpr u32 NoInfo = ~0U;
/// EDEN_NX2_HEAVY_SKIP counters for the 10 s report (GPU thread only): draws skipped, pipelines
/// that had draws skipped, and heavy unbuilt draws held instead because the pipeline writes
/// storage or the render target is not redrawn every frame.
struct HeavySkipCounters {
    u32 draws{};
    u32 pipelines{};
    u32 held_storage{};
    u32 held_not_cleared{};
    u32 held_new_target{};
};
HeavySkipCounters heavy_skip_counters;

void AddRuntimeSpirvTime(size_t thread, std::chrono::steady_clock::time_point begin) {
    const auto elapsed = std::chrono::steady_clock::now() - begin;
    runtime_spirv_ns[thread].fetch_add(
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count(),
        std::memory_order::relaxed);
}

// EDEN_NX2_GRAPHICS_NOINLINE=0 turns it off: graphics modules are then built from the SPIR-V
// exactly as emitted. On by default: functions a graphics stage calls from several places (the
// global memory functions of native programs) are built as calls instead of being inlined at
// each call site, as for compute (EDEN_NX2_COMPUTE_NOINLINE, video_core/spirv_inline_control.h).
bool GraphicsNoInline() {
    // The environment variable wins over the setting (shader_calls_not_inlined).
    static const int forced = [] {
        const char* value = std::getenv("EDEN_NX2_GRAPHICS_NOINLINE");
        return value == nullptr || *value == '\0' ? -1 : (value[0] == '0' ? 0 : 1);
    }();
    return forced >= 0 ? forced == 1 : Settings::values.shader_calls_not_inlined.GetValue();
}

std::vector<u32> EmitStageSpirv(const Device& device, const Shader::Profile& profile,
                                const Shader::RuntimeInfo& runtime_info,
                                Shader::IR::Program& program, Shader::Backend::Bindings& binding,
                                u64 shader_hash, size_t stage_index,
                                std::span<const u32> reference = {},
                                std::vector<u32>* code_out = nullptr,
                                u128* spirv_hash = nullptr) {
    auto code = EmitPipelineShader(profile, runtime_info, program, binding, shader_hash, reference);
    // Every graphics stage (monolithic pipelines, pipeline libraries, the graphics warm-up, on
    // the GPU thread or on a worker) is emitted here, so the pass runs once on every path.
    if (GraphicsNoInline()) {
        if (const size_t marked = VideoCommon::MarkSharedFunctionsDontInline(code); marked != 0) {
            static std::atomic<u32> logged{};
            if (logged.fetch_add(1, std::memory_order_relaxed) < 32) {
                LOG_INFO(Render_Vulkan,
                         "Graphics shader {:016x}: {} shared functions built as calls, not "
                         "inlined",
                         shader_hash, marked);
            }
        }
    }
    if (spirv_hash) {
        // Graphics pipeline libraries are keyed by the SPIR-V handed to the driver (after the
        // DontInline pass), so a library is only reused for the exact same module words.
        *spirv_hash = Common::CityHash128(reinterpret_cast<const char*>(code.data()),
                                          code.size() * sizeof(u32));
    }
    if (code_out) {
        *code_out = code;
    }
    device.SaveShader(code);

    // Text log + .spv dump. Text log is gated by gpu_log_level != Off; .spv dump
    // is independent and gated only by gpu_log_shader_dumps.
    const bool should_log = GPU::Logging::IsActive();
    const bool should_dump = Settings::values.gpu_log_shader_dumps.GetValue();
    if (should_log || should_dump) {
        static constexpr std::array stage_names{"vertex", "tess_control", "tess_eval", "geometry",
                                               "fragment"};
        const std::string shader_name =
            fmt::format("shader_{:016x}_{}", shader_hash, stage_names[stage_index]);
        if (should_log) {
            const std::string shader_info = fmt::format(
                "SPIR-V size: {} bytes, hash: {:016x}", code.size() * sizeof(u32), shader_hash);
            GPU::Logging::GPULogger::GetInstance().LogShaderCompilation(shader_name, shader_info);
        }
        if (should_dump) {
            GPU::Logging::DumpSpirvShader(shader_hash,
                                         std::span<const u32>(code.data(), code.size()));
        }
    }
    return code;
}

// Graphics pipeline libraries (EDEN_NX2_GPL): each stage's resources go to its own descriptor
// set (set index = stage index) with bindings from 0, and the fragment stage's rescaling bits
// start at fixed indices, so a stage's SPIR-V does not depend on the other stages' resources.
void PrepareStageBindings(Shader::Backend::Bindings& binding, size_t stage_index, bool libraries) {
    if (!libraries) {
        return;
    }
    binding.unified = 0;
    binding.uniform_buffer = 0;
    binding.storage_buffer = 0;
    binding.texture = 0;
    binding.image = 0;
    binding.descriptor_set = static_cast<u32>(stage_index);
    binding.no_separate_texture_arrays = true;
    if (stage_index + 1 == Maxwell::MaxShaderStage) {
        binding.texture_scaling_index = GPL_FRAGMENT_TEXTURE_SCALING_BASE;
        binding.image_scaling_index = GPL_FRAGMENT_IMAGE_SCALING_BASE;
    }
}

// EDEN_NX2_COMPUTE_SPIRV_DUMP=<dir>: write each compute shader's SPIR-V the first time a pipeline is
// made from it, as <dir>/<shader hash>.spv (to time driver compiles outside the emulator).
void DumpComputeSpirv(u64 shader_hash, std::span<const u32> code) {
    static const char* const directory = std::getenv("EDEN_NX2_COMPUTE_SPIRV_DUMP");
    if (directory == nullptr || directory[0] == '\0') {
        return;
    }
    const auto path = std::filesystem::path{directory} / fmt::format("{:016x}.spv", shader_hash);
    std::ofstream file{path, std::ios::binary};
    file.write(reinterpret_cast<const char*>(code.data()),
               static_cast<std::streamsize>(code.size_bytes()));
}

// EDEN_NX2_COMPUTE_NOINLINE=0 turns it off: compute modules are then built from the SPIR-V exactly
// as emitted. On by default: functions a compute shader calls from several places (the global
// memory functions of native programs) are built as calls instead of being inlined at each call
// site, which made NVIDIA spend 2-13 s on single compute shaders of a test title, every one a
// freeze at its first dispatch (video_core/spirv_inline_control.h).
bool ComputeNoInline() {
    // The environment variable wins over the setting (shader_calls_not_inlined).
    static const int forced = [] {
        const char* value = std::getenv("EDEN_NX2_COMPUTE_NOINLINE");
        return value == nullptr || *value == '\0' ? -1 : (value[0] == '0' ? 0 : 1);
    }();
    return forced >= 0 ? forced == 1 : Settings::values.shader_calls_not_inlined.GetValue();
}

// The words a compute module is built from. The translation cache keeps the SPIR-V as emitted,
// so cached and freshly translated stages are built alike.
std::vector<u32> ComputeModuleCode(std::span<const u32> code, u64 shader_hash) {
    DumpComputeSpirv(shader_hash, code);
    std::vector<u32> words(code.begin(), code.end());
    if (ComputeNoInline()) {
        if (const size_t marked = VideoCommon::MarkSharedFunctionsDontInline(words); marked != 0) {
            static std::atomic<u32> logged{};
            if (logged.fetch_add(1, std::memory_order_relaxed) < 32) {
                LOG_INFO(Render_Vulkan,
                         "Compute shader {:016x}: {} shared functions built as calls, not inlined",
                         shader_hash, marked);
            }
        }
    }
    return words;
}

/// Also keeps the SPIR-V, compressed, for frame dumps.
vk::ShaderModule MakeComputeModule(const Device& device, std::span<const u32> code, u64 shader_hash,
                                   std::vector<u8>& kept_spirv,
                                   std::vector<u32>* code_out = nullptr) {
    kept_spirv = Common::Compression::CompressDataZSTD(reinterpret_cast<const u8*>(code.data()),
                                                       code.size() * sizeof(u32), 1);
    device.SaveShader(code);
    // Saved as emitted, built from ComputeModuleCode's words (NoInline pass, SPIR-V dump). A
    // precompiled pipeline's preparation keeps the words the module is built from, so its later
    // build from them finds the driver's cached work.
    std::vector<u32> module_code = ComputeModuleCode(code, shader_hash);
    if (code_out) {
        *code_out = module_code;
    }
    vk::ShaderModule spv_module{BuildGuestShader(device, module_code, shader_hash)};

    // Text log + .spv dump. Same split as the graphics path.
    const bool should_log = GPU::Logging::IsActive();
    const bool should_dump = Settings::values.gpu_log_shader_dumps.GetValue();
    if (should_log || should_dump) {
        const std::string shader_name = fmt::format("shader_{:016x}_compute", shader_hash);
        if (should_log) {
            const std::string shader_info = fmt::format("SPIR-V size: {} bytes, hash: {:016x}",
                code.size() * sizeof(u32), shader_hash);
            GPU::Logging::GPULogger::GetInstance().LogShaderCompilation(shader_name, shader_info);
        }
        if (should_dump) {
            GPU::Logging::DumpSpirvShader(shader_hash,
                                          std::span<const u32>(code.data(), code.size()));
        }
    }
    return spv_module;
}

vk::ShaderModule EmitComputeModule(const Device& device, const Shader::Profile& profile,
                                   Shader::IR::Program& program, u64 shader_hash,
                                   std::vector<u8>& kept_spirv,
                                   std::span<const u32> reference = {},
                                   std::vector<u32>* code_out = nullptr) {
    const std::vector<u32> code{EmitComputeShader(profile, program, shader_hash, reference)};
    if (profile.support_cooperative_hmma_wide_tiles && program.info.uses_cooperative_matrix) {
        LOG_INFO(Render_Vulkan, "LICHII_XMX_HMMA: compute shader {:016x} runs HMMA on {}x{}x16 "
                                "cooperative matrices ({} accumulator)",
                 shader_hash, profile.cooperative_tile_m, profile.cooperative_tile_n,
                 profile.cooperative_tile_transposed        ? "fp16, transposed"
                 : profile.cooperative_tile_f16_accumulator ? "fp16"
                                                            : "fp32");
    }
    return MakeComputeModule(device, code, shader_hash, kept_spirv, code_out);
}

/// A compute program whose SPIR-V the CPU stage of its pipeline's job emits (shader cache v2)
struct DeferredCompute {
    std::unique_ptr<QueuedIrBudget::Reservation> reservation;
    std::shared_ptr<ShaderPools> pools;
    Shader::IR::Program program;
    std::vector<u32> reference_spirv;
    /// The program's info as the reference emission left it, which goes with reference_spirv
    std::optional<Shader::Info> reference_info;
};

struct DeferredStages {
    std::unique_ptr<QueuedIrBudget::Reservation> reservation;
    std::shared_ptr<ShaderPools> pools;
    /// Pools of the stages translated on workers (ParallelTranslation)
    std::vector<std::shared_ptr<ShaderPools>> stage_pools;
    std::array<Shader::IR::Program, Maxwell::MaxShaderProgram> programs;
    std::array<std::optional<Shader::RuntimeInfo>, Maxwell::MaxShaderStage> runtime_infos;
    std::array<std::vector<u32>, Maxwell::MaxShaderStage> reference_spirv;
    /// Translations of the stages whose SPIR-V goes into the stage cache once emitted
    std::array<std::shared_ptr<const VideoCommon::StageCache::Translation>, Maxwell::MaxShaderStage>
        translations;
};

[[nodiscard]] bool PipelineTexturesFit(std::span<const Shader::IR::Program* const> stages,
                                       const Shader::HostTranslateInfo& host_info) noexcept {
    u32 arrays{};
    u32 samplers{};
    u32 texel_buffers{};
    for (const Shader::IR::Program* const program : stages) {
        for (const auto& desc : program->info.texture_descriptors) {
            samplers += desc.count;
            if (desc.count > 1) {
                ++arrays;
            }
        }
        texel_buffers += Shader::NumDescriptors(program->info.texture_buffer_descriptors);
    }
    const u32 sampled_images = samplers + texel_buffers;
    return arrays == 0 || (samplers <= host_info.max_descriptor_set_samplers &&
                           sampled_images <= host_info.max_descriptor_set_sampled_images);
}

size_t GetTotalPipelineWorkers() {
    const size_t max_core_threads =
        std::max<size_t>(static_cast<size_t>(std::thread::hardware_concurrency()), 2ULL) - 1ULL;
#ifdef __ANDROID__
    const int configured = AndroidSettings::values.pipeline_worker_count.GetValue();
    const int clamped = std::clamp(configured, 2, 8);
    const size_t desired = static_cast<size_t>(clamped);
    if (desired == 0) {
        return 1ULL;
    }
    return std::min(max_core_threads, desired);
#else
    return max_core_threads;
#endif
}

} // Anonymous namespace

struct PipelineCache::GraphicsStages {
    std::array<Shader::IR::Program, Maxwell::MaxShaderProgram> programs;
    /// Per pipeline stage (vertex B to fragment), for the stages the pipeline has.
    std::array<std::optional<Shader::RuntimeInfo>, Maxwell::MaxShaderStage> runtime_infos;
    std::array<std::vector<u32>, Maxwell::MaxShaderStage> reference_spirv;
    std::optional<MeshEmulationSetup> mesh_emulation;
};

size_t ComputePipelineCacheKey::Hash() const noexcept {
    const u64 hash = Common::CityHash64(reinterpret_cast<const char*>(this), sizeof *this);
    return static_cast<size_t>(hash);
}

bool ComputePipelineCacheKey::operator==(const ComputePipelineCacheKey& rhs) const noexcept {
    return std::memcmp(&rhs, this, sizeof *this) == 0;
}

size_t ComputePipelineLookupKey::Hash() const noexcept {
    const u64 hash = Common::CityHash64(reinterpret_cast<const char*>(this), sizeof *this);
    return static_cast<size_t>(hash);
}

u64 ComputePipelineLookupKey::DriverBinaryKey() const noexcept {
    return local_memory_size == AnyLocalMemory ? key.Hash() : Hash();
}

bool ComputePipelineLookupKey::operator==(const ComputePipelineLookupKey& rhs) const noexcept {
    return std::memcmp(&rhs, this, sizeof *this) == 0;
}

ComputePipelineLookupKey RecordLookupKey(const ComputePipelineCacheKey& key,
                                         const VideoCommon::FileEnvironment& env) {
    return {key, env.LocalMemorySize(), env.RecordedLocalMemoryHighSize().value_or(0U)};
}

size_t GraphicsPipelineCacheKey::Hash() const noexcept {
    const u64 hash = Common::CityHash64(reinterpret_cast<const char*>(this), Size());
    return static_cast<size_t>(hash);
}

bool GraphicsPipelineCacheKey::operator==(const GraphicsPipelineCacheKey& rhs) const noexcept {
#if defined(_M_X64) || defined(__x86_64__)
    static_assert(sizeof(unique_hashes) == 48);
    const char* const ua = reinterpret_cast<const char*>(unique_hashes.data());
    const char* const ub = reinterpret_cast<const char*>(rhs.unique_hashes.data());
    const __m128i u0 = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ua)),
                                      _mm_loadu_si128(reinterpret_cast<const __m128i*>(ub)));
    const __m128i u1 = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ua + 16)),
                                      _mm_loadu_si128(reinterpret_cast<const __m128i*>(ub + 16)));
    const __m128i u2 = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ua + 32)),
                                      _mm_loadu_si128(reinterpret_cast<const __m128i*>(ub + 32)));
    if (_mm_movemask_epi8(_mm_and_si128(_mm_and_si128(u0, u1), u2)) != 0xFFFF) {
        return false;
    }
#else
    if (unique_hashes != rhs.unique_hashes) {
        return false;
    }
#endif
    const char* const a = reinterpret_cast<const char*>(this) + sizeof(unique_hashes);
    const char* const b = reinterpret_cast<const char*>(&rhs) + sizeof(unique_hashes);
    const size_t size = state.Size();
    size_t offset = 0;
#if defined(_M_X64) || defined(__x86_64__)
    while (offset + 32 <= size) {
        const __m128i va0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + offset));
        const __m128i vb0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + offset));
        const __m128i va1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + offset + 16));
        const __m128i vb1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + offset + 16));
        const __m128i eq = _mm_and_si128(_mm_cmpeq_epi8(va0, vb0), _mm_cmpeq_epi8(va1, vb1));
        if (_mm_movemask_epi8(eq) != 0xFFFF) {
            return false;
        }
        offset += 32;
    }
    if (offset + 16 <= size) {
        const __m128i va = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + offset));
        const __m128i vb = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + offset));
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(va, vb)) != 0xFFFF) {
            return false;
        }
        offset += 16;
    }
#endif
    while (offset + sizeof(u64) <= size) {
        u64 va, vb;
        std::memcpy(&va, a + offset, sizeof(u64));
        std::memcpy(&vb, b + offset, sizeof(u64));
        if (va != vb) {
            return false;
        }
        offset += sizeof(u64);
    }
    if (offset + sizeof(u32) <= size) {
        u32 va, vb;
        std::memcpy(&va, a + offset, sizeof(u32));
        std::memcpy(&vb, b + offset, sizeof(u32));
        if (va != vb) {
            return false;
        }
        offset += sizeof(u32);
    }
    while (offset < size) {
        if (a[offset] != b[offset]) {
            return false;
        }
        ++offset;
    }
    return true;
}

PipelineCache::PipelineCache(Tegra::MaxwellDeviceMemoryManager& device_memory_,
                             const Device& device_, Scheduler& scheduler_,
                             DescriptorPool& descriptor_pool_,
                             GuestDescriptorQueue& guest_descriptor_queue_,
                             DescriptorBufferRing& descriptor_buffer_ring_,
                             RenderPassCache& render_pass_cache_, BufferCache& buffer_cache_,
                             TextureCache& texture_cache_, VideoCore::ShaderNotify& shader_notify_)
    : VideoCommon::ShaderCache{device_memory_}, device{device_}, scheduler{scheduler_},
      descriptor_pool{descriptor_pool_}, guest_descriptor_queue{guest_descriptor_queue_},
      descriptor_buffer_ring{descriptor_buffer_ring_}, render_pass_cache{render_pass_cache_},
      buffer_cache{buffer_cache_}, texture_cache{texture_cache_}, shader_notify{shader_notify_},
      use_asynchronous_shaders{Settings::values.use_asynchronous_shaders.GetValue()},
      use_vulkan_pipeline_cache{Settings::values.use_vulkan_driver_pipeline_cache.GetValue() &&
                                !device_.DriverCachesPipelines()},
      serialization_thread(1, "VkPipelineSerialization", {}, Common::ThreadPlacement::Speculative) {
    // A sixty-fourth of the RAM (16 GB: 256 MB), about 25 KB per evicted pipeline
    const u64 ram = Common::GetMemInfo().TotalPhysicalMemory;
    kept_stages = decltype(kept_stages){ram != 0 ? ram / 64 : u64{256} << 20};
    // lichii-arc: the load hold is off unless LICHII_LOAD_HOLD=1 (port of conongnang/Lichii
    // ce43cb4c62).
    load_hold_pipelines = [] {
        const char* const on = std::getenv("LICHII_LOAD_HOLD");
        if (on == nullptr || on[0] != '1') {
            return 0u;
        }
        const char* const value = std::getenv("EDEN_NX2_LOAD_HOLD_PIPELINES");
        return value != nullptr ? static_cast<u32>(std::strtoul(value, nullptr, 10)) : 8u;
    }();
    load_hold_texture_bytes = [] {
        const char* const value = std::getenv("EDEN_NX2_LOAD_HOLD_MIB");
        return static_cast<u64>(value != nullptr ? std::strtoull(value, nullptr, 10) : 96ULL)
               << 20;
    }();
    load_hold = use_asynchronous_shaders && load_hold_pipelines != 0;
    if (Settings::values.use_vulkan_driver_pipeline_cache.GetValue() && !use_vulkan_pipeline_cache) {
        LOG_INFO(Render_Vulkan, "Driver keeps its own pipeline cache, not saving a Vulkan one");
    }
    const auto& float_control{device.FloatControlProperties()};
    const VkDriverId driver_id{device.GetDriverID()};
#if defined(__unix__) && !defined(__APPLE__) && !defined(__ANDROID__)
    if (driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY) {
        // The driver's disk cache is the only one kept on NVIDIA (DriverCachesPipelines). The Qt
        // frontend sets both variables at startup unless the user did.
        const char* const path = std::getenv("__GL_SHADER_DISK_CACHE_PATH");
        const char* const size = std::getenv("__GL_SHADER_DISK_CACHE_SIZE");
        LOG_INFO(Render_Vulkan,
                 "NVIDIA shader disk cache: __GL_SHADER_DISK_CACHE_PATH={}, "
                 "__GL_SHADER_DISK_CACHE_SIZE={}",
                 path != nullptr ? path : "unset", size != nullptr ? size : "unset");
    }
#endif
    const VkShaderStageFlags subgroup_stages{device.GetSubgroupSupportedStages()};
    const auto subgroup_stage_bit{[subgroup_stages](VkShaderStageFlags flag, Shader::Stage stage) {
        return (subgroup_stages & flag) != 0 ? (1u << static_cast<u32>(stage)) : 0u;
    }};
    u32 supported_subgroup_stages{
        subgroup_stage_bit(VK_SHADER_STAGE_VERTEX_BIT, Shader::Stage::VertexA) |
        subgroup_stage_bit(VK_SHADER_STAGE_VERTEX_BIT, Shader::Stage::VertexB) |
        subgroup_stage_bit(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
                           Shader::Stage::TessellationControl) |
        subgroup_stage_bit(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,
                           Shader::Stage::TessellationEval) |
        subgroup_stage_bit(VK_SHADER_STAGE_GEOMETRY_BIT, Shader::Stage::Geometry) |
        subgroup_stage_bit(VK_SHADER_STAGE_FRAGMENT_BIT, Shader::Stage::Fragment) |
        subgroup_stage_bit(VK_SHADER_STAGE_COMPUTE_BIT, Shader::Stage::Compute) |
        subgroup_stage_bit(VK_SHADER_STAGE_TASK_BIT_EXT, Shader::Stage::Task) |
        subgroup_stage_bit(VK_SHADER_STAGE_MESH_BIT_EXT, Shader::Stage::Mesh)};
    if (driver_id == VK_DRIVER_ID_MESA_TURNIP) {
        supported_subgroup_stages &= ~(1u << static_cast<u32>(Shader::Stage::Geometry));
    }
    const bool formatless_reads{device.IsFormatlessImageLoadSupported()};
    if (!formatless_reads) {
        LOG_INFO(Render_Vulkan, "No formatless storage image reads: typeless reads declare the "
                                "format of the image bound at translation");
    }
    const auto guest_float16 = [&]() {
        if (device.IsFloat16Supported()) {
            return true;
        }
        if (device.IsHostFloat16Supported() &&
            device.GetDriverID() == VK_DRIVER_ID_NVIDIA_PROPRIETARY &&
            Settings::CurrentProgramIsSwitch2()) {
            const char* env = std::getenv("EDEN_NX2_NVIDIA_FP16");
            if (env != nullptr && env[0] == '1') {
                LOG_INFO(Render_Vulkan,
                         "Enabling experimental native shaderFloat16 for Switch 2 on NVIDIA "
                         "Ampere+ (EDEN_NX2_NVIDIA_FP16=1)");
                return true;
            }
        }
        return false;
    }();
    profile = Shader::Profile{
        .supported_spirv = device.SupportedSpirvVersion(),
        .unified_descriptor_binding = true,
        .separate_texture_arrays = UsesSeparateTextureArrays(device),
        .support_descriptor_aliasing = device.IsDescriptorAliasingSupported(),
        .support_int8 = device.IsInt8Supported(),
        .support_uniform_and_storage_buffer_8bit =
            device.IsUniformAndStorageBuffer8BitAccessSupported(),
        .support_storage_buffer_8bit = device.IsStorageBuffer8BitAccessSupported(),
        .support_int16 = device.IsShaderInt16Supported(),
        .support_uniform_and_storage_buffer_16bit =
            device.IsUniformAndStorageBuffer16BitAccessSupported(),
        .support_storage_buffer_16bit = device.IsStorageBuffer16BitAccessSupported(),
        .support_int64 = device.IsShaderInt64Supported(),
        .support_vertex_instance_id = false,
        .support_float_controls = device.IsKhrShaderFloatControlsSupported(),
        .support_separate_denorm_behavior =
            float_control.denormBehaviorIndependence == VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL,
        .support_separate_rounding_mode =
            float_control.roundingModeIndependence == VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL,
        .support_fp16_denorm_preserve = float_control.shaderDenormPreserveFloat16 != VK_FALSE,
        .support_fp16_rounding_rte =
            guest_float16 && float_control.shaderRoundingModeRTEFloat16 != VK_FALSE,
        .fp16_float_controls_shared_with_fp64 =
            float_control.denormBehaviorIndependence ==
                VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_32_BIT_ONLY ||
            float_control.roundingModeIndependence ==
                VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_32_BIT_ONLY,
        .fp16_float_controls_independent_of_fp32 =
            float_control.denormBehaviorIndependence != VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE &&
            float_control.roundingModeIndependence != VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE,
        .support_fp64_rounding_rte = float_control.shaderRoundingModeRTEFloat64 != VK_FALSE,
        .support_fp64_denorm_preserve = float_control.shaderDenormPreserveFloat64 != VK_FALSE,
        .support_fp32_denorm_preserve = float_control.shaderDenormPreserveFloat32 != VK_FALSE,
        .support_fp16_denorm_flush = float_control.shaderDenormFlushToZeroFloat16 != VK_FALSE,
        .support_fp32_denorm_flush = float_control.shaderDenormFlushToZeroFloat32 != VK_FALSE,
        .support_fp16_signed_zero_nan_preserve =
            float_control.shaderSignedZeroInfNanPreserveFloat16 != VK_FALSE,
        .support_fp32_signed_zero_nan_preserve =
            float_control.shaderSignedZeroInfNanPreserveFloat32 != VK_FALSE,
        .support_fp64_signed_zero_nan_preserve =
            float_control.shaderSignedZeroInfNanPreserveFloat64 != VK_FALSE,
        .support_explicit_workgroup_layout = device.IsKhrWorkgroupMemoryExplicitLayoutSupported(),
        .support_workgroup_layout_8bit_access =
            device.IsWorkgroupMemoryExplicitLayout8BitAccessSupported(),
        .support_workgroup_layout_16bit_access =
            device.IsWorkgroupMemoryExplicitLayout16BitAccessSupported(),
        .support_shader_quad_control = device.IsKhrShaderQuadControlSupported(),
        .support_maximal_reconvergence = device.IsKhrShaderMaximalReconvergenceSupported(),
        .support_quad_shuffles = device.IsSubgroupFeatureSupported(VK_SUBGROUP_FEATURE_QUAD_BIT),
        .support_vote = device.IsSubgroupFeatureSupported(VK_SUBGROUP_FEATURE_VOTE_BIT),
        .support_shuffle_relative =
            device.IsSubgroupFeatureSupported(VK_SUBGROUP_FEATURE_SHUFFLE_RELATIVE_BIT),
        .supported_subgroup_stages = supported_subgroup_stages,
        .support_viewport_index_layer_non_geometry =
            device.IsExtShaderViewportIndexLayerSupported(),
        .support_viewport_mask = device.IsNvViewportArray2Supported(),
        .support_typeless_image_loads = formatless_reads,
        .support_demote_to_helper_invocation =
            device.IsExtShaderDemoteToHelperInvocationSupported(),
        .support_int64_atomics = device.IsExtShaderAtomicInt64Supported(),
        .support_float32_atomic_add = device.IsShaderFloat32AtomicAddSupported(),
        .support_shared_int64_atomics = device.IsSharedInt64AtomicsSupported(),
        .support_derivative_control = true,
        .support_geometry_shader_passthrough = device.IsNvGeometryShaderPassthroughSupported(),
        .support_native_ndc = device.IsExtDepthClipControlSupported(),
        .support_scaled_attributes = !device.MustEmulateScaledFormats(),
        .support_multi_viewport = device.SupportsMultiViewport(),
        .support_geometry_streams = device.AreTransformFeedbackGeometryStreamsSupported(),
        .support_sampled_image_array_nonuniform_indexing =
            device.IsSampledImageArrayNonUniformIndexingSupported(),
        .support_storage_image_array_nonuniform_indexing =
            device.IsStorageImageArrayNonUniformIndexingSupported(),
        .support_uniform_texel_buffer_array_nonuniform_indexing =
            device.IsUniformTexelBufferArrayNonUniformIndexingSupported(),
        .support_storage_texel_buffer_array_nonuniform_indexing =
            device.IsStorageTexelBufferArrayNonUniformIndexingSupported(),
        .select_global_memory_buffer = driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY &&
                                       device.IsNonUniformStorageBufferPointerSupported(),

        .warp_size_potentially_larger_than_guest = device.IsWarpSizePotentiallyBiggerThanGuest(),

        .lower_left_origin_mode = false,
        .need_declared_frag_colors = false,
        .need_gather_subpixel_offset = driver_id == VK_DRIVER_ID_AMD_PROPRIETARY ||
                                       driver_id == VK_DRIVER_ID_AMD_OPEN_SOURCE ||
                                       driver_id == VK_DRIVER_ID_MESA_RADV ||
                                       driver_id == VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS ||
                                       driver_id == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA ||
                                       driver_id == VK_DRIVER_ID_QUALCOMM_PROPRIETARY ||
                                       driver_id == VK_DRIVER_ID_MESA_TURNIP,

        .has_broken_spirv_clamp = driver_id == VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS,
        .has_broken_spirv_position_input = driver_id == VK_DRIVER_ID_QUALCOMM_PROPRIETARY,
        .has_broken_unsigned_image_offsets = false,
        .has_broken_signed_operations = false,
        .has_broken_fp16_float_controls = driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY,
        .max_compute_shared_memory_size = device.GetMaxComputeSharedMemorySize(),
        .has_broken_fp32_denorm_flush = driver_id == VK_DRIVER_ID_QUALCOMM_PROPRIETARY,
        .ignore_nan_fp_comparisons = false,
        .has_broken_spirv_subgroup_mask_vector_extract_dynamic =
            driver_id == VK_DRIVER_ID_QUALCOMM_PROPRIETARY &&
            device.GetDriverVersion() < VK_MAKE_VERSION(512, 672, 0),
        .has_broken_spirv_subgroup_shuffle = driver_id == VK_DRIVER_ID_QUALCOMM_PROPRIETARY,
        .has_broken_spirv_fragment_shuffle = driver_id == VK_DRIVER_ID_AMD_PROPRIETARY,
        .max_subgroup_size = device.GetMaxSubgroupSize(),
        .has_broken_robust =
            device.IsNvidia() && device.GetNvidiaArch() <= NvidiaArchitecture::Arch_Pascal,
        .has_broken_global_memory_search_call =
            driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY &&
            device.GetNvidiaArch() <= NvidiaArchitecture::Arch_Pascal,
        // Mesa MR 45092 ("radv: Clear stale vertex user SGPR state when binding mesh shaders"),
        // in 26.2.5. Only GFX11+ is affected, but the workaround costs one SGPR read anywhere.
        .has_broken_mesh_user_sgprs = driver_id == VK_DRIVER_ID_MESA_RADV &&
                                      device.GetDriverVersion() < VK_MAKE_VERSION(26, 2, 5),
        .min_ssbo_alignment = device.GetStorageBufferAlignment(),
        .max_user_clip_distances = device.GetMaxUserClipDistances()
    };
    profile.support_cooperative_hmma =
        device.IsCooperativeHmmaSupported() && TestCooperativeHmma(device);
    profile.support_cooperative_hmma_16x16x16 =
        !profile.support_cooperative_hmma && device.IsCooperativeHmma16x16x16Supported();
    profile.support_cooperative_hmma_8x16x16 = !profile.support_cooperative_hmma &&
                                               !profile.support_cooperative_hmma_16x16x16 &&
                                               device.IsCooperativeHmma8x16x16Supported();
    if (profile.support_cooperative_hmma_16x16x16) {
        LOG_INFO(Render_Vulkan, "Guest tensor operations run on 16x16x16 cooperative matrices");
        profile.has_broken_cooperative_hmma_chains = device.HasBrokenCooperativeHmmaChains();
    } else if (profile.support_cooperative_hmma_8x16x16) {
        LOG_INFO(Render_Vulkan, "Guest tensor operations run on 8x16x16 cooperative matrices");
    }
    // Apple GPUs run compute in 32-lane SIMD groups, the tiles' and the staging's granularity,
    // though MoltenVK reports a minimum subgroup size of 4; other MoltenVK hosts may run smaller
    // subgroups.
    constexpr u32 APPLE_VENDOR_ID = 0x106B;
    profile.support_cooperative_hmma_8x8x8 =
        !profile.support_cooperative_hmma && !profile.support_cooperative_hmma_16x16x16 &&
        device.GetVendorID() == APPLE_VENDOR_ID && device.IsCooperativeHmma8x8x8Supported() &&
        TestCooperativeHmmaTiles(device);
    // LICHII_XMX_HMMA: K=16 tiles with an fp32 accumulator (Intel Xe2's matrix engines), checked
    // bit for bit against Ampere's rounding at startup like the 8x8x8 tiles.
    if (!profile.support_cooperative_hmma && !profile.support_cooperative_hmma_16x16x16 &&
        !profile.support_cooperative_hmma_8x8x8 && device.GetCooperativeHmmaWideTileM() != 0) {
        const u32 m = device.GetCooperativeHmmaWideTileM();
        const u32 n = device.GetCooperativeHmmaWideTileN();
        // The fp16 accumulator first (fewer steps); the fp32 one when it gives other results.
        const bool f16 = device.HasCooperativeHmmaWideTileF16() &&
                         TestCooperativeHmmaWideTiles(device, m, n, true);
        profile.support_cooperative_hmma_wide_tiles =
            f16 || TestCooperativeHmmaWideTiles(device, m, n, false);
        if (profile.support_cooperative_hmma_wide_tiles) {
            profile.cooperative_tile_m = m;
            profile.cooperative_tile_n = n;
            profile.cooperative_tile_f16_accumulator = f16;
            // lichii-arc LICHII_XMX_HMMA_T=1: on 8x16 tiles (Xe2) the transposed product fills a
            // whole tile per K=8 group (half the multiply-adds), checked bit for bit as well.
            static const bool transposed_wanted = [] {
                const char* value = std::getenv("LICHII_XMX_HMMA_T");
                return value != nullptr && value[0] == '1';
            }();
            profile.cooperative_tile_transposed =
                transposed_wanted && f16 && m == 8 && n == 16 &&
                TestCooperativeHmmaWideTiles(device, m, n, true, true);
        }
        // lichii-arc: our checked tiles replace upstream's 8x16x16 path (#3492) while
        // LICHII_XMX_HMMA=1; without it upstream's path runs.
        if (profile.support_cooperative_hmma_wide_tiles) {
            profile.support_cooperative_hmma_8x16x16 = false;
        }
    }
    // Ocarina's output network (145 HMMAs a thread): 47 ms a dispatch on an M4 Pro through
    // shuffles, 8 ms through shared memory.
    profile.software_hmma_through_shared_memory = device.IsMoltenVK() &&
                                                  device.GetVendorID() == APPLE_VENDOR_ID &&
                                                  !profile.support_cooperative_hmma &&
                                                  !profile.support_cooperative_hmma_16x16x16 &&
                                                  !profile.support_cooperative_hmma_8x8x8 &&
                                                  !profile.support_cooperative_hmma_wide_tiles;
    if (profile.software_hmma_through_shared_memory) {
        LOG_INFO(Render_Vulkan, "Software guest tensor operations read shared memory");
    }
    if (profile.has_broken_mesh_user_sgprs) {
        LOG_INFO(Render_Vulkan, "RADV before 26.2.5: native mesh shaders read the grid size to "
                                "avoid the stale mesh user SGPR hang");
    }
    if (profile.select_global_memory_buffer) {
        constexpr std::array arch_names{"Kepler or older", "Maxwell", "Pascal", "Volta", "Turing",
                                        "Ampere or newer"};
        LOG_INFO(Render_Vulkan, "NVIDIA {}: global memory accesses search the bound buffers {}",
                 arch_names[static_cast<size_t>(device.GetNvidiaArch())],
                 profile.has_broken_global_memory_search_call
                     ? "inline in every stage"
                     : "through one non-inlined function outside task and mesh programs");
    }

    host_info = Shader::HostTranslateInfo{
        .min_ssbo_alignment = device.GetStorageBufferAlignment(),
        .max_per_stage_descriptor_sampled_images = device.GetMaxPerStageDescriptorSampledImages(),
        .max_per_stage_resources = device.GetMaxPerStageResources(),
        .max_per_stage_descriptor_storage_buffers = device.GetMaxPerStageDescriptorStorageBuffers(),
        .max_per_stage_descriptor_samplers = device.GetMaxPerStageDescriptorSamplers(),
        .max_descriptor_set_samplers = device.GetMaxDescriptorSetSamplers(),
        .max_descriptor_set_uniform_buffers = device.GetMaxDescriptorSetUniformBuffers(),
        .max_descriptor_set_uniform_buffers_dynamic = device.GetMaxDescriptorSetUniformBuffersDynamic(),
        .max_descriptor_set_storage_buffers = device.GetMaxDescriptorSetStorageBuffers(),
        .max_descriptor_set_storage_buffers_dynamic = device.GetMaxDescriptorSetStorageBuffersDynamic(),
        .max_descriptor_set_sampled_images = device.GetMaxDescriptorSetSampledImages(),
        .max_descriptor_set_storage_images = device.GetMaxDescriptorSetStorageImages(),
        .max_descriptor_set_input_attachements = device.GetMaxDescriptorSetInputAttachments(),
        .max_compute_shared_memory_size = device.GetMaxComputeSharedMemorySize(),
        .support_float64 = device.IsFloat64Supported(),
        .support_float16 = guest_float16,
        .support_int64 = device.IsShaderInt64Supported(),
        .needs_demote_reorder = driver_id == VK_DRIVER_ID_AMD_PROPRIETARY ||
                                driver_id == VK_DRIVER_ID_AMD_OPEN_SOURCE ||
                                driver_id == VK_DRIVER_ID_SAMSUNG_PROPRIETARY,
        .support_snorm_render_buffer = true,
        .support_viewport_index_layer = device.IsExtShaderViewportIndexLayerSupported(),
        .support_viewport_mask = device.IsNvViewportArray2Supported(),
        .support_geometry_shader_passthrough = device.IsNvGeometryShaderPassthroughSupported(),
        .support_conditional_barrier = device.SupportsConditionalBarriers(),
        .single_lane_geometry_subgroups = !profile.SupportsSubgroupStage(Shader::Stage::Geometry),
        .support_byte_addressed_r16 = true,
        // The arrays are indexed per invocation, which needs nonuniform indexing to be defined.
        .support_handle_table_arrays = device.IsSampledImageArrayNonUniformIndexingSupported(),
        .needs_lrz_disable = driver_id == VK_DRIVER_ID_QUALCOMM_PROPRIETARY,
        .needs_merge_leftover_removal = driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY,
        .needs_typeless_read_formats = !formatless_reads,
        .support_storage_image_extended_formats = device.IsStorageImageExtendedFormatsSupported(),
        .index_storage_buffer_array = profile.select_global_memory_buffer &&
                                      device.IsStorageBufferArrayNonUniformIndexingSupported(),
    };
    // MoltenVK allows 16 samplers a stage, but more in sets from update-after-bind pools, which
    // it puts in Metal argument buffers. Layouts over the core limits take such a pool
    // (DescriptorLayoutBuilder).
    if (const auto limits = device.UpdateAfterBindSampledLimits()) {
        host_info.max_per_stage_descriptor_samplers = limits->per_stage_samplers;
        host_info.max_per_stage_descriptor_sampled_images = limits->per_stage_sampled_images;
        host_info.max_per_stage_resources = limits->per_stage_resources;
        host_info.max_descriptor_set_samplers = limits->set_samplers;
        host_info.max_descriptor_set_sampled_images = limits->set_sampled_images;
        LOG_INFO(Render_Vulkan,
                 "Descriptor sets over the core limits ({} samplers a stage) use update-after-bind "
                 "pools: up to {} samplers and {} sampled images a stage",
                 device.GetMaxPerStageDescriptorSamplers(), limits->per_stage_samplers,
                 limits->per_stage_sampled_images);
    }
    host_info.ApplyDescriptorLimitPolicy();

    LOG_INFO(Render_Vulkan,
             "Bindless handle tables: sampled image arrays indexed per invocation {}, up to {} "
             "sampled images per stage",
             device.IsSampledImageArrayNonUniformIndexingSupported() ? "supported" : "unsupported",
             host_info.max_per_stage_descriptor_sampled_images);

    if (device.GetMaxVertexInputAttributes() < Maxwell::NumVertexAttributes) {
        LOG_WARNING(Render_Vulkan, "maxVertexInputAttributes is too low: {} < {}",
                    device.GetMaxVertexInputAttributes(), Maxwell::NumVertexAttributes);
    }
    if (device.GetMaxVertexInputBindings() < Maxwell::NumVertexArrays) {
        LOG_WARNING(Render_Vulkan, "maxVertexInputBindings is too low: {} < {}",
                    device.GetMaxVertexInputBindings(), Maxwell::NumVertexArrays);
    }

    LOG_INFO(Render_Vulkan, "DynamicState setting value: {}", u32(Settings::values.dyna_state.GetValue()));

    // Intel Arc (lichii-arc): cap the wait of native draws the async heuristic keeps.
    // LICHII_NATIVE_HARD_WAIT_MS overrides it on any GPU (0 = unbounded, the upstream behaviour).
    {
        s64 cap_ms = driver_id == VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS ? 50 : 0;
        if (const char* value = std::getenv("LICHII_NATIVE_HARD_WAIT_MS")) {
            cap_ms = std::max<s64>(0, std::strtoll(value, nullptr, 10));
        }
        native_hard_wait_cap_us = cap_ms * 1000;
        native_hard_wait_budget_us = native_hard_wait_cap_us;
        if (cap_ms > 0) {
            LOG_INFO(Render_Vulkan,
                     "Native draws kept by the async heuristic wait at most {} ms per frame",
                     cap_ms);
        }
    }

    dynamic_features = {};
    // Keys without the driver, so that a driver update keeps the recorded pipelines
    dynamic_features.driver_id = 0;
    dynamic_features.driver_version = 0;

    // User granularity enforced in vulkan_device.cpp switch statement:
    //   Level 0: Core Dynamic States only
    //   Level 1: Core + EDS1
    //   Level 2: Core + EDS1 + EDS2 (accumulative)
    //   Level 3: Core + EDS1 + EDS2 + EDS3 (accumulative)
    // Here we only verify if extensions were successfully loaded by the device

    dynamic_features.has_extended_dynamic_state =
        device.IsExtExtendedDynamicStateSupported();

    dynamic_features.has_extended_dynamic_state_2 =
        device.IsExtExtendedDynamicState2Supported();
    dynamic_features.has_extended_dynamic_state_2_logic_op =
        device.IsExtExtendedDynamicState2ExtrasSupported();
    dynamic_features.has_extended_dynamic_state_2_patch_control_points = false;

    dynamic_features.has_extended_dynamic_state_3_blend =
        device.IsExtExtendedDynamicState3BlendingSupported();
    dynamic_features.has_extended_dynamic_state_3_enables =
        device.IsExtExtendedDynamicState3EnablesSupported();
    dynamic_features.has_color_write_enable =
        device.IsExtColorWriteEnableSupported();
    dynamic_features.has_dynamic_state3_depth_clamp_enable =
        dynamic_features.has_extended_dynamic_state_3_enables &&
        device.SupportsDynamicState3DepthClampEnable();
    dynamic_features.has_dynamic_state3_logic_op_enable =
        dynamic_features.has_extended_dynamic_state_3_enables &&
        device.SupportsDynamicState3LogicOpEnable();
    dynamic_features.has_dynamic_state3_line_stipple_enable =
        dynamic_features.has_extended_dynamic_state_3_enables &&
        device.SupportsDynamicState3LineStippleEnable();

    // VIDS: Independent toggle (not affected by dyna_state levels)
    dynamic_features.has_dynamic_vertex_input =
        device.IsExtVertexInputDynamicStateSupported() &&
        Settings::values.vertex_input_dynamic_state.GetValue();
    dynamic_features.has_static_vertex_repack =
        StaticVertexRepackEnabled(device.GetMinVertexInputBindingStrideAlignment());
    VideoCommon::Nx2FastDraw::g_dynamic_vertex_input.store(
        dynamic_features.has_dynamic_vertex_input, std::memory_order_relaxed);
    VideoCommon::Nx2FastDraw::g_dynamic_vertex_streams.store(
        dynamic_features.has_dynamic_vertex_input && dynamic_features.has_extended_dynamic_state,
        std::memory_order_relaxed);
    {
        using Bit = VideoCommon::Nx2FastDraw::DynamicStateBit;
        u8 dynamic_mask = Bit::Core;
        if (dynamic_features.has_extended_dynamic_state) {
            dynamic_mask |= Bit::Ext1;
        }
        if (dynamic_features.has_extended_dynamic_state_2) {
            dynamic_mask |= Bit::Ext2;
        }
        if (dynamic_features.has_extended_dynamic_state_3_blend) {
            dynamic_mask |= Bit::Ext3Blend;
        }
        VideoCommon::Nx2FastDraw::g_dynamic_state_mask.store(dynamic_mask,
                                                             std::memory_order_relaxed);
    }

    dynamic_features.has_provoking_vertex = device.IsExtProvokingVertexSupported();
    dynamic_features.has_provoking_vertex_first_mode =
        device.SupportsProvokingVertexFirstMode();
    dynamic_features.has_provoking_vertex_last_mode =
        device.SupportsProvokingVertexLastMode();
    dynamic_features.has_provoking_vertex_tf_preserve =
        device.SupportsTransformFeedbackProvokingVertexPreservation();

    const size_t cpu_threads = GetTotalPipelineWorkers();
    const size_t driver_threads =
        device.HasBrokenParallelShaderCompiling()
            ? 1
            : std::min(cpu_threads, std::max<size_t>(std::thread::hardware_concurrency() / 2, 2));
    // Before the game starts, the boot builds get a driver worker per CPU worker: AMD's Windows
    // driver compiled OoT's 4,208 cached pipelines in 53.2 s on 16 threads and 36.9 s on 31
    // (Ryzen 9 9950X3D). Port of conongnang/Lichii f6612f5a6; lichii-arc keeps it off unless
    // LICHII_BOOT_DRIVER_THREADS=1 (or EDEN_NX2_BOOT_DRIVER_THREADS=1).
    static const bool boot_boost = [] {
        for (const char* const name :
             {"LICHII_BOOT_DRIVER_THREADS", "EDEN_NX2_BOOT_DRIVER_THREADS"}) {
            const char* const value = std::getenv(name);
            if (value != nullptr && value[0] != '\0') {
                return value[0] != '0';
            }
        }
        return false;
    }();
    const bool limited = device.HasBrokenParallelShaderCompiling() || device.IsAmdLegacyGcn();
    shader_jobs.emplace(VideoCommon::ShaderJobConfig{
        .cpu_threads = cpu_threads,
        .driver_threads = device.IsAmdLegacyGcn() ? std::min<size_t>(driver_threads, 2)
                                                  : driver_threads,
        .boost_driver_threads = boot_boost && !limited ? cpu_threads : 0,
        .name = "VkShader",
    });
    // lichii-arc: off unless LICHII_ASYNC_TRANSLATE=1 (port of conongnang/Lichii ce43cb4c62).
    static const bool async_translate = [] {
        const char* const value = std::getenv("LICHII_ASYNC_TRANSLATE");
        return value != nullptr && value[0] == '1';
    }();
    if (use_asynchronous_shaders && async_translate) {
        // Soon: ahead of the background prebuild, behind builds a draw waits for.
        async_translations.emplace(*shader_jobs, VideoCommon::ShaderJobPriority::Soon);
    }
}

namespace {
// Pipelines the last two sessions used are built at boot. Each holds ~0.45 MB of driver memory:
// title 1 built 4,800 from eight sessions, 1.5 GB more than building them on first use (but that
// stalled frames 4x as often), while one session of its title screen uses ~1,500.
// MoltenVK keeps the previous eight sessions: a pipeline built while playing goes through
// SPIR-V -> MSL -> Metal, far more than the 2-3 ms the shorter window assumes, so each one
// built at boot is a stutter avoided.
// Ocarina still built pipelines for 1-2 s of every 10 s early in play with two sessions kept:
// keep sixteen (#161).
constexpr u8 UsedPipelinesMaxAge = 16;
constexpr u8 UsedPipelinesMaxAgeMoltenVK = 8;

// Loading Shaders always waits for the pipelines the last two sessions used. Those of older
// sessions go first in the background prebuild, and the load waits for them only while it has
// run less than OlderUsedPipelinesWait: where the driver's cache misses
// (AMD's Windows driver after a new build or driver changed the SPIR-V: ~70 ms a pipeline, an
// Ocarina used list of 14,687 took ~18 min) the game starts and they keep building.
constexpr u8 AwaitedUsedSessions = 2;
constexpr std::chrono::seconds OlderUsedPipelinesWait{60};

u8 MaxUsedPipelineAge(const Device& device) {
    if (device.IsMoltenVK()) {
        return UsedPipelinesMaxAgeMoltenVK;
    }
    return UsedPipelinesMaxAge;
}

// Without a list of the pipelines recent sessions used (the first boot with this cache, or a session
// that ended before saving it), this many cached graphics pipelines at most are built at boot and the
// rest when first needed. A cache that grew over many builds held 48k pipelines, ~21 GB of driver
// memory built before the game started; the list is only saved at exit or after two minutes, so a
// boot that ran out of memory never saved one and the next boot did the same.
constexpr size_t MaxPipelinesWithoutUsedList = 3000;
// Without a compute used list (first boot on an older cache), build at most the newest 512
// compute pipelines synchronously at boot and move the rest to background prebuild.
constexpr size_t MaxComputeWithoutUsedList = 512;

// Shader cache v2: bytes a job's stage is taken to hold for the scheduler's budget. EGLA-80
// measured ~100 MiB of commit per driver compile in flight (24 at once held ~2.5 GB more than
// idle). A translation's IR pools grow with the program; calibrated so large caches saturate
// multi-core CPUs without exceeding the scheduler memory budget.
constexpr u64 DriverCompileBytes = u64{96} << 20;
/// What a precompiled pipeline's job holds while it translates its recorded environments
constexpr u64 PrecompiledTranslationBytes = u64{32} << 20;

u64 TranslationBytes(u64 record_bytes) {
    return std::clamp<u64>(record_bytes * 64, u64{4} << 20, u64{128} << 20);
}

u64 IrBytes(std::span<const Shader::IR::Program> programs) {
    u64 bytes{};
    for (const Shader::IR::Program& program : programs) {
        for (const Shader::IR::Block* const block : program.blocks) {
            bytes += sizeof(Shader::IR::Block) + block->Instructions().size() * sizeof(Shader::IR::Inst);
        }
    }
    return bytes;
}

// A graphics pipeline unused for this many frames (~2.5 min at 60 FPS) may be destroyed.
constexpr u64 EvictAfterFrames = 9000;

/// Built graphics pipelines kept before unused ones are destroyed (KeptPipelinesForMemory). 0 on
/// Android, where driver memory is short: every pipeline unused for EvictAfterFrames is destroyed
/// there, except up to MaxUnusedPrebuiltPipelines prebuilt ones no draw has used.
size_t KeptPipelines() {
#ifdef __ANDROID__
    return 0;
#else
    static const size_t kept = KeptPipelinesForMemory(Common::GetMemInfo().TotalPhysicalMemory);
    return kept;
#endif
}

/// Destroys the pipelines of `pipelines` (a map or a deque of pairs holding unique_ptrs), telling
/// the frontend every few hundred that the teardown still moves: tens of thousands of them took
/// longer than the frontend waited for the emulation thread.
template <typename Container>
void DestroyPipelinesWithProgress(Container& pipelines) {
    constexpr size_t ProgressEvery = 256;
    size_t destroyed = 0;
    for (auto& entry : pipelines) {
        entry.second.reset();
        if (++destroyed % ProgressEvery == 0) {
            Common::NoteShutdownProgress();
        }
    }
    pipelines.clear();
    Common::NoteShutdownProgress();
}

/// Why a draw or dispatch built its pipeline at run time
enum class RuntimeBuild : size_t {
    Recorded, ///< Graphics, recorded on disk but not built at boot: translated from live state
    New,      ///< Graphics, in no record
    Evicted,  ///< Graphics, translated again after eviction
    Compute,
    Kept,     ///< Graphics, rebuilt from the SPIR-V kept at eviction, compiled on workers
    Prebuild, ///< Graphics, from the background prebuild while queued (built here) or building
};

void ReportRuntimePipeline(RuntimeBuild kind, std::chrono::steady_clock::duration elapsed,
                           std::string_view shaders = {},
                           std::chrono::nanoseconds translation_wait = {},
                           std::chrono::nanoseconds stage_translation = {});
void LogRuntimePipelineTotals();
} // Anonymous namespace

/// Stops the background builds and workers, then saves the used pipeline list and the driver's
/// pipeline cache.
PipelineCache::~PipelineCache() {
    serialization_stop.request_stop();
    StopBackgroundJobs();
    async_translations.reset();
    // The pipelines' builds end before the driver pipeline cache they build into goes.
    shader_jobs->Shutdown();
    Common::NoteShutdownProgress();
    serialization_thread.WaitForRequests();
    Common::NoteShutdownProgress();
    SaveUsedPipelines();
    if (use_vulkan_pipeline_cache && !vulkan_pipeline_cache_filename.empty()) {
        SerializeVulkanPipelineCache(vulkan_pipeline_cache_filename, vulkan_pipeline_cache,
                                     CACHE_VERSION);
    }
    Common::NoteShutdownProgress();
    LogRuntimePipelineTotals();
    // After the records the serialization thread queued: its writer drains on destruction
    shader_cache_v2 = nullptr;
    cache_v2.reset();
    Common::NoteShutdownProgress();
    const auto destroy_begin = std::chrono::steady_clock::now();
    const size_t live = graphics_cache.size();
    const size_t retired = evicted_pipelines.size();
    DestroyPipelinesWithProgress(graphics_cache);
    DestroyPipelinesWithProgress(evicted_pipelines);
    if (pipeline_binaries) {
        pipeline_binaries->LogCounts("at the end of the session");
        pipeline_binaries.reset();
    }
    LOG_INFO(Render_Vulkan, "Shutdown: destroyed {} graphics pipelines and {} evicted in {:.1f} s",
             live, retired,
             std::chrono::duration<double>(std::chrono::steady_clock::now() - destroy_begin)
                 .count());
    // lichii-arc: freeing Intel's 9 GB driver cache of Ocarina of Time takes 15-18 s in one
    // driver call. Freed here, with a heartbeat, the frontend sees the shutdown still moves;
    // as a member it went after this destructor without one, and build-166 passed the 20 s
    // stop timeout and exited forced.
    if (vulkan_pipeline_cache) {
        const auto cache_begin = std::chrono::steady_clock::now();
        std::jthread heartbeat([](std::stop_token stop) {
            std::mutex mutex;
            std::condition_variable_any wake;
            std::unique_lock lock{mutex};
            while (!wake.wait_for(lock, stop, std::chrono::milliseconds{500},
                                  [] { return false; })) {
                if (stop.stop_requested()) {
                    break;
                }
                Common::NoteShutdownProgress();
            }
        });
        vulkan_pipeline_cache.reset();
        heartbeat.request_stop();
        heartbeat.join();
        LOG_INFO(Render_Vulkan, "Shutdown: driver pipeline cache freed in {:.1f} s",
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - cache_begin)
                     .count());
    }
}

void ComputePrebuildBatch::Build() {
    for (auto& [lookup, entry] : entries) {
        if (entry.pipeline) {
            entry.pipeline->Build();
        }
    }
}

bool ComputePrebuildBatch::Failed() const noexcept {
    for (const auto& [lookup, entry] : entries) {
        if (entry.pipeline && entry.pipeline->IsBound()) {
            return false;
        }
    }
    return true;
}

void PipelineCache::SaveUsedPipelines() {
    used_pipelines_saved = std::chrono::steady_clock::now();
    // A session too short to say what the game uses (a boot to the menu) keeps the old list.
    constexpr size_t MinimumUsed = 64;
    constexpr size_t MinimumUsedCompute = 16;
    if (!cache_v2 || (used_this_session.size() + used_and_evicted.size() < MinimumUsed &&
                      used_compute_this_session.size() < MinimumUsedCompute)) {
        return;
    }
    // This session's record, written by the cache's thread; older sessions keep theirs.
    VideoCommon::ShaderCacheV2::UsedRecord record{.session_time = used_session_time};
    for (const auto& [key, pipeline] : graphics_cache) {
        if (used_this_session.contains(pipeline.get())) {
            record.pipelines.push_back(key.Hash());
        }
    }
    record.pipelines.insert(record.pipelines.end(), used_and_evicted.begin(),
                            used_and_evicted.end());
    std::ranges::sort(record.pipelines);
    record.pipelines.erase(std::ranges::unique(record.pipelines).begin(), record.pipelines.end());
    record.compute_pipelines.assign(used_compute_this_session.begin(),
                                    used_compute_this_session.end());
    std::ranges::sort(record.compute_pipelines);
    cache_v2->Writer().Append(VideoCommon::ShaderCacheV2::RecordKind::Used, used_session_key,
                              VideoCommon::ShaderCacheV2::EncodeUsed(record));
}

GraphicsPipeline* PipelineCache::CurrentGraphicsPipeline(bool key_unchanged) {
    GraphicsPipeline* const pipeline{LookupGraphicsPipeline(key_unchanged)};
    if (pipeline != nullptr && pipeline->SamplesRectTextures()) {
        last_lookup_kept = false;
        return PipelineForRectTextures(pipeline);
    }
    return pipeline;
}

GraphicsPipeline* PipelineCache::PipelineForRectTextures(GraphicsPipeline* pipeline) {
    constexpr size_t MaxVariants = 8;
    const auto headers{pipeline->ReadRectTextureHeaders(*maxwell3d, *gpu_memory)};
    if (headers.Fit(headers.AllRect())) {
        return pipeline;
    }
    // A variant can sample more textures at pixel coordinates than the first translation did.
    const auto fits{[&](const GraphicsPipeline::CoordinateVariant& candidate) {
        if (!headers.Fit(candidate.rect)) {
            return false;
        }
        if (!candidate.pipeline || !candidate.pipeline->SamplesRectTextures()) {
            return true;
        }
        const auto own{candidate.pipeline->ReadRectTextureHeaders(*maxwell3d, *gpu_memory)};
        return own.Fit(own.AllRect());
    }};
    const auto variants{pipeline->CoordinateVariants()};
    const auto it{std::ranges::find_if(variants, fits)};
    GraphicsPipeline* variant{};
    if (it != variants.end()) {
        variant = it->pipeline.get();
    } else if (variants.size() < MaxVariants) {
        LOG_INFO(Render_Vulkan,
                 "Translating graphics pipeline {:016x} again: a texture it samples at pixel "
                 "coordinates has normalized ones now",
                 graphics_key.Hash());
        variant = pipeline->AddCoordinateVariant(
            headers.rect, CreateGraphicsPipeline(&pipeline->MappedPointers(), false));
        if (variant != nullptr) {
            variant->SetDepthFeedback(CurrentDepthFeedback());
        }
    }
    if (variant == nullptr) {
        return pipeline;
    }
    variant->MarkUsed(frame_count);
    return variant->IsBuilt() ? variant : BuiltPipeline(variant);
}

GraphicsPipeline* PipelineCache::LookupGraphicsPipeline(bool key_unchanged) {
    VideoCommon::GpuSplit::BackOwned("PipelineCache::CurrentGraphicsPipeline");

    if (VideoCommon::GpuSplit::TracksGraphicsLookups()) {
        ++graphics_lookups;
        last_lookup_kept = false;
    }
    if (key_unchanged && current_pipeline != nullptr && !vertex_input_lent && StagesClean() &&
        !(maxwell3d->GetNativeMacroEngine().native_turing && maxwell3d->regs.IsMeshEnabled()))
        [[likely]] {
        last_lookup_kept = true;
        current_pipeline->MarkUsed(frame_count);
        if (current_pipeline->IsBuilt()) [[likely]] {
            return current_pipeline;
        }
        return BuiltPipeline(current_pipeline);
    }
    std::array<u64, 6> hashes;
    if (key_unchanged) {
        hashes = graphics_key.unique_hashes;
    }
    if (!RefreshStages(graphics_key.unique_hashes)) {
        current_pipeline = nullptr;
        return nullptr;
    }
    const bool mesh_draw =
        maxwell3d->GetNativeMacroEngine().native_turing && maxwell3d->regs.IsMeshEnabled();
    // Refresh would rebuild the key current_pipeline was found with: same registers, programs and
    // topology (its parts kept behind dirty flags come from the same registers). Color aliases
    // also depend on dynamic masks and RT addresses not tracked by the register key mask.
    if (key_unchanged && current_pipeline != nullptr && !mesh_draw && !vertex_input_lent &&
        hashes == graphics_key.unique_hashes &&
        CanKeepDrawColorFormats(maxwell3d->regs, graphics_key.state.color_formats)) {
        last_lookup_kept = true;
        current_pipeline->MarkUsed(frame_count);
        if (current_pipeline->IsBuilt()) [[likely]] {
            return current_pipeline;
        }
        return BuiltPipeline(current_pipeline);
    }
    if (vertex_input_lent && !mesh_draw) {
        // Refresh keeps the key's vertex input until the registers change it.
        vertex_input_lent = false;
        maxwell3d->dirty.flags[Dirty::VertexInput] = true;
    }
    // lichii-arc: native keys are canonical (#896's precompiled keys match them): a mesh draw's
    // key drops its vertex input there (mask 0), which is what nx2's lent vertex input (#2012)
    // achieves for non-canonical keys, so the lending is not needed on this path.
    if (maxwell3d->GetNativeMacroEngine().native_turing) {
        native_state.Refresh(*maxwell3d, dynamic_features);
        graphics_key.state = native_state;
        const VideoCommon::ShaderInfo* const vertex{shader_infos[1].get()};
        u32 mask = ~0U;
        if (mesh_draw) {
            mask = 0;
        } else if (vertex && !IsUnmaskedVertexProgram(vertex->unique_hash)) {
            mask = vertex->generic_read_mask;
        }
        graphics_key.state.CanonicalizeNative(mask);
    } else {
        graphics_key.state.Refresh(*maxwell3d, dynamic_features);
    }

    if (current_pipeline) {
        GraphicsPipeline* const next{current_pipeline->Next(graphics_key)};
        if (next) {
            current_pipeline = next;
            if (current_pipeline->IsPrecompiled() && current_pipeline->Failed()) {
                return ReplaceFailedPrecompiled();
            }
            current_pipeline->MarkUsed(frame_count);
            if (current_pipeline->IsBuilt()) [[likely]] {
                return current_pipeline;
            }
            return BuiltPipeline(current_pipeline);
        }
    }
    return CurrentGraphicsPipelineSlowPath();
}

ComputePipeline* ComputePipelineCacheEntry::Get(bool native, GPUVAddr address,
                                                const ComputePipelineCacheKey& key) const {
    if (!pipeline && native) {
        throw Shader::RuntimeError(
            "Native compute pipeline unavailable: address={:#x} shader={:#016x} pipeline={:#016x}: {}",
            address, key.unique_hash, key.Hash(),
            failure.empty() ? "No compiler diagnostic was recorded" : failure);
    }
    return pipeline.get();
}

constexpr u32 MaxComputeRebuilds = 4;

bool PipelineCache::StaleNullPointerSlot(const ComputePipelineCacheEntry& entry) const {
    const auto& qmd{kepler_compute->launch_description};
    for (const auto& [index, offset] : entry.null_pointer_slots) {
        if (index >= qmd.const_buffer_config.size() ||
            ((qmd.const_buffer_enable_mask >> index) & 1) == 0) {
            continue;
        }
        const auto& cbuf{qmd.const_buffer_config[index]};
        if (offset + sizeof(u64) > cbuf.size) {
            continue; // The translator reads past the bound size as zero, too
        }
        const GPUVAddr slot{cbuf.Address() + offset};
        if (!gpu_memory->IsFullyMappedRange(slot, sizeof(u64))) {
            continue;
        }
        const GPUVAddr address{gpu_memory->Read<u64>(slot)};
        if (address != 0 && gpu_memory->IsWithinGPUAddressRange(address) &&
            gpu_memory->IsFullyMappedRange(address, 1)) {
            LOG_INFO(Render_Vulkan,
                     "Rebuilding compute program {:#x}: c{}[{:#x}] was null at translation and "
                     "now points to {:#x}",
                     kepler_compute->regs.code_loc.Address() + qmd.program_start, index, offset, address);
            return true;
        }
    }
    return false;
}

void PipelineCache::MaybeDumpCompute(const ComputePipelineCacheKey& key,
                                     const ShaderInfo* shader) {
    // LICHII_DUMP_COMPUTE=<hash>[,<hash>...] (s6 hashes of the GPU trace): writes the program's
    // SPIR-V, its environment and its dispatch shape to the log folder, to look at what an
    // expensive game dispatch does.
    static const std::string dump_list = [] {
        const char* value = std::getenv("LICHII_DUMP_COMPUTE");
        return value ? std::string{value} : std::string{};
    }();
    if (dump_list.empty() ||
        dump_list.find(fmt::format("{:016x}", key.unique_hash)) == std::string::npos) {
        return;
    }
    {
        static std::mutex dumped_mutex;
        static std::unordered_set<u64> dumped;
        bool first = false;
        {
            std::scoped_lock lock{dumped_mutex};
            first = dumped.insert(key.unique_hash).second;
        }
        if (first) {
            try {
                const GPUVAddr program_base{kepler_compute->regs.code_loc.Address()};
                ComputeEnvironment env{*kepler_compute, *gpu_memory, program_base,
                                       kepler_compute->launch_description.program_start,
                                       shader->lowered_native};
                env.SetCachedSize(shader->size_bytes);
                std::shared_ptr<ShaderPools> dump_pools = TakeSparePools();
                SCOPE_EXIT {
                    ReturnPools(std::move(dump_pools));
                };
                Shader::Maxwell::Flow::CFG cfg{env, dump_pools->flow_block, env.StartAddress()};
                auto program{TranslateProgram(dump_pools->inst, dump_pools->block, env, cfg,
                                              host_info)};
                const std::vector<u32> spirv = EmitSPIRV(profile, program);
                const auto base = Common::FS::GetEdenPath(Common::FS::EdenPath::LogDir) /
                                  fmt::format("lichii-compute-{:016x}", key.unique_hash);
                std::ofstream spv{std::filesystem::path{base}.concat(".spv"), std::ios::binary};
                spv.write(reinterpret_cast<const char*>(spirv.data()),
                          static_cast<std::streamsize>(spirv.size() * sizeof(u32)));
                if (env.CanBeSerialized()) {
                    std::ofstream env_file{std::filesystem::path{base}.concat(".env"),
                                           std::ios::binary};
                    env.Serialize(env_file, host_info.EnvironmentReadProperties());
                }
                const auto& qmd = kepler_compute->launch_description;
                std::ofstream text{std::filesystem::path{base}.concat(".txt")};
                text << fmt::format(
                    "shader {:016x} pipeline {:016x}\nworkgroup {}x{}x{} grid {}x{}x{}\n"
                    "shared memory {} bytes, local memory {} bytes\n"
                    "storage buffers {} images {} textures {} constant buffer mask {:#x}\n",
                    key.unique_hash, key.Hash(), program.workgroup_size[0],
                    program.workgroup_size[1], program.workgroup_size[2],
                    u32{qmd.grid_dim_x}, u32{qmd.grid_dim_y}, u32{qmd.grid_dim_z},
                    program.shared_memory_size, program.local_memory_size,
                    program.info.storage_buffers_descriptors.size(),
                    program.info.image_descriptors.size(),
                    program.info.texture_descriptors.size(), program.info.constant_buffer_mask);
                LOG_INFO(Render_Vulkan, "LICHII_DUMP_COMPUTE: wrote {}.spv ({} words)",
                         Common::FS::PathToUTF8String(base), spirv.size());
            } catch (const std::exception& error) {
                LOG_ERROR(Render_Vulkan, "LICHII_DUMP_COMPUTE {:016x} failed: {}",
                          key.unique_hash, error.what());
            }
        }
    }
}

ComputePipelineLookupKey PipelineCache::DispatchLookupKey(
    const ComputePipelineCacheKey& key) const {
    const auto& qmd{kepler_compute->launch_description};
    const u32 high{kepler_compute->IsNativeMode() ? static_cast<u32>(qmd.local_crs_alloc.Value())
                                                  : 0U};
    return {key, qmd.local_pos_alloc + qmd.local_crs_alloc, high};
}

ComputePipeline* PipelineCache::CurrentComputePipeline(u64& native_key) {
    VideoCommon::GpuSplit::BackOwned("PipelineCache::CurrentComputePipeline");

    const auto shader{ComputeShader()};
    if (!shader) {
        return nullptr;
    }
    native_key = shader->lowered_native ? shader->lowered_native->native_program_key : 0;
    const auto& qmd{kepler_compute->launch_description};
    const ComputePipelineCacheKey key{
        .unique_hash = shader->unique_hash,
        .shared_memory_size = qmd.shared_alloc,
        .workgroup_size{qmd.block_dim_x, qmd.block_dim_y, qmd.block_dim_z},
    };
    const ComputePipelineLookupKey lookup{DispatchLookupKey(key)};
    auto it{FindComputePipeline(compute_cache, lookup)};
    if (it == compute_cache.end() && scheduled_compute_prebuild) {
        const bool nonblocking_async =
            use_asynchronous_shaders && NativeMode() != NativePendingMode::Wait;
        if (nonblocking_async) {
            if (auto ready = scheduled_compute_prebuild->TakeIfReadyOrCancel(key)) {
                for (auto& [stored_lookup, stored_entry] : ready->entries) {
                    CacheBuiltComputePipeline(compute_cache, stored_lookup,
                                              std::move(stored_entry));
                }
                it = FindComputePipeline(compute_cache, lookup);
            }
        } else {
            const VideoCommon::Nx2PipelineHold hold;
            std::optional<std::chrono::steady_clock::duration> waited;
            if (auto prebuilt = scheduled_compute_prebuild->Take(key, &waited)) {
                if (waited) {
                    ReportRuntimePipeline(RuntimeBuild::Prebuild, *waited);
                }
                for (auto& [stored_lookup, stored_entry] : prebuilt->entries) {
                    CacheBuiltComputePipeline(compute_cache, stored_lookup,
                                              std::move(stored_entry));
                }
                it = FindComputePipeline(compute_cache, lookup);
            }
        }
    }
    const bool is_new{it == compute_cache.end()};
    if (is_new) {
        auto created{CreateComputePipeline(key, shader.get())};
        const auto stored_key =
            created.pipeline ? TranslatedComputeKey(lookup, created.depends_on_local_memory_layout)
                             : lookup;
        it = compute_cache.try_emplace(stored_key).first;
        it->second = std::move(created);
    }
    ComputePipelineCacheEntry* entry{&it->second};
    const auto replace = [&](ComputePipelineCacheEntry&& rebuilt) {
        it = PublishComputeRebuild(compute_cache, it, std::move(rebuilt),
                                   [&](std::unique_ptr<ComputePipeline>&& pipeline) {
                                       retired_compute_pipelines.emplace_back(
                                           scheduler.CurrentTick(), std::move(pipeline));
                                   });
        entry = &it->second;
    };
    if (is_new) {
        // Built above
    } else if (entry->pending_rebuild) {
        if (entry->pending_rebuild->pipeline->IsBuilt()) {
            auto rebuilt{std::move(*entry->pending_rebuild)};
            entry->pending_rebuild.reset();
            if (rebuilt.pipeline->IsBound()) {
                replace(std::move(rebuilt));
            } else {
                LOG_WARNING(Render_Vulkan, "Keeping compute shader {:016x}: rebuild failed to compile",
                            key.unique_hash);
                retired_compute_pipelines.emplace_back(scheduler.CurrentTick(),
                                                       std::move(rebuilt.pipeline));
                entry->rebuilds = MaxComputeRebuilds;
            }
        }
    } else if (entry->pipeline && entry->pipeline->IsPrecompiled() &&
               entry->pipeline->BuildFailed()) {
        precompiled_rejected.insert(key.Hash());
        precompiled_failed.fetch_add(1, std::memory_order_relaxed);
        retired_compute_pipelines.emplace_back(scheduler.CurrentTick(),
                                               std::move(entry->pipeline));
        *entry = CreateComputePipeline(key, shader.get());
    } else if (!entry->pipeline && entry->refused_bound_buffer &&
               VideoCommon::RetryComputeHandleBankRefusal(*entry->refused_bound_buffer,
                                                          kepler_compute->regs.tex_cb_index,
                                                          entry->handle_bank_retries)) {
        // Refused for the bank the bound-buffer register named, which the lookup key leaves out:
        // the guest set a usable one, so translate again for it. The retry has its own count,
        // apart from the rebuilds PublishComputeRebuild counts.
        const u32 rebuilds = entry->rebuilds;
        const u32 retries = entry->handle_bank_retries + 1;
        replace(CreateComputePipeline(key, shader.get()));
        entry->rebuilds = rebuilds;
        entry->handle_bank_retries = retries;
    } else if (!entry->null_pointer_slots.empty() && entry->rebuilds < MaxComputeRebuilds &&
               StaleNullPointerSlot(*entry)) {
        // The translation dropped accesses through a pointer that was null back then. Which slots
        // the game fills depends on the area, so the new one keeps binding every pointer this one
        // binds, null now or not: a null pointer binds nothing.
        auto rebuilt{CreateComputePipeline(key, shader.get(), entry->mapped_pointers)};
        // The current translation keeps running until the new one's driver compile is done.
        if (rebuilt.pipeline && entry->pipeline && !rebuilt.pipeline->IsBuilt()) {
            entry->pending_rebuild =
                std::make_unique<ComputePipelineCacheEntry>(std::move(rebuilt));
        } else if (rebuilt.pipeline && (!entry->pipeline || rebuilt.pipeline->IsBound())) {
            replace(std::move(rebuilt));
        } else {
            // Keep the working translation when the new one cannot be built (for example a
            // narrow access that now stays global across two buffers) or its driver compile
            // already failed, and stop retrying.
            LOG_WARNING(Render_Vulkan, "Keeping compute shader {:016x}: rebuild failed: {}",
                        key.unique_hash,
                        rebuilt.pipeline ? std::string{"driver compile failed"} : rebuilt.failure);
            if (rebuilt.pipeline) {
                retired_compute_pipelines.emplace_back(scheduler.CurrentTick(),
                                                       std::move(rebuilt.pipeline));
            }
            entry->rebuilds = MaxComputeRebuilds;
        }
    }
    if (!ServesLookup(it->first, lookup)) {
        // A rebuild for another dispatch's layout finished: this one needs its own.
        return CurrentComputePipeline(native_key);
    }
    if (VideoCommon::StutterTrace::Enabled() && !std::exchange(entry->used, true)) {
        VideoCommon::StutterTrace::CountLookup(
            is_new ? VideoCommon::StutterTrace::Lookup::ComputeNew
                   : VideoCommon::StutterTrace::Lookup::ComputePrebuilt);
    }
    MaybeDumpCompute(key, shader.get());
    ComputePipeline* const result =
        entry->Get(kepler_compute->IsNativeMode(),
                   kepler_compute->regs.code_loc.Address() + qmd.program_start, key);
    if (result != nullptr) {
        constexpr auto save_interval = std::chrono::seconds{15};
        if (used_compute_this_session.insert(key.Hash()).second &&
            std::chrono::steady_clock::now() - used_pipelines_saved > save_interval) {
            SaveUsedPipelines();
        }
    }
    if (result != nullptr && kepler_compute->IsNativeMode()) {
        const u64 schema_gen = VideoCommon::Nx2ComputeWrites::Generation();
        const u64 code_addr = kepler_compute->regs.code_loc.Address() + qmd.program_start;
        const u64 as_id = gpu_memory->GetID();
        if (entry->write_schema_generation != schema_gen || entry->write_schema_addr != code_addr ||
            entry->write_schema_as != as_id) {
            VideoCommon::Nx2ComputeWrites::Publish(as_id, code_addr, result->ShaderInfo(),
                                                   entry->null_pointer_slots);
            entry->write_schema_generation = schema_gen;
            entry->write_schema_addr = code_addr;
            entry->write_schema_as = as_id;
        }
    }
    return result;
}

ComputePipeline* PipelineCache::UnlentComputePipeline(u64& native_key) {
    VideoCommon::GpuSplit::BackOwned("PipelineCache::UnlentComputePipeline");
    const auto shader{KnownComputeShader()};
    if (!shader) {
        return nullptr;
    }
    if (!TrySkipKnownComputeShader(shader.get())) {
        return nullptr;
    }
    const auto& qmd{kepler_compute->launch_description};
    const ComputePipelineCacheKey key{
        .unique_hash = shader->unique_hash,
        .shared_memory_size = qmd.shared_alloc,
        .workgroup_size{qmd.block_dim_x, qmd.block_dim_y, qmd.block_dim_z},
    };
    const auto it{FindComputePipeline(compute_cache, DispatchLookupKey(key))};
    if (it == compute_cache.end()) {
        return nullptr;
    }
    ComputePipelineCacheEntry& entry{it->second};
    if (!entry.pipeline || entry.pending_rebuild ||
        (!entry.null_pointer_slots.empty() && entry.rebuilds < MaxComputeRebuilds &&
         StaleNullPointerSlot(entry)) ||
        !KnownComputeShaderChecks(shader.get())) {
        return nullptr;
    }
    native_key = shader->lowered_native ? shader->lowered_native->native_program_key : 0;
    if (VideoCommon::StutterTrace::Enabled() && !std::exchange(entry.used, true)) {
        VideoCommon::StutterTrace::CountLookup(VideoCommon::StutterTrace::Lookup::ComputePrebuilt);
    }
    MaybeDumpCompute(key, shader.get());
    ComputePipeline* const result = entry.pipeline.get();
    if (result != nullptr) {
        used_compute_this_session.insert(key.Hash());
    }
    if (result != nullptr && kepler_compute->IsNativeMode()) {
        const u64 schema_gen = VideoCommon::Nx2ComputeWrites::Generation();
        const u64 code_addr = kepler_compute->regs.code_loc.Address() + qmd.program_start;
        const u64 as_id = gpu_memory->GetID();
        if (entry.write_schema_generation != schema_gen || entry.write_schema_addr != code_addr ||
            entry.write_schema_as != as_id) {
            VideoCommon::Nx2ComputeWrites::Publish(as_id, code_addr, result->ShaderInfo(),
                                                   entry.null_pointer_slots);
            entry.write_schema_generation = schema_gen;
            entry.write_schema_addr = code_addr;
            entry.write_schema_as = as_id;
        }
    }
    return result;
}

/// Loads the title's pipeline cache from disk and builds its pipelines, reporting progress through
/// `callback`, runs the shader precache when this boot asked for it, then (unless loading was
/// stopped) starts the background builds.
void PipelineCache::LoadDiskResources(u64 title_id, std::stop_token stop_loading,
                                      const VideoCore::DiskResourceLoadCallback& callback) {
    if (title_id == 0) {
        return;
    }
    if (!pipeline_cache_filename.empty()) {
        StopBackgroundJobs();
        serialization_thread.WaitForRequests();
        if (use_vulkan_pipeline_cache && !vulkan_pipeline_cache_filename.empty()) {
            SerializeVulkanPipelineCache(vulkan_pipeline_cache_filename, vulkan_pipeline_cache,
                                         CACHE_VERSION);
        }
        shader_cache_v2 = nullptr;
        cache_v2.reset();
        pipeline_binaries.reset();
    }

    namespace StutterTrace = VideoCommon::StutterTrace;
    const auto load_begin = std::chrono::steady_clock::now();
    StutterTrace::BootMarker("shader_load_begin");
    const auto shader_dir = Common::FS::NativePath(
        Common::FS::GetEdenPath(Common::FS::EdenPath::ShaderDir), Common::FS::PathUsage::Tree);
    const auto base_dir{shader_dir / fmt::format("{:016x}", title_id)};
    if (!Common::FS::CreateDir(shader_dir) || !Common::FS::CreateDir(base_dir)) {
        LOG_ERROR(Common_Filesystem, "Failed to create pipeline cache directories");
        return;
    }
    VideoCommon::ShaderProvenance::Open(base_dir);
    namespace CacheV2 = VideoCommon::ShaderCacheV2;
    pipeline_cache_filename = base_dir / CacheV2::FileName;
    // Left by a boot load that never finished (a driver crash, abort or hang): this boot builds
    // nothing from the cache. The lock is held for as long as the marker may be there, so while
    // another emulator holds it, its load is running (or its crash dump is being written).
    auto boot_marker = pipeline_cache_filename;
    boot_marker += ".booting";
    auto boot_lock_path = boot_marker;
    boot_lock_path += ".lock";
    const Common::FS::FileLock boot_lock{boot_lock_path};
    const bool build_at_boot =
        boot_lock.Held() ? !Common::FS::Exists(boot_marker) : !boot_lock.Busy();
    if (boot_lock.Busy()) {
        LOG_WARNING(Render_Vulkan, "Shader cache v2: another emulator is loading this title's "
                                   "cache; building none at boot this time");
    } else if (!build_at_boot) {
        LOG_WARNING(Render_Vulkan, "Shader cache v2: the last boot ended while building cached "
                                   "pipelines; building none at boot this time");
    }
    const auto migration =
        MigrateLegacyPipelineCache(base_dir, pipeline_cache_filename, MaxUsedPipelineAge(device));
    if (migration.version && migration.sources > 1) {
        LOG_INFO(Render_Vulkan,
                 "Shader cache v2 started from {} older caches (newest version {}): {} graphics "
                 "and {} compute pipelines ({} records collapsed), {} used-list entries",
                 migration.sources, *migration.version, migration.graphics, migration.compute,
                 migration.collapsed, migration.used);
    } else if (migration.version) {
        LOG_INFO(Render_Vulkan,
                 "Shader cache v2 started from the version {} cache: {} graphics and {} "
                 "compute pipelines ({} records collapsed), {} used-list entries",
                 *migration.version, migration.graphics, migration.compute, migration.collapsed,
                 migration.used);
    } else if (migration.failed) {
        LOG_WARNING(Render_Vulkan, "Couldn't start shader cache v2 from the older cache");
    }
    cache_v2 = std::make_unique<CacheV2::Cache>(pipeline_cache_filename);
    if (!build_at_boot) {
        cache_v2->KeepStalePrograms();
    }
    shader_cache_v2 = cache_v2.get();
    pipeline_binaries = PipelineBinaries::Open(device, base_dir);
    // Without the lock: another emulator's appends are complete records or a cut-off tail.
    // The payload hashes are checked on the shader job workers.
    auto log_v2 = std::make_shared<CacheV2::LogFile>(CacheV2::ReadLogFile(
        pipeline_cache_filename, [this](size_t count, const std::function<void(size_t)>& task) {
            VideoCommon::ParallelFor(*shader_jobs, count, task);
        }));
    cache_v2->LoadPrograms(log_v2->parsed.live);
    const CacheV2::LogStats& stats = log_v2->parsed.stats;
    LOG_INFO(Render_Vulkan,
             "Shader cache v2: {} bytes, {} live records, {} superseded, {} tombstones, {} "
             "damaged headers, {} damaged records, {} bytes skipped, {} bytes cut off",
             stats.file_size, stats.live, stats.superseded, stats.tombstones, stats.bad_headers,
             stats.bad_payloads, stats.skipped_bytes, stats.torn_tail_bytes);
    std::vector<u64> expired_sessions;
    used_pipelines =
        UsedPipelinesFromLog(log_v2->parsed.live, MaxUsedPipelineAge(device), expired_sessions);
    used_compute_pipelines =
        UsedComputePipelinesFromLog(log_v2->parsed.live, MaxUsedPipelineAge(device));
    for (const u64 session : expired_sessions) {
        cache_v2->Writer().Append(CacheV2::RecordKind::Tombstone, session,
                                  CacheV2::TombstonePayload(CacheV2::RecordKind::Used));
    }
    used_session_time = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             std::chrono::system_clock::now().time_since_epoch())
                                             .count());
    used_session_key = used_session_time ^ std::random_device{}();
    used_pipelines_saved = std::chrono::steady_clock::now();

    namespace ShaderWarm = VideoCommon::ShaderWarm;
    const bool precache =
        ShaderWarm::PrecacheBeforeStart(
            Settings::values.precache_shaders.GetValue(), ShaderWarm::TakeWarmBeforeStart(),
            ShaderWarm::WarmRequested(ShaderWarm::ComputeWarmPath(title_id))) &&
        build_at_boot;
    if (use_vulkan_pipeline_cache) {
        vulkan_pipeline_cache_filename =
            VideoCommon::VersionedPipelineCachePath(base_dir, "vulkan_pipelines", CACHE_VERSION);
        if (VideoCommon::CarryOverPipelineCache(
                base_dir, "vulkan_pipelines", VULKAN_CACHE_MAGIC_NUMBER,
                VideoCommon::CompatibleVulkanPipelineCacheVersions, CACHE_VERSION)
                .failed) {
            LOG_WARNING(Render_Vulkan,
                        "Couldn't copy the older driver pipeline cache; this one starts empty");
        }
        vulkan_pipeline_cache =
            LoadVulkanPipelineCache(vulkan_pipeline_cache_filename, CACHE_VERSION);
        if (!vulkan_pipeline_cache_restored) {
            // The precache progress names builds the lost cache held. Dropped before the empty
            // cache is saved, which would make the progress readable again at the next boot.
            std::error_code ec;
            std::filesystem::remove(
                ShaderWarm::WarmProgressPath(ShaderWarm::ComputeWarmPath(title_id)), ec);
        }
    }
    if (boot_lock.Held() && !Common::FS::NewFile(boot_marker)) {
        LOG_WARNING(Common_Filesystem, "Couldn't create {}",
                    Common::FS::PathToUTF8String(boot_marker));
    }
    LoadPipelinesV2(title_id, std::move(log_v2), stop_loading, callback, load_begin, precache,
                    build_at_boot);
    if (boot_lock.Held()) {
        Common::FS::RemoveFile(boot_marker);
    }
}

bool PipelineCache::KeyFitsDevice(const GraphicsPipelineCacheKey& key) const {
    if ((key.state.extended_dynamic_state != 0) != dynamic_features.has_extended_dynamic_state ||
        (key.state.extended_dynamic_state_2 != 0) !=
            dynamic_features.has_extended_dynamic_state_2 ||
        (key.state.extended_dynamic_state_2_logic_op != 0) !=
            dynamic_features.has_extended_dynamic_state_2_logic_op ||
        (key.state.extended_dynamic_state_3_blend != 0) !=
            dynamic_features.has_extended_dynamic_state_3_blend ||
        (key.state.extended_dynamic_state_3_enables != 0) !=
            dynamic_features.has_extended_dynamic_state_3_enables ||
        (key.state.color_write_enable_dynamic != 0) != dynamic_features.has_color_write_enable ||
        (key.state.dynamic_vertex_input != 0) != dynamic_features.has_dynamic_vertex_input) {
        return false;
    }
    const bool key_requests_provoking_last = key.state.provoking_vertex_last != 0;
    if (key_requests_provoking_last && !dynamic_features.has_provoking_vertex_last_mode) {
        return false;
    }
    const bool key_uses_transform_feedback = key.state.xfb_enabled != 0;
    return !key_uses_transform_feedback || !key_requests_provoking_last ||
           dynamic_features.has_provoking_vertex_tf_preserve;
}

PipelineBuildQueue PipelineCache::BuildQueue(bool build_in_parallel, u64 cpu_bytes) {
    if (!build_in_parallel) {
        return {.owner_builds = true};
    }
    return {.jobs = &*shader_jobs, .cpu_bytes = cpu_bytes, .driver_bytes = DriverCompileBytes};
}

std::shared_ptr<ShaderPools> PipelineCache::TakeSparePools() {
    {
        std::scoped_lock lock{spare_pools_mutex};
        if (!spare_pools.empty()) {
            auto pools = std::move(spare_pools.back());
            spare_pools.pop_back();
            return pools;
        }
    }
    return std::make_shared<ShaderPools>();
}

void PipelineCache::ReturnPools(std::shared_ptr<ShaderPools> pools) {
    ReturnShaderPools(std::move(pools), spare_pools_mutex, spare_pools);
}

void PipelineCache::StopBackgroundJobs() {
    StopZonePrewarm();
    if (async_translations) {
        // Their builds use the pipeline binaries and caches a reload replaces.
        async_translations.reset();
        async_translations.emplace(*shader_jobs, VideoCommon::ShaderJobPriority::Soon);
    }
    scheduled_prebuild.reset();
    scheduled_compute_prebuild.reset();
    DrainAsyncRuntimeBuilds();
}

void PipelineCache::StopZonePrewarm() {
    if (!zone_prewarm) {
        return;
    }
    Common::GameFileTrace::SetListener({});
    std::scoped_lock lock{zone_prewarm->mutex};
    if (zone_prewarm->queued != 0 || !zone_prewarm->records.empty()) {
        LOG_INFO(Render_Vulkan, "lichii-arc zone prewarm: {} pipelines queued this session, {} "
                 "cached records left",
                 zone_prewarm->queued, zone_prewarm->records.size());
    }
    zone_prewarm->active = false;
    zone_prewarm->cache = nullptr;
    zone_prewarm->records.clear();
    zone_prewarm.reset();
}

void PipelineCache::OnGameFile(const std::shared_ptr<ZoneState>& zone, const std::string& file) {
    const std::vector<u64> hashes = VideoCommon::ShaderProvenance::GraphicsFor(file);
    if (hashes.empty()) {
        return;
    }
    std::scoped_lock lock{zone->mutex};
    PipelineCache* const cache = zone->cache;
    if (!zone->active || cache == nullptr || !cache->scheduled_prebuild) {
        return;
    }
    size_t queued = 0;
    for (const u64 hash : hashes) {
        const auto it = zone->records.find(hash);
        if (it == zone->records.end()) {
            continue;
        }
        ZoneRecord record = std::move(it->second);
        zone->records.erase(it);
        const GraphicsPipelineCacheKey key = record.key;
        const u64 cpu_bytes = TranslationBytes(record.payload_size);
        const bool added = cache->scheduled_prebuild->Add(
            key, cpu_bytes, DriverCompileBytes, [cache, record = std::move(record)]() mutable {
                if (record.payload.empty()) {
                    auto read = VideoCommon::ShaderCacheV2::ReadRecordPayload(
                        cache->cache_v2->Writer().File(), VideoCommon::ShaderCacheV2::RecordKind::Graphics, record.record_key,
                        record.offset, record.payload_size);
                    if (!read) {
                        return std::unique_ptr<GraphicsPipeline>{};
                    }
                    record.payload = std::move(*read);
                }
                bool incomplete{};
                try {
                    return cache->TranslateCachedGraphics(record.payload, record.key, nullptr,
                                                          incomplete);
                } catch (const std::ios_base::failure&) {
                    return std::unique_ptr<GraphicsPipeline>{};
                }
            });
        queued += added ? 1 : 0;
    }
    zone->queued += queued;
    if (queued != 0) {
        LOG_INFO(Render_Vulkan, "lichii-arc zone prewarm: {} pipelines queued on reading {}",
                 queued, file);
    }
}

// Set while this thread translates a cached graphics record: CreateGraphicsPipeline drops one
// that reads a texture or image handle through a pointer its capture saw unmapped
// (Shader::Info::binds_unmapped_pointer_word) before it constructs the pipeline, and sets the flag
static thread_local bool* t_dropped_unmapped_pointer_word{};

std::unique_ptr<GraphicsPipeline> PipelineCache::TranslateCachedGraphics(
    std::span<const u8> payload, const GraphicsPipelineCacheKey& key,
    PipelineStatistics* statistics, bool& incomplete) {
    std::vector<FileEnvironment> envs;
    Common::UniqueFunction<void, std::istream&, FileEnvironment> read_compute{
        [](std::istream&, FileEnvironment) {
            throw std::ios_base::failure("Compute pipeline in another kind of record");
        }};
    Common::UniqueFunction<void, std::istream&, std::vector<FileEnvironment>> read_graphics{
        [&](std::istream& file, std::vector<FileEnvironment> read) {
            GraphicsPipelineCacheKey read_key;
            file.read(reinterpret_cast<char*>(&read_key), sizeof(read_key));
            VideoCommon::CheckGraphicsRecord(read_key.unique_hashes, read.size());
            envs = std::move(read);
        }};
    VideoCommon::ReadPipelinePayload(payload, read_compute, read_graphics);
    auto pools = TakeSparePools();
    SCOPE_EXIT {
        ReturnPools(std::move(pools));
    };
    boost::container::static_vector<Shader::Environment*, Maxwell::MaxShaderProgram> env_ptrs;
    for (auto& env : envs) {
        env_ptrs.push_back(&env);
    }
    bool dropped{};
    t_dropped_unmapped_pointer_word = &dropped;
    SCOPE_EXIT {
        t_dropped_unmapped_pointer_word = nullptr;
    };
    auto pipeline{CreateGraphicsPipeline(*pools, key, MakeSpan(env_ptrs), statistics, false)};
    if (dropped) {
        // The record froze a storage pointer the capture saw null (graphics translations aren't
        // rebuilt when it fills, compute ones are): captured again when the game draws it.
        LOG_INFO(Render_Vulkan,
                 "Pipeline record {:016x} reads a texture or image handle through a pointer it saw "
                 "unmapped; capturing it again",
                 key.Hash());
        incomplete = true;
        return nullptr;
    }
    const u32 read_properties = host_info.EnvironmentReadProperties();
    incomplete = std::ranges::any_of(envs, [read_properties](const FileEnvironment& env) {
        return env.LacksRecordedValue(read_properties);
    });
    if (incomplete) {
        return nullptr;
    }
    return pipeline;
}

void PipelineCache::LoadPipelinesV2(u64 title_id,
                                    std::shared_ptr<const VideoCommon::ShaderCacheV2::LogFile> log,
                                    std::stop_token stop_loading,
                                    const VideoCore::DiskResourceLoadCallback& callback,
                                    std::chrono::steady_clock::time_point load_begin, bool precache,
                                    bool build_at_boot) {
    namespace CacheV2 = VideoCommon::ShaderCacheV2;
    namespace StutterTrace = VideoCommon::StutterTrace;
    using CacheV2::RecordKind;
    using VideoCommon::ShaderJobPriority;
    auto& jobs = *shader_jobs;
    const u32 read_properties = host_info.EnvironmentReadProperties();

    // The boot builds (Soon), which Loading Shaders waits for, and the background prebuild. A
    // stopped load cancels both; the workers stay for the game.
    const VideoCommon::ShaderJobBatch boot = jobs.CreateBatch();
    // Every driver worker compiles until Loading Shaders ends, or this function returns early
    std::optional<VideoCommon::ShaderJobScheduler::DriverBoost> boot_boost;
    if (build_at_boot) {
        boot_boost.emplace(jobs);
    }
    const auto has_room = [this] { return HasRoomForUnusedPipeline(); };
    scheduled_prebuild.emplace(jobs, has_room);
    scheduled_compute_prebuild.emplace(jobs, has_room);
    prebuild_load_begin.reset();
    const std::stop_callback cancel_load{
        stop_loading,
        [&jobs, boot, prebuild = scheduled_prebuild->Batch(),
         compute_prebuild = scheduled_compute_prebuild->Batch()] {
            jobs.Cancel(boot);
            jobs.Cancel(prebuild);
            jobs.Cancel(compute_prebuild);
        }};

    struct {
        std::mutex mutex;
        size_t total{};
        size_t built{};
        size_t compute_layouts{};
        size_t compute_built{};
        size_t graphics_built{};
        size_t graphics_left_out{}; ///< RoomForUnusedPipeline
        /// Older sessions' used pipelines in the prebuild, shown in the load's progress
        size_t older_used{};
        bool has_loaded{};
        DriverBuildTimes driver_builds;
        std::unique_ptr<PipelineStatistics> statistics;
        /// Records the load never chooses, as in the old cache; begin is the index in records
        std::vector<VideoCommon::PipelineRecord> incomplete;
        std::vector<std::pair<u64, VideoCommon::PipelineRecord>> incomplete_graphics;
        std::vector<VideoCommon::PipelineRecord> copies;
    } state;
    if (device.IsKhrPipelineExecutablePropertiesEnabled()) {
        state.statistics = std::make_unique<PipelineStatistics>(device);
    }
    // Under state.mutex
    const auto built_one = [&state, &callback] {
        ++state.built;
        if (state.has_loaded) {
            callback(VideoCore::LoadCallbackStage::Build, state.built,
                     state.total + state.older_used);
        }
    };
    // The graphics and compute records read, by the index a PipelineRecord's begin stands for
    std::vector<const CacheV2::LogRecord*> records;
    const auto pipeline_record = [&records](size_t index) {
        return VideoCommon::PipelineRecord{.begin = index, .end = index + 1, .hash = records[index]->key};
    };
    // Intact, but not a record this build reads: it goes.
    const auto unreadable = [this](const CacheV2::LogRecord& record, const char* reason) {
        LOG_ERROR(Common_Filesystem, "Shader cache v2 record {:016x}: {}", record.key, reason);
        cache_v2->Writer().Append(RecordKind::Tombstone, record.key,
                                  CacheV2::TombstonePayload(record.kind));
    };

    // One pass over the records without reading them, which the jobs do in parallel: all
    // translations of a compute key go to one job, which selects candidates by layout.
    ::Common::unordered_map<ComputePipelineCacheKey, std::vector<size_t>> compute_keys;
    struct BootGraphics {
        size_t index;
        GraphicsPipelineCacheKey key;
        bool spare; ///< In no recent session's used list
    };
    std::vector<BootGraphics> boot_graphics;
    std::vector<std::pair<size_t, GraphicsPipelineCacheKey>> skipped_graphics;
    struct OlderUsed {
        size_t index;
        GraphicsPipelineCacheKey key;
        u8 age;
    };
    std::vector<OlderUsed> older_used;
    std::vector<CacheV2::ProgramRecord> stale_programs;
    for (const CacheV2::LogRecord& record : log->parsed.live) {
        if (record.kind != RecordKind::Program) {
            continue;
        }
        const auto stamp = CacheV2::ProgramStamp(record.payload);
        if (!stamp) {
            continue;
        }
        cache_v2->AddProgram(record.key, *stamp);
        if (*stamp != CacheV2::LoweringStamp()) {
            if (auto program = CacheV2::DecodeProgram(record.payload);
                program && CacheV2::ProgramKey(*program) == record.key) {
                stale_programs.push_back(std::move(*program));
            }
        }
    }
    // Programs another build recorded are lowered again before any of their pipelines is built:
    // the records of those whose code or texture bound buffer changed move to this build's code
    // (a pipeline key holds the code's hash alone, so one built from the old record would be hit
    // with the new texture bound buffer). Their own records follow last, so that a load cut short
    // does this again at the next boot.
    std::shared_ptr<const std::vector<CacheV2::LogAppend>> relinked_appends;
    std::vector<CacheV2::LogRecord> relinked_records;
    std::unordered_set<u64> replaced_records;
    if (build_at_boot && !stale_programs.empty() && !stop_loading.stop_requested()) {
        const size_t stale_count = stale_programs.size();
        CacheV2::ForEach for_each = [&jobs](size_t count, const std::function<void(size_t)>& task) {
            VideoCommon::ParallelFor(jobs, count, task);
        };
        RevalidatedPrograms revalidated =
            RevalidateProgramRecords(std::move(stale_programs), for_each);
        relinked_appends = std::make_shared<const std::vector<CacheV2::LogAppend>>(
            RelinkPipelineRecords(log->parsed.live, revalidated.relinked,
                                  [&stop_loading] { return stop_loading.stop_requested(); }));
        if (!stop_loading.stop_requested()) {
            for (const CacheV2::LogAppend& append : *relinked_appends) {
                cache_v2->Writer().Append({relinked_appends, &append});
                replaced_records.insert(append.key);
                if (append.kind == RecordKind::Tombstone) {
                    continue;
                }
                relinked_records.push_back({.kind = append.kind,
                                            .flags = 0,
                                            .key = append.key,
                                            .offset = 0,
                                            .payload = append.payload});
            }
            for (const CacheV2::LogAppend& append : RelinkUsedPipelines(
                     log->parsed.live, *relinked_appends, MaxUsedPipelineAge(device),
                     used_pipelines, &used_compute_pipelines)) {
                cache_v2->Writer().Append(append.kind, append.key, append.payload);
            }
            for (const CacheV2::ProgramRecord& program : revalidated.unchanged) {
                cache_v2->RecordProgram(program);
            }
            for (const auto& [hash, relinked] : revalidated.relinked) {
                cache_v2->RecordProgram(relinked.program);
            }
            for (const u64 key : revalidated.superseded_program_keys) {
                cache_v2->Writer().Append(RecordKind::Tombstone, key,
                                          CacheV2::TombstonePayload(RecordKind::Program));
            }
            LOG_INFO(Render_Vulkan,
                     "Shader cache v2: {} programs of another build lowered again, {} to other "
                     "code or texture bound buffer, {} pipeline records moved to it",
                     stale_count, revalidated.relinked.size(), relinked_records.size());
        }
    }
    std::vector<const CacheV2::LogRecord*> plan;
    plan.reserve(log->parsed.live.size() + relinked_records.size());
    for (const CacheV2::LogRecord& record : log->parsed.live) {
        if (record.kind == RecordKind::Program ||
            ((record.kind == RecordKind::Graphics || record.kind == RecordKind::Compute) &&
             replaced_records.contains(record.key))) {
            continue;
        }
        plan.push_back(&record);
    }
    for (const CacheV2::LogRecord& record : relinked_records) {
        plan.push_back(&record);
    }

    size_t graphics_records = 0;
    size_t compute_records = 0;
    size_t skipped_pipelines = 0;
    size_t queued_graphics = 0;
    // build_all_cached_shaders, or a game whose shaders the user asked to precompile: the rest
    // too, in the room the recent sessions' pipelines leave under the pipelines kept built
    const bool build_all =
        Settings::values.build_all_cached_shaders.GetValue() ||
        VideoCommon::ShaderWarm::WarmRequested(VideoCommon::ShaderWarm::ComputeWarmPath(title_id));
    const size_t kept_pipelines = KeptPipelines();
    const size_t boot_used =
        used_pipelines.empty() ? MaxPipelinesWithoutUsedList : used_pipelines.size();
    const size_t spare_pipelines = kept_pipelines == 0
                                       ? std::numeric_limits<size_t>::max()
                                       : kept_pipelines - std::min(kept_pipelines, boot_used);
    size_t queued_spare = 0;
    // Native keys are canonical (FixedPipelineState::CanonicalizeNative). A record an older build
    // wrote holds its key as that draw made it: it is built under the canonical key, which draws
    // now look up, and the used list may name it by either. Reading the environments for this
    // runs on the shader job workers.
    std::vector<std::optional<GraphicsPipelineCacheKey>> canonical_keys(plan.size());
    VideoCommon::ParallelFor(jobs, plan.size(), [&](size_t index) {
        const CacheV2::LogRecord& record = *plan[index];
        if (record.kind != RecordKind::Graphics || stop_loading.stop_requested()) {
            return;
        }
        Common::UniqueFunction<void, std::istream&, FileEnvironment> read_compute{
            [](std::istream&, FileEnvironment) {}};
        Common::UniqueFunction<void, std::istream&, std::vector<FileEnvironment>> read_graphics{
            [&](std::istream& file, std::vector<FileEnvironment> envs) {
                GraphicsPipelineCacheKey key;
                file.read(reinterpret_cast<char*>(&key), sizeof(key));
                if (!file || envs.size() > Maxwell::MaxShaderProgram) {
                    return;
                }
                boost::container::static_vector<const Shader::Environment*,
                                                Maxwell::MaxShaderProgram>
                    env_ptrs;
                for (const auto& env : envs) {
                    env_ptrs.push_back(&env);
                }
                CanonicalizeNativeKey(key, env_ptrs);
                canonical_keys[index] = key;
            }};
        try {
            VideoCommon::ReadPipelinePayload(record.payload, read_compute, read_graphics);
        } catch (const std::exception&) {
            // Unreadable: the plan below reports it when it reads the key, or its build does.
        }
    });
    for (size_t plan_index = 0; plan_index < plan.size(); ++plan_index) {
        const CacheV2::LogRecord& record = *plan[plan_index];
        if (stop_loading.stop_requested()) {
            break;
        }
        if (record.kind == RecordKind::Compute) {
            ++compute_records;
            const auto key = PipelineRecordKey<ComputePipelineCacheKey>(record.payload);
            if (!key) {
                unreadable(record, "Compute pipeline record without a key");
                continue;
            }
            if (!build_at_boot) {
                continue;
            }
            compute_keys[*key].push_back(records.size());
            records.push_back(&record);
            continue;
        }
        if (record.kind != RecordKind::Graphics) {
            continue;
        }
        ++graphics_records;
        auto key = PipelineRecordKey<GraphicsPipelineCacheKey>(record.payload);
        if (!key) {
            unreadable(record, "Graphics pipeline record without a key");
            continue;
        }
        const u64 stored_hash = key->Hash();
        if (canonical_keys[plan_index]) {
            key = canonical_keys[plan_index];
        }
        const size_t index = records.size();
        records.push_back(&record);
        if (!KeyFitsDevice(*key)) {
            continue;
        }
        const u64 hash = key->Hash();
        if (!disk_pipelines.insert(hash).second) {
            continue;
        }
        if (!build_at_boot) {
            ++skipped_pipelines;
            continue;
        }
        auto used_age = used_pipelines.find(hash);
        if (used_age == used_pipelines.end()) {
            // A record an older build wrote: the used list may name it by its stored key.
            used_age = used_pipelines.find(stored_hash);
        }
        if (!build_all && used_age != used_pipelines.end() &&
            used_age->second >= AwaitedUsedSessions) {
            older_used.push_back({index, *key, used_age->second});
            continue;
        }
        const bool used = used_pipelines.empty() ? queued_graphics < MaxPipelinesWithoutUsedList
                                                 : used_age != used_pipelines.end();
        const bool spare = !used && build_all && queued_spare < spare_pipelines;
        if (used || spare) {
            queued_spare += spare ? 1 : 0;
            ++queued_graphics;
            boot_graphics.push_back({index, *key, spare});
            continue;
        }
        ++skipped_pipelines;
        skipped_graphics.emplace_back(index, *key);
    }

    // Older sessions' used pipelines and the skipped records go to the background prebuild, which
    // holds each built until a draw takes it: as many as the kept limit leaves past the boot
    // builds, the used ones first (most recent session first), the rest left for their first draw.
    // A job reads its record again from the file, except one this boot wrote again (relinked),
    // which isn't there yet (offset 0).
    struct PrebuildRecord {
        GraphicsPipelineCacheKey key;
        u64 record_key;
        u64 offset;
        u64 payload_size;
        std::vector<u8> payload;
    };
    const auto prebuild_record = [&records](size_t index, const GraphicsPipelineCacheKey& key) {
        const CacheV2::LogRecord& record = *records[index];
        return PrebuildRecord{
            .key = key,
            .record_key = record.key,
            .offset = record.offset,
            .payload_size = record.payload.size(),
            .payload = record.offset == 0 ? std::vector<u8>(record.payload.begin(),
                                                            record.payload.end())
                                          : std::vector<u8>{},
        };
    };
    std::ranges::reverse(older_used);
    std::ranges::stable_sort(older_used, {}, &OlderUsed::age);
    const size_t prebuild_limit = PrebuildLimit(kept_pipelines, queued_graphics);
    const size_t older_admitted = std::min(older_used.size(), prebuild_limit);
    const size_t older_left = older_used.size() - older_admitted;
    std::vector<PrebuildRecord> prebuild;
    for (size_t older = 0; older < older_admitted; ++older) {
        prebuild.push_back(prebuild_record(older_used[older].index, older_used[older].key));
    }
    // lichii-arc zone prewarm: every record the boot and the prebuild leave for its first draw.
    std::vector<std::pair<size_t, GraphicsPipelineCacheKey>> zone_candidates;
    if (VideoCommon::ShaderProvenance::ZonePrewarm()) {
        for (size_t older = older_admitted; older < older_used.size(); ++older) {
            zone_candidates.emplace_back(older_used[older].index, older_used[older].key);
        }
        zone_candidates.insert(zone_candidates.end(), skipped_graphics.begin(),
                               skipped_graphics.end());
    }
    older_used.clear();
    for (const auto& [index, key] :
         NewestFirst(std::move(skipped_graphics), prebuild_limit - older_admitted)) {
        prebuild.push_back(prebuild_record(index, key));
    }

    std::shared_ptr<ZoneState> zone_state;
    if (!zone_candidates.empty()) {
        std::unordered_set<u64> admitted;
        for (const auto& record : prebuild) {
            admitted.insert(record.key.Hash());
        }
        zone_state = std::make_shared<ZoneState>();
        for (const auto& [index, key] : zone_candidates) {
            const u64 hash = key.Hash();
            if (admitted.contains(hash)) {
                continue;
            }
            PrebuildRecord record = prebuild_record(index, key);
            zone_state->records.try_emplace(hash, ZoneRecord{
                                                      .key = record.key,
                                                      .record_key = record.record_key,
                                                      .offset = record.offset,
                                                      .payload_size = record.payload_size,
                                                      .payload = std::move(record.payload),
                                                  });
        }
        zone_candidates.clear();
    }
    struct ComputePrebuildEntry {
        ComputePipelineCacheKey key;
        struct RecordRef {
            u64 record_key;
            u64 offset;
            u64 payload_size;
            std::vector<u8> payload;
        };
        std::vector<RecordRef> records;
        u64 largest_payload{};
        u64 total_payload{};
        bool older_used{};
        u8 age{};
    };
    std::vector<std::pair<ComputePipelineCacheKey, std::vector<size_t>>> boot_compute;
    std::vector<ComputePrebuildEntry> deferred_compute;
    const auto make_compute_prebuild = [&records](const ComputePipelineCacheKey& key,
                                                  const std::vector<size_t>& indices,
                                                  bool is_older_used, u8 age) {
        ComputePrebuildEntry entry{.key = key, .older_used = is_older_used, .age = age};
        entry.records.reserve(indices.size());
        for (const size_t index : indices) {
            const CacheV2::LogRecord& record = *records[index];
            const u64 sz = record.payload.size();
            entry.largest_payload = std::max(entry.largest_payload, sz);
            entry.total_payload += sz;
            entry.records.push_back({
                .record_key = record.key,
                .offset = record.offset,
                .payload_size = sz,
                .payload = record.offset == 0 ? std::vector<u8>(record.payload.begin(),
                                                                record.payload.end())
                                              : std::vector<u8>{},
            });
        }
        return entry;
    };
    if (build_all) {
        for (auto& [key, indices] : compute_keys) {
            boot_compute.emplace_back(key, std::move(indices));
        }
    } else if (used_compute_pipelines.empty()) {
        // Without a compute used list (first boot on an existing cache), boot the newest compute
        // keys synchronously and move older ones to background prebuild.
        std::vector<std::pair<size_t, ComputePipelineCacheKey>> ordered;
        ordered.reserve(compute_keys.size());
        for (const auto& [key, indices] : compute_keys) {
            ordered.emplace_back(indices.back(), key);
        }
        std::ranges::sort(ordered, std::ranges::greater{},
                          [](const auto& item) { return item.first; });
        for (size_t i = 0; i < ordered.size(); ++i) {
            auto& indices = compute_keys.at(ordered[i].second);
            if (i < MaxComputeWithoutUsedList) {
                boot_compute.emplace_back(ordered[i].second, std::move(indices));
            } else {
                deferred_compute.push_back(
                    make_compute_prebuild(ordered[i].second, indices, false, 0));
            }
        }
    } else {
        std::vector<ComputePrebuildEntry> older_compute;
        std::vector<ComputePrebuildEntry> unused_compute;
        for (auto& [key, indices] : compute_keys) {
            const auto used_age = used_compute_pipelines.find(key.Hash());
            if (used_age != used_compute_pipelines.end() &&
                used_age->second < AwaitedUsedSessions) {
                boot_compute.emplace_back(key, std::move(indices));
            } else if (used_age != used_compute_pipelines.end()) {
                older_compute.push_back(
                    make_compute_prebuild(key, indices, true, used_age->second));
            } else {
                unused_compute.push_back(make_compute_prebuild(key, indices, false, 0));
            }
        }
        std::ranges::stable_sort(older_compute, {}, &ComputePrebuildEntry::age);
        deferred_compute.reserve(older_compute.size() + unused_compute.size());
        for (auto& entry : older_compute) {
            deferred_compute.push_back(std::move(entry));
        }
        for (auto& entry : unused_compute) {
            deferred_compute.push_back(std::move(entry));
        }
    }
    const size_t deferred_compute_count = deferred_compute.size();

    for (auto& [key, indices] : boot_compute) {
        ++state.total;
        u64 largest_payload = 0;
        u64 payload_bytes = 0;
        for (const size_t index : indices) {
            const u64 size = records[index]->payload.size();
            largest_payload = std::max(largest_payload, size);
            payload_bytes += size;
        }
        jobs.Submit(
            {
                .priority = ShaderJobPriority::Soon,
                .cpu_bytes = TranslationBytes(largest_payload) + payload_bytes,
                .driver_bytes = DriverCompileBytes,
                .cpu = [this, &state, &built_one, &records, &pipeline_record, &unreadable, key,
                        job_indices = std::move(indices), stop_loading,
                        read_properties](VideoCommon::ShaderJobContext& context)
                    -> VideoCommon::ShaderDriverStage {
                    std::vector<CachedComputeTranslation> candidates;
                    candidates.reserve(job_indices.size());
                    for (const size_t index : job_indices) {
                        const CacheV2::LogRecord& record = *records[index];
                        try {
                            candidates.push_back(ReadCachedComputeTranslation(
                                record.payload, pipeline_record(index), key));
                        } catch (const std::ios_base::failure& e) {
                            unreadable(record, e.what());
                        }
                    }
                    auto pools = TakeSparePools();
                    SCOPE_EXIT {
                        ReturnPools(std::move(pools));
                    };
                    std::vector<std::pair<ComputePipelineLookupKey, ComputePipelineCacheEntry>> entries;
                    auto load = RestoreCachedComputeLayouts(
                        key, std::move(candidates), read_properties,
                        [&](const ComputePipelineLookupKey& lookup, FileEnvironment& env,
                            CachedComputeScope scope) {
                            if (context.StopRequested()) {
                                return CachedComputeResult::Cancelled;
                            }
                            pools->ReleaseContents();
                            const bool probe = scope == CachedComputeScope::AnyLayoutOnly;
                            auto entry = CreateComputePipeline(*pools, lookup, env,
                                                               state.statistics.get(), false,
                                                               nullptr, nullptr, probe);
                            if (!entry.pipeline) {
                                return entry.depends_on_local_memory_layout
                                           ? CachedComputeResult::ExactLayout
                                           : CachedComputeResult::Failed;
                            }
                            const bool layout_dependent = scope == CachedComputeScope::ExactLayoutOnly ||
                                                          entry.depends_on_local_memory_layout;
                            entries.emplace_back(TranslatedComputeKey(lookup, layout_dependent),
                                                 std::move(entry));
                            return layout_dependent ? CachedComputeResult::ExactLayout
                                                    : CachedComputeResult::AnyLayout;
                        });
                    std::scoped_lock lock{state.mutex};
                    state.compute_layouts += std::max<size_t>(1, load.layouts);
                    state.incomplete.insert(state.incomplete.end(), load.incomplete.begin(),
                                            load.incomplete.end());
                    state.copies.insert(state.copies.end(), load.copies.begin(), load.copies.end());
                    if (entries.empty()) {
                        built_one();
                        return {};
                    }
                    return [this, &state, &built_one, stop_loading,
                            entries = std::move(entries)]() mutable {
                        for (auto& [lookup, entry] : entries) {
                            if (stop_loading.stop_requested()) {
                                break;
                            }
                            const auto begin = std::chrono::steady_clock::now();
                            entry.pipeline->Build();
                            const auto elapsed = std::chrono::steady_clock::now() - begin;
                            std::scoped_lock driver_lock{state.mutex};
                            state.driver_builds.Add(elapsed);
                            if (CacheBuiltComputePipeline(compute_cache, lookup,
                                                          std::move(entry))) {
                                ++state.compute_built;
                            }
                        }
                        std::scoped_lock driver_lock{state.mutex};
                        built_one();
                    };
                },
            },
            &boot);
    }
    boot_compute.clear();
    compute_keys.clear();
    const auto leave_out = [this, &state, &built_one](bool spare) {
        if (!spare || HasRoomForUnusedPipeline()) {
            return false;
        }
        std::scoped_lock lock{state.mutex};
        ++state.graphics_left_out;
        built_one();
        return true;
    };
    for (const auto& [index, key, spare] : boot_graphics) {
        ++state.total;
        const CacheV2::LogRecord& record = *records[index];
        jobs.Submit(
            {
                .priority = ShaderJobPriority::Soon,
                .cpu_bytes = TranslationBytes(record.payload.size()),
                .driver_bytes = DriverCompileBytes,
                .cpu = [this, &state, &built_one, &pipeline_record, &unreadable, &leave_out,
                        &record, index, key, spare](VideoCommon::ShaderJobContext& context)
                    -> VideoCommon::ShaderDriverStage {
                    if (leave_out(spare)) {
                        return {};
                    }
                    std::unique_ptr<GraphicsPipeline> pipeline;
                    bool incomplete{};
                    if (!context.StopRequested()) {
                        try {
                            pipeline = TranslateCachedGraphics(record.payload, key,
                                                               state.statistics.get(), incomplete);
                        } catch (const std::ios_base::failure& e) {
                            unreadable(record, e.what());
                        }
                    }
                    if (!pipeline) {
                        std::scoped_lock lock{state.mutex};
                        if (incomplete) {
                            state.incomplete_graphics.emplace_back(key.Hash(),
                                                                   pipeline_record(index));
                        }
                        built_one();
                        return {};
                    }
                    return [this, &state, &built_one, &leave_out, key, spare,
                            pipeline = std::move(pipeline)]() mutable {
                        if (leave_out(spare)) {
                            return;
                        }
                        const auto begin = std::chrono::steady_clock::now();
                        pipeline->Build();
                        const auto elapsed = std::chrono::steady_clock::now() - begin;
                        std::scoped_lock lock{state.mutex};
                        state.driver_builds.Add(elapsed);
                        state.graphics_built += pipeline->Failed() ? 0 : 1;
                        graphics_cache.emplace(key, std::move(pipeline));
                        built_one();
                    };
                },
            },
            &boot);
    }
    boot_graphics.clear();

    const auto add_to_prebuild = [this](PrebuildRecord& record,
                                        VideoCommon::ShaderJobHandle* job = nullptr) {
        const GraphicsPipelineCacheKey key = record.key;
        const u64 cpu_bytes = TranslationBytes(record.payload_size);
        scheduled_prebuild->Add(
            key, cpu_bytes, DriverCompileBytes,
            [this, record = std::move(record)]() mutable {
                if (record.payload.empty()) {
                    auto read = CacheV2::ReadRecordPayload(cache_v2->Writer().File(),
                                                           RecordKind::Graphics, record.record_key,
                                                           record.offset, record.payload_size);
                    if (!read) {
                        return std::unique_ptr<GraphicsPipeline>{};
                    }
                    record.payload = std::move(*read);
                }
                bool incomplete{};
                try {
                    auto pipeline = TranslateCachedGraphics(record.payload, record.key, nullptr,
                                                            incomplete);
                    if (incomplete) {
                        std::scoped_lock lock{incomplete_prebuilds_mutex};
                        RemoveIncompletePrebuild(cache_v2->Writer(), record.record_key,
                                                 record.key.Hash(), incomplete_prebuilds);
                    }
                    return pipeline;
                } catch (const std::ios_base::failure&) {
                    return std::unique_ptr<GraphicsPipeline>{};
                }
            },
            job);
    };
    const auto add_compute_to_prebuild = [this, read_properties](
                                             ComputePrebuildEntry& entry,
                                             VideoCommon::ShaderJobHandle* job = nullptr) {
        const ComputePipelineCacheKey key = entry.key;
        const u64 cpu_bytes = TranslationBytes(entry.largest_payload) + entry.total_payload;
        scheduled_compute_prebuild->Add(
            key, cpu_bytes, DriverCompileBytes,
            [this, read_properties, entry = std::move(entry)]() mutable {
                std::vector<CachedComputeTranslation> candidates;
                candidates.reserve(entry.records.size());
                for (size_t i = 0; i < entry.records.size(); ++i) {
                    auto& rec = entry.records[i];
                    if (rec.payload.empty()) {
                        auto read = CacheV2::ReadRecordPayload(
                            cache_v2->Writer().File(), RecordKind::Compute, rec.record_key,
                            rec.offset, rec.payload_size);
                        if (!read) {
                            continue;
                        }
                        rec.payload = std::move(*read);
                    }
                    try {
                        candidates.push_back(ReadCachedComputeTranslation(
                            rec.payload,
                            VideoCommon::PipelineRecord{.begin = i, .end = i + 1, .hash = rec.record_key},
                            entry.key));
                    } catch (const std::ios_base::failure&) {
                    }
                }
                if (candidates.empty()) {
                    return std::unique_ptr<ComputePrebuildBatch>{};
                }
                auto pools = TakeSparePools();
                SCOPE_EXIT {
                    ReturnPools(std::move(pools));
                };
                auto batch_result = std::make_unique<ComputePrebuildBatch>();
                (void)RestoreCachedComputeLayouts(
                    entry.key, std::move(candidates), read_properties,
                    [&](const ComputePipelineLookupKey& lookup, FileEnvironment& env,
                        CachedComputeScope scope) {
                        pools->ReleaseContents();
                        const bool probe = scope == CachedComputeScope::AnyLayoutOnly;
                        auto built =
                            CreateComputePipeline(*pools, lookup, env, nullptr, false, nullptr,
                                                  nullptr, probe);
                        if (!built.pipeline) {
                            return built.depends_on_local_memory_layout
                                       ? CachedComputeResult::ExactLayout
                                       : CachedComputeResult::Failed;
                        }
                        const bool layout_dependent = scope == CachedComputeScope::ExactLayoutOnly ||
                                                      built.depends_on_local_memory_layout;
                        batch_result->entries.emplace_back(
                            TranslatedComputeKey(lookup, layout_dependent), std::move(built));
                        return layout_dependent ? CachedComputeResult::ExactLayout
                                                : CachedComputeResult::AnyLayout;
                    });
                if (batch_result->entries.empty()) {
                    return std::unique_ptr<ComputePrebuildBatch>{};
                }
                return batch_result;
            },
            job);
    };
    // See PrebuildStartsWithBootBuilds. The older sessions' pipelines come first.
    const bool prebuild_with_boot = PrebuildStartsWithBootBuilds(
        precache, use_vulkan_pipeline_cache && !device.CanReadPipelineCacheDuringBuilds());
    const size_t deferred_pipelines = prebuild.size();
    std::vector<VideoCommon::ShaderJobHandle> older_jobs;
    const auto start_prebuild = [&] {
        for (size_t index = 0; index < prebuild.size(); ++index) {
            VideoCommon::ShaderJobHandle job;
            add_to_prebuild(prebuild[index], index < older_admitted ? &job : nullptr);
            if (job) {
                older_jobs.push_back(std::move(job));
            }
        }
        prebuild.clear();
        for (auto& entry : deferred_compute) {
            VideoCommon::ShaderJobHandle job;
            const bool is_older = entry.older_used;
            add_compute_to_prebuild(entry, is_older ? &job : nullptr);
            if (job) {
                older_jobs.push_back(std::move(job));
            }
        }
        deferred_compute.clear();
        if (deferred_pipelines != 0 || deferred_compute_count != 0) {
            prebuild_load_begin = load_begin;
        }
    };
    // Loading Shaders goes on while the older sessions' pipelines build, until the load has run
    // OlderUsedPipelinesWait.
    const auto await_older = [&] {
        if (older_jobs.empty()) {
            return;
        }
        size_t older_built = 0;
        while (!stop_loading.stop_requested()) {
            older_built = static_cast<size_t>(std::ranges::count_if(
                older_jobs, [](const VideoCommon::ShaderJobHandle& job) { return job.Ready(); }));
            callback(VideoCore::LoadCallbackStage::Build, state.built + older_built,
                     state.total + older_jobs.size());
            if (older_built == older_jobs.size() ||
                std::chrono::steady_clock::now() - load_begin >= OlderUsedPipelinesWait) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{100});
        }
        LOG_INFO(Render_Vulkan,
                 "Shader cache v2: {} of the {} pipelines only older sessions used built before "
                 "the game started, {:.1f} s into the load; the rest keep building in the "
                 "background",
                 older_built, older_jobs.size(),
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - load_begin)
                     .count());
    };
    if (prebuild_with_boot) {
        start_prebuild();
    }

    LOG_INFO(Render_Vulkan, "Total Pipeline Count: {}", state.total);
    if (kept_pipelines != 0) {
        LOG_INFO(Render_Vulkan,
                 "Unused graphics pipelines are destroyed only past {} built{}", kept_pipelines,
                 build_all ? "; all cached ones are built at boot up to that" : "");
    }
    {
        std::scoped_lock lock{state.mutex};
        state.older_used = older_jobs.size();
        callback(VideoCore::LoadCallbackStage::Build, state.built, state.total + state.older_used);
        state.has_loaded = true;
    }
    boot.Wait();
    if (prebuild_with_boot) {
        await_older();
    }
    // The game starts: the background prebuild and play builds keep to driver_threads.
    boot_boost.reset();
    {
        const size_t used_sessions = std::min<size_t>(
            static_cast<size_t>(std::ranges::count_if(
                log->parsed.live,
                [](const CacheV2::LogRecord& record) { return record.kind == RecordKind::Used; })),
            MaxUsedPipelineAge(device));
        const std::string chosen =
            used_pipelines.empty() ? fmt::format("no used list: the first {} graphics records",
                                                 MaxPipelinesWithoutUsedList)
                                   : fmt::format("the used list of {} pipelines from {} sessions",
                                                 used_pipelines.size(), used_sessions);
        LOG_INFO(
            Render_Vulkan,
            "Shader cache v2 boot load{}: {:.1f} s, {} of {} compute ({} deferred to background) "
            "and {} of {} graphics pipelines built ({}{}), {} only older sessions used and {} more "
            "cached graphics pipelines skipped at boot, {} admitted for background prebuild (older "
            "sessions' first, then newest first), {} left for their first draw (prebuild limit {}); "
            "driver build times: {}",
            stop_loading.stop_requested() ? " stopped" : "",
            std::chrono::duration<double>(std::chrono::steady_clock::now() - load_begin).count(),
            state.compute_built, state.compute_layouts, deferred_compute_count,
            state.graphics_built, queued_graphics, chosen,
            build_all ? fmt::format(", {} more by build_all_cached_shaders", queued_spare) : "",
            older_admitted + older_left, skipped_pipelines, deferred_pipelines,
            older_left + skipped_pipelines - (deferred_pipelines - older_admitted),
            prebuild_limit, state.driver_builds.Summary());
        if (state.graphics_left_out != 0) {
            LOG_INFO(Render_Vulkan,
                     "The PC is short of memory: {} of the pipelines build_all_cached_shaders adds "
                     "left for their first draw",
                     state.graphics_left_out);
        }
    }

    std::vector<DuplicateGraphicsRecord> no_duplicates;
    AddIncompleteGraphics(state.incomplete_graphics, no_duplicates, disk_pipelines,
                          state.incomplete);
    // The records the load never chooses go by tombstones, and the log is compacted once a
    // quarter of it is records no load reads: once the prebuild read its records by offset.
    bool compact = false;
    if (!stop_loading.stop_requested()) {
        for (const auto* removed : {&state.incomplete, &state.copies}) {
            for (const VideoCommon::PipelineRecord& record : *removed) {
                const CacheV2::LogRecord& read = *records[record.begin];
                cache_v2->Writer().Append(RecordKind::Tombstone, read.key,
                                          CacheV2::TombstonePayload(read.kind));
            }
        }
        if (!state.incomplete.empty()) {
            LOG_INFO(Render_Vulkan,
                     "Shader cache v2: {} incomplete pipeline records removed; their pipelines "
                     "are translated when the game uses them",
                     state.incomplete.size());
        }
        const CacheV2::LogStats& stats = log->parsed.stats;
        compact = stats.dead_bytes != 0 && stats.dead_bytes >= stats.file_size / 4;
    }
    records.clear();
    log.reset();

    PreparePrecompiled(pipeline_cache_filename.parent_path(), stop_loading, callback);

    // The boot builds have all ended (boot.Wait), and where reading the driver cache during a
    // build crashes the prebuild has not started yet (see PrebuildStartsWithBootBuilds). The
    // precompiled preparation above joins its own builds before it returns.
    if (use_vulkan_pipeline_cache) {
        SerializeVulkanPipelineCache(vulkan_pipeline_cache_filename, vulkan_pipeline_cache,
                                     CACHE_VERSION, nullptr, true);
        size_t size = 0;
        vulkan_pipeline_cache.Read(&size, nullptr);
        last_cache_size.store(size, std::memory_order_relaxed);
        last_flush = std::chrono::steady_clock::now();
    }
    if (state.statistics) {
        state.statistics->Report();
    }
    if (StutterTrace::Enabled()) {
        const auto bytes = [](const std::filesystem::path& path) {
            std::error_code error;
            const auto size = std::filesystem::file_size(path, error);
            return error ? std::uintmax_t{0} : size;
        };
        StutterTrace::SetCacheFile(Common::FS::PathToUTF8String(pipeline_cache_filename));
        StutterTrace::BootMarker(
            "shader_load_end",
            fmt::format("seconds={:.3f} graphics_records={} compute_records={} queued={} skipped={} "
                        "deferred={} older_used={} cache_bytes={} driver_cache_bytes={}",
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - load_begin)
                            .count(),
                        graphics_records, compute_records, state.total, skipped_pipelines,
                        deferred_pipelines, older_admitted + older_left,
                        bytes(pipeline_cache_filename), bytes(vulkan_pipeline_cache_filename)));
    }
    if (precache && !stop_loading.stop_requested()) {
        PrecacheShaders(title_id, stop_loading, callback);
    }
    if (stop_loading.stop_requested()) {
        scheduled_prebuild.reset();
        scheduled_compute_prebuild.reset();
        return;
    }
    if (!prebuild_with_boot) {
        start_prebuild();
        await_older();
    }
    if (compact) {
        auto remaining = std::make_shared<std::atomic<int>>(2);
        const auto on_done = [this, remaining] {
            if (remaining->fetch_sub(1, std::memory_order_acq_rel) == 1) {
                cache_v2->Writer().Compact();
            }
        };
        scheduled_prebuild->AfterTranslations(on_done);
        scheduled_compute_prebuild->AfterTranslations(on_done);
    }
    if (zone_state && !zone_state->records.empty()) {
        {
            std::scoped_lock lock{zone_state->mutex};
            zone_state->cache = this;
            zone_state->active = true;
        }
        zone_prewarm = zone_state;
        LOG_INFO(Render_Vulkan,
                 "lichii-arc zone prewarm: {} cached graphics records left for their first draw "
                 "wait for the game files earlier sessions tied to them",
                 zone_state->records.size());
        Common::GameFileTrace::SetListener(
            [zone = std::move(zone_state)](const std::string& file) { OnGameFile(zone, file); });
    }
}

namespace {
/// The precache marker's variant: the build's SPIR-V emission stamp, the settings that change
/// what the driver gets for a precache build, and the effective descriptor-layout extensions
/// (`VK_KHR_push_descriptor` and `VK_EXT_descriptor_buffer`) that choose compute pipeline layouts.
/// Resolution scaling bakes the scale into the rescaling code of the shaders; the loop safety
/// checks and the bloom fix change the SPIR-V; the debug setting adds a create flag. `persisted`:
/// whether the builds outlive the run, so neither the marker nor the progress of a run whose
/// builds were dropped is taken by one that keeps them.
u64 WarmVariant(bool persisted, const Device& device, u64 emission_stamp) {
    const auto& resolution = Settings::values.resolution_info;
    return ComputePrecacheWarmVariant({
        .emission_stamp = emission_stamp,
        .resolution_active = resolution.active,
        .resolution_up_scale = resolution.up_scale,
        .resolution_down_shift = resolution.down_shift,
        .disable_shader_loop_safety_checks =
            Settings::values.disable_shader_loop_safety_checks.GetValue(),
        .fix_bloom_effects = Settings::values.fix_bloom_effects.GetValue(),
        .renderer_debug = Settings::values.renderer_debug.GetValue(),
        .persisted = persisted,
        .push_descriptor_supported = device.IsKhrPushDescriptorSupported(),
        .descriptor_buffer_supported = device.IsExtDescriptorBufferSupported(),
    });
}
/// Threads of the shader precache: EDEN_NX2_WARM_THREADS=N (1 to 64), else the
/// shader_warm_threads setting, where 0 is every CPU thread.
size_t PrecacheThreads() {
    const size_t all = std::clamp<size_t>(std::thread::hardware_concurrency(), 1, 64);
    const u32 setting = Settings::values.shader_warm_threads.GetValue();
    const size_t chosen = setting == 0 ? all : std::clamp<size_t>(setting, 1, 64);
    static const size_t forced = [] {
        constexpr size_t Default = 0;
        const char* const value = std::getenv("EDEN_NX2_WARM_THREADS");
        if (value == nullptr || *value == '\0') {
            return Default;
        }
        char* end = nullptr;
        const long parsed = std::strtol(value, &end, 10);
        if (end == value || *end != '\0' || parsed < 1 || parsed > 64) {
            LOG_WARNING(Render_Vulkan,
                        "Nx2Perf: EDEN_NX2_WARM_THREADS={} is not a number from 1 to 64, using "
                        "the setting",
                        value);
            return Default;
        }
        return static_cast<size_t>(parsed);
    }();
    return forced != 0 ? forced : chosen;
}

bool ComputeNoInline();

/// Whether shared shader functions are built as calls (compute bit 0, graphics bit 1), for the
/// precache markers: the SPIR-V the driver compiled differs between the two modes.
u32 NoInlineBits() {
    return (ComputeNoInline() ? 1U : 0U) | (GraphicsNoInline() ? 2U : 0U);
}

/// Graphics marker bits 2 and up: the dynamic states the device lacks (KeyDynamicState bits),
/// whose entries the warm-up left out or built without them. Gaining one later no longer
/// matches, and they get built for it.
constexpr u32 WarmMissingDynamicStateShift = 2;
// Bit 2 stays dynamic vertex input, so markers written before the other states still match.
static_assert((KeyDynamicState::VertexInput << WarmMissingDynamicStateShift) == 4);

/// Graphics marker bit 9, set when the device lacks an adaptable dynamic state
/// (AdaptableKeyDynamicStates): its entries are now built without it, where earlier markers
/// left them out (AMD on Windows: none of the built-in draw state entries was built). Those
/// devices warm up once more; the markers of the others still match.
constexpr u32 WarmAdaptedDynamicStateBit = 1U << 9;
static_assert((KeyDynamicState::ColorWriteEnable << WarmMissingDynamicStateShift) <
              WarmAdaptedDynamicStateBit);

u32 GraphicsWarmModeBits(const DynamicFeatures& features) {
    const u32 missing = MissingKeyDynamicStates(features);
    return NoInlineBits() | (missing << WarmMissingDynamicStateShift) |
           ((missing & AdaptableKeyDynamicStates) != 0 ? WarmAdaptedDynamicStateBit : 0U);
}
} // Anonymous namespace

size_t PipelineCache::PrecacheGraphicsWarm(u64 title_id, size_t num_threads, size_t done_before,
                                           size_t total_before, std::stop_token stop_loading,
                                           const VideoCore::DiskResourceLoadCallback& callback,
                                           bool& skipped) {
    namespace ShaderWarm = VideoCommon::ShaderWarm;
    if (!device.IsExtGraphicsPipelineLibrarySupported()) {
        return 0;
    }
    const std::filesystem::path warm_file = ShaderWarm::GraphicsWarmPath(title_id);
    const std::string path = Common::FS::PathToUTF8String(warm_file); // for the log
    std::error_code ec;
    if (!std::filesystem::exists(warm_file, ec)) {
        return 0;
    }
    const u32 mode_bits = GraphicsWarmModeBits(dynamic_features);
    const u32 missing_dynamic_states = MissingKeyDynamicStates(dynamic_features);
    const auto stamp = [&](u64 entries) {
        return ShaderWarm::CurrentWarmStamp(warm_file, entries, device.GetDriverVersion(),
                                            device.GetDeviceID(), CACHE_VERSION, mode_bits);
    };
    const auto current = stamp(0);
    const auto marker = ShaderWarm::ReadWarmMarker(warm_file);
    if (current && marker && marker->Matches(*current)) {
        LOG_INFO(Render_Vulkan, "Shader precache: graphics programs already done for this driver");
        return 0;
    }
    // Streamed: the file can be 1.5 GB; workers take the next entry under the reader's lock.
    struct Reader {
        std::mutex mutex;
        std::ifstream file;
        std::streampos end{};
        bool failed{};
        std::atomic<size_t> built{};
        std::atomic<size_t> failed_builds{};
        /// Builds the driver refused: worth another precache, unlike entries that cannot be built.
        std::atomic<size_t> driver_failures{};
        /// Left out on purpose: vertex programs that read their position input.
        std::atomic<size_t> skipped_builds{};
        /// Left out: entries made for a dynamic state this device lacks.
        std::atomic<size_t> unsupported_builds{};
        /// Entries made for a dynamic state this device lacks, tried without it (also counted as
        /// built or failed).
        std::atomic<size_t> adapted_builds{};
        size_t read{}; ///< Entries taken from the file (under the mutex)
        std::streamoff position{};
    };
    Reader reader;
    size_t known_total = 0; ///< Entry count recorded by the builder, 0 when unknown
    try {
        reader.file.open(warm_file, std::ios::binary | std::ios::ate);
        if (!reader.file.is_open()) {
            LOG_WARNING(Render_Vulkan, "Shader precache: cannot open {}", path);
            return 0;
        }
        reader.file.exceptions(std::ifstream::failbit);
        reader.end = reader.file.tellg();
        known_total = static_cast<size_t>(ShaderWarm::ReadWarmCount(warm_file));
        reader.file.seekg(0, std::ios::beg);
        std::array<char, 8> magic{};
        u32 version{};
        reader.file.read(magic.data(), magic.size())
            .read(reinterpret_cast<char*>(&version), sizeof(version));
        constexpr std::array<char, 8> expected_magic{'y', 'u', 'z', 'u', 'c', 'a', 'c', 'h'};
        if (magic != expected_magic || version != CACHE_VERSION) {
            LOG_WARNING(Render_Vulkan, "Shader precache: {} is not a version {} file", path,
                        CACHE_VERSION);
            return 0;
        }
        reader.position = reader.file.tellg();
    } catch (const std::exception& e) {
        LOG_WARNING(Render_Vulkan, "Shader precache: opening {} failed: {}", path, e.what());
        return 0;
    }
    const auto begin = std::chrono::steady_clock::now();
    LOG_INFO(Render_Vulkan, "Shader precache: graphics programs of {} ({} MB) on {} threads", path,
             static_cast<long long>(reader.end) / (1024 * 1024), num_threads);
    std::atomic<bool> cancel{false};
    {
        std::vector<std::jthread> threads;
        for (size_t thread = 0; thread < num_threads; ++thread) {
            threads.emplace_back([this, &reader, &cancel, missing_dynamic_states] {
                Common::SetCurrentThreadName("VkShaderPrecache");
                // One thread per CPU thread: below normal, like the shader job workers, so the
                // UI thread (menus, the configure dialog) is not starved during the warm-up.
                Common::SetCurrentThreadPriority(Common::ThreadPriority::Low);
                static const GuessMissing guess{};
                GraphicsPipelineLibraryCache::SetNoRetainOnThisThread(true);
                ShaderPools pools;
                while (!cancel.load(std::memory_order_relaxed)) {
                    // One environment per entry, or (LICHII_WARM_TESS) a vertex and a
                    // tessellation evaluation stage for a tessellated pre-rasterization library.
                    std::array<FileEnvironment, 3> envs;
                    u32 num_envs{};
                    GraphicsPipelineCacheKey key{};
                    {
                        std::scoped_lock lock{reader.mutex};
                        if (reader.failed || reader.file.tellg() == reader.end) {
                            break;
                        }
                        try {
                            reader.file.read(reinterpret_cast<char*>(&num_envs),
                                             sizeof(num_envs));
                            if (num_envs == 0 || num_envs > envs.size()) {
                                LOG_WARNING(Render_Vulkan,
                                            "Shader precache: unexpected graphics entry, stopping");
                                reader.failed = true;
                                break;
                            }
                            for (u32 index = 0; index < num_envs; ++index) {
                                envs[index].Deserialize(reader.file, reader.end);
                            }
                            reader.file.read(reinterpret_cast<char*>(&key), sizeof(key));
                            ++reader.read;
                            reader.position = reader.file.tellg();
                        } catch (const std::exception& e) {
                            LOG_WARNING(Render_Vulkan, "Shader precache: graphics read failed: {}",
                                        e.what());
                            reader.failed = true;
                            break;
                        }
                    }
                    // Built without the dynamic states this device lacks when only color blend
                    // state depends on them, as the runtime builds them here (the built-in draw
                    // state defaults name color write enable and the EDS2 logic op).
                    const bool adapted =
                        AdaptKeyDynamicStates(key.state, missing_dynamic_states) != 0;
                    // Its libraries would name a dynamic state this device does not have.
                    if ((KeyDynamicStates(key.state) & missing_dynamic_states) != 0) {
                        reader.unsupported_builds.fetch_add(1);
                        continue;
                    }
                    if (adapted) {
                        reader.adapted_builds.fetch_add(1);
                    }
                    std::array<Shader::Environment*, 3> env_ptrs{};
                    for (u32 index = 0; index < num_envs; ++index) {
                        envs[index].SetGuessMissing(&guess);
                        env_ptrs[index] = &envs[index];
                    }
                    WarmResult result = WarmResult::Unbuildable;
                    try {
                        result = WarmGraphicsLibraries(
                            pools, key,
                            std::span<Shader::Environment* const>{env_ptrs.data(), num_envs});
                    } catch (const vk::Exception& e) {
                        LOG_DEBUG(Render_Vulkan, "Shader precache: {}", e.what());
                        result = WarmResult::DriverFailed;
                    } catch (const std::exception& e) {
                        LOG_DEBUG(Render_Vulkan, "Shader precache: {}", e.what());
                    }
                    if (result == WarmResult::Skipped) {
                        reader.skipped_builds.fetch_add(1);
                    } else {
                        (result == WarmResult::Built ? reader.built : reader.failed_builds)
                            .fetch_add(1);
                    }
                    if (result == WarmResult::DriverFailed) {
                        reader.driver_failures.fetch_add(1);
                    }
                }
            });
        }
        while (true) {
            {
                std::scoped_lock lock{reader.mutex};
                if (reader.failed || reader.position == reader.end) {
                    break;
                }
            }
            if (stop_loading.stop_requested() || ShaderWarm::TakeSkipWarm()) {
                // Every thread stops after its current build; the scope end joins them.
                cancel = true;
                skipped = true;
                break;
            }
            if (callback) {
                const size_t done = reader.built + reader.failed_builds + reader.skipped_builds +
                                    reader.unsupported_builds;
                // The builder's recorded count, or else an estimate from the bytes read.
                size_t total = known_total;
                if (total == 0) {
                    std::scoped_lock lock{reader.mutex};
                    const std::streamoff header = 12;
                    const std::streamoff end = reader.end;
                    if (reader.position > header) {
                        total = static_cast<size_t>(static_cast<double>(reader.read) *
                                                    static_cast<double>(end - header) /
                                                    static_cast<double>(reader.position - header));
                    }
                }
                callback(VideoCore::LoadCallbackStage::Warm, done_before + done,
                         total_before + std::max(total, done));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{100});
        }
    }
    const bool complete = !reader.failed && reader.end == reader.position;
    if (complete && !skipped && !stop_loading.stop_requested()) {
        if (const auto stamp_done = stamp(reader.read)) {
            // Builds the driver refused are retried at the next start, once: a second run with
            // the same stamp that ends with refusals too writes the marker anyway, so entries the
            // driver always refuses do not rerun the whole warm-up at every start.
            const auto retry_file = ShaderWarm::WarmRetryPath(warm_file);
            const auto retried = ShaderWarm::ReadWarmMarker(retry_file);
            const bool retried_before = retried && retried->Matches(*stamp_done);
            if (reader.driver_failures == 0 || retried_before) {
                ShaderWarm::WriteWarmMarker(warm_file, *stamp_done);
                std::filesystem::remove(ShaderWarm::WarmMarkerPath(retry_file), ec);
            } else {
                ShaderWarm::WriteWarmMarker(retry_file, *stamp_done);
            }
        }
    }
    LOG_INFO(Render_Vulkan,
             "Shader precache: graphics programs {}, {} built, {} failed ({} by the driver), "
             "{} skipped (vertex reads its position input), {} skipped (made for dynamic state "
             "this device lacks), {} adapted (made for color write enable or the EDS2 logic op, "
             "which this device lacks: tried without it), {:.1f} s",
             stop_loading.stop_requested() ? "stopped" : (skipped ? "skipped" : "finished"),
             reader.built.load(), reader.failed_builds.load(), reader.driver_failures.load(),
             reader.skipped_builds.load(), reader.unsupported_builds.load(),
             reader.adapted_builds.load(),
             std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count());
    return reader.built;
}

void PipelineCache::PrecacheShaders(u64 title_id, std::stop_token stop_loading,
                                    const VideoCore::DiskResourceLoadCallback& callback) {
    namespace ShaderWarm = VideoCommon::ShaderWarm;
    std::vector<PrecacheJob> jobs;
    std::atomic<size_t> no_layout{};
    const std::filesystem::path warm_file = ShaderWarm::ComputeWarmPath(title_id);
    const std::string path = Common::FS::PathToUTF8String(warm_file);
    if (ShaderWarm::WarmComputeSkippedEnabled()) {
        SetComputeOriginIndexPath(warm_file.parent_path() / "warm-compute-index.txt");
    }
    // The pipelines built here outlive the run only in the driver's own cache or in the Vulkan
    // pipeline cache saved below; progress is recorded and reused only then. Progress kept in the
    // Vulkan pipeline cache is written once that cache is saved, and read only when this boot's
    // cache was read back from the file.
    const bool driver_cache = device.DriverCachesPipelines();
    const bool vulkan_cache = use_vulkan_pipeline_cache && !vulkan_pipeline_cache_filename.empty();
    const bool persisted = driver_cache || vulkan_cache;
    const bool progress_kept = driver_cache || (vulkan_cache && vulkan_pipeline_cache_restored);
    const bool low_only = device.GetDriverID() == VK_DRIVER_ID_NVIDIA_PROPRIETARY &&
                          !pipeline_binaries &&
                          (title_id == Settings::KirbyAirRidersProgramId ||
                           title_id == VideoCommon::OotNetwork::ProgramId) &&
                          std::ranges::none_of(compute_cache, [](const auto& entry) {
                              const u32 high = entry.first.local_memory_high_size;
                              return high != AnyLocalMemory && high != 0;
                          });
    constexpr u64 before_low_only = 0x040cc308ae64fe7aULL;
    constexpr u64 with_low_only = 0xd344b490f8cba243ULL;
    const u64 emission = ShaderWarm::EmissionStamp();
    const bool can_reuse_previous = emission == with_low_only;
    const u64 variant = WarmVariant(persisted, device,
                                    can_reuse_previous && !low_only ? before_low_only : emission);
    const auto stamp = [&](u64 entries) {
        return ShaderWarm::CurrentWarmStamp(warm_file, entries, device.GetDriverVersion(),
                                            device.GetDeviceID(), CACHE_VERSION,
                                            // NoInlineBits() is 0 unless shared functions are
                                            // built as calls, so older markers still match.
                                            variant ^ (u64{NoInlineBits()} << 56));
    };
    // Compute programs of the precache file, unless a matching marker says they were built.
    size_t file_entries = 0;
    bool compute_pending = false;
    std::error_code ec;
    const auto current = stamp(0);
    const auto marker = ShaderWarm::ReadWarmMarker(warm_file);
    // Built by a precache of the same file and driver that was skipped or stopped
    std::unordered_set<u64> built_before;
    std::vector<u64> job_keys;
    // Entries whose exact key the title's cache already holds: the warm hits of earlier play
    size_t in_cache = 0;
    if (!std::filesystem::exists(warm_file, ec)) {
        LOG_INFO(Render_Vulkan, "Shader precache: no precache file at {}", path);
    } else if (current && marker && marker->Matches(*current)) {
        LOG_INFO(Render_Vulkan, "Shader precache: compute programs already done for this driver");
    } else {
        bool retry_local = false;
        if (current && marker && low_only && can_reuse_previous) {
            auto before = *current;
            before.variant = WarmVariant(persisted, device, before_low_only);
            retry_local = marker->Matches(before);
        }
        if (current && progress_kept) {
            built_before = ShaderWarm::ReadWarmProgress(warm_file, *current);
        }
        // Read the whole file here (its own reader: the disk cache loader deletes files it rejects).
        try {
            std::ifstream file(warm_file, std::ios::binary | std::ios::ate);
            file.exceptions(std::ifstream::failbit);
            const auto end{file.tellg()};
            file.seekg(0, std::ios::beg);
            std::array<char, 8> magic;
            u32 version{};
            file.read(magic.data(), magic.size())
                .read(reinterpret_cast<char*>(&version), sizeof(version));
            constexpr std::array<char, 8> expected_magic{'y', 'u', 'z', 'u', 'c', 'a', 'c', 'h'};
            // The file holds environments only, which read the same in every compatible version:
            // one from an older version is built again under this one (the marker carries it).
            const auto& compatible = VideoCommon::CompatibleVulkanPipelineCacheVersions;
            if (magic != expected_magic ||
                (version != CACHE_VERSION &&
                 std::ranges::find(compatible, version) == compatible.end())) {
                LOG_WARNING(Render_Vulkan,
                            "Shader precache: {} is a version {} file, not {} or a compatible "
                            "one; pre-compile the game's shaders again",
                            path, version, CACHE_VERSION);
                throw std::runtime_error("wrong version");
            }
            while (file.tellg() != end) {
                u32 num_envs{};
                file.read(reinterpret_cast<char*>(&num_envs), sizeof(num_envs));
                FileEnvironment env;
                env.Deserialize(file, end);
                if (num_envs != 1 || env.ShaderStage() != Shader::Stage::Compute) {
                    LOG_WARNING(Render_Vulkan, "Shader precache: unexpected entry in {}", path);
                    throw std::runtime_error("unexpected entry");
                }
                ComputePipelineCacheKey key;
                file.read(reinterpret_cast<char*>(&key), sizeof(key));
                ++file_entries;
                if (retry_local &&
                    (env.LocalMemorySize() == 0 || env.RecordedLocalMemoryHighSize())) {
                    continue;
                }
                // Programs already in the disk cache were built above, and those an earlier
                // precache built before it was skipped are in the driver's cache; leave them out.
                const auto lookup = RecordLookupKey(key, env);
                if (FindComputePipeline(compute_cache, lookup) != compute_cache.end()) {
                    ++in_cache;
                    continue;
                }
                // Two layouts of one key are two programs (old progress entries match neither)
                const u64 progress_key{lookup.Hash()};
                if (built_before.contains(progress_key)) {
                    continue;
                }
                job_keys.push_back(progress_key);
                const u64 cpu_bytes = TranslationBytes(env.MemorySize());
                jobs.push_back({
                    .translate = [this, lookup, low_only, &no_layout,
                                  env = std::move(env)]() mutable -> Common::UniqueFunction<bool> {
                        static const GuessMissing defaults{};
                        static const GuessMissing low{.low_only_local_memory = true};
                        env.SetGuessMissing(low_only ? &low : &defaults);
                        ShaderPools pools;
                        auto pipeline =
                            CreateComputePipeline(pools, lookup, env, nullptr, false).pipeline;
                        if (!pipeline) {
                            no_layout += env.LacksLocalMemoryLayout() ? 1 : 0;
                            return {};
                        }
                        return [pipeline = std::move(pipeline)] {
                            pipeline->Build();
                            return pipeline->IsBound();
                        };
                    },
                    .cpu_bytes = cpu_bytes,
                });
            }
            compute_pending = true;
        } catch (const std::exception& e) {
            LOG_WARNING(Render_Vulkan, "Shader precache: reading {} failed: {}", path, e.what());
            jobs.clear();
            job_keys.clear();
            file_entries = 0;
        }
    }
    const bool graphics_warm_pending = [&] {
        if (!device.IsExtGraphicsPipelineLibrarySupported()) {
            return false;
        }
        const auto graphics_file = ShaderWarm::GraphicsWarmPath(title_id);
        if (!std::filesystem::exists(graphics_file, ec)) {
            return false;
        }
        const auto graphics_current = ShaderWarm::CurrentWarmStamp(
            graphics_file, 0, device.GetDriverVersion(), device.GetDeviceID(), CACHE_VERSION,
            GraphicsWarmModeBits(dynamic_features));
        const auto graphics_marker = ShaderWarm::ReadWarmMarker(graphics_file);
        return !(graphics_current && graphics_marker &&
                 graphics_marker->Matches(*graphics_current));
    }();
    if (jobs.empty() && !compute_pending && !graphics_warm_pending) {
        LOG_INFO(Render_Vulkan, "Shader precache: nothing to precache");
        return;
    }

    const auto begin = std::chrono::steady_clock::now();
    // The cached pipelines and compute programs build as shader jobs (the count is for the log);
    // the graphics warm-up below runs on PrecacheThreads() threads of its own.
    const size_t num_threads = GetTotalPipelineWorkers();
    std::vector<u8> built(jobs.size());
    std::atomic<size_t> done{};
    bool skipped = false;
    LOG_INFO(Render_Vulkan,
             "Shader precache: {} of {} compute programs to build on {} threads ({} of the "
             "title's {} cached compute pipelines in the file, {} built by an earlier precache)",
             jobs.size(), file_entries, num_threads, in_cache, compute_cache.size(),
             built_before.size());
    VideoCommon::StutterTrace::BootMarker("precache_begin", fmt::format("jobs={}", jobs.size()));
    if (!jobs.empty()) {
        // Background jobs of the shader workers, each built and destroyed: only the driver's
        // cache keeps it.
        const VideoCommon::ShaderJobBatch batch = shader_jobs->CreateBatch();
        for (size_t index = 0; index < jobs.size(); ++index) {
            shader_jobs->Submit(
                {
                    .priority = VideoCommon::ShaderJobPriority::Background,
                    .cpu_bytes = jobs[index].cpu_bytes,
                    .driver_bytes = DriverCompileBytes,
                    .cpu = [&built, &done, index, translate = std::move(jobs[index].translate)](
                               VideoCommon::ShaderJobContext& context) mutable
                    -> VideoCommon::ShaderDriverStage {
                        Common::UniqueFunction<bool> build;
                        if (!context.StopRequested()) {
                            try {
                                build = translate();
                            } catch (const std::exception& e) {
                                LOG_DEBUG(Render_Vulkan, "Shader precache: {}", e.what());
                            }
                        }
                        translate = {};
                        if (!build) {
                            done.fetch_add(1);
                            return {};
                        }
                        return [&built, &done, index, build = std::move(build)]() mutable {
                            try {
                                built[index] = build();
                            } catch (const std::exception& e) {
                                LOG_DEBUG(Render_Vulkan, "Shader precache: {}", e.what());
                            }
                            done.fetch_add(1);
                        };
                    },
                },
                &batch);
        }
        size_t reported = 0;
        while (!batch.Idle()) {
            if (stop_loading.stop_requested() || ShaderWarm::TakeSkipWarm()) {
                // The builds not started are dropped; the running ones end first.
                shader_jobs->Cancel(batch);
                skipped = true;
                break;
            }
            if (callback) {
                reported = done.load();
                callback(VideoCore::LoadCallbackStage::Warm, reported, jobs.size());
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{100});
        }
        batch.Wait();
        const size_t finished = done.load();
        if (callback && !skipped && !stop_loading.stop_requested() && finished != reported) {
            callback(VideoCore::LoadCallbackStage::Warm, finished, jobs.size());
        }
    }
    const size_t total_built = static_cast<size_t>(std::count(built.begin(), built.end(), u8{1}));
    if (compute_pending && !skipped) {
        // Programs without a local memory layout count as done: the file records none, so no
        // later precache translates them either.
        if (const auto stamp_done = stamp(file_entries)) {
            ShaderWarm::WriteWarmMarker(warm_file, *stamp_done);
        }
        std::filesystem::remove(ShaderWarm::WarmProgressPath(warm_file), ec);
    }
    std::function<void()> commit_progress;
    if (compute_pending && skipped && current && persisted && total_built != 0 &&
        !stop_loading.stop_requested()) {
        // A closed load saves no Vulkan pipeline cache below.
        for (size_t index = 0; index < jobs.size(); ++index) {
            if (built[index]) {
                built_before.insert(job_keys[index]);
            }
        }
        commit_progress = [warm_file, at = *current, keys = std::move(built_before)] {
            ShaderWarm::WriteWarmProgress(warm_file, at, keys);
        };
        if (!vulkan_cache) {
            commit_progress();
            commit_progress = {};
        }
    }
    if (!stop_loading.stop_requested() && total_built != 0) {
        // Without this, the builds reach the file only at the next boot, game change or clean
        // close, and are lost if the app ends otherwise.
        QueueVulkanPipelineCacheSave(std::move(commit_progress));
    }
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    LOG_INFO(Render_Vulkan,
             "Shader precache: {}, {} built, {} failed ({} without a local memory layout, left "
             "for their first dispatch), {} not reached, {:.1f} s",
             stop_loading.stop_requested() ? "stopped" : (skipped ? "skipped" : "finished"),
             total_built, done - total_built, no_layout.load(),
             jobs.size() - std::min(jobs.size(), done.load()), seconds);
    VideoCommon::StutterTrace::BootMarker(
        "precache_end", fmt::format("built={} seconds={:.3f}", total_built, seconds));
    // The graphics programs of the game files come last, on threads of their own
    // (shader_warm_threads / EDEN_NX2_WARM_THREADS).
    if (graphics_warm_pending && !skipped && !stop_loading.stop_requested()) {
        const size_t graphics_built =
            PrecacheGraphicsWarm(title_id, PrecacheThreads(), done.load(), jobs.size(),
                                 stop_loading, callback, skipped);
        if (!stop_loading.stop_requested() && graphics_built != 0) {
            QueueVulkanPipelineCacheSave();
        }
    }
}

void PipelineCache::CanonicalizeNativeKey(
    GraphicsPipelineCacheKey& key,
    std::span<const Shader::Environment* const> envs) const noexcept {
    if (envs.empty() || !std::ranges::all_of(envs, [](const Shader::Environment* env) {
            return env->IsNativeProgram();
        })) {
        return;
    }
    u32 mask = ~0U;
    for (const Shader::Environment* const env : envs) {
        if (env->ShaderStage() == Shader::Stage::Task || env->ShaderStage() == Shader::Stage::Mesh) {
            mask = 0;
            break;
        }
        if (env->ShaderStage() == Shader::Stage::VertexB &&
            !IsUnmaskedVertexProgram(key.unique_hashes[1])) {
            mask = VideoCommon::GenericReadMask(env->SPH());
        }
    }
    key.state.CanonicalizeNative(mask);
}

namespace {
/// Whether the driver keeps compiled pipelines in a cache of its own (the proprietary NVIDIA and
/// AMD drivers), where the preparation step leaves them.
bool DriverCachesPipelines(const Device& device) {
    switch (device.GetDriverID()) {
    case VK_DRIVER_ID_NVIDIA_PROPRIETARY:
    case VK_DRIVER_ID_AMD_PROPRIETARY:
    // lichii-arc: Intel's Windows driver keeps its own shader cache too (an Arc 140V's prepared
    // pipelines come back from it in under 20 ms each).
    case VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS:
        return true;
    default:
        return false;
    }
}
} // Anonymous namespace

/// The build in the preparation stamp: every new build prepares again (hours on an integrated
/// GPU). lichii-arc: LICHII_PRECOMPILED_ANY_BUILD=1 keeps a preparation across builds of the same
/// pipeline cache version, for builds that do not change shader translation.
static std::string_view PrecompiledBuildStamp() {
    const char* any = std::getenv("LICHII_PRECOMPILED_ANY_BUILD");
    if (any && any[0] == '1') {
        return "any-build";
    }
    return Common::g_scm_rev;
}

void PipelineCache::PreparePrecompiled(const std::filesystem::path& base_dir,
                                       std::stop_token stop_loading,
                                       const VideoCore::DiskResourceLoadCallback& callback) {
    // A load before this one may hold the kept infos open, which the step rewrites and renames.
    precompiled_file.close();
    precompiled_infos_file.close();
    kept_infos_generation.fetch_add(1, std::memory_order_acq_rel);
    precompiled_records.clear();
    precompiled_compute_records.clear();
    const char* enabled = std::getenv("EDEN_NX2_PRECOMPILED");
    if (enabled && enabled[0] == '0') {
        return;
    }
    // The prepared pipelines are kept by the driver's own cache. Without one they would go to the
    // emulator's pipeline cache file, which is loaded whole at boot: only on request there.
    if (!DriverCachesPipelines(device) && !(enabled && enabled[0] == '1')) {
        LOG_INFO(Render_Vulkan, "Precompiled pipelines skipped: the driver keeps no pipeline cache "
                                "of its own (EDEN_NX2_PRECOMPILED=1 prepares them anyway)");
        return;
    }
    // Layout (tools/nx2-precompile/README.md): "NX2PREP1", u32 cache version, u32 environment
    // count, u32 record count, u32 reserved; per environment u64 offset and u64 size of a
    // GenericEnvironment::Serialize blob; per record u8 kind (0 graphics, 1 compute), u8
    // environment count, u16 reserved, u32 environment indices in stage order, then the key.
    const auto path = base_dir / fmt::format("precompiled.fork-v{}.nx2prep", CACHE_VERSION);
    std::error_code error;
    const auto file_size = std::filesystem::file_size(path, error);
    if (error) {
        // A file built for an older cache version is not read: it has to be built again.
        for (u32 version = CACHE_VERSION; version-- > 50;) {
            const auto older = base_dir / fmt::format("precompiled.fork-v{}.nx2prep", version);
            if (std::filesystem::exists(older, error)) {
                LOG_WARNING(Render_Vulkan,
                            "Precompiled pipelines skipped: {} is for cache version {}, this "
                            "build uses {}",
                            older.filename().string(), version, CACHE_VERSION);
                break;
            }
        }
        return;
    }
    const auto modified = std::filesystem::last_write_time(path, error).time_since_epoch().count();
    // The driver keeps what it compiled; the step runs again for another file, driver, build or
    // shader settings: the resolution scale is folded into the shaders (RescalingPass), and the
    // bloom fix, loop safety checks and debug renderer change their translation or SPIR-V.
    const auto stamp_path =
        base_dir / fmt::format("precompiled_prepared.fork-v{}.txt", CACHE_VERSION);
    const auto infos_path =
        base_dir / fmt::format("precompiled_infos.fork-v{}.bin", CACHE_VERSION);
    const auto& resolution = Settings::values.resolution_info;
    const std::string stamp = fmt::format(
        "{} {} {:#x} {} {} scale {} {}/{} bloom {} loops {} debug {}\n", file_size, modified,
        device.GetDriverVersion(), PrecompiledBuildStamp(), device.GetModelName(),
        resolution.active,
        resolution.up_scale, resolution.down_shift, Settings::values.fix_bloom_effects.GetValue(),
        Settings::values.disable_shader_loop_safety_checks.GetValue(),
        Settings::values.renderer_debug.GetValue());
    const char* force = std::getenv("EDEN_NX2_PRECOMPILED_FORCE");
    if (!(force && force[0] == '1')) {
        std::ifstream stamp_file(stamp_path, std::ios::binary);
        const std::string previous{std::istreambuf_iterator<char>(stamp_file), {}};
        if (previous == stamp) {
            if (LoadPrecompiledInfos(path, infos_path, stamp)) {
                LOG_INFO(Render_Vulkan, "Precompiled pipelines already prepared for this driver");
                return;
            }
            LOG_INFO(Render_Vulkan, "Precompiled pipelines were prepared without keeping their "
                                    "shader infos: preparing them again");
        }
    }

    struct Record {
        bool compute{};
        std::vector<u32> envs;
        GraphicsPipelineCacheKey graphics_key{};
        ComputePipelineCacheKey compute_key{};
    };
    std::vector<std::pair<u64, u64>> env_index;
    std::vector<Record> records;
    try {
        std::ifstream file(path, std::ios::binary);
        file.exceptions(std::ifstream::failbit);
        std::array<char, 8> magic{};
        u32 version{}, env_count{}, record_count{}, reserved{};
        file.read(magic.data(), magic.size())
            .read(reinterpret_cast<char*>(&version), sizeof(version))
            .read(reinterpret_cast<char*>(&env_count), sizeof(env_count))
            .read(reinterpret_cast<char*>(&record_count), sizeof(record_count))
            .read(reinterpret_cast<char*>(&reserved), sizeof(reserved));
        if (std::string_view{magic.data(), magic.size()} != "NX2PREP1" || version != CACHE_VERSION) {
            LOG_WARNING(Render_Vulkan, "Precompiled pipeline file {} has another format or version",
                        Common::FS::PathToUTF8String(path));
            return;
        }
        // Counts the file is too small for are damage, caught before anything is allocated: an
        // index entry is 16 bytes and a record at least 8.
        constexpr u64 HeaderSize = 24;
        if (file_size < HeaderSize ||
            u64{env_count} * sizeof(env_index[0]) + u64{record_count} * 8 >
                file_size - HeaderSize) {
            LOG_ERROR(Render_Vulkan, "Precompiled pipeline file {} is damaged",
                      Common::FS::PathToUTF8String(path));
            return;
        }
        env_index.resize(env_count);
        file.read(reinterpret_cast<char*>(env_index.data()), env_count * sizeof(env_index[0]));
        for (u32 i = 0; i < record_count; ++i) {
            u8 kind{}, count{};
            u16 pad{};
            file.read(reinterpret_cast<char*>(&kind), 1)
                .read(reinterpret_cast<char*>(&count), 1)
                .read(reinterpret_cast<char*>(&pad), 2);
            Record record;
            record.compute = kind == 1;
            record.envs.resize(count);
            file.read(reinterpret_cast<char*>(record.envs.data()), count * sizeof(u32));
            if (record.compute) {
                file.read(reinterpret_cast<char*>(&record.compute_key), sizeof(record.compute_key));
            } else {
                file.read(reinterpret_cast<char*>(&record.graphics_key), sizeof(record.graphics_key));
            }
            if (kind > 1 || count == 0 || (record.compute && count != 1) ||
                std::ranges::any_of(record.envs, [&](u32 env) { return env >= env_count; })) {
                LOG_ERROR(Render_Vulkan, "Precompiled pipeline file {} is damaged",
                          Common::FS::PathToUTF8String(path));
                return;
            }
            if (!record.compute) {
                // One environment per stage the key names, as for the disk cache's records.
                VideoCommon::CheckGraphicsRecord(record.graphics_key.unique_hashes, count);
            }
            records.push_back(std::move(record));
        }
    } catch (const std::ios_base::failure& e) {
        LOG_ERROR(Render_Vulkan, "Cannot read precompiled pipelines: {}", e.what());
        return;
    }

    const size_t total = records.size();
    // Environments are read from the file by each job; this bounds the records submitted and not
    // finished, so the checkpoint below stays close to the work done.
    const size_t max_in_flight = 256;

    // A checkpoint lets an interrupted step (closed, or a crash) continue where it stopped. A boot
    // that starts twice from the same record without getting further skips past it.
    const auto progress_path =
        base_dir / fmt::format("precompiled_progress.fork-v{}.txt", CACHE_VERSION);
    size_t start_index = 0;
    u32 restarts = 0;
    {
        std::ifstream progress_file(progress_path, std::ios::binary);
        std::string line;
        size_t next{};
        u32 count{};
        if (std::getline(progress_file, line) && line + '\n' == stamp &&
            (progress_file >> next >> count)) {
            start_index = std::min(next, total);
            restarts = count + 1;
        }
    }
    if (restarts >= 2) {
        const size_t jump = std::min(total - start_index, max_in_flight * 2);
        LOG_WARNING(Render_Vulkan,
                    "Precompiled pipelines stopped twice near record {}: skipping {} records",
                    start_index, jump);
        start_index += jump;
        restarts = 0;
    }
    const auto write_progress = [&](size_t next, u32 count) {
        std::ofstream progress_file(progress_path, std::ios::binary | std::ios::trunc);
        progress_file << stamp << next << ' ' << count << '\n';
    };
    write_progress(start_index, restarts);

    struct {
        std::mutex mutex;
        std::condition_variable_any cv;
        size_t in_flight{};
        size_t built{};
        size_t failed{};
        size_t skipped{};
        size_t low_water{};      ///< first record not finished yet
        size_t checkpoint{};
        std::vector<u8> done;
    } state;
    state.done.assign(total, 0);
    // The shader infos and SPIR-V of each graphics pipeline built, kept once each (most
    // pipelines share their programs' infos with others, and stages their SPIR-V), written to
    // the file as they come.
    // NX2INFO3: magic, u32 stamp size, the stamp, u64 index offset, the blobs (an info:
    // Shader::SerializeInfo; SPIR-V: one zstd frame of its words); at the index: u32 record
    // count, u32 blob count, per record u64 key hash, u8 environment count, u8 kind (0
    // graphics, 1 compute: its info and SPIR-V are stage 0's), 2 bytes 0, u32
    // environments[5], u32 info blobs[5] and u32 SPIR-V blobs[5] (per pipeline stage, ~0 for
    // none), per blob u64 offset, u32 size, u32 0.
    struct {
        std::mutex mutex;
        std::ofstream file;
        u64 offset{};
        std::unordered_map<u64, u32> infos_by_hash;
        std::unordered_map<u64, u32> spirv_by_hash;
        std::vector<std::pair<u64, u32>> blobs;
        std::vector<std::array<u32, 5>> record_infos;
        std::vector<std::array<u32, 5>> record_spirv;
        u64 spirv_bytes{};
    } kept;
    kept.record_infos.assign(total, {NoInfo, NoInfo, NoInfo, NoInfo, NoInfo});
    kept.record_spirv.assign(total, {NoInfo, NoInfo, NoInfo, NoInfo, NoInfo});
    auto kept_temporary = infos_path;
    kept_temporary += ".tmp";
    kept.file.open(kept_temporary, std::ios::binary | std::ios::trunc);
    const auto put = [](std::ofstream& file, const auto& value) {
        file.write(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    kept.file.write(PrecompiledInfosMagic.data(), PrecompiledInfosMagic.size());
    put(kept.file, static_cast<u32>(stamp.size()));
    kept.file.write(stamp.data(), static_cast<std::streamsize>(stamp.size()));
    const u64 index_offset_at = static_cast<u64>(kept.file.tellp());
    put(kept.file, u64{0});
    kept.offset = static_cast<u64>(kept.file.tellp());
    // Under kept.mutex: the blob's id, written once.
    const auto keep_blob = [&kept](std::unordered_map<u64, u32>& by_hash, u64 hash,
                                   std::span<const u8> bytes) -> u32 {
        const auto [it, added] = by_hash.try_emplace(hash, static_cast<u32>(kept.blobs.size()));
        if (added) {
            kept.file.write(reinterpret_cast<const char*>(bytes.data()),
                            static_cast<std::streamsize>(bytes.size()));
            kept.blobs.emplace_back(kept.offset, static_cast<u32>(bytes.size()));
            kept.offset += bytes.size();
        }
        return it->second;
    };
    // A compute pipeline's info and SPIR-V are its stage 0.
    const auto keep_infos = [&kept, &keep_blob](
                                size_t index, const Shader::Info* compute_info,
                                const GraphicsPipeline* graphics,
                                const std::array<std::vector<u32>, Maxwell::MaxShaderStage>& spirv) {
        if (graphics && graphics->IsEmulatedMesh()) {
            return;
        }
        std::array<std::vector<u8>, 5> infos;
        std::array<std::vector<u8>, 5> compressed;
        std::array<u64, 5> info_hash{};
        std::array<u64, 5> spirv_hash{};
        for (size_t stage = 0; stage < infos.size(); ++stage) {
            const Shader::Info* const info =
                graphics ? graphics->StageInfo(stage) : (stage == 0 ? compute_info : nullptr);
            if (!info) {
                continue;
            }
            Shader::SerializeInfo(*info, infos[stage]);
            info_hash[stage] = Common::CityHash64(reinterpret_cast<const char*>(infos[stage].data()),
                                                  infos[stage].size());
            if (!spirv[stage].empty()) {
                const auto* const words = reinterpret_cast<const u8*>(spirv[stage].data());
                const size_t size = spirv[stage].size() * sizeof(u32);
                spirv_hash[stage] =
                    Common::CityHash64(reinterpret_cast<const char*>(words), size);
                compressed[stage] = Common::Compression::CompressDataZSTD(words, size, 3);
            }
        }
        std::scoped_lock lock{kept.mutex};
        for (size_t stage = 0; stage < infos.size(); ++stage) {
            if (infos[stage].empty()) {
                continue;
            }
            kept.record_infos[index][stage] =
                keep_blob(kept.infos_by_hash, info_hash[stage], infos[stage]);
            if (!compressed[stage].empty()) {
                const size_t before = kept.blobs.size();
                kept.record_spirv[index][stage] =
                    keep_blob(kept.spirv_by_hash, spirv_hash[stage], compressed[stage]);
                if (kept.blobs.size() != before) {
                    kept.spirv_bytes += compressed[stage].size();
                }
            }
        }
    };
    state.low_water = state.checkpoint = start_index;
    const auto begin = std::chrono::steady_clock::now();
    const auto complete = [&](size_t index) {
        // Under state.mutex.
        state.done[index] = 1;
        while (state.low_water < total && state.done[state.low_water]) {
            ++state.low_water;
        }
        if (state.low_water >= state.checkpoint + 512) {
            state.checkpoint = state.low_water;
            write_progress(state.low_water, 0);
        }
        const size_t done = start_index + state.built + state.failed + state.skipped;
        if (done % 64 == 0 || done == total) {
            callback(VideoCore::LoadCallbackStage::Build, done, total);
        }
    };
    const auto finish = [&](size_t index, bool ok) {
        std::scoped_lock lock{state.mutex};
        --state.in_flight;
        ++(ok ? state.built : state.failed);
        complete(index);
        state.cv.notify_all();
    };
    const auto skip = [&](size_t index) {
        std::scoped_lock lock{state.mutex};
        ++state.skipped;
        complete(index);
    };
    // A job a stop cancelled before it built: its slot is freed, but it is not done, so the
    // checkpoint stays before it and the next boot builds it.
    const auto abandon = [&] {
        std::scoped_lock lock{state.mutex};
        --state.in_flight;
        state.cv.notify_all();
    };
    const auto read_envs = [&path, &env_index](const std::vector<u32>& ids) {
        std::ifstream file(path, std::ios::binary);
        file.exceptions(std::ifstream::failbit);
        std::vector<FileEnvironment> envs(ids.size());
        for (size_t i = 0; i < ids.size(); ++i) {
            file.clear();
            const auto [offset, size] = env_index[ids[i]];
            file.seekg(static_cast<std::streamoff>(offset));
            envs[i].Deserialize(file, static_cast<std::streamoff>(offset + size));
        }
        return envs;
    };
    // Each record is a job of the shader job scheduler, as the boot's and the precache's builds
    // are: its CPU stage reads the environments and translates, and returns the driver build, so
    // the IR is freed before the driver compiles. The scheduler's memory budget bounds the stages
    // that run at once. Soon: the game waits for this step, while the background prebuild doesn't.
    const VideoCommon::ShaderJobBatch batch = shader_jobs->CreateBatch();
    LOG_INFO(Render_Vulkan, "Preparing {} precompiled pipelines from {}, from record {}", total,
             Common::FS::PathToUTF8String(path), start_index);
    if (start_index != 0) {
        LOG_WARNING(Render_Vulkan,
                    "Continuing after a crash: the {} records before {} are drawn after translating "
                    "them, without kept infos",
                    start_index, start_index);
    }
    callback(VideoCore::LoadCallbackStage::Build, start_index, total);
    for (size_t index = start_index; index < total; ++index) {
        if (stop_loading.stop_requested()) {
            break;
        }
        auto& record = records[index];
        u64 env_bytes = 0;
        for (const u32 id : record.envs) {
            env_bytes += env_index[id].second;
        }
        // A compute record is built even when the disk cache built its key: a key has a record for
        // each storage pointer state the program can be translated in, and the boot built one.
        if (!record.compute) {
            auto& key = record.graphics_key;
            // Keys leave the driver out (as the cache's records do), so a record made before a
            // driver update keys the pipeline as draws will.
            ClearDriverFields(key);
            // Made for a device with other dynamic state. (Pipelines also in the disk cache are
            // built too: their shader infos are kept like the others'.)
            if (!KeyFitsDevice(key)) {
                skip(index);
                continue;
            }
        }
        {
            std::unique_lock lock{state.mutex};
            // Stopping cancels the jobs, so the slots would never free up.
            if (!state.cv.wait(lock, stop_loading,
                               [&] { return state.in_flight < max_in_flight; })) {
                break;
            }
            ++state.in_flight;
        }
        shader_jobs->Submit(
            {.priority = VideoCommon::ShaderJobPriority::Soon,
             .cpu_bytes = TranslationBytes(env_bytes),
             .driver_bytes = DriverCompileBytes,
             .cpu = [this, index, &record, &read_envs, &finish,
                     &abandon, &keep_infos](VideoCommon::ShaderJobContext& context) -> VideoCommon::ShaderDriverStage {
                 if (context.StopRequested()) {
                     abandon();
                     return {};
                 }
                 Common::UniqueFunction<bool> build;
                 try {
                     auto envs = read_envs(record.envs);
                     ShaderPools pools;
                     if (record.compute) {
                         std::array<std::vector<u32>, Maxwell::MaxShaderStage> spirv;
                         auto entry{CreateComputePipeline(pools, RecordLookupKey(record.compute_key, envs.front()),
                                                          envs.front(), nullptr, false, nullptr,
                                                          &spirv[0])};
                         if (entry.pipeline) {
                             build = [index, &keep_infos, spirv = std::move(spirv),
                                      pipeline = std::move(entry.pipeline)] {
                                 pipeline->Build();
                                 if (pipeline->BuildFailed()) {
                                     return false;
                                 }
                                 keep_infos(index, &pipeline->StageInfo(), nullptr, spirv);
                                 return true;
                             };
                         }
                     } else {
                         boost::container::static_vector<Shader::Environment*,
                                                         Maxwell::MaxShaderProgram>
                             env_ptrs;
                         for (auto& env : envs) {
                             env_ptrs.push_back(&env);
                         }
                         std::array<std::vector<u32>, Maxwell::MaxShaderStage> spirv;
                         auto pipeline{CreateGraphicsPipeline(pools, record.graphics_key,
                                                              MakeSpan(env_ptrs), nullptr, false,
                                                              nullptr, nullptr, &spirv)};
                         if (pipeline) {
                             build = [index, &keep_infos, spirv = std::move(spirv),
                                      pipeline = std::move(pipeline)] {
                                 pipeline->Build();
                                 if (pipeline->Failed()) {
                                     return false;
                                 }
                                 keep_infos(index, nullptr, pipeline.get(), spirv);
                                 return true;
                             };
                         }
                     }
                 } catch (const std::exception& e) {
                     LOG_DEBUG(Render_Vulkan, "Precompiled pipeline failed: {}", e.what());
                 }
                 if (!build) {
                     finish(index, false);
                     return {};
                 }
                 return [index, &finish, build = std::move(build)]() mutable {
                     bool ok = false;
                     try {
                         ok = build();
                     } catch (const std::exception& e) {
                         LOG_DEBUG(Render_Vulkan, "Precompiled pipeline failed: {}", e.what());
                     }
                     finish(index, ok);
                 };
             }},
            &batch);
    }
    while (!batch.Idle()) {
        if (stop_loading.stop_requested()) {
            shader_jobs->Cancel(batch);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    }
    batch.Wait();
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    LOG_INFO(Render_Vulkan, "Precompiled pipelines: {} prepared, {} failed, {} skipped, in {:.1f} s",
             state.built, state.failed, state.skipped, seconds);
    if (stop_loading.stop_requested()) {
        kept.file.close();
        std::filesystem::remove(kept_temporary, error);
        // The next boot prepares from the first record again, so the infos it keeps are
        // complete; only a crash (which leaves the checkpoint) continues from the checkpoint.
        std::filesystem::remove(progress_path, error);
        return;
    }
    {
        std::vector<size_t> kept_records;
        for (size_t index = 0; index < total; ++index) {
            // An entry holds 5 environments: a record with both vertex programs (6) is drawn
            // after translating it, as without the file.
            if (records[index].envs.size() <= 5 &&
                std::ranges::any_of(kept.record_infos[index], [](u32 id) { return id != NoInfo; })) {
                kept_records.push_back(index);
            }
        }
        const u64 index_offset = kept.offset;
        put(kept.file, static_cast<u32>(kept_records.size()));
        put(kept.file, static_cast<u32>(kept.blobs.size()));
        for (const size_t index : kept_records) {
            const auto& record = records[index];
            put(kept.file, record.compute ? record.compute_key.Hash() : record.graphics_key.Hash());
            put(kept.file, static_cast<u8>(record.envs.size()));
            put(kept.file, std::array<u8, 3>{static_cast<u8>(record.compute ? 1 : 0)});
            std::array<u32, 5> envs{NoInfo, NoInfo, NoInfo, NoInfo, NoInfo};
            std::ranges::copy(record.envs, envs.begin());
            put(kept.file, envs);
            put(kept.file, kept.record_infos[index]);
            put(kept.file, kept.record_spirv[index]);
        }
        for (const auto& [offset, size] : kept.blobs) {
            put(kept.file, offset);
            put(kept.file, size);
            put(kept.file, u32{0});
        }
        kept.file.seekp(static_cast<std::streamoff>(index_offset_at));
        put(kept.file, index_offset);
        kept.file.close();
        std::filesystem::rename(kept_temporary, infos_path, error);
        LOG_INFO(Render_Vulkan,
                 "Precompiled shader infos and SPIR-V kept for {} pipelines: {} distinct infos, "
                 "{} distinct stages of SPIR-V ({} MiB compressed), {} MiB in all",
                 kept_records.size(), kept.infos_by_hash.size(), kept.spirv_by_hash.size(),
                 kept.spirv_bytes >> 20, kept.offset >> 20);
    }
    std::ofstream stamp_file(stamp_path, std::ios::binary | std::ios::trunc);
    stamp_file << stamp;
    stamp_file.close();
    std::filesystem::remove(progress_path, error);
    LoadPrecompiledInfos(path, infos_path, stamp);
}

bool PipelineCache::LoadPrecompiledInfos(const std::filesystem::path& precompiled,
                                         const std::filesystem::path& infos,
                                         const std::string& stamp) {
    // Streams of an earlier load would be read at this file's offsets.
    precompiled_file.close();
    precompiled_infos_file.close();
    kept_infos_generation.fetch_add(1, std::memory_order_acq_rel);
    precompiled_records.clear();
    precompiled_compute_records.clear();
    try {
        std::ifstream file(infos, std::ios::binary);
        file.exceptions(std::ifstream::failbit | std::ifstream::badbit);
        const auto get = [&file](auto& value) {
            file.read(reinterpret_cast<char*>(&value), sizeof(value));
        };
        std::array<char, 8> magic{};
        u32 stamp_size{}, record_count{}, blob_count{};
        u64 index_offset{};
        file.read(magic.data(), magic.size());
        get(stamp_size);
        if (std::string_view{magic.data(), magic.size()} != PrecompiledInfosMagic ||
            stamp_size != stamp.size()) {
            return false;
        }
        std::string file_stamp(stamp_size, '\0');
        file.read(file_stamp.data(), stamp_size);
        if (file_stamp != stamp) {
            return false;
        }
        get(index_offset);
        file.seekg(static_cast<std::streamoff>(index_offset));
        get(record_count);
        get(blob_count);
        precompiled_records.reserve(record_count);
        for (u32 i = 0; i < record_count; ++i) {
            u64 key_hash{};
            u8 env_count{};
            std::array<u8, 3> pad{};
            PrecompiledRecord record;
            get(key_hash);
            get(env_count);
            get(pad);
            get(record.envs);
            get(record.infos);
            get(record.spirv);
            record.env_count = env_count;
            if (pad[0] == 1) {
                precompiled_compute_records.emplace(key_hash, record);
            } else {
                precompiled_records.emplace(key_hash, record);
            }
        }
        precompiled_info_blobs.resize(blob_count);
        for (auto& [offset, size] : precompiled_info_blobs) {
            u32 pad{};
            get(offset);
            get(size);
            get(pad);
        }

        std::ifstream prep(precompiled, std::ios::binary);
        prep.exceptions(std::ifstream::failbit | std::ifstream::badbit);
        std::array<u32, 4> header{};
        prep.read(magic.data(), magic.size());
        prep.read(reinterpret_cast<char*>(header.data()), sizeof(header));
        precompiled_env_index.resize(header[1]);
        prep.read(reinterpret_cast<char*>(precompiled_env_index.data()),
                  precompiled_env_index.size() * sizeof(precompiled_env_index[0]));
    } catch (const std::ios_base::failure&) {
        precompiled_records.clear();
        precompiled_compute_records.clear();
        return false;
    }
    precompiled_path = precompiled;
    precompiled_infos_path = infos;
    LOG_INFO(Render_Vulkan, "Precompiled shader infos for {} graphics and {} compute pipelines",
             precompiled_records.size(), precompiled_compute_records.size());
    return true;
}

std::unique_ptr<GraphicsPipeline> PipelineCache::CreatePrecompiledGraphicsPipeline(
    GraphicsEnvironments& environments) {
    if (precompiled_records.empty() || !PrecompiledFastPath()) {
        return nullptr;
    }
    const u64 hash = graphics_key.Hash();
    const auto it = precompiled_records.find(hash);
    if (it == precompiled_records.end() || precompiled_rejected.contains(hash)) {
        return nullptr;
    }
    const PrecompiledRecord& record = it->second;
    const auto live = environments.Span();
    // A vertex A program is merged into vertex B: not one of these.
    if (graphics_key.unique_hashes[0] != 0 || live.size() != record.env_count) {
        return nullptr;
    }
    auto recorded = std::make_shared<std::vector<FileEnvironment>>(record.env_count);
    std::array<Shader::Info, 5> infos{};
    std::array<const Shader::Info*, 5> info_ptrs{};
    try {
        if (!precompiled_file.is_open()) {
            precompiled_file.open(precompiled_path, std::ios::binary);
            precompiled_file.exceptions(std::ifstream::failbit | std::ifstream::badbit);
        }
        for (size_t i = 0; i < record.env_count; ++i) {
            precompiled_file.clear();
            const auto [offset, size] = precompiled_env_index.at(record.envs[i]);
            precompiled_file.seekg(static_cast<std::streamoff>(offset));
            (*recorded)[i].Deserialize(precompiled_file,
                                       static_cast<std::streamoff>(offset + size));
        }
        if (!precompiled_infos_file.is_open()) {
            precompiled_infos_file.open(precompiled_infos_path, std::ios::binary);
            precompiled_infos_file.exceptions(std::ifstream::failbit | std::ifstream::badbit);
        }
        std::vector<u8> bytes;
        for (size_t stage = 0; stage < infos.size(); ++stage) {
            if (record.infos[stage] == NoInfo) {
                continue;
            }
            const auto [offset, size] = precompiled_info_blobs.at(record.infos[stage]);
            bytes.resize(size);
            precompiled_infos_file.clear();
            precompiled_infos_file.seekg(static_cast<std::streamoff>(offset));
            precompiled_infos_file.read(reinterpret_cast<char*>(bytes.data()), size);
            std::span<const u8> in{bytes};
            if (!Shader::DeserializeInfo(in, infos[stage]) || infos[stage].requires_layer_emulation) {
                CountPrecompiledReason("infos unreadable or with layer emulation");
                return nullptr;
            }
            info_ptrs[stage] = &infos[stage];
        }
    } catch (const std::exception&) {
        CountPrecompiledReason("files unreadable");
        precompiled_file.close();
        precompiled_infos_file.close();
        return nullptr;
    }
    // The pixel format traits the translation used: integer formats always (sampled textures),
    // the others only with descriptors that use them.
    u32 format_traits = FileEnvironment::FormatTraitInteger;
    for (const auto* const info : info_ptrs) {
        if (!info) {
            continue;
        }
        if (std::ranges::any_of(info->image_descriptors,
                                [](const auto& desc) { return desc.is_byte_addressed; })) {
            format_traits |= FileEnvironment::FormatTraitByteAddressed;
        }
        if (!info->texture_buffer_descriptors.empty()) {
            format_traits |= FileEnvironment::FormatTraitSnorm;
        }
    }
    for (size_t i = 0; i < live.size(); ++i) {
        const char* why = "";
        if (!(*recorded)[i].AnswersHoldFor(*live[i], &why, format_traits)) {
            CountPrecompiledReason(why);
            return nullptr;
        }
    }
    std::array<bool, 5> present{};
    for (size_t stage = 0; stage < present.size(); ++stage) {
        present[stage] = info_ptrs[stage] != nullptr;
    }
    // The worker builds the SPIR-V the preparation step kept: the translation of the recorded
    // environments by this build, which the check above found to give the game state's.
    // EDEN_NX2_PRECOMPILED_VERIFY=1 translates them again instead and compares the infos.
    static const bool verify = [] {
        const char* value = std::getenv("EDEN_NX2_PRECOMPILED_VERIFY");
        return value != nullptr && value[0] == '1';
    }();
    bool kept_spirv = !verify;
    std::array<std::pair<u64, u32>, 5> spirv_blobs{};
    for (size_t stage = 0; stage < present.size() && kept_spirv; ++stage) {
        if (!present[stage]) {
            continue;
        }
        if (record.spirv[stage] == NoInfo || record.spirv[stage] >= precompiled_info_blobs.size()) {
            kept_spirv = false;
            break;
        }
        spirv_blobs[stage] = precompiled_info_blobs[record.spirv[stage]];
    }
    if (kept_spirv) {
        auto build_kept = [key = graphics_key, path = precompiled_infos_path,
                           generation = kept_infos_generation.load(std::memory_order_acquire),
                           spirv_blobs, present] {
            std::array<std::vector<u32>, Maxwell::MaxShaderStage> modules;
            for (size_t stage = 0; stage < modules.size(); ++stage) {
                if (present[stage]) {
                    modules[stage] = ReadKeptSpirvWords(path, generation, spirv_blobs[stage],
                                                        key.Hash());
                }
            }
            precompiled_from_spirv.fetch_add(1, std::memory_order_relaxed);
            return modules;
        };
        // The job reads and decompresses the kept SPIR-V, holding little.
        auto pipeline = std::make_unique<GraphicsPipeline>(
            scheduler, buffer_cache, texture_cache, vulkan_pipeline_cache, pipeline_binaries.get(),
            &shader_notify, device, descriptor_pool, guest_descriptor_queue, descriptor_buffer_ring,
            BuildQueue(true), nullptr, nullptr, render_pass_cache, graphics_key,
            std::array<std::vector<u32>, Maxwell::MaxShaderStage>{}, info_ptrs,
            std::move(build_kept), std::nullopt);
        pipeline->MarkPrecompiled();
        return pipeline;
    }
    // The worker translates the recorded environments, which give the same programs as the
    // game's state does; the infos drawn with must be the ones that translation gives.
    auto emit_stages = [this, key = graphics_key, recorded, infos, present] {
        ShaderPools pools;
        boost::container::static_vector<Shader::Environment*, Maxwell::MaxShaderProgram> env_ptrs;
        for (auto& env : *recorded) {
            env_ptrs.push_back(&env);
        }
        GraphicsStages stages;
        if (!TranslateGraphicsStages(pools, key, MakeSpan(env_ptrs), stages, false) ||
            stages.mesh_emulation) {
            throw Shader::LogicError("Precompiled pipeline {:016x} is not drawn natively",
                                     key.Hash());
        }
        std::array<std::vector<u32>, Maxwell::MaxShaderStage> modules;
        Shader::Backend::Bindings binding;
        for (size_t stage = 0; stage < modules.size(); ++stage) {
            if (stages.runtime_infos[stage].has_value() != present[stage]) {
                throw Shader::LogicError("Precompiled pipeline {:016x}: other stages", key.Hash());
            }
            if (!present[stage]) {
                continue;
            }
            modules[stage] = EmitStageSpirv(device, profile, *stages.runtime_infos[stage],
                                              stages.programs[stage + 1], binding,
                                              key.unique_hashes[stage + 1], stage);
            std::vector<u8> translated, stored;
            Shader::SerializeInfo(stages.programs[stage + 1].info, translated);
            Shader::SerializeInfo(infos[stage], stored);
            if (translated != stored) {
                throw Shader::LogicError(
                    "Precompiled pipeline {:016x}: stage {} infos differ from its translation",
                    key.Hash(), stage);
            }
        }
        precompiled_drawn.fetch_add(1, std::memory_order_relaxed);
        return modules;
    };
    auto pipeline = std::make_unique<GraphicsPipeline>(
        scheduler, buffer_cache, texture_cache, vulkan_pipeline_cache, pipeline_binaries.get(),
        &shader_notify, device, descriptor_pool, guest_descriptor_queue, descriptor_buffer_ring,
        BuildQueue(true, PrecompiledTranslationBytes), nullptr, nullptr, render_pass_cache,
            graphics_key,
        std::array<std::vector<u32>, Maxwell::MaxShaderStage>{}, info_ptrs,
        std::move(emit_stages), std::nullopt);
    pipeline->MarkPrecompiled();
    return pipeline;
}

ComputePipelineCacheEntry PipelineCache::CreatePrecompiledComputePipeline(
    const ComputePipelineCacheKey& key, ComputeEnvironment& env,
    const PrecompiledRecord** matched) {
    if (precompiled_compute_records.empty() || !PrecompiledFastPath()) {
        return {};
    }
    const u64 hash = key.Hash();
    if (precompiled_rejected.contains(hash)) {
        return {};
    }
    // One record for each storage pointer state the program was prepared in.
    const auto [first, last] = precompiled_compute_records.equal_range(hash);
    const char* first_reason = nullptr;
    for (auto it = first; it != last; ++it) {
        const PrecompiledRecord& record = it->second;
        if (record.env_count != 1 || record.infos[0] == NoInfo || record.spirv[0] == NoInfo ||
            record.spirv[0] >= precompiled_info_blobs.size()) {
            continue;
        }
        FileEnvironment recorded;
        Shader::Info info{};
        try {
            if (!precompiled_file.is_open()) {
                precompiled_file.open(precompiled_path, std::ios::binary);
                precompiled_file.exceptions(std::ifstream::failbit | std::ifstream::badbit);
            }
            precompiled_file.clear();
            const auto [env_offset, env_size] = precompiled_env_index.at(record.envs[0]);
            precompiled_file.seekg(static_cast<std::streamoff>(env_offset));
            recorded.Deserialize(precompiled_file,
                                 static_cast<std::streamoff>(env_offset + env_size));
            if (!precompiled_infos_file.is_open()) {
                precompiled_infos_file.open(precompiled_infos_path, std::ios::binary);
                precompiled_infos_file.exceptions(std::ifstream::failbit |
                                                  std::ifstream::badbit);
            }
            const auto [offset, size] = precompiled_info_blobs.at(record.infos[0]);
            std::vector<u8> bytes(size);
            precompiled_infos_file.clear();
            precompiled_infos_file.seekg(static_cast<std::streamoff>(offset));
            precompiled_infos_file.read(reinterpret_cast<char*>(bytes.data()), size);
            std::span<const u8> in{bytes};
            if (!Shader::DeserializeInfo(in, info)) {
                if (!first_reason) {
                    first_reason = "infos unreadable or with layer emulation";
                }
                continue;
            }
            if (profile.support_cooperative_hmma_wide_tiles &&
                (!info.uses_cooperative_matrix || profile.cooperative_tile_transposed)) {
                // LICHII_XMX_HMMA: a record prepared without it may hold the software HMMA, and
                // nothing in it says so. Compute pipelines are translated again.
                if (!first_reason) {
                    first_reason = "XMX HMMA on: compute translated again";
                }
                continue;
            }
            if (info.uses_atomic_f32_add && profile.support_float32_atomic_add &&
                profile.support_descriptor_aliasing) {
                // Prepared with a compare-exchange loop: translated again to add in hardware.
                if (!first_reason) {
                    first_reason = "float atomic add prepared as a loop";
                }
                continue;
            }
        } catch (const std::exception&) {
            CountPrecompiledReason("files unreadable");
            precompiled_file.close();
            precompiled_infos_file.close();
            return {};
        }
        u32 format_traits = FileEnvironment::FormatTraitInteger;
        if (std::ranges::any_of(info.image_descriptors,
                                [](const auto& desc) { return desc.is_byte_addressed; })) {
            format_traits |= FileEnvironment::FormatTraitByteAddressed;
        }
        if (!info.texture_buffer_descriptors.empty()) {
            format_traits |= FileEnvironment::FormatTraitSnorm;
        }
        const char* why = "";
        if (!recorded.AnswersHoldFor(env, &why, format_traits)) {
            if (!first_reason) {
                first_reason = why;
            }
            continue;
        }
        auto emit_module = [this, path = precompiled_infos_path,
                            generation = kept_infos_generation.load(std::memory_order_acquire),
                            blob = precompiled_info_blobs[record.spirv[0]],
                            hash](std::vector<u8>& kept_spirv, bool& uses_cooperative_matrix) {
            const std::vector<u32> code = ReadKeptSpirvWords(path, generation, blob, hash);
            // The pipeline's stage flags follow the module: whether it declares cooperative
            // matrices (OpCapability CooperativeMatrixKHR, 6022).
            uses_cooperative_matrix = false;
            for (size_t word = 5; word < code.size();) {
                const u32 count = code[word] >> 16;
                const u32 opcode = code[word] & 0xffff;
                if (count == 0) {
                    break;
                }
                if (opcode == 17 && count == 2 && word + 1 < code.size() && code[word + 1] == 6022) {
                    uses_cooperative_matrix = true;
                    break;
                }
                if (opcode != 17 && opcode != 11 && opcode != 10 && opcode != 14) {
                    break; // Capabilities come first in a module.
                }
                word += count;
            }
            // Kept compressed for frame dumps, as a translated pipeline keeps its own.
            kept_spirv = Common::Compression::CompressDataZSTD(
                reinterpret_cast<const u8*>(code.data()), code.size() * sizeof(u32), 1);
            auto module = BuildShader(device, code);
            precompiled_from_spirv.fetch_add(1, std::memory_order_relaxed);
            return module;
        };
        ComputePipelineCacheEntry entry{
            .pipeline = std::make_unique<ComputePipeline>(
                device, scheduler, vulkan_pipeline_cache, pipeline_binaries.get(), key.Hash(),
                descriptor_pool, guest_descriptor_queue, descriptor_buffer_ring, BuildQueue(true),
                nullptr, &shader_notify, info, vk::ShaderModule{}, key.unique_hash,
                std::vector<u8>{}, std::move(emit_module)),
            // The live environment answered the same questions, as the translation would have.
            .null_pointer_slots = env.IsNativeProgram() ? env.NullStoragePointerSlots()
                                                        : std::vector<std::pair<u32, u32>>{},
            .mapped_pointers =
                env.IsNativeProgram() ? env.MappedStoragePointerKeys() : std::vector<u64>{}};
        entry.pipeline->MarkPrecompiled();
        if (matched) {
            *matched = &record;
        }
        return entry;
    }
    if (first_reason) {
        CountPrecompiledReason(first_reason);
    }
    return {};
}

void PipelineCache::AuditPrecompiled(std::span<Shader::Environment* const> envs, bool compute,
                                     u64 key_hash, const PrecompiledRecord* given) {
    const auto it = precompiled_records.find(key_hash);
    if (!given && (compute || it == precompiled_records.end())) {
        return;
    }
    const PrecompiledRecord& record = given ? *given : it->second;
    const auto differ = [&](size_t stage, const char* what) {
        if (audit_differ.fetch_add(1, std::memory_order_relaxed) < 32) {
            LOG_ERROR(Render_Vulkan, "Precompiled audit: {} pipeline {:016x} stage {}: {} differ",
                      compute ? "compute" : "graphics", key_hash, stage, what);
        }
    };
    try {
        std::array<std::vector<u32>, Maxwell::MaxShaderStage> live_code;
        std::array<std::vector<u8>, Maxwell::MaxShaderStage> live_info;
        std::array<bool, Maxwell::MaxShaderStage> present{};
        main_pools.ReleaseContents();
        if (compute) {
            Shader::Maxwell::Flow::CFG cfg{*envs[0], main_pools.flow_block,
                                           envs[0]->StartAddress()};
            auto program{TranslateProgram(main_pools.inst, main_pools.block, *envs[0], cfg,
                                          host_info)};
            live_code[0] = EmitSPIRV(profile, program);
            Shader::SerializeInfo(program.info, live_info[0]);
            present[0] = true;
        } else {
            GraphicsStages stages;
            if (!TranslateGraphicsStages(main_pools, graphics_key, envs, stages, false)) {
                differ(0, "the pipeline (skipped by its translation)");
                return;
            }
            Shader::Backend::Bindings binding;
            for (size_t stage = 0; stage < live_code.size(); ++stage) {
                if (!stages.runtime_infos[stage]) {
                    continue;
                }
                live_code[stage] =
                    EmitPipelineShader(profile, *stages.runtime_infos[stage],
                                       stages.programs[stage + 1], binding,
                                       graphics_key.unique_hashes[stage + 1], {});
                Shader::SerializeInfo(stages.programs[stage + 1].info, live_info[stage]);
                present[stage] = true;
            }
        }
        bool same = true;
        for (size_t stage = 0; stage < present.size(); ++stage) {
            if (present[stage] != (record.infos[stage] != NoInfo)) {
                differ(stage, "stages");
                same = false;
                continue;
            }
            if (!present[stage]) {
                continue;
            }
            const auto [offset, size] = precompiled_info_blobs.at(record.infos[stage]);
            std::vector<u8> kept_info(size);
            precompiled_infos_file.clear();
            precompiled_infos_file.seekg(static_cast<std::streamoff>(offset));
            precompiled_infos_file.read(reinterpret_cast<char*>(kept_info.data()), size);
            if (kept_info != live_info[stage]) {
                differ(stage, "infos");
                same = false;
            }
            if (record.spirv[stage] != NoInfo &&
                ReadKeptSpirv(precompiled_infos_file,
                              precompiled_info_blobs.at(record.spirv[stage])) != live_code[stage]) {
                differ(stage, "SPIR-V words");
                same = false;
            }
        }
        if (same) {
            audit_same.fetch_add(1, std::memory_order_relaxed);
        }
    } catch (const std::exception& exception) {
        differ(0, exception.what());
    }
}

GraphicsPipeline* PipelineCache::ReplaceFailedPrecompiled() {
    precompiled_rejected.insert(graphics_key.Hash());
    precompiled_failed.fetch_add(1, std::memory_order_relaxed);
    if (const auto it = graphics_cache.find(graphics_key); it != graphics_cache.end()) {
        used_this_session.erase(it->second.get());
        evicted_pipelines.emplace_back(scheduler.CurrentTick(), std::move(it->second));
        graphics_cache.erase(it);
    }
    for (auto& [key, pipeline] : graphics_cache) {
        if (pipeline) {
            pipeline->ClearTransitions();
        }
    }
    current_pipeline = nullptr;
    return CurrentGraphicsPipelineSlowPath();
}

void PipelineCache::QueueVulkanPipelineCacheFlush() {
    if (!use_vulkan_pipeline_cache || vulkan_pipeline_cache_filename.empty() ||
        !device.CanReadPipelineCacheDuringBuilds()) {
        return;
    }
    if (++pipelines_since_flush < VulkanCacheFlushPipelines()) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto megabytes = last_cache_size.load(std::memory_order_relaxed) / (1024 * 1024);
    const std::chrono::seconds interval{
        std::max<size_t>(VULKAN_CACHE_FLUSH_MIN_SECONDS, megabytes)};
    if (last_flush.time_since_epoch().count() != 0 && now - last_flush < interval) {
        return;
    }
    if (flush_in_flight.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    pipelines_since_flush = 0;
    last_flush = now;
    serialization_thread.QueueWork([this] {
        SerializeVulkanPipelineCache(vulkan_pipeline_cache_filename, vulkan_pipeline_cache,
                                     CACHE_VERSION);
        size_t size = 0;
        vulkan_pipeline_cache.Read(&size, nullptr);
        last_cache_size.store(size, std::memory_order_relaxed);
        flush_in_flight.store(false, std::memory_order_release);
    });
}

void PipelineCache::QueueVulkanPipelineCacheSave(std::function<void()> after_save) {
    if (!use_vulkan_pipeline_cache || vulkan_pipeline_cache_filename.empty()) {
        return;
    }
    const auto save = [this, after_save = std::move(after_save)] {
        bool whole = false;
        if (!SerializeVulkanPipelineCache(vulkan_pipeline_cache_filename, vulkan_pipeline_cache,
                                          CACHE_VERSION, &whole)) {
            return;
        }
        // What the precache recorded vouches for its builds: only a whole save holds them all.
        if (after_save && whole) {
            after_save();
        }
        size_t size = 0;
        vulkan_pipeline_cache.Read(&size, nullptr);
        last_cache_size.store(size, std::memory_order_relaxed);
        LOG_INFO(Render_Vulkan, "Driver pipeline cache saved after the shader precache, {} bytes",
                 size);
    };
    // Here the precache's builds have ended and the prebuild has not started (see
    // PrebuildStartsWithBootBuilds), so no build runs while this thread reads the cache.
    if (!device.CanReadPipelineCacheDuringBuilds()) {
        save();
        return;
    }
    // Not skipped when a timed flush is in flight: that one may have read the cache before the
    // stage's last builds. The serialization thread runs the two one after the other.
    serialization_thread.QueueWork(save);
}

namespace {
// EDEN_NX2_PIPELINE_DIFF=1: for a new graphics pipeline whose shaders an earlier one uses too,
// log which parts of the fixed state differ from that one (finds state that splits the same
// draws into many pipelines, each translated on the GPU thread).
void ReportNewPipelineKey(const GraphicsPipelineCacheKey& key) {
    static const bool enabled = std::getenv("EDEN_NX2_PIPELINE_DIFF") != nullptr;
    if (!enabled) {
        return;
    }
    static std::mutex mutex;
    std::scoped_lock lock{mutex};
    static std::unordered_map<u64, GraphicsPipelineCacheKey> last_by_shaders;
    static u32 logged{};
    const u64 shaders = Common::CityHash64(reinterpret_cast<const char*>(key.unique_hashes.data()),
                                           sizeof(key.unique_hashes));
    const auto [it, first] = last_by_shaders.try_emplace(shaders, key);
    if (first) {
        return;
    }
    const FixedPipelineState& now = key.state;
    const FixedPipelineState& before = it->second.state;
    std::string diffs;
    if (now.raw1 != before.raw1) diffs += fmt::format(" raw1^{:#x}", now.raw1 ^ before.raw1);
    if (now.raw2 != before.raw2) diffs += fmt::format(" raw2^{:#x}", now.raw2 ^ before.raw2);
    if (now.color_formats != before.color_formats) {
        diffs += fmt::format(" color_formats {:02x} -> {:02x}", fmt::join(before.color_formats, ""),
                             fmt::join(now.color_formats, ""));
    }
    if (now.alpha_test_ref != before.alpha_test_ref) {
        diffs += fmt::format(" alpha_test_ref {:#x} -> {:#x} (func {})", before.alpha_test_ref,
                             now.alpha_test_ref, now.alpha_test_func.Value());
    }
    if (now.point_size != before.point_size) {
        diffs += fmt::format(" point_size {:#x} -> {:#x}", before.point_size, now.point_size);
    }
    if (now.viewport_swizzles != before.viewport_swizzles) diffs += " viewport_swizzles";
    if (now.attribute_types != before.attribute_types) {
        diffs += fmt::format(" attribute_types^{:#x}", now.attribute_types ^ before.attribute_types);
    }
    if (std::memcmp(&now.dynamic_state, &before.dynamic_state, sizeof(now.dynamic_state)) != 0) {
        diffs += " dynamic_state";
    }
    if (now.driver_id != before.driver_id || now.driver_version != before.driver_version) {
        diffs += " driver";
    }
    const size_t size = now.Size();
    if (diffs.empty() && size > offsetof(FixedPipelineState, attachments)) {
        diffs = fmt::format(" past attachments (key size {})", size);
    }
    it->second = key;
    if (logged++ < 400) {
        LOG_INFO(Render_Vulkan, "New pipeline for known shaders {:016x} differs in:{}", shaders,
                 diffs.empty() ? std::string{" nothing in the key prefix"} : diffs);
    }
}

// Without VK_EXT_mesh_shader: logs, once per shader set, what a skipped task/mesh pipeline would
// need from an emulation (task stage, per-primitive outputs, topology, output sizes).
template <typename Programs>
void ReportUnsupportedMeshPipeline(const GraphicsPipelineCacheKey& key, const Programs& programs) {
    static std::mutex mutex;
    static std::unordered_set<u64> seen;
    static u32 with_task{}, per_primitive{}, non_triangle{}, total{};
    u64 shaders{};
    for (const u64 hash : key.unique_hashes) {
        shaders = shaders * 31 + hash;
    }
    std::scoped_lock lock{mutex};
    if (!seen.insert(shaders).second) {
        return;
    }
    const Shader::IR::Program* task{};
    const Shader::IR::Program* mesh{};
    bool has_pixel{};
    for (size_t index = 0; index < programs.size(); ++index) {
        if (key.unique_hashes[index] == 0) {
            continue;
        }
        const auto& program{programs[index]};
        if (program.stage == Shader::Stage::Task) {
            task = &program;
        } else if (program.stage == Shader::Stage::Mesh) {
            mesh = &program;
        } else if (program.stage == Shader::Stage::Fragment) {
            has_pixel = true;
        }
    }
    ++total;
    if (mesh == nullptr) {
        LOG_WARNING(Render_Vulkan, "Mesh emulation survey: pipeline {:016x} without a mesh stage",
                    shaders);
        return;
    }
    const auto& info{mesh->mesh};
    u32 position{}, generic{}, other{};
    std::string others;
    for (const u32 line : info.vertex_lines) {
        const auto attribute{static_cast<Shader::IR::Attribute>(line)};
        if (attribute >= Shader::IR::Attribute::PositionX &&
            attribute <= Shader::IR::Attribute::PositionW) {
            ++position;
        } else if (Shader::IR::IsGeneric(attribute)) {
            ++generic;
        } else {
            ++other;
            others += fmt::format(" {}", line);
        }
    }
    std::string primitive_attributes;
    for (const u32 line : info.primitive_lines) {
        primitive_attributes += fmt::format(" {}", line);
    }
    with_task += task != nullptr;
    per_primitive += !info.primitive_lines.empty();
    non_triangle += info.topology != 4;
    LOG_WARNING(Render_Vulkan,
                "Mesh emulation survey #{}: task={} (payload {} words, wg {}x{}x{}) mesh wg "
                "{}x{}x{} max_vertices={} max_primitives={} topology={} vertex_lines={} "
                "(position {} generic {} other {}:{}) primitive_lines={}:{} pixel={} | totals: "
                "task {} per-primitive {} non-triangle {}",
                total, task != nullptr, info.payload_words, task ? task->workgroup_size[0] : 0,
                task ? task->workgroup_size[1] : 0, task ? task->workgroup_size[2] : 0,
                mesh->workgroup_size[0], mesh->workgroup_size[1], mesh->workgroup_size[2],
                info.max_vertices, info.max_primitives, info.topology, info.vertex_lines.size(),
                position, generic, other, others, info.primitive_lines.size(), primitive_attributes,
                has_pixel, with_task, per_primitive, non_triangle);
}

void LogSkippedPipelineLookup(bool mesh) {
    if (mesh) {
        static std::atomic<u64> mesh_skipped{};
        if ((mesh_skipped.fetch_add(1, std::memory_order_relaxed) & 255) == 0) {
            LOG_INFO(Render_Vulkan, "Async shaders: {} mesh pipeline lookups skipped",
                     mesh_skipped.load(std::memory_order_relaxed));
        }
    }
    static std::atomic<u64> skipped{};
    if ((skipped.fetch_add(1, std::memory_order_relaxed) & 255) == 0) {
        // Counts lookups, not draws: a draw state can look its pipeline up more than once.
        LOG_INFO(Render_Vulkan, "Async shaders: {} pipeline lookups skipped for unbuilt pipelines",
                 skipped.load(std::memory_order_relaxed));
    }
}
} // Anonymous namespace

// LICHII_OCCL_FLAG: set on the thread making a flag variant, for CreateGraphicsPipeline (no
// libraries, no pipeline binaries, the host flag program in place of the pixel program's).
thread_local bool t_occl_flag_build{};

namespace {
/// LICHII_OCCL_FLAG: why `pipeline`'s pixel program must stay for a draw that writes no colour
/// (Lean: it cannot change depth, stencil, the counted samples or memory). Fixed per pipeline.
VideoCommon::OcclFlag::PipelineClass ClassifyOcclPipeline(const GraphicsPipeline& pipeline) {
    using VideoCommon::OcclFlag::PipelineClass;
    const GraphicsPipelineCacheKey& key = pipeline.Key();
    const Shader::Info* const pixel = pipeline.StageInfo(Maxwell::MaxShaderStage - 1);
    if (key.unique_hashes[5] == 0 || pixel == nullptr) {
        return PipelineClass::NoPixel;
    }
    if (pipeline.IsEmulatedMesh() || pipeline.IsMeshPipeline()) {
        return PipelineClass::Mesh;
    }
    // The alpha test is emulated in the pixel program; dual source blending names its second
    // output.
    if (key.state.alpha_test_func.Value() !=
            FixedPipelineState::PackComparisonOp(Maxwell::ComparisonOp::Always_GL) ||
        key.state.attachment0_dual_source_blend != 0) {
        return PipelineClass::KeyState;
    }
    if (pixel->uses_demote_to_helper_invocation) {
        return PipelineClass::Discards;
    }
    if (pixel->stores_frag_depth || pixel->stores_sample_mask) {
        return PipelineClass::DepthOrMask;
    }
    const bool writes_storage = std::ranges::any_of(
        pixel->storage_buffers_descriptors, [](const auto& desc) { return desc.is_written; });
    const bool writes_images =
        std::ranges::any_of(pixel->image_descriptors,
                            [](const auto& desc) { return desc.is_written; }) ||
        std::ranges::any_of(pixel->image_buffer_descriptors,
                            [](const auto& desc) { return desc.is_written; });
    const bool atomics =
        pixel->uses_global_increment || pixel->uses_global_decrement ||
        pixel->uses_shared_increment || pixel->uses_shared_decrement ||
        pixel->uses_atomic_f32_add || pixel->uses_atomic_f16x2_add ||
        pixel->uses_atomic_f16x2_min || pixel->uses_atomic_f16x2_max ||
        pixel->uses_atomic_f32x2_add || pixel->uses_atomic_f32x2_min ||
        pixel->uses_atomic_f32x2_max || pixel->uses_atomic_s32_min || pixel->uses_atomic_s32_max ||
        pixel->uses_int64_bit_atomics || pixel->uses_atomic_image_u32;
    if (writes_storage || writes_images || atomics || pixel->stores_global_memory ||
        pixel->uses_typeless_image_writes) {
        return PipelineClass::Stores;
    }
    return PipelineClass::Lean;
}
} // Anonymous namespace

GraphicsPipeline* PipelineCache::OcclFlagPipeline(GraphicsPipeline* pipeline, const Maxwell& regs,
                                                  bool allow_make) {
    namespace OcclFlag = VideoCommon::OcclFlag;
    using OcclFlag::Census;
    using OcclFlag::PipelineClass;
    if (pipeline == nullptr) {
        return pipeline;
    }
    if (pipeline->occl_flag_parent != nullptr) {
        pipeline = pipeline->occl_flag_parent; // a kept flag variant: decide again
    }
    OcclFlag::t_census = Census::Unknown;
    if (OcclFlag::Mode() == OcclFlag::Off || !device.IsOcclFlagDeviceAddressEnabled()) {
        return pipeline;
    }
    OcclFlag::Stats& stats = OcclFlag::g_stats;
    OcclFlag::MaybeLog();
    const OcclFlag::RegsVerdict verdict = OcclFlag::ClassifyRegs(regs);
    if (!verdict.counting) {
        return pipeline;
    }
    if (verdict.refused || !verdict.colour_off) {
        OcclFlag::t_census = verdict.refused ? Census::RegsRefused : Census::ColourOn;
        OcclFlag::Add(stats.refused_regs);
        return pipeline;
    }
    if (pipeline->occl_class == 0) {
        pipeline->occl_class =
            static_cast<u8>(static_cast<u8>(ClassifyOcclPipeline(*pipeline)) + 1);
    }
    const auto pipeline_class = static_cast<PipelineClass>(pipeline->occl_class - 1);
    if (pipeline_class != PipelineClass::Lean || pipeline->occl_flag_state == 2) {
        OcclFlag::t_census = pipeline->occl_flag_state == 2 ? Census::Failed : Census::OffNotLean;
        OcclFlag::Add(stats.not_lean);
        return pipeline;
    }
    OcclFlag::t_census = Census::NotReady;
    GraphicsPipeline* flag = pipeline->occl_flag.get();
    if (flag == nullptr && !allow_make) {
        OcclFlag::Add(stats.not_ready);
        return pipeline;
    }
    if (flag == nullptr) {
        flag = FindOrMakeOcclFlag(*pipeline);
        if (flag == nullptr) {
            OcclFlag::Add(stats.not_ready);
            return pipeline;
        }
    }
    if (flag->Failed()) [[unlikely]] {
        OcclFlag::t_census = Census::Failed;
        OcclFlag::Add(stats.failed);
        pipeline->occl_flag_state = 2;
        return pipeline;
    }
    if (!flag->IsBuilt()) {
        OcclFlag::Add(stats.not_ready);
        return pipeline;
    }
    OcclFlag::t_census = Census::Flag;
    flag->MarkUsed(frame_count);
    return flag;
}

GraphicsPipeline* PipelineCache::FindOrMakeOcclFlag(GraphicsPipeline& full) {
    namespace OcclFlag = VideoCommon::OcclFlag;
    // The environments come from the registers of this draw: only while the current key names
    // full's programs. One translation a frame.
    if (graphics_key.unique_hashes != full.Key().unique_hashes || occl_made_frame == frame_count) {
        return nullptr;
    }
    occl_made_frame = frame_count;
    std::unique_ptr<GraphicsPipeline> made;
    try {
        GraphicsEnvironments environments;
        GetGraphicsEnvironments(environments, full.Key().unique_hashes);
        main_pools.ReleaseContents();
        t_occl_flag_build = true;
        SCOPE_EXIT {
            t_occl_flag_build = false;
        };
        made = CreateGraphicsPipeline(main_pools, full.Key(), environments.Span(), nullptr, true,
                                      nullptr, nullptr);
    } catch (const std::exception& exception) {
        LOG_ERROR(Render_Vulkan, "LICHII_OCCL_FLAG: pipeline {:016x}: {}", full.Key().Hash(),
                  exception.what());
        made.reset();
    }
    if (!made) {
        OcclFlag::Add(OcclFlag::g_stats.failed);
        full.occl_flag_state = 2;
        return nullptr;
    }
    OcclFlag::Add(OcclFlag::g_stats.made);
    made->occl_flag_parent = &full;
    full.occl_flag = std::move(made);
    full.occl_flag_state = 1;
    return full.occl_flag.get();
}

GraphicsPipeline* PipelineCache::CurrentGraphicsPipelineSlowPath() {
    namespace StutterTrace = VideoCommon::StutterTrace;
    const auto bind_pipeline = [this](GraphicsPipeline* pipeline) noexcept -> GraphicsPipeline* {
        if (!pipeline) {
            return nullptr;
        }
        constexpr auto save_interval = std::chrono::seconds{15};
        if (used_this_session.insert(pipeline).second &&
            std::chrono::steady_clock::now() - used_pipelines_saved > save_interval) {
            SaveUsedPipelines();
        }
        if (current_pipeline) {
            current_pipeline->AddTransition(pipeline);
        }
        if (!pipeline->WasUsed()) {
            pipeline->SetDepthFeedback(CurrentDepthFeedback());
        }
        current_pipeline = pipeline;
        if (current_pipeline->IsPrecompiled() && current_pipeline->Failed()) {
            return ReplaceFailedPrecompiled();
        }
        current_pipeline->MarkUsed(frame_count);
        if (!current_pipeline->IsBuilt()) {
            NoteNewPendingPipeline(graphics_key.Hash());
        }
        return BuiltPipeline(current_pipeline);
    };
    const auto take_async_entry = [&](auto async_it) {
        auto entry = std::move(async_it->second);
        pending_async_snapshot_bytes -= entry->snapshot_bytes;
        async_runtime_builds.erase(async_it);
        return entry;
    };

    if (const auto cache_it = graphics_cache.find(graphics_key);
        cache_it != graphics_cache.end()) {
        GraphicsPipeline* const pipeline{cache_it->second.get()};
        if (StutterTrace::Enabled() && pipeline && !pipeline->WasUsed()) {
            StutterTrace::CountLookup(StutterTrace::Lookup::GraphicsPrebuilt);
        }
        return bind_pipeline(pipeline);
    }

    bool synchronous_retry = synchronous_runtime_retries.erase(graphics_key.Hash()) != 0;
    if (const auto async_it = async_runtime_builds.find(graphics_key);
        async_it != async_runtime_builds.end()) {
        const auto wait_for_translation = [&] {
            const auto& job = async_it->second->job;
            if (job.Ready()) {
                return true;
            }
            const NativeDrawAction action = EvaluatePendingDrawAction(nullptr);
            if (action == NativeDrawAction::Skip) {
                return false;
            }
            const auto begin = std::chrono::steady_clock::now();
            bool ready = true;
            if (action == NativeDrawAction::WaitTimed) {
                ready = WaitWithinBudget(
                    native_wait_budget_us, native_wait_used_us,
                    [&](auto timeout) { return shader_jobs->WaitFor(job, timeout); });
                LogBoundedWaits();
            } else {
                shader_jobs->RunOrWait(job);
            }
            async_it->second->translate_wait += std::chrono::steady_clock::now() - begin;
            return ready;
        };
        if (!wait_for_translation()) {
            LogSkippedPipelineLookup(maxwell3d->regs.IsMeshEnabled());
            return nullptr;
        }
        auto entry = take_async_entry(async_it);
        const bool invalidated = entry->activity && entry->activity->IsInvalidated();
        const bool failed_exception = entry->job.Exception() != nullptr;
        synchronous_retry |= entry->requires_synchronous_retry || invalidated || failed_exception;
        GraphicsPipeline* const pipeline = HarvestAsyncRuntimeBuild(*entry);
        synchronous_runtime_retries.erase(graphics_key.Hash());
        if (!invalidated && !entry->requires_synchronous_retry && !failed_exception) {
            return bind_pipeline(pipeline);
        }
        if (invalidated && !RefreshStages(graphics_key.unique_hashes)) {
            current_pipeline = nullptr;
            return nullptr;
        }
    }

    const bool skip_mesh = scheduled_prebuild && !load_hold && SkipPendingMeshDraw();
    std::unique_ptr<GraphicsPipeline> built;
    if (skip_mesh) {
        auto prebuilt = scheduled_prebuild->TryTakeReady(graphics_key);
        if (!prebuilt) {
            NoteNewPendingPipeline(graphics_key.Hash());
            LogSkippedPipelineLookup(true);
            return nullptr;
        }
        built = std::move(*prebuilt);
    }
    ReportNewPipelineKey(graphics_key);
    if (scheduled_prebuild && !skip_mesh) {
        const VideoCommon::Nx2PipelineHold hold;
        std::optional<std::chrono::steady_clock::duration> waited;
        built = scheduled_prebuild->Take(graphics_key, &waited);
        if (waited) {
            ReportRuntimePipeline(RuntimeBuild::Prebuild, *waited);
        }
    }
    if (StutterTrace::Enabled()) {
        StutterTrace::CountLookup(built ? StutterTrace::Lookup::GraphicsBackground
                                  : disk_pipelines.contains(graphics_key.Hash())
                                      ? StutterTrace::Lookup::GraphicsRecorded
                                      : StutterTrace::Lookup::GraphicsNew);
    }
    if (!built) {
        const auto keep = evicted_pointer_slots.Take(graphics_key.Hash());
        const bool evicted = evicted_hashes.erase(graphics_key.Hash()) != 0;
        if (auto kept = kept_stages.Take(graphics_key)) {
            const auto begin = std::chrono::steady_clock::now();
            built = RebuildGraphicsPipeline(std::move(*kept));
            ReportRuntimePipeline(RuntimeBuild::Kept, std::chrono::steady_clock::now() - begin);
            ++rebuilt_from_kept;
        } else {
            const NativeDrawAction pending_action =
                synchronous_retry ? NativeDrawAction::Wait : EvaluatePendingDrawAction(nullptr);
            const AsyncSubmitResult async_result =
                (pending_action == NativeDrawAction::Skip ||
                 pending_action == NativeDrawAction::WaitTimed)
                    ? StartAsyncGraphicsPipeline(keep ? &*keep : nullptr, evicted)
                    : AsyncSubmitResult::Unsupported;
            if (async_result == AsyncSubmitResult::DeferredQueueFull &&
                pending_action == NativeDrawAction::Skip) {
                // Frame budget is already exhausted and async queue is saturated: defer without
                // stalling the GPU thread, preserving eviction/pointer metadata for the retry.
                if (keep) {
                    evicted_pointer_slots.Remember(graphics_key.Hash(), *keep);
                }
                if (evicted) {
                    evicted_hashes.insert(graphics_key.Hash());
                }
                LogSkippedPipelineLookup(maxwell3d->regs.IsMeshEnabled());
                return nullptr;
            }
            if (async_result == AsyncSubmitResult::Submitted) {
                translated_again += evicted ? 1 : 0;
                if (pending_action == NativeDrawAction::Skip) {
                    LogSkippedPipelineLookup(maxwell3d->regs.IsMeshEnabled());
                    return nullptr;
                }
                const auto async_it = async_runtime_builds.find(graphics_key);
                const auto begin = std::chrono::steady_clock::now();
                const bool ready = WaitWithinBudget(
                    native_wait_budget_us, native_wait_used_us, [&](auto timeout) {
                        return shader_jobs->WaitFor(async_it->second->job, timeout);
                    });
                LogBoundedWaits();
                async_it->second->translate_wait += std::chrono::steady_clock::now() - begin;
                if (!ready) {
                    LogSkippedPipelineLookup(maxwell3d->regs.IsMeshEnabled());
                    return nullptr;
                }
                auto entry = take_async_entry(async_it);
                const bool invalidated = entry->activity && entry->activity->IsInvalidated();
                const bool failed_exception = entry->job.Exception() != nullptr;
                GraphicsPipeline* const pipeline = HarvestAsyncRuntimeBuild(*entry);
                synchronous_runtime_retries.erase(graphics_key.Hash());
                if (!invalidated && !entry->requires_synchronous_retry && !failed_exception) {
                    return bind_pipeline(pipeline);
                }
                if (invalidated && !RefreshStages(graphics_key.unique_hashes)) {
                    current_pipeline = nullptr;
                    return nullptr;
                }
                const auto retry_keep = evicted_pointer_slots.Take(graphics_key.Hash());
                const bool retry_evicted = evicted_hashes.erase(graphics_key.Hash()) != 0;
                built = CreateGraphicsPipeline(retry_keep ? &*retry_keep : nullptr, retry_evicted);
            } else {
                translated_again += evicted ? 1 : 0;
                const u32 unmasked_before = unmasked_generation.load(std::memory_order_acquire);
                built = CreateGraphicsPipeline(keep ? &*keep : nullptr, evicted);
                // Dropped because its vertex program loads attributes its header does not list:
                // the program's keys keep every attribute type from now on. When that is this
                // same key (the attributes it dropped had type 0), the next draw must build it
                // again instead of finding an empty entry.
                if (!built &&
                    unmasked_generation.load(std::memory_order_acquire) != unmasked_before) {
                    return nullptr;
                }
            }
        }
    }
    const auto [pair, inserted] = graphics_cache.insert_or_assign(graphics_key, std::move(built));
    return bind_pipeline(pair->second.get());
}

VideoCommon::DepthFeedback PipelineCache::CurrentDepthFeedback() const noexcept {
    constexpr u64 SplatoonRaidersProgramId = 0x0400380020056000ULL;
    if (Settings::GetCurrentProgramID() != SplatoonRaidersProgramId) {
        return VideoCommon::DepthFeedback::None;
    }
    const size_t vertex_index = graphics_key.unique_hashes[1] != 0 ? 1 : 0;
    if (graphics_key.unique_hashes[vertex_index] == 0) {
        return VideoCommon::DepthFeedback::None;
    }
    const auto& info = shader_infos[vertex_index];
    if (!info || !info->lowered_native) {
        return VideoCommon::DepthFeedback::None;
    }
    // Both the depth-writing water surface and the following refraction draws use the
    // opaque scene depth. Sampling the live attachment can read the water's own depth.
    // Adapted from Eglantine commits 125b7cb786 and cb8cbd4a71 (PastaLaPate).
    constexpr u64 water_surface_vertex = 0x813a71b3c0726ab0ULL;
    constexpr u64 water_refraction_vertex = 0x41f3bd9ce4820e3eULL;
    constexpr u64 alternate_water_refraction_vertex = 0x4d0918cd46cffdc9ULL;
    switch (info->lowered_native->native_program_key) {
    case water_surface_vertex:
        return VideoCommon::DepthFeedback::Capture;
    case water_refraction_vertex:
    case alternate_water_refraction_vertex:
        return VideoCommon::DepthFeedback::Reuse;
    default:
        return VideoCommon::DepthFeedback::None;
    }
}

PipelineCache::WarmResult PipelineCache::WarmGraphicsLibraries(
    ShaderPools& pools, const GraphicsPipelineCacheKey& key,
    std::span<Shader::Environment* const> envs) {
    if (!device.IsExtGraphicsPipelineLibrarySupported()) {
        return WarmResult::Unbuildable;
    }
    pools.ReleaseContents();
    bool skipped = false;
    const auto pipeline{CreateGraphicsPipeline(pools, key, envs, nullptr, false, nullptr, nullptr,
                                               nullptr, true, &skipped)};
    if (!pipeline) {
        return skipped ? WarmResult::Skipped : WarmResult::Unbuildable;
    }
    return pipeline->Failed() ? WarmResult::DriverFailed : WarmResult::Built;
}

/// Per-frame upkeep: reports library counters, frees evicted and retired pipelines the GPU is done
/// with, and every 600 frames evicts unused pipelines and forgets old render target records.
void PipelineCache::TickFrame(bool allow_evict) {
    ++frame_count;
    native_wait_budget_us =
        static_cast<s64>(Settings::values.native_pipeline_wait_ms.GetValue()) * 1000;
    native_hard_wait_budget_us = native_hard_wait_cap_us;
    if (device.IsExtGraphicsPipelineLibrarySupported()) {
        graphics_libraries.Report();
    }
    // At least one new pipeline a frame, so each draw waits a few frames at most.
    new_pipeline_budget_us = 8000;
    // A frame drawn whole under the hold with fewer new pipelines than a load asks for ends it.
    if (load_hold && new_pending_this_frame.size() < load_hold_pipelines &&
        frame_count > load_hold_begin_frame + 1) {
        load_hold = false;
        LOG_INFO(Render_Vulkan, "Load hold ends after {} frames: draws skip unbuilt pipelines again",
                 frame_count - load_hold_begin_frame);
    }
    new_pending_this_frame.clear();
    LogAsyncTranslations();
    HarvestReadyAsyncGraphicsBuilds();
    while (!evicted_pipelines.empty() && scheduler.IsFree(evicted_pipelines.front().first) &&
           (!evicted_pipelines.front().second || evicted_pipelines.front().second->IsBuilt())) {
        evicted_pipelines.pop_front();
    }
    while (!retired_compute_pipelines.empty() &&
           scheduler.IsFree(retired_compute_pipelines.front().first) &&
           retired_compute_pipelines.front().second->IsBuildTaskDone()) {
        retired_compute_pipelines.pop_front();
    }
    constexpr u64 EvictCheckFrames = 600;
    if (allow_evict && frame_count % EvictCheckFrames == 0) {
        EvictUnusedPipelines();
        std::erase_if(target_frames, [this](const auto& entry) {
            return entry.second.last + EvictCheckFrames < frame_count;
        });
        std::erase_if(cleared_frames, [this](const auto& entry) {
            return entry.second + EvictCheckFrames < frame_count;
        });
        if (device.IsExtGraphicsPipelineLibrarySupported()) {
            // The libraries of pipelines destroyed since the last check (an evicted pipeline
            // goes once the GPU is done with it, above).
            graphics_libraries.PruneUnused();
        }
    }
    constexpr u64 PrebuildCheckFrames = 60;
    if (prebuild_load_begin && scheduled_prebuild && frame_count % PrebuildCheckFrames == 0) {
        const auto graphics_outcome = scheduled_prebuild->Finished();
        const auto compute_outcome =
            scheduled_compute_prebuild ? scheduled_compute_prebuild->Finished() : std::nullopt;
        if (graphics_outcome && (!scheduled_compute_prebuild || compute_outcome)) {
            const double elapsed_s = std::chrono::duration<double>(
                                         std::chrono::steady_clock::now() - *prebuild_load_begin)
                                         .count();
            LOG_INFO(Render_Vulkan,
                     "Background prebuild done {:.1f} s after the boot load began: graphics {} "
                     "built, {} failed, {} taken unfinished, {} unclaimed (driver: {}); compute "
                     "{} built, {} failed, {} taken unfinished, {} unclaimed (driver: {})",
                     elapsed_s, graphics_outcome->built, graphics_outcome->failed,
                     graphics_outcome->taken_unfinished, graphics_outcome->unclaimed,
                     graphics_outcome->driver_builds.Summary(),
                     compute_outcome ? compute_outcome->built : 0,
                     compute_outcome ? compute_outcome->failed : 0,
                     compute_outcome ? compute_outcome->taken_unfinished : 0,
                     compute_outcome ? compute_outcome->unclaimed : 0,
                     compute_outcome ? compute_outcome->driver_builds.Summary() : "none");
            const size_t compute_left_out = compute_outcome ? compute_outcome->left_out : 0;
            if (graphics_outcome->left_out + compute_left_out != 0) {
                LOG_INFO(Render_Vulkan,
                         "The PC is short of memory: {} graphics and {} compute pipelines of the "
                         "background prebuild left for their first use",
                         graphics_outcome->left_out, compute_left_out);
            }
            prebuild_load_begin.reset();
        }
    }
}

bool PipelineCache::HasRoomForUnusedPipeline() const {
    const std::optional<u64> commit_room = Common::HostMemory::SpareCommitRoom();
    return !commit_room || RoomForUnusedPipeline(0, *commit_room) ||
           RoomForUnusedPipeline(device.GetDeviceMemoryUsage(), *commit_room);
}

void PipelineCache::EvictUnusedPipelines() {
    // Building a pipeline again on MoltenVK means a Metal compile mid-game, far dearer than the
    // rebuild cost below, so none are evicted there.
    if (device.IsMoltenVK() || frame_count <= EvictAfterFrames) {
        return;
    }
    // An evicted pipeline used again is translated again on the GPU thread (~8.5 ms) and built
    // from the driver's pipeline cache (2-3 ms on NVIDIA, a full compile on some AMD drivers), and
    // a place visited again after a few minutes needs hundreds of them at once (OoT: 8,158
    // rebuilt in 80 min, multi-second freezes). So they go only past the kept limit, least
    // recently used first; a prebuilt one no draw has used counts as used at boot.
    const u64 cutoff = frame_count - EvictAfterFrames;
    std::vector<GraphicsPipelineCacheKey> evict;
    if (const size_t kept = KeptPipelines(); kept != 0) {
        const size_t built = static_cast<size_t>(
            std::ranges::count_if(graphics_cache, [](const auto& entry) {
                return entry.second != nullptr && entry.second->IsBuilt();
            }));
        if (built <= kept) {
            return;
        }
        std::vector<GraphicsPipelineCacheKey> keys;
        std::vector<u64> last_uses;
        for (const auto& [key, pipeline] : graphics_cache) {
            if (pipeline != nullptr && pipeline.get() != current_pipeline && pipeline->IsBuilt() &&
                pipeline->LastUse() < cutoff) {
                keys.push_back(key);
                last_uses.push_back(pipeline->WasUsed() ? pipeline->LastUse() : 0);
            }
        }
        for (const size_t index : PipelinesToEvict(last_uses, built, kept)) {
            evict.push_back(keys[index]);
        }
    } else if (!Settings::values.build_all_cached_shaders.GetValue()) {
        size_t kept_prebuilt = 0;
        for (const auto& [key, pipeline] : graphics_cache) {
            if (pipeline == nullptr || pipeline.get() == current_pipeline ||
                !pipeline->IsBuilt() || pipeline->LastUse() >= cutoff) {
                continue;
            }
            if (!pipeline->WasUsed() && kept_prebuilt < MaxUnusedPrebuiltPipelines) {
                ++kept_prebuilt;
                continue;
            }
            evict.push_back(key);
        }
    }
    if (evict.empty()) {
        return;
    }
    const u64 tick = scheduler.CurrentTick();
    for (const GraphicsPipelineCacheKey& key : evict) {
        const auto it = graphics_cache.find(key);
        if (used_this_session.erase(it->second.get()) != 0) {
            used_and_evicted.insert(it->first.Hash());
        }
        evicted_hashes.insert(it->first.Hash());
        evicted_pointer_slots.Remember(it->first.Hash(), it->second->MappedPointers());
        KeptGraphicsStages kept = it->second->TakeKeptStages();
        const u64 bytes = kept.Bytes();
        kept_stages.Add(it->first, std::move(kept), bytes);
        evicted_pipelines.emplace_back(tick, std::move(it->second));
        graphics_cache.erase(it);
    }
    for (auto& [key, pipeline] : graphics_cache) {
        if (pipeline) {
            pipeline->ClearTransitions();
        }
    }
    LOG_INFO(Render_Vulkan,
             "Evicted {} graphics pipelines unused for {} frames, {} left; {} evicted ones kept "
             "for a rebuild ({} KiB), {} rebuilt from them and {} translated again since the last",
             evict.size(), EvictAfterFrames, graphics_cache.size(), kept_stages.Size(),
             kept_stages.Bytes() >> 10, rebuilt_from_kept, translated_again);
    rebuilt_from_kept = 0;
    translated_again = 0;
}

bool PipelineCache::SkipPendingMeshDraw() const {
    return use_asynchronous_shaders && Settings::values.skip_unbuilt_mesh_draws.GetValue() &&
           maxwell3d->GetNativeMacroEngine().native_turing && maxwell3d->regs.IsMeshEnabled();
}

void PipelineCache::NoteClear(u64 color_address, u64 depth_address) {
    if (HeavySkipWords() == 0) {
        return;
    }
    if (color_address != 0) {
        cleared_frames[color_address] = frame_count;
    }
    if (depth_address != 0) {
        cleared_frames[depth_address] = frame_count;
    }
    // The next lookup decides again with this clear known.
    last_target_key = ~0ULL;
}

bool PipelineCache::CurrentTargetIsRedrawn() {
    const auto& regs = maxwell3d->regs;
    const u64 color = regs.rt_control.count > 0 && regs.rt[0].format != Tegra::RenderTargetFormat::NONE
                          ? regs.rt[0].Address()
                          : 0;
    const u64 depth = regs.zeta_enable != 0 ? regs.zeta.Address() : 0;
    if (color == 0 && depth == 0) {
        last_target_reason = TargetReason::NewTarget;
        return false;
    }
    const u64 target = color * 31 + depth;
    // Most draws repeat the last target; the map is touched once per target change.
    if (target != last_target_key || frame_count != last_target_frame) {
        last_target_key = target;
        last_target_frame = frame_count;
        auto [it, inserted] = target_frames.try_emplace(target, TargetFrames{frame_count, 0});
        if (!inserted && it->second.last != frame_count) {
            it->second.previous = it->second.last;
            it->second.last = frame_count;
        }
        // Drawn in one of the two frames before and cleared earlier in this one: the target is
        // rebuilt every frame. Without the clear it may be a cache the game only patches (tiles,
        // trails), where a skipped draw would stay.
        const auto cleared_now = [this](u64 address) {
            if (address == 0) {
                return false;
            }
            const auto found = cleared_frames.find(address);
            return found != cleared_frames.end() && found->second == frame_count;
        };
        // A wide target of at least 1280 pixels is the scene itself (G-buffer, main image),
        // which is redrawn every frame even in the first frames of a new place; baked textures
        // (cube maps, shadow maps, atlases) are square or small.
        const u32 width = color != 0 ? regs.rt[0].width : regs.zeta_size.width;
        const u32 height = color != 0 ? regs.rt[0].height : regs.zeta_size.height;
        const bool scene_sized = width >= 1280 && width > height;
        const bool recent = it->second.previous != 0 && it->second.previous + 2 >= frame_count;
        // Every attachment the draw has must have been cleared: a depth-only clear says
        // nothing about color target 0, and the other way round.
        const bool all_cleared = (color != 0 || depth != 0) &&
                                 (color == 0 || cleared_now(color)) &&
                                 (depth == 0 || cleared_now(depth));
        if (!all_cleared) {
            last_target_reason = TargetReason::NotCleared;
        } else if (!recent && !scene_sized) {
            last_target_reason = TargetReason::NewTarget;
        } else {
            last_target_reason = TargetReason::Redrawn;
        }
        last_target_redrawn = last_target_reason == TargetReason::Redrawn;
    }
    return last_target_redrawn;
}

/// lichii-arc: LICHII_WAIT_PRIORITIZE=1 raises a pipeline a draw or dispatch will wait for to
/// NeedNow when the GPU thread decides it (port of conongnang/Lichii b6f3f01292).
static bool WaitPrioritize() {
    static const bool enabled = [] {
        const char* value = std::getenv("LICHII_WAIT_PRIORITIZE");
        return value != nullptr && value[0] == '1';
    }();
    return enabled;
}

/// Returns `pipeline` when it is built or the current draw must wait for it, and nullptr when the
/// draw may be skipped while it builds (asynchronous shaders; native draws only with
/// EDEN_NX2_ASYNC_DISCARD=1; heavy pipelines with EDEN_NX2_HEAVY_SKIP). Each nullptr returned for
/// an unbuilt pipeline is counted for the log.
GraphicsPipeline* PipelineCache::BuiltPipeline(GraphicsPipeline* pipeline) {
    static const size_t heavy_skip_words = HeavySkipWords();
    // Tracked on every draw so a target's history is known before a heavy pipeline needs it.
    const bool redrawn = heavy_skip_words != 0 && CurrentTargetIsRedrawn();
    if (pipeline->IsBuilt()) {
        if (pipeline->heavy_skipped_draws != 0) {
            LOG_INFO(Render_Vulkan,
                     "Nx2Perf heavy_skip: {:016x} ({} instructions) built, {} draws skipped over "
                     "{:.0f} ms",
                     pipeline->KeyHash(), pipeline->SourceWords(), pipeline->heavy_skipped_draws,
                     std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - pipeline->heavy_skip_begin)
                         .count());
            pipeline->heavy_skipped_draws = 0;
        }
        return pipeline;
    }
    if (!use_asynchronous_shaders) {
        return pipeline;
    }
    if (load_hold) {
        // LICHII_LOAD_HOLD (port of conongnang/Lichii ce43cb4c62): a region load's first frame is
        // drawn whole; its pipelines build in parallel while this draw waits.
        pipeline->Prioritize();
        return pipeline;
    }
    if (SkipPendingMeshDraw()) {
        LogSkippedPipelineLookup(true);
        return nullptr;
    }
    {
        // Native mesh draws may be skipped like the others unless that loses data for good
        // (upstream #2565, port of Quickkill0/Lichii ec83e5ff46).
        const auto& regs = maxwell3d->regs;
        if (maxwell3d->GetNativeMacroEngine().native_turing && regs.IsMeshEnabled() &&
            NativeMode() != NativePendingMode::Wait) {
            const bool emulated_mesh = pipeline->IsEmulatedMesh();
            const bool writes_storage = pipeline->WritesStorage();
            const bool counts_samples = regs.zpass_pixel_count_enable != 0;
            if (!NativeMeshAllowsSkip(emulated_mesh, writes_storage, counts_samples)) {
                return pipeline;
            }
        }
    }
    // EDEN_NX2_ASYNC_DISCARD=1: skip native draws whose pipeline is still building instead of
    // waiting for it (experimental; the draw may be missing for a frame or more).
    /// Reads EDEN_NX2_ASYNC_DISCARD once and logs when it is on.
    static const bool discard_native = [] {
        const char* value = std::getenv("EDEN_NX2_ASYNC_DISCARD");
        const bool enabled = value != nullptr && value[0] == '1';
        if (enabled) {
            LOG_INFO(Render_Vulkan, "EDEN_NX2_ASYNC_DISCARD: native draws skip unbuilt pipelines");
        }
        return enabled;
    }();
    const auto& draw_state = maxwell3d->draw_manager.draw_state;
    const bool native = maxwell3d->GetNativeMacroEngine().native_turing;
    pipeline->hold_reason = !native || heavy_skip_words == 0 ? 0 : 1;
    {
        const auto& regs = maxwell3d->regs;
        const bool color = regs.rt_control.count > 0 &&
                           regs.rt[0].format != Tegra::RenderTargetFormat::NONE;
        pipeline->hold_target_color = color;
        pipeline->hold_target_width = color ? regs.rt[0].width : regs.zeta_size.width;
        pipeline->hold_target_height = color ? regs.rt[0].height : regs.zeta_size.height;
    }
    if (native && heavy_skip_words != 0 && pipeline->SourceWords() >= heavy_skip_words) {
        // A heavy pipeline takes the driver 0.5-5 s to build; its draws are skipped meanwhile
        // unless skipping would lose data for good.
        if (pipeline->WritesStorage() || pipeline->UsesTransformFeedback()) {
            pipeline->hold_reason = 2;
            ++heavy_skip_counters.held_storage;
            return pipeline;
        }
        if (!redrawn) {
            if (last_target_reason == TargetReason::NotCleared) {
                pipeline->hold_reason = 3;
                ++heavy_skip_counters.held_not_cleared;
            } else {
                pipeline->hold_reason = 4;
                ++heavy_skip_counters.held_new_target;
            }
            return pipeline;
        }
        if (pipeline->heavy_skipped_draws++ == 0) {
            pipeline->heavy_skip_begin = std::chrono::steady_clock::now();
            ++heavy_skip_counters.pipelines;
        }
        ++heavy_skip_counters.draws;
        return nullptr;
    }
    // The environment variable wins over the setting; the setting is read per call.
    NativePendingMode mode = NativePendingMode::Wait;
    if (native) {
        switch (Settings::values.native_async_draws.GetValue()) {
        case Settings::NativeAsyncDraws::Bounded:
            mode = NativePendingMode::Bounded;
            break;
        case Settings::NativeAsyncDraws::Skip:
            mode = NativePendingMode::Skip;
            break;
        default:
            break;
        }
        if (discard_native) {
            mode = NativePendingMode::Skip;
        }
    }
    // lichii-arc (LICHII_DRAW_HISTORY_GUARD=1, upstream #2104): a native draw counts as
    // depth-tested only when the depth test is really on, it is not a mesh draw and every render
    // target it writes color into was first written in an earlier frame. A draw that bakes a
    // texture once (or a new target) then waits instead of leaving it unwritten. Off by default.
    static const bool history_guard = [] {
        const char* value = std::getenv("LICHII_DRAW_HISTORY_GUARD");
        const bool enabled = value != nullptr && value[0] == '1';
        if (enabled) {
            LOG_INFO(Render_Vulkan,
                     "LICHII_DRAW_HISTORY_GUARD: native draws skip only onto targets with history");
        }
        return enabled;
    }();
    bool depth_tested = maxwell3d->regs.zeta_enable != 0;
    if (history_guard && native && mode != NativePendingMode::Wait) {
        const auto& regs = maxwell3d->regs;
        const auto writes_color = [&regs](u32 rt_index) {
            return rt_index < Maxwell::NumRenderTargets &&
                   regs.rt[rt_index].format != Tegra::RenderTargetFormat::NONE &&
                   regs.color_mask[regs.color_mask_common ? 0 : rt_index].raw != 0;
        };
        depth_tested = regs.zeta_enable != 0 && regs.depth_test_enable != 0 &&
                       ColorWritesHaveHistory(
                           std::min<u32>(regs.rt_control.count,
                                         static_cast<u32>(Maxwell::NumRenderTargets)),
                           [&regs](u32 i) { return regs.rt_control.Map(i); }, writes_color,
                           [this](u32 rt_index) {
                               if (!VideoCommon::GpuSplit::LendsToRender()) {
                                   return texture_cache.ColorTargetWrittenBeforeThisFrame(
                                       rt_index);
                               }
                               // An unlent draw's lookup asks GPURender's texture cache.
                               auto& split = VideoCommon::GpuSplit::Get();
                               split.NoteLookupLend();
                               bool written{};
                               split.LendRender([&] {
                                   written =
                                       texture_cache.ColorTargetWrittenBeforeThisFrame(rt_index);
                               });
                               return written;
                           });
    }
    // lichii-arc: LICHII_COLD_SKIP=1 (port of conongnang/Lichii b6f3f01292) judges the draw with
    // CanDiscardCurrentDraw: mesh draws by the same history rule, and a depth-only draw (a shadow
    // map) as having history when its depth target was first written in an earlier frame.
    static const bool cold_skip = [] {
        const char* value = std::getenv("LICHII_COLD_SKIP");
        return value != nullptr && value[0] == '1';
    }();
    // Native draws are judged by the heuristic only when a mode other than Wait is chosen.
    const bool can_discard =
        cold_skip ? CanDiscardCurrentDraw(native, mode)
                  : CanDiscardPendingDraw(native, depth_tested, draw_state.draw_element_count,
                                          draw_state.draw_element_count,
                                          native && mode != NativePendingMode::Wait);
    bool discard = can_discard;
    if (native) {
        switch (DecideNativePending(mode, can_discard, native_wait_budget_us)) {
        case NativeDrawAction::Wait:
            discard = false;
            // Intel Arc: a draw the heuristic keeps still waits, but only up to a per-frame cap,
            // like yuzu never blocking a frame for seconds. Wait mode keeps upstream behaviour.
            if (mode != NativePendingMode::Wait && native_hard_wait_cap_us > 0) {
                const auto begin = std::chrono::steady_clock::now();
                const bool built = native_hard_wait_budget_us > 0 &&
                                   pipeline->WaitBuilt(
                                       std::chrono::microseconds{native_hard_wait_budget_us});
                const auto spent = std::chrono::duration_cast<std::chrono::microseconds>(
                                       std::chrono::steady_clock::now() - begin)
                                       .count();
                native_hard_wait_budget_us -= spent;
                native_hard_wait_used_us += spent;
                if (!built) {
                    discard = true;
                    ++native_hard_wait_skips;
                }
                static auto hard_window = std::chrono::steady_clock::now();
                if (std::chrono::steady_clock::now() - hard_window > std::chrono::seconds{10}) {
                    LOG_INFO(Render_Vulkan,
                             "Intel capped wait: {:.1f} ms waited, {} kept draws skipped in the "
                             "last 10 s (cap {} ms per frame)",
                             static_cast<double>(native_hard_wait_used_us) / 1000.0,
                             native_hard_wait_skips, native_hard_wait_cap_us / 1000);
                    native_hard_wait_used_us = 0;
                    native_hard_wait_skips = 0;
                    hard_window = std::chrono::steady_clock::now();
                }
            }
            break;
        case NativeDrawAction::Skip:
            discard = true;
            break;
        case NativeDrawAction::WaitTimed: {
            const bool built =
                WaitWithinBudget(native_wait_budget_us, native_wait_used_us,
                                 [&](std::chrono::microseconds timeout) {
                                     return pipeline->WaitBuilt(timeout);
                                 });
            LogBoundedWaits();
            if (built) {
                return pipeline;
            }
            discard = true;
            break;
        }
        }
    }
    if (discard) {
        LogSkippedPipelineLookup(maxwell3d->regs.IsMeshEnabled());
        return nullptr;
    }
    if (WaitPrioritize()) {
        // The worker waits for it when it records the draw: start it now, so the pipelines a
        // frame's waiting draws need build in parallel instead of one after another on that thread
        // (conongnang/Lichii b6f3f01292: five 110-160 ms waits in a row for one pass in Ocarina).
        pipeline->Prioritize();
        if (native && logged_waited_draws.insert(graphics_key.Hash()).second) {
            const auto& regs = maxwell3d->regs;
            LOG_INFO(Render_Vulkan,
                     "Draw waits for graphics pipeline {:016x}: zeta={} depth_test={} mesh={} "
                     "count={} rt0={}x{}",
                     graphics_key.Hash(), regs.zeta_enable != 0, regs.depth_test_enable != 0,
                     regs.IsMeshEnabled(), draw_state.draw_element_count, regs.rt[0].width,
                     regs.rt[0].height);
        }
    }
    return pipeline;
}

NativePendingMode PipelineCache::NativeMode() const {
    // EDEN_NX2_ASYNC_DISCARD=1: skip native work whose pipeline is still building instead of
    // waiting for it (experimental; the draw may be missing for a frame or more).
    /// Reads EDEN_NX2_ASYNC_DISCARD once and logs when it is on.
    static const bool discard_native = [] {
        const char* value = std::getenv("EDEN_NX2_ASYNC_DISCARD");
        const bool enabled = value != nullptr && value[0] == '1';
        if (enabled) {
            LOG_INFO(Render_Vulkan, "EDEN_NX2_ASYNC_DISCARD: native draws skip unbuilt pipelines");
        }
        return enabled;
    }();
    // The environment variable wins over the setting; the setting is read per call.
    if (discard_native) {
        return NativePendingMode::Skip;
    }
    switch (Settings::values.native_async_draws.GetValue()) {
    case Settings::NativeAsyncDraws::Bounded:
        return NativePendingMode::Bounded;
    case Settings::NativeAsyncDraws::Skip:
        return NativePendingMode::Skip;
    default:
        return NativePendingMode::Wait;
    }
}

void PipelineCache::LogBoundedWaits() {
    static auto window = std::chrono::steady_clock::now();
    if (std::chrono::steady_clock::now() - window <= std::chrono::seconds{10}) {
        return;
    }
    LOG_INFO(Render_Vulkan,
             "Bounded pipeline wait: {:.1f} ms spent in the last 10 s (budget {} ms per frame)",
             static_cast<double>(native_wait_used_us) / 1000.0,
             Settings::values.native_pipeline_wait_ms.GetValue());
    native_wait_used_us = 0;
    window = std::chrono::steady_clock::now();
}

bool PipelineCache::CanDiscardCurrentDraw(bool native, NativePendingMode mode) const {
    const auto& draw_state = maxwell3d->draw_manager.draw_state;
    const auto& regs = maxwell3d->regs;
    // A native draw counts as depth-tested only when every render target it writes color into
    // was first written in an earlier frame, which the title redraws every frame: Mario Kart World
    // bakes terrain once with depth-tested draws (b7980efd7), and a bound depth buffer alone
    // doesn't test (Eglantine #874). Mesh draws follow the same rule, and a depth-only draw (a
    // shadow map) counts when its depth target was first written in an earlier frame: in Ocarina
    // of Time those waited 12.6 of the 16 s that draws waited for new pipelines in a cold-cache run
    // (frames over 100 ms in play 26 -> 11).
    const auto writes_color = [&regs](u32 rt_index) {
        return rt_index < Maxwell::NumRenderTargets &&
               regs.rt[rt_index].format != Tegra::RenderTargetFormat::NONE &&
               regs.color_mask[regs.color_mask_common ? 0 : rt_index].raw != 0;
    };
    const u32 outputs =
        std::min<u32>(regs.rt_control.count, static_cast<u32>(Maxwell::NumRenderTargets));
    const auto map = [&regs](u32 i) { return regs.rt_control.Map(i); };
    // lichii-arc: an unlent lookup asks GPURender's texture cache (as LICHII_DRAW_HISTORY_GUARD).
    const auto ask = [](auto&& query) {
        if (!VideoCommon::GpuSplit::LendsToRender()) {
            return query();
        }
        auto& split = VideoCommon::GpuSplit::Get();
        split.NoteLookupLend();
        bool answer{};
        split.LendRender([&] { answer = query(); });
        return answer;
    };
    const auto history_ok = [&] {
        if (ColorWritesHaveHistory(outputs, map, writes_color, [this, &ask](u32 rt_index) {
                return ask([&] { return texture_cache.ColorTargetWrittenBeforeThisFrame(rt_index); });
            })) {
            return true;
        }
        for (u32 i = 0; i < outputs; ++i) {
            if (writes_color(map(i))) {
                return false;
            }
        }
        return ask([&] { return texture_cache.DepthTargetWrittenBeforeThisFrame(); });
    };
    const bool depth_tested =
        native ? mode != NativePendingMode::Wait && regs.zeta_enable != 0 &&
                     regs.depth_test_enable != 0 && history_ok()
               : regs.zeta_enable != 0;
    // Native draws are judged by the heuristic only when a mode other than Wait is chosen.
    return CanDiscardPendingDraw(native, depth_tested, draw_state.draw_element_count,
                                 draw_state.draw_element_count,
                                 native && mode != NativePendingMode::Wait);
}

bool PipelineCache::CanSkipNewPipelineDraw() const {
    if (!use_asynchronous_shaders || load_hold || maxwell3d->regs.transform_feedback_enabled != 0) {
        return false;
    }
    const bool native = maxwell3d->GetNativeMacroEngine().native_turing;
    const NativePendingMode mode = native ? NativeMode() : NativePendingMode::Wait;
    return (!native || mode != NativePendingMode::Wait) && CanDiscardCurrentDraw(native, mode);
}

bool PipelineCache::StartAsyncTranslation() {
    auto envs = std::make_shared<GraphicsEnvironments>();
    u64 code_bytes{};
    try {
        GetGraphicsEnvironments(*envs, graphics_key.unique_hashes);
    } catch (const Shader::Exception&) {
        return false; // Made here, which reports it
    }
    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (graphics_key.unique_hashes[index] != 0) {
            envs->envs[index].Detach();
            code_bytes += envs->envs[index].CachedSizeBytes();
        }
    }
    const bool added = async_translations->Add(
        graphics_key, TranslationBytes(code_bytes), DriverCompileBytes,
        [this, key = graphics_key, envs]() -> std::unique_ptr<AsyncTranslation> {
            std::shared_ptr<ShaderPools> pools = TakeSparePools();
            SCOPE_EXIT {
                ReturnPools(std::move(pools));
            };
            auto pipeline = CreateGraphicsPipeline(*pools, key, envs->Span(), nullptr, false);
            if (!pipeline) {
                return nullptr;
            }
            return std::make_unique<AsyncTranslation>(
                AsyncTranslation{.pipeline = std::move(pipeline), .envs = envs});
        });
    async_stats.started += added ? 1 : 0;
    return added;
}

std::unique_ptr<GraphicsPipeline> PipelineCache::AdoptAsyncTranslation(AsyncTranslation& result) {
    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (graphics_key.unique_hashes[index] == 0) {
            continue;
        }
        if (const char* changed = result.envs->envs[index].CheckDetachedReads()) {
            ++async_stats.changed;
            ++async_stats.changed_by[changed];
            return nullptr;
        }
    }
    ++async_stats.adopted;
    if (pipeline_cache_filename.empty()) {
        return std::move(result.pipeline);
    }
    if (!disk_pipelines.insert(graphics_key.Hash()).second) {
        QueueVulkanPipelineCacheFlush();
        return std::move(result.pipeline);
    }
    serialization_thread.QueueWork([this, key = graphics_key, envs = result.envs] {
        boost::container::static_vector<const GenericEnvironment*, Maxwell::MaxShaderProgram>
            env_ptrs;
        for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] != 0) {
                env_ptrs.push_back(&envs->envs[index]);
            }
        }
        const std::vector<u8> payload{VideoCommon::SerializePipelinePayload(
            std::span(reinterpret_cast<const char*>(&key), sizeof(key)), env_ptrs,
            host_info.EnvironmentReadProperties())};
        if (!payload.empty()) {
            cache_v2->Writer().Append(VideoCommon::ShaderCacheV2::RecordKind::Graphics,
                                      GraphicsRecordKey(key), payload);
        }
    });
    QueueVulkanPipelineCacheFlush();
    return std::move(result.pipeline);
}

NativeDrawAction PipelineCache::EvaluatePendingDrawAction(
    const GraphicsPipeline* pipeline) noexcept {
    // lichii-arc LICHII_LOAD_HOLD: a region load's first frame is drawn whole.
    if (!use_asynchronous_shaders || load_hold) {
        return NativeDrawAction::Wait;
    }
    if (SkipPendingMeshDraw()) {
        return NativeDrawAction::Skip;
    }
    const auto& draw_state = maxwell3d->draw_manager.draw_state;
    const bool native = maxwell3d->GetNativeMacroEngine().native_turing;
    const NativePendingMode mode = native ? NativeMode() : NativePendingMode::Wait;
    const auto& regs = maxwell3d->regs;
    const bool mesh = regs.IsMeshEnabled();
    if (native && mesh && mode != NativePendingMode::Wait) {
        if (!pipeline) {
            // Before translation we do not know whether the mesh pipeline is emulated or writes
            // storage, so keep non-forced mesh draws on the synchronous path.
            return NativeDrawAction::Wait;
        }
        const bool emulated_mesh = pipeline->IsEmulatedMesh();
        const bool writes_storage = pipeline->WritesStorage();
        const bool counts_samples = regs.zpass_pixel_count_enable != 0;
        if (!NativeMeshAllowsSkip(emulated_mesh, writes_storage, counts_samples)) {
            if (!emulated_mesh) {
                static std::atomic<u32> logged{};
                if (logged.fetch_add(1, std::memory_order_relaxed) < 16) {
                    LOG_INFO(Render_Vulkan,
                             "Mesh pipeline {:016x} is still building and {}: its draw waits",
                             pipeline->Key().Hash(),
                             writes_storage ? "writes storage" : "the Z-pass counter is on");
                }
            }
            return NativeDrawAction::Wait;
        }
    }
    // A native draw counts as depth-tested only when every render target it writes color into
    // was first written in an earlier frame, which the title redraws every frame: Mario Kart World
    // bakes terrain once with depth-tested draws (b7980efd7), and a bound depth buffer alone
    // doesn't test (Eglantine #874).
    const auto writes_color = [&regs](u32 rt_index) {
        return rt_index < Maxwell::NumRenderTargets &&
               regs.rt[rt_index].format != Tegra::RenderTargetFormat::NONE &&
               regs.color_mask[regs.color_mask_common ? 0 : rt_index].raw != 0;
    };
    const bool depth_tested =
        native
            ? mode != NativePendingMode::Wait && regs.zeta_enable != 0 &&
                  regs.depth_test_enable != 0 &&
                  ColorWritesHaveHistory(
                      std::min<u32>(regs.rt_control.count,
                                    static_cast<u32>(Maxwell::NumRenderTargets)),
                      [&regs](u32 i) { return regs.rt_control.Map(i); }, writes_color,
                      [this](u32 rt_index) {
                          if (!VideoCommon::GpuSplit::LendsToRender()) {
                              return texture_cache.ColorTargetWrittenBeforeThisFrame(rt_index);
                          }
                          // An unlent draw's lookup asks GPURender's texture cache.
                          auto& split = VideoCommon::GpuSplit::Get();
                          split.NoteLookupLend();
                          bool written{};
                          split.LendRender([&] {
                              written = texture_cache.ColorTargetWrittenBeforeThisFrame(rt_index);
                          });
                          return written;
                      })
            : regs.zeta_enable != 0;
    // Native draws are judged by the heuristic only when a mode other than Wait is chosen.
    const bool can_discard = CanDiscardPendingDraw(
        native, depth_tested, draw_state.draw_element_count, draw_state.draw_element_count,
        native && mode != NativePendingMode::Wait);
    if (!native) {
        return can_discard ? NativeDrawAction::Skip : NativeDrawAction::Wait;
    }
    return DecideNativePending(mode, can_discard, native_wait_budget_us);
}

void PipelineCache::LogAsyncTranslations() {
    const auto now = std::chrono::steady_clock::now();
    if (async_stats.started == 0 || now - async_stats_logged < std::chrono::seconds{10}) {
        return;
    }
    async_stats_logged = now;
    std::string changed_by;
    for (const auto& [kind, count] : async_stats.changed_by) {
        changed_by += fmt::format("{}{} {}", changed_by.empty() ? "" : ", ", count, kind);
    }
    LOG_INFO(Render_Vulkan,
             "Async translation in 10 s: {} pipelines started on workers, {} adopted, {} made "
             "here again (an answer changed: {}), {} failed; {} draws skipped meanwhile, {} "
             "waited",
             async_stats.started, async_stats.adopted, async_stats.changed,
             changed_by.empty() ? "none" : changed_by, async_stats.failed, async_stats.skipped,
             async_stats.waited);
    async_stats = {};
}

void PipelineCache::NoteNewPendingPipeline(u64 key_hash) {
    if (load_hold_pipelines == 0 || !use_asynchronous_shaders ||
        !new_pending_this_frame.insert(key_hash).second || load_hold ||
        new_pending_this_frame.size() < load_hold_pipelines) {
        return;
    }
    // Only a region load holds: it also makes hundreds of MiB of compressed textures. Bursts of
    // new pipelines in play (effects, enemies) came every few seconds in Ocarina of Time with a
    // cold cache, and holding on each brought the freezes back.
    // Three times the count is a load on its own: one whose textures were already loaded (Ocarina
    // asked for 30 and 54 in one frame with 68-81 MiB of new textures).
    const u64 texture_bytes = texture_cache.SceneLoadBytes();
    if (texture_bytes < load_hold_texture_bytes &&
        new_pending_this_frame.size() < 3 * size_t{load_hold_pipelines}) {
        return;
    }
    load_hold = true;
    load_hold_begin_frame = frame_count;
    LOG_INFO(Render_Vulkan,
             "Load hold: {} new pipelines in one frame and {} MiB of new textures, draws wait for "
             "their pipelines until a frame is drawn whole",
             new_pending_this_frame.size(), texture_bytes >> 20);
}

bool PipelineCache::SkipUnbuiltDispatch(ComputePipeline& pipeline, bool outputs_hold_gpu_data) {
    // lichii-arc: upstream #2104 behind LICHII_COMPUTE_SKIP=1. Off: a native dispatch with an
    // unbuilt pipeline waits for it as before.
    static const bool compute_skip = [] {
        const char* value = std::getenv("LICHII_COMPUTE_SKIP");
        const bool enabled = value != nullptr && value[0] == '1';
        if (enabled) {
            LOG_INFO(Render_Vulkan, "LICHII_COMPUTE_SKIP: native dispatches may skip unbuilt "
                                    "compute pipelines whose outputs already hold GPU writes");
        }
        return enabled;
    }();
    if (!compute_skip) {
        return false;
    }
    if (!use_asynchronous_shaders ||
        DispatchMustRun(Settings::GetCurrentProgramID(), pipeline.ShaderHash())) {
        return false;
    }
    if (load_hold) {
        pipeline.Prioritize();
        return false;
    }
    const NativePendingMode mode = NativeMode();
    switch (DecideNativePending(mode, outputs_hold_gpu_data, native_wait_budget_us)) {
    case NativeDrawAction::Wait:
        if (WaitPrioritize()) {
            pipeline.Prioritize();
        }
        if (mode != NativePendingMode::Wait && pipeline.FirstWaitForBuild()) {
            LOG_INFO(Render_Vulkan,
                     "Compute pipeline {:016x} is still building: its dispatch waits, its outputs "
                     "hold no earlier shader results",
                     pipeline.ShaderHash());
        }
        return false;
    case NativeDrawAction::WaitTimed: {
        const bool built = WaitWithinBudget(native_wait_budget_us, native_wait_used_us,
                                            [&](std::chrono::microseconds timeout) {
                                                return pipeline.WaitBuilt(timeout);
                                            });
        LogBoundedWaits();
        if (built) {
            return false;
        }
        break;
    }
    case NativeDrawAction::Skip:
        break;
    }
    static std::atomic<u64> skipped{};
    if ((skipped.fetch_add(1, std::memory_order_relaxed) & 255) == 0) {
        LOG_INFO(Render_Vulkan, "Async shaders: {} compute dispatches skipped for unbuilt pipelines",
                 skipped.load(std::memory_order_relaxed));
    }
    return true;
}

std::unique_ptr<GraphicsPipeline> PipelineCache::RebuildGraphicsPipeline(KeptGraphicsStages kept) {
    std::array<const Shader::Info*, Maxwell::MaxShaderStage> infos{};
    for (size_t stage = 0; stage < infos.size(); ++stage) {
        infos[stage] = kept.infos[stage].get();
    }
    const u64 bytes = kept.Bytes();
    auto emit = [spirv = std::move(kept.spirv)] {
        std::array<std::vector<u32>, Maxwell::MaxShaderStage> code;
        for (size_t stage = 0; stage < code.size(); ++stage) {
            if (spirv[stage].empty()) {
                continue;
            }
            const std::vector<u8> data = Common::Compression::DecompressDataZSTD(spirv[stage]);
            code[stage].resize(data.size() / sizeof(u32));
            std::memcpy(code[stage].data(), data.data(), code[stage].size() * sizeof(u32));
        }
        return code;
    };
    auto pipeline = std::make_unique<GraphicsPipeline>(
        scheduler, buffer_cache, texture_cache, vulkan_pipeline_cache, pipeline_binaries.get(),
        &shader_notify, device, descriptor_pool, guest_descriptor_queue, descriptor_buffer_ring,
        BuildQueue(true, bytes), fragment_library_workers.get(), nullptr, render_pass_cache,
        graphics_key,
        std::array<std::vector<u32>, Maxwell::MaxShaderStage>{}, infos, std::move(emit),
        std::move(kept.mesh_emulation),
        GraphicsPipeline::LibraryParams{
            .library_cache = kept.libraries ? &graphics_libraries : nullptr,
        });
    pipeline->SetMappedPointers(std::move(kept.mapped_pointers));
    return pipeline;
}

/// Translates the key's stages and creates the pipeline, on the library route when it qualifies.
/// Null when the pipeline cannot run on this device (or, with `libraries_only`, takes the
/// monolithic route) or a stage fails to translate.
std::unique_ptr<GraphicsPipeline> PipelineCache::CreateGraphicsPipeline(
    ShaderPools& pools, const GraphicsPipelineCacheKey& key,
    std::span<Shader::Environment* const> envs, PipelineStatistics* statistics,
    bool build_in_parallel, std::shared_ptr<ShaderPools> emit_pools,
    ParallelTranslation* parallel,
    std::array<std::vector<u32>, Maxwell::MaxShaderStage>* spirv_out, bool libraries_only,
    bool* warm_skipped, bool* retryable_failure) {
    // Kept outside `try` so `pools` (*owned_emit_pools) stays alive through `catch` diagnostics
    // and is returned to `spare_pools` only after unwinding finishes.
    std::shared_ptr<ShaderPools> owned_emit_pools = std::move(emit_pools);
    SCOPE_EXIT {
        if (owned_emit_pools) {
            ReturnPools(std::move(owned_emit_pools));
        }
    };
    try {
    auto hash = key.Hash();
    LOG_DEBUG(Render_Vulkan, "{:#016x}", hash);
    std::vector<std::shared_ptr<ShaderPools>> stage_pools;
    SCOPE_EXIT {
        for (std::shared_ptr<ShaderPools>& stage : stage_pools) {
            ReturnPools(std::move(stage));
        }
    };
    // Native stages translated and emitted before for other pipelines (VideoCommon::StageCache):
    // when every stage hits, the pipeline is built without translating or emitting; when only some
    // stages hit (e.g. a heavy fragment shader paired with a new vertex shader), cached stages
    // skip translation and reuse SPIR-V whenever their runtime info and incoming bindings match.
    using StageCache = VideoCommon::StageCache;
    const bool uses_vertex_a{key.unique_hashes[0] != 0};
    const bool uses_vertex_b{key.unique_hashes[1] != 0};
    std::array<Shader::IR::Program, Maxwell::MaxShaderProgram> programs;
    std::array<Shader::Environment*, Maxwell::MaxShaderProgram> stage_envs{};
    std::array<std::vector<u8>, Maxwell::MaxShaderProgram> signatures;
    std::array<std::shared_ptr<const StageCache::Translation>, Maxwell::MaxShaderProgram> found;
    bool all_found{!uses_vertex_a};
    for (size_t index = 0, stage_env = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (key.unique_hashes[index] == 0) {
            continue;
        }
        Shader::Environment& env{*envs[stage_env++]};
        stage_envs[index] = &env;
        if (uses_vertex_a) {
            continue;
        }
        const bool mesh_stage{env.ShaderStage() == Shader::Stage::Task ||
                              env.ShaderStage() == Shader::Stage::Mesh};
        const bool is_geometry{index == static_cast<size_t>(Maxwell::ShaderType::Geometry)};
        // lichii-arc EDEN_NX2_GPL: a library stage is emitted with its own descriptor set
        // (PrepareStageBindings), which the stage cache does not tell from a monolithic one:
        // no reuse with libraries.
        if (!env.IsNativeProgram() || is_geometry ||
            (mesh_stage && !device.IsExtMeshShaderSupported()) ||
            device.IsExtGraphicsPipelineLibrarySupported()) {
            all_found = false;
            continue;
        }
        signatures[index] = StageCache::Signature(env, key.unique_hashes[index], index);
        found[index] = stage_cache.Find(signatures[index], env);
        if (found[index] && found[index]->program.info.requires_layer_emulation) {
            // A layer emulation source is needed with its IR (GenerateGeometryPassthrough).
            found[index].reset();
        }
        if (!found[index]) {
            all_found = false;
        }
    }
    // Check full-pipeline reuse when every active stage has a cached translation.
    std::array<std::shared_ptr<const StageCache::Emitted>, Maxwell::MaxShaderProgram> reused;
    bool reuse_all{all_found};
    if (reuse_all) {
        std::array<const Shader::IR::Program*, Maxwell::MaxShaderProgram> found_stages{};
        size_t num_found_stages{};
        for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
            if (found[index]) {
                programs[index] = found[index]->program;
                found_stages[num_found_stages++] = &programs[index];
            }
        }
        reuse_all = PipelineTexturesFit(std::span{found_stages.data(), num_found_stages},
                                        host_info);
        const Shader::IR::Program* previous{};
        Shader::Backend::Bindings bindings;
        for (size_t index = 0; index < Maxwell::MaxShaderProgram && reuse_all; ++index) {
            if (!found[index]) {
                continue;
            }
            reused[index] = stage_cache.FindEmitted(
                *found[index], MakeRuntimeInfo(programs, key, programs[index], previous, device),
                bindings);
            reuse_all = reused[index] != nullptr;
            if (reuse_all) {
                programs[index] = reused[index]->program;
                bindings = reused[index]->bindings_out;
                previous = &programs[index];
            }
        }
        if (!reuse_all) {
            reused = {};
        }
    }
    // EDEN_NX2_PERF_VERIFY: translated and emitted anyway, and compared below
    const bool verify{VideoCommon::Nx2Perf::Verify()};
    const bool from_cache{reuse_all && !verify};
    std::array<std::optional<StageCache::Recorder>, Maxwell::MaxShaderProgram> recorders;
    std::array<std::shared_ptr<const StageCache::Translation>, Maxwell::MaxShaderProgram> recorded;
    const auto needs_initial_translate = [&](size_t index) {
        return !from_cache && (verify || !found[index]);
    };
    if (!from_cache) {
        for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
            if (!signatures[index].empty() && needs_initial_translate(index)) {
                recorders[index].emplace(*stage_envs[index]);
            }
        }
    }

    std::vector<VideoCommon::StageTranslation> translations;
    std::array<VideoCommon::StageTranslation*, Maxwell::MaxShaderProgram> translated{};
    if (parallel && !from_cache) {
        translations.reserve(envs.size());
        for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] == 0 || !needs_initial_translate(index)) {
                continue;
            }
            Shader::Environment& env{*stage_envs[index]};
            if (index == static_cast<size_t>(Maxwell::ShaderType::Geometry) &&
                !device.IsGeometryShaderSupported() && env.IsNativeProgram()) {
                continue; // The pipeline is skipped below before this stage is needed
            }
            translations.push_back({
                .env = recorders[index] ? &*recorders[index] : &env,
                .pools = stage_pools.emplace_back(TakeSparePools()).get(),
                .cfg_offset = static_cast<u32>(env.StartAddress() + sizeof(Shader::ProgramHeader)),
                .exits_to_dispatcher = index == 0,
            });
            translated[index] = &translations.back();
        }
        if (translations.size() >= 2) {
            const auto begin = std::chrono::steady_clock::now();
            VideoCommon::TranslateStages(*shader_jobs, translations, host_info);
            parallel->wait += std::chrono::steady_clock::now() - begin;
            for (const VideoCommon::StageTranslation& translation : translations) {
                parallel->stages += translation.time;
            }
            parallel->count = translations.size();
        } else {
            translations.clear();
            translated = {};
        }
    }

    // Layer passthrough generation for devices without VK_EXT_shader_viewport_index_layer
    Shader::IR::Program* layer_source_program{};
    bool mesh_unsupported{};
    // Converted instructions over all stages: the driver build time grows with it.
    size_t source_words{};

    const auto translate_stage_direct = [&](size_t index) {
        Shader::Environment& env{*stage_envs[index]};
        Shader::Environment& source{recorders[index] ? *recorders[index] : env};
        const u32 cfg_offset{
            static_cast<u32>(env.StartAddress() + sizeof(Shader::ProgramHeader))};
        Shader::Maxwell::Flow::CFG cfg(source, pools.flow_block, cfg_offset, index == 0);
        return TranslateProgram(pools.inst, pools.block, source, cfg, host_info);
    };

    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        const bool is_emulated_stage = layer_source_program != nullptr &&
                                       index == static_cast<u32>(Maxwell::ShaderType::Geometry);
        if (key.unique_hashes[index] == 0 && is_emulated_stage) {
            auto topology = MaxwellToOutputTopology(key.state.topology);
            programs[index] = GenerateGeometryPassthrough(pools.inst, pools.block, host_info,
                                                          *layer_source_program, topology);
            continue;
        }
        if (key.unique_hashes[index] == 0) {
            continue;
        }
        Shader::Environment& env{*stage_envs[index]};
        source_words += env.CodeWords();
        if (index == static_cast<size_t>(Maxwell::ShaderType::Geometry) &&
            !device.IsGeometryShaderSupported() && env.IsNativeProgram()) {
            // A native (Switch 2) geometry program on a device without geometry shaders: the
            // pipeline cannot run it, so its draws are skipped.
            static std::atomic<bool> logged{};
            if (!logged.exchange(true)) {
                LOG_WARNING(Render_Vulkan, "Skipping native geometry shader pipelines: the device has no geometry shaders");
            }
            return nullptr;
        }
        // Without VK_EXT_mesh_shader the driver cannot build a task/mesh pipeline; the draw is
        // skipped (see the pipeline check in the rasterizer). The stages are still translated
        // so the skipped pipeline's needs can be reported below.
        if ((env.ShaderStage() == Shader::Stage::Task ||
             env.ShaderStage() == Shader::Stage::Mesh) &&
            !device.IsExtMeshShaderSupported()) {
            static std::atomic<bool> logged{};
            if (!logged.exchange(true, std::memory_order_relaxed)) {
                LOG_WARNING(Render_Vulkan,
                            "{} has no VK_EXT_mesh_shader: pipelines with task/mesh shaders are "
                            "skipped, so the geometry they draw (such as foliage and props) will "
                            "be missing",
                            device.GetModelName());
            }
            mesh_unsupported = true;
        }

        const auto translate = [&] {
            try {
                if (translated[index]) {
                    return translated[index]->Take();
                }
                return translate_stage_direct(index);
            } catch (const VideoCommon::MissingRecordedValue&) {
                throw;
            } catch (const Shader::Exception& exception) {
                if (retryable_failure == nullptr) {
                    VideoCore::Nx2RefusedShaders::Get().Note(
                        {.shader_hash = key.unique_hashes[index], .stage = env.ShaderStage()},
                        exception.what());
                }
                throw;
            }
        };
        if (from_cache) {
            // programs[index] is already the stage's emitted summary
        } else if (!verify && found[index]) {
            programs[index] = found[index]->program;
        } else if (!uses_vertex_a || index != 1) {
            // Normal path
            programs[index] = translate();
        } else {
            // VertexB path when VertexA is present.
            auto& program_va{programs[0]};
            auto program_vb{translate()};
            programs[index] = MergeDualVertexPrograms(program_va, program_vb, env, host_info);
            // Each half fit its texture arrays to the stage limits on its own; joined, they are
            // one stage.
            Shader::Optimization::LimitSampledTextureArrays(programs[index], host_info);
        }
        if (recorders[index]) {
            auto translation = std::make_shared<StageCache::Translation>();
            translation->signature = signatures[index];
            translation->reads = recorders[index]->TakeReads();
            translation->program = StageCache::Summary(programs[index]);
            recorded[index] = std::move(translation);
        }

        // Canonical native keys keep the attribute types the header's input map lists. A program
        // that loads another one would read it as disabled: this pipeline is dropped and the
        // program's keys keep every attribute type from now on.
        if (index == 1 && key.state.dynamic_vertex_input && env.IsNativeProgram() &&
            env.ShaderStage() == Shader::Stage::VertexB) {
            u32 loads = 0;
            for (u32 attribute = 0; attribute < 32; ++attribute) {
                if (programs[index].info.loads.Generic(attribute)) {
                    loads |= 1U << attribute;
                }
            }
            const u32 listed = VideoCommon::GenericReadMask(env.SPH());
            if ((loads & ~listed) != 0 && !IsUnmaskedVertexProgram(key.unique_hashes[1])) {
                {
                    std::scoped_lock lock{unmasked_mutex};
                    unmasked_vertex_programs.insert(key.unique_hashes[1]);
                    any_unmasked_vertex_program.store(true, std::memory_order_release);
                    unmasked_generation.fetch_add(1, std::memory_order_acq_rel);
                }
                LOG_ERROR(Render_Vulkan,
                          "Vertex program {:016x} loads attributes {:#010x} its header does not "
                          "list ({:#010x}); its pipelines now keep every attribute type",
                          key.unique_hashes[1], loads, listed);
                return nullptr;
            }
        }

        if (device.GetDriverID() != VK_DRIVER_ID_NVIDIA_PROPRIETARY && Shader::Optimization::HasBrokenPattern(programs[index])) {
            LOG_WARNING(Render_Vulkan, "0x{:016x}: Skipping shader with known issues", key.unique_hashes[index]);
            return nullptr;
        }

        if (Settings::values.dump_guest_shaders) {
            env.Dump(hash, key.unique_hashes[index]);
        }

        if (programs[index].info.requires_layer_emulation) {
            layer_source_program = &programs[index];
        }
    }
    if (!from_cache) {
        // Fit the set before mesh fallback chooses its auxiliary buffer bindings: cutting arrays
        // can merge descriptors, so both their element counts and their binding counts can change.
        std::array<const Shader::IR::Program*, Maxwell::MaxShaderProgram> check_stages{};
        size_t num_check_stages{};
        for (size_t index = uses_vertex_a && uses_vertex_b ? 1 : 0;
             index < Maxwell::MaxShaderProgram; ++index) {
            const bool is_emulated_stage = layer_source_program != nullptr &&
                                           index == static_cast<u32>(Maxwell::ShaderType::Geometry);
            if (key.unique_hashes[index] != 0 || is_emulated_stage) {
                check_stages[num_check_stages++] = &programs[index];
            }
        }
        const bool textures_fit =
            PipelineTexturesFit(std::span{check_stages.data(), num_check_stages}, host_info);
        if (!textures_fit || layer_source_program != nullptr || mesh_unsupported) {
            // Translate any stage skipped via StageCache so array capping / emulation has full IR,
            // and avoid polluting StageCache with pipeline-specifically capped stages.
            for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
                if (found[index] && !verify) {
                    found[index].reset();
                    programs[index] = translate_stage_direct(index);
                    if (device.GetDriverID() != VK_DRIVER_ID_NVIDIA_PROPRIETARY &&
                        Shader::Optimization::HasBrokenPattern(programs[index])) {
                        LOG_WARNING(Render_Vulkan, "0x{:016x}: Skipping shader with known issues",
                                    key.unique_hashes[index]);
                        return nullptr;
                    }
                }
                recorded[index].reset();
            }
        }
        std::array<Shader::IR::Program*, Maxwell::MaxShaderProgram> stages{};
        size_t num_stages{};
        for (size_t index = uses_vertex_a && uses_vertex_b ? 1 : 0;
             index < Maxwell::MaxShaderProgram; ++index) {
            const bool is_emulated_stage = layer_source_program != nullptr &&
                                           index == static_cast<u32>(Maxwell::ShaderType::Geometry);
            if (key.unique_hashes[index] != 0 || is_emulated_stage) {
                stages[num_stages++] = &programs[index];
            }
        }
        Shader::Optimization::LimitPipelineSampledTextureArrays(
            std::span{stages.data(), num_stages}, host_info);
    }
    // Mesh emulation without VK_EXT_mesh_shader (prototype): a mesh program, after an optional
    // task program, before a pixel program only.
    std::optional<MeshEmulationSetup> mesh_emulation;
    size_t mesh_index{};
    if (mesh_unsupported) {
        ReportUnsupportedMeshPipeline(key, programs);
        const bool has_task{key.unique_hashes[1] != 0 &&
                            programs[1].stage == Shader::Stage::Task};
        for (size_t index = 1; index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] != 0 && programs[index].stage == Shader::Stage::Mesh) {
                mesh_index = index;
                break;
            }
        }
        bool eligible{mesh_index != 0 && (mesh_index == 1 || has_task) &&
                      layer_source_program == nullptr};
        const Shader::IR::Program& mesh{programs[mesh_index]};
        // Points (0), lines (1) and triangles (4).
        const u32 topology{mesh.mesh.topology};
        eligible = eligible && (topology == 0 || topology == 1 || topology == 4) &&
                   !mesh.mesh.vertex_lines.empty() && mesh.mesh.max_vertices != 0 &&
                   mesh.mesh.max_primitives != 0;
        for (size_t index = 1; index < Maxwell::MaxShaderProgram && eligible; ++index) {
            const bool emulated{index == mesh_index || (has_task && index == 1)};
            eligible = emulated || key.unique_hashes[index] == 0 ||
                       programs[index].stage == Shader::Stage::Fragment;
        }
        if (!eligible) {
            return nullptr;
        }
        // Per-primitive outputs reach the pixel program flat through the vertex shader. A vertex
        // shader writes Layer and ViewportIndex only with VK_EXT_shader_viewport_index_layer, and
        // PrimitiveId goes through a generic location nothing else uses.
        std::bitset<Shader::IR::NUM_GENERICS> vertex_generics, primitive_generics;
        for (const u32 line : mesh.mesh.vertex_lines) {
            const auto attribute{static_cast<Shader::IR::Attribute>(line)};
            if (Shader::IR::IsGeneric(attribute)) {
                vertex_generics.set(Shader::IR::GenericAttributeIndex(attribute));
            }
        }
        bool writes_primitive_id{};
        const char* primitive_reason{};
        for (const u32 line : mesh.mesh.primitive_lines) {
            const auto attribute{static_cast<Shader::IR::Attribute>(line)};
            if (Shader::IR::IsGeneric(attribute)) {
                primitive_generics.set(Shader::IR::GenericAttributeIndex(attribute));
            } else if (attribute == Shader::IR::Attribute::PrimitiveId) {
                writes_primitive_id = true;
            } else if ((attribute == Shader::IR::Attribute::Layer ||
                        attribute == Shader::IR::Attribute::ViewportIndex) &&
                       !profile.support_viewport_index_layer_non_geometry) {
                primitive_reason =
                    "Layer or ViewportIndex without VK_EXT_shader_viewport_index_layer";
            }
        }
        if ((vertex_generics & primitive_generics).any()) {
            primitive_reason = "a generic written both per vertex and per primitive";
        }
        const size_t pixel_index{static_cast<size_t>(Maxwell::ShaderType::Pixel)};
        const Shader::Info* const pixel{
            key.unique_hashes[pixel_index] != 0 ? &programs[pixel_index].info : nullptr};
        u32 primitive_id_location{~0U};
        if (writes_primitive_id && pixel && pixel->loads[Shader::IR::Attribute::PrimitiveId]) {
            const auto used{vertex_generics | primitive_generics};
            for (u32 index = 0; index < Shader::IR::NUM_GENERICS && !pixel->loads.Legacy();
                 ++index) {
                if (!used[index] && !pixel->loads.Generic(index)) {
                    primitive_id_location = index;
                    break;
                }
            }
            if (primitive_id_location == ~0U) {
                primitive_reason = "no free generic location for PrimitiveId";
            }
        }
        if (primitive_reason) {
            LOG_WARNING(Render_Vulkan, "Mesh emulation skipped for pipeline {:016x}: {}", hash,
                        primitive_reason);
            return nullptr;
        }
        // Task and mesh share the compute stage, including the fallback's storage buffers.
        // Shrink their arrays before counting resources and assigning auxiliary bindings.
        std::array<Shader::IR::Program*, 2> compute_programs{&programs[mesh_index], &programs[1]};
        Shader::Optimization::LimitSharedStageSampledTextureArrays(
            std::span{compute_programs.data(), has_task ? size_t{2} : size_t{1}}, host_info,
            has_task ? 4U : 1U);
        // Descriptor arrays occupy one binding, just as in DefineTextures and the layout builder.
        u32 output_binding{};
        u32 compute_storage_buffers{has_task ? 4U : 1U};
        u32 compute_sampled_images{};
        u32 compute_samplers{};
        u32 compute_resources{compute_storage_buffers};
        for (size_t index = 1; index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] == 0) {
                continue;
            }
            const Shader::Info& info{programs[index].info};
            const bool emulated{index == mesh_index || (has_task && index == 1)};
            const auto add = [&](const auto& descriptors, u32* category) {
                const u32 count{Shader::NumDescriptors(descriptors)};
                output_binding += static_cast<u32>(descriptors.size());
                if (emulated) {
                    compute_resources += count;
                    if (category) {
                        *category += count;
                    }
                }
            };
            add(info.constant_buffer_descriptors, nullptr);
            add(info.storage_buffers_descriptors, &compute_storage_buffers);
            add(info.texture_buffer_descriptors, &compute_sampled_images);
            add(info.image_buffer_descriptors, nullptr);
            add(info.texture_descriptors, &compute_sampled_images);
            add(info.image_descriptors, nullptr);
            if (emulated) {
                compute_samplers += Shader::NumDescriptors(info.texture_descriptors);
            }
        }
        if (compute_storage_buffers > device.GetMaxPerStageDescriptorStorageBuffers() ||
            compute_sampled_images > host_info.max_per_stage_descriptor_sampled_images ||
            compute_samplers > host_info.max_per_stage_descriptor_samplers ||
            compute_resources > host_info.max_per_stage_resources) {
            LOG_WARNING(
                Render_Vulkan,
                "Mesh emulation skipped: {} storage buffers, {} sampled images, {} samplers "
                "and {} resources exceed the compute stage limits",
                compute_storage_buffers, compute_sampled_images, compute_samplers,
                compute_resources);
            return nullptr;
        }
        mesh_emulation.emplace();
        mesh_emulation->output_binding = output_binding;
        mesh_emulation->primitive_id_location = primitive_id_location;
        mesh_emulation->primitive_id_base = !has_task && !writes_primitive_id && pixel &&
                                            pixel->loads[Shader::IR::Attribute::PrimitiveId];
        if (has_task) {
            // After the output: the task payload, offset and argument buffers.
            mesh_emulation->has_task = true;
            mesh_emulation->mesh_stage = static_cast<u32>(mesh_index - 1);
            mesh_emulation->payload_stride = (std::max)(programs[1].mesh.payload_words, 2U);
            mesh_emulation->payload_binding = output_binding + 1;
            mesh_emulation->offsets_binding = output_binding + 2;
            mesh_emulation->args_binding = output_binding + 3;
            mesh_emulation->distribution_spirv =
                Shader::Backend::SPIRV::EmitMeshEmulationDistribution(profile);
        }
        mesh_emulation->block_words = Shader::Backend::SPIRV::MeshEmulationBlockWords(mesh.mesh);
        mesh_emulation->max_primitives = mesh.mesh.max_primitives;
        mesh_emulation->primitive_vertices = mesh.mesh.PrimitiveVertices();
        mesh_emulation->max_vertices = mesh.mesh.max_vertices;
        mesh_emulation->vertex_lines = static_cast<u32>(mesh.mesh.vertex_lines.size());
        for (u32 line = 0; line < mesh.mesh.vertex_lines.size(); ++line) {
            const u32 attribute{mesh.mesh.vertex_lines[line]};
            const u32 position_x{static_cast<u32>(Shader::IR::Attribute::PositionX)};
            if (attribute >= position_x && attribute < position_x + 4) {
                mesh_emulation->position_lines[attribute - position_x] = line;
            }
        }
        static std::atomic<u32> emulated{};
        if (const u32 count{++emulated}; count <= 64) {
            // The input region addresses the mesh program reads (0 is its workgroup index).
            std::string reads;
            for (const Shader::IR::Block* block : mesh.blocks) {
                for (const Shader::IR::Inst& inst : block->Instructions()) {
                    if (inst.GetOpcode() != Shader::IR::Opcode::IsbeRead) {
                        continue;
                    }
                    const Shader::IR::Value address{inst.Arg(0)};
                    reads += address.IsImmediate() ? fmt::format(" {:#x}", address.U32())
                                                   : std::string{" dynamic"};
                }
            }
            LOG_INFO(Render_Vulkan,
                     "Mesh emulation #{}: pipeline {:016x}, {} vertices x {} lines, {} triangles "
                     "per workgroup, output binding {}, task {} (payload {} words), input "
                     "reads:{}",
                     count, hash, mesh.mesh.max_vertices, mesh.mesh.vertex_lines.size(),
                     mesh.mesh.max_primitives, output_binding, has_task,
                     mesh_emulation->payload_stride, reads.empty() ? " none" : reads);
        }
    }
    // A tessellation pipeline the driver would refuse is skipped like a missing mesh pipeline:
    // the draw is dropped (see the pipeline check in the rasterizer) instead of failing the build.
    {
        const Shader::IR::Program* control{};
        const Shader::IR::Program* evaluation{};
        for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] == 0) {
                continue;
            }
            if (programs[index].stage == Shader::Stage::TessellationControl) {
                control = &programs[index];
            } else if (programs[index].stage == Shader::Stage::TessellationEval) {
                evaluation = &programs[index];
            }
        }
        if (control != nullptr || evaluation != nullptr) {
            const u32 max_patch_size = device.GetMaxTessellationPatchSize();
            const char* reason = nullptr;
            if (!device.IsTessellationSupported()) {
                reason = "the device has no tessellation shaders";
            } else if (control == nullptr || evaluation == nullptr) {
                reason = "it has only one of the control and evaluation stages";
            } else if (control->invocations == 0 || control->invocations > max_patch_size) {
                reason = "the control shader's output vertex count is out of range";
            }
            if (reason != nullptr) {
                LOG_WARNING(Render_Vulkan,
                            "Skipping tessellation pipeline: {} (tcs={} tes={}, tcs output "
                            "vertices {}, patch control points {}, device max patch size {})",
                            reason, control != nullptr, evaluation != nullptr,
                            control != nullptr ? control->invocations : 0,
                            key.state.patch_control_points_minus_one.Value() + 1, max_patch_size);
                return nullptr;
            }
        }
    }
    // Each stage stays within the limit on its own; together they share one descriptor set.
    if (const u32 set_limit = host_info.max_descriptor_set_storage_buffers; set_limit != 0) {
        size_t storage_buffers{};
        for (size_t index = uses_vertex_a && uses_vertex_b ? 1 : 0;
             index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] != 0) {
                storage_buffers +=
                    Shader::NumDescriptors(programs[index].info.storage_buffers_descriptors);
            }
        }
        // The fallback binds its output buffer (and, for task draws, payload,
        // offsets and indirect arguments) into the same descriptor set.
        const size_t auxiliary_buffers{
            mesh_emulation ? (mesh_emulation->has_task ? 4U : 1U) : 0U};
        if (!FitsStorageBufferSetLimit(storage_buffers, auxiliary_buffers, set_limit)) {
            throw Shader::NotImplementedException(
                "Binding {} storage buffers ({} for mesh fallback) to a descriptor set limited to {}",
                storage_buffers + auxiliary_buffers, auxiliary_buffers, set_limit);
        }
    }
    // Warm-up only: a vertex program that reads its own position input makes SPIR-V with a
    // BuiltIn Position input, which a vertex shader may not have (VUID-Position-Position-04319).
    // RADV crashes compiling it (radv_nir_lower_vs_inputs), and a driver crash cannot be caught.
    // Generic scans of game files find such programs. The game's own pipelines are not affected.
    if (libraries_only && uses_vertex_b && programs[1].stage == Shader::Stage::VertexB &&
        programs[1].info.loads.AnyComponent(Shader::IR::Attribute::PositionX)) {
        if (warm_skipped != nullptr) {
            *warm_skipped = true;
        }
        return nullptr;
    }
    // Graphics pipeline libraries (EDEN_NX2_GPL). Left on the monolithic route: task and mesh
    // pipelines, transform feedback, a static rasterizer discard, and stages whose texture or
    // image counts do not fit the split rescaling bits.
    const bool use_libraries = [&] {
        if (t_occl_flag_build) {
            return false; // LICHII_OCCL_FLAG: a whole pipeline with the host flag program
        }
        if (!device.IsExtGraphicsPipelineLibrarySupported() || key.state.xfb_enabled != 0) {
            return false;
        }
        // A precompiled pipeline's preparation keeps its SPIR-V for a monolithic pipeline
        // (CreatePrecompiledGraphicsPipeline): its stages keep the single descriptor set.
        if (spirv_out != nullptr) {
            return false;
        }
        if (key.state.extended_dynamic_state_2 == 0 &&
            key.state.dynamic_state.rasterize_enable == 0) {
            return false;
        }
        size_t pre_textures{}, pre_images{}, fragment_textures{}, fragment_images{};
        for (size_t index = 1; index < Maxwell::MaxShaderProgram; ++index) {
            const bool is_emulated_stage =
                layer_source_program != nullptr &&
                index == static_cast<u32>(Maxwell::ShaderType::Geometry);
            if (key.unique_hashes[index] == 0 && !is_emulated_stage) {
                continue;
            }
            const Shader::IR::Program& program{programs[index]};
            if (program.stage == Shader::Stage::Task || program.stage == Shader::Stage::Mesh) {
                return false;
            }
            const bool fragment = index + 1 == Maxwell::MaxShaderProgram;
            (fragment ? fragment_textures : pre_textures) += program.info.texture_descriptors.size();
            (fragment ? fragment_images : pre_images) += program.info.image_descriptors.size();
        }
        return pre_textures <= GPL_FRAGMENT_TEXTURE_SCALING_BASE &&
               fragment_textures <= GPL_FRAGMENT_TEXTURE_SCALING_BASE &&
               pre_images <= GPL_FRAGMENT_IMAGE_SCALING_BASE &&
               fragment_images <= GPL_FRAGMENT_IMAGE_SCALING_BASE;
    }();
    if (libraries_only && !use_libraries) {
        return nullptr;
    }
    std::array<u128, Maxwell::MaxShaderStage> spirv_hashes{};

    const bool has_partial_found{
        !from_cache && !verify &&
        std::ranges::any_of(found, [](const auto& item) { return item != nullptr; })};
    u64 deferred_ir_bytes = 0;
    std::unique_ptr<QueuedIrBudget::Reservation> ir_reservation;
    if (owned_emit_pools && !from_cache && !has_partial_found) {
        deferred_ir_bytes = IrBytes(programs);
        ir_reservation = queued_ir.TryReserve(deferred_ir_bytes);
    }
    const bool defer_emission = ir_reservation != nullptr;
    std::array<const Shader::Info*, Maxwell::MaxShaderStage> infos{};
    std::array<std::vector<u32>, Maxwell::MaxShaderStage> stage_spirv;
    std::array<std::optional<Shader::RuntimeInfo>, Maxwell::MaxShaderStage> deferred_runtime_infos;
    std::array<std::vector<u32>, Maxwell::MaxShaderStage> reference_spirv;
    std::array<std::shared_ptr<const StageCache::Translation>, Maxwell::MaxShaderStage>
        deferred_translations;
    size_t partial_reused_stages{};

    const Shader::IR::Program* previous_stage{};
    Shader::Backend::Bindings binding;
    for (size_t index = uses_vertex_a && uses_vertex_b ? 1 : 0; index < Maxwell::MaxShaderProgram;
         ++index) {
        const bool is_emulated_stage = layer_source_program != nullptr &&
                                       index == static_cast<u32>(Maxwell::ShaderType::Geometry);
        if (key.unique_hashes[index] == 0 && !is_emulated_stage) {
            continue;
        }
        UNIMPLEMENTED_IF(index == 0);

        Shader::IR::Program& program{programs[index]};
        const size_t stage_index{index - 1};
        if (!VideoCommon::FitsGraphicsTextureBufferLimit(program.info)) {
            LOG_WARNING(Render_Vulkan,
                        "Skipping graphics pipeline {:016x}: stage {} exceeds {} texture and "
                        "image buffer bindings",
                        hash, stage_index, VideoCommon::NUM_TEXTURE_BUFFERS);
            return nullptr;
        }
        infos[stage_index] = &program.info;
        if (t_dropped_unmapped_pointer_word != nullptr &&
            program.info.binds_unmapped_pointer_word) {
            *t_dropped_unmapped_pointer_word = true;
            return nullptr;
        }
        if (from_cache) {
            const StageCache::Emitted& emitted{*reused[index]};
            binding = emitted.bindings_out;
            device.SaveShader(emitted.spirv);
            stage_spirv[stage_index] = emitted.spirv;
            previous_stage = &program;
            continue;
        }

        if (program.is_geometry_passthrough && previous_stage != nullptr &&
            !host_info.support_geometry_shader_passthrough) {
            // Emulated passthrough: only the previous stage's outputs can pass through. Copying all
            // 32 generics exceeds AMD's 128 output components, and amdvlk fail-fasts instead of
            // returning an error. The previous stage's legacy outputs are generics by now, so the
            // ones they were mapped to are kept.
            Shader::Maxwell::TrimGeometryPassthrough(program, previous_stage->info.stores);
        }
        auto runtime_info{MakeRuntimeInfo(programs, key, program, previous_stage, device)};
        if (!verify && found[index]) {
            if (auto cached = stage_cache.FindEmitted(*found[index], runtime_info, binding)) {
                program = cached->program;
                infos[stage_index] = &program.info;
                binding = cached->bindings_out;
                device.SaveShader(cached->spirv);
                stage_spirv[stage_index] = cached->spirv;
                ++partial_reused_stages;
                previous_stage = &program;
                continue;
            }
            // Cached translation had no emitted SPIR-V for this (runtime_info, binding): translate
            // this stage on demand so its IR can be emitted and recorded for future pipelines.
            recorders[index].emplace(*stage_envs[index]);
            program = translate_stage_direct(index);
            auto translation = std::make_shared<StageCache::Translation>();
            translation->signature = signatures[index];
            translation->reads = recorders[index]->TakeReads();
            translation->program = StageCache::Summary(program);
            recorded[index] = std::move(translation);
            infos[stage_index] = &program.info;
            if (t_dropped_unmapped_pointer_word != nullptr &&
                program.info.binds_unmapped_pointer_word) {
                *t_dropped_unmapped_pointer_word = true;
                return nullptr;
            }
            if (device.GetDriverID() != VK_DRIVER_ID_NVIDIA_PROPRIETARY &&
                Shader::Optimization::HasBrokenPattern(program)) {
                LOG_WARNING(Render_Vulkan, "0x{:016x}: Skipping shader with known issues",
                            key.unique_hashes[index]);
                return nullptr;
            }
        }
        if (mesh_emulation && (program.stage == Shader::Stage::Mesh ||
                               program.stage == Shader::Stage::Task)) {
            runtime_info.mesh_as_compute = true;
            runtime_info.mesh_output_binding = mesh_emulation->output_binding;
            if (mesh_emulation->has_task) {
                runtime_info.mesh_task_payload_binding = mesh_emulation->payload_binding;
                runtime_info.mesh_task_offsets_binding = mesh_emulation->offsets_binding;
                runtime_info.mesh_task_args_binding = mesh_emulation->args_binding;
                runtime_info.mesh_task_payload_stride = mesh_emulation->payload_stride;
            }
            if (program.stage == Shader::Stage::Mesh) {
                mesh_emulation->vertex_spirv = Shader::Backend::SPIRV::EmitMeshEmulationVertex(
                    profile, program.mesh, mesh_emulation->output_binding,
                    mesh_emulation->has_task ? mesh_emulation->args_binding : ~0U,
                    runtime_info.convert_depth_mode && !profile.support_native_ndc,
                    runtime_info.fixed_state_point_size.value_or(1.0f),
                    mesh_emulation->primitive_id_location, runtime_info.noperspective_outputs);
            }
        }
        if (mesh_emulation && program.stage == Shader::Stage::Fragment) {
            runtime_info.per_primitive_flat = true;
            runtime_info.primitive_id_location = mesh_emulation->primitive_id_location;
            runtime_info.mesh_primitive_id_base = mesh_emulation->primitive_id_base;
        }
        ConvertLegacyToGeneric(program, runtime_info);
        if (index == static_cast<size_t>(Maxwell::ShaderType::Geometry)) {
            PruneUnreadGeometryOutputs(
                program, programs[static_cast<size_t>(Maxwell::ShaderType::Pixel)], key,
                device.IsNvGeometryShaderPassthroughSupported());
        }
        // EDEN_NX2_MESH_EMULATION_DUMP=<dir>: write the emulation's vertex shader for spirv-val.
        // (Emitting the mesh program a second time here to dump its compute shader crashed the
        // build that followed, so only the vertex shader is written.)
        if (mesh_emulation && program.stage == Shader::Stage::Mesh) {
            if (const char* const dump{std::getenv("EDEN_NX2_MESH_EMULATION_DUMP")}) {
                const auto& code{mesh_emulation->vertex_spirv};
                std::ofstream file{fmt::format("{}/{:016x}.vert.spv", dump, hash),
                                   std::ios::binary};
                file.write(reinterpret_cast<const char*>(code.data()),
                           static_cast<std::streamsize>(code.size() * sizeof(u32)));
            }
        }
        PrepareStageBindings(binding, stage_index, use_libraries);
        if (defer_emission) {
            deferred_runtime_infos[stage_index] = runtime_info;
            deferred_translations[stage_index] = recorded[index];
            if (verify) {
                reference_spirv[stage_index] = EmitPipelineShader(
                    profile, runtime_info, program, binding, key.unique_hashes[index]);
            }
        } else {
            const auto begin = std::chrono::steady_clock::now();
            const Shader::Backend::Bindings bindings_in{binding};
            stage_spirv[stage_index] = EmitStageSpirv(
                device, profile, runtime_info, program, binding, key.unique_hashes[index],
                stage_index, {}, nullptr, use_libraries ? &spirv_hashes[stage_index] : nullptr);
            if (build_in_parallel) {
                AddRuntimeSpirvTime(0, begin);
            }
            if (recorded[index]) {
                stage_cache.Add(recorded[index],
                                std::make_shared<const StageCache::Emitted>(StageCache::Emitted{
                                    runtime_info, bindings_in, stage_spirv[stage_index],
                                    StageCache::Summary(program), binding}));
            }
        }
        if (reused[index]) {
            // Verifying: what the cache would have given against the fresh build
            const std::vector<u32>& code{defer_emission ? reference_spirv[stage_index]
                                                        : stage_spirv[stage_index]};
            if (code != reused[index]->spirv || binding != reused[index]->bindings_out ||
                !StageCache::SameSummary(program, reused[index]->program)) {
                stage_cache.CountVerifyMismatch(key.unique_hashes[index]);
            }
        }
        previous_stage = &program;
    }
    // LICHII_OCCL_FLAG: the flag variant's pixel stage is the host flag program (the guest
    // pixel program was translated for its infos, which the variant keeps). Never deferred:
    // FindOrMakeOcclFlag passes no emit pools.
    if (t_occl_flag_build && key.unique_hashes[5] != 0 && !defer_emission) {
        stage_spirv[Maxwell::MaxShaderStage - 1].assign(std::begin(VULKAN_OCCL_FLAG_FRAG_SPV),
                                                        std::end(VULKAN_OCCL_FLAG_FRAG_SPV));
    }
    // A precompiled pipeline's preparation keeps the SPIR-V it emitted (emitted here: it passes
    // no emit pools, so nothing is deferred).
    if (spirv_out && !defer_emission) {
        *spirv_out = stage_spirv;
    }
    if (from_cache) {
        stage_cache.CountReusedPipeline(static_cast<size_t>(
            std::ranges::count_if(reused, [](const auto& emitted) { return emitted != nullptr; })));
    } else if (partial_reused_stages > 0) {
        stage_cache.CountReusedStages(partial_reused_stages);
    }
    GraphicsPipeline::EmitStagesFunc emit_stages;
    if (defer_emission) {
        auto job = std::make_shared<DeferredStages>();
        job->reservation = std::move(ir_reservation);
        job->pools = std::move(owned_emit_pools);
        job->stage_pools = std::move(stage_pools);
        stage_pools.clear();
        job->programs = std::move(programs);
        job->runtime_infos = std::move(deferred_runtime_infos);
        job->reference_spirv = std::move(reference_spirv);
        job->translations = std::move(deferred_translations);
        for (size_t stage = 0; stage < infos.size(); ++stage) {
            if (infos[stage]) {
                infos[stage] = &job->programs[stage + 1].info;
            }
        }
        // With libraries the pipeline takes each stage's SPIR-V hash from the words returned.
        emit_stages = [this, job = std::move(job), hashes = key.unique_hashes,
                       use_libraries]() mutable {
            const auto begin = std::chrono::steady_clock::now();
            std::array<std::vector<u32>, Maxwell::MaxShaderStage> spirv;
            Shader::Backend::Bindings stage_binding;
            for (size_t stage = 0; stage < spirv.size(); ++stage) {
                if (job->runtime_infos[stage]) {
                    PrepareStageBindings(stage_binding, stage, use_libraries);
                    const Shader::Backend::Bindings bindings_in{stage_binding};
                    spirv[stage] =
                        EmitStageSpirv(device, profile, *job->runtime_infos[stage],
                                       job->programs[stage + 1], stage_binding, hashes[stage + 1],
                                       stage, job->reference_spirv[stage]);
                    if (job->translations[stage]) {
                        stage_cache.Add(job->translations[stage],
                                        std::make_shared<const StageCache::Emitted>(
                                            StageCache::Emitted{
                                                *job->runtime_infos[stage], bindings_in,
                                                spirv[stage],
                                                StageCache::Summary(job->programs[stage + 1]),
                                                stage_binding}));
                    }
                }
            }
            auto completed_pools = std::move(job->pools);
            auto completed_stages = std::move(job->stage_pools);
            job.reset();
            ReturnPools(std::move(completed_pools));
            for (std::shared_ptr<ShaderPools>& stage : completed_stages) {
                ReturnPools(std::move(stage));
            }
            AddRuntimeSpirvTime(1, begin);
            return spirv;
        };
    }
    GraphicsPipeline::LibraryParams library_params{
        .library_cache = use_libraries && !mesh_emulation ? &graphics_libraries : nullptr,
        .spirv_hashes = spirv_hashes,
        .libraries_only = libraries_only,
    };
    // A libraries_only build (warm-up) is built here, on the calling thread: no job, and not left
    // for Build() either, so Failed() is known when this returns.
    const PipelineBuildQueue build_queue =
        libraries_only ? PipelineBuildQueue{}
                       : BuildQueue(build_in_parallel, defer_emission ? deferred_ir_bytes : 0);
    static_assert(VideoCommon::EvictedPointerSlots::NumPrograms == Maxwell::MaxShaderProgram);
    VideoCommon::EvictedPointerSlots::Slots mapped_pointers;
    for (size_t index = 0, mapped_env = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (key.unique_hashes[index] != 0) {
            mapped_pointers[index] = envs[mapped_env++]->MappedStoragePointerKeys();
        }
    }
    if (t_occl_flag_build) {
        std::call_once(occl_flag_pipeline_cache_once, [this] {
            occl_flag_pipeline_cache = device.GetLogical().CreatePipelineCache({
                .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
                .pNext = nullptr,
                .flags = 0,
                .initialDataSize = 0,
                .pInitialData = nullptr,
            });
        });
    }
    auto pipeline = std::make_unique<GraphicsPipeline>(
        scheduler, buffer_cache, texture_cache,
        t_occl_flag_build ? occl_flag_pipeline_cache : vulkan_pipeline_cache,
        t_occl_flag_build ? nullptr : pipeline_binaries.get(),
        libraries_only ? nullptr : &shader_notify, device, descriptor_pool,
        guest_descriptor_queue, descriptor_buffer_ring, build_queue,
        fragment_library_workers.get(), statistics, render_pass_cache, key,
        std::move(stage_spirv), infos, std::move(emit_stages), std::move(mesh_emulation),
        library_params);
    pipeline->SetSourceWords(source_words);
    pipeline->SetMappedPointers(std::move(mapped_pointers));
    return pipeline;

} catch (const VideoCommon::MissingRecordedValue& exception) {
    // A cache record's missing value, not a program to dump. An incomplete record is removed by
    // the load (TranslateCachedGraphics); one made where translation reads other values stays
    // for that host and fails again at each boot here, so it is reported.
    if (exception.ConclusiveFor(host_info.EnvironmentReadProperties())) {
        LOG_DEBUG(Render_Vulkan, "Pipeline record {:016x}: {}", key.Hash(), exception.what());
    } else {
        LOG_WARNING(Render_Vulkan,
                    "Pipeline record {:016x}, made where translation reads other values, lacks "
                    "one this host reads ({}); kept, and translated when the game draws it",
                    key.Hash(), exception.what());
    }
    return nullptr;
} catch (const Shader::Exception& exception) {
    if (retryable_failure != nullptr) {
        *retryable_failure = true;
        return nullptr;
    }
    auto hash = key.Hash();
    size_t env_index{0};
    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (key.unique_hashes[index] == 0) {
            continue;
        }
        Shader::Environment& env{*envs[env_index]};
        ++env_index;

        const u32 cfg_offset{static_cast<u32>(env.StartAddress() + sizeof(Shader::ProgramHeader))};
        try {
            // Walks the program for the dump; the one that failed may fail here again, and an
            // exception leaving this handler would end the process.
            Shader::Maxwell::Flow::CFG cfg(env, pools.flow_block, cfg_offset, index == 0);
        } catch (const Shader::Exception&) {
        }
        env.Dump(hash, key.unique_hashes[index]);
    }
    LOG_ERROR(Render_Vulkan, "{}", exception.what());
    return nullptr;
    }
}


bool PipelineCache::TranslateGraphicsStages(ShaderPools& pools, const GraphicsPipelineCacheKey& key,
                                            std::span<Shader::Environment* const> envs,
                                            GraphicsStages& out, bool reference_spirv,
                                            ParallelTranslation* parallel,
                                            std::vector<std::shared_ptr<ShaderPools>>* stage_pools) {
    auto hash = key.Hash();
    std::vector<VideoCommon::StageTranslation> translations;
    std::array<VideoCommon::StageTranslation*, Maxwell::MaxShaderProgram> translated{};
    if (parallel && stage_pools) {
        translations.reserve(envs.size());
        size_t stage_env{};
        for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] == 0) {
                continue;
            }
            Shader::Environment& env{*envs[stage_env++]};
            if (index == static_cast<size_t>(Maxwell::ShaderType::Geometry) &&
                !device.IsGeometryShaderSupported() && env.IsNativeProgram()) {
                continue; // The pipeline is skipped below before this stage is needed
            }
            translations.push_back({
                .env = &env,
                .pools = stage_pools->emplace_back(TakeSparePools()).get(),
                .cfg_offset = static_cast<u32>(env.StartAddress() + sizeof(Shader::ProgramHeader)),
                .exits_to_dispatcher = index == 0,
            });
            translated[index] = &translations.back();
        }
        const auto begin = std::chrono::steady_clock::now();
        VideoCommon::TranslateStages(*shader_jobs, translations, host_info);
        parallel->wait += std::chrono::steady_clock::now() - begin;
        for (const VideoCommon::StageTranslation& translation : translations) {
            parallel->stages += translation.time;
        }
        parallel->count = translations.size();
    }
    size_t env_index{0};
    auto& programs{out.programs};
    const bool uses_vertex_a{key.unique_hashes[0] != 0};
    const bool uses_vertex_b{key.unique_hashes[1] != 0};

    // Layer passthrough generation for devices without VK_EXT_shader_viewport_index_layer
    Shader::IR::Program* layer_source_program{};
    bool mesh_unsupported{};

    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        const bool is_emulated_stage = layer_source_program != nullptr &&
                                       index == static_cast<u32>(Maxwell::ShaderType::Geometry);
        if (key.unique_hashes[index] == 0 && is_emulated_stage) {
            auto topology = MaxwellToOutputTopology(key.state.topology);
            programs[index] = GenerateGeometryPassthrough(pools.inst, pools.block, host_info,
                                                          *layer_source_program, topology);
            continue;
        }
        if (key.unique_hashes[index] == 0) {
            continue;
        }
        Shader::Environment& env{*envs[env_index]};
        ++env_index;
        if (index == static_cast<size_t>(Maxwell::ShaderType::Geometry) &&
            !device.IsGeometryShaderSupported() && env.IsNativeProgram()) {
            // A native (Switch 2) geometry program on a device without geometry shaders: the
            // pipeline cannot run it, so its draws are skipped.
            static std::atomic<bool> logged{};
            if (!logged.exchange(true)) {
                LOG_WARNING(Render_Vulkan, "Skipping native geometry shader pipelines: the device has no geometry shaders");
            }
            return false;
        }
        // Without VK_EXT_mesh_shader the driver cannot build a task/mesh pipeline; the draw is
        // skipped (see the pipeline check in the rasterizer). The stages are still translated
        // so the skipped pipeline's needs can be reported below.
        if ((env.ShaderStage() == Shader::Stage::Task ||
             env.ShaderStage() == Shader::Stage::Mesh) &&
            !device.IsExtMeshShaderSupported()) {
            static std::atomic<bool> logged{};
            if (!logged.exchange(true, std::memory_order_relaxed)) {
                LOG_WARNING(Render_Vulkan,
                            "{} has no VK_EXT_mesh_shader: pipelines with task/mesh shaders are "
                            "skipped, so the geometry they draw (such as foliage and props) will "
                            "be missing",
                            device.GetModelName());
            }
            mesh_unsupported = true;
        }

        const auto translate = [&] {
            if (translated[index]) {
                return translated[index]->Take();
            }
            const u32 cfg_offset{
                static_cast<u32>(env.StartAddress() + sizeof(Shader::ProgramHeader))};
            Shader::Maxwell::Flow::CFG cfg(env, pools.flow_block, cfg_offset, index == 0);
            return TranslateProgram(pools.inst, pools.block, env, cfg, host_info);
        };
        if (!uses_vertex_a || index != 1) {
            // Normal path
            programs[index] = translate();
        } else {
            // VertexB path when VertexA is present.
            auto& program_va{programs[0]};
            auto program_vb{translate()};
            programs[index] = MergeDualVertexPrograms(program_va, program_vb, env, host_info);
            // Each half fit its texture arrays to the stage limits on its own; joined, they are
            // one stage.
            Shader::Optimization::LimitSampledTextureArrays(programs[index], host_info);
        }

        // Canonical native keys keep the attribute types the header's input map lists. A program
        // that loads another one would read it as disabled: this pipeline is dropped and the
        // program's keys keep every attribute type from now on.
        if (index == 1 && key.state.dynamic_vertex_input && env.IsNativeProgram() &&
            env.ShaderStage() == Shader::Stage::VertexB) {
            u32 loads = 0;
            for (u32 attribute = 0; attribute < 32; ++attribute) {
                if (programs[index].info.loads.Generic(attribute)) {
                    loads |= 1U << attribute;
                }
            }
            const u32 listed = VideoCommon::GenericReadMask(env.SPH());
            if ((loads & ~listed) != 0 && !IsUnmaskedVertexProgram(key.unique_hashes[1])) {
                {
                    std::scoped_lock lock{unmasked_mutex};
                    unmasked_vertex_programs.insert(key.unique_hashes[1]);
                    any_unmasked_vertex_program.store(true, std::memory_order_release);
                    unmasked_generation.fetch_add(1, std::memory_order_acq_rel);
                }
                LOG_ERROR(Render_Vulkan,
                          "Vertex program {:016x} loads attributes {:#010x} its header does not "
                          "list ({:#010x}); its pipelines now keep every attribute type",
                          key.unique_hashes[1], loads, listed);
                return false;
            }
        }

        if (device.GetDriverID() != VK_DRIVER_ID_NVIDIA_PROPRIETARY && Shader::Optimization::HasBrokenPattern(programs[index])) {
            LOG_WARNING(Render_Vulkan, "0x{:016x}: Skipping shader with known issues", key.unique_hashes[index]);
            return false;
        }

        if (device.GetDriverID() != VK_DRIVER_ID_NVIDIA_PROPRIETARY && Shader::Optimization::HasBrokenPattern(programs[index])) {
            LOG_WARNING(Render_Vulkan, "0x{:016x}: Skipping shader with known issues", key.unique_hashes[index]);
            return false;
        }

        if (Settings::values.dump_guest_shaders) {
            env.Dump(hash, key.unique_hashes[index]);
        }

        if (programs[index].info.requires_layer_emulation) {
            layer_source_program = &programs[index];
        }
    }
    {
        // Fit the set before mesh fallback chooses its auxiliary buffer bindings: cutting arrays
        // can merge descriptors, so both their element counts and their binding counts can change.
        std::array<Shader::IR::Program*, Maxwell::MaxShaderProgram> stages{};
        size_t num_stages{};
        for (size_t index = uses_vertex_a && uses_vertex_b ? 1 : 0;
             index < Maxwell::MaxShaderProgram; ++index) {
            const bool is_emulated_stage = layer_source_program != nullptr &&
                                           index == static_cast<u32>(Maxwell::ShaderType::Geometry);
            if (key.unique_hashes[index] != 0 || is_emulated_stage) {
                stages[num_stages++] = &programs[index];
            }
        }
        Shader::Optimization::LimitPipelineSampledTextureArrays(
            std::span{stages.data(), num_stages}, host_info);
    }
    // Mesh emulation without VK_EXT_mesh_shader (prototype): a mesh program, after an optional
    // task program, drawing triangles without per-primitive outputs, before a pixel program only.
    auto& mesh_emulation{out.mesh_emulation};
    size_t mesh_index{};
    if (mesh_unsupported) {
        ReportUnsupportedMeshPipeline(key, programs);
        const bool has_task{key.unique_hashes[1] != 0 &&
                            programs[1].stage == Shader::Stage::Task};
        for (size_t index = 1; index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] != 0 && programs[index].stage == Shader::Stage::Mesh) {
                mesh_index = index;
                break;
            }
        }
        bool eligible{mesh_index != 0 && (mesh_index == 1 || has_task) &&
                      layer_source_program == nullptr};
        const Shader::IR::Program& mesh{programs[mesh_index]};
        // Points (0), lines (1) and triangles (4).
        const u32 topology{mesh.mesh.topology};
        eligible = eligible && (topology == 0 || topology == 1 || topology == 4) &&
                   mesh.mesh.primitive_lines.empty() &&
                   !mesh.mesh.vertex_lines.empty() && mesh.mesh.max_vertices != 0 &&
                   mesh.mesh.max_primitives != 0;
        for (size_t index = 1; index < Maxwell::MaxShaderProgram && eligible; ++index) {
            const bool emulated{index == mesh_index || (has_task && index == 1)};
            eligible = emulated || key.unique_hashes[index] == 0 ||
                       programs[index].stage == Shader::Stage::Fragment;
        }
        if (!eligible) {
            return false;
        }
        // Task and mesh share the compute stage, including the fallback's storage buffers.
        // Shrink their arrays before counting resources and assigning auxiliary bindings.
        std::array<Shader::IR::Program*, 2> compute_programs{&programs[mesh_index], &programs[1]};
        Shader::Optimization::LimitSharedStageSampledTextureArrays(
            std::span{compute_programs.data(), has_task ? size_t{2} : size_t{1}}, host_info,
            has_task ? 4U : 1U);
        // Descriptor arrays occupy one binding, just as in DefineTextures and the layout builder.
        u32 output_binding{};
        u32 compute_storage_buffers{has_task ? 4U : 1U};
        u32 compute_sampled_images{};
        u32 compute_samplers{};
        u32 compute_resources{compute_storage_buffers};
        for (size_t index = 1; index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] == 0) {
                continue;
            }
            const Shader::Info& info{programs[index].info};
            const bool emulated{index == mesh_index || (has_task && index == 1)};
            const auto add = [&](const auto& descriptors, u32* category) {
                const u32 count{Shader::NumDescriptors(descriptors)};
                output_binding += static_cast<u32>(descriptors.size());
                if (emulated) {
                    compute_resources += count;
                    if (category) {
                        *category += count;
                    }
                }
            };
            add(info.constant_buffer_descriptors, nullptr);
            add(info.storage_buffers_descriptors, &compute_storage_buffers);
            add(info.texture_buffer_descriptors, &compute_sampled_images);
            add(info.image_buffer_descriptors, nullptr);
            add(info.texture_descriptors, &compute_sampled_images);
            add(info.image_descriptors, nullptr);
            if (emulated) {
                compute_samplers += Shader::NumDescriptors(info.texture_descriptors);
            }
        }
        if (compute_storage_buffers > device.GetMaxPerStageDescriptorStorageBuffers() ||
            compute_sampled_images > host_info.max_per_stage_descriptor_sampled_images ||
            compute_samplers > host_info.max_per_stage_descriptor_samplers ||
            compute_resources > host_info.max_per_stage_resources) {
            LOG_WARNING(
                Render_Vulkan,
                "Mesh emulation skipped: {} storage buffers, {} sampled images, {} samplers "
                "and {} resources exceed the compute stage limits",
                compute_storage_buffers, compute_sampled_images, compute_samplers,
                compute_resources);
            return false;
        }
        mesh_emulation.emplace();
        mesh_emulation->output_binding = output_binding;
        if (has_task) {
            // After the output: the task payload, offset and argument buffers.
            mesh_emulation->has_task = true;
            mesh_emulation->mesh_stage = static_cast<u32>(mesh_index - 1);
            mesh_emulation->payload_stride = (std::max)(programs[1].mesh.payload_words, 2U);
            mesh_emulation->payload_binding = output_binding + 1;
            mesh_emulation->offsets_binding = output_binding + 2;
            mesh_emulation->args_binding = output_binding + 3;
            mesh_emulation->distribution_spirv =
                Shader::Backend::SPIRV::EmitMeshEmulationDistribution(profile);
        }
        mesh_emulation->block_words = Shader::Backend::SPIRV::MeshEmulationBlockWords(mesh.mesh);
        mesh_emulation->max_primitives = mesh.mesh.max_primitives;
        mesh_emulation->primitive_vertices = mesh.mesh.PrimitiveVertices();
        mesh_emulation->max_vertices = mesh.mesh.max_vertices;
        mesh_emulation->vertex_lines = static_cast<u32>(mesh.mesh.vertex_lines.size());
        for (u32 line = 0; line < mesh.mesh.vertex_lines.size(); ++line) {
            const u32 attribute{mesh.mesh.vertex_lines[line]};
            const u32 position_x{static_cast<u32>(Shader::IR::Attribute::PositionX)};
            if (attribute >= position_x && attribute < position_x + 4) {
                mesh_emulation->position_lines[attribute - position_x] = line;
            }
        }
        static std::atomic<u32> emulated{};
        if (const u32 count{++emulated}; count <= 64) {
            // The input region addresses the mesh program reads (0 is its workgroup index).
            std::string reads;
            for (const Shader::IR::Block* block : mesh.blocks) {
                for (const Shader::IR::Inst& inst : block->Instructions()) {
                    if (inst.GetOpcode() != Shader::IR::Opcode::IsbeRead) {
                        continue;
                    }
                    const Shader::IR::Value address{inst.Arg(0)};
                    reads += address.IsImmediate() ? fmt::format(" {:#x}", address.U32())
                                                   : std::string{" dynamic"};
                }
            }
            LOG_INFO(Render_Vulkan,
                     "Mesh emulation #{}: pipeline {:016x}, {} vertices x {} lines, {} triangles "
                     "per workgroup, output binding {}, task {} (payload {} words), input "
                     "reads:{}",
                     count, hash, mesh.mesh.max_vertices, mesh.mesh.vertex_lines.size(),
                     mesh.mesh.max_primitives, output_binding, has_task,
                     mesh_emulation->payload_stride, reads.empty() ? " none" : reads);
        }
    }
    // A tessellation pipeline the driver would refuse is skipped like a missing mesh pipeline:
    // the draw is dropped (see the pipeline check in the rasterizer) instead of failing the build.
    {
        const Shader::IR::Program* control{};
        const Shader::IR::Program* evaluation{};
        for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] == 0) {
                continue;
            }
            if (programs[index].stage == Shader::Stage::TessellationControl) {
                control = &programs[index];
            } else if (programs[index].stage == Shader::Stage::TessellationEval) {
                evaluation = &programs[index];
            }
        }
        if (control != nullptr || evaluation != nullptr) {
            const u32 max_patch_size = device.GetMaxTessellationPatchSize();
            const char* reason = nullptr;
            if (!device.IsTessellationSupported()) {
                reason = "the device has no tessellation shaders";
            } else if (control == nullptr || evaluation == nullptr) {
                reason = "it has only one of the control and evaluation stages";
            } else if (control->invocations == 0 || control->invocations > max_patch_size) {
                reason = "the control shader's output vertex count is out of range";
            }
            if (reason != nullptr) {
                LOG_WARNING(Render_Vulkan,
                            "Skipping tessellation pipeline: {} (tcs={} tes={}, tcs output "
                            "vertices {}, patch control points {}, device max patch size {})",
                            reason, control != nullptr, evaluation != nullptr,
                            control != nullptr ? control->invocations : 0,
                            key.state.patch_control_points_minus_one.Value() + 1, max_patch_size);
                return false;
            }
        }
    }
    // Each stage stays within the limit on its own; together they share one descriptor set.
    if (const u32 set_limit = host_info.max_descriptor_set_storage_buffers; set_limit != 0) {
        size_t storage_buffers{};
        for (size_t index = uses_vertex_a && uses_vertex_b ? 1 : 0;
             index < Maxwell::MaxShaderProgram; ++index) {
            if (key.unique_hashes[index] != 0) {
                storage_buffers +=
                    Shader::NumDescriptors(programs[index].info.storage_buffers_descriptors);
            }
        }
        // The fallback binds its output buffer (and, for task draws, payload,
        // offsets and indirect arguments) into the same descriptor set.
        const size_t auxiliary_buffers{
            mesh_emulation ? (mesh_emulation->has_task ? 4U : 1U) : 0U};
        if (!FitsStorageBufferSetLimit(storage_buffers, auxiliary_buffers, set_limit)) {
            throw Shader::NotImplementedException(
                "Binding {} storage buffers ({} for mesh fallback) to a descriptor set limited to {}",
                storage_buffers + auxiliary_buffers, auxiliary_buffers, set_limit);
        }
    }

    const Shader::IR::Program* previous_stage{};
    Shader::Backend::Bindings binding;
    for (size_t index = uses_vertex_a && uses_vertex_b ? 1 : 0; index < Maxwell::MaxShaderProgram;
         ++index) {
        const bool is_emulated_stage = layer_source_program != nullptr &&
                                       index == static_cast<u32>(Maxwell::ShaderType::Geometry);
        if (key.unique_hashes[index] == 0 && !is_emulated_stage) {
            continue;
        }
        UNIMPLEMENTED_IF(index == 0);

        Shader::IR::Program& program{programs[index]};
        const size_t stage_index{index - 1};
        if (t_dropped_unmapped_pointer_word != nullptr &&
            program.info.binds_unmapped_pointer_word) {
            *t_dropped_unmapped_pointer_word = true;
            return false;
        }

        if (program.is_geometry_passthrough && previous_stage != nullptr &&
            !host_info.support_geometry_shader_passthrough) {
            // Emulated passthrough: only the previous stage's outputs can pass through. Copying all
            // 32 generics exceeds AMD's 128 output components, and amdvlk fail-fasts instead of
            // returning an error. The previous stage's legacy outputs are generics by now, so the
            // ones they were mapped to are kept.
            Shader::Maxwell::TrimGeometryPassthrough(program, previous_stage->info.stores);
        }
        auto runtime_info{MakeRuntimeInfo(programs, key, program, previous_stage, device)};
        if (mesh_emulation && (program.stage == Shader::Stage::Mesh ||
                               program.stage == Shader::Stage::Task)) {
            runtime_info.mesh_as_compute = true;
            runtime_info.mesh_output_binding = mesh_emulation->output_binding;
            if (mesh_emulation->has_task) {
                runtime_info.mesh_task_payload_binding = mesh_emulation->payload_binding;
                runtime_info.mesh_task_offsets_binding = mesh_emulation->offsets_binding;
                runtime_info.mesh_task_args_binding = mesh_emulation->args_binding;
                runtime_info.mesh_task_payload_stride = mesh_emulation->payload_stride;
            }
            if (program.stage == Shader::Stage::Mesh) {
                mesh_emulation->vertex_spirv = Shader::Backend::SPIRV::EmitMeshEmulationVertex(
                    profile, program.mesh, mesh_emulation->output_binding,
                    mesh_emulation->has_task ? mesh_emulation->args_binding : ~0U,
                    runtime_info.convert_depth_mode && !profile.support_native_ndc,
                    runtime_info.fixed_state_point_size.value_or(1.0f));
            }
        }
        ConvertLegacyToGeneric(program, runtime_info);
        if (index == static_cast<size_t>(Maxwell::ShaderType::Geometry)) {
            PruneUnreadGeometryOutputs(
                program, programs[static_cast<size_t>(Maxwell::ShaderType::Pixel)], key,
                device.IsNvGeometryShaderPassthroughSupported());
        }
        // EDEN_NX2_MESH_EMULATION_DUMP=<dir>: write the emulation's vertex shader for spirv-val.
        // (Emitting the mesh program a second time here to dump its compute shader crashed the
        // build that followed, so only the vertex shader is written.)
        if (mesh_emulation && program.stage == Shader::Stage::Mesh) {
            if (const char* const dump{std::getenv("EDEN_NX2_MESH_EMULATION_DUMP")}) {
                const auto& code{mesh_emulation->vertex_spirv};
                std::ofstream file{fmt::format("{}/{:016x}.vert.spv", dump, hash),
                                   std::ios::binary};
                file.write(reinterpret_cast<const char*>(code.data()),
                           static_cast<std::streamsize>(code.size() * sizeof(u32)));
            }
        }
        out.runtime_infos[stage_index] = runtime_info;
        if (reference_spirv && VideoCommon::Nx2Perf::Verify()) {
            out.reference_spirv[stage_index] = EmitSPIRV(profile, runtime_info, program, binding);
        }
        previous_stage = &program;
    }
    return true;
}

namespace {
std::string FormatGraphicsPipelineShaders(const GraphicsPipelineCacheKey& key) {
    std::string shaders = fmt::format("pipeline={:016x}", key.Hash());
    for (size_t stage = 0; stage < key.unique_hashes.size(); ++stage) {
        if (key.unique_hashes[stage] != 0) {
            shaders += fmt::format(" s{}:{:016x}", stage, key.unique_hashes[stage]);
        }
    }
    return shaders;
}

constexpr std::array RuntimeBuildNames{
    "recorded but not built at boot",  "new",
    "translated again after eviction", "compute",
    "rebuilt from kept SPIR-V",        "draws took a prebuild entry still queued or building",
};
/// The classes before it are translated on the GPU thread
constexpr size_t TranslatedBuilds = static_cast<size_t>(RuntimeBuild::Kept);

struct RuntimeBuildCounts {
    std::array<u32, RuntimeBuildNames.size()> count{};
    std::array<std::chrono::steady_clock::duration, RuntimeBuildNames.size()> time{};
};

struct {
    std::mutex mutex;
    RuntimeBuildCounts window;
    RuntimeBuildCounts session;
    std::chrono::nanoseconds translation_wait{};
    std::chrono::nanoseconds stage_translation{};
    std::chrono::steady_clock::time_point window_begin = std::chrono::steady_clock::now();
    u32 logged{};
    u32 slow{}; ///< Over 100 ms this session
    std::chrono::steady_clock::duration longest{};
} runtime_builds;

double Ms(std::chrono::steady_clock::duration duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
}

std::string FormatRuntimeBuilds(const RuntimeBuildCounts& counts) {
    std::string text;
    for (size_t index = 0; index < RuntimeBuildNames.size(); ++index) {
        text += fmt::format("{}{} {} ({:.1f} ms)", index == 0 ? "" : ", ", counts.count[index],
                            RuntimeBuildNames[index], Ms(counts.time[index]));
    }
    return text;
}

// What draws and dispatches waited for on the GPU thread at run time: shader translation and the
// SPIR-V unless a worker emits it (the driver compile is on workers), a rebuild from kept SPIR-V,
// and a prebuild entry still queued (built here) or building. The first 400 translations over 2 ms
// and every one over 100 ms are logged, and the totals by class every 10 s and for the session, to
// tell what still builds mid-game and why.
void ReportRuntimePipeline(RuntimeBuild kind, std::chrono::steady_clock::duration elapsed,
                           std::string_view shaders, std::chrono::nanoseconds translation_wait,
                           std::chrono::nanoseconds stage_translation) try {
    auto& builds = runtime_builds;
    std::scoped_lock lock{builds.mutex};
    const size_t index = static_cast<size_t>(kind);
    for (RuntimeBuildCounts* const counts : {&builds.window, &builds.session}) {
        ++counts->count[index];
        counts->time[index] += elapsed;
    }
    builds.slow += elapsed > std::chrono::milliseconds{100} ? 1 : 0;
    builds.longest = std::max(builds.longest, elapsed);
    builds.translation_wait += translation_wait;
    builds.stage_translation += stage_translation;
    // Slow builds are always logged with their shaders, to find the programs that are slow to
    // translate.
    if (!shaders.empty() && (elapsed > std::chrono::milliseconds{100} ||
                             (elapsed > std::chrono::milliseconds{2} && builds.logged < 400))) {
        ++builds.logged;
        LOG_INFO(Render_Vulkan, "{} pipeline built on the GPU thread in {:.1f} ms: {}",
                 kind == RuntimeBuild::Compute ? "Compute" : "Graphics", Ms(elapsed), shaders);
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - builds.window_begin <= std::chrono::seconds{10}) {
        return;
    }
    u32 count = 0;
    std::chrono::steady_clock::duration total{};
    for (size_t translated = 0; translated < TranslatedBuilds; ++translated) {
        count += builds.window.count[translated];
        total += builds.window.time[translated];
    }
    const auto take = [](auto& counter) {
        return std::chrono::nanoseconds{counter.exchange(0, std::memory_order::relaxed)};
    };
    // Shader cache v2: the GPU thread's wait for graphics stages translated at once on
    // workers, the translation time they took together, and compute SPIR-V on workers
    const std::string v2 = fmt::format(
        ", {:.1f} ms on the GPU thread waiting for {:.1f} ms of graphics "
        "stage translation on workers, {:.1f} ms compute SPIR-V on workers",
        Ms(builds.translation_wait), Ms(builds.stage_translation), Ms(take(runtime_spirv_ns[2])));
    LOG_INFO(Render_Vulkan,
             "Runtime pipelines in the last 10 s: {} built, {:.1f} ms on the GPU thread "
             "({:.1f} ms of it graphics SPIR-V), {:.1f} ms graphics SPIR-V on workers, "
             "{:.1f} ms of draws held for unbuilt pipelines{}; by class: {}",
             count, Ms(total), Ms(take(runtime_spirv_ns[0])), Ms(take(runtime_spirv_ns[1])),
             Ms(GraphicsPipeline::TakeHoldTime()), v2, FormatRuntimeBuilds(builds.window));
    std::string reasons;
    {
        std::scoped_lock reasons_lock{precompiled_reasons_mutex};
        for (const auto& [reason, n] : precompiled_reasons) {
            reasons += fmt::format(", {} {}", n, reason);
        }
        precompiled_reasons.clear();
    }
    LOG_INFO(Render_Vulkan,
             "Precompiled pipelines in the last 10 s: {} created from kept infos ({:.1f} ms on "
             "the GPU thread), {} built from kept SPIR-V, {} translated on workers from their "
             "recorded environments, {} failed and replaced{}",
             precompiled_created.exchange(0, std::memory_order::relaxed),
             Ms(std::chrono::nanoseconds{
                 precompiled_gpu_ns.exchange(0, std::memory_order::relaxed)}),
             precompiled_from_spirv.exchange(0, std::memory_order::relaxed),
             precompiled_drawn.exchange(0, std::memory_order::relaxed),
             precompiled_failed.exchange(0, std::memory_order::relaxed), reasons);
    if (PrecompiledAudit()) {
        LOG_INFO(Render_Vulkan,
                 "Precompiled audit in the last 10 s: {} pipelines translated from the game's "
                 "state gave the kept SPIR-V and infos, {} differed",
                 audit_same.exchange(0, std::memory_order::relaxed),
                 audit_differ.exchange(0, std::memory_order::relaxed));
    }
    if (HeavySkipWords() != 0) {
        LOG_INFO(Render_Vulkan,
                 "Nx2Perf heavy_skip in the last 10 s: {} draw lookups skipped for {} heavy "
                 "pipelines; held instead: {} (writes storage), {} (target not cleared this "
                 "frame), {} (new small target)",
                 heavy_skip_counters.draws, heavy_skip_counters.pipelines,
                 heavy_skip_counters.held_storage, heavy_skip_counters.held_not_cleared,
                 heavy_skip_counters.held_new_target);
        heavy_skip_counters = {};
    }
    builds.window = {};
    builds.translation_wait = {};
    builds.stage_translation = {};
    builds.window_begin = now;
} catch (const std::bad_alloc&) {
}

void LogRuntimePipelineTotals() {
    auto& builds = runtime_builds;
    std::scoped_lock lock{builds.mutex};
    u32 count = 0;
    std::chrono::steady_clock::duration total{};
    for (size_t index = 0; index < RuntimeBuildNames.size(); ++index) {
        count += builds.session.count[index];
        total += builds.session.time[index];
    }
    if (count != 0) {
        LOG_INFO(Render_Vulkan,
                 "Runtime pipelines this session: {} on the GPU thread for {:.1f} ms, {} over "
                 "100 ms, the longest {:.1f} ms; by class: {}",
                 count, Ms(total), builds.slow, Ms(builds.longest),
                 FormatRuntimeBuilds(builds.session));
    }
    builds.window = {};
    builds.session = {};
    builds.translation_wait = {};
    builds.stage_translation = {};
    builds.window_begin = std::chrono::steady_clock::now();
    builds.logged = 0;
    builds.slow = 0;
    builds.longest = {};
}
} // Anonymous namespace

void PipelineCache::WarnKeptPointer(size_t program, u64 slot) const {
    if ((slot >> 63) != 0) {
        return;
    }
    const u32 index = static_cast<u32>(slot >> 32);
    const u32 offset = static_cast<u32>(slot);
    const size_t stage = program == 0 ? 0 : program - 1;
    const auto& cbufs = maxwell3d->state.shader_stages[stage].const_buffers;
    GPUVAddr value = 0;
    const char* reason = nullptr;
    if (index >= cbufs.size() || !cbufs[index].enabled ||
        offset + sizeof(u64) > cbufs[index].size ||
        !gpu_memory->IsFullyMappedRange(cbufs[index].address + offset, sizeof(u64))) {
        reason = "constant buffer not bound";
    } else {
        value = gpu_memory->Read<u64>(cbufs[index].address + offset);
        if (value == 0) {
            reason = "null";
        } else if (!gpu_memory->IsWithinGPUAddressRange(value)) {
            reason = "outside the GPU address range";
        } else if (!gpu_memory->IsFullyMappedRange(value, 1)) {
            reason = "unmapped";
        }
    }
    if (!reason) {
        return;
    }
    static std::atomic<u64> kept{};
    const u64 count = kept.fetch_add(1, std::memory_order_relaxed) + 1;
    if (count <= 32 || count % 1000 == 0) {
        LOG_WARNING(Render_Vulkan,
                    "Graphics pipeline {:016x} translated again after eviction: s{}:c{}[{:#x}] "
                    "holds {:#x} ({}), kept as the storage buffer pointer it was ({} so far)",
                    graphics_key.Hash(), program, index, offset, value, reason, count);
    }
}

void PipelineCache::ApplyKeepPointers(
    GraphicsEnvironments& environments, const GraphicsPipelineCacheKey& key,
    const VideoCommon::EvictedPointerSlots::Slots* keep_pointers) const {
    if (!keep_pointers) {
        return;
    }
    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (key.unique_hashes[index] == 0) {
            continue;
        }
        environments.envs[index].KeepStoragePointers((*keep_pointers)[index]);
        for (const u64 slot : (*keep_pointers)[index]) {
            WarnKeptPointer(index, slot);
        }
    }
}

bool PipelineCache::TryFlushTexturePoolForWorkers(
    GraphicsEnvironments& environments, const GraphicsPipelineCacheKey& key,
    std::shared_ptr<const std::vector<u8>>* tex_pool_snapshot) const {
    static_assert(sizeof(Tegra::Texture::TICEntry) == VideoCommon::TextureDescriptorBytes);
    const auto& tex_header = maxwell3d->regs.tex_header;
    const u64 pool_bytes = VideoCommon::TexturePoolBytes(tex_header.limit);
    const std::optional<u64> pool_last =
        VideoCommon::TexturePoolLastAddress(tex_header.Address(), tex_header.limit);
    if (!VideoCommon::CanFlushTexturePool(tex_header.limit) || !pool_last ||
        !gpu_memory->IsWithinGPUAddressRange(*pool_last)) {
        if (!VideoCommon::CanFlushTexturePool(tex_header.limit)) {
            static std::atomic<bool> logged{};
            if (!logged.exchange(true, std::memory_order_relaxed)) {
                LOG_INFO(Render_Vulkan,
                         "Texture descriptor pool of {} bytes: pipelines that use it translate "
                         "on the GPU thread",
                         pool_bytes);
            }
        }
        return false;
    }
    gpu_memory->FlushRegion(tex_header.Address(), pool_bytes);
    if (tex_pool_snapshot != nullptr) {
        auto snapshot = std::make_shared<std::vector<u8>>(pool_bytes);
        gpu_memory->ReadBlockUnsafe(tex_header.Address(), snapshot->data(), pool_bytes);
        *tex_pool_snapshot = std::move(snapshot);
    }
    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (key.unique_hashes[index] != 0) {
            environments.envs[index].SetTexturePoolFlushed();
        }
    }
    return true;
}

void PipelineCache::FinalizeGraphicsSerialization(const GraphicsPipelineCacheKey& key,
                                                  const GraphicsPipeline* pipeline,
                                                  GraphicsEnvironments& environments) {
    if (!pipeline || pipeline_cache_filename.empty()) {
        return;
    }
    const bool incomplete_record = [&] {
        std::scoped_lock lock{incomplete_prebuilds_mutex};
        return incomplete_prebuilds.erase(key.Hash()) != 0;
    }();
    if (disk_pipelines.contains(key.Hash()) && !incomplete_record) {
        // In the disk cache already, only not built at boot.
        QueueVulkanPipelineCacheFlush();
        return;
    }
    disk_pipelines.insert(key.Hash());
    if (!serialization_stop.stop_requested()) {
        serialization_thread.QueueWork([this, key, envs = std::move(environments.envs)] {
            boost::container::static_vector<const GenericEnvironment*, Maxwell::MaxShaderProgram>
                env_ptrs;
            for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
                if (key.unique_hashes[index] != 0) {
                    env_ptrs.push_back(&envs[index]);
                }
            }
            const std::vector<u8> payload{VideoCommon::SerializePipelinePayload(
                std::span(reinterpret_cast<const char*>(&key), sizeof(key)), env_ptrs,
                host_info.EnvironmentReadProperties())};
            if (!payload.empty()) {
                cache_v2->Writer().Append(VideoCommon::ShaderCacheV2::RecordKind::Graphics,
                                          GraphicsRecordKey(key), payload);
            }
        });
    }
    QueueVulkanPipelineCacheFlush();
}

PipelineCache::AsyncSubmitResult PipelineCache::StartAsyncGraphicsPipeline(
    const VideoCommon::EvictedPointerSlots::Slots* keep_pointers, bool evicted) {
    // Bound queued snapshots as well as running jobs, before allocating environments or pools.
    constexpr size_t MaxPendingBuilds = 32;
    constexpr size_t MaxPendingSnapshotBytes = 32ULL << 20;
    if (!shader_jobs) {
        return AsyncSubmitResult::Unsupported;
    }
    HarvestReadyAsyncGraphicsBuilds();
    if (async_runtime_builds.size() >= MaxPendingBuilds ||
        pending_async_snapshot_bytes >= MaxPendingSnapshotBytes) {
        return AsyncSubmitResult::DeferredQueueFull;
    }
    const auto& tex_header = maxwell3d->regs.tex_header;
    const u64 incoming_pool_bytes = VideoCommon::TexturePoolBytes(tex_header.limit);
    const std::optional<u64> pool_last =
        VideoCommon::TexturePoolLastAddress(tex_header.Address(), tex_header.limit);
    if (!VideoCommon::CanFlushTexturePool(tex_header.limit) || !pool_last ||
        !gpu_memory->IsWithinGPUAddressRange(*pool_last)) {
        return AsyncSubmitResult::Unsupported;
    }
    size_t incoming_snapshot_bytes = static_cast<size_t>(incoming_pool_bytes);
    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (graphics_key.unique_hashes[index] == 0) {
            continue;
        }
        const size_t stage_index = index == 0 ? 0 : index - 1;
        for (const auto& cbuf : maxwell3d->state.shader_stages[stage_index].const_buffers) {
            if (!cbuf.enabled || cbuf.size == 0) {
                continue;
            }
            if (cbuf.size > Tegra::Engines::Maxwell3D::Regs::MaxConstBufferSize) {
                return AsyncSubmitResult::Unsupported;
            }
            incoming_snapshot_bytes += cbuf.size;
        }
    }
    if (incoming_snapshot_bytes > MaxPendingSnapshotBytes ||
        pending_async_snapshot_bytes > MaxPendingSnapshotBytes - incoming_snapshot_bytes) {
        return AsyncSubmitResult::DeferredQueueFull;
    }
    const auto setup_begin = std::chrono::steady_clock::now();
    // Heap-allocate before filling so `environments->env_ptrs` never dangles when moved.
    auto environments = std::make_unique<GraphicsEnvironments>();
    GetGraphicsEnvironments(*environments, graphics_key.unique_hashes);
    ApplyKeepPointers(*environments, graphics_key, keep_pointers);
    std::shared_ptr<const std::vector<u8>> tex_pool_snapshot;
    if (!TryFlushTexturePoolForWorkers(*environments, graphics_key, &tex_pool_snapshot)) {
        return AsyncSubmitResult::Unsupported;
    }
    size_t snapshot_bytes = tex_pool_snapshot ? tex_pool_snapshot->size() : 0;
    std::vector<AsyncRange> tracked_ranges;
    bool unbounded_reads = false;
    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (graphics_key.unique_hashes[index] == 0) {
            continue;
        }
        auto& env = environments->envs[index];
        if (!env.DetachFromLiveState(tex_pool_snapshot)) {
            return AsyncSubmitResult::Unsupported;
        }
        snapshot_bytes += env.DetachedCbufBytes();
        if (env.HasUnboundInstructions()) {
            unbounded_reads = true;
        }
        const auto [code_addr, code_size] = env.CodeGuestRange();
        if (code_size == 0) {
            unbounded_reads = true;
        } else {
            const auto spans = gpu_memory->GetSubmappedDeviceRange(code_addr, code_size);
            if (spans.empty()) {
                unbounded_reads = true;
            } else {
                for (const auto& [daddr, span_size] : spans) {
                    tracked_ranges.push_back({daddr, span_size});
                }
            }
        }
    }
    auto entry = std::make_unique<AsyncRuntimeBuild>();
    entry->key = graphics_key;
    entry->environments = std::move(environments);
    entry->evicted = evicted;
    entry->depth_feedback = CurrentDepthFeedback();
    entry->snapshot_bytes = snapshot_bytes;
    if (keep_pointers) {
        entry->keep_pointers = *keep_pointers;
    }
    entry->activity = RegisterAsyncTranslation(std::move(tracked_ranges), unbounded_reads);
    struct AsyncCpuGuard {
        explicit AsyncCpuGuard(std::shared_ptr<AsyncTranslationActivity> activity_)
            : activity{std::move(activity_)} {}
        ~AsyncCpuGuard() {
            if (activity) {
                activity->MarkCpuDone();
            }
        }
        std::shared_ptr<AsyncTranslationActivity> activity;
    };
    auto cpu_guard = std::make_shared<AsyncCpuGuard>(entry->activity);
    entry->gpu_setup_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - setup_begin);
    AsyncRuntimeBuild* const raw_entry = entry.get();
    const bool use_emit_pools = maxwell3d->GetNativeMacroEngine().native_turing;
    u64 code_bytes{};
    for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
        if (entry->key.unique_hashes[index] != 0) {
            code_bytes += entry->environments->envs[index].CachedSizeBytes();
        }
    }
    entry->job = shader_jobs->Submit({
        .priority = VideoCommon::ShaderJobPriority::Soon,
        .cpu_bytes = TranslationBytes(code_bytes),
        .cpu = [this, raw_entry, use_emit_pools, cpu_guard = std::move(cpu_guard)](
                   VideoCommon::ShaderJobContext& ctx) -> VideoCommon::ShaderDriverStage {
            if (ctx.StopRequested() ||
                (raw_entry->activity && raw_entry->activity->IsInvalidated())) {
                return {};
            }
            const auto translate_begin = std::chrono::steady_clock::now();
            std::shared_ptr<ShaderPools> emit_pools = TakeSparePools();
            ShaderPools& pools = *emit_pools;
            try {
                if (use_emit_pools) {
                    raw_entry->pipeline = CreateGraphicsPipeline(
                        pools, raw_entry->key, raw_entry->environments->Span(), nullptr, true,
                        std::move(emit_pools), nullptr, nullptr, false, nullptr,
                        &raw_entry->requires_synchronous_retry);
                } else {
                    raw_entry->pipeline = CreateGraphicsPipeline(
                        pools, raw_entry->key, raw_entry->environments->Span(), nullptr, true,
                        nullptr, nullptr, nullptr, false, nullptr,
                        &raw_entry->requires_synchronous_retry);
                }
            } catch (const VideoCommon::DetachedShaderStateRequired&) {
                // Discard this attempt. The next draw requesting the key translates on the
                // GPU thread, where its storage classifications and guest mappings are ordered.
                raw_entry->requires_synchronous_retry = true;
            }
            if (emit_pools) {
                ReturnPools(std::move(emit_pools));
            }
            raw_entry->stage_translate_worker_us =
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - translate_begin);
            return {};
        },
    });
    VideoCommon::ShaderJobScheduler* const scheduler_ptr = &*shader_jobs;
    const VideoCommon::ShaderJobHandle job_handle = entry->job;
    entry->activity->SetCancelCallback(
        [scheduler_ptr, job_handle] { scheduler_ptr->Cancel(job_handle); });
    pending_async_snapshot_bytes += entry->snapshot_bytes;
    async_runtime_builds.emplace(graphics_key, std::move(entry));
    return AsyncSubmitResult::Submitted;
}

GraphicsPipeline* PipelineCache::HarvestAsyncRuntimeBuild(AsyncRuntimeBuild& entry) {
    const auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
    std::string shaders = FormatGraphicsPipelineShaders(entry.key);
    shaders += fmt::format(" translate_wait_ms={:.1f} stage_translate_ms={:.1f} async=1",
                           ms(entry.translate_wait), ms(entry.stage_translate_worker_us));
    const RuntimeBuild kind = entry.evicted ? RuntimeBuild::Evicted
                              : disk_pipelines.contains(entry.key.Hash()) ? RuntimeBuild::Recorded
                                                                          : RuntimeBuild::New;
    ReportRuntimePipeline(
        kind, entry.gpu_setup_us + entry.translate_wait, shaders,
        std::chrono::duration_cast<std::chrono::nanoseconds>(entry.translate_wait),
        entry.stage_translate_worker_us);
    const bool job_failed = entry.job.Exception() != nullptr;
    if (entry.requires_synchronous_retry || job_failed ||
        (entry.activity && entry.activity->IsInvalidated())) {
        if (entry.pipeline) {
            evicted_pipelines.emplace_back(scheduler.CurrentTick(), std::move(entry.pipeline));
        }
        evicted_pointer_slots.Remember(entry.key.Hash(), entry.keep_pointers);
        if (entry.evicted) {
            evicted_hashes.insert(entry.key.Hash());
        }
        if (entry.requires_synchronous_retry || job_failed) {
            constexpr size_t MaxRetryKeys = 8192;
            if (synchronous_runtime_retries.size() >= MaxRetryKeys) {
                synchronous_runtime_retries.erase(synchronous_runtime_retries.begin());
            }
            synchronous_runtime_retries.insert(entry.key.Hash());
        }
        return nullptr;
    }
    if (entry.pipeline) {
        entry.pipeline->SetDepthFeedback(entry.depth_feedback);
    }
    GraphicsPipeline* const built_ptr = entry.pipeline.get();
    graphics_cache.insert_or_assign(entry.key, std::move(entry.pipeline));
    if (entry.environments) {
        for (auto& env : entry.environments->envs) {
            env.ReleaseDetachedSnapshots();
        }
        FinalizeGraphicsSerialization(entry.key, built_ptr, *entry.environments);
    }
    return built_ptr;
}

void PipelineCache::HarvestReadyAsyncGraphicsBuilds() {
    if (async_runtime_builds.empty()) {
        return;
    }
    std::vector<GraphicsPipelineCacheKey> ready_keys;
    for (const auto& [key, entry] : async_runtime_builds) {
        if (entry->job.Ready()) {
            ready_keys.push_back(key);
        }
    }
    for (const GraphicsPipelineCacheKey& key : ready_keys) {
        const auto it = async_runtime_builds.find(key);
        if (it == async_runtime_builds.end()) {
            continue;
        }
        auto entry = std::move(it->second);
        pending_async_snapshot_bytes -= entry->snapshot_bytes;
        async_runtime_builds.erase(it);
        HarvestAsyncRuntimeBuild(*entry);
    }
}

void PipelineCache::DrainAsyncRuntimeBuilds() {
    ClearAsyncTranslationCallbacks();
    if (!shader_jobs) {
        async_runtime_builds.clear();
        pending_async_snapshot_bytes = 0;
        return;
    }
    for (auto& [key, entry] : async_runtime_builds) {
        shader_jobs->RunOrWait(entry->job);
        HarvestAsyncRuntimeBuild(*entry);
    }
    async_runtime_builds.clear();
    pending_async_snapshot_bytes = 0;
}

std::unique_ptr<GraphicsPipeline> PipelineCache::CreateGraphicsPipeline(
    const VideoCommon::EvictedPointerSlots::Slots* keep_pointers, bool evicted) {
    const VideoCommon::Nx2Profile::Scope profile_scope{
        VideoCommon::Nx2Profile::Zone::GraphicsPipelineMiss};
    const VideoCommon::Nx2PipelineHold hold;
    const auto begin = std::chrono::steady_clock::now();
    const RuntimeBuild kind = evicted ? RuntimeBuild::Evicted
                              : disk_pipelines.contains(graphics_key.Hash())
                                  ? RuntimeBuild::Recorded
                                  : RuntimeBuild::New;
    std::optional<ParallelTranslation> parallel;
    const auto report = MakeRuntimePipelineReportGuard([&] {
        const auto elapsed = std::chrono::steady_clock::now() - begin;
        std::string shaders = FormatGraphicsPipelineShaders(graphics_key);
        if (!parallel) {
            ReportRuntimePipeline(kind, elapsed, shaders);
            return;
        }
        const auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
        shaders += fmt::format(" translate_wait_ms={:.1f} stage_translate_ms={:.1f} stages={}",
                               ms(parallel->wait), ms(parallel->stages), parallel->count);
        ReportRuntimePipeline(kind, elapsed, shaders, parallel->wait, parallel->stages);
    });
    GraphicsEnvironments environments;
    GetGraphicsEnvironments(environments, graphics_key.unique_hashes);
    ApplyKeepPointers(environments, graphics_key, keep_pointers);

    const auto precompiled_begin = std::chrono::steady_clock::now();
    auto pipeline{CreatePrecompiledGraphicsPipeline(environments)};
    if (pipeline) {
        precompiled_created.fetch_add(1, std::memory_order_relaxed);
        precompiled_gpu_ns.fetch_add(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() -
                                                                 precompiled_begin)
                .count(),
            std::memory_order_relaxed);
        if (PrecompiledAudit()) {
            AuditPrecompiled(environments.Span(), false, graphics_key.Hash());
        }
        // As for a translated pipeline: the storage pointers the game's state answered as mapped
        // (it answered every question the recorded environments were asked), kept if the
        // pipeline is evicted and translated again.
        VideoCommon::EvictedPointerSlots::Slots mapped_pointers;
        for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
            if (graphics_key.unique_hashes[index] != 0) {
                mapped_pointers[index] = environments.envs[index].MappedStoragePointerKeys();
            }
        }
        pipeline->SetMappedPointers(std::move(mapped_pointers));
    } else {
        // Shader cache v2: two or more stages translate at once on the shader jobs' CPU workers
        // while this thread waits. Only this thread may flush guest memory, as reading a texture
        // descriptor does, so the descriptor pool is flushed here first; with this thread waiting
        // nothing can make it dirty again. A pool too large to flush on every miss translates here
        // as before (VideoCommon::MaxFlushedTexturePoolBytes), as does one running past the GPU
        // address space, which FlushRegion would skip whole.
        if (std::ranges::count_if(graphics_key.unique_hashes,
                                  [](u64 hash) { return hash != 0; }) >= 2) {
            static_assert(sizeof(Tegra::Texture::TICEntry) ==
                          VideoCommon::TextureDescriptorBytes);
            const auto& tex_header = maxwell3d->regs.tex_header;
            const u64 pool_bytes = VideoCommon::TexturePoolBytes(tex_header.limit);
            const std::optional<u64> pool_last =
                VideoCommon::TexturePoolLastAddress(tex_header.Address(), tex_header.limit);
            if (VideoCommon::CanFlushTexturePool(tex_header.limit) && pool_last &&
                gpu_memory->IsWithinGPUAddressRange(*pool_last)) {
                gpu_memory->FlushRegion(tex_header.Address(), pool_bytes);
                for (size_t index = 0; index < Maxwell::MaxShaderProgram; ++index) {
                    if (graphics_key.unique_hashes[index] != 0) {
                        environments.envs[index].SetTexturePoolFlushed();
                    }
                }
                parallel.emplace();
            } else {
                static std::atomic<bool> logged{};
                if (!logged.exchange(true, std::memory_order_relaxed)) {
                    LOG_INFO(Render_Vulkan,
                             "Texture descriptor pool of {} bytes: pipelines that use it "
                             "translate on the GPU thread",
                             pool_bytes);
                }
            }
        }

        // Native programs emit their SPIR-V in the pipeline's job instead of here
        std::shared_ptr<ShaderPools> emit_pools;
        if (maxwell3d->GetNativeMacroEngine().native_turing) {
            emit_pools = TakeSparePools();
        } else {
            main_pools.ReleaseContents();
        }
        ShaderPools& pools = emit_pools ? *emit_pools : main_pools;
        pipeline = CreateGraphicsPipeline(pools, graphics_key, environments.Span(), nullptr, true,
                                          std::move(emit_pools), parallel ? &*parallel : nullptr);
    }
    FinalizeGraphicsSerialization(graphics_key, pipeline.get(), environments);
    return pipeline;
}

ComputePipelineCacheEntry PipelineCache::CreateComputePipeline(const ComputePipelineCacheKey& key,
                                                               const ShaderInfo* shader,
                                                               std::span<const u64> keep_pointers) {
    const VideoCommon::Nx2Profile::Scope profile_scope{
        VideoCommon::Nx2Profile::Zone::ComputePipelineMiss};
    const VideoCommon::Nx2PipelineHold hold;
    const auto begin = std::chrono::steady_clock::now();
    const auto report = MakeRuntimePipelineReportGuard([&] {
        ReportRuntimePipeline(RuntimeBuild::Compute, std::chrono::steady_clock::now() - begin,
                              fmt::format("pipeline={:016x} s6:{:016x} address={:#x}", key.Hash(),
                                          key.unique_hash,
                                          kepler_compute->regs.code_loc.Address() +
                                              kepler_compute->launch_description.program_start));
    });
    const GPUVAddr program_base{kepler_compute->regs.code_loc.Address()};
    const auto& qmd{kepler_compute->launch_description};
    ComputeEnvironment env{*kepler_compute, *gpu_memory, program_base, qmd.program_start,
                           shader->lowered_native};
    env.SetCachedSize(shader->size_bytes);
    env.KeepStoragePointers(keep_pointers);

    // A rebuild too (keep_pointers): its environment answers the kept pointers as pointers before
    // anything is asked, as its translation would see them.
    const auto lookup = DispatchLookupKey(key);
    ComputePipelineCacheEntry entry;
    {
        const auto precompiled_begin = std::chrono::steady_clock::now();
        const PrecompiledRecord* matched = nullptr;
        entry = CreatePrecompiledComputePipeline(key, env, &matched);
        if (entry.pipeline && PrecompiledAudit()) {
            Shader::Environment* const env_ptr = &env;
            AuditPrecompiled(std::span(&env_ptr, 1), true, key.Hash(), matched);
        }
        if (entry.pipeline) {
            precompiled_created.fetch_add(1, std::memory_order_relaxed);
            precompiled_gpu_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             std::chrono::steady_clock::now() - precompiled_begin)
                                             .count(),
                                         std::memory_order_relaxed);
        }
    }
    if (!entry.pipeline) {
        // The SPIR-V is emitted by the pipeline's job instead of here
        std::shared_ptr<ShaderPools> emit_pools = TakeSparePools();
        ShaderPools& pools = *emit_pools;
        entry = CreateComputePipeline(pools, lookup, env, nullptr, true, std::move(emit_pools));
    }
    entry.dispatch_key = lookup;
    if (VideoCommon::ShaderWarm::WarmComputeSkippedEnabled()) {
        ExplainRuntimeCompute(key.unique_hash, key.shared_memory_size, key.workgroup_size);
    }
    if (const char* directory = std::getenv("EDEN_NX2_SHADER_DUMP");
        directory && !entry.pipeline && env.CanBeSerialized()) {
        const auto path = std::filesystem::path{directory} /
                          fmt::format("failed-compute-{:016x}-v{}.env", key.unique_hash, CACHE_VERSION);
        std::ofstream file{path, std::ios::binary};
        if (file) {
            env.Serialize(file, host_info.EnvironmentReadProperties());
            LOG_INFO(Render_Vulkan, "Captured failed compute environment: {} written={}",
                     path.string(), file.good());
        }
    }
    if (!entry.pipeline || pipeline_cache_filename.empty()) {
        return entry;
    }
    serialization_thread.QueueWork([this, key, env_ = std::move(env)] {
        const std::array<const GenericEnvironment*, 1> envs{&env_};
        const std::vector<u8> payload{VideoCommon::SerializePipelinePayload(
            std::span(reinterpret_cast<const char*>(&key), sizeof(key)), envs,
            host_info.EnvironmentReadProperties())};
        if (!payload.empty()) {
            cache_v2->Writer().Append(VideoCommon::ShaderCacheV2::RecordKind::Compute,
                                      ComputeRecordKey(payload), payload);
        }
    });
    QueueVulkanPipelineCacheFlush();
    return entry;
}


ComputePipelineCacheEntry PipelineCache::CreateComputePipeline(
    ShaderPools& pools, const ComputePipelineLookupKey& lookup, Shader::Environment& env,
    PipelineStatistics* statistics, bool build_in_parallel,
    std::shared_ptr<ShaderPools> emit_pools, std::vector<u32>* spirv_out,
    bool defer_local_memory) try {
    SCOPE_EXIT {
        if (emit_pools) {
            ReturnPools(std::move(emit_pools));
        }
    };
    const auto& key = lookup.key;
    const auto hash = key.Hash();
    if (device.HasBrokenCompute()) {
        LOG_ERROR(Render_Vulkan, "Skipping {:#016x}", hash);
        return {.failure = "Device reports broken compute support"};
    }

    LOG_DEBUG(Render_Vulkan, "{:#016x}", hash);

    Shader::Maxwell::Flow::CFG cfg{env, pools.flow_block, env.StartAddress()};
    const bool depends_on_local_memory_layout = cfg.HasLocalMemoryAccesses();
    if (defer_local_memory && depends_on_local_memory_layout) {
        return {.depends_on_local_memory_layout = true};
    }
    const u64 binary_key =
        TranslatedComputeKey(lookup, depends_on_local_memory_layout).DriverBinaryKey();

    // Dump it before error.
    if (Settings::values.dump_guest_shaders) {
        env.Dump(hash, key.unique_hash);
    }

    auto program{TranslateProgram(pools.inst, pools.block, env, cfg, host_info)};
    MaskLegendsZAPadding(program, Settings::GetCurrentProgramID(), key.unique_hash);
    // Compute has eight constant buffers. The Ampere lowering reads NVN2's root tables (banks
    // 24-31) from bank 17, which only the 3D engine provides.
    if (program.info.constant_buffer_mask >> Tegra::Engines::KeplerCompute::NumConstBuffers) {
        throw Shader::RuntimeError("Compute program reads constant buffer mask {:#x}",
                                   program.info.constant_buffer_mask);
    }
    VideoCommon::CheckComputeHandleBanks(program.info);
    // VK_DRIVER_ID_AURORA_BOREALIS (Vulkan-Docs #2841), not yet in a tagged Vulkan-Headers.
    constexpr auto driver_id_aurora_borealis = static_cast<VkDriverIdKHR>(35);
    const VkDriverIdKHR driver_id = device.GetDriverID();
    // The Apple GPU drivers have the same 32 KiB limit as MoltenVK on the same hardware.
    const bool needs_shared_mem_clamp =
        driver_id == VK_DRIVER_ID_QUALCOMM_PROPRIETARY ||
        driver_id == VK_DRIVER_ID_ARM_PROPRIETARY || driver_id == VK_DRIVER_ID_MOLTENVK ||
        driver_id == VK_DRIVER_ID_MESA_HONEYKRISP || driver_id == VK_DRIVER_ID_MESA_KOSMICKRISP ||
        driver_id == driver_id_aurora_borealis;
    const u32 max_shared_memory = device.GetMaxComputeSharedMemorySize();
    if (needs_shared_mem_clamp && program.shared_memory_size > max_shared_memory) {
        LOG_WARNING(Render_Vulkan,
                    "Compute shader {:#016x} requests {}KB shared memory but device max is {}KB - clamping",
                    key.unique_hash,
                    program.shared_memory_size / 1024,
                    max_shared_memory / 1024);
        Shader::Optimization::SharedMemoryBoundsPass(program, max_shared_memory);
        program.shared_memory_size = max_shared_memory;
    }
    KeepKnownRouting(program, key.unique_hash);
    std::unique_ptr<ComputePipeline> pipeline;
    const u64 ir_bytes = emit_pools ? IrBytes(std::span(&program, 1)) : 0;
    if (auto ir_reservation = emit_pools ? queued_ir.TryReserve(ir_bytes) : nullptr) {
        auto job = std::make_shared<DeferredCompute>();
        if (VideoCommon::Nx2Perf::Verify()) {
            job->reference_spirv = EmitComputeShader(profile, program, key.unique_hash);
            job->reference_info = program.info;
        }
        job->reservation = std::move(ir_reservation);
        job->pools = std::move(emit_pools);
        job->program = std::move(program);
        // Copied by the pipeline before its job can run
        const Shader::Info& info = job->program.info;
        auto emit = [this, job, shader_hash = key.unique_hash](
                        std::vector<u8>& kept_spirv, bool& uses_cooperative_matrix) mutable {
            const auto begin = std::chrono::steady_clock::now();
            const std::vector<u32> code{EmitDeferredComputeShader(
                profile, job->program, shader_hash, uses_cooperative_matrix, job->reference_spirv,
                job->reference_info ? &*job->reference_info : nullptr)};
            vk::ShaderModule module{MakeComputeModule(device, code, shader_hash, kept_spirv)};
            auto completed_pools = std::move(job->pools);
            job.reset();
            ReturnPools(std::move(completed_pools));
            AddRuntimeSpirvTime(2, begin);
            return module;
        };
        pipeline = std::make_unique<ComputePipeline>(
            device, scheduler, vulkan_pipeline_cache, pipeline_binaries.get(), binary_key,
            descriptor_pool, guest_descriptor_queue, descriptor_buffer_ring,
            BuildQueue(build_in_parallel, ir_bytes), statistics,
            &shader_notify, info, vk::ShaderModule{}, key.unique_hash, std::vector<u8>{},
            std::move(emit));
    } else {
        std::vector<u8> kept_spirv;
        vk::ShaderModule module{
            EmitComputeModule(device, profile, program, key.unique_hash, kept_spirv, {}, spirv_out)};
        const Shader::Info info{std::move(program.info)};
        if (!build_in_parallel) {
            // The driver compiles on this thread. Precache and boot workers would otherwise hold their
            // IR through the compile, up to hundreds of MiB for one large shader.
            program = {};
            pools.block.Free();
            pools.inst.Free();
        }
        pipeline = std::make_unique<ComputePipeline>(
            device, scheduler, vulkan_pipeline_cache, pipeline_binaries.get(), binary_key,
            descriptor_pool, guest_descriptor_queue, descriptor_buffer_ring,
            BuildQueue(build_in_parallel), statistics, &shader_notify, info, std::move(module),
            key.unique_hash, std::move(kept_spirv));
    }
    return {.pipeline = std::move(pipeline),
            .null_pointer_slots = env.IsNativeProgram() ? env.NullStoragePointerSlots()
                                                        : std::vector<std::pair<u32, u32>>{},
            .mapped_pointers =
                env.IsNativeProgram() ? env.MappedStoragePointerKeys() : std::vector<u64>{},
            .depends_on_local_memory_layout = depends_on_local_memory_layout};

} catch (const VideoCommon::MissingLocalMemoryLayout& exception) {
    LOG_INFO(Render_Vulkan,
             "Compute pipeline record shader={:#016x} pipeline={:#016x} has no native local memory "
             "layout; the program is translated when the game dispatches it",
             lookup.key.unique_hash, lookup.key.Hash());
    return {.failure = exception.what()};
} catch (const VideoCommon::MissingRecordedValue& exception) {
    // A load can try a record more than once (RestoreCachedComputeLayouts): one it keeps although
    // it lacks a value is reported once, by RestoreCachedComputeLayouts.
    LOG_DEBUG(Render_Vulkan, "Compute pipeline record shader={:#016x} pipeline={:#016x}: {}",
              lookup.key.unique_hash, lookup.key.Hash(), exception.what());
    return {.failure = exception.what()};
} catch (const VideoCommon::ComputeHandleBankError& exception) {
    LOG_ERROR(Render_Vulkan,
              "Compute pipeline compilation failed shader={:#016x} pipeline={:#016x}: {}",
              lookup.key.unique_hash, lookup.key.Hash(), exception.what());
    const auto retryable = VideoCommon::RetryableComputeHandleBank(env, exception.bank);
    if (!retryable) {
        VideoCore::Nx2RefusedShaders::Get().Note(
            {.shader_hash = lookup.key.unique_hash, .stage = Shader::Stage::Compute},
            exception.what());
    }
    return {.failure = exception.what(), .refused_bound_buffer = retryable};
} catch (const Shader::Exception& exception) {
    LOG_ERROR(Render_Vulkan, "Compute pipeline compilation failed shader={:#016x} pipeline={:#016x}: {}",
              lookup.key.unique_hash, lookup.key.Hash(), exception.what());
    VideoCore::Nx2RefusedShaders::Get().Note(
        {.shader_hash = lookup.key.unique_hash, .stage = Shader::Stage::Compute}, exception.what());
    return {.failure = exception.what()};
}

bool PipelineCache::SerializeVulkanPipelineCache(const std::filesystem::path& filename,
                                                 const vk::PipelineCache& pipeline_cache,
                                                 u32 cache_version, bool* whole,
                                                 bool after_boot_builds) {
    // Read before the file is opened: a cache read that failed, or that gave less than a cache
    // header, leaves the file as it was instead of replacing it with a cache no driver can use.
    if (whole != nullptr) {
        *whole = false;
    }
    if (!pipeline_cache) {
        // No cache to read: writing the file's header alone would replace a good one.
        return false;
    }
    size_t cache_size = 0;
    std::vector<char> cache_data;
    {
        // lichii-arc: LICHII_BIG_PIPELINE_CACHE=1 skips writing a cache that did not grow.
        // On Intel's Windows driver the cache of a prepared title is gigabytes (5 GB for
        // Ocarina of Time's 120,000 precompiled pipelines), and rewriting it at every exit
        // kept the emulator shutting down for 10-20 s.
        static const bool skip_unchanged = [] {
            const char* value = std::getenv("LICHII_BIG_PIPELINE_CACHE");
            return value != nullptr && value[0] == '1';
        }();
        // LICHII_BIG_PIPELINE_CACHE_MIN_MIB (default 256 with the above): a cache that grew
        // less than that isn't written either; those pipelines come back from the shader cache.
        static const size_t min_growth = [] {
            const char* value = std::getenv("LICHII_BIG_PIPELINE_CACHE_MIN_MIB");
            return size_t{value != nullptr ? std::strtoull(value, nullptr, 10) : 256} << 20;
        }();
        // After the boot builds the threshold is 1 MiB: pipelines the boot had to build again
        // (a new build changed their shaders) are written once, there, not at every boot. With
        // the 256 MiB threshold build-166 rebuilt its 2,042 boot pipelines at every start (90 s
        // instead of 20 s): they made the 9 GB cache grow only 70 MB.
        const size_t growth_needed =
            after_boot_builds ? (std::min)(min_growth, size_t{1} << 20) : min_growth;
        const size_t on_disk = vulkan_cache_bytes_on_disk.load();
        if (skip_unchanged && on_disk != 0 && std::filesystem::exists(filename)) {
            size_t current_size = 0;
            pipeline_cache.Read(&current_size, nullptr);
            if (current_size >= on_disk &&
                current_size - on_disk < (std::max)(growth_needed, size_t{1})) {
                LOG_INFO(Render_Vulkan,
                         "Vulkan driver pipeline cache {} ({} MiB, {} KiB more), not written "
                         "again",
                         current_size == on_disk ? "unchanged" : "barely grew",
                         current_size >> 20, (current_size - on_disk) >> 10);
                if (whole != nullptr) {
                    *whole = true;
                }
                return true;
            }
        }
    }
    const auto write_begin_outer = std::chrono::steady_clock::now();
    VkResult result;
    {
        // One driver call copies the whole cache out (9 s for Intel's 7 GB cache of Ocarina
        // of Time): a shutdown waiting on it is told every half second that it still moves.
        std::jthread heartbeat([](std::stop_token stop) {
            std::mutex mutex;
            std::condition_variable_any wake;
            std::unique_lock lock{mutex};
            while (!wake.wait_for(lock, stop, std::chrono::milliseconds{500},
                                  [] { return false; })) {
                if (stop.stop_requested()) {
                    break;
                }
                Common::NoteShutdownProgress();
            }
        });
        result = TryReadVulkanPipelineCacheData(
            [&](size_t* size, void* data) { return pipeline_cache.Read(size, data); }, cache_size,
            cache_data);
        heartbeat.request_stop();
        heartbeat.join();
    }
    if (!UsableVulkanPipelineCacheData(result, cache_size)) {
        // A driver that keeps giving less than a header would say so at every timed flush: once a
        // process is enough. The message is dropped if it can't be made (as LOG_WARNING_NOTHROW in
        // common/thread.cpp does), as often as not right after the cache's own allocation failed:
        // ~PipelineCache saves through here, where an exception ends the process.
        static std::atomic_bool warned_short{};
        const bool short_read = result == VK_SUCCESS || result == VK_INCOMPLETE;
        if (!short_read || !warned_short.exchange(true, std::memory_order_relaxed)) {
            try {
                LOG_WARNING(Render_Vulkan,
                            "Vulkan driver pipeline cache not saved ({}, {} bytes{}); {} is kept "
                            "as it was",
                            string_VkResult(result), cache_size,
                            result == VK_ERROR_OUT_OF_HOST_MEMORY ? " asked for" : "",
                            Common::FS::PathToUTF8String(filename));
            } catch (...) {
            }
        }
        return false;
    }
    if (result == VK_INCOMPLETE) {
        LOG_INFO(Render_Vulkan,
                 "Saving part of the Vulkan driver pipeline cache ({} bytes): pipelines were "
                 "built into it while it was read",
                 cache_size);
    }
    Common::NoteShutdownProgress();
    // Written beside the cache and renamed over it: the emulator stopped mid-write left the cache
    // empty, and every later boot failed to read it.
    auto temporary = filename;
    temporary += ".tmp";
    std::ofstream file(temporary, std::ios::binary);
    if (!file.is_open()) {
        LOG_ERROR(Common_Filesystem, "Failed to open Vulkan driver pipeline cache file {}",
                  Common::FS::PathToUTF8String(temporary));
        return false;
    }
    size_t cache_size_written = 0;
    const auto discard_temporary = [&] {
        file.exceptions(std::ios::goodbit);
        file.close();
        std::error_code remove_error;
        std::filesystem::remove(temporary, remove_error);
    };
    try {
        // In pieces: a cache of tens of thousands of pipelines is gigabytes, and a shutdown
        // waiting on it is told the write still moves.
        WriteVulkanPipelineCacheFile(file, VULKAN_CACHE_MAGIC_NUMBER, cache_version,
                                     std::span<const char>{cache_data.data(), cache_size},
                                     size_t{64} << 20, [] { Common::NoteShutdownProgress(); });
        file.close();
        cache_size_written = cache_size;
    } catch (const std::ios_base::failure& e) {
        // The cache stays as it was: only the file being written goes.
        LOG_ERROR(Common_Filesystem, "{}", e.what());
        discard_temporary();
        return false;
    }
    std::error_code error;
    std::filesystem::rename(temporary, filename, error);
    if (error) {
        LOG_ERROR(Common_Filesystem, "Failed to replace Vulkan driver pipeline cache file {}: {}",
                  Common::FS::PathToUTF8String(filename), error.message());
        std::filesystem::remove(temporary, error);
        return false;
    }

    vulkan_cache_bytes_on_disk.store(cache_size_written);
    LOG_INFO(Render_Vulkan, "Vulkan driver pipelines cached at: {} ({} MiB in {:.1f} s)",
             Common::FS::PathToUTF8String(filename), cache_size_written >> 20,
             std::chrono::duration<double>(std::chrono::steady_clock::now() - write_begin_outer)
                 .count());
    if (whole != nullptr) {
        *whole = result == VK_SUCCESS;
    }
    return true;
}

vk::PipelineCache PipelineCache::LoadVulkanPipelineCache(const std::filesystem::path& filename,
                                                         u32 expected_cache_version) {
    const auto create_pipeline_cache = [this](size_t data_size, const void* data) {
        VkPipelineCacheCreateInfo pipeline_cache_ci = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .initialDataSize = data_size,
            .pInitialData = data};
        return device.GetLogical().CreatePipelineCache(pipeline_cache_ci);
    };
    vulkan_pipeline_cache_restored = false;
    try {
        std::ifstream file(filename, std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            return create_pipeline_cache(0, nullptr);
        }
        file.exceptions(std::ifstream::failbit);
        const auto end{file.tellg()};
        file.seekg(0, std::ios::beg);

        std::array<char, 8> magic_number;
        u32 cache_version;
        // A file cut short (the emulator stopped while writing it) would throw from the reads
        // below, and macOS's libc++ throws an ios_base::failure the handler doesn't match.
        if (static_cast<size_t>(end) < magic_number.size() + sizeof(cache_version)) {
            file.close();
            LOG_ERROR(Common_Filesystem, "Truncated Vulkan driver pipeline cache file, deleting it");
            Common::FS::RemoveFile(filename);
            return create_pipeline_cache(0, nullptr);
        }
        file.read(magic_number.data(), magic_number.size())
            .read(reinterpret_cast<char*>(&cache_version), sizeof(cache_version));
        if (magic_number != VULKAN_CACHE_MAGIC_NUMBER || cache_version != expected_cache_version) {
            file.close();
            if (Common::FS::RemoveFile(filename)) {
                if (magic_number != VULKAN_CACHE_MAGIC_NUMBER) {
                    LOG_ERROR(Common_Filesystem, "Invalid Vulkan driver pipeline cache file");
                }
                if (cache_version != expected_cache_version) {
                    LOG_INFO(Common_Filesystem, "Deleting old Vulkan driver pipeline cache");
                }
            } else {
                LOG_ERROR(Common_Filesystem,
                          "Invalid Vulkan pipeline cache file and failed to delete it in \"{}\"",
                          Common::FS::PathToUTF8String(filename));
            }
            return create_pipeline_cache(0, nullptr);
        }

        static constexpr size_t header_size = magic_number.size() + sizeof(cache_version);
        const size_t cache_size = static_cast<size_t>(end) - header_size;
        std::vector<char> cache_data(cache_size);
        file.read(cache_data.data(), cache_size);

        LOG_INFO(Render_Vulkan, "Loaded Vulkan driver pipeline cache: {} ({} MiB)",
                 Common::FS::PathToUTF8String(filename), cache_size >> 20);
        vulkan_cache_bytes_on_disk.store(cache_size);

        try {
            auto restored = create_pipeline_cache(cache_size, cache_data.data());
            vulkan_pipeline_cache_restored = true;
            return restored;
        } catch (const vk::Exception& e) {
            // The blob came from another driver or driver version (e.g. switching between
            // MoltenVK and KosmicKrisp on macOS): the driver rejects it. Start empty instead of
            // aborting, and drop the stale file so the next run doesn't retry it.
            LOG_ERROR(Render_Vulkan,
                      "Driver rejected the Vulkan pipeline cache file ({}), starting with an empty "
                      "cache and deleting it",
                      e.what());
            Common::FS::RemoveFile(filename);
            return create_pipeline_cache(0, nullptr);
        }

    } catch (const std::ios_base::failure& e) {
        LOG_ERROR(Common_Filesystem, "{}", e.what());
        if (!Common::FS::RemoveFile(filename)) {
            LOG_ERROR(Common_Filesystem, "Failed to delete Vulkan driver pipeline cache file {}",
                      Common::FS::PathToUTF8String(filename));
        }

        return create_pipeline_cache(0, nullptr);
    }
}

} // namespace Vulkan
