// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#include "VMTLighting.hpp"
#include "VTFDecoder.hpp"
#include "BSPLighting.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <initializer_list>
namespace ZHLN::BSP {
// Measured Rec.709 luma of a material's base texture, or -1 when it cannot be
// resolved or decoded. Sets how brightly an emissive-by-construction shader
// class glows from its own art; it is never evidence that a lit surface emits.
auto MeasureVmtTextureLuma(const SourceVFS& vfs, const VMTMaterial& vmt) -> float {
    if (vmt.baseTexture.empty()) {
        return -1.0f;
    }
    const auto texPath = vfs.ResolveTexture(vmt.baseTexture);
    if (!texPath.has_value()) {
        return -1.0f;
    }
    const auto texBytes = vfs.ReadFile(*texPath);
    if (!texBytes.has_value() || texBytes->empty()) {
        return -1.0f;
    }
    const auto decoded = DecodeVTF(*texBytes);
    if (!decoded.has_value() || decoded->rgba8.empty()) {
        return -1.0f;
    }
    const size_t pixelCount = decoded->rgba8.size() / 4;
    if (pixelCount == 0) {
        return -1.0f;
    }
    // Stride over the texture: a 2048x512 VTF is a megapixel, and the mean over
    // every 97th pixel is stable to three decimals while touching ~1% of it.
    double   sum   = 0.0;
    uint64_t count = 0;
    for (uint64_t i = 0; i < pixelCount; i += 97) {
        const size_t offset = static_cast<size_t>(i) * 4;
        const auto   r      = static_cast<double>(static_cast<uint8_t>(decoded->rgba8[offset + 0]));
        const auto   g      = static_cast<double>(static_cast<uint8_t>(decoded->rgba8[offset + 1]));
        const auto   b      = static_cast<double>(static_cast<uint8_t>(decoded->rgba8[offset + 2]));
        const auto   a      = static_cast<double>(static_cast<uint8_t>(decoded->rgba8[offset + 3])) / 255.0;
        sum += (r * 0.2126 + g * 0.7152 + b * 0.0722) / 255.0 * a;
        ++count;
    }
    return (count > 0) ? static_cast<float>(sum / static_cast<double>(count)) : -1.0f;
}

namespace {
constexpr float kUnlitDim = 0.55f;
constexpr float kSourceEmissionHdrScale = 4.0f;
// The engine's own luminance, so the emissive ranking here and the renderer's
// light-importance sort agree on what "bright" means.
// Below this, a surface is not emitting anything the renderer can see.
constexpr float kEmissiveStrengthEpsilon = 0.02f;

// Leading scalar of a KeyValues value, or nullopt when it is not a number.
// Source writes `$selfillum 1`, `$selfillum 0.35`, `$selfillum "255 255 255
// 255"` and the texture-path form; the first token is the one that matters.
[[nodiscard]] auto ParseFloatScalar(std::string_view text) noexcept -> std::optional<float> {
    const auto* begin = text.data();
    const auto* end   = text.data() + text.size();
    while (begin < end && (*begin == ' ' || *begin == '\t' || *begin == '[' || *begin == '"')) {
        ++begin;
    }
    float value          = 0.0f;
    const auto [ptr, ec] = std::from_chars(begin, end, value);
    if (ec != std::errc {}) {
        return std::nullopt;
    }
    return value;
}

// 0..1 for a material that declares self-illumination, or -1 when it does not.
// Reads every spelling Source uses: the plain `$selfillum <0|1|scalar>` mask
// switch, the mask texture form, and the `$selfillummaskscale` multiplier that
// a lot of ported content pairs with it.
[[nodiscard]] auto SelfIllumStrength(const VMTMaterial& vmt) noexcept -> float {
    static constexpr std::string_view kKeys[] = {"$selfillum", "$selfillummask", "$selfillummaskscale", "$emissiveblendstrength"};
    float                             found   = -1.0f;
    for (const std::string_view key: kKeys) {
        const auto value = vmt.Find(key);
        if (!value || value->empty()) {
            continue;
        }
        // A texture path is a mask, not a magnitude: the surface emits, at full
        // mask strength, wherever the mask is not black.
        if (value->find('/') != std::string_view::npos || value->ends_with(".vtf")) {
            found = std::max(found, 0.0f);
            continue;
        }
        if (const auto scalar = ParseFloatScalar(*value)) {
            found = std::max(found, *scalar);
        } else {
            found = std::max(found, 1.0f);
        }
    }
    return found;
}

// Source shader names are not case-sensitive. Keep these predicates local:
// the shared strength table and these rendering decisions must use the same
// case-insensitive semantics.
[[nodiscard]] auto ShaderNameEquals(std::string_view shader, std::string_view expected) noexcept -> bool {
    if (shader.size() != expected.size()) {
        return false;
    }
    return std::equal(shader.begin(), shader.end(), expected.begin(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
}

[[nodiscard]] auto ShaderNameIn(std::string_view shader, std::initializer_list<std::string_view> names) noexcept -> bool {
    return std::ranges::any_of(names, [shader](std::string_view name) { return ShaderNameEquals(shader, name); });
}

} // namespace
auto ResolveVmtEmission(const SourceVFS& vfs, const VMTMaterial& vmt) -> VmtEmission {
    // Source maps carry their emission in three places, and a mapper only has
    // to use one of them for the surface to be dark without all of them:
    //
    //   1. `$selfillum` / `$selfillummask` / `$selfillummaskscale` /
    //      `$emissiveblendstrength` -- the authored case. `$selfillum` is
    //      either a bare 0/1 mask switch, a single scalar, or a full
    //      "r g b a" colour; all three spell the same intent, so take the
    //      scalar when there is one and fall back to a plain 1.0 mask.
    //      Self-illuminated LightmappedGeneric is not unlit (it still
    //      receives light), so the shader class scales the term rather than
    //      replacing it -- with a 0.35 floor, because a mapper who wrote
    //      `$selfillum` meant "this emits".
    //   2. The shader class itself: UnlitGeneric / Sprite / Cable / Beam /
    //      MonitorScreen are emissive by construction, whatever the keyvalues
    //      say, and they are the classes a map's lamp panels and screens use.
    //   3. The measured luminance of the base texture, for the emissive-by-
    //      construction classes of rule 2 that author neither keyvalue. Their
    //      albedo IS the emission, so its brightness sets the term -- a screen
    //      shows its own picture.
    //
    // An ordinary lit material (LightmappedGeneric and kin) with no $selfillum
    // does not emit, whatever its texture looks like. A white poster is lit
    // paint, not a lamp: reading bright albedo as intent to glow added white
    // emission on top of the lighting of every pale wall and sign in imported
    // maps, which is what bleached them.
    //
    // The term is emitted in the material's own colour, and `emissiveFactorScale`
    // stays at 1.0 on the prefabs so Source's authored linear values survive to
    // the renderer unchanged.
    const float shaderStrength    = ShaderEmissiveStrength(vmt.shader);
    const float selfIllumStrength = SelfIllumStrength(vmt);

    VmtEmission emission;
    if (selfIllumStrength >= 0.0f) {
        emission.strength = selfIllumStrength * std::max(shaderStrength, 0.35f);
    } else if (shaderStrength >= 1.0f) {
        // No authored emission, but the shader class is emissive by
        // construction (the 1.0 band of ShaderEmissiveStrength). Measured
        // lazily: decoding a .vtf is not free and the authored case above
        // never needs it.
        const float textureLuma = vmt.baseTexture.empty() ? -1.0f : MeasureVmtTextureLuma(vfs, vmt);
        if (textureLuma > 0.0f) {
            emission.strength = textureLuma * shaderStrength;
        }
    }

    // Keep the term at the material's own chromaticity and let its luminance
    // set the magnitude: a red neon sign emits red, not a grey scaled by red.
    emission.tint = {vmt.baseColor.x, vmt.baseColor.y, vmt.baseColor.z};
    if (Rec709Luma(emission.tint) < 1e-4f) {
        emission.tint = {1.0f, 1.0f, 1.0f}; // a black albedo is "no tint", not "black light"
    }
    return emission;
}

auto ApplyVmtLighting(const SourceVFS& vfs, const VMTMaterial& vmt, ResolvedSourceMaterial& desc) -> void {
    // 0. Source materials are dielectrics: $basetexture is diffuse colour and
    // $envmap/$phong add a specular highlight on top, not metalness.
    desc.config.metallic  = 0.0f;
    desc.config.roughness = vmt.Has("$phong") ? 0.45f : (vmt.Has("$envmap") ? 0.60f : 0.85f);

    if (vmt.Has("$envmap")) {
        desc.envReflection = COM::MaterialEnvironmentReflectionDesc {
            .environmentReflectionFactor    = std::clamp((vmt.envMapTint.x + vmt.envMapTint.y + vmt.envMapTint.z) / 3.0f, 0.0f, 1.0f),
            .environmentReflectionEnabled   = true,
            .environmentReflectionAlphaMask = vmt.baseAlphaEnvMapMask,
        };
    }

    const bool unlitByConstruction =
        ShaderNameIn(vmt.shader, {"UnlitGeneric", "UnlitTwoTexture", "MonitorScreen", "Sprite", "SpriteCard", "Cable", "Beam"});
    if (unlitByConstruction) {
        desc.config.unlit = true;
        desc.config.baseColor.x *= kUnlitDim;
        desc.config.baseColor.y *= kUnlitDim;
        desc.config.baseColor.z *= kUnlitDim;
    }

    const VmtEmission emission = ResolveVmtEmission(vfs, vmt);
    if (emission.strength <= kEmissiveStrengthEpsilon) {
        return;
    }

    const float luma  = std::max(Rec709Luma(emission.tint), kEmissiveStrengthEpsilon);
    const float scale = emission.strength * kSourceEmissionHdrScale / luma;
    desc.config.emissive = {emission.tint.x * scale, emission.tint.y * scale, emission.tint.z * scale};

    if (desc.config.emissiveMap == TextureID::Invalid && desc.config.albedoMap != TextureID::Invalid) {
        desc.config.emissiveMap = desc.config.albedoMap;
    }

    if (unlitByConstruction && !vmt.baseTexture.empty() && !vfs.ResolveTexture(vmt.baseTexture).has_value()) {
        desc.config.emissive = {0.0f, 0.0f, 0.0f};
    }
}

} // namespace ZHLN::BSP
