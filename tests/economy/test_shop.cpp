// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Shop correctness: TOML price table, SQLite stock and ledgers, buy/sell in one
// transaction, refunds on failed delivery, form GUI flow, confirmation TTL,
// anti-replay guard and periodic restock.

#include <string>
#include <utility>
#include <vector>

#include "test_fakes.h"

using namespace edi;
using namespace editest;

namespace {

void add_item(TestEnv &env, std::string id, std::string display_name, int amount, Money buy_price, Money sell_price,
              int max_stock)
{
    ShopItemConfig item;
    item.id = std::move(id);
    item.item_type = "minecraft:" + item.id;
    item.display_name = std::move(display_name);
    item.amount = amount;
    item.data = 0;
    item.buy_price = buy_price;
    item.sell_price = sell_price;
    item.max_stock = max_stock;
    item.restock_amount = 0;
    item.restock_interval_seconds = 0;
    item.enabled = true;
    env.config.shop.items.push_back(std::move(item));
}

[[nodiscard]] int stock_of(TestEnv &env, std::string_view id)
{
    Outcome<int> stock = env.shop.stock_of(id);
    return stock ? stock.value : -999;
}

}  // namespace

TEST_CASE(shop_buy_deducts_money_and_stock)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));

    REQUIRE(env.shop.purchase(alice, "apple", 3).ok());

    Outcome<Money> balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{9'400});
    CHECK_EQ(stock_of(env, "apple"), 7);
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 3);
    CHECK(env.messages.saw(alice.uuid, "Bought Apple x3 for 6.00 Coins."));

    Outcome<std::vector<TransactionRecord>> money = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(money.ok());
    REQUIRE(money.value.size() == 1);
    CHECK_EQ(money.value[0].delta, Money{-600});
    CHECK_EQ(money.value[0].balance_after, Money{9'400});
    CHECK_EQ(money.value[0].reason, std::string("shop.buy"));

    Outcome<std::vector<ShopLedgerRecord>> ledger = env.shop_repo.list_ledger(alice.uuid, 10);
    REQUIRE(ledger.ok());
    REQUIRE(ledger.value.size() == 1);
    CHECK(ledger.value[0].is_buy);
    CHECK_EQ(ledger.value[0].quantity, 3);
    CHECK_EQ(ledger.value[0].unit_price, Money{200});
    CHECK_EQ(ledger.value[0].total, Money{600});
    CHECK_EQ(ledger.value[0].stock_after, 7);
    CHECK_EQ(ledger.value[0].balance_after, Money{9'400});
}

TEST_CASE(shop_buy_insufficient_funds_leaves_everything_untouched)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{100}));

    CHECK_EQ(env.shop.purchase(alice, "apple", 1).code, StatusCode::insufficient_funds);

    Outcome<Money> balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{100});
    CHECK_EQ(stock_of(env, "apple"), 10);
    CHECK(!env.shop_repo.get_stock("apple").value.has_value());  // row insert rolled back
    CHECK_EQ(env.transactions.list(alice.uuid, 10, 0).value.size(), std::size_t{0});
    CHECK_EQ(env.shop_repo.list_ledger(alice.uuid, 10).value.size(), std::size_t{0});
}

TEST_CASE(shop_buy_respects_stock_and_quantity_limits)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 2);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));

    CHECK_EQ(env.shop.purchase(alice, "apple", 3).code, StatusCode::out_of_stock);
    CHECK_EQ(stock_of(env, "apple"), 2);
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{10'000});

    CHECK_EQ(env.shop.purchase(alice, "apple", 0).code, StatusCode::invalid_argument);
    CHECK_EQ(env.shop.purchase(alice, "apple", kShopMaxQuantity + 1).code, StatusCode::invalid_argument);
    CHECK_EQ(env.shop.purchase(alice, "ghost", 1).code, StatusCode::not_found);
}

