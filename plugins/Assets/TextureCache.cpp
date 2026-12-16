// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TextureCache.hpp"

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/LoggerView.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/Hash.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ZHLN::Assets {

namespace {

template <typename Func>
decltype(auto) Lock(std::mutex& mutex, Func&& func) {
    const std::lock_guard<std::mutex> guard(mutex);
    return std::forward<Func>(func)();
}

struct TextureKey {
    TextureFormat format    = TextureFormat::RGBA8_UNorm;
    uint32_t      width     = 0;
    uint32_t      height    = 0;
    MipMode       mips      = MipMode::Generate;
    uint64_t      pixelHash = 0;

    [[nodiscard]] constexpr bool operator==(const TextureKey&) const noexcept = default;
};

struct CachedEntry {
    TextureID              id {};
    std::string            name;
    TextureKey             desc {};
    std::vector<std::byte> pixels;
    uint32_t               refCount        = 0;
    bool                   activeInNameMap = false;
};

[[nodiscard]] auto ValidateName(COM::StringView name) noexcept -> COM::Result<std::string_view> {
    if (name.data == nullptr) {
        return COM::Error::NullArgument;
    }
    if (name.size == 0) {
        return COM::Error::InvalidArgument;
    }
    return std::string_view(name.data, name.size);
}

class TextureCacheCOM final : public COM::Implements<TextureCacheCOM, ITextureCache> {
  public:
    using ITextureCache::AcquireTexture;

    explicit TextureCacheCOM(IEngine& engine) noexcept
        : _graphics(engine.Graphics()),
          _logger(engine.Logger()),
          _deviceGeneration(engine.Graphics() ? engine.Graphics()->DeviceGeneration() : 0) {
        if (_graphics != nullptr) {
            if (const auto tok = _graphics->AddDeviceLostCallback(&TextureCacheCOM::OnDeviceLostThunk, this); tok.HasValue()) {
                _deviceLostToken = tok.Value();
            }
        }
    }

    ~TextureCacheCOM() noexcept {
        if (_graphics != nullptr && _deviceLostToken != 0) {
            _graphics->RemoveDeviceLostCallback(_deviceLostToken);
            _deviceLostToken = 0;
        }
        ClearCache();
    }

    auto AcquireTexture(
        COM::StringView          name,
        const COM::ChainInNode*  chain
    ) noexcept -> COM::Result<TextureID> override {
        const auto validName = ValidateName(name);
        if (!validName.HasValue()) {
            return validName.Error();
        }
        if (chain == nullptr) {
            return COM::Error::NullArgument;
        }
        std::optional<Texture2DCreateInfo> info;
        const auto dispatch = COM::DispatchInChain<Texture2DCreateInfo>(
            chain,
            [&](const Texture2DCreateInfo& node) noexcept -> COM::Result<void> {
                if (info.has_value()) {
                    return COM::Error::InvalidArgument;
                }
                info = node;
                return COM::Success;
            }
        );
        if (!dispatch.HasValue()) {
            return dispatch.Error();
        }
        if (!info.has_value()) {
            return COM::Error::InvalidArgument;
        }
        const auto& tex = *info;
        if (tex.pixels.data == nullptr) {
            return tex.pixels.size == 0u ? COM::Error::InvalidArgument : COM::Error::NullArgument;
        }
        if (tex.mips != MipMode::Generate && tex.mips != MipMode::Single) {
            return COM::Error::InvalidArgument;
        }
        const size_t   bpp    = BytesPerPixel(tex.format);
        const uint64_t pixels = static_cast<uint64_t>(tex.extent.width) * tex.extent.height;
        if (bpp == 0u || pixels == 0u || pixels > std::numeric_limits<size_t>::max() / bpp ||
            tex.pixels.size != static_cast<size_t>(pixels) * bpp) {
            return COM::Error::InvalidArgument;
        }
        const TextureKey desc {
            .format    = tex.format,
            .width     = tex.extent.width,
            .height    = tex.extent.height,
            .mips      = tex.mips,
            .pixelHash = Hash64(reinterpret_cast<const char*>(tex.pixels.data), tex.pixels.size),
        };
        return AcquireImpl(validName.Value(), desc, tex.pixels, [&](IGraphicsDevice& gfx) noexcept {
            return gfx.CreateTexture(chain);
        });
    }

    bool RetainTexture(TextureID id) noexcept override {
        if (!id.IsValid()) {
            return false;
        }
        return Lock(_mutex, [&]() -> bool {
            const auto it = _byId.find(id);
            if (it == _byId.end()) {
                return false;
            }
            ++it->second.refCount;
            return true;
        });
    }

    void ReleaseTexture(TextureID id) noexcept override {
        if (!id.IsValid()) {
            return;
        }
        TextureID toUnload {};
        bool      needsSync = false;
        Lock(_mutex, [&] {
            const bool stale = (_graphics != nullptr && _graphics->DeviceGeneration() != _deviceGeneration);
            needsSync        = stale;
            const auto it    = _byId.find(id);
            if (it == _byId.end()) {
                return;
            }
            if (it->second.refCount > 1u) {
                --it->second.refCount;
                return;
            }
            if (it->second.activeInNameMap) {
                if (const auto nameIt = _byName.find(it->second.name); nameIt != _byName.end() && nameIt->second == id) {
                    _byName.erase(nameIt);
                }
            }
            if (!stale) {
                toUnload = it->second.id;
            }
            _byId.erase(it);
        });
        if (toUnload.IsValid() && _graphics != nullptr) {
            _graphics->UnloadTexture(toUnload);
        }
        if (needsSync) {
            SyncDevice();
        }
    }

    auto Find(COM::StringView name) const noexcept -> COM::Result<TextureID> override {
        const auto validName = ValidateName(name);
        if (!validName.HasValue()) {
            return validName.Error();
        }
        const std::string key(validName.Value());
        return Lock(_mutex, [&]() -> COM::Result<TextureID> {
            if (_graphics == nullptr) {
                return COM::Error::AssetNotCached;
            }
            const auto it = _byName.find(key);
            if (it == _byName.end()) {
                return COM::Error::AssetNotCached;
            }
            return it->second;
        });
    }

    void SyncDevice() noexcept override {
        if (_graphics == nullptr) {
            return;
        }

        struct ReuploadJob {
            TextureID              id {};
            std::string            name;
            TextureKey             desc {};
            std::vector<std::byte> pixels;
        };

        uint64_t                 targetGen = 0;
        std::vector<ReuploadJob> jobs;
        const bool               needsRebuild = Lock(_mutex, [&]() -> bool {
            const uint64_t currentGen = _graphics->DeviceGeneration();
            if (currentGen == _deviceGeneration) {
                return false;
            }
            _deviceGeneration = currentGen;
            targetGen         = currentGen;
            jobs.reserve(_byId.size());
            for (const auto& [raw, entry]: _byId) {
                (void)raw;
                if (entry.refCount == 0u || entry.pixels.empty()) {
                    continue;
                }
                jobs.push_back(ReuploadJob {
                    .id     = entry.id,
                    .name   = entry.name,
                    .desc   = entry.desc,
                    .pixels = entry.pixels,
                });
            }
            return true;
        });
        if (!needsRebuild || jobs.empty()) {
            return;
        }

        std::vector<TextureID> orphans;
        for (const auto& job: jobs) {
            const bool stillLive = Lock(_mutex, [&]() -> bool {
                if (_deviceGeneration != targetGen || _graphics->DeviceGeneration() != targetGen) {
                    return false;
                }
                const auto it = _byId.find(job.id);
                return it != _byId.end() && it->second.refCount > 0u;
            });
            if (!stillLive) {
                continue;
            }

            const Texture2DCreateInfo info {
                .extent = {job.desc.width, job.desc.height},
                .pixels = COM::Span<const std::byte> {job.pixels.data(), job.pixels.size()},
                .format = job.desc.format,
                .mips   = job.desc.mips,
            };
            const auto reg = _graphics->RegisterTexture(job.id, info);
            if (!reg.HasValue()) {
                LoggerView {_logger}.Warn(
                    "TextureCache: failed to re-upload texture '{}' ({:#018x}) after device reset",
                    job.name, job.id
                );
                continue;
            }

            // If ReleaseTexture/ClearCache removed the entry while RegisterTexture
            // ran unlocked, release the freshly uploaded GPU texture on targetGen.
            Lock(_mutex, [&] {
                if (_deviceGeneration != targetGen) {
                    return;
                }
                const auto it = _byId.find(job.id);
                if (it == _byId.end() || it->second.refCount == 0u) {
                    orphans.push_back(job.id);
                }
            });
        }

        for (const TextureID id: orphans) {
            if (_graphics->DeviceGeneration() == targetGen) {
                _graphics->UnloadTexture(id);
            }
        }
    }

    void ClearCache() noexcept override {
        std::vector<TextureID> toUnload;
        Lock(_mutex, [&] {
            const uint64_t currentGen = _graphics != nullptr ? _graphics->DeviceGeneration() : _deviceGeneration;
            if (currentGen == _deviceGeneration && !_byId.empty()) {
                toUnload.reserve(_byId.size());
                for (const auto& [raw, entry]: _byId) {
                    toUnload.push_back(entry.id);
                }
            }
            _byName.clear();
            _byId.clear();
            _deviceGeneration = currentGen;
        });
        if (!toUnload.empty() && _graphics != nullptr) {
            for (const TextureID id: toUnload) {
                _graphics->UnloadTexture(id);
            }
        }
    }

    auto CachedCount() const noexcept -> uint32_t override {
        return Lock(_mutex, [&]() -> uint32_t {
            if (_graphics == nullptr) {
                return 0u;
            }
            return static_cast<uint32_t>(_byId.size());
        });
    }

    auto RefCountOf(TextureID id) const noexcept -> uint32_t override {
        if (!id.IsValid()) {
            return 0u;
        }
        return Lock(_mutex, [&]() -> uint32_t {
            if (_graphics == nullptr) {
                return 0u;
            }
            const auto it = _byId.find(id);
            return it != _byId.end() ? it->second.refCount : 0u;
        });
    }

  private:
    static void OnDeviceLostThunk(void* userdata) noexcept {
        if (userdata != nullptr) {
            static_cast<TextureCacheCOM*>(userdata)->SyncDevice();
        }
    }

    void EnsureDeviceCurrent() noexcept {
        if (_graphics == nullptr) {
            return;
        }
        const bool stale = Lock(_mutex, [&]() -> bool {
            return _graphics->DeviceGeneration() != _deviceGeneration;
        });
        if (stale) {
            SyncDevice();
        }
    }

    template <typename UploadFn>
    auto AcquireImpl(
        std::string_view           name,
        const TextureKey&          desc,
        COM::Span<const std::byte> pixels,
        UploadFn&&                 upload
    ) noexcept -> COM::Result<TextureID> {
        IGraphicsDevice* gfx = _graphics;
        if (gfx == nullptr) {
            return COM::Error::SubsystemFailure;
        }

        EnsureDeviceCurrent();

        const std::string key(name);
        uint64_t          uploadGen = 0;
        TextureID         hit {};
        bool              staleBeforeLookup = false;
        Lock(_mutex, [&] {
            if (gfx->DeviceGeneration() != _deviceGeneration) {
                staleBeforeLookup = true;
                return;
            }
            uploadGen = _deviceGeneration;
            if (const auto nameIt = _byName.find(key); nameIt != _byName.end()) {
                if (const auto idIt = _byId.find(nameIt->second); idIt != _byId.end() && idIt->second.desc == desc) {
                    ++idIt->second.refCount;
                    hit = idIt->second.id;
                }
            }
        });
        if (staleBeforeLookup) {
            SyncDevice();
            return COM::Error::SubsystemFailure;
        }
        if (hit.IsValid()) {
            return hit;
        }

        const auto uploaded = upload(*gfx);
        if (!uploaded.HasValue()) {
            return uploaded.Error();
        }
        const TextureID fresh = uploaded.Value();
        if (!fresh.IsValid()) {
            return COM::Error::SubsystemFailure;
        }

        std::vector<std::byte> retained(pixels.data, pixels.data + pixels.size);

        TextureID redundant {};
        TextureID result      = fresh;
        bool      staleDevice = false;
        Lock(_mutex, [&] {
            if (gfx->DeviceGeneration() != uploadGen) {
                staleDevice = true;
                return;
            }
            if (const auto nameIt = _byName.find(key); nameIt != _byName.end()) {
                if (const auto idIt = _byId.find(nameIt->second); idIt != _byId.end()) {
                    if (idIt->second.desc == desc) {
                        ++idIt->second.refCount;
                        result    = idIt->second.id;
                        redundant = fresh;
                        return;
                    }
                    // Detach previous content under this name; it stays alive in
                    // `_byId` until existing callers balance their Release().
                    idIt->second.activeInNameMap = false;
                }
                nameIt->second = fresh;
            } else {
                _byName.emplace(key, fresh);
            }
            _byId.insert_or_assign(
                fresh,
                CachedEntry {
                    .id              = fresh,
                    .name            = key,
                    .desc            = desc,
                    .pixels          = std::move(retained),
                    .refCount        = 1u,
                    .activeInNameMap = true,
                }
            );
        });

        if (staleDevice) {
            SyncDevice();
            return COM::Error::SubsystemFailure;
        }
        if (redundant.IsValid()) {
            gfx->UnloadTexture(redundant);
        }
        return result;
    }

    IGraphicsDevice*                           _graphics        = nullptr;
    ILogger*                                   _logger          = nullptr;
    uint64_t                                   _deviceLostToken = 0;
    mutable std::mutex                         _mutex;
    uint64_t                                   _deviceGeneration = 0;
    std::unordered_map<std::string, TextureID> _byName;
    std::unordered_map<TextureID, CachedEntry> _byId;
};

} // namespace

auto CreateTextureCache(IEngine& engine) noexcept -> COM::Ref<ITextureCache> {
    auto* instance = new (std::nothrow) TextureCacheCOM(engine);
    if (instance == nullptr) {
        return {};
    }
    return COM::Ref<ITextureCache>::Adopt(static_cast<ITextureCache*>(instance));
}


} // namespace ZHLN::Assets
