#!/usr/bin/env bash
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
#
# scripts/check-release-consistency.sh
#
# Refuse a release whose artifacts, notes, pinned key, keys used for signing,
# zpkg CalVer and PKGBUILD disagree with each other. Run it twice: once on the
# freshly built dist/ (before publishing) and once on a download of the
# published release (after publishing), because a re-upload can replace every
# asset while leaving the release body -- including its fingerprint line --
# untouched. That is exactly how v0.2.0, v0.3.0, v0.1.0-baseline, v0.5.0 and
# v0.6.0 ended up advertising the wrong fingerprint.
#
# Usage:
#   scripts/check-release-consistency.sh \
#       --assets dist/packages --tools dist/tools \
#       --notes dist/release-notes.md --asset-list dist/asset-names.txt \
#       --versions --zpkg dist/tools/zpkg-linux-x86_64
#
# --assets and --tools may be the same flat directory (what `gh release
# download` produces). Every check runs and all failures are reported together.
set -uo pipefail

usage() {
    cat <<'EOF'
usage: check-release-consistency.sh (--assets <dir> | --versions-only)
           [--tools <dir>] [--notes <file>] [--asset-list <file>]
           [--versions] [--date YYYY.MM.DD] [--tag <vX.Y.Z>]
           [--zpkg-baseline <git-ref>] [--zpkg <binary>] [--repo <root>]
EOF
}

assets=""
tools=""
notes=""
asset_list=""
zpkg_bin=""
expected_date=""
release_tag=""
zpkg_baseline=""
repo=""
check_versions=0
versions_only=0

while [ $# -gt 0 ]; do
    case "$1" in
        --assets)        assets=${2:?--assets needs a directory}; shift 2 ;;
        --tools)         tools=${2:?--tools needs a directory}; shift 2 ;;
        --notes)         notes=${2:?--notes needs a file}; shift 2 ;;
        --asset-list)    asset_list=${2:?--asset-list needs a file}; shift 2 ;;
        --zpkg)          zpkg_bin=${2:?--zpkg needs a binary}; shift 2 ;;
        --date)          expected_date=${2:?--date needs YYYY.MM.DD}; shift 2 ;;
        --tag)           release_tag=${2:?--tag needs a tag}; shift 2 ;;
        --zpkg-baseline) zpkg_baseline=${2:?--zpkg-baseline needs a git ref}; shift 2 ;;
        --repo)          repo=${2:?--repo needs a directory}; shift 2 ;;
        --versions)      check_versions=1; shift ;;
        --versions-only) check_versions=1; versions_only=1; shift ;;
        -h|--help)       usage; exit 0 ;;
        *) printf 'error: unknown option %s\n' "$1" >&2; usage >&2; exit 2 ;;
    esac
done

if [ -z "$assets" ] && [ "$versions_only" -eq 0 ]; then
    printf 'error: --assets is required (or pass --versions-only)\n' >&2
    usage >&2
    exit 2
fi
if [ -n "$expected_date" ]; then
    if [[ ! $expected_date =~ ^[0-9]{4}\.[0-9]{2}\.[0-9]{2}$ ]] || ! python3 - "$expected_date" <<'PY' >/dev/null 2>&1
import datetime, sys
y, m, d = (int(p) for p in sys.argv[1].split("."))
datetime.date(y, m, d)
PY
    then
        printf 'error: --date must be a valid calendar date YYYY.MM.DD (got %s)\n' "$expected_date" >&2
        exit 2
    fi
fi
tools=${tools:-$assets}
repo=${repo:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}

problems=()
fail() { problems+=("$1"); }
pass() { printf 'ok   %s\n' "$1"; }
have() { [ -f "$1" ]; }

if [ -n "$assets" ]; then
# -- the key is the anchor: everything else is derived from its bytes ---------
pub="$assets/zahlen-release-key.pub"
raw=$(mktemp)
trap 'rm -f "$raw"' EXIT
computed=""
if ! have "$pub" || ! base64 -d "$pub" >"$raw" 2>/dev/null; then
    fail "cannot read the published public key at $pub"
