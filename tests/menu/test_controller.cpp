// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Menu controller and module tests: clock interaction, permission filtering,
// pagination, subpage navigation, suicide confirmation and lifecycle.

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "edi/core/event.h"
#include "edi/core/form.h"
#include "edi/core/types.h"

#include "menu_controller.h"
#include "menu_module.h"
#include "menu_pages.h"
#include "test_harness.h"
#include "test_helpers.h"

#include "menu_fixture.h"

using namespace edi;

namespace {

void open_hub(menutest::Fixture &fixture, menu::MenuController &controller)
{
    controller.open_main(fixture.player);
    MENU_REQUIRE(fixture.forms.has_active(fixture.player_uuid));
}

[[nodiscard]] std::vector<std::string> button_actions(const FormModel &form)
{
    std::vector<std::string> actions;
    for (const FormControl &control : form.controls) {
        if (const auto *button = std::get_if<FormButton>(&control); button != nullptr) {
            actions.push_back(button->action);
        }
    }
    return actions;
}

[[nodiscard]] std::string label_text(const FormModel &form)
{
    for (const FormControl &control : form.controls) {
        if (const auto *label = std::get_if<FormLabel>(&control); label != nullptr) {
            return label->text;
        }
    }
    return {};
}

InteractEvent clock_event(const Uuid &uuid, InteractAction action = InteractAction::right_click_air,
                          std::string item = "minecraft:clock", bool has_item = true)
{
    InteractEvent event;
    event.player.uuid = uuid;
    event.player.name = "Steve";
    event.action = action;
    event.has_item = has_item;
    event.item_type = std::move(item);
    return event;
}

struct FakeTeleportState {
    bool pending{true};
    int opens{0};
    int forwarded{0};
};

/// Mimics the teleport module's menu contribution closely enough for the menu
/// capture: a pending block before the first divider, then player buttons.
MenuEntry make_fake_teleport_entry(const std::shared_ptr<FakeTeleportState> &state, menutest::FakeWorld &world)
{
    MenuEntry entry;
    entry.id = "teleport";
    entry.label = "Teleport";
    entry.order = 10;
    entry.permission = "xxhh_edi.command.tpa";
    entry.visible = [state](const MenuContext &) { return true; };
    entry.open = [state, &world](const MenuContext &context) {
        ++state->opens;
        FormModel form;
        form.kind = FormKind::action;
        form.title = "Teleport";
        if (state->pending) {
            form.controls.emplace_back(FormHeader{"Pending teleport requests"});
            form.controls.emplace_back(FormLabel{"Alice  (tpa)"});
            if (context.permissions.has(context.player.uuid, "xxhh_edi.command.tpaccept")) {
                form.controls.emplace_back(FormButton{"Accept", "", "tpaccept:Alice", true});
            }
            if (context.permissions.has(context.player.uuid, "xxhh_edi.command.tpdeny")) {
                form.controls.emplace_back(FormButton{"Deny", "", "tpdeny:Alice", true});
            }
        }
        else {
            form.controls.emplace_back(FormLabel{"There is no pending teleport request."});
        }
        form.controls.emplace_back(FormDivider{});
        form.controls.emplace_back(FormHeader{"Online players"});
        for (const PlayerRef &player : world.players) {
            if (player.uuid != context.player.uuid) {
                form.controls.emplace_back(FormButton{player.name, "", "tpa:" + player.name, true});
            }
        }
        form.controls.emplace_back(FormButton{"Close", "", std::string(kActionClose), true});
        (void)context.forms.open(context.player.uuid, form, [state](const FormResponse &) { ++state->forwarded; });
    };
    return entry;
}

[[nodiscard]] std::vector<PlayerRef> make_players(int count)
{
    std::vector<PlayerRef> players;
    for (int i = 1; i <= count; ++i) {
        const std::string suffix = i < 10 ? "0" + std::to_string(i) : std::to_string(i);
        players.push_back(PlayerRef{"00000000-0000-4000-8000-0000000000" + suffix, "player" + suffix});
    }
    return players;
}

[[nodiscard]] HomeRecord make_home(const Uuid &uuid, int index)
{
    HomeRecord home;
    home.owner_uuid = uuid;
    home.name = "home" + std::to_string(index);
    home.position.dimension = "overworld";
    home.position.pos = {static_cast<double>(index), 64.0, 0.0};
    return home;
}

[[nodiscard]] WarpRecord make_warp(int index)
{
    WarpRecord warp;
    warp.name = "warp" + std::to_string(index);
    warp.position.dimension = "overworld";
    warp.position.pos = {static_cast<double>(index), 64.0, 0.0};
    return warp;
}

}  // namespace

