// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// CLI early exits and callable shape require no GPU/device or Engine::Create.
#include "TestsFramework.hpp"
#include <Zahlen/App.hpp>
#include <Zahlen/HostRunner.hpp>
#include <Zahlen/Core/Description.hpp>
#include <array>
#include <concepts>
#include <cstdint>
#include <expected>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace ZHLN::Test {

namespace {
struct MoveOnlyFrameLogic {
    std::unique_ptr<int> counter;
    void operator()(COM::IEngine&, float) { ++*counter; }
};
static_assert(!std::copy_constructible<MoveOnlyFrameLogic>);
static_assert(requires { App().Run(std::declval<MoveOnlyFrameLogic>()); });
static_assert(requires { App().Run(std::declval<MoveOnlyFrameLogic&>()); });
template <typename T>
concept LaunchOnly = !requires(T value) { value.onFrameEvents; } &&
                     !requires(T value) { value.onConfigure; } &&
                     !requires(T value) { value.onStart; } &&
                     !requires(T value) { value.onUpdate; };
static_assert(std::is_copy_constructible_v<EngineConfig>);
static_assert(LaunchOnly<EngineConfig>);
template <typename T>
concept HasNativeGameplayToggle = requires(T config) { config.enableNativeGameplay; };
static_assert(!HasNativeGameplayToggle<EngineConfig>);

// The app layer's channel is AppError (app/include/Zahlen/AppOutcome.hpp): a
// hook cannot push its own enum through it, which is the point -- one vocabulary
// per layer.

struct LaunchOptions {
    uint32_t cubes ZHLN_ANNOTATION(Description<"Initial physics boxes"> {}, = CliRange<0, 64> {}, = CliShort<'c'> {}) = 5;
    int32_t  seed ZHLN_ANNOTATION(Description<"Signed random seed"> {}) = 0;
};

enum class QualitySetting { Low, Medium, Ultra };
struct RichLaunchOptions {
    bool           godMode ZHLN_ANNOTATION(Description<"Enable invincibility"> {}, = CliShort<'g'> {}) = false;
    float          gamma ZHLN_ANNOTATION(CliRange<0.5f, 2.0f> {}) = 1.0f;
    double         threshold ZHLN_ANNOTATION(CliRange<-1.0, 1.0> {}) = 0.0;
    std::string    scene  = "original.scene";
    String32       name   {"Original"};
    String64       server {"localhost"};
    QualitySetting quality ZHLN_ANNOTATION(Description<"Quality preset"> {}, = CliShort<'q'> {}) = QualitySetting::Low;
};
struct StartOnlyLayer { void Start(COM::IEngine&) {} };
struct TickOnlyLayer { void Tick(COM::IEngine&, float) {} };
struct LegacyStopOnlyLayer {
    void UI(COM::IEngine&) {}
};
struct BeforeRenderOnlyLayer {
    void BeforeRender(COM::IEngine&, float) {}
};
struct StopOnlyLayer {
    bool* called = nullptr;
    void Stop(COM::IEngine&) { if (called) *called = true; }
};
struct NotALayer { void Update(COM::IEngine&) {} };
struct MoveOnlyLayer {
    std::unique_ptr<int> value;
    bool* called = nullptr;
    void Start(COM::IEngine&) { *called = true; }
    void Tick(COM::IEngine&, float) { *called = true; }
    void Stop(COM::IEngine&) { *called = true; }
};
static_assert(AppLayer<StartOnlyLayer>);
static_assert(AppLayer<TickOnlyLayer>);
static_assert(!AppLayer<LegacyStopOnlyLayer>); // UI is no longer coupled to AppLayer
static_assert(AppLayer<BeforeRenderOnlyLayer>);
static_assert(AppLayer<StopOnlyLayer>);
static_assert(AppLayer<MoveOnlyLayer>);
static_assert(!AppLayer<NotALayer>);
static_assert(!std::copy_constructible<MoveOnlyLayer>);
template <typename T>
concept HasApplicationOnUI = requires(T& app, std::function<void(COM::IEngine&, WindowID)> callback) { app.OnUI(std::move(callback)); };
static_assert(!HasApplicationOnUI<App>);
static_assert(std::copy_constructible<App>); // reflected keys, plugin requests, and layers survive copies
static_assert(std::same_as<decltype(App().Run()), AppRunResult>);

// Exercise CLI success without creating a GPU/Engine: --help follows the
// tokens under test, while failures stop before reaching it.
auto RunConfigCli(const App& app, std::initializer_list<std::string_view> tokens, bool appendHelp = false) -> AppRunResult {
    std::vector<std::string> strings;
    strings.reserve(tokens.size() + 2);
    strings.emplace_back("test-application");
    for (std::string_view token: tokens) {
        strings.emplace_back(token);
    }
    if (appendHelp) {
        strings.emplace_back("--help");
    }
    std::vector<char*> args;
    args.reserve(strings.size());
    for (auto& text: strings) {
        args.push_back(text.data());
    }
    return app.Run(std::span<char* const>(args));
}

void ExpectExit(const AppRunResult& result, AppExitReason reason) {
    Expect(result.has_value());
    if (result) Expect(*result == reason);
}

template <typename E>
    requires std::is_enum_v<E>
void ExpectError(const AppRunResult& result, E expected) {
    Expect(!result.has_value());
    if (!result) Expect(result.error() == expected);
}
} // namespace

