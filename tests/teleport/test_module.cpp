// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Module composition tests: every command handler is bound through the core
// registry, the four menu ids are contributed (so the clock menu does not fall
// back to its synthesized pages), and shutdown unsubscribes/clears everything.
//
// /tp note: the teleport module binds NO /tp handler. The plugin leaves /tp to
// the built-in BDS command and does not provide a /tpp alias; /tphere remains the
// operator "bring a player" flow. (The frozen core command table still declares
// /tp, which is a core-scope concern.)

#include <string>
#include <vector>

#include "teleport_fixture.h"

using namespace teleporttest;

TEST_CASE(module_contributes_commands_and_menu_ids)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));

    CHECK_EQ(env.commands.bound_count(), static_cast<std::size_t>(16));
    for (std::string_view command :
         {"tpa", "tpahere", "tpaccept", "tpdeny", "tphere", "back", "spawn", "sethome", "home", "delhome",
          "homes", "setwarp", "warp", "delwarp", "warps", "suicide"}) {
        CHECK(env.commands.is_bound(command));
    }

    // Every teleport/home/warp/suicide menu id is owned by a module, so the
    // clock menu's built-in fallback for those sections is suppressed.
    for (std::string_view node : {"xxhh_edi.command.tpa", "xxhh_edi.command.menu", "xxhh_edi.command.home",
                                  "xxhh_edi.command.suicide"}) {
        env.permissions.nodes.insert(std::string(node));
    }
    const edi::MenuContext context{alice, env.messages, env.forms, env.permissions};
    for (std::string_view id : {"teleport", "home", "warp", "suicide"}) {
        CHECK(find_menu_entry(env.menu, context, id).has_value());
    }

    // The plugin binds no /tp handler and does not invent a /tpp alias.
    CHECK(!env.commands.is_bound("tp"));
    CHECK(!env.commands.is_bound("tpp"));
}

TEST_CASE(module_permission_defaults_match_the_contract)
{
    for (const edi::CommandSpec &spec : edi::kCommands) {

        if (spec.name == "sethome" || spec.name == "home") {
            CHECK_EQ(static_cast<int>(spec.default_value), static_cast<int>(edi::PermissionDefault::True));
        }
        if (spec.name == "setwarp" || spec.name == "delwarp") {
            CHECK_EQ(static_cast<int>(spec.default_value), static_cast<int>(edi::PermissionDefault::Operator));
        }
        if (spec.name == "suicide") {
            CHECK_EQ(static_cast<int>(spec.default_value), static_cast<int>(edi::PermissionDefault::True));
        }
    }
}

TEST_CASE(module_shutdown_clears_events_and_menu_entries)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));
    env.permissions.nodes.insert("xxhh_edi.command.tpa");
    env.permissions.nodes.insert("xxhh_edi.command.home");
    env.permissions.nodes.insert("xxhh_edi.command.suicide");

    const edi::MenuContext context{alice, env.messages, env.forms, env.permissions};
    CHECK(env.menu.visible_entries(context).size() >= 4);
    CHECK(env.events.subscriber_count() >= 3);

    env.shutdown_modules();
    CHECK_EQ(env.events.subscriber_count(), static_cast<std::size_t>(0));
    CHECK_EQ(env.menu.size(), static_cast<std::size_t>(0));
}
TEST_CASE(module_does_not_provide_tp)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));

    // No handler is bound for /tp, so the command registry cannot dispatch it.
    CHECK(!env.commands.is_bound("tp"));
    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.tp");
    CHECK(!env.dispatch("tp", as, {"Alice"}));
    CHECK(env.world.teleports.empty());
}