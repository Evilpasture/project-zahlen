// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The window backends' inbound event surface. A backend fills one of these in
// and calls the hooks straight from its event loop, so it is raw C function
// pointers and owned drop payloads -- exactly the shape that must not appear in
// include/Zahlen/. Hosts see COM::HostInputInfo (read-only physical state) and
// COM::FileDropView (borrowed spans) instead.

#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Math/Geometry2D.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN {

struct FileDrop {
    std::string          format;
    std::string          fileName;
    std::string          sourcePath;
    std::vector<uint8_t> data;
    uint64_t             byteSize = 0;
};

struct WindowInputReceiver {
    void* userdata                                                                                   = nullptr;
    void (*onKey)(void* userdata, KeyCode key, bool pressed)                                         = nullptr;
    void (*onMouseMove)(void* userdata, float x, float y)                                            = nullptr;
    void (*onMouseRelative)(void* userdata, float x, float y, float dx, float dy)                    = nullptr;
    void (*onMouseScroll)(void* userdata, float delta)                                               = nullptr;
    void (*onResize)(void* userdata, Extent2D extent)                                                = nullptr;
    void (*onChar)(void* userdata, unsigned int codepoint)                                           = nullptr;
    void (*onGamepadConnection)(void* userdata, GamepadSlot slot, bool connected, std::string_view name) = nullptr;
    void (*onGamepadState)(void* userdata, GamepadSlot slot, const GamepadHardwareSample& sample)      = nullptr;

    void (*onFileDrop)(void* userdata, const FileDrop* files, uint32_t count) = nullptr;
    void* fileDropUserdata                                                    = nullptr;
};

} // namespace ZHLN
