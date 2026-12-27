// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IGraphicsDevice.hpp
//
// The renderer as the public API sees it. Every virtual is noexcept, fixed
// layout, and free of out-parameters: creation/configuration descriptors travel
// through reflected const ChainInNode* lists, fixed-layout queries return
// Result<T> / Option<T> directly, and multi-slice or variable-length snapshots
// return refcounted COM view interfaces (IMaterialView) and the fixed-layout
// CapturedImage that carries one. Inline
// non-virtual overloads provide one-line C++ ergonomics in the consumer's own
// translation unit without discarding the typed COM::Error.

#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/COM/UISubmit.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <Zahlen/Render/Meshlet.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN {

// Refcounted read-only snapshot of a registered material's core config, PBR
// extension slices, and texture sampler / UV-transform overrides.
struct IMaterialView : COM::IObject {
    [[nodiscard]] virtual MaterialConfig                    Config() const noexcept = 0;
    [[nodiscard]] virtual Material::Clearcoat             Clearcoat() const noexcept = 0;
    [[nodiscard]] virtual Material::Transmission          Transmission() const noexcept = 0;
    [[nodiscard]] virtual Material::Iridescence           Iridescence() const noexcept = 0;
    [[nodiscard]] virtual Material::Sheen                 Sheen() const noexcept = 0;
    [[nodiscard]] virtual Material::Anisotropy            Anisotropy() const noexcept = 0;
    [[nodiscard]] virtual Material::Specular              Specular() const noexcept = 0;
    [[nodiscard]] virtual Material::BakedLighting         BakedLighting() const noexcept = 0;
    [[nodiscard]] virtual Material::EnvironmentReflection EnvironmentReflection() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const MaterialSlotSampler>   Samplers() const noexcept = 0;
    [[nodiscard]] virtual COM::Span<const MaterialSlotTransform> Transforms() const noexcept = 0;

protected:
    ~IMaterialView() = default;
};

static_assert(COM::AuditInterfaceABI<IMaterialView>(), "IMaterialView violates the COM ABI rules.");

struct IGraphicsDevice : COM::IObject {
    virtual void SetResolution(Extent2D resolution) noexcept = 0;
    virtual void SetViewport(ViewportRect viewport) noexcept = 0;

    [[nodiscard]] virtual ViewportRect       Viewport() const noexcept = 0;

    // Queues one frame's UI geometry for the primary target or a window.
    // Supported chain: UISubmitInfo. Validates and copies all geometry now. A
    // window that is not open is ignored and malformed buffers assert in dev.
    // This is a render-target operation, so it serves a headless engine's
    // offscreen target the same way it serves a window, and a host without a
    // window host still answers it.
    virtual void SubmitUI(WindowID window, const COM::ChainInNode* uiChain) noexcept = 0;

    void SubmitUI(WindowID window, const UISubmitInfo& info) noexcept {
        SubmitUI(window, COM::InChain(info));
    }
    [[nodiscard]] virtual uint32_t           FrameIndex() const noexcept = 0;
    [[nodiscard]] virtual GraphicsDeviceInfo GetDeviceInfo() const noexcept = 0;

    // Monotonic diagnostic counter incremented whenever the underlying renderer
    // or device is recreated. Live GPU resource IDs (BufferID, TextureID,
    // MaterialID), morph delta and joint palette offsets, graphics settings,
    // custom viewport, and environment radiance stay valid across resets, so
    // callers do not need to poll this to manage or destroy resources.
    [[nodiscard]] virtual uint64_t DeviceGeneration() const noexcept = 0;

    // Explicit, synchronous renderer recreation between frames (also useful
    // for controlled resets). CPU scene state and live virtualized GPU
    // resources survive under the same IDs automatically; offscreen render
    // textures keep their TextureID with cleared pixels until redrawn.
    virtual COM::Result<void> RecreateGraphicsDevice() noexcept = 0;

    // Keyed pipeline settings wire seam. Callers pass compile-time validated
    // ZHLN::Render::* field wrappers or SettingEntry spans directly without
    // reading back or clobbering sibling fields in GraphicsSettings.
    virtual void                                       ApplySettings(COM::Span<const SettingEntry> entries) noexcept = 0;
    [[nodiscard]] virtual COM::Option<SettingEntry>         GetSetting(uint64_t keyHash) const noexcept = 0;
    [[nodiscard]] virtual COM::IArrayView<SettingEntry>*    ReadSettingsSnapshot() const noexcept = 0;

    // Vendor pipeline binaries (VK_KHR_pipeline_binary) for the host to persist
    // wherever it keeps such things. A pull getter and not a sink: this is a
    // cache, not an emergency, and the host decides when the engine goes away --
    // so one call before dropping it is all that is needed. Empty when the
    // device offers no binaries; after teardown there is nothing left to pull.
    [[nodiscard]] virtual COM::Result<COM::IArrayView<uint8_t>*> ReadPipelineBinaryData() const noexcept = 0;

