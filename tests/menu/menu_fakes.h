// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Deterministic fakes for every service the menu module may touch. They are
// deliberately tiny: the tests only care that no inventory mutates, which forms
// were opened, and which permission nodes were asked for.

#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "edi/core/database.h"
#include "edi/core/form.h"
#include "edi/core/internal/runtime.h"
#include "edi/core/module.h"
#include "edi/core/services.h"

#include "test_harness.h"

namespace menutest {

class FakeForms final : public edi::IFormService {
public:
    struct Record {
        edi::Uuid uuid;
        edi::FormModel model;
        edi::FormSubmitHandler handler;
        std::uint64_t request_id{0};
    };

    std::vector<Record> history;
    std::unordered_map<edi::Uuid, std::size_t> active;
    std::uint64_t next_id{0};

    edi::Status open(const edi::Uuid &player_uuid, const edi::FormModel &form,
                     edi::FormSubmitHandler on_submit) override
    {
        active.erase(player_uuid);
        history.push_back(Record{player_uuid, form, std::move(on_submit), ++next_id});
        active[player_uuid] = history.size() - 1;
        return edi::Status::success();
    }

    void close(const edi::Uuid &player_uuid) override { active.erase(player_uuid); }
    void forget(const edi::Uuid &player_uuid) override { active.erase(player_uuid); }

    [[nodiscard]] std::vector<std::string> parse_modal_values(std::string_view, bool &valid) const override
    {
        valid = false;
        return {};
    }

    [[nodiscard]] bool has_active(const edi::Uuid &uuid) const { return active.count(uuid) != 0; }

    [[nodiscard]] const Record *current(const edi::Uuid &uuid) const
    {
        const auto it = active.find(uuid);
        return it == active.end() ? nullptr : &history[it->second];
    }

    [[nodiscard]] const edi::FormModel *current_model(const edi::Uuid &uuid) const
    {
        const Record *record = current(uuid);
        return record == nullptr ? nullptr : &record->model;
    }

    void submit_action(const edi::Uuid &uuid, std::string_view action)
    {
        const auto it = active.find(uuid);
        if (it == active.end()) {
            return;
        }
        const std::size_t index = it->second;
        const edi::FormModel model = history[index].model;
        edi::FormSubmitHandler handler = std::move(history[index].handler);
        active.erase(it);

        edi::FormResponse response;
        response.request_id = history[index].request_id;
        response.player_uuid = uuid;
        response.action = std::string(action);
        int button_index = -1;
        for (std::size_t i = 0; i < model.controls.size(); ++i) {
            if (const auto *button = std::get_if<edi::FormButton>(&model.controls[i]);
                button != nullptr && button->action == action) {
                button_index = static_cast<int>(i);
                break;
            }
        }
        response.button_index = button_index;
        response.values_valid = button_index >= 0;
        if (handler) {
            handler(response);
        }
    }

    void submit_message(const edi::Uuid &uuid, int button)
    {
        const auto it = active.find(uuid);
        if (it == active.end()) {
            return;
        }
        const std::size_t index = it->second;
        edi::FormSubmitHandler handler = std::move(history[index].handler);
        active.erase(it);

        edi::FormResponse response;
        response.request_id = history[index].request_id;
        response.player_uuid = uuid;
        response.message_button = button;
        if (handler) {
            handler(response);
        }
    }

    void submit_close(const edi::Uuid &uuid)
    {
        const auto it = active.find(uuid);
        if (it == active.end()) {
            return;
        }
        const std::size_t index = it->second;
        edi::FormSubmitHandler handler = std::move(history[index].handler);
        active.erase(it);

        edi::FormResponse response;
        response.request_id = history[index].request_id;
        response.player_uuid = uuid;
        response.closed = true;
        if (handler) {
            handler(response);
        }
    }

    void submit_modal(const edi::Uuid &uuid, const std::vector<std::string> &values)
    {
        const auto it = active.find(uuid);
        if (it == active.end()) {
            return;
        }
        const std::size_t index = it->second;
        edi::FormSubmitHandler handler = std::move(history[index].handler);
        active.erase(it);

        edi::FormResponse response;
        response.request_id = history[index].request_id;
        response.player_uuid = uuid;
        response.values = values;
        response.values_valid = !values.empty();
        if (handler) {
            handler(response);
        }
    }
};

class FakePermissions final : public edi::IPermissionService {
public:
    bool allow_all{true};
    std::unordered_set<std::string> nodes;
    std::unordered_set<std::string> denied;

