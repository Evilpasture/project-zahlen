// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TextureCache.hpp"

#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/Core/Hash.hpp>
#include <Zahlen/Threading/Mutex.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ZHLN::Assets {

namespace {

enum class CachedTextureFormat : uint8_t {
    RGBA8Unorm   = 0,
    RGBA8Srgb    = 1,
    RGBA32Float  = 2,
    RGBA16Float  = 3,
};

struct TextureKeyDesc {
    CachedTextureFormat format       = CachedTextureFormat::RGBA8Unorm;
    uint32_t            width        = 0;
    uint32_t            height       = 0;
    bool                generateMips = false;
    uint64_t            pixelHash    = 0;

    [[nodiscard]] constexpr bool operator==(const TextureKeyDesc&) const noexcept = default;
};

struct CachedEntry {
    TextureID      id {};
    std::string    name;
    TextureKeyDesc desc {};
    uint32_t       refCount        = 0;
    bool           activeInNameMap = false;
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

class TextureCacheCOM final : public COM::Implements<TextureCacheCOM, COM::ITextureCache> {
  public:
    explicit TextureCacheCOM(COM::IEngine& engine) noexcept
        : _engine(&engine), _deviceGeneration(engine.DeviceGeneration()) {
        if (const auto tok = engine.AddDeviceLostCallback(&TextureCacheCOM::OnDeviceLostThunk, this); tok.HasValue()) {
            _deviceLostToken = tok.Value();
        }
    }

    ~TextureCacheCOM() noexcept {
        if (_engine != nullptr && _deviceLostToken != 0) {
            _engine->RemoveDeviceLostCallback(_deviceLostToken);
            _deviceLostToken = 0;
        }
        ClearCache();
    }

    auto AcquireTexture(
        COM::StringView            name,
        Extent2D                   extent,
        COM::Span<const std::byte> rgba8,
        bool                       isSRGB,
        bool                       generateMips
    ) noexcept -> COM::Result<TextureID> override {
        const auto validName = ValidateName(name);
        if (!validName.HasValue()) {
            return validName.Error();
        }
        if (rgba8.data == nullptr) {
            return COM::Error::NullArgument;
        }
        const uint64_t pixels = static_cast<uint64_t>(extent.width) * extent.height;
        if (pixels == 0 || pixels > std::numeric_limits<size_t>::max() / 4u || rgba8.size != static_cast<size_t>(pixels) * 4u) {
            return COM::Error::InvalidArgument;
        }
        const TextureKeyDesc desc {
            .format       = isSRGB ? CachedTextureFormat::RGBA8Srgb : CachedTextureFormat::RGBA8Unorm,
            .width        = extent.width,
            .height       = extent.height,
            .generateMips = generateMips,
            .pixelHash    = Hash64(reinterpret_cast<const char*>(rgba8.data), rgba8.size),
        };
        return AcquireImpl(validName.Value(), desc, [&](COM::IGraphicsDevice& gfx) noexcept {
            return gfx.CreateTexture(extent, rgba8, isSRGB, generateMips);
        });
    }

    auto AcquireHDRTexture(
        COM::StringView        name,
        Extent2D               extent,
        COM::Span<const float> rgbaFloats,
        bool                   generateMips
    ) noexcept -> COM::Result<TextureID> override {
        const auto validName = ValidateName(name);
        if (!validName.HasValue()) {
            return validName.Error();
        }
        if (rgbaFloats.data == nullptr) {
            return COM::Error::NullArgument;
        }
        const uint64_t pixels = static_cast<uint64_t>(extent.width) * extent.height;
        if (pixels == 0 || pixels > std::numeric_limits<size_t>::max() / (4u * sizeof(float)) ||
            rgbaFloats.size != static_cast<size_t>(pixels) * 4u) {
            return COM::Error::InvalidArgument;
        }
        const TextureKeyDesc desc {
            .format       = CachedTextureFormat::RGBA32Float,
            .width        = extent.width,
            .height       = extent.height,
            .generateMips = generateMips,
            .pixelHash    = Hash64(reinterpret_cast<const char*>(rgbaFloats.data), rgbaFloats.size * sizeof(float)),
        };
        return AcquireImpl(validName.Value(), desc, [&](COM::IGraphicsDevice& gfx) noexcept {
            return gfx.CreateHDRTexture(extent, rgbaFloats, generateMips);
        });
    }

