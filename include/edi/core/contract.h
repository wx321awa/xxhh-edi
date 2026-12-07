// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// FROZEN CONTRACT for xxhh_edi. This header is the single source of truth for
// command names, aliases, usages, permission nodes and defaults, SQLite table
// names, event names, menu action ids and numeric limits.
//
// It is header-only, includes only the C++ standard library and must never
// include Endstone SDK headers or any src/ file. tools/check-contract.ps1
// parses this file and cross-checks docs/architecture.md against it.
//
// Changing a value here is an API change: update docs/architecture.md,
// include/edi/core/database.h (when a table changes) and the migration list
// together.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

#include "edi/core/types.h"
#include "edi/version.h"

namespace edi {

enum class ModuleId : std::uint8_t {
    core = 0,
    teleport,
    home,
    economy,
    shop,
    menu,
    suicide,
};

[[nodiscard]] constexpr std::string_view to_string(ModuleId module) noexcept
{
    switch (module) {
        case ModuleId::core:
            return "core";
        case ModuleId::teleport:
            return "teleport";
        case ModuleId::home:
            return "home";
        case ModuleId::economy:
            return "economy";
        case ModuleId::shop:
            return "shop";
        case ModuleId::menu:
            return "menu";
        case ModuleId::suicide:
            return "suicide";
    }
    return "unknown";
}

/// Mirrors endstone::PermissionDefault so this header stays SDK independent.
enum class PermissionDefault : std::uint8_t {
    True = 0,  // everyone, including console
    False,     // nobody unless explicitly granted
    Operator,  // server operators only
    NotOperator,
    Console,
};

[[nodiscard]] constexpr std::string_view to_string(PermissionDefault value) noexcept
{
    switch (value) {
        case PermissionDefault::True:
            return "true";
        case PermissionDefault::False:
            return "false";
        case PermissionDefault::Operator:
            return "op";
        case PermissionDefault::NotOperator:
            return "not_op";
        case PermissionDefault::Console:
            return "console";
    }
    return "unknown";
}

struct PermissionSpec {
    std::string_view node;
    std::string_view description;
    PermissionDefault default_value;
    ModuleId module;
};

/// Field order is part of the contract: tools/check-contract.ps1 parses these
/// entries positionally. Keep name, aliases, usage, description, permission,
/// default_value, module, player_only, console_allowed, cooldown_seconds,
/// warmup_seconds in this exact order.
struct CommandSpec {
    std::string_view name;           // without leading slash, lowercase
    std::string_view aliases;        // '|' separated, without slash, "" if none
    std::string_view usage;          // Bedrock command usage syntax
    std::string_view description;    // ASCII, one line
    std::string_view permission;     // primary node, "" = enforced by handler
    PermissionDefault default_value;  // default of the primary node
    ModuleId module;
    bool player_only;
    bool console_allowed;
    std::uint32_t cooldown_seconds;
    std::uint32_t warmup_seconds;
};

// clang-format off
inline constexpr CommandSpec kCommands[] = {
    CommandSpec{
        .name = "xedi",
        .aliases = "",
        .usage = "/xedi [help|reload|status]",
        .description = "Open the main menu or run an administrative subcommand.",
        .permission = "",
        .default_value = PermissionDefault::True,
        .module = ModuleId::core,
        .player_only = false,
        .console_allowed = true,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "menu",
        .aliases = "",
        .usage = "/menu",
        .description = "Open the main menu.",
        .permission = "xxhh_edi.command.menu",
        .default_value = PermissionDefault::True,
        .module = ModuleId::menu,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "tpa",
        .aliases = "",
        .usage = "/tpa <target: player>",
        .description = "Request to teleport to another player.",
        .permission = "xxhh_edi.command.tpa",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 60,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "tpahere",
        .aliases = "",
        .usage = "/tpahere <target: player>",
        .description = "Request another player to teleport to you.",
        .permission = "xxhh_edi.command.tpahere",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 60,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "tpaccept",
        .aliases = "",
        .usage = "/tpaccept [player: player]",
        .description = "Accept a pending teleport request.",
        .permission = "xxhh_edi.command.tpaccept",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "tpdeny",
        .aliases = "",
        .usage = "/tpdeny [player: player]",
        .description = "Deny a pending teleport request.",
        .permission = "xxhh_edi.command.tpdeny",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "tphere",
        .aliases = "",
        .usage = "/tphere <player: player>",
        .description = "Teleport a player to you (operator).",
        .permission = "xxhh_edi.command.tphere",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::teleport,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "back",
        .aliases = "",
        .usage = "/back",
        .description = "Return to your last death or teleport location.",
        .permission = "xxhh_edi.command.back",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 10,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "spawn",
        .aliases = "",
        .usage = "/spawn",
        .description = "Teleport to the configured spawn point.",
        .permission = "xxhh_edi.command.spawn",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 60,
        .warmup_seconds = 3,
    },
    CommandSpec{
        .name = "sethome",
        .aliases = "",
        .usage = "/sethome [name: string]",
        .description = "Set a home at your current position.",
        .permission = "xxhh_edi.command.sethome",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "home",
        .aliases = "",
        .usage = "/home [name: string]",
        .description = "Teleport to one of your homes.",
        .permission = "xxhh_edi.command.home",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 30,
        .warmup_seconds = 3,
    },
    CommandSpec{
        .name = "delhome",
        .aliases = "",
        .usage = "/delhome [name: string]",
        .description = "Delete one of your homes.",
        .permission = "xxhh_edi.command.delhome",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "homes",
        .aliases = "",
        .usage = "/homes",
        .description = "List your homes.",
        .permission = "xxhh_edi.command.homes",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "setwarp",
        .aliases = "",
        .usage = "/setwarp <name: string>",
        .description = "Create a warp at your current position (operator).",
        .permission = "xxhh_edi.command.setwarp",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::home,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "warp",
        .aliases = "",
        .usage = "/warp [name: string]",
        .description = "Teleport to a warp.",
        .permission = "xxhh_edi.command.warp",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 30,
        .warmup_seconds = 3,
    },
    CommandSpec{
        .name = "delwarp",
        .aliases = "",
        .usage = "/delwarp <name: string>",
        .description = "Delete a warp (operator).",
        .permission = "xxhh_edi.command.delwarp",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::home,
        .player_only = false,
        .console_allowed = true,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "warps",
        .aliases = "",
        .usage = "/warps",
        .description = "List the available warps.",
        .permission = "xxhh_edi.command.warps",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
        .player_only = false,
        .console_allowed = true,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "suicide",
        .aliases = "",
        .usage = "/suicide",
        .description = "Kill yourself after a confirmation.",
        .permission = "xxhh_edi.command.suicide",
        .default_value = PermissionDefault::True,
        .module = ModuleId::suicide,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "balance",
        .aliases = "bal|money",
        .usage = "/balance",
        .description = "Show your balance.",
        .permission = "xxhh_edi.command.balance",
        .default_value = PermissionDefault::True,
        .module = ModuleId::economy,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "pay",
        .aliases = "",
        .usage = "/pay <target: string> <amount: string>",
        .description = "Transfer money to a player.",
        .permission = "xxhh_edi.command.pay",
        .default_value = PermissionDefault::True,
        .module = ModuleId::economy,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 2,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "baltop",
        .aliases = "",
        .usage = "/baltop [page: int]",
        .description = "Show the richest players.",
        .permission = "xxhh_edi.command.baltop",
        .default_value = PermissionDefault::True,
        .module = ModuleId::economy,
        .player_only = false,
        .console_allowed = true,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "eco",
        .aliases = "",
        .usage = "/eco <give|take|set> <player: string> <amount: string> [reason: message]",
        .description = "Manage player balances (operator).",
        .permission = "xxhh_edi.admin.eco",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::economy,
        .player_only = false,
        .console_allowed = true,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
    CommandSpec{
        .name = "shop",
        .aliases = "",
        .usage = "/shop",
        .description = "Open the shop.",
        .permission = "xxhh_edi.command.shop",
        .default_value = PermissionDefault::True,
        .module = ModuleId::shop,
        .player_only = true,
        .console_allowed = false,
        .cooldown_seconds = 0,
        .warmup_seconds = 0,
    },
};

inline constexpr PermissionSpec kPermissions[] = {
    PermissionSpec{
        .node = "xxhh_edi.command.menu",
        .description = "Open the main menu.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::menu,
    },
    PermissionSpec{
        .node = "xxhh_edi.menu.clock",
        .description = "Open the menu by using the clock item.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::menu,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.tpa",
        .description = "Send a teleport request to a player.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.tpahere",
        .description = "Ask a player to teleport to you.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.tpaccept",
        .description = "Accept a teleport request.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.tpdeny",
        .description = "Deny a teleport request.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.tphere",
        .description = "Teleport a player to you.",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::teleport,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.back",
        .description = "Return to the last death or teleport location.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.spawn",
        .description = "Teleport to the spawn point.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::teleport,
    },
    PermissionSpec{
        .node = "xxhh_edi.teleport.bypass.cooldown",
        .description = "Ignore teleport cooldowns.",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::teleport,
    },
    PermissionSpec{
        .node = "xxhh_edi.teleport.bypass.warmup",
        .description = "Ignore teleport warmups.",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::teleport,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.sethome",
        .description = "Set a home.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.home",
        .description = "Teleport to a home.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.delhome",
        .description = "Delete a home.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.homes",
        .description = "List homes.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
    },
    PermissionSpec{
        .node = "xxhh_edi.homes.unlimited",
        .description = "Bypass the configured home limit.",
        .default_value = PermissionDefault::False,
        .module = ModuleId::home,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.setwarp",
        .description = "Create a warp.",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::home,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.warp",
        .description = "Teleport to a warp.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.delwarp",
        .description = "Delete a warp.",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::home,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.warps",
        .description = "List warps.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::home,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.suicide",
        .description = "Use /suicide.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::suicide,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.balance",
        .description = "Show your balance.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::economy,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.pay",
        .description = "Transfer money.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::economy,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.baltop",
        .description = "Show the balance leaderboard.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::economy,
    },
    PermissionSpec{
        .node = "xxhh_edi.admin.eco",
        .description = "Give, take or set balances.",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::economy,
    },
    PermissionSpec{
        .node = "xxhh_edi.command.shop",
        .description = "Open the shop.",
        .default_value = PermissionDefault::True,
        .module = ModuleId::shop,
    },
    PermissionSpec{
        .node = "xxhh_edi.admin.reload",
        .description = "Reload configuration and language files.",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::core,
    },
    PermissionSpec{
        .node = "xxhh_edi.admin.status",
        .description = "Show plugin diagnostics.",
        .default_value = PermissionDefault::Operator,
        .module = ModuleId::core,
    },
};
// clang-format on

// ---------------------------------------------------------------------------
// SQLite contract
// ---------------------------------------------------------------------------

/// Version stored in PRAGMA user_version. Bump together with a migration.
inline constexpr int kSchemaVersion = 1;

inline constexpr std::string_view kTableMeta = "meta";
inline constexpr std::string_view kTablePlayers = "players";
inline constexpr std::string_view kTableHomes = "homes";
inline constexpr std::string_view kTableWarps = "warps";
inline constexpr std::string_view kTableEconomyTransactions = "economy_transactions";
inline constexpr std::string_view kTableDeaths = "deaths";
inline constexpr std::string_view kTablePlayerState = "player_state";
inline constexpr std::string_view kTableShopStock = "shop_stock";
inline constexpr std::string_view kTableShopLedger = "shop_ledger";
inline constexpr std::string_view kTableAuditLog = "audit_log";

inline constexpr std::array<std::string_view, 10> kSchemaTables = {
    kTableMeta,
    kTablePlayers,
    kTableHomes,
    kTableWarps,
    kTableEconomyTransactions,
    kTableDeaths,
    kTablePlayerState,
    kTableShopStock,
    kTableShopLedger,
    kTableAuditLog,
};

/// Reserved key in the meta table holding the plugin version that last wrote the database.
inline constexpr std::string_view kMetaPluginVersion = "plugin_version";
inline constexpr std::string_view kMetaSchemaVersion = "schema_version";
inline constexpr std::string_view kMetaCreatedAt = "created_at";
inline constexpr std::string_view kMetaCurrencyName = "currency_name";

// ---------------------------------------------------------------------------
// Event contract (Endstone event names, in registration order)
// ---------------------------------------------------------------------------

enum class EventKind : std::uint8_t {
    player_join = 0,
    player_quit,
    player_death,
    player_teleport,
    player_move,
    player_interact,
};

struct EventKindSpec {
    EventKind kind;
    std::string_view name;  // Endstone event class name (informational)
    bool cancellable;
    bool asynchronous;  // always false: this plugin never subscribes to async events
    ModuleId module;
};

inline constexpr EventKindSpec kEvents[] = {
    EventKindSpec{EventKind::player_join, "PlayerJoinEvent", false, false, ModuleId::core},
    EventKindSpec{EventKind::player_quit, "PlayerQuitEvent", false, false, ModuleId::core},
    EventKindSpec{EventKind::player_death, "PlayerDeathEvent", false, false, ModuleId::core},
    EventKindSpec{EventKind::player_teleport, "PlayerTeleportEvent", true, false, ModuleId::teleport},
    EventKindSpec{EventKind::player_move, "PlayerMoveEvent", true, false, ModuleId::core},
    EventKindSpec{EventKind::player_interact, "PlayerInteractEvent", true, false, ModuleId::menu},
};

// ---------------------------------------------------------------------------
// Form and menu contract
// ---------------------------------------------------------------------------

/// Reserved action ids used by FormButton::action.
inline constexpr std::string_view kActionClose = "close";
inline constexpr std::string_view kActionBack = "back";
inline constexpr std::string_view kActionPrev = "prev";
inline constexpr std::string_view kActionNext = "next";
inline constexpr std::string_view kActionRefresh = "refresh";

/// Menu entry ids contributed to IMenuEntryRegistry by modules.
inline constexpr std::string_view kMenuEntryHome = "home";
inline constexpr std::string_view kMenuEntryWarp = "warp";
inline constexpr std::string_view kMenuEntryShop = "shop";
inline constexpr std::string_view kMenuEntryBalance = "balance";
inline constexpr std::string_view kMenuEntrySuicide = "suicide";

// ---------------------------------------------------------------------------
// Numeric limits (frozen defaults; several are also configurable)
// ---------------------------------------------------------------------------

inline constexpr std::size_t kMaxPlayerNameLength = 16;  // Bedrock gamertag limit
inline constexpr std::size_t kMaxKeyNameLength = 24;     // home and warp names
inline constexpr std::size_t kMaxReasonLength = 64;      // /eco reason, ledger detail
inline constexpr std::size_t kMaxFormTextLength = 1024;  // per label/button
inline constexpr int kMaxHomesDefault = 3;
inline constexpr int kMaxPendingTpaRequests = 5;
inline constexpr int kTpaRequestTtlSeconds = 120;
inline constexpr int kSuicideConfirmSeconds = 15;
inline constexpr int kMenuClockDebounceMs = 500;
inline constexpr int kFormSessionTtlSeconds = 600;
inline constexpr int kListPageSize = 10;
inline constexpr int kMenuPageSize = 7;
inline constexpr int kShopPageSize = 6;
inline constexpr int kShopMaxQuantity = 2304;  // 36 stacks of 64
inline constexpr int kDbBusyTimeoutMs = 5000;
inline constexpr int kTransactionRetentionDays = 30;
inline constexpr int kBackupKeepDefault = 7;

/// Compile-time sanity checks that fail the build instead of the server.
static_assert(kMoneyScale > 0);
static_assert(kMaxMoney > 0);
static_assert(kSchemaTables.size() == 10);
static_assert(sizeof(kCommands) / sizeof(kCommands[0]) == 23);
static_assert(sizeof(kPermissions) / sizeof(kPermissions[0]) == 28);
static_assert(sizeof(kEvents) / sizeof(kEvents[0]) == 6);

}  // namespace edi