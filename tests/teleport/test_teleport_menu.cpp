// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Teleport menu page tests: pending requests with accept/deny, online player
// list (click = send /tpa), /back and /spawn buttons, pagination by the menu
// page size, permission/liveness re-checks, and the expiry auto-refresh.

#include <string>
#include <vector>

#include "teleport_fixture.h"

using namespace teleporttest;

namespace {

edi::MenuContext teleport_menu_context(TestEnv &env, const edi::PlayerRef &player)
{
    return edi::MenuContext{player, env.messages, env.forms, env.permissions};
}

void allow_teleport_menu(TestEnv &env)
{
    env.permissions.nodes.insert("xxhh_edi.command.tpa");
    env.permissions.nodes.insert("xxhh_edi.command.tpaccept");
    env.permissions.nodes.insert("xxhh_edi.command.tpdeny");
}

void open_page(TestEnv &env, const edi::PlayerRef &player)
{
    const auto entry = find_menu_entry(env.menu, teleport_menu_context(env, player), "teleport");
    REQUIRE(entry.has_value());
    REQUIRE(static_cast<bool>(entry->open));
    entry->open(teleport_menu_context(env, player));
}

}  // namespace

TEST_CASE(teleport_menu_shows_pending_players_and_actions)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    const edi::PlayerRef bob = make_player(kUuidBob, "Bob");
    const edi::PlayerRef carol = make_player(kUuidCarol, "Carol");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));
    env.add_player(bob, make_position("overworld", 10.0, 64.0, 10.0));
    env.add_player(carol, make_position("overworld", 20.0, 64.0, 20.0));
    allow_teleport_menu(env);
    env.permissions.nodes.insert("xxhh_edi.command.back");
    env.permissions.nodes.insert("xxhh_edi.command.spawn");

    editest::FakeSender bs = env.person(bob);
    bs.nodes.insert("xxhh_edi.command.tpa");
    CHECK(env.dispatch("tpa", bs, {"Alice"}));

    open_page(env, alice);
    const edi::FormModel *form = env.forms.current_model(alice.uuid);
    REQUIRE(form != nullptr);
    CHECK_EQ(static_cast<int>(form->kind), static_cast<int>(edi::FormKind::action));
    CHECK(has_button(*form, "tpaccept:Bob"));
    CHECK(has_button(*form, "tpdeny:Bob"));
    CHECK(has_button(*form, "tpa:Bob"));
    CHECK(has_button(*form, "tpa:Carol"));
    CHECK(!has_button(*form, "tpa:Alice"));  // never list the page owner
    CHECK(has_button(*form, "tpback"));
    CHECK(has_button(*form, "tpspawn"));
    CHECK(has_label_containing(*form, "Bob"));

    // Accept from the page moves the requester to the page owner.
    env.forms.submit_action(alice.uuid, "tpaccept:Bob");
    REQUIRE(env.world.teleports.size() == 1);
    CHECK_EQ(env.world.teleports[0].uuid, bob.uuid);
    CHECK_EQ(env.world.teleports[0].destination.pos.x, 0.5);
    CHECK(env.messages.saw(alice.uuid, "Accepted the teleport request from Bob"));

    // Deny from the page notifies the requester and does not teleport.
    editest::FakeSender cs = env.person(carol);
    cs.nodes.insert("xxhh_edi.command.tpa");
    CHECK(env.dispatch("tpa", cs, {"Alice"}));
    open_page(env, alice);
    env.forms.submit_action(alice.uuid, "tpdeny:Carol");
    CHECK(env.messages.saw(carol.uuid, "Alice denied your teleport request"));
    CHECK_EQ(env.world.teleports.size(), static_cast<std::size_t>(1));
}

TEST_CASE(teleport_menu_click_sends_request_and_rechecks_permissions)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    const edi::PlayerRef bob = make_player(kUuidBob, "Bob");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));
    env.add_player(bob, make_position("overworld", 10.0, 64.0, 10.0));
    allow_teleport_menu(env);

    open_page(env, alice);
    env.forms.submit_action(alice.uuid, "tpa:Bob");
    CHECK(env.messages.saw(bob.uuid, "Alice requested to teleport to you"));

    // Removing the permission before the click must deny the action.
    editest::FakeSender bs = env.person(bob);
    bs.nodes.insert("xxhh_edi.command.tpa");
    CHECK(env.dispatch("tpa", bs, {"Alice"}));
    open_page(env, alice);
    env.permissions.nodes.erase("xxhh_edi.command.tpaccept");
    env.forms.submit_action(alice.uuid, "tpaccept:Bob");
    CHECK(env.messages.saw(alice.uuid, "You do not have permission to do that."));
    CHECK(env.world.teleports.empty());
    env.permissions.nodes.insert("xxhh_edi.command.tpaccept");

    // A requester that went offline between rendering and clicking is reported.
    CHECK(env.dispatch("tpa", bs, {"Alice"}));
    open_page(env, alice);
    env.world.remove_player(bob.uuid);
    env.forms.submit_action(alice.uuid, "tpaccept:Bob");
    CHECK(env.messages.saw(alice.uuid, "The requesting player is no longer online."));
    CHECK(env.world.teleports.empty());
}

