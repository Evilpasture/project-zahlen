// Remotes: where packages can come from, and how an index is published.
//
// A remote is a directory of files. It may be a path, a file:// URL, or an
// https:// URL when zahlen was built with libcurl. There is no protocol to
// implement and no server to run: publishing a toolchain means running
// `zahlen index` over the artifacts and copying the directory somewhere.
#include "zahlen/zahlen.hpp"
#include <algorithm>
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#if defined(ZAHLEN_CLI_HAVE_CURL)
#include <curl/curl.h>
#endif

namespace ZHLN {

namespace {

std::string Join(const std::vector<std::string>& items, std::string_view separator) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i != 0)
            out += separator;
        out += items[i];
    }
    return out;
}

bool IsHttp(std::string_view url) {
    return StartsWith(url, "https://") || StartsWith(url, "http://");
}

std::string StripFileScheme(std::string_view url) {
    std::string text(url);
    if (StartsWith(text, "file://")) {
        text.erase(0, 7);
#if defined(_WIN32)
        // file:///C:/dir parses as "/C:/dir" once the scheme is gone.
        if (text.size() >= 3 && text[0] == '/' && text[2] == ':')
            text.erase(0, 1);
#endif
    }
    return text;
}

#if defined(ZAHLEN_CLI_HAVE_CURL)
size_t WriteToFile(void* data, size_t size, size_t count, void* user) {
    return std::fwrite(data, size, count, static_cast<std::FILE*>(user));
}

size_t WriteToString(void* data, size_t size, size_t count, void* user) {
    auto* text = static_cast<std::string*>(user);
    text->append(static_cast<const char*>(data), size * count);
    return size * count;
}

void EnsureCurlGlobal() {
    static const bool initialized = []() {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        return true;
    }();
    (void)initialized;
}

struct CurlHandle {
    CURL* handle = nullptr;
    CurlHandle() = default;
    [[nodiscard]] auto Init() -> std::expected<void, Fail> {
        EnsureCurlGlobal();
        handle = curl_easy_init();
        if (handle == nullptr)
            return std::unexpected(Fail {"cannot initialise libcurl"});
        return {};
    }
    ~CurlHandle() {
        curl_easy_cleanup(handle);
    }
    CurlHandle(const CurlHandle&)            = delete;
    CurlHandle& operator=(const CurlHandle&) = delete;
};

