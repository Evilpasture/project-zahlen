// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IGraphicsDevice.hpp
//
// The renderer as the public API sees it. Every virtual is noexcept, fixed
// layout, and free of out-parameters: creation/configuration descriptors travel
// through reflected const ChainInNode* lists, fixed-layout queries return
// Result<T> / Option<T> directly, and multi-slice or variable-length snapshots
// return refcounted COM view interfaces (IMaterialView, ICapturedFrame). Inline
// non-virtual overloads provide one-line C++ ergonomics in the consumer's own
// translation unit without discarding ErrorCode.

#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vector>

namespace ZHLN::COM {

template <typename T>
concept GraphicsSettingsSlice = ValidGraphicsSettingsSlice<T>;

// Refcounted snapshot of a captured frame owned by the engine DSO.
struct ICapturedFrame : IObject {
    [[nodiscard]] virtual CaptureInfo         Info() const noexcept = 0;
    [[nodiscard]] virtual Span<const uint8_t> Pixels() const noexcept = 0;

protected:
    ~ICapturedFrame() = default;
};

static_assert(AuditInterfaceABI<ICapturedFrame>(), "ICapturedFrame violates the COM ABI rules.");

// Refcounted read-only snapshot of a registered material's core config, PBR
// extension slices, and texture sampler / UV-transform overrides.
struct IMaterialView : IObject {
    [[nodiscard]] virtual MaterialConfig                    Config() const noexcept = 0;
    [[nodiscard]] virtual MaterialClearcoatDesc             Clearcoat() const noexcept = 0;
    [[nodiscard]] virtual MaterialTransmissionDesc          Transmission() const noexcept = 0;
    [[nodiscard]] virtual MaterialIridescenceDesc           Iridescence() const noexcept = 0;
    [[nodiscard]] virtual MaterialSheenDesc                 Sheen() const noexcept = 0;
    [[nodiscard]] virtual MaterialAnisotropyDesc            Anisotropy() const noexcept = 0;
    [[nodiscard]] virtual MaterialSpecularDesc              Specular() const noexcept = 0;
    [[nodiscard]] virtual MaterialBakedLightingDesc         BakedLighting() const noexcept = 0;
    [[nodiscard]] virtual MaterialEnvironmentReflectionDesc EnvironmentReflection() const noexcept = 0;
    [[nodiscard]] virtual Span<const MaterialSlotSampler>   Samplers() const noexcept = 0;
    [[nodiscard]] virtual Span<const MaterialSlotTransform> Transforms() const noexcept = 0;

protected:
    ~IMaterialView() = default;
};

static_assert(AuditInterfaceABI<IMaterialView>(), "IMaterialView violates the COM ABI rules.");

struct IGraphicsDevice : IObject {
    virtual void SetResolution(Extent2D resolution) noexcept = 0;
    virtual void SetViewport(ViewportRect viewport) noexcept = 0;

    [[nodiscard]] virtual ViewportRect       Viewport() const noexcept = 0;
    [[nodiscard]] virtual uint32_t           FrameIndex() const noexcept = 0;
    [[nodiscard]] virtual GraphicsDeviceInfo GetDeviceInfo() const noexcept = 0;

    // Keyed pipeline settings wire seam. Callers use inline Apply / Get / Patch
    // over reflected C++ structs without freezing evolving renderer settings
    // aggregates into the COM vtable.
    virtual void                                       ApplySettings(Span<const SettingEntry> entries) noexcept = 0;
    [[nodiscard]] virtual Option<SettingEntry>         GetSetting(uint64_t keyHash) const noexcept = 0;
    [[nodiscard]] virtual IArrayView<SettingEntry>*    SnapshotSettingsRaw() const noexcept = 0;

    // Vendor pipeline binaries (VK_KHR_pipeline_binary) for the host to persist
    // wherever it keeps such things. A pull getter and not a sink: this is a
    // cache, not an emergency, and the host decides when the engine goes away --
    // so one call before dropping it is all that is needed. Empty when the
    // device offers no binaries; after teardown there is nothing left to pull.
    [[nodiscard]] virtual Result<IArrayView<uint8_t>*> PipelineBinaryDataRaw() const noexcept = 0;

