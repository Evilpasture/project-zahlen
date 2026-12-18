// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <vector>

namespace ZHLN {

// Standard host search directories for plugin shared libraries, ordered from
// highest to lowest load priority.
[[nodiscard]] auto DefaultPluginSearchDirs() -> std::vector<std::filesystem::path>;

} // namespace ZHLN
