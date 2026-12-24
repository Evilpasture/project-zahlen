// zahlen -- project manifest (zahlen.toml), lockfile (zahlen.lock), and CMake
// build/dist orchestration.
#include "zahlen/project.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

// toml++ v3.4.0 triggers -Wdeprecated-literal-operator under GCC 15+ -std=c++23.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 15
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-literal-operator"
#endif
#include <toml++/toml.hpp>
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 15
#pragma GCC diagnostic pop
#endif

namespace ZHLN {
namespace {

std::string TomlEscape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    for (const char c: text) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

std::string FormatTomlStringArray(const std::vector<std::string>& items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i != 0)
            out += ", ";
        out.push_back('"');
        out += TomlEscape(items[i]);
        out.push_back('"');
    }
    out.push_back(']');
    return out;
}

std::string CMakeQuote(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const char c: text) {
        if (c == '\\')
            out.push_back('/');
        else if (c == '"' || c == '$') {
            out.push_back('\\');
            out.push_back(c);
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
    return out;
}

std::string SanitizeTargetName(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char c: raw) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '_' || c == '-' || c == '.')
            out.push_back(c);
        else
            out.push_back('-');
    }
    while (!out.empty() && (out.front() == '-' || out.front() == '.'))
        out.erase(out.begin());
    return out.empty() ? std::string("app") : out;
}

std::string StripLeadingV(std::string_view text) {
    if (text.size() >= 2 && (text[0] == 'v' || text[0] == 'V') && std::isdigit(static_cast<unsigned char>(text[1])))
        text.remove_prefix(1);
    return std::string(text);
}

bool LooksLikeSemver(std::string_view text) {
    const std::string s = StripLeadingV(text);
    if (s.empty() || s.find('-') != std::string::npos)
        return false;
    int dots = 0;
    for (const char c: s) {
        if (c == '.')
            ++dots;
        else if (!std::isdigit(static_cast<unsigned char>(c)))
            return false;
    }
    return dots >= 1 && dots <= 2;
}

std::optional<std::tuple<int, int, int>> ParseSemver(std::string_view raw) {
    const std::string s = StripLeadingV(raw);
    int               parts[3] = {0, 0, 0};
    int               idx      = 0;
    size_t            pos      = 0;
    while (pos <= s.size() && idx < 3) {
        const size_t dot   = s.find('.', pos);
        const auto   token = s.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos);
        if (token.empty())
            return std::nullopt;
        int val = 0;
        for (const char c: token) {
            if (!std::isdigit(static_cast<unsigned char>(c)))
                return std::nullopt;
            val = val * 10 + (c - '0');
        }
        parts[idx++] = val;
        if (dot == std::string::npos)
            break;
        pos = dot + 1;
    }
    if (idx < 2)
        return std::nullopt;
    return std::tuple {parts[0], parts[1], parts[2]};
}

std::string StripUnderscores(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c: text) {
        if (c != '_')
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string NormalizeBuildType(std::string_view raw) {
    const std::string lower = AsciiLower(Trim(raw));
    if (lower.empty() || lower == "release")
        return "Release";
    if (lower == "debug")
        return "Debug";
    if (lower == "relwithdebinfo")
        return "RelWithDebInfo";
    if (lower == "minsizerel")
        return "MinSizeRel";
    return {};
}

bool MatchesEngineSpec(const std::string& id, const ToolchainInfo& info, std::string_view spec) {
    const std::string trimmed = Trim(spec);
    if (trimmed.empty() || trimmed == "*" || AsciiLower(trimmed) == "latest")
        return true;
    if (id == trimmed)
        return true;
    const std::string want = StripLeadingV(trimmed);
    if (!info.version.empty() && StripLeadingV(info.version) == want)
        return true;
    return false;
}

bool MatchesPackageQuery(const PackageInfo& info, std::string_view query) {
    const std::string q     = AsciiLower(Trim(query));
    const std::string pkg   = AsciiLower(info.package);
    const std::string comp  = AsciiLower(info.component);
    std::string       leaf  = pkg;
    if (StartsWith(leaf, "zahlen-"))
        leaf.erase(0, 7);
    if (q == pkg || q == leaf || q == comp)
        return true;
    if (StartsWith(q, "zahlen-") && q.substr(7) == leaf)
        return true;
    return false;
}

auto ReadStringArray(const toml::table& tbl, std::string_view key, const fs::path& path) -> std::expected<std::vector<std::string>, Fail> {
    std::vector<std::string> out;
    const auto*              node = tbl.get(key);
    if (!node)
        return out;
    const auto* arr = node->as_array();
    if (!arr)
        return std::unexpected(Fail {ToUtf8(path) + ": '" + std::string(key) + "' must be an array of strings"});
    for (const auto& elem: *arr) {
        const auto* str = elem.as_string();
        if (!str)
            return std::unexpected(Fail {ToUtf8(path) + ": '" + std::string(key) + "' entries must be strings"});
        out.push_back(str->get());
    }
    return out;
}

bool HasToolOnPath(std::string_view name) {
    const char* rawPath = std::getenv("PATH");
    if (!rawPath || !*rawPath)
        return false;
#if defined(_WIN32)
    constexpr char sep = ';';
    const std::string exe = std::string(name) + ".exe";
#else
    constexpr char sep = ':';
    const std::string exe(name);
#endif
    const std::string_view pathEnv(rawPath);
    size_t                 pos = 0;
    while (pos <= pathEnv.size()) {
        const size_t next = pathEnv.find(sep, pos);
        const auto   dir  = pathEnv.substr(pos, next == std::string_view::npos ? std::string_view::npos : next - pos);
        if (!dir.empty()) {
            std::error_code ec;
            const fs::path  cand = fs::path(dir) / exe;
            if (fs::is_regular_file(cand, ec)) {
#if !defined(_WIN32)
                if (::access(cand.c_str(), X_OK) == 0)
                    return true;
#else
                return true;
#endif
            }
        }
        if (next == std::string_view::npos)
            break;
        pos = next + 1;
    }
    return false;
}

auto RunSubprocess(const std::vector<std::string>& argv, const fs::path& cwd) -> std::expected<int, Fail> {
    if (argv.empty())
        return std::unexpected(Fail {"internal error: empty command"});
#if defined(_WIN32)
    std::wstring savedCwd;
    const DWORD  needed = GetCurrentDirectoryW(0, nullptr);
    if (needed > 0) {
        savedCwd.resize(needed);
        GetCurrentDirectoryW(needed, savedCwd.data());
    }
    if (!cwd.empty()) {
        std::error_code ec;
        fs::current_path(Native(cwd), ec);
    }
    std::vector<std::wstring> wideArgs;
    wideArgs.reserve(argv.size());
    for (const auto& a: argv)
        wideArgs.push_back(Native(FromUtf8(a)));
    std::vector<const wchar_t*> ptrs;
    ptrs.reserve(wideArgs.size() + 1);
    for (const auto& w: wideArgs)
        ptrs.push_back(w.c_str());
    ptrs.push_back(nullptr);
    const intptr_t rc = _wspawnvp(_P_WAIT, ptrs[0], ptrs.data());
    if (!savedCwd.empty())
        SetCurrentDirectoryW(savedCwd.c_str());
    if (rc < 0)
        return std::unexpected(Fail {"failed to run '" + argv[0] + "'"});
    return static_cast<int>(rc);
#else
    std::vector<char*> ptrs;
    ptrs.reserve(argv.size() + 1);
    for (const auto& a: argv)
        ptrs.push_back(const_cast<char*>(a.c_str()));
    ptrs.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0)
        return std::unexpected(Fail {"fork() failed running '" + argv[0] + "'"});
    if (pid == 0) {
        if (!cwd.empty()) {
            if (::chdir(cwd.c_str()) != 0)
                ::_exit(127);
        }
        ::execvp(ptrs[0], ptrs.data());
        ::_exit(127);
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR)
            return std::unexpected(Fail {"waitpid() failed running '" + argv[0] + "'"});
    }
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return 1;
#endif
}

bool VerboseBuild() {
    const char* env = std::getenv("ZAHLEN_VERBOSE");
    return env != nullptr && env[0] == '1' && env[1] == '\0';
}

void DumpLogToStderr(const fs::path& logPath) {
    auto text = ReadFile(logPath);
    if (text && !text->empty()) {
        std::fwrite(text->data(), 1, text->size(), stderr);
        if (text->back() != '\n')
            std::fputc('\n', stderr);
        std::fflush(stderr);
    }
}

