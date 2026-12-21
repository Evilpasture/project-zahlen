// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once
#include <cstdint>
#include <Zahlen/Core/Platform.hpp>

namespace ZHLN {
class Window;
}

// Engine-internal platform helpers (not exported from libzahlen_engine.so).
namespace ZHLN::Platform {

void Init();

void SetHighPriority();

void FocusWindow(Window& window);

float GetDisplayScale(Window& window);

void Sleep(uint32_t milliseconds);

}