    [[nodiscard]] virtual COM::Result<BufferID> AllocateBuffer(BufferUsage usage, size_t byteSize,
                                                          uint32_t stride) noexcept = 0;
    [[nodiscard]] virtual COM::Result<BufferID> CreateBuffer(BufferUsage usage, COM::Span<const std::byte> data,
                                                        uint32_t stride) noexcept = 0;
    // Packs caller-cooked Render::Meshlet records into the renderer's private GPU
    // meshlet storage layout. Cooking stays above the engine; the device only
    // validates, packs, and uploads the storage buffer.
    [[nodiscard]] virtual COM::Result<BufferID> CreateMeshletBuffer(COM::Span<const Render::Meshlet> meshlets) noexcept = 0;
    // DestroyBuffer / UnloadTexture / UnregisterMaterial are generation-safe
    // quiet no-ops on null, already-destroyed, or prior-device-generation IDs.
    virtual void                           RetainBuffer(BufferID handle) noexcept = 0;
    virtual void                           DestroyBuffer(BufferID handle) noexcept = 0;
    virtual COM::Result<void>              UpdateBuffer(BufferID handle, COM::Span<const std::byte> data) noexcept = 0;

    // Supported chain: Texture2DCreateInfo (RGBA8_SRGB, RGBA8_UNorm, RGBA16F,
    // RGBA32F). CreateTexture allocates a fresh unique TextureID that remains
    // valid across device recreation. Callers normally use the inline
    // contiguous_range or struct bridges below.
    [[nodiscard]] virtual COM::Result<TextureID> CreateTexture(const COM::ChainInNode* chain) noexcept = 0;
    virtual void                                 RetainTexture(TextureID handle) noexcept              = 0;
    virtual void                                 UnloadTexture(TextureID handle) noexcept              = 0;

    // Material lifecycle: builds and stores GPU pipelines behind an opaque
    // MaterialID. CreateMaterial allocates a fresh unique MaterialID from any
    // combination of MaterialDescriptorSlice nodes. RegisterMaterial binds or
    // updates a caller-chosen MaterialID from the same slices. GetMaterial
    // returns the core MaterialConfig; AcquireMaterialView returns a refcounted
    // IMaterialView exposing every PBR extension slice and sampler/UV override.
    virtual COM::Result<MaterialID>                   CreateMaterial(const COM::ChainInNode* descChain) noexcept = 0;
    virtual COM::Result<void>                         RegisterMaterial(MaterialID id, const COM::ChainInNode* descChain) noexcept = 0;
    [[nodiscard]] virtual COM::Result<MaterialConfig> GetMaterial(MaterialID id) const noexcept = 0;
    [[nodiscard]] virtual COM::Result<IMaterialView*> AcquireMaterialView(MaterialID id) const noexcept = 0;
    virtual void                                 RetainMaterial(MaterialID id) noexcept = 0;
    virtual void                                 UnregisterMaterial(MaterialID id) noexcept = 0;

    // An acceleration structure over buffers the caller already owns. The
    // device builds no geometry: it traces the triangle list it is handed, so
    // an unindexed mesh passes an invalid `indices` with indexCount 0.
    virtual COM::Result<void> BuildBufferBLAS(
        BufferID positions, uint32_t vertexCount, BufferID indices, uint32_t indexCount
    ) noexcept = 0;

    // Allocations share the renderer-owned joint palette.
    // Exhaustion fails without wrapping; release ranges with FreeJoints when no
    // live component or asset references them.
    virtual COM::Result<uint32_t> AllocateJoints(uint32_t count) noexcept = 0;
    virtual COM::Result<void>     RetainJoints(uint32_t offset) noexcept = 0;
    virtual void             FreeJoints(uint32_t offset, uint32_t count) noexcept = 0;
    virtual COM::Result<void>     UpdateJointMatrices(uint32_t offset, COM::Span<const Mat4x4> matrices) noexcept = 0;
    // Morph delta offsets and counts are indexed in vec4 slots (deltas.size() / 4).
    virtual COM::Result<uint32_t> AllocateMorphDeltas(COM::Span<const float> deltas) noexcept = 0;
    virtual void             FreeMorphDeltas(uint32_t offset, uint32_t count) noexcept = 0;
    // Supported chain: TextureCubeCreateInfo.
    virtual COM::Result<TextureID>               CreateTextureCube(const COM::ChainInNode* chain) noexcept                 = 0;
    // Supported formats: TextureFormat::RGBA8_UNorm (SDR) and TextureFormat::RGBA16F (HDR).
    [[nodiscard]] virtual COM::Result<TextureID> CreateRenderTexture(Extent2D extent, TextureFormat format) noexcept  = 0;
    virtual void                            DestroyRenderTexture(TextureID texture) noexcept                     = 0;
    // Supported chain: EnvironmentRadianceInfo.
    virtual COM::Result<void>                    SetEnvironmentRadiance(const COM::ChainInNode* chain) noexcept            = 0;
    virtual COM::Result<void>                    ClearEnvironmentRadiance() noexcept                                  = 0;

