#include <engine/InputContext.hpp>
#include <engine/KernelSession.hpp>
#include <engine/PrefabFactoryInternal.hpp>
#include <audio/Audio.hpp>
#include <engine/AssetManager.hpp>
#include <engine/SceneResources.hpp>
#include <engine/World.hpp>
#include <physics/Physics.hpp>
#include <render/Material.hpp>
#include <render/RenderContext.hpp>
#include <render/SceneData.hpp>
// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// src/engine/com/Engine.cpp
//
// One object implements the whole public API. Implements<> aggregates the
// interface branches and reflection synthesises QueryRaw across them, so this
// file contains no interface map, no switch and no GUID table -- only the
// translation between boundary vocabulary and the engine's own.
//
// Zahlen builds with -fno-exceptions, so the noexcept on every method here is
// a statement of fact rather than a promise that needs a try/catch to keep.

#include <Zahlen/Engine/ComponentWalk.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetImporter.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IDebugDraw.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IErrorRegistry.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/COM/IState.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/AssetID.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/Reflection/CanonicalName.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Core/Reflection/LayoutHash.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <ecs/ECS.hpp>
#include <engine/AssetManager.hpp>
#include <engine/Engine.hpp>
#include <engine/ModelPrefab.hpp>
#include <engine/PublishedComponents.hpp>
#include <engine/PoseUploads.hpp>
#include <render/RenderGraphDump.hpp>
#include <engine/PrefabFactory.hpp>
#include <engine/SceneResources.hpp>
#include <engine/com/AssetFileProvider.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <Zahlen/Math/Math3D.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Meshlet.hpp>
#include "LogBridge.hpp"
#include "SimulationTriggerBridge.hpp"
#include "RawSinkLogger.hpp"
#include "engine/EngineLog.hpp"
#include <render/RenderContext.hpp>
#include <window/PlatformHost.hpp>
#include <window/Window.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::COM {


static_assert(AuditInterfaceABI<ILogger>(), "ILogger violates the COM ABI rules.");
static_assert(AuditInterfaceABI<ILoggerHub>(), "ILoggerHub violates the COM ABI rules.");
static_assert(AuditInterfaceABI<IErrorRegistry>(), "IErrorRegistry violates the COM ABI rules.");

static_assert(AuditInterfaceABI<IEngine>());
static_assert(AuditInterfaceABI<IFramePipeline>());
static_assert(AuditInterfaceABI<IGraphicsDevice>());
static_assert(AuditInterfaceABI<IEntities>());
static_assert(AuditInterfaceABI<ISimulation>());
static_assert(AuditInterfaceABI<IAudioDevice>());
static_assert(AuditInterfaceABI<IAssetLibrary>());
static_assert(AuditInterfaceABI<IVirtualFile>());
static_assert(AuditInterfaceABI<IActionContext>());
static_assert(AuditInterfaceABI<IDebugDraw>());

namespace {

// One opened asset, pinned by the native handle for as long as a plugin holds
// the reference. Closing the handle releases the provider's pin.
class AssetFileViewCOM final: public Implements<AssetFileViewCOM, IVirtualFile> {
  public:
    explicit AssetFileViewCOM(ZHLN::AssetFilePin file) noexcept: _file(std::move(file)) {
    }

    [[nodiscard]] Span<const std::byte> Bytes() const noexcept override {
        const auto bytes = _file.Bytes();
        return Span<const std::byte>(bytes.data(), bytes.size());
    }

    [[nodiscard]] bool IsZeroCopy() const noexcept override {
        return _file.IsZeroCopy();
    }

  private:
    ZHLN::AssetFilePin _file;
};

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

[[nodiscard]] constexpr auto MaterialToConfig(const ZHLN::Material& mat) noexcept -> MaterialConfig {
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

class MaterialViewCOM final : public Implements<MaterialViewCOM, IMaterialView> {
  public:
    explicit MaterialViewCOM(const ZHLN::Material& mat) noexcept : _mat(mat) {
        for (size_t i = 0; i < kMaterialTextureSlotCount; ++i) {
            const auto slot  = static_cast<MaterialTextureSlot>(i);
            _samplers[i]     = MaterialSlotSampler {.slot = slot, .address = _mat.textureSamplers[i]};
            _transforms[i]   = MaterialSlotTransform {.slot = slot, .transform = _mat.textureTransforms[i]};
        }
    }

    [[nodiscard]] MaterialConfig Config() const noexcept override {
        return MaterialToConfig(_mat);
    }

    [[nodiscard]] MaterialClearcoatDesc Clearcoat() const noexcept override {
        return MaterialClearcoatDesc {
            .clearcoatMap             = _mat.clearcoatMap,
            .clearcoatRoughnessMap    = _mat.clearcoatRoughnessMap,
            .clearcoatNormalMap       = _mat.clearcoatNormalMap,
            .clearcoatFactor          = _mat.clearcoatFactor,
            .clearcoatRoughnessFactor = _mat.clearcoatRoughnessFactor,
            .clearcoatNormalScale     = _mat.clearcoatNormalScale,
        };
    }

    [[nodiscard]] MaterialTransmissionDesc Transmission() const noexcept override {
        return MaterialTransmissionDesc {
            .transmissionMap    = _mat.transmissionMap,
            .volumeThicknessMap = _mat.volumeThicknessMap,
            .transmissionFactor = _mat.transmissionFactor,
            .volumeThicknessM   = _mat.volumeThicknessM,
            .ior                = _mat.ior,
        };
    }

    [[nodiscard]] MaterialIridescenceDesc Iridescence() const noexcept override {
        return MaterialIridescenceDesc {
            .iridescenceMap     = _mat.iridescenceMap,
            .filmThicknessMap   = _mat.filmThicknessMap,
            .iridescenceFactor  = _mat.iridescenceFactor,
            .filmThicknessNm    = _mat.filmThicknessNm,
            .filmThicknessMinNm = _mat.filmThicknessMinNm,
        };
    }

    [[nodiscard]] MaterialSheenDesc Sheen() const noexcept override {
        return MaterialSheenDesc {
            .sheenColorMap        = _mat.sheenColorMap,
            .sheenRoughnessMap    = _mat.sheenRoughnessMap,
            .sheenColorFactor     = _mat.sheenColorFactor,
            .sheenRoughnessFactor = _mat.sheenRoughnessFactor,
        };
    }

    [[nodiscard]] MaterialAnisotropyDesc Anisotropy() const noexcept override {
        return MaterialAnisotropyDesc {
            .anisotropyMap      = _mat.anisotropyMap,
            .anisotropyStrength = _mat.anisotropyStrength,
            .anisotropyRotation = _mat.anisotropyRotation,
        };
    }

    [[nodiscard]] MaterialSpecularDesc Specular() const noexcept override {
        return MaterialSpecularDesc {
            .specularMap         = _mat.specularMap,
            .specularColorFactor = _mat.specularColorFactor,
            .specularFactor      = _mat.specularFactor,
            .specularTexMode     = _mat.specularTexMode,
            .specularEnabled     = _mat.specularEnabled,
        };
    }

    [[nodiscard]] MaterialBakedLightingDesc BakedLighting() const noexcept override {
        return MaterialBakedLightingDesc {
            .bakedIrradianceMap   = _mat.bakedIrradianceMap,
            .bakedIrradianceScale = _mat.bakedIrradianceScale,
        };
    }

    [[nodiscard]] MaterialEnvironmentReflectionDesc EnvironmentReflection() const noexcept override {
        return MaterialEnvironmentReflectionDesc {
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
    ZHLN::Material                                               _mat {};
    std::array<MaterialSlotSampler, kMaterialTextureSlotCount>   _samplers {};
    std::array<MaterialSlotTransform, kMaterialTextureSlotCount> _transforms {};
};

class PrefabRigCOM final : public Implements<PrefabRigCOM, IPrefabRig> {
  public:
    PrefabRigCOM(
        uint64_t                          revision,
        std::string                       virtualPath,
        std::vector<PrefabNodeInfo>       nodes,
        std::vector<PrefabPartBoundsInfo> parts,
        std::vector<PrefabSkeletonInfo>   skeletons,
        std::vector<PrefabJointInfo>      joints,
        std::vector<PrefabAnimationInfo>  animations,
        std::vector<PrefabChannelInfo>    channels,
        std::vector<float>                keyTimes,
        std::vector<float>                keyValues
    ) noexcept
        : _revision(revision)
        , _virtualPath(std::move(virtualPath))
        , _nodes(std::move(nodes))
        , _parts(std::move(parts))
        , _skeletons(std::move(skeletons))
        , _joints(std::move(joints))
        , _animations(std::move(animations))
        , _channels(std::move(channels))
        , _keyTimes(std::move(keyTimes))
        , _keyValues(std::move(keyValues)) {}

    [[nodiscard]] uint64_t Revision() const noexcept override { return _revision; }
    [[nodiscard]] StringView VirtualPath() const noexcept override {
        return StringView(_virtualPath.data(), _virtualPath.size());
    }
    [[nodiscard]] Span<const PrefabNodeInfo> Nodes() const noexcept override {
        return Span<const PrefabNodeInfo>(_nodes.data(), _nodes.size());
    }
    [[nodiscard]] Span<const PrefabPartBoundsInfo> Parts() const noexcept override {
        return Span<const PrefabPartBoundsInfo>(_parts.data(), _parts.size());
    }
    [[nodiscard]] Span<const PrefabSkeletonInfo> Skeletons() const noexcept override {
        return Span<const PrefabSkeletonInfo>(_skeletons.data(), _skeletons.size());
    }
    [[nodiscard]] Span<const PrefabJointInfo> Joints() const noexcept override {
        return Span<const PrefabJointInfo>(_joints.data(), _joints.size());
    }
    [[nodiscard]] Span<const PrefabAnimationInfo> Animations() const noexcept override {
        return Span<const PrefabAnimationInfo>(_animations.data(), _animations.size());
    }
    [[nodiscard]] Span<const PrefabChannelInfo> Channels() const noexcept override {
        return Span<const PrefabChannelInfo>(_channels.data(), _channels.size());
    }
    [[nodiscard]] Span<const float> KeyTimes() const noexcept override {
        return Span<const float>(_keyTimes.data(), _keyTimes.size());
    }
    [[nodiscard]] Span<const float> KeyValues() const noexcept override {
        return Span<const float>(_keyValues.data(), _keyValues.size());
    }

  private:
    uint64_t                          _revision = 0;
    std::string                       _virtualPath;
    std::vector<PrefabNodeInfo>       _nodes;
    std::vector<PrefabPartBoundsInfo> _parts;
    std::vector<PrefabSkeletonInfo>   _skeletons;
    std::vector<PrefabJointInfo>      _joints;
    std::vector<PrefabAnimationInfo>  _animations;
    std::vector<PrefabChannelInfo>    _channels;
    std::vector<float>                _keyTimes;
    std::vector<float>                _keyValues;
};

// Validate boundary views before forming any std view or doing pointer arithmetic.
template <typename T> bool Valid(Span<T> value) noexcept { return value.size == 0 || value.data != nullptr; }
bool Valid(StringView value) noexcept { return value.size == 0 || value.data != nullptr; }
auto Text(StringView value) noexcept -> std::string_view { return value.size ? std::string_view(value) : std::string_view {}; }
template <typename T> auto ReadNode(const ChainInNode* chain) noexcept -> Result<T> {
    if (!chain) return Error::NullArgument;
    std::optional<T> value;
    const auto result = DispatchInChain<T>(chain, [&](const T& node) -> Result<void> { value = node; return {}; });
    if (!result.HasValue()) return result.error;
    if (!value) return Error::InvalidArgument;
    return *value;
}

// The registry keys dynamic families by name and mints the family id on first
// use. Resolving per call keeps the boundary stateless; the registry's own
// lookup is the cache.
[[nodiscard]] constexpr auto SafeView(StringView sv) noexcept -> std::string_view {
    if (sv.data == nullptr || sv.size == 0) {
        return {};
    }
    return {sv.data, sv.size};
}

// Publishes every nested component in ZHLN::Components on `registry` lazily
// (zero SparseSet allocations until first attach) and binds SceneResources
// retirement hooks only for the external-resource-owning components.
void PublishEngineComponents(ZHLN::Engine& engine) {
    ECS::Registry& registry = engine.Registry();
    ForEachComponent([&]<typename T>() { PublishComponent<T>(registry); });
    BindRetireHooks<
        Components::StaticBodyComponent,
        Components::KinematicBodyComponent,
        Components::DynamicBodyComponent,
        Components::CharacterBodyComponent,
        Components::SensorComponent,
        Components::RagdollComponent,
        Components::AudioSourceComponent,
        Components::SkeletalMeshComponent,
        Components::MorphTargetComponent>(registry, engine);
}

[[nodiscard]] constexpr auto AsciiLower(char c) noexcept -> char {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

[[nodiscard]] constexpr auto EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept -> bool {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (AsciiLower(a[i]) != AsciiLower(b[i])) return false;
    }
    return true;
}

[[nodiscard]] constexpr auto ExtractFormatToken(std::string_view formatOrPath) noexcept -> std::string_view {
    if (const size_t cut = formatOrPath.find_first_of("#?"); cut != std::string_view::npos) {
        formatOrPath = formatOrPath.substr(0, cut);
    }
    const size_t slash    = formatOrPath.find_last_of("/\\");
    const auto   filename = (slash == std::string_view::npos) ? formatOrPath : formatOrPath.substr(slash + 1);
    if (const size_t dot = filename.rfind('.'); dot != std::string_view::npos) {
        return filename.substr(dot + 1);
    }
    return filename;
}

[[nodiscard]] constexpr auto ImporterMatchesToken(std::string_view importerFormat, std::string_view token) noexcept -> bool {
    if (importerFormat.empty() || token.empty()) return false;
    if (EqualsIgnoreCase(importerFormat, token)) return true;
    return EqualsIgnoreCase(importerFormat, "gltf") && EqualsIgnoreCase(token, "glb");
}

// Parses one shape node of a creation chain into `built`, applying the
// validation the creation path used to perform inline. Exactly one
// shape node must succeed across the whole chain (checked by the caller);
// MeshAsset presence in the library is checked after dispatch.
template <typename NodeT>
[[nodiscard]] auto ParseShapeNode(const NodeT& node, std::optional<Physics::ShapeVariant>& built) -> Result<void> {
    if constexpr (std::is_same_v<NodeT, Physics::Box>) {
        if (node.halfExtents.x <= 0.0F || node.halfExtents.y <= 0.0F || node.halfExtents.z <= 0.0F) {
            return Error::InvalidArgument;
        }
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Sphere>) {
        if (node.radius <= 0.0F) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Capsule>) {
        if (node.halfHeight <= 0.0F || node.radius <= 0.0F) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Cylinder>) {
        if (node.halfHeight <= 0.0F || node.radius <= 0.0F) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Plane>) {
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::TriangleMesh>) {
        if (node.vertices.size < 3U || node.indices.size < 3U || (node.indices.size % 3U) != 0U) {
            return Error::InvalidArgument;
        }
        for (const uint32_t index: node.indices) {
            if (index >= node.vertices.size) return Error::InvalidArgument;
        }
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::MeshAsset>) {
        if (node.id == CollisionAssetID {}) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::HeightField>) {
        if (node.sampleCount < 2U || node.worldSize <= 0.0F) return Error::InvalidArgument;
        const size_t totalSamples = static_cast<size_t>(node.sampleCount) * node.sampleCount;
        if (node.heights.size < totalSamples) return Error::InvalidArgument;
        built = node;
    } else if constexpr (std::is_same_v<NodeT, Physics::Compound>) {
        // Children are validated by the caller's role policy
        // (ValidateCompound at the dispatch visit), not here: this parser
        // only knows the node arrived as a Compound.
        built = node;
    }
    return {};
}

[[nodiscard]] auto VerifyCompoundAssets(
    const Physics::Compound& compound, const AssetManager& library, uint32_t depth = 0U
) noexcept -> Result<void> {
    if (depth >= Physics::kMaxCompoundDepth) return Error::InvalidArgument;
    for (size_t index = 0; index < compound.children.size; ++index) {
        Result<void> childRes {};
        (void)Physics::VisitCompoundChild<Physics::MeshAsset, Physics::Compound>(
            compound.children[index], [&]<typename S>(const Physics::Placed<S>& child) {
                if constexpr (std::is_same_v<S, Physics::MeshAsset>) {
                    if (!library.FindCollisionMesh(child.shape.id)) {
                        childRes = Error::AssetNotCached;
                    }
                } else if constexpr (std::is_same_v<S, Physics::Compound>) {
                    childRes = VerifyCompoundAssets(child.shape, library, depth + 1U);
                }
            });
        if (!childRes.HasValue()) return childRes;
    }
    return {};
}

[[nodiscard]] auto ParseConvexShapeChain(const ChainInNode* shapeChain) noexcept -> Result<Physics::ConvexShapeVariant> {
    if (shapeChain == nullptr) return Error::NullArgument;

    uint32_t                                   shapeNodeCount = 0;
    std::optional<Physics::ConvexShapeVariant> built;

    const Result<void> chainRes = DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder>(
        shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
            ++shapeNodeCount;
            if constexpr (std::is_same_v<NodeT, Physics::Box>) {
                if (!(node.halfExtents.x > 0.0F) || !(node.halfExtents.y > 0.0F) || !(node.halfExtents.z > 0.0F) ||
                    !std::isfinite(node.halfExtents.x) || !std::isfinite(node.halfExtents.y) ||
                    !std::isfinite(node.halfExtents.z)) {
                    return Error::InvalidArgument;
                }
                built = node;
            } else if constexpr (std::is_same_v<NodeT, Physics::Sphere>) {
                if (!(node.radius > 0.0F) || !std::isfinite(node.radius)) return Error::InvalidArgument;
                built = node;
            } else if constexpr (std::is_same_v<NodeT, Physics::Capsule> || std::is_same_v<NodeT, Physics::Cylinder>) {
                if (!(node.halfHeight > 0.0F) || !(node.radius > 0.0F) ||
                    !std::isfinite(node.halfHeight) || !std::isfinite(node.radius)) {
                    return Error::InvalidArgument;
                }
                built = node;
            }
            return {};
        });
    if (!chainRes.HasValue()) return chainRes.error;
    if (shapeNodeCount != 1U || !built.has_value()) return Error::InvalidArgument;
    return *built;
}

[[nodiscard]] auto ParseConstraintChain(const ChainInNode* constraintChain) noexcept -> Result<Physics::ConstraintVariant> {
    if (constraintChain == nullptr) return Error::NullArgument;

    uint32_t                                  nodeCount = 0;
    std::optional<Physics::ConstraintVariant> built;

    const Result<void> chainRes = DispatchInChain<
        Physics::FixedConstraint, Physics::PointConstraint, Physics::DistanceConstraint,
        Physics::HingeConstraint, Physics::SliderConstraint, Physics::ConeConstraint>(
        constraintChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
            ++nodeCount;
            if constexpr (std::is_same_v<NodeT, Physics::DistanceConstraint>) {
                if (node.minDistance < 0.0F || node.maxDistance < node.minDistance ||
                    !std::isfinite(node.minDistance) || !std::isfinite(node.maxDistance)) {
                    return Error::InvalidArgument;
                }
            } else if constexpr (std::is_same_v<NodeT, Physics::HingeConstraint>) {
                if (node.limitEnabled && (node.minAngle.value > node.maxAngle.value ||
                                          !std::isfinite(node.minAngle.value) || !std::isfinite(node.maxAngle.value))) {
                    return Error::InvalidArgument;
                }
            } else if constexpr (std::is_same_v<NodeT, Physics::SliderConstraint>) {
                if (node.limitEnabled && (node.minPosition > node.maxPosition ||
                                          !std::isfinite(node.minPosition) || !std::isfinite(node.maxPosition))) {
                    return Error::InvalidArgument;
                }
            } else if constexpr (std::is_same_v<NodeT, Physics::ConeConstraint>) {
                if (node.halfAngle.value < 0.0F || !std::isfinite(node.halfAngle.value)) {
                    return Error::InvalidArgument;
                }
            }
            built = node;
            return {};
        });
    if (!chainRes.HasValue()) return chainRes.error;
    if (nodeCount != 1U || !built.has_value()) return Error::InvalidArgument;
    return *built;
}

} // namespace

class Engine final:
    public Implements<
        Engine,
        IEngine,
        IGraphicsDevice,
        IEntities,
        ISimulation,
        IAudioDevice,
        IAssetLibrary,
        IActionContext,
        IState,
        IDebugDraw,
        IFramePipeline> {
  public:
    // The logger and registry are COM objects the engine borrows as a plain
    // LogSink; holding the Refs here (declared before m_engine, so they are
    // destroyed after it) is what keeps the hub alive for the engine's whole
    // life -- and what makes IEngine::Logger()/Errors() answerable.
    Engine(std::unique_ptr<ZHLN::Engine> engine, Ref<ILogger> logger, Ref<IErrorRegistry> errors) noexcept
        : m_logger(std::move(logger)), m_errors(std::move(errors)), m_engine(std::move(engine)) {
        if (m_engine != nullptr) {
            PublishEngineComponents(*m_engine);
        }
    }

    void TraceDiagnostics() const noexcept override;

    // ---------------------------------------------------------------- IEngine
    [[nodiscard]] bool IsRunning() const noexcept override {
        return m_engine->IsRunning();
    }

    void ProcessEvents() noexcept override {
        m_engine->ProcessEvents();
    }

    void RequestClose() noexcept override {
        Session().CloseWindow();
    }

    Result<void> Tick(float dt) noexcept override {
        const auto outcome = m_engine->Tick(dt);
        if (!outcome) return outcome.error();
        return {};
    }

    Result<void> AdvanceFrame(float dt) noexcept override {
        const auto result = m_engine->AdvanceFrame(dt);
        if (!result)
            return result.error();
        return {};
    }
    Result<void> FinishFrame() noexcept override {
        const auto result = m_engine->FinishFrame();
        if (!result)
            return result.error();
        return {};
    }
    void CancelFrame() noexcept override {
        (void)m_engine->CancelFrame();
    }
    [[nodiscard]] bool FramePending() const noexcept override {
        return m_engine->FramePending();
    }

    void ClearScene() noexcept override {
        m_engine->ClearScene();
    }

    [[nodiscard]] ILogger* Logger() noexcept override {
        return m_logger.Get();
    }

    [[nodiscard]] IErrorRegistry* Errors() noexcept override {
        return m_errors.Get();
    }

    [[nodiscard]] IGraphicsDevice* Graphics() noexcept override {
        return static_cast<IGraphicsDevice*>(this);
    }

    [[nodiscard]] IEntities* Entities() noexcept override {
        return static_cast<IEntities*>(this);
    }

    [[nodiscard]] ISimulation* Simulation() noexcept override {
        return static_cast<ISimulation*>(this);
    }

    [[nodiscard]] IAudioDevice* Audio() noexcept override {
        return static_cast<IAudioDevice*>(this);
    }

    [[nodiscard]] IAssetLibrary* Assets() noexcept override {
        return static_cast<IAssetLibrary*>(this);
    }

    [[nodiscard]] IActionContext* Actions() noexcept override {
        return static_cast<IActionContext*>(this);
    }

    [[nodiscard]] IState* State() noexcept override {
        return static_cast<IState*>(this);
    }

    [[nodiscard]] IDebugDraw* Debug() noexcept override { return static_cast<IDebugDraw*>(this); }
    void SetMaxFramesPerSecond(uint32_t fps) noexcept override { m_engine->SetMaxFramesPerSecond(fps); }
    [[nodiscard]] uint32_t MaxFramesPerSecond() const noexcept override { return m_engine->MaxFramesPerSecond(); }
    [[nodiscard]] uint64_t CurrentFrame() const noexcept override { return m_engine->GetCurrentFrame(); }
    [[nodiscard]] uint64_t DeviceGeneration() const noexcept override { return m_engine->DeviceGeneration(); }

    Result<void> RecreateGraphicsDevice() noexcept override {
        if (m_engine->FramePending())
            return FramePipelineError::FrameInProgress;
        // A deliberate reset runs on a device that still works: drain it before
        // the renderer is torn down, or the teardown frees resources the GPU is
        // still executing against. Recovery paths pass false instead.
        const auto result = m_engine->HandleDeviceLost(/*drainDevice=*/true);
        if (!result) return result.error();
        return {};
    }

    Result<uint64_t> AddDeviceLostCallback(void (*callback)(void*), void* userdata) noexcept override {
        if (callback == nullptr) return Error::NullArgument;
        if (!m_deviceLostListeners) {
            m_deviceLostListeners = std::make_shared<DeviceLostListeners>();
            // Only one engine hook, irrespective of registration churn. A weak
            // capture cannot prolong listener or COM object lifetime.
            std::weak_ptr<DeviceLostListeners> weak = m_deviceLostListeners;
            m_engine->AddDeviceLostCallback([weak](ZHLN::Engine&) {
                if (auto state = weak.lock()) {
                    const auto snapshot = state->entries;
                    for (const auto& entry: snapshot) {
                        const auto live = std::ranges::find(state->entries, entry.token, &DeviceLostEntry::token);
                        if (live != state->entries.end()) {
                            // Copy before invoking: callbacks may add/remove
                            // entries and reallocate the live vector.
                            const auto call = *live;
                            call.callback(call.userdata);
                        }
                    }
                }
            });
        }
        auto& state = *m_deviceLostListeners;
        if (state.nextToken == 0) return Error::InvalidArgument;
        const uint64_t token = state.nextToken++;
        state.entries.push_back({token, callback, userdata});
        return token;
    }

    void RemoveDeviceLostCallback(uint64_t token) noexcept override {
        if (m_deviceLostListeners) {
            std::erase_if(m_deviceLostListeners->entries, [token](const auto& entry) { return entry.token == token; });
        }
    }

    Result<WindowID> AddWindow(const ChainInNode* chain) noexcept override {
        const auto info = ReadNode<WindowCreateInfo>(chain);
        if (!info.HasValue()) return info.error;
        if (!Valid(info.value.title)) return Error::NullArgument;
        if (info.value.width == 0 || info.value.height == 0 || info.value.title.size >= 32) return Error::InvalidArgument;
        const auto id = m_engine->AddWindow(String32(Text(info.value.title)), info.value.width, info.value.height, info.value.fullscreen);
        if (id == WindowID {}) return Error::InvalidArgument;
        return id;
    }
    void RemoveWindow(WindowID window) noexcept override {
        if (window == WindowID::Primary) return;
        Session().SetWindowFileDropHandler(window, nullptr, nullptr);
        m_dropSubscriptions.erase(window);
        m_engine->RemoveWindow(window);
    }
    [[nodiscard]] bool IsWindowRunning(WindowID window) const noexcept override { return Session().WindowRunning(window); }
    void CloseWindow(WindowID window) noexcept override { Session().CloseWindow(window); }
    void FocusWindow(WindowID window) noexcept override { Session().FocusWindow(window); }
    void SetCursorMode(WindowID window, CursorMode mode) noexcept override { Session().SetWindowCursorMode(window, mode); }
    [[nodiscard]] CursorMode GetCursorMode(WindowID window) const noexcept override { return Session().WindowCursorMode(window); }
    void CaptureMouse(WindowID window, bool captured) noexcept override { Session().CaptureWindowMouse(window, captured); }
    [[nodiscard]] bool IsMouseCaptured(WindowID window) const noexcept override { return Session().WindowMouseCaptured(window); }
    Result<void> SetClipboardText(StringView text) noexcept override {
        if (!Valid(text)) return Error::NullArgument;
        Session().SetClipboard(Text(text));
        return {};
    }
    Result<IArrayView<char>*> ClipboardTextRaw() const noexcept override {
        const auto text = Session().Clipboard();
        return MakeCharArrayView(text);
    }
    void SetFileDropCallback(WindowID window, FileDropCallback callback, void* userdata) noexcept override {
        if (!WindowExists(window)) return;
        // Detach before releasing the stable userdata object. A callback may
        // replace/remove itself; the trampoline copies call state first.
        Session().SetWindowFileDropHandler(window, nullptr, nullptr);
        m_dropSubscriptions.erase(window);
        if (!callback) return;
        auto subscription = std::make_unique<DropSubscription>(DropSubscription {window, callback, userdata});
        auto* stable = subscription.get();
        m_dropSubscriptions.emplace(window, std::move(subscription));
        Session().SetWindowFileDropHandler(window, +[](void* opaque, const FileDrop* files, uint32_t count) {
            const auto call = *static_cast<const DropSubscription*>(opaque);
            std::vector<FileDropView> views;
            views.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                const auto& file = files[i];
                views.push_back({StringView(file.format), StringView(file.fileName), StringView(file.sourcePath)});
            }
            call.callback(call.userdata, call.window, views);
        }, stable);
    }
    [[nodiscard]] Option<float> PacedDeltaTime() const noexcept override {
        const auto value = Device().GetPacedDeltaTime();
        return value ? Option<float>(*value) : Option<float> {};
    }
    HostInputInfo ReadHostInput(WindowID window, bool consume) noexcept override {
        if (!WindowExists(window)) return {};
        const auto state = consume ? Session().InputFor(window).ConsumePhysicalInput() : Session().InputFor(window).SeatKeyboardMouse();
        HostInputInfo info;
        info.mouseX = state.mouseX; info.mouseY = state.mouseY; info.mouseWheel = state.mouseWheel;
        info.modifiers = state.Modifiers();
        for (uint32_t i = 0; i < kKeyCodeCount; ++i) info.keyDown[i] = state.IsKeyDown(static_cast<KeyCode>(i));
        for (size_t i = 0; i < state.queuedInputCount; ++i) {
            const auto& event = state.queuedInput[i];
            if (event.isChar) { if (info.characterCount < 64) info.characters[info.characterCount++] = event.codepoint; }
            else if (info.pressedKeyCount < 64) info.pressedKeys[info.pressedKeyCount++] = event.key;
        }
        return info;
    }
    void SubmitUI(WindowID window, const ChainInNode* chain) noexcept override {
        if (!WindowExists(window)) return;
        const auto reportInvalid = [this](ErrorCode code, std::string_view detail) noexcept {
            if (m_errors) {
                m_errors->RecordDetail(
                    code,
                    LogSource {.function = StringView("IEngine::SubmitUI"), .channel = StringView("Engine.UI")},
                    StringView(detail)
                );
            }
            if constexpr (isDev) {
                LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.UI", "SubmitUI skipped invalid submission: {}", detail);
            }
        };
        const auto info = ReadNode<UISubmitInfo>(chain);
        if (!info.HasValue()) {
            reportInvalid(info.error, "Malformed UISubmitInfo chain");
            return;
        }
        const auto& ui = info.value;
        if (!Valid(ui.batches) || !Valid(ui.positions) || !Valid(ui.surfaces)) {
            reportInvalid(Error::NullArgument, "Null UI buffer span");
            return;
        }
        if (ui.positions.size != ui.surfaces.size) {
            reportInvalid(Error::InvalidArgument, "UI position/surface count mismatch");
            return;
        }
        for (const auto& batch: std::span<const UIBatch>(ui.batches)) {
            if (batch.vertexStart > ui.positions.size || batch.vertexCount > ui.positions.size - batch.vertexStart || batch.vertexCount % 3 != 0) {
                reportInvalid(Error::InvalidArgument, "UI batch out of bounds or non-triangle vertex count");
                return;
            }
        }
        Session().InputFor(window).SyncCaptureFlags(ui.wantsCaptureKeyboard, ui.wantsCaptureMouse);
        Device().SubmitUI(window, UIDrawData {.batches = ui.batches, .positions = ui.positions, .surfaces = ui.surfaces,
            .wantsCaptureMouse = ui.wantsCaptureMouse, .wantsCaptureKeyboard = ui.wantsCaptureKeyboard}, ui.append);
    }

