#!/usr/bin/env bash
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Run inside the built builder image, with a writable /pkg-output bind mount
# (or locally with `scripts/test-toolchain-install.sh <out-dir> [build-dir]`).
#
# Packages every configured toolchain component emitted by CMake, drops root
# privileges to an unprivileged user, installs the dependency closure of the
# consumer fixture and shipped CLI tools with zahlen (without LD_LIBRARY_PATH),
# verifies the installed file tree and headers against the built archives and
# source include tree, checks relocation and tamper rejection, and links a
# consumer executable against the installed store.
#
# No component names, public header lists, include subdirectories, CLI tool
# names, or runtime plugin lists are hardcoded here. Everything is derived from
# `<build>/toolchain/manifests/*.json`, the packaged archives, and `include/`.
set -Eeuo pipefail
trap 'rc=$?; echo "FAIL: ${BASH_SOURCE[0]}:${LINENO} exited with status ${rc}: ${BASH_COMMAND}" >&2; exit "$rc"' ERR

out=${1:-/pkg-output}
build=${2:-build}
script_path=$(readlink -f "${BASH_SOURCE[0]}")
repo_root=$(cd "$(dirname "$script_path")/.." && pwd)

if [ "$(id -u)" -eq 0 ]; then
    user=zahlen
    id -u "$user" >/dev/null 2>&1 || useradd -m -s /bin/bash "$user"
    mkdir -p "$out"
    out=$(cd "$out" && pwd)
    # The builder wrote the checkout and build tree as root. Hand ownership to
    # the test user once, then run every remaining step unprivileged.
    chown -R "$user" "$repo_root" "$out"
    command -v setpriv >/dev/null || {
        echo 'FAIL: setpriv is required to drop privileges for this test' >&2
        exit 1
    }
    exec setpriv --reuid="$(id -u "$user")" --regid="$(id -g "$user")" --init-groups \
        env HOME="/home/${user}" bash "$script_path" "$out" "$build"
fi

mkdir -p "$out"
out=$(cd "$out" && pwd)
cd "$repo_root"

[ -d "$build" ] || {
    echo "FAIL: build directory '${build}' is missing" >&2
    exit 1
}
build_dir=$(cd "$build" && pwd)

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cache_file="${build_dir}/CMakeCache.txt"
metadata="${build_dir}/toolchain/toolchain.json"
manifests_dir="${build_dir}/toolchain/manifests"

[ -f "$cache_file" ] || {
    echo "FAIL: ${cache_file} is missing" >&2
    exit 1
}
if grep -q '^USE_SANITIZERS:BOOL=ON$' "$cache_file"; then
    echo 'FAIL: sanitizer-enabled builds cannot be packaged as release toolchains' >&2
    exit 1
fi
[ -f "$metadata" ] || {
    echo "FAIL: ${metadata} is missing; configure with -DZHLN_INSTALL_TOOLCHAIN_PACKAGES=ON" >&2
    exit 1
}
[ -d "$manifests_dir" ] || {
    echo "FAIL: ${manifests_dir} is missing; configure with -DZHLN_INSTALL_TOOLCHAIN_PACKAGES=ON" >&2
    exit 1
}

toolchain_meta=$(python3 - "$metadata" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as fh:
    data = json.load(fh)
tc_id = data.get("id", "")
profile = data.get("profile", "")
if not isinstance(tc_id, str) or not tc_id:
    sys.exit(f"FAIL: {sys.argv[1]} has no non-empty 'id' field")
if not isinstance(profile, str) or not profile:
    sys.exit(f"FAIL: {sys.argv[1]} has no non-empty 'profile' field")
print(f"{tc_id}\t{profile}")
PY
)
IFS=$'\t' read -r id profile <<< "$toolchain_meta"
printf 'toolchain: %s (%s)\n' "$id" "$profile"

# Copy zahlen into the temporary work directory so moving the store later cannot
# affect the binary executing the test.
zahlen_src=${ZAHLEN_BIN:-${build_dir}-zahlen/zahlen}
[ -x "$zahlen_src" ] || {
    echo "FAIL: zahlen binary not found or not executable at ${zahlen_src}" >&2
    exit 1
}
mkdir -p "$work/zahlen-bin"
cp "$zahlen_src" "$work/zahlen-bin/zahlen"
chmod 755 "$work/zahlen-bin/zahlen"
zahlen=$work/zahlen-bin/zahlen
"$zahlen" --version

