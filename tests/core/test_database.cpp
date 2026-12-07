// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// SQLite persistence tests: migration, CRUD for every repository, transaction
// rollback, idempotent ledger refs, atomic transfers and online backup.

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "edi/core/internal/runtime.h"
#include "edi/core/internal/util.h"

#include "test_support.h"

namespace {

class TempDir {
public:
    TempDir() : path_(base() / edi::make_uuid_v4())
    {
        std::filesystem::create_directories(path_);
    }
    ~TempDir()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }
    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;

    [[nodiscard]] std::filesystem::path file(std::string_view name) const
    {
        return path_ / std::string(name);
    }

private:
    static std::filesystem::path base()
    {
        std::error_code error;
        const std::filesystem::path folder = std::filesystem::current_path(error) / "xxhh-edi-testdata";
        std::filesystem::create_directories(folder, error);
        return folder;
    }

    std::filesystem::path path_;
};

constexpr char kPlayerA[] = "3f2504e0-4f89-41d3-9a0c-0305e82c3301";
constexpr char kPlayerB[] = "9c5b5c1e-1f0e-4a4e-9a3e-7d1f3d1c2b4a";

[[nodiscard]] edi::PlayerRef make_player(const char *uuid, std::string name)
{
    edi::PlayerRef player;
    player.uuid = uuid;
    player.name = std::move(name);
    return player;
}

}  // namespace

using namespace edi;
using namespace editest;

TEST_CASE(database_open_migrate_and_reopen)
{
    TempDir dir;
    NullLogger log;
    StorageConfig storage;
    SqliteDatabase db(log, storage);
    REQUIRE(db.open(dir.file("test.db").string()).ok());
    CHECK(db.is_open());
    CHECK_EQ(db.schema_version(), kSchemaVersion);
    CHECK(db.integrity_check().ok());
    CHECK_EQ(db.transaction([]() { return Status::success(); }).code, StatusCode::ok);
    db.close();
    CHECK(!db.is_open());

    SqliteDatabase reopened(log, storage);
    REQUIRE(reopened.open(dir.file("test.db").string()).ok());
    CHECK_EQ(reopened.schema_version(), kSchemaVersion);
    reopened.close();
}

