// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "EngineCOM.hpp"

#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <render/RenderContext.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ZHLN::COM {

namespace {

class CapturedFrameCOM final : public Implements<CapturedFrameCOM, ICapturedFrame> {
  public:
    explicit CapturedFrameCOM(ZHLN::CapturedFrame frame) noexcept : _frame(std::move(frame)) {}

    [[nodiscard]] CaptureInfo Info() const noexcept override {
        return CaptureInfo {
            .extent    = _frame.extent,
            .format    = _frame.format,
            .metrics   = _frame.metrics,
            .byteCount = _frame.pixels.size(),
        };
    }

    [[nodiscard]] Span<const uint8_t> Pixels() const noexcept override {
        return Span<const uint8_t>(_frame.pixels.data(), _frame.pixels.size());
    }

  private:
    ZHLN::CapturedFrame _frame;
};


} // namespace

Result<uint32_t> EngineCOM::AllocateJoints(uint32_t count) noexcept {
    const auto offset = Device().AllocateJoints(count);
    if (offset == UINT32_MAX) return Error::InvalidArgument;
    return offset;
}

Result<void> EngineCOM::RetainJoints(uint32_t offset) noexcept {
    return Device().RetainJoints(offset) ? Result<void>(Success) : Result<void>(Error::InvalidArgument);
}

void EngineCOM::FreeJoints(uint32_t offset, uint32_t count) noexcept {
    if (count == 0) return;
    Device().FreeJoints(offset, count);
}

Result<void> EngineCOM::UpdateJointMatrices(uint32_t offset, Span<const Mat4x4> matrices) noexcept {
    if (!Valid(matrices)) return Error::NullArgument;
    // Bounds are validated by RenderContext against its own joint buffers.
    if (matrices.size) {
        if (auto res = Device().UpdateJointMatrices(offset, {matrices.data, matrices.size}); !res) return ToComError(res.error());
    }
    return Success;
}

Result<uint32_t> EngineCOM::AllocateMorphDeltas(Span<const float> deltas) noexcept {
    if (!Valid(deltas)) return Error::NullArgument;
    if (deltas.size == 0 || deltas.size > UINT32_MAX || deltas.size % 4 != 0) return Error::InvalidArgument;
    const auto offset = Device().AllocateMorphDeltas(deltas);
    if (offset == UINT32_MAX) return Error::InvalidArgument;
    return offset;
}

void EngineCOM::FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept {
    if (count == 0) return;
    Device().FreeMorphDeltas(offset, count);
}

Result<TextureID> EngineCOM::CreateTextureCube(const ChainInNode* chain) noexcept {
    const auto info = ReadNode<TextureCubeCreateInfo>(chain);
    if (!info.HasValue()) return ToComError(info.Error());
    const auto& cube = info.Value();
    const uint64_t texels = uint64_t(cube.faceSize) * cube.faceSize;
    if (!cube.faceSize || texels > SIZE_MAX / 4) return Error::InvalidArgument;
    std::array<std::span<const std::byte>, 6> faces;
    for (size_t i = 0; i < faces.size(); ++i) {
        if (!Valid(cube.faces[i])) return Error::NullArgument;
        if (cube.faces[i].size != texels * 4) return Error::InvalidArgument;
        faces[i] = cube.faces[i];
    }
    const auto result = Device().CreateTextureCube(faces, cube.faceSize);
    if (!result) return ToComError(result.error());
    if (!result->IsValid()) return Error::AllocationFailed;
    return *result;
}

Result<TextureID> EngineCOM::CreateRenderTexture(Extent2D extent, TextureFormat format) noexcept {
    if (!extent.width || !extent.height) return Error::InvalidArgument;
    if (format != TextureFormat::RGBA8_UNorm && format != TextureFormat::RGBA16F) {
        return Error::InvalidArgument;
    }
    const auto result = Device().CreateRenderTexture(extent, format);
    if (!result) return ToComError(result.error());
    if (!result->IsValid()) return Error::AllocationFailed;
    return *result;
}

void EngineCOM::DestroyRenderTexture(TextureID texture) noexcept { Device().DestroyRenderTexture(texture); }

