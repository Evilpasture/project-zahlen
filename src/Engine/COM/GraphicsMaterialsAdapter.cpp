// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Engine.hpp"

#include <Render/Material.hpp>
#include <Render/Context.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>

namespace ZHLN::COM {

namespace {

[[nodiscard]] constexpr auto MaterialToConfig(const ZHLN::Renderer::Material& mat) noexcept -> MaterialConfig {
    AlphaMode alphaMode = AlphaMode::Opaque;
    if (mat.additiveBlend) {
        alphaMode = AlphaMode::Additive;
    } else if (mat.alphaMode == 1U) {
        alphaMode = AlphaMode::Mask;
    } else if (mat.alphaMode == 2U) {
        alphaMode = AlphaMode::Blend;
    }
    return MaterialConfig {
        .baseColor         = mat.baseColorFactor,
        .emissive          = mat.emissiveFactor.XYZ(),
        .metallic          = mat.metallicFactor,
        .roughness         = mat.roughnessFactor,
        .normalScale       = mat.normalScale,
        .occlusionStrength = mat.occlusionStrength,
        .alphaCutoff       = mat.alphaCutoff,
        .albedoMap         = mat.albedoMap,
        .normalMap         = mat.normalMap,
        .pbrMap            = mat.pbrMap,
        .emissiveMap       = mat.emissiveMap,
        .occlusionMap      = mat.occlusionMap,
        .alphaMode         = alphaMode,
        .doubleSided       = mat.doubleSided,
        .unlit             = mat.unlit,
    };
}

class MaterialView final : public Implements<MaterialView, IMaterialView> {
  public:
    explicit MaterialView(const ZHLN::Renderer::Material& mat) noexcept : _mat(mat) {
        for (size_t i = 0; i < kMaterialTextureSlotCount; ++i) {
            const auto slot  = static_cast<MaterialTextureSlot>(i);
            _samplers[i]     = MaterialSlotSampler {.slot = slot, .address = _mat.textureSamplers[i]};
            _transforms[i]   = MaterialSlotTransform {.slot = slot, .transform = _mat.textureTransforms[i]};
        }
    }

    [[nodiscard]] MaterialConfig Config() const noexcept override {
        return MaterialToConfig(_mat);
    }

    [[nodiscard]] Material::Clearcoat Clearcoat() const noexcept override {
        return Material::Clearcoat {
            .clearcoatMap             = _mat.clearcoatMap,
            .clearcoatRoughnessMap    = _mat.clearcoatRoughnessMap,
            .clearcoatNormalMap       = _mat.clearcoatNormalMap,
            .clearcoatFactor          = _mat.clearcoatFactor,
            .clearcoatRoughnessFactor = _mat.clearcoatRoughnessFactor,
            .clearcoatNormalScale     = _mat.clearcoatNormalScale,
        };
    }

    [[nodiscard]] Material::Transmission Transmission() const noexcept override {
        return Material::Transmission {
            .transmissionMap    = _mat.transmissionMap,
            .volumeThicknessMap = _mat.volumeThicknessMap,
            .transmissionFactor = _mat.transmissionFactor,
            .volumeThicknessM   = _mat.volumeThicknessM,
            .ior                = _mat.ior,
        };
    }

    [[nodiscard]] Material::Iridescence Iridescence() const noexcept override {
        return Material::Iridescence {
            .iridescenceMap     = _mat.iridescenceMap,
            .filmThicknessMap   = _mat.filmThicknessMap,
            .iridescenceFactor  = _mat.iridescenceFactor,
            .filmThicknessNm    = _mat.filmThicknessNm,
            .filmThicknessMinNm = _mat.filmThicknessMinNm,
        };
    }

    [[nodiscard]] Material::Sheen Sheen() const noexcept override {
        return Material::Sheen {
            .sheenColorMap        = _mat.sheenColorMap,
            .sheenRoughnessMap    = _mat.sheenRoughnessMap,
            .sheenColorFactor     = _mat.sheenColorFactor,
            .sheenRoughnessFactor = _mat.sheenRoughnessFactor,
        };
    }

    [[nodiscard]] Material::Anisotropy Anisotropy() const noexcept override {
        return Material::Anisotropy {
            .anisotropyMap      = _mat.anisotropyMap,
            .anisotropyStrength = _mat.anisotropyStrength,
            .anisotropyRotation = _mat.anisotropyRotation,
        };
    }

    [[nodiscard]] Material::Specular Specular() const noexcept override {
        return Material::Specular {
            .specularMap         = _mat.specularMap,
            .specularColorFactor = _mat.specularColorFactor,
            .specularFactor      = _mat.specularFactor,
            .specularTexMode     = _mat.specularTexMode,
            .specularEnabled     = _mat.specularEnabled,
        };
    }