elif [ "$(stat -c %s "$raw")" -ne 32 ]; then
    fail "zahlen-release-key.pub is not a raw 32-byte ed25519 public key"
else
    computed=$(sha256sum "$raw" | cut -c1-32)
    pass "published key fingerprint $computed"
fi

if [ -n "$computed" ]; then
    # KEY-FINGERPRINT.txt ships next to the tools, not the packages.
    fpmeta="$tools/KEY-FINGERPRINT.txt"
    if ! have "$fpmeta"; then
        fail "missing $fpmeta"
    elif [ "$(tr -d '[:space:]' <"$fpmeta")" != "$computed" ]; then
        fail "KEY-FINGERPRINT.txt says $(tr -d '[:space:]' <"$fpmeta"), the published key says $computed"
    else
        pass "KEY-FINGERPRINT.txt matches the published key"
    fi

    # The checked-in key is the out-of-band trust anchor. A release signed by
    # anything else is a rotation nobody announced.
    pinned="$repo/packaging/keys/zahlen-release.pub"
    pinned_fp="$repo/packaging/keys/FINGERPRINT"
    if ! have "$pinned" || ! have "$pinned_fp"; then
        fail "missing packaging/keys/zahlen-release.pub or FINGERPRINT (run scripts/bootstrap-release-key.sh)"
    else
        if [ "$(tr -d '[:space:]' <"$pinned")" != "$(tr -d '[:space:]' <"$pub")" ]; then
            fail "published key differs from the pinned project key in packaging/keys/"
        else
            pass "published key equals the pinned project key"
        fi
        if [ "$(tr -d '[:space:]' <"$pinned_fp")" != "$computed" ]; then
            fail "packaging/keys/FINGERPRINT says $(tr -d '[:space:]' <"$pinned_fp"), expected $computed"
        else
            pass "pinned fingerprint matches the published key"
        fi
    fi

    # Signature files are one line per signer. The pinned key must be one of
    # them; extra lines are allowed only for a deliberate, dual-signed rotation.
    for signed in SHA256SUMS index.json; do
        sigfile="$assets/$signed.ed25519"
        if ! have "$sigfile"; then
            fail "missing $sigfile"
            continue
        fi
        signers=$(awk '{print $1}' "$sigfile")
        if ! grep -Fxq "$computed" <<<"$signers"; then
            fail "$signed.ed25519 has no signature by the published key ($computed): $(tr '\n' ' ' <<<"$signers")"
        else
            pass "$signed.ed25519 is signed by the published key"
        fi
        while read -r fp b64; do
            [ -z "$fp" ] && continue
            if [ "$(printf '%s' "$b64" | base64 -d 2>/dev/null | wc -c)" -ne 64 ]; then
                fail "$signed.ed25519: signer $fp does not carry a 64-byte signature"
            fi
        done <"$sigfile"
    done
fi

# -- checksums must cover exactly the archives that ship ---------------------
if have "$assets/SHA256SUMS"; then
    if ! ( cd "$assets" && sha256sum -c SHA256SUMS --quiet >/dev/null 2>&1 ); then
        fail "SHA256SUMS does not verify against the archives in $assets"
    else
        pass "SHA256SUMS verifies every listed archive"
    fi
    listed=$(awk '{print $2}' "$assets/SHA256SUMS" | sort)
    present=$(cd "$assets" && printf '%s\n' zahlen-*.tar.gz 2>/dev/null | sort)
    if [ "$listed" != "$present" ]; then
        fail "SHA256SUMS and the zahlen-*.tar.gz files in $assets are not the same set"
    else
        pass "SHA256SUMS covers exactly the published packages"
    fi
else
    fail "missing $assets/SHA256SUMS"
fi

if have "$tools/SHA256SUMS.tools"; then
    if ! ( cd "$tools" && sha256sum -c SHA256SUMS.tools --quiet >/dev/null 2>&1 ); then
        fail "SHA256SUMS.tools does not verify against the tools in $tools"
    else
        pass "SHA256SUMS.tools verifies every listed tool"
    fi
    if ! grep -Eq '(^|[[:space:]])zpkg-linux-x86_64$' "$tools/SHA256SUMS.tools"; then
        fail "SHA256SUMS.tools does not list zpkg-linux-x86_64"
    fi
