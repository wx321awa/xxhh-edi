// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Verifies that the frozen contract is translated into exactly the Endstone
// metadata the loader discovers: 23 commands, 28 permissions, API version
// "0.11", aliases, usages, descriptions and permission defaults.

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/registration.h"
#include "edi/core/contract.h"

#include "endstone/command/command.h"
#include "endstone/permissions/permission.h"
#include "endstone/plugin/plugin_description.h"

#include "test_support.h"

using namespace edi;

namespace {

[[nodiscard]] std::vector<std::string> split_aliases(std::string_view aliases)
{
    std::vector<std::string> result;
    while (!aliases.empty()) {
        const std::size_t separator = aliases.find('|');
        const std::string_view part = separator == std::string_view::npos ? aliases : aliases.substr(0, separator);
        if (!part.empty()) {
            result.emplace_back(part);
        }
        aliases = separator == std::string_view::npos ? std::string_view{} : aliases.substr(separator + 1);
    }
    return result;
}

}  // namespace

TEST_CASE(registration_description_matches_contract)
{
    endstone::detail::PluginDescriptionBuilder builder;
    detail::describe_plugin(builder);
    const endstone::PluginDescription description =
        builder.build(std::string(kPluginName), std::string(kPluginVersion));

    CHECK_EQ(description.getName(), std::string("xxhh_edi"));
    CHECK_EQ(description.getVersion(), std::string("0.1.0"));
    CHECK_EQ(description.getAPIVersion(), std::string("0.11"));

    std::vector<endstone::Command> commands = description.getCommands();
    REQUIRE(commands.size() == 23);
    std::unordered_map<std::string, const endstone::Command *> by_name;
    for (const endstone::Command &command : commands) {
        by_name.emplace(command.getName(), &command);
    }
    CHECK_EQ(by_name.size(), static_cast<std::size_t>(23));

    for (const CommandSpec &spec : kCommands) {
        const auto it = by_name.find(std::string(spec.name));
        REQUIRE(it != by_name.end());
        const endstone::Command &command = *it->second;
        CHECK_EQ(command.getDescription(), std::string(spec.description));
        const std::vector<std::string> usages = command.getUsages();
        REQUIRE(usages.size() == 1);
        CHECK_EQ(usages[0], std::string(spec.usage));

        const std::vector<std::string> expected_aliases = split_aliases(spec.aliases);
        const std::vector<std::string> actual_aliases = command.getAliases();
        CHECK_EQ(actual_aliases.size(), expected_aliases.size());
        for (const std::string &alias : expected_aliases) {
            const bool found = std::find(actual_aliases.begin(), actual_aliases.end(), alias) != actual_aliases.end();
            CHECK(found);
        }

        const std::vector<std::string> permissions = command.getPermissions();
        if (spec.permission.empty()) {
            CHECK(permissions.empty());
        }
        else {
            REQUIRE(permissions.size() == 1);
            CHECK_EQ(permissions[0], std::string(spec.permission));
        }
    }

    std::vector<endstone::Permission> permissions = description.getPermissions();
    REQUIRE(permissions.size() == 28);
    std::unordered_map<std::string, const endstone::Permission *> permission_by_name;
    for (const endstone::Permission &permission : permissions) {
        permission_by_name.emplace(permission.getName(), &permission);
    }
    CHECK_EQ(permission_by_name.size(), static_cast<std::size_t>(28));

    for (const PermissionSpec &spec : kPermissions) {
        const auto it = permission_by_name.find(std::string(spec.node));
        REQUIRE(it != permission_by_name.end());
        CHECK_EQ(it->second->getName(), std::string(spec.node));
        CHECK_EQ(it->second->getDescription(), std::string(spec.description));
        CHECK_EQ(it->second->getDefault(), detail::to_endstone(spec.default_value));
    }

    // Every declared command permission must exist in the permission table,
    // except the bare /xedi entry point which is intentionally open.
    std::unordered_set<std::string> nodes;
    for (const PermissionSpec &spec : kPermissions) {
        nodes.emplace(spec.node);
    }
    for (const CommandSpec &spec : kCommands) {
        if (spec.permission.empty()) {
            continue;
        }
        CHECK(nodes.count(std::string(spec.permission)) != 0);
    }

    // The balance command advertises both aliases.
    const auto balance = by_name.find("balance");
    REQUIRE(balance != by_name.end());
    const std::vector<std::string> balance_aliases = balance->second->getAliases();
    CHECK(std::find(balance_aliases.begin(), balance_aliases.end(), "bal") != balance_aliases.end());
    CHECK(std::find(balance_aliases.begin(), balance_aliases.end(), "money") != balance_aliases.end());
}

TEST_CASE(registration_permission_defaults_cover_all_variants)
{
    CHECK_EQ(detail::to_endstone(PermissionDefault::True), endstone::PermissionDefault::True);
    CHECK_EQ(detail::to_endstone(PermissionDefault::False), endstone::PermissionDefault::False);
    CHECK_EQ(detail::to_endstone(PermissionDefault::Operator), endstone::PermissionDefault::Operator);
    CHECK_EQ(detail::to_endstone(PermissionDefault::NotOperator), endstone::PermissionDefault::NotOperator);
    CHECK_EQ(detail::to_endstone(PermissionDefault::Console), endstone::PermissionDefault::Console);
}