TEST_CASE(shop_unlimited_stock_has_no_stock_row)
{
    TestEnv env;
    add_item(env, "torch", "Torch", 32, Money{600}, Money{200}, -1);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));

    CHECK_EQ(stock_of(env, "torch"), -1);
    REQUIRE(env.shop.purchase(alice, "torch", 2).ok());
    CHECK_EQ(stock_of(env, "torch"), -1);
    CHECK(!env.shop_repo.get_stock("torch").value.has_value());
    Outcome<std::vector<ShopLedgerRecord>> ledger = env.shop_repo.list_ledger(alice.uuid, 10);
    REQUIRE(ledger.ok());
    REQUIRE(ledger.value.size() == 1);
    CHECK_EQ(ledger.value[0].stock_after, -1);
    CHECK_EQ(ledger.value[0].quantity, 2);
}

TEST_CASE(shop_sell_credits_money_and_restocks)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{0}));
    REQUIRE(env.shop_repo.set_stock("apple", 4).ok());
    env.world.add_items(alice.uuid, "minecraft:apple", 6);

    REQUIRE(env.shop.sell(alice, "apple", 2).ok());

    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{200});
    CHECK_EQ(stock_of(env, "apple"), 6);
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 4);
    CHECK(env.messages.saw(alice.uuid, "Sold Apple x2 for 2.00 Coins."));

    Outcome<std::vector<ShopLedgerRecord>> ledger = env.shop_repo.list_ledger(alice.uuid, 10);
    REQUIRE(ledger.ok());
    REQUIRE(ledger.value.size() == 1);
    CHECK(!ledger.value[0].is_buy);
    CHECK_EQ(ledger.value[0].quantity, 2);
    CHECK_EQ(ledger.value[0].total, Money{200});
    CHECK_EQ(ledger.value[0].stock_after, 6);
}

TEST_CASE(shop_sell_remove_failure_reverses_payment_and_stock)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{0}));
    REQUIRE(env.shop_repo.set_stock("apple", 4).ok());
    env.world.add_items(alice.uuid, "minecraft:apple", 6);

    env.world.fail_remove_item = true;
    const Status sold = env.shop.sell(alice, "apple", 2);
    CHECK(!sold.ok());
    CHECK_EQ(sold.code, StatusCode::internal_error);

    // The payment committed before the removal, so the reverse compensation
    // must put money and stock back; the items never left the inventory.
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{0});
    CHECK_EQ(stock_of(env, "apple"), 4);
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 6);
    CHECK(!env.messages.saw(alice.uuid, "Sold Apple"));

    Outcome<std::vector<ShopLedgerRecord>> ledger = env.shop_repo.list_ledger(alice.uuid, 10);
    REQUIRE(ledger.ok());
    REQUIRE(ledger.value.size() == 2);
    CHECK(ledger.value[0].is_buy);  // newest row: the reversal
    CHECK_EQ(ledger.value[0].quantity, 2);
    CHECK_EQ(ledger.value[0].total, Money{200});
    CHECK_EQ(ledger.value[0].balance_after, Money{0});
    CHECK_EQ(ledger.value[0].stock_after, 4);
    CHECK(!ledger.value[1].is_buy);  // original sell row
    CHECK_EQ(ledger.value[1].total, Money{200});

    // A normal sale after the guard window still works and does not duplicate
    // or lose items (the failed attempt left them in place).
    env.clock.advance(2'001);
    env.world.fail_remove_item = false;
    REQUIRE(env.shop.sell(alice, "apple", 2).ok());
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{200});
    CHECK_EQ(stock_of(env, "apple"), 6);
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 4);
}

TEST_CASE(shop_sell_all_quantity_zero)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{0}));
    env.world.add_items(alice.uuid, "minecraft:apple", 5);

    REQUIRE(env.shop.sell(alice, "apple", 0).ok());
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{500});
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 0);
    CHECK_EQ(stock_of(env, "apple"), 10);  // 0 + 5, capped at max_stock 10

    CHECK_EQ(env.shop.sell(alice, "apple", 0).code, StatusCode::not_found);
}

