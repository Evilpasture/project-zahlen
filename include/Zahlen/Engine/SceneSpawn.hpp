// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Engine/SceneSpawn.hpp
//
// Composing a scene primitive out of the pieces a caller already holds. Two
// steps, and this header is both of them: upload the streams into buffers,
// then compose the entity out of those buffers. The entity carries the
// MeshBuffers it draws, so there is no key, no cache and no registry between
// the caller that uploaded the geometry and the frame that draws it -- the
// alternative was an AssetID -> MeshID alias with a lifetime nobody could
// state, and it is gone.
//
// Everything here is inline, in this header, compiled into the calling
// translation unit: it holds no library symbol, the engine does not call it,
// and it cannot be used to sneak geometry into the library. The upload is
// <Zahlen/Render/MeshUpload.hpp>, which is the same eight CreateBuffer calls
// any importer makes.
//
// The geometry itself comes from <Zahlen/Render/GeometryPrimitives.hpp>, which
// is pure CPU and dependency-free; nothing in this header invents vertices. A
// caller that already has streams (an importer, a sculptor, a network mirror)
// never touches this header at all -- it uploads what it decoded and composes
// the entity itself, and that is the whole point of the invariant.
//
// Materials are different and stay keyed: appearance is a value the device
// deduplicates under a content hash, and a material handle is a lifetime the
// device owns. Geometry has no such problem once it is a buffer set.

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ISimulation.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Physics/PhysicsShapes.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/GeometryPrimitives.hpp>
#include <Zahlen/Render/MeshUpload.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Render/Types.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string_view>
#include <vector>