else
    fail "missing $tools/SHA256SUMS.tools"
fi

# -- the example surfaces are gone; nothing may reintroduce them -------------
if compgen -G "$assets/cube-consumer-*.tar.gz" >/dev/null ||
   compgen -G "$tools/cube-consumer-*.tar.gz" >/dev/null ||
   compgen -G "$assets/zahlen-cube-*.png" >/dev/null ||
   compgen -G "$tools/zahlen-cube-*.png" >/dev/null; then
    fail "a consumer example or rendered frame is still published; examples are documentation, not release assets"
else
    pass "no example project or rendered frame is published"
fi

# -- index and toolchain descriptor must describe one toolchain -------------
if have "$assets/index.json" && have "$assets/toolchain.json"; then
    if python3 - "$assets/index.json" "$assets/toolchain.json" <<'PY'
import json, sys
index = json.load(open(sys.argv[1], encoding="utf-8"))
descriptor = json.load(open(sys.argv[2], encoding="utf-8"))
ids = [entry["id"] for entry in index["toolchains"]]
assert descriptor["id"] in ids, (
    f"toolchain.json names {descriptor['id']}, index.json publishes {ids}")
PY
    then
        pass "index.json and toolchain.json name the same toolchain"
    else
        fail "index.json and toolchain.json disagree about the toolchain id"
    fi
else
    fail "missing index.json or toolchain.json in $assets"
fi

# -- release notes must not advertise a stale key or a deleted example -------
if [ -n "$notes" ]; then
    if ! have "$notes"; then
        fail "notes file $notes does not exist"
    else
        if [ -n "$computed" ] && ! grep -Fq "* release key fingerprint: \`$computed\`" "$notes"; then
            fail "release notes do not advertise the published fingerprint $computed (stale body after a re-upload?)"
        else
            pass "release notes advertise the published fingerprint"
        fi
        if grep -Fq 'cube-consumer' "$notes" || grep -Fq '## Build against it' "$notes"; then
            fail "release notes still carry a consumer example; link docs at the tag instead"
        else
            pass "release notes carry no duplicated example snippets"
        fi
        if grep -Fq '{{' "$notes" || grep -Fq '}}' "$notes"; then
            fail "release notes contain an unsubstituted template placeholder"
        fi
        if ! grep -Fq 'zpkg sync' "$notes"; then
            fail "release notes do not mention 'zpkg sync' for upgrades"
        fi
    fi
fi

# -- the published asset list must be one generation ------------------------
if [ -n "$asset_list" ]; then
    if ! have "$asset_list"; then
        fail "asset list $asset_list does not exist"
    else
        for required in index.json index.json.ed25519 SHA256SUMS SHA256SUMS.ed25519 \
                        zahlen-release-key.pub KEY-FINGERPRINT.txt SHA256SUMS.tools \
                        zpkg-linux-x86_64 toolchain.json; do
            grep -Fxq "$required" "$asset_list" || fail "published release is missing $required"
        done
        if grep -E '^(cube-consumer-|zahlen-cube-)' "$asset_list" >/dev/null; then
            fail "published release still carries example/render assets from an earlier generation"
        else
            pass "published asset list is one generation"
        fi
        # A re-upload from a different commit leaves two sets of packages.
        count=$(grep -c '^zahlen-engine-.*\.tar\.gz$' "$asset_list")
        [ "$count" -eq 1 ] || fail "published release carries $count zahlen-engine archives; expected exactly one"
    fi
fi
fi # [ -n "$assets" ]