# Discover every configured package from the manifests CMake generated.
manifest_rows=$(python3 - "$manifests_dir" "$id" <<'PY'
import json
import pathlib
import sys

manifests_dir = pathlib.Path(sys.argv[1])
expected_id = sys.argv[2]
paths = sorted(manifests_dir.glob("*.json"))
if not paths:
    sys.exit(f"FAIL: no component manifests found in {manifests_dir}")

seen_pkgs = set()
seen_comps = set()
rows = []
for path in paths:
    with path.open(encoding="utf-8") as fh:
        data = json.load(fh)
    pkg = data.get("package", "")
    comp = data.get("component", "")
    tc = data.get("toolchain", "")
    if not isinstance(pkg, str) or not pkg or not isinstance(comp, str) or not comp:
        sys.exit(f"FAIL: {path} must define non-empty 'package' and 'component' strings")
    if tc != expected_id:
        sys.exit(f"FAIL: {path} targets toolchain '{tc}', expected '{expected_id}'")
    if pkg in seen_pkgs or comp in seen_comps:
        sys.exit(f"FAIL: duplicate package/component '{pkg}'/'{comp}' in {path}")
    seen_pkgs.add(pkg)
    seen_comps.add(comp)
    rows.append((comp, pkg))

for comp, pkg in sorted(rows, key=lambda item: item[1]):
    print(f"{comp}\t{pkg}")
PY
)

components=()
packages=()
while IFS=$'\t' read -r component package; do
    [ -n "$component" ] || continue
    components+=("$component")
    packages+=("$package")
done <<< "$manifest_rows"

rm -f "$out"/zahlen-*.tar.gz "$out"/SHA256SUMS "$out"/SHA256SUMS.ed25519 \
    "$out"/index.json "$out"/index.json.ed25519 "$out"/zahlen-release-key.pub

for i in "${!components[@]}"; do
    component=${components[i]}
    package=${packages[i]}
    stage=$(mktemp -d "$work/stage.XXXXXX")
    DESTDIR="$stage" cmake --install "$build_dir" --prefix /usr --component "Zahlen${component}"
    [ -d "$stage/usr" ] || {
        echo "FAIL: component Zahlen${component} installed nothing under /usr" >&2
        rm -rf "$stage"
        exit 1
    }
    tar -C "$stage" -czf "$out/${package}-${id}.tar.gz" usr
    rm -rf "$stage"
done
(cd "$out" && sha256sum zahlen-*.tar.gz >SHA256SUMS)

# Create an ephemeral signing key for this fixture so --require-signatures
# exercises the full verification path without touching the release key.
openssl genpkey -algorithm ed25519 -out "$work/release-key.pem" 2>/dev/null
openssl pkey -in "$work/release-key.pem" -pubout -outform DER 2>/dev/null >"$work/release-key.der"
tail -c 32 "$work/release-key.der" | base64 -w0 >"$out/zahlen-release-key.pub"
printf '\n' >>"$out/zahlen-release-key.pub"

sign_file() {
    # sign_file <file>: writes <file>.ed25519 as "<fingerprint> <base64 signature>"
    openssl pkeyutl -sign -inkey "$work/release-key.pem" -rawin -in "$1" -out "$1.sig" 2>/dev/null
    { printf '%s ' "$fingerprint"; base64 -w0 "$1.sig"; printf '\n'; } >"$1.ed25519"
    rm -f "$1.sig"
}

printf 'packaged %d components\n' "${#components[@]}"

# Build the install plan and check archive-level invariants directly from the
# generated manifests and staged tarballs.
consumer_target=Zahlen::Application
engine_target=Zahlen::Engine
plan_file="$work/install-plan.json"

python3 - "$manifests_dir" "$out" "$id" "$consumer_target" "$engine_target" "$plan_file" <<'PY'
import json
import pathlib
import posixpath
import sys
import tarfile

manifests_dir = pathlib.Path(sys.argv[1])
out_dir = pathlib.Path(sys.argv[2])
tc_id = sys.argv[3]
consumer_target = sys.argv[4]
engine_target = sys.argv[5]
plan_path = pathlib.Path(sys.argv[6])


