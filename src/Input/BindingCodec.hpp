// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Input/ActionMap.hpp>
#include <Zahlen/Input/ActionValues.hpp>
#include <expected>
#include <string>
#include <string_view>

namespace ZHLN {

// Pure ZHLN_INPUT_BINDINGS_V1 serializer/deserializer over ActionMapStore.
[[nodiscard]] auto SerializeBindings(const ActionMapStore& store) -> std::string;
[[nodiscard]] auto DeserializeBindings(std::string_view text, ActionMapStore& store) -> std::expected<void, InputBindingParseError>;

} // namespace ZHLN