void test_app_help_exits_without_running_gameplay() {
    char program[] = "test-application";
    char option[]  = "--help";
    char* args[]   = {program, option};
    bool  ran      = false;
    ExpectExit(App().Run(2, args, [&](COM::IEngine&) { ran = true; }), AppExitReason::CliHelpRequested);
    Expect(!ran);
}

void test_app_version_exits_before_host_creation() {
    char program[] = "test-application";
    char version[] = "--version";
    char* args[]   = {program, version};
    ExpectExit(App().Run(2, args), AppExitReason::CliVersionRequested);
}

void test_app_graph_request_has_its_own_early_exit_reason() {
    char program[] = "test-application";
    char graph[]   = "--print-graph=none";
    char* args[]   = {program, graph};
    ExpectExit(App().Run(2, args), AppExitReason::CliGraphRequested);
}

void test_app_rejects_removed_tool_mode_flags_without_starting_engine() {
    char program[] = "test-application";
    char editor[]  = "--editor";
    char bench[]   = "--benchmark";
    char* args[]   = {program, editor};
    bool  ran      = false;
    // The parser rejects the flag and says so on stderr; the run reports the app
    // layer's own verdict, which is what a host branches on. TestCommandLine
    // pins the specific reason.
    ExpectError(App().Run(2, args, [&](COM::IEngine&) { ran = true; }), AppError::InvalidArguments);
    args[1] = bench;
    ExpectError(App().Run(2, args, [&](COM::IEngine&) { ran = true; }), AppError::InvalidArguments);
    Expect(!ran);
}

void test_app_preparation_preserves_typed_failure_and_skips_cli_early_exits() {
    bool prepared = false;
    bool installed = false;
    bool started = false;
    int  cliActions = 0;
    auto app = App();
    app.AddCliOption("--scene", "<name>", "Scene to prepare", [&](std::string_view value) {
        Expect(value == "ready");
        ++cliActions;
        return std::expected<void, CommandLineError> {};
    });
    app.BeforeEngineCreate([&]() -> std::expected<void, AppFailure> {
        prepared = true;
        Expect(!installed && !started);
        return std::unexpected(AppFailure(AppError::PreparationFailed));
    });
    app.Install([&](COM::IEngine&) { installed = true; });
    app.OnStart([&](COM::IEngine&) { started = true; });

    ExpectError(RunConfigCli(app, {"--scene=ready"}), AppError::PreparationFailed);
    Expect(prepared && cliActions == 1 && !installed && !started);

    prepared = false;
    ExpectExit(RunConfigCli(app, {"--help"}), AppExitReason::CliHelpRequested);
    ExpectExit(RunConfigCli(app, {"--version"}), AppExitReason::CliVersionRequested);
    ExpectExit(RunConfigCli(app, {"--print-graph=none"}), AppExitReason::CliGraphRequested);
    Expect(!prepared && cliActions == 1 && !installed && !started);

    ExpectError(RunConfigCli(app, {"--unknown"}), AppError::InvalidArguments);
    char program[] = "test-application";
    char* args[] = {program};
    ExpectError(app.Run(-1, args), AppError::NullArgumentVector);
    Expect(!prepared && !installed && !started);
    ExpectError(app.Run(), AppError::PreparationFailed); // no-CLI runs also use the same preparation seam
    Expect(prepared && !installed && !started);
}

void test_app_rejects_invalid_args_before_engine_creation() {
    char program[] = "test-application";
    char unknown[] = "--not-an-engine-option";
    char* args[]   = {program, unknown};
    ExpectError(App().Run(2, args), AppError::InvalidArguments);
    // A null argv is not the same condition as a rejected command line, and no
    // longer has to pretend it is: it has its own enumerator.
    ExpectError(App().Run(-1, args), AppError::NullArgumentVector);
    ExpectError(App().Run(1, nullptr), AppError::NullArgumentVector);
    ExpectError(App().Run(-1, args, [](COM::IEngine&) {}), AppError::NullArgumentVector);
    ExpectError(App().Run(1, nullptr, [](COM::IEngine&) {}), AppError::NullArgumentVector);
}