    auto AcquireHDRTexture16F(
        COM::StringView           name,
        Extent2D                  extent,
        COM::Span<const uint16_t> rgba16f,
        bool                      generateMips
    ) noexcept -> COM::Result<TextureID> override {
        const auto validName = ValidateName(name);
        if (!validName.HasValue()) {
            return validName.Error();
        }
        if (rgba16f.data == nullptr) {
            return COM::Error::NullArgument;
        }
        const uint64_t pixels = static_cast<uint64_t>(extent.width) * extent.height;
        if (pixels == 0 || pixels > std::numeric_limits<size_t>::max() / (4u * sizeof(uint16_t)) ||
            rgba16f.size != static_cast<size_t>(pixels) * 4u) {
            return COM::Error::InvalidArgument;
        }
        const TextureKeyDesc desc {
            .format       = CachedTextureFormat::RGBA16Float,
            .width        = extent.width,
            .height       = extent.height,
            .generateMips = generateMips,
            .pixelHash    = Hash64(reinterpret_cast<const char*>(rgba16f.data), rgba16f.size * sizeof(uint16_t)),
        };
        return AcquireImpl(validName.Value(), desc, [&](COM::IGraphicsDevice& gfx) noexcept {
            return gfx.CreateHDRTexture16F(extent, rgba16f, generateMips);
        });
    }

