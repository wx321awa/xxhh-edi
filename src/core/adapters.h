// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Endstone-bound adapters implemented by the core. Private to src/ (they are
// the only translation units allowed to include Endstone SDK headers).

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "edi/core/internal/runtime.h"
#include "edi/core/internal/util.h"

#include "endstone/actor/actor.h"
#include "endstone/command/command_sender.h"
#include "endstone/command/console_command_sender.h"
#include "endstone/inventory/item_factory.h"
#include "endstone/inventory/player_inventory.h"
#include "endstone/level/dimension.h"
#include "endstone/level/location.h"
#include "endstone/player.h"
#include "endstone/plugin/plugin.h"
#include "endstone/scheduler/scheduler.h"
#include "endstone/server.h"
#include "endstone/util/uuid.h"

namespace edi {

/// Convert an Endstone location into the contract Position.
[[nodiscard]] inline Position to_position(const endstone::Location &location)
{
    Position position;
    position.dimension = location.getDimension().getName();
    position.pos.x = location.getX();
    position.pos.y = location.getY();
    position.pos.z = location.getZ();
    position.rot.yaw = location.getYaw();
    position.rot.pitch = location.getPitch();
    return position;
}

[[nodiscard]] inline bool to_endstone_uuid(std::string_view uuid, endstone::UUID &out)
{
    std::uint8_t bytes[16] = {};
    if (!uuid_from_string(uuid, bytes)) {
        return false;
    }
    for (std::size_t i = 0; i < 16; ++i) {
        out.data[i] = bytes[i];
    }
    return true;
}

[[nodiscard]] inline std::string from_endstone_uuid(const endstone::UUID &uuid)
{
    return uuid_to_string(uuid.data);
}

class EndstoneLogger final : public ILogger {
public:
    explicit EndstoneLogger(endstone::Logger &logger) : logger_(logger) {}

    void log(LogLevel level, std::string_view message) override;

private:
    endstone::Logger &logger_;
};

class EndstoneSender final : public ISender {
public:
    explicit EndstoneSender(endstone::CommandSender &sender) : sender_(sender) {}

    [[nodiscard]] SenderKind kind() const override;
    [[nodiscard]] bool is_player() const override { return sender_.asPlayer() != nullptr; }
    [[nodiscard]] bool is_console() const override { return sender_.asConsole() != nullptr; }
    [[nodiscard]] std::string name() const override { return sender_.getName(); }
    [[nodiscard]] Uuid uuid() const override;
    [[nodiscard]] endstone::Player *as_player() const override { return sender_.asPlayer(); }
    [[nodiscard]] bool has_permission(std::string_view node) const override
    {
        return sender_.hasPermission(std::string(node));
    }
    void send_message(std::string_view text) const override;
    void send_error(std::string_view text) const override;

private:
    endstone::CommandSender &sender_;
};

class EndstoneScheduler final : public ITaskScheduler {
public:
    EndstoneScheduler(endstone::Plugin &plugin, endstone::Server &server) : plugin_(plugin), server_(server) {}

    TaskToken run_later(std::uint32_t delay_ms, std::function<void()> task) override;
    TaskToken run_timer(std::uint32_t delay_ms, std::uint32_t period_ms, std::function<void()> task) override;
    TaskToken run_async(std::function<void()> task) override;
    void cancel(TaskToken token) override;
    [[nodiscard]] bool is_primary_thread() const override { return server_.isPrimaryThread(); }

private:
    [[nodiscard]] static std::uint64_t to_ticks(std::uint32_t milliseconds);

    endstone::Plugin &plugin_;
    endstone::Server &server_;
};

class EndstonePermissions final : public IPermissionService {
public:
    explicit EndstonePermissions(endstone::Server &server) : server_(server) {}

    [[nodiscard]] bool has(const Uuid &player_uuid, std::string_view node) const override;
    [[nodiscard]] bool console_has(std::string_view node) const override;

private:
    endstone::Server &server_;
};

class EndstoneWorldAccess final : public IWorldAccess {
public:
    EndstoneWorldAccess(endstone::Server &server, IPlayerStateRepository &state, ILogger &log)
        : server_(server), state_(state), log_(log)
    {
    }