// BeforeEngineCreate takes what a layer lifecycle takes, so a host can answer in
// its own annotated enum instead of a sentence carried in a std::string. The seam
// renders that enum while it is still typed: the AppError stays the phase, the
// host's code travels as the cause, and nothing is allocated to get there.
enum class PrepareRefusal : uint8_t {
    NoDisplay ZHLN_ANNOTATION(Description<"No display was available to prepare against"> {}) = 1,
};

void test_app_preparation_accepts_a_hosts_own_error_enum() {
    auto app = App();
    app.BeforeEngineCreate([]() -> std::expected<void, PrepareRefusal> {
        return std::unexpected(PrepareRefusal::NoDisplay);
    });

    const auto result = RunConfigCli(app, {});
    Expect(!result.has_value());
    if (result) {
        return;
    }
    // The phase is the app's, the reason is the host's: one line, both halves.
    Expect(result.error() == AppError::SubsystemFailure);
    Expect(result.error().cause.name == "NoDisplay");
    const std::string line = std::format("{}", result.error());
    Expect(line.find("ZHLN::Test::PrepareRefusal") != std::string::npos);
    Expect(line.find("No display was available to prepare against") != std::string::npos);
}

void test_app_custom_flags_bulk_registration_and_help_via_span() {
    std::string_view level;
    int              seed   = 0;
    bool             dryRun = false;
    bool             ran    = false;
    const std::array bulkHandlers = {
        CliFlag {
            .key         = "--seed",
            .placeholder = "<integer>",
            .description = "Sandbox seed",
            .action      = [&](std::string_view v) -> std::expected<void, CommandLineError> {
                if (v != "19") return std::unexpected(CommandLineError::InvalidValue);
                seed = 19;
                return {};
            },
        },
    };
    auto app = App();
    app.AddCliOption(
        "--level", "<name>", "Initial level",
        [&](std::string_view v) -> std::expected<void, CommandLineError> {
            if (v.empty()) return std::unexpected(CommandLineError::MissingValue);
            level = v;
            return {};
        },
        "-l"
    );
    app.WithCliOptions(std::span<const CliFlag>(bulkHandlers));
    app.AddCliOption(CliFlag {
        .key         = "--dry-run",
        .description = "Only show registered flags",
        .action      = [&](std::string_view) -> std::expected<void, CommandLineError> {
            dryRun = true;
            return {};
        },
    });

    char program[] = "test-application";
    char stage[]   = "-l=ruins";
    char number[]  = "--seed=19";
    char dry[]     = "--dry-run";
    char help[]    = "--help";
    char* args[]   = {program, stage, number, dry, help};
    ExpectExit(app.Run(std::span<char* const>(args), [&](COM::IEngine&) { ran = true; }), AppExitReason::CliHelpRequested);
    Expect(!ran); // --help exits before Engine::Create
    Expect(level == "ruins");
    Expect(seed == 19);
    Expect(dryRun);

    char missing[] = "--level";
    char* bad[]    = {program, missing};
    ExpectError(app.Run(std::span<char* const>(bad)), AppError::InvalidArguments);
}

struct ConflictingGameConfig { bool headless = false; };

void test_layered_application_help_does_not_invoke_any_layer_phase() {
    bool called = false;
    char program[] = "test-application";
    char help[]    = "--help";
    char* args[]   = {program, help};
    ExpectExit(
        App().AddLayer(MoveOnlyLayer {.value = std::make_unique<int>(1), .called = &called})
            .AddLayer(StopOnlyLayer {.called = &called})
            .AddLayer(StopOnlyLayer {.called = &called})
            .Run(2, args),
        AppExitReason::CliHelpRequested
    );
    Expect(!called); // early CLI exits never reach Start, Tick, UI or Stop
}


void test_frame_pacer_prefers_display_timing_only_when_it_meets_cap() {
    FramePacer uncapped;
    Expect(uncapped.TargetFrameTime() == 0.0);
    Expect(uncapped.DisplayPaced(0.010f));
    Expect(uncapped.SelectDelta(0.02f, 0.010f) == 0.010f);
    uncapped.EndFrame(FramePacer::BeginFrame(), std::nullopt);

    FramePacer capped(60);
    Expect(capped.TargetFrameTime() > 0.0);
    Expect(capped.DisplayPaced(0.020f));
    Expect(!capped.DisplayPaced(0.001f));
    Expect(capped.SelectDelta(0.003f, 0.001f) == 0.003f);
    Expect(capped.SelectDelta(0.003f, 0.020f) == 0.020f);
    capped.EndFrame(FramePacer::BeginFrame(), 0.020f); // already display-paced: no sleep
}