    [[nodiscard]] virtual Result<BufferID> AllocateBuffer(BufferUsage usage, size_t byteSize,
                                                          uint32_t stride) noexcept = 0;
    [[nodiscard]] virtual Result<BufferID> CreateBuffer(BufferUsage usage, Span<const std::byte> data,
                                                        uint32_t stride) noexcept = 0;
    virtual void                           DestroyBuffer(BufferID handle) noexcept = 0;
    virtual Result<void>                   UpdateBuffer(BufferID handle, Span<const std::byte> data) noexcept = 0;

    [[nodiscard]] virtual Result<TextureID> CreateTexture(Extent2D extent, Span<const std::byte> rgba8,
                                                          bool isSRGB, bool generateMips) noexcept = 0;
    [[nodiscard]] virtual Result<TextureID> CreateNamedTexture(StringView name, Extent2D extent,
                                                               Span<const std::byte> rgba8, bool isSRGB,
                                                               bool generateMips) noexcept = 0;
    [[nodiscard]] virtual Result<TextureID> CreateHDRTexture(Extent2D extent, Span<const float> rgbaFloats,
                                                             bool generateMips) noexcept = 0;
    [[nodiscard]] virtual Result<TextureID> CreateNamedHDRTexture(StringView name, Extent2D extent,
                                                                  Span<const float> rgbaFloats,
                                                                  bool generateMips) noexcept = 0;
    [[nodiscard]] virtual Result<TextureID> CreateHDRTexture16F(Extent2D extent, Span<const uint16_t> rgba16f,
                                                                bool generateMips) noexcept = 0;
    [[nodiscard]] virtual Result<TextureID> CreateNamedHDRTexture16F(StringView name, Extent2D extent,
                                                                     Span<const uint16_t> rgba16f,
                                                                     bool generateMips) noexcept = 0;
    virtual void                            UnloadTexture(TextureID handle) noexcept = 0;

    // Material lifecycle: builds and stores GPU pipelines behind an opaque
    // MaterialID. CreateMaterial allocates a fresh unique MaterialID from any
    // combination of MaterialDescriptorSlice nodes. RegisterMaterial binds or
    // updates a caller-chosen MaterialID from the same slices. GetMaterial
    // returns the core MaterialConfig; InspectMaterialRaw returns a refcounted
    // IMaterialView exposing every PBR extension slice and sampler/UV override.
    virtual Result<MaterialID>                   CreateMaterial(const ChainInNode* descChain) noexcept = 0;
    virtual Result<void>                         RegisterMaterial(MaterialID id, const ChainInNode* descChain) noexcept = 0;
    [[nodiscard]] virtual Result<MaterialConfig> GetMaterial(MaterialID id) const noexcept = 0;
    [[nodiscard]] virtual Result<IMaterialView*> InspectMaterialRaw(MaterialID id) const noexcept = 0;
    virtual void                                 UnregisterMaterial(MaterialID id) noexcept = 0;

    // Mesh creation, procedural generation, BLAS building and registration.
    // CreateMesh accepts a single geometry node (MeshStreamsDesc, BoxMeshDesc,
    // PlaneMeshDesc, SphereMeshDesc, CylinderMeshDesc, or ConeMeshDesc) in
    // `buildChain`, and returns an opaque MeshID handle.
    [[nodiscard]] virtual Result<MeshID> CreateMesh(const ChainInNode* buildChain, bool buildBLAS) noexcept = 0;
    [[nodiscard]] virtual Result<MeshID> CreateTetrahedronMesh(bool buildBLAS) noexcept = 0;
    virtual void                         DestroyMesh(MeshID id) noexcept = 0;
    virtual Result<void>                 RegisterMesh(AssetID id, MeshID mesh) noexcept = 0;
    [[nodiscard]] virtual Option<MeshID> GetMesh(AssetID id) const noexcept = 0;
    virtual void                         UnregisterMesh(AssetID id) noexcept = 0;
    virtual Result<void>                 BuildMeshBLAS(MeshID id) noexcept = 0;
    virtual void                         SetMeshVertexCount(MeshID id, uint32_t vertexCount) noexcept = 0;

