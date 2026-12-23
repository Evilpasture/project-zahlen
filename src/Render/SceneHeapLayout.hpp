// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Pipeline/Graphics.hpp"
#include "Vulkan/Pipeline/ShaderProgram.hpp"
#include <GeneratedGpuTypes.hpp>
#include <cstdint>
#include <optional>
#include <string_view>

namespace ZHLN::Renderer {

inline constexpr uint32_t         kSceneHeapSet0      = 0;
inline constexpr uint32_t         kSceneHeapSet1      = 1;
inline constexpr std::string_view kSceneBindingPrefix = "scene.";

// Resolves a GlobalSceneRegistry member's binding index by name from the
// zshader-generated Slang::kSceneRegistryMeta. No binding numbers or field
// tables are mirrored in C++.
[[nodiscard]] consteval auto FindSceneBinding(std::string_view fieldName) noexcept -> std::optional<uint32_t> {
    for (const auto& entry: Slang::kSceneRegistryMeta) {
        if (entry.name == fieldName) {
            return entry.binding;
        }
    }
    return std::nullopt;
}

template <ZHLN::StringLiteral Field>
[[nodiscard]] consteval auto SceneBinding() noexcept -> uint32_t {
    constexpr auto found = FindSceneBinding(Field);
    static_assert(found.has_value(), "GlobalSceneRegistry declares no member with this name (check common.slang / Slang::kSceneRegistryMeta).");
    return *found;
}

template <uint32_t ExpectedSet, Vk::ShaderProgram... Programs>
[[nodiscard]] consteval auto SceneBindingsMatchSet() noexcept -> bool {
    return Vk::ProgramsBindingsMatch<Programs...>(ExpectedSet, kSceneBindingPrefix, Slang::kSceneRegistryMeta);
}

template <uint32_t ExpectedSet, typename ShaderSetT>
[[nodiscard]] consteval auto SceneShaderSetMatches() noexcept -> bool {
    return ShaderSetT::BindingsMatch(ExpectedSet, kSceneBindingPrefix, Slang::kSceneRegistryMeta);
}

template <uint32_t ExpectedSet, Vk::GraphicsShaderModule ShaderModule>
[[nodiscard]] consteval auto SceneGraphicsModuleMatches() noexcept -> bool {
    return ShaderModule::BindingsMatch(ExpectedSet, kSceneBindingPrefix, Slang::kSceneRegistryMeta);
}

} // namespace ZHLN::Renderer