def is_plugin_so(rel: str) -> bool:
    parts = rel.split("/")
    return (
        len(parts) >= 4
        and parts[0].startswith("lib")
        and parts[-3:-1] == ["zahlen", "plugins"]
        and parts[-1].endswith(".so")
    )


def is_non_plugin_so(rel: str) -> bool:
    parts = rel.split("/")
    if not parts[0].startswith("lib") or is_plugin_so(rel):
        return False
    name = parts[-1]
    return name.endswith(".so") or ".so." in name


manifests = {}
for path in sorted(manifests_dir.glob("*.json")):
    with path.open(encoding="utf-8") as fh:
        data = json.load(fh)
    pkg = data["package"]
    requires = data.get("requires", [])
    provides = data.get("provides", [])
    if not isinstance(requires, list) or not all(isinstance(r, str) for r in requires):
        sys.exit(f"FAIL: {path} has invalid 'requires' list")
    if not isinstance(provides, list) or not all(isinstance(p, str) for p in provides):
        sys.exit(f"FAIL: {path} has invalid 'provides' list")
    manifests[pkg] = {
        "package": pkg,
        "component": data["component"],
        "requires": requires,
        "provides": provides,
    }

expected_archives = {f"{pkg}-{tc_id}.tar.gz" for pkg in manifests}
actual_archives = {p.name for p in out_dir.glob("zahlen-*.tar.gz")}
if actual_archives != expected_archives:
    missing = sorted(expected_archives - actual_archives)
    extra = sorted(actual_archives - expected_archives)
    sys.exit(f"FAIL: archive set mismatch in {out_dir} (missing={missing}, extra={extra})")

pkg_files: dict[str, set[str]] = {}
pkg_dirs: dict[str, set[str]] = {}
pkg_tools: dict[str, set[str]] = {}
pkg_plugins: dict[str, set[str]] = {}
pkg_include_roots: dict[str, set[str]] = {}
non_plugin_sos: list[tuple[str, str]] = []
errors: list[str] = []

for pkg in sorted(manifests):
    archive_path = out_dir / f"{pkg}-{tc_id}.tar.gz"
    files: set[str] = set()
    dirs: set[str] = set()
    with tarfile.open(archive_path, "r:gz") as tf:
        for member in tf.getmembers():
            norm = posixpath.normpath(member.name)
            if norm.startswith("/") or norm in (".", "..") or norm.startswith("../"):
                errors.append(f"{archive_path.name}: unsafe member path '{member.name}'")
                continue
            if norm == "usr":
                continue
            if not norm.startswith("usr/"):
                errors.append(f"{archive_path.name}: member escapes usr/: '{member.name}'")
                continue
            rel = norm[4:]
            if member.isdir():
                dirs.add(rel)
            else:
                files.add(rel)

    if "share/zahlen/toolchain.json" not in files:
        errors.append(f"{archive_path.name}: missing usr/share/zahlen/toolchain.json")
    if f"share/zahlen/manifests/{pkg}.json" not in files:
        errors.append(f"{archive_path.name}: missing usr/share/zahlen/manifests/{pkg}.json")

    tools: set[str] = set()
    plugins: set[str] = set()
    inc_roots: set[str] = set()

    for rel in sorted(files):
        parts = rel.split("/")
        if parts[0] == "include":
            if len(parts) >= 2:
                inc_roots.add(parts[1])
            if parts[1:2] == ["Jolt"]:
                errors.append(f"{archive_path.name}: leaked Jolt header usr/{rel}")
            if parts[-1].endswith(".in") or parts[-1].endswith(".md"):
                errors.append(f"{archive_path.name}: leaked non-header usr/{rel}")
        if parts[0].startswith("lib"):
            if parts[-1].endswith(".a"):
                errors.append(f"{archive_path.name}: leaked static archive usr/{rel}")
            if parts[-1].startswith("libJolt"):
                errors.append(f"{archive_path.name}: leaked Jolt library usr/{rel}")
            if is_plugin_so(rel):
                plugins.add(rel)
                name = parts[-1]
                if not name.startswith("lib"):
                    errors.append(f"{archive_path.name}: unexpected plugin filename usr/{rel}")
                else:
                    stem = name[3:-3]
                    companion = posixpath.join(posixpath.dirname(rel), f"{stem}.manifest.toml")
                    if companion not in files:
                        errors.append(f"{archive_path.name}: plugin usr/{rel} is missing usr/{companion}")
            elif is_non_plugin_so(rel):
                non_plugin_sos.append((pkg, rel))
        if len(parts) == 2 and parts[0] == "bin":
            tools.add(parts[1])

    for rel in sorted(dirs):
        parts = rel.split("/")
        if parts[0] == "include" and len(parts) >= 2:
            inc_roots.add(parts[1])
            if parts[1] == "Jolt":
                errors.append(f"{archive_path.name}: leaked Jolt include directory usr/{rel}")

    pkg_files[pkg] = files
    pkg_dirs[pkg] = dirs
    pkg_tools[pkg] = tools
    pkg_plugins[pkg] = plugins
    pkg_include_roots[pkg] = inc_roots