// Run a subprocess with stdout+stderr redirected to logPath while spinning progress.
auto RunSubprocessLogged(const std::vector<std::string>& argv, const fs::path& cwd, const fs::path& logPath, log::Progress& progress)
    -> std::expected<int, Fail> {
    if (argv.empty())
        return std::unexpected(Fail {"internal error: empty command"});
    std::error_code ec;
    fs::create_directories(Native(logPath.parent_path()), ec);
#if defined(_WIN32)
    std::wstring savedCwd;
    const DWORD  needed = GetCurrentDirectoryW(0, nullptr);
    if (needed > 0) {
        savedCwd.resize(needed);
        GetCurrentDirectoryW(needed, savedCwd.data());
    }
    if (!cwd.empty())
        fs::current_path(Native(cwd), ec);

    SECURITY_ATTRIBUTES sa {};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hLog       = CreateFileW(Native(logPath).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hLog == INVALID_HANDLE_VALUE) {
        if (!savedCwd.empty())
            SetCurrentDirectoryW(savedCwd.c_str());
        return RunSubprocess(argv, cwd);
    }
    std::wstring cmdline;
    for (size_t i = 0; i < argv.size(); ++i) {
        if (i != 0)
            cmdline.push_back(L' ');
        const std::wstring w = Native(FromUtf8(argv[i]));
        const bool         q = w.empty() || w.find_first_of(L" \t\"") != std::wstring::npos;
        if (q)
            cmdline.push_back(L'"');
        for (const wchar_t ch: w) {
            if (ch == L'"')
                cmdline.push_back(L'\\');
            cmdline.push_back(ch);
        }
        if (q)
            cmdline.push_back(L'"');
    }
    STARTUPINFOW si {};
    si.cb         = sizeof(si);
    si.dwFlags    = STARTF_USESTDHANDLES;
    si.hStdOutput = hLog;
    si.hStdError  = hLog;
    si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi {};
    const BOOL ok = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE, 0, nullptr, cwd.empty() ? nullptr : Native(cwd).c_str(), &si, &pi);
    CloseHandle(hLog);
    if (!savedCwd.empty())
        SetCurrentDirectoryW(savedCwd.c_str());
    if (!ok)
        return std::unexpected(Fail {"failed to run '" + argv[0] + "'"});
    while (WaitForSingleObject(pi.hProcess, 80) == WAIT_TIMEOUT)
        progress.Tick();
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(exitCode);
#else
    std::vector<char*> ptrs;
    ptrs.reserve(argv.size() + 1);
    for (const auto& a: argv)
        ptrs.push_back(const_cast<char*>(a.c_str()));
    ptrs.push_back(nullptr);

    const int fd = ::open(logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0)
        return RunSubprocess(argv, cwd);

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fd);
        return std::unexpected(Fail {"fork() failed running '" + argv[0] + "'"});
    }
    if (pid == 0) {
        ::dup2(fd, STDOUT_FILENO);
        ::dup2(fd, STDERR_FILENO);
        ::close(fd);
        if (!cwd.empty()) {
            if (::chdir(cwd.c_str()) != 0)
                ::_exit(127);
        }
        ::execvp(ptrs[0], ptrs.data());
        ::_exit(127);
    }
    ::close(fd);

    int status = 0;
    for (;;) {
        const pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid)
            break;
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return std::unexpected(Fail {"waitpid() failed running '" + argv[0] + "'"});
        }
        progress.Tick();
        struct timespec ts {0, 80000000L}; // 80ms
        ::nanosleep(&ts, nullptr);
    }
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return 1;
#endif
}

void ProjectFetchProgress(void* user, const FetchProgress& p) {
    static_cast<log::Progress*>(user)->Update(p.done, p.total, p.bytesDone, p.bytesTotal);
}

std::string NormalizePluginLeaf(std::string_view packageName) {
    std::string leaf = AsciiLower(std::string(packageName));
    if (StartsWith(leaf, "zahlen-"))
        leaf.erase(0, 7);
    return StripUnderscores(leaf);
}

auto FindInstalledToolchain(Store& store, std::string_view engineSpec) -> std::expected<std::optional<std::string>, Fail> {
    auto ids = store.Toolchains();
    if (!ids)
        return std::unexpected(std::move(ids.error()));
    if (ids->empty())
        return std::optional<std::string> {};

    const std::string spec = Trim(engineSpec);
    for (const auto& id: *ids) {
        if (id == spec)
            return std::optional<std::string> {id};
    }

    auto active = store.Active();
    if (!active)
        return std::unexpected(std::move(active.error()));
    if (active->has_value()) {
        if (auto info = store.ReadToolchain(**active)) {
            if (MatchesEngineSpec(**active, *info, spec))
                return std::optional<std::string> {**active};
        }
    }

    std::optional<std::string>                 bestId;
    std::optional<std::tuple<int, int, int>>   bestVer;
    for (const auto& id: *ids) {
        auto info = store.ReadToolchain(id);
        if (!info || !MatchesEngineSpec(id, *info, spec))
            continue;
        const auto ver = ParseSemver(info->version);
        if (!bestId.has_value()) {
            bestId  = id;
            bestVer = ver;
        } else if (ver && (!bestVer || *ver > *bestVer)) {
            bestId  = id;
            bestVer = ver;
        } else if (ver == bestVer && id > *bestId) {
            bestId = id;
        }
    }
    return bestId;
}

auto CollectClosure(const std::vector<InstalledPackage>& installed, const std::vector<std::string>& requested)
    -> std::expected<std::vector<LockedPackage>, Fail> {
    std::map<std::string, const InstalledPackage*> byName;
    for (const auto& pkg: installed)
        byName.emplace(pkg.info.package, &pkg);

    std::set<std::string>   visited;
    std::queue<std::string> pending;
    for (const auto& req: requested) {
        const InstalledPackage* found = nullptr;
        for (const auto& pkg: installed) {
            if (MatchesPackageQuery(pkg.info, req)) {
                found = &pkg;
                break;
            }
        }
        if (!found)
            return std::unexpected(Fail {"package '" + req + "' is not installed in this toolchain"});
        if (visited.insert(found->info.package).second)
            pending.push(found->info.package);
    }

    std::vector<LockedPackage> out;
    while (!pending.empty()) {
        const std::string name = pending.front();
        pending.pop();
        const auto it = byName.find(name);
        if (it == byName.end())
            return std::unexpected(Fail {"missing required dependency '" + name + "'"});
        const InstalledPackage& inst = *it->second;
        LockedPackage           lp;
        lp.name         = inst.info.package;
        lp.component    = inst.info.component;
        lp.sha256       = inst.sha256;
        lp.requiresList = inst.info.dependencies;
        lp.provides     = inst.info.provides;
        std::sort(lp.requiresList.begin(), lp.requiresList.end());
        std::sort(lp.provides.begin(), lp.provides.end());
        for (const auto& dep: lp.requiresList) {
            if (visited.insert(dep).second)
                pending.push(dep);
        }
        out.push_back(std::move(lp));
    }
    std::sort(out.begin(), out.end(), [](const LockedPackage& a, const LockedPackage& b) {
        return a.name < b.name;
    });
    return out;
}

bool LockSatisfiedByStore(Store& store, const ProjectLock& lock) {
    if (lock.toolchainId.empty())
        return false;
    auto packages = store.Packages(lock.toolchainId);
    if (!packages)
        return false;
    std::set<std::string> present;
    for (const auto& p: *packages)
        present.insert(p.info.package);
    for (const auto& lp: lock.packages) {
        if (present.count(lp.name) == 0)
            return false;
    }
    return true;
}

std::vector<std::string> ManifestDepNames(const ProjectManifest& manifest) {
    std::vector<std::string> names;
    names.reserve(manifest.dependencies.size());
    for (const auto& [name, ver]: manifest.dependencies) {
        (void)ver;
        names.push_back(name);
    }
    return names;
}

auto EnsureGitignoreEntries(const fs::path& dir) -> std::expected<void, Fail> {
    const fs::path   path = dir / ".gitignore";
    std::string      content;
    std::error_code  ec;
    if (fs::is_regular_file(Native(path), ec)) {
        auto existing = ReadFile(path);
        if (!existing)
            return std::unexpected(std::move(existing.error()));
        content = std::move(*existing);
    }
    const char* entries[] = {".zahlen/", "dist/", "compile_commands.json"};
    bool        changed   = false;
    for (const char* entry: entries) {
        std::istringstream in(content);
        std::string        line;
        bool               found = false;
        while (std::getline(in, line)) {
            if (Trim(line) == entry) {
                found = true;
                break;
            }
        }
        if (!found) {
            if (!content.empty() && content.back() != '\n')
                content.push_back('\n');
            content += entry;
            content.push_back('\n');
            changed = true;
        }
    }
    if (changed)
        return WriteFile(path, content);
    return {};
}

void SyncCompileCommands(const fs::path& buildDir, const fs::path& projectRoot) {
    const fs::path  src = buildDir / "compile_commands.json";
    const fs::path  dst = projectRoot / "compile_commands.json";
    std::error_code ec;
    if (!fs::is_regular_file(Native(src), ec))
        return;
    const fs::file_status st = fs::symlink_status(Native(dst), ec);
    if (!ec && st.type() != fs::file_type::not_found && st.type() != fs::file_type::symlink)
        return; // leave any user-owned regular file alone
#if !defined(_WIN32)
    fs::remove(Native(dst), ec);
    const fs::path rel = fs::relative(src, projectRoot, ec);
    fs::create_symlink(ec ? src : rel, Native(dst), ec);
    if (ec) {
        ec.clear();
        fs::copy_file(Native(src), Native(dst), fs::copy_options::overwrite_existing, ec);
    }
#else
    fs::copy_file(Native(src), Native(dst), fs::copy_options::overwrite_existing, ec);
#endif
}

auto ResolveProjectCMakeHook(const fs::path& projectRoot, const ProjectManifest& manifest)
    -> std::expected<std::optional<fs::path>, Fail> {
    std::error_code ec;
    if (!manifest.cmakeHook.empty()) {
        const fs::path raw = FromUtf8(manifest.cmakeHook);
        const fs::path abs = (raw.is_absolute() ? raw : (projectRoot / raw)).lexically_normal();
        if (!fs::is_regular_file(Native(abs), ec))
            return std::unexpected(Fail {"cmake hook file '" + manifest.cmakeHook + "' does not exist"});
        return std::optional<fs::path> {abs};
    }
    const fs::path def = (projectRoot / std::string(ProjectCMakeHookFile)).lexically_normal();
    if (fs::is_regular_file(Native(def), ec))
        return std::optional<fs::path> {def};
    return std::optional<fs::path> {};
}

bool IsCustomToolchainArg(std::string_view arg) {
    return arg == "--toolchain" || StartsWith(arg, "--toolchain=") || StartsWith(arg, "-DCMAKE_TOOLCHAIN_FILE=") ||
           StartsWith(arg, "-DCMAKE_TOOLCHAIN_FILE:");
}