    [[nodiscard]] Material::BakedLighting BakedLighting() const noexcept override {
        return Material::BakedLighting {
            .bakedIrradianceMap   = _mat.bakedIrradianceMap,
            .bakedIrradianceScale = _mat.bakedIrradianceScale,
        };
    }

    [[nodiscard]] Material::EnvironmentReflection EnvironmentReflection() const noexcept override {
        return Material::EnvironmentReflection {
            .environmentReflectionFactor    = _mat.environmentReflectionFactor,
            .environmentReflectionEnabled   = _mat.environmentReflectionEnabled,
            .environmentReflectionAlphaMask = _mat.environmentReflectionAlphaMask,
        };
    }

    [[nodiscard]] Span<const MaterialSlotSampler> Samplers() const noexcept override {
        return Span<const MaterialSlotSampler>(_samplers.data(), _samplers.size());
    }

    [[nodiscard]] Span<const MaterialSlotTransform> Transforms() const noexcept override {
        return Span<const MaterialSlotTransform>(_transforms.data(), _transforms.size());
    }

  private:
    ZHLN::Renderer::Material                                     _mat {};
    std::array<MaterialSlotSampler, kMaterialTextureSlotCount>   _samplers {};
    std::array<MaterialSlotTransform, kMaterialTextureSlotCount> _transforms {};
};

} // namespace

auto Engine::ApplyMaterialConfigSlice(Renderer::MaterialBuildDesc& out, const MaterialConfig& node) noexcept -> Result<void> {
    out.baseColor         = node.baseColor;
    out.emissive          = FVec4 {node.emissive.x, node.emissive.y, node.emissive.z, 1.0f};
    out.metallic          = node.metallic;
    out.roughness         = node.roughness;
    out.normalScale       = node.normalScale;
    out.occlusionStrength = node.occlusionStrength;
    out.alphaCutoff       = node.alphaCutoff;
    out.albedoMap         = node.albedoMap;
    out.normalMap         = node.normalMap;
    out.pbrMap            = node.pbrMap;
    out.emissiveMap       = node.emissiveMap;
    out.occlusionMap      = node.occlusionMap;
    out.doubleSided       = node.doubleSided;
    out.unlit             = node.unlit;
    switch (node.alphaMode) {
        case AlphaMode::Opaque:
            out.alphaMode     = 0U;
            out.alphaBlend    = false;
            out.additiveBlend = false;
            break;
        case AlphaMode::Mask:
            out.alphaMode     = 1U;
            out.alphaBlend    = false;
            out.additiveBlend = false;
            break;
        case AlphaMode::Blend:
            out.alphaMode     = 2U;
            out.alphaBlend    = true;
            out.additiveBlend = false;
            break;
        case AlphaMode::Additive:
            out.alphaMode     = 2U;
            out.alphaBlend    = false;
            out.additiveBlend = true;
            break;
        default:
            return Error::InvalidArgument;
    }
    return Success;
}

auto Engine::AssembleMaterialBuildDesc(const ChainInNode* descChain) noexcept -> Result<Renderer::MaterialBuildDesc> {
    if (descChain == nullptr) return Error::NullArgument;

    Renderer::MaterialBuildDesc desc {};
    bool                        sawSlice = false;

    const Result<void> chainRes = DispatchInChain<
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
        descChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
            sawSlice = true;
            if constexpr (std::is_same_v<NodeT, MaterialConfig>) {
                return ApplyMaterialConfigSlice(desc, node);
            } else if constexpr (std::is_same_v<NodeT, Material::Clearcoat>) {
                desc.clearcoatMap             = node.clearcoatMap;
                desc.clearcoatRoughnessMap    = node.clearcoatRoughnessMap;
                desc.clearcoatNormalMap       = node.clearcoatNormalMap;
                desc.clearcoatFactor          = node.clearcoatFactor;
                desc.clearcoatRoughnessFactor = node.clearcoatRoughnessFactor;
                desc.clearcoatNormalScale     = node.clearcoatNormalScale;
            } else if constexpr (std::is_same_v<NodeT, Material::Transmission>) {
                desc.transmissionMap    = node.transmissionMap;
                desc.volumeThicknessMap = node.volumeThicknessMap;
                desc.transmissionFactor = node.transmissionFactor;
                desc.volumeThicknessM   = node.volumeThicknessM;
                desc.ior                = node.ior;
            } else if constexpr (std::is_same_v<NodeT, Material::Iridescence>) {
                desc.iridescenceMap     = node.iridescenceMap;
                desc.filmThicknessMap   = node.filmThicknessMap;
                desc.iridescenceFactor  = node.iridescenceFactor;
                desc.filmThicknessNm    = node.filmThicknessNm;
                desc.filmThicknessMinNm = node.filmThicknessMinNm;
            } else if constexpr (std::is_same_v<NodeT, Material::Sheen>) {
                desc.sheenColorMap        = node.sheenColorMap;
                desc.sheenRoughnessMap    = node.sheenRoughnessMap;
                desc.sheenColorFactor     = node.sheenColorFactor;
                desc.sheenRoughnessFactor = node.sheenRoughnessFactor;
            } else if constexpr (std::is_same_v<NodeT, Material::Anisotropy>) {
                desc.anisotropyMap      = node.anisotropyMap;
                desc.anisotropyStrength = node.anisotropyStrength;
                desc.anisotropyRotation = node.anisotropyRotation;
            } else if constexpr (std::is_same_v<NodeT, Material::Specular>) {
                desc.specularMap         = node.specularMap;
                desc.specularColorFactor = node.specularColorFactor;
                desc.specularFactor      = node.specularFactor;
                desc.specularTexMode     = node.specularTexMode;
                desc.specularEnabled     = node.specularEnabled;
            } else if constexpr (std::is_same_v<NodeT, Material::BakedLighting>) {
                desc.bakedIrradianceMap   = node.bakedIrradianceMap;
                desc.bakedIrradianceScale = node.bakedIrradianceScale;
            } else if constexpr (std::is_same_v<NodeT, Material::EnvironmentReflection>) {
                desc.environmentReflectionFactor    = node.environmentReflectionFactor;
                desc.environmentReflectionEnabled   = node.environmentReflectionEnabled;
                desc.environmentReflectionAlphaMask = node.environmentReflectionAlphaMask;
            } else if constexpr (std::is_same_v<NodeT, MaterialSamplerOverrides>) {
                if (!Valid(node.samplers)) return Error::NullArgument;
                for (const auto& entry: std::span<const MaterialSlotSampler>(node.samplers.data(), node.samplers.size())) {
                    const auto idx = static_cast<size_t>(entry.slot);
                    if (idx >= kMaterialTextureSlotCount) return Error::InvalidArgument;
                    desc.textureSamplers[idx] = entry.address;
                }
            } else if constexpr (std::is_same_v<NodeT, MaterialTransformOverrides>) {
                if (!Valid(node.transforms)) return Error::NullArgument;
                for (const auto& entry: std::span<const MaterialSlotTransform>(node.transforms.data(), node.transforms.size())) {
                    const auto idx = static_cast<size_t>(entry.slot);
                    if (idx >= kMaterialTextureSlotCount) return Error::InvalidArgument;
                    desc.textureTransforms[idx] = entry.transform;
                }
            }
            return Success;
        });
    if (!chainRes.HasValue()) return ToComError(chainRes.Error());
    if (!sawSlice) return Error::InvalidArgument;
    return desc;
}

