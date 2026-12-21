// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/ITaskSystem.hpp
//
// Synchronous work-stealing parallel-for backed by the engine's fiber
// TaskSystem (src/Threading/TaskSystem.hpp). Exposed via QueryInterface and
// Borrow on IEngine and ILogicWorld with zero ZHLN_API exports.

#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>

#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>

namespace ZHLN {

struct ITaskSystem : COM::IObject {
    using RangeFn = void (*)(uint32_t start, uint32_t end, uint32_t chunkIdx, void* userData) noexcept;

    // Synchronous: waits on the internal Counter before returning, so stack
    // lambdas borrowed through `userData` remain valid for the entire call.
    // Nested calls from fiber workers cooperate via work-stealing.
    virtual void ParallelFor(uint32_t count, uint32_t chunkSize, RangeFn fn, void* userData) const noexcept = 0;

    template <typename Fn>
    void ParallelFor(uint32_t count, uint32_t chunkSize, Fn&& fn) const noexcept {
        if (count == 0) {
            return;
        }
        const uint32_t effectiveChunk = chunkSize == 0 ? 1u : chunkSize;
        if (count <= effectiveChunk) {
            std::forward<Fn>(fn)(uint32_t {0}, count, uint32_t {0});
            return;
        }
        auto* ptr = std::addressof(fn);
        ParallelFor(
            count,
            effectiveChunk,
            [](uint32_t start, uint32_t end, uint32_t chunkIdx, void* raw) noexcept {
                (*static_cast<std::remove_reference_t<Fn>*>(raw))(start, end, chunkIdx);
            },
            const_cast<void*>(static_cast<const void*>(ptr))
        );
    }

  protected:
    ~ITaskSystem() = default;
};

static_assert(COM::AuditInterfaceABI<ITaskSystem>(), "ITaskSystem violates the COM ABI rules.");

// Explicit sequential fallback helper for subsystems that can run both inside
// an engine (with a COM::Ref<ITaskSystem>) and standalone/headless (tasks == nullptr).
template <typename Fn>
inline void ParallelFor(const ITaskSystem* tasks, uint32_t count, uint32_t chunkSize, Fn&& fn) noexcept {
    if (count == 0) {
        return;
    }
    if (tasks != nullptr) {
        tasks->ParallelFor(count, chunkSize, std::forward<Fn>(fn));
        return;
    }
    std::forward<Fn>(fn)(uint32_t {0}, count, uint32_t {0});
}

namespace COM {

template <>
struct InterfaceContract<ZHLN::ITaskSystem> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<ZHLN::ITaskSystem>();
    }
};

} // namespace COM

} // namespace ZHLN
