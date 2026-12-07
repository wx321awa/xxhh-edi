// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Economy correctness: accounts, /pay, /baltop, /eco, ledger invariants and
// concurrent debits that must never overdraw an account.

#include <atomic>
#include <thread>
#include <utility>
#include <vector>

#include "test_fakes.h"

using namespace edi;
using namespace editest;

TEST_CASE(economy_ensure_account_uses_starting_balance_once)
{
    TestEnv env;
    env.config.economy.starting_balance = Money{10'000};

    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    REQUIRE(env.economy.ensure_account(alice).ok());

    Outcome<Money> balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{10'000});

    // A second ensure must not reset an existing balance.
    REQUIRE(env.accounts.apply_delta(alice.uuid, Money{500}, "test", "", "", "").ok());
    REQUIRE(env.economy.ensure_account(alice).ok());
    balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{10'500});

    CHECK_EQ(env.economy.format_money(Money{12'345}), std::string("123.45 Coins"));
    CHECK_EQ(env.economy.currency_name(), std::string_view("Coins"));
    CHECK_EQ(env.economy.baltop_page_size(), 10);
}

TEST_CASE(economy_pay_transfers_money_and_writes_a_shared_ref)
{
    TestEnv env;
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    const PlayerRef bob = make_player(kUuidBob, "Bob");
    env.world.add_online(alice);
    env.world.add_online(bob);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));
    REQUIRE(seed_account(env.accounts, bob, Money{0}));

    const Status status = env.economy.pay(alice, "Bob", Money{2'550}, "");
    REQUIRE(status.ok());

    Outcome<Money> alice_balance = env.economy.balance(alice.uuid);
    REQUIRE(alice_balance.ok());
    CHECK_EQ(alice_balance.value, Money{7'450});
    Outcome<Money> bob_balance = env.economy.balance(bob.uuid);
    REQUIRE(bob_balance.ok());
    CHECK_EQ(bob_balance.value, Money{2'550});

    Outcome<std::vector<TransactionRecord>> alice_rows = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(alice_rows.ok());
    REQUIRE(alice_rows.value.size() == 1);
    CHECK_EQ(alice_rows.value[0].delta, Money{-2'550});
    CHECK_EQ(alice_rows.value[0].balance_after, Money{7'450});
    CHECK_EQ(alice_rows.value[0].counterparty, bob.uuid);
    CHECK_EQ(alice_rows.value[0].reason, std::string("pay"));
    CHECK(!alice_rows.value[0].ref.empty());

    Outcome<std::vector<TransactionRecord>> bob_rows = env.transactions.list(bob.uuid, 10, 0);
    REQUIRE(bob_rows.ok());
    REQUIRE(bob_rows.value.size() == 1);
    CHECK_EQ(bob_rows.value[0].delta, Money{2'550});
    CHECK_EQ(bob_rows.value[0].balance_after, Money{2'550});
    CHECK_EQ(bob_rows.value[0].ref, alice_rows.value[0].ref);

    CHECK(env.messages.saw(alice.uuid, "You paid 25.50 Coins to Bob."));
    CHECK(env.messages.saw(bob.uuid, "You received 25.50 Coins from Alice."));
}

TEST_CASE(economy_pay_rejects_self_unknown_and_invalid_amounts)
{
    TestEnv env;
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    const PlayerRef bob = make_player(kUuidBob, "Bob");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));
    REQUIRE(seed_account(env.accounts, bob, Money{0}));

    CHECK_EQ(env.economy.pay(alice, "Alice", Money{100}, "").code, StatusCode::invalid_argument);
    CHECK_EQ(env.economy.pay(alice, "Ghost", Money{100}, "").code, StatusCode::not_found);
    CHECK_EQ(env.economy.pay(alice, "Bob", Money{0}, "").code, StatusCode::invalid_argument);
    CHECK_EQ(env.economy.pay(alice, "Bob", Money{-5}, "").code, StatusCode::invalid_argument);

    Outcome<std::vector<TransactionRecord>> rows = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(rows.ok());
    CHECK_EQ(rows.value.size(), std::size_t{0});

    // Overdraft: rejected, balance untouched, no ledger row.
    CHECK_EQ(env.economy.pay(alice, "Bob", Money{10'001}, "").code, StatusCode::insufficient_funds);
    Outcome<Money> balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{10'000});
    rows = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(rows.ok());
    CHECK_EQ(rows.value.size(), std::size_t{0});
}

TEST_CASE(economy_pay_offline_target_respects_config)
{
    TestEnv env;
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    const PlayerRef bob = make_player(kUuidBob, "Bob");
    env.world.add_online(alice);  // Bob is offline but has an account row.
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));
    REQUIRE(seed_account(env.accounts, bob, Money{0}));

    env.config.economy.allow_offline_pay = false;
    CHECK_EQ(env.economy.pay(alice, "Bob", Money{100}, "").code, StatusCode::not_available);

    env.config.economy.allow_offline_pay = true;
    REQUIRE(env.economy.pay(alice, "Bob", Money{100}, "").ok());
    Outcome<Money> bob_balance = env.economy.balance(bob.uuid);
    REQUIRE(bob_balance.ok());
    CHECK_EQ(bob_balance.value, Money{100});
    CHECK(env.messages.saw(bob.uuid, "You received 1.00 Coins from Alice."));
}

TEST_CASE(economy_admin_apply_give_take_set_with_audit)
{
    TestEnv env;
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{5'000}));

    REQUIRE(env.economy.admin_apply("give", "Alice", Money{2'500}, "", "Admin").ok());
    Outcome<Money> balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{7'500});

    // take above the balance clamps at zero and records the real deduction.
    REQUIRE(env.economy.admin_apply("take", "Alice", Money{10'000}, "fine", "Admin").ok());
    balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{0});

    REQUIRE(env.economy.admin_apply("set", "Alice", Money{1'234}, "reset", "CONSOLE").ok());
    balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{1'234});

    REQUIRE(env.economy.admin_apply("set", "Alice", Money{0}, "", "CONSOLE").ok());
    balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{0});

    CHECK_EQ(env.economy.admin_apply("burn", "Alice", Money{10}, "", "Admin").code, StatusCode::invalid_argument);
    CHECK_EQ(env.economy.admin_apply("take", "Alice", Money{-1}, "", "Admin").code, StatusCode::invalid_argument);
    CHECK_EQ(env.economy.admin_apply("give", "Ghost", Money{10}, "", "Admin").code, StatusCode::not_found);

    Outcome<std::vector<TransactionRecord>> rows = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(rows.ok());
    REQUIRE(rows.value.size() == 4);
    // Newest first: set 0, set 1234, clamped take, give.
    CHECK_EQ(rows.value[0].delta, Money{-1'234});
    CHECK_EQ(rows.value[1].delta, Money{1'234});
    CHECK_EQ(rows.value[2].delta, Money{-7'500});
    CHECK_EQ(rows.value[3].delta, Money{2'500});
    CHECK_EQ(rows.value[2].reason, std::string("fine"));

    // Starting balance 5.00, give 25.00, take clamps 75.00, set 12.34, set 0.
    Money sum = Money{0};
    for (const TransactionRecord &row : rows.value) {
        sum += row.delta;
    }
    CHECK_EQ(sum, Money{-5'000});
    CHECK_EQ(env.accounts.get(alice.uuid).value.balance, Money{0});

    Outcome<std::vector<std::string>> audit = env.audit.list(10);
    REQUIRE(audit.ok());
    CHECK_EQ(audit.value.size(), std::size_t{4});
}

TEST_CASE(economy_baltop_is_sorted_and_paginated)
{
    TestEnv env;
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    const PlayerRef bob = make_player(kUuidBob, "Bob");
    const PlayerRef carol = make_player(kUuidCarol, "Carol");
    const PlayerRef dave = make_player(kUuidDave, "Dave");
    REQUIRE(seed_account(env.accounts, alice, Money{300}));
    REQUIRE(seed_account(env.accounts, bob, Money{500}));
    REQUIRE(seed_account(env.accounts, carol, Money{500}));
    REQUIRE(seed_account(env.accounts, dave, Money{100}));

    Outcome<std::vector<BalanceEntry>> first = env.economy.top(2, 0);
    REQUIRE(first.ok());
    REQUIRE(first.value.size() == 2);
    CHECK_EQ(first.value[0].name, std::string("Bob"));    // tie broken by uuid
    CHECK_EQ(first.value[1].name, std::string("Carol"));

    Outcome<std::vector<BalanceEntry>> second = env.economy.top(2, 2);
    REQUIRE(second.ok());
    REQUIRE(second.value.size() == 2);
    CHECK_EQ(second.value[0].name, std::string("Alice"));
    CHECK_EQ(second.value[1].name, std::string("Dave"));

    CHECK_EQ(env.economy.top(0, 0).status.code, StatusCode::invalid_argument);
    CHECK_EQ(env.economy.top(10, -1).status.code, StatusCode::invalid_argument);

    TestEnv empty;
    Outcome<std::vector<BalanceEntry>> none = empty.economy.top(10, 0);
    REQUIRE(none.ok());
    CHECK(none.value.empty());
}

TEST_CASE(economy_ledger_matches_balance_after_every_mutation)
{
    TestEnv env;
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    const PlayerRef bob = make_player(kUuidBob, "Bob");
    env.world.add_online(alice);
    env.world.add_online(bob);
    REQUIRE(seed_account(env.accounts, alice, Money{10'000}));
    REQUIRE(seed_account(env.accounts, bob, Money{0}));

    REQUIRE(env.economy.pay(alice, "Bob", Money{1'000}, "").ok());
    REQUIRE(env.economy.admin_apply("give", "Alice", Money{500}, "", "Admin").ok());
    REQUIRE(env.economy.admin_apply("take", "Alice", Money{200}, "", "Admin").ok());
    REQUIRE(env.economy.pay(bob, "Alice", Money{300}, "").ok());

    Outcome<Money> balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{9'600});

    Outcome<std::vector<TransactionRecord>> rows = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(rows.ok());
    REQUIRE(rows.value.size() == 4);  // every alice-side money change has a row

    // Replay oldest -> newest and verify balance_after chains from the opening
    // balance, so no mutation is missing from the ledger.
    Money running = Money{10'000};
    for (auto it = rows.value.rbegin(); it != rows.value.rend(); ++it) {
        running += it->delta;
        CHECK_EQ(it->balance_after, running);
    }
    CHECK_EQ(running, balance.value);
    CHECK_EQ(rows.value[0].reason, std::string("pay"));  // alice receiving from bob
}

TEST_CASE(economy_concurrent_debits_never_overdraw)
{
    TempDir dir;
    NullLogger log;
    StorageConfig storage;
    storage.busy_timeout_ms = 5'000;

    SqliteDatabase first(log, storage);
    SqliteDatabase second(log, storage);
    const std::string path = dir.file("concurrent.db").string();
    REQUIRE(first.open(path).ok());
    REQUIRE(second.open(path).ok());
    AccountRepository first_repo(first, false, kMaxMoney);
    AccountRepository second_repo(second, false, kMaxMoney);

    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    REQUIRE(first_repo.get_or_create(alice, Money{10'000}).ok());

    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> succeeded{0};
    std::atomic<int> insufficient{0};
    std::atomic<int> unexpected{0};

    const auto worker = [&](AccountRepository &repo) {
        ready.fetch_add(1);
        while (!go.load()) {
        }
        const Outcome<Money> result = repo.apply_delta(alice.uuid, Money{-6'000}, "test.concurrent", "",
                                                       make_uuid_v4(), "");
        if (result.ok()) {
            succeeded.fetch_add(1);
        }
        else if (result.status.code == StatusCode::insufficient_funds) {
            insufficient.fetch_add(1);
        }
        else {
            unexpected.fetch_add(1);
        }
    };

    std::thread one(worker, std::ref(first_repo));
    std::thread two(worker, std::ref(second_repo));
    while (ready.load() < 2) {
    }
    go.store(true);
    one.join();
    two.join();

    CHECK_EQ(succeeded.load(), 1);
    CHECK_EQ(insufficient.load(), 1);
    CHECK_EQ(unexpected.load(), 0);

    Outcome<AccountRecord> final_account = first_repo.get(alice.uuid);
    REQUIRE(final_account.ok());
    CHECK_EQ(final_account.value.balance, Money{4'000});
    CHECK(final_account.value.balance >= 0);

    TransactionLog ledger(first);
    Outcome<std::vector<TransactionRecord>> rows = ledger.list(alice.uuid, 100, 0);
    REQUIRE(rows.ok());
    CHECK_EQ(rows.value.size(), std::size_t{1});
    CHECK_EQ(rows.value[0].delta, Money{-6'000});
}

TEST_CASE(economy_repeated_spending_stops_at_zero)
{
    TestEnv env;
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    env.world.add_online(alice);
    REQUIRE(seed_account(env.accounts, alice, Money{100}));

    int successes = 0;
    int rejected = 0;
    for (int attempt = 0; attempt < 50; ++attempt) {
        const Outcome<Money> result = env.accounts.apply_delta(alice.uuid, Money{-3}, "test.spend", "",
                                                               make_uuid_v4(), "");
        if (result.ok()) {
            ++successes;
        }
        else if (result.status.code == StatusCode::insufficient_funds) {
            ++rejected;
        }
    }
    CHECK_EQ(successes, 33);
    CHECK_EQ(rejected, 17);

    Outcome<Money> balance = env.economy.balance(alice.uuid);
    REQUIRE(balance.ok());
    CHECK_EQ(balance.value, Money{1});
    CHECK(balance.value >= 0);

    // Exactly one ledger row per accepted debit; rejected ones left no trace.
    Outcome<std::vector<TransactionRecord>> rows = env.transactions.list(alice.uuid, 100, 0);
    REQUIRE(rows.ok());
    CHECK_EQ(rows.value.size(), std::size_t{33});
    Money sum = Money{0};
    for (const TransactionRecord &row : rows.value) {
        sum += row.delta;
    }
    CHECK_EQ(sum, Money{-99});
}

TEST_CASE(economy_pay_does_not_double_spend_with_replayed_ref)
{
    TestEnv env;
    const PlayerRef alice = make_player(kUuidAlice, "Alice");
    const PlayerRef bob = make_player(kUuidBob, "Bob");
    REQUIRE(seed_account(env.accounts, alice, Money{1'000}));
    REQUIRE(seed_account(env.accounts, bob, Money{0}));

    const std::string ref = "fixed-ref-for-idempotency";
    REQUIRE(env.accounts.transfer(alice.uuid, bob.uuid, Money{500}, "pay", ref).ok());
    // Replaying the same ref must not move money twice.
    REQUIRE(env.accounts.transfer(alice.uuid, bob.uuid, Money{500}, "pay", ref).ok());

    Outcome<Money> alice_balance = env.economy.balance(alice.uuid);
    REQUIRE(alice_balance.ok());
    CHECK_EQ(alice_balance.value, Money{500});
    Outcome<Money> bob_balance = env.economy.balance(bob.uuid);
    REQUIRE(bob_balance.ok());
    CHECK_EQ(bob_balance.value, Money{500});

    Outcome<std::vector<TransactionRecord>> rows = env.transactions.list(alice.uuid, 10, 0);
    REQUIRE(rows.ok());
    CHECK_EQ(rows.value.size(), std::size_t{1});
}