Result<MaterialID> Engine::CreateMaterial(const ChainInNode* descChain) noexcept {
    const auto desc = AssembleMaterialBuildDesc(descChain);
    if (!desc.HasValue()) return ToComError(desc.Error());

    auto matRes = Device().CreateMaterial(desc.Value());
    if (!matRes) return ToComError(matRes.error());

    if (m_nextCreatedMaterialId == 0) m_nextCreatedMaterialId = 1;
    const MaterialID id {0xF000'0000'0000'0000ULL | m_nextCreatedMaterialId++};
    Device().RegisterGPUMaterial(id, *matRes);
    return id;
}

Result<void> Engine::RegisterMaterial(MaterialID id, const ChainInNode* descChain) noexcept {
    if (!id) return Error::InvalidArgument;
    const auto desc = AssembleMaterialBuildDesc(descChain);
    if (!desc.HasValue()) return ToComError(desc.Error());

    auto matRes = Device().CreateMaterial(desc.Value());
    if (!matRes) return ToComError(matRes.error());

    Device().RegisterGPUMaterial(id, *matRes);
    return Success;
}

Result<MaterialConfig> Engine::GetMaterial(MaterialID id) const noexcept {
    const std::optional<ZHLN::Renderer::Material> found = Device().GetGPUMaterial(id);
    if (!found.has_value()) return Error::AssetNotCached;
    return MaterialToConfig(*found);
}

Result<IMaterialView*> Engine::AcquireMaterialView(MaterialID id) const noexcept {
    const std::optional<ZHLN::Renderer::Material> found = Device().GetGPUMaterial(id);
    if (!found.has_value()) return Error::AssetNotCached;
    auto* view = new (std::nothrow) MaterialView(*found);
    if (view == nullptr)
        return Error::AllocationFailed;
    return static_cast<IMaterialView*>(view);
}

void Engine::RetainMaterial(MaterialID id) noexcept {
    Device().RetainGPUMaterial(id);
}

void Engine::UnregisterMaterial(MaterialID id) noexcept {
    Device().UnregisterGPUMaterial(id);
}

} // namespace ZHLN::COM
