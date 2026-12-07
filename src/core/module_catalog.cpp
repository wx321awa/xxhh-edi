// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/internal/module_catalog.h"

#include <algorithm>
#include <utility>

namespace edi {
namespace {

std::vector<RegisteredModule> &registry()
{
    static std::vector<RegisteredModule> entries;
    return entries;
}

}  // namespace

void register_module_factory(ModuleId id, ModuleFactory factory)
{
    if (!factory) {
        return;
    }
    for (RegisteredModule &entry : registry()) {
        if (entry.id == id) {
            entry.factory = factory;
            return;
        }
    }
    registry().push_back(RegisteredModule{id, factory});
}

std::vector<RegisteredModule> registered_modules()
{
    std::vector<RegisteredModule> entries = registry();
    std::stable_sort(entries.begin(), entries.end(),
                     [](const RegisteredModule &a, const RegisteredModule &b) {
                         return static_cast<std::uint8_t>(a.id) < static_cast<std::uint8_t>(b.id);
                     });
    return entries;
}

std::vector<std::unique_ptr<IModule>> instantiate_modules(const Config &config)
{
    std::vector<std::unique_ptr<IModule>> modules;
    for (const RegisteredModule &entry : registered_modules()) {
        if (!config.module_enabled(entry.id)) {
            continue;
        }
        std::unique_ptr<IModule> module = entry.factory();
        if (!module) {
            continue;
        }
        if (module->id() != entry.id) {
            continue;  // registration id and instance id must agree
        }
        modules.push_back(std::move(module));
    }
    return modules;
}

}  // namespace edi