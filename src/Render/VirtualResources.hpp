// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Renderer-internal virtual resource ledger transferred across Context
// recreation (KernelSession::HandleDeviceLost). Keeps logical BufferID,
// TextureID (2D, cube, render texture), MaterialID, BLAS, morph delta ranges,
// joint palette state, graphics settings, viewport, and environment radiance
// alive under their exact existing IDs so callers do not need device-loss
// callbacks, DeviceGeneration polling, or manual GPU re-upload loops.
//
// Backend-agnostic: compiles in both Vulkan (ZHLN_BUILD_RENDER=ON) and null
// (ZHLN_BUILD_RENDER=OFF) builds with no Vulkan headers.

#include <Zahlen/Math/Geometry2D.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/IDs.hpp>
#include <Zahlen/Render/Types.hpp>
#include <Render/JointRangeAllocator.hpp>
#include <Render/Material.hpp>
#include <Threading/Mutex.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ZHLN::Renderer {

struct VirtualBlasSpec {
    BufferID indices {};
    uint32_t vertexCount = 0;
    uint32_t indexCount  = 0;
};

struct VirtualBufferRecord {
    BufferUsage                    usage          = BufferUsage::Storage;
    size_t                         byteSize       = 0;
    uint32_t                       stride         = 1;
    bool                           allocatedEmpty = false;
    std::vector<std::byte>         bytes;
    std::optional<VirtualBlasSpec> blas;
};

struct VirtualTexture2DRecord {
    Extent2D               extent {};
    TextureFormat          format = TextureFormat::RGBA8_SRGB;
    MipMode                mips   = MipMode::Generate;
    std::vector<std::byte> pixels;
    bool                   externalReleased = false;
};

struct VirtualTextureCubeRecord {
    uint32_t                               faceSize = 0;
    std::array<std::vector<std::byte>, 6>  faces;
    bool                                   externalReleased = false;
};

struct VirtualRenderTextureRecord {
    Extent2D      extent {};
    TextureFormat format           = TextureFormat::RGBA8_UNorm;
    bool          externalReleased = false;
};

struct VirtualEnvironmentRadiance {
    std::vector<float>                  rgba;
    std::vector<float>                  lightingRgba;
    std::array<std::array<float, 3>, 9> diffuseSH {};
    bool                                hasDiffuseSH = false;
    Extent2D                            extent {};
    uint64_t                            contentHash  = 0;
    bool                                renderSkybox = false;
};