    Result<uint32_t> AllocateJoints(uint32_t count) noexcept override {
        const auto offset = Device().AllocateJoints(count);
        if (offset == UINT32_MAX) return Error::InvalidArgument;
        return offset;
    }
    Result<void> UpdateJointMatrices(uint32_t offset, Span<const Mat4x4> matrices) noexcept override {
        if (!Valid(matrices)) return Error::NullArgument;
        // Bounds are validated by RenderContext against its own joint buffers.
        if (matrices.size) {
            if (auto res = Device().UpdateJointMatrices(offset, {matrices.data, matrices.size}); !res) return res.error();
        }
        return {};
    }
    Result<uint32_t> AllocateMorphDeltas(Span<const float> deltas) noexcept override {
        if (!Valid(deltas)) return Error::NullArgument;
        if (deltas.size == 0 || deltas.size > UINT32_MAX || deltas.size % 4 != 0) return Error::InvalidArgument;
        const auto offset = Device().AllocateMorphDeltas(deltas);
        if (offset == UINT32_MAX) return Error::InvalidArgument;
        return offset;
    }
    Result<TextureID> CreateTextureCube(const ChainInNode* chain) noexcept override {
        const auto info = ReadNode<TextureCubeCreateInfo>(chain);
        if (!info.HasValue()) return info.error;
        const auto& cube = info.value;
        const uint64_t texels = uint64_t(cube.faceSize) * cube.faceSize;
        if (!cube.faceSize || texels > SIZE_MAX / 4) return Error::InvalidArgument;
        std::array<std::span<const std::byte>, 6> faces;
        for (size_t i = 0; i < faces.size(); ++i) {
            if (!Valid(cube.faces[i])) return Error::NullArgument;
            if (cube.faces[i].size != texels * 4) return Error::InvalidArgument;
            faces[i] = cube.faces[i];
        }
        const auto result = Device().CreateTextureCube(faces, cube.faceSize);
        if (!result) return result.error();
        return *result;
    }
    Result<TextureID> CreateRenderTexture(Extent2D extent) noexcept override {
        if (!extent.width || !extent.height) return Error::InvalidArgument;
        const auto result = Device().CreateRenderTexture(extent.width, extent.height, false);
        if (!result) return result.error();
        return *result;
    }
    Result<TextureID> CreateHDRRenderTexture(Extent2D extent) noexcept override {
        if (!extent.width || !extent.height) return Error::InvalidArgument;
        const auto result = Device().CreateRenderTexture(extent.width, extent.height, true);
        if (!result) return result.error();
        return *result;
    }
    void DestroyRenderTexture(TextureID texture) noexcept override { Device().DestroyRenderTexture(texture); }
    Result<void> SetEnvironmentRadiance(const ChainInNode* chain) noexcept override {
        const auto info = ReadNode<EnvironmentRadianceInfo>(chain);
        if (!info.HasValue()) return info.error;
        const auto& env = info.value;
        if (!Valid(env.rgba) || !Valid(env.lightingRgba) || !Valid(env.diffuseSH)) return Error::NullArgument;
        const uint64_t texels = uint64_t(env.extent.width) * env.extent.height;
        if (!texels || texels > SIZE_MAX / 4 || env.rgba.size != texels * 4 ||
            (env.lightingRgba.size && env.lightingRgba.size != env.rgba.size) ||
            (env.diffuseSH.size && env.diffuseSH.size != 9)) return Error::InvalidArgument;
        const auto result = Device().SetEnvironmentRadiance(EnvironmentRadianceDesc {
            .rgba = env.rgba, .lightingRgba = env.lightingRgba, .diffuseSH = env.diffuseSH,
            .extent = env.extent, .contentHash = env.contentHash, .renderSkybox = env.renderSkybox});
        if (!result) return result.error();
        return {};
    }
    Result<ICapturedFrame*> CaptureFrameRaw() noexcept override {
        auto frame = Device().CaptureFrame();
        if (!frame) return frame.error();
        auto* obj = new (std::nothrow) CapturedFrameCOM(std::move(*frame));
        if (obj == nullptr) return Error::AllocationFailed;
        return static_cast<ICapturedFrame*>(obj);
    }

    // ------------------------------------------------------------- IDebugDraw
    void AddLine(const FVec3& start, const FVec3& end, const FVec4& colorStart, const FVec4& colorEnd) noexcept override {
        m_engine->Scene().AddLine(start, end, colorStart, colorEnd);
    }
    void AddBillboards(TextureID texture, Span<const BillboardQuad> quads, bool additive) noexcept override {
        if (quads.size != 0 && quads.data == nullptr) {
            if (m_errors) {
                m_errors->RecordDetail(
                    Error::NullArgument,
                    LogSource {.function = StringView("IDebugDraw::AddBillboards"), .channel = StringView("Engine.DebugDraw")},
                    StringView("AddBillboards received null quad pointer with non-zero count")
                );
            }
            if constexpr (isDev) {
                LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.DebugDraw", "AddBillboards skipped null quad span.");
            }
            return;
        }
        if (quads.size != 0) m_engine->Scene().AddBillboards(texture, std::span<const BillboardQuad>(quads), additive);
    }
    void AddDebugTriangles(Span<const VertexPosition> positions,
                           Span<const VertexSurface> surfaces) noexcept override {
        if ((positions.size != 0 && positions.data == nullptr) ||
            (surfaces.size != 0 && surfaces.data == nullptr)) {
            if (m_errors) {
                m_errors->RecordDetail(
                    Error::NullArgument,
                    LogSource {.function = StringView("IDebugDraw::AddDebugTriangles"), .channel = StringView("Engine.DebugDraw")},
                    StringView("AddDebugTriangles received null vertex span")
                );
            }
            if constexpr (isDev) {
                LogTo<LogSeverity::Warning>(m_logger.Get(), "Engine.DebugDraw", "AddDebugTriangles skipped null vertex span.");
            }
            return;
        }
        if (positions.size != surfaces.size || positions.size % 3 != 0) {
            if (m_errors) {
                m_errors->RecordDetail(
                    Error::InvalidArgument,
                    LogSource {.function = StringView("IDebugDraw::AddDebugTriangles"), .channel = StringView("Engine.DebugDraw")},
                    StringView("AddDebugTriangles received mismatched or non-triangle vertex count")
                );
            }
            if constexpr (isDev) {
                LogTo<LogSeverity::Warning>(
                    m_logger.Get(), "Engine.DebugDraw", "AddDebugTriangles skipped invalid vertex counts ({}, {}).", positions.size, surfaces.size
                );
            }
            return;
        }
        if (positions.size != 0) m_engine->Scene().AddDebugTriangles(std::span<const VertexPosition>(positions),
                                                                     std::span<const VertexSurface>(surfaces));
    }
    void SubmitParticles(const ChainInNode* chain) noexcept override {
        if (chain == nullptr) {
            if (m_errors) {
                m_errors->RecordDetail(
                    Error::NullArgument,
                    LogSource {.function = StringView("IDebugDraw::SubmitParticles"), .channel = StringView("Engine.DebugDraw")},
                    StringView("SubmitParticles received null chain")
                );
            }
            return;
        }
        std::optional<ParticleEmitterSubmission> submission;
        const auto valid = DispatchInChain<ParticleEmitterSubmission>(chain, [&](const auto& value) -> Result<void> {
            submission = value;
            return {};
        });
        if (!valid.HasValue() || !submission || submission->emitterId == 0 || submission->maxParticles == 0) {
            if (m_errors) {
                m_errors->RecordDetail(
                    !valid.HasValue() ? valid.error : ErrorCode(Error::InvalidArgument),
                    LogSource {.function = StringView("IDebugDraw::SubmitParticles"), .channel = StringView("Engine.DebugDraw")},
                    StringView("SubmitParticles skipped invalid emitter submission")
                );
            }
            return;
        }
        m_engine->Scene().particleEmitters.push_back(*submission);
    }
    void SubmitMeshParticles(const ChainInNode* chain) noexcept override {
        if (chain == nullptr) {
            if (m_errors) {
                m_errors->RecordDetail(
                    Error::NullArgument,
                    LogSource {.function = StringView("IDebugDraw::SubmitMeshParticles"), .channel = StringView("Engine.DebugDraw")},
                    StringView("SubmitMeshParticles received null chain")
                );
            }
            return;
        }
        std::optional<MeshParticleEmitterSubmission> submission;
        const auto valid = DispatchInChain<MeshParticleEmitterSubmission>(chain, [&](const auto& value) -> Result<void> {
            submission = value;
            return {};
        });
        if (!valid.HasValue() || !submission || submission->emitterId == 0 || submission->maxParticles == 0) {
            if (m_errors) {
                m_errors->RecordDetail(
                    !valid.HasValue() ? valid.error : ErrorCode(Error::InvalidArgument),
                    LogSource {.function = StringView("IDebugDraw::SubmitMeshParticles"), .channel = StringView("Engine.DebugDraw")},
                    StringView("SubmitMeshParticles skipped invalid emitter submission")
                );
            }
            return;
        }
        m_engine->Scene().meshParticleEmitters.push_back(*submission);
    }
    void Clear() noexcept override { m_engine->Scene().Clear(); }

    // ----------------------------------------------------------------- windows
    [[nodiscard]] WindowID PrimaryWindow() const noexcept override {
        return WindowID::Primary;
    }

    [[nodiscard]] IArrayView<WindowID>* WindowsRaw() const noexcept override {
        return MakeArrayViewCopy<WindowID>(m_engine->WindowIDs());
    }
    [[nodiscard]] Extent2D WindowExtent(WindowID window) const noexcept override { return Session().WindowExtent(window); }
    [[nodiscard]] bool IsWindowFocused(WindowID window) const noexcept override { return Session().WindowFocused(window); }

    // ----------------------------------------------------------------- IState
    [[nodiscard]] ZHLN::CullingStats CullingStats() const noexcept override {
        return m_engine->CullingStatsSnapshot();
    }

    void ResetCullingStats() noexcept override {
        m_engine->ResetCullingStats();
    }