MENU_TEST_CASE(controller_hub_lists_builtin_sections_in_order)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());
    open_hub(fixture, controller);

    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->kind, FormKind::action);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));
    const std::vector<std::string> actions = button_actions(*form);
    const std::vector<std::string> expected{"open:teleport", "open:home",    "open:warp",
                                            "open:shop",     "open:balance", "open:suicide",
                                            "close"};
    MENU_REQUIRE(actions.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        MENU_CHECK_EQ(actions[i], expected[i]);
    }
}

MENU_TEST_CASE(controller_permission_filters_synth_and_registered_entries)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());
    fixture.permissions.denied = {"xxhh_edi.command.shop", "xxhh_edi.command.balance",
                                  "xxhh_edi.command.balance", "xxhh_edi.command.pay",
                                  "xxhh_edi.command.baltop", "xxhh_edi.command.sethome",
                                  "xxhh_edi.command.home", "xxhh_edi.command.delhome",
                                  "xxhh_edi.command.homes"};
    open_hub(fixture, controller);

    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(menutest::has_button(*form, "open:teleport"));
    MENU_CHECK(menutest::has_button(*form, "open:warp"));
    MENU_CHECK(menutest::has_button(*form, "open:suicide"));
    MENU_CHECK(!menutest::has_button(*form, "open:shop"));
    MENU_CHECK(!menutest::has_button(*form, "open:balance"));
    MENU_CHECK(!menutest::has_button(*form, "open:home"));

    MenuEntry custom;
    custom.id = "custom";
    custom.label = "Custom";
    custom.order = 70;
    custom.permission = "test.custom";
    custom.open = [](const MenuContext &) {};
    fixture.entries.add(custom);
    fixture.permissions.denied.insert("test.custom");
    open_hub(fixture, controller);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(!menutest::has_button(*form, "open:custom"));

    fixture.permissions.denied.erase("test.custom");
    open_hub(fixture, controller);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(menutest::has_button(*form, "open:custom"));
    MENU_CHECK_EQ(menutest::button_text(*form, "open:custom"), std::string("Custom"));
}

MENU_TEST_CASE(controller_relocalizes_module_labels_for_the_player)
{
    menutest::Fixture fixture;
    fixture.locale = "zh_CN";
    menu::MenuController controller(fixture.deps());

    MenuEntry balance;
    balance.id = "balance";
    balance.label = fixture.messages.translate("menu.entry.balance", {}, "en_US");
    balance.permission = "";
    balance.open = [](const MenuContext &) {};
    fixture.entries.add(balance);
    MENU_CHECK_EQ(balance.label, std::string("Balance"));

    open_hub(fixture, controller);
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(menutest::button_text(*form, "open:balance"), std::string("余额"));
}

MENU_TEST_CASE(controller_hidden_module_entry_does_not_fall_back)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());

    MenuEntry gated;
    gated.id = "home";
    gated.label = "VIP homes";
    gated.permission = "test.vip";
    gated.open = [](const MenuContext &) {};
    fixture.entries.add(gated);
    fixture.permissions.denied.insert("test.vip");

    open_hub(fixture, controller);
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    // The module owns the "home" id; a denied module entry must not be replaced
    // with the generic fallback page.
    MENU_CHECK(!menutest::has_button(*form, "open:home"));

    fixture.permissions.denied.erase("test.vip");
    open_hub(fixture, controller);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(menutest::has_button(*form, "open:home"));
    MENU_CHECK_EQ(menutest::button_text(*form, "open:home"), std::string("VIP homes"));

    // A stale form may still carry the entry; losing the permission must not
    // fall back to the generic home page.
    fixture.permissions.denied.insert("test.vip");
    fixture.forms.submit_action(fixture.player_uuid, "open:home");
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));
    MENU_CHECK(!menutest::has_button(*form, "hint:home:home"));
}

MENU_TEST_CASE(controller_entry_visibility_predicate_is_honored)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());

    MenuEntry hidden;
    hidden.id = "predicate";
    hidden.label = "Hidden";
    hidden.permission = "";
    hidden.open = [](const MenuContext &) {};
    hidden.visible = [](const MenuContext &) { return false; };
    fixture.entries.add(hidden);
    open_hub(fixture, controller);
    MENU_CHECK(!menutest::has_button(*fixture.forms.current_model(fixture.player_uuid), "open:predicate"));

    MenuEntry shown = hidden;
    shown.visible = [](const MenuContext &) { return true; };
    fixture.entries.add(shown);
    open_hub(fixture, controller);
    MENU_CHECK(menutest::has_button(*fixture.forms.current_model(fixture.player_uuid), "open:predicate"));
}

