// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// One concise engine-tier smoke suite for the COM seams that used to be
// spread across TestCOMApp / TestPlugin / TestSceneAssets /
// TestSceneResourceCache: plugin manifest parsing, the service registry,
// the event bus, AddSystem registration, and graphics material lifecycle.
// Deep policy matrices for each subsystem live (or deliberately
// do not live) elsewhere; this file only proves the seams still connect.

#include "TestsFramework.hpp"
#include "helpers/TestScene.hpp"

#include <App/PluginManifest.hpp>
#include <Zahlen/COM/IAudioDevice.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IEventBus.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Core/SharedLibrary.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

// Named (not anonymous) namespace: component/event types that cross
// Query<...> need a canonical type name, which unnamed entities cannot have.
namespace ZHLN::COMSmoke {

struct TickTag {
    uint32_t ticks = 0;
};

struct PingEvent {
    uint32_t value = 0;
};

void CountTicks(Query<TickTag&> tags, EventWriter<PingEvent> pings, FrameDt) {
    tags.Each([](TickTag& tag) { ++tag.ticks; });
    (void)pings.Publish(PingEvent {.value = 1});
}

} // namespace ZHLN::COMSmoke

namespace {

// The assets plugin ships in <build>/lib while this binary lives in
// <build>/tests: resolve it relative to the executable so the suite does
// not depend on the runner's working directory.
[[nodiscard]] auto AssetsPluginPath() -> std::filesystem::path {
#if defined(_WIN32)
    std::array<char, 1024> buffer {};
    const DWORD length = GetModuleFileNameA(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    const std::filesystem::path exeDir =
        length > 0 ? std::filesystem::path(std::string(buffer.data(), length)).parent_path() : std::filesystem::path {};
    constexpr const char* kFileName = "zahlen_plugin_assets.dll";
#elif defined(__APPLE__)
    std::array<char, 1024> buffer {};
    uint32_t size = static_cast<uint32_t>(buffer.size());
    const std::filesystem::path exeDir =
        _NSGetExecutablePath(buffer.data(), &size) == 0 ? std::filesystem::path(buffer.data()).parent_path() : std::filesystem::path {};
    constexpr const char* kFileName = "libzahlen_plugin_assets.dylib";
#else
    const std::filesystem::path exeDir = std::filesystem::read_symlink("/proc/self/exe").parent_path();
    constexpr const char* kFileName = "libzahlen_plugin_assets.so";
#endif
    for (const std::filesystem::path candidate :
         {exeDir / ".." / "lib" / kFileName, exeDir / kFileName, std::filesystem::path("lib") / kFileName,
          std::filesystem::path("build-clang") / "lib" / kFileName, std::filesystem::path("build") / "lib" / kFileName}) {
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return exeDir / ".." / "lib" / kFileName;
}

[[nodiscard]] auto OpenAssetsPlugin(ZHLN::SharedLibrary& lib) -> bool {
    const std::string path = AssetsPluginPath().string();
    return lib.Open(path.c_str());
}

struct COMSmokeSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> plugin_manifest_parses_and_rejects() {
            const auto parsed = ZHLN::Plugin::ParsePluginManifest(
                "[plugin]\nname = \"smoke\"\nlibrary = \"zahlen_plugin_smoke\"\napi = 1\n");
            if (!ZHLN::Test::ExpectTrue(parsed.has_value())) {
                return {};
            }
            ZHLN::Test::ExpectEq(parsed->name, std::string {"smoke"});
            ZHLN::Test::ExpectEq(parsed->library, std::string {"zahlen_plugin_smoke"});

            const auto rejected = ZHLN::Plugin::ParsePluginManifest("[plugin]\nname = \"smoke\"\n");
            ZHLN::Test::ExpectTrue(!rejected.has_value());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> service_registry_roundtrip() {
            auto created = ZHLN::Test::Scene::CreateHeadlessEngine("COM smoke: services");
            if (!ZHLN::Test::ExpectTrue(created.has_value())) {
                return {};
            }
            auto& engine = **created;
            auto* services = engine.Services();
            if (!ZHLN::Test::ExpectTrue(services != nullptr)) {
                return {};
            }
            const uint8_t owner = 0;
            const auto registered = services->Register<ZHLN::ILogger>(engine.Logger(), &owner);
            if (!ZHLN::Test::ExpectTrue(registered.HasValue())) {
                return {};
            }
            auto queried = services->Query<ZHLN::ILogger>();
            ZHLN::Test::ExpectTrue(queried.Get() == engine.Logger());
            services->UnregisterOwner(&owner);
            ZHLN::Test::ExpectTrue(!services->Query<ZHLN::ILogger>());
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> add_system_and_event_bus() {
            auto created = ZHLN::Test::Scene::CreateHeadlessEngine("COM smoke: systems");
            if (!ZHLN::Test::ExpectTrue(created.has_value())) {
                return {};
            }
            auto& engine = **created;
            auto& entities = *engine.Entities();
            const ZHLN::Entity entity = entities.Spawn(ZHLN::COMSmoke::TickTag {});
            if (!ZHLN::Test::ExpectTrue(entities.IsAlive(entity))) {
                return {};
            }

            const uint8_t owner = 0;
            auto system = ZHLN::AddSystem<&ZHLN::COMSmoke::CountTicks>(*engine.Scheduler(), ZHLN::System::Stage::Update, &owner);
            if (!ZHLN::Test::ExpectTrue(system.has_value())) {
                return {};
            }
            if (!ZHLN::Test::ExpectTrue(engine.Tick(1.0f / 60.0f).HasValue())) {
                return {};
            }
            const auto* tag = entities.Get<ZHLN::COMSmoke::TickTag>(entity);
            if (!ZHLN::Test::ExpectTrue(tag != nullptr)) {
                return {};
            }
            ZHLN::Test::ExpectEq(tag->ticks, 1u);

            engine.Events()->SwapBuffers();
            const auto pings = engine.Events()->Read<ZHLN::COMSmoke::PingEvent>();
            if (!ZHLN::Test::ExpectTrue(pings.HasValue())) {
                return {};
            }
            ZHLN::Test::ExpectEq(pings.Value().size, size_t {1});
            ZHLN::Test::ExpectEq(pings.Value()[0].value, 1u);
            engine.Scheduler()->UnregisterOwner(&owner);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> graphics_material_lifecycle() {
            auto created = ZHLN::Test::Scene::CreateHeadlessEngine("COM smoke: resources");
            if (!ZHLN::Test::ExpectTrue(created.has_value())) {
                return {};
            }
            auto& engine = **created;
            auto& graphics = *engine.Graphics();

            const uint64_t generation = graphics.DeviceGeneration();
            const auto material = graphics.CreateMaterial(ZHLN::MaterialConfig::Basic());
            if (!ZHLN::Test::ExpectTrue(material.HasValue())) {
                return {};
            }
            graphics.UnregisterMaterial(material.Value());
            ZHLN::Test::ExpectTrue(!graphics.GetMaterial(material.Value()).HasValue());
            ZHLN::Test::ExpectEq(graphics.DeviceGeneration(), generation);
            ZHLN::Test::ExpectFalse(engine.Audio()->CreateVoice({}, ZHLN::Audio::Voice {}).HasValue());
            return {};
        }

        // Capture returns a fixed-layout CapturedImage, and a retained device
        // handle keeps the engine alive: IGraphicsDevice is the engine object.
        std::expected<void, ZHLN::Test::TestFailure> graphics_acquire_captured_image() {
            ZHLN::COM::Ref<ZHLN::IGraphicsDevice> retained;
            {
                auto created = ZHLN::Test::Scene::CreateHeadlessEngine("COM smoke: captured image", 16, 8);
                if (!ZHLN::Test::ExpectTrue(created.has_value())) {
                    return {};
                }
                auto& engine = **created;
                auto* graphics = engine.Graphics();
                if (!ZHLN::Test::ExpectTrue(graphics != nullptr)) {
                    return {};
                }
                ZHLN::Test::ExpectTrue(engine.Borrow<ZHLN::IGraphicsDevice>() == graphics);
                ZHLN::Test::ExpectTrue(
                    engine.Borrow(ZHLN::COM::InterfaceIdOf<ZHLN::IGraphicsDevice>(), 0u) == nullptr);

                const auto back = ZHLN::COM::Ref<ZHLN::IEngine>::Adopt(graphics->Query<ZHLN::IEngine>());
                ZHLN::Test::ExpectTrue(static_cast<bool>(back));
                ZHLN::Test::ExpectTrue(back.Get() == &engine);
                retained = ZHLN::COM::Ref<ZHLN::IGraphicsDevice>::Adopt(graphics->Query<ZHLN::IGraphicsDevice>());
                ZHLN::Test::ExpectTrue(retained.Get() == graphics);

                const auto image = graphics->AcquireCapturedImage();
                if (!ZHLN::Test::ExpectTrue(image.HasValue())) {
                    return {};
                }
                constexpr size_t           kPixelBytes = size_t {16u * 8u * 4u};
                const ZHLN::CapturedImage  captured    = image.Value();
                ZHLN::Test::ExpectEq(captured.extent.width, uint32_t {16});
                ZHLN::Test::ExpectEq(captured.extent.height, uint32_t {8});
                ZHLN::Test::ExpectTrue(captured.format == ZHLN::PixelFormat::Rgba8);
                ZHLN::Test::ExpectTrue(captured.pixels != nullptr);
                const auto view  = ZHLN::COM::AdoptArrayView<uint8_t>(captured.pixels);
                const auto items = view->Items();
                ZHLN::Test::ExpectEq(items.size, kPixelBytes);

                const auto copied = graphics->CaptureFrame();
                if (!ZHLN::Test::ExpectTrue(copied.has_value())) {
                    return {};
                }
                static_assert(std::is_same_v<std::remove_cvref_t<decltype(*copied)>, ZHLN::CapturedFrame>);
                ZHLN::Test::ExpectTrue(copied->Valid());
                ZHLN::Test::ExpectEq(copied->pixels.size(), kPixelBytes);
                ZHLN::Test::ExpectEq(copied->BytesPerPixel(), size_t {4});
                // The null renderer reads back transparent black.
                ZHLN::Test::ExpectTrue(
                    std::all_of(copied->pixels.begin(), copied->pixels.end(), [](uint8_t byte) noexcept { return byte == 0u; }));
            }

            // The handle pinned the engine, so the device is still usable.
            const auto pinned = retained->AcquireCapturedImage();
            if (!ZHLN::Test::ExpectTrue(pinned.HasValue() && pinned.Value().pixels != nullptr)) {
                return {};
            }
            const auto pinnedView = ZHLN::COM::AdoptArrayView<uint8_t>(pinned.Value().pixels);
            ZHLN::Test::ExpectEq(pinnedView->Items().size, size_t {16u * 8u * 4u});
            return {};
        }

        // End-to-end deferred spawn: an intent entity with birth velocity
        // resolves through the real assets plugin and is born moving.
        std::expected<void, ZHLN::Test::TestFailure> deferred_spawn_birth_velocity() {
            auto created = ZHLN::Test::Scene::CreateHeadlessEngine("COM smoke: deferred spawn");
            if (!ZHLN::Test::ExpectTrue(created.has_value())) {
                return {};
            }
            auto& engine = **created;

            ZHLN::SharedLibrary lib;
            if (!ZHLN::Test::ExpectTrue(OpenAssetsPlugin(lib))) {
                return {};
            }
            auto factory = ZHLN::COM::ResolveVerifiedSymbol<&ZHLN::COM::CreateAppLayerRaw>(lib);
            if (!ZHLN::Test::ExpectTrue(factory != nullptr)) {
                return {};
            }
            auto layer = factory(nullptr);
            if (!ZHLN::Test::ExpectTrue(layer.HasValue())) {
                return {};
            }
            ZHLN::COM::Ref<ZHLN::IAppLayer> plugin = ZHLN::COM::Ref<ZHLN::IAppLayer>::Adopt(layer.Value());
            if (!ZHLN::Test::ExpectTrue(plugin->OnStart(&engine).HasValue())) {
                return {};
            }

            auto& entities = *engine.Entities();
            const ZHLN::Entity entity = entities.Spawn(
                ZHLN::Components::TransformComponent {.position = {0.0f, 10.0f, 0.0f}},
                ZHLN::Components::WorldTransformComponent {},
                ZHLN::PrimitiveRecipeComponent {
                    .recipe   = ZHLN::PrimitiveRecipe::Box({0.5f, 0.5f, 0.5f}),
                    .material = ZHLN::MaterialConfig::Basic(),
                    .body     = ZHLN::SpawnBody::Dynamic,
                    .motion   = {.velocity = {12.0f, 0.0f, 0.0f}},
                });
            if (!ZHLN::Test::ExpectTrue(entities.IsAlive(entity))) {
                return {};
            }
            for (int i = 0; i < 30; ++i) {
                if (!ZHLN::Test::ExpectTrue(engine.Tick(1.0f / 60.0f).HasValue())) {
                    return {};
                }
            }
            const auto* dyn = entities.Get<ZHLN::Components::DynamicBodyComponent>(entity);
            const auto* transform = entities.Get<ZHLN::Components::TransformComponent>(entity);
            ZHLN::Test::ExpectTrue(dyn != nullptr);
            ZHLN::Test::ExpectTrue(transform != nullptr && transform->position.x > 4.0f);
            plugin->OnStop(&engine);
            return {};
        }
    };
};

} // namespace
