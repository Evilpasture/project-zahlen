#!/usr/bin/env python3
# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject optional layers that reach past the capability boundary.

``include/`` is the engine's API and the capability facades on ``Engine`` are
what it hands out. An optional layer -- ``extensions/``, ``plugins/``,
``gameplay/``, ``samples/``, ``app/``, ``utils/`` -- consumes that API. It must
not reach the objects behind the facades, because holding one is how a consumer
becomes a second owner of engine state.

What is checked, and why each one is a door rather than a style preference:

1. **The internal asset-cache header.** ``<Zahlen/Engine/AssetManager.hpp>``
   declares the cache and, with it, the cooked container/pak formats and the
   mount/load verbs. A consumer that includes it can mount a pak the engine is
   already using and evict prefabs out from under a live scene. The capability
   is ``Engine::Assets()``; the cook formats belong to a build-tree tool.

2. **The removed engine accessors.** ``GetPlatformHost``, ``GetWindow``,
   ``GetInternalRegistry``, ``GetUpdateGraph`` and ``GetRenderGraph`` are
   private now, so a consumer naming one does not compile -- but the name coming
   back in a diff is the moment to ask why, not after the build breaks. The
   capability spellings are ``Engine::Host()``, ``Engine::Entities()`` and a
   module's ``addGraphSystems``.

3. **An internal service as a system parameter.** ``ECS::Res<AssetManager>``,
   ``ECS::Res<RenderContext>`` and their siblings ask a graph for the object the
   bundle deliberately withholds. ``SystemGraph``'s resolver already fails the
   build for these (see ``IsWithheldService``); this check reports the same
   mistake where it is written, with the capability to use instead.

Deliberately *not* checked: ``Module``, ``SystemGraph``, ``EntityCommandBuffer``,
``Entities`` and ``Query``. Those are the sanctioned extension surface -- a
module is what an optional layer installs, a graph is what it adds systems to,
and a command buffer is an ordinary system parameter. The public headers
themselves are likewise out of scope: they are the API, and a forward
declaration in one is how a header names a type it does not use.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

REPOSITORY_ROOT = Path(__file__).resolve().parent.parent

CONSUMER_ROOTS = ("extensions", "plugins", "gameplay", "samples", "app", "utils")

SOURCE_SUFFIXES = frozenset({".h", ".hpp", ".hh", ".hxx", ".inl", ".ipp", ".cpp", ".cc", ".cxx", ".cppm", ".ixx"})

SKIP_DIR_NAMES = frozenset({".git", "build", "target", "__pycache__", ".cache", "node_modules", "extern", "third_party"})

