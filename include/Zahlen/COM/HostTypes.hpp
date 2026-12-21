// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/GUI/Data.hpp>
#include <Zahlen/Input/Input.hpp>

namespace ZHLN {
// Read-only physical UI input, per window. No router/injection/evaluation API.
struct HostInputInfo {
    float mouseX = 0, mouseY = 0, mouseWheel = 0;
    KeyModifiers modifiers = KeyModifiers::None;
    bool keyDown[kKeyCodeCount] {};
    KeyCode pressedKeys[64] {};
    uint32_t characters[64] {};
    uint32_t pressedKeyCount = 0, characterCount = 0;
    [[nodiscard]] bool IsKeyDown(KeyCode key) const noexcept {
        const auto i = static_cast<uint32_t>(key);
        return i < kKeyCodeCount && keyDown[i];
    }
    [[nodiscard]] bool IsMouseButtonDown(MouseButton button) const noexcept { return IsKeyDown(ToKeyCode(button)); }
};
static_assert(std::is_standard_layout_v<HostInputInfo> && std::is_trivially_copyable_v<HostInputInfo>);
struct WindowCreateInfo {
    COM::StringView title {};
    uint32_t width = 1280;
    uint32_t height = 720;
    bool fullscreen = false;
};
// Path only: the engine reads no files, so a drop reports where the file is
// and the host opens it.
struct FileDropView {
    COM::StringView format {};
    COM::StringView fileName {};
    COM::StringView sourcePath {};
};
using FileDropCallback = void (*)(void*, WindowID, COM::Span<const FileDropView>) noexcept;
// Geometry is copied during SubmitUI. Caller spans need live only for the call.
struct UISubmitInfo {
    COM::Span<const UIBatch> batches {};
    COM::Span<const VertexPosition> positions {};
    COM::Span<const VertexSurface> surfaces {};
    bool wantsCaptureMouse = false;
    bool wantsCaptureKeyboard = false;
    bool append = false;
};
static_assert(std::is_standard_layout_v<WindowCreateInfo> && std::is_trivially_copyable_v<WindowCreateInfo>);
static_assert(std::is_standard_layout_v<FileDropView> && std::is_trivially_copyable_v<FileDropView>);
static_assert(std::is_standard_layout_v<UISubmitInfo> && std::is_trivially_copyable_v<UISubmitInfo>);
}
