// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Host-level outcomes, shared by ZHLN::App and bespoke host tools.
#include <Zahlen/COM/AssetImportError.hpp>
#include <Zahlen/COM/FrameTypes.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Description.hpp>
#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <variant>

namespace ZHLN {

enum class AppExitReason : uint8_t {
    UserClosed,          // The primary host was closed by the user, frame limit, or capture.
    CliHelpRequested,    // --help was printed before host creation.
    CliVersionRequested, // --version was printed before host creation.
    CliGraphRequested,   // --print-graph was printed before host creation.
};

// The application layer's own failure vocabulary, declared here because
// app/include/ is installed: a host that compiles against the SDK has to be able
// to name everything the app can return, and nothing under src/ ships with it.
//
// An AppError answers the question a host can act on -- was it the arguments,
// the scene, a plugin. It is not the whole story, and AppFailure below is why
// this layer no longer has to trade one for the other.
enum class AppError : uint8_t {
    InvalidArguments    ZHLN_ANNOTATION(ZHLN::Description<"Invalid argc or argv passed to the application"> {}) = 1,
    PreparationFailed   ZHLN_ANNOTATION(ZHLN::Description<"A BeforeEngineCreate hook declined to run the engine"> {}),
    SceneInitFailed     ZHLN_ANNOTATION(ZHLN::Description<"Scene initialization failed"> {}),
    FrameTickFailed     ZHLN_ANNOTATION(ZHLN::Description<"Engine tick failed during frame execution"> {}),
    PluginNotFound      ZHLN_ANNOTATION(ZHLN::Description<"Plugin shared library could not be found"> {}),
    PluginLoadFailed    ZHLN_ANNOTATION(ZHLN::Description<"Failed to open plugin shared library"> {}),
    PluginSymbolMissing ZHLN_ANNOTATION(ZHLN::Description<"Plugin shared library does not export ZHLN::COM::CreateAppLayerRaw"> {}),
    PluginAbiMismatch   ZHLN_ANNOTATION(ZHLN::Description<"Plugin factory ABI witness is missing or incompatible"> {}),
    PluginChainRejected ZHLN_ANNOTATION(ZHLN::Description<"A plugin's extension chain was rejected (duplicate or unsupported extension)"> {}),
    CaptureFailed       ZHLN_ANNOTATION(ZHLN::Description<"Frame capture failed"> {}),
    AssetLoadFailed     ZHLN_ANNOTATION(ZHLN::Description<"An asset load through App::LoadPrefab failed"> {}),
    // The code for "this layer has nothing to add": the site that raised the
    // failure had context a code cannot carry (a plugin path, the OS loader's
    // message), wrote it down there, and answered with this. ExitStatus stays
    // silent for it. A SubsystemFailure that arrives *with* a concrete cause is
    // not that case -- nothing was written down, so ExitStatus prints it.
    SubsystemFailure ZHLN_ANNOTATION(ZHLN::Description<"An engine or plugin call failed; see the accompanying cause"> {}),
};

// One failed app step: the phase a host can act on, plus the code that actually
// came back, still typed. The four alternatives are the vocabularies that can
// reach this layer without being erased first -- the COM protocol's own words,
// the frame pipeline's, and the importer seam's. A plugin's private enum is the
// one thing that does not fit: it stops at the seam that casts it, which is the
// last place it is still typed, and arrives here as SubsystemFailure.
//
// Printing this struct is the host's job and nobody else's: `ExitStatus` does it
// once, through the formatter at the bottom of this header. Nothing under
// src/, app/ or a plugin logs a failure it is about to return.
struct AppFailure {
    AppError code {};

    std::variant<std::monostate, COM::Error, COM::FramePipelineError, COM::AssetImportError> cause;

    // Set by a site that wrote the rest of the story to the log at the moment it
    // failed -- a plugin spec, the OS loader's message, a capture path. The code
    // still travels (a host branches on PluginAbiMismatch), and ExitStatus stays
    // silent because the line has already been written. Silence is a property of
    // the failure, not of the code: the same code raised somewhere that did *not*
    // write it down is printed.
    bool written = false;

    // Implicit on purpose: `return std::unexpected(AppError::PluginNotFound)` was
    // the spelling everywhere before this type existed, and a failure with no
    // cause to carry still reads that way.
    constexpr AppFailure(const AppError app) noexcept: code(app) {
    }

    constexpr AppFailure(const AppError app, decltype(cause) inner) noexcept: code(app), cause(inner) {
    }

    [[nodiscard]] constexpr auto Reported() const noexcept -> AppFailure {
        AppFailure copy = *this;
        copy.written    = true;
        return copy;
    }

    // The cause a caller got from below, keeping its own code.
    template <typename E>
    [[nodiscard]] static constexpr auto From(const AppError app, const E inner) noexcept -> AppFailure {
        return AppFailure {app, inner};
    }

    // So `result.error() == AppError::InvalidArguments` keeps working: the
    // question is about the phase, and the cause is the answer to a later one.
    friend constexpr auto operator==(const AppFailure& lhs, const AppError rhs) noexcept -> bool {
        return lhs.code == rhs;
    }

    friend constexpr auto operator==(const AppFailure&, const AppFailure&) noexcept -> bool = default;
};

using AppRunResult = std::expected<AppExitReason, AppFailure>;

// True when the log already carries everything this failure has to say. Three
// ways that happens: this layer wrote it (Written above), the code is the app's
// own "nothing to add" word and no cause came with it, or the cause is the erased
// word a boundary below wrote down. ExitStatus prints exactly the other failures,
// once, and a failure that is neither is a failure somebody forgot to write.
[[nodiscard]] constexpr auto AlreadyReported(const AppFailure& failure) noexcept -> bool {
    if (failure.written) {
        return true;
    }
    if (std::holds_alternative<std::monostate>(failure.cause)) {
        return failure.code == AppError::SubsystemFailure || failure.code == AppError::FrameTickFailed;
    }
    if (const auto* com = std::get_if<COM::Error>(&failure.cause)) {
        return *com == COM::Error::SubsystemFailure;
    }
    if (const auto* frame = std::get_if<COM::FramePipelineError>(&failure.cause)) {
        return *frame == COM::FramePipelineError::SubsystemFailure;
    }
    return false;
}

} // namespace ZHLN

// "AppError::PreparationFailed: COM::Error::LayoutMismatch: ..." -- the phase
// first, then whatever the code below it had to say. The one line a failed run
// gets, written by App::ExitStatus at process exit.
template <>
struct std::formatter<ZHLN::AppFailure, char>: std::formatter<std::string, char> {
    template <typename Context>
    auto format(const ZHLN::AppFailure& failure, Context& ctx) const {
        std::string text = ZHLN::COM::FormatError(failure.code);
        std::visit(
            [&text]<typename T>(const T& cause) {
                if constexpr (!std::is_same_v<T, std::monostate>) {
                    text += ": ";
                    text += ZHLN::COM::FormatError(cause);
                }
            },
            failure.cause
        );
        return std::formatter<std::string, char>::format(text, ctx);
    }
};
