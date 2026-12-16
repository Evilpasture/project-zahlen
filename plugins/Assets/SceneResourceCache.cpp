// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "SceneResourceCache.hpp"

#include <AssetCooking/MeshletUpload.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Engine/Components.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ZHLN::Assets {

namespace {

template <typename Func>
decltype(auto) Lock(std::mutex& mutex, Func&& func) {
    const std::lock_guard<std::mutex> guard(mutex);
    return std::forward<Func>(func)();
}

constexpr uint64_t kFnvOffset = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime  = 1099511628211ULL;

struct Hasher {
    uint64_t state = kFnvOffset;

    void MixByte(uint8_t value) noexcept {
        state ^= value;
        state *= kFnvPrime;
    }

    void MixBytes(const void* data, size_t size) noexcept {
        const auto* bytes = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < size; ++i) {
            MixByte(bytes[i]);
        }
    }

    void MixU64(uint64_t value) noexcept {
        MixBytes(&value, sizeof(value));
    }

    void MixU32(uint32_t value) noexcept {
        MixBytes(&value, sizeof(value));
    }

    void MixBool(bool value) noexcept {
        MixByte(value ? uint8_t {1} : uint8_t {0});
    }

    void MixFloat(float value) noexcept {
        // Collapse -0.0f and +0.0f so equivalent values share one cache entry.
        const uint32_t bits = (value == 0.0f) ? 0u : std::bit_cast<uint32_t>(value);
        MixU32(bits);
    }

    void MixVec2(const FVec2& v) noexcept {
        MixFloat(v.x);
        MixFloat(v.y);
    }

    void MixVec3(const FVec3& v) noexcept {
        MixFloat(v.x);
        MixFloat(v.y);
        MixFloat(v.z);
    }

    void MixVec4(const FVec4& v) noexcept {
        MixFloat(v.x);
        MixFloat(v.y);
        MixFloat(v.z);
        MixFloat(v.w);
    }

    [[nodiscard]] auto NonZero() const noexcept -> uint64_t {
        return state == 0 ? 1ULL : state;
    }
};

[[nodiscard]] auto FloatBitEq(float a, float b) noexcept -> bool {
    const uint32_t ba = (a == 0.0f) ? 0u : std::bit_cast<uint32_t>(a);
    const uint32_t bb = (b == 0.0f) ? 0u : std::bit_cast<uint32_t>(b);
    return ba == bb;
}

[[nodiscard]] auto Vec2BitEq(const FVec2& a, const FVec2& b) noexcept -> bool {
    return FloatBitEq(a.x, b.x) && FloatBitEq(a.y, b.y);
}

[[nodiscard]] auto Vec3BitEq(const FVec3& a, const FVec3& b) noexcept -> bool {
    return FloatBitEq(a.x, b.x) && FloatBitEq(a.y, b.y) && FloatBitEq(a.z, b.z);
}

[[nodiscard]] auto Vec4BitEq(const FVec4& a, const FVec4& b) noexcept -> bool {
    return FloatBitEq(a.x, b.x) && FloatBitEq(a.y, b.y) && FloatBitEq(a.z, b.z) && FloatBitEq(a.w, b.w);
}

[[nodiscard]] auto CanonicalFloat(float v) noexcept -> float {
    return v == 0.0f ? 0.0f : v;
}

[[nodiscard]] auto IsPositiveFinite(float v) noexcept -> bool {
    return std::isfinite(v) && v > 0.0f;
}

[[nodiscard]] auto ValidateRecipe(const PrimitiveRecipe& recipe) noexcept -> bool {
    if (!std::isfinite(recipe.color.x) || !std::isfinite(recipe.color.y) ||
        !std::isfinite(recipe.color.z) || !std::isfinite(recipe.color.w)) {
        return false;
    }
    switch (recipe.kind) {
        case PrimitiveKind::Box:
            return IsPositiveFinite(recipe.halfExtents.x) &&
                   IsPositiveFinite(recipe.halfExtents.y) &&
                   IsPositiveFinite(recipe.halfExtents.z);
        case PrimitiveKind::Plane:
        case PrimitiveKind::Sphere:
            return IsPositiveFinite(recipe.radius);
        case PrimitiveKind::Cylinder:
        case PrimitiveKind::Cone:
            return IsPositiveFinite(recipe.radius) && IsPositiveFinite(recipe.height);
        case PrimitiveKind::Tetrahedron:
            return true;
    }
    return false;
}

[[nodiscard]] auto CanonicalizeRecipe(const PrimitiveRecipe& recipe) noexcept -> PrimitiveRecipe {
    PrimitiveRecipe out {};
    out.kind          = recipe.kind;
    out.buildBLAS     = recipe.buildBLAS;
    out.buildMeshlets = recipe.buildMeshlets;
    out.reserved0     = 0;
    out.color         = {
        CanonicalFloat(recipe.color.x),
        CanonicalFloat(recipe.color.y),
        CanonicalFloat(recipe.color.z),
        CanonicalFloat(recipe.color.w),
    };
    out.halfExtents = {0.0f, 0.0f, 0.0f};
    out.radius      = 0.0f;
    out.height      = 0.0f;
    switch (recipe.kind) {
        case PrimitiveKind::Box:
            out.halfExtents = {
                CanonicalFloat(recipe.halfExtents.x),
                CanonicalFloat(recipe.halfExtents.y),
                CanonicalFloat(recipe.halfExtents.z),
            };
            break;
        case PrimitiveKind::Plane:
        case PrimitiveKind::Sphere:
            out.radius = CanonicalFloat(recipe.radius);
            break;
        case PrimitiveKind::Cylinder:
        case PrimitiveKind::Cone:
            out.radius = CanonicalFloat(recipe.radius);
            out.height = CanonicalFloat(recipe.height);
            break;
        case PrimitiveKind::Tetrahedron:
            break;
    }
    return out;
}

[[nodiscard]] auto RecipesEqual(const PrimitiveRecipe& a, const PrimitiveRecipe& b) noexcept -> bool {
    return a.kind == b.kind &&
           a.buildBLAS == b.buildBLAS &&
           a.buildMeshlets == b.buildMeshlets &&
           Vec3BitEq(a.halfExtents, b.halfExtents) &&
           FloatBitEq(a.radius, b.radius) &&
           FloatBitEq(a.height, b.height) &&
           Vec4BitEq(a.color, b.color);
}

[[nodiscard]] auto HashRecipe(const PrimitiveRecipe& canonical, uint64_t salt = 0) noexcept -> CachedMeshID {
    constexpr char kDomain[] = "zhln.scene_resource_cache.prim.v1";
    Hasher         h;
    h.MixBytes(kDomain, sizeof(kDomain) - 1);
    h.MixU64(salt);
    h.MixByte(static_cast<uint8_t>(canonical.kind));
    h.MixBool(canonical.buildBLAS);
    h.MixBool(canonical.buildMeshlets);
    h.MixVec3(canonical.halfExtents);
    h.MixFloat(canonical.radius);
    h.MixFloat(canonical.height);
    h.MixVec4(canonical.color);
    return CachedMeshID {h.NonZero()};
}

[[nodiscard]] auto BuildPrimitiveGeometry(const PrimitiveRecipe& recipe) -> GeometryPrimitives::MeshData {
    switch (recipe.kind) {
        case PrimitiveKind::Box:
            return GeometryPrimitives::MakeBox(recipe.halfExtents, recipe.color);
        case PrimitiveKind::Plane:
            return GeometryPrimitives::MakePlane(recipe.radius, recipe.color);
        case PrimitiveKind::Sphere:
            return GeometryPrimitives::MakeSphere(recipe.radius, recipe.color);
        case PrimitiveKind::Cylinder:
            return GeometryPrimitives::MakeCylinder(recipe.radius, recipe.height, recipe.color);
        case PrimitiveKind::Cone:
            return GeometryPrimitives::MakeCone(recipe.radius, recipe.height, recipe.color);
        case PrimitiveKind::Tetrahedron:
            return GeometryPrimitives::MakeTetrahedron(recipe.color);
    }
    return {};
}

[[nodiscard]] auto ComputeBoundsRadius(std::span<const VertexPosition> positions) noexcept -> float {
    float radiusSq = 0.0f;
    for (const auto& p: positions) {
        const float dSq = p.position[0] * p.position[0] + p.position[1] * p.position[1] + p.position[2] * p.position[2];
        if (dSq > radiusSq) {
            radiusSq = dSq;
        }
    }
    return std::sqrt(radiusSq);
}

// Move-only RAII owners for GPU allocations tied to one device generation.
// Safe to destroy outside the cache mutex after swapping/extracting an entry.
class OwnedMeshGPU {
  public:
    OwnedMeshGPU() noexcept = default;
    OwnedMeshGPU(IEngine* engine, MeshBuffers buffers, uint64_t generation) noexcept
        : _engine(engine),
          _buffers(buffers),
          _generation(generation) {
    }
    ~OwnedMeshGPU() noexcept {
        Reset();
    }

    OwnedMeshGPU(const OwnedMeshGPU&)                    = delete;
    auto operator=(const OwnedMeshGPU&) -> OwnedMeshGPU& = delete;

    OwnedMeshGPU(OwnedMeshGPU&& other) noexcept
        : _engine(std::exchange(other._engine, nullptr)),
          _buffers(std::exchange(other._buffers, MeshBuffers {})),
          _generation(std::exchange(other._generation, 0)) {
    }

