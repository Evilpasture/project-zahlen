// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Uses CoreFoundation's CFUserNotificationDisplayAlert rather than AppKit's
// NSAlert: it is plain C (no Objective-C++, ARC, or AppKit) and renders
// out-of-process, so it still displays reliably after glfwTerminate().
#include <App/HostRunner.hpp>
#include <CoreFoundation/CoreFoundation.h>
#include <cstdlib>

namespace ZHLN {
namespace {

[[nodiscard]] auto IsDialogSuppressed() noexcept -> bool {
    const char* value = std::getenv("ZHLN_NO_ERROR_DIALOG");
    return value != nullptr && value[0] != '\0';
}

[[nodiscard]] auto MakeCFString(const std::string_view text) noexcept -> CFStringRef {
    const auto* bytes = reinterpret_cast<const UInt8*>(text.empty() ? "" : text.data());
    return CFStringCreateWithBytes(
        kCFAllocatorDefault,
        bytes,
        static_cast<CFIndex>(text.size()),
        kCFStringEncodingUTF8,
        false
    );
}

} // namespace

auto CanShowFatalErrorDialog(const bool headless, const bool offscreenOnly) noexcept -> bool {
    return !headless && !offscreenOnly && !IsDialogSuppressed();
}

void ShowFatalErrorDialog(const std::string_view title, const std::string_view message) noexcept {
    if (IsDialogSuppressed()) {
        return;
    }

    CFStringRef cfTitle = MakeCFString(title.empty() ? std::string_view("Error") : title);
    if (cfTitle == nullptr) {
        cfTitle = MakeCFString("Error");
    }
    CFStringRef cfMessage = MakeCFString(message);
    CFStringRef cfOk      = MakeCFString("OK");
    (void)CFUserNotificationDisplayAlert(
        0.0,
        kCFUserNotificationStopAlertLevel,
        nullptr, nullptr, nullptr,
        cfTitle,
        cfMessage,
        cfOk,
        nullptr, nullptr, nullptr
    );
    if (cfOk != nullptr) {
        CFRelease(cfOk);
    }
    if (cfMessage != nullptr) {
        CFRelease(cfMessage);
    }
    if (cfTitle != nullptr) {
        CFRelease(cfTitle);
    }
}

} // namespace ZHLN