MENU_TEST_CASE(controller_module_entry_gets_a_hub_back_button)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());

    MenuEntry entry;
    entry.id = "custom";
    entry.label = "Custom";
    entry.permission = "";
    entry.open = [](const MenuContext &context) {
        FormModel page;
        page.kind = FormKind::action;
        page.title = "Custom page";
        page.controls.emplace_back(FormButton{"Do", "", "do", true});
        context.forms.open(context.player.uuid, page, [](const FormResponse &) {});
    };
    fixture.entries.add(entry);

    open_hub(fixture, controller);
    fixture.forms.submit_action(fixture.player_uuid, "open:custom");
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Custom page"));
    MENU_CHECK(menutest::has_button(*form, "do"));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));
    MENU_CHECK_EQ(menutest::button_text(*form, menu::kActionReturnHub), std::string("Main menu"));

    fixture.forms.submit_action(fixture.player_uuid, menu::kActionReturnHub);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));
    MENU_CHECK(menutest::has_button(*form, "open:custom"));
}

MENU_TEST_CASE(controller_hub_paginates_and_clamps)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());
    for (int i = 0; i < 12; ++i) {
        MenuEntry entry;
        entry.id = "extra" + std::to_string(i);
        entry.label = "Extra " + std::to_string(i);
        entry.order = 200 + i;
        entry.permission = "";
        entry.open = [](const MenuContext &) {};
        fixture.entries.add(entry);
    }

    open_hub(fixture, controller);
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(menutest::button_count(*form), 9);  // 7 items + next + close
    MENU_CHECK(!menutest::has_button(*form, kActionPrev));
    MENU_CHECK(menutest::has_button(*form, kActionNext));

    fixture.forms.submit_action(fixture.player_uuid, kActionNext);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->content, std::string("Page 2/3"));
    MENU_CHECK_EQ(menutest::button_count(*form), 10);  // 7 items + prev + next + close
    MENU_CHECK(menutest::has_button(*form, kActionPrev));
    MENU_CHECK(menutest::has_button(*form, kActionNext));

    fixture.forms.submit_action(fixture.player_uuid, kActionNext);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->content, std::string("Page 3/3"));
    MENU_CHECK_EQ(menutest::button_count(*form), 6);  // 4 items + prev + close
    MENU_CHECK(menutest::has_button(*form, kActionPrev));
    MENU_CHECK(!menutest::has_button(*form, kActionNext));

    fixture.forms.submit_action(fixture.player_uuid, kActionPrev);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->content, std::string("Page 2/3"));

    controller.open_page(fixture.player, 99);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->content, std::string("Page 3/3"));
}

MENU_TEST_CASE(controller_native_warp_page_returns_to_the_hub)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());
    open_hub(fixture, controller);

    fixture.forms.submit_action(fixture.player_uuid, "open:warp");
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Warps"));
    MENU_CHECK_EQ(label_text(*form), std::string("No warps are available to you."));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));
    MENU_CHECK(menutest::has_button(*form, kActionClose));

    fixture.forms.submit_action(fixture.player_uuid, menu::kActionReturnHub);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));
    MENU_CHECK(menutest::has_button(*form, "open:warp"));
}

MENU_TEST_CASE(controller_balance_page_reads_the_account_repository)
{
    menutest::Fixture fixture;
    fixture.accounts.balance = 12'345;  // 123.45
    menu::MenuController controller(fixture.deps());
    open_hub(fixture, controller);

    fixture.forms.submit_action(fixture.player_uuid, "open:balance");
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Balance"));
    MENU_CHECK_EQ(label_text(*form), std::string("Balance: 123.45 Coins"));
    MENU_CHECK(menutest::has_button(*form, "hint:balance:balance"));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));
}

