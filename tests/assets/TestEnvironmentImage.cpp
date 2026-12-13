// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"
#include <Assets/AssetLibrary.hpp>
#include <Assets/EnvironmentSync.hpp>
#include <Zahlen/COM/AssetTypes.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Render/EnvironmentImage.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <cstdint>
#include <expected>
#include <string_view>
#include <utility>

enum class EnvironmentImageTestError : uint8_t {
    InvalidRegistration ZHLN_ANNOTATION(ZHLN::Description<"invalid environment pixels changed the cache"> {}) = 1,
    CacheFailed         ZHLN_ANNOTATION(ZHLN::Description<"prepared environment pixels were not cached by key"> {}),
};

namespace {

[[nodiscard]] auto Pixels(float red) -> ZHLN::EnvironmentImage {
    return {.width = 2, .height = 1, .rgba = {red, 0.0f, 0.0f, 1.0f, red, 0.0f, 0.0f, 1.0f}};
}

[[nodiscard]] auto CacheEnv(ZHLN::IAssetLibrary& library, std::string_view key, const ZHLN::EnvironmentImage& img) -> bool {
    const ZHLN::EnvironmentImageCacheInfo info {
        .key          = {key.data(), key.size()},
        .extent       = {img.width, img.height},
        .rgba         = img.rgba,
        .lightingRgba = img.lightingRgba,
        .sun          = img.hasSun ? ZHLN::COM::Option<ZHLN::EnvironmentSun>(img.sun) : ZHLN::COM::Option<ZHLN::EnvironmentSun>{},
        .contentHash  = img.contentHash,
    };
    return library.CacheEnvironmentImage(ZHLN::COM::InChain(info));
}

[[nodiscard]] auto MakeHeadlessEngine() -> ZHLN::COM::Ref<ZHLN::IEngine> {
    auto res = ZHLN::Test::Scene::CreateHeadlessEngine("EnvironmentImageTest", 64, 64);
    return res ? std::move(*res) : ZHLN::COM::Ref<ZHLN::IEngine>{};
}

struct EnvironmentImageTestSuite {
    ZHLN::TaskSystem::Scope taskScope {1, 16};

    struct Tests {
        auto missing_environment_is_not_loaded_implicitly() -> std::expected<void, ZHLN::Test::TestFailure> {
            auto engine = MakeHeadlessEngine();
            if (!engine) return {};
            auto libraryRef = engine->Services()->Query<ZHLN::IAssetLibrary>();
            auto& library   = *libraryRef;
            if (!ZHLN::Test::ExpectFalse(library.FindEnvironmentImage("environment.hdr").HasValue())) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }
            return {};
        }

        auto rejects_malformed_pixels_without_changing_cache() -> std::expected<void, ZHLN::Test::TestFailure> {
            auto engine = MakeHeadlessEngine();
            if (!engine) return {};
            auto libraryRef = engine->Services()->Query<ZHLN::IAssetLibrary>();
            auto& library   = *libraryRef;
            if (!CacheEnv(library, "lighting", Pixels(1.0f))) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }
            const auto firstInfo   = library.FindEnvironmentImage("lighting");
            const auto firstPixels = library.EnvironmentPixels("lighting");
            if (!firstInfo.HasValue() || firstPixels.size != 8u ||
                !ZHLN::Test::ExpectEq(firstPixels.data[0], 1.0f) ||
                !ZHLN::Test::ExpectEq(firstInfo.Value().width, 2u) ||
                !ZHLN::Test::ExpectEq(firstInfo.Value().height, 1u)) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }

