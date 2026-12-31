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

/// Every device address the scene push block carries this frame, as a plain
/// value. Built once by CollectFrameAddressBlock from the frame's slice, then
/// handed to the stream entry points below: SceneBindings never needs to know
/// FrameExecution, PresentationState or ResourceStore exist, and the addresses
/// are snapshotted when the block is built rather than re-read from live
/// subsystem state when a stream happens to establish its heap state.
struct FrameAddressBlock {
    std::array<VkDeviceAddress, GPUABI::kFrameAddressCount> values {};

    [[nodiscard]] constexpr auto Addresses() const noexcept -> std::span<const VkDeviceAddress> {
        return values;
    }
    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return values[0] != 0;
    }
};

/// Read this frame's push addresses out of the slice that owns the buffers
/// they point at, placed by Slang::kFrameAddressMeta: field placement is
/// generated metadata, which CPU resource serves each field is engine policy.
[[nodiscard]] auto CollectFrameAddressBlock(const FrameResources::Slice& frame, VkDeviceAddress morphDeltasAddress) noexcept -> FrameAddressBlock;

/// The image-based lighting payload baked for the current environment:
/// BRDF LUT, prefiltered radiance cube, optional visual sky, and the SH
/// coefficients the frame uniforms read.
struct IBLPayload {
    Vk::Image     brdfLutImage;
    Vk::ImageView brdfLutView;
    Vk::Image     prefilteredImage;
    Vk::ImageView prefilteredView;
    Vk::Image     visualSkyImage;
    Vk::ImageView visualSkyView;

    std::array<ZHLN::FVec4, 9> shCoeffs {};
    VkFormat                   prefilteredFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    uint64_t                   contentHash       = 0;
    int                        environmentMode   = 0;

    void Destroy(Vk::Allocator& allocator) noexcept {
        brdfLutView     = {};
        prefilteredView = {};
        visualSkyView   = {};
        allocator.DestroyImage(brdfLutImage);
        allocator.DestroyImage(prefilteredImage);
        allocator.DestroyImage(visualSkyImage);
    }
};

/// The descriptor heaps and every binding the scene shaders resolve through
/// them: the heap manager and its open frame transaction, the bindless
/// layout, the three heap mapping tables (scene at Set 0, scene at Set 1,
/// decal), both bake binding sets, every renderer-owned sampler and the
/// reserved slot IDs for the images that arrive after the heaps do, the blue
/// noise tile, the IBL payload and the LTC lookup tables, and the staging
/// work whose completion InitLightingLUTs waits on at the next frame
/// boundary. The frame addresses those heaps push are read out of
/// FrameExecution, PresentationState and ResourceStore at the call that
/// needs them; this object stores no back-reference to any of them.
class SceneBindings {
    // The device, the heap manager and its open frame transaction stay
    // private. The frame scope is an invariant -- opened by BeginFrameScope,
    // closed by Release against the manager it points into. The manager
    // itself crosses only through HeapManagerRef(), the one boundary:
    // per-call users write through it, and the intent operations that
    // remain here (BeginStream, BuildFramePassBindings) are the ones that
    // add SceneBindings policy on top of it.
    Device& _device;

    Vk::HeapManager                   _heapManager;
    // The open frame transaction. Declared after the heap so it closes before the
    // heap it points at is torn down.
    std::optional<Vk::HeapFrameScope> _heapFrame;

  public:
    Vk::ReflectedLayout bindlessLayout;

    Vk::HeapMappingTable sceneHeapMappings;
    // GlobalSceneRegistry at Set 1 (see BuildSceneHeapMappings): composed into
    // any heap pass whose module references `scene` at Set 1 (decal, sky fill).
    Vk::HeapMappingTable sceneSet1HeapMappings;
    Vk::HeapMappingTable decalHeapMappings;

    Vk::HeapPassBindings bakeHeapBindings;
    Vk::HeapPassBindings iblBakeHeapBindings;
    Vk::ReflectedLayout  iblBakeDescLayout;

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

    explicit SceneBindings(Device& deviceRef) noexcept: _device(deviceRef) {
    }