MENU_TEST_CASE(controller_suicide_cancel_confirm_and_expiry)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());
    open_hub(fixture, controller);

    fixture.forms.submit_action(fixture.player_uuid, "open:suicide");
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->kind, FormKind::message);

    fixture.forms.submit_message(fixture.player_uuid, 1);  // cancel
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));

    fixture.forms.submit_action(fixture.player_uuid, "open:suicide");
    fixture.forms.submit_message(fixture.player_uuid, 0);  // confirm
    MENU_CHECK_EQ(fixture.world.kill_calls, 1);
    MENU_REQUIRE(fixture.world.killed.size() == 1);
    MENU_CHECK_EQ(fixture.world.killed[0], fixture.player_uuid);
    MENU_CHECK(!fixture.forms.has_active(fixture.player_uuid));

    controller.open_main(fixture.player);
    fixture.forms.submit_action(fixture.player_uuid, "open:suicide");
    fixture.clock.advance(static_cast<std::int64_t>(kSuicideConfirmSeconds) * 1000 + 1);
    fixture.forms.submit_message(fixture.player_uuid, 0);
    MENU_CHECK_EQ(fixture.world.kill_calls, 1);  // expired window: no kill
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));

    fixture.forms.submit_action(fixture.player_uuid, "open:suicide");
    fixture.permissions.denied.insert("xxhh_edi.command.suicide");
    fixture.forms.submit_message(fixture.player_uuid, 0);
    MENU_CHECK_EQ(fixture.world.kill_calls, 1);  // permission revoked mid-flight
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));
}

MENU_TEST_CASE(controller_close_leaves_no_open_form)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());
    open_hub(fixture, controller);
    fixture.forms.submit_action(fixture.player_uuid, kActionClose);
    MENU_CHECK(!fixture.forms.has_active(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{1});
}

MENU_TEST_CASE(controller_labels_follow_the_player_locale)
{
    menutest::Fixture fixture;
    fixture.locale = "zh_CN";
    auto state = std::make_shared<FakeTeleportState>();
    fixture.entries.add(make_fake_teleport_entry(state, fixture.world));
    menu::MenuController controller(fixture.deps());
    open_hub(fixture, controller);

    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh 菜单"));
    MENU_CHECK_EQ(menutest::button_text(*form, "open:teleport"), std::string("传送"));
    MENU_CHECK_EQ(menutest::button_text(*form, "open:home"), std::string("家"));
    MENU_CHECK_EQ(menutest::button_text(*form, "open:warp"), std::string("传送点"));
    MENU_CHECK_EQ(menutest::button_text(*form, "close"), std::string("关闭"));
}

MENU_TEST_CASE(module_clock_opens_the_menu_without_touching_inventory)
{
    menutest::ModuleFixture fixture;
    MENU_REQUIRE(fixture.module.initialize(fixture.context).ok());
    MENU_CHECK(fixture.registry.is_bound("menu"));
    MENU_CHECK(fixture.events.subscriber_count() >= 3);

    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{1});
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));
    MENU_CHECK_EQ(fixture.world.remove_calls, 0);
    MENU_CHECK_EQ(fixture.world.give_calls, 0);
    MENU_CHECK_EQ(fixture.world.count_calls, 0);
    MENU_CHECK_EQ(fixture.world.can_add_calls, 0);

    fixture.clock.advance(600);
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid, InteractAction::right_click_block));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{2});
    MENU_CHECK_EQ(fixture.world.remove_calls, 0);
}

MENU_TEST_CASE(module_clock_debounces_and_requires_permission)
{
    menutest::ModuleFixture fixture;
    MENU_REQUIRE(fixture.module.initialize(fixture.context).ok());

    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{1});
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{1});

    fixture.clock.advance(499);
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{1});
    fixture.clock.advance(1);
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{2});

    fixture.clock.advance(600);
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid, InteractAction::right_click_air,
                                                 "minecraft:stick"));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{2});
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid, InteractAction::left_click_air));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{2});
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid, InteractAction::right_click_air,
                                                 "minecraft:clock", false));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{2});

    fixture.permissions.denied.insert("xxhh_edi.menu.clock");
    fixture.clock.advance(600);
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{2});
    fixture.permissions.denied.erase("xxhh_edi.menu.clock");
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{3});
}

MENU_TEST_CASE(module_menu_command_binds_and_rejects_console)
{
    menutest::ModuleFixture fixture;
    MENU_REQUIRE(fixture.module.initialize(fixture.context).ok());

    menutest::FakeSender sender;
    sender.uuid_ = fixture.player_uuid;
    sender.name_ = "Steve";
    sender.nodes.insert("xxhh_edi.command.menu");
    const std::size_t before = fixture.forms.history.size();
    const bool handled =
        fixture.registry.dispatch("menu", sender, {}, fixture.permissions, fixture.cooldowns, fixture.messages);
    MENU_CHECK(handled);
    MENU_CHECK_EQ(fixture.forms.history.size(), before + 1);
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));

    menutest::FakeSender console(SenderKind::console);
    const bool console_handled =
        fixture.registry.dispatch("menu", console, {}, fixture.permissions, fixture.cooldowns, fixture.messages);
    MENU_CHECK(!console_handled);
    MENU_REQUIRE(!console.output.empty());
    MENU_CHECK(console.output.back().first);
    MENU_CHECK_EQ(fixture.forms.history.size(), before + 1);
}

