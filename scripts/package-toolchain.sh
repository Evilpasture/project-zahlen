#!/usr/bin/env bash
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Package a built Release tree into zahlen-installable artifacts, plus the small
# extras a release needs (the manager binary, debug symbols, the pinned release
# key). This is the publishing half of scripts/test-toolchain-install.sh: that
# script packages and then *installs and links* the result as an unprivileged
# user, which is a test; this one only produces the release, and is what the
# release workflow publishes.
#
#   usage: scripts/package-toolchain.sh <out-dir> [build-dir]
#
# Layout it writes:
#   <out>/packages/  one zahlen-<component>-<id>.tar.gz archive per configured
#                    component, SHA256SUMS, SHA256SUMS.ed25519,
#                    index.json(+.ed25519), the public key, toolchain.json
#                    <- this directory is what `zahlen install`
#                    is pointed at, and it must contain nothing but packages:
#                    zahlen's indexer claims every zahlen-*.tar.gz it sees.
#   <out>/tools/     zahlen binary, debug symbols, KEY-FINGERPRINT.txt,
#                    SHA256SUMS.tools. No consumer example ships with a release:
#                    an example that CI untars and builds is a fixture with a
#                    version-dependent filename, not an example for humans.
#
# Signing key: ZHLN_RELEASE_KEY_PEM is REQUIRED and holds the base64-encoded
# PKCS#8 ed25519 project key (GitHub secret). A missing secret is an error, not
# a reason to generate a throwaway key: that silently rotated the publisher on
# every release and forced every user to re-add a key. The public half is pinned
# at packaging/keys/zahlen-release.pub and checked here before anything is
# signed. ZHLN_RELEASE_KEY_PEM_PREVIOUS optionally dual-signs a rotation.
# ZHLN_ALLOW_EPHEMERAL_KEY=1 is the explicit escape hatch for forks and tests.
#
# No output is discarded here. The CI log is the only place a failure explains
# itself, and nobody reads it until the run is already red -- by which point a
# swallowed error is unrecoverable. The only redirects allowed are existence
# probes (command -v, dpkg -s, grep -q), which have no output worth keeping.
# If something is too noisy to print, make it quieter; do not hide it.
set -euo pipefail

out=${1:?usage: scripts/package-toolchain.sh <out-dir> [build-dir]}
build=${2:-build}

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "${root}"

metadata="${build}/toolchain/toolchain.json"
manifests_dir="${build}/toolchain/manifests"
[ -f "${metadata}" ] || {
    echo "error: ${metadata} is missing; configure and build the tree first" >&2
    exit 1
}
[ -d "${manifests_dir}" ] || {
    echo "error: ${manifests_dir} is missing; configure with -DZHLN_INSTALL_TOOLCHAIN_PACKAGES=ON" >&2
    exit 1
}
# Read the toolchain id and configured component list from CMake's generated
# metadata instead of repeating them in shell.
id=$(python3 - "${metadata}" <<'PY'
import json, sys
with open(sys.argv[1], encoding="utf-8") as fh:
    data = json.load(fh)
value = data.get("id", "")
if not isinstance(value, str) or not value:
    sys.exit(f"error: {sys.argv[1]} has no non-empty 'id' field")
print(value)
PY
)

pkgs="${out}/packages"
tools="${out}/tools"
rm -rf "${pkgs}" "${tools}"
mkdir -p "${pkgs}" "${tools}"