bool IsPrefixPathArg(std::string_view arg, std::string& valueOut) {
    if (StartsWith(arg, "-DCMAKE_PREFIX_PATH=")) {
        valueOut = std::string(arg.substr(20));
        return true;
    }
    if (StartsWith(arg, "-DCMAKE_PREFIX_PATH:")) {
        const size_t eq = arg.find('=');
        if (eq != std::string::npos) {
            valueOut = std::string(arg.substr(eq + 1));
            return true;
        }
    }
    return false;
}

std::string BuildConfigureStamp(const std::vector<std::string>& configureArgv, const std::optional<fs::path>& cmakeHook) {
    auto appendEscaped = [](std::string& out, std::string_view text) {
        for (const char c: text) {
            if (c == '\\' || c == '\n') {
                out.push_back('\\');
                out.push_back(c == '\n' ? 'n' : '\\');
            } else {
                out.push_back(c);
            }
        }
        out.push_back('\n');
    };
    std::string out;
    for (const auto& arg: configureArgv) {
        out += "arg=";
        appendEscaped(out, arg);
    }
    for (const char* var: {"CC", "CXX", "CMAKE_PREFIX_PATH", "CMAKE_GENERATOR", "CMAKE_TOOLCHAIN_FILE"}) {
        const char* val = std::getenv(var);
        out += "env:";
        out += var;
        out.push_back('=');
        appendEscaped(out, val ? val : "");
    }
    if (cmakeHook) {
        out += "hook=";
        appendEscaped(out, ToUtf8(*cmakeHook));
        if (auto text = ReadFile(*cmakeHook)) {
            out += "hook_sha256=";
            out += Sha256Hex(*text);
            out.push_back('\n');
        }
    } else {
        out += "hook=\n";
    }
    return out;
}

bool IsValidPluginName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 96)
        return false;
    if (name.front() == '-' || name.front() == '.' || name.back() == '-' || name.back() == '.')
        return false;
    for (const char c: name) {
        const bool lower = c >= 'a' && c <= 'z';
        const bool digit = c >= '0' && c <= '9';
        if (!lower && !digit && c != '_' && c != '-' && c != '.')
            return false;
    }
    return true;
}

std::string NormalizePluginName(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char c: raw) {
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else if (c >= 'a' && c <= 'z') {
            out.push_back(c);
        } else if (c >= '0' && c <= '9') {
            out.push_back(c);
        } else if (c == '_' || c == '-') {
            if (out.empty() || out.back() != '_')
                out.push_back('_');
        } else if (c == '.') {
            out.push_back('.');
        }
    }
    while (!out.empty() && (out.front() == '-' || out.front() == '.' || out.front() == '_'))
        out.erase(out.begin());
    while (!out.empty() && (out.back() == '-' || out.back() == '.' || out.back() == '_'))
        out.pop_back();
    if (out.empty())
        out = "plugin";
    if (out.size() > 96)
        out.resize(96);
    return out;
}

std::string ResolvedPluginName(const ProjectManifest& manifest) {
    if (!manifest.plugin.name.empty())
        return manifest.plugin.name;
    return NormalizePluginName(manifest.name);
}

auto ValidatePluginMetadata(const ProjectManifest& manifest, const fs::path& path) -> std::expected<void, Fail> {
    const std::string context = ToUtf8(path);
    if (manifest.plugin.api != 1) {
        return std::unexpected(Fail {
            context + ": unsupported [plugin].api " + std::to_string(manifest.plugin.api) + " (expected 1)"
        });
    }
    const std::string pluginName = ResolvedPluginName(manifest);
    if (!IsValidPluginName(pluginName)) {
        return std::unexpected(Fail {
            context + ": invalid [plugin].name '" + pluginName +
            "' (use lowercase ASCII letters, digits, '_', '-', or '.'; 1-96 chars; cannot start/end with '-' or '.')"
        });
    }
    const auto checkList = [&](std::string_view key, const std::vector<std::string>& deps) -> std::expected<void, Fail> {
        std::set<std::string> seen;
        for (const auto& dep: deps) {
            if (!IsValidPluginName(dep)) {
                return std::unexpected(Fail {
                    context + ": invalid plugin name '" + dep + "' in [plugin]." + std::string(key)
                });
            }
            if (dep == pluginName) {
                return std::unexpected(Fail {
                    context + ": [plugin]." + std::string(key) + " cannot reference the plugin itself ('" + dep + "')"
                });
            }
            if (!seen.insert(dep).second) {
                return std::unexpected(Fail {
                    context + ": duplicate entry '" + dep + "' in [plugin]." + std::string(key)
                });
            }
        }
        return {};
    };
    if (auto ok = checkList("requires", manifest.plugin.requiresList); !ok)
        return ok;
    if (auto ok = checkList("optional_requires", manifest.plugin.optionalRequires); !ok)
        return ok;
    for (const auto& req: manifest.plugin.requiresList) {
        for (const auto& opt: manifest.plugin.optionalRequires) {
            if (req == opt) {
                return std::unexpected(Fail {
                    context + ": [plugin] dependency '" + req + "' cannot appear in both requires and optional_requires"
                });
            }
        }
    }
    return {};
}

std::string FindInstalledBinaryName(const ProjectManifest& manifest) {
    return SanitizeTargetName(manifest.name);
}

auto FindBuiltExecutable(const fs::path& buildDir, const std::string& targetName, const std::string& buildType) -> std::optional<fs::path> {
    std::vector<fs::path> candidates = {
        buildDir / targetName,
        buildDir / (targetName + ".exe"),
        buildDir / buildType / targetName,
        buildDir / buildType / (targetName + ".exe"),
    };
    std::error_code ec;
    for (const auto& c: candidates) {
        if (fs::is_regular_file(Native(c), ec))
            return c;
    }
    return std::nullopt;
}

auto FindBuiltPlugin(const fs::path& buildDir, const std::string& stem, const std::string& buildType) -> std::optional<fs::path> {
    std::vector<fs::path> candidates = {
        buildDir / ("lib" + stem + ".so"),
        buildDir / ("lib" + stem + ".dylib"),
        buildDir / (stem + ".dll"),
        buildDir / buildType / ("lib" + stem + ".so"),
        buildDir / buildType / ("lib" + stem + ".dylib"),
        buildDir / buildType / (stem + ".dll"),
    };
    std::error_code ec;
    for (const auto& c: candidates) {
        if (fs::is_regular_file(Native(c), ec))
            return c;
    }
    return std::nullopt;
}

auto WriteIfChanged(const fs::path& path, std::string_view content) -> std::expected<bool, Fail> {
    if (PathExists(path)) {
        auto old = ReadFile(path);
        if (old && *old == content)
            return false;
    }
    if (auto wrote = WriteFile(path, std::string(content)); !wrote)
        return std::unexpected(std::move(wrote.error()));
    return true;
}

} // namespace

auto PluginLibraryStem(const ProjectManifest& manifest) -> std::string {
    return "zahlen_plugin_" + ResolvedPluginName(manifest);
}

auto RenderPluginManifest(const ProjectManifest& manifest) -> std::expected<std::string, Fail> {
    if (auto ok = ValidatePluginMetadata(manifest, fs::path(std::string(ProjectManifestFile))); !ok)
        return std::unexpected(std::move(ok.error()));
    const std::string pluginName = ResolvedPluginName(manifest);
    const std::string stem       = "zahlen_plugin_" + pluginName;
    std::string       out;
    out += "# Auto-generated by zahlen from zahlen.toml -- do not edit.\n";
    out += "[plugin]\n";
    out += "name = \"" + TomlEscape(pluginName) + "\"\n";
    out += "library = \"" + TomlEscape(stem) + "\"\n";
    out += "api = " + std::to_string(manifest.plugin.api) + "\n";
    if (!manifest.plugin.description.empty())
        out += "description = \"" + TomlEscape(manifest.plugin.description) + "\"\n";
    if (!manifest.plugin.requiresList.empty())
        out += "requires = " + FormatTomlStringArray(manifest.plugin.requiresList) + "\n";
    if (!manifest.plugin.optionalRequires.empty())
        out += "optional_requires = " + FormatTomlStringArray(manifest.plugin.optionalRequires) + "\n";
    out += "auto_load = " + std::string(manifest.plugin.autoLoad ? "true" : "false") + "\n";
    out += "hot_reload = " + std::string(manifest.plugin.hotReload ? "true" : "false") + "\n";
    return out;
}

auto FindProjectRoot(const fs::path& start) -> std::optional<fs::path> {
    std::error_code ec;
    fs::path        cur = fs::absolute(Native(start), ec);
    if (ec)
        cur = start;
    cur = cur.lexically_normal();
    if (!fs::is_directory(Native(cur), ec))
        cur = cur.parent_path();
    while (!cur.empty()) {
        if (fs::is_regular_file(Native(cur / std::string(ProjectManifestFile)), ec))
            return cur;
        const fs::path parent = cur.parent_path();
        if (parent == cur)
            break;
        cur = parent;
    }
    return std::nullopt;
}