namespace ZHLN::SceneSpawn {

// The three seams a primitive needs. Null members are a miss, not a crash: a
// headless session without a simulation still spawns visuals.
struct Ctx {
    COM::IEntities*       entities   = nullptr;
    COM::IGraphicsDevice* graphics   = nullptr;
    COM::ISimulation*     simulation = nullptr;
};

[[nodiscard]] inline auto CtxOf(COM::IEngine& engine) noexcept -> Ctx {
    return Ctx {
        .entities   = engine.Entities(),
        .graphics   = engine.Graphics(),
        .simulation = engine.Simulation(),
    };
}

[[nodiscard]] inline bool Usable(const Ctx& ctx) noexcept {
    return ctx.entities != nullptr && ctx.graphics != nullptr;
}

// Helpers the rest of this header needs, and that a caller writing its own
// composition needs for the same reasons. They are public because they are not
// pretending to be private: a header-only namespace has no translation unit of
// its own to hide in, so a nested one here would only claim an encapsulation it
// cannot have.

// The bit pattern of a float is what a content key has to be built from, so
// -0.0 is folded onto +0.0: one material, one key, whichever way zero was
// written.
[[nodiscard]] inline auto ScalarBits(float value) noexcept -> std::size_t {
    return static_cast<std::size_t>(std::bit_cast<uint32_t>(value == 0.0f ? 0.0f : value));
}

// A pose's translation as the single-precision vector a transform component
// holds. Narrowing is the pose's own business, not this header's.
[[nodiscard]] inline auto LocalPosition(const Physics::Pose& pose) noexcept -> FVec3 {
    return FVec3 {
        static_cast<float>(pose.position.x),
        static_cast<float>(pose.position.y),
        static_cast<float>(pose.position.z),
    };
}

// The largest absolute scale component: the factor a cull radius grows by, and
// the one number that says how much bigger than its geometry an entity is.
[[nodiscard]] inline auto MaxScale(const Physics::Pose& pose) noexcept -> float {
    const float sx  = pose.scale.x < 0.0f ? -pose.scale.x : pose.scale.x;
    const float sy  = pose.scale.y < 0.0f ? -pose.scale.y : pose.scale.y;
    const float sz  = pose.scale.z < 0.0f ? -pose.scale.z : pose.scale.z;
    float       max = sx > sy ? sx : sy;
    return sz > max ? sz : max;
}

// A cache key for a material described inline. Same appearance, same material.
[[nodiscard]] inline auto KeyOfMaterial(const COM::MaterialConfig& material) -> MaterialID {
    std::size_t seed = static_cast<std::size_t>(Hash64("ZHLN::SceneMaterial::v1"));
    HashCombine(seed, ScalarBits(material.baseColor.x));
    HashCombine(seed, ScalarBits(material.baseColor.y));
    HashCombine(seed, ScalarBits(material.baseColor.z));
    HashCombine(seed, ScalarBits(material.baseColor.w));
    HashCombine(seed, ScalarBits(material.emissive.x));
    HashCombine(seed, ScalarBits(material.emissive.y));
    HashCombine(seed, ScalarBits(material.emissive.z));
    HashCombine(seed, ScalarBits(material.roughness));
    HashCombine(seed, ScalarBits(material.metallic));
    HashCombine(seed, static_cast<std::size_t>(material.alphaMode));
    HashCombine(seed, static_cast<std::size_t>(material.unlit ? 1U : 0U));
    HashCombine(seed, static_cast<std::size_t>(material.doubleSided ? 1U : 0U));
    return MaterialID {static_cast<uint64_t>(seed)};
}

// Registers an inline material under its content key, once. Returns an invalid
// MaterialID when the device refuses it, which the caller reports as a miss.
[[nodiscard]] inline auto EnsureMaterial(Ctx ctx, const COM::MaterialConfig& material) -> MaterialID {
    if (ctx.graphics == nullptr) {
        return MaterialID {};
    }
    const MaterialID key = KeyOfMaterial(material);
    if (ctx.graphics->GetMaterial(key).HasValue()) {
        return key;
    }
    if (!ctx.graphics->RegisterMaterial(key, COM::InChain(material)).HasValue()) {
        return MaterialID {};
    }
    return key;
}

// Uploads a generated MeshData and hands back the buffers. The caller owns the
// result and destroys it with MeshUpload::Destroy; nothing here remembers it.
[[nodiscard]] inline auto Upload(const Ctx& ctx, const GeometryPrimitives::MeshData& mesh, bool buildBLAS = false) -> MeshBuffers {
    if (ctx.graphics == nullptr || mesh.Empty()) {
        return {};
    }
    return MeshUpload::Upload(
        *ctx.graphics,
        MeshUpload::Streams::Indexed32(mesh.positions, mesh.indices, mesh.tangentFrames, mesh.surfaces),
        MeshUpload::Options {.buildBLAS = buildBLAS}
    );
}

// What a scene wants to say about where and how a primitive sits. `cullRadius`
// below zero asks for the radius the geometry implies.
struct MeshOptions {
    Physics::Pose          pose {};
    Physics::DynamicMotion motion {};
    DrawFlags              flags      = DrawFlags::None;
    float                  cullRadius = -1.0f;
    // A ray-traceable primitive costs a BLAS build. Off unless the scene says
    // otherwise, because most scene geometry is never traced.
    bool buildBLAS = false;
};

[[nodiscard]] inline auto CullRadiusOf(const GeometryPrimitives::MeshData& mesh, const MeshOptions& options) noexcept -> float {
    if (options.cullRadius >= 0.0f) {
        return options.cullRadius;
    }
    return mesh.BoundsRadius() * MaxScale(options.pose);
}

// Composes an entity that draws `buffers` and nothing else: name, transform,
// world transform, the buffer set, PBR mirrors of the material. The set is
// copied onto the component, not referenced, so the caller keeps ownership and
// the frame that draws it looks nothing up.
[[nodiscard]] inline auto Compose(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const MeshOptions& options, MaterialID material
) -> Entity {
    if (!Usable(ctx) || !material.IsValid() || !buffers.Valid()) {
        return Entity {};
    }
    float roughness = 0.5f;
    float metallic  = 0.0f;
    if (const auto found = ctx.graphics->GetMaterial(material); found.HasValue()) {
        roughness = found.Value().roughness;
        metallic  = found.Value().metallic;
    }
    const FVec3  position = LocalPosition(options.pose);
    const Mat4x4 world    = ComposeTransform(position, options.pose.rotation, options.pose.scale);
    return ctx.entities->Spawn(
        Components::NameComponent {.name = String64("Primitive")},
        Components::TransformComponent {.position = position, .rotation = options.pose.rotation, .scale = options.pose.scale},
        Components::WorldTransformComponent {.world = world, .previous = world},
        Components::MeshComponent {
            .buffers       = buffers,
            .materialAsset = material,
            .cullRadius    = cullRadius,
            .flags         = options.flags,
        },
        Components::PBRComponent {.roughness = roughness, .metallic = metallic}
    );
}

[[nodiscard]] inline auto Compose(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const MeshOptions& options, const COM::MaterialConfig& material
) -> Entity {
    return Compose(ctx, buffers, cullRadius, options, EnsureMaterial(ctx, material));
}

// The one-shot form: upload this geometry, then compose. A scene that spawns
// twenty copies of one box should upload once and use the buffer form below
// twenty times -- uploading per entity is a choice, not a default this header
// forces on anybody.
[[nodiscard]] inline auto Visual(Ctx ctx, const GeometryPrimitives::MeshData& mesh, const MeshOptions& options, MaterialID material) -> Entity {
    if (!Usable(ctx)) {
        return Entity {};
    }
    const MeshBuffers buffers = Upload(ctx, mesh, options.buildBLAS);
    if (!buffers.Valid()) {
        return Entity {};
    }
    return Compose(ctx, buffers, CullRadiusOf(mesh, options), options, material);
}

[[nodiscard]] inline auto Visual(Ctx ctx, const GeometryPrimitives::MeshData& mesh, const MeshOptions& options, const COM::MaterialConfig& material) -> Entity {
    return Visual(ctx, mesh, options, EnsureMaterial(ctx, material));
}

[[nodiscard]] inline auto Visual(Ctx ctx, const MeshBuffers& buffers, float cullRadius, const MeshOptions& options, MaterialID material) -> Entity {
    return Compose(ctx, buffers, cullRadius, options, material);
}

[[nodiscard]] inline auto Visual(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const MeshOptions& options, const COM::MaterialConfig& material
) -> Entity {
    return Compose(ctx, buffers, cullRadius, options, EnsureMaterial(ctx, material));
}

// Every body verb comes in the same two forms: one that uploads a MeshData and
// composes in a single call, and one that hangs a body on buffers the caller
// already uploaded. The second exists because a scene that reuses geometry
// should reuse the upload too.
template <Physics::StaticShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Static(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    Entity entity = Compose(ctx, buffers, cullRadius, options, material);
    if (!entity.IsValid()) {
        return entity;
    }
    if (ctx.simulation == nullptr) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    const auto body = ctx.simulation->CreateStaticBody(shape, options.pose, modifiers...);
    if (!body.HasValue()) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    ctx.entities->Attach(entity, Components::StaticBodyComponent {.bodyID = body.Value()});
    return entity;
}

template <Physics::StaticShape Shape>
[[nodiscard]] inline auto Static(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, const COM::MaterialConfig& material
) -> Entity {
    return Static(ctx, buffers, cullRadius, shape, options, EnsureMaterial(ctx, material));
}

template <Physics::StaticShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Static(
    Ctx ctx, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    if (!Usable(ctx)) {
        return Entity {};
    }
    const MeshBuffers buffers = Upload(ctx, mesh, options.buildBLAS);
    if (!buffers.Valid()) {
        return Entity {};
    }
    return Static(ctx, buffers, CullRadiusOf(mesh, options), shape, options, material, modifiers...);
}

template <Physics::StaticShape Shape>
[[nodiscard]] inline auto Static(
    Ctx ctx, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options, const COM::MaterialConfig& material
) -> Entity {
    return Static(ctx, mesh, shape, options, EnsureMaterial(ctx, material));
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Dynamic(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    Entity entity = Compose(ctx, buffers, cullRadius, options, material);
    if (!entity.IsValid()) {
        return entity;
    }
    if (ctx.simulation == nullptr) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    const auto body = ctx.simulation->CreateDynamicBody(shape, options.pose, options.motion, modifiers...);
    if (!body.HasValue()) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    ctx.entities->Attach(entity, Components::DynamicBodyComponent {.bodyID = body.Value()});
    return entity;
}

template <Physics::DynamicShape Shape>
[[nodiscard]] inline auto Dynamic(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, const COM::MaterialConfig& material
) -> Entity {
    return Dynamic(ctx, buffers, cullRadius, shape, options, EnsureMaterial(ctx, material));
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Dynamic(
    Ctx ctx, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    if (!Usable(ctx)) {
        return Entity {};
    }
    const MeshBuffers buffers = Upload(ctx, mesh, options.buildBLAS);
    if (!buffers.Valid()) {
        return Entity {};
    }
    return Dynamic(ctx, buffers, CullRadiusOf(mesh, options), shape, options, material, modifiers...);
}

template <Physics::DynamicShape Shape>
[[nodiscard]] inline auto Dynamic(
    Ctx ctx, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options, const COM::MaterialConfig& material
) -> Entity {
    return Dynamic(ctx, mesh, shape, options, EnsureMaterial(ctx, material));
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Kinematic(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    Entity entity = Compose(ctx, buffers, cullRadius, options, material);
    if (!entity.IsValid()) {
        return entity;
    }
    if (ctx.simulation == nullptr) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    const auto body = ctx.simulation->CreateKinematicBody(shape, options.pose, modifiers...);
    if (!body.HasValue()) {
        ctx.entities->Despawn(entity);
        return Entity {};
    }
    ctx.entities->Attach(entity, Components::KinematicBodyComponent {.bodyID = body.Value()});
    return entity;
}

template <Physics::DynamicShape Shape>
[[nodiscard]] inline auto Kinematic(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, const MeshOptions& options, const COM::MaterialConfig& material
) -> Entity {
    return Kinematic(ctx, buffers, cullRadius, shape, options, EnsureMaterial(ctx, material));
}

template <Physics::DynamicShape Shape, typename... Modifiers>
[[nodiscard]] inline auto Kinematic(
    Ctx ctx, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options, MaterialID material,
    const Modifiers&... modifiers
) -> Entity {
    if (!Usable(ctx)) {
        return Entity {};
    }
    const MeshBuffers buffers = Upload(ctx, mesh, options.buildBLAS);
    if (!buffers.Valid()) {
        return Entity {};
    }
    return Kinematic(ctx, buffers, CullRadiusOf(mesh, options), shape, options, material, modifiers...);
}

template <Physics::DynamicShape Shape>
[[nodiscard]] inline auto Kinematic(
    Ctx ctx, const GeometryPrimitives::MeshData& mesh, const Shape& shape, const MeshOptions& options, const COM::MaterialConfig& material
) -> Entity {
    return Kinematic(ctx, mesh, shape, options, EnsureMaterial(ctx, material));
}

// Which body a scene asks for, as a value instead of a template argument. Only
// shapes that can be either a static or a moving body take this path; a plane
// is static or nothing, and says so at its call site.
enum class BodyRole : uint8_t {
    None = 0,
    Static,
    Dynamic,
    Kinematic,
};

template <typename Shape>
    requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
[[nodiscard]] inline auto Any(
    Ctx ctx, const MeshBuffers& buffers, float cullRadius, const Shape& shape, BodyRole role, const MeshOptions& options, MaterialID material
) -> Entity {
    switch (role) {
        case BodyRole::None:
            return Compose(ctx, buffers, cullRadius, options, material);
        case BodyRole::Static:
            return Static(ctx, buffers, cullRadius, shape, options, material);
        case BodyRole::Dynamic:
            return Dynamic(ctx, buffers, cullRadius, shape, options, material);
        case BodyRole::Kinematic:
            return Kinematic(ctx, buffers, cullRadius, shape, options, material);
    }
    return Entity {};
}

template <typename Shape>
    requires Physics::StaticShape<Shape> && Physics::DynamicShape<Shape>
[[nodiscard]] inline auto Any(
    Ctx ctx, const GeometryPrimitives::MeshData& mesh, const Shape& shape, BodyRole role, const MeshOptions& options, MaterialID material
) -> Entity {
    if (!Usable(ctx)) {
        return Entity {};
    }
    const MeshBuffers buffers = Upload(ctx, mesh, options.buildBLAS);
    if (!buffers.Valid()) {
        return Entity {};
    }
    return Any(ctx, buffers, CullRadiusOf(mesh, options), shape, role, options, material);
}

} // namespace ZHLN::SceneSpawn
