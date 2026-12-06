// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What the engine hands the renderer once a frame: the scene state it authored.
//
// Two structs, one boundary. `FrameData` carries the view, the sun, the sky, the
// probe -- plus the settings the frame was authored with. `Render::Light`
// carries one light of the scene. Both are Jolt's compute types in named fields: no
// padding a shader needs, no lane sharing, no field the renderer owns. The clock is
// `frameClock`, not `camPos.w`; intensity is `sunIntensity`, not `lightDir.w`; a flag
// is a flag.
//
// The shader's own structs (FrameUniforms, Light, the particle structs) are generated
// from the Slang module by utils/zshader and live only behind src/render, which packs
// these into them at the submit boundary (src/render/GpuPack.cpp). Nothing under
// include/ names a generated type, which is what lets the engine build with no shader
// tool having run: the engine is a producer of scene terms, not a consumer of the ABI.

#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Render/Types.hpp>
#include <array>
#include <cstdint>

namespace ZHLN {

struct FrameData {
    ZHLN::Mat4x4 viewProj {};
    ZHLN::Mat4x4 unjitteredViewProj {};
    ZHLN::Mat4x4 prevUnjitteredViewProj {};
    ZHLN::Mat4x4 invViewProj {};

    ZHLN::FVec3 camPosition {};
    float        frameClock = 0.0f; // seconds, wrapped: the clock shaders animate from

    ZHLN::FVec3 sunDirection {0.0f, -1.0f, 0.0f};
    float        sunIntensity = 0.0f;
    ZHLN::FVec3 sunRadiance {};

    // The IBL probe the frame was authored with, if any.
    ZHLN::FVec3 probeMin {};
    ZHLN::FVec3 probeMax {};
    ZHLN::FVec3 probePos {};

    ZHLN::FVec4 skyZenith {0.0f, 0.0f, 0.0f, 1.0f};
    ZHLN::FVec4 skyHorizon {0.0f, 0.0f, 0.0f, 1.0f};
    ZHLN::FVec4 skyGround {0.0f, 0.0f, 0.0f, 1.0f};

    // The settings the frame was authored with; the same member types
    // GraphicsSettings holds, so nothing is converted on the way in.
    float    shadowWidth      = 0.0f;
    uint32_t shadowResolution = 0;
    float    sunSize          = 0.05f;
    float    ambientExposure  = 1.0f;
    int32_t  useLocalProbe    = 0;
    int32_t  enableRTR        = 0;
    int32_t  fullBright       = 0;
    uint32_t frameIndex       = 0;
};

// One scene light. `castsShadow` is what the author asked for and nothing more:
// whether this frame's shadow atlas has a tile to give the light, and how large
// that tile is, is the renderer's answer (src/render/features/ShadowAtlas.hpp),
// not a property of the scene. Everything else is what the light *is*, in world
// space.
namespace Render {

struct Light {
    LightType    type = LightType::Directional;
    ZHLN::FVec3 position {};
    ZHLN::FVec3 direction {};
    ZHLN::FVec3 color {};
    float        intensity = 0.0f;
    float        radius    = 0.0f;
    float        range     = 1000.0f;
    // An area light's quad: one column per lane of the shader's four points.
    ZHLN::Mat4x4 points = ZHLN::Mat4x4::Identity();
    // Asks for a shadow-atlas tile. A light that does not ask is never
    // allocated one, so a scene's shadow cost stays an authored decision.
    bool     castsShadow = false;
    uint32_t twoSided    = 0;
    // The map compiler baked this light into the map's lightmaps. The renderer
    // still shades with it -- unbaked geometry needs it -- but withholds what
    // the bake already holds where the lightmap owns the surface (src/render
    // Res_BakedMask). Scene::kBakeOwnsNone / kBakeOwnsDiffuse / kBakeOwnsAll:
    // an authored light keeps its specular, an emissive proxy does not.
    uint32_t baked = 0;
    // Spot cone angles in radians from the axis (0 = no authored cone).
    float innerConeRadians = 0.0f;
    float outerConeRadians = 0.0f;
};

} // namespace Render

} // namespace ZHLN
