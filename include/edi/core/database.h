// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Database contract: record shapes and repository interfaces used by modules.
// Implemented by src/core/database.cpp over the vendored SQLite3 amalgamation.
// Header-only: standard library + edi headers only.
//
// Threading: every repository method is synchronous and MUST be called from the
// server primary thread (see docs/architecture.md section 7).

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "edi/core/contract.h"
#include "edi/core/types.h"

namespace edi {

struct HomeRecord {
    std::int64_t id{0};
    Uuid owner_uuid{};
    std::string name{};
    Position position{};
    Timestamp created_at{0};
    Timestamp updated_at{0};
};

struct WarpRecord {
    std::string name{};
    Position position{};
    std::string created_by{};
    Timestamp created_at{0};
    Timestamp updated_at{0};
};

struct AccountRecord {
    Uuid uuid{};
    std::string name{};
    Money balance{0};
    Timestamp first_seen{0};
    Timestamp last_seen{0};
    std::string locale{};
};

struct TransactionRecord {
    std::int64_t id{0};
    Timestamp at{0};
    Uuid uuid{};
    Money delta{0};
    Money balance_after{0};
    std::string reason{};
    std::string counterparty{};
    std::string ref{};  // idempotency / transfer id, "" = none
    std::string detail{};
};

struct DeathRecord {
    std::int64_t id{0};
    Uuid uuid{};
    std::string name{};
    Position position{};
    std::string cause{};
    Uuid killer_uuid{};
    std::string killer_name{};
    Timestamp at{0};
    std::string message{};
};

enum class BackKind : std::uint8_t {
    death = 0,
    teleport,
};

struct PlayerStateRecord {
    Uuid uuid{};
    BackKind back_kind{BackKind::teleport};
    Position back_position{};
    Timestamp back_at{0};
    Timestamp updated_at{0};
};

struct ShopStockRecord {
    std::string item_id{};
    int stock{0};
    Timestamp updated_at{0};
};

struct ShopLedgerRecord {
    std::int64_t id{0};
    Timestamp at{0};
    Uuid uuid{};
    std::string item_id{};
    bool is_buy{true};
    int quantity{0};
    Money unit_price{0};
    Money total{0};
    int stock_after{0};
    Money balance_after{0};
};

struct BalanceEntry {
    Uuid uuid{};
    std::string name{};
    Money balance{0};
};

class IDatabase {
public:
    virtual ~IDatabase() = default;

    /// Open the database file, apply PRAGMAs and run pending migrations.
    virtual Status open(std::string_view file_path) = 0;

    /// Close the connection. Idempotent. Never called from an async task.
    virtual void close() = 0;

    [[nodiscard]] virtual bool is_open() const = 0;
    [[nodiscard]] virtual int schema_version() const = 0;

    /// Run `body` inside BEGIN IMMEDIATE / COMMIT, rolling back on failure or
    /// exception. Nested calls join the outer transaction. The callback must
    /// only touch this database (no Endstone API, no form/command dispatch).
    virtual Status transaction(const std::function<Status()> &body) = 0;

    [[nodiscard]] virtual Status integrity_check() = 0;
    [[nodiscard]] virtual Status checkpoint() = 0;

    /// Copy the live database into `destination` with sqlite3_backup.
    /// Primary thread only, outside any transaction. The async thread may
    /// compress/prune the resulting closed snapshot file afterwards.
    [[nodiscard]] virtual Status backup_to(std::string_view destination) = 0;

    [[nodiscard]] virtual std::string last_error() const = 0;
};

class IHomeRepository {
public:
    virtual ~IHomeRepository() = default;

    [[nodiscard]] virtual Outcome<std::vector<HomeRecord>> list(const Uuid &owner_uuid) = 0;
    [[nodiscard]] virtual Outcome<HomeRecord> get(const Uuid &owner_uuid, std::string_view name) = 0;
    [[nodiscard]] virtual Outcome<int> count(const Uuid &owner_uuid) = 0;
    /// Insert or replace when the name collides (config homes.overwrite_existing).
    virtual Status upsert(const HomeRecord &home) = 0;
    virtual Status erase(const Uuid &owner_uuid, std::string_view name) = 0;
    virtual Status erase_all(const Uuid &owner_uuid) = 0;
};

class IWarpRepository {
public:
    virtual ~IWarpRepository() = default;

