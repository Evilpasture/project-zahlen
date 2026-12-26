// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Host-level outcomes, shared by ZHLN::App and bespoke host tools.
#include <Zahlen/COM/AssetImportError.hpp>
#include <Zahlen/COM/FrameTypes.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/Reflection/EnumFormat.hpp>
#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <utility>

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
    PluginSymbolMissing ZHLN_ANNOTATION(ZHLN::Description<"Plugin shared library does not export a ZHLN::COM::CreatePlugin this host can agree with"> {}),
    PluginAbiMismatch   ZHLN_ANNOTATION(ZHLN::Description<"Plugin factory ABI witness is missing or incompatible"> {}),
    PluginChainRejected ZHLN_ANNOTATION(ZHLN::Description<"A plugin's extension chain was rejected (duplicate or unsupported extension)"> {}),
    CaptureFailed       ZHLN_ANNOTATION(ZHLN::Description<"Frame capture failed"> {}),
    AssetLoadFailed     ZHLN_ANNOTATION(ZHLN::Description<"An asset load through HostAssets::LoadPrefab failed"> {}),
    // The code for "an engine or plugin call failed and this layer has nothing
    // to add": whatever the call said is in AppFailure::cause beside it.
    SubsystemFailure ZHLN_ANNOTATION(ZHLN::Description<"An engine or plugin call failed"> {}),

    // The conditions below used to share a coarse code and be told apart by an
    // English sentence in `detail`. Each is static -- known at compile time, true
    // for the whole process -- so each is a name, and the sentence is its
    // annotation. Appending, never renumbering: a host may switch on a value.
    PluginChainTooDeep ZHLN_ANNOTATION(ZHLN::Description<"A plugin's configuration chain is deeper than the host will follow"> {}),
    NullArgumentVector ZHLN_ANNOTATION(ZHLN::Description<"The argument vector was null while argc was not"> {}),
    AssetContextFailed ZHLN_ANNOTATION(ZHLN::Description<"The host asset context (mounts and importer registry) could not be created"> {}),
    FramePipelineMissing ZHLN_ANNOTATION(ZHLN::Description<"The engine does not expose IFramePipeline, so the host cannot stage frames"> {}),
    CaptureReadFailed ZHLN_ANNOTATION(ZHLN::Description<"The captured frame could not be read back from the graphics device"> {}),
    CaptureWriteFailed ZHLN_ANNOTATION(ZHLN::Description<"The captured frame could not be written to the requested PNG"> {}),
    CaptureClosedEarly ZHLN_ANNOTATION(ZHLN::Description<"The window closed before the target capture frame"> {}),
    DeviceLost         ZHLN_ANNOTATION(ZHLN::Description<"The graphics device was lost and recovery is disabled or failed"> {}),
};

// What an enum *is*, without a heap allocation and without knowing which enum it
// is: three views into the static reflection tables the annotations already emit
// (`kEnumEntries<E>`, `DefineStaticString`). This is what lets AppFailure carry a
// plugin's private code -- or the device's, or an importer's -- through a seam that
// cannot include the header declaring it.
//
// It is deliberately not a std::variant: no list of alternatives can name an enum
// a plugin defines tomorrow, and every such list eventually flattens to "a
// subsystem failed". It is deliberately not a std::string either: `Of` copies three
// pointers, where rendering eagerly would allocate for text that has been in
// .rodata since the build.
struct ErrorSummary {
    std::string_view scope {};   // "ZHLN::COM" -- Reflect::ScopedTypeName<E>()
    std::string_view name {};    // "FileNotFound" -- Reflect::EnumToString(e)
    std::string_view message {}; // "The importer could not find the asset" -- EnumToMessage(e)

    template <typename E>
        requires std::is_enum_v<E>
    [[nodiscard]] static constexpr auto Of(const E value) noexcept -> ErrorSummary {
        return ErrorSummary {
            .scope   = Reflect::ScopedTypeName<E>(),
            .name    = Reflect::EnumToString(value),
            .message = Reflect::EnumToMessage(value),
        };
    }

    [[nodiscard]] constexpr auto Empty() const noexcept -> bool { return name.empty(); }

    // Two summaries are equal when they name the same enumerator of the same enum.
    // Needed, not decorative: AppFailure's comparison is defaulted over its members,
    // and a member without operator== silently deletes it (a warning under Clang,
    // nothing at all under GCC). string_view compares contents, and both sides here
    // point into the same static tables.
    friend constexpr auto operator==(const ErrorSummary&, const ErrorSummary&) -> bool = default;

