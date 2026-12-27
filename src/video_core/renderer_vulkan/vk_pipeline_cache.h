// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <stop_token>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include "common/container/unordered_map.h"
#include <vector>

#include "common/common_types.h"
#include "common/thread_worker.h"
#include "shader_recompiler/frontend/ir/basic_block.h"
#include "shader_recompiler/frontend/ir/value.h"
#include "shader_recompiler/frontend/maxwell/control_flow.h"
#include "shader_recompiler/host_translate_info.h"
#include "shader_recompiler/object_pool.h"
#include "shader_recompiler/profile.h"
#include "video_core/engines/maxwell_3d.h"
#include "video_core/host1x/gpu_device_memory_manager.h"
#include "video_core/bounded_store.h"
#include "video_core/renderer_vulkan/async_draw_policy.h"
#include "video_core/renderer_vulkan/fixed_pipeline_state.h"
#include "video_core/renderer_vulkan/mesh_vertex_input.h"
#include "video_core/renderer_vulkan/vk_buffer_cache.h"
#include "video_core/renderer_vulkan/vk_compute_pipeline.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache_prebuild.h"
#include "video_core/renderer_vulkan/vk_texture_cache.h"
#include "video_core/shader_cache.h"
#include "video_core/shader_cache_v2/cache.h"
#include "video_core/shader_jobs.h"
#include "video_core/shader_stage_translation.h"
#include "video_core/stage_cache.h"

namespace Core {
class System;
}

namespace Shader::IR {
struct Program;
}

namespace VideoCore {
class ShaderNotify;
}

namespace VideoCommon::ShaderCacheV2 {
struct LogFile;
struct ProgramRecord;
} // namespace VideoCommon::ShaderCacheV2

namespace Vulkan {

using Maxwell = Tegra::Engines::Maxwell3D::Regs;

struct ComputePipelineCacheKey {
    u64 unique_hash;
    u32 shared_memory_size;
    std::array<u32, 3> workgroup_size;

    size_t Hash() const noexcept;

    bool operator==(const ComputePipelineCacheKey& rhs) const noexcept;

    bool operator!=(const ComputePipelineCacheKey& rhs) const noexcept {
        return !operator==(rhs);
    }
};
static_assert(std::has_unique_object_representations_v<ComputePipelineCacheKey>);
static_assert(std::is_trivially_copyable_v<ComputePipelineCacheKey>);
static_assert(std::is_trivially_constructible_v<ComputePipelineCacheKey>);

/// The layout of a compute pipeline whose translation does not depend on local memory.
inline constexpr u32 AnyLocalMemory = ~0U;

/// A compute pipeline in memory: the recorded key and the local memory its translation addresses,
/// the total and native compute's high allocation (see LocalMemoryHighSize), or AnyLocalMemory for
/// both. Records hold only the key, so their layout stays as it is.
struct ComputePipelineLookupKey {
    ComputePipelineCacheKey key;
    u32 local_memory_size;
    u32 local_memory_high_size;

    size_t Hash() const noexcept;

    /// The driver binary slot for this translated key, keeping legacy slots for shared layouts.
    [[nodiscard]] u64 DriverBinaryKey() const noexcept;

    bool operator==(const ComputePipelineLookupKey& rhs) const noexcept;
};
static_assert(std::has_unique_object_representations_v<ComputePipelineLookupKey>);
static_assert(std::is_trivially_copyable_v<ComputePipelineLookupKey>);

[[nodiscard]] constexpr ComputePipelineLookupKey AnyLayoutKey(const ComputePipelineCacheKey& key) {
    return {key, AnyLocalMemory, AnyLocalMemory};
}

[[nodiscard]] constexpr ComputePipelineLookupKey TranslatedComputeKey(
    const ComputePipelineLookupKey& lookup, bool depends_on_local_memory_layout) {
    return depends_on_local_memory_layout ? lookup : AnyLayoutKey(lookup.key);
}

/// The layout recorded with a pipeline. Older records can lack the native high allocation.
[[nodiscard]] ComputePipelineLookupKey RecordLookupKey(const ComputePipelineCacheKey& key,
                                                       const VideoCommon::FileEnvironment& env);

} // namespace Vulkan

namespace std {

template <>
struct hash<Vulkan::ComputePipelineCacheKey> {
    size_t operator()(const Vulkan::ComputePipelineCacheKey& k) const noexcept {
        return k.Hash();
    }
};

template <>
struct hash<Vulkan::ComputePipelineLookupKey> {
    size_t operator()(const Vulkan::ComputePipelineLookupKey& k) const noexcept {
        return k.Hash();
    }
};

} // namespace std

