// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Internal runtime declarations shared by the core implementation units and the
// core unit tests. Public module code must only use the edi/core/*.h contracts;
// anything here may change without notice.
//
// Header-only, standard library + edi headers only. The SQLite handle is
// forward declared, so the sqlite3 amalgamation header stays confined to
// src/core/database.cpp (see docs/architecture.md section 8.2).

#pragma once

#include <cstddef>
#include <cstdint>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "edi/core/clock.h"
#include "edi/core/command.h"
#include "edi/core/config.h"
#include "edi/core/contract.h"
#include "edi/core/database.h"
#include "edi/core/event.h"
#include "edi/core/log.h"
#include "edi/core/messaging.h"
#include "edi/core/services.h"
#include "edi/core/types.h"

struct sqlite3;

namespace edi {

// ---------------------------------------------------------------------------
// Clock
// ---------------------------------------------------------------------------

class SteadyClock final : public IClock {
public:
    SteadyClock();

    [[nodiscard]] Timestamp now_ms() const override;
    [[nodiscard]] std::int64_t steady_ms() const override;

private:
    std::chrono::steady_clock::time_point origin_;
};

// ---------------------------------------------------------------------------
// SQLite connection + repositories
// ---------------------------------------------------------------------------

class SqliteDatabase final : public IDatabase {
public:
    SqliteDatabase(ILogger &log, const StorageConfig &storage);
    SqliteDatabase(const SqliteDatabase &) = delete;
    SqliteDatabase &operator=(const SqliteDatabase &) = delete;
    ~SqliteDatabase() override;

    Status open(std::string_view file_path) override;
    void close() override;

    [[nodiscard]] bool is_open() const override;
    [[nodiscard]] int schema_version() const override;

    Status transaction(const std::function<Status()> &body) override;

    [[nodiscard]] Status integrity_check() override;
    [[nodiscard]] Status checkpoint() override;
    [[nodiscard]] Status backup_to(std::string_view destination) override;
    [[nodiscard]] std::string last_error() const override;

    // --- core-internal surface (not part of IDatabase) --------------------
    [[nodiscard]] ::sqlite3 *handle() const noexcept { return db_; }
    [[nodiscard]] int changes() const noexcept;
    [[nodiscard]] std::int64_t last_insert_rowid() const noexcept;
    [[nodiscard]] const StorageConfig &storage() const noexcept { return storage_; }
    Status execute(std::string_view sql);
    [[nodiscard]] bool foreign_key_check(std::string &details);

private:
    Status apply_pragmas();
    Status migrate();

    ILogger &log_;
    StorageConfig storage_;
    ::sqlite3 *db_{nullptr};
    int transaction_depth_{0};
    int savepoint_seq_{0};
    int schema_version_{0};
    std::string last_error_{};
};

class HomeRepository final : public IHomeRepository {
public:
    explicit HomeRepository(SqliteDatabase &db) : db_(db) {}

    [[nodiscard]] Outcome<std::vector<HomeRecord>> list(const Uuid &owner_uuid) override;
    [[nodiscard]] Outcome<HomeRecord> get(const Uuid &owner_uuid, std::string_view name) override;
    [[nodiscard]] Outcome<int> count(const Uuid &owner_uuid) override;
    Status upsert(const HomeRecord &home) override;
    Status erase(const Uuid &owner_uuid, std::string_view name) override;
    Status erase_all(const Uuid &owner_uuid) override;

private:
    SqliteDatabase &db_;
};

class WarpRepository final : public IWarpRepository {
public:
    explicit WarpRepository(SqliteDatabase &db) : db_(db) {}

    [[nodiscard]] Outcome<std::vector<WarpRecord>> list() override;
    [[nodiscard]] Outcome<WarpRecord> get(std::string_view name) override;
    Status upsert(const WarpRecord &warp) override;
    Status erase(std::string_view name) override;

private:
    SqliteDatabase &db_;
};

class AccountRepository final : public IAccountRepository {
public:
    AccountRepository(SqliteDatabase &db, bool allow_negative, Money max_balance)
        : db_(db), allow_negative_(allow_negative), max_balance_(max_balance)
    {
    }

