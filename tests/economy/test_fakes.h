// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Shared fixtures for the economy/shop tests: a temp database directory, an
// inventory-aware fake world, a recording message/form service and a TestEnv
// that wires the real SQLite repositories to the real service implementations.

#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "edi/core/internal/runtime.h"
#include "edi/core/internal/util.h"

#include "modules/economy/economy_service_impl.h"
#include "modules/shop/shop_service_impl.h"

#include "test_support.h"

namespace editest {

inline constexpr char kUuidAlice[] = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
inline constexpr char kUuidBob[] = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
inline constexpr char kUuidCarol[] = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";
inline constexpr char kUuidDave[] = "dddddddd-dddd-4ddd-8ddd-dddddddddddd";

[[nodiscard]] inline edi::PlayerRef make_player(const char *uuid, std::string name)
{
    edi::PlayerRef player;
    player.uuid = uuid;
    player.name = std::move(name);
    return player;
}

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

/// In-memory player/inventory world. Capacity is expressed in physical items.
class FakeWorldAccess final : public edi::IWorldAccess {
public:
    std::vector<edi::PlayerRef> online;
    std::unordered_map<std::string, int> capacity;
    std::unordered_map<std::string, std::unordered_map<std::string, int>> inventory;
    int force_leftover{0};
    bool fail_remove_item{false};

    void add_online(edi::PlayerRef player) { online.push_back(std::move(player)); }

    void add_items(const edi::Uuid &uuid, std::string_view item_type, int amount)
    {
        inventory[uuid][std::string(item_type)] += amount;
    }

    [[nodiscard]] int held(const edi::Uuid &uuid, std::string_view item_type) const
    {
        const auto player_it = inventory.find(uuid);
        if (player_it == inventory.end()) {
            return 0;
        }
        const auto item_it = player_it->second.find(std::string(item_type));
        return item_it == player_it->second.end() ? 0 : item_it->second;
    }