void Configure(CURL* handle, const std::string& url) {
    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(handle, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(handle, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(handle, CURLOPT_BUFFERSIZE, 131072L);
#if defined(CURL_HTTP_VERSION_2TLS)
    curl_easy_setopt(handle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
#endif
    // A package manager is not a browser: no cookies, no redirects to other
    // schemes, no proxy guessing beyond the environment's own settings.
#if LIBCURL_VERSION_NUM >= 0x075502
    // As in extensions/net/HTTP: 7.85.2 replaced the CURLPROTO_* bitmask with a
    // string, and the bitmask spelling is what an older libcurl has. Both mean the
    // same thing here, and Ubuntu's 7.81 has only the bitmask -- zahlen is built
    // against the distro's libcurl, so the string spelling cannot be assumed. The
    // name lives in the branch that uses it, so the other has nothing to warn about.
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
}

auto Check(CURLcode code, const std::string& url) -> std::expected<void, Fail> {
    if (code != CURLE_OK) {
        return std::unexpected(Fail {std::string("cannot fetch ") + url + ": " + curl_easy_strerror(code)});
    }
    return {};
}
#endif

} // namespace

std::string UrlJoin(std::string_view base, std::string_view leaf) {
    std::string text(base);
    while (!text.empty() && text.back() == '/')
        text.pop_back();
    text += '/';
    text += leaf;
    return text;
}

auto FetchToFile(std::string_view url, const fs::path& destination) -> std::expected<void, Fail> {
    const std::string target(url);
    if (!IsHttp(target)) {
        const fs::path  source = FromUtf8(StripFileScheme(target));
        std::error_code ec;
        if (!fs::is_regular_file(Native(source), ec)) {
            return std::unexpected(Fail {"remote has no file at " + ToUtf8(source)});
        }
        if (source.lexically_normal() == destination.lexically_normal())
            return {};
        if (auto dir = EnsureDirectories(destination.parent_path()); !dir)
            return std::unexpected(std::move(dir.error()));
        fs::copy_file(Native(source), Native(destination), fs::copy_options::overwrite_existing, ec);
        if (ec)
            return std::unexpected(Fail {"cannot copy " + ToUtf8(source) + ": " + ec.message()});
        return {};
    }
#if defined(ZAHLEN_CLI_HAVE_CURL)
    return OutputFile::Create(destination).and_then([&](OutputFile file) -> std::expected<void, Fail> {
        CurlHandle curl;
        return curl.Init()
            .and_then([&]() -> std::expected<void, Fail> {
                Configure(curl.handle, target);
                curl_easy_setopt(curl.handle, CURLOPT_WRITEFUNCTION, WriteToFile);
                curl_easy_setopt(curl.handle, CURLOPT_WRITEDATA, file.Handle());
                const CURLcode code = curl_easy_perform(curl.handle);
                if (code != CURLE_OK) {
                    std::error_code ignored;
                    fs::remove(Native(destination), ignored);
                    return std::unexpected(Fail {std::string("cannot fetch ") + target + ": " + curl_easy_strerror(code)});
                }
                return {};
            })
            .and_then([&file]() { return file.Flush(); });
    });
#else
    return std::unexpected(
        Fail {
            "this zahlen was built without libcurl, so it cannot fetch " + target + "\n       Use a local directory or a file:// remote, or rebuild with libcurl."
        }
    );
#endif
}

auto FetchToString(std::string_view url) -> std::expected<std::optional<std::string>, Fail> {
    const std::string target(url);
    if (!IsHttp(target)) {
        const fs::path  source = FromUtf8(StripFileScheme(target));
        std::error_code ec;
        if (!fs::is_regular_file(Native(source), ec))
            return std::optional<std::string> {};
        auto text = ReadFile(source);
        if (!text)
            return std::unexpected(std::move(text.error()));
        return std::optional<std::string>(std::move(*text));
    }
#if defined(ZAHLEN_CLI_HAVE_CURL)
    CurlHandle curl;
    auto       ready = curl.Init();
    if (!ready)
        return std::unexpected(std::move(ready.error()));
    Configure(curl.handle, target);
    std::string body;
    curl_easy_setopt(curl.handle, CURLOPT_WRITEFUNCTION, WriteToString);
    curl_easy_setopt(curl.handle, CURLOPT_WRITEDATA, &body);
    const CURLcode code = curl_easy_perform(curl.handle);
    if (code == CURLE_HTTP_RETURNED_ERROR || code == CURLE_FILE_COULDNT_READ_FILE || code == CURLE_REMOTE_FILE_NOT_FOUND) {
        return std::optional<std::string> {};
    }
    auto checked = Check(code, target);
    if (!checked)
        return std::unexpected(std::move(checked.error()));
    return std::optional<std::string>(std::move(body));
#else
    return std::unexpected(Fail {"this zahlen was built without libcurl, so it cannot fetch " + target});
#endif
}

// ---------------------------------------------------------------------------
// Remote installation
// ---------------------------------------------------------------------------
namespace {

struct RemoteSelection {
    std::string               baseUrl;
    IndexToolchain            toolchain;
    std::vector<IndexPackage> packages;
    // False for a format-1 index, which names no dependencies: the closure then
    // has to be discovered from the archives' manifests as they are fetched.
    bool indexHasDependencies = false;
};

// The package that satisfies `requirement`: by package name first, then by
// component or provided target, the same way a user's token is matched.
auto FindProvider(const IndexToolchain& toolchain, const std::string& requirement) -> const IndexPackage* {
    for (const auto& candidate: toolchain.packages) {
        if (candidate.package == requirement)
            return &candidate;
    }
    for (const auto& candidate: toolchain.packages) {
        if (PackageMatches(candidate, requirement))
            return &candidate;
    }
    return nullptr;
}

// A requirement no package in the toolchain provides is the one thing an install
// cannot work around. The message names the missing requirements, not the
// packages that wanted them, because the fix is the same for all of them.
auto MissingFailure(const std::string& toolchain, const std::vector<std::string>& missing, const std::string& origin) -> Fail {
    return Fail {
        origin + ": toolchain " + toolchain + " does not ship " + Join(missing, ", ") +
        "\n       a package in this selection requires it, so the prefix would install and then fail at find_package()"
        "\n       install the package that provides it, pick a complete toolchain, or pass --ignore-missing"
    };
}

auto SelectRemote(Store& store, const std::string& name, const InstallOptions& options, bool requireSignatures) -> std::expected<RemoteSelection, Fail> {
    auto remotes = store.Remotes();
    if (!remotes)
        return std::unexpected(std::move(remotes.error()));
    std::string baseUrl;
    if (name == "official") {
        auto url = OfficialReleaseUrl(options.release);
        if (!url)
            return std::unexpected(std::move(url.error()));
        baseUrl = *url;
        // The official shortcut never falls back to unsigned installation.
        requireSignatures = true;
        auto keys         = store.Keys();
        if (!keys)
            return std::unexpected(std::move(keys.error()));
        if (keys->empty())
            return std::unexpected(
                Fail {"trust the release publisher before installing: verify its public key fingerprint, then run "
                      "'zahlen key add <release-key.pub>'. No key is downloaded or trusted automatically."}
            );
    } else {
        if (!options.release.empty())
            return std::unexpected(Fail {"--version selects an official release; omit --from or use --from official", 2});
        const auto found = remotes->find(name);
        if (found == remotes->end())
            return std::unexpected(Fail {"no remote named '" + name + "'; use 'zahlen remote list' or 'zahlen remote add " + name + " <url>'"});
        baseUrl = found->second;
    }
    const std::string indexUrl = UrlJoin(baseUrl, "index.json");
    auto              fetched  = FetchToString(indexUrl);
    if (!fetched)
        return std::unexpected(std::move(fetched.error()));
    if (!fetched->has_value()) {
        return std::unexpected(Fail {"remote '" + name + "' has no index.json at " + indexUrl + "\n       Publish one with 'zahlen index <dir>'."});
    }

    // For a remote, the index is the signed document: it carries the hash of
    // every archive, so one signature covers the whole release.
    const std::string signatureUrl  = indexUrl + ".ed25519";
    auto              signatureText = FetchToString(signatureUrl);
    if (!signatureText)
        return std::unexpected(std::move(signatureText.error()));
    if (requireSignatures) {
        if (!signatureText->has_value()) {
            return std::unexpected(Fail {"remote '" + name + "' publishes an unsigned index (" + signatureUrl + " is missing)"});
        }
        auto signatures = ParseSignatureFile(**signatureText);
        if (!signatures)
            return std::unexpected(std::move(signatures.error()));
        std::string failure;
        bool        verified = false;
        for (const auto& signature: *signatures) {
            auto key = store.TrustedKey(signature.fingerprint);
            if (!key)
                return std::unexpected(std::move(key.error()));
            if (!key->has_value()) {
                failure += "\n       no trusted key with fingerprint " + signature.fingerprint;
                continue;
            }
            auto checked = Ed25519Verify(**key, **fetched, signature.signature);
            if (!checked)
                return std::unexpected(std::move(checked.error()));
            if (*checked) {
                log::Say("  signed     " + signature.fingerprint);
                verified = true;
                break;
            }
            failure += "\n       key " + signature.fingerprint + " does not verify the index";
        }
        if (!verified) {
            return std::unexpected(
                Fail {
                    "no trusted signature covers " + indexUrl + ":" + failure +
                    "\n       verify the publisher key fingerprint, then use zahlen key add <release-key.pub>"
                }
            );
        }
    } else if (signatureText->has_value()) {
        auto signatures = ParseSignatureFile(**signatureText);
        if (!signatures)
            return std::unexpected(std::move(signatures.error()));
        for (const auto& signature: *signatures) {
            auto key = store.TrustedKey(signature.fingerprint);
            if (!key)
                return std::unexpected(std::move(key.error()));
            if (!key->has_value())
                continue;
            auto checked = Ed25519Verify(**key, **fetched, signature.signature);
            if (!checked)
                return std::unexpected(std::move(checked.error()));
            if (*checked) {
                log::Say("  signed     " + signature.fingerprint);
                break;
            }
        }
    }

    auto index = ParseIndexJson(**fetched, indexUrl);
    if (!index)
        return std::unexpected(std::move(index.error()));
    RemoteSelection selection;
    selection.baseUrl = baseUrl;

    std::optional<IndexToolchain> chosen;
    for (const auto& toolchain: index->toolchains) {
        if (!options.toolchain.empty() && toolchain.id == options.toolchain)
            chosen = toolchain;
    }
    if (!chosen) {
        if (index->toolchains.empty()) {
            return std::unexpected(Fail {"remote '" + name + "' publishes no toolchains"});
        }
        if (options.toolchain.empty()) {
            if (index->toolchains.size() > 1) {
                return std::unexpected(
                    Fail {
                        "remote '" + name + "' publishes " + std::to_string(index->toolchains.size()) +
                        " toolchains; pick one with --toolchain <id>:\n         " +
                        Join(
                            [&] {
                                std::vector<std::string> ids;
                                for (const auto& toolchain: index->toolchains) {
                                    ids.push_back(toolchain.id + (toolchain.profile.empty() ? "" : "  (" + toolchain.profile + ")"));
                                }
                                return ids;
                            }(),
                            "\n         "
                        )
                    }
                );
            }
            chosen = index->toolchains.front();
        } else {
            return std::unexpected(Fail {"remote '" + name + "' has no toolchain '" + options.toolchain + "'"});
        }
    }
    selection.toolchain = *chosen;

    selection.indexHasDependencies = ToolchainHasDependencies(selection.toolchain);
    for (const auto& package: selection.toolchain.packages) {
        if (!options.only.empty()) {
            bool keep = false;
            for (const auto& want: options.only) {
                if (PackageMatches(package, want))
                    keep = true;
            }
            if (!keep)
                continue;
        }
        selection.packages.push_back(package);
    }
    if (selection.packages.empty()) {
        // A name that matches nothing is a mistake with a short list of right
        // answers, so print them instead of installing the whole toolchain the
        // way a token-blind parser used to.
        std::vector<std::string> published;
        for (const auto& package: selection.toolchain.packages)
            published.push_back(package.package);
        return std::unexpected(
            Fail {
                "remote '" + name + "' has nothing matching '" + Join(options.only, "', '") + "' in toolchain " + selection.toolchain.id +
                "\n       it publishes: " + Join(published, ", ") + "\n       omit the name to install the whole toolchain"
            }
        );
    }
    return selection;
}

} // namespace

// ---------------------------------------------------------------------------
// Selection and resolution
// ---------------------------------------------------------------------------
auto OfficialReleaseUrl(std::string_view tag) -> std::expected<std::string, Fail> {
    constexpr std::string_view base = "https://github.com/Evilpasture/project-zahlen/releases/";
    if (tag.empty() || tag == "latest")
        return std::string(base) + "latest/download";
    // Tags are one path segment, not URLs or relative paths.
    if (tag == "." || tag == "..")
        return std::unexpected(Fail {"invalid release tag; use a release name such as v0.x.x", 2});
    for (const char c: tag) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_'))
            return std::unexpected(Fail {"invalid release tag; only letters, digits, '.', '-' and '_' are supported", 2});
    }
    return std::string(base) + "download/" + std::string(tag);
}

bool PackageMatches(const IndexPackage& package, std::string_view want) {
    if (want.empty())
        return false;
    const std::string token = AsciiLower(std::string(want));
    if (token == AsciiLower(package.package) || token == AsciiLower(package.component))
        return true;
    if ("zahlen-" + token == AsciiLower(package.package))
        return true;
    for (const auto& provided: package.provides) {
        if (AsciiLower(provided) == token)
            return true;
        // "Zahlen::Engine" answers to "engine" as well as to its full name.
        const size_t separator = provided.find("::");
        if (separator != std::string::npos && AsciiLower(provided.substr(separator + 2)) == token)
            return true;
    }
    return false;
}

bool ToolchainHasDependencies(const IndexToolchain& toolchain) {
    for (const auto& package: toolchain.packages) {
        if (!package.dependencies.empty())
            return true;
    }
    return false;
}

auto ResolveClosure(const IndexToolchain& toolchain, const std::vector<IndexPackage>& roots) -> Resolution {
    Resolution               resolution;
    std::vector<std::string> done;
    std::vector<std::string> active;
    // Depth-first so dependencies land before their dependents, which is the
    // order a store wants to write and a reader wants to read. A repeated visit
    // is dropped (`done`); a cycle is cut (`active`) rather than refused, because
    // a package that needs itself is a packaging bug the install still survives.
    auto visit = [&](auto&& self, const IndexPackage& package) -> void {
        if (std::find(done.begin(), done.end(), package.package) != done.end())
            return;
        if (std::find(active.begin(), active.end(), package.package) != active.end())
            return;
        active.push_back(package.package);
        for (const auto& requirement: package.dependencies) {
            const IndexPackage* provider = FindProvider(toolchain, requirement);
            if (provider == nullptr) {
                if (std::find(resolution.missing.begin(), resolution.missing.end(), requirement) == resolution.missing.end())
                    resolution.missing.push_back(requirement);
                continue;
            }
            self(self, *provider);
        }
        active.pop_back();
        done.push_back(package.package);
        resolution.packages.push_back(package);
    };
    for (const auto& root: roots)
        visit(visit, root);
    return resolution;
}

namespace {

void ProgressTrampoline(void* user, const FetchProgress& p) {
    static_cast<log::Progress*>(user)->Update(p.done, p.total, p.bytesDone, p.bytesTotal);
}

auto VerifyAndCommitCached(const IndexPackage& package, const fs::path& partOrCached, const fs::path& finalCached, bool needsRename) -> std::expected<void, Fail> {
    auto digest = Sha256FileHex(partOrCached);
    if (!digest) {
        std::error_code ec;
        fs::remove(Native(partOrCached), ec);
        return std::unexpected(std::move(digest.error()));
    }
    const std::string actual = *digest;
    if (AsciiLower(package.sha256) != actual) {
        std::error_code ec;
        fs::remove(Native(partOrCached), ec);
        return std::unexpected(
            Fail {
                package.file +
                ": the downloaded archive does not match the signed "
                "index\n       expected " +
                package.sha256 + "\n       actual   " + actual
            }
        );
    }
    if (needsRename) {
        std::error_code ec;
        fs::rename(Native(partOrCached), Native(finalCached), ec);
        if (ec) {
            ec.clear();
            fs::copy_file(Native(partOrCached), Native(finalCached), fs::copy_options::overwrite_existing, ec);
            std::error_code rmEc;
            fs::remove(Native(partOrCached), rmEc);
            if (ec)
                return std::unexpected(Fail {"cannot store cached archive " + ToUtf8(finalCached) + ": " + ec.message()});
        }
    }
    return {};
}

// Fetch a batch of packages into the content-addressed cache. HTTP(S) transfers
// run concurrently over curl_multi (keep-alive + HTTP/2 multiplexing) and report
// aggregate byte progress; local and file:// remotes copy sequentially.
auto FetchBatchToCache(
    Store&                           store,
    const RemoteSelection&           selection,
    const std::vector<IndexPackage>& batch,
    size_t                           baseDone,
    size_t                           grandTotal,
    FetchProgressFn                  onProgress,
    void*                            progressCtx
) -> std::expected<void, Fail> {
    struct Pending {
        IndexPackage pkg;
        std::string  url;
        fs::path     cached;
        fs::path     part;
        std::FILE*   file     = nullptr;
        uint64_t     dlNow    = 0;
        uint64_t     dlTotal  = 0;
        bool         finished = false;
#if defined(ZAHLEN_CLI_HAVE_CURL)
        CURL*        easy     = nullptr;
#endif
    };

    std::vector<Pending> httpJobs;
    std::vector<Pending> localJobs;
    std::set<std::string> seenSha;
    for (const auto& pkg: batch) {
        if (!seenSha.insert(pkg.sha256).second)
            continue;
        const fs::path cached = store.CacheDir() / pkg.sha256;
        if (PathExists(cached))
            continue;
        Pending job;
        job.pkg    = pkg;
        job.url    = UrlJoin(selection.baseUrl, pkg.file);
        job.cached = cached;
        job.part   = store.CacheDir() / (pkg.sha256 + ".part");
        if (IsHttp(job.url))
            httpJobs.push_back(std::move(job));
        else
            localJobs.push_back(std::move(job));
    }

    size_t   done           = baseDone;
    uint64_t finishedBytes  = 0;
    uint64_t finishedTotals = 0;

    // Handle local / file:// copies first.
    for (auto& job: localJobs) {
        if (!onProgress)
            log::Say("  fetch      " + job.pkg.file);
        auto fetched = FetchToFile(job.url, job.part);
        if (!fetched) {
            std::error_code ec;
            fs::remove(Native(job.part), ec);
            return std::unexpected(std::move(fetched.error()));
        }
        std::error_code szEc;
        const uint64_t  sz = static_cast<uint64_t>(fs::file_size(Native(job.part), szEc));
        auto verified      = VerifyAndCommitCached(job.pkg, job.part, job.cached, true);
        if (!verified)
            return std::unexpected(std::move(verified.error()));
        ++done;
        if (!szEc) {
            finishedBytes  += sz;
            finishedTotals += sz;
        }
        if (onProgress)
            onProgress(progressCtx, FetchProgress {done, grandTotal, finishedBytes, finishedTotals});
    }

    if (httpJobs.empty())
        return {};

#if !defined(ZAHLEN_CLI_HAVE_CURL)
    return std::unexpected(
        Fail {
            "this zahlen was built without libcurl, so it cannot fetch " + httpJobs.front().url +
            "\n       Use a local directory or a file:// remote, or rebuild with libcurl."
        }
    );
#else
    EnsureCurlGlobal();
    CURLM* multi = curl_multi_init();
    if (!multi)
        return std::unexpected(Fail {"cannot initialise libcurl multi handle"});
    curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, 6L);
    curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, 8L);
#if defined(CURLPIPE_MULTIPLEX)
    curl_multi_setopt(multi, CURLMOPT_PIPELINING, CURLPIPE_MULTIPLEX);
#endif

    auto cleanupAll = [&]() {
        for (auto& job: httpJobs) {
            if (job.easy) {
                curl_multi_remove_handle(multi, job.easy);
                curl_easy_cleanup(job.easy);
                job.easy = nullptr;
            }
            if (job.file) {
                std::fclose(job.file);
                job.file = nullptr;
            }
            if (!job.finished) {
                std::error_code ec;
                fs::remove(Native(job.part), ec);
            }
        }
        curl_multi_cleanup(multi);
    };

    for (auto& job: httpJobs) {
        if (!onProgress)
            log::Say("  fetch      " + job.pkg.file);
#if defined(_WIN32)
        job.file = _wfopen(Native(job.part).c_str(), L"wb");
#else
        job.file = std::fopen(job.part.c_str(), "wb");
#endif
        if (!job.file) {
            cleanupAll();
            return std::unexpected(Fail {"cannot write " + ToUtf8(job.part)});
        }
        job.easy = curl_easy_init();
        if (!job.easy) {
            cleanupAll();
            return std::unexpected(Fail {"cannot initialise libcurl easy handle"});
        }
        Configure(job.easy, job.url);
        curl_easy_setopt(job.easy, CURLOPT_WRITEFUNCTION, WriteToFile);
        curl_easy_setopt(job.easy, CURLOPT_WRITEDATA, job.file);
        curl_easy_setopt(job.easy, CURLOPT_PRIVATE, &job);
        const CURLMcode mc = curl_multi_add_handle(multi, job.easy);
        if (mc != CURLM_OK) {
            cleanupAll();
            return std::unexpected(Fail {std::string("libcurl multi error: ") + curl_multi_strerror(mc)});
        }
    }

    auto emitProgress = [&]() {
        if (!onProgress)
            return;
        uint64_t bytesDone      = finishedBytes;
        uint64_t bytesTotal     = finishedTotals;
        bool     allTotalsKnown = true;
        for (auto& job: httpJobs) {
            if (job.finished || !job.easy)
                continue;
#if LIBCURL_VERSION_NUM >= 0x073700
            curl_off_t dl = 0;
            curl_off_t cl = -1;
            curl_easy_getinfo(job.easy, CURLINFO_SIZE_DOWNLOAD_T, &dl);
            curl_easy_getinfo(job.easy, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &cl);
            if (dl > 0)
                job.dlNow = static_cast<uint64_t>(dl);
            if (cl > 0)
                job.dlTotal = static_cast<uint64_t>(cl);
#else
            double dl = 0.0;
            double cl = -1.0;
            curl_easy_getinfo(job.easy, CURLINFO_SIZE_DOWNLOAD, &dl);
            curl_easy_getinfo(job.easy, CURLINFO_CONTENT_LENGTH_DOWNLOAD, &cl);
            if (dl > 0.0)
                job.dlNow = static_cast<uint64_t>(dl);
            if (cl > 0.0)
                job.dlTotal = static_cast<uint64_t>(cl);
#endif
            bytesDone += job.dlNow;
            if (job.dlTotal > 0)
                bytesTotal += job.dlTotal;
            else
                allTotalsKnown = false;
        }
        onProgress(progressCtx, FetchProgress {done, grandTotal, bytesDone, allTotalsKnown ? bytesTotal : 0});
    };

    int stillRunning = 1;
    while (stillRunning > 0) {
        const CURLMcode mc = curl_multi_perform(multi, &stillRunning);
        if (mc != CURLM_OK) {
            cleanupAll();
            return std::unexpected(Fail {std::string("cannot fetch archives: ") + curl_multi_strerror(mc)});
        }

        int      msgsLeft = 0;
        CURLMsg* msg      = nullptr;
        while ((msg = curl_multi_info_read(multi, &msgsLeft)) != nullptr) {
            if (msg->msg != CURLMSG_DONE)
                continue;
            Pending* job = nullptr;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, &job);
            const CURLcode result = msg->data.result;
            curl_multi_remove_handle(multi, msg->easy_handle);
            curl_easy_cleanup(msg->easy_handle);
            if (job) {
                job->easy = nullptr;
                if (job->file) {
                    const int flushRc = std::fflush(job->file);
                    const int closeRc = std::fclose(job->file);
                    job->file         = nullptr;
                    if (result == CURLE_OK && (flushRc != 0 || closeRc != 0)) {
                        cleanupAll();
                        return std::unexpected(Fail {"cannot finish writing " + ToUtf8(job->part)});
                    }
                }
                if (result != CURLE_OK) {
                    const std::string errUrl = job->url;
                    cleanupAll();
                    return std::unexpected(Fail {"cannot fetch " + errUrl + ": " + curl_easy_strerror(result)});
                }
                std::error_code szEc;
                const uint64_t  sz = static_cast<uint64_t>(fs::file_size(Native(job->part), szEc));
                auto verified      = VerifyAndCommitCached(job->pkg, job->part, job->cached, true);
                if (!verified) {
                    cleanupAll();
                    return std::unexpected(std::move(verified.error()));
                }
                job->finished = true;
                ++done;
                if (!szEc) {
                    finishedBytes  += sz;
                    finishedTotals += sz;
                }
                emitProgress();
            }
        }

        if (stillRunning > 0) {
#if LIBCURL_VERSION_NUM >= 0x074200
            curl_multi_poll(multi, nullptr, 0, 80, nullptr);
#else
            curl_multi_wait(multi, nullptr, 0, 80, nullptr);
#endif
            emitProgress();
        }
    }

    cleanupAll();
    return {};