    // Allocations share the renderer-owned joint palette.
    // Exhaustion fails without wrapping; allocations last for the engine lifetime.
    virtual Result<uint32_t> AllocateJoints(uint32_t count) noexcept = 0;
    virtual Result<void>     UpdateJointMatrices(uint32_t offset, Span<const Mat4x4> matrices) noexcept = 0;
    virtual Result<uint32_t> AllocateMorphDeltas(Span<const float> deltas) noexcept = 0;
    // Supported chain: TextureCubeCreateInfo.
    virtual Result<TextureID> CreateTextureCube(const ChainInNode* chain) noexcept = 0;
    [[nodiscard]] virtual Result<TextureID> CreateRenderTexture(Extent2D extent) noexcept = 0;
    [[nodiscard]] virtual Result<TextureID> CreateHDRRenderTexture(Extent2D extent) noexcept = 0;
    virtual void              DestroyRenderTexture(TextureID texture) noexcept = 0;
    virtual Result<void>      SetEnvironmentRadiance(const ChainInNode* chain) noexcept = 0;

    // Captures the last rendered frame into an engine-owned refcounted snapshot
    // (one GPU readback, carrying both CaptureInfo metadata and RGBA/HDR bytes).
    [[nodiscard]] virtual Result<ICapturedFrame*> CaptureFrameRaw() noexcept = 0;

    [[nodiscard]] virtual Option<float> PacedDeltaTime() const noexcept = 0;

    // --- Ergonomics: compiled in the consumer's TU, never in the library ---

    template <GraphicsSettingsSlice... Slices>
        requires(sizeof...(Slices) >= 1)
    void Apply(const Slices&... slices) noexcept {
        constexpr std::size_t kTotal = (SliceSettingsLeafCount<Slices>() + ...);
        std::array<SettingEntry, kTotal> entries {};
        std::size_t                      cursor = 0;
        auto appendSlice = [&]<typename S>(const S& slice) {
            const auto packed = PackSliceSettings(slice);
            for (const SettingEntry& entry : packed) {
                entries[cursor++] = entry;
            }
        };
        (appendSlice(slices), ...);
        ApplySettings(Span<const SettingEntry> {entries.data(), entries.size()});
    }

    template <GraphicsSettingsSlice... Slices>
        requires(sizeof...(Slices) >= 1)
    void ApplySettings(const Slices&... slices) noexcept {
        Apply(slices...);
    }

    void ApplySettings(std::span<const SettingEntry> entries) noexcept {
        ApplySettings(Span<const SettingEntry> {entries.data(), entries.size()});
    }

    template <GraphicsSettingsSlice Slice = GraphicsSettings>
    [[nodiscard]] auto Get() const noexcept -> Slice {
        Slice                               out {};
        const Ref<IArrayView<SettingEntry>> snapshot = SnapshotSettingsView();
        if (!snapshot) {
            return out;
        }
        const Span<const SettingEntry> items = snapshot->Items();
        if (!items.empty()) {
            (void)UnpackSliceSettings(out, std::span<const SettingEntry>(items.data, items.size));
        }
        return out;
    }

    [[nodiscard]] auto GetSettings() const noexcept -> GraphicsSettings {
        return Get<GraphicsSettings>();
    }

    [[nodiscard]] auto Settings() const noexcept -> GraphicsSettings {
        return Get<GraphicsSettings>();
    }

    template <GraphicsSettingsSlice Slice = GraphicsSettings, typename Fn>
    void Patch(Fn&& fn) noexcept {
        const Slice before = Get<Slice>();
        Slice       after  = before;
        std::forward<Fn>(fn)(after);

        const auto beforePacked = PackSliceSettings(before);
        const auto afterPacked  = PackSliceSettings(after);

        auto rawEquals = [](const SettingEntry& a, const SettingEntry& b) noexcept -> bool {
            return a.kind == b.kind && a.raw[0] == b.raw[0] && a.raw[1] == b.raw[1] &&
                   a.raw[2] == b.raw[2] && a.raw[3] == b.raw[3];
        };

        std::array<SettingEntry, beforePacked.size()> changed {};
        std::size_t                                   changedCount = 0;
        for (std::size_t i = 0; i < beforePacked.size(); ++i) {
            if (!rawEquals(beforePacked[i], afterPacked[i])) {
                changed[changedCount++] = afterPacked[i];
            }
        }
        if (changedCount > 0) {
            ApplySettings(Span<const SettingEntry> {changed.data(), changedCount});
        }
    }

    template <typename Fn>
    void PatchSettings(Fn&& fn) noexcept {
        Patch<GraphicsSettings>(std::forward<Fn>(fn));
    }

    [[nodiscard]] auto SnapshotSettingsView() const noexcept -> Ref<IArrayView<SettingEntry>> {
        return AdoptArrayView<SettingEntry>(SnapshotSettingsRaw());
    }