for pkg, info in sorted(manifests.items()):
    for dep in info["requires"]:
        if dep not in manifests:
            errors.append(f"manifest '{pkg}' requires unknown package '{dep}'")

def find_provider(target: str) -> str | None:
    providers = sorted(pkg for pkg, info in manifests.items() if target in info["provides"])
    if len(providers) != 1:
        errors.append(f"expected exactly one package providing '{target}', found {providers}")
        return None
    return providers[0]

engine_pkg = find_provider(engine_target)
consumer_pkg = find_provider(consumer_target)

if engine_pkg is not None:
    if len(non_plugin_sos) != 1 or non_plugin_sos[0][0] != engine_pkg or posixpath.basename(non_plugin_sos[0][1]) != "libzahlen_engine.so":
        errors.append(
            f"expected exactly one non-plugin shared library (libzahlen_engine.so in {engine_pkg}), "
            f"found {non_plugin_sos}"
        )

if errors:
    print("FAIL: package archive audit failed:", file=sys.stderr)
    for err in errors[:50]:
        print(f"  - {err}", file=sys.stderr)
    if len(errors) > 50:
        print(f"  ... and {len(errors) - 50} more", file=sys.stderr)
    sys.exit(1)

assert engine_pkg is not None and consumer_pkg is not None
engine_so_rel = non_plugin_sos[0][1]

def closure(roots: set[str]) -> set[str]:
    result = set(roots)
    stack = list(roots)
    while stack:
        cur = stack.pop()
        for dep in manifests[cur]["requires"]:
            if dep not in result:
                result.add(dep)
                stack.append(dep)
    return result

tool_pkgs = {pkg for pkg, tools in pkg_tools.items() if tools}
plugin_pkgs = {pkg for pkg, plugins in pkg_plugins.items() if plugins}
roots = {consumer_pkg} | tool_pkgs
selected = closure(roots)

added_plugin_pkg = None
if plugin_pkgs and not (selected & plugin_pkgs):
    added_plugin_pkg = min(plugin_pkgs, key=lambda p: (len(closure({p}) - selected), p))
    selected |= closure({added_plugin_pkg})

selected_sorted = sorted(selected)
excluded_sorted = sorted(set(manifests) - selected)

selected_file_set: set[str] = set().union(*(pkg_files[p] for p in selected_sorted))
excluded_file_owners: dict[str, list[str]] = {}
for pkg in excluded_sorted:
    for rel in pkg_files[pkg]:
        if rel not in selected_file_set:
            excluded_file_owners.setdefault(rel, []).append(pkg)

selected_inc_roots: set[str] = set().union(*(pkg_include_roots[p] for p in selected_sorted))
excluded_inc_roots: set[str] = set().union(*(pkg_include_roots[p] for p in excluded_sorted)) if excluded_sorted else set()
excluded_only_inc_roots = sorted(excluded_inc_roots - selected_inc_roots)

engine_include_files = sorted(
    rel[len("include/"):] for rel in pkg_files[engine_pkg] if rel.startswith("include/")
)
selected_tools = sorted(set().union(*(pkg_tools[p] for p in selected_sorted)))
selected_plugins = sorted(set().union(*(pkg_plugins[p] for p in selected_sorted)))
all_plugins = sorted(set().union(*(pkg_plugins[p] for p in manifests)))

