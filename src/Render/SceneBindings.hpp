// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/FrameResources.hpp"
#include "Render/GPUABI.hpp"
#include "Render/Renderer.hpp"
#include "Vulkan/Execution/StreamCommandRecorder.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include "Vulkan/Pipeline/HeapMappingBuilder.hpp"
#include "Vulkan/Memory/StagingContext.hpp"
#include "Vulkan/Rendering.hpp"
#include <Core/ErrorCode.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <algorithm>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN {
struct GraphicsSettings;
} // namespace ZHLN

namespace ZHLN::Renderer {

struct EnvironmentRadianceDesc;
class TargetManager;
class TextureManager;

/// Every device address the scene push block carries this frame, snapshotted
/// at build time -- not re-read from live subsystem state at stream time.
struct FrameAddressBlock {
    std::array<VkDeviceAddress, GPUABI::kFrameAddressCount> values {};

    [[nodiscard]] constexpr auto Addresses() const noexcept -> std::span<const VkDeviceAddress> {
        return values;
    }
    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return values[0] != 0;
    }
};

[[nodiscard]] auto CollectFrameAddressBlock(const FrameResources::Slice& frame, VkDeviceAddress morphDeltasAddress) noexcept -> FrameAddressBlock;

struct IBLPayload {
    Vk::Image brdfLutImage;
    Vk::Image prefilteredImage;
    Vk::Image visualSkyImage;

    std::array<ZHLN::FVec4, 9> shCoeffs {};
    uint64_t                   contentHash     = 0;
    int                        environmentMode = 0;

    void Destroy(Vk::Allocator& allocator) noexcept {
        allocator.DestroyImage(brdfLutImage);
        allocator.DestroyImage(prefilteredImage);
        allocator.DestroyImage(visualSkyImage);
    }
};

class SceneBindings {
    // Pointers, not references: Create() returns by value and Session move-assigns
    // it here. The default shell exists only so Session can hold the member by
    // value; nothing may call into it before the factory assignment lands.
    Device*          _device = nullptr;
    Vk::HeapManager* _heaps  = nullptr;

    SceneBindings() = default;
    SceneBindings(Device& deviceRef, Vk::HeapManager& heapsRef) noexcept: _device(&deviceRef), _heaps(&heapsRef) {
    }
    friend struct Session;

    [[nodiscard]] auto InitSceneHeaps(TextureManager& textureManager) noexcept -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto InitBakeHeapBindings() noexcept -> std::expected<void, ErrorCode>;

  public:

    Vk::HeapMappingTable sceneHeapMappings;
    Vk::HeapMappingTable sceneSet1HeapMappings;
    Vk::HeapMappingTable decalHeapMappings;

    Vk::HeapPassBindings bakeHeapBindings;
    Vk::HeapPassBindings iblBakeHeapBindings;

    Vk::Sampler globalSampler;
    Vk::Sampler clampSampler = Vk::Sampler::LinearClampToEdge();
    Vk::Sampler shadowSampler;
    Vk::Sampler defaultSampler;
    Vk::Sampler pointSampler;
    Vk::Sampler blueNoiseSampler;

    Vk::SamplerSlotID globalSamplerSlot;
    Vk::SamplerSlotID materialSamplerBaseSlot; // Nine contiguous S/T wrap combinations.
    Vk::SamplerSlotID clampSamplerSlot;
    Vk::SamplerSlotID pointSamplerSlot;
    Vk::TextureSlotID iblPrefilteredSlot;
    Vk::TextureSlotID iblBrdfLutSlot;
    Vk::TextureSlotID transLightingSlot;
    Vk::TextureSlotID decalDepthSlot;

    uint32_t blueNoiseTexIdx = 0;

    IBLPayload iblPayload;
    Vk::Image  ltcMatImage;
    Vk::Image  ltcAmpImage;

    std::unique_ptr<Vk::SubmittedStagingWork> submittedStaging;

    /// Builds a fully-initialized SceneBindings; no half-initialized state is observable.
    [[nodiscard]] static auto Create(Device& device, Vk::HeapManager& heaps, TextureManager& textureManager)
        -> std::expected<SceneBindings, ErrorCode>;

    void                                         BuildSceneHeapMappings(const TextureManager& textureManager) noexcept;
    void                                         BuildDecalHeapMappings(const TextureManager& textureManager) noexcept;
    void                                         WriteSceneStaticImageDescriptors() noexcept;
    void                                         WriteTransLightingToHeap(const TargetManager& targets) noexcept;
    [[nodiscard]] auto InitializeSystemTextures(TextureManager& textureManager) noexcept -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto InitializeBlueNoiseTexture(TextureManager& textureManager) -> std::expected<void, ErrorCode>;

    // Heap inheritance is referenced; the push rows are copied (their array is a
    // local in the caller and would dangle).
    [[nodiscard]] auto CreateSecondaryContext(
        const FrameAddressBlock& addresses, const Vk::RenderingInheritance& rendering = {}
    ) const noexcept -> Vk::SecondaryPassContext {
        return Vk::SecondaryPassContext {
            rendering, _heaps->GetInheritance(),
            Vk::FramePushState {GPUABI::kScenePushLayout.UsedFrameAddresses(), addresses.Addresses()}
        };
    }

    template <Vk::SubmittableQueueTag Tag>
    [[nodiscard]] auto BeginStream(Vk::CommandBuffer<Tag> cmd, const FrameAddressBlock& addresses) const noexcept
        -> std::expected<Vk::StreamCommandRecorder<Tag>, ErrorCode> {
        // The block is captured by value: the establisher runs inside Begin, so the snapshot must be taken now.
        return Vk::StreamCommandRecorder<Tag>::Begin(
            cmd, [this, addresses](VkCommandBuffer stream) noexcept { BindHeapsAndPushFrame(stream, addresses); }
        );
    }

    [[nodiscard]] auto BuildFramePassBindings(const Vk::ReflectedSet& set, Vk::HeapPassBindings& out) noexcept -> std::expected<void, ErrorCode> {
        return Vk::BuildHeapPassBindings(*_heaps, set, 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, out);
    }

    void Release(bool drainDevice) noexcept;

  private:
    void BindHeapsAndPushFrame(VkCommandBuffer cmd, const FrameAddressBlock& addresses) const noexcept;
};

static_assert(!std::is_aggregate_v<SceneBindings>, "SceneBindings owns an open heap transaction; it is not a data bag.");

template <VkShaderStageFlagBits Stage>
[[nodiscard]] inline auto LoadShaderData(const Vk::ShaderStageSource<Stage>& src) -> Vk::ShaderBytecode {
    const auto bytes = std::as_bytes(src.fallback);
    if (bytes.empty() || bytes.size() % sizeof(uint32_t) != 0) {
        return {};
    }

    if (reinterpret_cast<std::uintptr_t>(bytes.data()) % alignof(uint32_t) != 0) {
        std::vector<uint32_t> aligned(bytes.size() / sizeof(uint32_t));
        std::ranges::copy(bytes, std::as_writable_bytes(std::span {aligned}).begin());
        return {.storage = std::move(aligned)};
    }
    return {.fallback = bytes};
}

[[nodiscard]] inline auto LoadAndCreateShaders(Vk::VertexStageSource vs, Vk::FragmentStageSource ps) noexcept
    -> std::expected<Vk::OwnedShaderStages, ErrorCode> {
    auto vertex   = LoadShaderData(vs);
    auto fragment = LoadShaderData(ps);

    return Vk::OwnedShaderStages::Create(std::move(vertex), std::move(fragment), vs.entryPoint, ps.entryPoint);
}

} // namespace ZHLN::Renderer