    // Tightly packed rows at `BytesPerPixel(format)` per texel. `pixels` arrives
    // AddRef'd, so a caller that stores it adopts it.
    [[nodiscard]] virtual COM::Result<CapturedImage> AcquireCapturedImage() noexcept = 0;

    [[nodiscard]] virtual COM::Option<float> PacedDeltaTime() const noexcept = 0;

    // --- Inline bridge: compiled in the consumer's TU, never on the wire -----

    template <typename T>
    static constexpr bool kIsSettingSource =
        !std::same_as<std::remove_cvref_t<T>, COM::Span<const SettingEntry>> &&
        !std::same_as<std::remove_cvref_t<T>, COM::Span<SettingEntry>> &&
        (std::convertible_to<const T&, SettingEntry> ||
         std::convertible_to<const T&, std::span<const SettingEntry>>);

    // Flattens any mix of single fields, SettingGroup bundles, QualityTier
    // values, and SettingEntry spans/arrays into one deduplicated atomic
    // ApplySettings call so later arguments replace earlier keys before the
    // virtual wire boundary is crossed.
    template <typename... Sources>
        requires(sizeof...(Sources) >= 1 && (kIsSettingSource<Sources> && ...))
    void ApplySettings(const Sources&... sources) noexcept {
        constexpr std::size_t kMaxStack = 64;
        static_assert(SliceSettingsLeafCount<GraphicsSettings>() <= kMaxStack, "Increase ApplySettings stack buffer to fit GraphicsSettings schema");

        std::array<SettingEntry, kMaxStack> buf {};
        std::size_t                         count = 0;

        auto pushEntry = [&](const SettingEntry& entry) noexcept {
            const uint64_t hash = entry.keyHash != 0
                                      ? entry.keyHash
                                      : Hash64(std::string_view(entry.key.data, entry.key.size));
            SettingEntry normalized = entry;
            normalized.keyHash      = hash;
            for (std::size_t i = 0; i < count; ++i) {
                if (buf[i].keyHash == hash) {
                    buf[i] = normalized;
                    return;
                }
            }
            if (count == kMaxStack) {
                ApplySettings(COM::Span<const SettingEntry> {buf.data(), count});
                count = 0;
            }
            buf[count++] = normalized;
        };

        auto appendSource = [&](const auto& src) noexcept {
            using S = std::remove_cvref_t<decltype(src)>;
            if constexpr (std::convertible_to<const S&, SettingEntry>) {
                pushEntry(static_cast<SettingEntry>(src));
            } else {
                for (const SettingEntry& entry : static_cast<std::span<const SettingEntry>>(src)) {
                    pushEntry(entry);
                }
            }
        };

        (appendSource(sources), ...);
        if (count > 0) {
            ApplySettings(COM::Span<const SettingEntry> {buf.data(), count});
        }
    }

    template <Render::IsSettingField Field>
    [[nodiscard]] auto GetSetting() const noexcept -> std::optional<typename Field::ValueType> {
        const COM::Option<SettingEntry> opt = GetSetting(Hash64(Field::kKeyView));
        if (!opt.HasValue()) {
            return std::nullopt;
        }
        return Render::UnpackValue<typename Field::ValueType>(opt.Value());
    }

    [[nodiscard]] auto SnapshotSettingsView() const noexcept -> COM::Ref<COM::IArrayView<SettingEntry>> {
        return COM::AdoptArrayView<SettingEntry>(ReadSettingsSnapshot());
    }

    [[nodiscard]] auto PipelineBinaryData() const -> std::expected<std::vector<uint8_t>, COM::Error> {
        return COM::CollectArrayView<uint8_t>(ReadPipelineBinaryData());
    }

    template <MaterialDescriptorSlice... Slices>
        requires(sizeof...(Slices) >= 1)
    [[nodiscard]] auto CreateMaterial(const Slices&... slices) noexcept -> COM::Result<MaterialID> {
        return CreateMaterial(COM::InChain(slices...));
    }

    template <MaterialDescriptorSlice... Slices>
        requires(sizeof...(Slices) >= 1)
    auto RegisterMaterial(MaterialID id, const Slices&... slices) noexcept -> COM::Result<void> {
        return RegisterMaterial(id, COM::InChain(slices...));
    }

