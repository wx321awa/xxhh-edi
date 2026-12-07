// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Self-registration catalog for feature modules. Module translation units add
// themselves with EDI_REGISTER_MODULE(ModuleId::home, HomeModule) and the core
// instantiates every registered factory during onEnable, in ModuleId order.
//
// This keeps src/plugin.cpp independent from src/modules/** so the core target
// builds and loads before the feature modules land, and later additions need no
// edit of the core composition root.
//
// Header-only, standard library + edi headers only.

#pragma once

#include <memory>
#include <vector>

#include "edi/core/contract.h"
#include "edi/core/module.h"

namespace edi {

using ModuleFactory = std::unique_ptr<IModule> (*)();

/// Register a factory. Called from a static initializer; not thread safe, but
/// all registration happens before Endstone enables the plugin.
void register_module_factory(ModuleId id, ModuleFactory factory);

struct RegisteredModule {
    ModuleId id{ModuleId::core};
    ModuleFactory factory{nullptr};
};

/// Registered factories sorted by ModuleId, without duplicates (last wins).
[[nodiscard]] std::vector<RegisteredModule> registered_modules();

/// Instantiate every registered and configured module in ModuleId order.
[[nodiscard]] std::vector<std::unique_ptr<IModule>> instantiate_modules(const Config &config);

/// RAII registration helper used by the macro below.
class ModuleRegistrar {
public:
    ModuleRegistrar(ModuleId id, ModuleFactory factory) { register_module_factory(id, factory); }
};

}  // namespace edi

#define EDI_REGISTER_MODULE(module_id, class_name)                       \
    namespace {                                                         \
    ::edi::ModuleRegistrar edi_module_registrar_##class_name(            \
        module_id, []() -> std::unique_ptr<::edi::IModule> {              \
            return std::make_unique<class_name>();                       \
        });                                                             \
    }