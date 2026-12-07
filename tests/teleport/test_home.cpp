// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Home and warp tests: SQLite persistence, limits, name validation, menu pages
// (teleport / delete confirmation / set-home modal / pagination / permissions).

#include <string>
#include <vector>

#include "modules/teleport/teleport_common.h"

#include "teleport_fixture.h"

using namespace teleporttest;

namespace {
bool out_has(const editest::FakeSender &sender, std::string_view needle)
{
    for (const auto &line : sender.output) {
        if (line.second.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}
}  // namespace

namespace {

edi::MenuContext menu_context(TestEnv &env, const edi::PlayerRef &player)
{
    return edi::MenuContext{player, env.messages, env.forms, env.permissions};
}

void seed_home(TestEnv &env, const edi::PlayerRef &player, std::string name, double x, double z)
{
    edi::HomeRecord home;
    home.owner_uuid = player.uuid;
    home.name = std::move(name);
    home.position = make_position("overworld", x, 64.0, z);
    home.created_at = 1;
    home.updated_at = 1;
    REQUIRE(env.homes_repo.upsert(home).ok());
}

void seed_warp(TestEnv &env, std::string name, double x, double z)
{
    edi::WarpRecord warp;
    warp.name = std::move(name);
    warp.position = make_position("overworld", x, 64.0, z);
    warp.created_by = "CONSOLE";
    warp.created_at = 1;
    warp.updated_at = 1;
    REQUIRE(env.warps_repo.upsert(warp).ok());
}

}  // namespace

TEST_CASE(home_set_list_delete_and_limits)
{
    TestEnv env;
    env.config.homes.max_homes = 2;
    env.config.homes.overwrite_existing = true;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 1.5, 64.0, 2.5));

    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.sethome");
    as.nodes.insert("xxhh_edi.command.homes");
    as.nodes.insert("xxhh_edi.command.delhome");
    CHECK(env.dispatch("sethome", as, {}));
    CHECK(env.messages.saw(alice.uuid, "Home \"home\" has been set."));
    CHECK(env.dispatch("sethome", as, {"work"}));
    CHECK(env.messages.saw(alice.uuid, "Home \"work\" has been set."));

    CHECK(env.dispatch("homes", as, {}));
    CHECK(out_has(as, "Homes of Alice:"));
    CHECK(out_has(as, "home  overworld 1.5 64.0 2.5"));

    // Limit from config.toml: a third home is refused with the configured value.
    CHECK(env.dispatch("sethome", as, {"third"}));
    CHECK(env.messages.saw(alice.uuid, "You have reached the home limit (2)."));
    // The unlimited bypass node is honoured.
    env.permissions.nodes.insert("xxhh_edi.homes.unlimited");
    CHECK(env.dispatch("sethome", as, {"third"}));
    CHECK(env.messages.saw(alice.uuid, "Home \"third\" has been set."));

    // Duplicate names overwrite by default and can be refused by config.
    env.config.homes.overwrite_existing = false;
    CHECK(env.dispatch("sethome", as, {"work"}));
    CHECK(out_has(as, "already exists"));
    env.config.homes.overwrite_existing = true;

    // Invalid names are rejected.
    CHECK(env.dispatch("sethome", as, {"bad/name"}));
    CHECK(env.messages.saw(alice.uuid, "Invalid name: bad/name"));

    CHECK(env.dispatch("delhome", as, {"work"}));
    CHECK(env.messages.saw(alice.uuid, "Home \"work\" has been deleted."));
    CHECK(env.dispatch("delhome", as, {"work"}));
    CHECK(env.messages.saw(alice.uuid, "Home \"work\" was not found."));
}

