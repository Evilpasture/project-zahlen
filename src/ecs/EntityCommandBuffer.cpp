// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <ecs/EntityCommandBuffer.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace ZHLN::ECS {

void EntityCommandBuffer::Playback() {
    constexpr size_t                    kStackTempLimit = 64;
    std::array<Entity, kStackTempLimit> stackTemps {};
    std::vector<Entity>                 heapTemps;
    Entity*                             tempToReal = nullptr;

    const size_t tempCount = _tempIndexCounter;
    if (tempCount <= kStackTempLimit) {
        std::fill_n(stackTemps.begin(), tempCount, Entity {});
        tempToReal = stackTemps.data();
    } else {
        heapTemps.resize(tempCount, Entity {});
        tempToReal = heapTemps.data();
    }

    for (auto& cmd: _commands) {
        Entity target = cmd.entity;

        if (target.generation == kTempGeneration && target.index < tempCount) {
            target = tempToReal[target.index];
        }

        switch (cmd.type) {
            case CommandType::Create: {
                if (cmd.entity.index < tempCount) {
                    tempToReal[cmd.entity.index] = _registry->Create();
                }
                break;
            }
            case CommandType::Destroy: {
                if (_destroy != nullptr) {
                    _destroy(*_registry, target);
                } else {
                    _registry->Destroy(target);
                }
                break;
            }
            case CommandType::AddComponent: {
                if (cmd.applyFn != nullptr && cmd.componentData != nullptr) {
                    cmd.applyFn(*_registry, target, cmd.componentData);
                }
                if (cmd.destructor != nullptr && cmd.componentData != nullptr) {
                    cmd.destructor(cmd.componentData);
                }
                cmd.componentData = nullptr;
                break;
            }
            case CommandType::RemoveComponent: {
                if (cmd.applyFn != nullptr) {
                    cmd.applyFn(*_registry, target, nullptr);
                }
                break;
            }
            case CommandType::AddComponentRaw: {
                const RawCommand&      raw  = _rawCommands[cmd.rawIndex];
                const std::string_view name {_rawNames.data() + raw.nameOffset, raw.nameLength};
                if (void* dst = _registry->AttachRaw(target, name, raw.size, raw.alignment, raw.layoutHash); dst != nullptr) {
                    std::memcpy(dst, _rawBytes.data() + raw.payloadOffset, raw.size);
                }
                break;
            }
            case CommandType::RemoveComponentRaw: {
                const RawCommand&      raw  = _rawCommands[cmd.rawIndex];
                const std::string_view name {_rawNames.data() + raw.nameOffset, raw.nameLength};
                (void)_registry->DetachRaw(target, name);
                break;
            }
        }
    }
    Reset();
}

auto EntityCommandBuffer::AddComponentRaw(
    Entity e, std::string_view typeName, uint32_t size, uint32_t alignment, uint64_t layoutHash, const void* payload
) -> bool {
    if (typeName.empty() || size == 0 || alignment == 0 || (alignment & (alignment - 1)) != 0 || layoutHash == 0 || payload == nullptr) {
        return false;
    }
    const size_t nameOffset    = _rawNames.size();
    const size_t payloadOffset = _rawBytes.size();
    _rawNames.append(typeName.data(), typeName.size());
    _rawBytes.resize(payloadOffset + size);
    std::memcpy(_rawBytes.data() + payloadOffset, payload, size);
    const uint32_t idx = static_cast<uint32_t>(_rawCommands.size());
    _rawCommands.push_back(RawCommand {
        .nameOffset    = nameOffset,
        .nameLength    = static_cast<uint32_t>(typeName.size()),
        .payloadOffset = payloadOffset,
        .size          = size,
        .alignment     = alignment,
        .layoutHash    = layoutHash,
    });
    _commands.push_back({CommandType::AddComponentRaw, e, nullptr, nullptr, nullptr, idx});
    return true;
}

void EntityCommandBuffer::RemoveComponentRaw(Entity e, std::string_view typeName) {
    if (typeName.empty()) {
        return;
    }
    const size_t nameOffset = _rawNames.size();
    _rawNames.append(typeName.data(), typeName.size());
    const uint32_t idx = static_cast<uint32_t>(_rawCommands.size());
    _rawCommands.push_back(RawCommand {
        .nameOffset = nameOffset,
        .nameLength = static_cast<uint32_t>(typeName.size()),
    });
    _commands.push_back({CommandType::RemoveComponentRaw, e, nullptr, nullptr, nullptr, idx});
}

void EntityCommandBuffer::Reset() noexcept {
    for (auto& cmd: _commands) {
        if (cmd.type == CommandType::AddComponent && cmd.componentData != nullptr) {
            if (cmd.destructor != nullptr) {
                cmd.destructor(cmd.componentData);
            }
            cmd.componentData = nullptr;
        }
    }
    _commands.clear();
    _rawCommands.clear();
    _rawNames.clear();
    _rawBytes.clear();
    // Every payload lived in the arena, so the storage the destructors just ran
    // against is reclaimed in one store. Playback() nulls each payload it
    // consumed, which is why a Reset after one cannot destroy anything twice.
    _arena.Reset();
    _tempIndexCounter = 0;
}

} // namespace ZHLN::ECS