Result<void> EngineCOM::SetEnvironmentRadiance(const ChainInNode* chain) noexcept {
    const auto info = ReadNode<EnvironmentRadianceInfo>(chain);
    if (!info.HasValue()) return ToComError(info.Error());
    const auto& env = info.Value();
    if (!Valid(env.rgba) || !Valid(env.lightingRgba) || !Valid(env.diffuseSH)) return Error::NullArgument;
    const uint64_t texels = uint64_t(env.extent.width) * env.extent.height;
    if (!texels || texels > SIZE_MAX / 4 || env.rgba.size != texels * 4 ||
        (env.lightingRgba.size && env.lightingRgba.size != env.rgba.size) ||
        (env.diffuseSH.size && env.diffuseSH.size != 9)) return Error::InvalidArgument;
    const auto result = Device().SetEnvironmentRadiance(Renderer::EnvironmentRadianceDesc {
        .rgba = env.rgba, .lightingRgba = env.lightingRgba, .diffuseSH = env.diffuseSH,
        .extent = env.extent, .contentHash = env.contentHash, .renderSkybox = env.renderSkybox});
    if (!result) return ToComError(result.error());
    return Success;
}

Result<void> EngineCOM::ClearEnvironmentRadiance() noexcept {
    const auto result = Device().SetEnvironmentRadiance({});
    if (!result) return ToComError(result.error());
    return Success;
}

Result<ICapturedFrame*> EngineCOM::AcquireCapturedFrame() noexcept {
    auto frame = Device().CaptureFrame();
    if (!frame) return ToComError(frame.error());
    auto* obj = new (std::nothrow) CapturedFrameCOM(std::move(*frame));
    if (obj == nullptr) return Error::AllocationFailed;
    return static_cast<ICapturedFrame*>(obj);
}

// -------------------------------------------------------- IGraphicsDevice
void EngineCOM::SetResolution(Extent2D resolution) noexcept {
    Device().SetResolution(resolution);
}

void EngineCOM::SetViewport(ViewportRect viewport) noexcept {
    Device().SetViewport(viewport);
}

ViewportRect EngineCOM::Viewport() const noexcept {
    return Device().GetViewport();
}

uint32_t EngineCOM::FrameIndex() const noexcept {
    return Device().GetFrameIndex();
}

GraphicsDeviceInfo EngineCOM::GetDeviceInfo() const noexcept {
    const auto info = Device().GetInfo();
    return GraphicsDeviceInfo {
        .rendererName         = String64(info.rendererName),
        .gpuName              = String256(info.gpuName),
        .deviceType           = info.deviceType,
        .presentationMode     = info.presentationMode,
        .pacingPolicy         = info.pacingPolicy,
        .meshShadingSupported = info.meshShadingSupported,
        .meshShadingActive    = info.meshShadingActive,
        .rayTracingSupported  = info.rayTracingSupported,
    };
}

void EngineCOM::ApplySettings(Span<const SettingEntry> entries) noexcept {
    if (!Valid(entries)) {
        return;
    }
    if (entries.size == 0) return;
    GraphicsSettings merged = Device().GetSettings();
    if (UnpackSliceSettings(merged, std::span<const SettingEntry>(entries.data, entries.size))) {
        Device().ApplySettings(merged);
    }
}

Option<SettingEntry> EngineCOM::GetSetting(uint64_t keyHash) const noexcept {
    return FindSliceSetting(Device().GetSettings(), keyHash);
}

IArrayView<SettingEntry>* EngineCOM::ReadSettingsSnapshot() const noexcept {
    const auto packed = PackSliceSettings(Device().GetSettings());
    return MakeArrayViewCopy<SettingEntry>(packed);
}

Result<IArrayView<uint8_t>*> EngineCOM::ReadPipelineBinaryData() const noexcept {
    const std::vector<uint8_t> binaries = Device().GetPipelineBinaryData();
    return MakeArrayViewCopy<uint8_t>(binaries);
}

Result<BufferID> EngineCOM::AllocateBuffer(BufferUsage usage, size_t byteSize, uint32_t stride) noexcept {
    if (byteSize == 0) return Error::InvalidArgument;
    Render::Buffer desc {};
    desc.usage  = usage;
    desc.size   = byteSize;
    desc.stride = stride;
    const BufferID created = Device().CreateBuffer(desc);
    if (!created.IsValid()) return Error::AllocationFailed;
    return created;
}