auto ReadProjectManifest(const fs::path& path) -> std::expected<ProjectManifest, Fail> {
    auto text = ReadFile(path);
    if (!text)
        return std::unexpected(std::move(text.error()));
    auto parsed = toml::parse(*text, ToUtf8(path));
    if (!parsed) {
        std::string msg = std::string(parsed.error().description());
        return std::unexpected(Fail {ToUtf8(path) + ": line " + std::to_string(parsed.error().source().begin.line) + ": " + msg});
    }
    const toml::table& root = parsed.table();
    ProjectManifest    manifest;

    const auto* proj = root["project"].as_table();
    if (!proj)
        return std::unexpected(Fail {ToUtf8(path) + ": missing [project] table"});
    if (auto name = (*proj)["name"].value<std::string>())
        manifest.name = Trim(*name);
    if (manifest.name.empty())
        return std::unexpected(Fail {ToUtf8(path) + ": [project].name is required"});
    if (auto ver = (*proj)["version"].value<std::string>())
        manifest.version = Trim(*ver);
    if (auto eng = (*proj)["engine"].value<std::string>())
        manifest.engine = Trim(*eng);
    if (manifest.engine.empty())
        manifest.engine = "*";

    if (const auto* build = root["build"].as_table()) {
        auto sources = ReadStringArray(*build, "sources", path);
        if (!sources)
            return std::unexpected(std::move(sources.error()));
        manifest.sources = std::move(*sources);

        auto inc = ReadStringArray(*build, "include_dirs", path);
        if (!inc)
            return std::unexpected(std::move(inc.error()));
        manifest.includeDirs = std::move(*inc);

        auto assets = ReadStringArray(*build, "assets", path);
        if (!assets)
            return std::unexpected(std::move(assets.error()));
        manifest.assets = std::move(*assets);

        if (auto kind = (*build)["kind"].value<std::string>()) {
            const std::string lower = AsciiLower(Trim(*kind));
            if (lower == "app")
                manifest.kind = ProjectKind::App;
            else if (lower == "plugin")
                manifest.kind = ProjectKind::Plugin;
            else
                return std::unexpected(Fail {ToUtf8(path) + ": invalid [build].kind '" + *kind + "' (expected \"app\" or \"plugin\")"});
        }
        if (auto type = (*build)["type"].value<std::string>()) {
            const std::string norm = NormalizeBuildType(*type);
            if (norm.empty())
                return std::unexpected(Fail {ToUtf8(path) + ": invalid [build].type '" + *type + "' (Release, Debug, RelWithDebInfo, or MinSizeRel)"});
            manifest.buildType = norm;
        }
        if (auto cmakeHook = (*build)["cmake"].value<std::string>()) {
            const std::string trimmed = Trim(*cmakeHook);
            if (!trimmed.empty())
                manifest.cmakeHook = trimmed;
        }
        if (auto remote = (*build)["remote"].value<std::string>()) {
            if (!Trim(*remote).empty())
                manifest.remote = Trim(*remote);
        }
    }

    if (const auto* pluginTbl = root["plugin"].as_table()) {
        if (manifest.kind != ProjectKind::Plugin)
            return std::unexpected(Fail {ToUtf8(path) + ": [plugin] table requires [build].kind = \"plugin\""});
        for (const auto& [key, val]: *pluginTbl) {
            const std::string k(key.str());
            if (k == "name") {
                const auto* s = val.as_string();
                if (!s)
                    return std::unexpected(Fail {ToUtf8(path) + ": [plugin].name must be a string"});
                manifest.plugin.name = Trim(s->get());
            } else if (k == "description") {
                const auto* s = val.as_string();
                if (!s)
                    return std::unexpected(Fail {ToUtf8(path) + ": [plugin].description must be a string"});
                manifest.plugin.description = s->get();
            } else if (k == "api") {
                const auto* iv = val.as_integer();
                if (!iv || iv->get() < 1 || iv->get() > static_cast<int64_t>(UINT32_MAX))
                    return std::unexpected(Fail {ToUtf8(path) + ": [plugin].api must be a positive integer"});
                manifest.plugin.api = static_cast<uint32_t>(iv->get());
            } else if (k == "requires") {
                auto reqs = ReadStringArray(*pluginTbl, "requires", path);
                if (!reqs)
                    return std::unexpected(std::move(reqs.error()));
                manifest.plugin.requiresList = std::move(*reqs);
            } else if (k == "optional_requires") {
                auto optReqs = ReadStringArray(*pluginTbl, "optional_requires", path);
                if (!optReqs)
                    return std::unexpected(std::move(optReqs.error()));
                manifest.plugin.optionalRequires = std::move(*optReqs);
            } else if (k == "auto_load") {
                const auto* b = val.as_boolean();
                if (!b)
                    return std::unexpected(Fail {ToUtf8(path) + ": [plugin].auto_load must be a boolean"});
                manifest.plugin.autoLoad = b->get();
            } else if (k == "hot_reload") {
                const auto* b = val.as_boolean();
                if (!b)
                    return std::unexpected(Fail {ToUtf8(path) + ": [plugin].hot_reload must be a boolean"});
                manifest.plugin.hotReload = b->get();
            } else {
                return std::unexpected(Fail {ToUtf8(path) + ": unknown key '" + k + "' in [plugin]"});
            }
        }
    }

    if (manifest.kind == ProjectKind::Plugin) {
        if (auto ok = ValidatePluginMetadata(manifest, path); !ok)
            return std::unexpected(std::move(ok.error()));
        if (manifest.plugin.name.empty())
            manifest.plugin.name = NormalizePluginName(manifest.name);
    }

    if (const auto* deps = root["dependencies"].as_table()) {
        for (const auto& [key, val]: *deps) {
            const std::string depName(key.str());
            if (const auto* s = val.as_string()) {
                manifest.dependencies.emplace(depName, s->get());
            } else {
                return std::unexpected(Fail {ToUtf8(path) + ": dependency '" + depName + "' must be a version string (e.g. \"*\")"});
            }
        }
    }
    return manifest;
}

auto WriteProjectManifest(const fs::path& path, const ProjectManifest& manifest) -> std::expected<void, Fail> {
    std::string out;
    out += "[project]\n";
    out += "name = \"" + TomlEscape(manifest.name) + "\"\n";
    out += "version = \"" + TomlEscape(manifest.version) + "\"\n";
    out += "engine = \"" + TomlEscape(manifest.engine) + "\"\n";

    out += "\n[build]\n";
    if (manifest.kind == ProjectKind::Plugin)
        out += "kind = \"plugin\"\n";
    if (!manifest.sources.empty())
        out += "sources = " + FormatTomlStringArray(manifest.sources) + "\n";
    if (!manifest.includeDirs.empty())
        out += "include_dirs = " + FormatTomlStringArray(manifest.includeDirs) + "\n";
    if (!manifest.assets.empty())
        out += "assets = " + FormatTomlStringArray(manifest.assets) + "\n";
    if (!manifest.cmakeHook.empty())
        out += "cmake = \"" + TomlEscape(manifest.cmakeHook) + "\"\n";
    out += "type = \"" + TomlEscape(manifest.buildType) + "\"\n";
    if (!manifest.remote.empty() && manifest.remote != "official")
        out += "remote = \"" + TomlEscape(manifest.remote) + "\"\n";

    if (manifest.kind == ProjectKind::Plugin) {
        const std::string pluginName = ResolvedPluginName(manifest);
        out += "\n[plugin]\n";
        out += "name = \"" + TomlEscape(pluginName) + "\"\n";
        out += "api = " + std::to_string(manifest.plugin.api) + "\n";
        if (!manifest.plugin.description.empty())
            out += "description = \"" + TomlEscape(manifest.plugin.description) + "\"\n";
        if (!manifest.plugin.requiresList.empty())
            out += "requires = " + FormatTomlStringArray(manifest.plugin.requiresList) + "\n";
        if (!manifest.plugin.optionalRequires.empty())
            out += "optional_requires = " + FormatTomlStringArray(manifest.plugin.optionalRequires) + "\n";
        out += "auto_load = " + std::string(manifest.plugin.autoLoad ? "true" : "false") + "\n";
        out += "hot_reload = " + std::string(manifest.plugin.hotReload ? "true" : "false") + "\n";
    }

    out += "\n[dependencies]\n";
    for (const auto& [dep, ver]: manifest.dependencies) {
        out += "\"" + TomlEscape(dep) + "\" = \"" + TomlEscape(ver) + "\"\n";
    }
    return WriteFile(path, out);
}

auto ReadProjectLock(const fs::path& path) -> std::expected<ProjectLock, Fail> {
    auto text = ReadFile(path);
    if (!text)
        return std::unexpected(std::move(text.error()));
    auto parsed = toml::parse(*text, ToUtf8(path));
    if (!parsed) {
        return std::unexpected(Fail {
            ToUtf8(path) + ": line " + std::to_string(parsed.error().source().begin.line) + ": " +
            std::string(parsed.error().description())
        });
    }
    const toml::table& root = parsed.table();
    ProjectLock        lock;
    if (auto v = root["version"].value<int64_t>())
        lock.version = static_cast<int>(*v);
    if (const auto* tc = root["toolchain"].as_table()) {
        if (auto id = (*tc)["id"].value<std::string>())
            lock.toolchainId = *id;
        if (auto eng = (*tc)["engine"].value<std::string>())
            lock.engine = *eng;
        if (auto prof = (*tc)["profile"].value<std::string>())
            lock.profile = *prof;
        if (auto abi = (*tc)["abi"].value<std::string>())
            lock.abi = *abi;
        if (auto rem = (*tc)["remote"].value<std::string>())
            lock.remote = *rem;
    }
    if (lock.toolchainId.empty())
        return std::unexpected(Fail {ToUtf8(path) + ": missing [toolchain].id"});

    if (const auto* arr = root["package"].as_array()) {
        for (const auto& item: *arr) {
            const auto* tbl = item.as_table();
            if (!tbl)
                continue;
            LockedPackage lp;
            if (auto n = (*tbl)["name"].value<std::string>())
                lp.name = *n;
            if (lp.name.empty())
                return std::unexpected(Fail {ToUtf8(path) + ": [[package]] entry missing name"});
            if (auto c = (*tbl)["component"].value<std::string>())
                lp.component = *c;
            if (auto sha = (*tbl)["sha256"].value<std::string>())
                lp.sha256 = *sha;
            auto reqs = ReadStringArray(*tbl, "requires", path);
            if (!reqs)
                return std::unexpected(std::move(reqs.error()));
            lp.requiresList = std::move(*reqs);
            auto prov = ReadStringArray(*tbl, "provides", path);
            if (!prov)
                return std::unexpected(std::move(prov.error()));
            lp.provides = std::move(*prov);
            lock.packages.push_back(std::move(lp));
        }
    }
    return lock;
}