    void SetCullingEnabled(bool enabled) noexcept override {
        m_engine->SetCullingEnabled(enabled);
    }

    void SetFreezeFrustum(bool freeze) noexcept override {
        m_engine->SetFreezeFrustum(freeze);
    }

    [[nodiscard]] int PhysicsDrawMode() const noexcept override {
        return m_engine->PhysicsDrawMode();
    }

    void SetPhysicsDrawMode(int mode) noexcept override {
        m_engine->SetPhysicsDrawMode(mode);
    }

    // -------------------------------------------------------- IGraphicsDevice
    void SetResolution(Extent2D resolution) noexcept override {
        Device().SetResolution(resolution);
    }

    void SetViewport(ViewportRect viewport) noexcept override {
        Device().SetViewport(viewport);
    }

    [[nodiscard]] ViewportRect Viewport() const noexcept override {
        return Device().GetViewport();
    }

    [[nodiscard]] uint32_t FrameIndex() const noexcept override {
        return Device().GetFrameIndex();
    }

    [[nodiscard]] GraphicsDeviceInfo GetDeviceInfo() const noexcept override {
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

    void ApplySettings(Span<const SettingEntry> entries) noexcept override {
        if (!Valid(entries)) {
            if (m_errors) {
                m_errors->RecordDetail(
                    Error::NullArgument,
                    LogSource {.function = StringView("IGraphicsDevice::ApplySettings"), .channel = StringView("Engine.Graphics")},
                    StringView("entries.data is null with non-zero size")
                );
            }
            return;
        }
        if (entries.size == 0) return;
        GraphicsSettings merged = Device().GetSettings();
        if (UnpackSliceSettings(merged, std::span<const SettingEntry>(entries.data, entries.size))) {
            Device().ApplySettings(merged);
        }
    }

    [[nodiscard]] Option<SettingEntry> GetSetting(uint64_t keyHash) const noexcept override {
        return FindSliceSetting(Device().GetSettings(), keyHash);
    }

    [[nodiscard]] IArrayView<SettingEntry>* SnapshotSettingsRaw() const noexcept override {
        const auto packed = PackSliceSettings(Device().GetSettings());
        return MakeArrayViewCopy<SettingEntry>(packed);
    }

    [[nodiscard]] Result<IArrayView<uint8_t>*> PipelineBinaryDataRaw() const noexcept override {
        const std::vector<uint8_t> binaries = Device().GetPipelineBinaryData();
        return MakeArrayViewCopy<uint8_t>(binaries);
    }

    Result<BufferID> AllocateBuffer(BufferUsage usage, size_t byteSize, uint32_t stride) noexcept override {
        if (byteSize == 0) return Error::InvalidArgument;
        BufferDesc desc {};
        desc.usage  = usage;
        desc.size   = byteSize;
        desc.stride = stride;
        return Device().CreateBuffer(desc);
    }

    Result<BufferID> CreateBuffer(BufferUsage usage, Span<const std::byte> initialData, uint32_t stride) noexcept override {
        if (initialData.data == nullptr || initialData.size == 0) return Error::InvalidArgument;
        BufferDesc desc {};
        desc.usage  = usage;
        desc.data   = std::span<const std::byte>(initialData);
        desc.size   = initialData.size;
        desc.stride = stride;
        return Device().CreateBuffer(desc);
    }

    void DestroyBuffer(BufferID handle) noexcept override {
        Device().DestroyBuffer(handle);
    }

    Result<void> UpdateBuffer(BufferID handle, Span<const std::byte> data) noexcept override {
        const auto outcome = Device().UpdateBuffer(handle, std::span<const std::byte>(data));
        if (!outcome) return outcome.error();
        return {};
    }

    Result<TextureID> CreateTexture(
        Extent2D extent, Span<const std::byte> rgba8, bool isSRGB, bool generateMips) noexcept override {
        if (!Valid(rgba8)) return Error::NullArgument;
        if (rgba8.size == 0 || extent.width == 0 || extent.height == 0) {
            return Error::InvalidArgument;
        }
        auto texRes = Device().CreateTexture(std::string_view {}, std::span<const std::byte>(rgba8), extent, isSRGB, generateMips);
        if (!texRes) return texRes.error();
        return *texRes;
    }

    Result<TextureID> CreateNamedTexture(
        StringView name, Extent2D extent, Span<const std::byte> rgba8, bool isSRGB, bool generateMips) noexcept override {
        if (!Valid(name) || !Valid(rgba8)) return Error::NullArgument;
        if (rgba8.size == 0 || extent.width == 0 || extent.height == 0) {
            return Error::InvalidArgument;
        }
        auto texRes = Device().CreateTexture(SafeView(name), std::span<const std::byte>(rgba8), extent, isSRGB, generateMips);
        if (!texRes) return texRes.error();
        return *texRes;
    }

    static auto ConvertRgba32fToHalf(Extent2D extent, Span<const float> rgbaFloats) noexcept
        -> std::expected<std::vector<uint16_t>, ErrorCode> {
        if (!Valid(rgbaFloats)) return std::unexpected(Error::NullArgument);
        const uint64_t texels = uint64_t(extent.width) * extent.height;
        if (!texels || texels > SIZE_MAX / 8 || rgbaFloats.size != texels * 4U) {
            return std::unexpected(Error::InvalidArgument);
        }
        std::vector<uint16_t> halfs(rgbaFloats.size);
        for (size_t i = 0; i < rgbaFloats.size; ++i) {
            halfs[i] = Math::FloatToHalf(rgbaFloats.data[i]);
        }
        return halfs;
    }

    Result<TextureID> CreateHDRTexture(
        Extent2D extent, Span<const float> rgbaFloats, bool generateMips) noexcept override {
        auto halfs = ConvertRgba32fToHalf(extent, rgbaFloats);
        if (!halfs.has_value()) return halfs.error();
        auto hdrRes = Device().CreateTextureHDR(
            std::string_view {}, std::as_bytes(std::span<const uint16_t>(*halfs)), extent, generateMips);
        if (!hdrRes) return hdrRes.error();
        return *hdrRes;
    }

    Result<TextureID> CreateNamedHDRTexture(
        StringView name, Extent2D extent, Span<const float> rgbaFloats, bool generateMips) noexcept override {
        if (!Valid(name)) return Error::NullArgument;
        auto halfs = ConvertRgba32fToHalf(extent, rgbaFloats);
        if (!halfs.has_value()) return halfs.error();
        auto hdrRes = Device().CreateTextureHDR(
            SafeView(name), std::as_bytes(std::span<const uint16_t>(*halfs)), extent, generateMips);
        if (!hdrRes) return hdrRes.error();
        return *hdrRes;
    }

    Result<TextureID> CreateHDRTexture16F(
        Extent2D extent, Span<const uint16_t> rgba16f, bool generateMips) noexcept override {
        if (!Valid(rgba16f)) return Error::NullArgument;
        const uint64_t texels = uint64_t(extent.width) * extent.height;
        if (!texels || rgba16f.size != texels * 4U) {
            return Error::InvalidArgument;
        }
        auto hdrRes = Device().CreateTextureHDR(
            std::string_view {}, std::as_bytes(std::span<const uint16_t>(rgba16f.data, rgba16f.size)), extent, generateMips);
        if (!hdrRes) return hdrRes.error();
        return *hdrRes;
    }

    Result<TextureID> CreateNamedHDRTexture16F(
        StringView name, Extent2D extent, Span<const uint16_t> rgba16f, bool generateMips) noexcept override {
        if (!Valid(name) || !Valid(rgba16f)) return Error::NullArgument;
        const uint64_t texels = uint64_t(extent.width) * extent.height;
        if (!texels || rgba16f.size != texels * 4U) {
            return Error::InvalidArgument;
        }
        auto hdrRes = Device().CreateTextureHDR(
            SafeView(name), std::as_bytes(std::span<const uint16_t>(rgba16f.data, rgba16f.size)), extent, generateMips);
        if (!hdrRes) return hdrRes.error();
        return *hdrRes;
    }

    void UnloadTexture(TextureID handle) noexcept override {
        Device().UnloadTexture(handle);
    }

    [[nodiscard]] static auto ApplyMaterialConfigSlice(MaterialBuildDesc& out, const MaterialConfig& node) noexcept -> Result<void> {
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
        return {};
    }

    static auto AssembleMaterialBuildDesc(const ChainInNode* descChain) noexcept -> Result<MaterialBuildDesc> {
        if (descChain == nullptr) return Error::NullArgument;

        MaterialBuildDesc desc {};
        bool              sawSlice = false;

        const Result<void> chainRes = DispatchInChain<
            MaterialConfig,
            MaterialClearcoatDesc,
            MaterialTransmissionDesc,
            MaterialIridescenceDesc,
            MaterialSheenDesc,
            MaterialAnisotropyDesc,
            MaterialSpecularDesc,
            MaterialBakedLightingDesc,
            MaterialEnvironmentReflectionDesc,
            MaterialSamplerOverrides,
            MaterialTransformOverrides>(
            descChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                sawSlice = true;
                if constexpr (std::is_same_v<NodeT, MaterialConfig>) {
                    return ApplyMaterialConfigSlice(desc, node);
                } else if constexpr (std::is_same_v<NodeT, MaterialClearcoatDesc>) {
                    desc.clearcoatMap             = node.clearcoatMap;
                    desc.clearcoatRoughnessMap    = node.clearcoatRoughnessMap;
                    desc.clearcoatNormalMap       = node.clearcoatNormalMap;
                    desc.clearcoatFactor          = node.clearcoatFactor;
                    desc.clearcoatRoughnessFactor = node.clearcoatRoughnessFactor;
                    desc.clearcoatNormalScale     = node.clearcoatNormalScale;
                } else if constexpr (std::is_same_v<NodeT, MaterialTransmissionDesc>) {
                    desc.transmissionMap    = node.transmissionMap;
                    desc.volumeThicknessMap = node.volumeThicknessMap;
                    desc.transmissionFactor = node.transmissionFactor;
                    desc.volumeThicknessM   = node.volumeThicknessM;
                    desc.ior                = node.ior;
                } else if constexpr (std::is_same_v<NodeT, MaterialIridescenceDesc>) {
                    desc.iridescenceMap     = node.iridescenceMap;
                    desc.filmThicknessMap   = node.filmThicknessMap;
                    desc.iridescenceFactor  = node.iridescenceFactor;
                    desc.filmThicknessNm    = node.filmThicknessNm;
                    desc.filmThicknessMinNm = node.filmThicknessMinNm;
                } else if constexpr (std::is_same_v<NodeT, MaterialSheenDesc>) {
                    desc.sheenColorMap        = node.sheenColorMap;
                    desc.sheenRoughnessMap    = node.sheenRoughnessMap;
                    desc.sheenColorFactor     = node.sheenColorFactor;
                    desc.sheenRoughnessFactor = node.sheenRoughnessFactor;
                } else if constexpr (std::is_same_v<NodeT, MaterialAnisotropyDesc>) {
                    desc.anisotropyMap      = node.anisotropyMap;
                    desc.anisotropyStrength = node.anisotropyStrength;
                    desc.anisotropyRotation = node.anisotropyRotation;
                } else if constexpr (std::is_same_v<NodeT, MaterialSpecularDesc>) {
                    desc.specularMap         = node.specularMap;
                    desc.specularColorFactor = node.specularColorFactor;
                    desc.specularFactor      = node.specularFactor;
                    desc.specularTexMode     = node.specularTexMode;
                    desc.specularEnabled     = node.specularEnabled;
                } else if constexpr (std::is_same_v<NodeT, MaterialBakedLightingDesc>) {
                    desc.bakedIrradianceMap   = node.bakedIrradianceMap;
                    desc.bakedIrradianceScale = node.bakedIrradianceScale;
                } else if constexpr (std::is_same_v<NodeT, MaterialEnvironmentReflectionDesc>) {
                    desc.environmentReflectionFactor    = node.environmentReflectionFactor;
                    desc.environmentReflectionEnabled   = node.environmentReflectionEnabled;
                    desc.environmentReflectionAlphaMask = node.environmentReflectionAlphaMask;
                } else if constexpr (std::is_same_v<NodeT, MaterialSamplerOverrides>) {
                    if (!Valid(node.samplers)) return Error::NullArgument;
                    for (const auto& entry: std::span<const MaterialSlotSampler>(node.samplers.data, node.samplers.size)) {
                        const auto idx = static_cast<size_t>(entry.slot);
                        if (idx >= kMaterialTextureSlotCount) return Error::InvalidArgument;
                        desc.textureSamplers[idx] = entry.address;
                    }
                } else if constexpr (std::is_same_v<NodeT, MaterialTransformOverrides>) {
                    if (!Valid(node.transforms)) return Error::NullArgument;
                    for (const auto& entry: std::span<const MaterialSlotTransform>(node.transforms.data, node.transforms.size)) {
                        const auto idx = static_cast<size_t>(entry.slot);
                        if (idx >= kMaterialTextureSlotCount) return Error::InvalidArgument;
                        desc.textureTransforms[idx] = entry.transform;
                    }
                }
                return {};
            });
        if (!chainRes.HasValue()) return chainRes.error;
        if (!sawSlice) return Error::InvalidArgument;
        return desc;
    }

    Result<MaterialID> CreateMaterial(const ChainInNode* descChain) noexcept override {
        const auto desc = AssembleMaterialBuildDesc(descChain);
        if (!desc.HasValue()) return desc.error;

        auto matRes = Device().CreateMaterial(desc.value);
        if (!matRes) return matRes.error();

        if (m_nextCreatedMaterialId == 0) m_nextCreatedMaterialId = 1;
        const MaterialID id {0xF000'0000'0000'0000ULL | m_nextCreatedMaterialId++};
        Device().RegisterGPUMaterial(id, *matRes);
        return id;
    }

    Result<void> RegisterMaterial(MaterialID id, const ChainInNode* descChain) noexcept override {
        if (!id) return Error::InvalidArgument;
        const auto desc = AssembleMaterialBuildDesc(descChain);
        if (!desc.HasValue()) return desc.error;

        auto matRes = Device().CreateMaterial(desc.value);
        if (!matRes) return matRes.error();

        Device().RegisterGPUMaterial(id, *matRes);
        return {};
    }

    Result<MaterialConfig> GetMaterial(MaterialID id) const noexcept override {
        const std::optional<ZHLN::Material> found = Device().GetGPUMaterial(id);
        if (!found.has_value()) return Error::AssetNotCached;
        return MaterialToConfig(*found);
    }

    Result<IMaterialView*> InspectMaterialRaw(MaterialID id) const noexcept override {
        const std::optional<ZHLN::Material> found = Device().GetGPUMaterial(id);
        if (!found.has_value()) return Error::AssetNotCached;
        auto* view = new (std::nothrow) MaterialViewCOM(*found);
        if (view == nullptr)
            return Error::AllocationFailed;
        return static_cast<IMaterialView*>(view);
    }

    void UnregisterMaterial(MaterialID id) noexcept override {
        Device().UnregisterGPUMaterial(id);
    }

    Result<MeshID> CreateMesh(const ChainInNode* buildChain, bool buildBLAS) noexcept override {
        if (buildChain == nullptr) return Error::NullArgument;

        std::optional<MeshStreamsDesc>  rawStreams;
        std::optional<BoxMeshDesc>      boxDesc;
        std::optional<PlaneMeshDesc>    planeDesc;
        std::optional<SphereMeshDesc>   sphereDesc;
        std::optional<CylinderMeshDesc> cylinderDesc;
        std::optional<ConeMeshDesc>     coneDesc;
        uint32_t                        geometryNodeCount = 0;

        const Result<void> chainRes =
            DispatchInChain<MeshStreamsDesc, BoxMeshDesc, PlaneMeshDesc, SphereMeshDesc, CylinderMeshDesc, ConeMeshDesc>(
                buildChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                    ++geometryNodeCount;
                    if constexpr (std::is_same_v<NodeT, MeshStreamsDesc>) {
                        rawStreams = node;
                    } else if constexpr (std::is_same_v<NodeT, BoxMeshDesc>) {
                        boxDesc = node;
                    } else if constexpr (std::is_same_v<NodeT, PlaneMeshDesc>) {
                        planeDesc = node;
                    } else if constexpr (std::is_same_v<NodeT, SphereMeshDesc>) {
                        sphereDesc = node;
                    } else if constexpr (std::is_same_v<NodeT, CylinderMeshDesc>) {
                        cylinderDesc = node;
                    } else if constexpr (std::is_same_v<NodeT, ConeMeshDesc>) {
                        coneDesc = node;
                    }
                    return {};
                });
        if (!chainRes.HasValue()) return chainRes.error;
        if (geometryNodeCount != 1U) return Error::InvalidArgument;

        RenderContext& gfx = Device();
        ZHLN::Mesh     createdMesh {};

        if (rawStreams.has_value()) {
            const MeshStreamsDesc& s = *rawStreams;
            if (s.positions.data == nullptr || s.positions.size == 0) return Error::InvalidArgument;
            if (!Valid(s.indices)) return Error::NullArgument;
            if (s.indexSize != 0U && s.indexSize != 2U && s.indexSize != 4U) return Error::InvalidArgument;
            if (s.indexSize == 0U && s.indices.size != 0U) return Error::InvalidArgument;
            if (s.indexSize != 0U && (s.indices.data == nullptr || s.indices.size == 0U || (s.indices.size % s.indexSize) != 0U)) {
                return Error::InvalidArgument;
            }

            const size_t vertexCount = s.positions.size;
            if ((s.tangentFrames.size > 0 && s.tangentFrames.size != vertexCount) ||
                (s.surfaces.size > 0 && s.surfaces.size != vertexCount) ||
                (s.skin.size > 0 && s.skin.size != vertexCount)) {
                return Error::InvalidArgument;
            }

            const std::span<const VertexPosition> posSpan(s.positions);
            createdMesh.posBuffer   = gfx.CreateBuffer<BufferUsage::Vertex>(posSpan);
            createdMesh.vertexCount = static_cast<uint32_t>(vertexCount);

            if (s.tangentFrames.data != nullptr && s.tangentFrames.size > 0) {
                createdMesh.tangentFrameBuffer =
                    gfx.CreateBuffer<BufferUsage::Vertex>(std::span<const VertexTangentFrame>(s.tangentFrames));
            } else {
                const Packed1010102             defNormal  = Math::PackNormal(0.0F, 1.0F, 0.0F);
                const Packed1010102             defTangent = Math::PackNormal(1.0F, 0.0F, 0.0F, 1.0F);
                std::vector<VertexTangentFrame> fallbackFrames(
                    vertexCount, VertexTangentFrame {.normal = defNormal, .tangent = defTangent});
                createdMesh.tangentFrameBuffer = gfx.CreateBuffer<BufferUsage::Vertex>(std::span {fallbackFrames});
            }

            if (s.surfaces.data != nullptr && s.surfaces.size > 0) {
                createdMesh.surfaceBuffer =
                    gfx.CreateBuffer<BufferUsage::Vertex>(std::span<const VertexSurface>(s.surfaces));
            } else {
                const PackedHalf2          defUV    = Math::PackUV(0.0F, 0.0F);
                const PackedRGBA8          defColor = Math::PackColor(1.0F, 1.0F, 1.0F, 1.0F);
                std::vector<VertexSurface> fallbackSurfaces(
                    vertexCount, VertexSurface {.uv = defUV, .color = defColor, .uv1 = defUV});
                createdMesh.surfaceBuffer = gfx.CreateBuffer<BufferUsage::Vertex>(std::span {fallbackSurfaces});
            }

            if (s.skin.data != nullptr && s.skin.size > 0) {
                createdMesh.skinBuffer = gfx.CreateBuffer<BufferUsage::Vertex>(std::span<const VertexSkin>(s.skin));
            }

            if (s.indexSize != 0U) {
                const size_t              indexCount = s.indices.size / s.indexSize;
                std::vector<uint32_t>     widenedIndices(indexCount);
                if (s.indexSize == 4U) {
                    std::memcpy(widenedIndices.data(), s.indices.data, s.indices.size);
                } else {
                    for (size_t i = 0; i < indexCount; ++i) {
                        uint16_t idx16 = 0;
                        std::memcpy(&idx16, s.indices.data + i * sizeof(uint16_t), sizeof(uint16_t));
                        widenedIndices[i] = idx16;
                    }
                }
                const std::span<const uint32_t> idxSpan {widenedIndices};
                createdMesh.indexBuffer         = gfx.CreateBuffer<BufferUsage::Index>(idxSpan);
                createdMesh.indexCount          = static_cast<uint32_t>(idxSpan.size());
                const MeshletStreams ml         = gfx.UploadMeshlets(BuildMeshlets(idxSpan, posSpan));
                createdMesh.meshletBuffer       = ml.meshlets;
                createdMesh.meshletVertexBuffer = ml.vertices;
                createdMesh.meshletTriBuffer    = ml.triangles;
                createdMesh.meshletCount        = ml.count;
            } else {
                const MeshletStreams ml         = gfx.UploadMeshlets(BuildMeshlets(posSpan));
                createdMesh.meshletBuffer       = ml.meshlets;
                createdMesh.meshletVertexBuffer = ml.vertices;
                createdMesh.meshletTriBuffer    = ml.triangles;
                createdMesh.meshletCount        = ml.count;
            }

            if (buildBLAS) {
                auto blasRes = gfx.BuildMeshBLAS(createdMesh);
                if (!blasRes && !(blasRes.error() == RenderFeatureError::FeatureNotSupported)) {
                    gfx.DestroyMesh(createdMesh);
                    return blasRes.error();
                }
            }
        } else if (boxDesc.has_value()) {
            const FVec4 color = boxDesc->color.ValueOr(FVec4 {0.8f, 0.4f, 0.2f, 1.0f});
            auto        built = PrefabFactory::BuildBoxMesh(gfx, boxDesc->halfExtents, color, buildBLAS);
            if (!built) [[unlikely]] {
                return built.error();
            }
            createdMesh = std::move(*built);
        } else if (planeDesc.has_value()) {
            const FVec4 color = planeDesc->color.ValueOr(FVec4 {0.6f, 0.6f, 0.6f, 1.0f});
            auto        built = PrefabFactory::BuildPlaneMesh(gfx, planeDesc->extent, color, buildBLAS);
            if (!built) [[unlikely]] {
                return built.error();
            }
            createdMesh = std::move(*built);
        } else if (sphereDesc.has_value()) {
            const FVec4 color = sphereDesc->color.ValueOr(FVec4 {0.8f, 0.4f, 0.2f, 1.0f});
            auto        built = PrefabFactory::BuildSphereMesh(gfx, sphereDesc->radius, color, buildBLAS);
            if (!built) [[unlikely]] {
                return built.error();
            }
            createdMesh = std::move(*built);
        } else if (cylinderDesc.has_value()) {
            const FVec4 color = cylinderDesc->color.ValueOr(FVec4 {0.8f, 0.4f, 0.2f, 1.0f});
            auto        built = PrefabFactory::BuildCylinderMesh(gfx, cylinderDesc->radius, cylinderDesc->height, color, buildBLAS);
            if (!built) [[unlikely]] {
                return built.error();
            }
            createdMesh = std::move(*built);
        } else if (coneDesc.has_value()) {
            const FVec4 color = coneDesc->color.ValueOr(FVec4 {0.8f, 0.4f, 0.2f, 1.0f});
            auto        built = PrefabFactory::BuildConeMesh(gfx, coneDesc->radius, coneDesc->height, color, buildBLAS);
            if (!built) [[unlikely]] {
                return built.error();
            }
            createdMesh = std::move(*built);
        }

        return gfx.CreateMeshID(createdMesh);
    }

