// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Scene/Scene.hpp>
#include <Zahlen/COM/FrameTypes.hpp>
#include <Zahlen/COM/GraphicsTypes.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <UI/HostUI.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <editor/GUIEditor.hpp>
#include <Zahlen/Core/ErrorEnum.hpp>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
namespace ZHLN::Editor {
// Host-owned editor state. The custom loop stages even paused frames; camera
// movement, picking, widgets and rendering do not require simulation to run.
// What the editor session itself can get wrong. There is deliberately no
// SubsystemFailure: a failure that came from the engine or the frame pipeline is
// not the session's to rename, so it travels in SessionFailure::cause as itself.
enum class SessionError : uint8_t {
    MissingCamera   ZHLN_ANNOTATION(ZHLN::Description<"The scene has no main camera to render from"> {}) = 1,
    WriteFailed     ZHLN_ANNOTATION(ZHLN::Description<"The scene could not be written to its destination path"> {}),
    NotStarted      ZHLN_ANNOTATION(ZHLN::Description<"The session was used before Start or after Stop"> {}),
    InvalidArgument ZHLN_ANNOTATION(ZHLN::Description<"An argument was null, out of range, or inconsistent with the session state"> {}),
    MissingCapability ZHLN_ANNOTATION(ZHLN::Description<"The engine does not expose a capability this session needs"> {}),
};

// One failed editor step. `code` is the session's own verdict when it has one;
// `cause` is the value that came from below, still typed, when it does not. The
// pair is what a caller needs to both branch and print: no line is written here,
// the CLI prints this struct once when it decides to stop.
struct SessionFailure {
    std::optional<SessionError>                                       code {};
    std::variant<std::monostate, COM::Error, COM::FramePipelineError> cause {};

    [[nodiscard]] static constexpr auto Of(const SessionError verdict) noexcept -> SessionFailure {
        return SessionFailure {.code = verdict};
    }

    template <typename E>
    [[nodiscard]] static constexpr auto From(const E cause) noexcept -> SessionFailure {
        return SessionFailure {.cause = cause};
    }
};
class Session {
  public:
    Session() = default;
    ~Session();
    Session(const Session&)                           = delete;
    auto        operator=(const Session&) -> Session& = delete;
    State state;
    bool        simulationRunning = false;
    auto        Start(COM::IEngine&, bool buildBLAS = true) -> std::expected<void, SessionFailure>;
    auto        Frame(COM::IEngine&, HostUI&, float) -> std::expected<void, SessionFailure>;
    void        Stop(COM::IEngine&);
    auto        Save(COM::IEngine&, const std::filesystem::path&) -> std::expected<void, SessionFailure>;
    auto        SpawnShape(COM::IEngine&, int kind, FVec3 position) -> std::expected<Entity, SessionFailure>;
    auto        Pick(COM::IEngine&, const Camera&, const ViewportRect&, float mouseX, float mouseY) -> Entity;

  private:
    struct FallbackMesh {
        AssetID  assetID {};
        MeshID   mesh {};
        uint64_t generation = 0;
    };
    auto                                               RefreshPrimitives(COM::IEngine&) -> std::expected<void, SessionFailure>;
    void                                               ReleaseFallbackMeshes(COM::IEngine&);
    std::unordered_map<uint64_t, Scene::Material> _materials;
    std::unordered_map<uint64_t, FallbackMesh>         _fallbackMeshes;
    auto                                               Draw(COM::IEngine&, HostUI&, float) -> std::expected<void, SessionFailure>;
    bool                                               _started   = false;
    bool                                               _buildBLAS = true, _saveDown = false, _escapeDown = false, _mouseDown = false;
    COM::Ref<COM::IEngine>                             _engine;
    ViewportRect                                       _previousViewport {};
};
} // namespace ZHLN::Editor

// The opt-in that makes SessionError a vocabulary (it is formatted by the CLI, and
// by SessionFailure's own formatter).
template <>
inline constexpr bool ZHLN::EnableErrorEnum<ZHLN::Editor::SessionError> = true;

// "MissingCamera", or "FramePipelineError::FrameInProgress", or both. Rendering
// happens on request -- in the CLI's one line -- and never inside the session.
template <>
struct std::formatter<ZHLN::Editor::SessionFailure, char> : std::formatter<std::string, char> {
    template <typename Context>
    auto format(const ZHLN::Editor::SessionFailure& failure, Context& ctx) const {
        std::string text;
        if (failure.code) {
            text = ZHLN::COM::FormatError(*failure.code);
        }
        std::visit(
            [&text]<typename T>(const T& cause) {
                if constexpr (!std::is_same_v<T, std::monostate>) {
                    if (!text.empty()) {
                        text += ": ";
                    }
                    text += ZHLN::COM::FormatError(cause);
                }
            },
            failure.cause
        );
        if (text.empty()) {
            text = "an unnamed editor failure";
        }
        return std::formatter<std::string, char>::format(text, ctx);
    }
};
