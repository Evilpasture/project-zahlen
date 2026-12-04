// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "render/DrawCommands.hpp"

#include <Zahlen/Core/RadixSort.hpp>
#include <span>

namespace ZHLN::Renderer {

class DrawQueueManager {
  public:
    DrawQueueManager()                                       = default;
    ~DrawQueueManager()                                      = default;
    DrawQueueManager(const DrawQueueManager&)                = default;
    auto operator=(const DrawQueueManager&) -> DrawQueueManager& = default;
    DrawQueueManager(DrawQueueManager&&) noexcept            = default;
    auto operator=(DrawQueueManager&&) noexcept -> DrawQueueManager& = default;

    [[nodiscard]] auto Draws() noexcept -> ZHLN::Array<DrawCommand>& { return _queues.drawQueue; }
    [[nodiscard]] auto Draws() const noexcept -> std::span<const DrawCommand> { return _queues.drawQueue; }

    [[nodiscard]] auto CsgDraws() noexcept -> ZHLN::Array<CSGDrawCommand>& { return _queues.csgDrawQueue; }
    [[nodiscard]] auto CsgDraws() const noexcept -> std::span<const CSGDrawCommand> { return _queues.csgDrawQueue; }

    [[nodiscard]] auto ParticleEmitters() noexcept -> ZHLN::Array<ParticleEmitterCommand>& { return _queues.particleEmittersQueue; }
    [[nodiscard]] auto ParticleEmitters() const noexcept -> std::span<const ParticleEmitterCommand> { return _queues.particleEmittersQueue; }

    [[nodiscard]] auto MeshParticleEmitters() noexcept -> ZHLN::Array<MeshParticleEmitterCommand>& { return _queues.meshParticleQueue; }
    [[nodiscard]] auto MeshParticleEmitters() const noexcept -> std::span<const MeshParticleEmitterCommand> { return _queues.meshParticleQueue; }

    [[nodiscard]] auto Decals() noexcept -> ZHLN::Array<DecalDrawCommand>& { return _queues.decalQueue; }
    [[nodiscard]] auto Decals() const noexcept -> std::span<const DecalDrawCommand> { return _queues.decalQueue; }

    void Sort();

    void Clear() noexcept {
        _queues.drawQueue.clear();
        _queues.csgDrawQueue.clear();
        _queues.particleEmittersQueue.clear();
        _queues.meshParticleQueue.clear();
        _queues.decalQueue.clear();
    }

    [[nodiscard]] bool Empty() const noexcept {
        return _queues.drawQueue.empty() && _queues.csgDrawQueue.empty() && _queues.particleEmittersQueue.empty() && _queues.meshParticleQueue.empty() &&
               _queues.decalQueue.empty();
    }

  private:
    RenderQueues _queues;

    ZHLN::Array<SortItem>    _sortItems;
    ZHLN::Array<SortItem>    _sortTemp;
    ZHLN::Array<DrawCommand> _sorted;
};

}
