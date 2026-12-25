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
#include <SharedLibrary/SharedLibrary.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/Engine/Components.hpp>

#include <cstddef>
#include <cstdint>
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

void MutableLoggerSystem(ILogger*) {}
void ConstLoggerSystem(const ILogger*) {}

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

struct LoggingProbe final : ZHLN::ILogger {
    mutable bool enabled = true;
    mutable unsigned writes = 0;
    mutable ZHLN::LogSeverity severity = ZHLN::LogSeverity::Off;
    mutable uint32_t line = 0;
    mutable std::string message;
    mutable std::string channel;

    uint32_t AddRef() noexcept override { return 1; }
    uint32_t Release() noexcept override { return 1; }
    void* QueryInterface(ZHLN::COM::InterfaceID) noexcept override { return nullptr; }
    bool IsEnabled(ZHLN::LogSeverity) const noexcept override { return enabled; }
    void Write(ZHLN::LogSeverity s, ZHLN::WireLogSource source, ZHLN::COM::StringView text) const noexcept override {
        ++writes;
        severity = s;
        line = source.line;
        message.assign(text.data, text.size);
        channel = source.channel.size ? std::string(source.channel.data, source.channel.size) : std::string {};
    }
    void Flush() const noexcept override {}
};

struct COMSmokeSuite {
    struct Tests {
        std::expected<void, ZHLN::Test::TestFailure> logger_static_helpers() {
            using ZHLN::ILogger;
            ILogger::Debug(nullptr, "{}", 1);
            ILogger::Info(nullptr, "{}", 1);
            ILogger::Warn(nullptr, ZHLN::WireLogChannel {"Net"}, "{}", 1);
            ILogger::Error(nullptr, "{}", 1);
            LoggingProbe probe;
            ZHLN::System::RunContext context {};
            using MutableState = ZHLN::SystemRegistrationDetail::UserState<&ZHLN::COMSmoke::MutableLoggerSystem, 0>;
            using ConstState = ZHLN::SystemRegistrationDetail::UserState<&ZHLN::COMSmoke::ConstLoggerSystem, 0>;
            MutableState mutableState {};
            ConstState constState {};
            static_assert(std::is_same_v<decltype(ZHLN::SystemRegistrationDetail::Resolve<&ZHLN::COMSmoke::MutableLoggerSystem, 0>(context, mutableState)), ILogger*>);
            static_assert(std::is_same_v<decltype(ZHLN::SystemRegistrationDetail::Resolve<&ZHLN::COMSmoke::ConstLoggerSystem, 0>(context, constState)), const ILogger*>);
            ZHLN::Test::ExpectTrue((ZHLN::SystemRegistrationDetail::Resolve<&ZHLN::COMSmoke::MutableLoggerSystem, 0>(context, mutableState) == nullptr));
            ZHLN::Test::ExpectTrue((ZHLN::SystemRegistrationDetail::Resolve<&ZHLN::COMSmoke::ConstLoggerSystem, 0>(context, constState) == nullptr));
            context.logger = &probe;
            ZHLN::Test::ExpectTrue((ZHLN::SystemRegistrationDetail::Resolve<&ZHLN::COMSmoke::MutableLoggerSystem, 0>(context, mutableState) == &probe));
            ZHLN::Test::ExpectTrue((ZHLN::SystemRegistrationDetail::Resolve<&ZHLN::COMSmoke::ConstLoggerSystem, 0>(context, constState) == &probe));
            const ILogger* log = &probe;
            const uint32_t line = __LINE__ + 1;
            ILogger::Warn(log, ZHLN::WireLogChannel {"Net"}, "value {}", 42);
            ZHLN::Test::ExpectEq(probe.writes, 1u);
            ZHLN::Test::ExpectTrue(probe.severity == ZHLN::LogSeverity::Warning);
            ZHLN::Test::ExpectEq(probe.message, std::string {"value 42"});
            ZHLN::Test::ExpectEq(probe.channel, std::string {"Net"});
            ZHLN::Test::ExpectEq(probe.line, line);
            ILogger::Info(log, "untagged");
            ZHLN::Test::ExpectTrue(probe.severity == ZHLN::LogSeverity::Info && probe.channel.empty());
            ILogger::Error(log, "error");
            ZHLN::Test::ExpectTrue(probe.severity == ZHLN::LogSeverity::Error);
            probe.enabled = false;
            ILogger::Warn(log, "disabled");
            ZHLN::Test::ExpectEq(probe.writes, 3u);
            return {};
        }