# One package per manifest emitted by cmake/Toolchains.cmake.
manifest_rows=$(python3 - "${manifests_dir}" "${id}" <<'PY'
import json, pathlib, sys
manifests_dir = pathlib.Path(sys.argv[1])
expected_id = sys.argv[2]
paths = sorted(manifests_dir.glob("*.json"))
if not paths:
    sys.exit(f"error: no component manifests found in {manifests_dir}")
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
        sys.exit(f"error: {path} must define non-empty 'package' and 'component' strings")
    if tc != expected_id:
        sys.exit(f"error: {path} targets toolchain '{tc}', expected '{expected_id}'")
    if pkg in seen_pkgs or comp in seen_comps:
        sys.exit(f"error: duplicate package/component '{pkg}'/'{comp}' in {path}")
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
    [ -n "${component}" ] || continue
    components+=("${component}")
    packages+=("${package}")
done <<< "${manifest_rows}"

# ---------------------------------------------------------------------------
# Debug information does not ship in the packages.
#
# The release profile compiles with -g, and DWARF is most of an archive:
# libzahlen_engine.so measures 195 MB unstripped and 13 MB with the debug
# sections removed, so the engine package alone was 93.5 MB of the toolchain's
# 117.7 MB -- 79.5% of a download spent on debug info for a build whose sources
# the consumer does not have. The sections are not thrown away: they are
# collected into tools/symbols-<id>.tar.gz, and every shipped object carries a
# .gnu_debuglink to its entry, so a stack trace can still be symbolized with
#     gdb -ex 'set debug-file-directory <prefix>/usr/lib/debug'
#
# ZHLN_SHIP_DEBUG=1 keeps the old layout (debug inside the package) for anyone
# who prefers one archive to two.
# ---------------------------------------------------------------------------
debugstage=$(mktemp -d)
symbols="${tools}/symbols-${id}.tar.gz"

is_elf() {
    [ "$(head -c 4 "$1" | od -An -tx1 | tr -d ' \n')" = "7f454c46" ]
}

# Conda-forge's GCC 16 driver leaks its build-artifact lib directory into
# RUNPATH alongside $ORIGIN. Strip only /home/conda/* entries so $ORIGIN and
# $ORIGIN/../lib remain intact; no-op (and patchelf is not required) on clean
# ELFs built with a distro compiler.
sanitize_rpath() { # $1 = staged file or directory
    local root_path=$1 file dyn current kept entry
    local -a parts filtered
    while IFS= read -r -d '' file; do
        is_elf "${file}" || continue
        dyn=$(readelf -d "${file}" 2>/dev/null || true)
        printf '%s\n' "${dyn}" | awk -F'[][]' '/\((RPATH|RUNPATH)\)/{print $2}' |
            grep -F '/home/conda/' >/dev/null || continue
        command -v patchelf >/dev/null || {
            echo "error: ${file} embeds a /home/conda/ RPATH/RUNPATH and patchelf is not installed." >&2
            exit 1
        }
        current=$(patchelf --print-rpath "${file}")
        IFS=':' read -r -a parts <<<"${current}"
        filtered=()
        for entry in "${parts[@]}"; do
            case "${entry}" in
                "" | /home/conda/*) continue ;;
                *) filtered+=("${entry}") ;;
            esac
        done
        if [ "${#filtered[@]}" -gt 0 ]; then
            kept=$(IFS=':'; printf '%s' "${filtered[*]}")
            patchelf --set-rpath "${kept}" "${file}"
            printf 'sanitized RUNPATH: %s -> %s\n' "${file}" "${kept}"
        else
            patchelf --remove-rpath "${file}"
            printf 'removed leaked RUNPATH: %s\n' "${file}"
        fi
    done < <(find "${root_path}" -type f -print0)
}

strip_debug() { # $1 = staged install tree
    local stage=$1 file relative
    while IFS= read -r -d '' file; do
        is_elf "${file}" || continue
        relative=${file#"${stage}"}
        mkdir -p "$(dirname "${debugstage}/usr/lib/debug${relative}")"
        # Idempotent: a second pass over an already-stripped tree must not be a
        # hard failure, and objcopy refuses a debuglink that is already there.
        objcopy --remove-section=.gnu_debuglink "${file}" 2>/dev/null || true
        objcopy --only-keep-debug "${file}" "${debugstage}/usr/lib/debug${relative}"
        strip --strip-debug "${file}"
        objcopy --add-gnu-debuglink="${debugstage}/usr/lib/debug${relative}" "${file}"
    done < <(find "${stage}" -type f -print0)
}

printf 'toolchain: %s\npackaging %d components into %s\n' "${id}" "${#components[@]}" "${pkgs}"
for i in "${!components[@]}"; do
    component=${components[i]}
    package=${packages[i]}
    stage=$(mktemp -d)
    DESTDIR="${stage}" cmake --install "${build}" --prefix /usr --component "Zahlen${component}"
    [ -d "${stage}/usr" ] || {
        echo "error: component Zahlen${component} installed nothing under /usr" >&2
        rm -rf "${stage}"
        exit 1
    }
    sanitize_rpath "${stage}"
    if [ "${ZHLN_SHIP_DEBUG:-0}" != "1" ]; then
        strip_debug "${stage}"
    fi
    archive="${pkgs}/${package}-${id}.tar.gz"
    tar -C "${stage}" -czf "${archive}" usr
    # Every archive must identify its toolchain wherever it ends up on disk.
    # grep reads every line on purpose: with `set -o pipefail`, `grep -q` exits as
    # soon as it matches, tar takes SIGPIPE and the pipeline reports 141, so a
    # perfectly good archive is rejected as missing its toolchain.json (measured
    # on zahlen-cooker: pipeline status 141 with -q, 0 without).
    tar -tzf "${archive}" | grep -F 'usr/share/zahlen/toolchain.json' >/dev/null || {
        echo "error: ${archive} has no usr/share/zahlen/toolchain.json" >&2
        rm -rf "${stage}"
        exit 1
    }
    printf '  %-48s %8s\n' "$(basename "${archive}")" "$(du -h "${archive}" | cut -f1)"
    rm -rf "${stage}"
done
(cd "${pkgs}" && sha256sum zahlen-*.tar.gz >SHA256SUMS)

# The symbol bundle is a debugging aid, not a package: it is not indexed, it has
# no manifest, and it lives in tools/ so `zahlen install <release-dir>` never sees
# it. It is only produced when the packages were stripped.
if [ -d "${debugstage}/usr/lib/debug" ]; then
    tar -C "${debugstage}" -czf "${symbols}" usr
    printf 'debug symbols: %s (%s)\n' "$(basename "${symbols}")" "$(du -h "${symbols}" | cut -f1)"
fi
rm -rf "${debugstage}"

# ---------------------------------------------------------------------------
# Release key. zahlen's signature files are "<fingerprint> <base64 signature>",
# ONE LINE PER SIGNER, and the fingerprint is the first 32 hex characters of
# SHA-256 over the raw 32-byte public key. Trust is anchored at the checked-in
# packaging/keys/zahlen-release.pub, so signing with anything else is a bug.
# ---------------------------------------------------------------------------
keyfile=$(mktemp)
prevfile=$(mktemp)
trap 'rm -f "${keyfile}" "${prevfile}" "${tools}/release-key.raw"' EXIT

ephemeral=0
if [ -n "${ZHLN_RELEASE_KEY_PEM:-}" ]; then
    printf '%s' "${ZHLN_RELEASE_KEY_PEM}" | base64 -d >"${keyfile}"
    printf 'signing with the project key from ZHLN_RELEASE_KEY_PEM\n'
elif [ "${ZHLN_ALLOW_EPHEMERAL_KEY:-0}" = 1 ]; then
    ephemeral=1
    openssl genpkey -algorithm ed25519 -out "${keyfile}"
    printf 'warning: ZHLN_ALLOW_EPHEMERAL_KEY=1; signing with a throwaway key.\n' >&2
    printf '         Users of this release must re-add the published key.\n' >&2
else
    echo "error: ZHLN_RELEASE_KEY_PEM is not set." >&2
    echo "       Refusing to sign a release with a throwaway key: it rotates the" >&2
    echo "       publisher and forces every user to re-add a key. See" >&2
    echo "       packaging/keys/README.md (forks: ZHLN_ALLOW_EPHEMERAL_KEY=1)." >&2
    exit 1
fi

pubfile="${pkgs}/zahlen-release-key.pub"
openssl pkey -in "${keyfile}" -pubout -outform DER | tail -c 32 >"${tools}/release-key.raw"
base64 -w0 "${tools}/release-key.raw" >"${pubfile}"
printf '\n' >>"${pubfile}"
fingerprint=$(sha256sum "${tools}/release-key.raw" | cut -c1-32)
rm -f "${tools}/release-key.raw"
printf '%s\n' "${fingerprint}" >"${tools}/KEY-FINGERPRINT.txt"
printf 'release key fingerprint: %s\n' "${fingerprint}"

pinned="${root}/packaging/keys/zahlen-release.pub"
pinned_fp="${root}/packaging/keys/FINGERPRINT"
if [ "${ephemeral}" -eq 0 ]; then
    if [ ! -f "${pinned}" ] || [ ! -f "${pinned_fp}" ]; then
        echo "error: packaging/keys/zahlen-release.pub / FINGERPRINT are missing." >&2
        echo "       Run scripts/bootstrap-release-key.sh once." >&2
        exit 1
    fi
    if [ "$(tr -d '[:space:]' <"${pinned}")" != "$(tr -d '[:space:]' <"${pubfile}")" ]; then
        echo "error: ZHLN_RELEASE_KEY_PEM does not match ${pinned}." >&2
        echo "       Either the secret was rotated silently or the pinned key is stale." >&2
        exit 1
    fi
    if [ "$(tr -d '[:space:]' <"${pinned_fp}")" != "${fingerprint}" ]; then
        echo "error: ${pinned_fp} says $(tr -d '[:space:]' <"${pinned_fp}"), key says ${fingerprint}." >&2
        exit 1
    fi
    printf 'pinned key matches: %s (%s)\n' "${fingerprint}" "${pinned}"
fi

# One line per signer. A deliberate rotation publishes BOTH signatures for one
# release, so stores holding either key still verify it. zahlen accepts a
# signature from any trusted key and never downloads a key by itself; the
# official key is baked into zahlen at build time.
signers=("${keyfile}:${fingerprint}")
if [ -n "${ZHLN_RELEASE_KEY_PEM_PREVIOUS:-}" ]; then
    printf '%s' "${ZHLN_RELEASE_KEY_PEM_PREVIOUS}" | base64 -d >"${prevfile}"
    previous_fp=$(openssl pkey -in "${prevfile}" -pubout -outform DER | tail -c 32 | sha256sum | cut -c1-32)
    signers+=("${prevfile}:${previous_fp}")
    printf 'dual-signing with the previous key: %s\n' "${previous_fp}"
fi

sign_file() {
    : >"$1.ed25519"
    local spec key fp
    for spec in "${signers[@]}"; do
        key=${spec%%:*}
        fp=${spec##*:}
        openssl pkeyutl -sign -inkey "${key}" -rawin -in "$1" -out "$1.sig"
        {
            printf '%s ' "${fp}"
            base64 -w0 "$1.sig"
            printf '\n'
        } >>"$1.ed25519"
        rm -f "$1.sig"
    done
}

sign_file "${pkgs}/SHA256SUMS"
# The index names every package with its size and digest; it is what a remote
# install resolves against, so it is signed like the sums are.
zahlen_bin=${ZAHLEN_BIN:-build-zahlen/zahlen}
"${zahlen_bin}" index "${pkgs}" --out "${pkgs}/index.json"
sign_file "${pkgs}/index.json"
cp "${metadata}" "${pkgs}/toolchain.json"

# ---------------------------------------------------------------------------
# Extras: the manager binary and optional debug symbols. No example consumer
# project is published: it was a machine-read fixture whose filename carried
# the toolchain id, so a renamed or stale example could break a release job.
# The consumer smoke test is generated by the jobs that need it.
# ---------------------------------------------------------------------------
[ -x "${zahlen_bin}" ] || {
    echo "error: ${zahlen_bin} is missing; build utils/zahlen first (or set ZAHLEN_BIN)" >&2
    exit 1
}
install -m755 "${zahlen_bin}" "${tools}/zahlen-linux-x86_64"
sanitize_rpath "${tools}/zahlen-linux-x86_64"
tools_files=(zahlen-linux-x86_64)
if [ -f "${symbols}" ]; then
    tools_files+=("$(basename "${symbols}")")
fi
(cd "${tools}" && sha256sum "${tools_files[@]}" >SHA256SUMS.tools)

printf '\nrelease contents:\n'
(cd "${out}" && find . -maxdepth 2 -type f -printf '  %-46p %10s bytes\n' | sort)
printf '\ninstall with:\n  zahlen install %s --require-checksums --require-signatures\n' \
    "${pkgs}"
