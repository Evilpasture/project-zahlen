// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Zahlen/Math/Camera.hpp"
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include "Zahlen/Math/Matrix.hpp"
#include "Render/GPUPack.hpp"
#include "Render/Internal.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <span>

namespace ZHLN::Renderer {

void Context::ClearDrawQueues() noexcept {
    _impl->queues.Draws().clear();
    _impl->queues.CsgDraws().clear();
}

auto Context::PrepareScene(
    const Camera&                  cam,
    const FrameData&               frame,
    const ZHLN::Mat4x4&            shadowProjView,
    std::span<const Render::Light> lights,
    float                          dt
) noexcept -> std::expected<uint64_t, ErrorCode> {
    VkExtent2D  res      = _impl->graphResources.sceneColor.extent;
    float       aspect   = (res.height > 0) ? static_cast<float>(res.width) / static_cast<float>(res.height) : 1.777f;
    const auto  sceneVp  = _impl->EffectiveViewport();
    const float vpAspect = (sceneVp.height > 0.0F) ? sceneVp.width / sceneVp.height : aspect;

    const bool projectionValid = vpAspect > 0.0f && std::isfinite(vpAspect) &&
                                 cam.nearZ > 0.0f && std::isfinite(cam.nearZ) &&
                                 cam.farZ > cam.nearZ && std::isfinite(cam.farZ) &&
                                 cam.fov.value > 0.0f && std::isfinite(cam.fov.value);
    if (!projectionValid) {
        return std::unexpected(ScenePrepareError::InvalidProjection);
    }

    _impl->shadowProjView       = shadowProjView;
    _impl->view_matrix          = cam.GetViewMatrix();
    _impl->current_view_proj    = frame.viewProj;
    _impl->unjittered_view_proj = frame.unjitteredViewProj;
    _impl->currentUniforms      = GPUPack::PackFrameData(frame);
    _impl->currentDt            = std::clamp(dt, 0.0001f, 0.1f);

    _impl->submittedLights.assign(lights.begin(), lights.first(std::min(lights.size(), size_t {kMaxSceneLights})).end());
    if (auto uploaded = _impl->UploadSubmittedLights(cam); !uploaded) {
        return std::unexpected(uploaded.error());
    }

    static_assert(Context::Impl::NUM_CASCADES == 4);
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

    FrameUniforms gpuUniforms    = _impl->currentUniforms;
    gpuUniforms.screenResolution = {static_cast<float>(res.width), static_cast<float>(res.height)};

    gpuUniforms.lightCount = _impl->packedLightCount;

    Mat4x4 viewmodelProj      = CreatePerspective(DegF{58.0f}.ToRadians(), aspect, cam.nearZ, cam.farZ);
    gpuUniforms.viewmodelViewProj = viewmodelProj * cam.GetViewMatrix();
    gpuUniforms.invProj           = Inverse(cam.GetProjectionMatrix(vpAspect));

    gpuUniforms.cascadeSplits   = {cascadeSplits[0], cascadeSplits[1], cascadeSplits[2], cascadeSplits[3]};
    gpuUniforms.sh              = _impl->iblPayload.shCoeffs;
    gpuUniforms.environmentMode = _impl->iblPayload.environmentMode;

    FVec3 sunDir = frame.sunDirection;
    if (sunDir.LengthSquared() > 1e-6f) {
        sunDir = sunDir.Normalized();
    }
    Mat4x4 lightView = CreateLookAt(sunDir * 100.0f, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});

    float tanHalfFov = std::tan((cam.fov * 0.5f).ToRadians().value);

    for (uint32_t i = 0; i < Context::Impl::NUM_CASCADES; ++i) {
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
        gpuUniforms.frameIndex            = static_cast<uint32_t>(_impl->frameSerial);
        _impl->currentUniforms.frameIndex = gpuUniforms.frameIndex;
    }

    const uint32_t slot = _impl->presenter.frameIndex;
    auto mappedUniforms = _impl->frames.frameUniformBuffers[slot].Map(_impl->allocator);
    if (!mappedUniforms) {
        return std::unexpected(ScenePrepareError::FrameUniformMapFailed);
    }
    std::memcpy(mappedUniforms->Data(), &gpuUniforms, sizeof(FrameUniforms));