    auto operator=(OwnedMeshGPU&& other) noexcept -> OwnedMeshGPU& {
        if (this != &other) {
            Reset();
            _engine     = std::exchange(other._engine, nullptr);
            _buffers    = std::exchange(other._buffers, MeshBuffers {});
            _generation = std::exchange(other._generation, 0);
        }
        return *this;
    }

    void Reset() noexcept {
        auto* gfx = _engine != nullptr ? _engine->Graphics() : nullptr;
        if (gfx != nullptr) {
            MeshUpload::Destroy(*gfx, _buffers);
        }
        _engine     = nullptr;
        _buffers    = {};
        _generation = 0;
    }

    void DropStale() noexcept {
        _engine     = nullptr;
        _buffers    = {};
        _generation = 0;
    }

    [[nodiscard]] auto Buffers() const noexcept -> const MeshBuffers& {
        return _buffers;
    }

    [[nodiscard]] auto Generation() const noexcept -> uint64_t {
        return _generation;
    }

  private:
    IEngine* _engine     = nullptr;
    MeshBuffers   _buffers {};
    uint64_t      _generation = 0;
};

class OwnedMaterialGPU {
  public:
    OwnedMaterialGPU() noexcept = default;
    OwnedMaterialGPU(IEngine* engine, MaterialID id, uint64_t generation) noexcept
        : _engine(engine),
          _id(id),
          _generation(generation) {
    }
    ~OwnedMaterialGPU() noexcept {
        Reset();
    }

    OwnedMaterialGPU(const OwnedMaterialGPU&)                    = delete;
    auto operator=(const OwnedMaterialGPU&) -> OwnedMaterialGPU& = delete;

    OwnedMaterialGPU(OwnedMaterialGPU&& other) noexcept
        : _engine(std::exchange(other._engine, nullptr)),
          _id(std::exchange(other._id, MaterialID {})),
          _generation(std::exchange(other._generation, 0)) {
    }

    auto operator=(OwnedMaterialGPU&& other) noexcept -> OwnedMaterialGPU& {
        if (this != &other) {
            Reset();
            _engine     = std::exchange(other._engine, nullptr);
            _id         = std::exchange(other._id, MaterialID {});
            _generation = std::exchange(other._generation, 0);
        }
        return *this;
    }

    void Reset() noexcept {
        auto* gfx = _engine != nullptr ? _engine->Graphics() : nullptr;
        if (gfx != nullptr && _id.IsValid() && gfx->DeviceGeneration() == _generation) {
            gfx->UnregisterMaterial(_id);
        }
        _engine     = nullptr;
        _id         = {};
        _generation = 0;
    }

    void DropStale() noexcept {
        _engine     = nullptr;
        _id         = {};
        _generation = 0;
    }

    [[nodiscard]] auto ID() const noexcept -> MaterialID {
        return _id;
    }

  private:
    IEngine* _engine     = nullptr;
    MaterialID    _id {};
    uint64_t      _generation = 0;
};

struct RetainedMeshStreams {
    std::vector<VertexPosition>     positions;
    std::vector<VertexTangentFrame> tangentFrames;
    std::vector<VertexSurface>      surfaces;
    std::vector<VertexSkin>         skin;
    std::vector<std::byte>          indices;
    uint8_t                         indexSize     = 0;
    bool                            buildBLAS     = true;
    bool                            buildMeshlets = false;
    std::vector<Render::Meshlet>        meshlets;
    std::vector<uint32_t>           meshletVertices;
    std::vector<uint8_t>            meshletTriangles;

    [[nodiscard]] static auto CopyFrom(const MeshStreams& desc) -> RetainedMeshStreams {
        RetainedMeshStreams out;
        out.positions.assign(desc.positions.data, desc.positions.data + desc.positions.size);
        if (desc.tangentFrames.size > 0) {
            out.tangentFrames.assign(desc.tangentFrames.data, desc.tangentFrames.data + desc.tangentFrames.size);
        }
        if (desc.surfaces.size > 0) {
            out.surfaces.assign(desc.surfaces.data, desc.surfaces.data + desc.surfaces.size);
        }
        if (desc.skin.size > 0) {
            out.skin.assign(desc.skin.data, desc.skin.data + desc.skin.size);
        }
        if (desc.indices.size > 0) {
            out.indices.assign(desc.indices.data, desc.indices.data + desc.indices.size);
        }
        out.indexSize     = desc.indexSize;
        out.buildBLAS     = desc.buildBLAS;
        out.buildMeshlets = desc.buildMeshlets;
        if (desc.meshlets.size > 0) {
            out.meshlets.assign(desc.meshlets.data, desc.meshlets.data + desc.meshlets.size);
            out.meshletVertices.assign(desc.meshletVertices.data, desc.meshletVertices.data + desc.meshletVertices.size);
            out.meshletTriangles.assign(desc.meshletTriangles.data, desc.meshletTriangles.data + desc.meshletTriangles.size);
        }
        return out;
    }

    [[nodiscard]] auto View() const noexcept -> MeshUpload::Streams {
        MeshUpload::Streams s {};
        s.positions        = positions;
        s.tangentFrames    = tangentFrames;
        s.surfaces         = surfaces;
        s.skin             = skin;
        s.indices          = indices;
        s.indexSize        = indexSize;
        s.meshlets         = meshlets;
        s.meshletVertices  = meshletVertices;
        s.meshletTriangles = meshletTriangles;
        return s;
    }
};

[[nodiscard]] auto UploadStreams(
    IGraphicsDevice&           graphics,
    const MeshUpload::Streams& streams,
    bool                       buildBLAS,
    bool                       buildMeshlets
) -> COM::Result<MeshBuffers> {
    const MeshUpload::Options opts {.buildBLAS = buildBLAS, .fillMissingStreams = true};
    if (buildMeshlets && streams.meshlets.empty()) {
        return MeshUpload::UploadWithMeshlets(graphics, streams, opts);
    }
    return MeshUpload::Upload(graphics, streams, opts);
}

[[nodiscard]] auto ValidateStreamsDesc(const MeshStreams& desc) noexcept -> bool {
    if (desc.positions.size == 0 || desc.positions.data == nullptr) {
        return false;
    }
    if (desc.tangentFrames.size > 0 && (desc.tangentFrames.data == nullptr || desc.tangentFrames.size != desc.positions.size)) {
        return false;
    }
    if (desc.surfaces.size > 0 && (desc.surfaces.data == nullptr || desc.surfaces.size != desc.positions.size)) {
        return false;
    }
    if (desc.skin.size > 0 && (desc.skin.data == nullptr || desc.skin.size != desc.positions.size)) {
        return false;
    }
    if (desc.indexSize == 0) {
        if (desc.indices.size != 0) {
            return false;
        }
    } else if (desc.indexSize == 2 || desc.indexSize == 4) {
        if (desc.indices.size == 0 || desc.indices.data == nullptr || (desc.indices.size % desc.indexSize) != 0) {
            return false;
        }
    } else {
        return false;
    }
    const bool anyMeshlet = desc.meshlets.size > 0 || desc.meshletVertices.size > 0 || desc.meshletTriangles.size > 0;
    const bool allMeshlet = desc.meshlets.size > 0 && desc.meshletVertices.size > 0 && desc.meshletTriangles.size > 0 &&
                            desc.meshlets.data != nullptr && desc.meshletVertices.data != nullptr && desc.meshletTriangles.data != nullptr;
    if (anyMeshlet && !allMeshlet) {
        return false;
    }
    return true;
}

struct RetainedMaterial {
    bool                                                  hasBase = false;
    MaterialConfig                                   base {};
    std::optional<Material::Clearcoat>             clearcoat {};
    std::optional<Material::Transmission>          transmission {};
    std::optional<Material::Iridescence>           iridescence {};
    std::optional<Material::Sheen>                 sheen {};
    std::optional<Material::Anisotropy>            anisotropy {};
    std::optional<Material::Specular>              specular {};
    std::optional<Material::BakedLighting>         bakedLighting {};
    std::optional<Material::EnvironmentReflection> envReflection {};
    bool                                                  hasSamplers = false;
    std::vector<MaterialSlotSampler>                 samplers {};
    bool                                                  hasTransforms = false;
    std::vector<MaterialSlotTransform>               transforms {};
};