MENU_TEST_CASE(module_shutdown_unsubscribes_and_stops_serving)
{
    menutest::ModuleFixture fixture;
    MENU_REQUIRE(fixture.module.initialize(fixture.context).ok());
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{1});

    fixture.module.shutdown();
    MENU_CHECK_EQ(fixture.events.subscriber_count(), std::size_t{0});
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{1});
    fixture.module.open_main(PlayerRef{fixture.player_uuid, "Steve"});
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{1});
}

MENU_TEST_CASE(module_disabled_configuration_registers_nothing)
{
    menutest::ModuleFixture fixture;
    fixture.config.menu.enabled = false;
    MENU_REQUIRE(fixture.module.initialize(fixture.context).ok());
    MENU_CHECK(!fixture.registry.is_bound("menu"));
    MENU_CHECK_EQ(fixture.events.subscriber_count(), std::size_t{0});
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{0});

    menutest::ModuleFixture modules_off;
    modules_off.config.modules.menu = false;
    MENU_REQUIRE(modules_off.module.initialize(modules_off.context).ok());
    MENU_CHECK(!modules_off.registry.is_bound("menu"));
    MENU_CHECK_EQ(modules_off.events.subscriber_count(), std::size_t{0});
}

MENU_TEST_CASE(module_ignores_clock_input_off_the_primary_thread)
{
    menutest::ModuleFixture fixture;
    MENU_REQUIRE(fixture.module.initialize(fixture.context).ok());
    fixture.tasks.primary_thread = false;
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{0});

    fixture.tasks.primary_thread = true;
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    MENU_CHECK_EQ(fixture.forms.history.size(), std::size_t{1});
}

MENU_TEST_CASE(controller_balance_and_shop_keep_module_pages_with_hub_back)
{
    menutest::Fixture fixture;
    menu::MenuController controller(fixture.deps());

    MenuEntry balance;
    balance.id = "balance";
    balance.label = "Balance";
    balance.permission = "";
    balance.open = [](const MenuContext &context) {
        FormModel page;
        page.kind = FormKind::action;
        page.title = "Economy balance page";
        page.controls.emplace_back(FormButton{"Close", "", std::string(kActionClose), true});
        context.forms.open(context.player.uuid, page, [](const FormResponse &) {});
    };
    fixture.entries.add(balance);

    MenuEntry shop;
    shop.id = "shop";
    shop.label = "Shop";
    shop.permission = "";
    shop.open = [](const MenuContext &context) {
        FormModel page;
        page.kind = FormKind::action;
        page.title = "Shop catalog page";
        page.controls.emplace_back(FormButton{"Next", "", std::string(kActionNext), true});
        page.controls.emplace_back(FormButton{"Close", "", std::string(kActionClose), true});
        context.forms.open(context.player.uuid, page, [](const FormResponse &) {});
    };
    fixture.entries.add(shop);

    open_hub(fixture, controller);
    fixture.forms.submit_action(fixture.player_uuid, "open:balance");
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Economy balance page"));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));

    controller.open_main(fixture.player);
    fixture.forms.submit_action(fixture.player_uuid, "open:shop");
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Shop catalog page"));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));

    fixture.forms.submit_action(fixture.player_uuid, menu::kActionReturnHub);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));
}

MENU_TEST_CASE(controller_hub_can_enter_all_six_sections)
{
    menutest::Fixture fixture;
    auto state = std::make_shared<FakeTeleportState>();
    fixture.entries.add(make_fake_teleport_entry(state, fixture.world));
    for (int i = 1; i <= 3; ++i) {
        fixture.homes.records.push_back(make_home(fixture.player_uuid, i));
        fixture.warps.records.push_back(make_warp(i));
    }
    fixture.config.homes.warmup_seconds = 0;
    fixture.config.warps.warmup_seconds = 0;
    menu::MenuController controller(fixture.deps());

    open_hub(fixture, controller);
    const FormModel *hub = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(hub != nullptr);
    const std::vector<std::string> expected{"open:teleport", "open:home",     "open:warp",
                                            "open:shop",     "open:balance",  "open:suicide",
                                            "close"};
    const std::vector<std::string> actions = button_actions(*hub);
    MENU_REQUIRE(actions.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        MENU_CHECK_EQ(actions[i], expected[i]);
    }

    const std::vector<std::string> titles{"Teleport", "Your homes", "Warps", "Shop", "Balance",
                                          "Are you sure you want to die? This cannot be undone."};
    const std::vector<std::string> ids{"teleport", "home", "warp", "shop", "balance", "suicide"};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        controller.open_main(fixture.player);
        fixture.forms.submit_action(fixture.player_uuid, "open:" + ids[i]);
        const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
        MENU_REQUIRE(form != nullptr);
        MENU_CHECK_EQ(form->title, titles[i]);
        MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub) ||
                   form->kind == FormKind::message);
        MENU_CHECK(menutest::has_button(*form, kActionClose) || form->kind == FormKind::message);
    }
}