TEST_CASE(shop_sell_uses_refund_ratio_when_sell_price_zero)
{
    TestEnv env;
    env.config.shop.sell_refund_ratio = 0.5;
    add_item(env, "apple", "Apple", 1, Money{300}, Money{0}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{0}));
    env.world.add_items(alice.uuid, "minecraft:apple", 3);

    Outcome<ShopQuote> quote = env.shop.quote("apple", false, 3);
    REQUIRE(quote.ok());
    CHECK_EQ(quote.value.unit_price, Money{150});
    CHECK_EQ(quote.value.total, Money{450});

    REQUIRE(env.shop.sell(alice, "apple", 0).ok());
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{450});
    Outcome<std::vector<ShopLedgerRecord>> ledger = env.shop_repo.list_ledger(alice.uuid, 10);
    REQUIRE(ledger.ok());
    REQUIRE(ledger.value.size() == 1);
    CHECK_EQ(ledger.value[0].unit_price, Money{150});
    CHECK_EQ(ledger.value[0].total, Money{450});
}

TEST_CASE(shop_quote_matches_actual_charge)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));

    Outcome<ShopQuote> quote = env.shop.quote("apple", true, 3);
    REQUIRE(quote.ok());
    CHECK_EQ(quote.value.total, Money{600});
    REQUIRE(env.shop.purchase(alice, "apple", quote.value.quantity).ok());
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{9'400});

    CHECK_EQ(env.shop.quote("apple", true, 0).status.code, StatusCode::invalid_argument);
    CHECK_EQ(env.shop.quote("ghost", true, 1).status.code, StatusCode::not_found);
}

TEST_CASE(shop_double_submit_within_two_seconds_is_blocked)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));

    REQUIRE(env.shop.purchase(alice, "apple", 1).ok());
    CHECK_EQ(env.shop.purchase(alice, "apple", 1).code, StatusCode::conflict);
    CHECK_EQ(stock_of(env, "apple"), 9);
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{9'800});

    env.clock.advance(2'001);
    REQUIRE(env.shop.purchase(alice, "apple", 1).ok());
    CHECK_EQ(stock_of(env, "apple"), 8);
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{9'600});
}

TEST_CASE(shop_buy_over_threshold_requires_confirmation)
{
    TestEnv env;
    env.config.shop.require_confirm_over = true;
    env.config.shop.confirm_threshold = Money{500};
    add_item(env, "apple", "Apple", 1, Money{600}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));

    env.shop.open_shop(alice);
    REQUIRE(env.forms.has_button("shop:item:apple"));
    REQUIRE(env.forms.submit_action("shop:item:apple"));
    REQUIRE(env.forms.has_button("buy:apple:1"));

    // Clicking buy over the threshold opens MessageForm, no charge yet.
    REQUIRE(env.forms.submit_action("buy:apple:1"));
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{10'000});
    CHECK_EQ(stock_of(env, "apple"), 10);
    CHECK_EQ(env.transactions.list(alice.uuid, 10, 0).value.size(), std::size_t{0});

    // Button 0 = confirm.
    REQUIRE(env.forms.submit_message(0));
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{9'400});
    CHECK_EQ(stock_of(env, "apple"), 9);
    CHECK_EQ(env.transactions.list(alice.uuid, 10, 0).value.size(), std::size_t{1});
    CHECK_EQ(env.audit.list(10).value.size(), std::size_t{1});

    // Cancelling the confirmation must not charge.
    env.clock.advance(2'001);
    REQUIRE(env.shop.purchase(alice, "apple", 1).ok());
    const Money after_direct = env.economy.balance(alice.uuid).value;
    env.clock.advance(2'001);
    env.shop.open_shop(alice);
    REQUIRE(env.forms.submit_action("shop:item:apple"));
    REQUIRE(env.forms.submit_action("buy:apple:1"));
    REQUIRE(env.forms.submit_message(1));  // cancel
    CHECK_EQ(env.economy.balance(alice.uuid).value, after_direct);
    CHECK_EQ(stock_of(env, "apple"), 8);
}

TEST_CASE(shop_buy_refunds_undelivered_items)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));
    env.world.force_leftover = 1;  // simulate a delivery race after the capacity check

    REQUIRE(env.shop.purchase(alice, "apple", 2).ok());

    // Delivered 1, refunded 1: net charge 2.00, stock net -1.
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{9'800});
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 1);
    CHECK_EQ(stock_of(env, "apple"), 9);
    CHECK(env.messages.saw(alice.uuid, "2.00 Coins refunded."));

    Outcome<std::vector<TransactionRecord>> money = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(money.ok());
    REQUIRE(money.value.size() == 2);
    CHECK_EQ(money.value[0].delta, Money{200});   // refund first (newest)
    CHECK_EQ(money.value[1].delta, Money{-400});

    Outcome<std::vector<ShopLedgerRecord>> ledger = env.shop_repo.list_ledger(alice.uuid, 10);
    REQUIRE(ledger.ok());
    REQUIRE(ledger.value.size() == 2);
    CHECK_EQ(ledger.value[0].stock_after, 9);
    CHECK_EQ(ledger.value[1].stock_after, 8);
}

TEST_CASE(shop_buy_refunds_sub_unit_leftover)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 16, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));
    env.world.force_leftover = 5;  // delivered 11 of 16, leftover is below one unit

    REQUIRE(env.shop.purchase(alice, "apple", 1).ok());

    // 5/16 of the 2.00 unit price is refunded with floor rounding: 0.62.
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{9'862});
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 11);
    CHECK_EQ(stock_of(env, "apple"), 9);  // no whole unit could be restocked
    CHECK(env.messages.saw(alice.uuid, "Bought Apple x11 for 1.38 Coins."));
    CHECK(env.messages.saw(alice.uuid, "0.62 Coins refunded."));

    Outcome<std::vector<TransactionRecord>> money = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(money.ok());
    REQUIRE(money.value.size() == 2);
    CHECK_EQ(money.value[0].delta, Money{62});  // refund first (newest)
    CHECK_EQ(money.value[0].balance_after, Money{9'862});
    CHECK_EQ(money.value[1].delta, Money{-200});

    // A remainder-only refund cannot be restocked and shop_ledger requires
    // quantity > 0, so only the original purchase row is present.
    Outcome<std::vector<ShopLedgerRecord>> ledger = env.shop_repo.list_ledger(alice.uuid, 10);
    REQUIRE(ledger.ok());
    REQUIRE(ledger.value.size() == 1);
    CHECK_EQ(ledger.value[0].quantity, 1);
}

TEST_CASE(shop_buy_inventory_full_rejects_before_charging)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));
    env.world.capacity[alice.uuid] = 1;

    CHECK_EQ(env.shop.purchase(alice, "apple", 2).code, StatusCode::inventory_full);
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{10'000});
    CHECK_EQ(stock_of(env, "apple"), 10);
    CHECK_EQ(env.transactions.list(alice.uuid, 10, 0).value.size(), std::size_t{0});
}