// Reconstructs a MaterialBuildDesc from a compiled Material so it can be
// recreated with fresh pipelines against a replacement Context.
[[nodiscard]] constexpr auto MaterialToBuildDesc(const Material& mat) noexcept -> MaterialBuildDesc {
    return MaterialBuildDesc {
        .doubleSided                    = mat.doubleSided,
        .unlit                          = mat.unlit,
        .alphaBlend                     = (mat.alphaMode == 2U && !mat.additiveBlend),
        .additiveBlend                  = mat.additiveBlend,
        .alphaMode                      = mat.alphaMode,
        .alphaCutoff                    = mat.alphaCutoff,
        .metallic                       = mat.metallicFactor,
        .roughness                      = mat.roughnessFactor,
        .baseColor                      = mat.baseColorFactor,
        .emissive                       = mat.emissiveFactor,
        .transmissionFactor             = mat.transmissionFactor,
        .transmissionMap                = mat.transmissionMap,
        .iridescenceFactor              = mat.iridescenceFactor,
        .filmThicknessNm                = mat.filmThicknessNm,
        .filmThicknessMinNm             = mat.filmThicknessMinNm,
        .volumeThicknessM               = mat.volumeThicknessM,
        .ior                            = mat.ior,
        .normalScale                    = mat.normalScale,
        .albedoMap                      = mat.albedoMap,
        .normalMap                      = mat.normalMap,
        .pbrMap                         = mat.pbrMap,
        .emissiveMap                    = mat.emissiveMap,
        .bakedIrradianceMap             = mat.bakedIrradianceMap,
        .bakedIrradianceScale           = mat.bakedIrradianceScale,
        .filmThicknessMap               = mat.filmThicknessMap,
        .iridescenceMap                 = mat.iridescenceMap,
        .volumeThicknessMap             = mat.volumeThicknessMap,
        .clearcoatFactor                = mat.clearcoatFactor,
        .clearcoatRoughnessFactor       = mat.clearcoatRoughnessFactor,
        .clearcoatNormalScale           = mat.clearcoatNormalScale,
        .clearcoatMap                   = mat.clearcoatMap,
        .clearcoatRoughnessMap          = mat.clearcoatRoughnessMap,
        .clearcoatNormalMap             = mat.clearcoatNormalMap,
        .anisotropyStrength             = mat.anisotropyStrength,
        .anisotropyRotation             = mat.anisotropyRotation,
        .anisotropyMap                  = mat.anisotropyMap,
        .sheenColorFactor               = mat.sheenColorFactor,
        .sheenRoughnessFactor           = mat.sheenRoughnessFactor,
        .sheenColorMap                  = mat.sheenColorMap,
        .sheenRoughnessMap              = mat.sheenRoughnessMap,
        .occlusionMap                   = mat.occlusionMap,
        .occlusionStrength              = mat.occlusionStrength,
        .specularEnabled                = mat.specularEnabled,
        .environmentReflectionEnabled   = mat.environmentReflectionEnabled,
        .environmentReflectionAlphaMask = mat.environmentReflectionAlphaMask,
        .environmentReflectionFactor    = mat.environmentReflectionFactor,
        .specularFactor                 = mat.specularFactor,
        .specularColorFactor            = mat.specularColorFactor,
        .specularMap                    = mat.specularMap,
        .specularTexMode                = mat.specularTexMode,
        .textureSamplers                = mat.textureSamplers,
        .textureTransforms              = mat.textureTransforms,
    };
}

// Tracks vec4-indexed morph delta ranges and retains live float4 payloads so
// MorphTargetComponent::offset survives Context recreation.
// External synchronization is supplied by VirtualResourceState::mutex.
class MorphDeltaAllocator {
  public:
    MorphDeltaAllocator() noexcept = default;
    MorphDeltaAllocator(const MorphDeltaAllocator&)                    = delete;
    auto operator=(const MorphDeltaAllocator&) -> MorphDeltaAllocator& = delete;
    MorphDeltaAllocator(MorphDeltaAllocator&& other) noexcept
        : _nextIndex(std::exchange(other._nextIndex, 0U)),
          _freeRanges(std::move(other._freeRanges)),
          _liveRanges(std::move(other._liveRanges)) {
    }
    auto operator=(MorphDeltaAllocator&& other) noexcept -> MorphDeltaAllocator& {
        if (this != &other) {
            _nextIndex  = std::exchange(other._nextIndex, 0U);
            _freeRanges = std::move(other._freeRanges);
            _liveRanges = std::move(other._liveRanges);
        }
        return *this;
    }

    [[nodiscard]] auto Allocate(std::span<const float> deltas, size_t vec4Capacity, bool retainData = true) -> uint32_t {
        const size_t vec4Size = deltas.size() / 4U;
        if ((deltas.size() % 4U) != 0U || vec4Size == 0U || vec4Size > vec4Capacity ||
            vec4Size > std::numeric_limits<uint32_t>::max()) {
            return std::numeric_limits<uint32_t>::max();
        }
        const auto vec4Count = static_cast<uint32_t>(vec4Size);

        auto makeRange = [&]() -> LiveRange {
            LiveRange range {.vec4Count = vec4Count, .data = {}};
            if (retainData) {
                range.data.assign(deltas.begin(), deltas.end());
            }
            return range;
        };

        for (auto it = _freeRanges.begin(); it != _freeRanges.end(); ++it) {
            if (it->second >= vec4Count) {
                const uint32_t offset = it->first;
                if (it->second == vec4Count) {
                    _freeRanges.erase(it);
                } else {
                    it->first += vec4Count;
                    it->second -= vec4Count;
                }
                _liveRanges.insert_or_assign(offset, makeRange());
                return offset;
            }
        }

        const uint32_t offset = _nextIndex;
        if (static_cast<size_t>(offset) > vec4Capacity || vec4Count > vec4Capacity - offset) {
            return std::numeric_limits<uint32_t>::max();
        }
        _nextIndex += vec4Count;
        _liveRanges.insert_or_assign(offset, makeRange());
        return offset;
    }

