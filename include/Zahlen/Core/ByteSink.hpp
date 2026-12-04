// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace ZHLN {

// Receives a blob the engine would otherwise have to write somewhere: it owns no
// filesystem, so the host decides what happens to the bytes.
using ByteSink = void (*)(const void* data, uint64_t size, void* user);

} // namespace ZHLN