plan = {
    "engine_pkg": engine_pkg,
    "engine_so_rel": engine_so_rel,
    "consumer_pkg": consumer_pkg,
    "consumer_component": manifests[consumer_pkg]["component"],
    "only_csv": ",".join(manifests[p]["component"] for p in selected_sorted),
    "selected": selected_sorted,
    "excluded": excluded_sorted,
    "selected_files": sorted(selected_file_set),
    "excluded_file_owners": excluded_file_owners,
    "excluded_only_include_roots": excluded_only_inc_roots,
    "engine_include_files": engine_include_files,
    "tools": selected_tools,
    "selected_plugins": selected_plugins,
    "all_plugins": all_plugins,
}
plan_path.write_text(json.dumps(plan, indent=2) + "\n", encoding="utf-8")

root_names = ", ".join(manifests[p]["component"] for p in sorted(roots))
sel_names = ", ".join(manifests[p]["component"] for p in selected_sorted)
print(f"selected roots: {root_names}")
if added_plugin_pkg is not None:
    print(f"added plugin smoke package: {manifests[added_plugin_pkg]['component']}")
print(f"selected closure ({len(selected_sorted)}/{len(manifests)}): {sel_names}")
if excluded_sorted:
    exc_names = ", ".join(manifests[p]["component"] for p in excluded_sorted)
    print(f"excluded ({len(excluded_sorted)}/{len(manifests)}): {exc_names}")
else:
    print(f"excluded (0/{len(manifests)}): none")
PY

read_plan_field() {
    python3 - "$plan_file" "$1" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as fh:
    value = json.load(fh)[sys.argv[2]]
if isinstance(value, list):
    for item in value:
        print(item)
else:
    print(value)
PY
}

only_csv=$(read_plan_field only_csv)
engine_so_rel=$(read_plan_field engine_so_rel)
consumer_component=$(read_plan_field consumer_component)

tools=()
tools_raw=$(read_plan_field tools)
while IFS= read -r item; do
    [ -n "$item" ] || continue
    tools+=("$item")
done <<< "$tools_raw"

selected_plugins=()
plugins_raw=$(read_plan_field selected_plugins)
while IFS= read -r item; do
    [ -n "$item" ] || continue
    selected_plugins+=("$item")
done <<< "$plugins_raw"

# --- install as a user, into the default per-user store --------------------

unset ZHLN_ROOT ZHLN_BIN_DIR
if [ "$(id -u)" -eq 0 ]; then
    echo 'FAIL: zahlen is being exercised as root; this test must run unprivileged' >&2
    exit 1
fi

"$zahlen" key add "$out/zahlen-release-key.pub" --name "zahlen CI" >/dev/null
"$zahlen" key list
fingerprint=$(tail -c 32 "$work/release-key.der" | sha256sum | cut -c1-32)
test -n "$fingerprint" || {
    echo 'FAIL: failed to derive ephemeral signing key fingerprint' >&2
    exit 1
}
sign_file "$out/SHA256SUMS"
"$zahlen" index "$out" --out "$out/index.json"
sign_file "$out/index.json"

"$zahlen" install "$out" \
    --only "$only_csv" \
    --require-checksums --require-signatures