[[nodiscard]] auto UnpackMaterialChain(const COM::ChainInNode* chain) -> std::expected<RetainedMaterial, COM::Error> {
    if (chain == nullptr) {
        return std::unexpected(COM::Error::NullArgument);
    }
    RetainedMaterial out {};
    const COM::Result<void> res = COM::DispatchInChain<
        MaterialConfig,
        Material::Clearcoat,
        Material::Transmission,
        Material::Iridescence,
        Material::Sheen,
        Material::Anisotropy,
        Material::Specular,
        Material::BakedLighting,
        Material::EnvironmentReflection,
        MaterialSamplerOverrides,
        MaterialTransformOverrides>(
        chain,
        [&](const auto& node) noexcept -> COM::Result<void> {
            using T = std::remove_cvref_t<decltype(node)>;
            if constexpr (std::is_same_v<T, MaterialConfig>) {
                out.hasBase = true;
                out.base    = node;
            } else if constexpr (std::is_same_v<T, Material::Clearcoat>) {
                out.clearcoat = node;
            } else if constexpr (std::is_same_v<T, Material::Transmission>) {
                out.transmission = node;
            } else if constexpr (std::is_same_v<T, Material::Iridescence>) {
                out.iridescence = node;
            } else if constexpr (std::is_same_v<T, Material::Sheen>) {
                out.sheen = node;
            } else if constexpr (std::is_same_v<T, Material::Anisotropy>) {
                out.anisotropy = node;
            } else if constexpr (std::is_same_v<T, Material::Specular>) {
                out.specular = node;
            } else if constexpr (std::is_same_v<T, Material::BakedLighting>) {
                out.bakedLighting = node;
            } else if constexpr (std::is_same_v<T, Material::EnvironmentReflection>) {
                out.envReflection = node;
            } else if constexpr (std::is_same_v<T, MaterialSamplerOverrides>) {
                if (node.samplers.size > 0 && node.samplers.data == nullptr) {
                    return COM::Error::InvalidArgument;
                }
                out.hasSamplers = true;
                out.samplers.assign(node.samplers.data, node.samplers.data + node.samplers.size);
            } else if constexpr (std::is_same_v<T, MaterialTransformOverrides>) {
                if (node.transforms.size > 0 && node.transforms.data == nullptr) {
                    return COM::Error::InvalidArgument;
                }
                out.hasTransforms = true;
                out.transforms.assign(node.transforms.data, node.transforms.data + node.transforms.size);
            }
            return COM::Success;
        }
    );
    if (!res.HasValue()) {
        return std::unexpected(res.Error());
    }
    return out;
}

[[nodiscard]] auto HashMaterialDesc(const RetainedMaterial& d) noexcept -> uint64_t {
    constexpr char kDomain[] = "zhln.scene_resource_cache.mat.v1";
    Hasher         h;
    h.MixBytes(kDomain, sizeof(kDomain) - 1);
    h.MixBool(d.hasBase);
    if (d.hasBase) {
        h.MixVec4(d.base.baseColor);
        h.MixVec3(d.base.emissive);
        h.MixFloat(d.base.metallic);
        h.MixFloat(d.base.roughness);
        h.MixFloat(d.base.normalScale);
        h.MixFloat(d.base.occlusionStrength);
        h.MixFloat(d.base.alphaCutoff);
        const auto mixTex = [&](TextureID tex) noexcept { h.MixU64(std::hash<TextureID> {}(tex)); };
        mixTex(d.base.albedoMap);
        mixTex(d.base.normalMap);
        mixTex(d.base.pbrMap);
        mixTex(d.base.emissiveMap);
        mixTex(d.base.occlusionMap);
        h.MixByte(static_cast<uint8_t>(d.base.alphaMode));
        h.MixBool(d.base.doubleSided);
        h.MixBool(d.base.unlit);
    }
    const auto mixTex = [&](TextureID tex) noexcept { h.MixU64(std::hash<TextureID> {}(tex)); };
    h.MixBool(d.clearcoat.has_value());
    if (d.clearcoat) {
        mixTex(d.clearcoat->clearcoatMap);
        mixTex(d.clearcoat->clearcoatRoughnessMap);
        mixTex(d.clearcoat->clearcoatNormalMap);
        h.MixFloat(d.clearcoat->clearcoatFactor);
        h.MixFloat(d.clearcoat->clearcoatRoughnessFactor);
        h.MixFloat(d.clearcoat->clearcoatNormalScale);
    }
    h.MixBool(d.transmission.has_value());
    if (d.transmission) {
        mixTex(d.transmission->transmissionMap);
        mixTex(d.transmission->volumeThicknessMap);
        h.MixFloat(d.transmission->transmissionFactor);
        h.MixFloat(d.transmission->volumeThicknessM);
        h.MixFloat(d.transmission->ior);
    }
    h.MixBool(d.iridescence.has_value());
    if (d.iridescence) {
        mixTex(d.iridescence->iridescenceMap);
        mixTex(d.iridescence->filmThicknessMap);
        h.MixFloat(d.iridescence->iridescenceFactor);
        h.MixFloat(d.iridescence->filmThicknessNm);
        h.MixFloat(d.iridescence->filmThicknessMinNm);
    }
    h.MixBool(d.sheen.has_value());
    if (d.sheen) {
        mixTex(d.sheen->sheenColorMap);
        mixTex(d.sheen->sheenRoughnessMap);
        h.MixVec3(d.sheen->sheenColorFactor);
        h.MixFloat(d.sheen->sheenRoughnessFactor);
    }
    h.MixBool(d.anisotropy.has_value());
    if (d.anisotropy) {
        mixTex(d.anisotropy->anisotropyMap);
        h.MixFloat(d.anisotropy->anisotropyStrength);
        h.MixFloat(d.anisotropy->anisotropyRotation);
    }
    h.MixBool(d.specular.has_value());
    if (d.specular) {
        mixTex(d.specular->specularMap);
        h.MixVec3(d.specular->specularColorFactor);
        h.MixFloat(d.specular->specularFactor);
        h.MixU32(d.specular->specularTexMode);
        h.MixBool(d.specular->specularEnabled);
    }
    h.MixBool(d.bakedLighting.has_value());
    if (d.bakedLighting) {
        mixTex(d.bakedLighting->bakedIrradianceMap);
        h.MixFloat(d.bakedLighting->bakedIrradianceScale);
    }
    h.MixBool(d.envReflection.has_value());
    if (d.envReflection) {
        h.MixFloat(d.envReflection->environmentReflectionFactor);
        h.MixBool(d.envReflection->environmentReflectionEnabled);
        h.MixBool(d.envReflection->environmentReflectionAlphaMask);
    }
    h.MixBool(d.hasSamplers);
    h.MixU64(d.samplers.size());
    for (const auto& s: d.samplers) {
        h.MixByte(static_cast<uint8_t>(s.slot));
        h.MixByte(static_cast<uint8_t>(s.address.s));
        h.MixByte(static_cast<uint8_t>(s.address.t));
    }
    h.MixBool(d.hasTransforms);
    h.MixU64(d.transforms.size());
    for (const auto& t: d.transforms) {
        h.MixByte(static_cast<uint8_t>(t.slot));
        h.MixVec2(t.transform.offset);
        h.MixVec2(t.transform.scale);
        h.MixFloat(t.transform.rotation);
        h.MixU32(t.transform.texCoord);
    }
    return h.NonZero();
}

