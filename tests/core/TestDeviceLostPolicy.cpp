// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

// Public-API contract tests for DeviceLostPolicy (Recover vs Terminate):
//   * EngineConfig default and exact-case CLI::Parser parsing
//   * Optional DeviceLostConfig ChainInNode validation
//   * Distinct DeviceLost enumerators across COM::Error, FramePipelineError, AppError
//   * Terminate policy resource allocation/range reuse without CPU backups and
//     rejection of deliberate RecreateGraphicsDevice with COM::Error::InvalidArgument
//   * Recover policy recreation preserving virtualized IDs
//   * Host dialog gating and AppError::DeviceLost propagation

#include "TestsFramework.hpp"

#include <App/App.hpp>
#include <App/HostRunner.hpp>
#include <Zahlen/COM/EngineFactory.hpp>
#include <Zahlen/COM/FrameTypes.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IFramePipeline.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Config.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Render/DeviceLostPolicy.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

namespace ZHLN::Test {
namespace {

[[nodiscard]] auto MakeHeadlessConfig(const DeviceLostPolicy policy) -> EngineConfig {
    return EngineConfig {
        .appName          = "DeviceLostPolicyTest",
        .width            = 160,
        .height           = 120,
        .validationMode   = ValidationMode::Off,
        .deviceLostPolicy = policy,
        .headless         = true,
    };
}

} // namespace

void test_device_lost_policy_default_and_cli_parsing() {
    const EngineConfig defaults {};
    Expect(defaults.deviceLostPolicy == DeviceLostPolicy::Recover);

    {
        EngineConfig cfg {};
        std::string  prog = "zahlen";
        std::string  flag = "--device-lost-policy=Terminate";
        char*        argv[] = {prog.data(), flag.data()};
        const auto   parsed = ParseEngineConfig(argv, cfg);
        Expect(parsed.has_value());
        Expect(cfg.deviceLostPolicy == DeviceLostPolicy::Terminate);
    }

    {
        EngineConfig cfg {};
        cfg.deviceLostPolicy = DeviceLostPolicy::Terminate;
        std::string prog = "zahlen";
        std::string flag = "--device-lost-policy=Recover";
        char*       argv[] = {prog.data(), flag.data()};
        const auto  parsed = ParseEngineConfig(argv, cfg);
        Expect(parsed.has_value());
        Expect(cfg.deviceLostPolicy == DeviceLostPolicy::Recover);
    }

    {
        // Reflected enum parsing is exact-case (matching validationMode / logLevel).
        EngineConfig cfg {};
        std::string  prog = "zahlen";
        std::string  flag = "--device-lost-policy=terminate";
        char*        argv[] = {prog.data(), flag.data()};
        const auto   parsed = ParseEngineConfig(argv, cfg);
        Expect(!parsed.has_value());
        Expect(cfg.deviceLostPolicy == DeviceLostPolicy::Recover);
    }

    {
        EngineConfig cfg {};
        std::string  prog = "zahlen";
        std::string  flag = "--device-lost-policy=Unknown";
        char*        argv[] = {prog.data(), flag.data()};
        const auto   parsed = ParseEngineConfig(argv, cfg);
        Expect(!parsed.has_value());
        Expect(cfg.deviceLostPolicy == DeviceLostPolicy::Recover);
    }
}

void test_device_lost_error_vocabularies_and_chain_extension() {
    static_assert(std::is_standard_layout_v<DeviceLostConfig>);
    static_assert(std::is_trivially_copyable_v<DeviceLostConfig>);
    static_assert(DeviceLostPolicy::Recover != DeviceLostPolicy::Terminate);

    Expect(COM::Error::DeviceLost != COM::Error::SubsystemFailure);
    Expect(COM::Error::DeviceLost != COM::Error::InvalidArgument);
    Expect(FramePipelineError::DeviceLost != FramePipelineError::SubsystemFailure);
    Expect(FramePipelineError::DeviceLost != FramePipelineError::NoPendingFrame);
    Expect(AppError::DeviceLost != AppError::FrameTickFailed);
    Expect(AppError::DeviceLost != AppError::SubsystemFailure);

    // Reject an unrecognized DeviceLostPolicy discriminant at the factory seam
    // before touching the platform host or renderer.
    const DeviceLostConfig invalid {.policy = static_cast<DeviceLostPolicy>(99)};
    const auto             rejected = CreateEngine(COM::InChain(invalid));
    Expect(!rejected.has_value());
    if (!rejected.has_value()) {
        Expect(rejected.error() == COM::Error::InvalidArgument);
    }
}

void test_device_lost_policy_terminate_rejects_recreate_and_reuses_ranges() {
    auto created = CreateEngine(MakeHeadlessConfig(DeviceLostPolicy::Terminate));
    if (!created.has_value()) {
        Expect(created.has_value());
        return;
    }
    auto& engine   = **created;
    auto* graphics = engine.Graphics();
    if (graphics == nullptr) {
        Expect(graphics != nullptr);
        return;
    }

    const uint64_t generationBefore = graphics->DeviceGeneration();

    // Buffer create/update/destroy and material lifecycle must succeed without
    // retaining CPU-side backups.
    std::array<std::byte, 64> bytes {};
    const auto                buf = graphics->CreateBuffer(BufferUsage::Storage, COM::Span<const std::byte>(bytes.data(), bytes.size()), 16);
    Expect(buf.HasValue());
    if (buf.HasValue()) {
        bytes[0] = std::byte {0x5A};
        Expect(graphics->UpdateBuffer(buf.Value(), COM::Span<const std::byte>(bytes.data(), bytes.size())).HasValue());
    }

    const auto mat = graphics->CreateMaterial(MaterialConfig::Basic());
    Expect(mat.HasValue());

    // Morph delta allocator tracks vec4Count separately from backup storage so
    // FreeMorphDeltas coalesces and reuses the slot even when backups are off.
    const std::array<float, 8> deltas {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f};
    const auto                 firstSlot = graphics->AllocateMorphDeltas(COM::Span<const float>(deltas.data(), deltas.size()));
    Expect(firstSlot.HasValue());
    if (firstSlot.HasValue()) {
        graphics->FreeMorphDeltas(firstSlot.Value(), 2U);
        const auto reusedSlot = graphics->AllocateMorphDeltas(COM::Span<const float>(deltas.data(), deltas.size()));
        Expect(reusedSlot.HasValue());
        if (reusedSlot.HasValue()) {
            Expect(reusedSlot.Value()) == firstSlot.Value();
            graphics->FreeMorphDeltas(reusedSlot.Value(), 2U);
        }
    }

    // Deliberate reset is disallowed under Terminate and is not treated as a loss.
    const auto recreated = graphics->RecreateGraphicsDevice();
    Expect(!recreated.HasValue());
    if (!recreated.HasValue()) {
        Expect(recreated.Error() == COM::Error::InvalidArgument);
    }
    Expect(graphics->DeviceGeneration()) == generationBefore;
    Expect(engine.IsRunning());
    Expect(engine.Tick(1.0f / 60.0f).HasValue());

    if (mat.HasValue()) {
        graphics->UnregisterMaterial(mat.Value());
    }
    if (buf.HasValue()) {
        graphics->DestroyBuffer(buf.Value());
    }
}

void test_device_lost_policy_recover_recreates_device_and_preserves_material() {
    auto created = CreateEngine(MakeHeadlessConfig(DeviceLostPolicy::Recover));
    if (!created.has_value()) {
        Expect(created.has_value());
        return;
    }
    auto& engine   = **created;
    auto* graphics = engine.Graphics();
    if (graphics == nullptr) {
        Expect(graphics != nullptr);
        return;
    }

    const auto     mat              = graphics->CreateMaterial(MaterialConfig::Basic());
    const uint64_t generationBefore = graphics->DeviceGeneration();
    Expect(mat.HasValue());

    const auto recreated = graphics->RecreateGraphicsDevice();
    Expect(recreated.HasValue());
    Expect(graphics->DeviceGeneration()) == generationBefore + 1U;
    if (mat.HasValue()) {
        Expect(graphics->GetMaterial(mat.Value()).HasValue());
        graphics->UnregisterMaterial(mat.Value());
    }
}

void test_device_lost_policy_dialog_gating_and_app_run() {
    Expect(!CanShowFatalErrorDialog(/*headless=*/true, /*offscreenOnly=*/false));
    Expect(!CanShowFatalErrorDialog(/*headless=*/false, /*offscreenOnly=*/true));
    Expect(!CanShowFatalErrorDialog(/*headless=*/true, /*offscreenOnly=*/true));

    // Healthy Terminate run exits normally once closed after 2 completed frames.
    const auto ok = App(MakeHeadlessConfig(DeviceLostPolicy::Terminate))
                        .SuppressDialogs(true)
                        .AfterTick([](IEngine& e) {
                            if (e.CurrentFrame() >= 2) {
                                e.RequestClose();
                            }
                        })
                        .Run();
    Expect(ok.has_value());
    if (ok.has_value()) {
        Expect(*ok == AppExitReason::UserClosed);
    }

    // A layer returning COM::Error::DeviceLost is surfaced as AppError::DeviceLost
    // and exits cleanly when invoked through App (with dialogs suppressed).
    struct ReportLost {
        auto Tick(IEngine&, float) -> COM::Result<void> {
            return COM::Error::DeviceLost;
        }
    };
    const auto lost = App(MakeHeadlessConfig(DeviceLostPolicy::Terminate))
                          .SuppressDialogs(true)
                          .AddLayer(ReportLost {})
                          .Run();
    Expect(!lost.has_value());
    if (!lost.has_value()) {
        Expect(lost.error() == AppError::DeviceLost);
    }

    // No-pending-frame FinishFrame probe remains side-effect-free NoPendingFrame
    // on a healthy engine.
    auto created = CreateEngine(MakeHeadlessConfig(DeviceLostPolicy::Terminate));
    if (created.has_value()) {
        auto pipeline = created->cast<IFramePipeline>();
        Expect(static_cast<bool>(pipeline));
        if (pipeline) {
            const auto probe = pipeline->FinishFrame();
            Expect(!probe.HasValue() && probe.Error() == FramePipelineError::NoPendingFrame);
            Expect((*created)->IsRunning());
        }
    }
}

} // namespace ZHLN::Test
