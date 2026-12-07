// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Fixtures for the teleport / home / suicide unit tests: a temp SQLite database
// with the real core repositories, a scriptable world, a recording message
// service backed by the real built-in translations, a form service that can
// "click" buttons, and the real command/cooldown/event/menu services so the
// tests exercise the same dispatch path the server uses.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "edi/core/internal/runtime.h"
#include "edi/core/internal/util.h"
#include "edi/core/internal/module_catalog.h"

#include "test_support.h"

namespace teleporttest {

inline constexpr char kUuidAlice[] = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
inline constexpr char kUuidBob[] = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
inline constexpr char kUuidCarol[] = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";

[[nodiscard]] inline edi::PlayerRef make_player(const char *uuid, std::string name)
{
    edi::PlayerRef player;
    player.uuid = uuid;
    player.name = std::move(name);
    return player;
}

[[nodiscard]] inline edi::Position make_position(std::string dimension, double x, double y, double z)
{
    edi::Position position;
    position.dimension = std::move(dimension);
    position.pos.x = x;
    position.pos.y = y;
    position.pos.z = z;
    return position;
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

struct TeleportCall {
    edi::Uuid uuid;
    edi::Position destination;
    edi::TeleportCause cause{edi::TeleportCause::command};
};

/// Scriptable world: positions are absolute, resolve_safe() always reports a
/// highest block plus one free feet/head block, and every teleport is recorded.
class FakeWorld final : public edi::IWorldAccess {
public:
    std::vector<edi::PlayerRef> online;
    std::unordered_map<edi::Uuid, edi::Position> positions;
    std::unordered_set<edi::Uuid> dead;
    std::unordered_map<std::string, int> highest_y;
    std::vector<edi::Position> safe_queries;
    std::vector<TeleportCall> teleports;
    std::vector<edi::Uuid> kills;
    bool safe_fails{false};
    bool teleport_fails{false};
    bool kill_fails{false};

    void add_player(const edi::PlayerRef &player, const edi::Position &position)
    {
        online.push_back(player);
        positions[player.uuid] = position;
        dead.erase(player.uuid);
    }

    void remove_player(const edi::Uuid &uuid)
    {
        online.erase(std::remove_if(online.begin(), online.end(),
                                    [&uuid](const edi::PlayerRef &player) { return player.uuid == uuid; }),
                     online.end());
        positions.erase(uuid);
    }

    [[nodiscard]] std::optional<edi::PlayerRef> find_online(std::string_view name) const override
    {
        for (const edi::PlayerRef &player : online) {
            if (make_same_name(player.name, name)) {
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

    [[nodiscard]] std::optional<edi::Position> player_position(const edi::Uuid &uuid) const override
    {
        const auto it = positions.find(uuid);
        return it == positions.end() ? std::nullopt : std::optional<edi::Position>(it->second);
    }

    [[nodiscard]] bool is_online(const edi::Uuid &uuid) const override
    {
        return positions.count(uuid) != 0;
    }

    [[nodiscard]] bool is_dead(const edi::Uuid &uuid) const override { return dead.count(uuid) != 0; }

    edi::Status teleport(const edi::Uuid &uuid, const edi::Position &destination,
                         edi::TeleportCause cause) override
    {
        if (teleport_fails || !is_online(uuid)) {
            return edi::Status::failure(edi::StatusCode::not_available, "teleport rejected by the fake world");
        }
        teleports.push_back(TeleportCall{uuid, destination, cause});
        positions[uuid] = destination;
        return edi::Status::success();
    }

    [[nodiscard]] edi::Outcome<edi::Position> resolve_safe(const edi::Position &position) override
    {
        safe_queries.push_back(position);
        edi::Outcome<edi::Position> out;
        if (safe_fails) {
            out.status = edi::Status::failure(edi::StatusCode::not_available, "no safe landing");
            return out;
        }
        edi::Position safe = position;
        const std::string dimension = edi::normalize_dimension(position.dimension);
        const auto highest = highest_y.find(dimension);
        const int top = highest == highest_y.end() ? 64 : highest->second;
        safe.pos.x = std::floor(position.pos.x) + 0.5;
        safe.pos.y = static_cast<double>(top) + 1.0;
        safe.pos.z = std::floor(position.pos.z) + 0.5;
        out.value = safe;
        out.status = edi::Status::success();
        return out;
    }

    bool kill_player(const edi::Uuid &uuid) override
    {
        if (kill_fails) {
            return false;
        }
        kills.push_back(uuid);
        dead.insert(uuid);
        return true;
    }

    [[nodiscard]] edi::Outcome<int> give_item(const edi::Uuid &, std::string_view, int, int, std::string_view,
                                              const std::vector<std::string> &) override
    {
        edi::Outcome<int> out;
        out.status = edi::Status::failure(edi::StatusCode::not_available, "no inventory in tests");
        return out;
    }

    [[nodiscard]] edi::Outcome<int> remove_item(const edi::Uuid &, std::string_view, int, int) override
    {
        edi::Outcome<int> out;
        out.status = edi::Status::failure(edi::StatusCode::not_available, "no inventory in tests");
        return out;
    }

    [[nodiscard]] edi::Outcome<int> count_item(const edi::Uuid &, std::string_view) override
    {
        edi::Outcome<int> out;
        out.value = 0;
        out.status = edi::Status::success();
        return out;
    }

    [[nodiscard]] edi::Outcome<bool> can_add_item(const edi::Uuid &, std::string_view, int, int) override
    {
        edi::Outcome<bool> out;
        out.value = false;
        out.status = edi::Status::failure(edi::StatusCode::not_available, "no inventory in tests");
        return out;
    }

    // helper defined out of line below to keep the class readable
    [[nodiscard]] static bool make_same_name(std::string_view left, std::string_view right);
};

inline bool FakeWorld::make_same_name(std::string_view left, std::string_view right)
{
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        const char a = left[i];
        const char b = right[i];
        const char al = (a >= 'A' && a <= 'Z') ? static_cast<char>(a - 'A' + 'a') : a;
        const char bl = (b >= 'A' && b <= 'Z') ? static_cast<char>(b - 'A' + 'a') : b;
        if (al != bl) {
            return false;
        }
    }
    return true;
}

/// Message service backed by the real built-in translations; records every line.
class FakeMessages final : public edi::IMessageService {
public:
    struct Line {
        bool error{false};
        std::string text{};
    };

    std::unordered_map<edi::Uuid, std::vector<Line>> inbox;
    std::vector<std::string> console;
    std::vector<std::string> console_errors;

    FakeMessages() : impl_(log_, config_) { impl_.load_builtin_locales(); }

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

    void clear()
    {
        inbox.clear();
        console.clear();
        console_errors.clear();
    }

private:
    editest::NullLogger log_;
    edi::MessagesConfig config_;
    edi::MessageService impl_;
};

/// Records every opened form per player and lets a test submit a button, a
/// MessageForm index, or a close exactly like the core adapter would.
class FakeForms final : public edi::IFormService {
public:
    struct Session {
        edi::Uuid uuid;
        edi::FormModel model;
        edi::FormSubmitHandler handler;
        std::uint64_t request_id{0};
    };

    std::vector<Session> history;
    std::unordered_map<edi::Uuid, std::size_t> active;
    std::uint64_t next_id{0};

    edi::Status open(const edi::Uuid &player_uuid, const edi::FormModel &form,
                     edi::FormSubmitHandler on_submit) override
    {
        active.erase(player_uuid);
        history.push_back(Session{player_uuid, form, std::move(on_submit), ++next_id});
        active[player_uuid] = history.size() - 1;
        return edi::Status::success();
    }

    void close(const edi::Uuid &player_uuid) override { active.erase(player_uuid); }

    void forget(const edi::Uuid &player_uuid) override { active.erase(player_uuid); }

    [[nodiscard]] std::vector<std::string> parse_modal_values(std::string_view json_array,
                                                              bool &valid) const override
    {
        std::vector<std::string> values;
        valid = edi::parse_scalar_json_array(json_array, values);
        return values;
    }

    [[nodiscard]] bool has_active(const edi::Uuid &uuid) const { return active.count(uuid) != 0; }

    [[nodiscard]] const edi::FormModel *current_model(const edi::Uuid &uuid) const
    {
        const auto it = active.find(uuid);
        return it == active.end() ? nullptr : &history[it->second].model;
    }

    [[nodiscard]] std::size_t open_count() const { return history.size(); }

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
        int counter = 0;
        for (const edi::FormControl &control : model.controls) {
            const auto *button = std::get_if<edi::FormButton>(&control);
            if (button == nullptr) {
                continue;
            }
            if (std::string_view(button->action) == action) {
                button_index = counter;
                break;
            }
            ++counter;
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
        response.values_valid = true;
        if (handler) {
            handler(response);
        }
    }

    /// Submit a ModalForm response (values in control order).
    void submit_modal(const edi::Uuid &uuid, std::vector<std::string> values)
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
        response.values = std::move(values);
        response.values_valid = true;
        if (handler) {
            handler(response);
        }
    }

    void submit_closed(const edi::Uuid &uuid)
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
        response.values_valid = true;
        if (handler) {
            handler(response);
        }
    }

    void clear()
    {
        history.clear();
        active.clear();
    }
};

/// One database, the real repositories and services, the fake world/forms and
/// the three modules under test. Member order keeps the modules destroyed before
/// the services they reference.
class TestEnv {
public:
    explicit TestEnv(std::string_view file = "teleport.db")
    {
        const edi::Status status = db.open(temp.file(file).string());
        if (!status) {
            throw std::runtime_error("cannot open test database: " + status.message);
        }
        events.set_logger(&log);
        config.teleport.warmup_seconds = 0;
        config.homes.warmup_seconds = 0;
        config.warps.warmup_seconds = 0;
        config.teleport.spawn_cooldown_seconds = 60;
        config.teleport.tpa_cooldown_seconds = 60;
        config.teleport.back_cooldown_seconds = 10;
        config.homes.cooldown_seconds = 30;
        config.warps.cooldown_seconds = 30;
    }

    ~TestEnv()
    {
        shutdown_modules();
        cooldowns.clear_all();
    }

    TestEnv(const TestEnv &) = delete;
    TestEnv &operator=(const TestEnv &) = delete;

    void enable_modules()
    {
        modules = edi::instantiate_modules(config);
        edi::ModuleContext context{config,
                                   log,
                                   clock,
                                   db,
                                   homes_repo,
                                   warps_repo,
                                   accounts,
                                   transactions,
                                   deaths,
                                   player_state,
                                   shop_repo,
                                   audit,
                                   commands,
                                   events,
                                   forms,
                                   messages,
                                   cooldowns,
                                   scheduler,
                                   world,
                                   permissions,
                                   menu};
        for (std::unique_ptr<edi::IModule> &module : modules) {
            const edi::Status status = module->initialize(context);
            if (!status) {
                throw std::runtime_error("module " + std::string(module->name()) + " failed: " + status.message);
            }
        }
        enabled_ = true;
    }

    void shutdown_modules()
    {
        if (!enabled_) {
            return;
        }
        for (auto it = modules.rbegin(); it != modules.rend(); ++it) {
            (*it)->shutdown();
        }
        modules.clear();
        enabled_ = false;
    }

    [[nodiscard]] edi::IModule *module(edi::ModuleId id) const
    {
        for (const std::unique_ptr<edi::IModule> &module : modules) {
            if (module->id() == id) {
                return module.get();
            }
        }
        return nullptr;
    }

    [[nodiscard]] bool dispatch(std::string_view command, edi::ISender &sender,
                                const std::vector<std::string> &args)
    {
        return commands.dispatch(command, sender, args, permissions, cooldowns, messages);
    }

    void add_player(const edi::PlayerRef &player, const edi::Position &position)
    {
        // Mirror the core PlayerJoinEvent: homes/player_state rows carry a FK to
        // players(uuid), so an account row must exist before any repository write.
        (void)accounts.get_or_create(player, 0);
        world.add_player(player, position);
    }

    [[nodiscard]] editest::FakeSender person(const edi::PlayerRef &player, bool allow_all = false)
    {
        editest::FakeSender sender;
        sender.kind_ = edi::SenderKind::player;
        sender.uuid_ = player.uuid;
        sender.name_ = player.name;
        sender.allowed_ = allow_all;
        return sender;
    }

    [[nodiscard]] editest::FakeSender console(bool allow_all = true)
    {
        editest::FakeSender sender;
        sender.kind_ = edi::SenderKind::console;
        sender.name_ = "CONSOLE";
        sender.allowed_ = allow_all;
        return sender;
    }

    TempDir temp;
    editest::NullLogger log;
    edi::StorageConfig storage;
    edi::SqliteDatabase db{log, storage};
    edi::Config config;
    editest::ManualClock clock;
    editest::FakeScheduler scheduler{clock};

    edi::HomeRepository homes_repo{db};
    edi::WarpRepository warps_repo{db};
    edi::AccountRepository accounts{db, false, edi::kMaxMoney};
    edi::TransactionLog transactions{db};
    edi::DeathRepository deaths{db};
    edi::PlayerStateRepository player_state{db};
    edi::ShopRepository shop_repo{db};
    edi::AuditLog audit{db};

    FakeWorld world;
    FakeMessages messages;
    FakeForms forms;
    editest::FakePermissions permissions;
    edi::CooldownService cooldowns{clock, scheduler};

    edi::CommandRegistry commands{log};
    edi::EventHub events;
    edi::MenuEntryRegistry menu;

    std::vector<std::unique_ptr<edi::IModule>> modules{};

private:
    bool enabled_{false};
};

[[nodiscard]] inline std::optional<edi::MenuEntry> find_menu_entry(edi::MenuEntryRegistry &registry,
                                                                  const edi::MenuContext &context,
                                                                  std::string_view id)
{
    for (const edi::MenuEntry &entry : registry.visible_entries(context)) {
        if (entry.id == id) {
            return entry;
        }
    }
    return std::nullopt;
}

[[nodiscard]] inline std::vector<std::string> button_actions(const edi::FormModel &model)
{
    std::vector<std::string> actions;
    for (const edi::FormControl &control : model.controls) {
        if (const auto *button = std::get_if<edi::FormButton>(&control)) {
            actions.push_back(button->action);
        }
    }
    return actions;
}

[[nodiscard]] inline bool has_button(const edi::FormModel &model, std::string_view action)
{
    for (const std::string &candidate : button_actions(model)) {
        if (candidate == action) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline bool has_label_containing(const edi::FormModel &model, std::string_view needle)
{
    for (const edi::FormControl &control : model.controls) {
        if (const auto *label = std::get_if<edi::FormLabel>(&control)) {
            if (label->text.find(needle) != std::string::npos) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace teleporttest