[[nodiscard]] auto MaterialDescsEqual(const RetainedMaterial& a, const RetainedMaterial& b) noexcept -> bool {
    if (a.hasBase != b.hasBase) return false;
    if (a.hasBase) {
        if (!Vec4BitEq(a.base.baseColor, b.base.baseColor) ||
            !Vec3BitEq(a.base.emissive, b.base.emissive) ||
            !FloatBitEq(a.base.metallic, b.base.metallic) ||
            !FloatBitEq(a.base.roughness, b.base.roughness) ||
            !FloatBitEq(a.base.normalScale, b.base.normalScale) ||
            !FloatBitEq(a.base.occlusionStrength, b.base.occlusionStrength) ||
            !FloatBitEq(a.base.alphaCutoff, b.base.alphaCutoff) ||
            a.base.albedoMap != b.base.albedoMap ||
            a.base.normalMap != b.base.normalMap ||
            a.base.pbrMap != b.base.pbrMap ||
            a.base.emissiveMap != b.base.emissiveMap ||
            a.base.occlusionMap != b.base.occlusionMap ||
            a.base.alphaMode != b.base.alphaMode ||
            a.base.doubleSided != b.base.doubleSided ||
            a.base.unlit != b.base.unlit) {
            return false;
        }
    }
    if (a.clearcoat.has_value() != b.clearcoat.has_value()) return false;
    if (a.clearcoat && (a.clearcoat->clearcoatMap != b.clearcoat->clearcoatMap ||
                        a.clearcoat->clearcoatRoughnessMap != b.clearcoat->clearcoatRoughnessMap ||
                        a.clearcoat->clearcoatNormalMap != b.clearcoat->clearcoatNormalMap ||
                        !FloatBitEq(a.clearcoat->clearcoatFactor, b.clearcoat->clearcoatFactor) ||
                        !FloatBitEq(a.clearcoat->clearcoatRoughnessFactor, b.clearcoat->clearcoatRoughnessFactor) ||
                        !FloatBitEq(a.clearcoat->clearcoatNormalScale, b.clearcoat->clearcoatNormalScale))) {
        return false;
    }
    if (a.transmission.has_value() != b.transmission.has_value()) return false;
    if (a.transmission && (a.transmission->transmissionMap != b.transmission->transmissionMap ||
                           a.transmission->volumeThicknessMap != b.transmission->volumeThicknessMap ||
                           !FloatBitEq(a.transmission->transmissionFactor, b.transmission->transmissionFactor) ||
                           !FloatBitEq(a.transmission->volumeThicknessM, b.transmission->volumeThicknessM) ||
                           !FloatBitEq(a.transmission->ior, b.transmission->ior))) {
        return false;
    }
    if (a.iridescence.has_value() != b.iridescence.has_value()) return false;
    if (a.iridescence && (a.iridescence->iridescenceMap != b.iridescence->iridescenceMap ||
                          a.iridescence->filmThicknessMap != b.iridescence->filmThicknessMap ||
                          !FloatBitEq(a.iridescence->iridescenceFactor, b.iridescence->iridescenceFactor) ||
                          !FloatBitEq(a.iridescence->filmThicknessNm, b.iridescence->filmThicknessNm) ||
                          !FloatBitEq(a.iridescence->filmThicknessMinNm, b.iridescence->filmThicknessMinNm))) {
        return false;
    }
    if (a.sheen.has_value() != b.sheen.has_value()) return false;
    if (a.sheen && (a.sheen->sheenColorMap != b.sheen->sheenColorMap ||
                    a.sheen->sheenRoughnessMap != b.sheen->sheenRoughnessMap ||
                    !Vec3BitEq(a.sheen->sheenColorFactor, b.sheen->sheenColorFactor) ||
                    !FloatBitEq(a.sheen->sheenRoughnessFactor, b.sheen->sheenRoughnessFactor))) {
        return false;
    }
    if (a.anisotropy.has_value() != b.anisotropy.has_value()) return false;
    if (a.anisotropy && (a.anisotropy->anisotropyMap != b.anisotropy->anisotropyMap ||
                         !FloatBitEq(a.anisotropy->anisotropyStrength, b.anisotropy->anisotropyStrength) ||
                         !FloatBitEq(a.anisotropy->anisotropyRotation, b.anisotropy->anisotropyRotation))) {
        return false;
    }
    if (a.specular.has_value() != b.specular.has_value()) return false;
    if (a.specular && (a.specular->specularMap != b.specular->specularMap ||
                       !Vec3BitEq(a.specular->specularColorFactor, b.specular->specularColorFactor) ||
                       !FloatBitEq(a.specular->specularFactor, b.specular->specularFactor) ||
                       a.specular->specularTexMode != b.specular->specularTexMode ||
                       a.specular->specularEnabled != b.specular->specularEnabled)) {
        return false;
    }
    if (a.bakedLighting.has_value() != b.bakedLighting.has_value()) return false;
    if (a.bakedLighting && (a.bakedLighting->bakedIrradianceMap != b.bakedLighting->bakedIrradianceMap ||
                            !FloatBitEq(a.bakedLighting->bakedIrradianceScale, b.bakedLighting->bakedIrradianceScale))) {
        return false;
    }
    if (a.envReflection.has_value() != b.envReflection.has_value()) return false;
    if (a.envReflection && (!FloatBitEq(a.envReflection->environmentReflectionFactor, b.envReflection->environmentReflectionFactor) ||
                            a.envReflection->environmentReflectionEnabled != b.envReflection->environmentReflectionEnabled ||
                            a.envReflection->environmentReflectionAlphaMask != b.envReflection->environmentReflectionAlphaMask)) {
        return false;
    }
    if (a.hasSamplers != b.hasSamplers || a.samplers.size() != b.samplers.size()) return false;
    for (size_t i = 0; i < a.samplers.size(); ++i) {
        if (a.samplers[i].slot != b.samplers[i].slot || a.samplers[i].address != b.samplers[i].address) {
            return false;
        }
    }
    if (a.hasTransforms != b.hasTransforms || a.transforms.size() != b.transforms.size()) return false;
    for (size_t i = 0; i < a.transforms.size(); ++i) {
        if (a.transforms[i].slot != b.transforms[i].slot ||
            !Vec2BitEq(a.transforms[i].transform.offset, b.transforms[i].transform.offset) ||
            !Vec2BitEq(a.transforms[i].transform.scale, b.transforms[i].transform.scale) ||
            !FloatBitEq(a.transforms[i].transform.rotation, b.transforms[i].transform.rotation) ||
            a.transforms[i].transform.texCoord != b.transforms[i].transform.texCoord) {
            return false;
        }
    }
    return true;
}

template <typename Fn>
auto WithMaterialChain(const RetainedMaterial& d, Fn&& fn) noexcept {
    std::array<COM::ChainInNode, 11> nodes {};
    size_t                           count = 0;
    MaterialSamplerOverrides    samplerSlice {};
    MaterialTransformOverrides  transformSlice {};

    auto push = [&]<COM::ChainPayload T>(const T& value) noexcept {
        const auto single   = COM::InChain(value);
        nodes[count]        = *static_cast<const COM::ChainInNode*>(single);
        nodes[count].pNext  = (count > 0) ? &nodes[count - 1] : nullptr;
        ++count;
    };

    if (d.hasBase) push(d.base);
    if (d.clearcoat) push(*d.clearcoat);
    if (d.transmission) push(*d.transmission);
    if (d.iridescence) push(*d.iridescence);
    if (d.sheen) push(*d.sheen);
    if (d.anisotropy) push(*d.anisotropy);
    if (d.specular) push(*d.specular);
    if (d.bakedLighting) push(*d.bakedLighting);
    if (d.envReflection) push(*d.envReflection);
    if (d.hasSamplers) {
        samplerSlice.samplers = COM::Span<const MaterialSlotSampler>(d.samplers.data(), d.samplers.size());
        push(samplerSlice);
    }
    if (d.hasTransforms) {
        transformSlice.transforms = COM::Span<const MaterialSlotTransform>(d.transforms.data(), d.transforms.size());
        push(transformSlice);
    }
    const COM::ChainInNode* head = (count > 0) ? &nodes[count - 1] : nullptr;
    return fn(head);
}

enum class MeshSourceKind : uint8_t {
    Primitive,
    RetainedStreams,
    TransientStreams,
};

struct MeshEntry {
    CachedMeshID        key {};
    OwnedMeshGPU        gpu {};
    float               boundsRadius = 0.0f;
    uint64_t            refCount     = 0;
    MeshSourceKind      sourceKind   = MeshSourceKind::TransientStreams;
    PrimitiveRecipe recipe {};
    RetainedMeshStreams retainedStreams {};
};

struct MaterialEntry {
    MaterialID           id {};
    uint64_t             contentHash = 0;
    OwnedMaterialGPU     gpu {};
    uint64_t             refCount = 0;
    RetainedMaterial desc {};
};

class SceneResourceCacheCOM final : public COM::Implements<SceneResourceCacheCOM, ISceneResourceCache> {
  public:
    explicit SceneResourceCacheCOM(IEngine& engine) noexcept
        : _engine(&engine),
          _deviceGeneration(engine.Graphics()->DeviceGeneration()) {
        if (auto lifecycle = COM::Ref<IEntityLifecycle>::Adopt(engine.Query<IEntityLifecycle>())) {
            if (const auto tok = lifecycle->AddCleanupCallback(&SceneResourceCacheCOM::OnEntityCleanupThunk, this); tok.HasValue()) {
                _lifecycle    = lifecycle.Get();
                _cleanupToken = tok.Value();
            }
        }
        if (const auto tok = engine.Graphics()->AddDeviceLostCallback(&SceneResourceCacheCOM::OnDeviceLostThunk, this); tok.HasValue()) {
            _deviceLostToken = tok.Value();
        }
    }

    ~SceneResourceCacheCOM() noexcept {
        // Use the borrowed _lifecycle pointer captured during construction rather
        // than calling _engine->Query<IEntityLifecycle>() here: when Engine owns
        // this service inside m_services, ~Engine() invokes m_services.Clear()
        // while Engine's refcount is already 0, so Query() would AddRef/Release
        // 0 -> 1 -> 0 and recursively delete Engine.
        if (_lifecycle != nullptr && _cleanupToken != 0) {
            _lifecycle->RemoveCleanupCallback(_cleanupToken);
            _cleanupToken = 0;
        }
        _lifecycle = nullptr;
        if (_engine != nullptr && _deviceLostToken != 0) {
            _engine->Graphics()->RemoveDeviceLostCallback(_deviceLostToken);
            _deviceLostToken = 0;
        }
        ClearCache();
    }