    [[nodiscard]] auto SnapshotSettings() const -> std::vector<SettingEntry> {
        return CollectArrayView<SettingEntry>(SnapshotSettingsRaw());
    }

    [[nodiscard]] auto PipelineBinaryData() const -> std::expected<std::vector<uint8_t>, ErrorCode> {
        return CollectArrayView<uint8_t>(PipelineBinaryDataRaw());
    }

    [[nodiscard]] auto Info() const noexcept -> GraphicsDeviceInfo {
        return GetDeviceInfo();
    }

    template <MaterialDescriptorSlice... Slices>
        requires(sizeof...(Slices) >= 1)
    [[nodiscard]] auto CreateMaterial(const Slices&... slices) noexcept -> Result<MaterialID> {
        return CreateMaterial(InChain(slices...));
    }

    template <MaterialDescriptorSlice... Slices>
        requires(sizeof...(Slices) >= 1)
    auto RegisterMaterial(MaterialID id, const Slices&... slices) noexcept -> Result<void> {
        return RegisterMaterial(id, InChain(slices...));
    }

    [[nodiscard]] auto FindMaterial(MaterialID id) const noexcept -> Result<MaterialConfig> {
        return GetMaterial(id);
    }

    [[nodiscard]] auto InspectMaterial(MaterialID id) const noexcept -> std::expected<Ref<IMaterialView>, ErrorCode> {
        const Result<IMaterialView*> inspected = InspectMaterialRaw(id);
        if (!inspected.HasValue()) return std::unexpected(inspected.error);
        if (inspected.value == nullptr) return std::unexpected(Error::NullArgument);
        return Ref<IMaterialView>::Adopt(inspected.value);
    }

    [[nodiscard]] auto HasMaterial(MaterialID id) const noexcept -> bool {
        return GetMaterial(id).HasValue();
    }

    [[nodiscard]] auto UploadMesh(const MeshStreamsDesc& streams, bool buildBLAS = false) noexcept
        -> Result<MeshID> {
        return CreateMesh(InChain(streams), buildBLAS);
    }

    template <class Desc>
        requires (
            std::same_as<std::remove_cvref_t<Desc>, BoxMeshDesc> ||
            std::same_as<std::remove_cvref_t<Desc>, PlaneMeshDesc> ||
            std::same_as<std::remove_cvref_t<Desc>, SphereMeshDesc> ||
            std::same_as<std::remove_cvref_t<Desc>, CylinderMeshDesc> ||
            std::same_as<std::remove_cvref_t<Desc>, ConeMeshDesc>
        )
    [[nodiscard]] auto UploadMesh(const Desc& desc, bool buildBLAS = false) noexcept -> Result<MeshID> {
        return CreateMesh(InChain(desc), buildBLAS);
    }

    [[nodiscard]] auto UploadMesh(
        Span<const VertexPosition>     positions,
        Span<const uint16_t>           indices16,
        Span<const VertexTangentFrame> tangentFrames = {},
        Span<const VertexSurface>      surfaces      = {},
        Span<const VertexSkin>         skin          = {},
        bool                           buildBLAS     = false
    ) noexcept -> Result<MeshID> {
        return UploadMesh(MeshStreamsDesc::Indexed16(positions, indices16, tangentFrames, surfaces, skin), buildBLAS);
    }

    [[nodiscard]] auto UploadMesh(
        Span<const VertexPosition>     positions,
        Span<const uint32_t>           indices32,
        Span<const VertexTangentFrame> tangentFrames = {},
        Span<const VertexSurface>      surfaces      = {},
        Span<const VertexSkin>         skin          = {},
        bool                           buildBLAS     = false
    ) noexcept -> Result<MeshID> {
        return UploadMesh(MeshStreamsDesc::Indexed32(positions, indices32, tangentFrames, surfaces, skin), buildBLAS);
    }

    [[nodiscard]] auto UploadMesh(
        Span<const VertexPosition>     positions,
        Span<const VertexTangentFrame> tangentFrames = {},
        Span<const VertexSurface>      surfaces      = {},
        Span<const VertexSkin>         skin          = {},
        bool                           buildBLAS     = false
    ) noexcept -> Result<MeshID> {
        return UploadMesh(MeshStreamsDesc::Unindexed(positions, tangentFrames, surfaces, skin), buildBLAS);
    }

