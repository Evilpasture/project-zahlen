// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Optional project-light client composition root. This intentionally has a
// separate entrypoint from app/exec/main.cpp, keeping the default `zahlen` binary
// deterministic and free of client CLI/configuration code.
#include <Camera/TargetCamera.hpp>
#include <CharacterController/CharacterController.hpp>
#include <ProjectLightClient/ClientConfig.hpp>
#include <ProjectLightClient/LightProtocol.hpp>
#include <App/App.hpp>
#include <Zahlen/Core/Description.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <format>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN {
// This executable's own pre-engine conditions. Each of these used to be prose in a
// std::string: "set PROJECT_LIGHT_SCHEME...", "PROJECT_LIGHT_PORT ... is required".
// None of it is data -- it is what went wrong, true of the configuration and known
// at compile time -- so each is a name with an annotation, rendered from .rodata by
// the one error line, and each is something a test can assert on. A sentence is not.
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
// main is the one place that writes a line. (It used to print here *and* in main,
// which is two lines for one failure.)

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

    ZHLN::ProjectLight::ClientSession session; // outlives Engine and its teardown hooks
    ZHLN::App                           app({.appName = "Project Light Client"});
    // Two halves, because there are two kinds of failure here: the configuration
    // checks are this executable's static conditions (its own enum, rendered by the
    // seam while it is still typed), and a refused connection is a runtime datum the
    // socket reported, which no enumerator can hold.
    app.BeforeEngineCreate([&]() -> std::expected<void, ZHLN::AppFailure> {
        if (auto prepared = PrepareClient(*settings); !prepared) {
            return std::unexpected(ZHLN::AppFailure::From(ZHLN::AppError::PreparationFailed, prepared.error()));
        }
        if (auto connected = session.Connect(settings->launch); !connected) {
            return std::unexpected(ZHLN::AppFailure(
                ZHLN::AppError::PreparationFailed,
                ZHLN::ErrorSummary::Of(ZHLN::ClientLaunchError::ConnectRefused),
                std::string(connected.error())
            ));
        }
        return {};
    });
    // The mirror resolves names through the app's provider: it is the host's
    // asset context, owned here, and it outlives the run.
    session.SetAssetProvider(app.Files());
    app.AddLayer(ZHLN::ProjectLight::Layer {.session = &session})
        .AddLayer(ZHLN::Character::Layer {})
        .AddLayer(ZHLN::CameraRig::Layer {})
        .LoadPlugin("assets", nullptr, false);
    const auto result = app.Run(std::span<char* const>(filteredArgPointers));
    if (!result) {
        // One line, and it carries the detail the failure was built with.
        std::println(stderr, "project-light client: {}", result.error());
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
