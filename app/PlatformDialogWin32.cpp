// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/Core/Platform.hpp>
#include <App/HostRunner.hpp>
#include <cstdlib>
#include <string>

namespace ZHLN {
namespace {

[[nodiscard]] auto IsDialogSuppressed() noexcept -> bool {
    const char* value = std::getenv("ZHLN_NO_ERROR_DIALOG");
    return value != nullptr && value[0] != '\0';
}

[[nodiscard]] auto Utf8ToWide(const std::string_view text) -> std::wstring {
    if (text.empty()) {
        return {};
    }
    const int needed = ::MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0
    );
    if (needed <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    (void)::MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), needed
    );
    return wide;
}

} // namespace

auto CanShowFatalErrorDialog(const bool headless, const bool offscreenOnly) noexcept -> bool {
    return !headless && !offscreenOnly && !IsDialogSuppressed();
}

void ShowFatalErrorDialog(const std::string_view title, const std::string_view message) noexcept {
    if (IsDialogSuppressed()) {
        return;
    }
    const std::wstring wideTitle   = Utf8ToWide(title);
    const std::wstring wideMessage = Utf8ToWide(message);
    (void)::MessageBoxW(
        nullptr,
        wideMessage.c_str(),
        wideTitle.c_str(),
        MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST
    );
}

} // namespace ZHLN
