// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Unified COM application host: owns configuration, reflected CLI parsing
// (including built-in --fps-limit, --frames, --capture, and repeatable
// --plugin), process setup, frame pacing, staged IFramePipeline execution, C++
// layers, and dynamically loaded COM::IPlugin shared-library plugins. UI is
// not coupled here; UI-using hosts compose extensions/UI explicitly.
#include <App/Outcome.hpp>
#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetImporters.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <CommandLine/CommandLine.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/ErrorDetail.hpp>
#include <Zahlen/Core/Reflection/Class.hpp>
#include <Zahlen/Core/Reflection/Structs.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN {

class App;

// A layer may implement any subset of Start, Tick, BeforeRender, AfterTick,
// and Stop. Start runs once after engine creation; Tick runs after event/input
// pumping and before AdvanceFrame; BeforeRender runs after physics/simulation
// and transform propagation, before camera projection/culling/rendering;
// AfterTick runs immediately after FinishFrame (CurrentFrame() has advanced).
// Start, Tick, BeforeRender, and AfterTick may return void,
// std::expected<void, std::string>, std::expected<void, DetailedError>,
// std::expected<void, Enum>, COM::Result<void, Enum>, or AppFailure.
// Stop runs in reverse order before engine teardown for all entered layers
// (including a partially failed Start).
template <typename T>
concept AppLayer = requires(std::remove_cvref_t<T>& layer, IEngine& engine) { layer.Start(engine); } ||
                   requires(std::remove_cvref_t<T>& layer, IEngine& engine, float dt) { layer.Tick(engine, dt); } ||
                   requires(std::remove_cvref_t<T>& layer, IEngine& engine, float dt) { layer.BeforeRender(engine, dt); } ||
                   requires(std::remove_cvref_t<T>& layer, IEngine& engine) { layer.AfterTick(engine); } ||
                   requires(std::remove_cvref_t<T>& layer, IEngine& engine, float dt) { layer.AfterTick(engine, dt); } ||
                   requires(std::remove_cvref_t<T>& layer, IEngine& engine) { layer.Stop(engine); };

// App is compiled into zahlen_application (a static/source host library), not
// into libzahlen_engine, so it carries ZHLN_STATIC_API rather than ZHLN_API.
class ZHLN_STATIC_API App {
  public:
    App() = default;
    explicit App(EngineConfig config): _config(config) {
    }

    // --- Fluent configuration ------------------------------------------------
    // Explicit object parameters (`this auto&& self`) preserve value category
    // across fluent chains, so temporaries stay rvalues for ZHLN::Run/Main
    // without std::move(...) while named lvalues still require std::move(app).
    auto Title(this auto&& self, std::string_view title) noexcept -> decltype(self) {
        self._config.appName.assign(title);
        return std::forward<decltype(self)>(self);
    }
    auto Resolution(this auto&& self, uint32_t width, uint32_t height) noexcept -> decltype(self) {
        self._config.width  = width;
        self._config.height = height;
        return std::forward<decltype(self)>(self);
    }
    auto VSync(this auto&& self, bool enabled) noexcept -> decltype(self) {
        self._config.vsync = enabled;
        return std::forward<decltype(self)>(self);
    }
    auto Fullscreen(this auto&& self, bool enabled) noexcept -> decltype(self) {
        self._config.fullscreen = enabled;
        return std::forward<decltype(self)>(self);
    }
    auto Headless(this auto&& self, bool enabled) noexcept -> decltype(self) {
        self._config.headless = enabled;
        return std::forward<decltype(self)>(self);
    }
    auto Validation(this auto&& self, bool enabled) noexcept -> decltype(self) {
        self._config.validationMode = enabled ? ValidationMode::On : ValidationMode::Off;
        return std::forward<decltype(self)>(self);
    }
    auto Validation(this auto&& self, ValidationMode mode) noexcept -> decltype(self) {
        self._config.validationMode = mode;
        return std::forward<decltype(self)>(self);
    }
    auto MeshShading(this auto&& self, bool enabled) noexcept -> decltype(self) {
        self._config.enableMeshShading = enabled;
        return std::forward<decltype(self)>(self);
    }
    auto LogLevel(this auto&& self, ZHLN::LogLevel level) noexcept -> decltype(self) {
        self.LogLevelImpl(level);
        return std::forward<decltype(self)>(self);
    }

    auto Logger(this auto&& self, ILogger* logger) noexcept -> decltype(self) {
        self._logger = logger;
        return std::forward<decltype(self)>(self);
    }
    // Borrowed; the caller owns the clock's lifetime. When unset,
    // RunConfigured advances a default ZHLN::Clock({.maxDeltaTime = 0.1f}).
    auto Clock(this auto&& self, ZHLN::Clock* clock) noexcept -> decltype(self) {
        self._clock = clock;
        return std::forward<decltype(self)>(self);
    }
    // Borrowed; attached via ILoggerHub::AddSink to the default logger hub App
    // owns, so the sink observes mount, plugin, and engine startup while
    // honoring CLI --log-level. Ignored when Logger() supplies a custom logger.
    auto AddLogSink(this auto&& self, ILogger* sink) -> decltype(self) {
        self.AddLogSinkImpl(sink);
        return std::forward<decltype(self)>(self);
    }
    // The engine writes no crash dumps; the host keeps the convenience of
    // naming a path and does the write itself (see RunConfigured), so the
    // convenience survives without the engine owning a filesystem. Empty means
    // the cache-dir dump file the engine used to choose for itself.
    auto CrashDumpPath(this auto&& self, std::string_view path) -> decltype(self) {
        self._crashDumpPath.assign(path);
        return std::forward<decltype(self)>(self);
    }

