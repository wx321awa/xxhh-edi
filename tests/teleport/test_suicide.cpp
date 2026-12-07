// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// /suicide tests: 15s confirmation window, cancel/close, expiry, permission and
// online re-validation at submit time, cleanup on quit/death, audit trail, and
// the menu entry.

#include <string>
#include <vector>

#include "teleport_fixture.h"

using namespace teleporttest;

namespace {

edi::MenuContext suicide_menu_context(TestEnv &env, const edi::PlayerRef &player)
{
    return edi::MenuContext{player, env.messages, env.forms, env.permissions};
}

bool audit_contains(TestEnv &env, std::string_view needle)
{
    const edi::Outcome<std::vector<std::string>> rows = env.audit.list(20);
    if (!rows.ok()) {
        return false;
    }
    for (const std::string &row : rows.value) {
        if (row.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE(suicide_confirm_cancel_and_death_record)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 3.0, 64.0, 4.0));
    env.permissions.nodes.insert("xxhh_edi.command.suicide");

    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.suicide");

    CHECK(env.dispatch("suicide", as, {}));
    const edi::FormModel *form = env.forms.current_model(alice.uuid);
    REQUIRE(form != nullptr);
    CHECK_EQ(static_cast<int>(form->kind), static_cast<int>(edi::FormKind::message));
    CHECK(form->title.find("Are you sure") != std::string::npos);
    CHECK_EQ(form->controls.size(), static_cast<std::size_t>(2));

    // Button 2 cancels, nothing dies.
    env.forms.submit_message(alice.uuid, 1);
    CHECK(env.world.kills.empty());

    // The command opens a fresh confirmation and button 1 kills.
    CHECK(env.dispatch("suicide", as, {}));
    REQUIRE(env.forms.current_model(alice.uuid) != nullptr);
    env.forms.submit_message(alice.uuid, 0);
    REQUIRE(env.world.kills.size() == 1);
    CHECK_EQ(env.world.kills.front(), alice.uuid);
    CHECK(env.messages.saw(alice.uuid, "You died."));
    CHECK(audit_contains(env, "suicide"));

    // A dead player cannot start another confirmation.
    CHECK(env.dispatch("suicide", as, {}));
    CHECK(env.messages.saw(alice.uuid, "This feature is not available on this server."));
    CHECK_EQ(env.world.kills.size(), static_cast<std::size_t>(1));
}

TEST_CASE(suicide_expires_and_revalidates_at_submit)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 3.0, 64.0, 4.0));
    env.permissions.nodes.insert("xxhh_edi.command.suicide");
    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.suicide");

    // Expiry: after 15 seconds the pending confirmation is dropped.
    CHECK(env.dispatch("suicide", as, {}));
    env.clock.advance(16000);
    env.scheduler.advance(0);  // run the expiry timer queued at request time
    CHECK(!env.forms.has_active(alice.uuid));
    CHECK(env.messages.saw(alice.uuid, "The suicide confirmation expired."));
    CHECK(env.world.kills.empty());

    // Permission is checked again at submit time.
    CHECK(env.dispatch("suicide", as, {}));
    env.permissions.nodes.erase("xxhh_edi.command.suicide");
    env.forms.submit_message(alice.uuid, 0);
    CHECK(env.messages.saw(alice.uuid, "You do not have permission to do that."));
    CHECK(env.world.kills.empty());
    env.permissions.nodes.insert("xxhh_edi.command.suicide");

    // Online state is checked again at submit time.
    CHECK(env.dispatch("suicide", as, {}));
    env.world.remove_player(alice.uuid);
    env.forms.submit_message(alice.uuid, 0);
    CHECK(env.messages.saw(alice.uuid, "Could not apply the suicide."));
    CHECK(env.world.kills.empty());
}

TEST_CASE(suicide_cleanup_on_quit_death_and_kill_failure)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 3.0, 64.0, 4.0));
    env.permissions.nodes.insert("xxhh_edi.command.suicide");
    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.suicide");

    // Quit drops the pending confirmation; a stale form submit cannot kill.
    CHECK(env.dispatch("suicide", as, {}));
    env.events.dispatch_quit(edi::QuitEvent{alice, 100});
    env.forms.submit_message(alice.uuid, 0);
    CHECK(env.world.kills.empty());

    // Death also drops it.
    CHECK(env.dispatch("suicide", as, {}));
    edi::DeathEvent death;
    death.player = alice;
    death.position = make_position("overworld", 3.0, 64.0, 4.0);
    death.cause = "fall";
    death.at = 200;
    env.events.dispatch_death(death);
    env.forms.submit_message(alice.uuid, 0);
    CHECK(env.world.kills.empty());

    // The adapter refusing the kill is reported and does not write an audit row.
    env.world.kill_fails = true;
    CHECK(env.dispatch("suicide", as, {}));
    env.forms.submit_message(alice.uuid, 0);
    CHECK(env.messages.saw(alice.uuid, "Could not apply the suicide."));
    CHECK(env.world.kills.empty());
}

TEST_CASE(suicide_menu_entry_opens_the_same_confirmation)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));

    // The entry is permission-filtered.
    CHECK(!find_menu_entry(env.menu, suicide_menu_context(env, alice), "suicide").has_value());
    env.permissions.nodes.insert("xxhh_edi.command.suicide");
    const auto entry = find_menu_entry(env.menu, suicide_menu_context(env, alice), "suicide");
    REQUIRE(entry.has_value());
    REQUIRE(static_cast<bool>(entry->open));
    entry->open(suicide_menu_context(env, alice));
    REQUIRE(env.forms.current_model(alice.uuid) != nullptr);
    CHECK_EQ(static_cast<int>(env.forms.current_model(alice.uuid)->kind),
             static_cast<int>(edi::FormKind::message));
    env.forms.submit_message(alice.uuid, 0);
    CHECK_EQ(env.world.kills.size(), static_cast<std::size_t>(1));
}