    void Free(uint32_t offset, uint32_t count, size_t vec4Capacity) noexcept {
        if (count == 0U || static_cast<size_t>(offset) > vec4Capacity || count > vec4Capacity - offset) {
            return;
        }
        const auto liveIt = _liveRanges.find(offset);
        if (liveIt == _liveRanges.end() || liveIt->second.vec4Count != count) {
            return;
        }
        _liveRanges.erase(liveIt);

        _freeRanges.emplace_back(offset, count);
        std::sort(
            _freeRanges.begin(), _freeRanges.end(),
            [](const std::pair<uint32_t, uint32_t>& a, const std::pair<uint32_t, uint32_t>& b) noexcept {
                return a.first < b.first;
            }
        );
        std::vector<std::pair<uint32_t, uint32_t>> coalesced;
        coalesced.reserve(_freeRanges.size());
        for (const auto& range: _freeRanges) {
            if (!coalesced.empty() && coalesced.back().first + coalesced.back().second == range.first) {
                coalesced.back().second += range.second;
            } else {
                coalesced.push_back(range);
            }
        }
        _freeRanges = std::move(coalesced);
    }

    template <typename Fn>
    void ForEachLive(Fn&& fn) const {
        for (const auto& [offset, range]: _liveRanges) {
            if (!range.data.empty()) {
                fn(offset, std::span<const float>(range.data.data(), range.data.size()));
            }
        }
    }

    void Clear() noexcept {
        _nextIndex = 0U;
        _freeRanges.clear();
        _liveRanges.clear();
    }

  private:
    struct LiveRange {
        uint32_t           vec4Count = 0U;
        std::vector<float> data;
    };

    uint32_t                                   _nextIndex = 0U;
    std::vector<std::pair<uint32_t, uint32_t>> _freeRanges;
    std::unordered_map<uint32_t, LiveRange>    _liveRanges;
};

class VirtualResourceState {
  public:

    VirtualResourceState() noexcept = default;
    VirtualResourceState(const VirtualResourceState&)                    = delete;
    auto operator=(const VirtualResourceState&) -> VirtualResourceState& = delete;

    VirtualResourceState(VirtualResourceState&& other) noexcept {
        ZHLN::MutexGuard guard(other._mutex);
        MoveFieldsFrom(other);
    }

    auto operator=(VirtualResourceState&& other) noexcept -> VirtualResourceState& {
        if (this != &other) {
            ZHLN::MutexGuard guardThis(_mutex);
            ZHLN::MutexGuard guardOther(other._mutex);
            MoveFieldsFrom(other);
        }
        return *this;
    }

    void RecordBuffer(
        BufferID id, BufferUsage usage, size_t byteSize, uint32_t stride, std::span<const std::byte> data
    ) {
        if (!id) {
            return;
        }
        VirtualBufferRecord rec {
            .usage          = usage,
            .byteSize       = byteSize,
            .stride         = stride,
            .allocatedEmpty = data.empty(),
            .bytes          = {},
            .blas           = std::nullopt,
        };
        ZHLN::MutexGuard guard(_mutex);
        if (_retainBackups && usage != BufferUsage::SkinScratch && !data.empty()) {
            rec.bytes.assign(data.begin(), data.end());
        }
        _buffers.insert_or_assign(id, std::move(rec));
    }

    void UpdateBuffer(BufferID id, std::span<const std::byte> data) {
        if (!id || data.empty()) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        if (!_retainBackups) {
            return;
        }
        const auto       it = _buffers.find(id);
        if (it == _buffers.end() || it->second.usage == BufferUsage::SkinScratch) {
            return;
        }
        auto& rec = it->second;
        if (data.size() > rec.byteSize) {
            return;
        }
        if (rec.bytes.size() != rec.byteSize) {
            rec.bytes.assign(rec.byteSize, std::byte {0});
        }
        std::memcpy(rec.bytes.data(), data.data(), data.size());
    }