    // Disable the native OS modal error dialog shown by ZHLN::Main() after
    // fatal device-loss teardown. Useful for automated hosts and tests without
    // setting ZHLN_NO_ERROR_DIALOG in the process environment.
    auto SuppressDialogs(this auto&& self, bool suppress = true) -> decltype(self) {
        self._suppressDialogs = suppress;
        return std::forward<decltype(self)>(self);
    }
    auto PhysicsLimits(this auto&& self, uint32_t bodies, uint32_t pairs, uint32_t contacts, uint32_t tempAllocBytes) noexcept -> decltype(self) {
        self._config.physics = PhysicsConfig {
            .maxBodies             = bodies,
            .maxBodyPairs          = pairs,
            .maxContactConstraints = contacts,
            .tempAllocatorSize     = tempAllocBytes,
        };
        return std::forward<decltype(self)>(self);
    }

    [[nodiscard]] auto Config() const noexcept -> const EngineConfig& {
        return _config;
    }
    [[nodiscard]] auto Title() const noexcept -> std::string_view {
        return std::string_view(Config().appName);
    }
    [[nodiscard]] auto Width() const noexcept -> uint32_t {
        return Config().width;
    }
    [[nodiscard]] auto Height() const noexcept -> uint32_t {
        return Config().height;
    }
    [[nodiscard]] auto Headless() const noexcept -> bool {
        return Config().headless;
    }

    // --- CLI customization ---------------------------------------------------
    // Application flags and reflected game launch structs share one parse with
    // EngineConfig plus built-in --fps-limit, --frames, --capture, and --plugin.
    // For custom flags call `app.CLI().Add(...)` or `app.CLI().Extend(...)`.
    [[nodiscard]] auto CLI() noexcept -> ZHLN::CLI::Parser& {
        return _cli;
    }
    [[nodiscard]] auto CLI() const noexcept -> const ZHLN::CLI::Parser& {
        return _cli;
    }

    template <typename ConfigStruct>
        requires(!std::is_const_v<ConfigStruct> && std::is_class_v<ConfigStruct>)
    auto WithConfig(this auto&& self, ConfigStruct& target) -> decltype(self) {
        self._cli.Bind(target);
        return std::forward<decltype(self)>(self);
    }

    // --- Lifecycle, layers, and dynamic COM plugins --------------------------
    auto Install(this auto&& self, std::nullptr_t) -> decltype(self) {
        return std::forward<decltype(self)>(self);
    }

    // Runs after engine creation and before any layer starts. Takes the engine
    // and nothing else: a host that has to mount something before a layer asks
    // for it says so on App itself (MountPak / MountDirectory) instead of
    // threading a services payload through a callback.
    // The return type is checked where it is known -- inside InvokeAppCallback, with a
    // message that names the five shapes a layer may answer in. It is not a constraint
    // here because it never chose between overloads: a callable cannot bind to
    // std::nullptr_t, so the overload above is already the only other candidate.
    template <typename Installer>
        requires(
            !std::same_as<std::remove_cvref_t<Installer>, std::nullptr_t> && std::copy_constructible<std::decay_t<Installer>> &&
            std::invocable<std::decay_t<Installer>&, IEngine&>
        )
    auto Install(this auto&& self, Installer&& installer) -> decltype(self) {
        using Stored = std::decay_t<Installer>;
        if constexpr (requires(const Stored& fn) { static_cast<bool>(fn); }) {
            if (!installer) {
                return std::forward<decltype(self)>(self);
            }
        }
        self._installers.push_back([fn = Stored(std::forward<Installer>(installer))](IEngine& engine) mutable -> std::expected<void, AppFailure> {
            return App::InvokeAppCallback<AppError::SceneInitFailed>(fn, engine);
        });
        return std::forward<decltype(self)>(self);
    }

    // Register a reflected free-function system during App installation. The
    // selected stage and optional anchor are resolved by the engine scheduler;
    // the token is unregistered before engine teardown. COM plugin layers can
    // use the same AddSystem helper from OnStart and store the returned token.
    template <auto Fn>
    auto AddSystem(
        this auto&& self, System::Stage stage, System::Placement placement = System::Placement::Append,
        std::string_view anchor = {}
    ) -> decltype(self) {
        self._systemInstallers.push_back([stage, placement, anchor](IEngine& engine, const void* owner) -> std::expected<void, AppFailure> {
            ISystemScheduler* scheduler = engine.Scheduler();
            if (scheduler == nullptr) return std::unexpected(AppFailure(AppError::SubsystemFailure));
            auto registered = ZHLN::AddSystem<Fn>(*scheduler, stage, placement, anchor, owner);
            if (!registered.has_value()) return std::unexpected(AppFailure::From(AppError::SubsystemFailure, registered.error()));
            return {};
        });
        return std::forward<decltype(self)>(self);
    }

    // --- Host asset configuration (pure passive config) ----------------------
    //
    // App never owns a live HostAssets object, file provider, or importer
    // registry during configuration: MountPak / MountDirectory record mounts
    // that the private runtime runner applies when Run/Main creates the
    // engine, and callers that need to probe or mount files before Main() build
    // HostAssets themselves and inject it downward via AssetProvider /
    // AssetImporters. Layers receive those interfaces via IEngine::Services().
    auto MountPak(this auto&& self, std::string_view pakPath) -> decltype(self) {
        self.MountPakImpl(pakPath);
        return std::forward<decltype(self)>(self);
    }
    auto MountDirectory(
        this auto&& self, std::string_view hostPath, std::string_view virtualPrefix = {}, bool caseInsensitive = false
    ) -> decltype(self) {
        self.MountDirectoryImpl(hostPath, virtualPrefix, caseInsensitive);
        return std::forward<decltype(self)>(self);
    }
    auto AssetProvider(this auto&& self, COM::Ref<IAssetFileProvider> provider) noexcept -> decltype(self) {
        self.AssetProviderImpl(std::move(provider));
        return std::forward<decltype(self)>(self);
    }
    auto AssetImporters(this auto&& self, COM::Ref<IAssetImporters> importers) noexcept -> decltype(self) {
        self.AssetImportersImpl(std::move(importers));
        return std::forward<decltype(self)>(self);
    }

