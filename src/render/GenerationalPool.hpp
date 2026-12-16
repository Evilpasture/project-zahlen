// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <Zahlen/Core/Array.hpp>
#include <Zahlen/Core/MemoryPool.hpp>
#include <Zahlen/Core/ResourceID.hpp>
#include <Zahlen/Render/RenderIDs.hpp>
#include <Zahlen/Log.hpp>
#include <array>
#include <atomic>
#include <cstdint>
#include <utility>
#include "render/RenderLog.hpp"


namespace ZHLN::Renderer {

// Monotonic per-pool epoch packed into the upper 16 bits of each 32-bit slot
// generation so stale BufferIDs from a destroyed GraphicsDevice never alias
// live slots on a recreated device.
inline std::atomic<uint32_t> gNextGenerationalPoolEpoch {1};

template <typename T, size_t MaxObjects, typename IDType = uint64_t>
class GenerationalPool {
  public:
    GenerationalPool() {
        _freeIndices.reserve(MaxObjects);
        for (size_t i = 0; i < MaxObjects; ++i) {
            _freeIndices.push_back(MaxObjects - 1 - i);
        }
        uint32_t epoch = gNextGenerationalPoolEpoch.fetch_add(1, std::memory_order_relaxed) & 0xFFFFu;
        if (epoch == 0) {
            epoch = gNextGenerationalPoolEpoch.fetch_add(1, std::memory_order_relaxed) & 0xFFFFu;
        }
        _epoch = epoch;
        _generations.fill((_epoch << 16) | 1u);
    }

    ~GenerationalPool() {
        for (size_t i = 0; i < MaxObjects; ++i) {
            if (_pointers[i] != nullptr) {
                _pool.Destroy(_pointers[i]);
            }
        }
    }

    GenerationalPool(const GenerationalPool&)                    = delete;
    auto operator=(const GenerationalPool&) -> GenerationalPool& = delete;

    template <typename... Args>
    IDType Create(Args&&... args) {
        if (_freeIndices.empty()) [[unlikely]] {
            kRenderLog.Error("GenerationalPool exhausted ({} live objects); Create returns a null handle.", MaxObjects);
            return IDType {};
        }
        uint32_t index = _freeIndices.back();
        _freeIndices.pop_back();

        uint32_t gen     = _generations[index];
        _pointers[index] = _pool.Create(std::forward<Args>(args)...);

        uint64_t packed = (static_cast<uint64_t>(gen) << 32) | index;
        if constexpr (IsResourceID<IDType>) {
            return IDType {packed};
        } else {
            return static_cast<IDType>(packed);
        }
    }

    template <typename Fn>
    void ForEachLive(Fn&& fn) {
        for (auto* pointer: _pointers) {
            if (pointer != nullptr) {
                fn(*pointer);
            }
        }
    }

    void Clear() noexcept {
        for (size_t index = 0; index < MaxObjects; ++index) {
            if (_pointers[index] != nullptr) {
                _pool.Destroy(_pointers[index]);
                _pointers[index] = nullptr;
                BumpSlotGeneration(index);
                _freeIndices.push_back(static_cast<uint32_t>(index));
            }
        }
    }

    void Destroy(IDType handle) {
        const uint64_t rawID = UnpackRaw(handle);
        auto index     = static_cast<uint32_t>(rawID & 0xFFFFFFFF);
        auto gen       = static_cast<uint32_t>(rawID >> 32);

        if (index >= MaxObjects || _generations[index] != gen || _pointers[index] == nullptr) {
            return;
        }

        _pool.Destroy(_pointers[index]);
        _pointers[index] = nullptr;
        BumpSlotGeneration(index);
        _freeIndices.push_back(index);
    }

    [[nodiscard]] auto Resolve(IDType handle) const noexcept -> T* {
        const uint64_t rawID = UnpackRaw(handle);
        if (rawID == 0) [[unlikely]] {
            return nullptr;
        }

        const auto index = static_cast<uint32_t>(rawID & 0xFFFFFFFF);
        const auto gen   = static_cast<uint32_t>(rawID >> 32);

        if (index >= MaxObjects) [[unlikely]] {
            return nullptr;
        }
        if (_generations[index] != gen) [[unlikely]] {
            return nullptr;
        }

        return _pointers[index];
    }

