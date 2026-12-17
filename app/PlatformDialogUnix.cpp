// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <App/HostRunner.hpp>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace ZHLN {
namespace {

[[nodiscard]] auto HasNonEmptyEnv(const char* name) noexcept -> bool {
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0';
}

// Launches an external dialog helper directly without invoking a shell so
// arbitrary GPU names, file paths, or messages cannot inject shell commands.
[[nodiscard]] auto TryExecDialog(const char* const argv[]) noexcept -> bool {
    const pid_t pid = fork();
    if (pid < 0) {
        return false;
    }
    if (pid == 0) {
        const int devNull = open("/dev/null", O_RDWR);
        if (devNull >= 0) {
            (void)dup2(devNull, STDIN_FILENO);
            (void)dup2(devNull, STDOUT_FILENO);
            (void)dup2(devNull, STDERR_FILENO);
            if (devNull > STDERR_FILENO) {
                (void)close(devNull);
            }
        }
        execvp(argv[0], const_cast<char* const*>(argv));
        _exit(127);
    }

    int   status = 0;
    pid_t waited = -1;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);

    if (waited < 0 || !WIFEXITED(status)) {
        return false;
    }
    const int code = WEXITSTATUS(status);
    return code != 126 && code != 127;
}

} // namespace

auto CanShowFatalErrorDialog(const bool headless, const bool offscreenOnly) noexcept -> bool {
    if (headless || offscreenOnly || HasNonEmptyEnv("ZHLN_NO_ERROR_DIALOG")) {
        return false;
    }
    return HasNonEmptyEnv("DISPLAY") || HasNonEmptyEnv("WAYLAND_DISPLAY");
}

void ShowFatalErrorDialog(const std::string_view title, const std::string_view message) noexcept {
    if (HasNonEmptyEnv("ZHLN_NO_ERROR_DIALOG")) {
        return;
    }
    if (!HasNonEmptyEnv("DISPLAY") && !HasNonEmptyEnv("WAYLAND_DISPLAY")) {
        return;
    }

    const std::string titleCopy(title);
    const std::string messageCopy(message);

    // Prefer zenity (--no-markup prevents Pango parse errors on `<` / `&` in
    // GPU names or paths), then kdialog, then xmessage.
    const std::string zenityTitle  = "--title=" + titleCopy;
    const std::string zenityText   = "--text=" + messageCopy;
    const char* const zenityArgs[] = {
        "zenity", "--error", "--no-wrap", "--no-markup", zenityTitle.c_str(), zenityText.c_str(), nullptr,
    };
    if (TryExecDialog(zenityArgs)) {
        return;
    }

    const char* const kdialogArgs[] = {
        "kdialog", "--title", titleCopy.c_str(), "--error", messageCopy.c_str(), nullptr,
    };
    if (TryExecDialog(kdialogArgs)) {
        return;
    }

    const std::string combined       = titleCopy.empty() ? messageCopy : (titleCopy + "\n\n" + messageCopy);
    const char* const xmessageArgs[] = {
        "xmessage", "-center", "-buttons", "OK", combined.c_str(), nullptr,
    };
    (void)TryExecDialog(xmessageArgs);
}

} // namespace ZHLN