#endif
}

} // namespace

auto InstallFromRemote(
    Store&                store,
    const std::string&    name,
    const InstallOptions& options,
    FetchProgressFn       onProgress,
    void*                 progressCtx
) -> std::expected<InstallReport, Fail> {
    // When invoked directly on a TTY (e.g. `zahlen install` / `zahlen sync`), show a
    // single live progress bar and keep per-file fetch/installed lines quiet.
    log::Progress                   localProgress;
    std::optional<log::ScopedQuiet> autoQuiet;
    if (onProgress == nullptr && log::IsInteractive()) {
        localProgress.Start("Installing dependencies...");
        autoQuiet.emplace(true);
        onProgress  = ProgressTrampoline;
        progressCtx = &localProgress;
    }
    auto failProgress = [&](Fail err) -> std::expected<InstallReport, Fail> {
        if (autoQuiet)
            localProgress.Finish("failed.");
        return std::unexpected(std::move(err));
    };

    auto selected = SelectRemote(store, name, options, options.requireSignatures);
    if (!selected)
        return failProgress(std::move(selected.error()));
    const RemoteSelection& selection = *selected;
    log::Say(
        "remote " + name + ": toolchain " + selection.toolchain.id + (selection.toolchain.profile.empty() ? "" : " (" + selection.toolchain.profile + ")")
    );

    auto cacheMade = EnsureDirectories(store.CacheDir());
    if (!cacheMade)
        return failProgress(std::move(cacheMade.error()));
    InstallOptions local = options;
    local.prehashed         = true;
    local.requireChecksums  = false;
    local.requireSignatures = false;
    local.only.clear();

    std::set<std::string> present;
    if (auto installed = store.Packages(selection.toolchain.id)) {
        for (const auto& package: *installed)
            present.insert(package.info.package);
    }

    Resolution               resolution;
    std::vector<std::string> missing;

    if (selection.indexHasDependencies) {
        resolution = ResolveClosure(selection.toolchain, selection.packages);
        for (const auto& requirement: resolution.missing) {
            if (present.count(requirement) != 0)
                continue;
            if (std::find(missing.begin(), missing.end(), requirement) == missing.end())
                missing.push_back(requirement);
        }
    } else {
        // Format-1 index: fetch each BFS frontier wave concurrently, then scan
        // manifests to discover the next wave of dependencies.
        std::vector<IndexPackage> scanned;
        std::vector<IndexPackage> wave = selection.packages;
        std::set<std::string>     known;
        for (const auto& package: wave)
            known.insert(package.package);
        size_t fetchedTotal = 0;
        while (!wave.empty()) {
            const size_t estTotal = fetchedTotal + wave.size();
            auto fetchedWave      = FetchBatchToCache(store, selection, wave, fetchedTotal, estTotal, onProgress, progressCtx);
            if (!fetchedWave)
                return failProgress(std::move(fetchedWave.error()));
            fetchedTotal += wave.size();
            std::vector<IndexPackage> nextWave;
            for (IndexPackage package: wave) {
                const fs::path cached = store.CacheDir() / package.sha256;
                auto opened           = Archive::Open(cached);
                if (!opened)
                    return failProgress(std::move(opened.error()));
                auto scannedArchive = opened->Scan();
                if (!scannedArchive)
                    return failProgress(std::move(scannedArchive.error()));
                package.dependencies = opened->Manifest().dependencies;
                scanned.push_back(package);
                for (const auto& requirement: package.dependencies) {
                    if (present.count(requirement) != 0 || known.count(requirement) != 0)
                        continue;
                    const IndexPackage* provider = FindProvider(selection.toolchain, requirement);
                    if (provider == nullptr) {
                        if (std::find(missing.begin(), missing.end(), requirement) == missing.end())
                            missing.push_back(requirement);
                        continue;
                    }
                    known.insert(provider->package);
                    nextWave.push_back(*provider);
                }
            }
            wave = std::move(nextWave);
        }
        IndexToolchain discovered;
        discovered.id       = selection.toolchain.id;
        discovered.version  = selection.toolchain.version;
        discovered.profile  = selection.toolchain.profile;
        discovered.packages = std::move(scanned);
        resolution          = ResolveClosure(discovered, discovered.packages);
        resolution.missing.clear();
    }

    if (!missing.empty() && !options.ignoreMissing)
        return failProgress(MissingFailure(selection.toolchain.id, missing, "remote '" + name + "'"));
    for (const auto& requirement: missing)
        log::Warn("--ignore-missing: no package provides " + requirement);

    if (options.only.empty()) {
        log::Say("  toolchain  " + std::to_string(resolution.packages.size()) + " package(s)");
    } else {
        std::vector<std::string> names;
        for (const auto& package: resolution.packages)
            names.push_back(package.package);
        log::Say(
            "  closure    " + std::to_string(resolution.packages.size()) + " of " + std::to_string(selection.toolchain.packages.size()) + ": " +
            Join(names, " ")
        );
    }

    // Collect every package that actually needs fetching and download them in parallel.
    std::vector<IndexPackage> toFetch;
    for (const auto& package: resolution.packages) {
        if (present.count(package.package) != 0 && !options.force)
            continue;
        if (!PathExists(store.CacheDir() / package.sha256))
            toFetch.push_back(package);
    }
    if (!toFetch.empty()) {
        if (onProgress)
            onProgress(progressCtx, FetchProgress {0, toFetch.size(), 0, 0});
        auto fetched = FetchBatchToCache(store, selection, toFetch, 0, toFetch.size(), onProgress, progressCtx);
        if (!fetched)
            return failProgress(std::move(fetched.error()));
    }

    InstallReport report;
    report.toolchain = selection.toolchain.id;
    for (const auto& package: resolution.packages) {
        if (present.count(package.package) != 0 && !options.force) {
            log::Say("  present    " + package.package);
            continue;
        }
        const fs::path cached = store.CacheDir() / package.sha256;
        auto installed        = store.InstallArchive(cached, local, std::move(report));
        if (!installed)
            return failProgress(std::move(installed.error()));
        report = std::move(*installed);
        present.insert(package.package);
    }
    if (autoQuiet)
        localProgress.Finish("done.");
    return report;
}

