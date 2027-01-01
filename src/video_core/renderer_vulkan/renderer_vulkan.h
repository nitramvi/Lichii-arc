// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/lichii_shutdown_stamp.h"
#include <chrono>

#include <memory>
#include <string>
#include <variant>

#include "common/dynamic_library.h"
#include "video_core/host1x/gpu_device_memory_manager.h"
#include "video_core/renderer_base.h"
#include "video_core/renderer_vulkan/present/filters.h"
#ifdef HAS_LSFG
#include "video_core/renderer_vulkan/present/frame_gen.h"
#endif
#include "video_core/renderer_vulkan/vk_blit_screen.h"
#include "video_core/renderer_vulkan/vk_present_manager.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_state_tracker.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"
#include "video_core/renderer_vulkan/vk_turbo_mode.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"
#if defined(EGLANTINE_STREAMLINE) && !defined(HAS_LSFG)
#include "video_core/vulkan_common/streamline.h"
#endif

namespace Core::Memory {
class Memory;
}

namespace Tegra {
class GPU;
}

#ifdef LICHII_ENABLE_VTX_HLE
namespace Vulkan::Nvn {
class Context;
}
#endif

namespace Vulkan {

/// Returns the device the settings choose, or the first one if the saved index is out of range.
/// @throw Exception if there is no device.
VkPhysicalDevice SelectPhysicalDevice(const vk::Instance& instance);

Device CreateDevice(const vk::Instance& instance, const vk::InstanceDispatch& dld,
                    VkSurfaceKHR surface);

class RendererVulkan final : public VideoCore::RendererBase {
public:
    explicit RendererVulkan(Core::Frontend::EmuWindow& emu_window,
                            Tegra::MaxwellDeviceMemoryManager& device_memory_, Tegra::GPU& gpu_,
                            std::unique_ptr<Core::Frontend::GraphicsContext> context_);
    ~RendererVulkan() override;

    void Composite(std::span<const Tegra::FramebufferConfig> framebuffers) override;

    std::vector<u8> GetAppletCaptureBuffer() override;

#ifdef LICHII_ENABLE_VTX_HLE
    [[nodiscard]] VideoCommon::Nvn::Sink* NvnSink() override;
#endif

    VideoCore::RasterizerInterface* ReadRasterizer() override {
        return &rasterizer;
    }

    [[nodiscard]] std::string GetDeviceVendor() const override {
        return device.GetDriverName();
    }

    [[nodiscard]] VideoCore::FrameGenStatus GetFrameGenStatus() const override {
#ifdef HAS_LSFG
        return frame_gen.CurrentStatus();
#else
#ifdef EGLANTINE_STREAMLINE
        if (Streamline::FrameGenActive()) {
            return {.state = VideoCore::FrameGenState::NvidiaFrameGen};
        }
#endif
        return {.state = VideoCore::FrameGenState::UnsupportedBuild};
#endif
    }

#ifdef EGLANTINE_STREAMLINE
    [[nodiscard]] VideoCore::DlssStatus GetDlssStatus() const override;
#endif

    [[nodiscard]] std::vector<std::string> DescribeMemory() const override {
        return Vulkan::DescribeMemory(device);
    }

    void RequestGpuBusySample() override {
        scheduler.RequestGpuBusySample();
    }

    [[nodiscard]] std::optional<double> GetGpuBusyMs() const override {
        return scheduler.GpuBusyMs();
    }

    // Enhanced platform-specific initialization
    void InitializePlatformSpecific();

private:
    Common::DkbFrameTrace::RateLimit trace_cpu_rate;
    std::chrono::steady_clock::time_point trace_last_frame{};
    u64 trace_frame{};

    void InterpolateFrames(Frame* prev_frame, Frame* curr_frame);
    Frame* previous_frame = nullptr;  // Store the previous frame for interpolation
    VkCommandBuffer BeginSingleTimeCommands();
    void EndSingleTimeCommands(VkCommandBuffer command_buffer);
    void Report() const;
    /// The surface the swapchain is made for, once the device exists.
    VkSurfaceKHR PresentationSurface();

