// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Render-owned scene components.
//
// Meshes, materials, lights, cameras, particles, decals and volumetrics: every
// component whose fields are consumed by a render pass, and whose ids the render
// device must be told about before they change. Shapes that name how geometry is
// drawn (ShapeKind, the bake-ownership bits) are in Render/SceneValues.hpp so a
// light-bake tool can include the vocabulary without the components.

#include <Zahlen/Asset/AssetID.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/ParticleEmitter.hpp> // the emitter parameters, not the shader's struct
#include <Zahlen/Render/SceneValues.hpp>
#include <Zahlen/Render/Types.hpp>
#include <array>
#include <cstdint>
#include <type_traits>

namespace ZHLN {

struct RenderComponents {

struct PBRComponent {
    float roughness = 0.5f;
    float metallic  = 0.0f;
};

// Per-entity ambient cube (see DrawParams::ambientCube). Presence enables the
// cube term in the material shader for this entity's mesh parts.
struct AmbientCubeComponent {
    std::array<ZHLN::FVec4, 6> cube {};
};

struct MeshComponent {
    // The buffers this entity draws, owned by whoever uploaded them. There is no
    // asset key: an entity with valid buffers draws, one without does not.
    MeshBuffers  buffers {};
    AssetID      meshAsset {};
    MaterialID   materialAsset {};
    float        cullRadius    = 1.0f;
    ZHLN::FVec3 localCenter   = {};
    DrawFlags    flags         = DrawFlags::None;
    int32_t      nodeIndex     = -1;
};

struct SkeletalMeshComponent {
    uint32_t jointOffset        = 0;
    uint32_t jointCount         = 0; // number of palette joints allocated for this mesh
    int32_t  skeletonIndex      = -1;
    BufferID skinnedScratch {};
    uint32_t scratchVertexCount = 0;
};

struct MorphTargetComponent {
    uint32_t    offset      = 0;   // offset into the morph delta palette (floats)
    uint32_t    morphDeltaCount = 0; // number of vec4 delta slots allocated at offset (owned by prefab cache)
    uint32_t    activeCount = 0;
    ZHLN::FVec4 weights    = {0.0f, 0.0f, 0.0f, 0.0f}; // literally the four lanes DrawParams carries
};

struct LODComponent {
    static constexpr size_t MAX_LODS = 4;
    struct Level {
        MeshBuffers buffers {};
        float       distance = 0.0f;
    };
    std::array<Level, MAX_LODS> levels;
    uint8_t                     count      = 0;
    uint8_t                     currentLOD = 0;
};

// The camera -- pose, optics, and the entity that carries them -- is world
// data. The engine owns no camera of its own and hands out no accessor for
// this one: a camera entity carries it, and callers resolve it from the
// registry like any other component.
// The camera itself, flattened: authored pose + optics only. Renderer-
// derived per-frame matrices live in the renderer's camera-frame cache
// (RenderContext), never in this component, so hosts author exactly these
// six fields and nothing else. All operations are inline; the component
// stays standard-layout and trivially copyable.
struct CameraComponent {
    FVec3 position = {0.0f, 2.0f, 10.0f};
    DegF  yaw      {-90.0f};
    DegF  pitch    {0.0f};
    DegF  fov      {45.0f};
    float nearZ    = 0.1f;
    float farZ     = 1000.0f;

    // The const getters delegate to the math twin so the camera math
    // lives in exactly one place (Math/Camera.hpp).
    [[nodiscard]] auto Forward() const noexcept -> FVec3 {
        return ToCamera().Forward();
    }

    [[nodiscard]] auto Right() const noexcept -> FVec3 {
        return ToCamera().Right();
    }

    [[nodiscard]] auto Up() const noexcept -> FVec3 {
        return ToCamera().Up();
    }

    [[nodiscard]] auto GetViewMatrix() const -> Mat4x4 {
        return ToCamera().GetViewMatrix();
    }

    [[nodiscard]] auto GetProjectionMatrix(float aspectRatio) const -> Mat4x4 {
        return ToCamera().GetProjectionMatrix(aspectRatio);
    }

    void SetPose(FVec3 newPosition, DegF newYaw, DegF newPitch) noexcept {
        position = newPosition;
        yaw      = newYaw;
        pitch    = newPitch.Clamped(DegF {-89.0F}, DegF {89.0F});
    }

    void Rotate(DegF deltaYaw, DegF deltaPitch) noexcept {
        yaw += deltaYaw;
        pitch = (pitch + deltaPitch).Clamped(DegF {-89.0F}, DegF {89.0F});
    }

    // Orients the camera along a direction vector (position unchanged).
    void SetDirection(FVec3 direction) noexcept {
        const float lenSq = direction.LengthSquared();
        if (lenSq <= 1e-12F) {
            return;
        }
        const FVec3 dir = direction / std::sqrt(lenSq);
        pitch           = RadF {std::asin(std::clamp(dir.y, -1.0F, 1.0F))}.ToDegrees().Clamped(DegF {-89.0F}, DegF {89.0F});
        const float horizSq = (dir.x * dir.x) + (dir.z * dir.z);
        if (horizSq > 1e-12F) {
            yaw = RadF {std::atan2(dir.z, dir.x)}.ToDegrees();
        }
    }