    [[nodiscard]] auto InspectMaterial(MaterialID id) const noexcept -> std::expected<COM::Ref<IMaterialView>, COM::Error> {
        const COM::Result<IMaterialView*> inspected = AcquireMaterialView(id);
        if (!inspected.HasValue()) return std::unexpected(inspected.Error());
        if (inspected.Value() == nullptr) return std::unexpected(COM::Error::NullArgument);
        // AcquireMaterialView returns a refcounted view, so the reference is
        // this call's to release if the device answered with something that is
        // not really an IMaterialView.
        COM::Ref<IMaterialView> view = COM::VerifyAndAdopt(inspected.Value());
        if (!view) return std::unexpected(COM::Error::LayoutMismatch);
        return view;
    }

    [[nodiscard]] auto CaptureFrame() noexcept -> std::expected<CapturedFrame, COM::Error> {
        const auto image = AcquireCapturedImage();
        if (!image.HasValue()) return std::unexpected(image.Error());
        const CapturedImage captured = image.Value();
        if (captured.pixels == nullptr) return std::unexpected(COM::Error::NullArgument);
        const COM::Ref<COM::IArrayView<uint8_t>> view  = COM::AdoptArrayView<uint8_t>(captured.pixels);
        const COM::Span<const uint8_t>           items = view->Items();
        if (items.data == nullptr || items.size == 0) return std::unexpected(COM::Error::InvalidArgument);
        CapturedFrame frame;
        frame.extent = captured.extent;
        frame.format = captured.format;
        frame.pixels.assign(items.data, items.data + items.size);
        if (!frame.Valid()) return std::unexpected(COM::Error::InvalidArgument);
        return frame;
    }

    template <std::ranges::contiguous_range R>
        requires std::is_trivially_copyable_v<std::ranges::range_value_t<R>>
    [[nodiscard]] auto CreateBuffer(BufferUsage usage, const R& elements) noexcept -> COM::Result<BufferID> {
        using Elem       = std::remove_cv_t<std::ranges::range_value_t<R>>;
        const auto bytes = std::as_bytes(std::span {std::ranges::data(elements), std::ranges::size(elements)});
        return CreateBuffer(usage, COM::Span<const std::byte>(bytes.data(), bytes.size()), static_cast<uint32_t>(sizeof(Elem)));
    }

    template <std::ranges::contiguous_range R>
        requires std::is_trivially_copyable_v<std::ranges::range_value_t<R>> &&
                 (!std::same_as<std::remove_cvref_t<R>, COM::Span<const std::byte>>)
    auto UpdateBuffer(BufferID handle, const R& elements) noexcept -> COM::Result<void> {
        const auto bytes = std::as_bytes(std::span {std::ranges::data(elements), std::ranges::size(elements)});
        return UpdateBuffer(handle, COM::Span<const std::byte>(bytes.data(), bytes.size()));
    }

    [[nodiscard]] auto CreateTexture(const Texture2DCreateInfo& info) noexcept -> COM::Result<TextureID> {
        return CreateTexture(COM::InChain(info));
    }

    template <std::ranges::contiguous_range R>
        requires TexturePixelElement<std::ranges::range_value_t<R>>
    [[nodiscard]] auto CreateTexture(
        Extent2D      extent,
        const R&      pixels,
        TextureFormat format = DefaultTextureFormat<std::ranges::range_value_t<R>>(),
        MipMode       mips   = MipMode::Generate
    ) noexcept -> COM::Result<TextureID> {
        const auto packed = TemplatedDetail::PackTexture2D(extent, pixels, format, mips);
        if (!packed.HasValue()) return packed.Error();
        return CreateTexture(COM::InChain(packed.Value()));
    }

    template <std::ranges::contiguous_range R>
        requires TexturePixelElement<std::ranges::range_value_t<R>>
    [[nodiscard]] auto CreateTexture(Extent2D extent, const R& pixels, MipMode mips) noexcept -> COM::Result<TextureID> {
        return CreateTexture(extent, pixels, DefaultTextureFormat<std::ranges::range_value_t<R>>(), mips);
    }

    [[nodiscard]] auto CreateTextureCube(const TextureCubeCreateInfo& info) noexcept -> COM::Result<TextureID> {
        return CreateTextureCube(COM::InChain(info));
    }

    [[nodiscard]] auto CreateRenderTexture(Extent2D extent) noexcept -> COM::Result<TextureID> {
        return CreateRenderTexture(extent, TextureFormat::RGBA8_UNorm);
    }

    auto SetEnvironmentRadiance(const EnvironmentRadianceInfo& info) noexcept -> COM::Result<void> {
        return SetEnvironmentRadiance(COM::InChain(info));
    }

protected:
    ~IGraphicsDevice() = default;
};

static_assert(COM::AuditInterfaceABI<IGraphicsDevice>(), "IGraphicsDevice violates the COM ABI rules.");

} // namespace ZHLN

