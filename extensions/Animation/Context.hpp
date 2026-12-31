// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Animation/ID.hpp>
#include <Animation/PrefabRig.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/ITaskSystem.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/Optional.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Render/SkeletalAnimation.hpp>
#include <cstdint>
#include <memory>
#include <span>

namespace ZHLN {
struct IAssetLibrary;
struct IImmediateDraw;
struct IEngine;
struct IEntities;
struct IGraphicsDevice;
struct ISimulation; // namespace COM

namespace Animation {

struct PlaybackConfig {
    PrefabID prefabAsset {};
    int32_t trackIndex    = -1;
    float   trackTime     = 0.0f;
    float   playbackSpeed = 1.0f;
    float   blendDuration = 0.15f;
    bool    loop          = true;
    bool    finished      = false;
};

struct PlaybackState {
    float trackTime = 0.0f;
    bool  finished  = false;
};

struct MorphSample {
    uint32_t    activeCount = 0;
    ZHLN::FVec4 weights     = {0.0f, 0.0f, 0.0f, 0.0f};
};

struct SkeletonBinding {
    uint32_t skeletonIndex = 0;
    uint32_t jointOffset   = 0;
    bool     hasRagdoll    = false;
};

struct IKChain {
    int32_t upperNodeIndex    = -1;
    int32_t lowerNodeIndex    = -1;
    int32_t endNodeIndex      = -1;
    FVec3   targetPosition    = FVec3::Zero();
    Quat    targetRotation    = Quat::Identity();
    FVec3   poleVector        = {0.0f, -1.0f, 0.0f};
    float   weight            = 1.0f;
    bool    orientEndEffector = true;
};

struct PoseUploadCallback {
    void* user = nullptr;
    void (*uploadPalette)(void* user, uint32_t jointOffset, std::span<const Mat4x4> joints)   = nullptr;
    void (*uploadKinematic)(void* user, uint32_t jointOffset, std::span<const Mat4x4> joints) = nullptr;
};

class ZHLN_STATIC_API Context {
  public:
    Context();
    explicit Context(COM::Ref<ILogger> logger, COM::Ref<ITaskSystem> tasks = {});
    ~Context() noexcept;

    Context(const Context&)                    = delete;
    auto operator=(const Context&) -> Context& = delete;
    Context(Context&&) noexcept;
    auto operator=(Context&&) noexcept -> Context&;

    [[nodiscard]] auto Create(PrefabID prefabAsset) -> AnimationID;
    void               Destroy(std::span<const AnimationID> handles) noexcept;
    void               Clear() noexcept;
    [[nodiscard]] auto Valid(AnimationID handle) const noexcept -> bool;
    [[nodiscard]] auto ActiveCount() const noexcept -> size_t;
    void               Manage(AnimationID handle);
    void               CollectManaged(std::span<const AnimationID> retained);

    void Sync(AnimationID handle, const PlaybackConfig& config) noexcept;
    void BindSkeletons(AnimationID handle, std::span<const SkeletonBinding> bindings) noexcept;
    void SetIKChains(AnimationID handle, std::span<const IKChain> chains) noexcept;
    void SuppressPaletteUpload(AnimationID handle) noexcept;

    void                           CacheRig(PrefabID id, PrefabRig rig);
    void                           InvalidateRigs() noexcept;
    [[nodiscard]] auto             ResolveRig(const IAssetLibrary* assets, PrefabID id) -> const PrefabRig*;
    [[nodiscard]] auto             TaskSystem() const noexcept -> const ITaskSystem*;

    void Step(
        float                     dt,
        const IAssetLibrary* assets     = nullptr,
        IGraphicsDevice*     graphics   = nullptr,
        ISimulation*         simulation = nullptr,
        PoseUploadCallback        sink       = {});

    [[nodiscard]] auto Playback(AnimationID handle) const noexcept -> ZHLN::Optional<PlaybackState>;
    [[nodiscard]] auto Morph(AnimationID handle, uint32_t nodeIndex) const noexcept -> ZHLN::Optional<MorphSample>;
    [[nodiscard]] auto RigidNode(AnimationID handle, uint32_t nodeIndex) const noexcept -> ZHLN::Optional<TransformParts>;
    [[nodiscard]] auto LocalPose(AnimationID handle) const noexcept -> std::span<const Mat4x4>;
    [[nodiscard]] auto ModelPose(AnimationID handle) const noexcept -> std::span<const Mat4x4>;

  private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace Animation
} // namespace ZHLN