# Completed COM host ports are not allowed to regress to native facades. The
# explicit set grows as plugin/extension ports land; remaining native targets
# are not silently counted as migrated.
COM_HOST_PORTS = frozenset({
    "extensions/CharacterController/CharacterController.hpp", "extensions/CharacterController/CharacterController.cpp",
    "extensions/Animation/Animator.hpp", "extensions/Animation/Animator.cpp",
    "extensions/Console/Debugger.cpp", "extensions/Console/Debugger.hpp",
    "extensions/Scripting/ECSBridge.cpp", "extensions/Scripting/ECSBridge.hpp",
    "extensions/Scripting/ComponentAccess.hpp", "extensions/Scripting/ValueTypes.hpp",
    "extensions/Editor/GUI.cpp", "extensions/Editor/GUI.hpp",
    "utils/editor/main.cpp", "utils/editor/Session.cpp", "utils/editor/Session.hpp",
    "extensions/CharacterController/CharacterControllerPlugin.cpp",
    "extensions/Animation/AnimationPlugin.cpp",
    "utils/scene/main.cpp", "utils/scene/TerrainDiagnostic.hpp", "gameplay/FallbackScene/FallbackScene.cpp", "gameplay/FallbackScene/FallbackScene.hpp",
    "extensions/Terrain/Terrain.hpp", "extensions/Terrain/Terrain.cpp",
    "extensions/Terrain/Geometry.hpp", "extensions/Terrain/Geometry.cpp",
    "extensions/Terrain/TerrainPlugin.cpp",
    "extensions/VFX/CombatFX.hpp", "extensions/VFX/CombatFX.cpp",
    "extensions/VFX/Explosion.hpp", "extensions/VFX/Explosion.cpp",
    "extensions/VFX/Lightning.hpp", "extensions/VFX/Lightning.cpp",
    "extensions/VFX/VFXPlugin.cpp",
    "gameplay/Interaction/InteractionPlugin.cpp",
    "extensions/FreeCam/FreeCam.cpp", "extensions/FreeCam/FreeCam.hpp", "extensions/FreeCam/FreeCamPlugin.cpp",
    "extensions/Screenshot/Screenshot.cpp", "extensions/Screenshot/Screenshot.hpp", "extensions/Screenshot/ScreenshotPlugin.cpp",
    "extensions/net/HTTP/Types.hpp", "extensions/net/HTTP/IHTTPClient.hpp", "extensions/net/HTTP/HTTPPlugin.cpp",
    "extensions/net/Discord/PresenceTypes.hpp", "extensions/net/Discord/IPresenceClient.hpp", "extensions/net/Discord/DiscordPlugin.cpp",
    "extensions/UI/GUI.hpp", "extensions/UI/Context.cpp", "extensions/UI/FontLoader.hpp", "extensions/UI/FontLoader.cpp",
    "extensions/UI/Host.hpp", "extensions/UI/Host.cpp", "extensions/UI/Tree.hpp", "extensions/UI/Tree.cpp",
    "extensions/Camera/Target.cpp", "extensions/Camera/Target.hpp",
    "utils/scene/SceneDocument.cpp", "utils/scene/SceneDocument.hpp",
    "plugins/Scene/Scene.cpp", "plugins/Scene/Scene.hpp",
    "plugins/Scene/ISceneService.hpp", "plugins/Scene/ScenePlugin.cpp",
    "plugins/BSP/Scene.cpp", "plugins/BSP/Scene.hpp",
    "plugins/Scene/Fields.hpp", "plugins/Scene/Extraction.hpp",
    "app/Application.cpp", "app/ApplicationCLI.cpp", "app/ApplicationPlugins.cpp",
    "app/HostRunner.cpp", "app/HostRunnerCLI.cpp",
    "app/exec/Cube.cpp", "app/exec/main.cpp", "app/exec/UIEditor.cpp",
    "app/include/App/App.hpp", "app/include/App/HostRunner.hpp",
    "app/include/App/Zahlen.hpp", "plugins/Fonts/Fonts.cpp", "plugins/Fonts/Fonts.hpp",
    "plugins/BSP/StudioModelAssets.cpp", "plugins/BSP/StudioModelAssets.hpp",
    "plugins/BSP/StudioMaterial.hpp", "plugins/BSP/VMTLighting.cpp", "plugins/BSP/VMTLighting.hpp",
    "plugins/BSP/SourceVFS.cpp", "plugins/BSP/SourceVFS.hpp",
    "plugins/BSP/Assets.cpp", "plugins/BSP/Assets.hpp", "plugins/BSP/Material.hpp",
    "plugins/BSP/Preparation.cpp", "plugins/BSP/Preparation.hpp",
    "plugins/BSP/PluginOptions.hpp", "plugins/BSP/BSPPlugin.cpp",
    "plugins/BSP/AssetUpload.hpp", "plugins/BSP/SourceAsset.hpp",
    "plugins/glTF/Document.cpp", "plugins/glTF/Document.hpp",
    "plugins/glTF/Assets.cpp", "plugins/glTF/Assets.hpp", "plugins/glTF/Options.hpp",
    "plugins/glTF/GLTFPlugin.cpp",
    "plugins/Assets/Cache.hpp", "plugins/Assets/Library.hpp", "plugins/Assets/Library.cpp",
    "plugins/Assets/Manager.hpp", "plugins/Assets/Manager.cpp", "plugins/Assets/AssetsPlugin.cpp",
    "plugins/Assets/EnvironmentSync.hpp", "plugins/Assets/EnvironmentSync.cpp", "plugins/Assets/ModelPrefab.hpp",
    "plugins/Assets/PrefabFactory.hpp", "plugins/Assets/PrefabFactory.cpp", "plugins/Assets/PrefabSpawnParams.hpp",
    "plugins/Assets/SceneResourceCache.hpp", "plugins/Assets/SceneResourceCache.cpp",
    "plugins/Assets/TextureCache.hpp", "plugins/Assets/TextureCache.cpp",
    "plugins/SVG/Types.hpp", "plugins/SVG/ISVGRasterizer.hpp", "plugins/SVG/SVGPlugin.cpp",
})
NATIVE_HOST_HEADER = re.compile(r"^(?:FreeCam/NativeFreeCam\.hpp|Camera/NativeTargetCamera\.hpp|CharacterController/(?:NativeCharacterController|CharacterMovement|PlayerInput)\.hpp|NativeHostUI/|Scene/NativeScene\.hpp|NativeSceneDocument\.hpp|Zahlen/(?:Animation/Native[^/]*\.hpp|Engine/(?:Engine|ModelPrefab|PrefabFactory|FramePlan|GameModule|Scene)\.hpp|Engine/Capabilities/|ECS/(?:ECS|Inspection)\.hpp|Physics/Jolt\.hpp|Render/(?:Render|RenderContext)\.hpp|Window/(?:Window|PlatformHost)\.hpp))")