MENU_TEST_CASE(controller_teleport_page_paginates_and_returns_to_hub)
{
    menutest::Fixture fixture;
    fixture.world.players = make_players(10);
    auto state = std::make_shared<FakeTeleportState>();
    fixture.entries.add(make_fake_teleport_entry(state, fixture.world));
    menu::MenuController controller(fixture.deps());

    open_hub(fixture, controller);
    fixture.forms.submit_action(fixture.player_uuid, "open:teleport");
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Teleport"));
    MENU_CHECK(menutest::has_button(*form, "tpaccept:Alice"));
    MENU_CHECK(menutest::has_button(*form, "tpdeny:Alice"));
    MENU_CHECK(menutest::has_button(*form, "tpa:player01"));
    MENU_CHECK(menutest::has_button(*form, "tpa:player07"));
    MENU_CHECK(menutest::has_button(*form, kActionNext));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));
    MENU_CHECK(menutest::has_button(*form, kActionClose));

    fixture.forms.submit_action(fixture.player_uuid, kActionNext);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->content, std::string("Page 2/2"));
    MENU_CHECK(menutest::has_button(*form, "tpa:player08"));
    MENU_CHECK(menutest::has_button(*form, "tpa:player10"));
    MENU_CHECK(menutest::has_button(*form, kActionPrev));
    MENU_CHECK(!menutest::has_button(*form, kActionNext));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));

    fixture.forms.submit_action(fixture.player_uuid, menu::kActionReturnHub);
    form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("xxhh menu"));
}

MENU_TEST_CASE(controller_teleport_pending_expiry_recomputes_on_open_and_turn)
{
    menutest::Fixture fixture;
    fixture.world.players = make_players(10);
    auto state = std::make_shared<FakeTeleportState>();
    fixture.entries.add(make_fake_teleport_entry(state, fixture.world));
    menu::MenuController controller(fixture.deps());

    open_hub(fixture, controller);
    fixture.forms.submit_action(fixture.player_uuid, "open:teleport");
    FormModel *form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(menutest::has_button(*form, "tpaccept:Alice"));
    MENU_CHECK(fixture.tasks.pending() >= 1);  // live refresh armed

    // The request expires while the player is on page 1: the armed refresh must
    // re-capture the pending block and stop once it is empty.
    state->pending = false;
    fixture.tasks.run_ready();
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(!menutest::has_button(*form, "tpaccept:Alice"));
    MENU_CHECK(!menutest::has_button(*form, "tpdeny:Alice"));
    MENU_CHECK_EQ(label_text(*form), std::string("There is no pending teleport request."));
    MENU_CHECK_EQ(fixture.tasks.pending(), std::size_t{0});

    // Turning pages also recomputes the block (no cached names).
    state->pending = true;
    fixture.forms.submit_action(fixture.player_uuid, kActionNext);
    fixture.forms.submit_action(fixture.player_uuid, kActionPrev);
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(menutest::has_button(*form, "tpaccept:Alice"));

    state->pending = false;
    fixture.forms.submit_action(fixture.player_uuid, kActionNext);
    fixture.forms.submit_action(fixture.player_uuid, kActionPrev);
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(!menutest::has_button(*form, "tpaccept:Alice"));
    MENU_CHECK_EQ(label_text(*form), std::string("There is no pending teleport request."));
    MENU_CHECK_EQ(fixture.tasks.pending(), std::size_t{0});

    // Leaving the page cancels the live refresh.
    state->pending = true;
    fixture.forms.submit_action(fixture.player_uuid, kActionNext);
    fixture.forms.submit_action(fixture.player_uuid, kActionPrev);
    MENU_CHECK(fixture.tasks.pending() >= 1);
    controller.open_main(fixture.player);
    MENU_CHECK_EQ(fixture.tasks.pending(), std::size_t{0});
}