    Result<MeshID> CreateTetrahedronMesh(bool buildBLAS) noexcept override {
        RenderContext& gfx   = Device();
        auto           built = PrefabFactory::BuildTetrahedronMesh(gfx, buildBLAS);
        if (!built) [[unlikely]] {
            return built.error();
        }
        return gfx.CreateMeshID(*built);
    }

    void DestroyMesh(MeshID id) noexcept override {
        Device().DestroyMeshID(id);
    }

    Result<void> RegisterMesh(AssetID id, MeshID mesh) noexcept override {
        if (id == AssetID {} || mesh == MeshID {}) return Error::InvalidArgument;
        if (!Device().RegisterGPUMeshID(id, mesh)) return Error::AssetNotCached;
        return {};
    }

    Option<MeshID> GetMesh(AssetID id) const noexcept override {
        const std::optional<MeshID> found = Device().GetGPUMeshID(id);
        if (!found.has_value()) return std::nullopt;
        return *found;
    }

    void UnregisterMesh(AssetID id) noexcept override {
        Device().UnregisterGPUMesh(id);
    }

    Result<void> BuildMeshBLAS(MeshID id) noexcept override {
        if (id == MeshID {}) return Error::InvalidArgument;
        auto blasRes = Device().BuildMeshBLAS(id);
        if (!blasRes) return blasRes.error();
        return {};
    }

    void SetMeshVertexCount(MeshID id, uint32_t vertexCount) noexcept override {
        Device().SetMeshVertexCount(id, vertexCount);
    }

    // -------------------------------------------------------------- IEntities
    [[nodiscard]] Entity CreateEntity() noexcept override {
        return m_engine->Registry().Create();
    }

    void Despawn(Entity entity) noexcept override {
        DespawnEntity(*m_engine, entity);
    }

    [[nodiscard]] bool IsAlive(Entity entity) const noexcept override {
        return m_engine->Registry().IsAlive(entity);
    }

    [[nodiscard]] bool IsEngineComponent(StringView typeName) const noexcept override {
        return m_engine->Registry().IsPublishedComponent(SafeView(typeName));
    }

    [[nodiscard]] void* AttachRaw(Entity entity, StringView typeName, uint32_t size, uint32_t alignment,
                                  uint64_t layoutHash) noexcept override {
        return m_engine->Registry().AttachRaw(entity, SafeView(typeName), size, alignment, layoutHash);
    }

    bool DetachRaw(Entity entity, StringView typeName) noexcept override {
        return m_engine->Registry().DetachRaw(entity, SafeView(typeName));
    }

    [[nodiscard]] void* GetRaw(Entity entity, StringView typeName) const noexcept override {
        return m_engine->Registry().GetRaw(entity, SafeView(typeName));
    }

    [[nodiscard]] IArrayView<Entity>* EntitiesWithRaw(StringView typeName) const noexcept override {
        const std::span<const Entity> matching = m_engine->Registry().EntitiesWithRaw(SafeView(typeName));
        return MakeArrayViewCopy<Entity>(matching);
    }

    // ------------------------------------------------------------ ISimulation
    [[nodiscard]] Physics::RaycastResult Raycast(DVec3 origin, FVec3 direction, float maxDistance,
                                                 Physics::BodyID ignore) const noexcept override {
        return Sim().Raycast(origin, direction, maxDistance, ignore);
    }

    [[nodiscard]] Result<Physics::ShapeCastResult> ShapecastRaw(
        const ChainInNode* shapeChain, DVec3 position, Quat rotation, FVec3 direction, float maxDistance,
        Physics::BodyID ignore
    ) const noexcept override {
        const auto parsed = ParseConvexShapeChain(shapeChain);
        if (!parsed.HasValue()) return parsed.error;
        if (!(maxDistance > 0.0F) || !std::isfinite(maxDistance)) return Error::InvalidArgument;
        return Sim().ShapecastVariant(parsed.value, position, rotation, direction, maxDistance, ignore);
    }

    // The facade's std::vector is built and destroyed entirely inside this
    // library; what crosses is scalars into the caller's own storage.
    [[nodiscard]] IArrayView<Physics::BodyID>* BodiesInSphereRaw(DVec3 center, float radius) const noexcept override {
        return MakeArrayView<Physics::BodyID>(Sim().OverlapSphere(center, radius));
    }

    [[nodiscard]] Result<IArrayView<Physics::BodyID>*> OverlapRaw(
        const ChainInNode* shapeChain, DVec3 position, Quat rotation
    ) const noexcept override {
        const auto parsed = ParseConvexShapeChain(shapeChain);
        if (!parsed.HasValue()) return parsed.error;
        return MakeArrayView<Physics::BodyID>(Sim().OverlapVariant(parsed.value, position, rotation));
    }

    [[nodiscard]] Option<DVec3> BodyPosition(Physics::BodyID body) const noexcept override {
        const std::optional<DVec3> found = Sim().BodyPosition(body);
        if (!found.has_value()) return std::nullopt;
        return *found;
    }

    [[nodiscard]] Option<Physics::BodyStateSnapshot> BodyState(Physics::BodyID body) const noexcept override {
        const std::optional<Physics::BodyStateSnapshot> found = Sim().BodyState(body);
        if (!found.has_value()) return std::nullopt;
        return *found;
    }

    [[nodiscard]] Option<FVec3> BodyLinearVelocity(Physics::BodyID body) const noexcept override {
        const std::optional<FVec3> found = Sim().BodyLinearVelocity(body);
        if (!found.has_value()) return std::nullopt;
        return *found;
    }

    [[nodiscard]] float CharacterGroundOffset(Physics::CharacterID body) const noexcept override {
        return Sim().GetCharacterGroundOffset(body);
    }

    [[nodiscard]] FVec3 CharacterVelocity(Physics::CharacterID body) const noexcept override {
        return Sim().CharacterVelocity(body);
    }

    [[nodiscard]] bool IsCharacterOnGround(Physics::CharacterID body) const noexcept override {
        return Sim().IsCharacterOnGround(body);
    }

    [[nodiscard]] bool IsBodyDynamic(Physics::BodyID body) const noexcept override {
        return Sim().IsBodyDynamic(body);
    }

    [[nodiscard]] Option<Physics::DynamicBodyID> AsDynamic(Physics::BodyID body) const noexcept override {
        const std::optional<Physics::DynamicBodyID> found = Sim().AsDynamic(body);
        if (!found.has_value()) return std::nullopt;
        return *found;
    }

    [[nodiscard]] Option<Physics::KinematicBodyID> AsKinematic(Physics::BodyID body) const noexcept override {
        const std::optional<Physics::KinematicBodyID> found = Sim().AsKinematic(body);
        if (!found.has_value()) return std::nullopt;
        return *found;
    }

    [[nodiscard]] Option<Physics::CharacterID> AsCharacter(Physics::BodyID body) const noexcept override {
        const std::optional<Physics::CharacterID> found = Sim().AsCharacter(body);
        if (!found.has_value()) return std::nullopt;
        return *found;
    }

    void AddImpulse(Physics::DynamicBodyID body, FVec3 impulse) noexcept override {
        Sim().AddImpulse(body, impulse);
    }

    void SetVelocity(Physics::DynamicBodyID body, FVec3 velocity) noexcept override {
        Sim().SetVelocity(body, velocity);
    }

    void SetVelocity(Physics::CharacterID body, FVec3 velocity) noexcept override {
        Sim().SetVelocity(body, velocity);
    }

    void SetPose(Physics::KinematicBodyID body, DVec3 position, Quat rotation) noexcept override {
        Sim().SetPose(body, position, rotation);
    }

    void SetPose(Physics::CharacterID body, DVec3 position) noexcept override {
        Sim().SetPose(body, position);
    }

    Result<Physics::ConstraintID> CreateConstraintRaw(
        Physics::BodyID body1, Physics::BodyID body2, const ChainInNode* constraintChain
    ) noexcept override {
        const auto parsed = ParseConstraintChain(constraintChain);
        if (!parsed.HasValue()) return parsed.error;
        if (body1 == Physics::BodyID {} || body2 == Physics::BodyID {} || body1 == body2) {
            return Error::InvalidArgument;
        }
        const auto created = Sim().CreateConstraintVariant(body1, body2, parsed.value);
        if (created == Physics::ConstraintID {}) return Error::InvalidArgument;
        return created;
    }

    void SetTargetAngle(Physics::HingeConstraintID constraint, RadF angle) noexcept override {
        Sim().SetTargetAngle(constraint, angle);
    }

    void SetTargetPosition(Physics::SliderConstraintID constraint, float position) noexcept override {
        Sim().SetTargetPosition(constraint, position);
    }

    void SetCollisionFilter(Physics::BodyID body, Physics::CollisionFilter filter) noexcept override {
        Sim().SetCollisionFilter(body, filter);
    }

    Physics::PhysicsMaterialID RegisterMaterial(Physics::SurfaceMaterial material) noexcept override {
        return Sim().RegisterMaterial(material);
    }

    void DestroyBody(Physics::BodyID body) noexcept override {
        Sim().DestroyBody(body);
    }

    void DestroyBodies(Span<const Physics::BodyID> bodies) noexcept override {
        Sim().DestroyBodies(std::span<const Physics::BodyID>(bodies));
    }

    void QueueKinematicPose(uint32_t jointOffset, Span<const Mat4x4> modelJoints) noexcept override {
        if (modelJoints.data == nullptr || modelJoints.size == 0) return;
        m_engine->PushKinematicPose(jointOffset, std::span<const Mat4x4> {modelJoints.data, modelJoints.size});
    }

    void DestroyRagdolls(Span<const Physics::RagdollID> ragdolls) noexcept override {
        Sim().DestroyRagdolls(std::span<const Physics::RagdollID>(ragdolls));
    }

    void ClearMeshShapeCache() noexcept override {
        Sim().ClearMeshShapeCache();
    }

    void Step(float deltaTime) noexcept override {
        Sim().ClearContactEvents();
        Sim().Step(deltaTime);
    }