    [[nodiscard]] bool has(const edi::Uuid &, std::string_view node) const override
    {
        if (denied.count(std::string(node)) != 0) {
            return false;
        }
        return allow_all || nodes.count(std::string(node)) != 0;
    }
    [[nodiscard]] bool console_has(std::string_view node) const override
    {
        return denied.count(std::string(node)) == 0 && (allow_all || nodes.count(std::string(node)) != 0);
    }
};

class FakeWorld final : public edi::IWorldAccess {
public:
    bool online_all{true};
    std::unordered_set<edi::Uuid> online;
    std::vector<edi::PlayerRef> players;
    std::unordered_map<edi::Uuid, edi::Position> positions;
    bool dead{false};
    bool kill_result{true};
    int remove_calls{0};
    int give_calls{0};
    int count_calls{0};
    int can_add_calls{0};
    int kill_calls{0};
    int teleport_calls{0};
    std::vector<edi::Uuid> killed;
    std::vector<std::pair<edi::Uuid, edi::Position>> teleported;

    [[nodiscard]] std::optional<edi::PlayerRef> find_online(std::string_view name) const override
    {
        for (const edi::PlayerRef &player : players) {
            if (player.name == name) {
                return player;
            }
        }
        return std::nullopt;
    }
    [[nodiscard]] std::optional<edi::PlayerRef> find_online(const edi::Uuid &uuid) const override
    {
        for (const edi::PlayerRef &player : players) {
            if (player.uuid == uuid) {
                return player;
            }
        }
        return std::nullopt;
    }
    [[nodiscard]] std::vector<edi::PlayerRef> online_players() const override { return players; }
    [[nodiscard]] std::optional<edi::Position> player_position(const edi::Uuid &uuid) const override
    {
        const auto it = positions.find(uuid);
        if (it != positions.end()) {
            return it->second;
        }
        edi::Position position;
        position.dimension = "overworld";
        position.pos = {0.0, 64.0, 0.0};
        return position;
    }
    [[nodiscard]] bool is_online(const edi::Uuid &uuid) const override
    {
        return online_all || online.count(uuid) != 0;
    }
    [[nodiscard]] bool is_dead(const edi::Uuid &) const override { return dead; }

    edi::Status teleport(const edi::Uuid &uuid, const edi::Position &destination, edi::TeleportCause) override
    {
        ++teleport_calls;
        teleported.emplace_back(uuid, destination);
        return edi::Status::success();
    }
    [[nodiscard]] edi::Outcome<edi::Position> resolve_safe(const edi::Position &position) override
    {
        return {edi::Status::success(), position};
    }
    bool kill_player(const edi::Uuid &uuid) override
    {
        ++kill_calls;
        killed.push_back(uuid);
        return kill_result;
    }

    [[nodiscard]] edi::Outcome<int> give_item(const edi::Uuid &, std::string_view, int, int, std::string_view,
                                              const std::vector<std::string> &) override
    {
        ++give_calls;
        return {edi::Status::success(), 0};
    }
    [[nodiscard]] edi::Outcome<int> remove_item(const edi::Uuid &, std::string_view, int, int) override
    {
        ++remove_calls;
        return {edi::Status::success(), 1};
    }
    [[nodiscard]] edi::Outcome<int> count_item(const edi::Uuid &, std::string_view) override
    {
        ++count_calls;
        return {edi::Status::success(), 1};
    }
    [[nodiscard]] edi::Outcome<bool> can_add_item(const edi::Uuid &, std::string_view, int, int) override
    {
        ++can_add_calls;
        return {edi::Status::success(), true};
    }
};

class FakeRegistrar final : public edi::ICommandRegistrar {
public:
    std::unordered_map<std::string, edi::CommandHandler> handlers;

    void bind(std::string_view command_name, edi::CommandHandler handler) override
    {
        handlers[std::string(command_name)] = std::move(handler);
    }
    [[nodiscard]] bool is_bound(std::string_view command_name) const override
    {
        return handlers.count(std::string(command_name)) != 0;
    }
};

class FakeAccounts final : public edi::IAccountRepository {
public:
    edi::Money balance{0};
    bool present{true};

