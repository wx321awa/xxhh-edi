// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Translation of the frozen contract (kCommands / kPermissions) into Endstone
// metadata. Kept in its own unit so the unit tests can build the exact same
// PluginDescription the loader will see, without instantiating the plugin.

#pragma once

#include "edi/core/contract.h"

#include "endstone/plugin/plugin.h"

namespace edi::detail {

[[nodiscard]] endstone::PermissionDefault to_endstone(PermissionDefault value);

/// Populate command + permission declarations on a description builder.
void describe_plugin(endstone::detail::PluginDescriptionBuilder &builder);

}  // namespace edi::detail