    Result<Physics::StaticBodyID> CreateStaticBodyRaw(const ChainInNode* shapeChain) noexcept override {
        if (shapeChain == nullptr) return Error::NullArgument;

        Physics::Pose                        pose {};
        Physics::BodyModifiers               mods {};
        uint32_t                             shapeNodeCount = 0;
        std::optional<Physics::ShapeVariant> builtShape;

        const Result<void> chainRes =
            DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Plane,
                            Physics::TriangleMesh, Physics::MeshAsset, Physics::HeightField, Physics::Compound,
                            Physics::Pose, Physics::SurfaceMaterial, Physics::PhysicsMaterialID,
                            Physics::CollisionFilter, Physics::MovingBroadphase, Physics::Sensor>(
                shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                    if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                        pose = node;
                    } else if constexpr (std::is_same_v<NodeT, Physics::SurfaceMaterial>) {
                        if (mods.hasMaterialID) return Error::DuplicateExtension;
                        mods.surface    = node;
                        mods.hasSurface = true;
                    } else if constexpr (std::is_same_v<NodeT, Physics::PhysicsMaterialID>) {
                        if (mods.hasSurface) return Error::DuplicateExtension;
                        mods.materialID    = node;
                        mods.hasMaterialID = true;
                    } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                        mods.filter = node;
                    } else if constexpr (std::is_same_v<NodeT, Physics::MovingBroadphase>) {
                        mods.movingBroadphase = true;
                    } else if constexpr (std::is_same_v<NodeT, Physics::Sensor>) {
                        mods.isSensor           = true;
                        mods.detectStaticBodies = node.detectStaticBodies;
                    } else {
                        ++shapeNodeCount;
                        return ParseShapeNode(node, builtShape);
                    }
                    return {};
                });
        if (!chainRes.HasValue()) return chainRes.error;
        if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;
        if (auto* asset = std::get_if<Physics::MeshAsset>(&*builtShape); asset != nullptr &&
            !Library().FindCollisionMesh(asset->id)) {
            // Fail early with a precise error instead of a Null body at
            // resolve time; the resolve path looks the snapshot up again
            // through the bound resolver, exactly as before.
            return Error::AssetNotCached;
        }

        return std::visit(
            [&]<typename S>(const S& shape) -> Result<Physics::StaticBodyID> {
                if constexpr (Physics::StaticShape<S>) {
                    if constexpr (std::is_same_v<S, Physics::Compound>) {
                        if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                      Physics::Cylinder, Physics::Plane, Physics::TriangleMesh,
                                                      Physics::MeshAsset, Physics::Compound>(shape)) {
                            return Error::InvalidArgument;
                        }
                        const auto assetCheck = VerifyCompoundAssets(shape, Library());
                        if (!assetCheck.HasValue()) return assetCheck.error;
                    }
                    const auto created = Sim().CreateStaticBody(shape, pose, mods);
                    if (created == Physics::StaticBodyID {}) return Error::InvalidArgument;
                    return created;
                } else {
                    return Error::InvalidArgument;
                }
            },
            *builtShape
        );
    }

    Result<Physics::KinematicBodyID> CreateKinematicBodyRaw(const ChainInNode* shapeChain) noexcept override {
        if (shapeChain == nullptr) return Error::NullArgument;

        Physics::Pose                        pose {};
        Physics::BodyModifiers               mods {};
        uint32_t                             shapeNodeCount = 0;
        std::optional<Physics::ShapeVariant> builtShape;

        const Result<void> chainRes =
            DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Compound,
                            Physics::Pose, Physics::SurfaceMaterial, Physics::PhysicsMaterialID,
                            Physics::CollisionFilter, Physics::Sensor>(
                shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                    if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                        pose = node;
                    } else if constexpr (std::is_same_v<NodeT, Physics::SurfaceMaterial>) {
                        if (mods.hasMaterialID) return Error::DuplicateExtension;
                        mods.surface    = node;
                        mods.hasSurface = true;
                    } else if constexpr (std::is_same_v<NodeT, Physics::PhysicsMaterialID>) {
                        if (mods.hasSurface) return Error::DuplicateExtension;
                        mods.materialID    = node;
                        mods.hasMaterialID = true;
                    } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                        mods.filter = node;
                    } else if constexpr (std::is_same_v<NodeT, Physics::Sensor>) {
                        mods.isSensor           = true;
                        mods.detectStaticBodies = node.detectStaticBodies;
                    } else {
                        ++shapeNodeCount;
                        return ParseShapeNode(node, builtShape);
                    }
                    return {};
                });
        if (!chainRes.HasValue()) return chainRes.error;
        if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;

        return std::visit(
            [&]<typename S>(const S& shape) -> Result<Physics::KinematicBodyID> {
                if constexpr (Physics::DynamicShape<S>) {
                    if constexpr (std::is_same_v<S, Physics::Compound>) {
                        if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                      Physics::Cylinder, Physics::Compound>(shape)) {
                            return Error::InvalidArgument;
                        }
                    }
                    const auto created = Sim().CreateKinematicBody(shape, pose, mods);
                    if (created == Physics::KinematicBodyID {}) return Error::InvalidArgument;
                    return created;
                } else {
                    return Error::InvalidArgument;
                }
            },
            *builtShape
        );
    }

    Result<Physics::DynamicBodyID> CreateDynamicBodyRaw(const ChainInNode* shapeChain) noexcept override {
        if (shapeChain == nullptr) return Error::NullArgument;

        Physics::Pose                        pose {};
        Physics::DynamicMotion               motion {};
        Physics::BodyModifiers               mods {};
        uint32_t                             shapeNodeCount = 0;
        std::optional<Physics::ShapeVariant> builtShape;

        const Result<void> chainRes =
            DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Compound,
                            Physics::Pose, Physics::DynamicMotion, Physics::SurfaceMaterial, Physics::PhysicsMaterialID,
                            Physics::CollisionFilter, Physics::Sensor>(
                shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                    if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                        pose = node;
                    } else if constexpr (std::is_same_v<NodeT, Physics::DynamicMotion>) {
                        motion = node;
                    } else if constexpr (std::is_same_v<NodeT, Physics::SurfaceMaterial>) {
                        if (mods.hasMaterialID) return Error::DuplicateExtension;
                        mods.surface    = node;
                        mods.hasSurface = true;
                    } else if constexpr (std::is_same_v<NodeT, Physics::PhysicsMaterialID>) {
                        if (mods.hasSurface) return Error::DuplicateExtension;
                        mods.materialID    = node;
                        mods.hasMaterialID = true;
                    } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                        mods.filter = node;
                    } else if constexpr (std::is_same_v<NodeT, Physics::Sensor>) {
                        mods.isSensor           = true;
                        mods.detectStaticBodies = node.detectStaticBodies;
                    } else {
                        ++shapeNodeCount;
                        return ParseShapeNode(node, builtShape);
                    }
                    return {};
                });
        if (!chainRes.HasValue()) return chainRes.error;
        if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;

        return std::visit(
            [&]<typename S>(const S& shape) -> Result<Physics::DynamicBodyID> {
                if constexpr (Physics::DynamicShape<S>) {
                    if constexpr (std::is_same_v<S, Physics::Compound>) {
                        if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                      Physics::Cylinder, Physics::Compound>(shape)) {
                            return Error::InvalidArgument;
                        }
                    }
                    const auto created = Sim().CreateDynamicBody(shape, pose, motion, mods);
                    if (created == Physics::DynamicBodyID {}) return Error::InvalidArgument;
                    return created;
                } else {
                    return Error::InvalidArgument;
                }
            },
            *builtShape
        );
    }

    Result<Physics::CharacterID> CreateCharacterRaw(const ChainInNode* shapeChain) noexcept override {
        if (shapeChain == nullptr) {
            // Historical default: capsule hull at the origin.
            const auto created = Sim().CreateCharacter(
                Physics::Capsule {.halfHeight = 0.5F, .radius = 0.3F}, Physics::CharacterBody {}, Physics::BodyModifiers {});
            if (created == Physics::CharacterID {}) return Error::InvalidArgument;
            return created;
        }

        Physics::CharacterBody               role {};
        Physics::BodyModifiers               mods {};
        bool                                 sawPose = false;
        bool                                 sawRole = false;
        uint32_t                             shapeNodeCount = 0;
        std::optional<Physics::ShapeVariant> builtShape;

        const Result<void> chainRes =
            DispatchInChain<Physics::Box, Physics::Sphere, Physics::Capsule, Physics::Cylinder, Physics::Compound,
                            Physics::Pose, Physics::CharacterBody, Physics::CollisionFilter>(
                shapeChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                    if constexpr (std::is_same_v<NodeT, Physics::Pose>) {
                        if (sawRole) return Error::DuplicateExtension;
                        sawPose       = true;
                        role.position = node.position;
                    } else if constexpr (std::is_same_v<NodeT, Physics::CharacterBody>) {
                        if (sawPose) return Error::DuplicateExtension;
                        sawRole = true;
                        role    = node;
                    } else if constexpr (std::is_same_v<NodeT, Physics::CollisionFilter>) {
                        mods.filter = node;
                    } else {
                        ++shapeNodeCount;
                        return ParseShapeNode(node, builtShape);
                    }
                    return {};
                });
        if (!chainRes.HasValue()) return chainRes.error;
        if (shapeNodeCount != 1U || !builtShape.has_value()) return Error::InvalidArgument;

        return std::visit(
            [&]<typename S>(const S& shape) -> Result<Physics::CharacterID> {
                if constexpr (Physics::CharacterShape<S>) {
                    if constexpr (std::is_same_v<S, Physics::Compound>) {
                        if (!Physics::ValidateCompound<Physics::Box, Physics::Sphere, Physics::Capsule,
                                                      Physics::Cylinder, Physics::Compound>(shape)) {
                            return Error::InvalidArgument;
                        }
                    }
                    const auto created = Sim().CreateCharacter(shape, role, mods);
                    if (created == Physics::CharacterID {}) return Error::InvalidArgument;
                    return created;
                } else {
                    return Error::InvalidArgument;
                }
            },
            *builtShape
        );
    }

    [[nodiscard]] Physics::DebugDrawData DebugGeometry(bool shapes, bool constraints, bool wireframe) noexcept override {
        return Sim().GetDebugDrawData(shapes, constraints, wireframe);
    }

    [[nodiscard]] bool IsSensor(Physics::BodyID body) const noexcept override {
        return Sim().IsSensor(body);
    }

    [[nodiscard]] Entity EntityForBody(Physics::BodyID body) const noexcept override {
        return SimulationTriggerBridge::ResolveBodyEntity(m_engine->Registry(), body);
    }

    [[nodiscard]] IArrayView<Physics::ContactEvent>* ContactEventsRaw() const noexcept override {
        const uint32_t count = Sim().CopyContactEvents(nullptr, 0U);
        if (count == 0U) return MakeEmptyArrayView<Physics::ContactEvent>();
        std::vector<Physics::ContactEvent> out(count);
        out.resize(Sim().CopyContactEvents(out.data(), count));
        return MakeArrayView<Physics::ContactEvent>(std::move(out));
    }

    [[nodiscard]] IArrayView<TriggerEvent>* TriggerEventsRaw() const noexcept override {
        return SimulationTriggerBridge::CollectSimulationTriggerEvents(Sim(), m_engine->Registry());
    }

    // ------------------------------------------------------------ IAudioDevice
    [[nodiscard]] bool Initialized() const noexcept override {
        return Sound().IsInitialized();
    }

    void PostEvent(const ChainInNode* eventChain) noexcept override {
        if (eventChain == nullptr) return;

        std::optional<AudioEvent> evt;
        const Result<void>        chainRes =
            DispatchInChain<AudioEvent>(eventChain, [&](const AudioEvent& inEvent) -> Result<void> {
                evt = inEvent;
                return {};
            });
        if (!chainRes.HasValue() || !evt.has_value()) return;

        Sound().PostEvent(*evt);
    }

    Result<VoiceID> CreateVoice(Span<const uint8_t> encodedBytes, const ChainInNode* voiceChain) noexcept override {
        VoiceDesc desc {};
        if (voiceChain != nullptr) {
            const Result<void> chainRes =
                DispatchInChain<VoiceDesc>(voiceChain, [&](const VoiceDesc& inDesc) -> Result<void> {
                    desc = inDesc;
                    return {};
                });
            if (!chainRes.HasValue()) return chainRes.error;
        }
        return Sound().CreateVoice(std::span<const uint8_t>(encodedBytes.data, encodedBytes.size), desc);
    }

    void CacheClipRaw(AssetID assetId, Span<const std::byte> encodedBytes, AudioPlaybackMode mode) noexcept override {
        if (encodedBytes.data == nullptr || encodedBytes.size == 0) {
            return;
        }
        Sound().CacheClip(assetId, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(encodedBytes.data), encodedBytes.size), mode);
    }

    void ReleaseClipRaw(AssetID assetId) noexcept override {
        Sound().ReleaseClip(assetId);
    }

    void ClearClips() noexcept override {
        Sound().ClearClips();
    }

    [[nodiscard]] bool HasClip(AssetID assetId) const noexcept override {
        return Sound().HasClip(assetId);
    }

    void PlayVoice(VoiceID voice) noexcept override {
        Sound().PlayVoice(voice);
    }

    void StopVoice(VoiceID voice, float fadeOutSeconds) noexcept override {
        Sound().StopVoice(voice, fadeOutSeconds);
    }

    [[nodiscard]] bool IsVoiceValid(VoiceID voice) const noexcept override {
        return Sound().IsVoiceValid(voice);
    }

    void SetVoiceVolume(VoiceID voice, float volume) noexcept override {
        Sound().SetVoiceVolume(voice, volume);
    }

    void SetVoiceLooping(VoiceID voice, bool looping) noexcept override {
        Sound().SetVoiceLooping(voice, looping);
    }

    void SetVoicePosition(VoiceID voice, FVec3 position) noexcept override {
        Sound().SetVoicePosition(voice, position);
    }

    // ----------------------------------------------------------- IAssetLibrary
    [[nodiscard]] AssetID AssetHash(StringView name) const noexcept override {
        return HashAssetID(std::string_view(name));
    }

    [[nodiscard]] uint64_t PrefabHash(StringView virtualPath) const noexcept override {
        return HashAssetPath(std::string_view(virtualPath));
    }

    [[nodiscard]] bool HasPrefab(uint64_t hash) const noexcept override {
        return Library().BorrowCachedPrefab(hash) != nullptr;
    }

    [[nodiscard]] Option<PrefabInfo> DescribePrefab(uint64_t hash) const noexcept override {
        const ModelPrefab* prefab = Library().BorrowCachedPrefab(hash);
        if (prefab == nullptr) return std::nullopt;

        float maxRadius = 0.0F;
        for (const ModelPart& part : prefab->parts) {
            maxRadius = std::max(maxRadius, part.boundingRadius);
        }
        return PrefabInfo {
            .hash           = hash,
            .partCount      = static_cast<uint32_t>(prefab->parts.size()),
            .nodeCount      = static_cast<uint32_t>(prefab->nodes.size()),
            .skeletonCount  = static_cast<uint32_t>(prefab->skeletons.size()),
            .animationCount = static_cast<uint32_t>(prefab->animations.size()),
            .lightCount     = static_cast<uint32_t>(prefab->lights.size()),
            .boundingRadius = maxRadius,
            .emissiveFactorScale = prefab->emissiveFactorScale,
            .maxTextureDimension = prefab->maxTextureDimension,
            .gpuResourcesReady = prefab->gpuResourcesReady,
            .gpuDeviceGeneration = prefab->gpuDeviceGeneration,
            .gpuRevision = prefab->gpuRevision,
        };
    }

    Result<PrefabBoundsInfo> GetPrefabBounds(uint64_t hash) const noexcept override {
        const auto* prefab = Library().BorrowCachedPrefab(hash);
        if (!prefab)
            return Error::AssetNotCached;
        PrefabBoundsInfo bounds {};
        for (const auto& part: prefab->parts) {
            if (!bounds.hasParts) {
                bounds.min      = part.localMin;
                bounds.max      = part.localMax;
                bounds.hasParts = true;
            } else {
                bounds.min = {std::min(bounds.min.x, part.localMin.x), std::min(bounds.min.y, part.localMin.y), std::min(bounds.min.z, part.localMin.z)};
                bounds.max = {std::max(bounds.max.x, part.localMax.x), std::max(bounds.max.y, part.localMax.y), std::max(bounds.max.z, part.localMax.z)};
            }
        }
        return bounds;
    }

    Option<uint64_t> PrefabRevision(uint64_t hash) const noexcept override {
        const ModelPrefab* prefab = Library().BorrowCachedPrefab(hash);
        if (prefab == nullptr) return std::nullopt;
        return prefab->gpuRevision;
    }

    Result<IPrefabRig*> ReadPrefabRigRaw(uint64_t hash) const noexcept override {
        const ModelPrefab* prefabPtr = Library().BorrowCachedPrefab(hash);
        if (prefabPtr == nullptr) return Error::AssetNotCached;
        const ModelPrefab& prefab = *prefabPtr;

        size_t totalJoints    = 0;
        size_t totalChannels  = 0;
        size_t totalKeyTimes  = 0;
        size_t totalKeyValues = 0;
        for (const auto& skel : prefab.skeletons) totalJoints += skel.joints.size();
        for (const auto& anim : prefab.animations) {
            totalChannels += anim.channels.size();
            for (const auto& ch : anim.channels) {
                totalKeyTimes  += ch.keyTimes.size();
                totalKeyValues += ch.keyValues.size();
            }
        }

        std::vector<PrefabNodeInfo>       nodes(prefab.nodes.size());
        std::vector<PrefabPartBoundsInfo> parts(prefab.parts.size());
        std::vector<PrefabSkeletonInfo>   skeletons(prefab.skeletons.size());
        std::vector<PrefabJointInfo>      joints(totalJoints);
        std::vector<PrefabAnimationInfo>  animations(prefab.animations.size());
        std::vector<PrefabChannelInfo>    channels(totalChannels);
        std::vector<float>                keyTimes(totalKeyTimes);
        std::vector<float>                keyValues(totalKeyValues);

        for (size_t i = 0; i < prefab.nodes.size(); ++i) {
            const auto& n = prefab.nodes[i];
            nodes[i]      = PrefabNodeInfo {
                .name           = String64(std::string_view(n.name)),
                .parentIndex    = n.parentIndex,
                .localTransform = PrefabMatrixToNative(n.localTransform),
                .hasMesh        = n.hasMesh,
            };
        }
        for (size_t i = 0; i < prefab.parts.size(); ++i) {
            const auto& p = prefab.parts[i];
            parts[i]      = PrefabPartBoundsInfo {
                .nodeIndex      = p.nodeIndex,
                .isSkinned      = p.isSkinned,
                .localTransform = PrefabMatrixToNative(p.localTransform),
                .localMin       = p.localMin,
                .localMax       = p.localMax,
            };
        }
        uint32_t jointCursor = 0;
        for (size_t i = 0; i < prefab.skeletons.size(); ++i) {
            const auto&    s     = prefab.skeletons[i];
            const uint32_t first = jointCursor;
            for (const auto& j : s.joints) {
                joints[jointCursor++] = PrefabJointInfo {
                    .name              = String64(std::string_view(j.name)),
                    .parentIndex       = j.parentIndex,
                    .nodeIndex         = j.nodeIndex,
                    .inverseBindMatrix = j.inverseBindMatrix,
                };
            }
            skeletons[i] = PrefabSkeletonInfo {
                .name   = String64(std::string_view(s.name)),
                .joints = {.first = first, .count = static_cast<uint32_t>(s.joints.size())},
            };
        }
        uint32_t chCursor   = 0;
        uint32_t timeCursor = 0;
        uint32_t valCursor  = 0;
        for (size_t i = 0; i < prefab.animations.size(); ++i) {
            const auto&    a       = prefab.animations[i];
            const uint32_t chFirst = chCursor;
            for (const auto& ch : a.channels) {
                const uint32_t tFirst = timeCursor;
                for (float t : ch.keyTimes) keyTimes[timeCursor++] = t;
                const uint32_t vFirst = valCursor;
                for (float v : ch.keyValues) keyValues[valCursor++] = v;
                channels[chCursor++] = PrefabChannelInfo {
                    .targetNodeIndex = ch.targetNodeIndex,
                    .path            = ch.path,
                    .interpolation   = ch.interpolation,
                    .keyTimes        = {.first = tFirst, .count = static_cast<uint32_t>(ch.keyTimes.size())},
                    .keyValues       = {.first = vFirst, .count = static_cast<uint32_t>(ch.keyValues.size())},
                };
            }
            animations[i] = PrefabAnimationInfo {
                .name     = String64(std::string_view(a.name)),
                .duration = a.duration,
                .channels = {.first = chFirst, .count = static_cast<uint32_t>(a.channels.size())},
            };
        }

        auto* rig = new (std::nothrow) PrefabRigCOM(
            prefab.gpuRevision,
            std::string(std::string_view(prefab.virtualPath)),
            std::move(nodes),
            std::move(parts),
            std::move(skeletons),
            std::move(joints),
            std::move(animations),
            std::move(channels),
            std::move(keyTimes),
            std::move(keyValues)
        );
        if (rig == nullptr) return Error::AllocationFailed;
        return static_cast<IPrefabRig*>(rig);
    }

    [[nodiscard]] Result<IArrayView<char>*> PrefabVirtualPathRaw(uint64_t hash) const noexcept override {
        const ModelPrefab* prefab = Library().BorrowCachedPrefab(hash);
        if (prefab == nullptr) return Error::AssetNotCached;
        return MakeCharArrayView(std::string_view(prefab->virtualPath));
    }

    struct SpawnUnpackState {
        bool                          sawMaterialIdSlice     = false;
        bool                          sawMaterialConfigSlice = false;
        std::optional<MaterialConfig> inlineMaterial         = std::nullopt;
    };

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          const Physics::Pose& pose) noexcept -> Result<void> {
        (void)state;
        out.position = pose.position;
        out.rotation = pose.rotation;
        out.scale    = pose.scale;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          const Physics::DynamicMotion& motion) noexcept -> Result<void> {
        (void)state;
        out.velocity    = motion.velocity;
        out.startAsleep = motion.startAsleep;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          const Physics::SurfaceMaterial& surface) noexcept -> Result<void> {
        (void)state;
        if (out.bodyModifiers.hasMaterialID) return Error::DuplicateExtension;
        out.bodyModifiers.surface    = surface;
        out.bodyModifiers.hasSurface = true;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          Physics::PhysicsMaterialID matId) noexcept -> Result<void> {
        (void)state;
        if (out.bodyModifiers.hasSurface) return Error::DuplicateExtension;
        out.bodyModifiers.materialID    = matId;
        out.bodyModifiers.hasMaterialID = true;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          const Physics::CollisionFilter& filter) noexcept -> Result<void> {
        (void)state;
        out.bodyModifiers.filter = filter;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          const Physics::MovingBroadphase&) noexcept -> Result<void> {
        (void)state;
        out.bodyModifiers.movingBroadphase = true;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          const Physics::Sensor& sensor) noexcept -> Result<void> {
        (void)state;
        out.bodyModifiers.isSensor           = true;
        out.bodyModifiers.detectStaticBodies = sensor.detectStaticBodies;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          const SpawnVisualOverride& vis) noexcept -> Result<void> {
        (void)state;
        if (vis.color.HasValue()) {
            out.hasColorOverride = true;
            out.color            = vis.color.value;
        }
        if (vis.roughness.HasValue()) {
            out.hasRoughnessOverride = true;
            out.roughness            = vis.roughness.value;
        }
        if (vis.metallic.HasValue()) {
            out.hasMetallicOverride = true;
            out.metallic            = vis.metallic.value;
        }
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          DrawFlags flags) noexcept -> Result<void> {
        (void)state;
        out.drawFlags = flags;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          MaterialID matId) noexcept -> Result<void> {
        state.sawMaterialIdSlice  = true;
        out.materialOverrideAsset = matId;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          const MaterialConfig& cfg) noexcept -> Result<void> {
        (void)out;
        state.sawMaterialConfigSlice = true;
        state.inlineMaterial         = cfg;
        return {};
    }

    static constexpr auto ApplySpawnSlice(PrefabFactory::SpawnParams& out, SpawnUnpackState& state,
                                          PrefabSpawnFlags flags) noexcept -> Result<void> {
        (void)state;
        out.isAnimated            = HasFlag(flags, PrefabSpawnFlags::Animate);
        out.emissiveVirtualLights = HasFlag(flags, PrefabSpawnFlags::EmissiveVirtualLights);
        out.useBoxColliders      |= HasFlag(flags, PrefabSpawnFlags::BoxColliders);
        return {};
    }

    auto FinalizeSpawnMaterialOverride(PrefabFactory::SpawnParams& params, const SpawnUnpackState& state) noexcept -> Result<void> {
        if (state.sawMaterialIdSlice && state.sawMaterialConfigSlice) {
            return Error::InvalidArgument;
        }
        if (state.sawMaterialIdSlice && params.materialOverrideAsset != MaterialID {}) {
            if (const auto found = Device().GetGPUMaterial(params.materialOverrideAsset)) {
                params.materialOverride = *found;
            }
            return {};
        }
        if (state.inlineMaterial.has_value()) {
            MaterialBuildDesc buildDesc {};
            if (const auto sliceRes = ApplyMaterialConfigSlice(buildDesc, *state.inlineMaterial); !sliceRes.HasValue()) {
                return sliceRes.error;
            }
            const MaterialID id = HashMaterialBuildDescID(buildDesc);
            if (const auto existing = Device().GetGPUMaterial(id)) {
                params.materialOverrideAsset = id;
                params.materialOverride      = *existing;
                return {};
            }
            auto created = Device().CreateMaterial(buildDesc);
            if (!created) return created.error();
            Device().RegisterGPUMaterial(id, *created);
            params.materialOverrideAsset = id;
            params.materialOverride      = *created;
        }
        return {};
    }

    template <typename... AllowedSlices>
    auto InstantiatePrefabImpl(uint64_t hash, const ChainInNode* spawnChain, PrefabFactory::SpawnParams params) noexcept
        -> Result<IArrayView<Entity>*> {
        SpawnUnpackState unpackState {};
        if (spawnChain != nullptr) {
            const Result<void> chainRes =
                DispatchInChain<AllowedSlices...>(
                    spawnChain, [&](const auto& slice) noexcept -> Result<void> {
                        return ApplySpawnSlice(params, unpackState, slice);
                    }
                );
            if (!chainRes.HasValue()) return chainRes.error;
            const Result<void> matRes = FinalizeSpawnMaterialOverride(params, unpackState);
            if (!matRes.HasValue()) return matRes.error;
        }

        const ModelPrefab* prefab = Library().BorrowCachedPrefab(hash);
        if (prefab == nullptr) return Error::AssetNotCached;

        const size_t perPart = params.emissiveVirtualLights ? 2U : 1U;
        const size_t bound   = 1U + (prefab->parts.size() * perPart) + prefab->lights.size();
        std::vector<Entity> spawned(bound);
        const uint32_t recorded =
            PrefabFactory::InstantiatePrefab(*m_engine, *prefab, params, spawned.data(), static_cast<uint32_t>(bound));
        spawned.resize(std::min<size_t>(recorded, bound));
        return MakeArrayView<Entity>(std::move(spawned));
    }

    Result<IArrayView<Entity>*> InstantiateRaw(uint64_t hash, const ChainInNode* spawnChain) noexcept override {
        PrefabFactory::SpawnParams params {};
        params.createPhysics = false;
        return InstantiatePrefabImpl<
            Physics::Pose, PrefabSpawnFlags, SpawnVisualOverride, DrawFlags, MaterialID, MaterialConfig>(
            hash, spawnChain, params
        );
    }

    Result<IArrayView<Entity>*> InstantiateStaticRaw(uint64_t hash, const ChainInNode* spawnChain) noexcept override {
        PrefabFactory::SpawnParams params {};
        params.createPhysics      = true;
        params.isStaticPhysics    = true;
        params.isKinematicPhysics = false;
        return InstantiatePrefabImpl<
            Physics::Pose, PrefabSpawnFlags, SpawnVisualOverride, DrawFlags, MaterialID, MaterialConfig,
            Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter,
            Physics::MovingBroadphase, Physics::Sensor>(
            hash, spawnChain, params
        );
    }

    Result<IArrayView<Entity>*> InstantiateDynamicRaw(uint64_t hash, const ChainInNode* spawnChain) noexcept override {
        PrefabFactory::SpawnParams params {};
        params.createPhysics      = true;
        params.isStaticPhysics    = false;
        params.isKinematicPhysics = false;
        params.useBoxColliders    = true;
        return InstantiatePrefabImpl<
            Physics::Pose, Physics::DynamicMotion, PrefabSpawnFlags, SpawnVisualOverride, DrawFlags,
            MaterialID, MaterialConfig, Physics::SurfaceMaterial, Physics::PhysicsMaterialID,
            Physics::CollisionFilter, Physics::Sensor>(
            hash, spawnChain, params
        );
    }

    Result<IArrayView<Entity>*> InstantiateKinematicRaw(uint64_t hash, const ChainInNode* spawnChain) noexcept override {
        PrefabFactory::SpawnParams params {};
        params.createPhysics      = true;
        params.isStaticPhysics    = true;
        params.isKinematicPhysics = true;
        params.useBoxColliders    = true;
        return InstantiatePrefabImpl<
            Physics::Pose, PrefabSpawnFlags, SpawnVisualOverride, DrawFlags, MaterialID, MaterialConfig,
            Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter, Physics::Sensor>(
            hash, spawnChain, params
        );
    }

    auto RecordSpawnFailure(ErrorCode code, std::string_view fnName, std::string_view detail) noexcept -> ErrorCode {
        if (m_errors) {
            m_errors->RecordDetail(
                code,
                LogSource {.function = StringView(fnName), .channel = StringView("Engine.Assets")},
                StringView(detail)
            );
        }
        return code;
    }

    template <bool AllowPlane, typename... AllowedSlices>
    auto SpawnPrimitiveEntityImpl(
        const ChainInNode*         primitiveChain,
        bool                       buildBLAS,
        PrefabFactory::SpawnParams params,
        std::string_view           fnName
    ) noexcept -> Result<Entity> {
        if (primitiveChain == nullptr) {
            return RecordSpawnFailure(Error::NullArgument, fnName, "Primitive spawn received null chain");
        }

        SpawnUnpackState                unpackState {};
        std::optional<BoxMeshDesc>      boxDesc;
        std::optional<PlaneMeshDesc>    planeDesc;
        std::optional<SphereMeshDesc>   sphereDesc;
        std::optional<CylinderMeshDesc> cylinderDesc;
        std::optional<ConeMeshDesc>     coneDesc;
        uint32_t                        shapeCount = 0;

        auto parseNode = [&]<typename NodeT>(const NodeT& node) -> Result<void> {
            if constexpr (std::is_same_v<NodeT, BoxMeshDesc>) {
                ++shapeCount;
                boxDesc = node;
                return {};
            } else if constexpr (std::is_same_v<NodeT, PlaneMeshDesc>) {
                ++shapeCount;
                planeDesc = node;
                return {};
            } else if constexpr (std::is_same_v<NodeT, SphereMeshDesc>) {
                ++shapeCount;
                sphereDesc = node;
                return {};
            } else if constexpr (std::is_same_v<NodeT, CylinderMeshDesc>) {
                ++shapeCount;
                cylinderDesc = node;
                return {};
            } else if constexpr (std::is_same_v<NodeT, ConeMeshDesc>) {
                ++shapeCount;
                coneDesc = node;
                return {};
            } else {
                return ApplySpawnSlice(params, unpackState, node);
            }
        };

        const Result<void> chainRes = [&]() noexcept -> Result<void> {
            if constexpr (AllowPlane) {
                return DispatchInChain<BoxMeshDesc, PlaneMeshDesc, SphereMeshDesc, CylinderMeshDesc, ConeMeshDesc, AllowedSlices...>(
                    primitiveChain, parseNode
                );
            } else {
                return DispatchInChain<BoxMeshDesc, SphereMeshDesc, CylinderMeshDesc, ConeMeshDesc, AllowedSlices...>(
                    primitiveChain, parseNode
                );
            }
        }();

        if (!chainRes.HasValue()) return RecordSpawnFailure(chainRes.error, fnName, "Primitive spawn chain validation failed");
        if (shapeCount != 1U) return RecordSpawnFailure(Error::InvalidArgument, fnName, "Primitive spawn requires exactly one shape node");
        const Result<void> matRes = FinalizeSpawnMaterialOverride(params, unpackState);
        if (!matRes.HasValue()) return RecordSpawnFailure(matRes.error, fnName, "Primitive spawn material override invalid");

        auto resolveDescColor = [&](const Option<FVec4>& descColor) noexcept -> Option<FVec4> {
            if (params.hasColorOverride) return params.color;
            if (descColor.HasValue() && descColor.value.w >= 0.0F) return descColor.value;
            return std::nullopt;
        };

        if (boxDesc.has_value()) {
            PrefabFactory::SpawnParams resolved = params;
            if (const Option<FVec4> effectiveColor = resolveDescColor(boxDesc->color)) {
                resolved.hasColorOverride = true;
                resolved.color            = *effectiveColor;
                if (resolved.materialOverride.pipeline == PipelineID {}) {
                    resolved.materialOverride.baseColorFactor = *effectiveColor;
                }
            }
            const auto spawned = PrefabFactory::CreateBoxConfigured(*m_engine, boxDesc->halfExtents, resolved, buildBLAS);
            if (!spawned) return RecordSpawnFailure(spawned.error(), fnName, "SpawnBox failed");
            return *spawned;
        }
        if constexpr (AllowPlane) {
            if (planeDesc.has_value()) {
                const Option<FVec4> effectiveColor = resolveDescColor(planeDesc->color);
                const FVec4         planeColor     = effectiveColor.ValueOr(FVec4 {0.6F, 0.6F, 0.6F, -1.0F});
                const auto          spawned        = PrefabFactory::CreatePlaneConfigured(*m_engine, planeDesc->extent, planeColor, params, buildBLAS);
                if (!spawned) return RecordSpawnFailure(spawned.error(), fnName, "SpawnPlane failed");
                return *spawned;
            }
        }
        if (sphereDesc.has_value()) {
            PrefabFactory::SpawnParams resolved = params;
            if (const Option<FVec4> effectiveColor = resolveDescColor(sphereDesc->color)) {
                resolved.hasColorOverride = true;
                resolved.color            = *effectiveColor;
            }
            const auto spawned = PrefabFactory::CreateSphereConfigured(*m_engine, sphereDesc->radius, resolved, buildBLAS);
            if (!spawned) return RecordSpawnFailure(spawned.error(), fnName, "SpawnSphere failed");
            return *spawned;
        }
        if (cylinderDesc.has_value()) {
            PrefabFactory::SpawnParams resolved = params;
            if (const Option<FVec4> effectiveColor = resolveDescColor(cylinderDesc->color)) {
                resolved.hasColorOverride = true;
                resolved.color            = *effectiveColor;
            }
            const auto spawned = PrefabFactory::CreateCylinderConfigured(*m_engine, cylinderDesc->radius, cylinderDesc->height, resolved, buildBLAS);
            if (!spawned) return RecordSpawnFailure(spawned.error(), fnName, "SpawnCylinder failed");
            return *spawned;
        }
        if (coneDesc.has_value()) {
            PrefabFactory::SpawnParams resolved = params;
            if (const Option<FVec4> effectiveColor = resolveDescColor(coneDesc->color)) {
                resolved.hasColorOverride = true;
                resolved.color            = *effectiveColor;
            }
            const auto spawned = PrefabFactory::CreateConeConfigured(*m_engine, coneDesc->radius, coneDesc->height, resolved, buildBLAS);
            if (!spawned) return RecordSpawnFailure(spawned.error(), fnName, "SpawnCone failed");
            return *spawned;
        }
        return RecordSpawnFailure(Error::InvalidArgument, fnName, "Primitive spawn unsupported shape");
    }

    Result<Entity> SpawnVisualRaw(const ChainInNode* primitiveChain, bool buildBLAS) noexcept override {
        PrefabFactory::SpawnParams params {};
        params.createPhysics = false;
        return SpawnPrimitiveEntityImpl<
            true, Physics::Pose, SpawnVisualOverride, DrawFlags, MaterialID, MaterialConfig>(
            primitiveChain, buildBLAS, params, "IAssetLibrary::SpawnVisual"
        );
    }

    Result<Spawned<Physics::StaticBodyID>> SpawnStaticRaw(const ChainInNode* primitiveChain, bool buildBLAS) noexcept override {
        PrefabFactory::SpawnParams params {};
        params.createPhysics      = true;
        params.isStaticPhysics    = true;
        params.isKinematicPhysics = false;
        const Result<Entity> ent = SpawnPrimitiveEntityImpl<
            true, Physics::Pose, SpawnVisualOverride, DrawFlags, MaterialID, MaterialConfig,
            Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter,
            Physics::MovingBroadphase, Physics::Sensor>(
            primitiveChain, buildBLAS, params, "IAssetLibrary::SpawnStatic"
        );
        if (!ent.HasValue()) return ent.error;
        const auto comp       = m_engine->Registry().Get<Components::StaticBodyComponent>(ent.value);
        const auto sensorComp = m_engine->Registry().Get<Components::SensorComponent>(ent.value);
        const Physics::StaticBodyID bodyId = comp
            ? Physics::StaticBodyID::From(comp->bodyID)
            : (sensorComp ? Physics::StaticBodyID::From(sensorComp->bodyID) : Physics::StaticBodyID {});
        if (bodyId == Physics::StaticBodyID {}) {
            m_engine->Registry().Destroy(ent.value);
            return RecordSpawnFailure(Error::InvalidArgument, "IAssetLibrary::SpawnStatic", "Physics body creation failed");
        }
        return Spawned<Physics::StaticBodyID> {.entity = ent.value, .body = bodyId};
    }

    Result<Spawned<Physics::DynamicBodyID>> SpawnDynamicRaw(const ChainInNode* primitiveChain, bool buildBLAS) noexcept override {
        PrefabFactory::SpawnParams params {};
        params.createPhysics      = true;
        params.isStaticPhysics    = false;
        params.isKinematicPhysics = false;
        const Result<Entity> ent = SpawnPrimitiveEntityImpl<
            false, Physics::Pose, Physics::DynamicMotion, SpawnVisualOverride, DrawFlags, MaterialID, MaterialConfig,
            Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter, Physics::Sensor>(
            primitiveChain, buildBLAS, params, "IAssetLibrary::SpawnDynamic"
        );
        if (!ent.HasValue()) return ent.error;
        const auto comp = m_engine->Registry().Get<Components::DynamicBodyComponent>(ent.value);
        if (!comp || comp->bodyID == Physics::DynamicBodyID {}) {
            m_engine->Registry().Destroy(ent.value);
            return RecordSpawnFailure(Error::InvalidArgument, "IAssetLibrary::SpawnDynamic", "Physics body creation failed");
        }
        return Spawned<Physics::DynamicBodyID> {.entity = ent.value, .body = comp->bodyID};
    }

    Result<Spawned<Physics::KinematicBodyID>> SpawnKinematicRaw(const ChainInNode* primitiveChain, bool buildBLAS) noexcept override {
        PrefabFactory::SpawnParams params {};
        params.createPhysics      = true;
        params.isStaticPhysics    = true;
        params.isKinematicPhysics = true;
        const Result<Entity> ent = SpawnPrimitiveEntityImpl<
            false, Physics::Pose, SpawnVisualOverride, DrawFlags, MaterialID, MaterialConfig,
            Physics::SurfaceMaterial, Physics::PhysicsMaterialID, Physics::CollisionFilter, Physics::Sensor>(
            primitiveChain, buildBLAS, params, "IAssetLibrary::SpawnKinematic"
        );
        if (!ent.HasValue()) return ent.error;
        const auto comp = m_engine->Registry().Get<Components::KinematicBodyComponent>(ent.value);
        if (!comp || comp->bodyID == Physics::KinematicBodyID {}) {
            m_engine->Registry().Destroy(ent.value);
            return RecordSpawnFailure(Error::InvalidArgument, "IAssetLibrary::SpawnKinematic", "Physics body creation failed");
        }
        return Spawned<Physics::KinematicBodyID> {.entity = ent.value, .body = comp->bodyID};
    }

    [[nodiscard]] Option<EnvironmentImageInfo> FindEnvironmentImage(StringView key) const noexcept override {
        const std::optional<EnvironmentImageView> view = Library().FindEnvironmentImage(std::string_view(key));
        if (!view.has_value()) return std::nullopt;
        return EnvironmentImageInfo {
            .contentHash         = view->contentHash,
            .width               = view->width,
            .height              = view->height,
            .hasSun              = view->sun.has_value(),
            .hasLightingPanorama = !view->lightingRgba.empty(),
        };
    }

    [[nodiscard]] Span<const float> EnvironmentPixels(StringView key) const noexcept override {
        const std::optional<EnvironmentImageView> view = Library().FindEnvironmentImage(std::string_view(key));
        if (!view.has_value()) return {};
        return Span<const float>(view->rgba);
    }

    Result<void> MountDirectoryRaw(StringView path, const ChainInNode* options) noexcept override {
        if (!Valid(path)) return Error::NullArgument;
        if (!path.size) return Error::InvalidArgument;
        std::string_view virtualPrefix {};
        bool             caseInsensitive = false;
        if (options != nullptr) {
            const auto parsed = DispatchInChain<MountDirectoryOptions>(
                options,
                [&](const MountDirectoryOptions& node) -> Result<void> {
                    if (!Valid(node.virtualPrefix)) return Error::NullArgument;
                    virtualPrefix   = Text(node.virtualPrefix);
                    caseInsensitive = node.caseInsensitive;
                    return {};
                }
            );
            if (!parsed.HasValue()) return parsed.error;
        }
        const auto mounted = Library().MountDirectory(Text(path), virtualPrefix, caseInsensitive);
        if (!mounted) return mounted.error();
        return {};
    }
    Result<void> UnmountDirectory(StringView path) noexcept override {
        if (!Valid(path)) return Error::NullArgument;
        const auto unmounted = Library().UnmountDirectory(Text(path));
        if (!unmounted) return unmounted.error();
        return {};
    }
    Result<void> MountPak(StringView path) noexcept override {
        if (!Valid(path)) return Error::NullArgument;
        if (!path.size) return Error::InvalidArgument;
        const auto mounted = Library().MountPak(Text(path));
        if (!mounted) return mounted.error();
        return {};
    }
    [[nodiscard]] bool VirtualFileExists(StringView path) const noexcept override {
        return Valid(path) && path.size && Library().VirtualFileExists(Text(path));
    }
    Result<uint64_t> VirtualFileSize(StringView path) const noexcept override {
        if (!Valid(path)) return Error::NullArgument;
        const auto size = Library().VirtualFileSize(Text(path));
        if (!size) return size.error();
        return *size;
    }
    Result<IVirtualFile*> OpenVirtualFileRaw(StringView path) const noexcept override {
        if (!Valid(path)) return Error::NullArgument;
        auto opened = Library().OpenVirtualFile(Text(path));
        if (!opened) return opened.error();
        auto* view = new (std::nothrow) AssetFileViewCOM(std::move(*opened));
        if (view == nullptr) return Error::AllocationFailed;
        return static_cast<IVirtualFile*>(view);
    }
    Result<void> VisitVirtualFileRaw(
        StringView path,
        void*      userData,
        void     (*onBytes)(void* userData, Span<const std::byte> bytes) noexcept
    ) const noexcept override {
        if (!Valid(path) || onBytes == nullptr) return Error::NullArgument;
        const auto opened = Library().OpenVirtualFile(Text(path));
        if (!opened) return opened.error();
        const auto bytes = opened->Bytes();
        onBytes(userData, Span<const std::byte>(bytes.data(), bytes.size()));
        return {};
    }
    Result<void> SetFileProviderRaw(IAssetFileProvider* provider) noexcept override {
        // Drop the old adapter before the provider it borrowed, then take a
        // reference of our own so the host may release its.
        m_assetFileSource.reset();
        m_assetFileProvider = COM::Ref<IAssetFileProvider>(provider);
        if (m_assetFileProvider) {
            auto* source = new (std::nothrow) ZHLN::ComAssetFileSource(m_assetFileProvider);
            if (source == nullptr) {
                m_assetFileProvider = COM::Ref<IAssetFileProvider> {};
                Library().SetFileSource(nullptr);
                return Error::AllocationFailed;
            }
            m_assetFileSource.reset(source);
        }
        Library().SetFileSource(m_assetFileSource.get());
        return {};
    }

    void ClearCache() noexcept override { Library().ClearCache(); }
    Result<void> CacheCollisionMesh(const ChainInNode* chain) noexcept override {
        const auto info = ReadNode<CollisionMeshInfo>(chain);
        if (!info.HasValue()) return info.error;
        const auto& mesh = info.value;
        if (!Valid(mesh.vertices) || !Valid(mesh.indices)) return Error::NullArgument;
        if (mesh.id == CollisionAssetID {} || mesh.vertices.size < 3 || mesh.vertices.size > UINT32_MAX ||
            mesh.indices.size < 3 || mesh.indices.size % 3 != 0) return Error::InvalidArgument;
        for (const auto i: std::span<const uint32_t>(mesh.indices)) if (i >= mesh.vertices.size) return Error::InvalidArgument;
        Physics::MeshGeometry geometry;
        geometry.vertices.assign(mesh.vertices.data, mesh.vertices.data + mesh.vertices.size);
        geometry.indices.assign(mesh.indices.data, mesh.indices.data + mesh.indices.size);
        if (!Library().CacheCollisionMesh(mesh.id, std::move(geometry))) return Error::InvalidArgument;
        return {};
    }
    Result<CollisionMeshInfo> GetCollisionMesh(CollisionAssetID id) const noexcept override {
        const auto mesh = Library().FindCollisionMesh(id);
        if (!mesh) return Error::AssetNotCached;
        return CollisionMeshInfo {.id = id, .vertices = mesh->vertices, .indices = mesh->indices};
    }
    Result<void> CacheEnvironmentImage(const ChainInNode* chain) noexcept override {
        const auto info = ReadNode<EnvironmentImageCacheInfo>(chain);
        if (!info.HasValue()) return info.error;
        const auto& desc = info.value;
        if (!Valid(desc.key) || !Valid(desc.rgba) || !Valid(desc.lightingRgba)) return Error::NullArgument;
        const uint64_t texels = uint64_t(desc.extent.width) * desc.extent.height;
        if (!desc.key.size || !texels || texels > SIZE_MAX / 4 || desc.rgba.size != texels * 4 ||
            (desc.lightingRgba.size && desc.lightingRgba.size != desc.rgba.size)) return Error::InvalidArgument;
        EnvironmentImage image;
        image.width = desc.extent.width; image.height = desc.extent.height; image.contentHash = desc.contentHash;
        image.rgba.assign(desc.rgba.data, desc.rgba.data + desc.rgba.size);
        if (desc.lightingRgba.size) image.lightingRgba.assign(desc.lightingRgba.data, desc.lightingRgba.data + desc.lightingRgba.size);
        if (desc.sun.HasValue()) image.sun = desc.sun.value;
        if (!Library().CacheEnvironmentImage(Text(desc.key), std::move(image))) return Error::InvalidArgument;
        return {};
    }
    Result<EnvironmentImageCacheInfo> GetEnvironmentImage(StringView key) const noexcept override {
        if (!Valid(key)) return Error::NullArgument;
        const auto image = Library().FindEnvironmentImage(Text(key));
        if (!image) return Error::AssetNotCached;
        // The queried key is caller-owned; do not return a borrow of it.
        return EnvironmentImageCacheInfo {
            .key          = {},
            .extent       = {image->width, image->height},
            .rgba         = image->rgba,
            .lightingRgba = image->lightingRgba,
            .sun          = image->sun ? Option<EnvironmentSun>(*image->sun) : Option<EnvironmentSun> {},
            .contentHash  = image->contentHash,
        };
    }
    Result<uint64_t> RegisterPrefab(const ChainInNode* chain) noexcept override {
        const auto info = ReadNode<PrefabRegistrationInfo>(chain);
        if (!info.HasValue()) return info.error;
        const auto& desc = info.value;
        if (!Valid(desc.virtualPath) || !Valid(desc.nodes) || !Valid(desc.parts) || !Valid(desc.skeletons) || !Valid(desc.joints) ||
            !Valid(desc.animations) || !Valid(desc.channels) || !Valid(desc.keyTimes) || !Valid(desc.keyValues) ||
            !Valid(desc.lights) || !Valid(desc.csgModifiers)) return Error::NullArgument;
        if (!desc.virtualPath.size || desc.virtualPath.size >= 256 || desc.nodes.size > INT32_MAX || desc.skeletons.size > INT32_MAX ||
            desc.parts.size > UINT32_MAX || desc.animations.size > UINT32_MAX || desc.lights.size > UINT32_MAX)
            return Error::InvalidArgument;
        const auto hash = PrefabHash(desc.virtualPath);
        if (Library().GetCachedPrefab(hash)) return Error::InvalidArgument;
        const auto index = [](int32_t value, size_t count) { return value == -1 || (value >= 0 && size_t(value) < count); };
        const auto slice = [](AssetSlice value, size_t size) { return value.first <= size && value.count <= size - value.first; };
        for (size_t i = 0; i < desc.nodes.size; ++i) {
            auto parent = desc.nodes.data[i].parentIndex;
            if (!index(parent, desc.nodes.size)) return Error::InvalidArgument;
            // Detect cycles without requiring importer nodes to be topologically sorted.
            for (size_t hops = 0; parent >= 0; ++hops) {
                if (hops >= desc.nodes.size || !index(parent, desc.nodes.size)) return Error::InvalidArgument;
                parent = desc.nodes.data[parent].parentIndex;
            }
        }
        for (const auto& skeleton: std::span<const PrefabSkeletonInfo>(desc.skeletons)) {
            if (!slice(skeleton.joints, desc.joints.size)) return Error::InvalidArgument;
            for (uint32_t j = 0; j < skeleton.joints.count; ++j) {
                const auto& joint = desc.joints.data[skeleton.joints.first + j];
                if (!index(joint.nodeIndex, desc.nodes.size) || !index(joint.parentIndex, skeleton.joints.count))
                    return Error::InvalidArgument;
                // glTF skin.joints is not required to be parent-first.
                auto parent = joint.parentIndex;
                for (uint32_t hops = 0; parent >= 0; ++hops) {
                    if (hops >= skeleton.joints.count || !index(parent, skeleton.joints.count))
                        return Error::InvalidArgument;
                    parent = desc.joints.data[skeleton.joints.first + parent].parentIndex;
                }
            }
        }
        for (const auto& part: std::span<const PrefabPartInfo>(desc.parts)) {
            if (!index(part.nodeIndex, desc.nodes.size) || !index(part.skeletonIndex, desc.skeletons.size) ||
                (part.isSkinned && part.skeletonIndex < 0) || part.activeMorphCount > 4 ||
                !slice(part.csgModifiers, desc.csgModifiers.size)) return Error::InvalidArgument;
            if (part.collision != CollisionAssetID {} && !Library().FindCollisionMesh(part.collision)) return Error::AssetNotCached;
            if (part.additionalMeshCollision != CollisionAssetID {}) {
                if (part.collision == CollisionAssetID {} && !part.useBoxForMeshCollider) return Error::InvalidArgument;
                if (!Library().FindCollisionMesh(part.additionalMeshCollision)) return Error::AssetNotCached;
            }
            if (part.useBoxForMeshCollider && (!part.hasBoxCollider || part.collision != CollisionAssetID {}))
                return Error::InvalidArgument;
            if (part.hasBoxCollider && (part.boxHalfExtents.x <= 0 || part.boxHalfExtents.y <= 0 || part.boxHalfExtents.z <= 0))
                return Error::InvalidArgument;
            if (part.mesh != MeshID {} && !Device().ResolveMeshID(part.mesh).has_value())
                return Error::AssetNotCached;
            if (part.defaultMaterial != MaterialID {} && !Device().GetGPUMaterial(part.defaultMaterial).has_value())
                return Error::AssetNotCached;
        }
        for (const auto& clip: std::span<const PrefabAnimationInfo>(desc.animations)) {
            if (!slice(clip.channels, desc.channels.size) || !std::isfinite(clip.duration) || clip.duration < 0) return Error::InvalidArgument;
        }
        for (const auto& channel: std::span<const PrefabChannelInfo>(desc.channels)) {
            if (!index(channel.targetNodeIndex, desc.nodes.size) || channel.targetNodeIndex < 0 ||
                !slice(channel.keyTimes, desc.keyTimes.size) || !slice(channel.keyValues, desc.keyValues.size) ||
                channel.path > AnimationPathType::Weights || channel.interpolation > InterpolationType::CubicSpline) return Error::InvalidArgument;
            const uint64_t factor = channel.interpolation == InterpolationType::CubicSpline && channel.path != AnimationPathType::Weights ? 3 : 1;
            const uint64_t count = uint64_t(channel.keyTimes.count) * factor;
            if (!count || channel.keyValues.count % count != 0) return Error::InvalidArgument;
            const auto width = channel.keyValues.count / count;
            if ((channel.path == AnimationPathType::Rotation && width != 4) ||
                ((channel.path == AnimationPathType::Translation || channel.path == AnimationPathType::Scale) && width != 3) || !width)
                return Error::InvalidArgument;
            for (uint32_t k = 0; k < channel.keyTimes.count; ++k) {
                const auto t = desc.keyTimes.data[channel.keyTimes.first + k];
                if (!std::isfinite(t) || t < 0 || (k && t <= desc.keyTimes.data[channel.keyTimes.first + k - 1])) return Error::InvalidArgument;
            }
        }
        for (const auto& light: std::span<const PrefabLightInfo>(desc.lights))
            if (!index(light.nodeIndex, desc.nodes.size)) return Error::InvalidArgument;

        auto prefab = std::make_unique<ModelPrefab>();
        prefab->virtualPath = String256(Text(desc.virtualPath));
        prefab->emissiveFactorScale = desc.emissiveFactorScale;
        prefab->maxTextureDimension = desc.maxTextureDimension;
        for (const auto& node: std::span<const PrefabNodeInfo>(desc.nodes))
            prefab->nodes.push_back({node.name, node.parentIndex, node.localTransform, node.hasMesh});
        std::set<MaterialID> stagedDefaultMaterials;
        for (const auto& authored: std::span<const PrefabPartInfo>(desc.parts)) {
            ModelPart part;
            part.name = authored.name; part.meshAsset = authored.meshAsset;
            part.materialAsset = authored.materialAsset != MaterialID {} ? authored.materialAsset : authored.defaultMaterial;
            if (authored.mesh != MeshID {}) {
                part.meshHandle = authored.mesh;
                part.mesh       = *Device().ResolveMeshID(authored.mesh);
            } else if (authored.meshAsset != AssetID {}) {
                if (const auto registeredMesh = Device().GetGPUMesh(authored.meshAsset)) {
                    part.mesh       = *registeredMesh;
                    part.meshHandle = Device().GetGPUMeshID(authored.meshAsset).value_or(MeshID {});
                }
            }
            if (authored.defaultMaterial != MaterialID {}) {
                part.defaultMaterial = *Device().GetGPUMaterial(authored.defaultMaterial);
                if (authored.defaultMaterial != part.materialAsset) {
                    stagedDefaultMaterials.insert(authored.defaultMaterial);
                }
            } else if (part.materialAsset != MaterialID {}) {
                if (const auto registered = Device().GetGPUMaterial(part.materialAsset)) {
                    part.defaultMaterial = *registered;
                }
            }
            part.localTransform = authored.localTransform;
            part.jointOffset = authored.jointOffset; part.isSkinned = authored.isSkinned; part.nodeIndex = authored.nodeIndex;
            part.skeletonIndex = authored.skeletonIndex; part.morphOffset = authored.morphOffset; part.activeMorphCount = authored.activeMorphCount;
            part.defaultMorphWeights = authored.defaultMorphWeights; part.boundingRadius = authored.boundingRadius;
            part.localMin = authored.localMin; part.localMax = authored.localMax; part.drawFlags = authored.drawFlags;
            if (authored.csgModifiers.count) {
                const auto* first = desc.csgModifiers.data + authored.csgModifiers.first;
                for (uint32_t k = 0; k < authored.csgModifiers.count; ++k)
                    part.csgModifiers.push_back({first[k].operation, std::string(std::string_view(first[k].operandName))});
            }
            if (authored.collision != CollisionAssetID {})
                part.meshCollider = OwnedMesh {Library().FindCollisionMesh(authored.collision)};
            if (authored.hasBoxCollider) part.boxCollider = MakePrefabBoxCollider(authored.boxHalfExtents, authored.boxCenter);
            if (authored.useBoxForMeshCollider) part.meshCollider = part.boxCollider;
            if (authored.additionalMeshCollision != CollisionAssetID {}) {
                OwnedCompound combined;
                if (part.meshCollider) AppendPrefabCollider(combined, *part.meshCollider);
                const auto extra = Library().FindCollisionMesh(authored.additionalMeshCollision);
                if (extra) combined.meshOwners.push_back(extra);
                // A missing snapshot keeps the old semantics: an unresolvable
                // mesh child makes the whole compound fail to build, so the
                // body is never created.
                combined.children.push_back(Physics::Placed<Physics::TriangleMesh> {
                    extra ? Physics::TriangleMesh {extra->vertices, extra->indices} : Physics::TriangleMesh {}, {}});
                part.meshCollider = std::move(combined);
            }
            prefab->parts.push_back(std::move(part));
        }
        for (const auto& authored: std::span<const PrefabSkeletonInfo>(desc.skeletons)) {
            Skeleton skeleton; skeleton.name = authored.name;
            for (uint32_t j = 0; j < authored.joints.count; ++j) {
                const auto& joint = desc.joints.data[authored.joints.first + j];
                skeleton.joints.push_back({joint.name, joint.parentIndex, joint.nodeIndex, joint.inverseBindMatrix});
            }
            prefab->skeletons.push_back(std::move(skeleton));
        }
        for (const auto& authored: std::span<const PrefabAnimationInfo>(desc.animations)) {
            AnimationClip clip; clip.name = authored.name; clip.duration = authored.duration;
            for (uint32_t c = 0; c < authored.channels.count; ++c) {
                const auto& source = desc.channels.data[authored.channels.first + c];
                AnimationChannel channel; channel.targetNodeIndex = source.targetNodeIndex; channel.path = source.path;
                channel.interpolation = source.interpolation;
                if (source.keyTimes.count) channel.keyTimes.assign(desc.keyTimes.data + source.keyTimes.first, desc.keyTimes.data + source.keyTimes.first + source.keyTimes.count);
                if (source.keyValues.count) channel.keyValues.assign(desc.keyValues.data + source.keyValues.first, desc.keyValues.data + source.keyValues.first + source.keyValues.count);
                clip.channels.push_back(std::move(channel));
            }
            prefab->animations.push_back(std::move(clip));
        }
        for (const auto& light: std::span<const PrefabLightInfo>(desc.lights))
            prefab->lights.push_back({light.name, light.nodeIndex, light.type, light.color, light.intensity, light.range, light.innerConeAngle, light.outerConeAngle});
        if (m_nextPrefabGPURevision == 0) return Error::InvalidArgument;
        prefab->gpuRevision = m_nextPrefabGPURevision++;
        prefab->gpuDeviceGeneration = DeviceGeneration();
        RenderContext& gfx = Device();
        Library().UseRenderContext(gfx);
        for (const auto& part: prefab->parts) {
            if (part.meshAsset != AssetID {} && part.meshHandle != MeshID {}) {
                (void)gfx.RegisterGPUMeshID(part.meshAsset, part.meshHandle);
            }
            if (part.materialAsset != MaterialID {} && part.defaultMaterial.pipeline != PipelineID {}) {
                gfx.RegisterGPUMaterial(part.materialAsset, part.defaultMaterial);
            }
        }
        for (const MaterialID staged: stagedDefaultMaterials) {
            gfx.UnregisterGPUMaterial(staged);
        }
        Library().CachePrefab(hash, std::move(prefab));
        return hash;
    }

    Result<uint64_t> ReplacePrefabGPUResources(const ChainInNode* chain) noexcept override {
        const auto info = ReadNode<PrefabGPUReplacementInfo>(chain);
        if (!info.HasValue()) return info.error;
        const auto& desc = info.value;
        if (!Valid(desc.parts)) return Error::NullArgument;
        AssetManager& library = Library();
        auto prefab = library.GetCachedPrefab(desc.hash);
        if (!prefab) return Error::AssetNotCached;
        if (desc.deviceGeneration != DeviceGeneration() || desc.expectedRevision != prefab->gpuRevision ||
            desc.parts.size != prefab->parts.size() || m_nextPrefabGPURevision == 0)
            return Error::InvalidArgument;
        RenderContext& gfx = Device();
        std::set<BufferID> oldBuffers;
        std::set<PipelineID> oldPipelines;
        std::set<MaterialID> replacementMaterialKeys;
        std::set<MaterialID> stagedMaterials;
        std::vector<Mesh> nextMeshes;
        nextMeshes.reserve(desc.parts.size);
        std::vector<Material> nextMaterials;
        nextMaterials.reserve(desc.parts.size);
        std::map<AssetID, const PrefabPartGPUInfo*> replacements;
        for (const auto& existing: prefab->parts) {
            for (const auto buffer: {existing.mesh.posBuffer, existing.mesh.tangentFrameBuffer, existing.mesh.surfaceBuffer,
                 existing.mesh.skinBuffer, existing.mesh.indexBuffer, existing.mesh.meshletBuffer,
                 existing.mesh.meshletVertexBuffer, existing.mesh.meshletTriBuffer})
                if (buffer != BufferID {}) oldBuffers.insert(buffer);
            if (existing.defaultMaterial.pipeline != PipelineID {}) oldPipelines.insert(existing.defaultMaterial.pipeline);
            if (existing.defaultMaterial.prePassPipeline != PipelineID {}) oldPipelines.insert(existing.defaultMaterial.prePassPipeline);
        }
        // Complete validation precedes any publication or resource retirement.
        for (size_t i = 0; i < desc.parts.size; ++i) {
            const auto& part = desc.parts.data[i];
            const auto& old = prefab->parts[i];
            if (part.meshAsset == AssetID {} || part.materialAsset == MaterialID {} ||
                part.mesh == MeshID {} || part.material == MaterialID {} || part.meshAsset != old.meshAsset ||
                part.materialAsset != old.materialAsset || part.activeMorphCount != old.activeMorphCount)
                return Error::InvalidArgument;
            const auto resolvedMesh = gfx.ResolveMeshID(part.mesh);
            if (!resolvedMesh.has_value() || resolvedMesh->posBuffer == BufferID {} || !resolvedMesh->vertexCount)
                return Error::InvalidArgument;
            const auto resolvedMat = gfx.GetGPUMaterial(part.material);
            if (!resolvedMat.has_value() || resolvedMat->pipeline == PipelineID {})
                return Error::InvalidArgument;
            // New resources may be shared by new parts, never borrowed from
            // any old part: retirement must not destroy a replacement alias.
            for (const auto fresh: {resolvedMesh->posBuffer, resolvedMesh->tangentFrameBuffer, resolvedMesh->surfaceBuffer,
                 resolvedMesh->skinBuffer, resolvedMesh->indexBuffer, resolvedMesh->meshletBuffer,
                 resolvedMesh->meshletVertexBuffer, resolvedMesh->meshletTriBuffer})
                if (oldBuffers.contains(fresh)) return Error::InvalidArgument;
            if (oldPipelines.contains(resolvedMat->pipeline) || oldPipelines.contains(resolvedMat->prePassPipeline) ||
                !replacements.emplace(part.meshAsset, &part).second || !replacementMaterialKeys.insert(part.materialAsset).second)
                return Error::InvalidArgument;
            nextMeshes.push_back(*resolvedMesh);
            nextMaterials.push_back(*resolvedMat);
            if (part.material != part.materialAsset) {
                stagedMaterials.insert(part.material);
            }
        }
        Library().UseRenderContext(gfx);
        // Every subsequent operation is non-failing. Retire all aliases before
        // buffers (parts may share a primitive), then publish the complete set.
        for (const auto& old: prefab->parts) {
            gfx.UnregisterGPUMesh(old.meshAsset);
            // The cache owns its default material even before first spawn;
            // an alias may not have been registered yet.
            gfx.RegisterGPUMaterial(old.materialAsset, old.defaultMaterial);
            gfx.UnregisterGPUMaterial(old.materialAsset);
        }
        for (const auto& old: prefab->parts) {
            if (old.meshHandle != MeshID {}) {
                gfx.DestroyMeshID(old.meshHandle);
            } else if (old.mesh.posBuffer != BufferID {}) {
                gfx.DestroyMesh(old.mesh);
            }
        }
        auto& registry = m_engine->Registry();
        for (const auto entity: registry.GetEntitiesWith<Components::MeshComponent>()) {
            const auto mesh = registry.Get<Components::MeshComponent>(entity);
            const auto replacement = replacements.find(mesh->meshAsset);
            if (replacement == replacements.end()) continue;
            const auto& part = *replacement->second;
            if (auto morph = registry.Get<Components::MorphTargetComponent>(entity)) {
                morph->offset = part.morphOffset;
                morph->activeCount = part.activeMorphCount;
            }
            if (auto skin = registry.Get<Components::SkeletalMeshComponent>(entity)) {
                // Engine::HandleDeviceLost already invalidates scratch on
                // generation changes; this also handles same-device refresh.
                gfx.DestroyBuffer(skin->skinnedScratch);
                skin->skinnedScratch = BufferID {};
                skin->scratchVertexCount = 0;
            }
        }
        for (size_t i = 0; i < desc.parts.size; ++i) {
            const auto& part = desc.parts.data[i]; auto& target = prefab->parts[i];
            target.meshHandle = part.mesh;
            target.mesh = nextMeshes[i]; target.defaultMaterial = nextMaterials[i];
            target.morphOffset = part.morphOffset;
            (void)gfx.RegisterGPUMeshID(part.meshAsset, part.mesh);
            gfx.RegisterGPUMaterial(part.materialAsset, nextMaterials[i]);
        }
        for (const MaterialID staged: stagedMaterials) {
            gfx.UnregisterGPUMaterial(staged);
        }
        prefab->gpuResourcesReady = true;
        prefab->gpuDeviceGeneration = desc.deviceGeneration;
        prefab->gpuRevision = m_nextPrefabGPURevision++;
        return prefab->gpuRevision;
    }

    Result<void> RegisterImporter(IAssetImporter* importer) noexcept override {
        if (importer == nullptr) return Error::NullArgument;
        const StringView format = importer->FormatName();
        if (!Valid(format)) return Error::NullArgument;
        if (format.size == 0) return Error::InvalidArgument;
        for (const auto& existing: m_importers) {
            if (existing.Get() == importer) return {};
        }
        m_importers.emplace_back(importer);
        return {};
    }

    bool UnregisterImporter(IAssetImporter* importer) noexcept override {
        if (importer == nullptr) return false;
        for (auto it = m_importers.begin(); it != m_importers.end(); ++it) {
            if (it->Get() == importer) {
                m_importers.erase(it);
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool HasImporter(StringView formatOrPath) const noexcept override {
        if (!Valid(formatOrPath) || formatOrPath.size == 0) return false;
        return FindImporter(SafeView(formatOrPath)) != nullptr;
    }

    [[nodiscard]] Result<uint64_t> LoadPrefabRaw(
        StringView virtualPath, StringView formatOverride, const ChainInNode* options) noexcept override {
        if (!Valid(virtualPath) || !Valid(formatOverride)) return Error::NullArgument;
        if (virtualPath.size == 0 || virtualPath.size >= 256) return Error::InvalidArgument;

        if (options == nullptr) {
            const uint64_t hash = PrefabHash(virtualPath);
            if (const auto* cached = Library().BorrowCachedPrefab(hash);
                cached != nullptr && cached->gpuResourcesReady) {
                return hash;
            }
        }

        const std::string_view key      = formatOverride.size > 0 ? SafeView(formatOverride) : SafeView(virtualPath);
        IAssetImporter*        importer = FindImporter(key);
        if (importer == nullptr) return Error::NotRegistered;

        // The importer reads through the host's provider, not through this
        // object: the engine hands over the seam it was given and keeps no part
        // of the read.
        IAssetFileProvider* files = m_assetFileProvider.Get();
        if (files == nullptr) return AssetFileError::ProviderMissing;

        return importer->LoadFromVirtualPath(
            files,
            static_cast<IAssetLibrary*>(this),
            static_cast<IGraphicsDevice*>(this),
            virtualPath,
            options
        );
    }

    [[nodiscard]] Result<uint64_t> LoadPrefabFromBytesRaw(
        Span<const std::byte> bytes, StringView virtualPath,
        StringView formatOverride, const ChainInNode* options) noexcept override {
        if (!Valid(bytes) || !Valid(virtualPath) || !Valid(formatOverride)) return Error::NullArgument;
        if (bytes.size == 0 || virtualPath.size == 0 || virtualPath.size >= 256) return Error::InvalidArgument;

        const std::string_view key      = formatOverride.size > 0 ? SafeView(formatOverride) : SafeView(virtualPath);
        IAssetImporter*        importer = FindImporter(key);
        if (importer == nullptr) return Error::NotRegistered;

        IAssetFileProvider* files = m_assetFileProvider.Get();
        if (files == nullptr) return AssetFileError::ProviderMissing;

        return importer->LoadFromBytes(
            files,
            static_cast<IAssetLibrary*>(this),
            static_cast<IGraphicsDevice*>(this),
            bytes,
            virtualPath,
            options
        );
    }

    // --------------------------------------------------------- IActionContext
    //
    // Every override below is written against the same three capability values
    // an application gets from Engine::Input()/Haptics(). There is no router
    // accessor here and no InputContext include: the COM boundary has exactly
    // the surface a host is allowed to use, which is the point of the split.
    //
    // The router is reached through a mutable Engine because the capabilities
    // are constructed by it; the calls themselves are the same value operations
    // a caller makes.

    Result<void> ConfigureActionMap(const ChainInNode* mapChain) noexcept override {
        if (mapChain == nullptr) return Error::NullArgument;

        std::optional<ActionMapConfig> cfg;
        const Result<void>             chainRes =
            DispatchInChain<ActionMapConfig>(mapChain, [&](const ActionMapConfig& inCfg) -> Result<void> {
                cfg = inCfg;
                return {};
            });
        if (!chainRes.HasValue()) return chainRes;
        if (!cfg.has_value()) return Error::InvalidArgument;

        const std::string_view mapName(cfg->name);
        if (mapName.empty()) return Error::InvalidArgument;

        // One call: the capability owns the map, the COM override does not.
        Inputs().ConfigureActionMap(*cfg);
        return {};
    }

    bool RemoveActionMap(StringView mapName) noexcept override {
        return Inputs().RemoveActionMap(std::string_view(mapName));
    }

    // HasActionMap / IsActionMapEnabled / GetRouting below are const and answer
    // from reads alone, so they take the reader capability instead of asking a
    // non-const InputActions for the same answer -- no const_cast, and the
    // method says by its callee that it mutates nothing.
    [[nodiscard]] bool HasActionMap(StringView mapName) const noexcept override {
        return Reader().HasActionMap(std::string_view(mapName));
    }

    [[nodiscard]] bool IsActionMapEnabled(StringView mapName) const noexcept override {
        return Reader().IsActionMapEnabled(std::string_view(mapName));
    }

    bool SetActionMapEnabled(StringView mapName, bool enabled) noexcept override {
        return Inputs().SetActionMapEnabled(std::string_view(mapName), enabled);
    }

    bool SetActionMapEnabledForSeat(StringView mapName, PlayerSeat seat, bool enabled) noexcept override {
        return Inputs().SetActionMapEnabledForSeat(std::string_view(mapName), seat, enabled);
    }

    Result<ActionID> ConfigureAction(const ChainInNode* actionChain) noexcept override {
        if (actionChain == nullptr) return Error::NullArgument;

        std::optional<ActionConfig> cfg;
        const Result<void>          chainRes =
            DispatchInChain<ActionConfig>(actionChain, [&](const ActionConfig& inCfg) -> Result<void> {
                cfg = inCfg;
                return {};
            });
        if (!chainRes.HasValue()) return chainRes.error;
        if (!cfg.has_value()) return Error::InvalidArgument;

        const std::string_view mapName(cfg->mapName);
        const std::string_view actionName(cfg->actionName);
        if (mapName.empty() || actionName.empty()) return Error::InvalidArgument;
        if (cfg->bindingCount > 0U && cfg->bindings == nullptr) return Error::InvalidArgument;

        // No HasActionMap pre-check: ConfigureAction already resolves the map and
        // returns a null ActionID when it does not exist, so this is one lookup
        // instead of two and cannot disagree with itself.
        const ActionID action = Inputs().ConfigureAction(*cfg);
        if (!action.Valid()) return Error::InvalidArgument;
        return action;
    }

    Result<void> AddBinding(StringView mapName, ActionID action, const InputBinding& binding) noexcept override {
        if (!Valid(mapName)) return Error::NullArgument;
        if (!Inputs().BindAction(SafeView(mapName), action, binding)) return Error::InvalidArgument;
        return {};
    }

    Result<void> RebindAction(
        StringView mapName, ActionID action, uint32_t slotIndex, const InputBinding& binding) noexcept override {
        if (!Valid(mapName)) return Error::NullArgument;
        if (!Inputs().RebindAction(SafeView(mapName), action, slotIndex, binding)) return Error::InvalidArgument;
        return {};
    }

    bool ClearBindings(StringView mapName, ActionID action) noexcept override {
        return Inputs().ClearActionBindings(std::string_view(mapName), action);
    }

    void SnapshotDefaults() noexcept override {
        Inputs().SnapshotAllDefaults();
    }

    bool ResetActionMapToDefaults(StringView mapName) noexcept override {
        return Inputs().ResetActionMapToDefaults(std::string_view(mapName));
    }

    void ResetAllToDefaults() noexcept override {
        Inputs().ResetAllToDefaults();
    }

    void ConfigureRouting(const ChainInNode* routingChain) noexcept override {
        if (routingChain == nullptr) return;

        std::optional<InputRoutingConfig> cfg;
        const Result<void>                chainRes =
            DispatchInChain<InputRoutingConfig>(routingChain, [&](const InputRoutingConfig& inCfg) -> Result<void> {
                cfg = inCfg;
                return {};
            });
        if (!chainRes.HasValue() || !cfg.has_value()) return;

        Inputs().SetRoutingPolicy(cfg->policy);
        for (size_t seatIdx = 0; seatIdx < kMaxPlayerSeats; ++seatIdx) {
            const PlayerSeat seat {static_cast<uint8_t>(seatIdx)};
            Inputs().SetKeyboardMouseSeat(seat, cfg->keyboardMouseSeatMask.Contains(seat));
        }
    }

    InputRoutingConfig GetRouting() const noexcept override {
        SeatMask mask = SeatMask::None();
        for (size_t seatIdx = 0; seatIdx < kMaxPlayerSeats; ++seatIdx) {
            const PlayerSeat seat {static_cast<uint8_t>(seatIdx)};
            if (Reader().SeatReceivesKeyboardMouse(seat)) {
                mask.Set(seat);
            }
        }
        return InputRoutingConfig {
            .policy                = Reader().RoutingPolicy(),
            .keyboardMouseSeatMask = mask,
        };
    }

    [[nodiscard]] ActionState Action(ActionID id, PlayerSeat seat) const noexcept override {
        return Reader().Action(id, seat);
    }

    // The COM contract is deliberately *physical*: a host asking whether a key is
    // down is asking about the device, not about who currently owns the keyboard.
    // InputReader answers exactly that way, so the two surfaces agree.
    [[nodiscard]] bool KeyDown(KeyCode key, PlayerSeat seat) const noexcept override {
        return Reader().SeatKeyboardMouse(seat).IsKeyDown(key);
    }

    [[nodiscard]] bool KeyPressed(KeyCode key, PlayerSeat seat) const noexcept override {
        return Reader().SeatKeyboardMouse(seat).IsKeyPressed(key);
    }

    [[nodiscard]] bool KeyReleased(KeyCode key, PlayerSeat seat) const noexcept override {
        return Reader().SeatKeyboardMouse(seat).IsKeyReleased(key);
    }

    [[nodiscard]] Axis2DValue MousePosition(PlayerSeat seat) const noexcept override {
        return Axis2DValue {.x = Reader().SeatKeyboardMouse(seat).mouseX, .y = Reader().SeatKeyboardMouse(seat).mouseY};
    }

    [[nodiscard]] Axis2DValue MouseDelta(PlayerSeat seat) const noexcept override {
        return Axis2DValue {.x = Reader().SeatKeyboardMouse(seat).mouseDeltaX, .y = Reader().SeatKeyboardMouse(seat).mouseDeltaY};
    }

    [[nodiscard]] float MouseWheel(PlayerSeat seat) const noexcept override {
        return Reader().SeatKeyboardMouse(seat).mouseWheel;
    }

    [[nodiscard]] InputDeviceKind LastActiveDevice(PlayerSeat seat) const noexcept override {
        return Reader().LastActiveDevice(seat);
    }

    [[nodiscard]] uint32_t ConnectedGamepadCount() const noexcept override {
        return static_cast<uint32_t>(Reader().ConnectedGamepadCount());
    }

    [[nodiscard]] bool GamepadConnected(GamepadSlot slot) const noexcept override {
        return (static_cast<bool>(Reader().Gamepad(slot)) && Reader().Gamepad(slot)->connected);
    }

    [[nodiscard]] bool GamepadButtonDown(GamepadSlot slot, GamepadButton button) const noexcept override {
        return (static_cast<bool>(Reader().Gamepad(slot)) && Reader().Gamepad(slot)->IsButtonDown(button));
    }

    [[nodiscard]] float GamepadAxisValue(GamepadSlot slot, GamepadAxis axis) const noexcept override {
        return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->Axis(axis) : 0.0f);
    }

    [[nodiscard]] PlayerSeat GamepadSeat(GamepadSlot slot) const noexcept override {
        return Reader().GamepadSeat(slot);
    }

    bool AssignGamepadToSeat(GamepadSlot slot, PlayerSeat seat) noexcept override {
        return Inputs().AssignGamepadToSeat(slot, seat);
    }

    [[nodiscard]] bool MouseButtonDown(MouseButton button, PlayerSeat seat) const noexcept override { return Reader().SeatKeyboardMouse(seat).IsMouseButtonDown(button); }
    [[nodiscard]] bool MouseButtonPressed(MouseButton button, PlayerSeat seat) const noexcept override { return Reader().SeatKeyboardMouse(seat).IsMouseButtonPressed(button); }
    [[nodiscard]] bool MouseButtonReleased(MouseButton button, PlayerSeat seat) const noexcept override { return Reader().SeatKeyboardMouse(seat).IsMouseButtonReleased(button); }
    [[nodiscard]] KeyModifiers Modifiers(PlayerSeat seat) const noexcept override { return Reader().SeatKeyboardMouse(seat).Modifiers(); }
    [[nodiscard]] bool HasModifiers(KeyModifiers required, bool exact, PlayerSeat seat) const noexcept override { return Reader().SeatKeyboardMouse(seat).HasModifiers(required, exact); }
    [[nodiscard]] bool GamepadButtonPressed(GamepadSlot slot, GamepadButton button) const noexcept override { return (static_cast<bool>(Reader().Gamepad(slot)) && Reader().Gamepad(slot)->IsButtonPressed(button)); }
    [[nodiscard]] bool GamepadButtonReleased(GamepadSlot slot, GamepadButton button) const noexcept override { return (static_cast<bool>(Reader().Gamepad(slot)) && Reader().Gamepad(slot)->IsButtonReleased(button)); }
    [[nodiscard]] StickSample GamepadLeftStick(GamepadSlot slot) const noexcept override { return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->LeftStick() : StickSample {}); }
    [[nodiscard]] StickSample GamepadRightStick(GamepadSlot slot) const noexcept override { return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->RightStick() : StickSample {}); }
    [[nodiscard]] float GamepadLeftTrigger(GamepadSlot slot) const noexcept override { return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->LeftTrigger() : 0.0f); }
    [[nodiscard]] float GamepadRightTrigger(GamepadSlot slot) const noexcept override { return (static_cast<bool>(Reader().Gamepad(slot)) ? Reader().Gamepad(slot)->RightTrigger() : 0.0f); }
    bool SetGamepadRumble(GamepadSlot slot, const GamepadRumble& rumble) noexcept override {
        return Inputs().SetGamepadRumble(slot, rumble);
    }
    uint32_t RumbleSeat(PlayerSeat seat, const GamepadRumble& rumble) noexcept override {
        return Inputs().RumbleSeat(seat, rumble);
    }
    void StopRumble(GamepadSlot slot) noexcept override { Inputs().StopRumble(slot); }
    void StopAllRumble() noexcept override { Inputs().StopAllRumble(); }
    void BeginBindingCapture(PlayerSeat seat, bool captureAxes, KeyCode cancelKey) noexcept override {
        Inputs().BeginBindingCapture(seat, captureAxes, cancelKey);
    }
    void CancelBindingCapture() noexcept override { Inputs().CancelBindingCapture(); }
    [[nodiscard]] Option<InputBinding> TakeCapturedBinding() noexcept override {
        const auto captured = Inputs().TakeCapturedBinding();
        if (!captured) return std::nullopt;
        return *captured;
    }
    [[nodiscard]] BindingCaptureStatus CaptureStatus() const noexcept override { return Inputs().CaptureStatus(); }
    IArrayView<char>* SerializeBindingsRaw() const noexcept override {
        const auto text = Inputs().SerializeBindings();
        return MakeCharArrayView(text);
    }
    Result<void> DeserializeBindings(StringView text) noexcept override {
        if (text.data == nullptr && text.size != 0) return Error::NullArgument;
        const auto outcome = Inputs().DeserializeBindings(text.size == 0 ? std::string_view {} : std::string_view(text));
        if (!outcome) return outcome.error();
        return {};
    }