auto WriteProjectLock(const fs::path& path, const ProjectLock& lock) -> std::expected<void, Fail> {
    std::string out;
    out += "# Auto-generated by zahlen -- commit this file for reproducible builds.\n";
    out += "version = " + std::to_string(lock.version) + "\n";
    out += "\n[toolchain]\n";
    out += "id = \"" + TomlEscape(lock.toolchainId) + "\"\n";
    out += "engine = \"" + TomlEscape(lock.engine) + "\"\n";
    out += "profile = \"" + TomlEscape(lock.profile) + "\"\n";
    out += "abi = \"" + TomlEscape(lock.abi) + "\"\n";
    out += "remote = \"" + TomlEscape(lock.remote) + "\"\n";

    std::vector<LockedPackage> sorted = lock.packages;
    std::sort(sorted.begin(), sorted.end(), [](const LockedPackage& a, const LockedPackage& b) {
        return a.name < b.name;
    });
    for (const auto& pkg: sorted) {
        out += "\n[[package]]\n";
        out += "name = \"" + TomlEscape(pkg.name) + "\"\n";
        if (!pkg.component.empty())
            out += "component = \"" + TomlEscape(pkg.component) + "\"\n";
        if (!pkg.sha256.empty())
            out += "sha256 = \"" + TomlEscape(pkg.sha256) + "\"\n";
        out += "requires = " + FormatTomlStringArray(pkg.requiresList) + "\n";
        out += "provides = " + FormatTomlStringArray(pkg.provides) + "\n";
    }
    return WriteFile(path, out);
}

auto RenderProjectCMakeLists(const fs::path& projectRoot, const ProjectManifest& manifest, const ProjectLock& lock, const fs::path& prefix)
    -> std::expected<std::string, Fail> {
    const bool isPlugin = manifest.kind == ProjectKind::Plugin;
    if (isPlugin) {
        if (auto ok = ValidatePluginMetadata(manifest, projectRoot / std::string(ProjectManifestFile)); !ok)
            return std::unexpected(std::move(ok.error()));
    }
    const std::string target  = isPlugin ? PluginLibraryStem(manifest) : FindInstalledBinaryName(manifest);
    auto              hookRes = ResolveProjectCMakeHook(projectRoot, manifest);
    if (!hookRes)
        return std::unexpected(std::move(hookRes.error()));
    const std::optional<fs::path>& cmakeHook = *hookRes;

    // Resolve linkable CMake configs for declared dependencies (skip runtime-only Assets).
    std::vector<std::string> findPackages;
    std::vector<std::string> linkTargets;
    for (const auto& [depQuery, ver]: manifest.dependencies) {
        (void)ver;
        const LockedPackage* matched = nullptr;
        for (const auto& lp: lock.packages) {
            PackageInfo pi;
            pi.package   = lp.name;
            pi.component = lp.component;
            if (MatchesPackageQuery(pi, depQuery)) {
                matched = &lp;
                break;
            }
        }
        if (!matched)
            return std::unexpected(Fail {"declared dependency '" + depQuery + "' is missing from zahlen.lock; run 'zahlen sync'"});
        if (AsciiLower(matched->name) == "zahlen-assets")
            continue; // loaded at runtime by App; never baked into host binaries
        if (matched->component.empty())
            continue;
        const fs::path cfg = prefix / "lib" / "cmake" / ("Zahlen" + matched->component) / ("Zahlen" + matched->component + "Config.cmake");
        std::error_code ec;
        if (!fs::is_regular_file(Native(cfg), ec))
            continue;
        findPackages.push_back("Zahlen" + matched->component);
        std::string linkTarget;
        for (const auto& prov: matched->provides) {
            if (StartsWith(prov, "Zahlen::")) {
                linkTarget = prov;
                break;
            }
        }
        if (linkTarget.empty())
            linkTarget = "Zahlen::" + matched->component;
        linkTargets.push_back(linkTarget);
    }

    // Collect sources (explicit list or auto-discover src/*.cpp / main.cpp).
    std::vector<fs::path> sources;
    if (!manifest.sources.empty()) {
        for (const auto& rel: manifest.sources) {
            const fs::path p = fs::path(FromUtf8(rel)).is_absolute() ? FromUtf8(rel) : (projectRoot / FromUtf8(rel));
            sources.push_back(p.lexically_normal());
        }
    } else {
        std::error_code ec;
        if (fs::is_regular_file(Native(projectRoot / "main.cpp"), ec))
            sources.push_back(projectRoot / "main.cpp");
        if (fs::is_directory(Native(projectRoot / "src"), ec)) {
            for (const auto& entry: fs::recursive_directory_iterator(Native(projectRoot / "src"), ec)) {
                if (!entry.is_regular_file(ec))
                    continue;
                const std::string ext = AsciiLower(entry.path().extension().string());
                if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".c")
                    sources.push_back(entry.path());
            }
            std::sort(sources.begin(), sources.end());
        }
    }
    if (sources.empty())
        return std::unexpected(Fail {isPlugin
                                         ? "no source files found; add [build].sources in zahlen.toml or create src/plugin.cpp"
                                         : "no source files found; add [build].sources in zahlen.toml or create src/main.cpp"});

    // Collect locked plugin stems so app dist/ bundles only required runtime plugins.
    std::vector<fs::path> pluginFiles;
    std::error_code       ec;
    if (!isPlugin) {
        std::set<std::string> lockedNormalizedLeaves;
        for (const auto& lp: lock.packages)
            lockedNormalizedLeaves.insert(NormalizePluginLeaf(lp.name));

        const fs::path pluginDir = prefix / "lib" / "zahlen" / "plugins";
        if (fs::is_directory(Native(pluginDir), ec)) {
            for (const auto& entry: fs::directory_iterator(Native(pluginDir), ec)) {
                if (!entry.is_regular_file(ec) && !entry.is_symlink(ec))
                    continue;
                const std::string fname = entry.path().filename().string();
                std::string       stem;
                if (StartsWith(fname, "libzahlen_plugin_")) {
                    stem = fname.substr(17);
                    const size_t dot = stem.find('.');
                    if (dot != std::string::npos)
                        stem.resize(dot);
                } else if (StartsWith(fname, "zahlen_plugin_") && EndsWith(fname, ".manifest.toml")) {
                    stem = fname.substr(14, fname.size() - 14 - 14);
                } else if (StartsWith(fname, "zahlen_plugin_") && EndsWith(fname, ".dll")) {
                    stem = fname.substr(14, fname.size() - 14 - 4);
                } else {
                    continue;
                }
                if (lockedNormalizedLeaves.count(StripUnderscores(stem)) != 0)
                    pluginFiles.push_back(entry.path());
            }
            std::sort(pluginFiles.begin(), pluginFiles.end());
        }
    }

    std::string out;
    out += "# Auto-generated by zahlen from zahlen.toml -- do not edit.\n";
    out += "cmake_minimum_required(VERSION 3.28)\n";
    out += "project(" + target + " LANGUAGES C CXX)\n\n";
    for (const auto& pkg: findPackages)
        out += "find_package(" + pkg + " CONFIG REQUIRED)\n";
    if (isPlugin) {
        out += "\nadd_library(" + target + " SHARED\n";
    } else {
        out += "\nadd_executable(" + target + "\n";
    }
    for (const auto& s: sources)
        out += "    " + CMakeQuote(ToUtf8(s)) + "\n";
    out += ")\n";
    if (isPlugin) {
        out += "set_target_properties(" + target + " PROPERTIES\n";
        out += "    OUTPUT_NAME " + CMakeQuote(target) + "\n";
        out += "    POSITION_INDEPENDENT_CODE ON\n";
        out += "    C_VISIBILITY_PRESET hidden\n";
        out += "    CXX_VISIBILITY_PRESET hidden\n";
        out += "    VISIBILITY_INLINES_HIDDEN ON\n";
        out += ")\n";
        out += "if(MINGW OR (UNIX AND NOT APPLE))\n";
        out += "    target_link_options(" + target + " PRIVATE \"LINKER:--exclude-libs,ALL\")\n";
        out += "endif()\n";
    }
    if (!manifest.includeDirs.empty()) {
        out += "target_include_directories(" + target + " PRIVATE\n";
        for (const auto& inc: manifest.includeDirs) {
            const fs::path p = FromUtf8(inc).is_absolute() ? FromUtf8(inc) : (projectRoot / FromUtf8(inc));
            out += "    " + CMakeQuote(ToUtf8(p.lexically_normal())) + "\n";
        }
        out += ")\n";
    }
    if (!linkTargets.empty()) {
        out += "target_link_libraries(" + target + " PRIVATE\n";
        for (const auto& lt: linkTargets)
            out += "    " + lt + "\n";
        out += ")\n";
    }
    if (cmakeHook) {
        out += "\nset(ZAHLEN_TARGET " + CMakeQuote(target) + ")\n";
        out += "set(ZAHLEN_PROJECT_ROOT " + CMakeQuote(ToUtf8(projectRoot.lexically_normal())) + ")\n";
        out += "set(ZAHLEN_PREFIX " + CMakeQuote(ToUtf8(prefix.lexically_normal())) + ")\n";
        out += "include(" + CMakeQuote(ToUtf8(*cmakeHook)) + ")\n";
    }

    if (isPlugin) {
        const std::string manifestFile = target + ".manifest.toml";
        out += "\nset(_zahlen_plugin_manifest \"${CMAKE_CURRENT_SOURCE_DIR}/" + manifestFile + "\")\n";
        out += "add_custom_command(TARGET " + target + " POST_BUILD\n";
        out += "    COMMAND ${CMAKE_COMMAND} -E copy_if_different\n";
        out += "        \"${_zahlen_plugin_manifest}\"\n";
        out += "        \"$<TARGET_FILE_DIR:" + target + ">/" + manifestFile + "\"\n";
        out += "    VERBATIM\n";
        out += ")\n";
        out += "set_target_properties(" + target + " PROPERTIES\n";
        out += "    INSTALL_RPATH \"\"\n";
        out += "    BUILD_WITH_INSTALL_RPATH OFF\n";
        out += "    INSTALL_RPATH_USE_LINK_PATH FALSE\n";
        out += ")\n";
        out += "install(TARGETS " + target + " LIBRARY DESTINATION . RUNTIME DESTINATION .)\n";
        out += "install(FILES \"${_zahlen_plugin_manifest}\" DESTINATION .)\n";
    } else {
#if defined(__APPLE__)
        const char* rpath = "@executable_path/lib";
#else
        const char* rpath = "$ORIGIN/lib";
#endif
        out += "\nset_target_properties(" + target + " PROPERTIES\n";
        out += "    INSTALL_RPATH \"" + std::string(rpath) + "\"\n";
        out += "    BUILD_WITH_INSTALL_RPATH OFF\n";
        out += "    INSTALL_RPATH_USE_LINK_PATH FALSE\n";
        out += ")\n";
        out += "install(TARGETS " + target + " RUNTIME DESTINATION .)\n";
        out += "file(GLOB _zahlen_engine_libs " + CMakeQuote(ToUtf8(prefix / "lib" / "libzahlen_engine.so*")) +
               " " + CMakeQuote(ToUtf8(prefix / "lib" / "libzahlen_engine*.dylib")) + ")\n";
        out += "if(_zahlen_engine_libs)\n";
        out += "    install(FILES ${_zahlen_engine_libs} DESTINATION lib)\n";
        out += "endif()\n";
        if (!pluginFiles.empty()) {
            out += "install(FILES\n";
            for (const auto& pf: pluginFiles)
                out += "    " + CMakeQuote(ToUtf8(pf)) + "\n";
            out += "    DESTINATION lib/zahlen/plugins)\n";
        }
    }
    for (const auto& rel: manifest.assets) {
        const fs::path assetPath = FromUtf8(rel);
        const fs::path absAsset  = assetPath.is_absolute() ? assetPath : (projectRoot / assetPath);
        if (!fs::is_directory(Native(absAsset), ec))
            return std::unexpected(Fail {"asset directory '" + rel + "' does not exist"});
        const std::string destRel = assetPath.is_absolute() ? ToUtf8(assetPath.filename()) : rel;
        out += "install(DIRECTORY " + CMakeQuote(ToUtf8(absAsset.lexically_normal()) + "/") +
               " DESTINATION " + CMakeQuote(destRel) + ")\n";
    }
    return out;
}