    [[nodiscard]] virtual Outcome<std::vector<WarpRecord>> list() = 0;
    [[nodiscard]] virtual Outcome<WarpRecord> get(std::string_view name) = 0;
    /// Insert or replace by case-insensitive name.
    virtual Status upsert(const WarpRecord &warp) = 0;
    virtual Status erase(std::string_view name) = 0;
};

class IAccountRepository {
public:
    virtual ~IAccountRepository() = default;

    /// Create the account with the configured starting balance when missing.
    /// Outside a transaction this method opens its own transaction.
    [[nodiscard]] virtual Outcome<AccountRecord> get_or_create(const PlayerRef &player,
                                                               Money starting_balance) = 0;
    [[nodiscard]] virtual Outcome<AccountRecord> get(const Uuid &uuid) = 0;
    [[nodiscard]] virtual Outcome<AccountRecord> get_by_name(std::string_view name) = 0;

    /// Atomic mutation inside the caller's transaction: delta may be negative.
    /// Fails with insufficient_funds when the result would be negative and
    /// allow_negative is false. Writes one economy_transactions row.
    [[nodiscard]] virtual Outcome<Money> apply_delta(const Uuid &uuid, Money delta, std::string_view reason,
                                                     std::string_view counterparty, std::string_view ref,
                                                     std::string_view detail) = 0;

    /// Atomic transfer: debits from, credits to, two ledger rows sharing `ref`.
    virtual Status transfer(const Uuid &from_uuid, const Uuid &to_uuid, Money amount, std::string_view reason,
                            std::string_view ref) = 0;

    virtual Status set_balance(const Uuid &uuid, Money balance, std::string_view reason,
                               std::string_view counterparty, std::string_view ref) = 0;
    [[nodiscard]] virtual Outcome<std::vector<BalanceEntry>> top_balances(int limit, int offset) = 0;
    [[nodiscard]] virtual Outcome<int> count_accounts() = 0;
    virtual Status touch_login(const Uuid &uuid, std::string_view name, std::string_view locale,
                               Timestamp now) = 0;
};

class ITransactionLog {
public:
    virtual ~ITransactionLog() = default;
    [[nodiscard]] virtual Outcome<std::vector<TransactionRecord>> list(const Uuid &uuid, int limit,
                                                                      int offset) = 0;
    virtual Status append(const TransactionRecord &record) = 0;
    /// Delete rows older than `cutoff`; returns the number of deleted rows.
    [[nodiscard]] virtual Outcome<int> purge_before(Timestamp cutoff) = 0;
};

class IDeathRepository {
public:
    virtual ~IDeathRepository() = default;
    virtual Status record(const DeathRecord &death) = 0;
    [[nodiscard]] virtual Outcome<DeathRecord> last_death(const Uuid &uuid) = 0;
    [[nodiscard]] virtual Outcome<std::vector<DeathRecord>> list(const Uuid &uuid, int limit) = 0;
};

class IPlayerStateRepository {
public:
    virtual ~IPlayerStateRepository() = default;
    [[nodiscard]] virtual Outcome<PlayerStateRecord> get(const Uuid &uuid) = 0;
    /// Keep the newest of the stored and the supplied record (compare back_at).
    virtual Status record_back(const PlayerStateRecord &state) = 0;
    virtual Status erase(const Uuid &uuid) = 0;
};

class IShopRepository {
public:
    virtual ~IShopRepository() = default;
    /// Returns nullopt when the item has no stock row yet (first access).
    [[nodiscard]] virtual Outcome<std::optional<ShopStockRecord>> get_stock(std::string_view item_id) = 0;
    virtual Status set_stock(std::string_view item_id, int stock) = 0;
    /// Conditional decrement in the caller's transaction; fails with out_of_stock.
    [[nodiscard]] virtual Outcome<int> try_consume(std::string_view item_id, int quantity) = 0;
    /// Increment (sells return items to stock) and return the new stock value.
    [[nodiscard]] virtual Outcome<int> increase(std::string_view item_id, int quantity, int max_stock) = 0;
    virtual Status append_ledger(const ShopLedgerRecord &record) = 0;
    [[nodiscard]] virtual Outcome<std::vector<ShopLedgerRecord>> list_ledger(const Uuid &uuid, int limit) = 0;
};

class IAuditLog {
public:
    virtual ~IAuditLog() = default;
    virtual Status append(std::string_view actor, std::string_view action, std::string_view target,
                          std::string_view detail, Timestamp at) = 0;
    [[nodiscard]] virtual Outcome<std::vector<std::string>> list(int limit) = 0;
};

}  // namespace edi