// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Context.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/Frame.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/GPUPack.hpp"
#include "Render/PresentationState.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/Session.hpp"
#include "Render/TargetManager.hpp"
#include "Zahlen/Math/Camera.hpp"
#include "Zahlen/Math/Matrix.hpp"
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>

namespace ZHLN::Renderer {

namespace {

[[nodiscard]] auto IsShadowCastingLocalLight(const Render::Light& desc) noexcept -> bool {
    return desc.castsShadow && (desc.type == LightType::Point || desc.type == LightType::Spot);
}

[[nodiscard]] auto AcquireShadowTileForLight(
    ShadowAtlas& atlas, uint32_t lightIndex, const Render::Light& desc, const FVec3& viewPos
) noexcept -> int32_t {
    if (!IsShadowCastingLocalLight(desc)) {
        return -1;
    }

    const bool           isPoint = desc.type == LightType::Point;
    ShadowAtlas::Request req {};
    req.key        = ShadowAtlas::MakeLightKey(desc.type, desc.position, desc.intensity, desc.range);
    req.lightIndex = static_cast<int32_t>(lightIndex);
    req.faceCount  = ShadowAtlas::MakeFaceMatrices(desc.position, desc.direction, desc.range, isPoint, desc.outerConeRadians, req.faces);
    req.tile       = ShadowAtlas::TileForDistance((desc.position - viewPos).Length());
    req.position   = desc.position;
    req.range      = (desc.range > 0.0f) ? desc.range : 1000.0f;
    return atlas.Acquire(req).tileBase;
}

} // namespace

void Context::ClearDrawQueues() noexcept {
    _session->frame.queues.Draws().clear();
    _session->frame.queues.CsgDraws().clear();
}

auto Context::PrepareScene(
    const Camera&                  cam,
    const FrameData&               frame,
    const ZHLN::Mat4x4&            shadowProjView,
    std::span<const Render::Light> lights,
    float                          dt
) noexcept -> std::expected<uint64_t, ErrorCode> {
    VkExtent2D  res      = _session->frame.targets.Graph().sceneColor.Extent();
    float       aspect   = (res.height > 0) ? static_cast<float>(res.width) / static_cast<float>(res.height) : 1.777f;
    const auto  sceneVp  = _session->presentation.EffectiveViewport(_session->frame.targets);
    const float vpAspect = (sceneVp.height > 0.0F) ? sceneVp.width / sceneVp.height : aspect;

    const bool projectionValid = vpAspect > 0.0f && std::isfinite(vpAspect) &&
                                 cam.nearZ > 0.0f && std::isfinite(cam.nearZ) &&
                                 cam.farZ > cam.nearZ && std::isfinite(cam.farZ) &&
                                 cam.fov.value > 0.0f && std::isfinite(cam.fov.value);
    if (!projectionValid) {
        return std::unexpected(ScenePrepareError::InvalidProjection);
    }

    const Mat4x4 viewMatrix = cam.GetViewMatrix();
    auto           session = _session->CurrentFrame();
    const auto   lightCount = session.UploadLights(lights, cam.position, viewMatrix);
    if (!lightCount) {
        return std::unexpected(lightCount.error());
    }

    _session->frame.shadowProjView       = shadowProjView;
    _session->frame.view_matrix          = viewMatrix;
    _session->frame.current_view_proj    = frame.viewProj;
    _session->frame.unjittered_view_proj = frame.unjitteredViewProj;
    _session->frame.currentUniforms      = GPUPack::PackFrameData(frame);
    _session->frame.currentDt            = std::clamp(dt, 0.0001f, 0.1f);

    static_assert(TargetManager::kCascades == 4);
    // Match CullingSystem's +-shadowWidth/2 lateral shadow-caster cull box so
    // distant cascades are not stretched across empty distance past culled
    // geometry (and stay synchronized when shadows.width is raised). Fall back
    // to cam.farZ when shadowWidth is unset (e.g. default-initialized FrameData).
    // Pure geometric splits across [logNear, shadowFar] keep screen-space texel
    // density roughly uniform (~[7.2, 17.3, 41.6, 100.0] m for shadowWidth=200,
    // ~2.40x per step, vs ~4.27x across 1000 m).
    constexpr float kLogNearFloor = 3.0f;
    constexpr float kLogNearRatio = 0.08f;
    const float     safeNear      = std::max(cam.nearZ, 1e-4f);
    const float     safeFar       = std::max(cam.farZ, safeNear + 1e-3f);
    const float     cullReach     = (std::isfinite(frame.shadowWidth) && frame.shadowWidth > 0.0f) ? (frame.shadowWidth * 0.5f) : safeFar;
    const float     shadowFar     = std::max(std::min(safeFar, cullReach), safeNear + 1e-3f);
    const float     logNear       = std::min(std::max(safeNear, kLogNearFloor), std::max(safeNear, shadowFar * kLogNearRatio));
    const float     splitHalf     = std::sqrt(shadowFar / logNear);
    const float     splitQuarter  = std::sqrt(splitHalf);
    const FVec4     cascadeSplits {logNear * splitQuarter, logNear * splitHalf, logNear * (splitHalf * splitQuarter), shadowFar};

    FrameUniforms gpuUniforms    = _session->frame.currentUniforms;
    gpuUniforms.screenResolution = {static_cast<float>(res.width), static_cast<float>(res.height)};

    gpuUniforms.lightCount = *lightCount;

    Mat4x4 viewmodelProj      = CreatePerspective(DegF{58.0f}.ToRadians(), aspect, cam.nearZ, cam.farZ);
    gpuUniforms.viewmodelViewProj = viewmodelProj * viewMatrix;
    gpuUniforms.invProj           = Inverse(cam.GetProjectionMatrix(vpAspect));

    gpuUniforms.cascadeSplits   = {cascadeSplits[0], cascadeSplits[1], cascadeSplits[2], cascadeSplits[3]};
    gpuUniforms.sh              = _session->bindings.iblPayload.shCoeffs;
    gpuUniforms.environmentMode = _session->bindings.iblPayload.environmentMode;

    FVec3 sunDir = frame.sunDirection;
    if (sunDir.LengthSquared() > 1e-6f) {
        sunDir = sunDir.Normalized();
    }
    Mat4x4 lightView = CreateLookAt(sunDir * 100.0f, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});