    [[nodiscard]] std::optional<PlayerRef> find_online(std::string_view name) const override;
    [[nodiscard]] std::optional<PlayerRef> find_online(const Uuid &uuid) const override;
    [[nodiscard]] std::vector<PlayerRef> online_players() const override;
    [[nodiscard]] std::optional<Position> player_position(const Uuid &uuid) const override;
    [[nodiscard]] bool is_online(const Uuid &uuid) const override;
    [[nodiscard]] bool is_dead(const Uuid &uuid) const override;

    Status teleport(const Uuid &uuid, const Position &destination, TeleportCause cause) override;
    [[nodiscard]] Outcome<Position> resolve_safe(const Position &position) override;
    bool kill_player(const Uuid &uuid) override;

    [[nodiscard]] Outcome<int> give_item(const Uuid &uuid, std::string_view item_type, int amount, int data,
                                         std::string_view display_name,
                                         const std::vector<std::string> &lore) override;
    [[nodiscard]] Outcome<int> remove_item(const Uuid &uuid, std::string_view item_type, int amount, int data) override;
    [[nodiscard]] Outcome<int> count_item(const Uuid &uuid, std::string_view item_type) override;
    [[nodiscard]] Outcome<bool> can_add_item(const Uuid &uuid, std::string_view item_type, int amount,
                                             int data) override;

private:
    [[nodiscard]] endstone::Player *player(const Uuid &uuid) const;
    [[nodiscard]] endstone::Dimension *dimension(std::string_view name) const;
    [[nodiscard]] static bool unsafe_block(const endstone::Block *block);
    [[nodiscard]] std::optional<endstone::ItemStack> build_item(std::string_view item_type, int amount, int data,
                                                                std::string_view display_name,
                                                                const std::vector<std::string> &lore) const;

    endstone::Server &server_;
    IPlayerStateRepository &state_;
    ILogger &log_;
};

class EndstoneFormService final : public IFormService {
public:
    EndstoneFormService(endstone::Server &server, IClock &clock, ILogger &log)
        : server_(server), clock_(clock), log_(log)
    {
    }

    Status open(const Uuid &player_uuid, const FormModel &form, FormSubmitHandler on_submit) override;
    void close(const Uuid &player_uuid) override;
    void forget(const Uuid &player_uuid) override;
    void forget_all();
    [[nodiscard]] std::vector<std::string> parse_modal_values(std::string_view json_array,
                                                              bool &valid) const override;

private:
    struct Session {
        std::uint64_t request_id{0};
        Uuid uuid{};
        FormModel model{};
        FormSubmitHandler handler{};
        std::vector<std::string> button_actions{};
        std::vector<bool> button_enabled{};
        Timestamp expires_at{0};
    };

    void handle_submit(const Uuid &uuid, std::uint64_t request_id, int selection);
    void handle_modal_submit(const Uuid &uuid, std::uint64_t request_id, const std::string &json_array);
    /// Set by forget_all(): no new form may open while the plugin tears down,
    /// and close callbacks must not resurrect a session.
    bool closing_{false};
    void handle_close(const Uuid &uuid, std::uint64_t request_id);

    endstone::Server &server_;
    IClock &clock_;
    ILogger &log_;
    std::uint64_t next_request_id_{0};
    std::unordered_map<std::string, Session> sessions_;
};

class EndstoneEventBus final : public IEventRegistrar {
public:
    EndstoneEventBus(endstone::Plugin &plugin, EventHub &hub, ILogger &log) : plugin_(plugin), hub_(hub), log_(log)
    {
        register_listeners();
    }

    EventToken subscribe_join(std::function<void(const JoinEvent &)> handler) override;
    EventToken subscribe_quit(std::function<void(const QuitEvent &)> handler) override;
    EventToken subscribe_death(std::function<void(const DeathEvent &)> handler) override;
    EventToken subscribe_teleport(std::function<void(const TeleportEvent &)> handler) override;
    EventToken subscribe_move(std::function<void(const MoveEvent &)> handler) override;
    EventToken subscribe_interact(std::function<void(const InteractEvent &)> handler) override;
    void unsubscribe(EventToken token) override;

private:
    void register_listeners();

    endstone::Plugin &plugin_;
    EventHub &hub_;
    ILogger &log_;
};

}  // namespace edi