auto ProjectInit(Store& store, const fs::path& dir, const std::string& requestedName, bool force, ProjectKind kind) -> std::expected<void, Fail> {
    std::error_code ec;
    fs::create_directories(Native(dir), ec);
    if (ec)
        return std::unexpected(Fail {"cannot create directory '" + ToUtf8(dir) + "'"});

    const fs::path manifestPath = dir / std::string(ProjectManifestFile);
    if (PathExists(manifestPath) && !force)
        return std::unexpected(Fail {ToUtf8(manifestPath) + " already exists (pass --force to overwrite)"});

    std::string rawName = requestedName;
    if (rawName.empty()) {
        const fs::path absDir = fs::absolute(Native(dir), ec);
        rawName               = ToUtf8((ec ? dir : absDir).filename());
    }
    ProjectManifest manifest;
    manifest.name = SanitizeTargetName(rawName);
    manifest.kind = kind;
    if (auto active = store.Active(); active && active->has_value()) {
        if (auto info = store.ReadToolchain(**active); info && !info->version.empty())
            manifest.engine = info->version;
    }
    if (kind == ProjectKind::Plugin) {
        manifest.plugin.name = NormalizePluginName(manifest.name);
        manifest.plugin.api  = 1;
        manifest.sources     = {"src/plugin.cpp"};
        const fs::path srcPlugin = dir / "src" / "plugin.cpp";
        if (!PathExists(srcPlugin) || force) {
            fs::create_directories(Native(dir / "src"), ec);
            const std::string className = "PluginLayer";
            auto wrote = WriteFile(
                srcPlugin,
                "#include <Zahlen/COM/IPlugin.hpp>\n"
                "#include <Zahlen/Common.h>\n"
                "#include <Zahlen/Core/COM/Chain.hpp>\n"
                "#include <Zahlen/Core/COM/Contract.hpp>\n"
                "#include <Zahlen/Core/COM/Reflect.hpp>\n"
                "#include <new>\n\n"
                "namespace {\n\n"
                "using namespace ZHLN;\n\n"
                "class " + className + " final : public COM::Implements<" + className + ", IAppLayer> {\n"
                "  public:\n"
                "    auto OnStart(IEngine*) noexcept -> COM::Result<void> override {\n"
                "        return COM::Success;\n"
                "    }\n"
                "    auto OnTick(IEngine*, float) noexcept -> COM::Result<void> override {\n"
                "        return COM::Success;\n"
                "    }\n"
                "    auto OnBeforeRender(IEngine*, float) noexcept -> COM::Result<void> override {\n"
                "        return COM::Success;\n"
                "    }\n"
                "    auto OnAfterTick(IEngine*, float) noexcept -> COM::Result<void> override {\n"
                "        return COM::Success;\n"
                "    }\n"
                "    void OnStop(IEngine*) noexcept override {}\n"
                "};\n\n"
                "} // namespace\n\n"
                "namespace ZHLN::COM {\n\n"
                "ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode*) noexcept -> Result<IAppLayer*> {\n"
                "    auto* instance = new (std::nothrow) " + className + "();\n"
                "    if (instance == nullptr) {\n"
                "        return Error::AllocationFailed;\n"
                "    }\n"
                "    return static_cast<IAppLayer*>(instance);\n"
                "}\n\n"
                "} // namespace ZHLN::COM\n\n"
                "template <>\n"
                "ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}\n");
            if (!wrote)
                return std::unexpected(std::move(wrote.error()));
        }
        manifest.dependencies["engine"] = "*";
    } else {
        if (PathExists(dir / "main.cpp")) {
            manifest.sources = {"main.cpp"};
        } else {
            manifest.sources = {"src/main.cpp"};
            const fs::path srcMain = dir / "src" / "main.cpp";
            if (!PathExists(srcMain) || force) {
                fs::create_directories(Native(dir / "src"), ec);
                auto wrote = WriteFile(srcMain,
                                       "#include <App/Zahlen.hpp>\n\n"
                                       "int main(int argc, char* argv[]) {\n"
                                       "    return ZHLN::Main(ZHLN::App(), argc, argv);\n"
                                       "}\n");
                if (!wrote)
                    return std::unexpected(std::move(wrote.error()));
            }
        }
        manifest.dependencies["application"] = "*";
    }
    if (fs::is_directory(Native(dir / "assets"), ec))
        manifest.assets = {"assets"};

    if (auto wrote = WriteProjectManifest(manifestPath, manifest); !wrote)
        return std::unexpected(std::move(wrote.error()));
    if (auto gi = EnsureGitignoreEntries(dir); !gi)
        return std::unexpected(std::move(gi.error()));
    log::Say("initialized " + manifest.name + " in " + ToUtf8(dir));
    log::Say("  wrote " + std::string(ProjectManifestFile));
    log::Say(kind == ProjectKind::Plugin ? "next: zahlen build   (or: zahlen dist)" : "next: zahlen build   (or: zahlen run)");
    return {};
}