    // Validate or acquire application resources after CLI parsing and early
    // exits, before process setup, plugin loading, or engine creation.
    //
    // Takes anything a layer lifecycle may return, for the reason AddLayer does:
    // the static checks a client makes before an engine exists are *its*
    // conditions, and its own annotated enum says them better than a sentence this
    // layer would have to carry as text. The seam renders that enum while it is
    // still typed (see InvokeAppCallback), so a host's vocabulary survives without
    // App ever naming it.
    template <typename Prepare>
    auto BeforeEngineCreate(this auto&& self, Prepare&& prepare) -> decltype(self) {
        using Stored  = std::decay_t<Prepare>;
        self._prepare = [fn = Stored(std::forward<Prepare>(prepare))]() mutable -> std::expected<void, AppFailure> {
            return App::InvokeAppCallback<AppError::PreparationFailed>(fn);
        };
        return std::forward<decltype(self)>(self);
    }

    template <AppLayer Layer, typename... Args>
        requires std::constructible_from<std::remove_cvref_t<Layer>, Args...>
    auto EmplaceLayer(this auto&& self, Args&&... args) -> decltype(self) {
        self._entries.push_back(App::LayerEntry {.slot = App::MakeLayerSlot<Layer>(std::forward<Args>(args)...)});
        return std::forward<decltype(self)>(self);
    }

    template <AppLayer Layer>
        requires std::constructible_from<std::remove_cvref_t<Layer>, Layer>
    auto AddLayer(this auto&& self, Layer&& layer) -> decltype(self) {
        return std::forward<decltype(self)>(self).template EmplaceLayer<std::remove_cvref_t<Layer>>(std::forward<Layer>(layer));
    }

    // Wrap an already-created COM::IPlugin into the layer list at this point in
    // registration order. The host hands it the engine as an ICapabilityHost, so
    // the same plugin object also runs unchanged on an ILogicWorld.
    auto AddPlugin(this auto&& self, COM::Ref<IPlugin> plugin) -> decltype(self) {
        self.AddPluginImpl(std::move(plugin));
        return std::forward<decltype(self)>(self);
    }

    // Load a COM::IPlugin shared library during Run/Main at this point in
    // registration order. `spec` may be an explicit file path or a bare plugin
    // name such as "freecam" (resolved to libzahlen_plugin_<name>.so/.dylib or
    // zahlen_plugin_<name>.dll).
    //
    // Node payload bytes in `config` are copied into the request, but a payload
    // is a fixed-layout struct and that copy is byte for byte -- so any
    // non-owning pointer inside it (a COM::StringView, a COM::Span) still points
    // at the caller's storage, which must stay alive until Run/Main has loaded
    // the plugins. Use the typed overload below, which owns what it is given.
    // With `required = false`, a missing shared library is silently skipped,
    // while a present-but-malformed library (or one rejecting its
    // configuration) still fails Run(). Calling LoadPlugin() again with the
    // same `spec` replaces the earlier request in place.
    // The core "assets" plugin is always loaded first and strictly required by
    // App (failing immediately with AppError::PluginNotFound if missing); call
    // LoadPlugin("assets", config) only to supply a custom config chain.
    auto LoadPlugin(
        this auto&& self, std::string_view spec, const COM::ChainInNode* config = nullptr, bool required = true
    ) -> decltype(self) {
        self.LoadPluginImpl(spec, config, required);
        return std::forward<decltype(self)>(self);
    }

    // The typed spelling, and the one to prefer. The payload types are known
    // here, so the request can own everything they point at: each config is
    // copied, every COM::StringView and COM::Span inside it -- at any depth --
    // is deep-copied into storage the request holds, and the chain node is
    // built from that copy. Nothing the caller passed has to outlive this call.
    //
    // The ChainInNode* overload above cannot promise that. On the wire a node's
    // type is a hash rather than a type, so its interior pointers cannot be
    // found afterwards, and a caller passing a chain that contains a
    // COM::StringView must keep the characters alive until Run.
    template <COM::ChainPayload... Ts>
        requires (sizeof...(Ts) > 0)
    auto LoadPlugin(this auto&& self, std::string_view spec, bool required, const Ts&... configs) -> decltype(self) {
        PluginRequest req;
        req.spec     = std::string(spec);
        req.required = required;
        AppendOwnedChain(req, configs...);
        self.LoadPluginRequestImpl(std::move(req));
        return std::forward<decltype(self)>(self);
    }

    auto OnStart(this auto&& self, std::nullptr_t) noexcept -> decltype(self) {
        self._start = {};
        return std::forward<decltype(self)>(self);
    }