namespace Vulkan {

/// The pipeline translated for this layout, else one that serves every layout.
template <typename Map>
[[nodiscard]] auto FindComputePipeline(Map& cache, const ComputePipelineLookupKey& lookup) {
    const auto it{cache.find(lookup)};
    return it != cache.end() ? it : cache.find(AnyLayoutKey(lookup.key));
}

/// Whether a pipeline stored under `stored` serves a dispatch looking up `lookup`.
[[nodiscard]] inline bool ServesLookup(const ComputePipelineLookupKey& stored,
                                       const ComputePipelineLookupKey& lookup) {
    return stored == lookup || stored == AnyLayoutKey(lookup.key);
}

/// Replaces the entry at `it` with its rebuild and returns where the rebuild is now. A rebuild
/// that depends on a layout uses the layout it was translated for, which need not be the layout
/// of the dispatch that finds it built. `retire` takes the pipelines replaced.
template <typename Map, typename Retire>
typename Map::iterator PublishComputeRebuild(Map& cache, typename Map::iterator it,
                                             typename Map::mapped_type&& rebuilt, Retire&& retire) {
    if (it->second.pipeline) {
        retire(std::move(it->second.pipeline));
    }
    rebuilt.rebuilds = it->second.rebuilds + 1;
    rebuilt.used = it->second.used;
    if (rebuilt.depends_on_local_memory_layout && it->first == AnyLayoutKey(it->first.key)) {
        const ComputePipelineLookupKey layout{rebuilt.dispatch_key};
        cache.erase(it);
        bool inserted{};
        std::tie(it, inserted) = cache.try_emplace(layout);
        if (!inserted && it->second.pipeline) {
            retire(std::move(it->second.pipeline));
        }
    }
    it->second = std::move(rebuilt);
    return it;
}

/// Caches a boot-built compute entry only when the driver accepted its pipeline, leaving a
/// rejected layout uncached so a live dispatch can translate from live state.
template <typename Map>
bool CacheBuiltComputePipeline(Map& cache, const ComputePipelineLookupKey& lookup,
                               typename Map::mapped_type&& entry) {
    if (!entry.pipeline || !entry.pipeline->IsBound()) {
        return false;
    }
    return cache.emplace(lookup, std::move(entry)).second;
}

class ComputePipeline;
class DescriptorPool;
class Device;
class PipelineStatistics;
class RenderPassCache;
class Scheduler;

using VideoCommon::ShaderInfo;

using VideoCommon::ShaderPools;

struct ComputePipelineCacheEntry {
    std::unique_ptr<ComputePipeline> pipeline;
    std::string failure;
    /// The bound-buffer register a CheckComputeHandleBanks refusal of that register's bank was
    /// translated with (RetryableComputeHandleBank): the lookup key leaves it out, so a dispatch
    /// that sets a usable one translates again
    std::optional<u32> refused_bound_buffer;
    /// Those translations so far, apart from the rebuilds (MaxComputeRebuilds)
    u32 handle_bank_retries{};
    /// Constant buffer slots that were null pointers at translation (see NullStoragePointerSlots)
    std::vector<std::pair<u32, u32>> null_pointer_slots;
    /// Constant buffer slots bound as storage buffer pointers (see MappedStoragePointerKeys)
    std::vector<u64> mapped_pointers;
    bool depends_on_local_memory_layout{};
    /// The layout of the dispatch it was translated for, when translated from the game
    ComputePipelineLookupKey dispatch_key{};
    u32 rebuilds{};
    /// Whether a dispatch looked it up yet (kept only with EDEN_NX2_STUTTER_TRACE)
    bool used{};
    /// Last Nx2ComputeWrites generation/address published for this entry's native shader.
    u64 write_schema_generation{};
    u64 write_schema_addr{};
    u64 write_schema_as{};
    /// A rebuild whose driver compile runs on a worker; this entry's pipeline is used until it is
    /// built (a compile waited on by the dispatch stalled every GPU channel for 2-3 s)
    std::unique_ptr<ComputePipelineCacheEntry> pending_rebuild;

    [[nodiscard]] ComputePipeline* Get(bool native, GPUVAddr address,
                                       const ComputePipelineCacheKey& key) const;
};

struct ComputePrebuildBatch {
    std::vector<std::pair<ComputePipelineLookupKey, ComputePipelineCacheEntry>> entries;

    void Build();
    [[nodiscard]] bool Failed() const noexcept;
};

class PipelineCache : public VideoCommon::ShaderCache {
public:
    explicit PipelineCache(Tegra::MaxwellDeviceMemoryManager& device_memory_, const Device& device,
                           Scheduler& scheduler, DescriptorPool& descriptor_pool,
                           GuestDescriptorQueue& guest_descriptor_queue,
                           DescriptorBufferRing& descriptor_buffer_ring,
                           RenderPassCache& render_pass_cache, BufferCache& buffer_cache,
                           TextureCache& texture_cache, VideoCore::ShaderNotify& shader_notify_);
    ~PipelineCache();

    /// key_unchanged: no register the key reads changed since this cache's last lookup, which
    /// the caller made (EDEN_NX2_RENDER_UNLEND_FAST_DELTA).
    [[nodiscard]] GraphicsPipeline* CurrentGraphicsPipeline(bool key_unchanged = false);

    /// LICHII_OCCL_FLAG (lichii_occl_flag.h; right after the draw's pipeline is known): for a
    /// counted draw that writes no colour and whose pixel program can change nothing,
    /// `pipeline`'s flag variant once made and built; else `pipeline`. A flag variant passed in
    /// is first turned back into its own pipeline.
    [[nodiscard]] GraphicsPipeline* OcclFlagPipeline(GraphicsPipeline* pipeline,
                                                     const Tegra::Engines::Maxwell3D::Regs& regs,
                                                     bool allow_make);
    [[nodiscard]] u64 GraphicsLookups() const noexcept {
        return graphics_lookups;
    }
    /// Whether the last lookup kept the current pipeline without refreshing the key.
    [[nodiscard]] bool LastLookupKept() const noexcept {
        return last_lookup_kept;
    }

    [[nodiscard]] const DynamicFeatures& Features() const noexcept {
        return dynamic_features;
    }

    void TickFrame(bool allow_evict = true);

    /// EDEN_NX2_HEAVY_SKIP: a clear of these targets (0 = none) in the current frame.
    void NoteClear(u64 color_address, u64 depth_address);

    [[nodiscard]] ComputePipeline* CurrentComputePipeline(u64& native_key);
    /// EDEN_NX2_RENDER_UNLEND_DISPATCH, on the back: CurrentComputePipeline when it is a plain
    /// hit (the shader known, its entry built, no rebuild pending or due, no game hook acting);
    /// nullptr, having created or retired nothing, otherwise. A retire stamps GPURender's tick,
    /// which posted dispatches it has not recorded yet would outlive.
    [[nodiscard]] ComputePipeline* UnlentComputePipeline(u64& native_key);

