// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Threading/TaskSystem.hpp>
#include <Zahlen/COM/ITaskSystem.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>

namespace ZHLN::COM {

class TaskSystemAdapter final: public Implements<TaskSystemAdapter, ITaskSystem> {
  public:
    void ParallelFor(uint32_t count, uint32_t chunkSize, RangeFn fn, void* userData) const noexcept override {
        if (count == 0 || fn == nullptr) {
            return;
        }
        const uint32_t effectiveChunk = chunkSize == 0 ? 1u : chunkSize;
        TaskSystem::ParallelFor(count, effectiveChunk, [fn, userData](uint32_t start, uint32_t end, uint32_t chunkIdx) noexcept {
            fn(start, end, chunkIdx, userData);
        });
    }
};

} // namespace ZHLN::COM
