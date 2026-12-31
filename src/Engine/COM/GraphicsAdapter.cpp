// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Engine.hpp"

#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include <Render/Context.hpp>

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

Result<uint32_t> Engine::AllocateJoints(uint32_t count) noexcept {
    const auto offset = Device().AllocateJoints(count);
    if (offset == UINT32_MAX) return Error::InvalidArgument;
    return offset;
}

Result<void> Engine::RetainJoints(uint32_t offset) noexcept {
    return Device().RetainJoints(offset) ? Result<void>(Success) : Result<void>(Error::InvalidArgument);
}

void Engine::FreeJoints(uint32_t offset, uint32_t count) noexcept {
    if (count == 0) return;
    Device().FreeJoints(offset, count);
}

Result<void> Engine::UpdateJointMatrices(uint32_t offset, Span<const Mat4x4> matrices) noexcept {
    if (!Valid(matrices)) return Error::NullArgument;
    // Bounds are validated by Context against its own joint buffers.
    if (matrices.size()) {
        if (auto res = Device().UpdateJointMatrices(offset, {matrices.data(), matrices.size()}); !res) return ToComError(res.error());
    }
    return Success;
}

Result<uint32_t> Engine::AllocateMorphDeltas(Span<const float> deltas) noexcept {
    if (!Valid(deltas)) return Error::NullArgument;
    if (deltas.size() == 0 || deltas.size() > UINT32_MAX || deltas.size() % 4 != 0) return Error::InvalidArgument;
    const auto offset = Device().AllocateMorphDeltas(deltas);
    if (offset == UINT32_MAX) return Error::InvalidArgument;
    return offset;
}

void Engine::FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept {
    if (count == 0) return;
    Device().FreeMorphDeltas(offset, count);
}

Result<TextureID> Engine::CreateTextureCube(const ChainInNode* chain) noexcept {
    const auto info = ReadNode<TextureCubeCreateInfo>(chain);
    if (!info.HasValue()) return ToComError(info.Error());
    const auto& cube = info.Value();
    const uint64_t texels = uint64_t(cube.faceSize) * cube.faceSize;
    if (!cube.faceSize || texels > SIZE_MAX / 4) return Error::InvalidArgument;
    std::array<std::span<const std::byte>, 6> faces;
    for (size_t i = 0; i < faces.size(); ++i) {
        if (!Valid(cube.faces[i])) return Error::NullArgument;
        if (cube.faces[i].size() != texels * 4) return Error::InvalidArgument;
        faces[i] = cube.faces[i];
    }
    const auto result = Device().CreateTextureCube(faces, cube.faceSize);
    if (!result) return ToComError(result.error());
    if (!result->IsValid()) return Error::AllocationFailed;
    return *result;
}

Result<TextureID> Engine::CreateRenderTexture(Extent2D extent, TextureFormat format) noexcept {
    if (!extent.width || !extent.height) return Error::InvalidArgument;
    if (format != TextureFormat::RGBA8_UNorm && format != TextureFormat::RGBA16F) {
        return Error::InvalidArgument;
    }
    const auto result = Device().CreateRenderTexture(extent, format);
    if (!result) return ToComError(result.error());
    if (!result->IsValid()) return Error::AllocationFailed;
    return *result;
}

void Engine::DestroyRenderTexture(TextureID texture) noexcept { Device().DestroyRenderTexture(texture); }

Result<void> Engine::SetEnvironmentRadiance(const ChainInNode* chain) noexcept {
    const auto info = ReadNode<EnvironmentRadianceInfo>(chain);
    if (!info.HasValue()) return ToComError(info.Error());
    const auto& env = info.Value();
    if (!Valid(env.rgba) || !Valid(env.lightingRgba) || !Valid(env.diffuseSH)) return Error::NullArgument;
    const uint64_t texels = uint64_t(env.extent.width) * env.extent.height;
    if (!texels || texels > SIZE_MAX / 4 || env.rgba.size() != texels * 4 ||
        (env.lightingRgba.size() && env.lightingRgba.size() != env.rgba.size()) ||
        (env.diffuseSH.size() && env.diffuseSH.size() != 9)) return Error::InvalidArgument;
    static_assert(sizeof(FixedArray<float, 3>) == sizeof(std::array<float, 3>) &&
                  alignof(FixedArray<float, 3>) == alignof(std::array<float, 3>));
    const std::span<const std::array<float, 3>> diffuseSH {
        reinterpret_cast<const std::array<float, 3>*>(env.diffuseSH.data()),
        env.diffuseSH.size(),
    };
    const auto result = Device().SetEnvironmentRadiance(Renderer::EnvironmentRadianceDesc {
        .rgba = env.rgba, .lightingRgba = env.lightingRgba, .diffuseSH = diffuseSH,
        .extent = env.extent, .contentHash = env.contentHash, .renderSkybox = env.renderSkybox});
    if (!result) return ToComError(result.error());
    return Success;
}

Result<void> Engine::ClearEnvironmentRadiance() noexcept {
    const auto result = Device().SetEnvironmentRadiance({});
    if (!result) return ToComError(result.error());
    return Success;
}

Result<CapturedImage> Engine::AcquireCapturedImage() noexcept {
    auto captured = Device().CaptureFrame();
    if (!captured) return ToComError(captured.error());
    const Extent2D    extent = captured->Extent();
    const PixelFormat format = captured->Format();
    std::vector<uint8_t> bytes = std::move(*captured).TakePixels();
    const size_t byteCount = bytes.size();
    // MakeArrayView answers an allocation failure with its shared empty view
    // rather than null, so the size is what distinguishes real bytes from none.
    auto* pixels = MakeArrayView<uint8_t>(std::move(bytes));
        if (pixels == nullptr || pixels->Items().size() != byteCount) {
        if (pixels != nullptr) pixels->Release();
        return Error::AllocationFailed;
    }
    return CapturedImage {
        .extent = extent,
        .format = format,
        .pixels = pixels,
    };
}