    // "ZHLN::COM::Error::FileNotFound: The importer could not find the asset", or
    // just the label when the annotation is a std::format template -- the same
    // rendering rule Reflect::FormatErrorText applies to a bare enum, and the same
    // reason: a half-filled template is a lie a reader cannot detect.
    [[nodiscard]] auto Describe() const -> std::string {
        if (name.empty()) {
            return {};
        }
        std::string text = scope.empty() ? std::string(name) : std::format("{}::{}", scope, name);
        if (message.empty() || message.find('{') != std::string_view::npos) {
            return text;
        }
        text += ": ";
        text += message;
        return text;
    }
};

// One failed app step: the phase a host can act on, the code the failure came from
// (if it came from one), and the runtime data neither of them can hold.
//
//   code   -- chosen here, from AppError. Static by construction: an enumerator.
//   cause  -- the vocabulary of whoever failed below: a COM::Error, an importer's
//             code, a plugin's own enum. Stored as three views, never rendered
//             until ExitStatus prints (ErrorSummary above).
//   detail -- only what cannot exist at compile time: the plugin spec the OS loader
//             choked on, the virtual path an importer could not resolve, the token
//             a parser rejected. An empty std::string allocates nothing, and a
//             static English sentence belongs in an annotation, not here.
//
// This is host code above the COM boundary, so unlike a COM::Result it may own a
// string, and where the data is genuinely runtime it should: the alternative is to
// log at the point of failure and hand up a code that has forgotten why, which is
// how a run ends up printing "a file is missing" with no file named.
//
// One contract, and it is the whole contract: nothing in this layer logs a failure
// it is about to return, and nothing marks a failure "already reported".
// `ExitStatus` prints this struct once, through the formatter at the bottom of this
// header, and that is the only error line a failed run gets.
struct AppFailure {
    AppError     code {};
    ErrorSummary cause {};
    std::string  detail {};

    // Implicit on purpose: a step whose code speaks for itself should not have to
    // spell an empty cause and an empty detail.
    constexpr AppFailure(const AppError app) noexcept: code(app) {
    }

    // The runtime subject only -- a path, a token, a spec. Static text does not
    // belong here.
    AppFailure(const AppError app, std::string subject): code(app), detail(std::move(subject)) {
    }

    // The cause, and optionally the runtime subject beside it.
    AppFailure(const AppError app, const ErrorSummary inner, std::string subject = {})
    : code(app), cause(inner), detail(std::move(subject)) {
    }

    // The code a caller got from below, kept typed instead of rendered: no
    // allocation, and the scope/name/message survive to the one line that prints.
    template <typename E>
        requires std::is_enum_v<E>
    [[nodiscard]] static constexpr auto From(const AppError app, const E inner) noexcept -> AppFailure {
        return AppFailure {app, ErrorSummary::Of(inner)};
    }

    // So `result.error() == AppError::InvalidArguments` keeps working: the
    // question is about the phase, and the cause is the answer to a later one.
    friend constexpr auto operator==(const AppFailure& lhs, const AppError rhs) noexcept -> bool {
        return lhs.code == rhs;
    }

    // Not noexcept: the detail is a std::string, and the comparison inherits its
    // exception specification from the members it compares.
    friend auto operator==(const AppFailure&, const AppFailure&) -> bool = default;
};

using AppRunResult = std::expected<AppExitReason, AppFailure>;

} // namespace ZHLN

// "ZHLN::AppError::PluginLoadFailed: Failed to open plugin shared library:
//  ZHLN::SharedLibrary::LoadError::<...> ('zahlen_plugin_bsp': /x/lib.so)" -- the
// phase, the code that came from below, then the runtime subject in parentheses.
// The one line a failed run gets, written by App::ExitStatus at process exit; this
// is the only place any of it is rendered, so nothing upstream allocates text.
template <>
struct std::formatter<ZHLN::AppFailure, char>: std::formatter<std::string, char> {
    template <typename Context>
    auto format(const ZHLN::AppFailure& failure, Context& ctx) const {
        std::string text = ZHLN::COM::FormatError(failure.code);
        if (!failure.cause.Empty()) {
            text += ": ";
            text += failure.cause.Describe();
        }
        if (!failure.detail.empty()) {
            text += " (";
            text += failure.detail;
            text += ")";
        }
        return std::formatter<std::string, char>::format(text, ctx);
    }
};