private:
  friend class Implements<
      Engine,
      IEngine,
      IGraphicsDevice,
      IEntities,
      ISimulation,
      IAudioDevice,
      IAssetLibrary,
      IActionContext,
      IState,
      IDebugDraw,
      IFramePipeline>;

  ~Engine() {
      m_importers.clear();
      for (const auto& [window, subscription]: m_dropSubscriptions)
          Session().SetWindowFileDropHandler(window, nullptr, nullptr);
  }
    [[nodiscard]] auto FindImporter(std::string_view formatOrPath) const noexcept -> IAssetImporter* {
        const std::string_view token = ExtractFormatToken(formatOrPath);
        if (token.empty()) return nullptr;
        for (auto it = m_importers.rbegin(); it != m_importers.rend(); ++it) {
            IAssetImporter* candidate = it->Get();
            if (candidate == nullptr) continue;
            const StringView fmt = candidate->FormatName();
            if (Valid(fmt) && ImporterMatchesToken(SafeView(fmt), token)) {
                return candidate;
            }
        }
        return nullptr;
    }

    [[nodiscard]] bool WindowExists(WindowID window) const noexcept {
        const auto ids = m_engine->WindowIDs();
        return std::ranges::find(ids, window) != ids.end();
    }
    struct DropSubscription {
        WindowID window;
        FileDropCallback callback;
        void* userdata;
    };
    std::map<WindowID, std::unique_ptr<DropSubscription>> m_dropSubscriptions;

    // The capability accessors are non-const and hand back a fresh facade by
    // value, so a const boundary method still has to ask the engine mutably.
    // The facades are two pointers wide; this is a load, not an allocation.
    //
    // Each is named away from its interface accessor on purpose: Simulation(),
    // Audio(), Assets() and Actions() are already taken by IEngine above, and
    // a member name would hide the engine type of the same spelling.
    [[nodiscard]] auto Session() const noexcept -> KernelSession& {
        return m_engine->Session();
    }

    [[nodiscard]] auto Device() const noexcept -> RenderContext& {
        return m_engine->Render();
    }

    [[nodiscard]] auto Sim() const noexcept -> PhysicsContext& {
        return m_engine->Physics();
    }

    [[nodiscard]] auto Sound() const noexcept -> AudioContext& {
        return m_engine->Audio();
    }

    [[nodiscard]] auto Library() const noexcept -> AssetManager& {
        return m_engine->Assets();
    }

    [[nodiscard]] auto Reader() const noexcept -> const InputContext& {
        return std::as_const(*m_engine).Input();
    }

    [[nodiscard]] auto Inputs() const noexcept -> InputContext& {
        return m_engine->Input();
    }

    struct DeviceLostEntry {
        uint64_t token;
        void (*callback)(void*);
        void* userdata;
    };
    struct DeviceLostListeners {
        std::vector<DeviceLostEntry> entries;
        uint64_t nextToken = 1;
    };
    uint64_t m_nextPrefabGPURevision = 1;
    uint64_t m_nextCreatedMaterialId = 1;
    // Declared before m_engine: members are destroyed in reverse order, so the
    // logger and registry outlive every teardown log line and error record the
    // engine and its session produce.
    Ref<ILogger>                  m_logger;
    Ref<IErrorRegistry>           m_errors;
    std::unique_ptr<ZHLN::Engine> m_engine;
    // The host's provider, kept alive for as long as this facade (and the engine
    // behind it) lives, plus the native adapter the asset manager borrows.
    COM::Ref<COM::IAssetFileProvider>         m_assetFileProvider;
    std::unique_ptr<ZHLN::ComAssetFileSource> m_assetFileSource;
    std::shared_ptr<DeviceLostListeners> m_deviceLostListeners;
    std::vector<Ref<IAssetImporter>> m_importers;
};