    [[nodiscard]] Outcome<AccountRecord> get_or_create(const PlayerRef &player,
                                                       Money starting_balance) override;
    [[nodiscard]] Outcome<AccountRecord> get(const Uuid &uuid) override;
    [[nodiscard]] Outcome<AccountRecord> get_by_name(std::string_view name) override;

    [[nodiscard]] Outcome<Money> apply_delta(const Uuid &uuid, Money delta, std::string_view reason,
                                             std::string_view counterparty, std::string_view ref,
                                             std::string_view detail) override;

    Status transfer(const Uuid &from_uuid, const Uuid &to_uuid, Money amount, std::string_view reason,
                    std::string_view ref) override;

    Status set_balance(const Uuid &uuid, Money balance, std::string_view reason,
                       std::string_view counterparty, std::string_view ref) override;
    [[nodiscard]] Outcome<std::vector<BalanceEntry>> top_balances(int limit, int offset) override;
    [[nodiscard]] Outcome<int> count_accounts() override;
    Status touch_login(const Uuid &uuid, std::string_view name, std::string_view locale,
                       Timestamp now) override;

    /// Apply changed economy limits after a config reload.
    void set_limits(bool allow_negative, Money max_balance)
    {
        allow_negative_ = allow_negative;
        max_balance_ = max_balance;
    }

private:
    SqliteDatabase &db_;
    bool allow_negative_{false};
    Money max_balance_{kMaxMoney};
};

class TransactionLog final : public ITransactionLog {
public:
    explicit TransactionLog(SqliteDatabase &db) : db_(db) {}

    [[nodiscard]] Outcome<std::vector<TransactionRecord>> list(const Uuid &uuid, int limit,
                                                               int offset) override;
    Status append(const TransactionRecord &record) override;
    [[nodiscard]] Outcome<int> purge_before(Timestamp cutoff) override;

private:
    SqliteDatabase &db_;
};

class DeathRepository final : public IDeathRepository {
public:
    explicit DeathRepository(SqliteDatabase &db) : db_(db) {}

    Status record(const DeathRecord &death) override;
    [[nodiscard]] Outcome<DeathRecord> last_death(const Uuid &uuid) override;
    [[nodiscard]] Outcome<std::vector<DeathRecord>> list(const Uuid &uuid, int limit) override;

private:
    SqliteDatabase &db_;
};

class PlayerStateRepository final : public IPlayerStateRepository {
public:
    explicit PlayerStateRepository(SqliteDatabase &db) : db_(db) {}

    [[nodiscard]] Outcome<PlayerStateRecord> get(const Uuid &uuid) override;
    Status record_back(const PlayerStateRecord &state) override;
    Status erase(const Uuid &uuid) override;

private:
    SqliteDatabase &db_;
};

class ShopRepository final : public IShopRepository {
public:
    explicit ShopRepository(SqliteDatabase &db) : db_(db) {}

    [[nodiscard]] Outcome<std::optional<ShopStockRecord>> get_stock(std::string_view item_id) override;
    Status set_stock(std::string_view item_id, int stock) override;
    [[nodiscard]] Outcome<int> try_consume(std::string_view item_id, int quantity) override;
    [[nodiscard]] Outcome<int> increase(std::string_view item_id, int quantity, int max_stock) override;
    Status append_ledger(const ShopLedgerRecord &record) override;
    [[nodiscard]] Outcome<std::vector<ShopLedgerRecord>> list_ledger(const Uuid &uuid, int limit) override;

private:
    SqliteDatabase &db_;
};

class AuditLog final : public IAuditLog {
public:
    explicit AuditLog(SqliteDatabase &db) : db_(db) {}

    Status append(std::string_view actor, std::string_view action, std::string_view target,
                  std::string_view detail, Timestamp at) override;
    [[nodiscard]] Outcome<std::vector<std::string>> list(int limit) override;

private:
    SqliteDatabase &db_;
};

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

/// Looks up a command spec by name or alias and dispatches bound handlers with
/// the shared validation order documented in docs/architecture.md section 3.2.
class CommandRegistry final : public ICommandRegistrar {
public:
    explicit CommandRegistry(ILogger &log);

