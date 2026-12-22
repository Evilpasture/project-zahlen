// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Features/VolumetricFogSystem.hpp"
#include "Render/GPUABI.hpp"
#include "Vulkan/Memory/TextureUploader.hpp"
#include <ShaderBindings.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <algorithm>
#include <Core/ErrorCode.hpp>
#include <vector>

namespace ZHLN::Renderer {

namespace {

[[nodiscard]] auto Generate3DNoiseData(uint32_t size) -> std::vector<uint8_t> {
    const size_t count = static_cast<size_t>(size) * size * size;
    std::vector<uint8_t> pixels(count * 4);
    for (uint32_t z = 0; z < size; ++z) {
        for (uint32_t y = 0; y < size; ++y) {
            for (uint32_t x = 0; x < size; ++x) {
                const float n = Math::TileableFbm3(
                    {static_cast<float>(x) + 0.5F, static_cast<float>(y) + 0.5F, static_cast<float>(z) + 0.5F}, static_cast<float>(size)
                );
                const auto   v   = static_cast<uint8_t>(std::clamp(n * 255.0F, 0.0F, 255.0F));
                const size_t idx = static_cast<size_t>((z * size + y) * size + x) * 4;
                pixels[idx + 0]  = v;
                pixels[idx + 1]  = v;
                pixels[idx + 2]  = v;
                pixels[idx + 3]  = 255;
            }
        }
    }
    return pixels;
}

} // namespace

auto VolumetricFogSystem::Build(
    VkDevice device, Vk::HeapManager& heapManager, Vk::PipelineBinaryStore* binaries
) -> std::expected<void, ErrorCode> {
    const auto build = [device, &heapManager, binaries](auto& pass, const Vk::ShaderDesc& shader) -> std::expected<void, ErrorCode> {
        if (auto built = pass.BuildHeap(
                device, heapManager, shader, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, binaries
            );
            !built) {
            return std::unexpected(built.error());
        }
        return {};
    };

    return build(_clear, Vk::CreateShaderDesc<Shaders::Modules::VolumetricClearCS>())
        .and_then([&]() -> std::expected<void, ErrorCode> { return build(_fogInject, Vk::CreateShaderDesc<Shaders::Modules::VolumetricFogInjectCS>()); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return build(_lightInject, Vk::CreateShaderDesc<Shaders::Modules::VolumetricLightInjectCS>()); })
        .and_then([&]() -> std::expected<void, ErrorCode> { return build(_integrate, Vk::CreateShaderDesc<Shaders::Modules::VolumetricIntegrationCS>()); });
}

auto VolumetricFogSystem::InitializeNoise(
    const Vk::Context&                           ctx,
    Vk::Allocator&                               allocator,
    Vk::StagingRingBuffer&                       staging,
    Vk::CommandRing<Vk::QueueTags::Graphics, 8>& cmdRing
) -> std::expected<void, ErrorCode> {
    constexpr uint32_t kVolumetricNoiseSize = 64;

    const std::vector<uint8_t> pixels = Generate3DNoiseData(kVolumetricNoiseSize);

    return Vk::TextureUploader(ctx, allocator, staging, cmdRing)
        .Upload3D(
            {.data = pixels.data(), .width = kVolumetricNoiseSize, .height = kVolumetricNoiseSize, .depth = kVolumetricNoiseSize,
             .format = VK_FORMAT_R8G8B8A8_UNORM, .debugName = "Volumetric.Noise3D"}
        )
        .transform([this, &allocator](Vk::TextureResource tex) -> void {
            DestroyNoise(allocator);
            _noiseView  = tex.view;
            _noiseImage = std::move(tex.image);
        });
}

void VolumetricFogSystem::DestroyNoise(Vk::Allocator& allocator) noexcept {
    _noiseView = {};
    allocator.DestroyImage(_noiseImage);
}

void VolumetricFogSystem::InitSamplers(Vk::HeapManager& heapManager, Vk::Sampler shadowSampler) noexcept {
    const Vk::Sampler repeatSampler = Vk::Sampler::LinearRepeat().WithoutMips();
    Vk::InitHeapPassSamplers<Shaders::VolumetricFogInject>(
        heapManager, _fogInject.heapBindings, Vk::SamplerSlot<"noiseSampler">(repeatSampler)
    );
    Vk::InitHeapPassSamplers<Shaders::VolumetricLightInject>(
        heapManager, _lightInject.heapBindings, Vk::SamplerSlot<"shadowSampler">(shadowSampler)
    );
}

auto VolumetricFogSystem::Clear() noexcept -> Vk::FixedDoubleBufferedComputePass<VolumetricClearLayout>& {
    return _clear;
}

auto VolumetricFogSystem::FogInject() noexcept -> Vk::FixedDoubleBufferedComputePass<VolumetricFogInjectLayout>& {
    return _fogInject;
}

auto VolumetricFogSystem::LightInject() noexcept -> Vk::FixedDoubleBufferedComputePass<VolumetricLightInjectLayout>& {
    return _lightInject;
}

auto VolumetricFogSystem::Integrate() noexcept -> Vk::FixedDoubleBufferedComputePass<VolumetricIntegrationLayout>& {
    return _integrate;
}

auto VolumetricFogSystem::NoiseWrite() const noexcept -> Vk::ImageWrite {
    return Vk::ImageWrite {_noiseView};
}

auto VolumetricFogSystem::VoxelDispatchExtent() const noexcept -> VkExtent3D {
    const auto& dispatch = _clear.fixedDispatchSize;
    return {.width = dispatch[0], .height = dispatch[1], .depth = dispatch[2]};
}

}