void Engine::TraceDiagnostics() const noexcept {
    m_engine->TraceDiagnostics();
}

// --- Factory ----------------------------------------------------------------

auto CreateEngineRaw(
    const ChainInNode* configChain,
    ILogger*           logger,
    IErrorRegistry*    errorRegistry,
    uint64_t           contractHash
) noexcept -> Result<IEngine*> {
    if (contractHash != EngineContractHash()) {
        return Error::LayoutMismatch;
    }
    EngineConfig config {};
    uint32_t     maxFramesPerSecond = 0;

    const Result<void> chainRes =
        DispatchInChain<AppConfig, WindowConfig, RenderConfig, PhysicsConfig>(
            configChain, [&]<typename NodeT>(const NodeT& node) -> Result<void> {
                if constexpr (std::is_same_v<NodeT, AppConfig>) {
                    const std::string_view nameView(node.appName);
                    if (!nameView.empty()) config.appName = node.appName;
                    config.logLevel    = node.logLevel;
                    maxFramesPerSecond = node.maxFramesPerSecond;
                } else if constexpr (std::is_same_v<NodeT, WindowConfig>) {
                    config.width      = node.width;
                    config.height     = node.height;
                    config.fullscreen = node.fullscreen;
                    config.vsync      = node.vsync;
                    config.headless   = node.headless;
                } else if constexpr (std::is_same_v<NodeT, RenderConfig>) {
                    config.validationMode            = node.validationMode;
                    config.enableMeshShading         = node.enableMeshShading;
                    config.enablePipelineBinaries    = node.enablePipelineBinaries;
                    config.initialPipelineBinaryData = std::span<const uint8_t>(node.initialPipelineBinary);
                    config.crashDumpSink             = node.crashDumpSink;
                    config.crashDumpSinkUser         = node.crashDumpSinkUser;
                } else if constexpr (std::is_same_v<NodeT, PhysicsConfig>) {
                    config.physics = node;
                }
                return {};
            });
    if (!chainRes.HasValue()) return chainRes.error;

    config.fpsLimit = maxFramesPerSecond;

    // The logger and registry exist before the engine so startup failures
    // log into the caller's sink and the returned code can be Described by
    // the caller's registry. Defaults are created here when the caller did
    // not supply them; the logger's level honors AppConfig::logLevel.
    Ref<ILoggerHub>     ownedLogger;
    Ref<IErrorRegistry> errors(errorRegistry);
    if (logger == nullptr) {
        // A sink published before this factory ran is a *host* sink: a test
        // framework's capture ring, a harness counter, an app's own writer. It
        // must keep seeing every line -- DeviceLostCount and friends read from
        // it -- but the minted hub must not join it with a console sink behind
        // the host's back: that second stderr sink answers to config.logLevel,
        // not to `ztest -q`'s SetLogLevel(Off), so quiet test runs grew a
        // duplicate copy of every engine line on stderr.
        //
        // So when a host sink is present, the hub disables the default console
        // sink via ConsoleSinkConfig{.enabled = false} and attaches only the
        // host sink adapter via AddSink.
        Ref<ILogger> hostAdapter;
        if (const ZHLN::LogSink previous = ZHLN::GetLogSink(); previous.write != nullptr) {
            auto* adapter = new (std::nothrow) RawSinkLogger(previous);
            if (adapter == nullptr) return ErrorCode(Error::AllocationFailed);
            hostAdapter = Ref<ILogger>::Adopt(adapter);
        }
        auto made = hostAdapter
            ? CreateLogger(config.logLevel, ConsoleSinkConfig {.enabled = false})
            : CreateLogger(config.logLevel);
        if (!made) return made.error();
        if (hostAdapter) {
            if (const auto added = (*made)->AddSink(hostAdapter.Get()); !added.HasValue()) {
                return added.error;
            }
        }
        ownedLogger = std::move(*made);
        logger      = ownedLogger.Get();
    }
    if (errors.Get() == nullptr) {
        auto made = CreateErrorRegistry();
        if (!made) return made.error();
        errors = std::move(*made);
    }

    // The engine is engine-first: it receives the host logger as a plain
    // Layer-0 sink (gate + writer in one value) and never names ILogger. The
    // Refs above keep the COM objects alive for the engine's whole life.
    //
    // That sink becomes the process ambient sink in BOTH cases, so every ambient
    // ZHLN::Log inside Vulkan, Render, Audio and the frame loop lands in the same
    // pipeline as the engine's explicit lines: one format, one level. A minted
    // hub already chained whatever the host had installed (above), so nothing is
    // added behind a caller's back.
    const ZHLN::LogSink ambientSink = ZHLN::LogBridge::ToSink(logger);
    auto created = ZHLN::Engine::Create(config, ambientSink);
    if (!created) return created.error();

    (*created)->SetMaxFramesPerSecond(maxFramesPerSecond);
    (*created)->EmplaceService<EngineConfig>((*created)->Configuration());

    auto* instance = new (std::nothrow) Engine(std::move(*created), Ref<ILogger>(logger), std::move(errors));
    if (instance == nullptr) return ErrorCode(Error::AllocationFailed);
    return static_cast<IEngine*>(instance);
}


auto RenderGraphDump(AAMode mode) noexcept -> StringView {
    const std::string_view dump = ZHLN::GetRenderGraphDump(mode);
    return StringView(dump.data(), dump.size());
}

} // namespace ZHLN::COM
