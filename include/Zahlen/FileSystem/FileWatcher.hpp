// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Common.h>
#include <Zahlen/Core/ResourceID.hpp>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace ZHLN::FS {

enum class FileWatchAction : uint8_t {
    Created,
    Modified,
    Deleted,
};

struct WatchDescriptor {
    std::filesystem::path path;
    bool                  isDirectory = false;
    bool                  recursive   = false;
    std::string           extensionFilter;
    uint32_t              debounceMs = 100;
};

struct FileWatchEvent {
    std::filesystem::path path;
    FileWatchAction       action = FileWatchAction::Modified;
};

struct FileWatchTag {};
using FileWatchID       = ZHLN::ResourceID<FileWatchTag, 0>;
using FileWatchCallback = std::function<void(const FileWatchEvent&)>;

class ZHLN_API FileSystemWatcher {
  public:
    static constexpr uint32_t kDefaultDebounceMs = 100;

    FileSystemWatcher();
    ~FileSystemWatcher();

    FileSystemWatcher(const FileSystemWatcher&)                    = delete;
    auto operator=(const FileSystemWatcher&) -> FileSystemWatcher& = delete;
    FileSystemWatcher(FileSystemWatcher&&)                         = delete;
    auto operator=(FileSystemWatcher&&) -> FileSystemWatcher&      = delete;

    [[nodiscard]] auto Watch(WatchDescriptor descriptor, FileWatchCallback callback) -> FileWatchID;

    [[nodiscard]] auto WatchFile(std::filesystem::path path, FileWatchCallback callback, uint32_t debounceMs = kDefaultDebounceMs) -> FileWatchID;

    [[nodiscard]] auto WatchDirectory(
        std::filesystem::path directory,
        FileWatchCallback     callback,
        bool                  recursive       = true,
        std::string           extensionFilter = {},
        uint32_t              debounceMs      = kDefaultDebounceMs
    ) -> FileWatchID;

    auto Unwatch(FileWatchID handle) -> bool;

    void DispatchEvents();

  private:
    struct [[gnu::visibility("hidden")]] Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ZHLN::FS
