// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <App/HostRunner.hpp>

namespace ZHLN {

auto CanShowFatalErrorDialog(bool /*headless*/, bool /*offscreenOnly*/) noexcept -> bool {
    return false;
}

void ShowFatalErrorDialog(std::string_view /*title*/, std::string_view /*message*/) noexcept {
}

} // namespace ZHLN