TEST_CASE(home_menu_lists_actions_and_rechecks_permissions)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.5, 64.0, 0.5));
    seed_home(env, alice, "home", 10.0, 10.0);
    seed_home(env, alice, "work", 20.0, 20.0);
    env.permissions.nodes.insert("xxhh_edi.command.home");

    const auto entry = find_menu_entry(env.menu, menu_context(env, alice), "home");
    REQUIRE(entry.has_value());
    REQUIRE(static_cast<bool>(entry->open));
    entry->open(menu_context(env, alice));

    const edi::FormModel *form = env.forms.current_model(alice.uuid);
    REQUIRE(form != nullptr);
    CHECK_EQ(static_cast<int>(form->kind), static_cast<int>(edi::FormKind::action));
    CHECK(has_button(*form, "home:home"));
    CHECK(has_button(*form, "home:work"));
    CHECK(has_button(*form, "delete:work"));
    CHECK(has_button(*form, "sethome"));

    // Clicking a home teleports (safe landing resolution runs).
    CHECK(env.world.teleports.empty());
    env.forms.submit_action(alice.uuid, "home:home");
    REQUIRE(env.world.teleports.size() == 1);
    CHECK_EQ(env.world.teleports[0].destination.pos.x, 10.5);
    CHECK_EQ(static_cast<int>(env.world.teleports[0].cause), static_cast<int>(edi::TeleportCause::home));

    // Permission is re-checked on the click, not only when the menu is rendered.
    const auto entry_again = find_menu_entry(env.menu, menu_context(env, alice), "home");
    REQUIRE(entry_again.has_value());
    entry_again->open(menu_context(env, alice));
    env.permissions.nodes.erase("xxhh_edi.command.home");
    env.forms.submit_action(alice.uuid, "home:home");
    CHECK(env.messages.saw(alice.uuid, "You do not have permission to do that."));
    CHECK_EQ(env.world.teleports.size(), static_cast<std::size_t>(1));
    env.permissions.nodes.insert("xxhh_edi.command.home");

    // Delete opens a confirmation MessageForm, and confirming removes the home.
    const auto entry_delete = find_menu_entry(env.menu, menu_context(env, alice), "home");
    REQUIRE(entry_delete.has_value());
    entry_delete->open(menu_context(env, alice));
    env.forms.submit_action(alice.uuid, "delete:work");
    const edi::FormModel *confirm = env.forms.current_model(alice.uuid);
    REQUIRE(confirm != nullptr);
    CHECK_EQ(static_cast<int>(confirm->kind), static_cast<int>(edi::FormKind::message));
    env.forms.submit_message(alice.uuid, 0);
    CHECK(env.messages.saw(alice.uuid, "Home \"work\" has been deleted."));
    CHECK(!env.homes_repo.get(alice.uuid, "work").ok());

    // Cancel leaves the home alone.
    const auto entry_cancel = find_menu_entry(env.menu, menu_context(env, alice), "home");
    REQUIRE(entry_cancel.has_value());
    entry_cancel->open(menu_context(env, alice));
    env.forms.submit_action(alice.uuid, "delete:home");
    env.forms.submit_message(alice.uuid, 1);
    CHECK(env.homes_repo.get(alice.uuid, "home").ok());

    // Set-home opens a ModalForm; its value is applied to the current position.
    env.world.positions[alice.uuid] = make_position("overworld", 0.5, 64.0, 0.5);
    const auto entry_set = find_menu_entry(env.menu, menu_context(env, alice), "home");
    REQUIRE(entry_set.has_value());
    entry_set->open(menu_context(env, alice));
    env.forms.submit_action(alice.uuid, "sethome");
    const edi::FormModel *modal = env.forms.current_model(alice.uuid);
    REQUIRE(modal != nullptr);
    CHECK_EQ(static_cast<int>(modal->kind), static_cast<int>(edi::FormKind::modal));
    REQUIRE(!modal->controls.empty());
    CHECK(std::holds_alternative<edi::FormInput>(modal->controls.front()));
    env.forms.submit_modal(alice.uuid, {"office"});
    CHECK(env.messages.saw(alice.uuid, "Home \"office\" has been set."));
    const edi::Outcome<edi::HomeRecord> office = env.homes_repo.get(alice.uuid, "office");
    REQUIRE(office.ok());
    CHECK_EQ(office.value.position.pos.x, 0.5);
}

TEST_CASE(home_menu_pagination_uses_menu_page_size)
{
    TestEnv env;
    env.config.menu.page_size = 2;
    env.config.homes.max_homes = 10;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));
    seed_home(env, alice, "one", 1.0, 1.0);
    seed_home(env, alice, "two", 2.0, 2.0);
    seed_home(env, alice, "three", 3.0, 3.0);
    env.permissions.nodes.insert("xxhh_edi.command.home");

    const auto entry = find_menu_entry(env.menu, menu_context(env, alice), "home");
    REQUIRE(entry.has_value());
    entry->open(menu_context(env, alice));
    const edi::FormModel *page_one = env.forms.current_model(alice.uuid);
    REQUIRE(page_one != nullptr);
    CHECK(page_one->content.find("Page 1/2") != std::string::npos);
    CHECK(has_label_containing(*page_one, "one"));
    CHECK(has_button(*page_one, "next"));

    env.forms.submit_action(alice.uuid, "next");
    const edi::FormModel *page_two = env.forms.current_model(alice.uuid);
    REQUIRE(page_two != nullptr);
    CHECK(page_two->content.find("Page 2/2") != std::string::npos);
    CHECK(has_label_containing(*page_two, "two"));
    CHECK(has_button(*page_two, "prev"));
}