    void RecordBufferBLAS(BufferID positions, BufferID indices, uint32_t vertexCount, uint32_t indexCount) {
        if (!positions) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        if (const auto it = _buffers.find(positions); it != _buffers.end()) {
            it->second.blas = VirtualBlasSpec {
                .indices     = indices,
                .vertexCount = vertexCount,
                .indexCount  = indexCount,
            };
        }
    }

    void EraseBuffer(BufferID id) noexcept {
        if (!id) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        _buffers.erase(id);
    }

    void RecordTexture2D(
        TextureID id, Extent2D extent, TextureFormat format, MipMode mips, std::span<const std::byte> pixels
    ) {
        if (!id || id <= SystemTextures::FlatNormal) {
            return;
        }
        VirtualTexture2DRecord rec {
            .extent = extent,
            .format = format,
            .mips   = mips,
            .pixels = {},
        };
        ZHLN::MutexGuard guard(_mutex);
        if (_retainBackups) {
            rec.pixels.assign(pixels.begin(), pixels.end());
        }
        _textureCubes.erase(id);
        _renderTextures.erase(id);
        _textures2D.insert_or_assign(id, std::move(rec));
    }

    void RecordTextureCube(TextureID id, uint32_t faceSize, std::array<std::span<const std::byte>, 6> faces) {
        if (!id || id <= SystemTextures::FlatNormal) {
            return;
        }
        VirtualTextureCubeRecord rec {.faceSize = faceSize, .faces = {}};
        ZHLN::MutexGuard guard(_mutex);
        if (_retainBackups) {
            for (size_t i = 0; i < faces.size(); ++i) {
                rec.faces[i].assign(faces[i].begin(), faces[i].end());
            }
        }
        _textures2D.erase(id);
        _renderTextures.erase(id);
        _textureCubes.insert_or_assign(id, std::move(rec));
    }

    void RecordRenderTexture(TextureID id, Extent2D extent, TextureFormat format) {
        if (!id || id <= SystemTextures::FlatNormal) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        _textures2D.erase(id);
        _textureCubes.erase(id);
        _renderTextures.insert_or_assign(id, VirtualRenderTextureRecord {.extent = extent, .format = format});
    }

    void MarkTextureExternalReleased(TextureID id) noexcept {
        if (!id || id <= SystemTextures::FlatNormal) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        if (auto it = _textures2D.find(id); it != _textures2D.end()) {
            it->second.externalReleased = true;
        }
        if (auto it = _textureCubes.find(id); it != _textureCubes.end()) {
            it->second.externalReleased = true;
        }
        if (auto it = _renderTextures.find(id); it != _renderTextures.end()) {
            it->second.externalReleased = true;
        }
    }

    void EraseTexture(TextureID id) noexcept {
        if (!id || id <= SystemTextures::FlatNormal) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        _textures2D.erase(id);
        _textureCubes.erase(id);
        _renderTextures.erase(id);
    }

    void RecordMaterial(MaterialID id, const MaterialBuildDesc& desc) {
        if (!id) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        _materials.insert_or_assign(id, desc);
    }

    void EraseMaterial(MaterialID id) noexcept {
        if (!id) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        _materials.erase(id);
    }

    void RecordEnvironment(
        std::span<const float>                rgba,
        std::span<const float>                lightingRgba,
        std::span<const std::array<float, 3>> diffuseSH,
        Extent2D                              extent,
        uint64_t                              contentHash,
        bool                                  renderSkybox
    ) {
        ZHLN::MutexGuard guard(_mutex);
        if (!_retainBackups) {
            return;
        }
        if (rgba.empty()) {
            _environment.reset();
            return;
        }
        VirtualEnvironmentRadiance rec {
            .rgba         = std::vector<float>(rgba.begin(), rgba.end()),
            .lightingRgba = std::vector<float>(lightingRgba.begin(), lightingRgba.end()),
            .diffuseSH    = {},
            .hasDiffuseSH = (diffuseSH.size() == 9U),
            .extent       = extent,
            .contentHash  = contentHash,
            .renderSkybox = renderSkybox,
        };
        if (rec.hasDiffuseSH) {
            std::copy_n(diffuseSH.begin(), 9U, rec.diffuseSH.begin());
        }
        _environment = std::move(rec);
    }

