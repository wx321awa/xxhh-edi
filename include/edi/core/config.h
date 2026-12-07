// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Configuration contract. config.toml is parsed once into this plain struct by
// src/core/config.cpp; every module receives it read-only through ModuleContext.
// Header-only: standard library + edi headers only.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "edi/core/contract.h"
#include "edi/core/types.h"

namespace edi {

struct ModulesConfig {
    bool core = true;       // always enabled; kept for symmetry
    bool teleport = true;
    bool home = true;
    bool economy = true;
    bool shop = true;
    bool menu = true;
    bool suicide = true;
};

struct SpawnConfig {
    bool enabled = true;
    std::string dimension = "overworld";
    Vec3 position{0.0, 64.0, 0.0};
    Rotation rotation{0.0F, 0.0F};
    /// When true the landing Y is resolved to the highest safe block at (x, z).
    bool resolve_safe = true;
};

struct TeleportConfig {
    bool enabled = true;
    std::uint32_t tpa_cooldown_seconds = 60;
    std::uint32_t tpa_request_ttl_seconds = static_cast<std::uint32_t>(kTpaRequestTtlSeconds);
    int max_pending_requests = kMaxPendingTpaRequests;
    std::uint32_t warmup_seconds = 3;
    std::uint32_t back_cooldown_seconds = 10;
    std::uint32_t spawn_cooldown_seconds = 60;
    bool cancel_warmup_on_move = true;
    double warmup_move_tolerance = 0.75;  // blocks
    bool allow_cross_dimension = true;
};

struct HomeConfig {
    bool enabled = true;
    int max_homes = kMaxHomesDefault;
    std::uint32_t cooldown_seconds = 30;
    std::uint32_t warmup_seconds = 3;
    bool allow_numeric_names = true;
    bool overwrite_existing = true;
};

struct WarpConfig {
    bool enabled = true;
    std::uint32_t cooldown_seconds = 30;
    std::uint32_t warmup_seconds = 3;
    std::uint32_t max_name_length = static_cast<std::uint32_t>(kMaxKeyNameLength);
};

struct EconomyConfig {
    bool enabled = true;
    std::string currency_name = "Coins";
    std::string currency_symbol = "$";
    /// Balance granted when the account row is first created, in minor units.
    Money starting_balance = 100 * kMoneyScale;
    Money max_balance = kMaxMoney;
    bool allow_negative = false;
    bool allow_offline_pay = true;
    std::uint32_t pay_cooldown_seconds = 2;
    int baltop_page_size = kListPageSize;
};

struct ShopItemConfig {
    std::string id;             // stable key, e.g. "apple"
    std::string item_type;      // "minecraft:apple" or "apple"
    int amount = 1;
    int data = 0;
    Money buy_price = 0;        // minor units; 0 disables buying
    Money sell_price = 0;       // minor units; 0 disables selling
    int max_stock = -1;         // -1 = unlimited (no stock row)
    int restock_amount = 0;     // 0 = no periodic restock
    std::uint32_t restock_interval_seconds = 0;
    bool enabled = true;
    std::string permission;     // extra node required to see/buy, "" = none
    std::string display_name;   // optional custom form label
    std::vector<std::string> lore;
};

struct ShopConfig {
    bool enabled = true;
    bool buy_enabled = true;
    bool sell_enabled = true;
    int page_size = kShopPageSize;
    /// Sell refund = sell_price, or buy_price * refund_ratio when sell_price is 0.
    double sell_refund_ratio = 0.5;
    bool require_confirm_over = true;
    Money confirm_threshold = 1000 * kMoneyScale;
    std::vector<ShopItemConfig> items;
};

struct MenuConfig {
    bool enabled = true;
    bool clock_enabled = true;
    std::string clock_item = "minecraft:clock";
    std::string clock_display_name = "xxhh 菜单";
    std::vector<std::string> clock_lore{"右键打开菜单"};
    bool give_clock_on_join = true;
    int page_size = kMenuPageSize;
    std::uint32_t debounce_ms = static_cast<std::uint32_t>(kMenuClockDebounceMs);
    bool show_balance = true;
    bool show_home_count = true;
};

struct StorageConfig {
    std::string database_file = std::string(kDatabaseFileName);
    std::uint32_t busy_timeout_ms = static_cast<std::uint32_t>(kDbBusyTimeoutMs);
    bool wal = true;
    bool integrity_check_on_start = false;
    std::uint32_t backup_interval_minutes = 0;  // 0 = disabled
    int backup_keep = kBackupKeepDefault;
    std::uint32_t transaction_retention_days = static_cast<std::uint32_t>(kTransactionRetentionDays);
};

struct MessagesConfig {
    std::string default_locale = "zh_CN";
    std::vector<std::string> locales{"zh_CN", "en_US"};
    bool use_player_locale = false;
    std::string prefix = "【xxhh】";
};

struct Config {
    int config_version = 1;
    ModulesConfig modules{};
    SpawnConfig spawn{};
    TeleportConfig teleport{};
    HomeConfig homes{};
    WarpConfig warps{};
    EconomyConfig economy{};
    ShopConfig shop{};
    MenuConfig menu{};
    StorageConfig storage{};
    MessagesConfig messages{};

    [[nodiscard]] bool module_enabled(ModuleId module) const;
};

struct ConfigLoadResult {
    Status status{};
    std::vector<std::string> warnings{};
};

/// Parse TOML text into Config. Unknown keys are reported as warnings, not
/// errors; invalid values fail with StatusCode::invalid_argument and a message
/// pointing at the TOML path (e.g. "economy.starting_balance").
[[nodiscard]] ConfigLoadResult load_config(std::string_view toml_text, Config &out);

/// Serialize the built-in defaults as a commented TOML document. Used when
/// config.toml does not exist yet.
[[nodiscard]] std::string default_config_toml();

}  // namespace edi