    void LookAt(FVec3 target) noexcept {
        SetDirection(target - position);
    }

    void SetOptics(DegF newFov, float newNearZ, float newFarZ) noexcept {
        fov   = newFov.Clamped(DegF {1.0F}, DegF {179.0F});
        nearZ = std::max(newNearZ, 0.001F);
        farZ  = std::max(newFarZ, nearZ + 0.001F);
    }

    // The math-side twin of this component (identical authored fields).
    [[nodiscard]] constexpr auto ToCamera() const noexcept -> Camera {
        return Camera {.position = position, .yaw = yaw, .pitch = pitch, .fov = fov, .nearZ = nearZ, .farZ = farZ};
    }
};
static_assert(std::is_standard_layout_v<CameraComponent> && std::is_trivially_copyable_v<CameraComponent>);

struct EnvironmentMapComponent {
    // Key for linear pixels supplied through AssetManager; not a file path
    // that RenderSystem will read or decode.
    ZHLN::String256 source;
    int             renderSkybox = 0;
};

struct LightComponent {
    LightType    type;
    ZHLN::FVec3 color     = {};
    float        intensity = 0.0f;
    float        radius    = 0.0f;
    ZHLN::FVec3 direction = {};
    float        range     = 0.0f;
    ZHLN::Mat4x4  points    = ZHLN::Mat4x4::Identity();
    uint32_t     twoSided  = 0;
    // Asks the shadow atlas for a tile. How many lights get one is not
    // capped here: the atlas sub-allocates from one depth image and steps
    // a light's tile resolution down with distance instead of switching
    // its shadows off at a hard budget.
    bool castsShadow = false;
    // Spot cone angles in radians from the axis (0 = no authored cone:
    // the packer emits the -1/-1 "full sphere" sentinel instead).
    float innerConeRadians = 0.0f;
    float outerConeRadians = 0.0f;
    // Geometry-derived light (a BSP emissive-surface proxy). See
    // Scene::Light::pinned: LightingSystem publishes these first so the
    // renderer's scene-light budget cannot discard them.
    bool pinned = false;
    // The map compiler baked this light into the map's lightmaps. See
    // Scene::Light::baked: the light still runs live for unbaked geometry,
    // but deferred shading withholds what the bake already owns there.
    // Scene::kBakeOwnsNone / Scene::kBakeOwnsDiffuse / Scene::kBakeOwnsAll.
    uint32_t baked = 0;
};

// Particle components are authoring/runtime data only. Persistent simulation
// buffers are renderer-owned and keyed by the emitter entity's packed ID.
struct ParticleEmitterComponent {
    Particles::Emitter params;
    TextureID           textureAsset {};
    uint32_t            maxParticles   = 65536;
    bool                active         = true;
    bool                attachToCamera = false;
    // Additive blending is presentation, not physics: it rides the submit call
    // rather than the emitter's parameters, the way DrawBillboards takes it.
    bool additive = false;
};

struct MeshParticleEmitterComponent {
    MeshBuffers             buffers {};
    MaterialID              materialAsset {};
    uint32_t                maxParticles  = 128;
    bool                    active        = true;
    Particles::MeshEmitter params;
};

struct DecalComponent {
    TextureID albedoMap {};
    TextureID normalMap {};
    float     roughness = 0.5f;
    float     metallic  = 0.0f;
};

// Attached to a cutter entity (typically DrawFlags::Hidden) that applies
// a boolean CSG operation against `target` using this entity's own
// MeshComponent / WorldTransformComponent / SkeletalMeshComponent.
struct CSGCutterComponent {
    Entity       target {};
    CSGOperation operation = CSGOperation::Difference;
};

struct VolumetricFogComponent {
    float        density         = 0.02f;
    float        heightFalloff   = 0.035f;
    float        heightOffset    = 0.0f;
    float        anisotropy      = 0.5f;
    ZHLN::FVec3 scatteringColor = {0.91f, 0.95f, 1.0f};
    ZHLN::FVec3 absorptionColor = {0.015f, 0.015f, 0.015f};
    ZHLN::FVec3 emissiveColor   = {};
    float        noiseScale      = 0.035f;
    float        noiseSpeed      = 1.0f;
    float        noiseIntensity  = 0.5f;
    uint32_t     enableNoise     = 1;
};

// Which analytic shape the volume test uses. Box is the cheap one; Sphere costs a
// distance test per step but needs no oriented-extent transform.
enum class VolumetricVolumeType : uint32_t { Box = 0, Sphere = 1 };

struct VolumetricVolumeComponent {
    VolumetricVolumeType type       = VolumetricVolumeType::Box;
    ZHLN::FVec3         extents    = {5.0f, 5.0f, 5.0f};
    float                density    = 0.1f;
    ZHLN::FVec3         color      = {1.0f, 1.0f, 1.0f};
    ZHLN::FVec3         emissive   = {};
    float                anisotropy = 0.5f;
    float                blendEdge  = 0.2f;
};

};
} // namespace ZHLN