if [ "$check_versions" -eq 1 ]; then
    calver=""
    zpkg_cmake="$repo/utils/zpkg/CMakeLists.txt"
    pkgbuild="$repo/packaging/arch/PKGBUILD"
    if ! have "$zpkg_cmake"; then
        fail "missing $zpkg_cmake"
    elif ! have "$pkgbuild"; then
        fail "missing $pkgbuild"
    else
        # 1. Source integrity checks first (before enforcing CalVer bumps).
        # A self-referential _commit is impossible to satisfy: a commit cannot
        # contain its own hash and --amend just mints a new one.
        pin="$repo/scripts/pin-zpkg-pkgbuild.sh"
        if [ -x "$pin" ]; then
            if out=$("$pin" --check 2>&1); then
                pass "${out#ok: }"
            else
                fail "PKGBUILD pin: $out"
            fi
        fi

        # Compare zpkg's build-input source integrity against the previous
        # release baseline (and PKGBUILD's pinned commit when present locally).
        # Only actual build inputs count: utils/zpkg/include/**, utils/zpkg/src/**,
        # utils/zpkg/CMakeLists.txt (with the project(zpkg VERSION ...) line
        # normalized), and packaging/keys/zahlen-release.pub (embedded at build
        # time). Unchanged zpkg sources do not force a CalVer bump on an
        # engine-only release.
        integrity_status=""
        integrity_baseline=""
        baseline_calver=""
        head_digest=""
        base_digest=""
        changed_files=""
        pin_integrity_msg=""
        pin_integrity_err=""
        explicit_baseline_err=""
        while IFS='=' read -r k v; do
            case "$k" in
                STATUS)            integrity_status=$v ;;
                BASELINE)          integrity_baseline=$v ;;
                BASELINE_CALVER)   baseline_calver=$v ;;
                HEAD_DIGEST)       head_digest=$v ;;
                BASE_DIGEST)       base_digest=$v ;;
                CHANGED_FILES)     changed_files=$v ;;
                PIN_OK)            pin_integrity_msg=$v ;;
                PIN_ERR)           pin_integrity_err=$v ;;
                BASELINE_ERR)      explicit_baseline_err=$v ;;
            esac
        done < <(python3 - "$repo" "$zpkg_baseline" "$release_tag" <<'PY'
import hashlib, pathlib, re, subprocess, sys

repo = pathlib.Path(sys.argv[1])
explicit_ref = sys.argv[2].strip()
current_tag = sys.argv[3].strip()

PROJECT_RE = re.compile(
    rb"^([ \t]*project\(zpkg VERSION )[0-9]+\.[0-9]+\.[0-9]+( LANGUAGES CXX\)[ \t]*\r?)$",
    re.MULTILINE,
)
CALVER_EXTRACT_RE = re.compile(
    r"^[ \t]*project\(zpkg VERSION ([0-9]+\.[0-9]+\.[0-9]+) LANGUAGES CXX\)[ \t]*$",
    re.MULTILINE,
)
SEMVER_TAG_RE = re.compile(r"^v(\d+)\.(\d+)\.(\d+)$")
INPUT_PATHS = (
    "utils/zpkg/include",
    "utils/zpkg/src",
    "utils/zpkg/CMakeLists.txt",
    "packaging/keys/zahlen-release.pub",
)
PIN_CODE_PATHS = (
    "utils/zpkg/include",
    "utils/zpkg/src",
    "packaging/keys/zahlen-release.pub",
)

def git(*args: str, text: bool = True):
    return subprocess.run(
        ["git", "-C", str(repo), *args],
        capture_output=True,
        text=text,
    )

def normalize(path: str, data: bytes) -> bytes:
    if path == "utils/zpkg/CMakeLists.txt":
        return PROJECT_RE.sub(rb"\1<CALVER>\2", data)
    return data

def collect_worktree(paths: tuple[str, ...]) -> dict[str, bytes]:
    files: dict[str, bytes] = {}
    for rel in paths:
        p = repo / rel
        if p.is_file():
            files[rel] = normalize(rel, p.read_bytes())
        elif p.is_dir():
            for child in sorted(p.rglob("*")):
                if child.is_file():
                    key = child.relative_to(repo).as_posix()
                    files[key] = normalize(key, child.read_bytes())
    return files

def collect_git_ref(ref: str, paths: tuple[str, ...]) -> dict[str, bytes]:
    ls = git("ls-tree", "-r", "-z", "--full-tree", ref, "--", *paths, text=False)
    if ls.returncode != 0:
        return {}
    files: dict[str, bytes] = {}
    for entry in ls.stdout.split(b"\0"):
        if not entry:
            continue
        meta, raw_path = entry.split(b"\t", 1)
        rel = raw_path.decode("utf-8", "surrogateescape")
        parts = meta.decode("ascii").split()
        if len(parts) < 3 or parts[1] != "blob":
            continue
        blob = git("cat-file", "blob", parts[2], text=False)
        if blob.returncode != 0:
            return {}
        files[rel] = normalize(rel, blob.stdout)
    return files

def digest_map(files: dict[str, bytes]) -> str:
    h = hashlib.sha256()
    for rel in sorted(files):
        fh = hashlib.sha256(files[rel]).hexdigest()
        h.update(f"{rel}\0{fh}\n".encode("utf-8"))
    return h.hexdigest()

def diff_keys(a: dict[str, bytes], b: dict[str, bytes]) -> list[str]:
    return [k for k in sorted(set(a) | set(b)) if a.get(k) != b.get(k)]

wt_files = collect_worktree(INPUT_PATHS)
wt_digest = digest_map(wt_files)
print(f"HEAD_DIGEST={wt_digest}")

has_git = (repo / ".git").exists() and git("rev-parse", "--git-dir").returncode == 0
if not has_git:
    if explicit_ref:
        print(f"BASELINE_ERR=cannot resolve --zpkg-baseline '{explicit_ref}': {repo} is not a git checkout")
    print("STATUS=no_baseline")
    sys.exit(0)

# When PKGBUILD's pinned commit is locally present, verify zpkg's code & embedded
# key match it directly so source edits cannot silently diverge from the AUR pin.
pkgbuild_text = (repo / "packaging/arch/PKGBUILD").read_text(encoding="utf-8")
m_pin = re.search(r"^_commit=([0-9a-f]{40})\s*$", pkgbuild_text, re.MULTILINE)
if m_pin:
    pin_sha = m_pin.group(1)
    if git("cat-file", "-e", f"{pin_sha}^{{commit}}").returncode == 0:
        wt_pin = {k: v for k, v in wt_files.items() if k != "utils/zpkg/CMakeLists.txt"}
        ref_pin = collect_git_ref(pin_sha, PIN_CODE_PATHS)
        pin_diff = diff_keys(ref_pin, wt_pin)
        if pin_diff:
            shown = ", ".join(pin_diff[:5]) + (" ..." if len(pin_diff) > 5 else "")
            print(f"PIN_ERR=zpkg sources differ from PKGBUILD _commit {pin_sha[:12]} ({shown}); re-pin with scripts/pin-zpkg-pkgbuild.sh")
        else:
            print(f"PIN_OK=zpkg code and embedded key match PKGBUILD pin {pin_sha[:12]}")

baseline = ""
if explicit_ref:
    if git("rev-parse", "--verify", f"{explicit_ref}^{{commit}}").returncode != 0:
        print(f"BASELINE_ERR=cannot resolve --zpkg-baseline '{explicit_ref}' in {repo}")
        print("STATUS=no_baseline")
        sys.exit(0)
    baseline = explicit_ref
else:
    tags_res = git("tag", "-l", "v*")
    head_sha = git("rev-parse", "HEAD").stdout.strip()
    cur_m = re.match(r"^v(\d+)\.(\d+)\.(\d+)(.*)$", current_tag) if current_tag else None
    cur_ver = (int(cur_m.group(1)), int(cur_m.group(2)), int(cur_m.group(3))) if cur_m else None
    cur_is_pre = bool(cur_m and cur_m.group(4))
    candidates: list[tuple[tuple[int, int, int], str]] = []
    for t in tags_res.stdout.splitlines():
        t = t.strip()
        if not t or t == current_tag:
            continue
        tm = SEMVER_TAG_RE.match(t)
        if not tm:
            continue
        tv = (int(tm.group(1)), int(tm.group(2)), int(tm.group(3)))
        if cur_ver is not None:
            if cur_is_pre and tv > cur_ver:
                continue
            if not cur_is_pre and tv >= cur_ver:
                continue
        else:
            t_sha = git("rev-list", "-n", "1", t).stdout.strip()
            if t_sha == head_sha:
                continue
        candidates.append((tv, t))
    if candidates:
        candidates.sort()
        baseline = candidates[-1][1]

if not baseline:
    print("STATUS=no_baseline")
    sys.exit(0)

print(f"BASELINE={baseline}")
base_cmake = git("show", f"{baseline}:utils/zpkg/CMakeLists.txt")
if base_cmake.returncode != 0:
    print("STATUS=no_baseline_zpkg")
    sys.exit(0)

m_ver = CALVER_EXTRACT_RE.findall(base_cmake.stdout)
if len(m_ver) == 1 and re.match(r"^\d{4}\.\d{2}\.\d{2}$", m_ver[0]):
    print(f"BASELINE_CALVER={m_ver[0]}")

base_files = collect_git_ref(baseline, INPUT_PATHS)
base_digest = digest_map(base_files)
print(f"BASE_DIGEST={base_digest}")
changed = diff_keys(base_files, wt_files)
if not changed:
    print("STATUS=unchanged")
else:
    shown = ", ".join(changed[:8]) + (" ..." if len(changed) > 8 else "")
    print(f"CHANGED_FILES={shown}")
    print("STATUS=changed")
PY
        )

        if [ -n "$explicit_baseline_err" ]; then
            fail "$explicit_baseline_err"
        fi
        if [ -n "$pin_integrity_err" ]; then
            fail "$pin_integrity_err"
        elif [ -n "$pin_integrity_msg" ]; then
            pass "$pin_integrity_msg"
        fi
        case "$integrity_status" in
            unchanged)
                pass "zpkg source integrity matches $integrity_baseline (sha256 ${head_digest:0:16})"
                ;;
            changed)
                pass "zpkg source integrity changed since $integrity_baseline (${base_digest:0:16} -> ${head_digest:0:16}: $changed_files)"
                ;;
            no_baseline_zpkg)
                pass "zpkg source integrity digest ${head_digest:0:16} (baseline $integrity_baseline predates utils/zpkg/CMakeLists.txt)"
                ;;
            *)
                pass "zpkg source integrity digest ${head_digest:0:16} (no prior release baseline available)"
                ;;
        esac

        # 2. Versioning checks (gated on the source-integrity result above).
        project_pattern='^[[:space:]]*project\(zpkg VERSION [0-9]+\.[0-9]+\.[0-9]+ LANGUAGES CXX\)[[:space:]]*$'
        project_count=$(grep -Ec "$project_pattern" "$zpkg_cmake" || true)
        if [ "$project_count" -ne 1 ]; then
            fail "expected exactly one 'project(zpkg VERSION ... LANGUAGES CXX)' in $zpkg_cmake"
            calver=""
        else
            calver=$(sed -nE 's/^[[:space:]]*project\(zpkg VERSION ([0-9]+\.[0-9]+\.[0-9]+) LANGUAGES CXX\)[[:space:]]*$/\1/p' "$zpkg_cmake")
        fi
        valid_calver=0
        if [[ $calver =~ ^[0-9]{4}\.[0-9]{2}\.[0-9]{2}$ ]] && python3 - "$calver" <<'PY'