    [[nodiscard]] auto CreateBoxMesh(ZHLN::FVec3 halfExtents, ZHLN::FVec4 color = {0.8f, 0.4f, 0.2f, 1.0f},
                                     bool buildBLAS = false) noexcept -> Result<MeshID> {
        return CreateMesh(InChain(BoxMeshDesc {.halfExtents = halfExtents}, ColorOverride {.color = color}), buildBLAS);
    }

    [[nodiscard]] auto CreateMesh(const ChainInNode* buildChain) noexcept -> Result<MeshID> {
        return CreateMesh(buildChain, false);
    }

    [[nodiscard]] auto CreateTetrahedronMesh() noexcept -> Result<MeshID> {
        return CreateTetrahedronMesh(false);
    }

    [[nodiscard]] auto CreatePlaneMesh(float extent = 10.0f, ZHLN::FVec4 color = {0.6f, 0.6f, 0.6f, 1.0f},
                                       bool buildBLAS = false) noexcept -> Result<MeshID> {
        return CreateMesh(InChain(PlaneMeshDesc {.extent = extent}, ColorOverride {.color = color}), buildBLAS);
    }

    [[nodiscard]] auto CreateSphereMesh(float radius = 0.5f, ZHLN::FVec4 color = {0.8f, 0.4f, 0.2f, 1.0f},
                                        bool buildBLAS = false) noexcept -> Result<MeshID> {
        return CreateMesh(InChain(SphereMeshDesc {.radius = radius}, ColorOverride {.color = color}), buildBLAS);
    }

    [[nodiscard]] auto CreateCylinderMesh(float radius = 0.5f, float height = 1.0f,
                                          ZHLN::FVec4 color = {0.8f, 0.4f, 0.2f, 1.0f},
                                          bool buildBLAS = false) noexcept -> Result<MeshID> {
        return CreateMesh(InChain(CylinderMeshDesc {.radius = radius, .height = height}, ColorOverride {.color = color}), buildBLAS);
    }

    [[nodiscard]] auto CreateConeMesh(float radius = 0.5f, float height = 1.0f,
                                      ZHLN::FVec4 color = {0.8f, 0.4f, 0.2f, 1.0f},
                                      bool buildBLAS = false) noexcept -> Result<MeshID> {
        return CreateMesh(InChain(ConeMeshDesc {.radius = radius, .height = height}, ColorOverride {.color = color}), buildBLAS);
    }

    [[nodiscard]] auto FindMesh(AssetID id) const noexcept -> Option<MeshID> {
        return GetMesh(id);
    }

    [[nodiscard]] auto CaptureFrame() noexcept -> std::expected<Ref<ICapturedFrame>, ErrorCode> {
        const Result<ICapturedFrame*> captured = CaptureFrameRaw();
        if (!captured.HasValue()) return std::unexpected(captured.error);
        if (captured.value == nullptr) return std::unexpected(Error::NullArgument);
        return Ref<ICapturedFrame>::Adopt(captured.value);
    }

    void SetAA(AAMode mode) noexcept {
        Apply(AAState {.mode = mode});
    }
    void SetAA(const AAState& aa) noexcept {
        Apply(aa);
    }
    void SetAntiAliasing(AAMode mode) noexcept {
        SetAA(mode);
    }
    void SetAntiAliasing(const AAState& aa) noexcept {
        SetAA(aa);
    }