TEST_CASE(shop_item_permission_is_enforced)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    env.config.shop.items.back().permission = "xxhh_edi.shop.apple";
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));

    CHECK_EQ(env.shop.purchase(alice, "apple", 1).code, StatusCode::permission_denied);
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{10'000});

    env.permissions.nodes.insert("xxhh_edi.shop.apple");
    REQUIRE(env.shop.purchase(alice, "apple", 1).ok());
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{9'800});
}

TEST_CASE(shop_stock_never_negative_under_repeated_buys)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 5);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));

    int bought = 0;
    int out_of_stock = 0;
    for (int attempt = 0; attempt < 10; ++attempt) {
        const Status status = env.shop.purchase(alice, "apple", 1);
        if (status.ok()) {
            ++bought;
        }
        else if (status.code == StatusCode::out_of_stock) {
            ++out_of_stock;
        }
        env.clock.advance(2'001);
    }
    CHECK_EQ(bought, 5);
    CHECK_EQ(out_of_stock, 5);
    CHECK_EQ(stock_of(env, "apple"), 0);
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{9'000});
    CHECK_EQ(env.transactions.list(alice.uuid, 100, 0).value.size(), std::size_t{5});
    CHECK_EQ(env.shop_repo.list_ledger(alice.uuid, 100).value.size(), std::size_t{5});
}

TEST_CASE(shop_sell_failure_compensates_items)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{200}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{400}));
    REQUIRE(env.shop_repo.set_stock("apple", 5).ok());
    env.world.add_items(alice.uuid, "minecraft:apple", 1);
    env.accounts.set_limits(false, Money{500});  // selling would exceed max_balance

    const Status status = env.shop.sell(alice, "apple", 1);
    CHECK_EQ(status.code, StatusCode::invalid_argument);
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{400});
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 1);  // items returned
    CHECK_EQ(stock_of(env, "apple"), 5);                          // stock rolled back
    CHECK_EQ(env.shop_repo.list_ledger(alice.uuid, 10).value.size(), std::size_t{0});
}

