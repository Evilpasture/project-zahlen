// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// A base URL, a disk cache, and the two verbs an asset loader needs:
//
//   Fetch(path)  -- a local file path for the asset via AsyncAssetFetcher::FetchSync.
//   Load(path)   -- the asset's bytes, same transfer; the fetcher writes the cache.
//
// The base URL is configuration, not code. It arrives in a Config that the
// caller fills from wherever it keeps settings (a file, the command line, an
// environment variable). Nothing in this directory names a host.
//
// Blocking: Fetch and Load perform the transfer on the calling thread. A caller
// on the frame thread that must not stall should use RequestAsset/Poll instead.
//
// Transfers and cache layout are not reimplemented here: they are
// ZHLN::HTTP::Fetch (extensions/net/HTTP) and ZHLN::Remote::DiskCache
// (extensions/net/RemoteAsset). A cache file is the complete, validated bytes
// of one URL, named by ZHLN::Remote::ResolveURL. All fetch paths share the
// configured origin revalidation, integrity checks, expiry and disk budget;
// no caller invalidation or cleanup is required.

#pragma once

#include <RemoteAsset/AsyncAssetFetcher.hpp>
#include <RemoteAsset/DiskCache.hpp>
#include <Zahlen/Core/Description.hpp>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ZHLN::CDN {

// The byte predicate that decides whether bytes are what they claim to be.
// Same type as the remote-asset layer; a null validator means "anything
// non-empty".
using ValidatorFn = ZHLN::Remote::ValidatorFn;

// Everything Manager needs. Build one, pass it to Manager::Create, and
// let it go: the manager keeps its own copy of the base URL.
struct Config {
    // Scheme, host and optional path prefix, e.g. "https://cdn.example.com/assets".
    // A view, so the string it points at must be alive for the call to
    // Manager::Create. A trailing '/' is accepted and dropped.
    std::string_view baseURL = {};

    // Dedicated cache directory. Empty means <engine cache dir>/cdn.
    // All top-level regular files in this directory are managed cache entries.
    std::filesystem::path cacheDir = {};

    // Budget for one transfer, in seconds. 0 means no limit.
    uint32_t timeoutSeconds = 30;

    // Automatic freshness/retention, shared by Fetch, Load and RequestAsset.
    // Defaults: origin check every request in dev, every 5 min otherwise;
    // 7 days since body download, 1 GiB, read-side sweeps every 5 minutes.
    ZHLN::Remote::CachePolicy cachePolicy {};
};

// What the CDN layer itself can refuse, and what the fetch layer reports back
// through it: a missing asset, an HTTP status, a body the validator rejected,
// or a transfer that never reached an HTTP answer arrive as these four, so one
// vocabulary covers both "the network is down" and "the file is not there" and
// a caller switches on a single enum.
//
// Each annotated description is a std::format template, the way Wire's
// Error messages are. The failure site formats it with the runtime context
// it has (the URL, the status) through ZHLN::Reflect::FormatEnumMessage, so the
// wording lives in one place and the log line carries the specifics.
enum class Error : uint8_t {
    InvalidConfig  ZHLN_ANNOTATION(ZHLN::Description<"CDN base URL '{}' is not an absolute http or https URL with a host."> {}) = 1,
    InvalidPath    ZHLN_ANNOTATION(ZHLN::Description<"asset path '{}' is empty, escapes the base URL, or has a character a URL should not carry."> {}),
    NotFound       ZHLN_ANNOTATION(ZHLN::Description<"the CDN has no asset at '{}' (HTTP 404)."> {}),
    HTTPStatus     ZHLN_ANNOTATION(ZHLN::Description<"the CDN answered HTTP {} for '{}'."> {}),
    Rejected       ZHLN_ANNOTATION(ZHLN::Description<"'{}' arrived as {} byte(s) that the validator refused."> {}),
    CacheWrite     ZHLN_ANNOTATION(ZHLN::Description<"'{}' was downloaded, but could not be written to '{}'."> {}),
    TransferFailed ZHLN_ANNOTATION(ZHLN::Description<"the transfer to '{}' failed before an HTTP answer."> {}),
};

class Manager {
  public:
    // Validates the URL and opens the cache, pruning old entries. Fails with
    // Error::InvalidConfig when baseURL is not an absolute http or https URL.
    [[nodiscard]] static auto Create(const Config& config) -> std::expected<Manager, Error>;

    // The base URL, without a trailing '/'. Lives as long as the manager.
    [[nodiscard]] auto GetURL() const noexcept -> std::string_view {
        return m_baseURL;
    }

    // The full URL of @p relativePath under the base, e.g.
    // GetURL("models/helmet.glb") -> "https://host/assets/models/helmet.glb".
    // Fails with Error::InvalidPath under the same rules Fetch and Load apply.
    [[nodiscard]] auto GetURL(std::string_view relativePath) const -> std::expected<std::string, Error>;

    // A path to a valid copy of the asset on disk: the cache file if one is
    // there, fresh, checksum-valid and passes @p validator. Revalidates with
    // the origin when due, downloading changed bodies before returning a path.
    // Blocks when needed. Returns CacheWrite if persistence fails, including
    // an over-budget asset or a server no-store response.
    // The path is cache-owned, not a permanent asset: later cache operations
    // may evict it. Use Load for owned bytes, or copy it for durable storage.
    [[nodiscard]] auto Fetch(std::string_view relativePath, ValidatorFn validator = nullptr) -> std::expected<std::filesystem::path, Error>;

    // Owned bytes from a fresh, valid cache entry, or after an origin check.
    // Downloads are cached when allowed and possible; no-store or an unwritable/
    // full cache does not fail the download. Blocks when a transfer is needed.
    [[nodiscard]] auto Load(std::string_view relativePath, ValidatorFn validator = nullptr) -> std::expected<std::vector<uint8_t>, Error>;

    [[nodiscard]] auto Cache() const noexcept -> const ZHLN::Remote::DiskCache& {
        return m_cache;
    }

    auto RequestAsset(std::string_view relativePath, ValidatorFn validator = nullptr) -> std::optional<ZHLN::Remote::FetchID>;

    auto Poll(ZHLN::Remote::FetchID handle) -> std::optional<std::expected<ZHLN::Remote::FetchPayload, Error>>;

    void Cancel(ZHLN::Remote::FetchID handle);

  private:
    Manager(std::string baseURL, ZHLN::Remote::DiskCache cache, std::unique_ptr<ZHLN::Remote::AsyncAssetFetcher> fetcher);

    std::string                                      m_baseURL;
    ZHLN::Remote::DiskCache                          m_cache;
    std::unique_ptr<ZHLN::Remote::AsyncAssetFetcher> m_fetcher;
};

} // namespace ZHLN::CDN