    float tanHalfFov = std::tan((cam.fov * 0.5f).ToRadians().value);

    for (uint32_t i = 0; i < TargetManager::kCascades; ++i) {
        // Extend each cascade past the previous split by the blend-band fraction
        // so sun_shadow_mask.slang can cross-fade smoothly into it even at narrow FOVs.
        float nearDist = safeNear;
        if (i > 0) {
            const float prevSplit = cascadeSplits[i - 1];
            const float prevPrev  = (i > 1) ? cascadeSplits[i - 2] : safeNear;
            nearDist              = prevSplit - Shadow::kCascadeBlendFraction * (prevSplit - prevPrev);
        }
        const float farDist = cascadeSplits[i];

        gpuUniforms.lightSpaceMatrices[i] =
            Shadow::ComputeCascadeLightSpaceMatrix(cam, lightView, sunDir, nearDist, farDist, vpAspect, tanHalfFov, frame.shadowResolution);
    }

    gpuUniforms.nearZ = cam.nearZ;
    gpuUniforms.farZ  = cam.farZ;
    if (gpuUniforms.frameIndex == 0) {
        gpuUniforms.frameIndex            = static_cast<uint32_t>(_session->frame.FrameSerial());
        _session->frame.currentUniforms.frameIndex = gpuUniforms.frameIndex;
    }

    const uint32_t slot = _session->presentation.presenter.frameIndex;
    auto mappedUniforms = _session->frame.frames.frameUniformBuffers[slot].Map(_session->device.allocator);
    if (!mappedUniforms) {
        return std::unexpected(ScenePrepareError::FrameUniformMapFailed);
    }
    std::memcpy(mappedUniforms->Data(), &gpuUniforms, sizeof(FrameUniforms));

    _session->features.clusterBoundsPush = {
        .invProj = gpuUniforms.invProj,
        .nearZ   = cam.nearZ,
        .farZ    = cam.farZ,
    };
    if (!_session->features.clusterBoundsValid || vpAspect != _session->features.lastAspectRatio || cam.fov != _session->features.lastFov || cam.nearZ != _session->features.lastNearZ || cam.farZ != _session->features.lastFarZ) {
        _session->features.lastAspectRatio               = vpAspect;
        _session->features.lastFov                       = cam.fov;
        _session->features.lastNearZ                     = cam.nearZ;
        _session->features.lastFarZ                      = cam.farZ;
        _session->features.clusterBoundsValid            = true;
        _session->frame.frameState.clusterBoundsDirty = true;
    }

    return _session->frame.FrameSerial();
}

void Context::SetGISettings(GISettings settings) noexcept {
    _session->frame.settings.post = settings;
}

auto Frame::UploadLights(std::span<const Render::Light> lights, const FVec3& viewPos, const Mat4x4& viewMatrix) noexcept
    -> std::expected<uint32_t, ErrorCode> {
    const auto clampedLights = lights.first(std::min(lights.size(), size_t {kMaxSceneLights}));
    if (clampedLights.empty()) {
        // Still cycle the atlas so stale cached tiles expire when all lights disappear.
        features.shadowAtlas.BeginFrame();
        features.shadowAtlas.EndFrame();
        return 0u;
    }

    auto mappedLightsBuf = lightStorageBuffers.Map(device.allocator);
    if (!mappedLightsBuf) {
        return std::unexpected(ScenePrepareError::LightBufferMapFailed);
    }

    // Map shadowTileBuffers upfront when any light may emit atlas tiles so a
    // Map() failure aborts before mutating shadowAtlas._cache or GPU buffers.
    const bool hasShadowCaster = std::any_of(clampedLights.begin(), clampedLights.end(), IsShadowCastingLocalLight);
    std::optional<Vk::BufferSpan<ShadowTile>::Mapped> mappedTiles;
    if (hasShadowCaster) {
        auto mapped = shadowTileBuffers.Map(device.allocator);
        if (!mapped) {
            return std::unexpected(ScenePrepareError::ShadowTileBufferMapFailed);
        }
        mappedTiles.emplace(std::move(*mapped));
    }

    features.shadowAtlas.BeginFrame();
    auto* dst = mappedLightsBuf->Data();
    for (size_t i = 0; i < clampedLights.size(); ++i) {
        const int32_t tileBase = AcquireShadowTileForLight(features.shadowAtlas, static_cast<uint32_t>(i), clampedLights[i], viewPos);
        dst[i]                 = GPUPack::PackLight(clampedLights[i], viewMatrix, tileBase);
    }
    features.shadowAtlas.EndFrame();

    if (mappedTiles && features.shadowAtlas.TileCount() > 0) {
        std::memcpy(mappedTiles->Data(), features.shadowAtlas.Tiles().data(), features.shadowAtlas.TileCount() * sizeof(ShadowTile));
    }
    return static_cast<uint32_t>(clampedLights.size());
}

} // namespace ZHLN::Renderer