    void RecordJointUpdate(uint32_t offset, std::span<const ZHLN::Mat4x4> matrices) {
        if (matrices.empty()) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        if (!_retainBackups) {
            return;
        }
        const size_t end = static_cast<size_t>(offset) + matrices.size();
        if (_jointShadow.size() < end) {
            _jointShadow.resize(end, ZHLN::Mat4x4::Identity());
        }
        std::copy(matrices.begin(), matrices.end(), _jointShadow.begin() + static_cast<std::ptrdiff_t>(offset));
    }

    void ClearJointRange(uint32_t offset, uint32_t count) noexcept {
        if (count == 0U) {
            return;
        }
        ZHLN::MutexGuard guard(_mutex);
        if (!_retainBackups) {
            return;
        }
        const size_t start = static_cast<size_t>(offset);
        if (start >= _jointShadow.size()) {
            return;
        }
        const size_t end = std::min(_jointShadow.size(), start + static_cast<size_t>(count));
        for (size_t i = start; i < end; ++i) {
            _jointShadow[i] = ZHLN::Mat4x4::Identity();
        }
    }

    void Clear() noexcept {
        ZHLN::MutexGuard guard(_mutex);
        _buffers.clear();
        _textures2D.clear();
        _textureCubes.clear();
        _renderTextures.clear();
        _materials.clear();
        _morphDeltas.Clear();
        _jointShadow.clear();
        _environment.reset();
        _hasSettings = false;
        _customViewport.reset();
    }


    // --- Lockdown operations: the lock lives inside the type now. Callers
    // (ContextResources) hold no mutex of ours and walk no map directly. ---

    // Configured once from DeviceLostPolicy (true for Recover) before
    // concurrent access; Adopt re-configures on the way in.
    void ConfigureRetention(bool retain) noexcept {
        ZHLN::MutexGuard guard(_mutex);
        _retainBackups = retain;
    }

    [[nodiscard]] auto AllocateMorphDeltas(std::span<const float> deltas, size_t vec4Capacity) -> uint32_t {
        ZHLN::MutexGuard guard(_mutex);
        return _morphDeltas.Allocate(deltas, vec4Capacity, _retainBackups);
    }

    void FreeMorphDeltas(uint32_t offset, uint32_t count, size_t vec4Capacity) noexcept {
        ZHLN::MutexGuard guard(_mutex);
        _morphDeltas.Free(offset, count, vec4Capacity);
    }

    // Adopt-side iteration over a snapshot of the transferred state: entries
    // are copied under the lock and `fn` runs unlocked, so adopt callbacks
    // (mesh BLAS builds, material creation, environment upload) never hold
    // _mutex -- they cannot deadlock against a live peer, and they never
    // observe a half-mutated map. `fn` sees the state as of the call.
    template <typename Fn>
    void ForEachBuffer(Fn&& fn) const {
        std::vector<std::pair<BufferID, VirtualBufferRecord>> snapshot;
        {
            ZHLN::MutexGuard guard(_mutex);
            snapshot.reserve(_buffers.size());
            for (const auto& [id, rec] : _buffers) {
                snapshot.emplace_back(id, rec);
            }
        }
        for (auto& [id, rec] : snapshot) {
            fn(id, rec);
        }
    }

    // Lightweight metadata walks for adoption: collect only what a later
    // pass needs (BLAS specs, released flags) under the lock, without
    // deep-copying buffer bytes or texture pixels a second time.
    [[nodiscard]] auto BufferBlasSpecs() const -> std::vector<std::pair<BufferID, VirtualBlasSpec>> {
        std::vector<std::pair<BufferID, VirtualBlasSpec>> specs;
        {
            ZHLN::MutexGuard guard(_mutex);
            specs.reserve(_buffers.size());
            for (const auto& [id, rec] : _buffers) {
                if (rec.blas.has_value()) {
                    specs.emplace_back(id, *rec.blas);
                }
            }
        }
        return specs;
    }

