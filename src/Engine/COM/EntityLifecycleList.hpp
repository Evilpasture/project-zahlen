// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Engine/World.hpp>
#include <Zahlen/COM/IEntityLifecycle.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ZHLN::COM {

struct EntityCleanupEntry {
    uint64_t              token;
    EntityCleanupCallback callback;
    void*                 userdata;
};

struct EntityLifecycleState {
    std::vector<EntityCleanupEntry> entries;
    uint64_t                        nextToken = 1;
};

inline auto AddEntityCleanupCallback(
    ZHLN::World&                           world,
    std::shared_ptr<EntityLifecycleState>& statePtr,
    EntityCleanupCallback                  callback,
    void*                                  userdata
) noexcept -> Result<uint64_t> {
    if (callback == nullptr) return Error::NullArgument;
    if (!statePtr) {
        statePtr                                 = std::make_shared<EntityLifecycleState>();
        std::weak_ptr<EntityLifecycleState> weak = statePtr;
        world.AddEntityCleanupListener([weak](std::span<const Entity> pendingDestroy, bool clearAll) {
            if (auto state = weak.lock()) {
                const Span<const Entity> wireSpan = clearAll
                    ? Span<const Entity> {}
                    : Span<const Entity>(pendingDestroy.data(), pendingDestroy.size());
                const auto snapshot = state->entries;
                for (const auto& entry: snapshot) {
                    const auto live = std::ranges::find(state->entries, entry.token, &EntityCleanupEntry::token);
                    if (live != state->entries.end()) {
                        // Copy before invoking: callbacks may add/remove
                        // entries and reallocate the live vector.
                        const auto call = *live;
                        call.callback(call.userdata, wireSpan, clearAll);
                    }
                }
            }
        });
    }
    auto& state = *statePtr;
    if (state.nextToken == 0) return Error::InvalidArgument;
    const uint64_t token = state.nextToken++;
    state.entries.push_back({token, callback, userdata});
    return token;
}

inline void RemoveEntityCleanupCallback(std::shared_ptr<EntityLifecycleState>& statePtr, uint64_t token) noexcept {
    if (token == 0 || !statePtr) return;
    std::erase_if(statePtr->entries, [token](const auto& entry) { return entry.token == token; });
}

} // namespace ZHLN::COM