    void bind(std::string_view command_name, CommandHandler handler) override;
    [[nodiscard]] bool is_bound(std::string_view command_name) const override;

    /// Resolve a command name or alias against kCommands.
    [[nodiscard]] const CommandSpec *find(std::string_view name) const;

    /// Run the declaration checks (player-only, console, permission, cooldown)
    /// then the bound handler. Returns true when the command was handled.
    bool dispatch(std::string_view name, ISender &sender, const std::vector<std::string> &args,
                  IPermissionService &permissions, ICooldownService &cooldowns,
                  IMessageService &messages);

    [[nodiscard]] std::size_t bound_count() const { return handlers_.size(); }
    [[nodiscard]] std::size_t command_count() const { return sizeof(kCommands) / sizeof(kCommands[0]); }

private:
    ILogger &log_;
    std::unordered_map<std::string, const CommandSpec *> by_name_;
    std::unordered_map<std::string, CommandHandler> handlers_;
};

// ---------------------------------------------------------------------------
// Messaging / i18n
// ---------------------------------------------------------------------------

class MessageService final : public IMessageService {
public:
    MessageService(ILogger &log, const MessagesConfig &config);

    /// Locale persisted for a player (wired to the account repository).
    void set_locale_resolver(std::function<std::string(const Uuid &)> resolver);
    /// Deliver a chat line / error line to one online player.
    void set_player_sender(std::function<void(const Uuid &, std::string_view, bool)> sender);
    /// Deliver a server-wide broadcast line.
    void set_broadcast_sink(std::function<void(std::string_view)> sink);
    /// Console line sink; section signs are stripped before delivery.
    void set_console_sink(std::function<void(std::string_view, bool)> sink);

    void clear();
    void set_config(const MessagesConfig &config) { config_ = config; }
    void load_locale(std::string_view locale, std::string_view toml_text,
                     std::vector<std::string> *warnings);
    void load_builtin_locales();
    [[nodiscard]] std::size_t locale_count() const { return locales_.size(); }
    [[nodiscard]] std::size_t missing_key_count() const { return missing_keys_; }

    [[nodiscard]] std::string translate(std::string_view key, const Placeholders &placeholders,
                                        std::string_view locale) const override;
    [[nodiscard]] std::string render(std::string_view template_text,
                                     const Placeholders &placeholders) const override;
    [[nodiscard]] std::string locale_of(const Uuid &player_uuid) const override;

    void send(const Uuid &player_uuid, std::string_view key,
              const Placeholders &placeholders = {}) override;
    void send_error(const Uuid &player_uuid, std::string_view key,
                    const Placeholders &placeholders = {}) override;
    void send_raw(const Uuid &player_uuid, std::string_view text) override;
    void broadcast(std::string_view key, const Placeholders &placeholders = {}) override;
    void send_console(std::string_view text) override;
    void send_console_error(std::string_view text) override;

    [[nodiscard]] const MessagesConfig &config() const { return config_; }

private:
    [[nodiscard]] const std::string *lookup(std::string_view key, std::string_view locale) const;
    [[nodiscard]] std::string prefix_text(std::string_view text) const;

    ILogger &log_;
    MessagesConfig config_;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> locales_;
    std::function<std::string(const Uuid &)> locale_resolver_;
    std::function<void(const Uuid &, std::string_view, bool)> player_sender_;
    std::function<void(std::string_view)> broadcast_sink_;
    std::function<void(std::string_view, bool)> console_sink_;
    mutable std::unordered_set<std::string> warned_keys_;
    mutable std::size_t missing_keys_{0};
};

// ---------------------------------------------------------------------------
// Cooldowns + warmups
// ---------------------------------------------------------------------------

class CooldownService final : public ICooldownService {
public:
    CooldownService(IClock &clock, ITaskScheduler &tasks);

    [[nodiscard]] std::int64_t remaining_ms(const Uuid &player_uuid, std::string_view key) override;
    void set(const Uuid &player_uuid, std::string_view key, std::uint32_t seconds) override;
    void clear(const Uuid &player_uuid) override;