    template <typename StartFn>
        requires(
            !std::same_as<std::remove_cvref_t<StartFn>, std::nullptr_t> && std::copy_constructible<std::decay_t<StartFn>> &&
            std::invocable<std::decay_t<StartFn>&, IEngine&>
        )
    auto OnStart(this auto&& self, StartFn&& start) -> decltype(self) {
        using Stored = std::decay_t<StartFn>;
        if constexpr (requires(const Stored& fn) { static_cast<bool>(fn); }) {
            if (!start) {
                self._start = {};
                return std::forward<decltype(self)>(self);
            }
        }
        self._start = [fn = Stored(std::forward<StartFn>(start))](IEngine& engine) mutable -> std::expected<void, AppFailure> {
            return App::InvokeAppCallback<AppError::SceneInitFailed>(fn, engine);
        };
        return std::forward<decltype(self)>(self);
    }

    auto AfterTick(this auto&& self, std::nullptr_t) noexcept -> decltype(self) {
        self._afterTick = {};
        return std::forward<decltype(self)>(self);
    }

    template <typename PostFrame>
        requires(
            !std::same_as<std::remove_cvref_t<PostFrame>, std::nullptr_t> && std::copy_constructible<std::decay_t<PostFrame>> &&
            (std::invocable<std::decay_t<PostFrame>&, IEngine&> || std::invocable<std::decay_t<PostFrame>&, IEngine&, float>)
        )
    auto AfterTick(this auto&& self, PostFrame&& callback) -> decltype(self) {
        using Stored = std::decay_t<PostFrame>;
        if constexpr (requires(const Stored& fn) { static_cast<bool>(fn); }) {
            if (!callback) {
                self._afterTick = {};
                return std::forward<decltype(self)>(self);
            }
        }
        if constexpr (std::invocable<Stored&, IEngine&, float>) {
            self._afterTick = [fn = Stored(std::forward<PostFrame>(callback))](IEngine& engine, float dt) mutable -> std::expected<void, AppFailure> {
                return App::InvokeAppCallback<AppError::FrameTickFailed>(fn, engine, dt);
            };
        } else {
            self._afterTick = [fn = Stored(std::forward<PostFrame>(callback))](IEngine& engine, float) mutable -> std::expected<void, AppFailure> {
                return App::InvokeAppCallback<AppError::FrameTickFailed>(fn, engine);
            };
        }
        return std::forward<decltype(self)>(self);
    }

  private:
    // --- Callback machinery ---------------------------------------------------
    //
    // A plugin layer cannot name AppFailure: plugins do not see this header, and a
    // plugin's own enum is the code the component that raises it owns. So a layer
    // lifecycle may answer in void, in AppFailure, in a COM::Result<void>, or in its
    // own enum -- and that last answer stops at this seam, because the question a
    // host can act on is still "which app phase failed". Nothing is lost by that
    // translation: the plugin's code travels beside it as AppFailure::cause, taken
    // while it is still typed (ErrorSummary::Of) and rendered only by the one line
    // ExitStatus prints.
    //
    // All of it is private on purpose. Everything in an installed header is public
    // API: a namespace above the class would be encapsulation by convention,
    // nameable and specializable by any consumer. Member bodies are complete-class
    // contexts, so the lambdas in Install, OnStart, AfterTick, AddLayer and
    // BindLogic reach these declarations, and nothing outside App can.
    template <typename R>
    struct IsVoidComResult: std::false_type {};
    template <typename E>
        requires std::is_enum_v<E>
    struct IsVoidComResult<COM::Result<void, E>>: std::true_type {};

    template <typename R>
    struct IsDetailedExpected: std::false_type {};
    template <typename E>
        requires DetailedError<E>
    struct IsDetailedExpected<std::expected<void, E>>: std::true_type {};

    template <typename R>
    struct IsEnumExpected: std::false_type {};
    template <typename E>
        requires(std::is_enum_v<E> && !std::same_as<E, AppError>)
    struct IsEnumExpected<std::expected<void, E>>: std::true_type {};

    template <typename R>
    static constexpr bool kValidAppCallbackReturn = std::is_void_v<R> || std::same_as<R, std::expected<void, AppFailure>> ||
                                                    std::same_as<R, std::expected<void, AppError>> ||
                                                    std::same_as<R, std::expected<void, std::string>> || IsDetailedExpected<R>::value ||
                                                    IsEnumExpected<R>::value || IsVoidComResult<R>::value;

    template <AppError Phase, typename Fn, typename... Args>
    static auto InvokeAppCallback(Fn&& fn, Args&&... args) -> std::expected<void, AppFailure> {
        using Ret = std::remove_cvref_t<std::invoke_result_t<Fn, Args...>>;
        if constexpr (!kValidAppCallbackReturn<Ret>) {
            static_assert(
                kValidAppCallbackReturn<Ret>,
                "An App callback must return void, std::expected<void, std::string>, std::expected<void, DetailedError>, "
                "std::expected<void, Enum>, COM::Result<void, Enum>, std::expected<void, AppFailure>, or std::expected<void, AppError>."
            );
            return {};
        } else if constexpr (std::is_void_v<Ret>) {
            std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
            return {};
        } else if constexpr (std::same_as<Ret, std::expected<void, AppFailure>>) {
            return std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
        } else if constexpr (std::same_as<Ret, std::expected<void, AppError>>) {
            const auto res = std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
            if (!res) {
                return std::unexpected(AppFailure(res.error()));
            }
            return {};
        } else if constexpr (std::same_as<Ret, std::expected<void, std::string>>) {
            auto res = std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
            if (!res) {
                return std::unexpected(AppFailure(Phase, std::move(res.error())));
            }
            return {};
        } else if constexpr (IsDetailedExpected<Ret>::value) {
            auto res = std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
            if (!res) {
                return std::unexpected(AppFailure(Phase, ErrorSummary::Of(res.error().code), std::string(std::string_view(res.error().detail))));
            }
            return {};
        } else if constexpr (IsVoidComResult<Ret>::value) {
            const Ret res = std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
            if (!res.HasValue()) {
                return std::unexpected(AppFailure::From(Phase, res.Error()));
            }
            return {};
        } else {
            const Ret res = std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
            if (!res) {
                return std::unexpected(AppFailure::From(Phase, res.error()));
            }
            return {};
        }
    }

