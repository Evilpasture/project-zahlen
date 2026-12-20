// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/DeviceDiagnostics.hpp"
#include "Vulkan/Header.hpp"
#include "Vulkan/Core/Device.hpp"
#include "Vulkan/Core/Queue.hpp"
#include "Vulkan/Core/Features.hpp"
#include "Vulkan/Core/Instance.hpp"
#include "Vulkan/Core/PhysicalDevice.hpp"
#include <Zahlen/Core/Description.hpp>
#include <Core/Error.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ZHLN::Vk {

enum class ContextError : uint8_t {
    InvalidInstance            ZHLN_ANNOTATION(ZHLN::Description<"No valid Vulkan instance was supplied"> {}) = 1,
    LoaderInitializationFailed ZHLN_ANNOTATION(ZHLN::Description<"Vulkan loader initialization failed"> {}),
    NoSuitableDeviceFound      ZHLN_ANNOTATION(ZHLN::Description<"No suitable Vulkan device found"> {}),
    DeviceCreationFailed       ZHLN_ANNOTATION(ZHLN::Description<"Logical device creation failed"> {}),
};

class GPUAddressTracker;

class Context {
  public:
    Context() noexcept = default;

    ~Context() noexcept;

    Context(const Context&)                    = delete;
    auto operator=(const Context&) -> Context& = delete;

    Context(Context&& other) noexcept;
    auto operator=(Context&& other) noexcept -> Context&;

    [[nodiscard]] auto Instance() const noexcept -> InstanceView {
        return _instance;
    }
    [[nodiscard]] auto Surface() const noexcept -> VkSurfaceKHR {
        return _surface;
    }
    [[nodiscard]] auto Device() const noexcept -> VkDevice {
        return _device.Handle();
    }
    [[nodiscard]] auto GraphicsQueue() const noexcept -> Queue<QueueTags::Graphics> {
        return _device.GraphicsQueue();
    }
    [[nodiscard]] auto PresentQueue() const noexcept -> Queue<QueueTags::Present> {
        return _device.PresentQueue();
    }
    [[nodiscard]] auto TransferQueue() const noexcept -> Queue<QueueTags::Transfer> {
        return _device.TransferQueue();
    }
    [[nodiscard]] auto ComputeQueue() const noexcept -> Queue<QueueTags::Compute> {
        return _device.ComputeQueue();
    }
    [[nodiscard]] auto Physical() const noexcept -> VkPhysicalDevice {
        return _physical.handle;
    }
    [[nodiscard]] auto PhysicalInfo() const noexcept -> const PhysicalDeviceInfo& {
        return _physical;
    }

    // What device negotiation decided, in order, as a borrowed view. The cold
    // path collected it and logged nothing; whoever built this context decides
    // what to say, and a test reads the same entries directly instead of
    // installing a sink. The ledger stays owned by the context for its whole
    // life -- a few short strings -- so reading it never depends on whether the
    // composition root has already drained it.
    [[nodiscard]] auto Diagnostics() const noexcept -> std::span<const DeviceDiagnostic> {
        return _diagnostics.Entries();
    }

    [[nodiscard]] auto BufferAddress(const VkBuffer buffer) const noexcept -> VkDeviceAddress {
        const VkBufferDeviceAddressInfo info {
            .sType  = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
            .buffer = buffer,
        };
        return vkGetBufferDeviceAddress(_device.Handle(), &info);
    }

    /// The one place a resolved device verdict is read: every capability is a bit
    /// in this mask, and the named helpers below are spellings of the bits.
    [[nodiscard]] auto Capabilities() const noexcept -> DeviceCaps {
        return _device.Capabilities();
    }
    [[nodiscard]] auto HasCapability(const DeviceCaps capability) const noexcept -> bool {
        return _device.HasCapability(capability);
    }
    [[nodiscard]] auto DescriptorHeapsSupported() const noexcept -> bool {
        return _device.HasCapability(DeviceCaps::DescriptorHeaps);
    }
    [[nodiscard]] auto MeshShadersSupported() const noexcept -> bool {
        return _device.HasCapability(DeviceCaps::MeshShaders);
    }
    [[nodiscard]] auto PipelineBinariesSupported() const noexcept -> bool {
        return HasFeature<VkPhysicalDevicePipelineBinaryFeaturesKHR>([](const VkPhysicalDevicePipelineBinaryFeaturesKHR& f) {
            return f.pipelineBinaries == VK_TRUE;
        });
    }
    [[nodiscard]] auto MeshShaderLimits() const noexcept -> Vk::MeshShaderLimits {
        return QueryMeshShaderLimits(_physical.handle);
    }
    [[nodiscard]] auto RayTracingSupported() const noexcept -> bool {
        return _device.HasCapability(DeviceCaps::RayTracing);
    }
    [[nodiscard]] auto AccelerationStructureScratchAlignment() const noexcept -> VkDeviceSize {
        return QueryAccelerationStructureScratchAlignment(_physical.handle);
    }
    [[nodiscard]] auto DeviceAddressBindingReportEnabled() const noexcept -> bool {
        return _device.HasCapability(DeviceCaps::AddressBindingReport);
    }
    [[nodiscard]] auto AddressTracker() const noexcept -> GPUAddressTracker* {
        return _addressTracker;
    }
    void SetAddressTracker(GPUAddressTracker* tracker) noexcept {
        _addressTracker = tracker;
    }
    template <typename FeatureStruct>
    [[nodiscard]] auto GetFeature() const noexcept -> const FeatureStruct* {
        return FindEnabledFeature<FeatureStruct>(_enabledFeatures);
    }

