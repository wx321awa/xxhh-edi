// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "registration.h"

#include <string>
#include <string_view>

namespace edi::detail {

endstone::PermissionDefault to_endstone(PermissionDefault value)
{
    switch (value) {
        case PermissionDefault::True:
            return endstone::PermissionDefault::True;
        case PermissionDefault::False:
            return endstone::PermissionDefault::False;
        case PermissionDefault::Operator:
            return endstone::PermissionDefault::Operator;
        case PermissionDefault::NotOperator:
            return endstone::PermissionDefault::NotOperator;
        case PermissionDefault::Console:
            return endstone::PermissionDefault::Console;
    }
    return endstone::PermissionDefault::Operator;
}

void describe_plugin(endstone::detail::PluginDescriptionBuilder &builder)
{
    for (const CommandSpec &spec : kCommands) {
        std::string_view aliases = spec.aliases;
        auto &command = builder.command(std::string(spec.name));
        command.description(std::string(spec.description)).usages(std::string(spec.usage));
        if (!spec.permission.empty()) {
            command.permissions(std::string(spec.permission));
        }
        while (!aliases.empty()) {
            const std::size_t separator = aliases.find('|');
            const std::string_view alias = separator == std::string_view::npos ? aliases : aliases.substr(0, separator);
            if (!alias.empty()) {
                command.aliases(std::string(alias));
            }
            aliases = separator == std::string_view::npos ? std::string_view{} : aliases.substr(separator + 1);
        }
    }
    for (const PermissionSpec &spec : kPermissions) {
        builder.permission(std::string(spec.node))
            .description(std::string(spec.description))
            .default_(to_endstone(spec.default_value));
    }
}

}  // namespace edi::detail