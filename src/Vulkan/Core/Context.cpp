// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Vulkan/Core/Context.hpp"
#include "Vulkan/Diagnostics/GPUAddressTracker.hpp"
#include "Vulkan/Core/Extensions.hpp"
#include <array>
#include <Core/ErrorCode.hpp>
#include <cstddef>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include "Vulkan/Core/DeviceConfigurator.hpp"

namespace ZHLN::Vk {

Context::~Context() noexcept {
    if (_addressTracker != nullptr) {
        _addressTracker->SetEnabled(false);
        _addressTracker = nullptr;
    }
    _device.Reset();
}

Context::Context(Context&& other) noexcept:
    _ownedInstance(std::move(other._ownedInstance)), _instance(std::exchange(other._instance, InstanceView {})),
    _surface(std::exchange(other._surface, VK_NULL_HANDLE)), _physical(std::exchange(other._physical, PhysicalDeviceInfo {})),
    _device(std::move(other._device)), _enabledFeatures(std::move(other._enabledFeatures)), _diagnostics(std::move(other._diagnostics)),
    _addressTracker(std::exchange(other._addressTracker, nullptr)) {
}

auto Context::operator=(Context&& other) noexcept -> Context& {
    if (this != &other) {
        if (_addressTracker != nullptr) {
            _addressTracker->SetEnabled(false);
            _addressTracker = nullptr;
        }
        _device.Reset();

        _ownedInstance               = std::move(other._ownedInstance);
        _instance                    = std::exchange(other._instance, InstanceView {});
        _surface                     = std::exchange(other._surface, VK_NULL_HANDLE);
        _physical                    = std::exchange(other._physical, PhysicalDeviceInfo {});
        _device          = std::move(other._device);
        _enabledFeatures = std::move(other._enabledFeatures);
        _addressTracker  = std::exchange(other._addressTracker, nullptr);
        _diagnostics     = std::move(other._diagnostics);
    }
    return *this;
}

namespace {

[[nodiscard]] auto LoadInstanceDispatch(const InstanceView instance) noexcept -> std::expected<void, ErrorCode> {
    if (!instance.Valid()) {
        return std::unexpected(ContextError::InvalidInstance);
    }
    // A hard failure: the error code is the answer. Nothing below this line has
    // a logger to talk to, and log-and-continue through a dead loader is exactly
    // what this pass removed.
    if (volkInitialize() != VK_SUCCESS) {
        return std::unexpected(ContextError::LoaderInitializationFailed);
    }

    volkLoadInstance(instance.Handle());
    return {};
}

[[nodiscard]] auto ExtensionEnabled(const std::span<const std::string> enabled, const std::string_view name) noexcept -> bool {
    return std::ranges::any_of(enabled, [name](std::string_view entry) { return entry == name; });
}

[[nodiscard]] auto FeatureBitEnabled(const VkPhysicalDeviceFeatures2* root, const VkStructureType sType, const size_t bitOffset) noexcept -> bool {
    for (const void* cursor = root; cursor != nullptr;) {
        VkStructureType type = VK_STRUCTURE_TYPE_MAX_ENUM;
        const void*     next = nullptr;
        std::memcpy(&type, cursor, sizeof(type));
        std::memcpy(static_cast<void*>(&next), static_cast<const char*>(cursor) + offsetof(VkPhysicalDeviceFeatures2, pNext), sizeof(next));
        if (type == sType) {
            VkBool32 bit = VK_FALSE;
            std::memcpy(&bit, static_cast<const char*>(cursor) + bitOffset, sizeof(bit));
            return bit == VK_TRUE;
        }
        cursor = next;
    }
    return false;
}

[[nodiscard]] auto
    ScanPresentCapabilities(const std::span<const std::string> extensions, const VkPhysicalDeviceFeatures2* features) noexcept -> DeviceCaps {
    const bool fifo_ext     = ExtensionEnabled(extensions, VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME) ||
                              ExtensionEnabled(extensions, VK_EXT_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME);
    const bool timing_ext   = ExtensionEnabled(extensions, VK_EXT_PRESENT_TIMING_EXTENSION_NAME);
    const bool id2_ext      = ExtensionEnabled(extensions, VK_KHR_PRESENT_ID_2_EXTENSION_NAME);
    const bool calib_ext    = ExtensionEnabled(extensions, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) ||
                              ExtensionEnabled(extensions, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
    const bool timing_group = timing_ext && id2_ext && calib_ext && vkGetPhysicalDeviceSurfaceCapabilities2KHR != nullptr;

    const bool fifo_bit = FeatureBitEnabled(
        features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_MODE_FIFO_LATEST_READY_FEATURES_KHR,
        offsetof(VkPhysicalDevicePresentModeFifoLatestReadyFeaturesKHR, presentModeFifoLatestReady)
    );
    const bool timing_bit = FeatureBitEnabled(
        features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT, offsetof(VkPhysicalDevicePresentTimingFeaturesEXT, presentTiming)
    );
    const bool absolute_bit = FeatureBitEnabled(
        features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT, offsetof(VkPhysicalDevicePresentTimingFeaturesEXT, presentAtAbsoluteTime)
    );
    const bool id2_bit =
        FeatureBitEnabled(features, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR, offsetof(VkPhysicalDevicePresentId2FeaturesKHR, presentId2));

    // The same five verdicts as before, as bits of the mask the device carries:
    // each one is an extension check, a feature-bit check, or both.
    DeviceCaps caps = DeviceCaps::None;
    if (ExtensionEnabled(extensions, VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME)) {
        caps |= DeviceCaps::SwapchainMutableFormat;
    }
    if (fifo_ext && fifo_bit) {
        caps |= DeviceCaps::FifoLatestReady;
    }
    if (timing_group && timing_bit) {
        caps |= DeviceCaps::PresentTiming;
    }
    if (timing_group && absolute_bit) {
        caps |= DeviceCaps::PresentAtAbsoluteTime;
    }
    if (timing_group && id2_bit) {
        caps |= DeviceCaps::PresentId2;
    }
    return caps;
}

[[nodiscard]] auto HasAllEnabled(const std::span<const std::string> extensions, const std::initializer_list<std::string_view> names) noexcept -> bool {
    return std::ranges::all_of(names, [extensions](const std::string_view name) { return ExtensionEnabled(extensions, name); });
}

[[nodiscard]] auto BuildLogicalDevice(
    const PhysicalDeviceInfo&          physical,
    const std::span<const std::string> extensionNames,
    const VkPhysicalDeviceFeatures2*   features,
    const DeviceCaps                   capabilities,
    DiagnosticLedger&                  diagnostics) noexcept -> std::expected<LogicalDevice, ErrorCode> {
    // The incoming mask carries what the builder already resolved: the requested
    // feature verdicts, the address-binding-report policy, and the surface facts.
    // The three bits decided here are cleared and set again below, because only
    // this function knows whether the loader and the limits agree.
    const bool meshShaderRequested = HasFlag(capabilities, DeviceCaps::MeshShaders);
    const bool rayTracingRequested = HasFlag(capabilities, DeviceCaps::RayTracing);
    if (physical.handle == VK_NULL_HANDLE || !physical.hasGraphics || physical.graphicsFamily == UINT32_MAX || physical.presentFamily == UINT32_MAX ||
        physical.transferFamily == UINT32_MAX || physical.computeFamily == UINT32_MAX) {
        return std::unexpected(ContextError::NoSuitableDeviceFound);
    }

    const std::array<uint32_t, 4>           candidates {physical.graphicsFamily, physical.presentFamily, physical.transferFamily, physical.computeFamily};
    std::array<uint32_t, candidates.size()> unique_families {};
    uint32_t                                unique_family_count = 0;
    for (const uint32_t candidate: candidates) {
        const bool duplicate =
            std::ranges::any_of(std::span(unique_families.data(), unique_family_count), [candidate](const uint32_t family) { return family == candidate; });
        if (!duplicate) {
            unique_families[unique_family_count++] = candidate;
        }
    }

    constexpr float                                        priority = 1.0F;
    std::array<VkDeviceQueueCreateInfo, candidates.size()> queue_infos {};
    for (uint32_t i = 0; i < unique_family_count; ++i) {
        queue_infos[i] = VkDeviceQueueCreateInfo {
            .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .pNext            = nullptr,
            .flags            = 0,
            .queueFamilyIndex = unique_families[i],
            .queueCount       = 1,
            .pQueuePriorities = &priority,
        };
    }

    const VkPhysicalDeviceFeatures2 default_features {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
    };
    const VkPhysicalDeviceFeatures2* enabled_features = features != nullptr ? features : &default_features;
    std::vector<const char*>         extension_pointers;
    extension_pointers.reserve(extensionNames.size());
    for (const auto& name: extensionNames) {
        extension_pointers.push_back(name.c_str());
    }

    const VkDeviceCreateInfo create_info {
        .sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext                   = enabled_features,
        .flags                   = 0,
        .queueCreateInfoCount    = unique_family_count,
        .pQueueCreateInfos       = queue_infos.data(),
        .enabledLayerCount       = 0,
        .ppEnabledLayerNames     = nullptr,
        .enabledExtensionCount   = static_cast<uint32_t>(extension_pointers.size()),
        .ppEnabledExtensionNames = extension_pointers.empty() ? nullptr : extension_pointers.data(),
        .pEnabledFeatures        = nullptr,
    };

    VkDevice       handle  = VK_NULL_HANDLE;
    const VkResult created = vkCreateDevice(physical.handle, &create_info, nullptr, &handle);
    if (created != VK_SUCCESS) {
        return std::unexpected(ContextError::DeviceCreationFailed);
    }

    volkLoadDevice(handle);

    // Each queue keeps its family index beside the handle, so no caller has to
    // pair ctx.GraphicsQueue() with PhysicalInfo().graphicsFamily by hand.
    VkQueue graphics_handle = VK_NULL_HANDLE;
    VkQueue present_handle  = VK_NULL_HANDLE;
    VkQueue transfer_handle = VK_NULL_HANDLE;
    VkQueue compute_handle  = VK_NULL_HANDLE;
    vkGetDeviceQueue(handle, physical.graphicsFamily, 0, &graphics_handle);
    vkGetDeviceQueue(handle, physical.presentFamily, 0, &present_handle);
    vkGetDeviceQueue(handle, physical.transferFamily, 0, &transfer_handle);
    vkGetDeviceQueue(handle, physical.computeFamily, 0, &compute_handle);

    const Queue<QueueTags::Graphics> graphics_queue {graphics_handle, physical.graphicsFamily};
    const Queue<QueueTags::Present>  present_queue {present_handle, physical.presentFamily};
    const Queue<QueueTags::Transfer> transfer_queue {transfer_handle, physical.transferFamily};
    const Queue<QueueTags::Compute>  compute_queue {compute_handle, physical.computeFamily};

    const bool descriptor_heap_enabled = vkCmdBindResourceHeapEXT != nullptr && vkCmdBindSamplerHeapEXT != nullptr && vkCmdPushDataEXT != nullptr &&
                                         vkWriteResourceDescriptorsEXT != nullptr && vkWriteSamplerDescriptorsEXT != nullptr;
    if (!descriptor_heap_enabled) {
        diagnostics.Add(
            DiagnosticSeverity::Warning, "DescriptorHeap",
            "VK_EXT_descriptor_heap entry points are unavailable; descriptor-heap paths are disabled."
        );
    }
    const MeshShaderLimits mesh_limits                 = QueryMeshShaderLimits(physical.handle);
    const bool             mesh_entry_points_available = vkCmdDrawMeshTasksEXT != nullptr && vkCmdDrawMeshTasksIndirectEXT != nullptr;
    const bool             mesh_shader_enabled         = meshShaderRequested && mesh_entry_points_available && MeshShaderLimitsSufficient(mesh_limits);
    if (meshShaderRequested && !mesh_shader_enabled) {
        // Three different facts, three ledger entries: "the device cannot" and
        // "the loader will not" are not the same answer, and a test that expects
        // the vertex pipeline needs to know which one it got.
        if (!mesh_limits.supported) {
            diagnostics.Add(
                DiagnosticSeverity::Warning, "MeshShader", "VK_EXT_mesh_shader is not supported by the physical device; using the vertex pipeline."
            );
        } else if (!mesh_entry_points_available) {
            diagnostics.Add(
                DiagnosticSeverity::Warning, "MeshShader", "VK_EXT_mesh_shader entry points are unavailable; using the vertex pipeline."
            );
        } else {
            diagnostics.Add(
                DiagnosticSeverity::Warning, "MeshShader",
                "Limits below engine budget (vertices={}/64, primitives={}/124, taskInvocations={}/32, meshInvocations={}/64); using vertex pipelines.",
                mesh_limits.maxMeshOutputVertices, mesh_limits.maxMeshOutputPrimitives, mesh_limits.maxTaskWorkGroupInvocations,
                mesh_limits.maxMeshWorkGroupInvocations
            );
        }
    }

    const bool ray_tracing_extensions = HasAllEnabled(
        extensionNames, {
                            VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                            VK_KHR_RAY_QUERY_EXTENSION_NAME,
                            VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
                        }
    );
    const bool ray_tracing_enabled = rayTracingRequested && ray_tracing_extensions;
    if (rayTracingRequested && !ray_tracing_enabled) {
        diagnostics.Add(
            DiagnosticSeverity::Info, "RayTracing",
            "Acceleration-structure extensions were not enabled for this device; ray tracing paths are disabled."
        );
    }

    DeviceCaps resolved = capabilities & ~(DeviceCaps::DescriptorHeaps | DeviceCaps::MeshShaders | DeviceCaps::RayTracing);
    if (descriptor_heap_enabled) {
        resolved |= DeviceCaps::DescriptorHeaps;
    }
    if (mesh_shader_enabled) {
        resolved |= DeviceCaps::MeshShaders;
    }
    if (ray_tracing_enabled) {
        resolved |= DeviceCaps::RayTracing;
    }

    return LogicalDevice {handle, graphics_queue, present_queue, transfer_queue, compute_queue, resolved};
}

} // namespace

auto ContextBuilder::SelectPhysicalDevice() noexcept -> std::expected<PhysicalDeviceInfo, ErrorCode> {
    if (auto dispatch = LoadInstanceDispatch(_instance); !dispatch) {
        return std::unexpected(dispatch.error());
    }

    const auto selected = ZHLN::Vk::SelectPhysicalDevice(_instance.Handle(), _surface, _scoreFn, _scoreUserdata);
    if (!selected.has_value()) {
        return std::unexpected(ContextError::NoSuitableDeviceFound);
    }
    return *selected;
}

auto ContextBuilder::Build() noexcept -> std::expected<Context, ErrorCode> {
    if (auto dispatch = LoadInstanceDispatch(_instance); !dispatch) {
        return std::unexpected(dispatch.error());
    }

    Context context;
    context._instance = _instance;
    context._surface  = _surface;
    context._physical = _physical;

    const bool debug_utils_enabled = _instance.DebugUtilsEnabled();

    // Cold-path negotiation is value-driven from here down: everything below
    // records into this ledger instead of writing to a sink, and the context
    // carries the result to whoever built it.
    DiagnosticLedger diagnostics;

    auto deviceConfigurator = DeviceConfigurator<>(_physical.handle);
    auto configured = std::move(deviceConfigurator)
            .RequireExtension(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME)
            .RequireExtension<VkPhysicalDeviceDynamicRenderingUnusedAttachmentsFeaturesEXT>(
                VK_EXT_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_EXTENSION_NAME, [](auto& feature) { feature.dynamicRenderingUnusedAttachments = VK_TRUE; }
            )
            .OptionalExtension<VkPhysicalDeviceRobustness2FeaturesEXT>(
                VK_EXT_ROBUSTNESS_2_EXTENSION_NAME,
                [this](auto& feature) {
                    feature.nullDescriptor = VK_TRUE;
                    if (_validationMode == ValidationMode::GPU) {
                        feature.robustBufferAccess2 = VK_TRUE;
                        feature.robustImageAccess2  = VK_TRUE;
                    }
                }
            )
            .OptionalExtension<VkPhysicalDeviceFaultFeaturesKHR>(
                VK_KHR_DEVICE_FAULT_EXTENSION_NAME,
                [](auto& feature) {
                    feature.deviceFault                   = VK_TRUE;
                    feature.deviceFaultVendorBinary       = VK_TRUE;
                    feature.deviceFaultReportMasked       = VK_TRUE;
                    feature.deviceFaultDeviceLostOnMasked = VK_TRUE;
                },
                [](VkPhysicalDevice, const auto& enabled) { return enabled.deviceFault == VK_TRUE; }
            )
            .OptionalExtension<VkPhysicalDeviceAddressBindingReportFeaturesEXT>(
                VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME, [](auto& feature) { feature.reportAddressBinding = VK_TRUE; },
                [](VkPhysicalDevice, const auto& enabled) { return enabled.reportAddressBinding == VK_TRUE; },
                _validationMode != ValidationMode::Off && debug_utils_enabled && vkCreateDebugUtilsMessengerEXT != nullptr
            )
            .OptionalExtension<VkPhysicalDeviceShaderConstantDataFeaturesKHR>(
                VK_KHR_SHADER_CONSTANT_DATA_EXTENSION_NAME, [](auto& feature) { feature.shaderConstantData = VK_TRUE; }
            )
            .OptionalExtension<VkPhysicalDeviceShaderAbortFeaturesKHR>(VK_KHR_SHADER_ABORT_EXTENSION_NAME, [](auto& feature) { feature.shaderAbort = VK_TRUE; })
            .Build();
    if (!configured) {
        return std::unexpected(configured.error());
    }
    diagnostics.Append(std::move(configured->diagnostics));

    // The caller's own list goes through the same builder every other ask goes
    // through, so ExtensionBuilder stays the single authority on what survived
    // negotiation. Handling it here by hand is how the same skipped extension
    // ended up recorded twice: once by the builder, once by this loop.
    ExtensionBuilder callerExtensions = ExtensionBuilder::ForDevice(_physical.handle);
    for (const char* requested: _deviceExtensions) {
        if (requested != nullptr) {
            callerExtensions.Optional(requested);
        }
    }
    for (const std::string_view skipped: callerExtensions.SkippedOptional()) {
        diagnostics.Add(DiagnosticSeverity::Info, "Extensions", "Skipping unsupported device extension '{}'.", skipped);
    }
    if (const auto callerList = callerExtensions.Build(); !callerList) {
        return std::unexpected(callerList.error());
    }

    std::vector<const char*>           requested_extensions  = _deviceExtensions;
    const std::span<const char* const> configured_extensions = configured->extensions;
    requested_extensions.insert(requested_extensions.end(), configured_extensions.begin(), configured_extensions.end());

    const VkPhysicalDeviceFeatures2* configured_root = configured->features.GetRoot(_features);
    const VkPhysicalDeviceFeatures2* feature_root    = configured_root != nullptr ? configured_root : _features;

    const std::vector<VkExtensionProperties> available_extensions = EnumerateDeviceExtensions(_physical.handle);
    std::vector<std::string>                 enabled_extensions;
    enabled_extensions.reserve(requested_extensions.size());
    for (const char* requested: requested_extensions) {
        if (requested == nullptr) {
            continue;
        }
        const std::string_view name(requested);
        // Every name reaching here already passed a builder, so this is a
        // consistency check between what was negotiated and what this driver
        // reports, not a negotiation step -- and it records nothing, because the
        // builder already decided and reported.
        if (!HasExtension(available_extensions, name)) {
            continue;
        }
        if (!std::ranges::contains(enabled_extensions, name)) {
            enabled_extensions.emplace_back(name);
        }
    }

    const bool address_binding_report_enabled = _validationMode != ValidationMode::Off && debug_utils_enabled &&
                                                vkCreateDebugUtilsMessengerEXT != nullptr &&
                                                ExtensionEnabled(enabled_extensions, VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME) &&
                                                FeatureBitEnabled(
                                                    feature_root, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT,
                                                    offsetof(VkPhysicalDeviceAddressBindingReportFeaturesEXT, reportAddressBinding)
                                                );

    // Everything the builder can decide without a VkDevice, in one mask. The three
    // bits BuildLogicalDevice settles itself are requests here and verdicts there.
    DeviceCaps capabilities = ScanPresentCapabilities(enabled_extensions, feature_root);
    if (address_binding_report_enabled) {
        capabilities |= DeviceCaps::AddressBindingReport;
    }
    if (FeatureBitEnabled(
            feature_root, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT, offsetof(VkPhysicalDeviceMeshShaderFeaturesEXT, meshShader)
        )) {
        capabilities |= DeviceCaps::MeshShaders;
    }
    if (FeatureBitEnabled(
            feature_root, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
            offsetof(VkPhysicalDeviceAccelerationStructureFeaturesKHR, accelerationStructure)
        ) &&
        FeatureBitEnabled(feature_root, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, offsetof(VkPhysicalDeviceRayQueryFeaturesKHR, rayQuery))) {
        capabilities |= DeviceCaps::RayTracing;
    }

    auto logical_device = BuildLogicalDevice(_physical, enabled_extensions, feature_root, capabilities, diagnostics);
    if (!logical_device) {
        return std::unexpected(logical_device.error());
    }

    context._device = std::move(*logical_device);

    context._enabledFeatures = std::move(_enabledFeatures);
    for (EnabledFeature& entry: configured->features.SnapshotEnabled()) {
        context._enabledFeatures.push_back(std::move(entry));
    }

    context._ownedInstance = std::move(_ownedInstance);
    context._diagnostics  = std::move(diagnostics);
    return context;
}

} // namespace ZHLN::Vk