    auto AcquirePrimitive(const PrimitiveRecipe& recipe) noexcept -> COM::Result<CachedMeshInfo> override {
        if (_engine == nullptr || _engine->Graphics() == nullptr) {
            return COM::Error::InvalidArgument;
        }
        if (!ValidateRecipe(recipe)) {
            return COM::Error::InvalidArgument;
        }
        EnsureDeviceCurrent();

        const PrimitiveRecipe canonical = CanonicalizeRecipe(recipe);

        std::optional<CachedMeshInfo> hit;
        CachedMeshID                       targetKey {};
        Lock(_mutex, [&]() {
            for (uint64_t salt = 0;; ++salt) {
                const CachedMeshID candidate = HashRecipe(canonical, salt);
                const auto    it        = _meshes.find(candidate);
                if (it == _meshes.end()) {
                    targetKey = candidate;
                    return;
                }
                if (it->second.sourceKind == MeshSourceKind::Primitive && RecipesEqual(it->second.recipe, canonical)) {
                    ++it->second.refCount;
                    ++_totalMeshRefs;
                    hit = CachedMeshInfo {
                        .key          = it->second.key,
                        .buffers      = it->second.gpu.Buffers(),
                        .boundsRadius = it->second.boundsRadius,
                    };
                    return;
                }
            }
        });
        if (hit) {
            return *hit;
        }

        const GeometryPrimitives::MeshData geometry = BuildPrimitiveGeometry(canonical);
        if (geometry.Empty()) {
            return COM::Error::InvalidArgument;
        }
        const float boundsRadius = geometry.BoundsRadius();

        const uint64_t gen      = _engine->Graphics()->DeviceGeneration();
        const auto     uploaded = UploadStreams(
            *_engine->Graphics(),
            MeshUpload::Streams::From(geometry.positions, geometry.indices, geometry.tangentFrames, geometry.surfaces),
            canonical.buildBLAS,
            canonical.buildMeshlets
        );
        if (!uploaded.HasValue()) {
            return uploaded.Error();
        }

        OwnedMeshGPU owned(_engine, uploaded.Value(), gen);
        CachedMeshInfo result {};
        OwnedMeshGPU        discard {};

        Lock(_mutex, [&]() {
            // Re-check in case another thread raced on the same recipe while we uploaded.
            for (uint64_t salt = 0;; ++salt) {
                const CachedMeshID candidate = HashRecipe(canonical, salt);
                const auto    it        = _meshes.find(candidate);
                if (it == _meshes.end()) {
                    targetKey = candidate;
                    break;
                }
                if (it->second.sourceKind == MeshSourceKind::Primitive && RecipesEqual(it->second.recipe, canonical)) {
                    ++it->second.refCount;
                    ++_totalMeshRefs;
                    discard = std::move(owned);
                    result  = CachedMeshInfo {
                        .key          = it->second.key,
                        .buffers      = it->second.gpu.Buffers(),
                        .boundsRadius = it->second.boundsRadius,
                    };
                    return;
                }
            }

            MeshEntry entry {};
            entry.key          = targetKey;
            entry.gpu          = std::move(owned);
            entry.boundsRadius = boundsRadius;
            entry.refCount     = 1;
            entry.sourceKind   = MeshSourceKind::Primitive;
            entry.recipe       = canonical;
            result             = CachedMeshInfo {
                .key          = entry.key,
                .buffers      = entry.gpu.Buffers(),
                .boundsRadius = entry.boundsRadius,
            };
            _meshes.emplace(targetKey, std::move(entry));
            ++_totalMeshUploads;
            ++_totalMeshRefs;
        });
        // `discard` releases outside `_mutex` if we lost a race.
        return result;
    }

    auto AcquireStreams(
        CachedMeshID contentKey, const COM::ChainInNode* streamDesc, bool retainCpuForRecovery
    ) noexcept -> COM::Result<CachedMeshInfo> override {
        if (_engine == nullptr || _engine->Graphics() == nullptr) {
            return COM::Error::InvalidArgument;
        }
        if (!contentKey.IsValid()) {
            return COM::Error::InvalidArgument;
        }
        if (streamDesc == nullptr) {
            return COM::Error::NullArgument;
        }

        const MeshStreams*      parsedDesc = nullptr;
        const COM::Result<void> walk       = COM::DispatchInChain<MeshStreams>(
            streamDesc,
            [&](const MeshStreams& desc) noexcept -> COM::Result<void> {
                parsedDesc = &desc;
                return COM::Success;
            }
        );
        if (!walk.HasValue()) {
            return walk.Error();
        }
        if (parsedDesc == nullptr || !ValidateStreamsDesc(*parsedDesc)) {
            return COM::Error::InvalidArgument;
        }

        EnsureDeviceCurrent();

        std::optional<CachedMeshInfo> hit;
        Lock(_mutex, [&]() {
            const auto it = _meshes.find(contentKey);
            if (it == _meshes.end()) {
                return;
            }
            if (retainCpuForRecovery && it->second.sourceKind == MeshSourceKind::TransientStreams) {
                it->second.retainedStreams = RetainedMeshStreams::CopyFrom(*parsedDesc);
                it->second.sourceKind      = MeshSourceKind::RetainedStreams;
            }
            ++it->second.refCount;
            ++_totalMeshRefs;
            hit = CachedMeshInfo {
                .key          = it->second.key,
                .buffers      = it->second.gpu.Buffers(),
                .boundsRadius = it->second.boundsRadius,
            };
        });
        if (hit) {
            return *hit;
        }

        const float    boundsRadius = ComputeBoundsRadius(std::span<const VertexPosition>(parsedDesc->positions));
        const uint64_t gen          = _engine->Graphics()->DeviceGeneration();
        const auto     uploaded     = UploadStreams(*_engine->Graphics(), *parsedDesc, parsedDesc->buildBLAS, parsedDesc->buildMeshlets);
        if (!uploaded.HasValue()) {
            return uploaded.Error();
        }

        RetainedMeshStreams cpuCopy {};
        if (retainCpuForRecovery) {
            cpuCopy = RetainedMeshStreams::CopyFrom(*parsedDesc);
        }

        OwnedMeshGPU        owned(_engine, uploaded.Value(), gen);
        OwnedMeshGPU        discard {};
        CachedMeshInfo result {};

        Lock(_mutex, [&]() {
            if (const auto it = _meshes.find(contentKey); it != _meshes.end()) {
                if (retainCpuForRecovery && it->second.sourceKind == MeshSourceKind::TransientStreams) {
                    it->second.retainedStreams = std::move(cpuCopy);
                    it->second.sourceKind      = MeshSourceKind::RetainedStreams;
                }
                ++it->second.refCount;
                ++_totalMeshRefs;
                discard = std::move(owned);
                result  = CachedMeshInfo {
                    .key          = it->second.key,
                    .buffers      = it->second.gpu.Buffers(),
                    .boundsRadius = it->second.boundsRadius,
                };
                return;
            }

            MeshEntry entry {};
            entry.key             = contentKey;
            entry.gpu             = std::move(owned);
            entry.boundsRadius    = boundsRadius;
            entry.refCount        = 1;
            entry.sourceKind      = retainCpuForRecovery ? MeshSourceKind::RetainedStreams : MeshSourceKind::TransientStreams;
            entry.retainedStreams = std::move(cpuCopy);
            result                = CachedMeshInfo {
                .key          = entry.key,
                .buffers      = entry.gpu.Buffers(),
                .boundsRadius = entry.boundsRadius,
            };
            _meshes.emplace(contentKey, std::move(entry));
            ++_totalMeshUploads;
            ++_totalMeshRefs;
        });
        return result;
    }

    auto LookupMesh(CachedMeshID key) const noexcept -> COM::Result<CachedMeshInfo> override {
        if (!key.IsValid()) {
            return COM::Error::InvalidArgument;
        }
        std::optional<CachedMeshInfo> found;
        Lock(_mutex, [&]() {
            if (const auto it = _meshes.find(key); it != _meshes.end()) {
                found = CachedMeshInfo {
                    .key          = it->second.key,
                    .buffers      = it->second.gpu.Buffers(),
                    .boundsRadius = it->second.boundsRadius,
                };
            }
        });
        if (!found) {
            return COM::Error::AssetNotCached;
        }
        return *found;
    }

    auto RetainMesh(CachedMeshID key) noexcept -> bool override {
        if (!key.IsValid()) {
            return false;
        }
        bool retained = false;
        Lock(_mutex, [&]() {
            if (const auto it = _meshes.find(key); it != _meshes.end()) {
                ++it->second.refCount;
                ++_totalMeshRefs;
                retained = true;
            }
        });
        return retained;
    }

    auto ReleaseMesh(CachedMeshID key) noexcept -> bool override {
        if (!key.IsValid()) {
            return false;
        }
        OwnedMeshGPU retired {};
        bool         released = false;
        Lock(_mutex, [&]() {
            const auto it = _meshes.find(key);
            if (it == _meshes.end() || it->second.refCount == 0) {
                return;
            }
            --it->second.refCount;
            --_totalMeshRefs;
            released = true;
            if (it->second.refCount == 0) {
                retired = std::move(it->second.gpu);
                _meshes.erase(it);
            }
        });
        // `retired` destroys outside `_mutex` if generation still matches.
        return released;
    }

    auto AcquireMaterial(const COM::ChainInNode* materialChain) noexcept -> COM::Result<MaterialID> override {
        if (_engine == nullptr || _engine->Graphics() == nullptr) {
            return COM::Error::InvalidArgument;
        }
        auto unpacked = UnpackMaterialChain(materialChain);
        if (!unpacked.has_value()) {
            return unpacked.error();
        }
        EnsureDeviceCurrent();

        const uint64_t contentHash = HashMaterialDesc(*unpacked);
        MaterialID     hit {};
        Lock(_mutex, [&]() {
            const auto bucket = _materialBuckets.find(contentHash);
            if (bucket == _materialBuckets.end()) {
                return;
            }
            for (const MaterialID candidate: bucket->second) {
                const auto it = _materials.find(candidate);
                if (it != _materials.end() && MaterialDescsEqual(it->second.desc, *unpacked)) {
                    ++it->second.refCount;
                    ++_totalMaterialRefs;
                    hit = candidate;
                    return;
                }
            }
        });
        if (hit.IsValid()) {
            return hit;
        }

        const uint64_t                gen     = _engine->Graphics()->DeviceGeneration();
        const COM::Result<MaterialID> created = WithMaterialChain(*unpacked, [&](const COM::ChainInNode* head) noexcept {
            return _engine->Graphics()->CreateMaterial(head);
        });
        if (!created.HasValue()) {
            return created.Error();
        }

        OwnedMaterialGPU owned(_engine, created.Value(), gen);
        OwnedMaterialGPU discard {};
        MaterialID       result {};

        Lock(_mutex, [&]() {
            auto& bucket = _materialBuckets[contentHash];
            for (const MaterialID candidate: bucket) {
                const auto it = _materials.find(candidate);
                if (it != _materials.end() && MaterialDescsEqual(it->second.desc, *unpacked)) {
                    ++it->second.refCount;
                    ++_totalMaterialRefs;
                    discard = std::move(owned);
                    result  = candidate;
                    return;
                }
            }

            MaterialEntry entry {};
            entry.id          = created.Value();
            entry.contentHash = contentHash;
            entry.gpu         = std::move(owned);
            entry.refCount    = 1;
            entry.desc        = std::move(*unpacked);
            bucket.push_back(entry.id);
            result = entry.id;
            _materials.emplace(entry.id, std::move(entry));
            ++_totalMaterialCreates;
            ++_totalMaterialRefs;
        });
        return result;
    }