    /// LICHII_DUMP_COMPUTE: writes a listed compute program's SPIR-V and shape to the log folder.
    void MaybeDumpCompute(const ComputePipelineCacheKey& key, const ShaderInfo* shader);

    /// Whether a Switch 2 dispatch whose compute pipeline is still building is skipped instead
    /// of waiting for the build, as native_async_draws decides for draws. Skipping leaves the
    /// dispatch's outputs as they are, which costs a frame of its work only when shaders wrote
    /// them before (a pass the game runs every frame); otherwise they would keep a clear value
    /// or whatever the guest left there, so those dispatches wait. A Bounded wait takes from the
    /// draws' budget.
    /// @param outputs_hold_gpu_data Every buffer byte the dispatch writes holds GPU writes, and
    ///                              every image level it writes holds storage writes.
    [[nodiscard]] bool SkipUnbuiltDispatch(ComputePipeline& pipeline, bool outputs_hold_gpu_data);

    void LoadDiskResources(u64 title_id, std::stop_token stop_loading,
                           const VideoCore::DiskResourceLoadCallback& callback);

    /// What a graphics warm-up entry came to: built, not buildable (a guess the translation
    /// rejects, which another warm-up would reject too), refused by the driver, or left out
    /// because the driver could crash on it (a vertex program that reads its position input).
    enum class WarmResult { Built, Unbuildable, DriverFailed, Skipped };

    /// Graphics pipeline libraries (EDEN_NX2_GPL): builds the pre-rasterization and fragment
    /// shader libraries of the pipeline `key` would make, on the calling thread, with no draw and
    /// no pipeline kept (for a warm-up). `pools` must be the calling thread's own. Unbuildable
    /// when the device has no libraries or the pipeline takes the monolithic route, DriverFailed
    /// when a library build failed.
    /// The key may hold a single stage (no partner): a vertex-only key builds just that vertex
    /// program's pre-rasterization library (vertex SPIR-V does not depend on the fragment
    /// stage); a fragment-only key builds just the fragment library, emitted as if the partner
    /// writes every varying (the common variant). The key's state (attribute types, render
    /// target formats, depth and raster state) is what the libraries are keyed and built with.
    WarmResult WarmGraphicsLibraries(ShaderPools& pools, const GraphicsPipelineCacheKey& key,
                                     std::span<Shader::Environment* const> envs);

private:
    /// In-flight asynchronous runtime graphics pipeline translation submitted from the GPU thread
    /// when the current draw may be skipped or timed-wait while unbuilt.
    struct AsyncRuntimeBuild {
        GraphicsPipelineCacheKey key{};
        std::unique_ptr<GraphicsEnvironments> environments;
        std::shared_ptr<AsyncTranslationActivity> activity;
        VideoCommon::ShaderJobHandle job;
        std::unique_ptr<GraphicsPipeline> pipeline;
        std::chrono::microseconds gpu_setup_us{0};
        std::chrono::microseconds stage_translate_worker_us{0};
        std::chrono::steady_clock::duration translate_wait{};
        VideoCommon::EvictedPointerSlots::Slots keep_pointers;
        VideoCommon::DepthFeedback depth_feedback{VideoCommon::DepthFeedback::None};
        size_t snapshot_bytes{};
        bool requires_synchronous_retry{false};
        bool evicted{false};
    };

    [[nodiscard]] GraphicsPipeline* CurrentGraphicsPipelineSlowPath();
    /// LICHII_OCCL_FLAG: full's flag variant, translated now (one a frame) from the draw's
    /// environments; null when not available yet.
    GraphicsPipeline* FindOrMakeOcclFlag(GraphicsPipeline& full);
    u64 occl_made_frame{~u64{0}};

    /// CurrentGraphicsPipeline by the key alone.
    [[nodiscard]] GraphicsPipeline* LookupGraphicsPipeline(bool key_unchanged);

    /// The translation of a SamplesRectTextures pipeline for the textures bound now, made when
    /// there is none. Null when its build is pending and the draw is skipped.
    [[nodiscard]] GraphicsPipeline* PipelineForRectTextures(GraphicsPipeline* pipeline);

    [[nodiscard]] bool SkipPendingMeshDraw() const;

    /// Evaluates whether the current draw waits, timed-waits, or skips when its pipeline is
    /// unbuilt. Pass `nullptr` before translation when mesh storage-write metadata is unknown.
    [[nodiscard]] NativeDrawAction EvaluatePendingDrawAction(
        const GraphicsPipeline* pipeline) noexcept;

    /// Returns `pipeline` when it is built or its draw must wait for it, nullptr when the draw
    /// may be skipped while it builds (asynchronous shaders, CanDiscardPendingDraw, heavy skip).
    [[nodiscard]] GraphicsPipeline* BuiltPipeline(GraphicsPipeline* pipeline);

    /// EDEN_NX2_HEAVY_SKIP: the current draw's render target was also drawn to in one of the two
    /// frames before this one, so it is redrawn every frame and a skipped draw only shows for a
    /// moment. A target drawn once (a baked texture) would keep the missing draw.
    [[nodiscard]] bool CurrentTargetIsRedrawn();

    /// Whether the current draw may be skipped while its pipeline is unbuilt: CanDiscardPendingDraw
    /// with the native depth-tested rule, for `native` draws handled in `mode`.
    [[nodiscard]] bool CanDiscardCurrentDraw(bool native, NativePendingMode mode) const;

