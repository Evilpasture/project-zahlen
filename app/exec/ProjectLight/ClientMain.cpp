// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Optional project-light client composition root. This intentionally has a
// separate entrypoint from app/exec/main.cpp, keeping the default `main` binary
// deterministic and free of client CLI/configuration code.
#include <App/Zahlen.hpp>
#include <Camera/Target.hpp>
#include <CharacterController/CharacterController.hpp>
#include <ProjectLightClient/Config.hpp>

namespace ZHLN {
// This executable's own pre-engine conditions. Each is a named enumerator
// with a compile-time annotation rendered from .rodata by the error line, so
// tests can assert on the code directly.
enum class ClientLaunchError : uint8_t {
    SchemeMissing ZHLN_ANNOTATION(
        ZHLN::Description<"Set PROJECT_LIGHT_SCHEME in project-light.env, .env, or the process environment"> {}
    ) = 1,
    NoLaunchSettings ZHLN_ANNOTATION(
        ZHLN::Description<"No connection settings or launch URL; configure PROJECT_LIGHT_SERVER and related PROJECT_LIGHT_* values"> {}
    ),
    ServerMissing ZHLN_ANNOTATION(ZHLN::Description<"PROJECT_LIGHT_SERVER (or the launch URL's server parameter) is required"> {}),
    PortMissing ZHLN_ANNOTATION(ZHLN::Description<"PROJECT_LIGHT_PORT (or the launch URL's port parameter) is required"> {}),
    ConnectRefused ZHLN_ANNOTATION(ZHLN::Description<"The client could not connect to the project-light server"> {}),
};
} // namespace ZHLN

namespace {

// The error category is specific to this executable; App carries the typed
// outcome, and only main translates it to an OS status. Nothing here prints: the
// advice a human needs is the failure's detail, so it travels with the failure and
// main is the one place that writes a line.

// main's own early exits, before an AppFailure exists to carry the text.
[[nodiscard]] auto Fail(std::string_view message) -> int {
    std::println(stderr, "project-light client: {}", message);
    return EXIT_FAILURE;
}

// The static half only: everything that can be checked before a socket is opened.
auto PrepareClient(const ZHLN::ProjectLight::ClientSettings& settings) -> std::expected<void, ZHLN::ClientLaunchError> {
    if (settings.launchScheme.empty()) {
        return std::unexpected(ZHLN::ClientLaunchError::SchemeMissing);
    }
    if (!settings.launch.enabled) {
        return std::unexpected(ZHLN::ClientLaunchError::NoLaunchSettings);
    }
    if (settings.launch.host.empty()) {
        return std::unexpected(ZHLN::ClientLaunchError::ServerMissing);
    }
    if (settings.launch.port == 0) {
        return std::unexpected(ZHLN::ClientLaunchError::PortMissing);
    }
    return {};
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc < 0 || (argc > 0 && argv == nullptr)) {
        return Fail("invalid argc or argv");
    }

    auto settings = ZHLN::ProjectLight::LoadClientSettings();
    if (!settings) {
        return Fail(settings.error());
    }

    std::vector<std::string_view> rawArgs;
    rawArgs.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        rawArgs.emplace_back(argv[i] != nullptr ? argv[i] : "");
    }

    auto filtered = ZHLN::ProjectLight::ExtractLaunchUrlArgs(rawArgs, settings->launch, settings->launchScheme);
    if (!filtered) {
        return Fail(filtered.error());
    }

    std::vector<char*> filteredArgPointers;
    filteredArgPointers.reserve(filtered->size());
    for (auto& argument: *filtered) {
        filteredArgPointers.push_back(argument.data());
    }

    ZHLN::COM::Ref<ZHLN::ILoggerHub> clientLog;
    if (auto made = ZHLN::CreateLogger(ZHLN::LogLevel::Moderate)) {
        clientLog = std::move(*made);
    }
    auto session = std::make_unique<ZHLN::ProjectLight::ClientSession>(
        clientLog ? ZHLN::COM::Ref<ZHLN::ILogger>(clientLog.Get()) : ZHLN::COM::Ref<ZHLN::ILogger> {}
    );
    ZHLN::App app({.appName = "Project Light Client"});
    app.Logger(clientLog.Get());
    app.BeforeEngineCreate([&]() -> std::expected<void, ZHLN::AppFailure> {
        if (auto prepared = PrepareClient(*settings); !prepared) {
            return std::unexpected(ZHLN::AppFailure::From(ZHLN::AppError::PreparationFailed, prepared.error()));
        }
        return {};
    });
    app.EmplaceLayer<ZHLN::ProjectLight::Layer>(ZHLN::ProjectLight::Layer {
            .session        = std::move(session),
            .launch         = settings->launch,
            .connectOnStart = true,
        })
        .AddLayer(ZHLN::Character::Layer {})
        .AddLayer(ZHLN::CameraRig::Layer {});
    const auto result = ZHLN::Run(std::move(app), std::span<char* const>(filteredArgPointers));
    if (!result) {
        // One line, and it carries the detail the failure was built with.
        std::println(stderr, "project-light client: {}", result.error());
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
