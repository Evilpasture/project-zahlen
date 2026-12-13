// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Remote assets, end to end: fetch .glb files over HTTP, cache them on disk,
// import them, and put them on a turntable.
//
// At start-up the sample does two things in parallel, each on its own worker
// while the backdrop and the HUD come up:
//
//   * It fetches the asset the default points at -- Khronos' Damaged Helmet
//     from glTF-Sample-Assets, the model every other glTF viewer measures
//     itself against, and a hard one: a single mesh carrying the full
//     metallic-roughness set (base colour, normal, packed
//     occlusion/roughness/metallic, emissive) behind a node transform that
//     stands it upright. It is fetched at run time and never committed, which
//     is the point: the subject of this sample is the fetch, not the file. It
//     stays the CC-BY-NC material of the Khronos authors, and the cache
//     directory it lands in is outside the repository.
//   * It crawls the repository's Models/ tree into the HUD's model dropdown.
//     The crawl is a single call to the GitHub git-trees API (the recursive
//     tree listing of one branch), parsed with plugins/json, and every entry
//     that is a .glb under Models/ becomes one row. The crawl is a listing,
//     not a download: a model's bytes are fetched only when its row is picked
//     -- lazily -- and each one lands in the same disk cache as the default
//     asset, so a second run touches no network for anything already on disk.
//
// Three stages, each owned by the layer that knows about it:
//
//   1. extensions/net/RemoteAsset does the fetch. ZHLN::Remote::AsyncAssetFetcher owns
//      the download workers and their whole lifecycle -- the start, the
//      supersede, the reap, the publish, the join at destruction -- over
//      extensions/net/HTTP (synchronous on purpose: a worker calls it, the frame keeps
//      rendering, and the HUD counts the seconds). The disk cache is
//      ZHLN::Remote::DiskCache, under the engine's own cache directory
//      (ZHLN::FS::Paths::CacheDir() -- build/cache in a dev tree, the per-user
//      cache directory elsewhere, ZHLN_CACHE_DIR over both) as
//      http/<name>-<hash>.bin. A cached file has to pass its validator --
//      here the 12-byte GLB container check -- before it is trusted, so a
//      truncated download, or an HTML error page written by an earlier run, is
//      re-fetched instead of parsed.
//   2. extensions/net/GitHub does the crawl. ZHLN::GitHub::FetchTree is the single
//      git-trees API call and the JSON parse; this file only decides which
//      entries are rows (blobs under Models/ that are .glb) and what a row is
//      called.
//   3. plugins/glTF imports the bytes straight from memory
//      (GLTF::LoadGLBPrefabFromMemory, the call the inspector's drop handler
//      makes) and PrefabFactory::InstantiatePrefab spawns the parts.
//
// Picking a model that is already downloaded is a disk read, not a transfer:
// the cache check stays on the frame thread, and only the transfer gets its
// own worker. Picking another model while one is downloading retires the old
// transfer (its worker stops at the next candidate, though the cache file it
// finishes is kept) and starts the new one; each request's result lives in its
// own slot keyed by the id Request returned, so a superseded transfer can
// never land in the new request's state.
//
// The camera is a turntable rather than core's free-cam: left-drag orbits,
// right-drag pans, the wheel zooms, and the framing comes from the imported
// bounds transformed through the node hierarchy, so any asset lands in shot. The
// render settings are the other half of the sample -- MakeStudioSettings says
// what each knob does and why the numbers are what they are.
//
//   ./build/samples/RemoteGLBSample
//   ZHLN_REMOTE_GLB_FRAMES=300 ./build/samples/RemoteGLBSample --headless
//
// Environment:
//   ZHLN_REMOTE_GLB_URL=<url>     another .glb to fetch first. Self-contained
//                                 only: the in-memory importer cannot chase
//                                 external buffer or image URIs.
//   ZHLN_REMOTE_GLB_REFRESH=1     ignore the cache and fetch again
//   ZHLN_REMOTE_GLB_RTR=1         ray-traced reflections and sun shadow
//                                 (default off; MakeStudioSettings says why)
//   ZHLN_REMOTE_GLB_TIMEOUT=<s>   transfer budget, default 60
//   ZHLN_REMOTE_GLB_FRAMES=<n>    exit after n frames -- a headless smoke run
//   ZHLN_REMOTE_GLB_NO_CATALOG=1  skip the model-list crawl
//   ZHLN_REMOTE_GLB_REPO=<repo>   repository to crawl (default
//                                 KhronosGroup/glTF-Sample-Assets)
//   ZHLN_REMOTE_GLB_BRANCH=<b>    branch to crawl (default main)
//   GITHUB_TOKEN                  sent as a bearer on the crawl call; the
//                                 unauthenticated API budget is 60 calls/hour
//
// Keys: 1-4 quality tiers, 0 back to the hand-tuned studio look, F re-frame,
// G hide/show the floor, H hide/show the subject, S toggle screen-space
// reflections, R re-download, C re-crawl the model list.

#include <print>
#include <Animation/Context.hpp>
#include <FileSystem/Paths.hpp>
#include <cstdio>
#include <format>
#include <Animation/AnimationSystem.hpp>
#include <Animation/Animator.hpp>
#include <GitHub/GitHub.hpp>
#include <RemoteAsset/AsyncAssetFetcher.hpp>
#include <RemoteAsset/DiskCache.hpp>
#include <RemoteAsset/URLResolver.hpp>
#include <Signal/CrashHandler.hpp>
#include <Assets/AssetLibrary.hpp>
#include <Assets/AssetServices.hpp>
#include <Assets/SceneResourceCache.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/IActionContext.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/COM/IServiceRegistry.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <App/ConfigCli.hpp>
#include <Zahlen/Core/Platform.hpp>
#include <Zahlen/Core/String.hpp>
#include <Zahlen/Engine/Components.hpp>
#include <Zahlen/COM/ISceneResourceCache.hpp>
#include <Zahlen/Physics/PhysicsValues.hpp>
#include <Zahlen/Render/ResourceScope.hpp>
#include "PrimitiveEntity.hpp"
#include <Zahlen/ECS/Entity.hpp>
#include <Zahlen/Engine/Clock.hpp>
#include <UI/GUI.hpp>
#include <UI/HostUI.hpp>
#ifdef ZHLN_HAS_FONTS
#include <Fonts/Fonts.hpp>
#endif
#include <App/HostAssets.hpp>
#include <Zahlen/Input/Input.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <Zahlen/Math/Camera.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <Zahlen/Math/Quat.hpp>
#include <Zahlen/Math/Transform.hpp>
#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Vec4.hpp>
#include <App/QualityPresets.hpp>
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/Info.hpp>
#include <Zahlen/Threading/TaskSystem.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <glTF/GLTFAssets.hpp>
#include <glTF/GLTFDocument.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <Zahlen/COM/LoggerView.hpp>