    /// A pipeline translated and built on a worker from detached environments (asynchronous
    /// translation), with the environments its translation answered from.
    struct AsyncTranslation {
        std::unique_ptr<GraphicsPipeline> pipeline;
        std::shared_ptr<GraphicsEnvironments> envs;

        void Build() {
            pipeline->Build();
        }
        [[nodiscard]] bool Failed() const noexcept {
            return pipeline->Failed();
        }
    };

    /// Whether the current draw, whose pipeline is new, may be skipped while a worker makes it.
    [[nodiscard]] bool CanSkipNewPipelineDraw() const;

    /// Starts translating the current key's pipeline on a worker; false when it can't be.
    bool StartAsyncTranslation();

    /// The finished translation's pipeline when every answer it gave still holds, else null (the
    /// pipeline is then made here). Stores it in the disk cache as a new pipeline is.
    std::unique_ptr<GraphicsPipeline> AdoptAsyncTranslation(AsyncTranslation& result);

    /// Logs the asynchronous translations every 10 s.
    void LogAsyncTranslations();

    enum class AsyncSubmitResult {
        Submitted,
        DeferredQueueFull,
        Unsupported,
    };

    /// Queues translation and creation of `graphics_key` onto `shader_jobs` after snapshotting
    /// live Maxwell3D/cbuf state on the GPU thread.
    AsyncSubmitResult StartAsyncGraphicsPipeline(
        const VideoCommon::EvictedPointerSlots::Slots* keep_pointers, bool evicted = false);

    /// Finalizes a ready `AsyncRuntimeBuild` into `graphics_cache` and queues disk serialization.
    GraphicsPipeline* HarvestAsyncRuntimeBuild(AsyncRuntimeBuild& entry);

    /// Harvests every completed entry in `async_runtime_builds`.
    void HarvestReadyAsyncGraphicsBuilds();

    /// Completes and harvests all pending async runtime builds before shutting down `shader_jobs`.
    void DrainAsyncRuntimeBuilds();

    void ApplyKeepPointers(GraphicsEnvironments& environments, const GraphicsPipelineCacheKey& key,
                           const VideoCommon::EvictedPointerSlots::Slots* keep_pointers) const;

    [[nodiscard]] bool TryFlushTexturePoolForWorkers(
        GraphicsEnvironments& environments, const GraphicsPipelineCacheKey& key,
        std::shared_ptr<const std::vector<u8>>* tex_pool_snapshot = nullptr) const;

    void FinalizeGraphicsSerialization(const GraphicsPipelineCacheKey& key,
                                       const GraphicsPipeline* pipeline,
                                       GraphicsEnvironments& environments);

    /// How native work with an unbuilt pipeline is handled: native_async_draws, or Skip with
    /// EDEN_NX2_ASYNC_DISCARD=1.
    [[nodiscard]] NativePendingMode NativeMode() const;

    /// Logs the bounded waits' time every 10 s.
    void LogBoundedWaits();

    /// With `keep_pointers`, the slots an evicted pipeline of this key bound stay storage buffer
    /// pointers whatever they hold now. `evicted`: a pipeline of this key was evicted.
    std::unique_ptr<GraphicsPipeline> CreateGraphicsPipeline(
        const VideoCommon::EvictedPointerSlots::Slots* keep_pointers, bool evicted);

    /// Builds the current key's pipeline again from what an evicted one kept, without translating
    std::unique_ptr<GraphicsPipeline> RebuildGraphicsPipeline(KeptGraphicsStages kept);

    /// Logs a kept pointer slot (an index of keep_pointers) that this translation would otherwise
    /// have classified as no pointer: null, unmapped, or out of range right now.
    void WarnKeptPointer(size_t program, u64 slot) const;

    [[nodiscard]] VideoCommon::DepthFeedback CurrentDepthFeedback() const noexcept;

    /// Shader cache v2, run-time misses: the stages translated at once on shader_jobs' CPU workers
    /// while the GPU thread waited (VideoCommon::TranslateStages)
    struct ParallelTranslation {
        std::chrono::nanoseconds wait{};   ///< On the GPU thread
        std::chrono::nanoseconds stages{}; ///< The stages' translations together
        size_t count{};
    };

    struct GraphicsStages;
    /// Translates a graphics pipeline's programs and works out each stage's runtime info (the
    /// work before SPIR-V emission); false when the pipeline is skipped, its draws dropped. With
    /// `parallel` and `stage_pools`, the stages translate at once on shader_jobs, each in IR pools
    /// added to `stage_pools`, which must outlive `out`.
    bool TranslateGraphicsStages(ShaderPools& pools, const GraphicsPipelineCacheKey& key,
                                 std::span<Shader::Environment* const> envs, GraphicsStages& out,
                                 bool reference_spirv, ParallelTranslation* parallel = nullptr,
                                 std::vector<std::shared_ptr<ShaderPools>>* stage_pools = nullptr);

    /// Builds the pipeline as a job of shader_jobs with build_in_parallel, else leaves it for the
    /// caller's Build() (see BuildQueue). With `parallel` the stages translate at once on
    /// shader_jobs, each in IR pools of its own; their environments must be safe to read from those
    /// threads. With `libraries_only`, `warm_skipped` (when set) tells a pipeline left out on
    /// purpose (a vertex program that reads its position input) from one that cannot be built.
    std::unique_ptr<GraphicsPipeline> CreateGraphicsPipeline(
        ShaderPools& pools, const GraphicsPipelineCacheKey& key,
        std::span<Shader::Environment* const> envs, PipelineStatistics* statistics,
        bool build_in_parallel, std::shared_ptr<ShaderPools> emit_pools = nullptr,
        ParallelTranslation* parallel = nullptr,
        std::array<std::vector<u32>, 5>* spirv_out = nullptr, bool libraries_only = false,
        bool* warm_skipped = nullptr, bool* retryable_failure = nullptr);