    // A plugin layer and a plain C++ layer are driven through the same five
    // pointers. A plugin that implements none of IPluginTick,
    // IPluginBeforeRender or IPluginAfterTick leaves the matching pointer null
    // and is never called between OnStart and OnStop -- the frame loop tests for
    // null rather than calling a no-op. The host arrives as ICapabilityHost so a
    // plugin, which can be loaded into either kind of host, fits the same slot.
    struct LayerSlot {
        std::shared_ptr<void> state;
        std::expected<void, AppFailure> (*start)(void*, ICapabilityHost&)               = nullptr;
        std::expected<void, AppFailure> (*tick)(void*, ICapabilityHost&, float)         = nullptr;
        std::expected<void, AppFailure> (*beforeRender)(void*, ICapabilityHost&, float) = nullptr;
        std::expected<void, AppFailure> (*afterTick)(void*, ICapabilityHost&, float)    = nullptr;
        void (*stop)(void*, ICapabilityHost&)                                           = nullptr;
        // True when the state behind these pointers is a COM::IPlugin rather
        // than a plain C++ layer. The two differ in one observable way, and the
        // startup loop turns on it: a C++ layer whose Start fails may already
        // own partial resources, so it is stopped anyway, while a plugin whose
        // OnStart fails is never given an OnStop -- IPlugin documents that
        // guarantee, and a plugin like AssetsPlugin that already unwound itself
        // inside OnStart would otherwise be stopped twice.
        bool isPlugin = false;
    };

    struct StoredChainNode {
        uint64_t               sType      = 0;
        uint64_t               layoutHash = 0;
        uint32_t               size       = 0;
        bool                   hasPayload = false;
        std::vector<std::byte> payload;
    };

    struct PluginRequest {
        std::string                  spec;
        bool                         required     = true;
        bool                         invalidChain = false;
        std::vector<StoredChainNode> chain;
        // Storage the payloads in `chain` point into. A chain payload is a
        // fixed-layout struct, so copying one copies its pointers; a
        // COM::StringView or COM::Span field inside it would otherwise keep
        // pointing at the caller's storage, which is destroyed long before Run
        // loads anything. The typed LoadPlugin overload fills these in and
        // repoints the fields, so a request owns everything it refers to.
        //
        // Inner buffers are heap allocations, so a pointer taken into one stays
        // valid when this request is moved into App's entry list.
        std::vector<std::vector<char>>     ownedText;
        std::vector<std::vector<std::byte>> ownedElements;
    };

    struct LayerEntry {
        LayerSlot     slot;
        PluginRequest plugin;
        bool          isPlugin = false;
    };

    using EngineHook = std::function<std::expected<void, AppFailure>(IEngine&)>;
    using Update     = std::function<std::expected<void, AppFailure>(IEngine&, float)>;

    [[nodiscard]] static constexpr auto MakeSpan(int argc, char* argv[]) noexcept -> std::span<char* const> {
        return argc > 0 ? std::span<char* const>(argv, static_cast<size_t>(argc)) : std::span<char* const> {};
    }

    template <typename GameLogic>
    static auto BindLogic(GameLogic& logic) -> Update {
        if constexpr (std::invocable<GameLogic&, IEngine&, float>) {
            return [&logic](IEngine& engine, float dt) -> std::expected<void, AppFailure> {
                return InvokeAppCallback<AppError::FrameTickFailed>(logic, engine, dt);
            };
        } else {
            return [&logic](IEngine& engine, float) -> std::expected<void, AppFailure> {
                return InvokeAppCallback<AppError::FrameTickFailed>(logic, engine);
            };
        }
    }

    struct DeviceLostReport {
        std::string appName;
        std::string gpuName;
        std::string dumpPath;
        bool        dumpWritten    = false;
        bool        customDumpSink = false;
        bool        interactive    = false;
    };