# The internal cache header, and the paths allowed to include it.
INTERNAL_HEADERS = {"engine/AssetManager.hpp": "IEngine::Services()->Query<IAssetLibrary>()"}
ALLOWED_INTERNAL_HEADER_INCLUDERS: set[str] = set()

# Removed accessors, and what replaces each.
REMOVED_ACCESSORS = {
    "GetPlatformHost": "Engine::Host()",
    "GetWindow": "Engine::Host()",
    "GetInternalRegistry": "Engine::Entities()",
    "GetUpdateGraph": "Module::addGraphSystems",
    "GetRenderGraph": "Module::addGraphSystems",
}

# A system parameter that asks for an object no bundle provides. PhysicsContext,
# RenderContext, AudioContext and SceneData are *not* here: they are members of
# SimServices/RenderServices, and a node in the owning graph resolves them by
# type on purpose. The cache is the one the bundles stopped carrying.
WITHHELD_PARAMETERS = {
    "AssetManager": "IEngine::Services()->Query<IAssetLibrary>()",
    "PlatformHost": "Engine::Host()",
}

# Known remaining graph access. Closing these is its own item -- each one is a
# synchronous system invocation from a host entry point, and each needs a
# supported way to run one system outside the frame before the call can be
# rewritten. Listed so the set cannot grow: a new one fails this check, and a
# fixed one should be deleted from here.
PENDING_GRAPH_ACCESS: set[tuple[str, str]] = set()

COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]')


def strip_comments(text: str) -> str:
    return COMMENT.sub(" ", text)


def line_of(text: str, pattern: re.Pattern[str]) -> int:
    match = pattern.search(text)
    if match is None:
        return 0
    return text.count("\n", 0, match.start()) + 1