            auto bad = Pixels(2.0f);
            bad.rgba.pop_back();
            if (!ZHLN::Test::ExpectFalse(CacheEnv(library, "lighting", bad)) ||
                !ZHLN::Test::ExpectFalse(CacheEnv(library, "", Pixels(2.0f))) ||
                !ZHLN::Test::ExpectFalse(CacheEnv(library, "lighting", {}))) {
                return std::unexpected(EnvironmentImageTestError::InvalidRegistration);
            }
            const auto stillFirst = library.EnvironmentPixels("lighting");
            if (!ZHLN::Test::ExpectEq(stillFirst.data, firstPixels.data)) {
                return std::unexpected(EnvironmentImageTestError::InvalidRegistration);
            }
            return {};
        }

        auto validates_prepared_sun_and_replacement() -> std::expected<void, ZHLN::Test::TestFailure> {
            auto engine = MakeHeadlessEngine();
            if (!engine) return {};
            auto libraryRef = engine->Services()->Query<ZHLN::IAssetLibrary>();
            auto& library   = *libraryRef;
            auto prepared = Pixels(2.0f);
            prepared.lightingRgba = Pixels(0.5f).rgba;
            prepared.hasSun        = true;
            prepared.sun.direction  = {1.0f, 0.0f, 0.0f};
            prepared.sun.irradiance = {2.0f, 1.0f, 0.5f};
            prepared.contentHash     = 42;
            if (!CacheEnv(library, "cooked", prepared)) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }
            auto invalid = Pixels(3.0f);
            invalid.hasSun        = true;
            invalid.sun.direction = {1.0f, 0.0f, 0.0f};
            if (CacheEnv(library, "cooked", invalid)) {
                return std::unexpected(EnvironmentImageTestError::InvalidRegistration);
            }
            invalid = Pixels(3.0f);
            invalid.lightingRgba = {0.0f};
            if (CacheEnv(library, "cooked", invalid)) {
                return std::unexpected(EnvironmentImageTestError::InvalidRegistration);
            }
            if (!CacheEnv(library, "cooked", Pixels(4.0f))) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }
            const auto next = library.EnvironmentPixels("cooked");
            if (next.size != 8u || !ZHLN::Test::ExpectEq(next.data[0], 4.0f)) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }
            library.ClearCache();
            if (library.FindEnvironmentImage("cooked").HasValue()) {
                return std::unexpected(EnvironmentImageTestError::InvalidRegistration);
            }
            return {};
        }

        auto raw_engine_has_no_builtin_asset_library_and_sync_reconciles_sun() -> std::expected<void, ZHLN::Test::TestFailure> {
            auto created = ZHLN::CreateEngine(
                ZHLN::COM::InChain(
                    ZHLN::AppConfig {.appName = ZHLN::String64("CoreOnlyEnvTest"), .logLevel = ZHLN::LogLevel::Quiet},
                    ZHLN::WindowConfig {.width = 64, .height = 64, .vsync = false, .headless = true},
                    ZHLN::RenderConfig {.validationMode = ZHLN::ValidationMode::Off}
                )
            );
            if (!created || !*created) return {};
            auto engine = std::move(*created);
            // Core engine DSO registers no IAssetLibrary on its own.
            if (!ZHLN::Test::ExpectFalse(static_cast<bool>(engine->Services()->Query<ZHLN::IAssetLibrary>()))) {
                return std::unexpected(EnvironmentImageTestError::InvalidRegistration);
            }
            // No host composition here: create and register explicitly.
            auto createdLibrary = ZHLN::Assets::CreateAssetLibrary(*engine);
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(createdLibrary)) ||
                !ZHLN::Test::ExpectTrue(engine->Services()->Register<ZHLN::IAssetLibrary>(createdLibrary.Get()).HasValue())) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }
            auto library = engine->Services()->Query<ZHLN::IAssetLibrary>();
            if (!ZHLN::Test::ExpectTrue(static_cast<bool>(library)) ||
                !ZHLN::Test::ExpectTrue(engine->Services()->Query<ZHLN::IAssetLibrary>().Get() == library.Get())) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }

            auto prepared           = Pixels(1.0f);
            prepared.lightingRgba   = Pixels(0.5f).rgba;
            prepared.hasSun         = true;
            prepared.sun.direction  = {0.0f, -1.0f, 0.0f};
            prepared.sun.irradiance = {1.0f, 1.0f, 1.0f};
            if (!CacheEnv(*library, "sky_with_sun", prepared)) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }
            auto& reg = *engine->Entities();
            ZHLN::Components::EnvironmentMapComponent envComp;
            envComp.source.assign("sky_with_sun");
            const ZHLN::Entity envEnt = reg.Spawn(std::move(envComp));
            if (!ZHLN::Test::ExpectTrue(ZHLN::Assets::SyncEnvironment(*engine).HasValue()) ||
                !ZHLN::Test::ExpectEq(reg.EntitiesWith<ZHLN::Components::EnvironmentSunTagComponent>().size(), size_t {1})) {
                return std::unexpected(EnvironmentImageTestError::CacheFailed);
            }

            // Missing source reports AssetNotCached and despawns extracted sun.
            reg.Patch<ZHLN::Components::EnvironmentMapComponent>(envEnt, [](auto& e) { e.source.assign("missing_sky"); });
            const auto missingRes = ZHLN::Assets::SyncEnvironment(*engine);
            if (!ZHLN::Test::ExpectFalse(missingRes.HasValue()) ||
                !ZHLN::Test::ExpectTrue(missingRes.Error() == ZHLN::COM::Error::AssetNotCached)) {
                return std::unexpected(EnvironmentImageTestError::InvalidRegistration);
            }
            return {};
        }
    };
};

} // namespace