    [[nodiscard]] std::expected<void, ErrorCode> InitSceneHeaps(TextureManager& textureManager, Vk::Sampler globalSamplerValue, Vk::Sampler clampSamplerValue) noexcept;
    void                                         BuildSceneHeapMappings(const TextureManager& textureManager) noexcept;
    void                                         BuildDecalHeapMappings(const TextureManager& textureManager) noexcept;
    void                                         WriteSceneStaticImageDescriptors() noexcept;
    void                                         WritePointSamplerToHeap(Vk::Sampler pointSamplerValue) noexcept;
    void                                         WriteTransLightingToHeap(const TargetManager& targets) noexcept;
    [[nodiscard]] std::expected<void, ErrorCode> InitBakeHeapBindings() noexcept;
    [[nodiscard]] auto InitializeSystemTextures(TextureManager& textureManager) noexcept -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto InitializeBlueNoiseTexture(TextureManager& textureManager) -> std::expected<void, ErrorCode>;
    [[nodiscard]] auto SetEnvironmentRadianceImpl(const EnvironmentRadianceDesc& desc, const GraphicsSettings& settings) noexcept
        -> std::expected<void, ErrorCode>;

    // A secondary command buffer's whole starting state, assembled from the
    // parts that own it: the rendering inheritance the caller's pass describes,
    // the heap inheritance the manager hands out by reference, and this frame's
    // push rows -- which are copied, because they are addresses of this frame's
    // buffers and the array that holds them is a local.
    //
    // Passes get one line here instead of three subsystems' worth of fields, and
    // no layer is asked for a struct it would then have to keep alive.
    [[nodiscard]] auto CreateSecondaryContext(
        const FrameAddressBlock& addresses, const Vk::RenderingInheritance& rendering = {}
    ) const noexcept -> Vk::SecondaryPassContext {
        return Vk::SecondaryPassContext {
            rendering, _heapManager.GetInheritance(),
            Vk::FramePushState {GPUABI::kScenePushLayout.UsedFrameAddresses(), addresses.Addresses()}
        };
    }

    template <Vk::SubmittableQueueTag Tag>
    [[nodiscard]] auto BeginStream(Vk::CommandBuffer<Tag> cmd, const FrameAddressBlock& addresses) const noexcept
        -> std::expected<Vk::StreamCommandRecorder<Tag>, ErrorCode> {
        // The establishing step is passed in as the factory's argument rather than
        // called before or after it: that is what makes a stream without heap state
        // unrepresentable, instead of merely unlikely. The block is captured by
        // value: the establisher runs inside Begin, so the snapshot is taken now.
        return Vk::StreamCommandRecorder<Tag>::Begin(
            cmd, [this, addresses](VkCommandBuffer stream) noexcept { BindHeapsAndPushFrame(stream, addresses); }
        );
    }

    // Open this frame's descriptor-heap transaction. The previous scope
    // closes as the new token replaces it; Release closes whatever is open.
    void BeginFrameScope(uint32_t frameIndex) noexcept {
        _heapFrame = _heapManager.BeginFrameScope(frameIndex);
    }

    // BuildHeapPassBindings against the frame heap -- Set 0, the scene push
    // offset, frame lifecycle: the only shape scene passes are built with.
    [[nodiscard]] auto BuildFramePassBindings(const Vk::ReflectedSet& set, Vk::HeapPassBindings& out) noexcept -> std::expected<void, ErrorCode> {
        return Vk::BuildHeapPassBindings(_heapManager, set, 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, out);
    }

    // The one heap boundary. Long-lived subsystems that own heap state
    // (TextureManager, PipelineRegistry, VolumetricFogSystem) take the
    // manager directly at construction; per-call users write through
    // HeapManagerRef() instead of a SceneBindings forwarder for every
    // HeapManager operation. The const overload serves read-only scopes
    // (mapping arenas take the manager by const&). What stays on this
    // object is policy, not forwarding: BeginStream and BeginFrameScope
    // own the heap frame transaction, and BuildFramePassBindings fixes
    // Set 0, the scene push offset and the Frame lifecycle.
    [[nodiscard]] auto HeapManagerRef() noexcept -> Vk::HeapManager& {
        return _heapManager;
    }
    [[nodiscard]] auto HeapManagerRef() const noexcept -> const Vk::HeapManager& {
        return _heapManager;
    }

    // The bindings half of Session::Release(): staging work that would
    // block on a dead device skips its wait, then the IBL payload, the LTC
    // images and the open heap frame go away against the caller's allocator.
    void Release(bool drainDevice) noexcept;

  private:
    void BindHeapsAndPushFrame(VkCommandBuffer cmd, const FrameAddressBlock& addresses) const noexcept;
};

static_assert(!std::is_aggregate_v<SceneBindings>, "SceneBindings owns an open heap transaction; it is not a data bag.");

// Shaders are C++-generated and statically verified, so the embedded bytes are
// the only source: there is no disk read to fall back from and nothing to reload.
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
