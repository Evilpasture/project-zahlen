#!/usr/bin/env python3
"""Offline CLI acceptance tests; real packages and signed local indexes."""
import base64
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

binary = str(Path(sys.argv[1]).resolve())
openssl = sys.argv[2] if len(sys.argv) > 2 else None

with tempfile.TemporaryDirectory(prefix="zahlen-cli-") as tmp:
    root = Path(tmp)
    env = dict(os.environ, ZHLN_ROOT=str(root / "store"))

    def run(*args, code=0, contains=None):
        result = subprocess.run([binary, *map(str, args)], env=env,
                                capture_output=True, text=True, timeout=20)
        assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
        if contains:
            assert contains in result.stdout + result.stderr, (args, result.stdout, result.stderr)
        return result.stdout

    # One help text, whatever asked for it.
    usage = run(contains="Usage: zahlen")
    assert run("install", "--help") == usage
    assert run("help", "install") == usage
    assert run("--help") == usage
    assert "--only <a,b,...>" in usage and "--from" not in usage
    run("instal", code=2, contains="unknown command")
    for args in [("install", "--require-signaturs"),
                 ("sync", "--bogus"),
                 ("install", "--require-signatures=no"),
                 ("list", "--from", "local"),
                 ("install", "--from"),
                 ("install", "--only="),
                 ("install", "--from", "local", "--from", "other")]:
        run(*args, code=2)
    # Usage failures must not create a store.
    assert not (root / "store").exists()
    # The official key is baked into zahlen at build time, so a fresh store
    # already lists it and install no longer stops at the trust-store gate.
    # A build with -DZAHLEN_CLI_BUILTIN_RELEASE_KEY=OFF keeps the old gate.
    listed = run("key", "list")
    if "official (built-in)" in listed:
        assert "no trusted keys" not in listed, listed
    else:
        run("install", code=1, contains="zahlen key add")
        run("install", "application", code=1, contains="zahlen key add")
        run("install", "application", "image", code=1, contains="zahlen key add")
    run("install", "application", "--only", "image", code=2, contains="not both")
    run("install", "application", "--version", "../bad", code=2, contains="invalid release tag")
    run("install", "application", "--from", "local", "--version", "v1", code=2)
    run("install", "./missing.tar.gz", code=1)
    # sync is a store command: no active toolchain is a clear refusal, and
    # --version only makes sense for the built-in official source.
    run("sync", "--dry-run", code=1, contains="nothing is active")
    run("sync", "--dry-run", "--from", "local", "--version", "v1", code=2,
        contains="omit --from")

    published = root / "published"
    published.mkdir()
    toolchain = "0.1.0-cli-x86_64-release"
    metadata = dict(format=1, id=toolchain, version="0.1.0", commit="abc1234",
                    compiler="GNU", compiler_version="16.2.0", processor="x86_64",
                    profile="release", abi="deadbeef")
    for component, dependencies in [("Engine", []), ("Application", ["zahlen-engine"]), ("Image", [])]:
        package = "zahlen-" + component.lower()
        manifest = dict(format=1, package=package, component=component,
                        toolchain=toolchain, profile="release", requires=dependencies,
                        provides=["Zahlen::" + component])
        with tarfile.open(published / (package + ".tar.gz"), "w:gz") as archive:
            for name, data in {
                "usr/share/zahlen/toolchain.json": json.dumps(metadata),
                "usr/share/zahlen/manifests/" + package + ".json": json.dumps(manifest),
                "usr/lib/" + package + ".txt": "fixture\n",
            }.items():
                data = data.encode()
                member = tarfile.TarInfo(name)
                member.size = len(data)
                archive.addfile(member, io.BytesIO(data))
    run("index", published, "--out", published / "index.json")
    run("remote", "add", "official", published, code=1, contains="built-in")
    run("remote", "add", "local", published)
    # Shorthand is signed by default, even for a configured local remote.
    run("install", "application", "--from", "local", code=1, contains="unsigned index")
    assert not (root / "store/store" / toolchain).exists()

    if openssl:
        def crypto(*args):
            return subprocess.check_output([openssl, *map(str, args)], stderr=subprocess.DEVNULL)

        private = root / "private.pem"
        crypto("genpkey", "-algorithm", "ed25519", "-out", private)
        public = crypto("pkey", "-in", private, "-pubout", "-outform", "DER")[-32:]
        fingerprint = hashlib.sha256(public).hexdigest()[:32]
        key = root / "key.pub"
        key.write_bytes(base64.b64encode(public) + b"\n")
        signature = root / "signature.bin"
        crypto("pkeyutl", "-sign", "-inkey", private, "-rawin", "-in", published / "index.json", "-out", signature)
        (published / "index.json.ed25519").write_text(fingerprint + " " + base64.b64encode(signature.read_bytes()).decode() + "\n")
        run("install", "application", "--from", "local", code=1, contains="no trusted signature")
        run("key", "add", key)
        # Fixture has no ZahlenToolchain.cmake, so hint falls back to CMAKE_PREFIX_PATH.
        run("install", "application", "--from=local", contains="-DCMAKE_PREFIX_PATH=")
        # sync derives its package set from the store, never from argv; the dry
        # run must never reach the remote.
        dry = run("sync", "--dry-run", "--from", "local")
        assert "would install zahlen-engine" in dry, dry
        assert "dry run:" in dry, dry
        manifests = root / "store/store" / toolchain / "usr/share/zahlen/manifests"
        assert sorted(p.name for p in manifests.iterdir()) == ["zahlen-application.json", "zahlen-engine.json"]
        prefix = run("prefix").strip()
        run("install", "application", "--from", "local", contains="Already installed:")
        assert run("prefix").strip() == prefix
        assert run("install", "application", "--from", "local", "--quiet") == ""
        run("install", "application", "image", "--from", "local")
        assert (manifests / "zahlen-image.json").exists()
        # Unknown selection and tampered signed metadata remain errors.
        run("install", "typo", "--from", "local", code=1, contains="nothing matching")
        index = published / "index.json"
        index.write_text(index.read_text() + " ")
        run("install", "application", "--from", "local", code=1, contains="does not verify")

    # Existing bare remote and remote:component forms keep working for unsigned
    # developer fixtures. They are not the secure release shortcut.
    (published / "index.json.ed25519").unlink(missing_ok=True)
    run("install", "local")
    run("install", "local:application")
    run("install", published)

    # Unrelated project directory (e.g. ./assets) must not shadow bare component names,
    # while explicit ./assets still fails as a local directory path.
    game_dir = root / "game"
    (game_dir / "assets").mkdir(parents=True)
    (game_dir / "assets" / "scene.gltf").write_text("{}")

    def run_cwd(cwd, *args, code=0, contains=None):
        result = subprocess.run([binary, *map(str, args)], cwd=cwd, env=env,
                                capture_output=True, text=True, timeout=20)
        assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
        if contains:
            assert contains in result.stdout + result.stderr, (args, result.stdout, result.stderr)
        return result.stdout + result.stderr

    run_cwd(game_dir, "install", "./assets", code=1,
            contains="no zahlen-*.tar.{gz,zst} archives in ./assets")
    # Offline check: bare "assets" resolves to official: (not ./assets/), hitting the tag validator.
    run_cwd(game_dir, "install", "assets", "--version", "../bad", code=2,
            contains="invalid release tag")

    # Bare local directory that *does* contain packages still installs locally.
    run_cwd(root, "install", "published")

    # With ZahlenToolchain.cmake present, install/sync/list prefer --toolchain=...
    # and sync --activate skips the premature "(unchanged;" line.
    if openssl:
        v2_dir = root / "published_v2"
        v2_dir.mkdir()
        tc2 = "0.2.0-cli-x86_64-release"
        meta2 = dict(format=1, id=tc2, version="0.2.0", commit="def5678",
                     compiler="GNU", compiler_version="16.2.0", processor="x86_64",
                     profile="release", abi="cafebabe")
        for component, deps in [("Engine", []), ("Assets", ["zahlen-engine"]),
                                ("Application", ["zahlen-engine", "zahlen-assets"])]:
            pkg = "zahlen-" + component.lower()
            manifest = dict(format=1, package=pkg, component=component,
                            toolchain=tc2, profile="release", requires=deps,
                            provides=["Zahlen::" + component])
            entries = {
                "usr/share/zahlen/toolchain.json": json.dumps(meta2),
                "usr/share/zahlen/manifests/" + pkg + ".json": json.dumps(manifest),
                "usr/lib/" + pkg + ".txt": "fixture\n",
            }
            if component == "Engine":
                entries["usr/share/zahlen/ZahlenToolchain.cmake"] = "# test toolchain\n"
            with tarfile.open(v2_dir / (pkg + ".tar.gz"), "w:gz") as archive:
                for name, data in entries.items():
                    raw = data.encode()
                    info = tarfile.TarInfo(name)
                    info.size = len(raw)
                    archive.addfile(info, io.BytesIO(raw))
        run("index", v2_dir, "--out", v2_dir / "index.json")
        sig2 = root / "signature2.bin"
        crypto("pkeyutl", "-sign", "-inkey", private, "-rawin", "-in", v2_dir / "index.json", "-out", sig2)
        (v2_dir / "index.json.ed25519").write_text(fingerprint + " " + base64.b64encode(sig2.read_bytes()).decode() + "\n")
        run("remote", "add", "v2", v2_dir)
        hint_out = run("install", "application", "--from=v2", contains="--toolchain=")
        assert "zahlen-assets" in hint_out, hint_out
        sync_out = run("sync", "--from=v2", "--activate", contains="--toolchain=")
        assert "(unchanged;" not in sync_out, sync_out
        run("list", contains="* active. Toolchain:")
        # Bare component name matching ./assets also resolves against a remote with --from.
        run_cwd(game_dir, "install", "assets", "--from=v2", contains="zahlen-assets")


        # Project orchestration (zahlen.toml / zahlen.lock / Jakob's Law verbs).
        proj_dir = root / "my-proj"
        proj_dir.mkdir()
        (proj_dir / "assets").mkdir()
        (proj_dir / "assets" / "hello.txt").write_text("hi")
        run_cwd(proj_dir, "init", contains="initialized my-proj")
        toml_text = (proj_dir / "zahlen.toml").read_text()
        assert 'name = "my-proj"' in toml_text and 'assets = ["assets"]' in toml_text, toml_text
        assert ".zahlen/" in (proj_dir / ".gitignore").read_text()
        # `zahlen add assets` inside a directory with ./assets/ adds the package cleanly.
        run_cwd(proj_dir, "add", "assets", "--offline", contains="zahlen.lock")
        lock_text = (proj_dir / "zahlen.lock").read_text()
        assert 'name = "zahlen-application"' in lock_text and 'name = "zahlen-assets"' in lock_text, lock_text
        # Context-aware `zahlen sync` locks the project rather than hitting a remote.
        run_cwd(proj_dir, "sync", "--offline", contains="locked 3 package(s)")
        # Context-aware `zahlen remove` removes the dependency from zahlen.toml and zahlen.lock.
        run_cwd(proj_dir, "remove", "assets", "--offline", contains="locked")
        # `zahlen toolchain list` reaches the global toolchain store even inside a project.
        run_cwd(proj_dir, "toolchain", "list", contains="* active. Toolchain:")
        # `zahlen clean` succeeds cleanly even when .zahlen/ does not exist yet.
        run_cwd(proj_dir, "clean", contains="nothing to clean")
        # Configure-stamp regression test: second `zahlen build` skips cmake configure
        # until extra cmake args, env, or `--clean` change.
        if os.name == "posix":
            stamp_proj = root / "stamp-proj"
            stamp_proj.mkdir()
            (stamp_proj / "main.cpp").write_text("int main() { return 0; }\n")
            run_cwd(stamp_proj, "init", contains="initialized stamp-proj")
            fake_bin = root / "fake-bin"
            fake_bin.mkdir()
            log_file = root / "cmake-calls.log"
            fake_cmake = fake_bin / "cmake"
            fake_cmake.write_text(
                "#!/bin/sh\n"
                f'echo "$@" >> "{log_file}"\n'
                'prev=""\n'
                'bdir=""\n'
                'for arg in "$@"; do\n'
                '  if [ "$prev" = "-B" ]; then bdir="$arg"; fi\n'
                '  prev="$arg"\n'
                'done\n'
                'if [ -n "$bdir" ]; then\n'
                '  mkdir -p "$bdir"\n'
                '  touch "$bdir/CMakeCache.txt" "$bdir/build.ninja"\n'
                'fi\n'
                'exit 0\n'
            )
            fake_cmake.chmod(0o755)
            fake_env = dict(env)
            fake_env["PATH"] = str(fake_bin) + os.pathsep + fake_env.get("PATH", "")
            for extra in ([], [], ["--", "-DFOO=1"], ["--clean"], []):
                r = subprocess.run([binary, "build", "--offline", *extra], cwd=stamp_proj, env=fake_env,
                                   capture_output=True, text=True, timeout=20)
                assert r.returncode == 0, (extra, r.returncode, r.stdout, r.stderr)
            cfg_calls = [l for l in log_file.read_text().splitlines() if l.startswith("-S ")]
            # 1st build configures; 2nd skips; 3rd (-DFOO=1) reconfigures; 4th (--clean) reconfigures;
            # 5th matches the clean build's args and skips again (3 configures total).
            assert len(cfg_calls) == 3, cfg_calls
            # Changing CXX triggers reconfigure (4th); repeating with the same CXX skips (stays 4).
            alt_env = dict(fake_env, CXX="g++-alt")
            for _ in range(2):
                r = subprocess.run([binary, "build", "--offline"], cwd=stamp_proj, env=alt_env,
                                   capture_output=True, text=True, timeout=20)
                assert r.returncode == 0, (r.stdout, r.stderr)
            cfg_calls = [l for l in log_file.read_text().splitlines() if l.startswith("-S ")]
            assert len(cfg_calls) == 4, cfg_calls
            # Adding, editing, and removing zahlen.cmake each trigger a reconfigure; repeating skips.
            hook_file = stamp_proj / "zahlen.cmake"
            hook_file.write_text("# v1\n")
            for _ in range(2):
                r = subprocess.run([binary, "build", "--offline"], cwd=stamp_proj, env=fake_env,
                                   capture_output=True, text=True, timeout=20)
                assert r.returncode == 0, (r.stdout, r.stderr)
            cfg_calls = [l for l in log_file.read_text().splitlines() if l.startswith("-S ")]
            assert len(cfg_calls) == 5, cfg_calls
            hook_file.write_text("# v2\n")
            r = subprocess.run([binary, "build", "--offline"], cwd=stamp_proj, env=fake_env,
                               capture_output=True, text=True, timeout=20)
            assert r.returncode == 0, (r.stdout, r.stderr)
            cfg_calls = [l for l in log_file.read_text().splitlines() if l.startswith("-S ")]
            assert len(cfg_calls) == 6, cfg_calls
            hook_file.unlink()
            r = subprocess.run([binary, "build", "--offline"], cwd=stamp_proj, env=fake_env,
                               capture_output=True, text=True, timeout=20)
            assert r.returncode == 0, (r.stdout, r.stderr)
            cfg_calls = [l for l in log_file.read_text().splitlines() if l.startswith("-S ")]
            assert len(cfg_calls) == 7, cfg_calls
            # Custom -DCMAKE_TOOLCHAIN_FILE suppresses --toolchain= and merges -DCMAKE_PREFIX_PATH=.
            r = subprocess.run([binary, "build", "--offline", "--",
                                "-DCMAKE_TOOLCHAIN_FILE=/opt/custom.cmake",
                                "-DCMAKE_PREFIX_PATH=/opt/sysdeps"],
                               cwd=stamp_proj, env=fake_env, capture_output=True, text=True, timeout=20)
            assert r.returncode == 0, (r.stdout, r.stderr)
            last_cfg = [l for l in log_file.read_text().splitlines() if l.startswith("-S ")][-1]
            assert "--toolchain=" not in last_cfg, last_cfg
            assert "-DCMAKE_TOOLCHAIN_FILE=/opt/custom.cmake" in last_cfg, last_cfg
            assert "/opt/sysdeps" in last_cfg and last_cfg.count("-DCMAKE_PREFIX_PATH=") == 1, last_cfg

        # Escape hatch: refusing second init without --force.
        run_cwd(proj_dir, "init", code=1, contains="already exists")

        # Plugin scaffolding, build artifact generation, and refusing `run`.
        plugin_dir = root / "my-fx"
        plugin_dir.mkdir()
        run_cwd(plugin_dir, "init", "--plugin", "my-fx", contains="initialized my-fx")
        assert (plugin_dir / "src" / "plugin.cpp").is_file()
        plugin_toml = (plugin_dir / "zahlen.toml").read_text()
        assert 'kind = "plugin"' in plugin_toml, plugin_toml
        assert "[plugin]" in plugin_toml and 'name = "my_fx"' in plugin_toml, plugin_toml
        assert '"engine" = "*"' in plugin_toml, plugin_toml
        plugin_src = (plugin_dir / "src" / "plugin.cpp").read_text()
        assert "CreateAppLayerRaw" in plugin_src and "EntryPointWitness" in plugin_src, plugin_src
        run_cwd(plugin_dir, "run", code=1, contains="cannot run a plugin project directly")

        if os.name == "posix":
            fake_env_p = dict(env)
            fake_env_p["PATH"] = str(fake_bin) + os.pathsep + fake_env_p.get("PATH", "")
            log_file.write_text("")
            r = subprocess.run([binary, "build", "--offline"], cwd=plugin_dir, env=fake_env_p,
                               capture_output=True, text=True, timeout=20)
            assert r.returncode == 0, (r.returncode, r.stdout, r.stderr)
            gen_dir = plugin_dir / ".zahlen" / "generated"
            assert not (gen_dir / "zahlen_plugin.map").exists()
            mf_text = (gen_dir / "zahlen_plugin_my_fx.manifest.toml").read_text()
            assert 'name = "my_fx"' in mf_text and 'library = "zahlen_plugin_my_fx"' in mf_text, mf_text
            cm_text = (gen_dir / "CMakeLists.txt").read_text()
            assert "add_library(zahlen_plugin_my_fx SHARED" in cm_text, cm_text
            assert "LINKER:--exclude-libs,ALL" in cm_text, cm_text
            assert "--version-script" not in cm_text, cm_text
            assert "zahlen_plugin.map" not in cm_text, cm_text
            assert "_ZN4" not in cm_text, cm_text
            assert "libzahlen_engine.so" not in cm_text, cm_text
            assert "add_executable(" not in cm_text, cm_text
            cfg_calls = [l for l in log_file.read_text().splitlines() if l.startswith("-S ")]
            assert len(cfg_calls) == 1, cfg_calls
            # Editing [plugin] metadata rewrites the companion manifest and triggers reconfigure.
            (plugin_dir / "zahlen.toml").write_text(
                plugin_toml.replace('api = 1\n', 'api = 1\ndescription = "updated"\n')
            )
            r = subprocess.run([binary, "build", "--offline"], cwd=plugin_dir, env=fake_env_p,
                               capture_output=True, text=True, timeout=20)
            assert r.returncode == 0, (r.returncode, r.stdout, r.stderr)
            assert 'description = "updated"' in (gen_dir / "zahlen_plugin_my_fx.manifest.toml").read_text()
            cfg_calls = [l for l in log_file.read_text().splitlines() if l.startswith("-S ")]
            assert len(cfg_calls) == 2, cfg_calls

print("PASS: zahlen CLI")