namespace {

using ZHLN::FVec3;
using ZHLN::FVec4;

// ============================================================================
// WHAT TO FETCH
// ============================================================================

// The link a browser's address bar offers for a repository file is GitHub's HTML
// page *about* the file (/blob/); the file itself is the /raw/ redirect beside
// it. ZHLN::Remote::ResolveURL rewrites one into the other, so the URL below is
// the URL to paste rather than a second spelling to maintain.
inline constexpr std::string_view kDefaultAssetURL =
    "https://github.com/KhronosGroup/glTF-Sample-Assets/blob/main/Models/DamagedHelmet/glTF-Binary/DamagedHelmet.glb";

// The catalog: which repository the dropdown crawls. The tree listing is one
// call to the git trees API with recursive=1 -- the unauthenticated API budget
// is 60 calls/hour, and the crawl is exactly one call -- while the bytes
// themselves come from raw.githubusercontent.com, which is not API-metered.
// Both halves live in extensions/net/GitHub; the prefix below is this sample's filter:
// the rows it wants are the .glb files under Models/.
inline constexpr std::string_view kDefaultRepo    = "KhronosGroup/glTF-Sample-Assets";
inline constexpr std::string_view kDefaultBranch  = "main";
inline constexpr std::string_view kModelsPrefix   = "Models/";

inline constexpr uint32_t kFetchTimeout   = 60;
inline constexpr size_t   kMaxDetailChars = 400;

// ============================================================================
// THE LOOK
// ============================================================================

// The studio, in the units the shaders actually consume. blit.slang scales the
// HDR buffer by `exposure`, tonemaps with ACES and then grades, so every
// radiance number below is chosen against that one multiplier rather than in
// isolation: the sun is dim because the exposure is bright.
inline constexpr float kExposure        = 0.080f;
inline constexpr int   kTonemapperACES  = 1;      // blit.slang: 0 linear, 1 ACES, 2 Reinhard, 3 Neutral, 4 ACES Hill boost
inline constexpr float kBloomStrength   = 0.08f;  // was 0.15 — emissive bloom was bleeding into blur chain, oil-painting look
inline constexpr float kGlowIntensity   = 0.12f;  // was 0.22 — helmet emissive decals should not smear
inline constexpr float kContrast        = 1.03f;
inline constexpr float kSaturation      = 1.05f;
inline constexpr float kVignette        = 0.25f; // was 0.35 — even lighter, keep corners readable
inline constexpr float kVignettePower   = 1.10f;
inline constexpr float kAmbientExposure = 4.00f; // scales the baked SH fill *and* the sky gradient below

// A softbox gradient rather than a night sky. The IBL cube is baked once, at
// renderer init, from the engine's default sky, so a metal surface's environment
// has to come from what it can actually see: the screen-space reflection pass
// reads the lit buffer, and the gradient below is what fills it (and what a
// ray-traced reflection paints where its ray leaves the scene). This is the lever
// that makes brushed metal read as metal.
inline const FVec4 kSkyZenith {0.35f, 0.42f, 0.55f, 1.0f};
inline const FVec4 kSkyHorizon {0.90f, 0.92f, 0.96f, 1.0f};
inline const FVec4 kSkyGround {0.06f, 0.06f, 0.07f, 1.0f};

// Key light. Directional, so it needs no distance compensation.
inline constexpr float kSunIntensity = 60.0f;
inline const FVec3 kSunColor {1.00f, 0.97f, 0.92f};
inline const FVec3 kSunDirection {0.45f, 1.00f, 0.30f};

// Two point/spot fills, quoted per square metre of subject: a point light falls off
// as 1/(d^2 + 1) and the rig sits at a distance proportional to the subject's
// radius, so intensity scales with radius^2 to look the same on a helmet and on a
// car. At the helmet's ~0.5 m that is 25 and 40 — was 70/110 which blew the floor.
inline constexpr float kFillIntensityPerM2 = 100.0f;
inline constexpr float kRimIntensityPerM2  = 160.0f;
inline const FVec3 kFillColor {0.55f, 0.72f, 1.00f}; // cool, from the front-left
inline const FVec3 kRimColor {1.00f, 0.72f, 0.45f};  // warm, from behind-right

// Floor: dark and glossy enough to show SSR/RTR reflections without blowing out
// point-light specular. 0.22 was too sharp (blown highlights on RTX 3050),
// 0.45 killed reflections entirely (no floor reflection), 0.28 was VNDF
// (alpha=0.078) with 1 SPP sparkle like sparkling water. 0.03 is mirror tier
// (<0.04): warp-coherent full-res ray, no VNDF jitter, no half-res upsample,
// clean reflection. Keep dark color so mirror is not blown.
inline const FVec4 kFloorColor {0.08f, 0.09f, 0.11f, 1.0f};
inline constexpr float kFloorRoughness = 0.03f;
inline constexpr float kFloorExtent    = 5.0f; // wider to catch reflections at oblique angles

// Framing and feel of the turntable: the distance that puts the bounding sphere
// just inside the vertical field of view, times a margin so the subject does not
// touch the edge. Was 1.35 which at r=1.645 gave 5.36m and a tiny helmet.
inline constexpr float kFrameMargin    = 1.15f;
inline constexpr float kFollowRate     = 14.0f; // exponential settle for pan and zoom
inline constexpr float kOrbitSpeed     = 0.30f;
inline constexpr float kPanSpeed       = 0.0015f;
inline constexpr float kZoomSpeed      = 0.18f;
inline constexpr float kNearPlaneScale = 0.02f;

// HUD geometry. The camera ignores mouse input inside this strip, the way the
// glTF inspector ignores it inside its explorer panel.
inline constexpr float kPanelWidth   = 460.0f;
inline constexpr float kPanelMargin  = 16.0f;
inline constexpr float kPanelPadding = 14.0f;
// The dropdown's row is [label][field], and the orbit gate above is an x-only
// test, so the field must finish before the panel's right edge or a drag that
// starts on the field (or on the list floating under it, which shares its x)
// would orbit the subject. The 60 px is the label's advance at 15 px plus the
// row's gap, with room to spare.
inline constexpr float kDropdownLabelSpace = 60.0f;
inline constexpr float kFieldWidth         = kPanelWidth - (2.0f * kPanelPadding) - kDropdownLabelSpace;

// ============================================================================
// ENVIRONMENT
// ============================================================================

[[nodiscard]] auto EnvironmentString(const char* name, std::string_view fallback) -> std::string {
    const char* value = std::getenv(name);
    return (value != nullptr && value[0] != '\0') ? std::string(value) : std::string(fallback);
}

[[nodiscard]] auto EnvironmentFlag(const char* name) -> bool {
    const char* value = std::getenv(name);
    if (value == nullptr || value[0] == '\0') {
        return false;
    }
    const std::string_view text(value);
    return text != "0" && text != "false" && text != "FALSE" && text != "off" && text != "OFF";
}

[[nodiscard]] auto EnvironmentU32(const char* name, uint32_t fallback) -> uint32_t {
    const char* value = std::getenv(name);
    if (value == nullptr || value[0] == '\0') {
        return fallback;
    }
    char*          end    = nullptr;
    const unsigned parsed = static_cast<unsigned>(std::strtoul(value, &end, 10));
    return (end != value) ? static_cast<uint32_t>(parsed) : fallback;
}

// ============================================================================
// THE CATALOG
// ============================================================================

// One row of the model dropdown: where the model's bytes live and what to call
// it. `path` is repository-relative and "" for the synthetic row a URL that is
// not in the crawled repository gets; `url` is what gets fetched when the row
// is picked; `label` is what the dropdown draws, size included.
struct GLBEntry {
    std::string path;
    std::string url;
    std::string label;
    uint64_t    sizeBytes = 0;
};

enum class CatalogPhase : uint8_t { Idle, Loading, Ready, Failed };

// The crawl's own state. The worker fills `entries`, `count` and `detail` and
// stores the phase with release; the frame thread reads them only after an
// acquire load reports Ready or Failed, and the frame never starts a crawl
// while one is running (phase is Loading), so one release/acquire pair is the
// whole synchronisation. The frame's display copy of the list is SampleState's,
// not here: DrawHUD reads only that, so a re-crawl can replace `entries`
// underneath without the worker and the frame ever sharing a vector.
struct Catalog {
    std::string               repo;
    std::string               branch;
    std::vector<GLBEntry>     entries;
    std::string               detail;
    uint32_t                  count   = 0;
    std::atomic<CatalogPhase> phase {CatalogPhase::Idle};
    std::jthread              worker;
};

[[nodiscard]] auto FormatSize(uint64_t bytes) -> std::string {
    if (bytes >= (1024ULL * 1024ULL)) {
        return std::format("{:.1f} MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    }
    if (bytes >= 1024ULL) {
        return std::format("{:.0f} KB", static_cast<double>(bytes) / 1024.0);
    }
    return std::format("{} B", bytes);
}

// The model folder a path under Models/ belongs to: the first segment after
// the prefix.
[[nodiscard]] auto ModelFolder(std::string_view path) -> std::string {
    const size_t start = kModelsPrefix.size();
    const size_t slash = path.find('/', start);
    return (slash == std::string_view::npos) ? std::string(path.substr(start)) : std::string(path.substr(start, slash - start));
}

// The label a row gets: the model folder, unless the folder ships more than
// one .glb (ABeautifulGame has a Draco/KTX sibling, CarConcept a second cut),
// in which case the path under Models/ with only the .glb dropped is what
// separates the rows -- subfolder names alone could collide across models. The
// size rides on the label: the point of the list is that a pick happens before
// a download, so the cost of the pick is visible on the pick.
void BuildCatalogLabels(std::span<GLBEntry> entries) {
    std::vector<std::string> folders(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        folders[i] = ModelFolder(entries[i].path);
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        uint32_t siblings = 0;
        for (size_t j = 0; j < entries.size(); ++j) {
            if (folders[j] == folders[i]) {
                ++siblings;
            }
        }
        std::string name;
        if (siblings == 1) {
            name = folders[i];
        } else {
            // The path under Models/ without the .glb:
            // "ABeautifulGame/glTF-Binary-KTX-ETC1S-Draco/ABeautifulGame". Built
            // as a string, not a view: string::substr hands back a temporary a
            // view would dangle off.
            name = entries[i].path.substr(kModelsPrefix.size(), entries[i].path.size() - kModelsPrefix.size() - 4U);
        }
        entries[i].label = entries[i].sizeBytes > 0 ? std::format("{} ({})", name, FormatSize(entries[i].sizeBytes)) : name;
    }
}

// The head of a body for a failure line: the first @p n characters, with
// anything that is not printable ASCII -- a newline, a NUL, high-bit UTF-8 --
// replaced by a space, so the line stays one line and one message.
// The crawl: one API call, one JSON parse, a filter. The call and the parse
// live in extensions/net/GitHub -- ZHLN::GitHub::FetchTree is the whole mechanism,
// one transfer, one listing, one failure line -- and this worker is the
// sample's policy on top of it: which entries are rows, and what the rows
// are called. It runs on the catalog's own worker, in parallel with the
// first asset's download, because the frame should not wait for either.
void StartCatalogCrawl(Catalog& catalog, uint32_t timeoutSeconds) {
    catalog.detail.clear();
    catalog.phase.store(CatalogPhase::Loading, std::memory_order::release);

    // Unauthenticated the API budget is 60 calls/hour per address; a token is
    // 5000. One crawl is one call either way, but a flaky retry loop is not.
    const std::string token = EnvironmentString("GITHUB_TOKEN", "");

    catalog.worker = std::jthread([catalog = &catalog, token, timeoutSeconds](std::stop_token) -> void {
        const auto note = [catalog](std::string text) -> void {
            if (catalog->detail.size() >= kMaxDetailChars) {
                return;
            }
            if (!catalog->detail.empty()) {
                catalog->detail += "; ";
            }
            catalog->detail += std::move(text);
        };
        const auto fail = [catalog, &note](std::string text) -> void {
            note(std::move(text));
            catalog->phase.store(CatalogPhase::Failed, std::memory_order::release);
        };

        const ZHLN::GitHub::TreeResponse listing = ZHLN::GitHub::FetchTree(catalog->repo, catalog->branch, timeoutSeconds, token);
        if (!listing.ok) {
            fail(std::move(listing.detail));
            return;
        }
        if (listing.truncated) {
            note(listing.detail);
        }

        // The rows this sample wants: the blobs under Models/ that are .glb.
        // Each row's bytes come from the raw host, which is not API-metered --
        // the extra's RawURL is the spelling, and the path is the listing's
        // own, so no encoding is needed.
        std::vector<GLBEntry> found;
        for (const ZHLN::GitHub::TreeEntry& entry: listing.entries) {
            if ((entry.type != "blob") || !entry.path.starts_with(kModelsPrefix) || !entry.path.ends_with(".glb")) {
                continue;
            }
            GLBEntry row;
            row.path      = entry.path;
            row.url       = ZHLN::GitHub::RawURL(catalog->repo, catalog->branch, entry.path);
            row.sizeBytes = entry.sizeBytes;
            found.push_back(std::move(row));
        }

        // The listing already comes in repository order; sort anyway, because
        // a dropdown is for choosing and choosing wants a stable order.
        std::stable_sort(found.begin(), found.end(), [](const GLBEntry& a, const GLBEntry& b) -> bool { return a.path < b.path; });
        BuildCatalogLabels(found);
        if (found.empty() && catalog->detail.empty()) {
            note("no .glb under Models/");
        }

        // Read the size before the move: a moved-from vector is empty, which
        // would file the listing as failed with no detail.
        const uint32_t count = static_cast<uint32_t>(found.size());
        catalog->entries     = std::move(found);
        catalog->count       = count;
        catalog->phase.store(count > 0 ? CatalogPhase::Ready : CatalogPhase::Failed, std::memory_order::release);
    });
}

// ============================================================================
// THE SUBJECT
// ============================================================================

struct Subject {
    std::optional<ZHLN::GLTF::Document> document;
    ZHLN::GLTF::Asset         asset {};
    std::vector<ZHLN::Entity> instances {};
    FVec3                 center    = FVec3::Zero();
    FVec3                 boundsMin = FVec3::Zero();
    FVec3                 boundsMax = FVec3::Zero();
    float                     radius    = 1.0f;
    uint32_t                  triangles = 0;
    uint32_t                  textures  = 0;
    bool                      loaded    = false;
};

// A part's node transform, accumulated up the hierarchy -- the same product
// PrefabFactory::InstantiatePrefab places the part with, and the same walk
// ProceduralAnimationSample uses to estimate a character's bounds.
void ClearSubject(ZHLN::IEngine& engine, Subject& subject) {
    auto& entities = *engine.Entities();
    for (const ZHLN::Entity entity: subject.instances) {
        if (entity != ZHLN::Entity {} && entities.IsAlive(entity)) {
            entities.Despawn(entity);
        }
    }
    subject.instances.clear();
    if (subject.asset.ownsResources) {
        for (ZHLN::TextureID tex : subject.asset.textures) {
            if (tex != ZHLN::TextureID {}) engine.Graphics()->UnloadTexture(tex);
        }
    }
    subject.asset = {};
    subject.document.reset();
    subject.loaded = false;
}

// Downloaded bytes are self-contained GLBs, so the provider is only there for a
// document that names a sibling file; it is the host's, never the engine's.
auto ImportSubject(
    ZHLN::IEngine&            engine,
    const ZHLN::IAssetFileProvider& files,
    Subject&                       subject,
    std::span<const uint8_t>       bytes,
    std::string_view               virtualPath
) -> bool {
    auto doc = ZHLN::GLTF::Decode(bytes, virtualPath, {}, &files);
    if (!doc) {
        ZHLN::Log(engine.Logger(), "'{}' is not a glTF this importer can read; the previous subject stays on screen.", virtualPath);
        return false;
    }
    auto asset = ZHLN::GLTF::Upload(*engine.Services()->Query<ZHLN::IAssetLibrary>(), *engine.Graphics(), engine.Simulation(), *doc);
    if (!asset) {
        ZHLN::LoggerView{engine.Logger()}.Error("'{}' failed to upload; the previous subject stays on screen.", virtualPath);
        return false;
    }
    ClearSubject(engine, subject);

    subject.instances = engine.Services()->Query<ZHLN::IAssetLibrary>()->Instantiate(
        asset->hash,
        !doc->animations.empty() ? ZHLN::PrefabSpawnFlags::Animate : ZHLN::PrefabSpawnFlags::None
    );
    if (!doc->animations.empty() && !subject.instances.empty()) {
        engine.Entities()->Attach(subject.instances.front(), ZHLN::Animation::AnimatorComponent {.prefabAsset = ZHLN::AssetID {asset->hash}, .currentTrackIdx = 0, .currentLoop = true});
    }

    subject.boundsMin = FVec3(-1.0f, -1.0f, -1.0f);
    subject.boundsMax = FVec3(1.0f, 1.0f, 1.0f);
    if (const auto b = engine.Services()->Query<ZHLN::IAssetLibrary>()->GetPrefabBounds(asset->hash); b.HasValue() && b.Value().hasParts) { subject.boundsMin = b.Value().min; subject.boundsMax = b.Value().max; }
    subject.center = (subject.boundsMin + subject.boundsMax) * 0.5f;
    subject.radius = std::max((subject.boundsMax - subject.boundsMin).Length() * 0.5f, 0.01f);

    uint64_t triangles = 0;
    for (const ZHLN::GLTF::PartDocument& part : doc->parts) {
        if (part.primitive < doc->primitives.size()) {
            const auto& prim = doc->primitives[part.primitive];
            triangles += !prim.indices.empty() ? prim.indices.size() / 3U : prim.positions.size() / 3U;
        }
    }
    subject.triangles = static_cast<uint32_t>(triangles);
    subject.textures  = static_cast<uint32_t>(doc->textures.size());
    subject.document  = std::move(*doc);
    subject.asset     = std::move(*asset);
    subject.loaded    = true;
    ZHLN::Log(engine.Logger(), "Imported '{}': {} part(s), {} node(s), {} triangle(s), {} texture(s), centre ({:.3f}, {:.3f}, {:.3f}), radius {:.3f} m, {} instance(s).", virtualPath, subject.document->parts.size(), subject.document->nodes.size(), subject.triangles, subject.textures,
        subject.center.x, subject.center.y, subject.center.z, subject.radius, subject.instances.size());
    return true;
}

// ============================================================================
// THE STUDIO
// ============================================================================

struct Studio {
    ZHLN::Entity sun {};
    ZHLN::Entity fill {};
    ZHLN::Entity rim {};
    ZHLN::Entity floor {};
    bool         floorOn  = true;
    bool         ssrOn    = true;
    bool         subjectOn = true;
};

[[nodiscard]] auto MakeLight(
    ZHLN::IEngine& engine,
    std::string_view name,
    ZHLN::LightType  type,
    FVec3     position,
    FVec3     color,
    float            intensity,
    float            radius,
    float            range,
    FVec3     direction
) -> ZHLN::Entity {
    const ZHLN::Mat4x4 world = ZHLN::ComposeTransform(position, ZHLN::Quat::Identity(), FVec3::One());
    return engine.Entities()->Spawn(
        ZHLN::Components::NameComponent {.name = ZHLN::String64(name)},
        ZHLN::Components::TransformComponent {.position = position, .rotation = ZHLN::Quat::Identity(), .scale = FVec3::One()},
        ZHLN::Components::WorldTransformComponent {.world = world, .previous = world},
        ZHLN::Components::LightComponent {.type = type, .color = color, .intensity = intensity, .radius = radius, .direction = direction, .range = range}
    );
}

void ClearStudio(ZHLN::IEngine& engine, Studio& studio) {
    auto& entities = *engine.Entities();
    for (const ZHLN::Entity entity: {studio.sun, studio.fill, studio.rim, studio.floor}) {
        if (entity != ZHLN::Entity {} && entities.IsAlive(entity)) {
            entities.Despawn(entity);
        }
    }
    studio.sun   = ZHLN::Entity {};
    studio.fill  = ZHLN::Entity {};
    studio.rim   = ZHLN::Entity {};
    studio.floor = ZHLN::Entity {};
}

void SetFloorVisible(ZHLN::IEngine& engine, const Studio& studio) {
    engine.Entities()->Patch<ZHLN::Components::MeshComponent>(studio.floor, [&studio](auto& mesh) -> auto {
        if (studio.floorOn) {
            mesh.flags &= ~ZHLN::DrawFlags::Hidden;
        } else {
            mesh.flags |= ZHLN::DrawFlags::Hidden;
        }
    });
}

// Hides the subject's mesh instances (shadow casters and reflections with it).
// The floor-shimmer diagnostic: if the flicker follows the subject into
// invisibility, it is the subject's shadow or reflection, not the floor.
void SetSubjectVisible(ZHLN::IEngine& engine, const Subject& subject, const Studio& studio) {
    auto& entities = *engine.Entities();
    for (const ZHLN::Entity entity: subject.instances) {
        entities.Patch<ZHLN::Components::MeshComponent>(entity, [&studio](auto& mesh) -> auto {
            if (studio.subjectOn) {
                mesh.flags &= ~ZHLN::DrawFlags::Hidden;
            } else {
                mesh.flags |= ZHLN::DrawFlags::Hidden;
            }
        });
    }
}

// Key plus two fills plus a floor, laid out around the subject's bounds. The sun
// needs no subject and could be built earlier; keeping the whole rig in one
// function is what lets a device-lost recovery rebuild it in one call.
void BuildStudio(ZHLN::IEngine& engine, Studio& studio, const Subject& subject) {
    ClearStudio(engine, studio);
    auto& entities = *engine.Entities();

    const float     radius = subject.radius;
    const FVec3 center = subject.center;

    studio.sun = MakeLight(engine, "StudioSun", ZHLN::LightType::Sun, center + FVec3(radius * 10.0f, radius * 20.0f, radius * 10.0f), kSunColor,
                           kSunIntensity, 0.0f, 0.0f, kSunDirection.Normalized());

    // Cool fill from the front-left, warm rim from behind-right: the two specular
    // highlights that separate a metal surface from a silhouette. Neither asks to
    // cast, so the shadow atlas hands them no tile.
    studio.fill = MakeLight(engine, "StudioFill", ZHLN::LightType::Point, center + FVec3(-radius * 2.2f, radius * 1.6f, radius * 2.4f), kFillColor,
                            kFillIntensityPerM2 * radius * radius, radius * 0.15f, radius * 6.0f, FVec3::Zero());
    studio.rim  = MakeLight(engine, "StudioRim", ZHLN::LightType::Point, center + FVec3(radius * 2.6f, radius * 1.1f, -radius * 2.2f), kRimColor,
                            kRimIntensityPerM2 * radius * radius, radius * 0.15f, radius * 6.0f, FVec3::Zero());

    // The floor sits on the subject's lowest point, and is wide enough to catch a
    // reflection at any orbit angle without reaching the camera's far plane. Two
    // details of CreatePlane decide how it is called:
    //
    //   * basic.slang multiplies the vertex colour by the material's base colour
    //     factor, so the plane's colour argument and the override's would compound
    //     into each other's square. The tint goes in the material and the mesh
    //     gets white.
    //   * its own roughness and metallic are hardcoded (0.35 / 0.15) unless a
    //     material override arrives, which is what a finish this glossy needs.
    auto cacheRef = engine.Services()->Query<ZHLN::ISceneResourceCache>();
    auto* cache = cacheRef.Get();
    studio.floor = ZHLN::Samples::ComposePrimitive(
        engine, cache,
        ZHLN::PrimitiveRecipe::Plane(radius * kFloorExtent),
        ZHLN::Physics::Pose {.position = {static_cast<double>(center.x), static_cast<double>(subject.boundsMin.y), static_cast<double>(center.z)}},
        ZHLN::MaterialConfig {
            .baseColor = {kFloorColor.x, kFloorColor.y, kFloorColor.z, kFloorColor.w},
            .metallic  = 0.0f,
            .roughness = kFloorRoughness,
        }
    );
    entities.Attach(studio.floor, ZHLN::Components::NameComponent {.name = ZHLN::String64("StudioFloor")});
    SetFloorVisible(engine, studio);
}

// ============================================================================
// RENDER SETTINGS
// ============================================================================

// The studio look, in the canonical model (include/Zahlen/Render/GraphicsSettings.hpp).
//
// The signature fields -- AA mode and feedback, shadow resolution, GI samples,
// SSR/RTR and the ray-tracing budget -- come from a preset rather than being
// listed here, so the tier stays internally coherent and the frame loop's 1-4
// keys are the same write with a different argument.
//
// Ray tracing is off unless it is asked for, and the reason is a specific one:
// with enableRTR set, lighting.slang takes the sun shadow from a ray below 80 m of
// view depth and only blends back to the cascade maps beyond that. A turntable
// subject always lives inside 80 m, so the switch trades the cascades' analytic
// PCSS penumbra for a two-sample ray behind an A-Trous denoise. On a hero asset
// that is the worse default, which is why the screen-space reflection pass is the
// one left running.
[[nodiscard]] auto MakeStudioSettings(float subjectRadius, bool rayTraced) -> ZHLN::GraphicsSettings {
    ZHLN::GraphicsSettings gfx {};
    ZHLN::ApplyPreset(gfx, ZHLN::QualityLevel::Ultra);

    // --- sharpness vs noise tradeoff:
    // Ultra defaults (16 GI samples + 3 atrous passes) smear albedo like an oil
    // painting; 1 atrous pass plus 8 GI samples keeps the mirror floor clean
    // without the blur. Floor roughness 0.03 is the mirror tier (full-res
    // warp-coherent ray) for a clean reflection.
    // SMAA is spatial only: no temporal smear, sharpest textures. FXAA stays
    // the Low/CPU tier fallback.
    gfx.antiAliasing.mode = ZHLN::AAMode::SMAA;
    gfx.post.giSamples    = 8;

    gfx.rayTracing.denoiserPasses    = 1; // was 2 — 2 still blurred albedo, 1 is enough with mirror floor
    gfx.rayTracing.reflectionSamples = 1;
    gfx.rayTracing.shadowSamples     = 1;
    gfx.rayTracing.maxBounces        = 1;

    // Reflections: SSR on by default (S toggles it -- the floor-shimmer A/B
    // switch), RTR reflections for the floor. RT shadows off
    // by default to keep the cascade PCSS penumbra (analytic, not noisy).
    // ZHLN_REMOTE_GLB_RTR=1 enables full RT (shadows + reflections) via env.
    gfx.post.enableSSR               = 1;
    gfx.rayTracing.enableReflections = true;
    gfx.rayTracing.enableShadows     = rayTraced;

    if (!rayTraced) {
        gfx.rayTracing.enableShadows = false;
    } else {
        gfx.rayTracing.enableShadows = true;
    }

    // --- grade: blit.slang does hdr * exposure, ACES, then filter/contrast/saturation
    gfx.post.exposure      = kExposure;
    gfx.post.tonemapper    = kTonemapperACES;
    gfx.post.bloomStrength = kBloomStrength;
    gfx.post.glowIntensity = kGlowIntensity;
    gfx.post.contrast      = kContrast;
    gfx.post.saturation    = kSaturation;
    gfx.post.colorFilter   = {1.0f, 1.0f, 1.0f};

    gfx.post.vignetteIntensity = kVignette;
    gfx.post.vignettePower     = kVignettePower;

    // --- ambient occlusion: GTAO in its own half-resolution pass (giMode 3),
    // depth-weighted upsampled by the lighting pass. Its radius is the one
    // subject-relative field here: an occlusion search wider than the model's own
    // features darkens the whole silhouette instead of the crevices.
    gfx.post.mode        = 3;
    gfx.post.aoRadius    = std::clamp(subjectRadius * 0.5f, 0.02f, 4.0f);
    gfx.post.aoBias      = 0.02f;
    gfx.post.aoPower     = 1.5f;
    gfx.post.giIntensity = 1.0f;

    // --- environment: the gradient the reflection pass paints where a ray leaves
    // the scene, and the backdrop behind the subject. ambientExposure scales both
    // it and the baked SH fill.
    gfx.environment.ambientExposure = kAmbientExposure;
    gfx.environment.skyZenith       = {kSkyZenith.x, kSkyZenith.y, kSkyZenith.z, kSkyZenith.w};
    gfx.environment.skyHorizon      = {kSkyHorizon.x, kSkyHorizon.y, kSkyHorizon.z, kSkyHorizon.w};
    gfx.environment.skyGround       = {kSkyGround.x, kSkyGround.y, kSkyGround.z, kSkyGround.w};
    gfx.environment.useLocalProbe   = 0;
    gfx.environment.fullBright      = 0;

    // --- shadows: four cascades fitted to slices of the camera frustum, which is
    // why the near and far planes in ApplyOrbit matter as much as the resolution
    // here. `width` is the ortho box the caster culling uses, centred on the
    // camera; UpdateShadowExtent keeps it around the subject as the viewer zooms.
    // 2048 is the size the engine allocates the cascade pair at (TargetManager):
    // requesting the Ultra preset's 4096 makes ApplySettings reallocate a
    // ~512 MB shadow map pair at load, and if the GPU declines, the frame still
    // carries 4096 into the lighting pass -- where the PCSS blocker search,
    // bias and penumbra filter are all expressed in units of the nominal
    // resolution, so they would run at half the width of the real 2048 texels
    // and the floor shimmers around the subject's shadow.
    gfx.shadows.resolution = 2048;
    gfx.shadows.sunSize    = 0.035f;
    gfx.shadows.width      = std::clamp(subjectRadius * 16.0f, 4.0f, 64.0f);

    return gfx;
}

// Hands a GraphicsSettings to the device that owns them. The whole value goes
// across in one call, so the renderer sees one transition rather than a field
// at a time -- which is also the honest way to show what a preset is.
void ApplyGraphicsSettings(ZHLN::IEngine& engine, const ZHLN::GraphicsSettings& gfx) {
    engine.Graphics()->ApplySettings(gfx);
}

[[nodiscard]] constexpr auto FrameFarPlane(float orbitDistance, float maxDistance, float subjectRadius) noexcept -> float {
    const float ceiling = std::max(2000.0f, (maxDistance * 12.0f) + (subjectRadius * 24.0f));
    return std::clamp((orbitDistance * 12.0f) + (subjectRadius * 24.0f), 20.0f, ceiling);
}

[[nodiscard]] constexpr auto ShadowBoxExtent(float orbitDistance, float maxDistance, float subjectRadius) noexcept -> float {
    const float ceiling = std::max(400.0f, 2.0f * (maxDistance + (subjectRadius * kFloorExtent)));
    return std::clamp(2.0f * (orbitDistance + (subjectRadius * kFloorExtent)), 4.0f, ceiling);
}

// The caster-culling ortho box is centred on the camera, so it has to grow with
// the orbit or the subject leaves it and stops casting. Written only when it moves
// by more than 2%: a value that changed with every pixel of wheel travel would
// be noise.
void UpdateShadowExtent(ZHLN::IEngine& engine, float orbitDistance, float maxOrbitDistance, float subjectRadius) {
    const float wanted = ShadowBoxExtent(orbitDistance, maxOrbitDistance, subjectRadius);
    engine.Graphics()->PatchSettings<ZHLN::ShadowSettings>([wanted](ZHLN::ShadowSettings& shadows) {
        if (std::abs(shadows.width - wanted) > (wanted * 0.02f)) {
            shadows.width = wanted;
        }
    });
}

// QualityLevel and AAMode log as integers, so the HUD spells them out.
[[nodiscard]] constexpr auto QualityName(ZHLN::QualityLevel level) noexcept -> std::string_view {
    switch (level) {
        case ZHLN::QualityLevel::Low: return "Low";
        case ZHLN::QualityLevel::Medium: return "Medium";
        case ZHLN::QualityLevel::High: return "High";
        case ZHLN::QualityLevel::Ultra: return "Ultra";
        case ZHLN::QualityLevel::Custom: return "Custom";
    }
    return "Unknown";
}

[[nodiscard]] constexpr auto AAName(ZHLN::AAMode mode) noexcept -> std::string_view {
    switch (mode) {
        case ZHLN::AAMode::None: return "off";
        case ZHLN::AAMode::FXAA: return "FXAA";
        case ZHLN::AAMode::SMAA: return "SMAA";
    }
    return "unknown";
}

// ============================================================================
// THE TURNTABLE
// ============================================================================

struct OrbitCamera {
    FVec3 target         = FVec3::Zero();
    FVec3 wantedTarget   = FVec3::Zero();
    float     distance       = 3.0f;
    float     wantedDistance = 3.0f;
    float     yaw            = -90.0f;
    float     pitch          = -10.0f;
    float     fov            = 45.0f;
    float     minDistance    = 0.05f;
    float     maxDistance    = 500.0f;
};

// The camera's own convention (Camera::GetViewMatrix): yaw and pitch build the
// view direction, and the eye sits that far back along it from the target.
[[nodiscard]] auto OrbitDirection(float yawDegrees, float pitchDegrees) noexcept -> FVec3 {
    const float yaw   = ZHLN::DegF {yawDegrees}.ToRadians().value;
    const float pitch = ZHLN::DegF {pitchDegrees}.ToRadians().value;
    return FVec3(std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch));
}

// Puts the subject in frame: the bounding sphere at the vertical half-angle, with
// the zoom clamps derived from the same radius.
void FrameSubject(OrbitCamera& orbit, const Subject& subject) {
    const float distance = (subject.radius / std::tan(ZHLN::DegF {orbit.fov}.ToRadians().value * 0.5f)) * kFrameMargin;
    orbit.target         = subject.center;
    orbit.wantedTarget   = subject.center;
    orbit.distance       = distance;
    orbit.wantedDistance = distance;
    orbit.minDistance    = std::max(subject.radius * 0.15f, 0.02f);
    orbit.maxDistance    = std::max(subject.radius * 60.0f, 100.0f);
}

void UpdateOrbit(OrbitCamera& orbit, const ZHLN::IActionContext& input, float dt) {
    const bool  lmb   = input.MouseButtonDown(ZHLN::MouseButton::Left, ZHLN::kPrimarySeat);
    const bool  rmb   = input.MouseButtonDown(ZHLN::MouseButton::Right, ZHLN::kPrimarySeat);
    const bool  mmb   = input.MouseButtonDown(ZHLN::MouseButton::Middle, ZHLN::kPrimarySeat);
    const auto  delta = input.MouseDelta(ZHLN::kPrimarySeat);
    const float dx    = delta.x;
    const float dy    = delta.y;

    if (lmb || mmb) {
        orbit.yaw += dx * kOrbitSpeed;
        orbit.pitch = std::clamp(orbit.pitch - (dy * kOrbitSpeed), -89.0f, 89.0f);
    } else if (rmb) {
        // Pan in the view plane, grab-the-world way round: the subject follows the
        // cursor instead of running away from it. Right and up come from the view
        // direction the way extensions/Camera's target rig derives them.
        const FVec3 forward = OrbitDirection(orbit.yaw, orbit.pitch).Normalized();
        FVec3       right   = ZHLN::Cross(forward, FVec3::UnitY());
        if (right.LengthSquared() > 1e-6f) {
            right = right.Normalized();
        }
        const FVec3 up    = Cross(right, forward).Normalized();
        const float     scale = orbit.distance * kPanSpeed;
        orbit.wantedTarget += ((right * -dx) + (up * dy)) * scale;
    }

    const float wheel = input.MouseWheel(ZHLN::kPrimarySeat);
    if (wheel != 0.0f) {
        orbit.wantedDistance *= std::exp(-wheel * kZoomSpeed);
        orbit.wantedDistance = std::clamp(orbit.wantedDistance, orbit.minDistance, orbit.maxDistance);
    }

    // Pan and zoom are discrete jumps -- one wheel notch, one frame of drag -- and
    // a turntable reads better when they land over about a tenth of a second
    // instead of in one frame. Orbit is already continuous in the mouse delta, so
    // it is deliberately not smoothed: smoothing it would put the subject behind
    // the cursor.
    const float follow = 1.0f - std::exp(-dt * kFollowRate);
    orbit.distance += (orbit.wantedDistance - orbit.distance) * follow;
    orbit.target   += (orbit.wantedTarget - orbit.target) * follow;
}

void ApplyOrbit(ZHLN::IEngine& engine, const OrbitCamera& orbit, const Subject& subject) {
    // Patch is key-safe: a no-op when no main camera exists.
    engine.Entities()->Patch<ZHLN::Components::CameraComponent>(engine.Entities()->UniqueEntity<ZHLN::Components::MainCameraTagComponent>(), [&](auto& cameraComp) {
        ZHLN::Camera& camera = cameraComp.camera;
        camera.position      = orbit.target - (OrbitDirection(orbit.yaw, orbit.pitch) * orbit.distance);
        camera.yaw           = ZHLN::DegF{orbit.yaw};
        camera.pitch         = ZHLN::DegF{orbit.pitch};
        camera.fov           = ZHLN::DegF{orbit.fov};

        // The cascade splits are fractions of [near, far], so a far plane that reaches
        // the horizon puts the subject in a cascade fitted to kilometres. Keeping it
        // just past the floor is what buys the shadow its texel density, and a near
        // plane scaled to the orbit keeps the depth range narrow enough to resolve a
        // millimetre of it.
        camera.nearZ = std::clamp(orbit.distance * kNearPlaneScale, 0.01f, 0.5f);
        camera.farZ  = FrameFarPlane(orbit.distance, orbit.maxDistance, subject.radius);
    });
}

// ============================================================================
// SAMPLE STATE
// ============================================================================

struct SampleState {
    // The fetcher is a local in main (it is not copyable, and its destructor
    // is the join): the pointer keeps the state a plain struct, and main
    // declares it before this one, so it is destroyed after.
    ZHLN::Remote::AsyncAssetFetcher* fetcher = nullptr;
    ZHLN::Remote::FetchID        activeRequest {};
    std::string                      assetUrl;
    double                           fetchStartedAt = 0.0;

    // What the last Take said, for the HUD: the source that served the bytes,
    // whether it was the disk cache, and the one-line report (a corrupt cache
    // file removed on the way, or every candidate's failure).
    std::string lastSource;
    bool        lastFromCache = false;
    std::string fetchDetail;

    Catalog                catalog;
    Subject                subject;
    Studio                 studio;
    OrbitCamera            orbit;
    ZHLN::GraphicsSettings settings;

    // The frame's copy of the catalog list. DrawHUD and the pick handler read
    // only this; the crawl's worker writes only catalog.entries; and the
    // hand-over happens on this thread (UpdateCatalogDisplay). A URL that is
    // not in the crawled repository gets a synthetic row for itself, so
    // whatever is on screen is always a row in the list.
    std::vector<GLBEntry> displayEntries {};
    int                   dropdownSelected = 0;
    bool                  catalogSeeded    = false;
    ZHLN::GUI::Context    gui {};
    std::unique_ptr<ZHLN::HostUI> hostUI;
    bool rebuildDue = false;

    bool     rayTraced   = false;
    bool     reported    = false; // this download's outcome has been logged and imported
    uint32_t frameBudget = 0;
    double   now         = 0.0;
    float    dt          = 0.016666f;
    float    fps         = 0.0f;

    std::array<bool, 256> keyWasDown {};
};

// The synthetic dropdown row for a URL the crawl does not cover: the name the
// file has on its own URL, no size (the tree's size column is what a crawled
// row gets).
[[nodiscard]] auto MakeSyntheticEntry(std::string_view url) -> GLBEntry {
    GLBEntry entry;
    entry.url   = std::string(url);
    entry.label = ZHLN::Remote::UrlStem(url);
    return entry;
}

// Moves the crawl's list into the frame's display copy, once, when it arrives --
// and again after a C re-crawl. The row the dropdown selects is the one the
// current URL points at: the repository-relative path it resolves to, or, when
// it resolves nowhere, the synthetic row this function puts in front.
void UpdateCatalogDisplay(SampleState& state) {
    if (state.catalogSeeded) {
        return;
    }
    if (state.catalog.phase.load(std::memory_order::acquire) != CatalogPhase::Ready) {
        return;
    }

    state.displayEntries = std::move(state.catalog.entries);
    const std::string    repoPath = ZHLN::GitHub::RepoPathForUrl(state.assetUrl, state.catalog.repo, state.catalog.branch);
    int                  selected = 0;
    bool                 found    = false;
    if (!repoPath.empty()) {
        for (size_t i = 0; i < state.displayEntries.size(); ++i) {
            if (state.displayEntries[i].path == repoPath) {
                selected = static_cast<int>(i);
                found    = true;
                break;
            }
        }
    }
    if (!found) {
        state.displayEntries.insert(state.displayEntries.begin(), MakeSyntheticEntry(state.assetUrl));
        selected = 0;
    }
    state.dropdownSelected = selected;
    state.catalogSeeded    = true;
}

// A dropdown pick: the row's URL is what gets fetched, and only then -- the
// list is the lazy part. A pick of what is already on screen, or already in
// flight, is a no-op; a pick of a model whose last download failed is the
// retry.
void SelectModel(SampleState& state, int index) {
    if ((index < 0) || (index >= static_cast<int>(state.displayEntries.size()))) {
        return;
    }
    const GLBEntry& entry = state.displayEntries[static_cast<size_t>(index)];
    const auto      status = state.fetcher->Status(state.activeRequest);
    if ((entry.url == state.assetUrl) && (state.subject.loaded || (status == ZHLN::Remote::FetchStatus::Pending) || (status == ZHLN::Remote::FetchStatus::Succeeded))) {
        return;
    }
    state.reported = false;
    state.fetchDetail.clear();
    state.assetUrl = entry.url;
    state.activeRequest = state.fetcher->Request(entry.url, ZHLN::Remote::Validators::IsGLB, false);
    state.fetchStartedAt = state.now;
}

// The one status line the model list earns in the HUD.
[[nodiscard]] auto CatalogLine(const SampleState& state) -> std::string {
    const auto phase = state.catalog.phase.load(std::memory_order::acquire);
    if (phase == CatalogPhase::Idle) {
        return {};
    }
    if (phase == CatalogPhase::Loading) {
        return std::format("catalog: fetching the model list from {}", state.catalog.repo);
    }
    if (phase == CatalogPhase::Failed) {
        return std::format("catalog failed: {}  --  C retries", state.catalog.detail);
    }
    std::string line = std::format("catalog: {} model(s) from {}", state.catalog.count, state.catalog.repo);
    if (!state.catalog.detail.empty()) {
        line += "; " + state.catalog.detail;
    }
    return line;
}

// What the status line calls the model currently on screen or in flight: the
// display row that has its URL, or the URL's own stem when it has no row.
[[nodiscard]] auto CurrentLabel(const SampleState& state) -> std::string {
    for (const GLBEntry& entry: state.displayEntries) {
        if (entry.url == state.assetUrl) {
            return entry.label;
        }
    }
    return ZHLN::Remote::UrlStem(state.assetUrl);
}

// Edge detection for the handful of keys the sample owns: the level is in the
// input singleton, the previous frame's level is here.
[[nodiscard]] auto KeyPressed(SampleState& state, const ZHLN::IActionContext& input, ZHLN::KeyCode key) -> bool {
    const size_t idx  = ZHLN::EnumIndex(key);
    const bool   down = input.KeyDown(key, ZHLN::kPrimarySeat);
    const bool   was  = state.keyWasDown[idx];
    state.keyWasDown[idx] = down;
    return down && !was;
}

// The studio is built around the subject's bounds, so it waits for the import;
// until then the backdrop and the HUD are the whole scene.
void RebuildLook(ZHLN::IEngine& engine, SampleState& state) {
    state.settings = MakeStudioSettings(state.subject.radius, state.rayTraced);
    ApplyGraphicsSettings(engine, state.settings);
    BuildStudio(engine, state.studio, state.subject);
    // A fresh import brings fresh instances: carry the H-toggle's choice over
    // them the way BuildStudio does for the floor.
    SetSubjectVisible(engine, state.subject, state.studio);
    FrameSubject(state.orbit, state.subject);
}

// Reaps the workers that are done and, exactly once per download, imports
// what arrived. All of it runs on the frame thread: the importer uploads GPU
// resources and writes the registry.
void PollFetch(ZHLN::IEngine& engine, const ZHLN::IAssetFileProvider& files, SampleState& state) {
    state.fetcher->Poll();

    const auto status = state.fetcher->Status(state.activeRequest);
    if ((status != ZHLN::Remote::FetchStatus::Succeeded) && (status != ZHLN::Remote::FetchStatus::Failed)) {
        return;
    }
    if (state.reported) {
        return;
    }
    auto result = state.fetcher->Take(state.activeRequest);
    if (!result) {
        return;
    }
    state.reported = true;

    const double elapsed = state.now - state.fetchStartedAt;
    state.lastSource    = std::move(result->sourceUrl);
    state.lastFromCache = result->fromCache;
    state.fetchDetail   = std::move(result->errorMessage);

    if (status == ZHLN::Remote::FetchStatus::Failed) {
        ZHLN::LoggerView{engine.Logger()}.Error("Fetch failed after {:.1f}s: {}", elapsed, state.fetchDetail);
        ZHLN::Log(engine.Logger(), "Check the URL and the network, then press R to try again.");
        return;
    }

    if (!state.fetchDetail.empty()) {
        ZHLN::Log(engine.Logger(), "{}", state.fetchDetail);
    }
    ZHLN::Log(engine.Logger(), "{} {} KiB in {:.2f}s: {}", state.lastFromCache ? "Cache hit," : "Downloaded", result->data.size() / 1024U, elapsed,
        state.lastSource);

    // The cache file's name is the model's identity in the prefab cache, so a
    // second run and a device-lost rebuild import the same name and hit it.
    const std::string virtualPath = ZHLN::Remote::ResolveURL(state.assetUrl).cacheFileName;
    if (ImportSubject(engine, files, state.subject, std::span<const uint8_t>(result->data), virtualPath)) {
        RebuildLook(engine, state);
        // The bytes are in the prefab cache and on disk now; `result` goes out
        // of scope, which is the third copy dying.
    }
}

void HandleInput(ZHLN::IEngine& engine, SampleState& state) {
    // One value snapshot for the helpers below, which are pure functions over
    // InputState. Snapshot() hands out a copy, so nothing here aliases the
    // engine's router.
    const ZHLN::IActionContext* input = engine.Actions();
    const ZHLN::Axis2DValue mousePos = input->MousePosition(ZHLN::kPrimarySeat);
    const bool overPanel = (mousePos.x >= 0.0f) && (mousePos.x <= (kPanelWidth + kPanelMargin));
    if (!overPanel) {
        UpdateOrbit(state.orbit, *input, state.dt);
    }

    if (KeyPressed(state, *input, ZHLN::KeyCode::F) && state.subject.loaded) {
        FrameSubject(state.orbit, state.subject);
        ZHLN::Log(engine.Logger(), "Re-framed: {:.3f} m from ({:.2f}, {:.2f}, {:.2f}).", state.orbit.distance, state.subject.center.x, state.subject.center.y, state.subject.center.z);
    }
    if (KeyPressed(state, *input, ZHLN::KeyCode::G) && state.studio.floor != ZHLN::Entity {}) {
        state.studio.floorOn = !state.studio.floorOn;
        SetFloorVisible(engine, state.studio);
    }
    // Screen-space reflections off and on. The floor's mirror layer is the
    // sample's only reflection that is not temporally filtered, so when the
    // floor shimmers around a moving (animated) subject, S is the A/B switch
    // that says whether the shimmer is the reflection or the sun shadow.
    if (KeyPressed(state, *input, ZHLN::KeyCode::S)) {
        state.studio.ssrOn = !state.studio.ssrOn;
        engine.Graphics()->PatchSettings<ZHLN::GISettings>([&](ZHLN::GISettings& post) { post.enableSSR = state.studio.ssrOn ? 1 : 0; });
        ZHLN::Log(engine.Logger(), "Screen-space reflections {}.", state.studio.ssrOn ? "on" : "off");
    }
    // H — hide the subject itself, shadow casters and reflections with it: the
    // other half of the floor-shimmer A/B test. If the shimmer follows the
    // subject into invisibility, the floor is only showing it; if it stays,
    // the floor's own shading is at fault.
    if (KeyPressed(state, *input, ZHLN::KeyCode::H) && state.subject.loaded) {
        state.studio.subjectOn = !state.studio.subjectOn;
        SetSubjectVisible(engine, state.subject, state.studio);
    }
    if (KeyPressed(state, *input, ZHLN::KeyCode::R)) {
        ZHLN::Log(engine.Logger(), "Re-downloading '{}', ignoring the cache.", state.assetUrl);
        state.reported = false;
        state.fetchDetail.clear();
        state.activeRequest = state.fetcher->Request(state.assetUrl, ZHLN::Remote::Validators::IsGLB, true);
        state.fetchStartedAt = state.now;
    }
    // Re-crawl the model list. A crawl that is already running is left alone:
    // it is one small request, and its result will be Ready or Failed either
    // way -- and the frame never starts a second crawl underneath one.
    if (KeyPressed(state, *input, ZHLN::KeyCode::C) && (state.catalog.phase.load(std::memory_order::acquire) != CatalogPhase::Loading)) {
        ZHLN::Log(engine.Logger(), "Re-crawling the model list: {}", ZHLN::GitHub::TreeURL(state.catalog.repo, state.catalog.branch));
        state.catalogSeeded = false; // seed again once the new listing arrives
        StartCatalogCrawl(state.catalog, EnvironmentU32("ZHLN_REMOTE_GLB_TIMEOUT", kFetchTimeout));
    }

    // 0 is the hand-tuned studio look; 1-4 are the engine's quality tiers. Both go
    // through the same write-back, and only the signature fields differ: the
    // exposure, the AO radius and the sky belong to the sample and stay put. A
    // hand-tuned look reports as Custom, which also keeps the fidelity governor --
    // it steps a late tier down and never touches Custom -- off these settings.
    struct TierKey {
        ZHLN::KeyCode      key;
        ZHLN::QualityLevel level;
    };
    for (const TierKey& tier: {TierKey {.key = ZHLN::KeyCode::Num0, .level = ZHLN::QualityLevel::Custom},
                               TierKey {.key = ZHLN::KeyCode::Num1, .level = ZHLN::QualityLevel::Low},
                               TierKey {.key = ZHLN::KeyCode::Num2, .level = ZHLN::QualityLevel::Medium},
                               TierKey {.key = ZHLN::KeyCode::Num3, .level = ZHLN::QualityLevel::High},
                               TierKey {.key = ZHLN::KeyCode::Num4, .level = ZHLN::QualityLevel::Ultra}}) {
        if (!KeyPressed(state, *input, tier.key)) {
            continue;
        }
        ZHLN::GraphicsSettings gfx = MakeStudioSettings(state.subject.radius, state.rayTraced);
        if (tier.level != ZHLN::QualityLevel::Custom) {
            ZHLN::ApplyPreset(gfx, tier.level);
            // Preset overwrote the sharpness tweaks — re-apply them. Ultra's
            // 3 atrous passes smear albedo, so cap the denoiser at 1 pass and
            // keep SMAA for Custom/Medium+, FXAA for Low.
            gfx.rayTracing.denoiserPasses    = std::min<uint32_t>(gfx.rayTracing.denoiserPasses, 1u);
            gfx.rayTracing.reflectionSamples = 1;
            gfx.rayTracing.shadowSamples     = 1;
            gfx.post.giSamples               = std::min<uint32_t>(gfx.post.giSamples, 8u);
            gfx.post.enableSSR               = 1; // floor reflection
            // Low stays FXAA/no-RTR for max sharpness (what user said looks best).
            // Medium+ get RT reflections for the floor, but RT shadows only
            // when ZHLN_REMOTE_GLB_RTR=1 to keep PCSS.
            if (tier.level == ZHLN::QualityLevel::Low) {
                gfx.rayTracing.enableReflections = false;
                gfx.rayTracing.enableShadows     = false;
            } else {
                gfx.rayTracing.enableReflections = true;
                gfx.rayTracing.enableShadows     = state.rayTraced;
            }
            // Keep studio grade even after preset — ApplyPreset doesn't touch
            // these, but state it explicitly for readability.
            gfx.post.exposure          = kExposure;
            gfx.post.bloomStrength     = kBloomStrength;
            gfx.post.glowIntensity     = kGlowIntensity;
            gfx.post.vignetteIntensity = kVignette;
            gfx.post.vignettePower     = kVignettePower;
        }
        // A tier rewrite rebuilds the post-process component from the preset,
        // so carry the S-toggle's SSR choice over it.
        gfx.post.enableSSR = state.studio.ssrOn ? 1 : 0;
        state.settings = gfx;
        ApplyGraphicsSettings(engine, gfx);
        ZHLN::Log(engine.Logger(), "Quality: {} ({} shadow map, {} GI samples, SSR {}, RTR {}, AA {}, denoise {}).", QualityName(ZHLN::DetectPreset(gfx)), gfx.shadows.resolution, gfx.post.giSamples, gfx.post.enableSSR, gfx.rayTracing.enableReflections, AAName(gfx.antiAliasing.mode), gfx.rayTracing.denoiserPasses);
    }
}

// ============================================================================
// HUD
// ============================================================================

[[nodiscard]] auto StatusLine(const SampleState& state) -> std::string {
    // The outcome fields (lastSource, fetchDetail) are written by PollFetch,
    // which runs before this on every frame, so a terminal status here is
    // always paired with the report for it.
    switch (state.fetcher->Status(state.activeRequest)) {
        case ZHLN::Remote::FetchStatus::Pending:
            return std::format("downloading '{}'... {:.0f}s", CurrentLabel(state), state.now - state.fetchStartedAt);
        case ZHLN::Remote::FetchStatus::Failed:
            return std::format("fetch failed: {}  --  R retries", state.fetchDetail);
        case ZHLN::Remote::FetchStatus::Succeeded:
            return state.reported ? std::format("{}: {}", state.lastFromCache ? "cached" : "downloaded", state.lastSource) :
                                    std::string("importing...");
        case ZHLN::Remote::FetchStatus::Idle:
            break;
    }
    return "idle";
}

void DrawHUD(ZHLN::IEngine& engine, SampleState& state) {
    state.gui.SetFontAtlas(state.hostUI->GetFontAtlas());
    ZHLN::GUI::Frame ui = state.gui.BeginFrame(state.hostUI->ConsumeInput(state.dt));

    const ZHLN::GraphicsDeviceInfo info = engine.Graphics()->GetDeviceInfo();
    const std::string      subject = state.subject.loaded ?
                                     std::format("{} part(s), {} triangle(s), {} texture(s), radius {:.3f} m", state.subject.document->parts.size(),
                                                 state.subject.triangles, state.subject.textures, state.subject.radius) :
                                     std::string("no model yet");
    const std::string      catalog = CatalogLine(state);

    // The dropdown's options: views into the display copy's strings, which are
    // stable -- the list is rebuilt only by UpdateCatalogDisplay, on this
    // thread, and the span only has to live for this call.
    std::vector<std::string_view> options;
    options.reserve(state.displayEntries.size());
    for (const GLBEntry& entry: state.displayEntries) {
        options.push_back(entry.label);
    }

    ui.Box(
        "RemoteGLBPanel",
        ZHLN::GUI::BoxConfig {
            .width        = {.fixed = kPanelWidth},
            .height       = {},
            .color        = {0.05f, 0.07f, 0.10f, 0.90f},
            .cornerRadius = {6.0f, 6.0f, 6.0f, 6.0f},
            .padding      = kPanelPadding,
            .gap          = 4.0f,
            .direction    = ZHLN::GUI::Direction::Column,
            .offsetX      = kPanelMargin,
            .offsetY      = kPanelMargin,
        },
        [&]() -> void {
            ui.Text("REMOTE glTF  /  GLTF-SAMPLE-ASSETS", 16.0f, {0.30f, 0.85f, 1.00f, 1.0f});
            const bool changed = ui.Dropdown("Model", options, state.dropdownSelected, ZHLN::GUI::Sizing {.fixed = kFieldWidth});
            ui.Text(StatusLine(state), 12.0f, {0.80f, 0.86f, 0.94f, 1.0f});
            ui.Text(subject, 12.0f, {0.62f, 0.70f, 0.80f, 1.0f});
            if (!catalog.empty()) {
                ui.Text(catalog, 11.0f, {0.50f, 0.57f, 0.67f, 1.0f});
            }
            ui.Text(
                std::format("{}  |  {}  |  quality {}  |  {}  |  AO mode {}  |  {:.0f} fps", std::string_view(info.gpuName), info.rayTracingSupported ? "RT capable" : "no RT",
                            QualityName(ZHLN::DetectPreset(state.settings)), AAName(state.settings.antiAliasing.mode), state.settings.post.mode, state.fps),
                11.0f, {0.50f, 0.57f, 0.67f, 1.0f}
            );
            ui.Text("LMB orbit   RMB pan   wheel zoom", 12.0f, {0.72f, 0.78f, 0.86f, 1.0f});
            ui.Text("F re-frame   G floor   H subject   S ssr", 11.0f, {0.45f, 0.51f, 0.60f, 1.0f});
            ui.Text("R re-download   C re-crawl   0 studio look   1-4 quality tiers", 11.0f, {0.45f, 0.51f, 0.60f, 1.0f});

            // The pick is handled here, in the frame the widget reported it.
            // SelectModel only touches this state and starts a fetch -- no
            // engine calls, so the Clay layout it sits inside stays intact.
            if (changed) {
                SelectModel(state, state.dropdownSelected);
            }
        }
    );

    state.hostUI->Submit(std::move(ui).End());
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    ZHLN::EngineConfig engineConfig {
        .physics = {.maxBodies = 1024, .maxBodyPairs = 2048, .maxContactConstraints = 2048},
        .appName = "Zahlen :: Remote glTF",
    };

    auto optionsRes = ZHLN::ParseEngineConfig(std::span(argv, static_cast<size_t>(argc)), engineConfig);
    if (!optionsRes) {
        std::println(stderr, "[Sample] command line: {}", optionsRes.error());
        return EXIT_FAILURE;
    }
    if (optionsRes->helpRequested || optionsRes->versionRequested || optionsRes->graphRequested) {
        return EXIT_SUCCESS;
    }

    // Crash diagnostics keep their state in a caller-owned struct; static storage
    // duration is required because its address is copied into the signal handler
    // slots. See <Signal/CrashHandler.hpp>.
    static ZHLN::CrashState crashState;
    ZHLN::SetupSignalHandler(crashState);
    ZHLN::TaskSystem::Scope taskScope;

    ZHLN::Platform::Init();
    auto engineRes = ZHLN::CreateEngine(engineConfig);
    if (!engineRes) {
        std::println(stderr, "Failed to initialize Engine: {}", engineRes.error());
        return EXIT_FAILURE;
    }

    auto engine = std::move(*engineRes);

    // Raw-engine host: install the asset services explicitly and own them
    // for the process lifetime (App does this automatically for App hosts).
    auto assetServices = ZHLN::Assets::InstallAssetServices(*engine);
    if (!assetServices) {
        std::println(stderr, "Failed to install asset services.");
        return EXIT_FAILURE;
    }

    // The host owns the mounts and the formats. The engine caches what an
    // importer registers and never sees a path -- there is nothing to hand it.
    auto hostAssets = ZHLN::Host::HostAssets::Create();
    if (!hostAssets) {
        std::println(stderr, "Failed to create the host asset context.");
        return EXIT_FAILURE;
    }

    if (!engineConfig.headless) {
        engine->WindowHost()->FocusWindow(engine->WindowHost()->PrimaryWindow());
    }

#if defined(ZHLN_HAS_FONTS)
    // Mount dev-tree vendored fonts under "fonts/" if not already present in the VFS.
    if (!hostAssets->VirtualFileExists(ZHLN::Fonts::kVendoredFontVirtualPath)) {
        if (const auto found = ZHLN::FS::Paths::FindDataFile(ZHLN::Fonts::kVendoredFontDataRelPath)) {
            const std::string fontsDir = found->parent_path().parent_path().string();
            (void)hostAssets->MountDirectory(std::string_view(fontsDir), "fonts", false);
        }
    }
    if (auto fontID = ZHLN::Fonts::LoadBakedFont(*hostAssets, ZHLN::Fonts::VendoredDefaultFontSource()); !fontID) {
        ZHLN::LoggerView{engine->Logger()}.Warn("Font asset failed to load ({}), using embedded default.", fontID.error());
    } else {
        ZHLN::GUI::SetDefaultBakedFont(std::move(*fontID));
    }
#endif

    // An imported model holds GPU resources core cannot recreate, so the importer
    // subscribes its own device-lost rebuild. Once, next to the first import (see
    // GLTF::InstallDeviceLostHandler).

    ZHLN::Animation::Context animCtx {};

    SampleState state;
    state.rayTraced   = EnvironmentFlag("ZHLN_REMOTE_GLB_RTR");
    state.frameBudget = EnvironmentU32("ZHLN_REMOTE_GLB_FRAMES", 0);
    state.assetUrl    = EnvironmentString("ZHLN_REMOTE_GLB_URL", kDefaultAssetURL);

    state.catalog.repo   = EnvironmentString("ZHLN_REMOTE_GLB_REPO", kDefaultRepo);
    state.catalog.branch = EnvironmentString("ZHLN_REMOTE_GLB_BRANCH", kDefaultBranch);

    // Whatever the URL points at is a row in the dropdown from the first frame
    // -- the only one, until the crawl answers (or forever, when the crawl is
    // off or fails).
    state.displayEntries = {MakeSyntheticEntry(state.assetUrl)};

    // The turntable owns the camera. The freecam layer is loaded by name and this
    // sample never loads it, so nothing else writes the camera's transform; the
    // empty `if` that used to sit here detached a layer that was never attached.

    // A new VkDevice leaves every primitive this sample built behind with the old
    // one. The model rebuilds itself through the importer's subscription; the
    // studio and the settings are this callback's job.
    uint64_t lostToken = 0;
    if (auto t = engine->Graphics()->AddDeviceLostCallback(+[](void* u) noexcept { static_cast<SampleState*>(u)->rebuildDue = true; }, &state); t.HasValue()) { lostToken = t.Value(); }

    // Settings first, so the backdrop and the grade are already right while the
    // download runs; the subject-relative fields are written again, with the
    // studio around them, once the bounds are known.
    state.settings = MakeStudioSettings(state.subject.radius, state.rayTraced);
    ApplyGraphicsSettings(*engine, state.settings);
    FrameSubject(state.orbit, state.subject);
    ApplyOrbit(*engine, state.orbit, state.subject);

    ZHLN::Clock clock({.maxDeltaTime = 0.05f});
    const uint32_t timeoutSeconds = EnvironmentU32("ZHLN_REMOTE_GLB_TIMEOUT", kFetchTimeout);

    // The download side of the sample, in two locals: the cache directory
    // (build/cache in a dev tree, the per-user cache otherwise,
    // ZHLN_CACHE_DIR over both) and the fetcher that owns the download
    // workers and their whole lifecycle. A local rather than a member of
    // SampleState because it is not copyable, and its destructor is the join.
    // It is declared after `state`, so at the end of main the fetcher dies
    // first -- asking its workers to retire and joining them while nothing
    // can still call back into the engine -- and `state` outlives it with a
    // dangling pointer that no code between the two destructions dereferences.
    ZHLN::Remote::DiskCache         diskCache;
    ZHLN::Remote::AsyncAssetFetcher fetcher(diskCache, timeoutSeconds);
    state.fetcher = &fetcher;

    // The crawl and the first download run side by side, on their own workers:
    // the listing is one small API call, and neither should hold up the other.
    if (EnvironmentFlag("ZHLN_REMOTE_GLB_NO_CATALOG")) {
        ZHLN::Log(engine->Logger(), "Catalog: disabled (ZHLN_REMOTE_GLB_NO_CATALOG=1)");
    } else {
        ZHLN::Log(engine->Logger(), "Catalog: {}", ZHLN::GitHub::TreeURL(state.catalog.repo, state.catalog.branch));
        StartCatalogCrawl(state.catalog, timeoutSeconds);
    }

    const ZHLN::Remote::ResolvedURL resolvedAsset = ZHLN::Remote::ResolveURL(state.assetUrl);
    ZHLN::Log(engine->Logger(), "Asset: {}", state.assetUrl);
    ZHLN::Log(engine->Logger(), "Cache: {}", (diskCache.Root() / resolvedAsset.cacheFileName).string());
    state.activeRequest = fetcher.Request(state.assetUrl, ZHLN::Remote::Validators::IsGLB, EnvironmentFlag("ZHLN_REMOTE_GLB_REFRESH"));
    state.fetchStartedAt = clock.WallTimeSinceStart();

    state.hostUI = std::make_unique<ZHLN::HostUI>(*engine);
#if defined(ZHLN_HAS_FONTS)
    if (auto fontAsset = ZHLN::Fonts::LoadBakedFont(*hostAssets, ZHLN::Fonts::VendoredDefaultFontSource())) {
        state.hostUI->SetBakedFont(std::move(*fontAsset));
    }
#endif

    while (engine->IsRunning()) {
        state.dt  = clock.Tick();
        state.now = clock.WallTimeSinceStart();
        state.fps = (state.fps * 0.90f) + ((state.dt > 0.0f ? 1.0f / state.dt : 0.0f) * 0.10f);

        ZHLN::CheckForCrashes(crashState, engine.Get());
        engine->ProcessEvents();
        HandleInput(*engine, state);
        PollFetch(*engine, *hostAssets, state);
        UpdateCatalogDisplay(state);

        UpdateShadowExtent(*engine, state.orbit.distance, state.orbit.maxDistance, state.subject.radius);
        ApplyOrbit(*engine, state.orbit, state.subject);

        if (state.rebuildDue) {
            state.rebuildDue = false;
            if (state.subject.loaded && state.subject.document) {
                (void)ZHLN::GLTF::RebuildGPUResources(*engine, *state.subject.document, state.subject.asset);
                RebuildLook(*engine, state);
            } else {
                state.settings = MakeStudioSettings(state.subject.radius, state.rayTraced);
                ApplyGraphicsSettings(*engine, state.settings);
            }
        }
        ZHLN::Animation::Step(*engine, animCtx, state.dt);
        if (!engineConfig.headless) {
            state.hostUI->BeginFrame();
            const auto ext = engine->WindowHost()->WindowExtent(engine->WindowHost()->PrimaryWindow());
            if (ext.width > 0 && ext.height > 0) DrawHUD(*engine, state);
        }
        const auto result = engine->Tick(state.dt);
        if (!result.HasValue()) {
            ZHLN::LoggerView{engine->Logger()}.Error("frame failed: {}", result.Error());
            break;
        }

        if (state.frameBudget != 0 && engine->CurrentFrame() >= state.frameBudget) {
            ZHLN::Log(engine->Logger(), "Frame budget of {} reached; exiting.", state.frameBudget);
            break;
        }
    }

    // Asks the crawl worker to retire and joins it -- a single small request.
    // The download workers need no loop here: `fetcher`'s destructor, just
    // below, asks them to retire and joins them. A transfer already inside
    // libcurl runs to its own timeout, which is the one thing that can delay
    // shutdown either way.
    engine->Graphics()->RemoveDeviceLostCallback(lostToken);
    ClearSubject(*engine, state.subject);
    state.catalog.worker.request_stop();
    if (state.catalog.worker.joinable()) {
        state.catalog.worker.join();
    }
    return EXIT_SUCCESS;
}