// -------------------------------------------------------- IGraphicsDevice
void Engine::SetResolution(Extent2D resolution) noexcept {
    Device().SetResolution(resolution);
}

void Engine::SetViewport(ViewportRect viewport) noexcept {
    Device().SetViewport(viewport);
}

ViewportRect Engine::Viewport() const noexcept {
    return Device().GetViewport();
}

uint32_t Engine::FrameIndex() const noexcept {
    return Device().GetFrameIndex();
}

GraphicsDeviceInfo Engine::GetDeviceInfo() const noexcept {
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

void Engine::ApplySettings(Span<const SettingEntry> entries) noexcept {
    if (!Valid(entries)) {
        return;
    }
    if (entries.size() == 0) return;
    GraphicsSettings merged = Device().GetSettings();
    if (UnpackSliceSettings(merged, std::span<const SettingEntry>(entries.data(), entries.size()))) {
        Device().ApplySettings(merged);
    }
}

Option<SettingEntry> Engine::GetSetting(uint64_t keyHash) const noexcept {
    return FindSliceSetting(Device().GetSettings(), keyHash);
}

IArrayView<SettingEntry>* Engine::ReadSettingsSnapshot() const noexcept {
    const auto packed = PackSliceSettings(Device().GetSettings());
    return MakeArrayViewCopy<SettingEntry>(packed);
}

Result<IArrayView<uint8_t>*> Engine::ReadPipelineBinaryData() const noexcept {
    const std::vector<uint8_t> binaries = Device().GetPipelineBinaryData();
    return MakeArrayViewCopy<uint8_t>(binaries);
}

Result<BufferID> Engine::AllocateBuffer(BufferUsage usage, size_t byteSize, uint32_t stride) noexcept {
    if (byteSize == 0) return Error::InvalidArgument;
    Render::Buffer desc {};
    desc.usage  = usage;
    desc.size   = byteSize;
    desc.stride = stride;
    const BufferID created = Device().CreateBuffer(desc);
    if (!created.IsValid()) return Error::AllocationFailed;
    return created;
}

Result<BufferID> Engine::CreateBuffer(BufferUsage usage, Span<const std::byte> initialData, uint32_t stride) noexcept {
    if (initialData.data() == nullptr || initialData.size() == 0) return Error::InvalidArgument;
    Render::Buffer desc {};
    desc.usage  = usage;
    desc.data   = std::span<const std::byte>(initialData);
    desc.size   = initialData.size();
    desc.stride = stride;
    const BufferID created = Device().CreateBuffer(desc);
    if (!created.IsValid()) return Error::AllocationFailed;
    return created;
}

Result<BufferID> Engine::CreateMeshletBuffer(Span<const Render::Meshlet> meshlets) noexcept {
    if (!Valid(meshlets)) return Error::NullArgument;
    if (meshlets.size() == 0) return Error::InvalidArgument;
    const BufferID created = Device().CreateMeshletBuffer(std::span<const Render::Meshlet>(meshlets.data(), meshlets.size()));
    if (!created.IsValid()) return Error::AllocationFailed;
    return created;
}

void Engine::RetainBuffer(BufferID handle) noexcept {
    Device().RetainBuffer(handle);
}

void Engine::DestroyBuffer(BufferID handle) noexcept {
    Device().DestroyBuffer(handle);
}

Result<void> Engine::UpdateBuffer(BufferID handle, Span<const std::byte> data) noexcept {
    const auto outcome = Device().UpdateBuffer(handle, std::span<const std::byte>(data));
    if (!outcome) return ToComError(outcome.error());
    return Success;
}

Result<TextureID> Engine::CreateTexture(const ChainInNode* chain) noexcept {
    const auto info = ReadNode<Texture2DCreateInfo>(chain);
    if (!info.HasValue()) return ToComError(info.Error());
    const auto& tex = info.Value();
    if (!Valid(tex.pixels)) return Error::NullArgument;
    if (tex.mips != MipMode::Generate && tex.mips != MipMode::Single) {
        return Error::InvalidArgument;
    }
    const size_t   bpp    = BytesPerPixel(tex.format);
    const uint64_t texels = uint64_t(tex.extent.width) * tex.extent.height;
    if (bpp == 0u || texels == 0u || texels > SIZE_MAX / bpp || tex.pixels.size() != static_cast<size_t>(texels) * bpp) {
        return Error::InvalidArgument;
    }
    auto texRes = Device().CreateTexture(
        tex.extent, std::span<const std::byte>(tex.pixels), tex.format, tex.mips
    );
    if (!texRes) return ToComError(texRes.error());
    if (!texRes->IsValid()) return Error::AllocationFailed;
    return *texRes;
}

void Engine::RetainTexture(TextureID handle) noexcept {
    Device().RetainTexture(handle);
}

void Engine::UnloadTexture(TextureID handle) noexcept {
    Device().UnloadTexture(handle);
}

Result<void> Engine::BuildBufferBLAS(BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount) noexcept {
    const auto built = Device().BuildBufferBLAS(positions, vertexCount, indices, indexCount);
    if (!built) return ToComError(built.error());
    return Success;
}

} // namespace ZHLN::COM