    auto RetainMaterial(MaterialID id) noexcept -> bool override {
        if (!id.IsValid()) {
            return false;
        }
        bool retained = false;
        Lock(_mutex, [&]() {
            if (const auto it = _materials.find(id); it != _materials.end()) {
                ++it->second.refCount;
                ++_totalMaterialRefs;
                retained = true;
            }
        });
        return retained;
    }

    auto ReleaseMaterial(MaterialID id) noexcept -> bool override {
        if (!id.IsValid()) {
            return false;
        }
        OwnedMaterialGPU retired {};
        bool             released = false;
        Lock(_mutex, [&]() {
            const auto it = _materials.find(id);
            if (it == _materials.end() || it->second.refCount == 0) {
                return;
            }
            --it->second.refCount;
            --_totalMaterialRefs;
            released = true;
            if (it->second.refCount == 0) {
                EraseFromMaterialBucketLocked(it->second.contentHash, id);
                retired = std::move(it->second.gpu);
                _materials.erase(it);
            }
        });
        return released;
    }

    auto BindEntity(Entity entity, CachedMeshID meshKey, MaterialID materialKey) noexcept -> COM::Result<void> override {
        if (_engine == nullptr || _engine->Entities() == nullptr) {
            return COM::Error::InvalidArgument;
        }
        if (entity == Entity {} || !_engine->Entities()->IsAlive(entity)) {
            return COM::Error::InvalidArgument;
        }
        if (!meshKey.IsValid() && !materialKey.IsValid()) {
            return COM::Success;
        }

        CachedMeshID previousMesh {};
        MaterialID   previousMaterial {};
        Lock(_mutex, [&]() {
            EntityLease& lease = _entityLeases[entity.Pack()];
            if (meshKey.IsValid()) {
                previousMesh  = lease.meshKey;
                lease.meshKey = meshKey;
            }
            if (materialKey.IsValid()) {
                previousMaterial  = lease.materialKey;
                lease.materialKey = materialKey;
            }
        });
        if (previousMesh.IsValid()) {
            ReleaseMesh(previousMesh);
        }
        if (previousMaterial.IsValid()) {
            ReleaseMaterial(previousMaterial);
        }
        return COM::Success;
    }

    auto BindPrimitive(
        Entity entity, const PrimitiveRecipe& recipe, const COM::ChainInNode* materialChain, DrawFlags flags
    ) noexcept -> COM::Result<void> override {
        if (_engine == nullptr || _engine->Entities() == nullptr) {
            return COM::Error::InvalidArgument;
        }
        auto& entities = *_engine->Entities();
        if (entity == Entity {} || !entities.IsAlive(entity)) {
            return COM::Error::InvalidArgument;
        }
        const auto mesh = AcquirePrimitive(recipe);
        if (!mesh.HasValue()) {
            return mesh.Error();
        }
        const auto mat = AcquireMaterial(materialChain);
        if (!mat.HasValue()) {
            ReleaseMesh(mesh.Value().key);
            return mat.Error();
        }
        return AttachAndBindMesh(entities, entity, mesh.Value(), mat.Value(), flags);
    }

    auto BindStreamMesh(
        Entity entity, CachedMeshID contentKey, const COM::ChainInNode* streamDesc, bool retainCpuForRecovery,
        const COM::ChainInNode* materialChain, DrawFlags flags
    ) noexcept -> COM::Result<void> override {
        if (_engine == nullptr || _engine->Entities() == nullptr) {
            return COM::Error::InvalidArgument;
        }
        auto& entities = *_engine->Entities();
        if (entity == Entity {} || !entities.IsAlive(entity)) {
            return COM::Error::InvalidArgument;
        }
        const auto mesh = AcquireStreams(contentKey, streamDesc, retainCpuForRecovery);
        if (!mesh.HasValue()) {
            return mesh.Error();
        }
        const auto mat = AcquireMaterial(materialChain);
        if (!mat.HasValue()) {
            ReleaseMesh(mesh.Value().key);
            return mat.Error();
        }
        return AttachAndBindMesh(entities, entity, mesh.Value(), mat.Value(), flags);
    }

    auto RebindEntityMesh(Entity entity, CachedMeshID newKey) noexcept -> COM::Result<void> override {
        if (_engine == nullptr || _engine->Entities() == nullptr) {
            return COM::Error::InvalidArgument;
        }
        auto& entities = *_engine->Entities();
        if (!entities.IsAlive(entity)) {
            return COM::Error::InvalidArgument;
        }
        EnsureDeviceCurrent();

        MeshBuffers newBuffers {};
        if (newKey.IsValid()) {
            bool retained = false;
            Lock(_mutex, [&]() {
                if (const auto it = _meshes.find(newKey); it != _meshes.end()) {
                    ++it->second.refCount;
                    ++_totalMeshRefs;
                    newBuffers = it->second.gpu.Buffers();
                    retained   = true;
                }
            });
            if (!retained) {
                return COM::Error::AssetNotCached;
            }
        }

        CachedMeshID previousKey {};
        Lock(_mutex, [&]() {
            if (newKey.IsValid()) {
                EntityLease& lease = _entityLeases[entity.Pack()];
                previousKey        = lease.meshKey;
                lease.meshKey      = newKey;
            } else if (const auto it = _entityLeases.find(entity.Pack()); it != _entityLeases.end()) {
                previousKey        = it->second.meshKey;
                it->second.meshKey = {};
                if (it->second.IsEmpty()) {
                    _entityLeases.erase(it);
                }
            }
        });

        if (entities.Get<Components::MeshComponent>(entity) != nullptr) {
            entities.Patch<Components::MeshComponent>(entity, [&](auto& mesh) { mesh.buffers = newBuffers; });
        }
        if (entities.Get<Components::MeshParticleEmitterComponent>(entity) != nullptr) {
            entities.Patch<Components::MeshParticleEmitterComponent>(entity, [&](auto& emitter) { emitter.buffers = newBuffers; });
        }

        if (previousKey.IsValid()) {
            ReleaseMesh(previousKey);
        }
        return COM::Success;
    }

    auto BindEntityLODs(Entity entity, COM::Span<const CachedMeshID> lodKeys) noexcept -> COM::Result<void> override {
        if (_engine == nullptr || _engine->Entities() == nullptr) {
            return COM::Error::InvalidArgument;
        }
        auto& entities = *_engine->Entities();
        if (!entities.IsAlive(entity)) {
            return COM::Error::InvalidArgument;
        }
        if (lodKeys.size > Components::LODComponent::MAX_LODS || (lodKeys.size > 0 && lodKeys.data == nullptr)) {
            return COM::Error::InvalidArgument;
        }
        EnsureDeviceCurrent();

        std::array<MeshBuffers, Components::LODComponent::MAX_LODS>  resolvedBuffers {};
        const auto                                                   newCount = static_cast<uint8_t>(lodKeys.size);
        bool                                                         allFound = true;
        std::array<CachedMeshID, Components::LODComponent::MAX_LODS> oldKeys {};
        uint8_t                                                      oldCount = 0;
        Lock(_mutex, [&]() {
            for (uint8_t i = 0; i < newCount; ++i) {
                const CachedMeshID key = lodKeys.data[i];
                if (!key.IsValid()) {
                    continue;
                }
                const auto it = _meshes.find(key);
                if (it == _meshes.end()) {
                    allFound = false;
                    return;
                }
                resolvedBuffers[i] = it->second.gpu.Buffers();
            }
            for (uint8_t i = 0; i < newCount; ++i) {
                const CachedMeshID key = lodKeys.data[i];
                if (!key.IsValid()) {
                    continue;
                }
                ++_meshes.at(key).refCount;
                ++_totalMeshRefs;
            }

            if (newCount > 0) {
                EntityLease& lease = _entityLeases[entity.Pack()];
                oldKeys            = lease.lodMeshKeys;
                oldCount           = std::min<uint8_t>(lease.lodCount, static_cast<uint8_t>(Components::LODComponent::MAX_LODS));
                lease.lodMeshKeys  = {};
                lease.lodCount     = newCount;
                for (uint8_t i = 0; i < newCount; ++i) {
                    lease.lodMeshKeys[i] = lodKeys.data[i];
                }
            } else if (const auto it = _entityLeases.find(entity.Pack()); it != _entityLeases.end()) {
                oldKeys                = it->second.lodMeshKeys;
                oldCount               = std::min<uint8_t>(it->second.lodCount, static_cast<uint8_t>(Components::LODComponent::MAX_LODS));
                it->second.lodMeshKeys = {};
                it->second.lodCount    = 0;
                if (it->second.IsEmpty()) {
                    _entityLeases.erase(it);
                }
            }
        });
        if (!allFound) {
            return COM::Error::AssetNotCached;
        }

        if (entities.Get<Components::LODComponent>(entity) != nullptr) {
            MeshBuffers activeBuffers {};
            bool        syncActive = false;
            entities.Patch<Components::LODComponent>(entity, [&](auto& lod) {
                for (uint8_t i = 0; i < newCount; ++i) {
                    if (lodKeys.data[i].IsValid()) {
                        lod.levels[i].buffers = resolvedBuffers[i];
                    }
                }
                if (lod.count > 0) {
                    const uint8_t active = std::min<uint8_t>(lod.currentLOD, static_cast<uint8_t>(lod.count - 1));
                    if (active < newCount && lodKeys.data[active].IsValid()) {
                        activeBuffers = lod.levels[active].buffers;
                        syncActive    = true;
                    }
                }
            });
            if (syncActive && entities.Get<Components::MeshComponent>(entity) != nullptr) {
                entities.Patch<Components::MeshComponent>(entity, [&](auto& mesh) { mesh.buffers = activeBuffers; });
            }
        }

        for (uint8_t i = 0; i < oldCount; ++i) {
            if (oldKeys[i].IsValid()) {
                ReleaseMesh(oldKeys[i]);
            }
        }
        return COM::Success;
    }

