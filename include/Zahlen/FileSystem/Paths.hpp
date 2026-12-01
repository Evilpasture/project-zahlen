// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <Zahlen/Common.h>
#include <filesystem>
#include <optional>
#include <string_view>

namespace ZHLN::FS::Paths {

[[nodiscard]] auto IsDevTree() -> bool;
[[nodiscard]] auto ExecutableDir() -> std::filesystem::path;
[[nodiscard]] auto CacheDir() -> std::filesystem::path;
[[nodiscard]] auto FindDataFile(std::string_view relative) -> std::optional<std::filesystem::path>;

}
