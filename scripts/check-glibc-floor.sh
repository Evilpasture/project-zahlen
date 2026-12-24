#!/usr/bin/env bash
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Fail when a shipped ELF requires a newer glibc symbol version than the
# baseline the release claims. The floor is not a property of the compiler
# alone: it is the versioned symbols the link actually references, and a single
# call can move it. On Arch this tree picked up GLIBC_2.43 from sqrtf/atan2f in
# libzahlen_engine.so -- three relocations -- which silently put
# the baseline above Ubuntu 24.04 and every older distro.
#
#   usage: scripts/check-glibc-floor.sh [--forbid-libstdcxx] [--forbid-rpath-prefix <prefix>]... <max, e.g. 2.35> <file|dir|tarball>...
#
# Directories are searched recursively; .tar.{gz,zst} archives are unpacked to a
# temporary directory first, because the artifact is what ships, not the build
# tree. A file with no glibc references (static, or not ELF) is skipped.
set -euo pipefail

usage() {
    echo "usage: scripts/check-glibc-floor.sh [--forbid-libstdcxx] [--forbid-rpath-prefix <prefix>]... <max glibc, e.g. 2.35> <file|dir|tarball>..." >&2
    exit 64
}

forbid_libstdcxx=0
forbid_rpath_prefixes=()
while [ "$#" -gt 0 ]; do
    case "$1" in
        --forbid-libstdcxx)
            forbid_libstdcxx=1
            shift
            ;;
        --forbid-rpath-prefix)
            [ "$#" -ge 2 ] || usage
            forbid_rpath_prefixes+=("$2")
            shift 2
            ;;
        --)
            shift
            break
            ;;
        -h | --help)
            usage
            ;;
        -*)
            echo "error: unknown option '$1'" >&2
            usage
            ;;
        *)
            break
            ;;
    esac
done

[ "$#" -ge 1 ] || usage
max=$1
shift
[ "$#" -gt 0 ] || {
    echo "error: no files given" >&2
    exit 64
}
case ${max} in
    2.*) ;;
    *)
        echo "error: expected a glibc version like 2.35, got '${max}'" >&2
        exit 64
        ;;
esac

tmp=$(mktemp -d)
trap 'rm -rf "${tmp}"' EXIT

# Collect the candidate files: archives are unpacked into unique directories
# under ${tmp} (cleaned by the EXIT trap), and archives inside directories are
# unpacked too so `check-glibc-floor.sh 2.35 dist/packages` actually inspects
# packaged ELFs instead of skipping tarballs.
candidates=()
collect_archive() {
    local archive=$1 unpack_dir file
    unpack_dir=$(mktemp -d "${tmp}/unpack.XXXXXX")
    tar -xf "${archive}" -C "${unpack_dir}" || {
        echo "error: cannot unpack ${archive}" >&2
        exit 1
    }
    while IFS= read -r -d '' file; do candidates+=("${file}"); done \
        < <(find "${unpack_dir}" -type f -print0)
}
collect_path() {
    local target=$1 file
    if [ -d "${target}" ]; then
        while IFS= read -r -d '' file; do
            case "${file}" in
                *.tar.gz | *.tgz | *.tar.zst | *.tar)
                    collect_archive "${file}"
                    ;;
                *)
                    candidates+=("${file}")
                    ;;
            esac
        done < <(find "${target}" -type f -print0)
    elif [ -f "${target}" ]; then
        case "${target}" in
            *.tar.gz | *.tgz | *.tar.zst | *.tar)
                collect_archive "${target}"
                ;;
            *)
                candidates+=("${target}")
                ;;
        esac
    else
        echo "error: no such file or directory: ${target}" >&2
        exit 1
    fi
}
for target in "$@"; do
    collect_path "${target}"
done