    /// Released IR pools for a build, or new ones
    [[nodiscard]] std::shared_ptr<ShaderPools> TakeSparePools();
    /// Releases the pools' contents and keeps a few for later builds
    void ReturnPools(std::shared_ptr<ShaderPools> pools);

    [[nodiscard]] bool StaleNullPointerSlot(const ComputePipelineCacheEntry& entry) const;
    /// The lookup key of the current dispatch's pipeline.
    [[nodiscard]] ComputePipelineLookupKey DispatchLookupKey(
        const ComputePipelineCacheKey& key) const;

    /// Translates the current compute program, binding the pointers in keep_pointers whatever
    /// their slots hold now (see GenericEnvironment::KeepStoragePointers)
    ComputePipelineCacheEntry CreateComputePipeline(const ComputePipelineCacheKey& key,
                                                    const ShaderInfo* shader,
                                                    std::span<const u64> keep_pointers = {});

    /// Builds the pipeline as CreateGraphicsPipeline does. With `emit_pools`, which `pools` must
    /// be, the SPIR-V is emitted by the CPU stage of the pipeline's job, which takes the pools and
    /// the program. A shared-layout boot probe defers layout-dependent programs after flow analysis.
    ComputePipelineCacheEntry CreateComputePipeline(ShaderPools& pools,
                                                     const ComputePipelineLookupKey& lookup,
                                                     Shader::Environment& env,
                                                     PipelineStatistics* statistics,
                                                     bool build_in_parallel,
                                                     std::shared_ptr<ShaderPools> emit_pools = nullptr,
                                                     std::vector<u32>* spirv_out = nullptr,
                                                     bool defer_local_memory = false);

    /// Where CreateGraphicsPipeline and CreateComputePipeline build; `cpu_bytes` estimates the
    /// IR a deferred emission holds
    [[nodiscard]] PipelineBuildQueue BuildQueue(bool build_in_parallel, u64 cpu_bytes = 0);

    /// Whether the device can build a cached graphics pipeline of this key: its dynamic state
    /// and provoking vertex must match the device's
    [[nodiscard]] bool KeyFitsDevice(const GraphicsPipelineCacheKey& key) const;

    /// The boot load of the v2 cache (LoadDiskResources): `log` read, its records built as jobs
    /// of shader_jobs. Without `build_at_boot` it builds, prebuilds and lowers again nothing.
    void LoadPipelinesV2(u64 title_id,
                         std::shared_ptr<const VideoCommon::ShaderCacheV2::LogFile> log,
                         std::stop_token stop_loading,
                         const VideoCore::DiskResourceLoadCallback& callback,
                         std::chrono::steady_clock::time_point load_begin, bool precache,
                         bool build_at_boot);

    /// Reads a v2 graphics record and translates its pipeline, left for Build(). Null when it
    /// doesn't translate, `incomplete` when the record lacks a value the translation reads.
    /// Throws std::ios_base::failure for a record it can't read.
    std::unique_ptr<GraphicsPipeline> TranslateCachedGraphics(std::span<const u8> payload,
                                                              const GraphicsPipelineCacheKey& key,
                                                              PipelineStatistics* statistics,
                                                              bool& incomplete);

    /// Cancels the v2 prebuild and waits for its running stages
    void StopBackgroundJobs();

    /// lichii-arc zone prewarm (LICHII_ZONE_PREWARM): cached graphics records left for their
    /// first draw, by key hash, queued for a background build when the guest reads a game file
    /// that earlier sessions' shader provenance ties to them.
    struct ZoneRecord {
        GraphicsPipelineCacheKey key;
        u64 record_key{};
        u64 offset{};
        u64 payload_size{};
        std::vector<u8> payload;
    };
    struct ZoneState {
        std::mutex mutex;
        bool active{};
        PipelineCache* cache{};
        std::unordered_map<u64, ZoneRecord> records;
        size_t queued{};
    };
    static void OnGameFile(const std::shared_ptr<ZoneState>& zone, const std::string& file);
    void StopZonePrewarm();
    struct PrecompiledRecord;

    /// The compute counterpart of CreatePrecompiledGraphicsPipeline: an entry without a
    /// pipeline when the key is not precompiled or its answers differ. A key may have several
    /// records (storage pointer states): the first whose answers hold is used (set to `matched`).
    ComputePipelineCacheEntry CreatePrecompiledComputePipeline(
        const ComputePipelineCacheKey& key, VideoCommon::ComputeEnvironment& env,
        const PrecompiledRecord** matched = nullptr);

    /// Returns true when the file was written and replaced the previous one.
    /// Returns true when the file was written and replaced the previous one. `whole`, if given,
    /// says whether what was written holds all of the cache: false after a build overtook the
    /// read (VK_INCOMPLETE) and the smaller cache the driver returned was written instead.
    bool SerializeVulkanPipelineCache(const std::filesystem::path& filename,
                                      const vk::PipelineCache& pipeline_cache, u32 cache_version,
                                      bool* whole = nullptr, bool after_boot_builds = false);

    /// Sets vulkan_pipeline_cache_restored when the file's contents were read back.
    vk::PipelineCache LoadVulkanPipelineCache(const std::filesystem::path& filename,
                                              u32 expected_cache_version);

    void QueueVulkanPipelineCacheFlush();

    /// Queues one write of the driver pipeline cache file on the serialization thread, with no
    /// throttle, or writes it now where reading the cache during a build crashes. For the end of
    /// a precache: its builds never reach the timed flush, which counts only pipelines built
    /// during play. `after_save` runs once the file was written, never when the write failed.
    void QueueVulkanPipelineCacheSave(std::function<void()> after_save = {});

