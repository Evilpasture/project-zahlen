// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/OpenGLHacks/HostBlit.hpp"
#include "render/PresentationSurface.hpp"
#include "render/RenderInternal.hpp"
#include "vulkan/DeviceDiagnostics.hpp"
#include "vulkan/VulkanLog.hpp"
#include "vulkan/diagnostics/GPUDiagnostics.hpp"
#include "vulkan/diagnostics/GpuProfiler.hpp"
#include <core/Error.hpp>
#include <Zahlen/Log.hpp>
#include <cstdlib>
#include <vector>

namespace ZHLN::Renderer {

namespace {

auto GetPlatformInstanceExtensions(const PresentationTarget& target) noexcept -> std::expected<Vk::ExtensionResult, ErrorCode> {
    auto builder = Vk::ExtensionBuilder::ForInstance();

    if constexpr (isMac) {
    } else {
        AppendPlatformSurfaceExtensions(builder, target.GetNativeSurface());
    }

    return std::move(builder)
        .Debug(true)
        .OptionalIf("VK_KHR_portability_enumeration", isMac)
        .OptionalIf(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, !target.IsHeadless())
        .Build()
        .transform_error([](auto err) -> ErrorCode { return err; });
}

auto ConfigureDevice(VkPhysicalDevice physical, bool present, ValidationMode validationMode) {
    constexpr VkSubgroupFeatureFlags kUsedSubgroupOps = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT | VK_SUBGROUP_FEATURE_SHUFFLE_BIT;

    auto configurator = Vk::DeviceConfigurator<>(physical);
    return std::move(configurator).OptionalPresentation(present)
        .OptionalExtension("VK_KHR_portability_subset", isMac)
        .Require<VkPhysicalDeviceVulkan11Features>([](auto& f) {
            f.multiview                          = VK_TRUE;
            f.storageBuffer16BitAccess           = VK_TRUE;
            f.uniformAndStorageBuffer16BitAccess = VK_TRUE;
            f.shaderDrawParameters               = VK_TRUE;
        })
        .Require<VkPhysicalDeviceVulkan13Features>([](auto& f) {
            f.synchronization2               = VK_TRUE;
            f.dynamicRendering               = VK_TRUE;
            f.shaderDemoteToHelperInvocation = VK_TRUE;
        })
        .RequireExtension<VkPhysicalDeviceMaintenance5FeaturesKHR>(VK_KHR_MAINTENANCE_5_EXTENSION_NAME, [](auto& f) { f.maintenance5 = VK_TRUE; })

        .OptionalExtension<VkPhysicalDevicePipelineBinaryFeaturesKHR>(VK_KHR_PIPELINE_BINARY_EXTENSION_NAME, [](auto& f) { f.pipelineBinaries = VK_TRUE; })
        .RequireWithOptional<VkPhysicalDeviceVulkan12Features>(
            [validationMode](auto& f) {
                f.descriptorIndexing                           = VK_TRUE;
                f.shaderSampledImageArrayNonUniformIndexing    = VK_TRUE;
                f.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
                f.descriptorBindingPartiallyBound              = VK_TRUE;
                f.runtimeDescriptorArray                       = VK_TRUE;
                f.bufferDeviceAddress                          = VK_TRUE;
                f.hostQueryReset                               = VK_TRUE;
                f.timelineSemaphore                            = VK_TRUE;
                f.uniformAndStorageBuffer8BitAccess            = VK_TRUE;
                f.shaderFloat16                                = VK_TRUE;
                if (validationMode == ValidationMode::GPU) {
                    f.scalarBlockLayout            = VK_TRUE;
                    f.storageBuffer8BitAccess      = VK_TRUE;
                    f.shaderInt8                   = VK_TRUE;
                    f.vulkanMemoryModel            = VK_TRUE;
                    f.vulkanMemoryModelDeviceScope = VK_TRUE;
                }
            },
            [](auto& f) { f.drawIndirectCount = VK_TRUE; }
        )
        .OptionalRayTracing()
        .RequireExtension<VkPhysicalDeviceDescriptorHeapFeaturesEXT>(VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME, [](auto& f) { f.descriptorHeap = VK_TRUE; })
        .OptionalMeshShaders()
        .RequireWithOptional<VkPhysicalDeviceFeatures2>(
            [validationMode](auto& f) {
                f.features.multiDrawIndirect         = VK_TRUE;
                f.features.samplerAnisotropy         = VK_TRUE;
                f.features.drawIndirectFirstInstance = VK_TRUE;
                f.features.imageCubeArray            = VK_TRUE;
                f.features.shaderInt16               = VK_TRUE;
                if (validationMode == ValidationMode::GPU) {
                    f.features.robustBufferAccess             = VK_TRUE;
                    f.features.fragmentStoresAndAtomics       = VK_TRUE;
                    f.features.vertexPipelineStoresAndAtomics = VK_TRUE;
                }
            },
            [](auto& f) {
                f.features.shaderInt64             = VK_TRUE;
                f.features.pipelineStatisticsQuery = VK_TRUE;
            }
        )
        .SubgroupDiagnostics(kUsedSubgroupOps)
        .Build();
}

auto SelectPresentationMode(const PresentationTarget& target) noexcept -> PresentationMode {
    if (target.IsHeadless()) {
        return PresentationMode::OffscreenOnly;
    }
    if constexpr (isMac) {
        return PresentationMode::HostBlit;
    } else {
        return PresentationMode::NativeSwapchain;
    }
}

} // namespace

RenderContext::RenderContext(PrivateToken, std::unique_ptr<Impl> impl) noexcept: _impl(std::move(impl)) {
}

void RenderContext::MarkDeviceLost() noexcept {
    _deviceLost.store(true, std::memory_order_release);
    if (_impl != nullptr) {
        _impl->deviceLost.store(true, std::memory_order_release);
    }
}

void RenderContext::NoteError(const ErrorCode code) noexcept {
    if (_deviceLostPolicy == DeviceLostPolicy::Terminate && IsDeviceLost(code)) {
        MarkDeviceLost();
        DumpDeviceFaultReport();
    }
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif

auto RenderContext::Create(PresentationTarget& target, const RendererConfig& cfg, const Extent2D requestedExtent) noexcept
    -> std::expected<std::unique_ptr<RenderContext>, ErrorCode> {
    auto impl               = std::make_unique<Impl>(target);

    impl->appName                        = cfg.appName;
    impl->deviceLostPolicy               = cfg.deviceLostPolicy;
    impl->virtualResources.retainBackups = (cfg.deviceLostPolicy == DeviceLostPolicy::Recover);
    impl->enableMeshShading              = cfg.enableMeshShading && (std::getenv("ZHLN_NO_MESH_SHADING") == nullptr);

    const PresentationMode mode = SelectPresentationMode(target);
    impl->presentationMode      = mode;

    Vk::Instance           instanceObject;
    Vk::InstanceView       instanceView;
    VkSurfaceKHR           raw_surface = VK_NULL_HANDLE;
    int                    width       = 0;
    int                    height      = 0;
    Vk::PhysicalDeviceInfo physicalInfo {};

    return GetPlatformInstanceExtensions(target)
        .and_then([&](auto&& inst_exts) -> std::expected<void, ErrorCode> {
            return Vk::Instance::Create(
                       impl->appName, VK_MAKE_API_VERSION(0, 1, 0, 0), inst_exts, static_cast<Vk::ValidationMode>(cfg.validationMode)
                   )
                .transform([&](Vk::Instance inst) -> void {
                    instanceObject = std::move(inst);
                    instanceView   = Vk::InstanceView(instanceObject);
                });
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            if (mode == PresentationMode::OffscreenOnly || mode == PresentationMode::HostBlit) {
                // Nothing to negotiate with: fall back to the size the host asked
                // for, and only then to a default.
                width  = static_cast<int>(requestedExtent.width != 0 ? requestedExtent.width : 1280);
                height = static_cast<int>(requestedExtent.height != 0 ? requestedExtent.height : 720);
                if (const Extent2D fb = target.GetFramebufferExtent(); fb.width > 0 && fb.height > 0) {
                    width  = static_cast<int>(fb.width);
                    height = static_cast<int>(fb.height);
                }
                raw_surface = VK_NULL_HANDLE;
                return {};
            }
            if (!target.IsTTY()) {
                auto surfaceRes = CreateSurfaceFromNative(instanceView.Handle(), target.GetNativeSurface());
                if (!surfaceRes) {
                    return std::unexpected(surfaceRes.error());
                }
                raw_surface = surfaceRes->Release();
                if (const Extent2D fb = target.GetFramebufferExtent(); fb.width > 0 && fb.height > 0) {
                    width  = static_cast<int>(fb.width);
                    height = static_cast<int>(fb.height);
                }
                return {};
            }
            return {};
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            const Vk::DeviceScoreFunction ttyScorer =
                (target.IsTTY() && mode == PresentationMode::NativeSwapchain)
                    ? +[](const Vk::PhysicalDeviceInfo& info, const void*) noexcept -> int32_t {
                          const int32_t base = Vk::DefaultDeviceScore(info);
                          if (base < 0) {
                              return -1;
                          }
                          return Vk::HasConnectedDisplay(info.handle) ? (base + 2'000'000) : base;
                      }
                    : nullptr;
            return Vk::ContextBuilder()
                .Instance(instanceView)
                .Surface(raw_surface)
                .ScoreFunction(ttyScorer)
                .SelectPhysicalDevice()
                .transform([&](const Vk::PhysicalDeviceInfo& info) -> void { physicalInfo = info; });
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            if (target.IsTTY() && mode == PresentationMode::NativeSwapchain) {
                auto surfaceRes = Vk::CreateDisplaySurface(instanceView.Handle(), physicalInfo.handle);
                if (!surfaceRes) {
                    return std::unexpected(surfaceRes.error());
                }
                physicalInfo = Vk::InspectPhysicalDevice(physicalInfo.handle, surfaceRes->surface.Get());
                if (!physicalInfo.hasPresent) {
                    return std::unexpected(Vk::SurfaceCreationError::IncompatibleDisplay);
                }
                width       = static_cast<int>(surfaceRes->extent.width);
                height      = static_cast<int>(surfaceRes->extent.height);
                raw_surface = surfaceRes->surface.Release();
                target.SetFramebufferExtent(surfaceRes->extent.width, surfaceRes->extent.height);
            }
            return {};
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            impl->presenter.surface = Vk::Surface(instanceView.Handle(), raw_surface);
            return ConfigureDevice(physicalInfo.handle, mode == PresentationMode::NativeSwapchain, cfg.validationMode)
                .and_then([&](auto&& setup) -> std::expected<void, ErrorCode> {
                    const std::span<const char* const> devExtList = setup.extensions;
                    return Vk::ContextBuilder()
                        .Instance(std::move(instanceObject))
                        .Surface(raw_surface)
                        .PhysicalDevice(physicalInfo)
                        .DeviceExtensions(devExtList)
                        .DeviceFeatures(setup.features)
                        .ValidationMode(static_cast<Vk::ValidationMode>(cfg.validationMode))
                        .Build()
                        .transform([&](auto&& context) -> auto {
                            impl->ctx = std::forward<decltype(context)>(context);
                            // The composition root for device negotiation: the
                            // builders only collected facts, and this is the one
                            // place that decides an operator hears them. The
                            // ledger stays in the context, so a test reads the
                            // same entries through ctx.Diagnostics() instead of
                            // installing a sink.
                            for (const Vk::DeviceDiagnostic& diagnostic: impl->ctx.Diagnostics()) {
                                switch (diagnostic.severity) {
                                    case Vk::DiagnosticSeverity::Warning:
                                        ZHLN::kVkLog.Warn("[{}] {}", diagnostic.component, diagnostic.message);
                                        break;
                                    case Vk::DiagnosticSeverity::Info:
                                        ZHLN::kVkLog.Info("[{}] {}", diagnostic.component, diagnostic.message);
                                        break;
                                }
                            }
                            impl->diagnostics.gpuDiagnostics.Create(impl->ctx, {.onVendorBinary = cfg.crashDumpSink, .onVendorBinaryUser = cfg.crashDumpSinkUser});
                        });
                });
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            if constexpr (isMac) {
                if (mode == PresentationMode::HostBlit) {
                    const bool ok = HostBlit::Init(impl->ctx.Physical(), impl->ctx.Device(), impl->ctx.GraphicsQueue(), physicalInfo.graphicsFamily);
                    if (!ok) {
                        kLog.Warn("HostBlit presenter failed to initialize; continuing offscreen-only.");
                        impl->presentationMode = PresentationMode::OffscreenOnly;
                    }
                }
            }
            return {};
        })
        .and_then([&]() -> std::expected<void, ErrorCode> { return impl->InitSubsystems(cfg, width, height); })
        .transform([&]() -> std::unique_ptr<RenderContext> {
            auto ctx               = std::make_unique<RenderContext>(PrivateToken {}, std::move(impl));
            ctx->_deviceLostPolicy = cfg.deviceLostPolicy;
            return ctx;
        });
}

void RenderContext::ReleaseDevice(const bool drainDevice) noexcept {
    if (!_impl) {
        _released = true;
        return;
    }
    // Snapshot CPU-side metadata and settings before dropping _impl so GetInfo()
    // and GetSettings() remain valid if recovery fails to construct a replacement
    // and leaves this released RenderContext in place through shutdown.
    const RenderInfo info    = GetInfo();
    _cachedRendererName      = String64(info.rendererName);
    _cachedGpuName           = String256(info.gpuName);
    _cachedInfo              = info;
    _cachedInfo.rendererName = std::string_view(_cachedRendererName);
    _cachedInfo.gpuName      = std::string_view(_cachedGpuName);
    _cachedSettings          = _impl->settings;
    const bool shouldDrain   = drainDevice && !_deviceLost.load(std::memory_order_acquire);
    // Take ownership before touching anything. The move is the flag: a second call,
    // and the destructor's Destroy() after it, return above -- and it gives the
    // teardown a defined owner, so `impl` dies at the closing brace of this function
    // and ~Impl runs here, in order, instead of when the host's unique_ptr unwinds.
    _released            = true;
    auto impl            = std::move(_impl);
    impl->drainOnDestroy = shouldDrain;

    if (impl->ctx.Device() != VK_NULL_HANDLE) {
        impl->DestroyDestinations();
        if constexpr (isMac) {
            if (impl->presentationMode == PresentationMode::HostBlit) {
                HostBlit::Shutdown(shouldDrain);
            }
        }
    }
} // ~Impl here: staging, caches, deletion queue, gpuDiagnostics.Shutdown()

void RenderContext::DumpDeviceFaultReport() noexcept {
    if (!_impl || _faultReported.test_and_set(std::memory_order_acq_rel)) {
        return;
    }
    _impl->diagnostics.gpuDiagnostics.OnDeviceLost();
}

void RenderContext::Destroy() noexcept {
    if (!_impl) {
        _released = true;
        return;
    }
    if (_deviceLost.load(std::memory_order_acquire)) {
        ReleaseDevice(/*drainDevice=*/false);
        return;
    }
    if (_impl->ctx.Device() != VK_NULL_HANDLE) {
        // Fault reports only exist until gpuDiagnostics.Shutdown(), which
        // ReleaseDevice() performs through ~Impl, so a loss observed here has to be
        // dumped here. One WaitIdle, one OnDeviceLost.
        if (auto idle = Vk::WaitIdle(_impl->ctx.Device()); !idle) {
            if (IsDeviceLost(idle.error())) {
                // A loss found only here has no recovery to piggyback on, so it is
                // reported as the teardown fact it is and deliberately not counted:
                // the count means "a loss happened and the runtime recovered from
                // it", and this is where one is found, not where one is handled.
                kLog.Error("GPU device lost while destroying the renderer ({})", idle.error());
                MarkDeviceLost();
                DumpDeviceFaultReport();
            } else {
                kLog.Error("Failed to wait for idle while destroying destinations ({})", idle.error());
            }
        }
    }
    // The entire device was either just drained above or just reported lost;
    // release without redundant blocking ring/host-blit waits.
    ReleaseDevice(/*drainDevice=*/false);
}

std::vector<uint8_t> RenderContext::GetPipelineBinaryData() const noexcept {
    if (!IsInert()) {
        return _impl->pipelineBinaries.Serialize();
    }
    return {};
}

RenderContext::~RenderContext() {
    Destroy();
}

} // namespace ZHLN::Renderer