    [[nodiscard]] auto ReleasedTexture2DIds() const -> std::vector<TextureID> {
        std::vector<TextureID> ids;
        {
            ZHLN::MutexGuard guard(_mutex);
            for (const auto& [id, rec] : _textures2D) {
                if (rec.externalReleased) {
                    ids.push_back(id);
                }
            }
        }
        return ids;
    }

    [[nodiscard]] auto ReleasedTextureCubeIds() const -> std::vector<TextureID> {
        std::vector<TextureID> ids;
        {
            ZHLN::MutexGuard guard(_mutex);
            for (const auto& [id, rec] : _textureCubes) {
                if (rec.externalReleased) {
                    ids.push_back(id);
                }
            }
        }
        return ids;
    }

    [[nodiscard]] auto ReleasedRenderTextureIds() const -> std::vector<TextureID> {
        std::vector<TextureID> ids;
        {
            ZHLN::MutexGuard guard(_mutex);
            for (const auto& [id, rec] : _renderTextures) {
                if (rec.externalReleased) {
                    ids.push_back(id);
                }
            }
        }
        return ids;
    }

    template <typename Fn>
    void ForEachTexture2D(Fn&& fn) const {
        std::vector<std::pair<TextureID, VirtualTexture2DRecord>> snapshot;
        {
            ZHLN::MutexGuard guard(_mutex);
            snapshot.reserve(_textures2D.size());
            for (const auto& [id, rec] : _textures2D) {
                snapshot.emplace_back(id, rec);
            }
        }
        for (auto& [id, rec] : snapshot) {
            fn(id, rec);
        }
    }

    template <typename Fn>
    void ForEachTextureCube(Fn&& fn) const {
        std::vector<std::pair<TextureID, VirtualTextureCubeRecord>> snapshot;
        {
            ZHLN::MutexGuard guard(_mutex);
            snapshot.reserve(_textureCubes.size());
            for (const auto& [id, rec] : _textureCubes) {
                snapshot.emplace_back(id, rec);
            }
        }
        for (auto& [id, rec] : snapshot) {
            fn(id, rec);
        }
    }

    template <typename Fn>
    void ForEachRenderTexture(Fn&& fn) const {
        std::vector<std::pair<TextureID, VirtualRenderTextureRecord>> snapshot;
        {
            ZHLN::MutexGuard guard(_mutex);
            snapshot.reserve(_renderTextures.size());
            for (const auto& [id, rec] : _renderTextures) {
                snapshot.emplace_back(id, rec);
            }
        }
        for (auto& [id, rec] : snapshot) {
            fn(id, rec);
        }
    }

    template <typename Fn>
    void ForEachMaterial(Fn&& fn) const {
        std::vector<std::pair<MaterialID, MaterialBuildDesc>> snapshot;
        {
            ZHLN::MutexGuard guard(_mutex);
            snapshot.reserve(_materials.size());
            for (const auto& [id, desc] : _materials) {
                snapshot.emplace_back(id, desc);
            }
        }
        for (auto& [id, desc] : snapshot) {
            fn(id, desc);
        }
    }

    template <typename Fn>
    void ForEachLiveMorphDelta(Fn&& fn) const {
        std::vector<std::pair<uint32_t, std::vector<float>>> snapshot;
        {
            ZHLN::MutexGuard guard(_mutex);
            _morphDeltas.ForEachLive([&](uint32_t offset, std::span<const float> data) {
                snapshot.emplace_back(offset, std::vector<float> {data.begin(), data.end()});
            });
        }
        for (auto& [offset, data] : snapshot) {
            fn(offset, std::span<const float> {data.data(), data.size()});
        }
    }