    [[nodiscard]] edi::Outcome<edi::AccountRecord> get_or_create(const edi::PlayerRef &player,
                                                                 edi::Money starting_balance) override
    {
        edi::AccountRecord record;
        record.uuid = player.uuid;
        record.name = player.name;
        record.balance = starting_balance;
        return {edi::Status::success(), record};
    }
    [[nodiscard]] edi::Outcome<edi::AccountRecord> get(const edi::Uuid &uuid) override
    {
        if (!present) {
            return {edi::Status::failure(edi::StatusCode::not_found), {}};
        }
        edi::AccountRecord record;
        record.uuid = uuid;
        record.name = "Steve";
        record.balance = balance;
        return {edi::Status::success(), record};
    }
    [[nodiscard]] edi::Outcome<edi::AccountRecord> get_by_name(std::string_view name) override
    {
        edi::AccountRecord record;
        record.name = std::string(name);
        record.balance = balance;
        return {edi::Status::success(), record};
    }
    [[nodiscard]] edi::Outcome<edi::Money> apply_delta(const edi::Uuid &, edi::Money delta, std::string_view,
                                                       std::string_view, std::string_view, std::string_view) override
    {
        return {edi::Status::success(), delta};
    }
    edi::Status transfer(const edi::Uuid &, const edi::Uuid &, edi::Money, std::string_view,
                         std::string_view) override
    {
        return edi::Status::success();
    }
    edi::Status set_balance(const edi::Uuid &, edi::Money, std::string_view, std::string_view,
                            std::string_view) override
    {
        return edi::Status::success();
    }
    [[nodiscard]] edi::Outcome<std::vector<edi::BalanceEntry>> top_balances(int, int) override
    {
        return {edi::Status::success(), {}};
    }
    [[nodiscard]] edi::Outcome<int> count_accounts() override { return {edi::Status::success(), 1}; }
    edi::Status touch_login(const edi::Uuid &, std::string_view, std::string_view, edi::Timestamp) override
    {
        return edi::Status::success();
    }
};

class FakeCooldowns final : public edi::ICooldownService {
public:
    [[nodiscard]] std::int64_t remaining_ms(const edi::Uuid &, std::string_view) override { return 0; }
    void set(const edi::Uuid &, std::string_view, std::uint32_t) override {}
    void clear(const edi::Uuid &) override {}
    [[nodiscard]] bool is_warming_up(const edi::Uuid &) override { return false; }
    edi::Status begin_warmup(const edi::PlayerRef &, const edi::Position &, std::uint32_t,
                             std::function<void()>) override
    {
        return edi::Status::success();
    }
    void cancel_warmup(const edi::Uuid &, std::string_view) override {}
};

// --- minimal repository stand-ins (only needed to build a ModuleContext) -----

class NullDatabase final : public edi::IDatabase {
public:
    edi::Status open(std::string_view) override { return edi::Status::success(); }
    void close() override {}
    [[nodiscard]] bool is_open() const override { return true; }
    [[nodiscard]] int schema_version() const override { return edi::kSchemaVersion; }
    edi::Status transaction(const std::function<edi::Status()> &body) override
    {
        return body ? body() : edi::Status::success();
    }
    [[nodiscard]] edi::Status integrity_check() override { return edi::Status::success(); }
    [[nodiscard]] edi::Status checkpoint() override { return edi::Status::success(); }
    [[nodiscard]] edi::Status backup_to(std::string_view) override { return edi::Status::success(); }
    [[nodiscard]] std::string last_error() const override { return {}; }
};

class NullHomes final : public edi::IHomeRepository {
public:
    std::vector<edi::HomeRecord> records;

    [[nodiscard]] edi::Outcome<std::vector<edi::HomeRecord>> list(const edi::Uuid &owner) override
    {
        std::vector<edi::HomeRecord> matches;
        for (const edi::HomeRecord &home : records) {
            if (home.owner_uuid == owner) {
                matches.push_back(home);
            }
        }
        return {edi::Status::success(), matches};
    }
    [[nodiscard]] edi::Outcome<edi::HomeRecord> get(const edi::Uuid &owner, std::string_view name) override
    {
        for (const edi::HomeRecord &home : records) {
            if (home.owner_uuid == owner && home.name == name) {
                return {edi::Status::success(), home};
            }
        }
        return {edi::Status::failure(edi::StatusCode::not_found, "home not found"), {}};
    }
    [[nodiscard]] edi::Outcome<int> count(const edi::Uuid &owner) override
    {
        int counted = 0;
        for (const edi::HomeRecord &home : records) {
            if (home.owner_uuid == owner) {
                ++counted;
            }
        }
        return {edi::Status::success(), counted};
    }
    edi::Status upsert(const edi::HomeRecord &home) override
    {
        for (edi::HomeRecord &existing : records) {
            if (existing.owner_uuid == home.owner_uuid && existing.name == home.name) {
                existing = home;
                return edi::Status::success();
            }
        }
        records.push_back(home);
        return edi::Status::success();
    }
    edi::Status erase(const edi::Uuid &owner, std::string_view name) override
    {
        records.erase(std::remove_if(records.begin(), records.end(),
                                     [&](const edi::HomeRecord &home) {
                                         return home.owner_uuid == owner && home.name == name;
                                     }),
                      records.end());
        return edi::Status::success();
    }
    edi::Status erase_all(const edi::Uuid &owner) override
    {
        records.erase(std::remove_if(records.begin(), records.end(),
                                     [&](const edi::HomeRecord &home) { return home.owner_uuid == owner; }),
                      records.end());
        return edi::Status::success();
    }
};

class NullWarps final : public edi::IWarpRepository {
public:
    std::vector<edi::WarpRecord> records;

