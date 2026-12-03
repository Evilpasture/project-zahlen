// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Host-level outcomes, shared by ZHLN::App and bespoke host tools.
#include <Zahlen/Core/Description.hpp>
#include <cstdint>
#include <expected>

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
// A failure from the engine or a plugin keeps its own type until this layer
// reports it. What the cause was goes to the log where it is still typed
// (`COM::FormatError`, `Reflect::EnumToMessage`); what AppError answers is the
// question a host can act on -- was it the arguments, the scene, a plugin.
enum class AppError : uint8_t {
    InvalidArguments ZHLN_ANNOTATION(ZHLN::Description<"Invalid argc or argv passed to the application"> {}) = 1,
    PreparationFailed ZHLN_ANNOTATION(ZHLN::Description<"A BeforeEngineCreate hook declined to run the engine"> {}),
    SceneInitFailed ZHLN_ANNOTATION(ZHLN::Description<"Scene initialization failed"> {}),
    FrameTickFailed ZHLN_ANNOTATION(ZHLN::Description<"Engine tick failed during frame execution"> {}),
    PluginNotFound ZHLN_ANNOTATION(ZHLN::Description<"Plugin shared library could not be found"> {}),
    PluginLoadFailed ZHLN_ANNOTATION(ZHLN::Description<"Failed to open plugin shared library"> {}),
    PluginSymbolMissing ZHLN_ANNOTATION(ZHLN::Description<"Plugin shared library does not export ZHLN::COM::CreateAppLayerRaw"> {}),
    PluginAbiMismatch ZHLN_ANNOTATION(ZHLN::Description<"Plugin factory ABI witness is missing or incompatible"> {}),
    PluginChainRejected ZHLN_ANNOTATION(ZHLN::Description<"A plugin's extension chain was rejected (duplicate or unsupported extension)"> {}),
    CaptureFailed ZHLN_ANNOTATION(ZHLN::Description<"Frame capture failed"> {}),
    SubsystemFailure ZHLN_ANNOTATION(ZHLN::Description<"An engine or plugin call failed; the typed cause is on the log"> {}),
};

using AppRunResult = std::expected<AppExitReason, AppError>;

} // namespace ZHLN