    /// One build of the shader precache: a compute pipeline built and destroyed
    struct PrecacheJob {
        /// Translates the pipeline and returns its build, which is true when it built (the job's
        /// CPU and driver stages)
        Common::UniqueFunction<Common::UniqueFunction<bool>> translate;
        u64 cpu_bytes{};
    };

    /// Shader precache before the game starts (precache_shaders), on every CPU thread: the compute
    /// programs of the title's precache file (made from the game files, missing reads guessed) are
    /// built, then thrown away. They only fill the driver's shader cache, so a later build of the
    /// same pipeline finds the driver's work done. The cached graphics pipelines the boot skipped
    /// are the background prebuild's. Reports progress through `callback` and returns when it is
    /// done, skipped from the loading screen or the load is stopped.
    void PrecacheShaders(u64 title_id, std::stop_token stop_loading,
                         const VideoCore::DiskResourceLoadCallback& callback);

    /// Builds and drops every pipeline of the game's precompiled file (written offline by
    /// tools/nx2-precompile), so the driver's own cache holds them before they are first drawn.
    /// Draws never use these pipelines: they build their own from the guest's shaders and find the
    /// driver's compiled code. Runs once per precompiled file, driver and emulator build.
    void PreparePrecompiled(const std::filesystem::path& base_dir, std::stop_token stop_loading,
                            const VideoCore::DiskResourceLoadCallback& callback);

    /// The shader infos and SPIR-V the preparation step kept for the precompiled pipelines
    /// (precompiled_infos.fork-v<N>.bin, written for the file, driver and build of `stamp`), and
    /// the precompiled file's environment index; false when there are none for this stamp.
    bool LoadPrecompiledInfos(const std::filesystem::path& precompiled,
                              const std::filesystem::path& infos, const std::string& stamp);

    /// A precompiled pipeline for the current key, drawn with the shader infos the preparation
    /// step kept while a worker builds it from the SPIR-V it kept (or, without it, translates
    /// the recorded environments): the GPU thread checks that the game's state now answers the
    /// recorded environments' questions as they were answered (FileEnvironment::AnswersHoldFor),
    /// so the kept translation is the one the game's state would give, instead of translating.
    /// Null when the key is not precompiled, its answers differ, or its infos are missing.
    std::unique_ptr<GraphicsPipeline> CreatePrecompiledGraphicsPipeline(
        GraphicsEnvironments& environments);

    /// EDEN_NX2_PRECOMPILED_AUDIT=1: a precompiled pipeline just created is also translated from
    /// the game's state, on the GPU thread, and its SPIR-V and infos compared with the kept ones
    /// (counted in the 10 s report, the first differences logged). Slow: a check of the
    /// relational answers (FileEnvironment::AnswersHoldFor), not for play. A compute pipeline
    /// passes the record it was made from.
    void AuditPrecompiled(std::span<Shader::Environment* const> envs, bool compute,
                          u64 key_hash, const PrecompiledRecord* record = nullptr);

    /// The current pipeline was precompiled and its build failed (its translation did not give
    /// the infos it was drawn with): replaced by one translated from the game's state.
    GraphicsPipeline* ReplaceFailedPrecompiled();

    struct PrecompiledRecord {
        std::array<u32, 5> envs{};  ///< The precompiled file's environments, in stage order
        u8 env_count{};
        std::array<u32, 5> infos{}; ///< Per pipeline stage: an info blob, ~0U for none
        std::array<u32, 5> spirv{}; ///< Per pipeline stage: a SPIR-V blob (zstd), ~0U for none
    };
    std::unordered_map<u64, PrecompiledRecord> precompiled_records; ///< By key hash
    /// By key hash; a compute key has a record for each storage pointer state it was prepared in
    std::unordered_multimap<u64, PrecompiledRecord> precompiled_compute_records;
    std::vector<std::pair<u64, u64>> precompiled_env_index;         ///< Offset, size
    std::vector<std::pair<u64, u32>> precompiled_info_blobs;        ///< Offset, size (all blobs)
    std::filesystem::path precompiled_path;
    std::filesystem::path precompiled_infos_path;
    std::ifstream precompiled_file;       ///< GPU thread only
    std::ifstream precompiled_infos_file; ///< GPU thread only
    std::unordered_set<u64> precompiled_rejected; ///< Keys whose precompiled build failed

    /// Native pipelines: the key without state that cannot change the pipeline (see
    /// FixedPipelineState::CanonicalizeNative).
    void CanonicalizeNativeKey(GraphicsPipelineCacheKey& key,
                               std::span<const Shader::Environment* const> envs) const noexcept;

    /// Native vertex programs found to load attributes their header does not list: their keys
    /// keep every attribute type.
    bool IsUnmaskedVertexProgram(u64 hash) const {
        if (!any_unmasked_vertex_program.load(std::memory_order_acquire)) {
            return false;
        }
        std::scoped_lock lock{unmasked_mutex};
        return unmasked_vertex_programs.contains(hash);
    }
    mutable std::mutex unmasked_mutex;
    std::unordered_set<u64> unmasked_vertex_programs;
    std::atomic<bool> any_unmasked_vertex_program{};
    std::atomic<u32> unmasked_generation{}; ///< Programs added to unmasked_vertex_programs