    [[nodiscard]] bool is_warming_up(const Uuid &player_uuid) override;
    Status begin_warmup(const PlayerRef &player, const Position &anchor, std::uint32_t seconds,
                        std::function<void()> on_complete) override;
    void cancel_warmup(const Uuid &player_uuid, std::string_view reason) override;

    /// Cancel when the player moved more than `tolerance` blocks or changed
    /// dimension; cheap no-op when no warmup is pending.
    void on_player_move(const Uuid &player_uuid, const Position &to, double tolerance);
    void on_player_gone(const Uuid &player_uuid);
    void clear_all();

private:
    struct Warmup {
        Position anchor{};
        std::function<void()> on_complete{};
        TaskToken token{0};
        std::uint64_t generation{0};
    };

    void erase_warmup(const Uuid &player_uuid);

    IClock &clock_;
    ITaskScheduler &tasks_;
    std::unordered_map<std::string, std::int64_t> deadlines_;  // "uuid|key" -> steady ms
    std::unordered_map<std::string, Warmup> warmups_;
    std::uint64_t generation_seq_{0};
};

// ---------------------------------------------------------------------------
// Menu entry registry
// ---------------------------------------------------------------------------

class MenuEntryRegistry final : public IMenuEntryRegistry {
public:
    void add(MenuEntry entry) override;
    void remove(std::string_view id) override;
    [[nodiscard]] std::vector<MenuEntry> visible_entries(const MenuContext &context) override;
    void clear();

    [[nodiscard]] std::size_t size() const { return entries_.size(); }

private:
    std::vector<MenuEntry> entries_;
};

// ---------------------------------------------------------------------------
// Event fan-out
// ---------------------------------------------------------------------------

/// Typed subscriber lists shared by the Endstone listener adapter and tests.
/// Subscribers run in registration order; every handler is invoked even when a
/// previous one returned prematurely (handlers are void by contract).
class EventHub final : public IEventRegistrar {
public:
    EventToken subscribe_join(std::function<void(const JoinEvent &)> handler) override;
    EventToken subscribe_quit(std::function<void(const QuitEvent &)> handler) override;
    EventToken subscribe_death(std::function<void(const DeathEvent &)> handler) override;
    EventToken subscribe_teleport(std::function<void(const TeleportEvent &)> handler) override;
    EventToken subscribe_move(std::function<void(const MoveEvent &)> handler) override;
    EventToken subscribe_interact(std::function<void(const InteractEvent &)> handler) override;
    void unsubscribe(EventToken token) override;
    void clear();

    void dispatch_join(const JoinEvent &event);
    void dispatch_quit(const QuitEvent &event);
    void dispatch_death(const DeathEvent &event);
    void dispatch_teleport(const TeleportEvent &event);
    void dispatch_move(const MoveEvent &event);
    void dispatch_interact(const InteractEvent &event);

    [[nodiscard]] std::size_t subscriber_count() const;

private:
    template <typename EventType>
    struct Handler {
        EventToken token{0};
        std::function<void(const EventType &)> callback;
    };
    template <typename EventType>
    static void fan_out(const std::vector<Handler<EventType>> &handlers, const EventType &event,
                        ILogger *log);
    template <typename EventType>
    void erase(const std::vector<Handler<EventType>> &handlers, EventToken token);

    EventToken next_token_{0};
    ILogger *log_{nullptr};
    std::vector<Handler<JoinEvent>> join_;
    std::vector<Handler<QuitEvent>> quit_;
    std::vector<Handler<DeathEvent>> death_;
    std::vector<Handler<TeleportEvent>> teleport_;
    std::vector<Handler<MoveEvent>> move_;
    std::vector<Handler<InteractEvent>> interact_;

public:
    void set_logger(ILogger *log) { log_ = log; }
};

// ---------------------------------------------------------------------------
// Built-in language files
// ---------------------------------------------------------------------------

/// Built-in TOML text for one of the shipped locales ("" when unknown).
[[nodiscard]] std::string_view builtin_lang_toml(std::string_view locale);

/// Shipped locale ids in default order.
[[nodiscard]] const std::vector<std::string> &builtin_locales();

}  // namespace edi