void test_layer_tick_precedes_update_and_stops_on_host_error() {
    struct HostLayer {
        std::vector<std::string_view>* calls;
        void Start(COM::IEngine&) { calls->push_back("start"); }
        void Tick(COM::IEngine& engine, float) {
            ExpectEq(engine.CurrentFrame(), uint64_t {0});
            engine.SubmitUI(engine.PrimaryWindow(), COM::UISubmitInfo {});
            calls->push_back("tick");
        }
        void Stop(COM::IEngine&) { calls->push_back("stop"); }
    };
    std::vector<std::string_view> calls;
    auto app = App().Title("HostLifecycle").Resolution(96, 64).Validation(false).Headless(true).LogLevel(LogLevel::Quiet);
    app.AddLayer(HostLayer {&calls});
    const auto result = app.Run([&](COM::IEngine&, float) -> std::expected<void, AppFailure> {
        calls.push_back("update");
        return std::unexpected(AppFailure(AppError::PreparationFailed));
    });
    Expect(!result.has_value());
    if (!result) Expect(result.error() == AppError::PreparationFailed);
    Expect(calls == std::vector<std::string_view> {"start", "tick", "update", "stop"});
}

void test_layer_tick_errors_stop_entered_layers_in_reverse() {
    struct Layer {
        int               id;
        std::vector<int>* calls;
        void Start(COM::IEngine&) { calls->push_back(id); }
        auto Tick(COM::IEngine& engine, float) -> std::expected<void, AppFailure> {
            ExpectEq(engine.CurrentFrame(), uint64_t {0});
            calls->push_back(10 + id);
            return std::unexpected(AppFailure(AppError::PreparationFailed));
        }
        void Stop(COM::IEngine& engine) {
            engine.SubmitUI(engine.PrimaryWindow(), COM::UISubmitInfo {});
            calls->push_back(-id);
        }
    };
    std::vector<int> calls;
    const auto result = App()
                            .Title("HostTickFailure")
                            .Resolution(96, 64)
                            .Validation(false)
                            .Headless(true)
                            .LogLevel(LogLevel::Quiet)
                            .AddLayer(Layer {1, &calls})
                            .AddLayer(Layer {2, &calls})
                            .Run();
    Expect(!result.has_value());
    if (!result) Expect(result.error() == AppError::PreparationFailed);
    Expect(calls == std::vector<int> {1, 2, 11, -2, -1});
}

void test_application_max_frames_frame_limit_cli_and_after_tick() {
    ExpectError(RunConfigCli(App(), {"--frames=bad"}), AppError::InvalidArguments);
    ExpectError(RunConfigCli(App(), {"--frames=-1"}), AppError::InvalidArguments);
    ExpectError(RunConfigCli(App(), {"--frames"}), AppError::InvalidArguments);
    ExpectError(
        RunConfigCli(
            App().AddCliOption(
                CliFlag {.key = "--frames", .action = [](std::string_view) -> std::expected<void, CommandLineError> { return {}; }}
            ),
            {"--help"}
        ),
        AppError::InvalidArguments
    );

    struct PostLayer {
        std::vector<std::string>* events;
        void Tick(COM::IEngine& engine, float) {
            events->push_back("tick@" + std::to_string(engine.CurrentFrame()));
        }
        void BeforeRender(COM::IEngine& engine, float) {
            events->push_back("before@" + std::to_string(engine.CurrentFrame()));
        }
        void AfterTick(COM::IEngine& engine) {
            events->push_back("after@" + std::to_string(engine.CurrentFrame()));
        }
        void Stop(COM::IEngine& engine) {
            events->push_back("stop@" + std::to_string(engine.CurrentFrame()));
        }
    };

    std::vector<std::string> events;
    auto app = App(EngineConfig {
        .appName        = "AppMaxFrames",
        .width          = 64,
        .height         = 48,
        .vsync          = false,
        .validationMode = ValidationMode::Off,
        .headless       = true,
        .logLevel       = LogLevel::Quiet,
    });
    app.MaxFrames(4).AddLayer(PostLayer {&events}).AfterTick([&](COM::IEngine& engine) {
        events.push_back("appAfter@" + std::to_string(engine.CurrentFrame()));
    });
    ExpectExit(RunConfigCli(app, {"--frames=2"}), AppExitReason::UserClosed);
    const std::vector<std::string> expected {
        "tick@0", "before@0", "after@1", "appAfter@1",
        "tick@1", "before@1", "after@2", "appAfter@2",
        "stop@2",
    };
    Expect(events == expected);
}

} // namespace ZHLN::Test