# The highest version any file reaches, and which files reach it.
highest="GLIBC_0.0"
bad=()
bad_runtime=()
bad_rpath=()
for file in "${candidates[@]}"; do
    # objdump on every non-ELF file in a package would bury the log in noise.
    head -c 4 "${file}" 2>/dev/null | grep -q $'\x7fELF' || continue
    dynsym=$(objdump -T "${file}" 2>/dev/null || true)
    version=$(printf '%s\n' "${dynsym}" |
        grep -o 'GLIBC_[0-9][0-9.]*' | sort -Vu | tail -1 || true)
    if [ -n "${version}" ]; then
        if [ "$(printf '%s\n' "${version}" "${highest}" | sort -V | tail -1)" = "${version}" ] &&
            [ "${version}" != "${highest}" ]; then
            highest=${version}
        fi
        if [ "$(printf '%s\n' "${version}" "GLIBC_${max}" | sort -V | tail -1)" != "GLIBC_${max}" ]; then
            bad+=("${file}: ${version}")
        fi
    fi

    if [ "${forbid_libstdcxx}" -eq 1 ] || [ "${#forbid_rpath_prefixes[@]}" -gt 0 ]; then
        dyn=$(readelf -d "${file}" 2>/dev/null || true)
    fi

    if [ "${forbid_libstdcxx}" -eq 1 ]; then
        needed_bad=$(printf '%s\n' "${dyn}" |
            awk -F'[][]' '/\(NEEDED\)/{print $2}' |
            grep -E '^(libstdc\+\+\.so|libgcc_s\.so)' | paste -sd, - || true)
        if [ -n "${needed_bad}" ]; then
            bad_runtime+=("${file}: DT_NEEDED ${needed_bad}")
        fi
        sym_bad=$(printf '%s\n' "${dynsym}" |
            awk '/\*UND\*/' |
            grep -oE '(GLIBCXX|CXXABI|GCC)_[0-9][0-9.]*' | sort -Vu | paste -sd, - || true)
        if [ -n "${sym_bad}" ]; then
            bad_runtime+=("${file}: undefined ${sym_bad}")
        fi
    fi

    if [ "${#forbid_rpath_prefixes[@]}" -gt 0 ]; then
        rpath_raw=$(printf '%s\n' "${dyn}" |
            awk -F'[][]' '/\((RPATH|RUNPATH)\)/{print $2}' || true)
        if [ -n "${rpath_raw}" ]; then
            while IFS= read -r line; do
                IFS=':' read -r -a rpath_entries <<<"${line}"
                for entry in "${rpath_entries[@]}"; do
                    [ -n "${entry}" ] || continue
                    for prefix in "${forbid_rpath_prefixes[@]}"; do
                        case "${entry}" in
                            "${prefix}"*)
                                bad_rpath+=("${file}: ${entry}")
                                ;;
                        esac
                    done
                done
            done <<<"${rpath_raw}"
        fi
    fi
done

printf 'glibc floor: highest reference is %s, baseline is GLIBC_%s\n' "${highest}" "${max}"
failed=0
if [ "${#bad[@]}" -gt 0 ]; then
    echo "error: these files require a newer glibc than the baseline:" >&2
    printf '  %s\n' "${bad[@]}" >&2
    echo "       Build against an older libc (sysroot) or drop the call that needs it." >&2
    failed=1
fi
if [ "${#bad_runtime[@]}" -gt 0 ]; then
    echo "error: these files still depend on a dynamic C++/GCC runtime:" >&2
    printf '  %s\n' "${bad_runtime[@]}" >&2
    echo "       Link with -static-libstdc++ -static-libgcc (ZHLN_STATIC_RUNTIME_TARGETS=<target>)." >&2
    failed=1
fi
if [ "${#bad_rpath[@]}" -gt 0 ]; then
    echo "error: these files embed a forbidden RPATH/RUNPATH entry:" >&2
    printf '  %s\n' "${bad_rpath[@]}" >&2
    echo "       Strip build-host library paths before packaging." >&2
    failed=1
fi
[ "${failed}" -eq 0 ] || exit 1
printf 'PASS: every file stays within GLIBC_%s\n' "${max}"
if [ "${forbid_libstdcxx}" -eq 1 ]; then
    printf 'PASS: no dynamic libstdc++/libgcc_s or GLIBCXX_/CXXABI_/GCC_ references\n'
fi
if [ "${#forbid_rpath_prefixes[@]}" -gt 0 ]; then
    printf 'PASS: no forbidden RPATH/RUNPATH prefixes (%s)\n' "${forbid_rpath_prefixes[*]}"
fi
