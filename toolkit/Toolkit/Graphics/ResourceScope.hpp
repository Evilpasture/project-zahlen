// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// =============================================================================
// Toolkit/Graphics/ResourceScope.hpp
// =============================================================================
//
// Move-only RAII scope for caller-owned GPU resources created across the COM
// boundary (MeshBuffers, MaterialID, TextureID).
//
// When bound to a COM::IEngine, the scope records engine.DeviceGeneration() at
// binding time. Release() destroys tracked resources in reverse registration
// order only if the engine is still on that same device generation; after a
// device reset/recreation, stale handles belong to a dead device, so Release()
// drops the vectors without issuing cross-generation DestroyBuffer /
// UnregisterMaterial / UnloadTexture calls.
//
// When bound directly to a COM::IGraphicsDevice (for example inside an importer
// Upload() helper operating against a probe without an IEngine reference),
// Release() destroys tracked handles through that borrowed device unconditionally
// unless Commit() disarms the scope first.
//
// Header-only, no host filesystem dependency, usable from plugins/, extensions/,
// tools, samples, and tests.
// =============================================================================

#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Toolkit/Graphics/MeshUpload.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace ZHLN {

class ResourceScope {
  public:
    ResourceScope() noexcept = default;

    explicit ResourceScope(IEngine& engine) noexcept
        : _engine(&engine),
          _deviceGeneration(engine.DeviceGeneration()) {
    }

    explicit ResourceScope(IGraphicsDevice& graphics, uint64_t deviceGeneration = 0) noexcept
        : _graphics(&graphics),
          _deviceGeneration(deviceGeneration) {
    }

    ~ResourceScope() noexcept {
        Release();
    }

    ResourceScope(const ResourceScope&)                    = delete;
    auto operator=(const ResourceScope&) -> ResourceScope& = delete;

    ResourceScope(ResourceScope&& other) noexcept
        : _engine(std::move(other._engine)),
          _graphics(std::exchange(other._graphics, nullptr)),
          _deviceGeneration(std::exchange(other._deviceGeneration, 0)),
          _meshes(std::move(other._meshes)),
          _materials(std::move(other._materials)),
          _textures(std::move(other._textures)) {
    }

    auto operator=(ResourceScope&& other) noexcept -> ResourceScope& {
        if (this == &other) {
            return *this;
        }
        Release();
        _engine           = std::move(other._engine);
        _graphics         = std::exchange(other._graphics, nullptr);
        _deviceGeneration = std::exchange(other._deviceGeneration, 0);
        _meshes           = std::move(other._meshes);
        _materials        = std::move(other._materials);
        _textures         = std::move(other._textures);
        return *this;
    }

    // Track caller-owned resources for release when this scope ends. Empty /
    // invalid handles are ignored so callers can forward upload results directly.
    auto Track(const MeshBuffers& buffers) -> const MeshBuffers& {
        if (buffers != MeshBuffers {}) {
            _meshes.push_back(buffers);
        }
        return buffers;
    }

    auto Track(MaterialID material) -> MaterialID {
        if (material.IsValid()) {
            _materials.push_back(material);
        }
        return material;
    }

    auto Track(TextureID texture) -> TextureID {
        if (texture.IsValid()) {
            _textures.push_back(texture);
        }
        return texture;
    }

    // Release all tracked resources if the originating graphics device generation
    // is still live, then clear the tracked lists (keeping the scope bound to
    // the same engine/device unless Reset() is called).
    void Release() noexcept {
        IGraphicsDevice* gfx = nullptr;
        if (_engine.Get() != nullptr) {
            if (_engine->DeviceGeneration() == _deviceGeneration) {
                gfx = _engine->Graphics();
            }
        } else {
            gfx = _graphics;
        }

        if (gfx != nullptr) {
            for (auto it = _meshes.rbegin(); it != _meshes.rend(); ++it) {
                MeshUpload::Destroy(*gfx, *it);
            }
            for (auto it = _materials.rbegin(); it != _materials.rend(); ++it) {
                gfx->UnregisterMaterial(*it);
            }
            for (auto it = _textures.rbegin(); it != _textures.rend(); ++it) {
                gfx->UnloadTexture(*it);
            }
        }

        _meshes.clear();
        _materials.clear();
        _textures.clear();
    }

    // Disarm release: the caller has transferred ownership elsewhere (for example
    // after committing a multi-step upload into a cache).
    void Commit() noexcept {
        _meshes.clear();
        _materials.clear();
        _textures.clear();
    }

    // If bound to an IEngine whose graphics device has been recreated since
    // this scope was bound, drops the dead-generation handles without issuing
    // cross-generation DestroyBuffer / UnregisterMaterial / UnloadTexture calls,
    // advances the tracked device generation, and returns true.
    auto SyncGeneration() noexcept -> bool {
        if (_engine.Get() == nullptr) {
            return false;
        }
        const uint64_t current = _engine->DeviceGeneration();
        if (current == _deviceGeneration) {
            return false;
        }
        _meshes.clear();
        _materials.clear();
        _textures.clear();
        _deviceGeneration = current;
        return true;
    }

    // Release any currently tracked resources and rebind to a live engine /
    // device generation (typically called after observing a device reset).
    void Reset(IEngine& engine) noexcept {
        Release();
        _engine           = COM::Ref<IEngine>(&engine);
        _graphics         = nullptr;
        _deviceGeneration = engine.DeviceGeneration();
    }

    // Rebinds to a borrowed IGraphicsDevice without engine generation tracking.
    // Do not call on an engine-bound scope when recovering from a device reset;
    // prefer SyncGeneration() or Reset(IEngine&) so device generation checks stay armed.
    void Reset(IGraphicsDevice& graphics, uint64_t deviceGeneration = 0) noexcept {
        Release();
        _engine           = {};
        _graphics         = &graphics;
        _deviceGeneration = deviceGeneration;
    }

    void Reset() noexcept {
        Release();
        _engine           = {};
        _graphics         = nullptr;
        _deviceGeneration = 0;
    }

    [[nodiscard]] auto DeviceGeneration() const noexcept -> uint64_t {
        return _deviceGeneration;
    }

    [[nodiscard]] auto MatchesDevice() const noexcept -> bool {
        if (_engine.Get() != nullptr) {
            return _engine->DeviceGeneration() == _deviceGeneration;
        }
        return _graphics != nullptr;
    }

    [[nodiscard]] auto Empty() const noexcept -> bool {
        return _meshes.empty() && _materials.empty() && _textures.empty();
    }

    [[nodiscard]] auto MeshCount() const noexcept -> size_t {
        return _meshes.size();
    }

    [[nodiscard]] auto MaterialCount() const noexcept -> size_t {
        return _materials.size();
    }

    [[nodiscard]] auto TextureCount() const noexcept -> size_t {
        return _textures.size();
    }

  private:
    COM::Ref<IEngine>   _engine {};
    IGraphicsDevice*    _graphics         = nullptr;
    uint64_t                 _deviceGeneration = 0;
    std::vector<MeshBuffers> _meshes;
    std::vector<MaterialID>  _materials;
    std::vector<TextureID>   _textures;
};

} // namespace ZHLN
