// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Binary-stable COM capability interface exposed by libzahlen_plugin_scene
// alongside COM::IAppLayer. Hosts include only this header to validate,
// instantiate, and extract TOML scene documents across the plugin boundary
// without linking zahlen_scene or zahlen_serialization.
//
// Strictly VFS/bytes-only: never touches the host OS filesystem directly.
// Virtual paths are opened through COM::IAssetFileProvider published on
// IEngine::Services().

#include <Zahlen/Common.h>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/ErrorEnum.hpp>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <type_traits>

namespace ZHLN::Scene {

enum class PluginError : uint8_t {
    NotStarted              ZHLN_ANNOTATION(ZHLN::Description<"Scene plugin layer has not been started on an engine"> {}) = 1,
    NullArgument            ZHLN_ANNOTATION(ZHLN::Description<"A required input span or string view pointer was null"> {}),
    InvalidArgument         ZHLN_ANNOTATION(ZHLN::Description<"A required scene path or document payload was empty or malformed"> {}),
    AllocationFailed        ZHLN_ANNOTATION(ZHLN::Description<"Failed to allocate scene plugin buffer or view"> {}),
    FileProviderUnavailable ZHLN_ANNOTATION(ZHLN::Description<"No COM::IAssetFileProvider service is registered on the engine"> {}),
    FileReadFailed          ZHLN_ANNOTATION(ZHLN::Description<"Could not open or read the virtual scene document"> {}),
    ParseFailed             ZHLN_ANNOTATION(ZHLN::Description<"TOML scene document failed syntax or schema parsing"> {}),
    MaterialCreationFailed  ZHLN_ANNOTATION(ZHLN::Description<"Failed to create or acquire a scene material"> {}),
    PrefabNotFound          ZHLN_ANNOTATION(ZHLN::Description<"A referenced prefab was not cached and could not be imported"> {}),
    UnknownLightType        ZHLN_ANNOTATION(ZHLN::Description<"A scene light declared an unrecognised type token"> {}),
    EntityCreationFailed    ZHLN_ANNOTATION(ZHLN::Description<"Failed to spawn or stamp a scene entity"> {}),
    PhysicsCreationFailed   ZHLN_ANNOTATION(ZHLN::Description<"Failed to create a physics body for a scene entity"> {}),
    InvalidEntity           ZHLN_ANNOTATION(ZHLN::Description<"A scene entity's shape, dimensions, or body kind is invalid"> {}),
};

} // namespace ZHLN::Scene

template <>
inline constexpr bool ZHLN::EnableErrorEnum<ZHLN::Scene::PluginError> = true;

namespace ZHLN::Scene {

struct LoadOptions {
    bool buildBLAS       = true;
    bool clearBeforeLoad = false;
};

struct InstantiateSummary {
    uint32_t entityCount = 0;
    uint32_t lightCount  = 0;
};

static_assert(std::is_standard_layout_v<LoadOptions> && std::is_trivially_copyable_v<LoadOptions>);
static_assert(std::is_standard_layout_v<InstantiateSummary> && std::is_trivially_copyable_v<InstantiateSummary>);
static_assert(std::is_standard_layout_v<PluginError> && std::is_trivially_copyable_v<PluginError>);

struct ISceneService : COM::IObject {
    // Parses and validates a TOML scene document against the engine's current
    // COM::IAssetLibrary (when present; prefab-free scenes validate without it).
    [[nodiscard]] virtual auto ValidateTOML(COM::StringView tomlText) const noexcept
        -> COM::Result<void, PluginError> = 0;

    // Parses and instantiates a TOML scene document into the bound engine using
    // optional IAssetLibrary, ISceneResourceCache, and IAssetImporters services.
    [[nodiscard]] virtual auto InstantiateTOML(COM::StringView tomlText, LoadOptions options) noexcept
        -> COM::Result<InstantiateSummary, PluginError> = 0;

    // Opens a virtual .toml path via COM::IAssetFileProvider on IEngine::Services(),
    // parses, and instantiates it into the bound engine.
    [[nodiscard]] virtual auto LoadVirtualTOML(COM::StringView virtualPath, LoadOptions options) noexcept
        -> COM::Result<InstantiateSummary, PluginError> = 0;

    // Extracts a snapshot of the bound engine's authored scene content as UTF-8
    // TOML. Release any adopted Ref before unloading libzahlen_plugin_scene
    // (ExtractTOML() copies and releases immediately).
    [[nodiscard]] virtual auto ExtractTOMLRaw() const noexcept
        -> COM::Result<COM::IArrayView<char>*, PluginError> = 0;

    [[nodiscard]] auto ExtractTOML() const -> std::expected<std::string, PluginError> {
        const auto raw = ExtractTOMLRaw();
        if (!raw.HasValue()) {
            return std::unexpected(raw.Error());
        }
        if (raw.Value() == nullptr) {
            return std::unexpected(PluginError::AllocationFailed);
        }
        const auto chars = COM::CollectArrayView<char>(raw.Value());
        return std::string(chars.data(), chars.size());
    }

  protected:
    ~ISceneService() = default;
};

static_assert(COM::AuditInterfaceABI<ISceneService>(), "ISceneService violates the COM ABI rules.");

} // namespace ZHLN::Scene

namespace ZHLN::COM {

template <>
struct InterfaceContract<ZHLN::Scene::ISceneService> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<
            ZHLN::Scene::ISceneService,
            IArrayView<char>>();
    }
};

} // namespace ZHLN::COM