    [[nodiscard]] static constexpr auto Capacity() noexcept -> size_t {
        return MaxObjects;
    }

    [[nodiscard]] static constexpr auto SlotIndex(IDType handle) noexcept -> uint32_t {
        return static_cast<uint32_t>(UnpackRaw(handle) & 0xFFFFFFFFu);
    }

    // Relocates a live slot whose index satisfies `slotReserved` to an empty,
    // unreserved slot so device-reset restoration can reclaim exact indices.
    // Call RebuildFreeList() once after finishing the restore batch.
    template <typename Predicate>
    [[nodiscard]] auto RelocateIf(IDType handle, Predicate&& slotReserved) -> IDType {
        const uint64_t rawID = UnpackRaw(handle);
        if (rawID == 0) {
            return handle;
        }
        const auto index = static_cast<uint32_t>(rawID & 0xFFFFFFFFu);
        const auto gen   = static_cast<uint32_t>(rawID >> 32);
        if (index >= MaxObjects || _generations[index] != gen || _pointers[index] == nullptr || !slotReserved(index)) {
            return handle;
        }
        for (size_t dst = 0; dst < MaxObjects; ++dst) {
            if (_pointers[dst] == nullptr && !slotReserved(static_cast<uint32_t>(dst))) {
                _pointers[dst]   = _pointers[index];
                _pointers[index] = nullptr;
                BumpSlotGeneration(index);
                const uint64_t packed = (static_cast<uint64_t>(_generations[dst]) << 32) | static_cast<uint32_t>(dst);
                if constexpr (IsResourceID<IDType>) {
                    return IDType {packed};
                } else {
                    return static_cast<IDType>(packed);
                }
            }
        }
        kRenderLog.Error("GenerationalPool exhausted while relocating slot {} during restore.", index);
        return handle;
    }

    // Re-populates the exact slot and generation packed inside `handle` (used
    // when restoring live virtualized IDs onto a freshly created device).
    // Leaves `_freeIndices` untouched; call RebuildFreeList() after the batch.
    template <typename... Args>
    [[nodiscard]] auto RestoreAt(IDType handle, Args&&... args) -> bool {
        const uint64_t rawID = UnpackRaw(handle);
        if (rawID == 0) {
            return false;
        }
        const auto index = static_cast<uint32_t>(rawID & 0xFFFFFFFFu);
        const auto gen   = static_cast<uint32_t>(rawID >> 32);
        if (index >= MaxObjects || _pointers[index] != nullptr) {
            return false;
        }
        _generations[index] = gen;
        _pointers[index]    = _pool.Create(std::forward<Args>(args)...);
        return true;
    }

    void RebuildFreeList() {
        _freeIndices.clear();
        for (size_t i = 0; i < MaxObjects; ++i) {
            const size_t idx = MaxObjects - 1 - i;
            if (_pointers[idx] == nullptr) {
                _freeIndices.push_back(static_cast<uint32_t>(idx));
            }
        }
    }

  private:
    [[nodiscard]] static constexpr auto UnpackRaw(IDType handle) noexcept -> uint64_t {
        if constexpr (std::is_same_v<IDType, BufferID>) {
            return BufferTag::Raw(handle);
        } else if constexpr (std::is_same_v<IDType, PipelineID>) {
            return PipelineTag::Raw(handle);
        } else {
            return static_cast<uint64_t>(handle);
        }
    }

    void BumpSlotGeneration(size_t index) noexcept {
        // Once a slot restored from a prior pool epoch is freed, immediately
        // transition it to this pool's fresh epoch so it can never collide with
        // an already-retired ID from the earlier epoch.
        const uint32_t currentEpoch = _generations[index] & 0xFFFF0000u;
        const uint32_t poolEpoch    = _epoch << 16;
        if (currentEpoch != poolEpoch) {
            _generations[index] = poolEpoch | 1u;
            return;
        }
        uint32_t slot = (_generations[index] + 1u) & 0xFFFFu;
        if (slot == 0) {
            slot = 1u;
        }
        _generations[index] = poolEpoch | slot;
    }

    ObjectPool<T, MaxObjects>        _pool;
    std::array<T*, MaxObjects>       _pointers {};
    std::array<uint32_t, MaxObjects> _generations {};
    ZHLN::Array<uint32_t>            _freeIndices;
    uint32_t                         _epoch = 1;
};

}
