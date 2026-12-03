// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Scripting/ScriptBinder.hpp>
#include <Scripting/ScriptComponentAccess.hpp>

namespace ZHLN {

class ZHLN_STATIC_API ScriptECSBridge {
  public:
    explicit ScriptECSBridge(COM::IEntities& entities);
    explicit ScriptECSBridge(ScriptComponentAccess inspection): m_inspection(std::move(inspection)) {
    }

    template <typename Manifest>
    void RegisterComponentManifest() {
        ZHLN::RegisterManifest<Manifest>();
        ZHLN::Reflect::ForEachNestedType<Manifest>([this]<typename Comp>() -> auto {
            static_assert(COM::Component<Comp>, "COM component manifests require POD roots; keep STL-owning data host-side");
            m_inspection.Register<Comp>();
        });
    }

    // --- Entity Component Roots ---
    [[nodiscard]] auto GetProperty(Entity entity, std::string_view compName, std::string_view propName) -> std::expected<ScriptVal, ScriptError>;
    [[nodiscard]] auto SetProperty(Entity entity, std::string_view compName, std::string_view propName, const ScriptVal& val) -> std::expected<void, ScriptError>;

    // --- Multi-Level Object Drilling ---
    [[nodiscard]] auto GetPropertyOf(const ScriptVal& parentVal, std::string_view propName) const -> std::expected<ScriptVal, ScriptError>;
    [[nodiscard]] auto SetPropertyOf(ScriptVal& parentVal, std::string_view propName, const ScriptVal& val) const -> std::expected<void, ScriptError>;

    // --- Container Array Operations ---
    [[nodiscard]] auto GetArrayElement(const ScriptVal& arrayVal, size_t index) -> std::expected<ScriptVal, ScriptError>;
    [[nodiscard]] auto SetArrayElement(ScriptVal& arrayVal, size_t index, const ScriptVal& val) -> std::expected<void, ScriptError>;

    [[nodiscard]] auto GetPropertyElementAt(Entity entity, std::string_view compName, std::string_view propName, size_t index)
        -> std::expected<ScriptVal, ScriptError>;
    [[nodiscard]] auto SetPropertyElementAt(Entity entity, std::string_view compName, std::string_view propName, size_t index, const ScriptVal& val)
        -> std::expected<void, ScriptError>;

    [[nodiscard]] auto ResolveBoxedPointer(const BoxedObject& obj) const -> std::expected<void*, ScriptError>;

  private:
    auto                  ResolveValue(ScriptVal& value) const -> std::expected<void, ScriptError>;
    ScriptComponentAccess m_inspection;
};

} // namespace ZHLN
