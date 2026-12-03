// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Screenshot/Screenshot.hpp>
#include <Zahlen/Log.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/Common.h>
#include <Zahlen/COM/IPlugin.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/Chain.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <Zahlen/COM/PluginServices.hpp>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <type_traits>

namespace {

using namespace ZHLN;

// This plugin answers in its own vocabulary; the protocol's SubsystemFailure
// promises that the reason is in the log, so the typed code is written here
// while it is still typed.
template <typename E>
    requires std::is_enum_v<E>
auto Refuse(E cause) noexcept -> COM::Error {
    ZHLN::Log<ZHLN::LogSeverity::Error>(ZHLN::LogChannel {"Screenshot"}, "{}", COM::FormatError(cause));
    return COM::Error::SubsystemFailure;
}


class ScreenshotPlugin final : public COM::Implements<ScreenshotPlugin, COM::IAppLayer> {
  public:
    ScreenshotPlugin(std::string path, uint32_t afterFrames) noexcept
        : _outcome {}
        , _layer(std::move(path), afterFrames, _outcome) {}

    auto OnStart(COM::IEngine* engine) noexcept -> COM::Result<void> override {
        if (engine == nullptr) {
            return COM::Error::NullArgument;
        }
        _layer.Start(*engine);
        return COM::Success;
    }

    auto OnTick(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnBeforeRender(COM::IEngine*, float) noexcept -> COM::Result<void> override {
        return COM::Success;
    }

    auto OnAfterTick(COM::IEngine* engine, float) noexcept -> COM::Result<void> override {
        if (engine == nullptr) {
            return COM::Error::NullArgument;
        }
        _layer.AfterTick(*engine);
        if (_outcome.status == Screenshot::CaptureStatus::ReadFailed) {
            return Refuse(_outcome.status);
        }
        if (_outcome.status == Screenshot::CaptureStatus::WriteFailed) {
            return Refuse(_outcome.status);
        }
        return COM::Success;
    }

    void OnStop(COM::IEngine*) noexcept override {}

  private:
    Screenshot::CaptureOutcome _outcome;
    Screenshot::CaptureLayer   _layer;
};

} // namespace

namespace ZHLN::COM {

ZHLN_EXPORT auto CreateAppLayerRaw(const ChainInNode* config) noexcept -> Result<IAppLayer*> {
    Screenshot::PluginConfig parsed {};
    [[maybe_unused]] PluginServices services {};
    const auto               checked = DispatchInChain<Screenshot::PluginConfig, PluginServices>(
        config,
        [&]<typename T>(const T& value) noexcept {
            if constexpr (std::is_same_v<T, PluginServices>) {
                services = value;
            } else {
                parsed = value;
            }
        });
    if (!checked.HasValue()) {
        return checked.Error();
    }
    if (parsed.path.size > 0 && parsed.path.data == nullptr) {
        return Error::NullArgument;
    }
    std::string ownedPath;
    if (parsed.path.size > 0) {
        ownedPath.assign(parsed.path.data, parsed.path.size);
    }
    auto* instance = new (std::nothrow) ScreenshotPlugin(std::move(ownedPath), parsed.afterFrames);
    if (instance == nullptr) {
        return Error::AllocationFailed;
    }
    return static_cast<IAppLayer*>(instance);
}

} // namespace ZHLN::COM

template <>
ZHLN_EXPORT void ZHLN::COM::EntryPointWitness<&ZHLN::COM::CreateAppLayerRaw>::Seal() noexcept {}
