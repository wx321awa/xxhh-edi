// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Cross-cutting services provided by the core module to every module:
// scheduler, world/player access, permissions, cooldowns/warmups and the menu
// entry registry.
//
// Threading rules are part of the contract:
//  - ITaskScheduler::run_later / run_timer callbacks run on the primary thread.
//  - ITaskScheduler::run_async callbacks run on a worker thread and must NEVER
//    touch IWorldAccess, IFormService, IMessageService, repositories or any
//    other Endstone-backed service.
// Header-only: standard library + edi headers only.

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "edi/core/contract.h"
#include "edi/core/form.h"
#include "edi/core/messaging.h"
#include "edi/core/types.h"

namespace edi {

using TaskToken = std::uint64_t;

class ITaskScheduler {
public:
    virtual ~ITaskScheduler() = default;

    /// Run once on the primary thread after `delay_ms`.
    virtual TaskToken run_later(std::uint32_t delay_ms, std::function<void()> task) = 0;

    /// Run on the primary thread every `period_ms`, first after `delay_ms`.
    virtual TaskToken run_timer(std::uint32_t delay_ms, std::uint32_t period_ms, std::function<void()> task) = 0;

    /// Run once on a worker thread. The task must not touch any Endstone API.
    virtual TaskToken run_async(std::function<void()> task) = 0;

    virtual void cancel(TaskToken token) = 0;

    [[nodiscard]] virtual bool is_primary_thread() const = 0;
};

enum class TeleportCause : std::uint8_t {
    command = 0,
    menu,
    tpa,
    back,
    spawn,
    warp,
    home,
    admin,
    plugin,
};

class IWorldAccess {
public:
    virtual ~IWorldAccess() = default;

    // --- players -----------------------------------------------------------
    [[nodiscard]] virtual std::optional<PlayerRef> find_online(std::string_view name) const = 0;
    [[nodiscard]] virtual std::optional<PlayerRef> find_online(const Uuid &uuid) const = 0;
    [[nodiscard]] virtual std::vector<PlayerRef> online_players() const = 0;
    [[nodiscard]] virtual std::optional<Position> player_position(const Uuid &uuid) const = 0;
    [[nodiscard]] virtual bool is_online(const Uuid &uuid) const = 0;
    [[nodiscard]] virtual bool is_dead(const Uuid &uuid) const = 0;

    // --- teleporting -------------------------------------------------------
    /// Teleport, clamped to a safe landing position. Records the previous
    /// location for /back unless cause == TeleportCause::back. Emits the normal
    /// Endstone teleport event chain.
    virtual Status teleport(const Uuid &uuid, const Position &destination, TeleportCause cause) = 0;

    /// Resolve a safe standing position near the supplied coordinates:
    /// highest solid block + 1, never inside liquid/lava/fire. Returns nullopt
    /// when no safe landing exists.
    [[nodiscard]] virtual Outcome<Position> resolve_safe(const Position &position) = 0;

    /// Kill a player by setting health to zero (0.11.13 has no suicide API).
    virtual bool kill_player(const Uuid &uuid) = 0;

    // --- items -------------------------------------------------------------
    /// Add items to the player inventory. Returns the number of items that did
    /// not fit; Status::ok() means the call itself succeeded.
    [[nodiscard]] virtual Outcome<int> give_item(const Uuid &uuid, std::string_view item_type, int amount, int data,
                                                 std::string_view display_name,
                                                 const std::vector<std::string> &lore) = 0;

    /// Remove items. Fails with not_found when the player does not hold enough.
    [[nodiscard]] virtual Outcome<int> remove_item(const Uuid &uuid, std::string_view item_type, int amount,
                                                   int data) = 0;

    [[nodiscard]] virtual Outcome<int> count_item(const Uuid &uuid, std::string_view item_type) = 0;

    /// True when the inventory can accept `amount` of the item without dropping
    /// anything (existing partial stacks + empty slots * max stack size).
    [[nodiscard]] virtual Outcome<bool> can_add_item(const Uuid &uuid, std::string_view item_type, int amount,
                                                     int data) = 0;
};

class IPermissionService {
public:
    virtual ~IPermissionService() = default;

    [[nodiscard]] virtual bool has(const Uuid &player_uuid, std::string_view node) const = 0;
    [[nodiscard]] virtual bool console_has(std::string_view node) const = 0;
};

class ICooldownService {
public:
    virtual ~ICooldownService() = default;

    /// Remaining cooldown in milliseconds; 0 when ready.
    [[nodiscard]] virtual std::int64_t remaining_ms(const Uuid &player_uuid, std::string_view key) = 0;
    virtual void set(const Uuid &player_uuid, std::string_view key, std::uint32_t seconds) = 0;
    virtual void clear(const Uuid &player_uuid) = 0;

    /// Warmup: a pending teleport executed after `seconds`, cancelled when the
    /// player moves more than config.teleport.warmup_move_tolerance, dies,
    /// quits, or another warmup starts.
    [[nodiscard]] virtual bool is_warming_up(const Uuid &player_uuid) = 0;
    virtual Status begin_warmup(const PlayerRef &player, const Position &anchor, std::uint32_t seconds,
                                std::function<void()> on_complete) = 0;
    virtual void cancel_warmup(const Uuid &player_uuid, std::string_view reason) = 0;
};

struct MenuContext {
    PlayerRef player;
    IMessageService &messages;
    IFormService &forms;
    IPermissionService &permissions;
};

struct MenuEntry {
    std::string id;           // one of the kMenuEntry* constants, or a module-specific id
    std::string label;        // already localized when rendered
    std::string icon;         // texture path or https URL, "" = none
    int order{100};           // lower first
    std::string permission;   // required node, "" = always visible
    std::function<bool(const MenuContext &)> visible;  // optional extra predicate
    std::function<void(const MenuContext &)> open;
};

class IMenuEntryRegistry {
public:
    virtual ~IMenuEntryRegistry() = default;

    /// Register or replace an entry with the same id. Called during module
    /// initialize (main thread).
    virtual void add(MenuEntry entry) = 0;
    virtual void remove(std::string_view id) = 0;

    /// Permission-filtered, predicate-filtered and order-sorted copy.
    [[nodiscard]] virtual std::vector<MenuEntry> visible_entries(const MenuContext &context) = 0;
};

}  // namespace edi