TEST_CASE(teleport_menu_expiry_refreshes_the_page)
{
    TestEnv env;
    env.config.teleport.tpa_request_ttl_seconds = 10;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    const edi::PlayerRef bob = make_player(kUuidBob, "Bob");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));
    env.add_player(bob, make_position("overworld", 10.0, 64.0, 10.0));
    allow_teleport_menu(env);

    editest::FakeSender bs = env.person(bob);
    bs.nodes.insert("xxhh_edi.command.tpa");
    CHECK(env.dispatch("tpa", bs, {"Alice"}));
    open_page(env, alice);
    REQUIRE(env.forms.current_model(alice.uuid) != nullptr);
    CHECK(has_button(*env.forms.current_model(alice.uuid), "tpaccept:Bob"));

    // The page schedules a refresh at the earliest request expiry.
    env.clock.advance(11000);
    env.scheduler.advance(0);
    const edi::FormModel *refreshed = env.forms.current_model(alice.uuid);
    REQUIRE(refreshed != nullptr);
    CHECK(!has_button(*refreshed, "tpaccept:Bob"));
    CHECK(has_label_containing(*refreshed, "no pending teleport request"));
}

TEST_CASE(teleport_menu_pagination_uses_menu_page_size)
{
    TestEnv env;
    env.config.menu.page_size = 1;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    const edi::PlayerRef bob = make_player(kUuidBob, "Bob");
    const edi::PlayerRef carol = make_player(kUuidCarol, "Carol");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));
    env.add_player(bob, make_position("overworld", 10.0, 64.0, 10.0));
    env.add_player(carol, make_position("overworld", 20.0, 64.0, 20.0));
    allow_teleport_menu(env);

    open_page(env, alice);
    const edi::FormModel *page_one = env.forms.current_model(alice.uuid);
    REQUIRE(page_one != nullptr);
    CHECK(page_one->content.find("Page 1/2") != std::string::npos);
    CHECK(has_button(*page_one, "tpa:Bob"));
    CHECK(!has_button(*page_one, "tpa:Carol"));
    CHECK(has_button(*page_one, "next"));

    env.forms.submit_action(alice.uuid, "next");
    const edi::FormModel *page_two = env.forms.current_model(alice.uuid);
    REQUIRE(page_two != nullptr);
    CHECK(page_two->content.find("Page 2/2") != std::string::npos);
    CHECK(has_button(*page_two, "tpa:Carol"));
    CHECK(has_button(*page_two, "prev"));
}

TEST_CASE(teleport_menu_back_and_spawn_buttons)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));
    allow_teleport_menu(env);
    env.permissions.nodes.insert("xxhh_edi.command.back");
    env.permissions.nodes.insert("xxhh_edi.command.spawn");

    edi::PlayerStateRecord state;
    state.uuid = alice.uuid;
    state.back_kind = edi::BackKind::death;
    state.back_position = make_position("overworld", 6.0, 64.0, 8.0);
    state.back_at = 1000;
    state.updated_at = 1000;
    REQUIRE(env.player_state.record_back(state).ok());

    open_page(env, alice);
    env.forms.submit_action(alice.uuid, "tpback");
    REQUIRE(env.world.teleports.size() == 1);
    CHECK_EQ(static_cast<int>(env.world.teleports[0].cause), static_cast<int>(edi::TeleportCause::back));
    CHECK_EQ(env.world.teleports[0].destination.pos.x, 6.5);

    open_page(env, alice);
    env.forms.submit_action(alice.uuid, "tpspawn");
    REQUIRE(env.world.teleports.size() == 2);
    CHECK_EQ(static_cast<int>(env.world.teleports[1].cause), static_cast<int>(edi::TeleportCause::spawn));
    CHECK_EQ(env.world.teleports[1].destination.pos.y, 65.0);
}