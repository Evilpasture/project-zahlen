// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Unified COM application host: owns configuration, reflected CLI parsing
// (including built-in --frames, --capture, and repeatable --plugin), process
// setup, frame pacing, staged IFramePipeline execution, C++ layers, and
// dynamically loaded COM::IAppLayer shared-library plugins. UI is not coupled
// here; UI-using hosts compose extensions/UI explicitly.
#include <App/AppOutcome.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/ECS/Systems.hpp>
#include <Zahlen/COM/IPlugin.hpp>
#include <App/ConfigCli.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/ErrorDetail.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN {

struct IAssetFileProvider;
struct IAssetImporters; // namespace COM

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
    auto Title(std::string_view title) noexcept -> App& {
        _config.appName.assign(title);
        return *this;
    }
    auto Resolution(uint32_t width, uint32_t height) noexcept -> App& {
        _config.width  = width;
        _config.height = height;
        return *this;
    }
    auto VSync(bool enabled) noexcept -> App& {
        _config.vsync = enabled;
        return *this;
    }
    auto Fullscreen(bool enabled) noexcept -> App& {
        _config.fullscreen = enabled;
        return *this;
    }
    auto Headless(bool enabled) noexcept -> App& {
        _config.headless = enabled;
        return *this;
    }
    auto Validation(bool enabled) noexcept -> App& {
        _config.validationMode = enabled ? ValidationMode::On : ValidationMode::Off;
        return *this;
    }
    auto Validation(ValidationMode mode) noexcept -> App& {
        _config.validationMode = mode;
        return *this;
    }
    auto MeshShading(bool enabled) noexcept -> App& {
        _config.enableMeshShading = enabled;
        return *this;
    }
    auto MaxFPS(uint32_t fps) noexcept -> App& {
        _config.fpsLimit = fps;
        return *this;
    }
    // Stop cleanly after `frames` completed rendered frames (0: unlimited).
    // CLI `--frames <uint32>` overrides this default for that invocation.
    auto MaxFrames(uint32_t frames) noexcept -> App& {
        _maxFrames = frames;
        return *this;
    }
    // Capture a PNG to `path` after MaxFrames() completed frames (or 1 frame
    // when MaxFrames() is 0) and close. CLI `--capture <path>` overrides this.
    auto Capture(std::string_view path) -> App& {
        _capturePath.assign(path);
        return *this;
    }
    auto LogLevel(ZHLN::LogLevel level) noexcept -> App& {
        _config.logLevel = level;
        return *this;
    }

    auto Logger(ILogger* logger) noexcept -> App& {
        _logger = logger;
        return *this;
    }
    // Borrowed; the caller owns the clock's lifetime. When unset,
    // RunConfigured advances a default ZHLN::Clock({.maxDeltaTime = 0.1f}).
    auto Clock(ZHLN::Clock* clock) noexcept -> App& {
        _clock = clock;
        return *this;
    }
    // Borrowed; attached via ILoggerHub::AddSink to the default logger hub App
    // creates for the run, so the sink observes plugin and engine startup while
    // honoring CLI --log-level. Ignored when Logger() supplies a custom logger.
    auto AddLogSink(ILogger* sink) -> App& {
        if (sink != nullptr) {
            _logSinks.push_back(sink);
        }
        return *this;
    }
    // The engine writes no crash dumps; the host keeps the convenience of
    // naming a path and does the write itself (see RunConfigured), so the
    // convenience survives without the engine owning a filesystem. Empty means
    // the cache-dir dump file the engine used to choose for itself.
    auto CrashDumpPath(std::string_view path) -> App& {
        _crashDumpPath.assign(path);
        return *this;
    }

    // Disable the native OS modal error dialog shown by App::Main() after
    // fatal device-loss teardown. Useful for automated hosts and tests without
    // setting ZHLN_NO_ERROR_DIALOG in the process environment.
    auto SuppressDialogs(bool suppress = true) -> App& {
        _suppressDialogs = suppress;
        return *this;
    }
    auto PhysicsLimits(uint32_t bodies, uint32_t pairs, uint32_t contacts, uint32_t tempAllocBytes) noexcept -> App& {
        _config.physics = PhysicsConfig {
            .maxBodies             = bodies,
            .maxBodyPairs          = pairs,
            .maxContactConstraints = contacts,
            .tempAllocatorSize     = tempAllocBytes,
        };
        return *this;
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
    [[nodiscard]] auto MaxFrames() const noexcept -> uint32_t {
        return _maxFrames;
    }
    [[nodiscard]] auto CapturePath() const noexcept -> std::string_view {
        return _capturePath;
    }

    // --- CLI customization ---------------------------------------------------
    // Application flags and reflected game launch structs share one parse with
    // EngineConfig plus built-in --frames, --capture, and --plugin.
    auto AddCliOption(CliFlag handler) -> App& {
        _cli.Add(std::move(handler));
        return *this;
    }

    auto WithCliOptions(std::span<const CliFlag> handlers) -> App& {
        _cli.Extend(handlers);
        return *this;
    }

    auto AddCliOption(
        std::string_view                                                       key,
        std::string_view                                                       placeholder,
        std::string_view                                                       description,
        std::function<std::expected<void, CommandLineError>(std::string_view)> action,
        std::string_view                                                       shortKey = ""
    ) -> App& {
        return AddCliOption(
            CliFlag {
                .key         = key,
                .shortKey    = shortKey,
                .placeholder = placeholder,
                .description = description,
                .action      = std::move(action),
            }
        );
    }

    template <typename ConfigStruct>
        requires(!std::is_const_v<ConfigStruct> && std::is_class_v<ConfigStruct>)
    auto WithConfig(ConfigStruct& target) -> App& {
        _cli.WithConfig(target);
        return *this;
    }

    // --- Lifecycle, layers, and dynamic COM plugins --------------------------
    auto Install(std::nullptr_t) -> App& {
        return *this;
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
    auto Install(Installer&& installer) -> App& {
        using Stored = std::decay_t<Installer>;
        if constexpr (requires(const Stored& fn) { static_cast<bool>(fn); }) {
            if (!installer) {
                return *this;
            }
        }
        _installers.push_back([fn = Stored(std::forward<Installer>(installer))](IEngine& engine) mutable -> std::expected<void, AppFailure> {
            return InvokeAppCallback<AppError::SceneInitFailed>(fn, engine);
        });
        return *this;
    }

    // Register a reflected free-function system during App installation. The
    // selected stage and optional anchor are resolved by the engine scheduler;
    // the token is unregistered before engine teardown. COM plugin layers can
    // use the same AddSystem helper from OnStart and store the returned token.
    template <auto Fn>
    auto AddSystem(
        System::Stage stage, System::Placement placement = System::Placement::Append,
        std::string_view anchor = {}
    ) -> App& {
        _systemInstallers.push_back([stage, placement, anchor](IEngine& engine, const void* owner) -> std::expected<void, AppFailure> {
            ISystemScheduler* scheduler = engine.Scheduler();
            if (scheduler == nullptr) return std::unexpected(AppFailure(AppError::SubsystemFailure));
            auto registered = ZHLN::AddSystem<Fn>(*scheduler, stage, placement, anchor, owner);
            if (!registered.has_value()) return std::unexpected(AppFailure::From(AppError::SubsystemFailure, registered.error()));
            return {};
        });
        return *this;
    }

    // --- The host's asset context --------------------------------------------
    //
    // App owns the one object in the process that touches a filesystem: the
    // mounts on one side and the importer registry that format plugins register
    // into on the other. It needs no engine, it outlives every plugin and layer
    // a run loads, and it is created on first use -- an App that never touches
    // assets never builds one.
    //
    // Mounting is configuration, not a lifecycle event, so it is a fluent call
    // on the App rather than a callback: there is nothing to wait for and no
    // engine involved. A mount that fails is logged at the call, with the
    // mounted path and the error code.
    auto MountPak(std::string_view pakPath) -> App&;
    auto MountDirectory(std::string_view hostPath, std::string_view virtualPrefix = {}, bool caseInsensitive = false) -> App&;

    // The two halves, for the code that has to name one: a layer that reads
    // bytes takes the provider, a layer that instantiates a prefab takes the
    // registry. Both are borrowed from App and live as long as it does. They are
    // null only when the context could not be allocated at all, which Run()
    // reports as COM::Error::AllocationFailed before it creates an engine.
    [[nodiscard]] auto Files() noexcept -> IAssetFileProvider*;
    [[nodiscard]] auto Importers() noexcept -> IAssetImporters*;

    // Virtual path in, registered prefab hash out. The engine never sees the
    // path, so this is the one loading convenience the host owes a game: read
    // through the provider, dispatch on the registry, cache in the library.
    [[nodiscard]] auto LoadPrefab(IEngine& engine, std::string_view virtualPath) -> std::expected<uint64_t, AppFailure>;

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
    auto BeforeEngineCreate(Prepare&& prepare) -> App& {
        using Stored = std::decay_t<Prepare>;
        _prepare     = [fn = Stored(std::forward<Prepare>(prepare))]() mutable -> std::expected<void, AppFailure> {
            return InvokeAppCallback<AppError::PreparationFailed>(fn);
        };
        return *this;
    }

    template <AppLayer Layer, typename... Args>
        requires std::constructible_from<std::remove_cvref_t<Layer>, Args...>
    auto EmplaceLayer(Args&&... args) -> App& {
        using Stored = std::remove_cvref_t<Layer>;
        LayerSlot slot;
        slot.state = std::make_shared<Stored>(std::forward<Args>(args)...);
        if constexpr (requires(Stored& l, IEngine& engine) { l.Start(engine); }) {
            slot.start = [](void* state, IEngine& engine) -> std::expected<void, AppFailure> {
                return InvokeAppCallback<AppError::SceneInitFailed>(
                    [](Stored& l, IEngine& e) -> decltype(auto) { return l.Start(e); }, *static_cast<Stored*>(state), engine
                );
            };
        }
        if constexpr (requires(Stored& l, IEngine& engine, float dt) { l.Tick(engine, dt); }) {
            slot.tick = [](void* state, IEngine& engine, float dt) -> std::expected<void, AppFailure> {
                return InvokeAppCallback<AppError::FrameTickFailed>(
                    [](Stored& l, IEngine& e, float step) -> decltype(auto) { return l.Tick(e, step); }, *static_cast<Stored*>(state), engine, dt
                );
            };
        }
        if constexpr (requires(Stored& l, IEngine& engine, float dt) { l.BeforeRender(engine, dt); }) {
            slot.beforeRender = [](void* state, IEngine& engine, float dt) -> std::expected<void, AppFailure> {
                return InvokeAppCallback<AppError::FrameTickFailed>(
                    [](Stored& l, IEngine& e, float step) -> decltype(auto) { return l.BeforeRender(e, step); }, *static_cast<Stored*>(state), engine, dt
                );
            };
        }
        if constexpr (requires(Stored& l, IEngine& engine, float dt) { l.AfterTick(engine, dt); }) {
            slot.afterTick = [](void* state, IEngine& engine, float dt) -> std::expected<void, AppFailure> {
                return InvokeAppCallback<AppError::FrameTickFailed>(
                    [](Stored& l, IEngine& e, float step) -> decltype(auto) { return l.AfterTick(e, step); }, *static_cast<Stored*>(state), engine, dt
                );
            };
        } else if constexpr (requires(Stored& l, IEngine& engine) { l.AfterTick(engine); }) {
            slot.afterTick = [](void* state, IEngine& engine, float) -> std::expected<void, AppFailure> {
                return InvokeAppCallback<AppError::FrameTickFailed>(
                    [](Stored& l, IEngine& e) -> decltype(auto) { return l.AfterTick(e); }, *static_cast<Stored*>(state), engine
                );
            };
        }
        if constexpr (requires(Stored& l, IEngine& engine) { l.Stop(engine); }) {
            slot.stop = [](void* state, IEngine& engine) { static_cast<Stored*>(state)->Stop(engine); };
        }
        _entries.push_back(LayerEntry {.slot = std::move(slot)});
        return *this;
    }

    template <AppLayer Layer>
        requires std::constructible_from<std::remove_cvref_t<Layer>, Layer>
    auto AddLayer(Layer&& layer) -> App& {
        return EmplaceLayer<std::remove_cvref_t<Layer>>(std::forward<Layer>(layer));
    }

    // Wrap an already-created COM::IAppLayer into the layer list at this point
    // in registration order.
    auto AddPlugin(COM::Ref<IAppLayer> plugin) -> App&;

    // Load a COM::IAppLayer shared library during Run/Main at this point in
    // registration order. `spec` may be an explicit file path or a bare plugin
    // name such as "freecam" (resolved to libzahlen_plugin_<name>.so/.dylib or
    // zahlen_plugin_<name>.dll). Node payload bytes in `config` are copied; any
    // non-owning pointers inside those payloads (e.g. COM::StringView) must
    // remain valid until Run/Main finishes loading plugins.
    // With `required = false`, a missing shared library is silently skipped,
    // while a present-but-malformed library (or one rejecting its
    // configuration) still fails Run().
    auto LoadPlugin(std::string_view spec, const COM::ChainInNode* config = nullptr, bool required = true) -> App&;

    auto OnStart(std::nullptr_t) noexcept -> App& {
        _start = {};
        return *this;
    }

    template <typename StartFn>
        requires(
            !std::same_as<std::remove_cvref_t<StartFn>, std::nullptr_t> && std::copy_constructible<std::decay_t<StartFn>> &&
            std::invocable<std::decay_t<StartFn>&, IEngine&>
        )
    auto OnStart(StartFn&& start) -> App& {
        using Stored = std::decay_t<StartFn>;
        if constexpr (requires(const Stored& fn) { static_cast<bool>(fn); }) {
            if (!start) {
                _start = {};
                return *this;
            }
        }
        _start = [fn = Stored(std::forward<StartFn>(start))](IEngine& engine) mutable -> std::expected<void, AppFailure> {
            return InvokeAppCallback<AppError::SceneInitFailed>(fn, engine);
        };
        return *this;
    }

    auto AfterTick(std::nullptr_t) noexcept -> App& {
        _afterTick = {};
        return *this;
    }

    template <typename PostFrame>
        requires(
            !std::same_as<std::remove_cvref_t<PostFrame>, std::nullptr_t> && std::copy_constructible<std::decay_t<PostFrame>> &&
            (std::invocable<std::decay_t<PostFrame>&, IEngine&> || std::invocable<std::decay_t<PostFrame>&, IEngine&, float>)
        )
    auto AfterTick(PostFrame&& callback) -> App& {
        using Stored = std::decay_t<PostFrame>;
        if constexpr (requires(const Stored& fn) { static_cast<bool>(fn); }) {
            if (!callback) {
                _afterTick = {};
                return *this;
            }
        }
        if constexpr (std::invocable<Stored&, IEngine&, float>) {
            _afterTick = [fn = Stored(std::forward<PostFrame>(callback))](IEngine& engine, float dt) mutable -> std::expected<void, AppFailure> {
                return InvokeAppCallback<AppError::FrameTickFailed>(fn, engine, dt);
            };
        } else {
            _afterTick = [fn = Stored(std::forward<PostFrame>(callback))](IEngine& engine, float) mutable -> std::expected<void, AppFailure> {
                return InvokeAppCallback<AppError::FrameTickFailed>(fn, engine);
            };
        }
        return *this;
    }

    // --- Structured execution (typed AppRunResult) ---------------------------
    [[nodiscard]] auto Run() -> AppRunResult {
        return RunConfigured(_config, {}, _maxFrames, _capturePath, {});
    }
    [[nodiscard]] auto Run(std::span<char* const> args) -> AppRunResult {
        return RunFromCLI(_config, args, {});
    }
    [[nodiscard]] auto Run(int argc, char* argv[]) -> AppRunResult {
        if (argc < 0 || (argc > 0 && argv == nullptr)) {
            return std::unexpected(AppFailure(AppError::NullArgumentVector));
        }
        return Run(MakeSpan(argc, argv));
    }

    template <typename GameLogic>
        requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
    [[nodiscard]] auto Run(GameLogic&& logic) -> AppRunResult {
        return RunConfigured(_config, BindLogic(logic), _maxFrames, _capturePath, {});
    }

    template <typename GameLogic>
        requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
    [[nodiscard]] auto Run(std::span<char* const> args, GameLogic&& logic) -> AppRunResult {
        return RunFromCLI(_config, args, BindLogic(logic));
    }

    template <typename GameLogic>
        requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
    [[nodiscard]] auto Run(int argc, char* argv[], GameLogic&& logic) -> AppRunResult {
        if (argc < 0 || (argc > 0 && argv == nullptr)) {
            return std::unexpected(AppFailure(AppError::NullArgumentVector));
        }
        return Run(MakeSpan(argc, argv), std::forward<GameLogic>(logic));
    }

    // --- Process entry-point adapters (EXIT_SUCCESS / EXIT_FAILURE) ----------
    [[nodiscard]] auto Main() -> int {
        return ExitStatusForRun(Run());
    }
    [[nodiscard]] auto Main(std::span<char* const> args) -> int {
        return ExitStatusForRun(Run(args));
    }
    [[nodiscard]] auto Main(int argc, char* argv[]) -> int {
        return ExitStatusForRun(Run(argc, argv));
    }

    template <typename GameLogic>
        requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
    [[nodiscard]] auto Main(GameLogic&& logic) -> int {
        return ExitStatusForRun(Run(std::forward<GameLogic>(logic)));
    }

    template <typename GameLogic>
        requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
    [[nodiscard]] auto Main(std::span<char* const> args, GameLogic&& logic) -> int {
        return ExitStatusForRun(Run(args, std::forward<GameLogic>(logic)));
    }

    template <typename GameLogic>
        requires(std::invocable<GameLogic&, IEngine&> || std::invocable<GameLogic&, IEngine&, float>)
    [[nodiscard]] auto Main(int argc, char* argv[], GameLogic&& logic) -> int {
        return ExitStatusForRun(Run(argc, argv, std::forward<GameLogic>(logic)));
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

    struct LayerSlot {
        std::shared_ptr<void> state;
        std::expected<void, AppFailure> (*start)(void*, IEngine&)               = nullptr;
        std::expected<void, AppFailure> (*tick)(void*, IEngine&, float)         = nullptr;
        std::expected<void, AppFailure> (*beforeRender)(void*, IEngine&, float) = nullptr;
        std::expected<void, AppFailure> (*afterTick)(void*, IEngine&, float)    = nullptr;
        void (*stop)(void*, IEngine&)                                           = nullptr;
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

    static auto MakePluginSlot(COM::Ref<IAppLayer> plugin) -> LayerSlot;
    static auto CapturePluginRequest(std::string_view spec, bool required, const COM::ChainInNode* config) -> PluginRequest;
    static auto ExitStatus(const AppRunResult& result) -> int;
    [[nodiscard]] auto ExitStatusForRun(const AppRunResult& result) const -> int;

    auto RunConfigured(
        const EngineConfig&          config,
        const Update&                update,
        uint32_t                     maxFrames,
        std::string_view             capturePath,
        std::span<const std::string> cliPlugins
    ) -> AppRunResult;
    auto RunFromCLI(EngineConfig config, std::span<char* const> args, const Update& update) -> AppRunResult;

    // The host class itself never appears in this header: App names the two
    // interfaces it hands out, and the object that implements them (the same
    // ZHLN::Host::HostAssets a raw main() builds) is defined in Application.cpp.
    struct AssetContextImpl;
    [[nodiscard]] auto AssetContext() noexcept -> AssetContextImpl*;

    // Borrowed; the caller owns the logger's lifetime. When unset,
    // RunConfigured creates a default hub honoring EngineConfig::logLevel.
    ILogger*                                         _logger = nullptr;
    ZHLN::Clock*                                     _clock  = nullptr;
    std::vector<ILogger*>                            _logSinks;
    EngineConfig                                     _config;
    std::function<std::expected<void, AppFailure>()> _prepare;
    EngineHook                                       _start;
    Update                                           _afterTick;
    using SystemInstaller = std::function<std::expected<void, AppFailure>(IEngine&, const void*)>;
    std::vector<EngineHook>                          _installers;
    std::vector<SystemInstaller>                     _systemInstallers;
    ConfigCli                                        _cli;
    std::vector<LayerEntry>                          _entries;
    std::string                                      _capturePath;
    std::string                                      _crashDumpPath;
    uint32_t                                         _maxFrames       = 0;
    bool                                             _suppressDialogs = false;
    std::optional<DeviceLostReport>                  _lastDeviceLostReport;

    std::shared_ptr<AssetContextImpl> _assets;
};

} // namespace ZHLN