    template <AppLayer Layer, typename... Args>
        requires std::constructible_from<std::remove_cvref_t<Layer>, Args...>
    [[nodiscard]] static auto MakeLayerSlot(Args&&... args) -> LayerSlot {
        using Stored = std::remove_cvref_t<Layer>;
        LayerSlot slot;
        slot.state = std::make_shared<Stored>(std::forward<Args>(args)...);
        if constexpr (requires(Stored& l, IEngine& engine) { l.Start(engine); }) {
            slot.start = [](void* state, ICapabilityHost& host) -> std::expected<void, AppFailure> {
                IEngine* engine = host.Borrow<IEngine>();
                if (engine == nullptr) return std::unexpected(AppFailure(AppError::SceneInitFailed));
                return InvokeAppCallback<AppError::SceneInitFailed>(
                    [](Stored& l, IEngine& e) -> decltype(auto) { return l.Start(e); }, *static_cast<Stored*>(state), *engine
                );
            };
        }
        if constexpr (requires(Stored& l, IEngine& engine, float dt) { l.Tick(engine, dt); }) {
            slot.tick = [](void* state, ICapabilityHost& host, float dt) -> std::expected<void, AppFailure> {
                IEngine* engine = host.Borrow<IEngine>();
                if (engine == nullptr) return std::unexpected(AppFailure(AppError::FrameTickFailed));
                return InvokeAppCallback<AppError::FrameTickFailed>(
                    [](Stored& l, IEngine& e, float step) -> decltype(auto) { return l.Tick(e, step); }, *static_cast<Stored*>(state), *engine, dt
                );
            };
        }
        if constexpr (requires(Stored& l, IEngine& engine, float dt) { l.BeforeRender(engine, dt); }) {
            slot.beforeRender = [](void* state, ICapabilityHost& host, float dt) -> std::expected<void, AppFailure> {
                IEngine* engine = host.Borrow<IEngine>();
                if (engine == nullptr) return std::unexpected(AppFailure(AppError::FrameTickFailed));
                return InvokeAppCallback<AppError::FrameTickFailed>(
                    [](Stored& l, IEngine& e, float step) -> decltype(auto) { return l.BeforeRender(e, step); }, *static_cast<Stored*>(state), *engine, dt
                );
            };
        }
        if constexpr (requires(Stored& l, IEngine& engine, float dt) { l.AfterTick(engine, dt); }) {
            slot.afterTick = [](void* state, ICapabilityHost& host, float dt) -> std::expected<void, AppFailure> {
                IEngine* engine = host.Borrow<IEngine>();
                if (engine == nullptr) return std::unexpected(AppFailure(AppError::FrameTickFailed));
                return InvokeAppCallback<AppError::FrameTickFailed>(
                    [](Stored& l, IEngine& e, float step) -> decltype(auto) { return l.AfterTick(e, step); }, *static_cast<Stored*>(state), *engine, dt
                );
            };
        } else if constexpr (requires(Stored& l, IEngine& engine) { l.AfterTick(engine); }) {
            slot.afterTick = [](void* state, ICapabilityHost& host, float) -> std::expected<void, AppFailure> {
                IEngine* engine = host.Borrow<IEngine>();
                if (engine == nullptr) return std::unexpected(AppFailure(AppError::FrameTickFailed));
                return InvokeAppCallback<AppError::FrameTickFailed>(
                    [](Stored& l, IEngine& e) -> decltype(auto) { return l.AfterTick(e); }, *static_cast<Stored*>(state), *engine
                );
            };
        }
        if constexpr (requires(Stored& l, IEngine& engine) { l.Stop(engine); }) {
            slot.stop = [](void* state, ICapabilityHost& host) {
                if (IEngine* engine = host.Borrow<IEngine>()) static_cast<Stored*>(state)->Stop(*engine);
            };
        }
        return slot;
    }

    struct ResolvedPlugin {
        std::string              name;
        std::string              libraryStem;
        std::filesystem::path    manifestPath;
        std::vector<std::string> before;
        bool                     hotReload = false;
    };

    struct PluginResolution {
        std::vector<ResolvedPlugin> loadOrder;
        std::vector<std::string>    knownNames;
    };

    using PluginResolverFn = std::expected<PluginResolution, AppFailure> (*)(std::span<const std::string>);

    struct MountSpec {
        std::string hostPath;
        std::string virtualPrefix;
        bool        isPak           = false;
        bool        caseInsensitive = false;
    };

    void LogLevelImpl(ZHLN::LogLevel level) noexcept;
    void AddLogSinkImpl(ILogger* sink);
    void MountPakImpl(std::string_view pakPath);
    void MountDirectoryImpl(std::string_view hostPath, std::string_view virtualPrefix, bool caseInsensitive);
    void AssetProviderImpl(COM::Ref<IAssetFileProvider> provider) noexcept;
    void AssetImportersImpl(COM::Ref<IAssetImporters> importers) noexcept;
    void AddPluginImpl(COM::Ref<IPlugin> plugin);
    void LoadPluginImpl(std::string_view spec, const COM::ChainInNode* config, bool required);
    void LoadPluginRequestImpl(PluginRequest request);
    // Appends one stored node per node of `config`, in chain order, marking the
    // request invalid if the chain is deeper than the wire format allows.
    static void AppendChainNodes(PluginRequest& request, const COM::ChainInNode* config);

    // Repoints one field of a copied chain payload at storage `request` owns.
    // A COM::StringView is copied into ownedText. A COM::Span is copied into
    // ownedElements, and an element that is itself a struct is walked so that
    // the views inside it move too. A nested struct is walked for the same
    // reason. Anything else a chain payload may contain is trivially copyable
    // by construction -- COM::ChainPayload requires it -- so copying the
    // payload already copied it.
    //
    // COM::Span publishes no element typedef. The element type is the pointee
    // of its `data` member, and the nested requirement ties that pointee back
    // to the Span type, so a struct that merely has members named `data` and
    // `size` is not copied as one. The check has to live inside the
    // requires-expression: a requires-expression is false for a field type
    // without those members, while `&&` between two ordinary conditions would
    // still have to form `field.data` for every field type.
    template <typename Field>
    static void DeepCopyField(Field& field, PluginRequest& request) {
        using F = std::remove_cvref_t<Field>;
        if constexpr (std::is_same_v<F, COM::StringView>) {
            const std::string_view view = field;
            request.ownedText.emplace_back(view.begin(), view.end());
            field = COM::StringView(request.ownedText.back().data(), request.ownedText.back().size());
        } else if constexpr (requires(F span) {
                      span.data;
                      span.size;
                      requires std::is_same_v<F, COM::Span<std::remove_pointer_t<decltype(span.data)>>>;
                  }) {
            using Element        = std::remove_pointer_t<decltype(field.data)>;
            using MutableElement = std::remove_const_t<Element>;
            // The copy lives in std::vector<std::byte> storage, which is aligned
            // for max_align_t at most, so an element aligned beyond that cannot
            // be a span payload.
            static_assert(alignof(MutableElement) <= alignof(std::max_align_t), "A COM::Span chain payload element may not be over-aligned.");
            const size_t count = field.size;
            if (field.data != nullptr && count > 0) {
                request.ownedElements.emplace_back(count * sizeof(MutableElement));
                std::memcpy(
                    request.ownedElements.back().data(), static_cast<const void*>(field.data), request.ownedElements.back().size());
                auto* copied = reinterpret_cast<MutableElement*>(request.ownedElements.back().data());
                if constexpr (std::is_aggregate_v<MutableElement> && !std::is_scalar_v<MutableElement> && !std::is_array_v<MutableElement>) {
                    for (size_t i = 0; i < count; ++i) {
                        DeepCopyViews(copied[i], request);
                    }
                }
                field.data = copied;
            }
        } else if constexpr (std::is_aggregate_v<F> && !std::is_scalar_v<F> && !std::is_array_v<F> && requires { sizeof(F); }) {
            DeepCopyViews(field, request);
        }
    }