MENU_TEST_CASE(controller_teleport_permissions_filter_and_recheck)
{
    menutest::Fixture fixture;
    fixture.world.players = make_players(3);
    auto state = std::make_shared<FakeTeleportState>();
    fixture.entries.add(make_fake_teleport_entry(state, fixture.world));
    menu::MenuController controller(fixture.deps());
    fixture.permissions.denied.insert("xxhh_edi.command.tpaccept");

    open_hub(fixture, controller);
    fixture.forms.submit_action(fixture.player_uuid, "open:teleport");
    FormModel *form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(!menutest::has_button(*form, "tpaccept:Alice"));
    MENU_CHECK(menutest::has_button(*form, "tpdeny:Alice"));

    // Permission lost after the form was rendered: the action callback must
    // refuse it and re-render without the unauthorized control.
    fixture.permissions.denied.insert("xxhh_edi.command.tpdeny");
    fixture.forms.submit_action(fixture.player_uuid, "tpdeny:Alice");
    MENU_CHECK_EQ(state->forwarded, 0);
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(!menutest::has_button(*form, "tpdeny:Alice"));
    MENU_CHECK(!menutest::has_button(*form, "tpaccept:Alice"));

    fixture.permissions.denied.insert("xxhh_edi.command.tpa");
    controller.open_main(fixture.player);
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(!menutest::has_button(*form, "open:teleport"));
}

MENU_TEST_CASE(controller_home_page_lists_sets_deletes_and_paginates)
{
    menutest::Fixture fixture;
    fixture.config.homes.max_homes = 99;
    fixture.config.homes.warmup_seconds = 0;
    for (int i = 1; i <= 10; ++i) {
        fixture.homes.records.push_back(make_home(fixture.player_uuid, i));
    }
    menu::MenuController controller(fixture.deps());

    open_hub(fixture, controller);
    fixture.forms.submit_action(fixture.player_uuid, "open:home");
    FormModel *form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Your homes"));
    MENU_CHECK(menutest::has_button(*form, "home:home1"));
    MENU_CHECK(menutest::has_button(*form, "delhome:home1"));
    MENU_CHECK(menutest::has_button(*form, "sethome"));
    MENU_CHECK(menutest::has_button(*form, kActionNext));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));

    fixture.forms.submit_action(fixture.player_uuid, kActionNext);
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->content, std::string("Page 2/2"));
    MENU_CHECK(menutest::has_button(*form, "home:home10"));
    MENU_CHECK(menutest::has_button(*form, kActionPrev));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));

    // Set home through the menu-owned ModalForm.
    fixture.forms.submit_action(fixture.player_uuid, menu::kActionReturnHub);
    fixture.forms.submit_action(fixture.player_uuid, "open:home");
    fixture.forms.submit_action(fixture.player_uuid, "sethome");
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->kind, FormKind::modal);
    MENU_CHECK_EQ(form->title, std::string("Set a home"));
    fixture.forms.submit_modal(fixture.player_uuid, {"base"});
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Your homes"));
    MENU_CHECK(fixture.homes.get(fixture.player_uuid, "base").ok());

    // Cancelling the modal returns to the home page.
    fixture.forms.submit_action(fixture.player_uuid, "sethome");
    fixture.forms.submit_close(fixture.player_uuid);
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Your homes"));

    // Delete with cancel and confirm.
    fixture.forms.submit_action(fixture.player_uuid, "delhome:home1");
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->kind, FormKind::message);
    fixture.forms.submit_message(fixture.player_uuid, 1);
    MENU_CHECK(fixture.homes.get(fixture.player_uuid, "home1").ok());

    fixture.forms.submit_action(fixture.player_uuid, "delhome:home1");
    fixture.forms.submit_message(fixture.player_uuid, 0);
    MENU_CHECK(!fixture.homes.get(fixture.player_uuid, "home1").ok());
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Your homes"));

    // Clicking a home teleports without any command.
    const int before = fixture.world.teleport_calls;
    fixture.forms.submit_action(fixture.player_uuid, "home:home2");
    MENU_CHECK_EQ(fixture.world.teleport_calls, before + 1);
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Your homes"));
}