import datetime, sys
y, m, d = (int(p) for p in sys.argv[1].split("."))
datetime.date(y, m, d)
PY
        then
            valid_calver=1
            pass "zpkg CMake version is CalVer $calver"
        else
            fail "zpkg CMake version is '$calver', expected valid CalVer YYYY.MM.DD"
        fi
        pkgver=$(sed -n 's/^pkgver=//p' "$pkgbuild" | head -1 | tr -d "'\"")
        if [ "$pkgver" != "$calver" ]; then
            fail "PKGBUILD pkgver=$pkgver but zpkg CMake version=$calver"
        else
            pass "PKGBUILD pkgver matches zpkg's CalVer"
        fi

        calver_not_future() {
            [ -z "$expected_date" ] && return 0
            # Allow up to +1 day ahead of UTC release date for positive UTC offsets.
            python3 - "$1" "$expected_date" <<'PY'
import datetime, sys
c = datetime.date(*(int(p) for p in sys.argv[1].split(".")))
e = datetime.date(*(int(p) for p in sys.argv[2].split(".")))
sys.exit(0 if c <= e + datetime.timedelta(days=1) else 1)
PY
        }

        if [ "$valid_calver" -eq 1 ]; then
            if [ "$integrity_status" = "unchanged" ] && [ -n "$baseline_calver" ]; then
                if [[ "$calver" < "$baseline_calver" ]]; then
                    fail "zpkg CalVer $calver regressed below baseline $integrity_baseline ($baseline_calver)"
                elif [ "$calver" = "$baseline_calver" ]; then
                    pass "zpkg CalVer $calver retained (sources unchanged since $integrity_baseline)"
                elif ! calver_not_future "$calver"; then
                    fail "zpkg CalVer $calver is ahead of release date $expected_date"
                else
                    pass "zpkg CalVer manually bumped $baseline_calver -> $calver (sources unchanged since $integrity_baseline)"
                fi
            elif [ "$integrity_status" = "changed" ] && [ -n "$baseline_calver" ]; then
                if [[ "$calver" < "$baseline_calver" ]]; then
                    fail "zpkg CalVer $calver regressed below baseline $integrity_baseline ($baseline_calver)"
                elif [ "$calver" = "$baseline_calver" ]; then
                    if [ -n "$expected_date" ] && [ "$calver" = "$expected_date" ]; then
                        pass "zpkg CalVer $calver matches same-day release date $expected_date (sources changed since $integrity_baseline)"
                    else
                        fail "zpkg sources changed since $integrity_baseline ($changed_files) but CalVer is still $calver; bump utils/zpkg/CMakeLists.txt and packaging/arch/PKGBUILD"
                    fi
                elif ! calver_not_future "$calver"; then
                    fail "zpkg CalVer $calver is ahead of release date $expected_date"
                else
                    pass "zpkg CalVer bumped $baseline_calver -> $calver (sources changed since $integrity_baseline)"
                fi
            elif [ -n "$expected_date" ] && [ -z "$explicit_baseline_err" ]; then
                if [ "$calver" != "$expected_date" ]; then
                    fail "zpkg CalVer $calver is not the release date $expected_date (no prior release baseline to prove sources are unchanged)"
                else
                    pass "zpkg CalVer matches the release date $expected_date"
                fi
            fi
        fi

        if [ -n "$zpkg_bin" ]; then
            if ! report=$("$zpkg_bin" --version 2>/dev/null); then
                fail "cannot run $zpkg_bin --version"
            elif [[ $report != "zpkg $calver "* ]]; then
                fail "the shipped zpkg reports '$report', expected 'zpkg $calver ...'"
            else
                pass "shipped zpkg reports $report"
            fi
            if [ -n "$assets" ]; then
                # Exercise the real verification path with only the pinned key.
                # The key is baked into zpkg, so a fresh store verifies with no
                # `key add`; an explicit `key add` of the same key still works.
                store=$(mktemp -d)
                if ZHLN_ROOT="$store" "$zpkg_bin" verify "$assets" \
                        --require-checksums --require-signatures >/dev/null 2>&1; then
                    pass "built-in pinned key verifies every published archive through zpkg itself"
                else
                    fail "zpkg verify refused $assets with only the built-in pinned key trusted"
                fi
                if ZHLN_ROOT="$store" "$zpkg_bin" key add \
                        "$repo/packaging/keys/zahlen-release.pub" --name "release check" >/dev/null 2>&1 &&
                   ZHLN_ROOT="$store" "$zpkg_bin" verify "$assets" \
                        --require-checksums --require-signatures >/dev/null 2>&1; then
                    pass "pinned key verifies every published archive through zpkg itself"
                else
                    fail "zpkg verify refused $assets with only the pinned key trusted"
                fi
                rm -rf "$store"
            fi
        fi
    fi
fi

if [ "${#problems[@]}" -ne 0 ]; then
    for problem in "${problems[@]}"; do
        printf 'STALE: %s\n' "$problem" >&2
    done
    printf '\n%d consistency check(s) failed\n' "${#problems[@]}" >&2
    exit 1
fi
printf '\nrelease is internally consistent\n'