auto VerifyRemote(Store& store, const std::string& name, const InstallOptions& options) -> std::expected<size_t, Fail> {
    return SelectRemote(store, name, options, options.requireSignatures).and_then([&name](RemoteSelection selection) -> std::expected<size_t, Fail> {
        log::Say("remote " + name + ": " + std::to_string(selection.packages.size()) + " package(s) in toolchain " + selection.toolchain.id);
        for (const auto& package: selection.packages) {
            log::Say("  ok         " + package.package + " (" + package.component + ") " + package.sha256.substr(0, 16) + "...");
        }
        return selection.packages.size();
    });
}

auto BuildIndex(const fs::path& directory) -> std::expected<std::vector<IndexToolchain>, Fail> {
    std::error_code ec;
    if (!fs::is_directory(Native(directory), ec)) {
        return std::unexpected(Fail {"no such directory: " + ToUtf8(directory)});
    }
    std::vector<fs::path> archives;
    for (const auto& entry: fs::directory_iterator(Native(directory), ec)) {
        if (!entry.is_regular_file())
            continue;
        const std::string name = entry.path().filename().string();
        if (!StartsWith(name, "zahlen-"))
            continue;
        if (!EndsWith(name, ".tar.gz") && !EndsWith(name, ".tar.zst") && !EndsWith(name, ".tar")) {
            continue;
        }
        archives.push_back(entry.path());
    }
    std::sort(archives.begin(), archives.end());

    std::vector<IndexToolchain> toolchains;
    for (const auto& archivePath: archives) {
        auto opened = Archive::Open(archivePath);
        if (!opened)
            return std::unexpected(std::move(opened.error()));
        Archive& archive = *opened;
        auto     scanned = archive.Scan();
        if (!scanned)
            return std::unexpected(std::move(scanned.error()));
        const ToolchainInfo& info = archive.Toolchain();
        IndexPackage         package;
        package.package   = archive.Manifest().package;
        package.component = archive.Manifest().component;
        package.file      = archivePath.filename().string();
        auto digest       = Sha256FileHex(archivePath);
        if (!digest)
            return std::unexpected(std::move(digest.error()));
        package.sha256       = *digest;
        package.dependencies = archive.Manifest().dependencies;
        package.provides     = archive.Manifest().provides;
        auto size            = FileSizeOf(archivePath);
        if (!size)
            return std::unexpected(std::move(size.error()));
        package.size = *size;

        auto existing = std::find_if(toolchains.begin(), toolchains.end(), [&](const IndexToolchain& candidate) { return candidate.id == info.id; });
        if (existing == toolchains.end()) {
            IndexToolchain toolchain;
            toolchain.id      = info.id;
            toolchain.version = info.version;
            toolchain.profile = info.profile;
            toolchains.push_back(std::move(toolchain));
            existing = std::prev(toolchains.end());
        }
        existing->packages.push_back(std::move(package));
    }
    return toolchains;
}

} // namespace ZHLN