namespace {
auto ProjectSyncImpl(Store& store, const fs::path& projectRoot, const std::string& remoteOverride, bool offline, bool announceLock)
    -> std::expected<ProjectLock, Fail> {
    const fs::path manifestPath = projectRoot / std::string(ProjectManifestFile);
    const fs::path lockPath     = projectRoot / std::string(ProjectLockFile);
    auto           manifestRes  = ReadProjectManifest(manifestPath);
    if (!manifestRes)
        return std::unexpected(std::move(manifestRes.error()));
    const ProjectManifest& manifest = *manifestRes;
    const std::string      remote   = remoteOverride.empty() ? manifest.remote : remoteOverride;

    std::vector<std::string> requested = ManifestDepNames(manifest);
    if (requested.empty())
        return std::unexpected(Fail {"zahlen.toml has no [dependencies]; add one with 'zahlen add application'"});

    auto localId = FindInstalledToolchain(store, manifest.engine);
    if (!localId)
        return std::unexpected(std::move(localId.error()));

    std::string chosenId;
    if (localId->has_value()) {
        auto installed = store.Packages(**localId);
        if (installed) {
            if (auto closure = CollectClosure(*installed, requested)) {
                chosenId = **localId;
                auto info = store.ReadToolchain(chosenId);
                if (!info)
                    return std::unexpected(std::move(info.error()));
                ProjectLock lock;
                lock.toolchainId = chosenId;
                lock.engine      = info->version;
                lock.profile     = info->profile;
                lock.abi         = info->abi;
                lock.remote      = remote;
                lock.packages    = std::move(*closure);
                if (auto wrote = WriteProjectLock(lockPath, lock); !wrote)
                    return std::unexpected(std::move(wrote.error()));
                if (announceLock)
                    log::Say("locked " + std::to_string(lock.packages.size()) + " package(s) -> " + std::string(ProjectLockFile) + " (" + lock.toolchainId + ")");
                return lock;
            }
        }
    }

    if (offline)
        return std::unexpected(Fail {"required toolchain/packages for '" + manifest.engine + "' are not installed (--offline)"});

    InstallOptions options;
    options.only              = requested;
    options.requireChecksums  = true;
    options.requireSignatures = true;
    const std::string spec    = Trim(manifest.engine);
    if (!spec.empty() && spec != "*" && AsciiLower(spec) != "latest") {
        if (LooksLikeSemver(spec)) {
            if (remote == "official")
                options.release = (spec[0] == 'v' || spec[0] == 'V') ? spec : ("v" + spec);
        } else {
            options.toolchain = spec;
            const size_t dash = spec.find('-');
            if (remote == "official" && dash != std::string::npos && LooksLikeSemver(spec.substr(0, dash)))
                options.release = "v" + StripLeadingV(spec.substr(0, dash));
        }
    }

    log::Progress progress;
    progress.Start("Installing dependencies...");
    std::expected<InstallReport, Fail> report;
    std::expected<InstallReport, Fail> finished;
    {
        log::ScopedQuiet quiet(true);
        report = InstallFromRemote(store, remote, options, ProjectFetchProgress, &progress);
        if (report) {
            // Do not disturb global ACTIVE when syncing a project environment.
            const bool hadActive = store.Active().value_or(std::nullopt).has_value();
            finished             = store.Finish(std::move(*report), false, !hadActive);
        }
    }
    if (!report) {
        progress.Finish("failed.");
        return std::unexpected(std::move(report.error()));
    }
    if (!finished) {
        progress.Finish("failed.");
        return std::unexpected(std::move(finished.error()));
    }
    progress.Finish("done.");
    chosenId = finished->toolchain;
    if (chosenId.empty())
        return std::unexpected(Fail {"remote '" + remote + "' installed no toolchain"});

    auto info = store.ReadToolchain(chosenId);
    if (!info)
        return std::unexpected(std::move(info.error()));
    auto installed = store.Packages(chosenId);
    if (!installed)
        return std::unexpected(std::move(installed.error()));
    auto closure = CollectClosure(*installed, requested);
    if (!closure)
        return std::unexpected(std::move(closure.error()));

    ProjectLock lock;
    lock.toolchainId = chosenId;
    lock.engine      = info->version;
    lock.profile     = info->profile;
    lock.abi         = info->abi;
    lock.remote      = remote;
    lock.packages    = std::move(*closure);
    if (auto wrote = WriteProjectLock(lockPath, lock); !wrote)
        return std::unexpected(std::move(wrote.error()));
    if (announceLock)
        log::Say("locked " + std::to_string(lock.packages.size()) + " package(s) -> " + std::string(ProjectLockFile) + " (" + lock.toolchainId + ")");
    return lock;
}
} // namespace

auto ProjectSync(Store& store, const fs::path& projectRoot, const std::string& remoteOverride, bool offline)
    -> std::expected<ProjectLock, Fail> {
    return ProjectSyncImpl(store, projectRoot, remoteOverride, offline, true);
}

auto ProjectAdd(Store& store, const fs::path& projectRoot, const std::vector<std::string>& packages, const std::string& remoteOverride, bool offline)
    -> std::expected<ProjectLock, Fail> {
    if (packages.empty())
        return std::unexpected(Fail {"add needs at least one package or component name", 2});
    const fs::path manifestPath = projectRoot / std::string(ProjectManifestFile);
    auto           manifestRes  = ReadProjectManifest(manifestPath);
    if (!manifestRes)
        return std::unexpected(std::move(manifestRes.error()));
    ProjectManifest manifest = *manifestRes;
    for (const auto& pkg: packages) {
        if (pkg.empty() || pkg.find_first_of("/\\:.") != std::string::npos)
            return std::unexpected(Fail {"invalid package name '" + pkg + "' (expected a component or package name)", 2});
        manifest.dependencies[AsciiLower(pkg)] = "*";
    }
    if (auto wrote = WriteProjectManifest(manifestPath, manifest); !wrote)
        return std::unexpected(std::move(wrote.error()));
    return ProjectSync(store, projectRoot, remoteOverride, offline);
}

auto ProjectRemove(Store& store, const fs::path& projectRoot, const std::vector<std::string>& packages, const std::string& remoteOverride, bool offline)
    -> std::expected<ProjectLock, Fail> {
    if (packages.empty())
        return std::unexpected(Fail {"remove needs at least one dependency name", 2});
    const fs::path manifestPath = projectRoot / std::string(ProjectManifestFile);
    auto           manifestRes  = ReadProjectManifest(manifestPath);
    if (!manifestRes)
        return std::unexpected(std::move(manifestRes.error()));
    ProjectManifest manifest = *manifestRes;
    for (const auto& raw: packages) {
        const std::string key = AsciiLower(raw);
        if (manifest.dependencies.erase(key) == 0 && manifest.dependencies.erase(raw) == 0)
            return std::unexpected(Fail {"'" + raw + "' is not in [dependencies] in zahlen.toml"});
    }
    if (auto wrote = WriteProjectManifest(manifestPath, manifest); !wrote)
        return std::unexpected(std::move(wrote.error()));
    if (manifest.dependencies.empty()) {
        std::error_code ec;
        fs::remove(Native(projectRoot / std::string(ProjectLockFile)), ec);
        return ProjectLock {};
    }
    return ProjectSync(store, projectRoot, remoteOverride, offline);
}