    bool RetainTexture(TextureID id) noexcept override {
        if (!id.IsValid()) {
            return false;
        }
        return Lock(_mutex, [&]() -> bool {
            SyncDeviceLocked();
            const auto it = _byId.find(id.raw);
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
        Lock(_mutex, [&] {
            SyncDeviceLocked();
            const auto it = _byId.find(id.raw);
            if (it == _byId.end()) {
                return;
            }
            if (it->second.refCount > 1u) {
                --it->second.refCount;
                return;
            }
            if (it->second.activeInNameMap) {
                if (const auto nameIt = _byName.find(it->second.name); nameIt != _byName.end() && nameIt->second == id.raw) {
                    _byName.erase(nameIt);
                }
            }
            toUnload = it->second.id;
            _byId.erase(it);
        });
        if (toUnload.IsValid() && _engine != nullptr) {
            if (COM::IGraphicsDevice* gfx = _engine->Graphics(); gfx != nullptr) {
                gfx->UnloadTexture(toUnload);
            }
        }
    }

    auto Find(COM::StringView name) const noexcept -> COM::Result<TextureID> override {
        const auto validName = ValidateName(name);
        if (!validName.HasValue()) {
            return validName.Error();
        }
        const std::string key(validName.Value());
        return Lock(_mutex, [&]() -> COM::Result<TextureID> {
            if (_engine == nullptr || _engine->DeviceGeneration() != _deviceGeneration) {
                return COM::Error::AssetNotCached;
            }
            const auto it = _byName.find(key);
            if (it == _byName.end()) {
                return COM::Error::AssetNotCached;
            }
            return TextureID {it->second};
        });
    }

    void SyncDevice() noexcept override {
        Lock(_mutex, [&] { SyncDeviceLocked(); });
    }

    void ClearCache() noexcept override {
        std::vector<TextureID> toUnload;
        Lock(_mutex, [&] {
            const uint64_t currentGen = _engine != nullptr ? _engine->DeviceGeneration() : _deviceGeneration;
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
        if (!toUnload.empty() && _engine != nullptr) {
            if (COM::IGraphicsDevice* gfx = _engine->Graphics(); gfx != nullptr) {
                for (const TextureID id: toUnload) {
                    gfx->UnloadTexture(id);
                }
            }
        }
    }

    auto CachedCount() const noexcept -> uint32_t override {
        return Lock(_mutex, [&]() -> uint32_t {
            if (_engine == nullptr || _engine->DeviceGeneration() != _deviceGeneration) {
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
            if (_engine == nullptr || _engine->DeviceGeneration() != _deviceGeneration) {
                return 0u;
            }
            const auto it = _byId.find(id.raw);
            return it != _byId.end() ? it->second.refCount : 0u;
        });
    }

  private:
    static void OnDeviceLostThunk(void* userdata) noexcept {
        if (userdata != nullptr) {
            static_cast<TextureCacheCOM*>(userdata)->SyncDevice();
        }
    }

    void SyncDeviceLocked() noexcept {
        if (_engine == nullptr) {
            return;
        }
        const uint64_t currentGen = _engine->DeviceGeneration();
        if (currentGen != _deviceGeneration) {
            // Old-device TextureIDs must never be unloaded on the recreated device.
            _byName.clear();
            _byId.clear();
            _deviceGeneration = currentGen;
        }
    }

    template <typename UploadFn>
    auto AcquireImpl(std::string_view name, const TextureKeyDesc& desc, UploadFn&& upload) noexcept -> COM::Result<TextureID> {
        if (_engine == nullptr) {
            return COM::Error::SubsystemFailure;
        }
        COM::IGraphicsDevice* gfx = _engine->Graphics();
        if (gfx == nullptr) {
            return COM::Error::SubsystemFailure;
        }

        const std::string key(name);
        uint64_t          uploadGen = 0;
        TextureID         hit {};
        Lock(_mutex, [&] {
            SyncDeviceLocked();
            uploadGen = _deviceGeneration;
            if (const auto nameIt = _byName.find(key); nameIt != _byName.end()) {
                if (const auto idIt = _byId.find(nameIt->second); idIt != _byId.end() && idIt->second.desc == desc) {
                    ++idIt->second.refCount;
                    hit = idIt->second.id;
                }
            }
        });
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

        TextureID redundant {};
        TextureID result = fresh;
        bool      staleDevice = false;
        Lock(_mutex, [&] {
            if (_engine->DeviceGeneration() != uploadGen) {
                SyncDeviceLocked();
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
                nameIt->second = fresh.raw;
            } else {
                _byName.emplace(key, fresh.raw);
            }
            _byId.insert_or_assign(
                fresh.raw,
                CachedEntry {
                    .id              = fresh,
                    .name            = key,
                    .desc            = desc,
                    .refCount        = 1u,
                    .activeInNameMap = true,
                }
            );
        });

        if (staleDevice) {
            return COM::Error::SubsystemFailure;
        }
        if (redundant.IsValid()) {
            gfx->UnloadTexture(redundant);
        }
        return result;
    }

    COM::IEngine*                              _engine = nullptr;
    uint64_t                                   _deviceLostToken = 0;
    mutable ZHLN::Mutex                        _mutex;
    uint64_t                                   _deviceGeneration = 0;
    std::unordered_map<std::string, uint64_t>  _byName;
    std::unordered_map<uint64_t, CachedEntry>  _byId;
};

} // namespace

auto CreateTextureCache(COM::IEngine& engine) noexcept -> COM::Ref<COM::ITextureCache> {
    auto* instance = new (std::nothrow) TextureCacheCOM(engine);
    if (instance == nullptr) {
        return {};
    }
    return COM::Ref<COM::ITextureCache>::Adopt(static_cast<COM::ITextureCache*>(instance));
}

auto EnsureTextureCache(COM::IEngine& engine) noexcept -> COM::Ref<COM::ITextureCache> {
    COM::IServiceRegistry* services = engine.Services();
    if (services == nullptr) {
        return {};
    }
    if (auto existing = services->Query<COM::ITextureCache>()) {
        return existing;
    }
    auto created = CreateTextureCache(engine);
    if (!created) {
        return {};
    }
    if (const auto reg = services->Register<COM::ITextureCache>(created.Get()); !reg.HasValue()) {
        return {};
    }
    return created;
}

} // namespace ZHLN::Assets