TEST_CASE(warp_list_filters_by_permission_and_teleports)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));
    seed_warp(env, "base", 4.0, 4.0);
    seed_warp(env, "mine", 8.0, 8.0);

    // Without any warp node the page reports that nothing is available.
    const auto entry = find_menu_entry(env.menu, menu_context(env, alice), "warp");
    REQUIRE(entry.has_value());
    entry->open(menu_context(env, alice));
    CHECK(env.messages.saw(alice.uuid, "No warps are available to you"));

    // A specific per-warp node exposes only that warp.
    env.permissions.nodes.insert("xxhh_edi.warp.base");
    const auto entry_specific = find_menu_entry(env.menu, menu_context(env, alice), "warp");
    REQUIRE(entry_specific.has_value());
    entry_specific->open(menu_context(env, alice));
    const edi::FormModel *form = env.forms.current_model(alice.uuid);
    REQUIRE(form != nullptr);
    CHECK(has_button(*form, "warp:base"));
    CHECK(!has_button(*form, "warp:mine"));

    env.forms.submit_action(alice.uuid, "warp:base");
    REQUIRE(env.world.teleports.size() == 1);
    CHECK_EQ(env.world.teleports[0].destination.pos.x, 4.5);
    CHECK_EQ(static_cast<int>(env.world.teleports[0].cause), static_cast<int>(edi::TeleportCause::warp));

    // The base command node exposes every warp.
    env.permissions.nodes.insert("xxhh_edi.command.warp");
    const auto entry_all = find_menu_entry(env.menu, menu_context(env, alice), "warp");
    REQUIRE(entry_all.has_value());
    entry_all->open(menu_context(env, alice));
    const edi::FormModel *all = env.forms.current_model(alice.uuid);
    REQUIRE(all != nullptr);
    CHECK(has_button(*all, "warp:base"));
    CHECK(has_button(*all, "warp:mine"));
}

TEST_CASE(warp_empty_list_has_clear_message)
{
    TestEnv env;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));
    env.permissions.nodes.insert("xxhh_edi.command.warp");

    const auto entry = find_menu_entry(env.menu, menu_context(env, alice), "warp");
    REQUIRE(entry.has_value());
    entry->open(menu_context(env, alice));
    CHECK(env.messages.saw(alice.uuid, "No warps have been defined yet."));
    CHECK(env.forms.current_model(alice.uuid) == nullptr);
}

TEST_CASE(home_warp_and_back_persist_across_database_reopen)
{
    TestEnv env;
    env.config.homes.max_homes = 10;
    env.enable_modules();
    const edi::PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.add_player(alice, make_position("overworld", 0.0, 64.0, 0.0));

    editest::FakeSender as = env.person(alice);
    as.nodes.insert("xxhh_edi.command.sethome");
    as.nodes.insert("xxhh_edi.command.setwarp");
    CHECK(env.dispatch("sethome", as, {"base"}));
    CHECK(env.dispatch("setwarp", as, {"hub"}));

    edi::PlayerStateRecord state;
    state.uuid = alice.uuid;
    state.back_kind = edi::BackKind::teleport;
    state.back_position = make_position("overworld", 7.0, 64.0, 7.0);
    state.back_at = 1000;
    state.updated_at = 1000;
    REQUIRE(env.player_state.record_back(state).ok());

    env.shutdown_modules();
    env.db.close();
    REQUIRE(env.db.open(env.temp.file("teleport.db").string()).ok());
    env.enable_modules();
    env.world.teleports.clear();

    editest::FakeSender after = env.person(alice);
    after.nodes.insert("xxhh_edi.command.homes");
    after.nodes.insert("xxhh_edi.command.warps");
    after.nodes.insert("xxhh_edi.command.warp");
    after.nodes.insert("xxhh_edi.command.back");
    CHECK(env.dispatch("homes", after, {}));
    CHECK(out_has(after, "base  overworld 0.0 64.0 0.0"));
    CHECK(env.dispatch("warps", after, {}));
    CHECK(out_has(after, "hub  overworld 0.0 64.0 0.0"));

    CHECK(env.dispatch("warp", after, {"hub"}));
    REQUIRE(env.world.teleports.size() == 1);
    CHECK_EQ(static_cast<int>(env.world.teleports[0].cause), static_cast<int>(edi::TeleportCause::warp));

    CHECK(env.dispatch("back", after, {}));
    REQUIRE(env.world.teleports.size() == 2);
    CHECK_EQ(env.world.teleports[1].destination.pos.x, 7.5);
    CHECK(env.messages.saw(alice.uuid, "Returned to your previous location"));
}