    [[nodiscard]] auto AllocateBuffer(BufferUsage usage, size_t byteSize) noexcept -> Result<BufferID> {
        return AllocateBuffer(usage, byteSize, 1u);
    }
    [[nodiscard]] auto CreateBuffer(BufferUsage usage, Span<const std::byte> data) noexcept -> Result<BufferID> {
        return CreateBuffer(usage, data, 1u);
    }
    [[nodiscard]] auto CreateTexture(Extent2D extent, Span<const std::byte> rgba8) noexcept -> Result<TextureID> {
        return CreateTexture(extent, rgba8, true, true);
    }
    [[nodiscard]] auto CreateTexture(Extent2D extent, Span<const std::byte> rgba8, bool isSRGB) noexcept
        -> Result<TextureID> {
        return CreateTexture(extent, rgba8, isSRGB, true);
    }
    [[nodiscard]] auto CreateNamedTexture(StringView name, Extent2D extent, Span<const std::byte> rgba8) noexcept
        -> Result<TextureID> {
        return CreateNamedTexture(name, extent, rgba8, true, true);
    }
    [[nodiscard]] auto CreateNamedTexture(StringView name, Extent2D extent, Span<const std::byte> rgba8,
                                          bool isSRGB) noexcept -> Result<TextureID> {
        return CreateNamedTexture(name, extent, rgba8, isSRGB, true);
    }
    [[nodiscard]] auto CreateHDRTexture(Extent2D extent, Span<const float> rgbaFloats) noexcept -> Result<TextureID> {
        return CreateHDRTexture(extent, rgbaFloats, false);
    }
    [[nodiscard]] auto CreateNamedHDRTexture(StringView name, Extent2D extent, Span<const float> rgbaFloats) noexcept
        -> Result<TextureID> {
        return CreateNamedHDRTexture(name, extent, rgbaFloats, false);
    }
    [[nodiscard]] auto CreateHDRTexture16F(Extent2D extent, Span<const uint16_t> rgba16f) noexcept
        -> Result<TextureID> {
        return CreateHDRTexture16F(extent, rgba16f, false);
    }
    [[nodiscard]] auto CreateNamedHDRTexture16F(StringView name, Extent2D extent,
                                                Span<const uint16_t> rgba16f) noexcept -> Result<TextureID> {
        return CreateNamedHDRTexture16F(name, extent, rgba16f, false);
    }
    [[nodiscard]] auto CreateTexture(Extent2D extent, std::span<const uint8_t> rgba8, bool isSRGB = true,
                                     bool generateMips = true) noexcept -> Result<TextureID> {
        const auto bytes = std::as_bytes(rgba8);
        return CreateTexture(extent, Span<const std::byte>(bytes.data(), bytes.size()), isSRGB, generateMips);
    }
    [[nodiscard]] auto CreateTexture(Extent2D extent, std::span<const uint32_t> rgba8, bool isSRGB = true,
                                     bool generateMips = true) noexcept -> Result<TextureID> {
        const auto bytes = std::as_bytes(rgba8);
        return CreateTexture(extent, Span<const std::byte>(bytes.data(), bytes.size()), isSRGB, generateMips);
    }
    [[nodiscard]] auto CreateNamedTexture(StringView name, Extent2D extent, std::span<const uint8_t> rgba8,
                                          bool isSRGB = true, bool generateMips = true) noexcept -> Result<TextureID> {
        const auto bytes = std::as_bytes(rgba8);
        return CreateNamedTexture(name, extent, Span<const std::byte>(bytes.data(), bytes.size()), isSRGB, generateMips);
    }
    [[nodiscard]] auto CreateNamedTexture(StringView name, Extent2D extent, std::span<const uint32_t> rgba8,
                                          bool isSRGB = true, bool generateMips = true) noexcept -> Result<TextureID> {
        const auto bytes = std::as_bytes(rgba8);
        return CreateNamedTexture(name, extent, Span<const std::byte>(bytes.data(), bytes.size()), isSRGB, generateMips);
    }
    [[nodiscard]] auto CreateHDRTexture(Extent2D extent, Span<const FVec4> rgba32f,
                                        bool generateMips = false) noexcept -> Result<TextureID> {
        return CreateHDRTexture(extent, Span<const float>(rgba32f.data ? &rgba32f.data->x : nullptr, rgba32f.size * 4), generateMips);
    }
    [[nodiscard]] auto CreateNamedHDRTexture(StringView name, Extent2D extent, Span<const FVec4> rgba32f,
                                             bool generateMips = false) noexcept -> Result<TextureID> {
        return CreateNamedHDRTexture(name, extent, Span<const float>(rgba32f.data ? &rgba32f.data->x : nullptr, rgba32f.size * 4), generateMips);
    }
    [[nodiscard]] auto CreateHDRTexture(Extent2D extent, Span<const uint16_t> rgba16f,
                                        bool generateMips = false) noexcept -> Result<TextureID> {
        return CreateHDRTexture16F(extent, rgba16f, generateMips);
    }
    [[nodiscard]] auto CreateNamedHDRTexture(StringView name, Extent2D extent, Span<const uint16_t> rgba16f,
                                             bool generateMips = false) noexcept -> Result<TextureID> {
        return CreateNamedHDRTexture16F(name, extent, rgba16f, generateMips);
    }

protected:
    ~IGraphicsDevice() = default;
};

static_assert(AuditInterfaceABI<IGraphicsDevice>(), "IGraphicsDevice violates the COM ABI rules.");

} // namespace ZHLN::COM
