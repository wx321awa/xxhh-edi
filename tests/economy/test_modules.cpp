// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// End-to-end module tests: instantiate the registered economy/shop modules with
// the real command registry, event hub and menu registry, then drive the
// commands and menu entries exactly like the plugin does.

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "test_fakes.h"

#include "edi/core/internal/module_catalog.h"
#include "edi/core/module.h"

using namespace edi;
using namespace editest;

namespace {

void add_apple(TestEnv &env)
{
    ShopItemConfig item;
    item.id = "apple";
    item.item_type = "minecraft:apple";
    item.display_name = "Apple";
    item.amount = 1;
    item.buy_price = Money{200};
    item.sell_price = Money{100};
    item.max_stock = 10;
    item.enabled = true;
    env.config.shop.items.push_back(std::move(item));
}

[[nodiscard]] bool output_contains(const FakeSender &sender, std::string_view needle)
{
    for (const auto &line : sender.output) {
        if (line.second.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

/// Initialize every registered module against the shared services; returns the
/// modules so the caller can shut them down before the database is destroyed.
std::vector<std::unique_ptr<IModule>> start_modules(TestEnv &env, ModuleContext &context)
{
    std::vector<std::unique_ptr<IModule>> modules = instantiate_modules(env.config);
    for (std::unique_ptr<IModule> &module : modules) {
        const Status status = module->initialize(context);
        if (!status) {
            throw std::runtime_error("module failed to initialize: " + status.message);
        }
    }
    return modules;
}

void stop_modules(std::vector<std::unique_ptr<IModule>> &modules)
{
    for (auto it = modules.rbegin(); it != modules.rend(); ++it) {
        (*it)->shutdown();
    }
    modules.clear();
}

}  // namespace

TEST_CASE(module_registers_commands_and_menu_entries)
{
    TestEnv env;
    add_apple(env);
    env.permissions.allow_all = true;
    ModuleContext context{env.config, env.log,  env.clock,  env.db,           env.homes,
                          env.warps,  env.accounts, env.transactions, env.deaths, env.player_state,
                          env.shop_repo, env.audit, env.commands,     env.events,       env.forms,
                          env.messages, env.cooldowns, env.scheduler, env.world,        env.permissions,
                          env.menu};
    std::vector<std::unique_ptr<IModule>> modules = start_modules(env, context);
    REQUIRE(modules.size() == 2);
    CHECK_EQ(modules[0]->id(), ModuleId::economy);
    CHECK_EQ(modules[1]->id(), ModuleId::shop);

    CHECK(env.commands.is_bound("balance"));
    CHECK(env.commands.is_bound("pay"));
    CHECK(env.commands.is_bound("baltop"));
    CHECK(env.commands.is_bound("eco"));
    CHECK(env.commands.is_bound("shop"));

    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    MenuContext menu_context{alice, env.messages, env.forms, env.permissions};
    std::vector<MenuEntry> entries = env.menu.visible_entries(menu_context);
    REQUIRE(entries.size() == 2);
    CHECK_EQ(entries[0].id, std::string(kMenuEntryBalance));
    CHECK_EQ(entries[1].id, std::string(kMenuEntryShop));

    entries[0].open(menu_context);  // the balance page
    REQUIRE(env.forms.open_count() == 1);
    CHECK(env.forms.has_button("close"));
    env.forms.submit_closed();

    entries[1].open(menu_context);  // the shop catalog
    REQUIRE(env.forms.open_count() == 1);
    CHECK(env.forms.has_button("shop:item:apple"));
    env.forms.submit_closed();

    stop_modules(modules);
}

TEST_CASE(module_commands_drive_economy_and_shop)
{
    TestEnv env;
    add_apple(env);
    env.config.economy.starting_balance = Money{10'000};
    env.permissions.allow_all = true;
    ModuleContext context{env.config, env.log,  env.clock,  env.db,           env.homes,
                          env.warps,  env.accounts, env.transactions, env.deaths, env.player_state,
                          env.shop_repo, env.audit, env.commands,     env.events,       env.forms,
                          env.messages, env.cooldowns, env.scheduler, env.world,        env.permissions,
                          env.menu};
    std::vector<std::unique_ptr<IModule>> modules = start_modules(env, context);

    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    const PlayerRef bob = make_player(kUuidBob, "Bob");
    env.world.add_online(alice);
    env.world.add_online(bob);
    env.events.dispatch_join(JoinEvent{alice, 1000});
    env.events.dispatch_join(JoinEvent{bob, 1000});
    CHECK_EQ(env.accounts.get(alice.uuid).value.balance, Money{10'000});
    CHECK_EQ(env.accounts.get(bob.uuid).value.balance, Money{10'000});

    {
        FakeSender sender(SenderKind::player);
        sender.uuid_ = kUuidAlice;
        sender.name_ = "Alice";
        sender.allowed_ = true;
        CHECK(env.commands.dispatch("balance", sender, {}, env.permissions, env.cooldowns, env.messages));
        CHECK(env.messages.saw(alice.uuid, "Balance: 100.00 Coins"));
    }
    {
        FakeSender sender(SenderKind::player);
        sender.uuid_ = kUuidAlice;
        sender.name_ = "Alice";
        sender.allowed_ = true;
        CHECK(env.commands.dispatch("pay", sender, {"Bob", "25.50"}, env.permissions, env.cooldowns,
                                    env.messages));
        CHECK_EQ(env.accounts.get(alice.uuid).value.balance, Money{7'450});
        CHECK_EQ(env.accounts.get(bob.uuid).value.balance, Money{12'550});
        CHECK(env.messages.saw(alice.uuid, "You paid 25.50 Coins to Bob."));
        CHECK(env.messages.saw(bob.uuid, "You received 25.50 Coins from Alice."));
    }
    {
        FakeSender console(SenderKind::console);
        console.name_ = "CONSOLE";
        console.allowed_ = true;
        CHECK(env.commands.dispatch("eco", console, {"give", "Alice", "10.00"}, env.permissions,
                                    env.cooldowns, env.messages));
        CHECK_EQ(env.accounts.get(alice.uuid).value.balance, Money{8'450});
        CHECK(!env.audit.list(10).value.empty());
    }
    {
        FakeSender console(SenderKind::console);
        console.name_ = "CONSOLE";
        console.allowed_ = true;
        CHECK(env.commands.dispatch("baltop", console, {}, env.permissions, env.cooldowns, env.messages));
        CHECK(output_contains(console, "Top balances:"));
        CHECK(output_contains(console, "Alice"));
        CHECK(output_contains(console, "84.50 Coins"));
    }
    {
        FakeSender sender(SenderKind::player);
        sender.uuid_ = kUuidAlice;
        sender.name_ = "Alice";
        sender.allowed_ = true;
        CHECK(env.commands.dispatch("shop", sender, {}, env.permissions, env.cooldowns, env.messages));
        CHECK_EQ(env.forms.open_count(), std::size_t{1});
        CHECK(env.forms.has_button("shop:item:apple"));
        // Click through to the item detail and cancel the shop.
        CHECK(env.forms.submit_action("shop:item:apple"));
        CHECK(env.forms.has_button("buy:apple:1"));
        CHECK(env.forms.submit_closed());
    }

    stop_modules(modules);
}