    auto SyncDevice() noexcept -> COM::Result<void> override {
        if (_engine == nullptr || _engine->Graphics() == nullptr || _engine->Entities() == nullptr) {
            return COM::Error::InvalidArgument;
        }

        const uint64_t currentGen = _engine->Graphics()->DeviceGeneration();

        struct MeshJob {
            CachedMeshID         key {};
            MeshSourceKind       sourceKind = MeshSourceKind::TransientStreams;
            PrimitiveRecipe recipe {};
            RetainedMeshStreams  streams {};
        };
        struct MaterialJob {
            MaterialID           id {};
            RetainedMaterial desc {};
        };

        std::vector<MeshJob>     meshJobs;
        std::vector<MaterialJob> materialJobs;
        bool                     needsRecovery = false;

        Lock(_mutex, [&]() {
            if (_deviceGeneration == currentGen) {
                return;
            }
            needsRecovery     = true;
            _deviceGeneration = currentGen;

            meshJobs.reserve(_meshes.size());
            for (auto& [key, entry]: _meshes) {
                entry.gpu.DropStale();
                if (entry.refCount == 0) {
                    continue;
                }
                MeshJob job {};
                job.key        = key;
                job.sourceKind = entry.sourceKind;
                job.recipe     = entry.recipe;
                if (entry.sourceKind == MeshSourceKind::RetainedStreams) {
                    job.streams = entry.retainedStreams;
                }
                meshJobs.push_back(std::move(job));
            }

            materialJobs.reserve(_materials.size());
            for (auto& [id, entry]: _materials) {
                entry.gpu.DropStale();
                if (entry.refCount == 0) {
                    continue;
                }
                materialJobs.push_back(MaterialJob {.id = id, .desc = entry.desc});
            }
        });

        if (!needsRecovery) {
            return COM::Success;
        }

        auto& graphics = *_engine->Graphics();
        bool  anyError = false;

        struct RebuiltMesh {
            CachedMeshID key {};
            OwnedMeshGPU gpu {};
        };
        std::vector<RebuiltMesh>                     rebuiltMeshes;
        std::unordered_map<CachedMeshID, MeshBuffers> patchMap;
        rebuiltMeshes.reserve(meshJobs.size());
        patchMap.reserve(meshJobs.size());

        for (const auto& job: meshJobs) {
            MeshBuffers uploaded {};
            if (job.sourceKind == MeshSourceKind::Primitive) {
                const GeometryPrimitives::MeshData geometry = BuildPrimitiveGeometry(job.recipe);
                if (!geometry.Empty()) {
                    const auto res = UploadStreams(
                        graphics,
                        MeshUpload::Streams::From(geometry.positions, geometry.indices, geometry.tangentFrames, geometry.surfaces),
                        job.recipe.buildBLAS,
                        job.recipe.buildMeshlets
                    );
                    if (res.HasValue()) {
                        uploaded = res.Value();
                    }
                }
                if (!uploaded.Valid()) {
                    anyError = true;
                    LoggerView {_engine->Logger()}.Warn(
                        "SceneResourceCache: failed to re-upload primitive mesh {:#018x} after device reset", job.key
                    );
                }
            } else if (job.sourceKind == MeshSourceKind::RetainedStreams) {
                const auto res = UploadStreams(graphics, job.streams.View(), job.streams.buildBLAS, job.streams.buildMeshlets);
                if (res.HasValue()) {
                    uploaded = res.Value();
                }
                if (!uploaded.Valid()) {
                    anyError = true;
                    LoggerView {_engine->Logger()}.Warn(
                        "SceneResourceCache: failed to re-upload retained stream mesh {:#018x} after device reset", job.key
                    );
                }
            }
            patchMap.emplace(job.key, uploaded);
            rebuiltMeshes.push_back(RebuiltMesh {.key = job.key, .gpu = OwnedMeshGPU(_engine, uploaded, currentGen)});
        }

        struct RebuiltMaterial {
            MaterialID       id {};
            OwnedMaterialGPU gpu {};
        };
        std::vector<RebuiltMaterial> rebuiltMaterials;
        rebuiltMaterials.reserve(materialJobs.size());

        for (const auto& job: materialJobs) {
            const COM::Result<void> reg = WithMaterialChain(job.desc, [&](const COM::ChainInNode* head) noexcept {
                return graphics.RegisterMaterial(job.id, head);
            });
            if (reg.HasValue()) {
                rebuiltMaterials.push_back(RebuiltMaterial {.id = job.id, .gpu = OwnedMaterialGPU(_engine, job.id, currentGen)});
            } else {
                anyError = true;
                LoggerView {_engine->Logger()}.Warn(
                    "SceneResourceCache: failed to re-register inline material {:#018x} after device reset", job.id
                );
            }
        }

        std::vector<OwnedMeshGPU>     orphanMeshes;
        std::vector<OwnedMaterialGPU> orphanMaterials;
        Lock(_mutex, [&]() {
            for (auto& rebuilt: rebuiltMeshes) {
                if (const auto it = _meshes.find(rebuilt.key); it != _meshes.end() && it->second.refCount > 0) {
                    if (it->second.gpu.Generation() != currentGen) {
                        it->second.gpu = std::move(rebuilt.gpu);
                    } else {
                        orphanMeshes.push_back(std::move(rebuilt.gpu));
                    }
                } else {
                    orphanMeshes.push_back(std::move(rebuilt.gpu));
                }
            }
            for (auto& rebuilt: rebuiltMaterials) {
                if (const auto it = _materials.find(rebuilt.id); it != _materials.end() && it->second.refCount > 0) {
                    it->second.gpu = std::move(rebuilt.gpu);
                } else {
                    orphanMaterials.push_back(std::move(rebuilt.gpu));
                }
            }
            ++_deviceRecoveries;
        });
        orphanMeshes.clear();
        orphanMaterials.clear();

        std::vector<std::pair<Entity, EntityLease>> leaseSnapshot;
        Lock(_mutex, [&]() {
            leaseSnapshot.reserve(_entityLeases.size());
            for (const auto& [packed, lease]: _entityLeases) {
                leaseSnapshot.emplace_back(Entity::Unpack(packed), lease);
            }
        });

        auto& entities = *_engine->Entities();
        for (const auto& [entity, binding]: leaseSnapshot) {
            if (!entities.IsAlive(entity)) {
                continue;
            }

            if (binding.meshKey.IsValid()) {
                if (const auto it = patchMap.find(binding.meshKey); it != patchMap.end()) {
                    if (entities.Get<Components::MeshComponent>(entity) != nullptr) {
                        entities.Patch<Components::MeshComponent>(entity, [&](auto& mesh) { mesh.buffers = it->second; });
                    }
                    if (entities.Get<Components::MeshParticleEmitterComponent>(entity) != nullptr) {
                        entities.Patch<Components::MeshParticleEmitterComponent>(entity, [&](auto& emitter) {
                            emitter.buffers = it->second;
                        });
                    }
                }
            }

            if (binding.lodCount > 0 && entities.Get<Components::LODComponent>(entity) != nullptr) {
                const uint8_t limit = std::min<uint8_t>(binding.lodCount, static_cast<uint8_t>(Components::LODComponent::MAX_LODS));
                MeshBuffers   activeBuffers {};
                bool          syncActive = false;
                entities.Patch<Components::LODComponent>(entity, [&](auto& lod) {
                    for (uint8_t i = 0; i < limit; ++i) {
                        const CachedMeshID lodKey = binding.lodMeshKeys[i];
                        if (!lodKey.IsValid()) {
                            continue;
                        }
                        if (const auto it = patchMap.find(lodKey); it != patchMap.end()) {
                            lod.levels[i].buffers = it->second;
                        }
                    }
                    // LODSystem only writes MeshComponent::buffers when
                    // selectedLOD != currentLOD, so re-sync the active level here.
                    if (lod.count > 0) {
                        const uint8_t active = std::min<uint8_t>(lod.currentLOD, static_cast<uint8_t>(lod.count - 1));
                        if (active < limit && binding.lodMeshKeys[active].IsValid()) {
                            activeBuffers = lod.levels[active].buffers;
                            syncActive    = true;
                        }
                    }
                });
                if (syncActive && entities.Get<Components::MeshComponent>(entity) != nullptr) {
                    entities.Patch<Components::MeshComponent>(entity, [&](auto& mesh) { mesh.buffers = activeBuffers; });
                }
            }
        }

        return anyError ? COM::Result<void>(COM::Error::SubsystemFailure) : COM::Result<void>(COM::Success);
    }