    [[nodiscard]] edi::Outcome<std::vector<edi::WarpRecord>> list() override
    {
        return {edi::Status::success(), records};
    }
    [[nodiscard]] edi::Outcome<edi::WarpRecord> get(std::string_view name) override
    {
        for (const edi::WarpRecord &warp : records) {
            if (warp.name == name) {
                return {edi::Status::success(), warp};
            }
        }
        return {edi::Status::failure(edi::StatusCode::not_found, "warp not found"), {}};
    }
    edi::Status upsert(const edi::WarpRecord &warp) override
    {
        for (edi::WarpRecord &existing : records) {
            if (existing.name == warp.name) {
                existing = warp;
                return edi::Status::success();
            }
        }
        records.push_back(warp);
        return edi::Status::success();
    }
    edi::Status erase(std::string_view name) override
    {
        records.erase(std::remove_if(records.begin(), records.end(),
                                     [&](const edi::WarpRecord &warp) { return warp.name == name; }),
                      records.end());
        return edi::Status::success();
    }
};

class NullTransactions final : public edi::ITransactionLog {
public:
    std::vector<edi::TransactionRecord> records;

    [[nodiscard]] edi::Outcome<std::vector<edi::TransactionRecord>> list(const edi::Uuid &uuid, int limit,
                                                                          int offset) override
    {
        std::vector<edi::TransactionRecord> matches;
        for (const edi::TransactionRecord &record : records) {
            if (record.uuid == uuid) {
                matches.push_back(record);
            }
        }
        if (limit <= 0) {
            return {edi::Status::success(), matches};
        }
        const std::size_t begin = static_cast<std::size_t>(std::max(0, offset));
        if (begin >= matches.size()) {
            return {edi::Status::success(), {}};
        }
        const std::size_t end = std::min(matches.size(), begin + static_cast<std::size_t>(limit));
        return {edi::Status::success(),
                std::vector<edi::TransactionRecord>(matches.begin() + static_cast<std::ptrdiff_t>(begin),
                                                    matches.begin() + static_cast<std::ptrdiff_t>(end))};
    }
    edi::Status append(const edi::TransactionRecord &record) override
    {
        records.push_back(record);
        return edi::Status::success();
    }
    [[nodiscard]] edi::Outcome<int> purge_before(edi::Timestamp) override { return {edi::Status::success(), 0}; }
};

class NullDeaths final : public edi::IDeathRepository {
public:
    edi::Status record(const edi::DeathRecord &) override { return edi::Status::success(); }
    [[nodiscard]] edi::Outcome<edi::DeathRecord> last_death(const edi::Uuid &) override
    {
        return {edi::Status::failure(edi::StatusCode::not_found), {}};
    }
    [[nodiscard]] edi::Outcome<std::vector<edi::DeathRecord>> list(const edi::Uuid &, int) override
    {
        return {edi::Status::success(), {}};
    }
};

class NullPlayerState final : public edi::IPlayerStateRepository {
public:
    std::optional<edi::PlayerStateRecord> stored;

    [[nodiscard]] edi::Outcome<edi::PlayerStateRecord> get(const edi::Uuid &uuid) override
    {
        if (!stored || stored->uuid != uuid) {
            return {edi::Status::failure(edi::StatusCode::not_found), {}};
        }
        return {edi::Status::success(), *stored};
    }
    edi::Status record_back(const edi::PlayerStateRecord &state) override
    {
        stored = state;
        return edi::Status::success();
    }
    edi::Status erase(const edi::Uuid &) override
    {
        stored.reset();
        return edi::Status::success();
    }
};

class NullShop final : public edi::IShopRepository {
public:
    [[nodiscard]] edi::Outcome<std::optional<edi::ShopStockRecord>> get_stock(std::string_view) override
    {
        return {edi::Status::success(), std::nullopt};
    }
    edi::Status set_stock(std::string_view, int) override { return edi::Status::success(); }
    [[nodiscard]] edi::Outcome<int> try_consume(std::string_view, int) override
    {
        return {edi::Status::success(), 0};
    }
    [[nodiscard]] edi::Outcome<int> increase(std::string_view, int, int) override
    {
        return {edi::Status::success(), 0};
    }
    edi::Status append_ledger(const edi::ShopLedgerRecord &) override { return edi::Status::success(); }
    [[nodiscard]] edi::Outcome<std::vector<edi::ShopLedgerRecord>> list_ledger(const edi::Uuid &, int) override
    {
        return {edi::Status::success(), {}};
    }
};

class NullAudit final : public edi::IAuditLog {
public:
    edi::Status append(std::string_view, std::string_view, std::string_view, std::string_view,
                       edi::Timestamp) override
    {
        return edi::Status::success();
    }
    [[nodiscard]] edi::Outcome<std::vector<std::string>> list(int) override
    {
        return {edi::Status::success(), {}};
    }
};

}  // namespace menutest