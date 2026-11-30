// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/IGraphicsDevice.hpp>
namespace ZHLN::COM {
// Stack-owned, borrowed COM decorator for resource-lifetime regression tests.
// It never queries or unwraps a native Engine/renderer.
struct StudioGraphicsProbe final : IGraphicsDevice {
    using IGraphicsDevice::ApplySettings;
    using IGraphicsDevice::CreateBuffer;
    using IGraphicsDevice::CreateMaterial;
    using IGraphicsDevice::CreateTexture;
    using IGraphicsDevice::RegisterMaterial;

    IGraphicsDevice& next;
    bool failMaterial = false;
    uint32_t createdMeshes = 0, destroyedMeshes = 0, createdTextures = 0, unloadedTextures = 0;
    explicit StudioGraphicsProbe(IGraphicsDevice& device): next(device) {}
    uint32_t AddRef() noexcept override { return 1; }
    uint32_t Release() noexcept override { return 1; }
    void* QueryRaw(InterfaceID) noexcept override { return nullptr; }
    void SetResolution(Extent2D resolution) noexcept override { next.SetResolution(resolution); }
    void SetViewport(ViewportRect viewport) noexcept override { next.SetViewport(viewport); }
    ViewportRect Viewport() const noexcept override { return next.Viewport(); }
    uint32_t FrameIndex() const noexcept override { return next.FrameIndex(); }
    GraphicsDeviceInfo GetDeviceInfo() const noexcept override { return next.GetDeviceInfo(); }
    void ApplySettings(Span<const SettingEntry> entries) noexcept override { next.ApplySettings(entries); }
    Option<SettingEntry> GetSetting(uint64_t keyHash) const noexcept override { return next.GetSetting(keyHash); }
    IArrayView<SettingEntry>* SnapshotSettingsRaw() const noexcept override { return next.SnapshotSettingsRaw(); }
    Result<BufferID> CreateBuffer(const ChainInNode* bufferChain) noexcept override { return next.CreateBuffer(bufferChain); }
    void DestroyBuffer(BufferID handle) noexcept override { next.DestroyBuffer(handle); }
    Result<void> UpdateBuffer(BufferID handle, Span<const std::byte> data) noexcept override { return next.UpdateBuffer(handle, data); }
    Result<TextureID> CreateTexture(const ChainInNode* textureChain) noexcept override { const auto result = next.CreateTexture(textureChain); if (result.HasValue()) ++createdTextures; return result; }
    void UnloadTexture(TextureID handle) noexcept override { ++unloadedTextures; next.UnloadTexture(handle); }
    Result<MaterialID> CreateMaterial(const ChainInNode* descChain) noexcept override { if (failMaterial) return Error::InvalidArgument; return next.CreateMaterial(descChain); }
    Result<void> RegisterMaterial(MaterialID id, const ChainInNode* descChain) noexcept override { if (failMaterial) return Error::InvalidArgument; return next.RegisterMaterial(id, descChain); }
    Result<MaterialConfig> GetMaterial(MaterialID id) const noexcept override { return next.GetMaterial(id); }
    Result<IMaterialView*> InspectMaterialRaw(MaterialID id) const noexcept override { return next.InspectMaterialRaw(id); }
    void UnregisterMaterial(MaterialID id) noexcept override { next.UnregisterMaterial(id); }
    Result<MeshID> CreateMesh(const ChainInNode* buildChain) noexcept override { const auto result = next.CreateMesh(buildChain); if (result.HasValue()) ++createdMeshes; return result; }
    void DestroyMesh(MeshID mesh) noexcept override { ++destroyedMeshes; next.DestroyMesh(mesh); }
    Result<void> RegisterMesh(AssetID id, MeshID mesh) noexcept override { return next.RegisterMesh(id, mesh); }
    Option<MeshID> GetMesh(AssetID id) const noexcept override { return next.GetMesh(id); }
    void UnregisterMesh(AssetID id) noexcept override { next.UnregisterMesh(id); }
    Result<void> BuildMeshBLAS(MeshID mesh) noexcept override { return next.BuildMeshBLAS(mesh); }
    void SetMeshVertexCount(MeshID mesh, uint32_t vertexCount) noexcept override { next.SetMeshVertexCount(mesh, vertexCount); }
    Result<uint32_t> AllocateJoints(uint32_t count) noexcept override { return next.AllocateJoints(count); }
    Result<void> UpdateJointMatrices(uint32_t offset, Span<const Mat4x4> matrices) noexcept override { return next.UpdateJointMatrices(offset, matrices); }
    Result<uint32_t> AllocateMorphDeltas(Span<const float> deltas) noexcept override { return next.AllocateMorphDeltas(deltas); }
    Result<TextureID> CreateTextureCube(const ChainInNode* chain) noexcept override { return next.CreateTextureCube(chain); }
    Result<TextureID> CreateRenderTexture(const ChainInNode* chain) noexcept override { return next.CreateRenderTexture(chain); }
    void DestroyRenderTexture(TextureID texture) noexcept override { next.DestroyRenderTexture(texture); }
    Result<void> SetEnvironmentRadiance(const ChainInNode* chain) noexcept override { return next.SetEnvironmentRadiance(chain); }
    Result<ICapturedFrame*> CaptureFrameRaw() noexcept override { return next.CaptureFrameRaw(); }
    Option<float> PacedDeltaTime() const noexcept override { return next.PacedDeltaTime(); }
};
} // namespace ZHLN::COM
