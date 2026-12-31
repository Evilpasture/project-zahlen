// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/UI/UI.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/Renderer.hpp"
#include "Render/Resources.hpp"
#include "Render/TextureManager.hpp"
#include <ShaderBindings.hpp>
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Core/BatchResult.hpp>
#include <Core/Error.hpp>
#include <Zahlen/GUI/Data.hpp>
#include <Core/EngineLog.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/Vertex.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ZHLN::Renderer {

namespace {

enum class UIError : uint8_t {
    SetupFailed ZHLN_ANNOTATION(ZHLN::Description<"UIRenderer pipeline or buffer setup failed"> {}) = 1,
};

constexpr uint32_t kMaxUiVertices = 100'000;

} // namespace


UI::UI(Device& deviceRef, SceneBindings& bindingsRef, TextureManager& textureManager) noexcept:
    _textureManager(&textureManager), _device(&deviceRef), _bindings(&bindingsRef) {
}

UI::~UI() = default;  // _vbos are arena spans: Device destroys the pages

UI::UI(UI&&) noexcept                    = default;
auto UI::operator=(UI&&) noexcept -> UI& = default;

auto UI::Init(VkFormat presentFormat) -> std::expected<void, ErrorCode> {
    DestroyBuffers();

    const Vk::ReflectedStageInput reflectInputs[2] = {
        {.shader = Vk::CreateShaderDesc<Shaders::Modules::UiVS>(), .stage = VK_SHADER_STAGE_VERTEX_BIT},
        {.shader = Vk::CreateShaderDesc<Shaders::Modules::UiPS>(), .stage = VK_SHADER_STAGE_FRAGMENT_BIT},
    };
    Vk::ReflectedLayout uiLayout;
    if (!uiLayout.Build(_device->ctx.Device(), std::span {reflectInputs})) {
        return std::unexpected(UIError::SetupFailed);
    }

    _mappings = Vk::HeapMappingBuilder {_bindings->HeapManagerRef()}
                    .Sampler(0, 0, _bindings->globalSamplerSlot)
                    .BindlessTextureArray(0, 1, _textureManager->BindlessBaseSlotID())
                    .Build();

    auto uiShaders = Vk::ShaderStagesView::Create<Shaders::Modules::UiVS, Shaders::Modules::UiPS>();
    if (!uiShaders) {
        return std::unexpected(uiShaders.error());
    }

    // Every UI variant draws with the same two bindings: materialize them once,
    // for the length of this init.
    Vk::HeapMappingArena mappingArena {_bindings->HeapManagerRef()};
    return [&] -> std::expected<void, ErrorCode> {
        const auto*          mappings = mappingArena.Map(_mappings);

        _pipelines               = {};
        _fallbackPipeline        = {};
        _fallbackFormat          = VK_FORMAT_UNDEFINED;
        auto           MakeBuilder   = [&]() {
            Vk::PipelineBuilder builder;
            builder.Shaders(*uiShaders).Binaries(&_device->pipelineBinaries).HeapMappings(mappings, mappings).AlphaBlend().CullNone();
            return builder;
        };
        auto BuildVariant = [&]<Vk::Format::IsFormat FormatTag>(auto& pipeline) -> std::expected<void, ErrorCode> {
            auto result = std::move(MakeBuilder()).ColorFormats<FormatTag>().NoDepth().Build(_device->ctx.Device());
            if (!result) {
                return std::unexpected(result.error());
            }
            pipeline = std::move(*result);
            return {};
        };

        // Each variant is a separate pipeline and a separate question. The batch is
        // what lets them be asked that way: every one is attempted, the ones that
        // built are counted, and the failures are reported per format instead of the
        // first one standing in for them. (The accumulator this replaces was
        // `std::expected<void, ErrorCode> built`, gated on `if (built && ...)`: it
        // stopped trying after the first failure and then failed the init outright,
        // so a driver that could not make the HDR pipeline -- a format this renderer
        // only asks for when the swapchain presents it -- cost the app its whole UI.)
        std::size_t pipelineCount = 0;
        {
            struct VariantFailure {
                VkFormat  format = VK_FORMAT_UNDEFINED;
                ErrorCode error;
            };
            BatchResult<VkFormat, VariantFailure> built;

            std::apply(
                [&](auto&... pipelines) {
                    (
                        [&] {
                            using Pipeline            = std::remove_cvref_t<decltype(pipelines)>;
                            using FormatTag           = typename Pipeline::FormatSet::template color_tag<0>;
                            constexpr VkFormat format = Pipeline::FormatSet::color_formats[0];
                            if (format != presentFormat && format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_R16G16B16A16_SFLOAT) {
                                return;
                            }
                            if (auto variant = BuildVariant.template operator()<FormatTag>(pipelines); variant) {
                                built.AddSuccess(format);
                            } else {
                                built.EmplaceError(VariantFailure {.format = format, .error = variant.error()});
                            }
                        }(),
                        ...);
                },
                _pipelines.pipelines
            );

            built.ForEachError([](const VariantFailure& failure) {
                kLog.Warn(
                    "UIRenderer: no UI pipeline for VkFormat {} ({}); UI targets in that format will be refused rather than drawn.",
                    static_cast<uint32_t>(failure.format), failure.error
                );
            });
            pipelineCount = built.SuccessCount();
        }

        if (!_pipelines.Supports(presentFormat)) {
            auto fallback = std::move(MakeBuilder()).ColorFormats(std::array {presentFormat}).NoDepth().Build(_device->ctx.Device());
            if (!fallback) {
                return std::unexpected(fallback.error());
            }
            _fallbackPipeline = fallback->Release();
            _fallbackFormat   = presentFormat;
            ++pipelineCount;
        }

        const size_t bufferSize = static_cast<size_t>(kMaxUiVertices) * (sizeof(VertexPosition) + sizeof(VertexSurface));
        auto         spans      = _device->AllocatePerFrameBytes(
            bufferSize, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU
        );
        if (!spans) {
            return std::unexpected(spans.error());
        }
        for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
            _vbos[i] = (*spans)[i];
        }
        _initialized = true;
        Log("UIRenderer: {} format-matched pipelines + double-buffered VBOs ({} bytes).", pipelineCount, bufferSize);
        return {};
    }();
}