    /// The graphics part of the shader precache, after PrecacheShaders' builds: the vertex and
    /// fragment programs of the title's warm-graphics.bin (made from the game files, missing
    /// reads guessed; needs graphics pipeline libraries) are built as single-stage libraries on
    /// `num_threads` threads, then released, unless a matching marker says they were built. The
    /// driver's cache keeps them, so a later pipeline with those stages costs a link. The file is
    /// streamed (it can be 1.5 GB). Reports progress through `callback` after `done_before` of
    /// `total_before` builds; returns how many it built, and sets `skipped` when it was skipped
    /// from the loading screen.
    size_t PrecacheGraphicsWarm(u64 title_id, size_t num_threads, size_t done_before,
                                size_t total_before, std::stop_token stop_loading,
                                const VideoCore::DiskResourceLoadCallback& callback,
                                bool& skipped);

    const Device& device;
    Scheduler& scheduler;
    DescriptorPool& descriptor_pool;
    GuestDescriptorQueue& guest_descriptor_queue;
    DescriptorBufferRing& descriptor_buffer_ring;
    RenderPassCache& render_pass_cache;
    BufferCache& buffer_cache;
    TextureCache& texture_cache;
    VideoCore::ShaderNotify& shader_notify;
    bool use_asynchronous_shaders{};
    bool use_vulkan_pipeline_cache{};
    /// Whether this boot's Vulkan pipeline cache started from the saved file, not empty
    bool vulkan_pipeline_cache_restored{};
    std::unique_ptr<Common::ThreadWorker> fragment_library_workers;
    /// Cached per-stage shader libraries shared across fast-linked graphics pipelines.
    /// Declared before `shader_jobs` and the pipeline maps so it outlives every pipeline.
    GraphicsPipelineLibraryCache graphics_libraries;
    /// The pipelines' builds, the prebuild and the precache. Declared before the pipelines, whose
    /// builds it runs.
    std::optional<VideoCommon::ShaderJobScheduler> shader_jobs;
    /// IR of the pipelines whose job emits their SPIR-V
    QueuedIrBudget queued_ir{VideoCommon::DefaultShaderJobBudget()};
    std::optional<ScheduledPrebuild<GraphicsPipelineCacheKey, GraphicsPipeline>> scheduled_prebuild;
    std::shared_ptr<ZoneState> zone_prewarm;
    /// New pipelines of skippable draws, translated and built on workers while their draws are
    /// skipped (EDEN_NX2_ASYNC_TRANSLATE=0 translates them on the GPU thread as before).
    std::optional<ScheduledPrebuild<GraphicsPipelineCacheKey, AsyncTranslation>> async_translations;
    struct {
        u64 started{};
        u64 adopted{};
        u64 changed{};  ///< Finished, but an answer no longer held: made on the GPU thread
        std::map<std::string_view, u64> changed_by; ///< By the kind of answer
        u64 failed{};   ///< Did not translate or build on the worker
        u64 skipped{};  ///< Draws skipped while their pipeline was made on a worker
        u64 waited{};   ///< Draws that could not be skipped and waited for the worker
    } async_stats;
    std::chrono::steady_clock::time_point async_stats_logged{};
    std::optional<ScheduledPrebuild<ComputePipelineCacheKey, ComputePrebuildBatch>>
        scheduled_compute_prebuild;
    /// When the boot load that started the background prebuild began, until the prebuild is done
    std::optional<std::chrono::steady_clock::time_point> prebuild_load_begin;

    GraphicsPipelineCacheKey graphics_key{};
    /// Native titles: the state as the registers give it. FixedPipelineState refreshes some fields
    /// only when they are dirty, so graphics_key.state is a canonical copy made for each draw.
    FixedPipelineState native_state{};
    GraphicsPipeline* current_pipeline{};
    /// Native mesh draws' vertex input, lent by the first key of each pipeline
    MeshVertexInputs<GraphicsPipelineCacheKey> mesh_vertex_inputs;
    /// mesh_vertex_inputs holds the mesh pipelines the boot load built
    bool mesh_vertex_inputs_seeded{};
    /// graphics_key holds vertex input another key lent it instead of the registers'
    bool vertex_input_lent{};
    u64 graphics_lookups{};
    bool last_lookup_kept{};

    /// See RoomForUnusedPipeline. Called from the workers.
    bool HasRoomForUnusedPipeline() const;

    /// Destroys graphics pipelines unused for a while, once the GPU is done with them.
    void EvictUnusedPipelines();
    u64 frame_count{};
    /// Wait budget of native draws for unbuilt pipelines left in this frame, in microseconds
    /// (native_async_draws = Bounded). Only touched on the GPU thread; reset in TickFrame.
    s64 native_wait_budget_us{8000};
    s64 native_wait_used_us{}; ///< Budget spent since the last 10 s log line.
    /// Intel Arc: cap for native draws the heuristic keeps (no depth, <= 6 vertices, usually
    /// full-screen passes). On Intel's Windows driver a Switch 2 pipeline can take seconds to
    /// build; waiting on it unbounded froze Ocarina of Time for up to 20 s. Reset in TickFrame.
    s64 native_hard_wait_budget_us{};
    s64 native_hard_wait_cap_us{}; ///< 0 = unbounded (upstream behaviour)
    s64 native_hard_wait_used_us{};
    u64 native_hard_wait_skips{};