MENU_TEST_CASE(controller_home_actions_recheck_permissions)
{
    menutest::Fixture fixture;
    fixture.config.homes.max_homes = 99;
    fixture.config.homes.warmup_seconds = 0;
    fixture.homes.records.push_back(make_home(fixture.player_uuid, 1));
    menu::MenuController controller(fixture.deps());

    open_hub(fixture, controller);
    fixture.forms.submit_action(fixture.player_uuid, "open:home");
    fixture.permissions.denied.insert("xxhh_edi.command.delhome");
    fixture.forms.submit_action(fixture.player_uuid, "delhome:home1");
    // Denied before the confirmation opened: the record must stay.
    MENU_CHECK(fixture.homes.get(fixture.player_uuid, "home1").ok());

    fixture.permissions.denied.erase("xxhh_edi.command.delhome");
    fixture.permissions.denied.insert("xxhh_edi.command.home");
    const int before = fixture.world.teleport_calls;
    fixture.forms.submit_action(fixture.player_uuid, "home:home1");
    MENU_CHECK_EQ(fixture.world.teleport_calls, before);

    fixture.permissions.denied.erase("xxhh_edi.command.home");
    fixture.permissions.denied.insert("xxhh_edi.command.sethome");
    controller.open_main(fixture.player);
    fixture.forms.submit_action(fixture.player_uuid, "open:home");
    const FormModel *form = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK(!menutest::has_button(*form, "sethome"));
}

MENU_TEST_CASE(controller_warp_page_filters_teleports_and_paginates)
{
    menutest::Fixture fixture;
    fixture.config.warps.warmup_seconds = 0;
    for (int i = 1; i <= 10; ++i) {
        fixture.warps.records.push_back(make_warp(i));
    }
    fixture.permissions.denied = {"xxhh_edi.command.warp", "xxhh_edi.warp.warp1"};
    menu::MenuController controller(fixture.deps());

    open_hub(fixture, controller);
    fixture.forms.submit_action(fixture.player_uuid, "open:warp");
    FormModel *form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->title, std::string("Warps"));
    MENU_CHECK(!menutest::has_button(*form, "warp:warp1"));
    MENU_CHECK(menutest::has_button(*form, "warp:warp2"));
    MENU_CHECK(menutest::has_button(*form, kActionNext));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));

    fixture.forms.submit_action(fixture.player_uuid, kActionNext);
    form = const_cast<FormModel *>(fixture.forms.current_model(fixture.player_uuid));
    MENU_REQUIRE(form != nullptr);
    MENU_CHECK_EQ(form->content, std::string("Page 2/2"));
    MENU_CHECK(menutest::has_button(*form, "warp:warp10"));
    MENU_CHECK(menutest::has_button(*form, kActionPrev));
    MENU_CHECK(menutest::has_button(*form, menu::kActionReturnHub));

    const int before = fixture.world.teleport_calls;
    fixture.forms.submit_action(fixture.player_uuid, kActionPrev);
    fixture.forms.submit_action(fixture.player_uuid, "warp:warp2");
    MENU_CHECK_EQ(fixture.world.teleport_calls, before + 1);

    // Permission revoked after rendering: the stale action must be refused.
    fixture.forms.submit_action(fixture.player_uuid, menu::kActionReturnHub);
    fixture.forms.submit_action(fixture.player_uuid, "open:warp");
    fixture.permissions.denied.insert("xxhh_edi.warp.warp2");
    const int after = fixture.world.teleport_calls;
    fixture.forms.submit_action(fixture.player_uuid, "warp:warp2");
    MENU_CHECK_EQ(fixture.world.teleport_calls, after);
}

MENU_TEST_CASE(module_clock_and_menu_command_open_the_same_hub)
{
    menutest::ModuleFixture fixture;
    MENU_REQUIRE(fixture.module.initialize(fixture.context).ok());

    menutest::FakeSender sender;
    sender.uuid_ = fixture.player_uuid;
    sender.name_ = "Steve";
    sender.nodes.insert("xxhh_edi.command.menu");
    const bool handled =
        fixture.registry.dispatch("menu", sender, {}, fixture.permissions, fixture.cooldowns, fixture.messages);
    MENU_CHECK(handled);
    const FormModel *from_command = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(from_command != nullptr);
    const std::string command_title = from_command->title;
    const std::vector<std::string> command_actions = button_actions(*from_command);

    fixture.forms.forget(fixture.player_uuid);
    fixture.events.dispatch_interact(clock_event(fixture.player_uuid));
    const FormModel *from_clock = fixture.forms.current_model(fixture.player_uuid);
    MENU_REQUIRE(from_clock != nullptr);
    MENU_CHECK_EQ(from_clock->title, command_title);
    const std::vector<std::string> clock_actions = button_actions(*from_clock);
    MENU_REQUIRE(clock_actions.size() == command_actions.size());
    for (std::size_t i = 0; i < command_actions.size(); ++i) {
        MENU_CHECK_EQ(clock_actions[i], command_actions[i]);
    }
}