    template <typename FeatureStruct, typename Predicate>
    [[nodiscard]] auto HasFeature(Predicate&& predicate) const noexcept -> bool {
        const auto* enabled = GetFeature<FeatureStruct>();
        return enabled != nullptr && predicate(*enabled);
    }

    [[nodiscard("Always verify context initialization; check Valid() before use")]]
    auto Valid() const noexcept -> bool {
        return _device.Valid();
    }
    explicit operator bool() const noexcept {
        return Valid();
    }

  private:
    friend class ContextBuilder;

    std::optional<Vk::Instance> _ownedInstance;
    InstanceView                _instance;
    VkSurfaceKHR                _surface = VK_NULL_HANDLE;
    PhysicalDeviceInfo          _physical {};
    LogicalDevice               _device;
    EnabledFeatureSet           _enabledFeatures;
    DiagnosticLedger            _diagnostics {};
    GPUAddressTracker*          _addressTracker = nullptr;
};

class ContextBuilder {
  public:
    constexpr ContextBuilder() noexcept = default;

    constexpr auto ValidationMode(Vk::ValidationMode mode) noexcept -> ContextBuilder& {
        _validationMode = mode;
        return *this;
    }

    auto Instance(InstanceView instance) noexcept -> ContextBuilder& {
        _ownedInstance.reset();
        _instance = instance;
        return *this;
    }

    auto Instance(Vk::Instance&& instance) noexcept -> ContextBuilder& {
        _ownedInstance.emplace(std::move(instance));
        _instance = InstanceView(*_ownedInstance);
        return *this;
    }
    constexpr auto Surface(VkSurfaceKHR surface) noexcept -> ContextBuilder& {
        _surface = surface;
        return *this;
    }
    constexpr auto PhysicalDevice(const PhysicalDeviceInfo& physical) noexcept -> ContextBuilder& {
        _physical = physical;
        return *this;
    }
    constexpr auto DeviceExtensions(std::span<const char* const> extensions) noexcept -> ContextBuilder& {
        _deviceExtensions.assign(extensions.begin(), extensions.end());
        return *this;
    }

    template <typename... Ts>
    auto DeviceFeatures(FeatureChain<Ts...>& chain) noexcept -> ContextBuilder& {
        _features        = chain.GetRoot();
        _enabledFeatures = chain.SnapshotEnabled();
        return *this;
    }

    constexpr auto ScoreFunction(DeviceScoreFunction score, const void* userdata = nullptr) noexcept -> ContextBuilder& {
        _scoreFn       = score;
        _scoreUserdata = userdata;
        return *this;
    }

    [[nodiscard]] auto SelectPhysicalDevice() noexcept -> std::expected<PhysicalDeviceInfo, ErrorCode>;
    [[nodiscard]] auto Build() noexcept -> std::expected<Context, ErrorCode>;

  private:
    std::optional<Vk::Instance>      _ownedInstance;
    InstanceView                     _instance;
    VkSurfaceKHR                     _surface = VK_NULL_HANDLE;
    PhysicalDeviceInfo               _physical {};
    Vk::ValidationMode               _validationMode = Vk::ValidationMode::On;
    std::vector<const char*>         _deviceExtensions;
    const VkPhysicalDeviceFeatures2* _features = nullptr;
    EnabledFeatureSet                _enabledFeatures;
    DeviceScoreFunction              _scoreFn       = nullptr;
    const void*                      _scoreUserdata = nullptr;
};

} // namespace ZHLN::Vk