    [[nodiscard]] std::optional<edi::PlayerRef> find_online(std::string_view name) const override
    {
        for (const edi::PlayerRef &player : online) {
            if (player.name == name) {
                return player;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<edi::PlayerRef> find_online(const edi::Uuid &uuid) const override
    {
        for (const edi::PlayerRef &player : online) {
            if (player.uuid == uuid) {
                return player;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::vector<edi::PlayerRef> online_players() const override { return online; }

    [[nodiscard]] std::optional<edi::Position> player_position(const edi::Uuid &) const override
    {
        return edi::Position{};
    }

    [[nodiscard]] bool is_online(const edi::Uuid &uuid) const override
    {
        return find_online(uuid).has_value();
    }

    [[nodiscard]] bool is_dead(const edi::Uuid &) const override { return false; }

    edi::Status teleport(const edi::Uuid &, const edi::Position &, edi::TeleportCause) override
    {
        return edi::Status::failure(edi::StatusCode::not_available, "teleport is not available in tests");
    }

    [[nodiscard]] edi::Outcome<edi::Position> resolve_safe(const edi::Position &) override
    {
        edi::Outcome<edi::Position> out;
        out.status = edi::Status::failure(edi::StatusCode::not_available, "no world in tests");
        return out;
    }

    bool kill_player(const edi::Uuid &) override { return false; }

    [[nodiscard]] edi::Outcome<int> give_item(const edi::Uuid &uuid, std::string_view item_type, int amount, int,
                                              std::string_view, const std::vector<std::string> &) override
    {
        edi::Outcome<int> out;
        int &count = inventory[uuid][std::string(item_type)];
        int placeable = amount;
        if (force_leftover > 0) {
            out.value = std::min(amount, force_leftover);
            placeable = amount - out.value;
        }
        else {
            const int limit = capacity.count(uuid) != 0 ? capacity[uuid] : 1'000'000;
            placeable = std::min(amount, std::max(0, limit - count));
            out.value = amount - placeable;
        }
        count += placeable;
        out.status = edi::Status::success();
        return out;
    }

    [[nodiscard]] edi::Outcome<int> remove_item(const edi::Uuid &uuid, std::string_view item_type, int amount,
                                                int) override
    {
        edi::Outcome<int> out;
        if (fail_remove_item) {
            out.status = edi::Status::failure(edi::StatusCode::internal_error, "injected removal failure");
            return out;
        }
        int &count = inventory[uuid][std::string(item_type)];
        if (amount <= 0 || count < amount) {
            out.status = edi::Status::failure(edi::StatusCode::not_found, "not enough items");
            return out;
        }
        count -= amount;
        out.value = amount;
        out.status = edi::Status::success();
        return out;
    }

    [[nodiscard]] edi::Outcome<int> count_item(const edi::Uuid &uuid, std::string_view item_type) override
    {
        edi::Outcome<int> out;
        out.value = held(uuid, item_type);
        out.status = edi::Status::success();
        return out;
    }

    [[nodiscard]] edi::Outcome<bool> can_add_item(const edi::Uuid &uuid, std::string_view item_type, int amount,
                                                  int) override
    {
        edi::Outcome<bool> out;
        if (amount <= 0) {
            out.status = edi::Status::failure(edi::StatusCode::invalid_argument, "amount must be positive");
            return out;
        }
        const int limit = capacity.count(uuid) != 0 ? capacity[uuid] : 1'000'000;
        out.value = held(uuid, item_type) + amount <= limit;
        out.status = edi::Status::success();
        return out;
    }
};

/// Message service backed by the real built-in translations, recording every
/// line instead of talking to Endstone.
class FakeMessageService final : public edi::IMessageService {
public:
    struct Line {
        bool error{false};
        std::string text{};
    };

    std::unordered_map<edi::Uuid, std::vector<Line>> inbox;
    std::vector<std::string> console;
    std::vector<std::string> console_errors;

    FakeMessageService() : impl_(log_, config_) { impl_.load_builtin_locales(); }

    [[nodiscard]] std::string translate(std::string_view key, const edi::Placeholders &placeholders,
                                        std::string_view locale) const override
    {
        return impl_.translate(key, placeholders, locale.empty() ? std::string("en_US") : std::string(locale));
    }

    [[nodiscard]] std::string render(std::string_view template_text,
                                     const edi::Placeholders &placeholders) const override
    {
        return impl_.render(template_text, placeholders);
    }

    [[nodiscard]] std::string locale_of(const edi::Uuid &) const override { return "en_US"; }

    void send(const edi::Uuid &player_uuid, std::string_view key,
              const edi::Placeholders &placeholders = {}) override
    {
        inbox[player_uuid].push_back(Line{false, impl_.translate(key, placeholders, "en_US")});
    }

    void send_error(const edi::Uuid &player_uuid, std::string_view key,
                    const edi::Placeholders &placeholders = {}) override
    {
        inbox[player_uuid].push_back(Line{true, impl_.translate(key, placeholders, "en_US")});
    }

    void send_raw(const edi::Uuid &player_uuid, std::string_view text) override
    {
        inbox[player_uuid].push_back(Line{false, std::string(text)});
    }

    void broadcast(std::string_view key, const edi::Placeholders &placeholders = {}) override
    {
        console.push_back(impl_.translate(key, placeholders, "en_US"));
    }

    void send_console(std::string_view text) override { console.emplace_back(text); }
    void send_console_error(std::string_view text) override { console_errors.emplace_back(text); }

    [[nodiscard]] bool saw(const edi::Uuid &uuid, std::string_view needle) const
    {
        const auto it = inbox.find(uuid);
        if (it == inbox.end()) {
            return false;
        }
        for (const Line &line : it->second) {
            if (line.text.find(needle) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::string all_text(const edi::Uuid &uuid) const
    {
        std::string text;
        const auto it = inbox.find(uuid);
        if (it == inbox.end()) {
            return text;
        }
        for (const Line &line : it->second) {
            text += line.text;
            text.push_back('\n');
        }
        return text;
    }

    [[nodiscard]] std::size_t count(const edi::Uuid &uuid) const
    {
        const auto it = inbox.find(uuid);
        return it == inbox.end() ? 0 : it->second.size();
    }

    void clear() { inbox.clear(); }

private:
    NullLogger log_;
    edi::MessagesConfig config_;
    edi::MessageService impl_;
};

/// Records opened forms and lets tests "click" a button, exactly like the core
/// adapter resolves Endstone's selection index back to a button action.
class FakeFormService final : public edi::IFormService {
public:
    struct Session {
        edi::Uuid player;
        edi::FormModel form;
        edi::FormSubmitHandler handler;
    };

    std::vector<Session> sessions;

    edi::Status open(const edi::Uuid &player_uuid, const edi::FormModel &form,
                     edi::FormSubmitHandler on_submit) override
    {
        sessions.push_back(Session{player_uuid, form, std::move(on_submit)});
        return edi::Status::success();
    }

    void close(const edi::Uuid &) override {}
    void forget(const edi::Uuid &) override {}

    [[nodiscard]] std::vector<std::string> parse_modal_values(std::string_view json_array,
                                                              bool &valid) const override
    {
        std::vector<std::string> values;
        valid = edi::parse_scalar_json_array(json_array, values);
        return values;
    }

    [[nodiscard]] const Session *last() const { return sessions.empty() ? nullptr : &sessions.back(); }
    [[nodiscard]] std::size_t open_count() const { return sessions.size(); }
    void clear() { sessions.clear(); }

    [[nodiscard]] std::vector<std::string> button_actions() const
    {
        std::vector<std::string> actions;
        const Session *session = last();
        if (session == nullptr) {
            return actions;
        }
        for (const edi::FormControl &control : session->form.controls) {
            if (const auto *button = std::get_if<edi::FormButton>(&control)) {
                actions.push_back(button->action);
            }
        }
        return actions;
    }

    [[nodiscard]] bool has_button(std::string_view action) const
    {
        for (const std::string &candidate : button_actions()) {
            if (candidate == action) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::string button_text(std::string_view action) const
    {
        const Session *session = last();
        if (session == nullptr) {
            return {};
        }
        for (const edi::FormControl &control : session->form.controls) {
            if (const auto *button = std::get_if<edi::FormButton>(&control)) {
                if (std::string_view(button->action) == action) {
                    return button->text;
                }
            }
        }
        return {};
    }

    /// Pop the most recent form and invoke its handler with the button action.
    bool submit_action(std::string_view action)
    {
        if (sessions.empty()) {
            return false;
        }
        Session session = std::move(sessions.back());
        sessions.pop_back();
        int button_index = -1;
        int index = 0;
        for (const edi::FormControl &control : session.form.controls) {
            const auto *button = std::get_if<edi::FormButton>(&control);
            if (button == nullptr) {
                continue;
            }
            if (std::string_view(button->action) == action) {
                button_index = index;
                break;
            }
            ++index;
        }
        if (button_index < 0) {
            return false;
        }
        edi::FormResponse response;
        response.player_uuid = session.player;
        response.button_index = button_index;
        response.action = std::string(action);
        response.values_valid = true;
        response.closed = false;
        session.handler(response);
        return true;
    }

    bool submit_message(int which)
    {
        if (sessions.empty()) {
            return false;
        }
        Session session = std::move(sessions.back());
        sessions.pop_back();
        edi::FormResponse response;
        response.player_uuid = session.player;
        response.closed = false;
        response.values_valid = true;
        response.message_button = which;
        session.handler(response);
        return true;
    }

    bool submit_closed()
    {
        if (sessions.empty()) {
            return false;
        }
        Session session = std::move(sessions.back());
        sessions.pop_back();
        edi::FormResponse response;
        response.player_uuid = session.player;
        response.closed = true;
        response.button_index = -1;
        response.values_valid = true;
        session.handler(response);
        return true;
    }
};

class FakeCooldownService final : public edi::ICooldownService {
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

/// One database, real repositories, real services and fake Endstone-bound
/// services. Member order matters: services are destroyed before their deps.
class TestEnv {
public:
    explicit TestEnv(std::string_view file = "test.db")
    {
        const edi::Status status = db.open(temp.file(file).string());
        if (!status) {
            throw std::runtime_error("cannot open test database: " + status.message);
        }
        events.set_logger(&log);
        config.economy.starting_balance = 0;
        config.economy.currency_name = "Coins";
        config.messages.default_locale = "en_US";
        config.messages.use_player_locale = false;
        // The shop re-checks this node on every form action; grant it so the
        // GUI tests exercise the real path instead of the permission guard.
        permissions.nodes.insert("xxhh_edi.command.shop");
    }

    TempDir temp;
    NullLogger log;
    edi::StorageConfig storage;
    edi::SqliteDatabase db{log, storage};
    edi::Config config;
    ManualClock clock;

    edi::AccountRepository accounts{db, false, edi::kMaxMoney};
    edi::TransactionLog transactions{db};
    edi::AuditLog audit{db};
    edi::ShopRepository shop_repo{db};

    edi::HomeRepository homes{db};
    edi::WarpRepository warps{db};
    edi::DeathRepository deaths{db};
    edi::PlayerStateRepository player_state{db};

    FakeWorldAccess world;
    FakeMessageService messages;
    FakeFormService forms;
    FakePermissions permissions;
    FakeCooldownService cooldowns;

    edi::CommandRegistry commands{log};
    edi::EventHub events;
    edi::MenuEntryRegistry menu;
    FakeScheduler scheduler{clock};

    edi::EconomyService economy{db, accounts, audit, world, messages, clock, config};
    edi::ShopService shop{db, shop_repo, accounts, audit, world, forms, messages, permissions, log, clock, config};
};

/// Seed an account at an exact opening balance without writing a ledger row.
[[nodiscard]] inline bool seed_account(edi::IAccountRepository &accounts, const edi::PlayerRef &player,
                                       edi::Money opening)
{
    return accounts.get_or_create(player, opening).ok();
}

}  // namespace editest