    struct TargetFrames {
        u64 last;     ///< Last frame the target was drawn to
        u64 previous; ///< The frame before that one it was drawn to
    };
    std::unordered_map<u64, TargetFrames> target_frames; ///< Render target key -> frames
    u64 last_target_key{~0ULL};
    u64 last_target_frame{~0ULL};
    bool last_target_redrawn{};
    enum class TargetReason { Redrawn, NotCleared, NewTarget };
    TargetReason last_target_reason{TargetReason::NotCleared};
    std::unordered_map<u64, u64> cleared_frames; ///< Target address -> last frame it was cleared
    /// GPU thread time left in this frame for translating new graphics pipelines whose draws may
    /// be skipped, in microseconds; reset in TickFrame.
    s64 new_pipeline_budget_us{};
    u64 deferred_new_pipelines{}; ///< New pipelines left for a later frame by that budget
    /// Load hold: while on, draws and dispatches wait for unbuilt pipelines instead of being
    /// skipped, so a scene's first frame is drawn whole. On from boot, and from a frame that
    /// asks for load_hold_pipelines new unbuilt pipelines while the last second made
    /// load_hold_texture_bytes of new textures, until a frame that asks for fewer.
    /// EDEN_NX2_LOAD_HOLD_PIPELINES sets the count (default 8; 0 turns the hold off),
    /// EDEN_NX2_LOAD_HOLD_MIB the textures (default 96).
    bool load_hold{};
    u32 load_hold_pipelines{};
    u64 load_hold_texture_bytes{};
    u64 load_hold_begin_frame{};
    std::unordered_set<u64> new_pending_this_frame; ///< Key hashes of this frame's new unbuilt pipelines
    /// Counts a new pipeline this frame's draw found unbuilt, and starts the hold at the count.
    void NoteNewPendingPipeline(u64 key_hash);
    std::unordered_set<u64> logged_waited_draws; ///< Pipelines whose waiting draw was logged
    std::deque<std::pair<u64, std::unique_ptr<GraphicsPipeline>>> evicted_pipelines; ///< (tick, pipeline)
    std::unordered_set<u64> used_and_evicted; ///< Key hashes of pipelines used this session, evicted since
    std::unordered_set<u64> evicted_hashes;   ///< Key hashes of evicted pipelines not created again
    std::unordered_set<u64> synchronous_runtime_retries;
    VideoCommon::EvictedPointerSlots evicted_pointer_slots;
    /// The SPIR-V and stage infos of evicted pipelines, which build them again when used again
    VideoCommon::BoundedStore<GraphicsPipelineCacheKey, KeptGraphicsStages> kept_stages{0};
    u64 rebuilt_from_kept{};  ///< Since the last eviction
    u64 translated_again{};   ///< Evicted pipelines translated again since the last eviction

    ::Common::unordered_map<ComputePipelineLookupKey, ComputePipelineCacheEntry> compute_cache;
    /// Replaced compute pipelines, destroyed once the GPU and their queued build are done with
    /// them (tick, pipeline)
    std::deque<std::pair<u64, std::unique_ptr<ComputePipeline>>> retired_compute_pipelines;
    ::Common::unordered_map<GraphicsPipelineCacheKey, std::unique_ptr<GraphicsPipeline>> graphics_cache;
    ::Common::unordered_map<GraphicsPipelineCacheKey, std::unique_ptr<AsyncRuntimeBuild>>
        async_runtime_builds;
    size_t pending_async_snapshot_bytes{};

    ShaderPools main_pools;
    std::mutex spare_pools_mutex;
    std::vector<std::shared_ptr<ShaderPools>> spare_pools;

    Shader::Profile profile;
    Shader::HostTranslateInfo host_info;
    VideoCommon::StageCache stage_cache;

    std::filesystem::path pipeline_cache_filename;

    /// Key hashes of the graphics pipelines in the disk cache. Only those a recent session used
    /// (used_pipelines) are built at boot; the rest are built when first needed, and not stored
    /// again. Each built pipeline holds driver memory (title 1: 6.5k cached, a quarter used).
    std::unordered_set<u64> disk_pipelines;
    /// Key hashes of disk records the background prebuild found lacking a value the translator
    /// reads: the pipeline built when first needed is recorded again and supersedes the record.
    std::unordered_set<u64> incomplete_prebuilds;
    std::mutex incomplete_prebuilds_mutex;
    std::unordered_map<u64, u8> used_pipelines; ///< Key hash -> sessions since it was last used
    std::unordered_map<u64, u8> used_compute_pipelines; ///< Compute key hash -> sessions since used
    std::unordered_set<const GraphicsPipeline*> used_this_session;
    std::unordered_set<u64> used_compute_this_session;
    std::chrono::steady_clock::time_point used_pipelines_saved{};
    void SaveUsedPipelines();

    /// The cache pipeline_cache_filename names, and this session's Used record
    std::unique_ptr<VideoCommon::ShaderCacheV2::Cache> cache_v2;
    /// Its driver layer, where the device has VK_KHR_pipeline_binary
    std::unique_ptr<PipelineBinaries> pipeline_binaries;
    u64 used_session_key{};
    u64 used_session_time{};

    std::filesystem::path vulkan_pipeline_cache_filename;
    vk::PipelineCache vulkan_pipeline_cache;
    /// LICHII_OCCL_FLAG's pipeline variants build into this session-only cache: in the persistent
    /// one they marked a multi-gigabyte Intel cache changed, and its rewrite at exit took longer
    /// than the frontend waits for the emulation thread.
    vk::PipelineCache occl_flag_pipeline_cache;
    std::once_flag occl_flag_pipeline_cache_once;
    /// lichii-arc: size of the Vulkan pipeline cache as last read from or written to disk
    /// (LICHII_BIG_PIPELINE_CACHE=1 skips a session-end write of an unchanged cache).
    std::atomic<size_t> vulkan_cache_bytes_on_disk{};
    size_t pipelines_since_flush{};
    std::chrono::steady_clock::time_point last_flush{};
    std::atomic<size_t> last_cache_size{};
    std::atomic_bool flush_in_flight{};

    /// Requested first when the cache is destroyed, to stop a rewrite of the disk cache: Android
    /// and lichii_cmd load with a stop token that never stops
    std::stop_source serialization_stop;
    Common::ThreadWorker serialization_thread;
    DynamicFeatures dynamic_features;
};

} // namespace Vulkan