    /// The encoding and luminances this frame is presented with; picks the swapchain format
    /// again when the HDR settings or the monitor's state changed.
    HdrPresent UpdateHdrPresent();
    /// SDR, with the luminances the game was told: screenshots and captures tone map HDR layers.
    HdrPresent CaptureHdrPresent() const;

    vk::Buffer RenderToBuffer(std::span<const Tegra::FramebufferConfig> framebuffers,
                              const Layout::FramebufferLayout& layout, VkFormat format,
                              VkDeviceSize buffer_size);
    void RenderScreenshot(std::span<const Tegra::FramebufferConfig> framebuffers);
    /// lichii-arc diagnostics: keeps the last seconds of presented frames, written on a mark.
    void RecordDiagRing(std::span<const Tegra::FramebufferConfig> framebuffers);
    void DumpDiagRing(u32 mark);
    void RenderAppletCaptureLayer(std::span<const Tegra::FramebufferConfig> framebuffers);

    std::vector<Tegra::FramebufferConfig> applet_capture_layers;
    std::vector<Tegra::FramebufferConfig> screenshot_layer_scratch;

    Tegra::MaxwellDeviceMemoryManager& device_memory;
    Tegra::GPU& gpu;

    std::shared_ptr<Common::DynamicLibrary> library;
    vk::InstanceDispatch dld;
#ifdef EGLANTINE_STREAMLINE
    bool streamline_started; ///< NVIDIA Streamline starts before the instance.
#endif

    // Keep original handles for compatibility with existing code
    vk::Instance instance;

    vk::DebugUtilsMessenger debug_messenger;
    vk::DebugUtilsMessenger address_messenger;

    vk::SurfaceKHR surface;

    Common::ShutdownStamp stamp_device{"Vulkan device"};
    Device device;
    Common::ShutdownStamp stamp_allocator{"memory allocator"};
    MemoryAllocator memory_allocator;
    StateTracker state_tracker;
    Common::ShutdownStamp stamp_scheduler{"scheduler"};
    Scheduler scheduler;
    Common::ShutdownStamp stamp_present{"swapchain, present and blits"};
    Swapchain swapchain;
    PresentManager present_manager;
    // Shared by the swapchain and capture blit screens; the applet keeps its own because it is
    // always Bilinear and must not clear a display refusal.
    ScalingFilterFallback display_filter_fallback{};
    ScalingFilterFallback applet_filter_fallback{};
    BlitScreen blit_swapchain;
    BlitScreen blit_capture;
    BlitScreen blit_applet;
    BlitScreen blit_ring;
    Common::ShutdownStamp stamp_rasterizer{"rasterizer (texture, buffer and pipeline caches)"};
    RasterizerVulkan rasterizer;
    Common::ShutdownStamp stamp_frames{"frames and frame generation"};
#ifdef HAS_LSFG
    FrameGen frame_gen;
#endif
    std::optional<TurboMode> turbo_mode;
#ifdef LICHII_ENABLE_VTX_HLE
    std::unique_ptr<Nvn::Context> nvn_context;
#endif

    Frame applet_frame;

    u64 output_format_key{~u64{}};
    u32 output_luminance_key{};
    VkSurfaceFormatKHR output_format{};
    f32 output_reference_white{};
    f32 output_peak{};

    // DrawToFrame recreates the image when the layout size or format changes.
    Frame screenshot_frame{};

    // lichii-arc diagnostics frame ring (Common::LichiiDiag::RingEnabled).
    Frame ring_frame{};
    vk::Buffer ring_buffer;
    u32 ring_slots{};
    u32 ring_next{};
    u32 ring_filled{};
    std::vector<std::chrono::steady_clock::time_point> ring_times;
};

} // namespace Vulkan