void UI::DestroyBuffers() noexcept {
    // spans own nothing: Device releases the arena pages
    for (auto& span: _vbos) {
        span = {};
    }
}

void UI::BeginFrame() noexcept {
    if (_initialized) {
        ++_frameEpoch;
    }
}

auto UI::SupportsFormat(VkFormat colorFormat) const noexcept -> bool {
    return _initialized && (_pipelines.Supports(colorFormat) || (_fallbackFormat == colorFormat && _fallbackPipeline.Valid()));
}

template <typename DrawBatch>
void UI::RecordBatches(
    Vk::CommandEncoder& encoder,
    uint32_t            width,
    uint32_t            height,
    uint32_t            frameIndex,
    UIDrawData          uiData,
    DrawBatch&&         drawBatch
) noexcept {
    if (!_initialized || uiData.Empty() || width == 0 || height == 0) {
        return;
    }

    const uint32_t slot        = Vk::FrameSlot(frameIndex);
    auto&          vbo         = _vbos[slot];
    // One allocation, two streams of two different types: the vertex count is the
    // size of a position-plus-surface pair, so this buffer stays byte-addressed.
    const size_t   maxVertices = vbo.Size() / (sizeof(VertexPosition) + sizeof(VertexSurface));

    if (_arenaFrame[slot] != _frameEpoch) {
        _arenaFrame[slot]  = _frameEpoch;
        _arenaOffset[slot] = 0;
    }
    const uint32_t vertexOffset = _arenaOffset[slot];
    const uint32_t room         = vertexOffset < maxVertices ? static_cast<uint32_t>(maxVertices) - vertexOffset : 0u;
    const uint32_t safeCount    = std::min({static_cast<uint32_t>(uiData.positions.size()), static_cast<uint32_t>(uiData.surfaces.size()), room});
    if (safeCount == 0) {
        return;
    }

    auto mapped = vbo.Map(_device->allocator);
    if (!mapped)
        return;
    auto* positions      = mapped->cast<VertexPosition>();
    auto* basePosPtr     = positions + vertexOffset;
    auto* baseSurfacePtr = reinterpret_cast<VertexSurface*>(positions + maxVertices) + vertexOffset;
    std::memcpy(basePosPtr, uiData.positions.data(), safeCount * sizeof(VertexPosition));
    std::memcpy(baseSurfacePtr, uiData.surfaces.data(), safeCount * sizeof(VertexSurface));

    _arenaOffset[slot] = vertexOffset + safeCount;

    Slang::UIObjectConstants uipc {};
    // Preserve the UI's top-left-origin projection (unlike the 3D ortho
    // helper, this has a positive Y scale).
    const float uiWidth  = static_cast<float>(width);
    const float uiHeight = static_cast<float>(height);
    uipc.orthoMatrix =
        Mat4x4::FromCols({2.0f / uiWidth, 0.0f, 0.0f, 0.0f}, {0.0f, 2.0f / uiHeight, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}, {-1.0f, -1.0f, 0.0f, 1.0f});

    const VkRect2D defaultScissor = {
        .offset = {.x = 0, .y = 0},
        .extent = {.width = width, .height = height},
    };
    const VkDeviceAddress baseVboAddress = _vbos[slot].Address().Get();

    for (const auto& batch: uiData.batches) {
        if (batch.vertexStart >= safeCount)
            continue;
        const uint32_t batchCount = std::min(batch.vertexCount, safeCount - batch.vertexStart);
        if (batchCount == 0)
            continue;

        uint32_t albedo = batch.bindlessTextureIndex;
        if (albedo == 0 && _textureManager != nullptr) {
            albedo = _textureManager->GetBindlessIndex(batch.texture);
        }
        uipc.albedoIdx       = albedo;
        uipc.isSDF           = batch.isSDF ? 1u : 0u;
        uipc.useTextureColor = batch.useTextureColor ? 1u : 0u;
        uipc.posAddress      = baseVboAddress + (vertexOffset + batch.vertexStart) * sizeof(VertexPosition);
        uipc.surfaceAddress  = baseVboAddress + (maxVertices * sizeof(VertexPosition)) + (vertexOffset + batch.vertexStart) * sizeof(VertexSurface);

        Vk::ScopedScissor scissorGuard(
            encoder.cmd, {.target   = batch.useScissor ?
                                          VkRect2D {
                                              .offset = {.x = batch.scissorRect.x, .y = batch.scissorRect.y},
                                              .extent = {.width = batch.scissorRect.width, .height = batch.scissorRect.height},
                                          } :
                                          defaultScissor,
                          .fallback = defaultScissor}
        );

        drawBatch(encoder, batchCount, uipc);
    }
}