    _impl->clusterBoundsPush = {
        .invProj = gpuUniforms.invProj,
        .nearZ   = cam.nearZ,
        .farZ    = cam.farZ,
    };
    if (!_impl->clusterBoundsValid || vpAspect != _impl->lastAspectRatio || cam.fov != _impl->lastFov || cam.nearZ != _impl->lastNearZ || cam.farZ != _impl->lastFarZ) {
        _impl->lastAspectRatio               = vpAspect;
        _impl->lastFov                       = cam.fov;
        _impl->lastNearZ                     = cam.nearZ;
        _impl->lastFarZ                      = cam.farZ;
        _impl->clusterBoundsValid            = true;
        _impl->frameState.clusterBoundsDirty = true;
    }

    return _impl->frameSerial;
}

void Context::SetGISettings(GISettings settings) noexcept {
    _impl->settings.post = settings;
}

void Context::Impl::AllocateShadowTiles(const FVec3& viewPos) noexcept {
    shadowAtlas.BeginFrame();

    std::array<Mat4x4, ShadowAtlas::kPointFaces> faces {};
    for (size_t index = 0; index < submittedLights.size(); ++index) {
        const Render::Light& desc          = submittedLights[index];
        const FVec3  lightPosition = desc.position;
        const bool       isPoint       = desc.type == LightType::Point;
        const bool       isSpot        = desc.type == LightType::Spot;
        if (!desc.castsShadow || (!isPoint && !isSpot)) {
            lightTileBases.push_back(-1);
            continue;
        }

        const uint32_t       faceCount = ShadowAtlas::MakeFaceMatrices(desc.position, desc.direction, desc.range, isPoint, desc.outerConeRadians, faces.data());
        ShadowAtlas::Request req {};
        req.key        = ShadowAtlas::MakeLightKey(desc.type, desc.position, desc.intensity, desc.range);
        req.lightIndex = static_cast<int32_t>(index);
        req.faceCount  = faceCount;
        req.tile       = ShadowAtlas::TileForDistance((lightPosition - viewPos).Length());
        for (uint32_t face = 0; face < faceCount; ++face) {
            req.faces[face] = faces[face];
        }
        lightTileBases.push_back(shadowAtlas.Acquire(req).tileBase);
    }

    shadowAtlas.EndFrame();
}

// TODO(Evilpasture): side effects galore.
RenderResult Context::Impl::UploadSubmittedLights(const Camera& cam) noexcept {
    if (submittedLights.empty()) {
        mappedLights.clear();
        lightTileBases.clear();
        shadowAtlas.BeginFrame();
        shadowAtlas.EndFrame();
        packedLightCount = 0;
        return {};
    }

    lightTileBases.clear();
    AllocateShadowTiles(cam.position);

    gpuLights.clear();
    gpuLights.reserve(submittedLights.size());
    for (size_t index = 0; index < submittedLights.size(); ++index) {
        const int32_t tileBase = (index < lightTileBases.size()) ? lightTileBases[index] : -1;
        gpuLights.push_back(GPUPack::PackLight(submittedLights[index], view_matrix, tileBase));
    }

    auto mapped = frames.lightStorageBuffers[presenter.frameIndex].Map(allocator);
    if (!mapped) {
        mappedLights.clear();
        packedLightCount = 0;
        return std::unexpected(ScenePrepareError::LightBufferMapFailed);
    }
    std::memcpy(mapped->Data(), gpuLights.data(), gpuLights.size() * sizeof(Light));
    mappedLights.assign(gpuLights.begin(), gpuLights.end());
    packedLightCount = static_cast<uint32_t>(gpuLights.size());

    if (const auto tiles = frames.shadowTileBuffers[presenter.frameIndex].Map(allocator); tiles && shadowAtlas.TileCount() > 0) {
        std::memcpy(tiles->Data(), shadowAtlas.Tiles().data(), shadowAtlas.TileCount() * sizeof(ShadowTile));
    }
    return {};
}

} // namespace ZHLN::Renderer
