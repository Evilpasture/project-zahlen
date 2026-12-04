// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/DrawQueueManager.hpp"

namespace ZHLN::Renderer {

void DrawQueueManager::Sort() {
    auto drawCount = static_cast<uint32_t>(_queues.drawQueue.size());
    if (drawCount == 0) {
        return;
    }

    _sortItems.resize(drawCount);
    _sortTemp.resize(drawCount);
    _sorted.resize(drawCount);

    for (uint32_t i = 0; i < drawCount; ++i) {
        _sortItems[i] = {
            .key = SortKey::Pack(
                _queues.drawQueue[i].material, reinterpret_cast<const void*>(static_cast<uintptr_t>(_queues.drawQueue[i].instanceData.posAddress))
            ),
            .payload = i};
    }

    RadixSort64(_sortItems.data(), _sortTemp.data(), drawCount);

    for (uint32_t i = 0; i < drawCount; ++i) {
        _sorted[i] = _queues.drawQueue[_sortItems[i].payload];
    }

    _queues.drawQueue.swap(_sorted);
}

}
