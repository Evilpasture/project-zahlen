// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <RemoteAsset/DiskCache.hpp>
#include <RemoteAsset/FetchSlotTable.hpp>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <expected>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

namespace ZHLN::Remote {

enum class FetchStatus : uint8_t {
    Idle,
    Pending,
    Succeeded,
    Failed
};

using FetchResult = FetchPayload;

class AsyncAssetFetcher {
  public:
    explicit AsyncAssetFetcher(DiskCache cache, uint32_t timeoutSeconds = 60);
    ~AsyncAssetFetcher();

    AsyncAssetFetcher(const AsyncAssetFetcher&)            = delete;
    auto operator=(const AsyncAssetFetcher&) -> AsyncAssetFetcher& = delete;

    // Fresh cache hits complete synchronously. Due entries are revalidated on
    // the worker using persisted origin validators; forceRefresh bypasses both
    // local hits and conditional headers and requests a complete body.
    auto Request(std::string_view uri, ValidatorFn validator = Validators::AnyNonEmpty, bool forceRefresh = false)
        -> FetchID;

    // The same cache validation/revalidation path, on the calling thread.
    auto FetchSync(std::string_view uri, ValidatorFn validator = Validators::AnyNonEmpty)
        -> std::expected<FetchPayload, FetchError>;

    auto PollResult(FetchID handle) -> std::optional<std::expected<FetchPayload, FetchError>>;

    void Cancel(FetchID handle);

    void Poll() noexcept {}

    [[nodiscard]] auto Status(FetchID handle) const -> FetchStatus;

    [[nodiscard]] auto Take(FetchID handle) -> std::optional<FetchResult>;

    [[nodiscard]] auto Cache() const noexcept -> const DiskCache& {
        return m_cache;
    }

  private:
    static constexpr std::size_t kMaxWorkers = 4;

    void WorkerLoop() noexcept;
    void ExecuteJob(FetchJob* job) noexcept;

    DiskCache                m_cache;
    uint32_t                 m_timeoutSeconds;
    FetchSlotTable           m_slotTable;
    std::mutex               m_queueMutex;
    std::condition_variable  m_queueCv;
    std::deque<FetchJob*>    m_queue;
    std::vector<std::thread> m_workers;
    std::size_t              m_activeWorkers = 0;
    bool                     m_stopping = false;
};

} // namespace ZHLN::Remote