auto ProjectBuild(Store& store, const fs::path& projectRoot, const ProjectBuildOptions& options) -> std::expected<fs::path, Fail> {
    auto manifestRes = ReadProjectManifest(projectRoot / std::string(ProjectManifestFile));
    if (!manifestRes)
        return std::unexpected(std::move(manifestRes.error()));
    const ProjectManifest& manifest = *manifestRes;

    std::string buildType = manifest.buildType;
    if (!options.buildType.empty()) {
        buildType = NormalizeBuildType(options.buildType);
        if (buildType.empty())
            return std::unexpected(Fail {"invalid build type '" + options.buildType + "'", 2});
    }

    // Use existing lockfile if it still satisfies the store and manifest deps.
    std::optional<ProjectLock> lock;
    const fs::path             lockPath = projectRoot / std::string(ProjectLockFile);
    if (PathExists(lockPath)) {
        auto parsedLock = ReadProjectLock(lockPath);
        if (parsedLock && LockSatisfiedByStore(store, *parsedLock)) {
            bool allDeclared = true;
            for (const auto& [dep, ver]: manifest.dependencies) {
                (void)ver;
                bool found = false;
                for (const auto& lp: parsedLock->packages) {
                    PackageInfo pi;
                    pi.package   = lp.name;
                    pi.component = lp.component;
                    if (MatchesPackageQuery(pi, dep)) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    allDeclared = false;
                    break;
                }
            }
            if (allDeclared)
                lock = std::move(*parsedLock);
        }
    }
    if (!lock) {
        std::optional<StoreLock> storeLock;
        if (!options.offline) {
            auto acquired = StoreLock::Acquire(store.Root());
            if (!acquired)
                return std::unexpected(std::move(acquired.error()));
            storeLock.emplace(std::move(*acquired));
        }
        auto synced = ProjectSyncImpl(store, projectRoot, options.remoteOverride, options.offline, false);
        if (!synced)
            return std::unexpected(std::move(synced.error()));
        lock = std::move(*synced);
    }

    auto prefix = store.Prefix(lock->toolchainId);
    if (!prefix)
        return std::unexpected(std::move(prefix.error()));

    const fs::path cacheDir = projectRoot / std::string(ProjectCacheDir);
    const fs::path buildDir = cacheDir / "build" / AsciiLower(buildType);
    if (options.clean) {
        if (auto rm = RemoveTree(buildDir); !rm)
            return std::unexpected(std::move(rm.error()));
    }

    // Escape hatch: if the user wrote their own root CMakeLists.txt, configure it directly.
    fs::path                sourceDir    = projectRoot;
    bool                    cmakeChanged = false;
    std::optional<fs::path> cmakeHook;
    if (!PathExists(projectRoot / "CMakeLists.txt")) {
        auto hookRes = ResolveProjectCMakeHook(projectRoot, manifest);
        if (!hookRes)
            return std::unexpected(std::move(hookRes.error()));
        cmakeHook = *hookRes;

        const fs::path  genDir = cacheDir / "generated";
        std::error_code ec;
        fs::create_directories(Native(genDir), ec);
        if (ec)
            return std::unexpected(Fail {"cannot create " + ToUtf8(genDir)});
        if (manifest.kind == ProjectKind::Plugin) {
            auto pluginManifestText = RenderPluginManifest(manifest);
            if (!pluginManifestText)
                return std::unexpected(std::move(pluginManifestText.error()));
            const std::string stem        = PluginLibraryStem(manifest);
            const fs::path    manifestOut = genDir / (stem + ".manifest.toml");
            auto mfChanged = WriteIfChanged(manifestOut, *pluginManifestText);
            if (!mfChanged)
                return std::unexpected(std::move(mfChanged.error()));
            cmakeChanged = cmakeChanged || *mfChanged;
        }
        auto cmakeText = RenderProjectCMakeLists(projectRoot, manifest, *lock, *prefix);
        if (!cmakeText)
            return std::unexpected(std::move(cmakeText.error()));
        const fs::path genFile = genDir / "CMakeLists.txt";
        auto cmChanged = WriteIfChanged(genFile, *cmakeText);
        if (!cmChanged)
            return std::unexpected(std::move(cmChanged.error()));
        cmakeChanged = cmakeChanged || *cmChanged;
        sourceDir = genDir;
    }

    std::vector<std::string> configure = {"cmake", "-S", ToUtf8(sourceDir), "-B", ToUtf8(buildDir)};
    const bool               useNinja  = HasToolOnPath("ninja");
    if (useNinja) {
        configure.push_back("-G");
        configure.push_back("Ninja");
    }

    bool        hasCustomToolchain = false;
    std::string userPrefixPath;
    bool        hasUserPrefixPath = false;
    for (const auto& extra: options.cmakeArgs) {
        if (IsCustomToolchainArg(extra))
            hasCustomToolchain = true;
        std::string val;
        if (IsPrefixPathArg(extra, val)) {
            hasUserPrefixPath = true;
            userPrefixPath    = std::move(val);
        }
    }

    const fs::path toolchainFile = *prefix / "share" / "zahlen" / "ZahlenToolchain.cmake";
    if (!hasCustomToolchain && PathExists(toolchainFile)) {
        configure.push_back("--toolchain=" + ToUtf8(toolchainFile));
    } else if (hasUserPrefixPath) {
        const std::string merged = userPrefixPath.empty() ? ToUtf8(*prefix) : (ToUtf8(*prefix) + ";" + userPrefixPath);
        configure.push_back("-DCMAKE_PREFIX_PATH=" + merged);
    } else {
        configure.push_back("-DCMAKE_PREFIX_PATH=" + ToUtf8(*prefix));
    }
    configure.push_back("-DCMAKE_BUILD_TYPE=" + buildType);
    configure.push_back("-DCMAKE_EXPORT_COMPILE_COMMANDS=ON");
    for (const auto& extra: options.cmakeArgs) {
        std::string unused;
        if (hasCustomToolchain && hasUserPrefixPath && IsPrefixPathArg(extra, unused))
            continue;
        if (!hasCustomToolchain && !PathExists(toolchainFile) && hasUserPrefixPath && IsPrefixPathArg(extra, unused))
            continue;
        configure.push_back(extra);
    }

    // Skip redundant cmake configure passes (e.g. `zahlen dist` right after `zahlen build`)
    // when the build cache exists and neither the generated CMakeLists.txt, hook file,
    // configure arguments, nor compiler/CMake environment changed.
    const fs::path    stampPath     = buildDir / ".zahlen-configure.stamp";
    const std::string stamp         = BuildConfigureStamp(configure, cmakeHook);
    const bool        hasCache      = PathExists(buildDir / "CMakeCache.txt") && (!useNinja || PathExists(buildDir / "build.ninja"));
    bool              needConfigure = options.clean || cmakeChanged || !hasCache;
    if (!needConfigure) {
        auto oldStamp = PathExists(stampPath) ? ReadFile(stampPath) : std::expected<std::string, Fail>(std::string {});
        if (!oldStamp || *oldStamp != stamp)
            needConfigure = true;
    }
    std::vector<std::string> buildCmd = {"cmake", "--build", ToUtf8(buildDir)};
    const char*              parEnv   = std::getenv("CMAKE_BUILD_PARALLEL_LEVEL");
    if (parEnv && *parEnv) {
        buildCmd.push_back("--parallel");
        buildCmd.push_back(parEnv);
    } else {
        buildCmd.push_back("--parallel");
    }

    const bool     verbose = VerboseBuild();
    const fs::path logPath = cacheDir / "build.log";
    if (!verbose) {
        std::error_code rmEc;
        fs::remove(Native(logPath), rmEc);
    }
    log::Progress compile;
    if (!verbose)
        compile.Start("Compiling...");

    if (needConfigure) {
        auto cfgRc = verbose ? RunSubprocess(configure, projectRoot) : RunSubprocessLogged(configure, projectRoot, logPath, compile);
        if (!cfgRc) {
            if (!verbose)
                compile.Finish("failed.");
            return std::unexpected(std::move(cfgRc.error()));
        }
        if (*cfgRc != 0) {
            if (!verbose) {
                compile.Finish("failed.");
                DumpLogToStderr(logPath);
            }
            return std::unexpected(Fail {"cmake configure failed", *cfgRc});
        }
        if (auto wrote = WriteFile(stampPath, stamp); !wrote) {
            if (!verbose)
                compile.Finish("failed.");
            return std::unexpected(std::move(wrote.error()));
        }
    }

    SyncCompileCommands(buildDir, projectRoot);

    auto bldRc = verbose ? RunSubprocess(buildCmd, projectRoot) : RunSubprocessLogged(buildCmd, projectRoot, logPath, compile);
    if (!bldRc) {
        if (!verbose)
            compile.Finish("failed.");
        return std::unexpected(std::move(bldRc.error()));
    }
    if (*bldRc != 0) {
        if (!verbose) {
            compile.Finish("failed.");
            DumpLogToStderr(logPath);
        }
        return std::unexpected(Fail {"cmake build failed", *bldRc});
    }
    if (!verbose)
        compile.Finish("done.");

    if (manifest.kind == ProjectKind::Plugin) {
        const std::string stem = PluginLibraryStem(manifest);
        if (auto lib = FindBuiltPlugin(buildDir, stem, buildType))
            return *lib;
        return buildDir / stem;
    }
    const std::string target = FindInstalledBinaryName(manifest);
    if (auto exe = FindBuiltExecutable(buildDir, target, buildType))
        return *exe;
    return buildDir / target;
}

auto ProjectRun(Store& store, const fs::path& projectRoot, const ProjectBuildOptions& options, const std::vector<std::string>& appArgs)
    -> std::expected<int, Fail> {
    auto manifestRes = ReadProjectManifest(projectRoot / std::string(ProjectManifestFile));
    if (!manifestRes)
        return std::unexpected(std::move(manifestRes.error()));
    if (manifestRes->kind == ProjectKind::Plugin)
        return std::unexpected(Fail {"cannot run a plugin project directly; load the built library from a host application"});
    fs::path exe;
    if (options.noBuild) {
        const std::string buildType = options.buildType.empty() ? manifestRes->buildType : NormalizeBuildType(options.buildType);
        const fs::path    buildDir  = projectRoot / std::string(ProjectCacheDir) / "build" / AsciiLower(buildType);
        const auto        found     = FindBuiltExecutable(buildDir, FindInstalledBinaryName(*manifestRes), buildType);
        if (!found)
            return std::unexpected(Fail {"binary not built yet; run 'zahlen build' or drop --no-build"});
        exe = *found;
    } else {
        auto built = ProjectBuild(store, projectRoot, options);
        if (!built)
            return std::unexpected(std::move(built.error()));
        exe = std::move(*built);
    }
    if (!PathExists(exe))
        return std::unexpected(Fail {"built executable not found at " + ToUtf8(exe)});
    if (!log::IsQuiet()) {
        const std::string appName = ToUtf8(exe.filename());
        std::printf("Running %s\n", appName.c_str());
        std::fflush(stdout);
    }
    std::vector<std::string> argv = {ToUtf8(exe)};
    for (const auto& a: appArgs)
        argv.push_back(a);
    return RunSubprocess(argv, projectRoot);
}

auto ProjectDist(Store& store, const fs::path& projectRoot, const ProjectBuildOptions& options) -> std::expected<fs::path, Fail> {
    auto built = ProjectBuild(store, projectRoot, options);
    if (!built)
        return std::unexpected(std::move(built.error()));
    auto manifestRes = ReadProjectManifest(projectRoot / std::string(ProjectManifestFile));
    if (!manifestRes)
        return std::unexpected(std::move(manifestRes.error()));
    const std::string buildType = options.buildType.empty() ? manifestRes->buildType : NormalizeBuildType(options.buildType);
    const fs::path    buildDir  = projectRoot / std::string(ProjectCacheDir) / "build" / AsciiLower(buildType);
    const fs::path    outDir    = options.distOut.empty() ? (projectRoot / "dist")
                                                          : (FromUtf8(options.distOut).is_absolute() ? FromUtf8(options.distOut)
                                                                                                     : (projectRoot / FromUtf8(options.distOut)));
    if (auto rm = RemoveTree(outDir); !rm)
        return std::unexpected(std::move(rm.error()));
    std::vector<std::string> installCmd = {"cmake", "--install", ToUtf8(buildDir), "--prefix", ToUtf8(outDir)};
    const bool               verbose    = VerboseBuild();
    const fs::path           logPath    = projectRoot / std::string(ProjectCacheDir) / "bundle.log";
    if (!verbose) {
        std::error_code rmEc;
        fs::remove(Native(logPath), rmEc);
    }
    log::Progress bundle;
    if (!verbose)
        bundle.Start("Bundling...");
    auto rc = verbose ? RunSubprocess(installCmd, projectRoot) : RunSubprocessLogged(installCmd, projectRoot, logPath, bundle);
    if (!rc) {
        if (!verbose)
            bundle.Finish("failed.");
        return std::unexpected(std::move(rc.error()));
    }
    if (*rc != 0) {
        if (!verbose) {
            bundle.Finish("failed.");
            DumpLogToStderr(logPath);
        }
        return std::unexpected(Fail {"cmake --install failed", *rc});
    }
    if (!verbose)
        bundle.Finish("done. -> " + ToUtf8(outDir));
    else
        log::Say("bundled -> " + ToUtf8(outDir));
    return outDir;
}

auto ProjectClean(const fs::path& projectRoot) -> std::expected<void, Fail> {
    const fs::path cacheDir = projectRoot / std::string(ProjectCacheDir);
    if (!PathExists(cacheDir)) {
        log::Say("nothing to clean");
        return {};
    }
    if (auto rm = RemoveTree(cacheDir); !rm)
        return std::unexpected(std::move(rm.error()));
    log::Say("removed " + ToUtf8(cacheDir));
    return {};
}

} // namespace ZHLN