TEST_CASE(database_accounts_and_ledger)
{
    TempDir dir;
    NullLogger log;
    StorageConfig storage;
    SqliteDatabase db(log, storage);
    REQUIRE(db.open(dir.file("accounts.db").string()).ok());

    AccountRepository accounts(db, false, kMaxMoney);
    TransactionLog ledger(db);

    Outcome<AccountRecord> created = accounts.get_or_create(make_player(kPlayerA, "Steve"), 10'000);
    REQUIRE(created.ok());
    CHECK_EQ(created.value.balance, static_cast<Money>(10'000));
    CHECK_EQ(created.value.name, std::string("Steve"));

    Outcome<Money> credited = accounts.apply_delta(kPlayerA, 500, "test", "", "ref-1", "");
    REQUIRE(credited.ok());
    CHECK_EQ(credited.value, static_cast<Money>(10'500));

    // Same (ref, uuid) must be idempotent and must not append another row.
    Outcome<Money> replayed = accounts.apply_delta(kPlayerA, 500, "test", "", "ref-1", "");
    REQUIRE(replayed.ok());
    CHECK_EQ(replayed.value, static_cast<Money>(10'500));
    Outcome<std::vector<TransactionRecord>> after_replay = ledger.list(kPlayerA, 10, 0);
    REQUIRE(after_replay.ok());
    CHECK_EQ(after_replay.value.size(), static_cast<std::size_t>(1));

    Outcome<Money> rejected = accounts.apply_delta(kPlayerA, -20'000, "test", "", "ref-2", "");
    CHECK(!rejected.ok());
    CHECK_EQ(rejected.status.code, StatusCode::insufficient_funds);

    Outcome<AccountRecord> still = accounts.get(kPlayerA);
    REQUIRE(still.ok());
    CHECK_EQ(still.value.balance, static_cast<Money>(10'500));

    REQUIRE(accounts.get_or_create(make_player(kPlayerB, "Alex"), 1'000).ok());
    Status transfer = accounts.transfer(kPlayerA, kPlayerB, 2'000, "gift", "transfer-1");
    REQUIRE(transfer.ok());
    CHECK_EQ(accounts.get(kPlayerA).value.balance, static_cast<Money>(8'500));
    CHECK_EQ(accounts.get(kPlayerB).value.balance, static_cast<Money>(3'000));

    Status too_much = accounts.transfer(kPlayerB, kPlayerA, 1'000'000, "gift", "transfer-2");
    CHECK(!too_much.ok());
    CHECK_EQ(accounts.get(kPlayerB).value.balance, static_cast<Money>(3'000));

    Status bad_transfer = accounts.transfer(kPlayerA, kPlayerA, 100, "self", "transfer-3");
    CHECK(!bad_transfer.ok());

    CHECK(accounts.set_balance(kPlayerB, 12'345, "admin", "console", "ref-3").ok());
    CHECK_EQ(accounts.get(kPlayerB).value.balance, static_cast<Money>(12'345));
    CHECK(!accounts.set_balance(kPlayerB, -1, "admin", "console", "ref-4").ok());

    Outcome<std::vector<BalanceEntry>> top = accounts.top_balances(10, 0);
    REQUIRE(top.ok());
    REQUIRE(top.value.size() == 2);
    CHECK_EQ(top.value[0].uuid, std::string(kPlayerB));
    CHECK_EQ(top.value[0].balance, static_cast<Money>(12'345));
    CHECK_EQ(accounts.count_accounts().value, 2);

    Outcome<AccountRecord> by_name = accounts.get_by_name("alex");
    REQUIRE(by_name.ok());
    CHECK_EQ(by_name.value.uuid, std::string(kPlayerB));

    CHECK(accounts.touch_login(kPlayerA, "Steve", "zh_CN", 42).ok());
    CHECK_EQ(accounts.get(kPlayerA).value.locale, std::string("zh_CN"));
    CHECK(!accounts.touch_login("00000000-0000-4000-8000-000000000000", "Ghost", "en_US", 1).ok());

    // Explicit rollback: the debit must not survive.
    Status rolled_back = db.transaction([&]() -> Status {
        Outcome<Money> debit = accounts.apply_delta(kPlayerA, -1'000, "rollback", "", "ref-5", "");
        if (!debit.ok()) {
            return debit.status;
        }
        return Status::failure(StatusCode::internal_error, "forced rollback");
    });
    CHECK(!rolled_back.ok());
    CHECK_EQ(accounts.get(kPlayerA).value.balance, static_cast<Money>(8'500));
}

TEST_CASE(database_homes_and_warps)
{
    TempDir dir;
    NullLogger log;
    StorageConfig storage;
    SqliteDatabase db(log, storage);
    REQUIRE(db.open(dir.file("homes.db").string()).ok());
    AccountRepository accounts(db, false, kMaxMoney);
    HomeRepository homes(db);
    WarpRepository warps(db);
    REQUIRE(accounts.get_or_create(make_player(kPlayerA, "Steve"), 0).ok());

    HomeRecord home;
    home.owner_uuid = kPlayerA;
    home.name = "base";
    home.position.dimension = "overworld";
    home.position.pos = Vec3{10.5, 70.0, -3.25};
    home.created_at = 100;
    home.updated_at = 100;
    REQUIRE(homes.upsert(home).ok());

    HomeRecord second = home;
    second.name = "mine";
    second.position.dimension = "nether";
    REQUIRE(homes.upsert(second).ok());

    Outcome<std::vector<HomeRecord>> listed = homes.list(kPlayerA);
    REQUIRE(listed.ok());
    REQUIRE(listed.value.size() == 2);
    CHECK_EQ(listed.value[0].name, std::string("base"));

    Outcome<HomeRecord> fetched = homes.get(kPlayerA, "BASE");  // COLLATE NOCASE
    REQUIRE(fetched.ok());
    CHECK_EQ(fetched.value.position.dimension, std::string("overworld"));
    CHECK_EQ(homes.count(kPlayerA).value, 2);

    // Upsert replaces the position without duplicating the row.
    HomeRecord moved = home;
    moved.position.pos = Vec3{1.0, 2.0, 3.0};
    moved.updated_at = 200;
    REQUIRE(homes.upsert(moved).ok());
    CHECK_EQ(homes.count(kPlayerA).value, 2);
    CHECK_EQ(homes.get(kPlayerA, "base").value.position.pos.y, 2.0);

    CHECK(homes.erase(kPlayerA, "mine").ok());
    CHECK_EQ(homes.count(kPlayerA).value, 1);
    CHECK(!homes.erase(kPlayerA, "mine").ok());
    CHECK(homes.erase_all(kPlayerA).ok());
    CHECK_EQ(homes.count(kPlayerA).value, 0);

    WarpRecord warp;
    warp.name = "market";
    warp.position.dimension = "overworld";
    warp.position.pos = Vec3{100.0, 65.0, 100.0};
    warp.created_by = "Steve";
    warp.created_at = 10;
    warp.updated_at = 10;
    REQUIRE(warps.upsert(warp).ok());
    REQUIRE(warps.upsert(warp).ok());
    CHECK_EQ(warps.list().value.size(), static_cast<std::size_t>(1));
    CHECK(warps.get("MARKET").ok());
    CHECK_EQ(warps.get("market").value.created_by, std::string("Steve"));
    CHECK(warps.erase("market").ok());
    CHECK(!warps.get("market").ok());
}

TEST_CASE(database_deaths_and_player_state)
{
    TempDir dir;
    NullLogger log;
    StorageConfig storage;
    SqliteDatabase db(log, storage);
    REQUIRE(db.open(dir.file("deaths.db").string()).ok());
    AccountRepository accounts(db, false, kMaxMoney);
    DeathRepository deaths(db);
    PlayerStateRepository state(db);
    REQUIRE(accounts.get_or_create(make_player(kPlayerA, "Steve"), 0).ok());

    DeathRecord first;
    first.uuid = kPlayerA;
    first.name = "Steve";
    first.position.dimension = "overworld";
    first.position.pos = Vec3{1.0, 64.0, 2.0};
    first.cause = "fall";
    first.at = 1000;
    REQUIRE(deaths.record(first).ok());

    DeathRecord second = first;
    second.cause = "lava";
    second.at = 2000;
    REQUIRE(deaths.record(second).ok());

    Outcome<DeathRecord> last = deaths.last_death(kPlayerA);
    REQUIRE(last.ok());
    CHECK_EQ(last.value.cause, std::string("lava"));
    CHECK_EQ(deaths.list(kPlayerA, 10).value.size(), static_cast<std::size_t>(2));

    PlayerStateRecord teleport_back;
    teleport_back.uuid = kPlayerA;
    teleport_back.back_kind = BackKind::teleport;
    teleport_back.back_position.dimension = "overworld";
    teleport_back.back_position.pos = Vec3{5.0, 65.0, 5.0};
    teleport_back.back_at = 3000;
    teleport_back.updated_at = 3000;
    REQUIRE(state.record_back(teleport_back).ok());

    PlayerStateRecord death_back;
    death_back.uuid = kPlayerA;
    death_back.back_kind = BackKind::death;
    death_back.back_position.dimension = "nether";
    death_back.back_position.pos = Vec3{7.0, 40.0, 7.0};
    death_back.back_at = 1500;  // older: must be ignored
    death_back.updated_at = 1500;
    REQUIRE(state.record_back(death_back).ok());
    CHECK_EQ(state.get(kPlayerA).value.back_kind, BackKind::teleport);

    death_back.back_at = 4000;
    death_back.updated_at = 4000;
    REQUIRE(state.record_back(death_back).ok());
    CHECK_EQ(state.get(kPlayerA).value.back_kind, BackKind::death);
    CHECK_EQ(state.get(kPlayerA).value.back_position.dimension, std::string("nether"));

    CHECK(state.erase(kPlayerA).ok());
    CHECK(!state.get(kPlayerA).ok());

    // Foreign key: player_state without an account row must be rejected.
    PlayerStateRecord orphan = death_back;
    orphan.uuid = kPlayerB;
    CHECK(!state.record_back(orphan).ok());
}

TEST_CASE(database_shop_and_audit)
{
    TempDir dir;
    NullLogger log;
    StorageConfig storage;
    SqliteDatabase db(log, storage);
    REQUIRE(db.open(dir.file("shop.db").string()).ok());
    AccountRepository accounts(db, false, kMaxMoney);
    ShopRepository shop(db);
    AuditLog audit(db);
    REQUIRE(accounts.get_or_create(make_player(kPlayerA, "Steve"), 100'000).ok());

    CHECK(shop.get_stock("apple").ok());
    CHECK(!shop.get_stock("apple").value.has_value());
    REQUIRE(shop.set_stock("apple", 10).ok());
    REQUIRE(shop.get_stock("apple").value.has_value());
    CHECK_EQ(shop.get_stock("apple").value->stock, 10);

    Outcome<int> consumed = shop.try_consume("apple", 3);
    REQUIRE(consumed.ok());
    CHECK_EQ(consumed.value, 7);
    Outcome<int> empty = shop.try_consume("apple", 50);
    CHECK(!empty.ok());
    CHECK_EQ(empty.status.code, StatusCode::out_of_stock);
    CHECK_EQ(shop.get_stock("apple").value->stock, 7);

    Outcome<int> restocked = shop.increase("apple", 5, 10);
    REQUIRE(restocked.ok());
    CHECK_EQ(restocked.value, 10);
    Outcome<int> unlimited = shop.increase("torch", 32, -1);
    REQUIRE(unlimited.ok());
    CHECK_EQ(unlimited.value, 32);

    ShopLedgerRecord record;
    record.at = 500;
    record.uuid = kPlayerA;
    record.item_id = "apple";
    record.is_buy = true;
    record.quantity = 3;
    record.unit_price = 100;
    record.total = 300;
    record.stock_after = 7;
    record.balance_after = 99'700;
    REQUIRE(shop.append_ledger(record).ok());
    Outcome<std::vector<ShopLedgerRecord>> history = shop.list_ledger(kPlayerA, 10);
    REQUIRE(history.ok());
    REQUIRE(history.value.size() == 1);
    CHECK(history.value[0].is_buy);
    CHECK_EQ(history.value[0].total, static_cast<Money>(300));

    REQUIRE(audit.append("console", "eco.give", "Steve", "100", 42).ok());
    Outcome<std::vector<std::string>> entries = audit.list(10);
    REQUIRE(entries.ok());
    REQUIRE(entries.value.size() == 1);
    CHECK(entries.value[0].find("eco.give") != std::string::npos);
    CHECK(entries.value[0].find("Steve") != std::string::npos);
}

TEST_CASE(database_backup_and_purge)
{
    TempDir dir;
    NullLogger log;
    StorageConfig storage;
    SqliteDatabase db(log, storage);
    REQUIRE(db.open(dir.file("backup.db").string()).ok());
    AccountRepository accounts(db, false, kMaxMoney);
    TransactionLog ledger(db);
    REQUIRE(accounts.get_or_create(make_player(kPlayerA, "Steve"), 0).ok());
    REQUIRE(accounts.apply_delta(kPlayerA, 100, "test", "", "keep-1", "").ok());

    const std::string backup_path = dir.file("snapshot.db").string();
    CHECK(db.backup_to(backup_path).ok());
    REQUIRE(std::filesystem::exists(backup_path));
    {
        SqliteDatabase snapshot(log, storage);
        REQUIRE(snapshot.open(backup_path).ok());
        AccountRepository snapshot_accounts(snapshot, false, kMaxMoney);
        Outcome<AccountRecord> account = snapshot_accounts.get(kPlayerA);
        REQUIRE(account.ok());
        CHECK_EQ(account.value.balance, static_cast<Money>(100));
    }

    Outcome<int> purged = ledger.purge_before(system_now_ms() + 1'000'000);
    REQUIRE(purged.ok());
    CHECK_EQ(purged.value, 1);
    CHECK(ledger.list(kPlayerA, 10, 0).value.empty());
}