    // Repoints every view field of `value`, at any depth, at storage `request`
    // owns. The caller's payload keeps its shape; only what it refers to moves.
    template <typename T>
    static void DeepCopyViews(T& value, PluginRequest& request) {
        Reflect::ForEachField(value, [&](auto& field) noexcept { DeepCopyField(field, request); });
    }

    // Builds one stored node per config, after repointing everything each
    // payload refers to at storage `request` owns. The copies are kept in a
    // tuple so that every payload is still alive at the moment its bytes are
    // taken -- the chain built from them points into that tuple, and
    // AppendChainNodes reads through it.
    template <COM::ChainPayload... Ts>
    static void AppendOwnedChain(PluginRequest& request, const Ts&... configs) {
        std::tuple<std::remove_cvref_t<Ts>...> owned {configs...};
        std::apply(
            [&request](auto&... copies) {
                (DeepCopyViews(copies, request), ...);
                const auto chain = COM::InChain(copies...);
                AppendChainNodes(request, chain.Head());
            },
            owned);
    }

    static auto MakePluginSlot(COM::Ref<IPlugin> plugin) -> LayerSlot;
    static auto CapturePluginRequest(std::string_view spec, bool required, const COM::ChainInNode* config) -> PluginRequest;
    [[nodiscard]] static auto ResolveNamedPlugins(std::span<const std::string> names) -> std::expected<PluginResolution, AppFailure>;
    static auto ExitStatus(const AppRunResult& result) -> int;
    [[nodiscard]] static auto ExitStatusForRun(
        const AppRunResult& result, bool suppressDialogs, const std::optional<DeviceLostReport>& deviceLostReport
    ) -> int;

    [[nodiscard]] static auto RunConfigured(
        App&&                           app,
        const EngineConfig&             config,
        const Update&                   update,
        uint32_t                        fpsLimit,
        std::vector<LayerSlot>          hostLayers    = {},
        std::optional<DeviceLostReport>* outDeviceLost = nullptr
    ) -> AppRunResult;
    [[nodiscard]] static auto RunFromCLI(
        App&&                           app,
        EngineConfig                    config,
        std::span<char* const>          args,
        const Update&                   update,
        std::optional<DeviceLostReport>* outDeviceLost = nullptr
    ) -> AppRunResult;

    friend struct AppAccess;

    ILogger*                                         _logger = nullptr;
    ZHLN::Clock*                                     _clock  = nullptr;
    std::vector<ILogger*>                            _logSinks;
    std::vector<MountSpec>                           _mounts;
    COM::Ref<IAssetFileProvider>                     _externalFiles;
    COM::Ref<IAssetImporters>                        _externalImporters;
    EngineConfig                                     _config;
    std::function<std::expected<void, AppFailure>()> _prepare;
    EngineHook                                       _start;
    Update                                           _afterTick;
    using SystemInstaller = std::function<std::expected<void, AppFailure>(IEngine&, const void*)>;
    std::vector<EngineHook>                          _installers;
    std::vector<SystemInstaller>                     _systemInstallers;
    ZHLN::CLI::Parser                                _cli;
    std::vector<LayerEntry>                          _entries;
    PluginResolverFn                                 _resolvePlugins = nullptr;
    std::string                                      _crashDumpPath;
    bool                                             _suppressDialogs = false;
};

// Free-function entry points that consume the passive App config by rvalue
// and hand execution to a private runner hidden inside Application.cpp.
struct AppAccess {
    using MountSpec        = App::MountSpec;
    using EngineHook       = App::EngineHook;
    using Update           = App::Update;
    using LayerEntry       = App::LayerEntry;
    using PluginResolverFn = App::PluginResolverFn;