prefix=$("$zahlen" prefix)
printf 'prefix: %s\n' "$prefix"
case $prefix in
    "$HOME"/*) ;;
    *)
        echo "FAIL: zahlen installed outside the user's home: ${prefix}" >&2
        exit 1
        ;;
esac

"$zahlen" list | tee "$out/zahlen-list.txt"
"$zahlen" info "$id" | tee "$out/zahlen-info.txt"

# Verify the installed tree against the selected archive payloads and the
# source/generated engine public header tree.
python3 - "$plan_file" "$prefix" "$repo_root" "$build_dir" <<'PY'
import json
import os
import pathlib
import sys

with open(sys.argv[1], encoding="utf-8") as fh:
    plan = json.load(fh)
prefix = pathlib.Path(sys.argv[2])
repo_root = pathlib.Path(sys.argv[3])
build_dir = pathlib.Path(sys.argv[4])

errors: list[str] = []

if not prefix.is_dir():
    sys.exit(f"FAIL: installed prefix is missing: {prefix}")

actual_files: set[str] = set()
for dirpath, dirnames, filenames in os.walk(prefix, followlinks=False):
    base = pathlib.Path(dirpath)
    for dname in dirnames:
        full = base / dname
        if full.is_symlink():
            actual_files.add(full.relative_to(prefix).as_posix())
    for fname in filenames:
        actual_files.add((base / fname).relative_to(prefix).as_posix())

expected_files = set(plan["selected_files"])
missing_files = sorted(expected_files - actual_files)
unexpected_files = sorted(actual_files - expected_files)
excluded_owners: dict[str, list[str]] = plan["excluded_file_owners"]

if missing_files:
    errors.append(f"{len(missing_files)} expected file(s) missing from {prefix}:")
    for rel in missing_files[:40]:
        errors.append(f"    missing: {rel}")
    if len(missing_files) > 40:
        errors.append(f"    ... and {len(missing_files) - 40} more")

if unexpected_files:
    errors.append(f"{len(unexpected_files)} unexpected file(s) present under {prefix}:")
    for rel in unexpected_files[:40]:
        owners = excluded_owners.get(rel)
        suffix = f" (from excluded package: {', '.join(owners)})" if owners else ""
        errors.append(f"    unexpected: {rel}{suffix}")
    if len(unexpected_files) > 40:
        errors.append(f"    ... and {len(unexpected_files) - 40} more")

manifests_installed_dir = prefix / "share/zahlen/manifests"
expected_manifests = sorted(f"{pkg}.json" for pkg in plan["selected"])
actual_manifests = (
    sorted(p.name for p in manifests_installed_dir.iterdir())
    if manifests_installed_dir.is_dir()
    else []
)
if actual_manifests != expected_manifests:
    errors.append(
        f"manifest mismatch under {manifests_installed_dir}: "
        f"missing={sorted(set(expected_manifests) - set(actual_manifests))}, "
        f"unexpected={sorted(set(actual_manifests) - set(expected_manifests))}"
    )

inc_dir = prefix / "include"
for root in plan["excluded_only_include_roots"]:
    candidate = inc_dir / root
    if candidate.exists() or candidate.is_symlink():
        errors.append(f"excluded include entry exists under {inc_dir}: {root}")

# Compare the engine package's installed headers against every header in
# include/ plus generated headers in <build>/include/.
header_suffixes = {".h", ".hpp", ".inl"}
src_include = repo_root / "include"
gen_include = build_dir / "include"
expected_headers: set[str] = set()
has_templates = False

if not src_include.is_dir():
    errors.append(f"source include directory missing: {src_include}")
else:
    for path in src_include.rglob("*"):
        if not path.is_file():
            continue
        if path.suffix == ".in":
            has_templates = True
        elif path.suffix in header_suffixes:
            expected_headers.add(path.relative_to(src_include).as_posix())

if gen_include.is_dir():
    for path in gen_include.rglob("*"):
        if path.is_file() and path.suffix in header_suffixes:
            expected_headers.add(path.relative_to(gen_include).as_posix())
elif has_templates:
    errors.append(f"generated include directory missing: {gen_include}")

if not expected_headers:
    errors.append(f"no public headers discovered under {src_include}")

actual_engine_headers = set(plan["engine_include_files"])
missing_headers = sorted(expected_headers - actual_engine_headers)
unexpected_headers = sorted(actual_engine_headers - expected_headers)
if missing_headers:
    errors.append(f"{len(missing_headers)} engine public header(s) were not packaged:")
    for rel in missing_headers[:40]:
        errors.append(f"    missing header: {rel}")
    if len(missing_headers) > 40:
        errors.append(f"    ... and {len(missing_headers) - 40} more")
if unexpected_headers:
    errors.append(f"{len(unexpected_headers)} unexpected file(s) packaged under {plan['engine_pkg']} include/:")
    for rel in unexpected_headers[:40]:
        errors.append(f"    unexpected header: {rel}")
    if len(unexpected_headers) > 40:
        errors.append(f"    ... and {len(unexpected_headers) - 40} more")

if errors:
    print("FAIL: installed prefix verification failed:", file=sys.stderr)
    for line in errors:
        print(f"  {line}", file=sys.stderr)
    sys.exit(1)

print(
    f"PASS: installed prefix matches selected closure "
    f"({len(actual_files)} files, {len(actual_manifests)} manifests, "
    f"{len(plan['excluded'])} excluded, {len(actual_engine_headers)} engine public headers)"
)
PY

python3 "$repo_root/configure/check_engine_exports.py" --dso "$prefix/$engine_so_rel"

is_elf() {
    [ "$(od -An -N4 -tx1 "$1" | tr -d ' \n')" = "7f454c46" ]
}

check_elf_deps() {
    local binary=$1 label=$2 ldd_out missing
    if ! ldd_out=$(env -u LD_LIBRARY_PATH ldd "$binary" 2>&1); then
        echo "FAIL: ldd failed for ${label} (${binary})" >&2
        printf '%s\n' "$ldd_out" >&2
        exit 1
    fi
    # awk rather than grep -q: under pipefail, grep -q exits early and can turn
    # a broken pipe into a false status.
    missing=$(printf '%s\n' "$ldd_out" | awk '/not found/')
    if [ -n "$missing" ]; then
        echo "FAIL: ${label} has unresolved shared libraries (${binary})" >&2
        printf '%s\n' "$ldd_out" >&2
        exit 1
    fi
}

verify_runtime_links() {
    local label=$1 check_prefix=$2 store_root=$3 tool resolved expected_tool plugin_rel
    check_elf_deps "$check_prefix/$engine_so_rel" "${label} engine DSO"
    for tool in "${tools[@]}"; do
        if [ -n "$store_root" ]; then
            resolved=$(ZHLN_ROOT="$store_root" "$zahlen" which "$tool")
        else
            resolved=$("$zahlen" which "$tool")
        fi
        [ -x "$resolved" ] || {
            echo "FAIL: ${label} tool '${tool}' is not executable (${resolved})" >&2
            exit 1
        }
        expected_tool="$check_prefix/bin/$tool"
        if [ "$(readlink -f "$resolved")" != "$(readlink -f "$expected_tool")" ]; then
            echo "FAIL: zahlen which '${tool}' returned ${resolved}, expected ${expected_tool}" >&2
            exit 1
        fi
        if is_elf "$resolved"; then
            check_elf_deps "$resolved" "${label} tool '${tool}'"
        fi
    done
    for plugin_rel in "${selected_plugins[@]}"; do
        [ -f "$check_prefix/$plugin_rel" ] || {
            echo "FAIL: ${label} plugin missing (${check_prefix}/${plugin_rel})" >&2
            exit 1
        }
        check_elf_deps "$check_prefix/$plugin_rel" "${label} plugin '${plugin_rel}'"
    done
    printf 'PASS: %s runtime links resolved (%d tool(s), %d plugin(s), engine DSO)\n' \
        "$label" "${#tools[@]}" "${#selected_plugins[@]}"
}

verify_runtime_links "installed store" "$prefix" ""

# Move the entire store to confirm relative active links, $ORIGIN rpaths, and
# absence of recorded absolute store paths.
default_root=$HOME/.local/share/zahlen
moved_root=$default_root-moved
mv "$default_root" "$moved_root"
moved_prefix=$(ZHLN_ROOT="$moved_root" "$zahlen" prefix)
case $moved_prefix in
    "$moved_root"/*) ;;
    *)
        echo "FAIL: prefix after the move is ${moved_prefix}, expected it under ${moved_root}" >&2
        exit 1
        ;;
esac
if [ ! -e "$moved_root/active" ]; then
    echo 'FAIL: the active marker no longer resolves after the store moved' >&2
    exit 1
fi
if [ "$(readlink "$moved_root/active")" != "store/${id}" ]; then
    echo "FAIL: active points at $(readlink "$moved_root/active"), expected store/${id}" >&2
    exit 1
fi
verify_runtime_links "relocated store" "$moved_prefix" "$moved_root"
# -I skips binary debug info and inspects only text metadata written by zahlen.
if grep -rlF -I -- "$default_root/" "$moved_root/store" >/dev/null 2>&1; then
    echo 'FAIL: the store recorded the absolute path it was installed into' >&2
    grep -rlF -I -- "$default_root/" "$moved_root/store" >&2
    exit 1
fi
mv "$moved_root" "$default_root"
printf 'PASS: store relocates without rewriting anything\n'

# --- verify rejection of tampered or invalid archives ----------------------

victim=
for archive in "$out"/zahlen-*.tar.gz; do
    [ -f "$archive" ] || continue
    victim=$(basename "$archive")
    break
done
test -n "$victim" || {
    echo "FAIL: no packaged archives found under ${out} for tamper checks" >&2
    exit 1
}

tamper="$work/tamper"
mkdir -p "$tamper"
cp "$out/$victim" "$tamper/"
(cd "$tamper" && printf '%064d  %s\n' 0 "$victim" >SHA256SUMS)
if "$zahlen" install "$tamper" --require-checksums >/dev/null 2>&1; then
    echo 'FAIL: zahlen accepted an archive whose checksum does not match' >&2
    exit 1
fi
printf 'PASS: checksum mismatch rejected\n'

signed="$work/signed"
mkdir -p "$signed"
cp "$out/$victim" "$out/SHA256SUMS" "$out/SHA256SUMS.ed25519" "$signed/"
printf '# tampered after signing\n' >>"$signed/SHA256SUMS"
if "$zahlen" install "$signed" --require-checksums --require-signatures >/dev/null 2>&1; then
    echo 'FAIL: zahlen accepted checksums that the signature does not cover' >&2
    exit 1
fi
printf 'PASS: signature that does not cover the checksums is rejected\n'

escape="$work/escape"
mkdir -p "$escape/stage"
printf x >"$escape/stage/payload"
tar -C "$escape/stage" -czf "$escape/zahlen-evil-${id}.tar.gz" payload
if "$zahlen" install "$escape/zahlen-evil-${id}.tar.gz" >/dev/null 2>&1; then
    echo 'FAIL: zahlen extracted an archive that is not confined to usr/' >&2
    exit 1
fi
printf 'PASS: archive outside usr/ rejected\n'

# --- build and run a consumer against the installed store ------------------

mkdir -p "$work/consumer"
cat >"$work/consumer/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.28)
project(ZahlenConsumerSmoke LANGUAGES CXX)
find_package(Zahlen${consumer_component} CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE ${consumer_target})
EOF
cat >"$work/consumer/main.cpp" <<'EOF'
#include <App/App.hpp>

int main(int argc, char* argv[]) {
    return ZHLN::Main(ZHLN::App(), argc, argv);
}
EOF

test -s "$prefix/share/zahlen/ZahlenToolchain.cmake" || {
    echo 'FAIL: ZahlenToolchain.cmake was not installed with the Engine package' >&2
    exit 1
}
cmake -S "$work/consumer" -B "$work/consumer-build" -G Ninja \
    --toolchain="$prefix/share/zahlen/ZahlenToolchain.cmake"
cmake --build "$work/consumer-build" --verbose

for generated in "$work/consumer-build/build.ninja" "$work/consumer-build/CMakeCache.txt"; do
    for forbidden in "$repo_root" "$build_dir"; do
        if grep -Fq "$forbidden" "$generated"; then
            echo "FAIL: ${generated} still references ${forbidden}" >&2
            grep -Fn "$forbidden" "$generated" >&2 || true
            exit 1
        fi
    done
done
printf 'PASS: consumer build references the store only\n'

env -u LD_LIBRARY_PATH ldd "$work/consumer-build/consumer" | tee "$out/consumer-ldd.txt"
if grep -q 'not found' "$out/consumer-ldd.txt"; then
    echo 'FAIL: the consumer needs LD_LIBRARY_PATH, so the packages are not self-contained' >&2
    exit 1
fi
printf 'PASS: no LD_LIBRARY_PATH required\n'

if ! env -u LD_LIBRARY_PATH "$work/consumer-build/consumer" --help \
        >"$out/consumer-help.txt" 2>&1; then
    echo 'FAIL: consumer --help did not exit cleanly' >&2
    cat "$out/consumer-help.txt" >&2
    exit 1
fi
test -s "$out/consumer-help.txt" || {
    echo 'FAIL: consumer --help printed nothing' >&2
    exit 1
}
printf 'PASS: consumer CLI runs without creating a device\n'

printf 'PASS: installed consumer links and loads (%s toolchain, unprivileged)\n' "$profile"
exit 0
