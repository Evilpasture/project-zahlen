// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Screenshot/Screenshot.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/COM/ILogger.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <type_traits>

namespace {

using namespace ZHLN;

// The only channel this plugin writes to: IPlugin answers in COM::Error, which
// has no word for "the readback failed", so OnAfterTick writes the reason once
// through the host's logger before the code crosses. Nothing else here logs.
inline constexpr std::string_view kPluginLog {"Screenshot"};

class ScreenshotPlugin final : public COM::Implements<ScreenshotPlugin, IPlugin, IPluginAfterTick> {
  public:
    ScreenshotPlugin(std::string path, uint32_t afterFrames) noexcept
        : _outcome {}
        , _layer(std::move(path), afterFrames, _outcome) {}

    auto OnStart(ICapabilityHost* host) noexcept -> COM::Result<void> override {
        if (host == nullptr) {
            return COM::Error::NullArgument;
        }
        // A screenshot is a frame read back from a graphics device, and a host
        // with no graphics device cannot be photographed. Saying so at load
        // time is the honest answer; the alternative is a plugin that starts
        // and then fails once per frame.
        IEngine* engine = host->Borrow<IEngine>();
        if (engine == nullptr || host->Borrow<IGraphicsDevice>() == nullptr) {
            return COM::Error::UnsupportedExtension;
        }
        _layer.Start(*engine);
        return COM::Success;
    }



    auto OnAfterTick(ICapabilityHost* host, float) noexcept -> COM::Result<void> override {
        if (host == nullptr) {
            return COM::Error::NullArgument;
        }
        IEngine* engine = host->Borrow<IEngine>();
        if (engine == nullptr) {
            return COM::Error::UnsupportedExtension;
        }
        _layer.AfterTick(*engine);
        // A capture that was asked for and did not happen is a failed layer step,
        // and the protocol's vocabulary cannot say which half broke. The cause is
        // still here, so the one line is written here -- once, through the host's
        // logger -- and what crosses is the protocol's own code.
        if (_outcome.status == Screenshot::CaptureStatus::ReadFailed) {
            ILogger::Error(host->Borrow<ILogger>(), WireLogChannel {kPluginLog}, "The captured frame could not be read back from the graphics device.");
            return COM::Error::SubsystemFailure;
        }
        if (_outcome.status == Screenshot::CaptureStatus::WriteFailed) {
            ILogger::Error(host->Borrow<ILogger>(), WireLogChannel {kPluginLog}, "The captured frame could not be written to its destination path.");
            return COM::Error::SubsystemFailure;
        }
        return COM::Success;
    }

    void OnStop(ICapabilityHost*) noexcept override {}

  private:
    Screenshot::CaptureOutcome _outcome;
    Screenshot::CaptureLayer   _layer;
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreatePlugin(const ChainInNode* config, ILogger* logger) noexcept -> Result<IPlugin*> {
    Screenshot::PluginConfig parsed {};
    const auto               checked = DispatchInChain<Screenshot::PluginConfig>(
        config,
        [&](const Screenshot::PluginConfig& value) noexcept {
            parsed = value;
        });
    if (!checked.HasValue()) {
        ReportPluginConfigError(logger, "screenshot", checked.Error());
        return checked.Error();
    }
    if (parsed.path.size() > 0 && parsed.path.data() == nullptr) {
        ReportPluginConfigError(logger, "screenshot", Error::NullArgument);
        return Error::NullArgument;
    }
    std::string ownedPath;
    if (parsed.path.size() > 0) {
        ownedPath.assign(parsed.path.data(), parsed.path.size());
    }
    auto* instance = new (std::nothrow) ScreenshotPlugin(std::move(ownedPath), parsed.afterFrames);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IPlugin*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreatePlugin>::Seal() noexcept {}