    [[nodiscard]] static auto Run(App&& app) -> AppRunResult {
        const EngineConfig config = app._config;
        return App::RunConfigured(std::move(app), config, {}, 0);
    }
    [[nodiscard]] static auto Run(App&& app, std::span<char* const> args) -> AppRunResult {
        const EngineConfig config = app._config;
        if (args.empty()) {
            return App::RunConfigured(std::move(app), config, {}, 0);
        }
        return App::RunFromCLI(std::move(app), config, args, {});
    }
    template <typename GameLogic>
    [[nodiscard]] static auto Run(App&& app, GameLogic&& logic) -> AppRunResult {
        const EngineConfig config = app._config;
        return App::RunConfigured(std::move(app), config, App::BindLogic(logic), 0);
    }
    template <typename GameLogic>
    [[nodiscard]] static auto Run(App&& app, std::span<char* const> args, GameLogic&& logic) -> AppRunResult {
        const EngineConfig config = app._config;
        if (args.empty()) {
            return App::RunConfigured(std::move(app), config, App::BindLogic(logic), 0);
        }
        return App::RunFromCLI(std::move(app), config, args, App::BindLogic(logic));
    }
    [[nodiscard]] static auto Main(App&& app) -> int {
        const EngineConfig                   config          = app._config;
        const bool                           suppressDialogs = app._suppressDialogs;
        std::optional<App::DeviceLostReport> report;
        const auto                           result = App::RunConfigured(std::move(app), config, {}, 0, {}, &report);
        return App::ExitStatusForRun(result, suppressDialogs, report);
    }
    [[nodiscard]] static auto Main(App&& app, std::span<char* const> args) -> int {
        const EngineConfig                   config          = app._config;
        const bool                           suppressDialogs = app._suppressDialogs;
        std::optional<App::DeviceLostReport> report;
        const auto                           result = args.empty()
                                                          ? App::RunConfigured(std::move(app), config, {}, 0, {}, &report)
                                                          : App::RunFromCLI(std::move(app), config, args, {}, &report);
        return App::ExitStatusForRun(result, suppressDialogs, report);
    }
    template <typename GameLogic>
    [[nodiscard]] static auto Main(App&& app, GameLogic&& logic) -> int {
        const EngineConfig                   config          = app._config;
        const bool                           suppressDialogs = app._suppressDialogs;
        std::optional<App::DeviceLostReport> report;
        const auto                           result = App::RunConfigured(std::move(app), config, App::BindLogic(logic), 0, {}, &report);
        return App::ExitStatusForRun(result, suppressDialogs, report);
    }
    template <typename GameLogic>
    [[nodiscard]] static auto Main(App&& app, std::span<char* const> args, GameLogic&& logic) -> int {
        const EngineConfig                   config          = app._config;
        const bool                           suppressDialogs = app._suppressDialogs;
        std::optional<App::DeviceLostReport> report;
        const auto                           result = args.empty()
                                                          ? App::RunConfigured(std::move(app), config, App::BindLogic(logic), 0, {}, &report)
                                                          : App::RunFromCLI(std::move(app), config, args, App::BindLogic(logic), &report);
        return App::ExitStatusForRun(result, suppressDialogs, report);
    }
    [[nodiscard]] static auto NullArgExitStatus() -> int {
        return App::ExitStatus(std::unexpected(AppFailure(AppError::NullArgumentVector)));
    }
    [[nodiscard]] static auto MakeArgSpan(int argc, char* argv[]) noexcept -> std::span<char* const> {
        return App::MakeSpan(argc, argv);
    }
};

[[nodiscard]] inline auto Run(App&& app) -> AppRunResult {
    return AppAccess::Run(std::move(app));
}
[[nodiscard]] inline auto Run(App&& app, std::span<char* const> args) -> AppRunResult {
    return AppAccess::Run(std::move(app), args);
}
[[nodiscard]] inline auto Run(App&& app, int argc, char* argv[]) -> AppRunResult {
    if (argc < 0 || (argc > 0 && argv == nullptr)) {
        return std::unexpected(AppFailure(AppError::NullArgumentVector));
    }
    return AppAccess::Run(std::move(app), AppAccess::MakeArgSpan(argc, argv));
}
template <typename GameLogic>
    requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
[[nodiscard]] inline auto Run(App&& app, GameLogic&& logic) -> AppRunResult {
    return AppAccess::Run(std::move(app), std::forward<GameLogic>(logic));
}
template <typename GameLogic>
    requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
[[nodiscard]] inline auto Run(App&& app, std::span<char* const> args, GameLogic&& logic) -> AppRunResult {
    return AppAccess::Run(std::move(app), args, std::forward<GameLogic>(logic));
}
template <typename GameLogic>
    requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
[[nodiscard]] inline auto Run(App&& app, int argc, char* argv[], GameLogic&& logic) -> AppRunResult {
    if (argc < 0 || (argc > 0 && argv == nullptr)) {
        return std::unexpected(AppFailure(AppError::NullArgumentVector));
    }
    return AppAccess::Run(std::move(app), AppAccess::MakeArgSpan(argc, argv), std::forward<GameLogic>(logic));
}

[[nodiscard]] inline auto Main(App&& app) -> int {
    return AppAccess::Main(std::move(app));
}
[[nodiscard]] inline auto Main(App&& app, std::span<char* const> args) -> int {
    return AppAccess::Main(std::move(app), args);
}
[[nodiscard]] inline auto Main(App&& app, int argc, char* argv[]) -> int {
    if (argc < 0 || (argc > 0 && argv == nullptr)) {
        return AppAccess::NullArgExitStatus();
    }
    return AppAccess::Main(std::move(app), AppAccess::MakeArgSpan(argc, argv));
}
template <typename GameLogic>
    requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
[[nodiscard]] inline auto Main(App&& app, GameLogic&& logic) -> int {
    return AppAccess::Main(std::move(app), std::forward<GameLogic>(logic));
}
template <typename GameLogic>
    requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
[[nodiscard]] inline auto Main(App&& app, std::span<char* const> args, GameLogic&& logic) -> int {
    return AppAccess::Main(std::move(app), args, std::forward<GameLogic>(logic));
}
template <typename GameLogic>
    requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
[[nodiscard]] inline auto Main(App&& app, int argc, char* argv[], GameLogic&& logic) -> int {
    if (argc < 0 || (argc > 0 && argv == nullptr)) {
        return AppAccess::NullArgExitStatus();
    }
    return AppAccess::Main(std::move(app), AppAccess::MakeArgSpan(argc, argv), std::forward<GameLogic>(logic));
}

} // namespace ZHLN