        std::expected<void, ZHLN::Test::TestFailure> plugin_manifest_parses_and_rejects() {
            const auto parsed = ZHLN::Plugin::ParsePluginManifest(
                "[plugin]\nname = \"smoke\"\nlibrary = \"zahlen_plugin_smoke\"\napi = 1\n");
            if (!ZHLN::Test::ExpectTrue(parsed.has_value())) {
                return {};
            }
            ZHLN::Test::ExpectEq(parsed->name, std::string {"smoke"});
            ZHLN::Test::ExpectEq(parsed->library, std::string {"zahlen_plugin_smoke"});

            // A manifest that declares an api this host does not speak is refused
            // by version number, so a manifest written for a different schema is
            // reported by name rather than parsed under the wrong rules.
            const auto unknownApi = ZHLN::Plugin::ParsePluginManifest(
                "[plugin]\nname = \"smoke\"\nlibrary = \"zahlen_plugin_smoke\"\napi = 2\n");
            ZHLN::Test::ExpectTrue(!unknownApi.has_value());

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
            // A headless engine keeps its offline mixer, so it lends an audio
            // device. Only an engine whose device failed to initialize lends none.
            ZHLN::Test::ExpectTrue(engine.Audio() != nullptr);
            if (auto* audio = engine.Audio()) {
                ZHLN::Test::ExpectFalse(audio->CreateVoice({}, ZHLN::Audio::Voice {}).HasValue());
            }
            return {};
        }

        // Capture returns a fixed-layout CapturedImage, and a retained device
        // handle keeps the engine alive: IGraphicsDevice is the engine object.
        std::expected<void, ZHLN::Test::TestFailure> graphics_acquire_captured_image() {
            ZHLN::COM::Ref<ZHLN::IGraphicsDevice> retained;
            uint64_t generation = 0;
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
                // The right name with a drifted signature hash is a different
                // interface, and Borrow refuses it.
                ZHLN::COM::InterfaceID drifted = ZHLN::COM::InterfaceIdOf<ZHLN::IGraphicsDevice>();
                drifted.low ^= 1ULL;
                ZHLN::Test::ExpectTrue(engine.Borrow(drifted) == nullptr);

                const auto back = ZHLN::COM::Ref<ZHLN::IEngine>::Adopt(graphics->Query<ZHLN::IEngine>());
                ZHLN::Test::ExpectTrue(static_cast<bool>(back));
                ZHLN::Test::ExpectTrue(back.Get() == &engine);
                retained = ZHLN::COM::Ref<ZHLN::IGraphicsDevice>::Adopt(graphics->Query<ZHLN::IGraphicsDevice>());
                ZHLN::Test::ExpectTrue(retained.Get() == graphics);

                // A capture reads back the last completed frame, so there has to be
                // one: the renderer refuses until the destination is acquired and drawn.
                engine.ProcessEvents();
                if (!ZHLN::Test::ExpectTrue(engine.Tick(1.0f / 60.0f).HasValue())) {
                    return {};
                }

                const auto image = graphics->AcquireCapturedImage();
                if (!ZHLN::Test::ExpectTrue(image.HasValue())) {
                    return {};
                }
                const ZHLN::CapturedImage captured = image.Value();
                ZHLN::Test::ExpectTrue(captured.pixels != nullptr);
                const auto view  = ZHLN::COM::AdoptArrayView<uint8_t>(captured.pixels);
                const auto items = view->Items();
                ZHLN::Test::ExpectEq(captured.extent.width, uint32_t {16});
                ZHLN::Test::ExpectEq(captured.extent.height, uint32_t {8});

                const auto copied = graphics->CaptureFrame();
                if (!ZHLN::Test::ExpectTrue(copied.has_value())) {
                    return {};
                }
                static_assert(std::is_same_v<std::remove_cvref_t<decltype(*copied)>, ZHLN::CapturedFrame>);
                ZHLN::Test::ExpectTrue(copied->Valid());
                ZHLN::Test::ExpectEq(copied->extent.width, captured.extent.width);
                ZHLN::Test::ExpectEq(copied->extent.height, captured.extent.height);
                ZHLN::Test::ExpectTrue(copied->format == captured.format);
                ZHLN::Test::ExpectEq(items.size, copied->PixelCount() * copied->BytesPerPixel());
                ZHLN::Test::ExpectEq(copied->pixels.size(), items.size);

                generation = graphics->DeviceGeneration();
            }

            // The handle pinned the engine, so it is still a live device.
            ZHLN::Test::ExpectEq(retained->DeviceGeneration(), generation);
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
            auto factory = ZHLN::COM::ResolveVerifiedSymbol<&ZHLN::COM::CreatePlugin>(lib);
            if (!ZHLN::Test::ExpectTrue(factory != nullptr)) {
                return {};
            }
            auto layer = ZHLN::CreatePluginFrom(factory, nullptr, nullptr);
            if (!ZHLN::Test::ExpectTrue(layer.has_value())) {
                return {};
            }
            // The engine is handed over as an ICapabilityHost, which is the whole
            // point: the same call works against an ILogicWorld.
            ZHLN::ICapabilityHost* host = &engine;
            auto&                   plugin = *layer;
            if (!ZHLN::Test::ExpectTrue(plugin->OnStart(host).HasValue())) {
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
            plugin->OnStop(host);
            return {};
        }
    };
};

} // namespace