Result<BufferID> EngineCOM::CreateBuffer(BufferUsage usage, Span<const std::byte> initialData, uint32_t stride) noexcept {
    if (initialData.data == nullptr || initialData.size == 0) return Error::InvalidArgument;
    Render::Buffer desc {};
    desc.usage  = usage;
    desc.data   = std::span<const std::byte>(initialData);
    desc.size   = initialData.size;
    desc.stride = stride;
    const BufferID created = Device().CreateBuffer(desc);
    if (!created.IsValid()) return Error::AllocationFailed;
    return created;
}

Result<BufferID> EngineCOM::CreateMeshletBuffer(Span<const Render::Meshlet> meshlets) noexcept {
    if (!Valid(meshlets)) return Error::NullArgument;
    if (meshlets.size == 0) return Error::InvalidArgument;
    const BufferID created = Device().CreateMeshletBuffer(std::span<const Render::Meshlet>(meshlets.data, meshlets.size));
    if (!created.IsValid()) return Error::AllocationFailed;
    return created;
}

void EngineCOM::DestroyBuffer(BufferID handle) noexcept {
    Device().DestroyBuffer(handle);
}

Result<void> EngineCOM::UpdateBuffer(BufferID handle, Span<const std::byte> data) noexcept {
    const auto outcome = Device().UpdateBuffer(handle, std::span<const std::byte>(data));
    if (!outcome) return ToComError(outcome.error());
    return Success;
}

Result<TextureID> EngineCOM::CreateTexture(const ChainInNode* chain) noexcept {
    const auto info = ReadNode<Texture2DCreateInfo>(chain);
    if (!info.HasValue()) return ToComError(info.Error());
    const auto& tex = info.Value();
    if (!Valid(tex.pixels)) return Error::NullArgument;
    if (tex.mips != MipMode::Generate && tex.mips != MipMode::Single) {
        return Error::InvalidArgument;
    }
    const size_t   bpp    = BytesPerPixel(tex.format);
    const uint64_t texels = uint64_t(tex.extent.width) * tex.extent.height;
    if (bpp == 0u || texels == 0u || texels > SIZE_MAX / bpp || tex.pixels.size != static_cast<size_t>(texels) * bpp) {
        return Error::InvalidArgument;
    }
    auto texRes = Device().CreateTexture(
        tex.extent, std::span<const std::byte>(tex.pixels), tex.format, tex.mips
    );
    if (!texRes) return ToComError(texRes.error());
    if (!texRes->IsValid()) return Error::AllocationFailed;
    return *texRes;
}

Result<void> EngineCOM::RegisterTexture(TextureID id, const ChainInNode* chain) noexcept {
    if (!id.IsValid() || id <= SystemTextures::FlatNormal) return Error::InvalidArgument;
    const auto info = ReadNode<Texture2DCreateInfo>(chain);
    if (!info.HasValue()) return ToComError(info.Error());
    const auto& tex = info.Value();
    if (!Valid(tex.pixels)) return Error::NullArgument;
    if (tex.mips != MipMode::Generate && tex.mips != MipMode::Single) {
        return Error::InvalidArgument;
    }
    const size_t   bpp    = BytesPerPixel(tex.format);
    const uint64_t texels = uint64_t(tex.extent.width) * tex.extent.height;
    if (bpp == 0u || texels == 0u || texels > SIZE_MAX / bpp || tex.pixels.size != static_cast<size_t>(texels) * bpp) {
        return Error::InvalidArgument;
    }
    auto texRes = Device().RegisterTexture(
        id, tex.extent, std::span<const std::byte>(tex.pixels), tex.format, tex.mips
    );
    if (!texRes) return ToComError(texRes.error());
    return Success;
}

void EngineCOM::UnloadTexture(TextureID handle) noexcept {
    Device().UnloadTexture(handle);
}

Result<void> EngineCOM::BuildBufferBLAS(BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount) noexcept {
    const auto built = Device().BuildBufferBLAS(positions, vertexCount, indices, indexCount);
    if (!built) return ToComError(built.error());
    return Success;
}

} // namespace ZHLN::COM