TEST_CASE(shop_sell_clamps_to_held_amount)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{0}));
    env.world.add_items(alice.uuid, "minecraft:apple", 3);

    REQUIRE(env.shop.sell(alice, "apple", 10).ok());
    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{300});
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 0);
}

TEST_CASE(shop_periodic_restock_caps_at_max_stock)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    env.config.shop.items.back().restock_amount = 3;
    env.config.shop.items.back().restock_interval_seconds = 60;
    REQUIRE(env.shop_repo.set_stock("apple", 2).ok());

    env.shop.restock_tick();  // first tick only starts the interval clock
    CHECK_EQ(stock_of(env, "apple"), 2);

    env.clock.advance(60'000);
    env.shop.restock_tick();
    CHECK_EQ(stock_of(env, "apple"), 5);
    env.clock.advance(60'000);
    env.shop.restock_tick();
    CHECK_EQ(stock_of(env, "apple"), 8);
    env.clock.advance(60'000);
    env.shop.restock_tick();
    CHECK_EQ(stock_of(env, "apple"), 10);  // capped, never above max_stock
}

TEST_CASE(shop_disabled_and_buy_sell_switches)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 10);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));

    env.config.shop.enabled = false;
    CHECK_EQ(env.shop.purchase(alice, "apple", 1).code, StatusCode::not_available);
    env.config.shop.enabled = true;

    env.config.shop.buy_enabled = false;
    CHECK_EQ(env.shop.purchase(alice, "apple", 1).code, StatusCode::not_available);
    env.config.shop.buy_enabled = true;
    env.config.shop.sell_enabled = false;
    CHECK_EQ(env.shop.sell(alice, "apple", 1).code, StatusCode::not_available);
    env.config.shop.sell_enabled = true;

    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{10'000});
}

TEST_CASE(shop_ledger_tracks_every_trade)
{
    TestEnv env;
    add_item(env, "apple", "Apple", 1, Money{200}, Money{100}, 50);
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));
    env.world.add_items(alice.uuid, "minecraft:apple", 5);

    REQUIRE(env.shop.purchase(alice, "apple", 3).ok());
    env.clock.advance(2'001);
    REQUIRE(env.shop.sell(alice, "apple", 2).ok());
    env.clock.advance(2'001);
    REQUIRE(env.shop.purchase(alice, "apple", 4).ok());
    env.clock.advance(2'001);
    REQUIRE(env.shop.sell(alice, "apple", 1).ok());

    CHECK_EQ(env.economy.balance(alice.uuid).value, Money{8'900});
    CHECK_EQ(stock_of(env, "apple"), 46);
    CHECK_EQ(env.world.held(alice.uuid, "minecraft:apple"), 9);

    Outcome<std::vector<TransactionRecord>> money = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(money.ok());
    REQUIRE(money.value.size() == 4);
    Money sum = Money{0};
    for (const TransactionRecord &row : money.value) {
        sum += row.delta;
    }
    CHECK_EQ(sum, Money{-1'100});

    Outcome<std::vector<ShopLedgerRecord>> ledger = env.shop_repo.list_ledger(alice.uuid, 10);
    REQUIRE(ledger.ok());
    REQUIRE(ledger.value.size() == 4);
    int stock_delta = 0;
    Money money_delta = Money{0};
    for (std::size_t i = 0; i < ledger.value.size(); ++i) {
        const ShopLedgerRecord &trade = ledger.value[i];
        CHECK_EQ(money.value[i].balance_after, trade.balance_after);
        if (trade.is_buy) {
            CHECK_EQ(money.value[i].delta, -trade.total);
            stock_delta -= trade.quantity;
            money_delta -= trade.total;
        }
        else {
            CHECK_EQ(money.value[i].delta, trade.total);
            stock_delta += trade.quantity;
            money_delta += trade.total;
        }
    }
    CHECK_EQ(stock_delta, -4);  // bought 7, sold 3 -> stock 50 -> 46
    CHECK_EQ(money_delta, Money{-1'100});
}