template <Vk::Format::IsFormat Format>
void UI::Record(
    const UIColorPass<Format>& pass,
    Vk::CommandEncoder&        encoder,
    uint32_t                   width,
    uint32_t                   height,
    uint32_t                   frameIndex,
    UIDrawData                 uiData
) noexcept {
    if (!_initialized || !_pipelines.Get<Format>().Valid() || uiData.Empty() || width == 0 || height == 0) {
        return;
    }

    pass.Bind(encoder.cmd, _pipelines.Get<Format>());
    RecordBatches(encoder, width, height, frameIndex, uiData, [](Vk::CommandEncoder& cmd, uint32_t count, const auto& constants) {
        cmd.DrawHeap<Shaders::Modules::UiVS, Shaders::Modules::UiPS>(count, 1, constants);
    });
}

void UI::RecordFallback(
    Vk::CommandEncoder& encoder,
    uint32_t            width,
    uint32_t            height,
    uint32_t            frameIndex,
    VkFormat            colorFormat,
    UIDrawData          uiData
) noexcept {
    if (!_initialized || _fallbackFormat != colorFormat || !_fallbackPipeline.Valid()) {
        return;
    }
    const VkPipeline pipeline = _fallbackPipeline.Get();
    RecordBatches(encoder, width, height, frameIndex, uiData, [pipeline](Vk::CommandEncoder& cmd, uint32_t count, const auto& constants) {
        cmd.DrawInstanced<Shaders::Modules::UiVS, Shaders::Modules::UiPS>({.pipeline = pipeline, .vertexCount = count, .instanceCount = 1}, constants);
    });
}

template void UI::Record<
    Vk::Format::B8G8R8A8_SRGB>(const UIColorPass<Vk::Format::B8G8R8A8_SRGB>&, Vk::CommandEncoder&, uint32_t, uint32_t, uint32_t, UIDrawData) noexcept;
template void UI::Record<
    Vk::Format::B8G8R8A8_UNorm>(const UIColorPass<Vk::Format::B8G8R8A8_UNorm>&, Vk::CommandEncoder&, uint32_t, uint32_t, uint32_t, UIDrawData) noexcept;
template void UI::Record<
    Vk::Format::R8G8B8A8_SRGB>(const UIColorPass<Vk::Format::R8G8B8A8_SRGB>&, Vk::CommandEncoder&, uint32_t, uint32_t, uint32_t, UIDrawData) noexcept;
template void UI::Record<
    Vk::Format::R8G8B8A8_UNorm>(const UIColorPass<Vk::Format::R8G8B8A8_UNorm>&, Vk::CommandEncoder&, uint32_t, uint32_t, uint32_t, UIDrawData) noexcept;
template void UI::Record<Vk::Format::R16G16B16A16_SFloat>(
    const UIColorPass<Vk::Format::R16G16B16A16_SFloat>&,
    Vk::CommandEncoder&,
    uint32_t,
    uint32_t,
    uint32_t,
    UIDrawData
) noexcept;

} // namespace ZHLN::Renderer
