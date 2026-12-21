// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Signal/Diagnostics.hpp>
#include <atomic>
#include <string_view>

#if defined(_WIN32)
#include <io.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace ZHLN::Diagnostics {

namespace {

#if !defined(_WIN32)
std::atomic<bool> g_savedTermiosValid {false};
struct termios    g_savedTermios {};
#endif

void WriteFd2(std::string_view msg) noexcept {
    if (msg.empty()) {
        return;
    }
#if defined(_WIN32)
    ::_write(2, msg.data(), static_cast<unsigned int>(msg.size()));
#else
    (void)::write(2, msg.data(), msg.size());
#endif
}

} // namespace

void WriteDiagnosticError(std::string_view msg) noexcept {
    WriteFd2(msg);
}

void SaveTerminalState() noexcept {
#if !defined(_WIN32)
    if (::isatty(STDIN_FILENO) == 0) {
        return;
    }
    struct termios current {};
    if (::tcgetattr(STDIN_FILENO, &current) == 0) {
        g_savedTermios = current;
        g_savedTermiosValid.store(true, std::memory_order::release);
    }
#endif
}

void EmergencyRestoreTerminal() noexcept {
#if !defined(_WIN32)
    if (g_savedTermiosValid.load(std::memory_order::acquire)) {
        (void)::tcsetattr(STDIN_FILENO, TCSANOW, &g_savedTermios);
    }
#endif
}

} // namespace ZHLN::Diagnostics