    template <typename Fn>
    void WithJointShadow(Fn&& fn) const {
        std::vector<ZHLN::Mat4x4> snapshot;
        {
            ZHLN::MutexGuard guard(_mutex);
            snapshot = _jointShadow;
        }
        fn(std::span<const ZHLN::Mat4x4> {snapshot.data(), snapshot.size()});
    }

    template <typename Fn>
    void WithEnvironment(Fn&& fn) const {
        std::optional<VirtualEnvironmentRadiance> snapshot;
        {
            ZHLN::MutexGuard guard(_mutex);
            snapshot = _environment;
        }
        if (snapshot.has_value()) {
            fn(*snapshot);
        }
    }

    [[nodiscard]] auto BufferCount() const noexcept -> size_t {
        ZHLN::MutexGuard guard(_mutex);
        return _buffers.size();
    }

    // Device-loss capture side: the frame's settings + custom viewport,
    // written atomically under the lock (ExtractVirtualResources).
    void CaptureViewportAndSettings(const GraphicsSettings& settings, std::optional<ViewportRect> viewport) {
        ZHLN::MutexGuard guard(_mutex);
        _settings      = settings;
        _hasSettings   = true;
        _customViewport = viewport;
    }

    [[nodiscard]] auto HasSettings() const noexcept -> bool {
        ZHLN::MutexGuard guard(_mutex);
        return _hasSettings;
    }

    [[nodiscard]] auto Settings() const -> GraphicsSettings {
        ZHLN::MutexGuard guard(_mutex);
        return _settings;
    }

    [[nodiscard]] auto CustomViewport() const -> std::optional<ViewportRect> {
        ZHLN::MutexGuard guard(_mutex);
        return _customViewport;
    }

    void SetJointAllocator(JointRangeAllocator&& allocator) {
        ZHLN::MutexGuard guard(_mutex);
        _jointAllocator = std::move(allocator);
    }

    [[nodiscard]] auto TakeJointAllocator() -> JointRangeAllocator {
        ZHLN::MutexGuard guard(_mutex);
        return std::move(_jointAllocator);
    }

  private:
    // Everything below is guarded by _mutex; no field escapes except through
    // the locked operations above. _retainBackups is read under the lock by
    // every Record* operation; it is configured once before concurrent
    // access (Context::Create / AdoptVirtualResources).
    bool                                                   _retainBackups = true;
    mutable ZHLN::Mutex                                    _mutex {};
    std::unordered_map<BufferID, VirtualBufferRecord>      _buffers;
    std::unordered_map<TextureID, VirtualTexture2DRecord>  _textures2D;
    std::unordered_map<TextureID, VirtualTextureCubeRecord> _textureCubes;
    std::unordered_map<TextureID, VirtualRenderTextureRecord> _renderTextures;
    std::unordered_map<MaterialID, MaterialBuildDesc>      _materials;
    MorphDeltaAllocator                                    _morphDeltas;
    JointRangeAllocator                                    _jointAllocator {kDefaultJointPaletteCapacity};
    std::vector<ZHLN::Mat4x4>                              _jointShadow;
    std::optional<VirtualEnvironmentRadiance>              _environment;
    GraphicsSettings                                       _settings {};
    bool                                                   _hasSettings = false;
    std::optional<ViewportRect>                            _customViewport;

  private:
    void MoveFieldsFrom(VirtualResourceState& other) noexcept {
        _retainBackups  = other._retainBackups;
        _buffers        = std::move(other._buffers);
        _textures2D     = std::move(other._textures2D);
        _textureCubes   = std::move(other._textureCubes);
        _renderTextures = std::move(other._renderTextures);
        _materials      = std::move(other._materials);
        _morphDeltas    = std::move(other._morphDeltas);
        _jointAllocator = std::move(other._jointAllocator);
        _jointShadow    = std::move(other._jointShadow);
        _environment    = std::move(other._environment);
        _settings = other._settings;
        _hasSettings = std::exchange(other._hasSettings, false);
        _customViewport = std::exchange(other._customViewport, std::nullopt);
    }
};

static_assert(!std::is_aggregate_v<VirtualResourceState>, "VirtualResourceState owns a mutex and invariants; it is not a data bag.");

} // namespace ZHLN::Renderer