def check_source(path: Path) -> list[str]:
    relative = path.relative_to(REPOSITORY_ROOT).as_posix()
    try:
        raw = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return []

    violations: list[str] = []

    # 1. The internal cache header.
    for line_number, line in enumerate(raw.splitlines(), start=1):
        match = INCLUDE.search(line)
        if match is None:
            continue
        header = match.group(1)
        if relative in COM_HOST_PORTS and NATIVE_HOST_HEADER.search(header):
            violations.append(f"{relative}:{line_number}: migrated COM host includes native header <{header}>")
        if header in INTERNAL_HEADERS and relative not in ALLOWED_INTERNAL_HEADER_INCLUDERS:
            violations.append(f"{relative}:{line_number}: includes <{header}>; use {INTERNAL_HEADERS[header]} instead")
        if re.match(r"^(?:Engine|ECS|Render|Physics|Audio|Window|Presentation|engine|ecs|render|physics|audio|window|filesystem|presentation)/", header) or header.startswith("Vulkan/") or (header.startswith("vulkan/") and not header.startswith("vulkan/vulkan")):
            if not (relative.startswith("utils/zshader/") and (header.startswith("Vulkan/") or header.startswith("vulkan/"))):
                violations.append(f"{relative}:{line_number}: consumer includes engine-private header <{header}>; use <Zahlen/COM/...> instead")
        if header.startswith("Jolt/"):
            violations.append(f"{relative}:{line_number}: consumer includes private <{header}>; Jolt is sealed inside libzahlen_engine.so")

    text = strip_comments(raw)

    if relative in COM_HOST_PORTS:
        native = re.compile(r"\bEngine\s*(?:[&*]|::)|\b(?:NativeHostUI|SetWindowDrawCallback|SetUICallback)\b")
        if native.search(text):
            violations.append(f"{relative}:{line_of(text, native)}: migrated host must use COM IEngine/capabilities and explicit UI submission")

    # 2. A removed accessor, called or declared.
    for accessor, replacement in REMOVED_ACCESSORS.items():
        pattern = re.compile(rf"(?<![\w]){accessor}\s*\(")
        if pattern.search(text) and (relative, accessor) not in PENDING_GRAPH_ACCESS:
            violations.append(f"{relative}:{line_of(text, pattern)}: calls {accessor}(); use {replacement} instead")

    # 3. An internal service as a system parameter.
    for name, replacement in WITHHELD_PARAMETERS.items():
        pattern = re.compile(rf"ECS::(?:Res|ResMut|Optional)\s*<\s*(?:const\s+)?{name}\s*&?\s*>")
        if pattern.search(text):
            violations.append(
                f"{relative}:{line_of(text, pattern)}: asks a graph for {name}; use {replacement} instead"
            )

    return violations


def main() -> int:
    if not any((REPOSITORY_ROOT / root).is_dir() for root in CONSUMER_ROOTS):
        print(f"ERROR: no consumer tree found under {REPOSITORY_ROOT}", file=sys.stderr)
        return 2

    violations: list[str] = []
    for root in CONSUMER_ROOTS:
        directory = REPOSITORY_ROOT / root
        if not directory.is_dir():
            continue
        for path in sorted(directory.rglob("*")):
            if not path.is_file() or path.suffix.lower() not in SOURCE_SUFFIXES:
                continue
            if SKIP_DIR_NAMES.intersection(path.parts):
                continue
            violations.extend(check_source(path))

    # Animation is optional. The dependency must never be reversed again by
    # putting evaluation, runtime components or installation into Engine.
    runtime_pattern = re.compile(r"(?:AnimationContext|AnimatorComponent|AnimatorControlComponent|TwoBone(?:IK|Chain|Component|Solver)|Animation::|IK::|[<\"](?:Zahlen/)?Animation/)")
    for root in ("src/Engine", "src/ECS", "include/Zahlen/Engine", "include/Zahlen/ECS"):
        for path in sorted((REPOSITORY_ROOT / root).rglob("*")):
            if not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
                continue
            text = strip_comments(path.read_text())
            if runtime_pattern.search(text):
                violations.append(f"{path.relative_to(REPOSITORY_ROOT)}: optional animation runtime belongs in extensions/Animation, not Engine")
    engine_cmake = (REPOSITORY_ROOT / "src/Engine/CMakeLists.txt").read_text()
    if re.search(r"(?:animation/|AnimationContext\.cpp|Animation/Context\.cpp|Animation/System\.cpp|TwoBoneIK\.cpp|zahlen_skeletal_animation)", engine_cmake):
        violations.append("src/Engine/CMakeLists.txt: Engine must not compile/link the optional animation runtime")

    if violations:
        print("Capability boundary violations:", file=sys.stderr)
        for violation in violations:
            print(f"  - {violation}", file=sys.stderr)
        print(
            "An optional layer talks to the engine through the capability on Engine, not through the object "
            "behind it. If the capability is missing an operation, add it there; if the caller is genuinely "
            "engine code, move it into src/ rather than widening the boundary.",
            file=sys.stderr,
        )
        return 1

    print("Capability boundary OK (consumers use capabilities; no internal service and no removed accessor).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
