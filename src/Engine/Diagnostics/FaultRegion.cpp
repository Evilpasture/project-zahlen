// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/Core/Format.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Core/Print.hpp>
#include <bit>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#if defined(_WIN32)
#include <io.h>
#elif defined(__linux__)
#include <sys/uio.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#endif

namespace ZHLN::Diagnostics {

namespace {

constexpr std::string_view kAnsiCyan  = "\033[36m";
constexpr std::string_view kAnsiRed   = "\033[31m";
constexpr std::string_view kAnsiReset = "\033[0m";

void WriteErrRaw(std::string_view msg) noexcept {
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

auto SafeRead(std::span<const std::byte> src, std::span<std::byte> dest) noexcept -> bool {
    if ((src.data() == nullptr) || (dest.data() == nullptr) || dest.empty()) {
        return false;
    }
    if (src.size() < dest.size()) {
        return false;
    }

    const size_t size = dest.size();
#if defined(_WIN32)
    SIZE_T bytesRead = 0;
    BOOL   ok        = ReadProcessMemory(GetCurrentProcess(), src.data(), dest.data(), static_cast<SIZE_T>(size), &bytesRead);
    return ok && (bytesRead == size);
#elif defined(__linux__)
    struct iovec local {
        .iov_base = dest.data(), .iov_len = size
    };
    struct iovec remote {
        .iov_base = const_cast<void*>(static_cast<const void*>(src.data())), .iov_len = size
    };

    const ssize_t copied = process_vm_readv(ZHLN::GetPID(), &local, 1, &remote, 1, 0);
    return copied == static_cast<ssize_t>(size);
#else
    int fd[2];
    if (pipe(fd) < 0) {
        return false;
    }
    fcntl(fd[1], F_SETFL, O_NONBLOCK);
    ssize_t written = write(fd[1], src.data(), size);
    if (written > 0) {
        ssize_t read_bytes = read(fd[0], dest.data(), written);
        close(fd[0]);
        close(fd[1]);
        return read_bytes == static_cast<ssize_t>(size);
    }
    close(fd[0]);
    close(fd[1]);
    return false;
#endif
}

void DumpFaultRegion(const void* faultAddress) noexcept {
    if (faultAddress == nullptr) {
        return;
    }

    constexpr size_t bytesPerLine = 16;
    constexpr size_t totalLines   = 8;
    constexpr size_t totalSize    = bytesPerLine * totalLines;

    auto dump_hdr = ZHLN::Format("\n{}--- FAULTING MEMORY SURROUNDING REGION ---{}\n", kAnsiCyan, kAnsiReset);
    WriteErrRaw(dump_hdr.string_view());

    const char* byte_ptr  = static_cast<const char*>(faultAddress);
    const char* start_ptr = byte_ptr - (bytesPerLine * (totalLines / 2));

    uintptr_t alignedStart = std::bit_cast<uintptr_t>(start_ptr) & ~15ULL;
    start_ptr              = std::bit_cast<const char*>(alignedStart);

    for (size_t i = 0; i < totalSize; i += bytesPerLine) {
        const char* current_ptr = start_ptr + i;

        std::byte  raw_bytes[bytesPerLine] {};
        const auto probe    = std::span<const std::byte>(reinterpret_cast<const std::byte*>(current_ptr), bytesPerLine);
        const bool readable = SafeRead(probe, raw_bytes);

        auto addr_str = ZHLN::Format("  {}{:016X}{} | ", kAnsiCyan, std::bit_cast<uintptr_t>(current_ptr), kAnsiReset);
        WriteErrRaw(addr_str.string_view());

        if (!readable) {
            const auto* line = "?? ?? ?? ?? ?? ?? ?? ??  ?? ?? ?? ?? ?? ?? ?? ?? | ????????????????\n";
            WriteErrRaw(line);
            continue;
        }

        char lineBuf[512] {};
        int  offset = 0;
        for (size_t j = 0; j < bytesPerLine; ++j) {
            const char* cur      = current_ptr + j;
            bool        isTarget = (cur == static_cast<const char*>(faultAddress));

            if (isTarget) {
                offset += ZHLN::BufferPrint(
                    lineBuf + offset, sizeof(lineBuf) - offset, "%s%02X%s ", kAnsiRed.data(), std::to_integer<uint8_t>(raw_bytes[j]), kAnsiReset.data()
                );
            } else {
                offset += ZHLN::BufferPrint(lineBuf + offset, sizeof(lineBuf) - offset, "%02X ", std::to_integer<uint8_t>(raw_bytes[j]));
            }

            if ((j + 1) % 4 == 0 && j + 1 < bytesPerLine) {
                offset += ZHLN::BufferPrint(lineBuf + offset, sizeof(lineBuf) - offset, " ");
            }
        }
        while (offset < 54) {
            lineBuf[offset++] = ' ';
        }
        lineBuf[offset] = '\0';
        WriteErrRaw(std::string_view(lineBuf, offset));
        WriteErrRaw(" | ");

        char ascii_buf[bytesPerLine + 1] {};
        for (size_t j = 0; j < bytesPerLine; ++j) {
            auto c       = std::to_integer<uint8_t>(raw_bytes[j]);
            ascii_buf[j] = std::isprint(c) ? static_cast<char>(c) : '.';
        }
        WriteErrRaw(std::string_view(ascii_buf, bytesPerLine));
        WriteErrRaw(" |\n");
    }
    WriteErrRaw("\n");
}

} // namespace ZHLN::Diagnostics