    void ClearCache() noexcept override {
        std::vector<OwnedMeshGPU>     meshesToDestroy;
        std::vector<OwnedMaterialGPU> materialsToDestroy;
        Lock(_mutex, [&]() {
            meshesToDestroy.reserve(_meshes.size());
            for (auto& [key, entry]: _meshes) {
                (void)key;
                meshesToDestroy.push_back(std::move(entry.gpu));
            }
            _meshes.clear();
            _totalMeshRefs = 0;

            materialsToDestroy.reserve(_materials.size());
            for (auto& [id, entry]: _materials) {
                (void)id;
                materialsToDestroy.push_back(std::move(entry.gpu));
            }
            _materials.clear();
            _materialBuckets.clear();
            _entityLeases.clear();
            _totalMaterialRefs = 0;
        });
        // RAII owners destroy outside `_mutex`.
    }

    auto Stats() const noexcept -> SceneResourceCacheStats override {
        SceneResourceCacheStats out {};
        Lock(_mutex, [&]() {
            out.liveMeshEntries      = static_cast<uint32_t>(_meshes.size());
            out.liveMaterialEntries  = static_cast<uint32_t>(_materials.size());
            out.totalMeshUploads     = _totalMeshUploads;
            out.totalMaterialCreates = _totalMaterialCreates;
            out.totalMeshRefs        = _totalMeshRefs;
            out.totalMaterialRefs    = _totalMaterialRefs;
            out.deviceRecoveries     = _deviceRecoveries;
        });
        return out;
    }

  private:
    static void OnEntityCleanupThunk(void* userdata, COM::Span<const Entity> pendingDestroy, bool clearAll) noexcept {
        if (userdata != nullptr) {
            static_cast<SceneResourceCacheCOM*>(userdata)->OnEntityCleanup(pendingDestroy, clearAll);
        }
    }

    static void OnDeviceLostThunk(void* userdata) noexcept {
        if (userdata != nullptr) {
            (void)static_cast<SceneResourceCacheCOM*>(userdata)->SyncDevice();
        }
    }

    auto AttachAndBindMesh(
        IEntities& entities, Entity entity, const CachedMeshInfo& mesh, MaterialID mat, DrawFlags flags
    ) noexcept -> COM::Result<void> {
        MaterialConfig baseCfg = MaterialConfig::Basic();
        if (auto* gfx = _engine->Graphics(); gfx != nullptr) {
            if (const auto inspected = gfx->GetMaterial(mat); inspected.HasValue()) {
                baseCfg = inspected.Value();
            }
        }

        if (entities.Attach(entity, Components::MeshComponent {
                .buffers       = mesh.buffers,
                .materialAsset = mat,
                .cullRadius    = mesh.boundsRadius,
                .flags         = flags,
            }) == nullptr) {
            ReleaseMesh(mesh.key);
            ReleaseMaterial(mat);
            return COM::Error::AllocationFailed;
        }
        if (entities.Attach(entity, Components::PBRComponent {
                .roughness = baseCfg.roughness,
                .metallic  = baseCfg.metallic,
            }) == nullptr) {
            entities.Detach<Components::MeshComponent>(entity);
            ReleaseMesh(mesh.key);
            ReleaseMaterial(mat);
            return COM::Error::AllocationFailed;
        }
        const auto bound = BindEntity(entity, mesh.key, mat);
        if (!bound.HasValue()) {
            entities.Detach<Components::MeshComponent>(entity);
            entities.Detach<Components::PBRComponent>(entity);
            ReleaseMesh(mesh.key);
            ReleaseMaterial(mat);
            return bound.Error();
        }
        return COM::Success;
    }

    void EnsureDeviceCurrent() noexcept {
        if (_engine == nullptr) {
            return;
        }
        bool stale = false;
        Lock(_mutex, [&]() { stale = (_deviceGeneration != _engine->Graphics()->DeviceGeneration()); });
        if (stale) {
            (void)SyncDevice();
        }
    }

    void EraseFromMaterialBucketLocked(uint64_t contentHash, MaterialID id) noexcept {
        const auto it = _materialBuckets.find(contentHash);
        if (it == _materialBuckets.end()) {
            return;
        }
        auto& ids = it->second;
        std::erase(ids, id);
        if (ids.empty()) {
            _materialBuckets.erase(it);
        }
    }

    void OnEntityCleanup(COM::Span<const Entity> pendingDestroy, bool clearAll) noexcept {
        std::vector<OwnedMeshGPU>     retiredMeshes;
        std::vector<OwnedMaterialGPU> retiredMaterials;
        Lock(_mutex, [&]() {
            std::vector<CachedMeshID> meshesToRelease;
            std::vector<MaterialID>   materialsToRelease;
            const auto                collectLease = [&](const EntityLease& lease) {
                if (lease.meshKey.IsValid()) {
                    meshesToRelease.push_back(lease.meshKey);
                }
                if (lease.materialKey.IsValid()) {
                    materialsToRelease.push_back(lease.materialKey);
                }
                const uint8_t limit = std::min<uint8_t>(lease.lodCount, static_cast<uint8_t>(Components::LODComponent::MAX_LODS));
                for (uint8_t i = 0; i < limit; ++i) {
                    if (lease.lodMeshKeys[i].IsValid()) {
                        meshesToRelease.push_back(lease.lodMeshKeys[i]);
                    }
                }
            };

            if (clearAll) {
                for (const auto& [packed, lease]: _entityLeases) {
                    (void)packed;
                    collectLease(lease);
                }
                _entityLeases.clear();
            } else {
                for (size_t i = 0; i < pendingDestroy.size; ++i) {
                    const auto it = _entityLeases.find(pendingDestroy.data[i].Pack());
                    if (it != _entityLeases.end()) {
                        collectLease(it->second);
                        _entityLeases.erase(it);
                    }
                }
            }

            for (const CachedMeshID key: meshesToRelease) {
                const auto it = _meshes.find(key);
                if (it == _meshes.end() || it->second.refCount == 0) {
                    continue;
                }
                --it->second.refCount;
                --_totalMeshRefs;
                if (it->second.refCount == 0) {
                    retiredMeshes.push_back(std::move(it->second.gpu));
                    _meshes.erase(it);
                }
            }
            for (const MaterialID id: materialsToRelease) {
                const auto it = _materials.find(id);
                if (it == _materials.end() || it->second.refCount == 0) {
                    continue;
                }
                --it->second.refCount;
                --_totalMaterialRefs;
                if (it->second.refCount == 0) {
                    EraseFromMaterialBucketLocked(it->second.contentHash, id);
                    retiredMaterials.push_back(std::move(it->second.gpu));
                    _materials.erase(it);
                }
            }
        });
        // `retiredMeshes` and `retiredMaterials` destroy outside `_mutex`.
    }

    struct EntityLease {
        CachedMeshID                                                  meshKey {};
        MaterialID                                                    materialKey {};
        std::array<CachedMeshID, Components::LODComponent::MAX_LODS>  lodMeshKeys {};
        uint8_t                                                       lodCount = 0;

        [[nodiscard]] auto IsEmpty() const noexcept -> bool {
            return !meshKey.IsValid() && !materialKey.IsValid() && lodCount == 0;
        }
    };

    IEngine*          _engine          = nullptr; // Borrowed (never cycles with engine.Services()).
    IEntityLifecycle* _lifecycle       = nullptr; // Borrowed subobject of _engine; avoids Query() AddRef during ~Engine().
    uint64_t               _cleanupToken    = 0;
    uint64_t               _deviceLostToken = 0;

    mutable std::mutex                               _mutex;
    uint64_t                                         _deviceGeneration = 0;
    std::unordered_map<CachedMeshID, MeshEntry>      _meshes;
    std::unordered_map<MaterialID, MaterialEntry>    _materials;
    std::unordered_map<uint64_t, std::vector<MaterialID>> _materialBuckets;
    std::unordered_map<uint64_t, EntityLease>        _entityLeases;
    uint64_t                                         _totalMeshUploads     = 0;
    uint64_t                                         _totalMaterialCreates = 0;
    uint64_t                                         _totalMeshRefs        = 0;
    uint64_t                                         _totalMaterialRefs    = 0;
    uint64_t                                         _deviceRecoveries     = 0;
};

} // namespace

auto CreateSceneResourceCache(IEngine& engine) noexcept -> COM::Ref<ISceneResourceCache> {
    auto* raw = new (std::nothrow) SceneResourceCacheCOM(engine);
    if (raw == nullptr) {
        return {};
    }
    return COM::Ref<ISceneResourceCache>::Adopt(raw);
}


} // namespace ZHLN::Assets
