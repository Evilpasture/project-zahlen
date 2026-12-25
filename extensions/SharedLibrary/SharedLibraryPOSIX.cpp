// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <SharedLibrary/SharedLibrary.hpp>
#include <dlfcn.h>
#include <string_view>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#include <link.h>
#endif

namespace ZHLN {

auto SharedLibrary::Open(const char* path, SharedLibraryBind bind) noexcept -> bool {
    Close();
    if (path == nullptr || path[0] == '\0') {
        return false;
    }
    int flags = RTLD_NOW;
    flags |= (bind == SharedLibraryBind::Global) ? RTLD_GLOBAL : RTLD_LOCAL;
    _handle = ::dlopen(path, flags);
    return _handle != nullptr;
}

auto SharedLibrary::Open(const std::filesystem::path& path, SharedLibraryBind bind) noexcept -> bool {
    if (path.empty()) {
        Close();
        return false;
    }
    return Open(path.c_str(), bind);
}

void SharedLibrary::Close() noexcept {
    if (_handle == nullptr) {
        return;
    }
    ::dlclose(_handle);
    _handle = nullptr;
    ReleaseShadowCopy();
}

auto SharedLibrary::GetSymbol(const char* name) const noexcept -> void* {
    if (_handle == nullptr || name == nullptr || name[0] == '\0') {
        return nullptr;
    }
    ::dlerror();
    return ::dlsym(_handle, name);
}

auto SharedLibrary::ModulePath(const void* addressInModule) -> std::filesystem::path {
    if (addressInModule == nullptr) {
        return {};
    }
    Dl_info info {};
    if (::dladdr(addressInModule, &info) == 0 || info.dli_fname == nullptr || info.dli_fname[0] == '\0') {
        return {};
    }
    return std::filesystem::path(info.dli_fname);
}

auto SharedLibrary::RuntimeModulePath() -> std::filesystem::path {
#if defined(__APPLE__)
    const uint32_t count = ::_dyld_image_count();
    for (uint32_t i = 0; i < count; ++i) {
        const char* name = ::_dyld_get_image_name(i);
        if (name == nullptr || name[0] == '\0') {
            continue;
        }
        const std::filesystem::path p(name);
        const std::string           base = p.filename().string();
        if (base == "libzahlen_engine.dylib" || base.starts_with("libzahlen_engine.")) {
            return p;
        }
    }
    return {};
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    std::filesystem::path found;
    auto                  callback = [](struct dl_phdr_info* info, size_t, void* data) -> int {
        if (info->dlpi_name == nullptr || info->dlpi_name[0] == '\0') {
            return 0;
        }
        const std::string_view full(info->dlpi_name);
        const size_t           slash = full.find_last_of('/');
        const std::string_view base  = (slash == std::string_view::npos) ? full : full.substr(slash + 1);
        if (base == "libzahlen_engine.so" || base.starts_with("libzahlen_engine.so.")) {
            *static_cast<std::filesystem::path*>(data) = std::filesystem::path(full);
            return 1;
        }
        return 0;
    };
    ::dl_iterate_phdr(callback, &found);
    return found;
#else
    return {};
#endif
}

} // namespace ZHLN
