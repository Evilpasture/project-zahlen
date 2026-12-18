// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "Presentation/Target.hpp"
#include <GLFW/glfw3.h>
#include <Window/Window.hpp>
#include <string>

namespace ZHLN {
struct Window::Impl {
    WindowID                           id {};
    GLFWwindow*                        handle           = nullptr;
    WindowInputReceiver                receiver         = {};
    CursorMode                         cursorMode       = CursorMode::System;
    bool                               mouseCaptured    = false;
    bool                               quitProcess      = false;
    bool                               superDown        = false;
    std::array<bool, kMaxGamepads>     gamepadConnected = {};
    std::string                        localClipboard;
    PresentationTarget                 target;
};
}
