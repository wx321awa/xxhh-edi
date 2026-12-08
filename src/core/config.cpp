// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/config.h"

#include <cmath>
#include <limits>
#include <unordered_set>

#include "edi/core/internal/toml.h"
#include "edi/core/internal/util.h"

namespace edi {
namespace {

using namespace std::string_view_literals;

Status invalid(std::string message)
{
    return Status::failure(StatusCode::invalid_argument, std::move(message));
}

class SectionReader {
public:
    SectionReader(const TomlValue &table, std::string section, ConfigLoadResult &result)
        : table_(table), section_(std::move(section)), result_(result)
    {
    }

    [[nodiscard]] bool fail(std::string_view key, std::string_view expectation)
    {
        result_.status = invalid(path(key) + " must be " + std::string(expectation));
        return false;
    }

    [[nodiscard]] std::string path(std::string_view key) const
    {
        if (section_.empty()) {
            return std::string(key);
        }
        return section_ + "." + std::string(key);
    }

    [[nodiscard]] const TomlValue *take(std::string_view key)
    {
        used_.emplace(key);
        return table_.find(key);
    }

    [[nodiscard]] bool boolean(std::string_view key, bool &out, bool required = false)
    {
        const TomlValue *value = take(key);
        if (!value) {
            return required ? fail(key, "a boolean") : true;
        }
        if (!value->is_boolean()) {
            return fail(key, "a boolean");
        }
        out = value->bool_value;
        return true;
    }

    [[nodiscard]] bool integer(std::string_view key, int &out, bool required = false)
    {
        const TomlValue *value = take(key);
        if (!value) {
            return required ? fail(key, "an integer") : true;
        }
        if (!value->is_integer() || value->int_value < std::numeric_limits<int>::min() ||
            value->int_value > std::numeric_limits<int>::max()) {
            return fail(key, "a 32-bit integer");
        }
        out = static_cast<int>(value->int_value);
        return true;
    }

    [[nodiscard]] bool u32(std::string_view key, std::uint32_t &out, bool required = false)
    {
        int value = 0;
        if (!integer(key, value, required)) {
            return false;
        }
        if (value < 0) {
            return fail(key, "a non-negative integer");
        }
        out = static_cast<std::uint32_t>(value);
        return true;
    }

    [[nodiscard]] bool size_value(std::string_view key, int &out, bool required = false)
    {
        return integer(key, out, required);
    }

    [[nodiscard]] bool real(std::string_view key, double &out, bool required = false)
    {
        const TomlValue *value = take(key);
        if (!value) {
            return required ? fail(key, "a number") : true;
        }
        if (!value->is_number()) {
            return fail(key, "a number");
        }
        out = value->as_double();
        if (!std::isfinite(out)) {
            return fail(key, "a finite number");
        }
        return true;
    }

    [[nodiscard]] bool text(std::string_view key, std::string &out, bool required = false)
    {
        const TomlValue *value = take(key);
        if (!value) {
            return required ? fail(key, "a string") : true;
        }
        if (!value->is_string()) {
            return fail(key, "a string");
        }
        out = value->string_value;
        return true;
    }

    [[nodiscard]] bool money(std::string_view key, Money &out, bool required = false)
    {
        const TomlValue *value = take(key);
        if (!value) {
            return required ? fail(key, "a money amount") : true;
        }
        if (value->is_string()) {
            Money parsed = 0;
            if (!parse_money(value->string_value, parsed)) {
                return fail(key, "a decimal money string such as \"10.00\"");
            }
            out = parsed;
            return true;
        }
        if (value->is_integer()) {
            if (value->int_value < std::numeric_limits<std::int64_t>::min() / kMoneyScale ||
                value->int_value > kMaxMoney / kMoneyScale) {
                return fail(key, "a money amount within range");
            }
            out = value->int_value * kMoneyScale;
            return true;
        }
        if (value->is_floating()) {
            const double scaled = value->float_value * static_cast<double>(kMoneyScale);
            if (!std::isfinite(scaled) || std::fabs(scaled) > static_cast<double>(kMaxMoney)) {
                return fail(key, "a money amount within range");
            }
            out = static_cast<Money>(std::llround(scaled));
            return true;
        }
        return fail(key, "a money amount");
    }

    [[nodiscard]] bool strings(std::string_view key, std::vector<std::string> &out)
    {
        const TomlValue *value = take(key);
        if (!value) {
            return true;
        }
        if (!value->is_array()) {
            return fail(key, "an array of strings");
        }
        std::vector<std::string> parsed;
        for (const TomlValue &element : value->array) {
            if (!element.is_string()) {
                return fail(key, "an array of strings");
            }
            parsed.push_back(element.string_value);
        }
        out = std::move(parsed);
        return true;
    }

    void unknown_keys()
    {
        for (const auto &entry : table_.table) {
            if (used_.count(entry.first) == 0) {
                result_.warnings.push_back(path(entry.first) + " is not a known key");
            }
        }
    }

    [[nodiscard]] const TomlValue &table() const noexcept { return table_; }

private:
    const TomlValue &table_;
    std::string section_;
    ConfigLoadResult &result_;
    std::unordered_set<std::string> used_;
};

bool load_shop_items(const TomlValue *items, ConfigLoadResult &result, std::vector<ShopItemConfig> &out)
{
    if (!items) {
        return true;
    }
    if (!items->is_array()) {
        result.status = invalid("shop.items must be an array of tables");
        return false;
    }
    std::vector<ShopItemConfig> parsed;
    for (std::size_t i = 0; i < items->array.size(); ++i) {
        const TomlValue &element = items->array[i];
        if (!element.is_table()) {
            result.status = invalid("shop.items[" + std::to_string(i) + "] must be a table");
            return false;
        }
        SectionReader reader(element, "shop.items[" + std::to_string(i) + "]", result);
        ShopItemConfig item;
        if (!reader.text("id", item.id, true) || !reader.text("item_type", item.item_type, true) ||
            !reader.integer("amount", item.amount) || !reader.integer("data", item.data) ||
            !reader.money("buy_price", item.buy_price) || !reader.money("sell_price", item.sell_price) ||
            !reader.integer("max_stock", item.max_stock) ||
            !reader.integer("restock_amount", item.restock_amount) ||
            !reader.u32("restock_interval_seconds", item.restock_interval_seconds) ||
            !reader.boolean("enabled", item.enabled) || !reader.text("permission", item.permission) ||
            !reader.text("display_name", item.display_name) || !reader.strings("lore", item.lore)) {
            return false;
        }
        if (!is_valid_key_name(item.id)) {
            result.status = invalid("shop.items[" + std::to_string(i) + "].id is not a valid item key");
            return false;
        }
        if (item.item_type.empty()) {
            result.status = invalid("shop.items[" + std::to_string(i) + "].item_type must not be empty");
            return false;
        }
        if (item.amount <= 0) {
            result.status = invalid("shop.items[" + std::to_string(i) + "].amount must be positive");
            return false;
        }
        if (item.max_stock < -1) {
            result.status = invalid("shop.items[" + std::to_string(i) + "].max_stock must be -1 or greater");
            return false;
        }
        if (item.buy_price < 0 || item.sell_price < 0) {
            result.status = invalid("shop.items[" + std::to_string(i) + "].buy_price/sell_price must not be negative");
            return false;
        }
        reader.unknown_keys();
        parsed.push_back(std::move(item));
    }
    out = std::move(parsed);
    return true;
}

bool load_modules(const TomlValue &root, ConfigLoadResult &result, ModulesConfig &modules)
{
    const TomlValue *table = root.find("modules");
    if (!table) {
        return true;
    }
    if (!table->is_table()) {
        result.status = invalid("modules must be a table");
        return false;
    }
    SectionReader reader(*table, "modules", result);
    bool core = true;
    if (!reader.boolean("core", core) || !reader.boolean("teleport", modules.teleport) ||
        !reader.boolean("home", modules.home) || !reader.boolean("economy", modules.economy) ||
        !reader.boolean("shop", modules.shop) || !reader.boolean("menu", modules.menu) ||
        !reader.boolean("suicide", modules.suicide)) {
        return false;
    }
    modules.core = true;  // core is always on
    reader.unknown_keys();
    return true;
}

bool load_spawn(const TomlValue &root, ConfigLoadResult &result, SpawnConfig &spawn)
{
    const TomlValue *table = root.find("spawn");
    if (!table) {
        return true;
    }
    if (!table->is_table()) {
        result.status = invalid("spawn must be a table");
        return false;
    }
    SectionReader reader(*table, "spawn", result);
    double yaw = spawn.rotation.yaw;
    double pitch = spawn.rotation.pitch;
    if (!reader.boolean("enabled", spawn.enabled) || !reader.text("dimension", spawn.dimension) ||
        !reader.real("x", spawn.position.x) || !reader.real("y", spawn.position.y) ||
        !reader.real("z", spawn.position.z) || !reader.real("yaw", yaw) || !reader.real("pitch", pitch) ||
        !reader.boolean("resolve_safe", spawn.resolve_safe)) {
        return false;
    }
    spawn.rotation.yaw = static_cast<float>(yaw);
    spawn.rotation.pitch = static_cast<float>(pitch);
    spawn.dimension = normalize_dimension(spawn.dimension);
    reader.unknown_keys();
    return true;
}

bool load_teleport(const TomlValue &root, ConfigLoadResult &result, TeleportConfig &teleport)
{
    const TomlValue *table = root.find("teleport");
    if (!table) {
        return true;
    }
    if (!table->is_table()) {
        result.status = invalid("teleport must be a table");
        return false;
    }
    SectionReader reader(*table, "teleport", result);
    if (!reader.u32("tpa_cooldown_seconds", teleport.tpa_cooldown_seconds) ||
        !reader.u32("tpa_request_ttl_seconds", teleport.tpa_request_ttl_seconds) ||
        !reader.integer("max_pending_requests", teleport.max_pending_requests) ||
        !reader.u32("warmup_seconds", teleport.warmup_seconds) ||
        !reader.u32("back_cooldown_seconds", teleport.back_cooldown_seconds) ||
        !reader.u32("spawn_cooldown_seconds", teleport.spawn_cooldown_seconds) ||
        !reader.boolean("cancel_warmup_on_move", teleport.cancel_warmup_on_move) ||
        !reader.real("warmup_move_tolerance", teleport.warmup_move_tolerance) ||
        !reader.boolean("allow_cross_dimension", teleport.allow_cross_dimension)) {
        return false;
    }
    if (teleport.max_pending_requests <= 0) {
        result.status = invalid("teleport.max_pending_requests must be positive");
        return false;
    }
    if (teleport.warmup_move_tolerance < 0.0) {
        result.status = invalid("teleport.warmup_move_tolerance must not be negative");
        return false;
    }
    reader.unknown_keys();
    return true;
}

bool load_homes_warps(const TomlValue &root, ConfigLoadResult &result, HomeConfig &homes, WarpConfig &warps)
{
    if (const TomlValue *table = root.find("homes")) {
        if (!table->is_table()) {
            result.status = invalid("homes must be a table");
            return false;
        }
        SectionReader reader(*table, "homes", result);
        if (!reader.integer("max_homes", homes.max_homes) || !reader.u32("cooldown_seconds", homes.cooldown_seconds) ||
            !reader.u32("warmup_seconds", homes.warmup_seconds) ||
            !reader.boolean("allow_numeric_names", homes.allow_numeric_names) ||
            !reader.boolean("overwrite_existing", homes.overwrite_existing)) {
            return false;
        }
        if (homes.max_homes < 0) {
            result.status = invalid("homes.max_homes must not be negative");
            return false;
        }
        reader.unknown_keys();
    }
    if (const TomlValue *table = root.find("warps")) {
        if (!table->is_table()) {
            result.status = invalid("warps must be a table");
            return false;
        }
        SectionReader reader(*table, "warps", result);
        if (!reader.u32("cooldown_seconds", warps.cooldown_seconds) ||
            !reader.u32("warmup_seconds", warps.warmup_seconds) ||
            !reader.u32("max_name_length", warps.max_name_length)) {
            return false;
        }
        if (warps.max_name_length == 0 || warps.max_name_length > kMaxKeyNameLength) {
            result.status = invalid("warps.max_name_length must be between 1 and " +
                                    std::to_string(kMaxKeyNameLength));
            return false;
        }
        reader.unknown_keys();
    }
    return true;
}

bool load_economy(const TomlValue &root, ConfigLoadResult &result, EconomyConfig &economy)
{
    const TomlValue *table = root.find("economy");
    if (!table) {
        return true;
    }
    if (!table->is_table()) {
        result.status = invalid("economy must be a table");
        return false;
    }
    SectionReader reader(*table, "economy", result);
    if (!reader.text("currency_name", economy.currency_name) ||
        !reader.text("currency_symbol", economy.currency_symbol) ||
        !reader.money("starting_balance", economy.starting_balance) ||
        !reader.money("max_balance", economy.max_balance) ||
        !reader.boolean("allow_negative", economy.allow_negative) ||
        !reader.boolean("allow_offline_pay", economy.allow_offline_pay) ||
        !reader.u32("pay_cooldown_seconds", economy.pay_cooldown_seconds) ||
        !reader.integer("baltop_page_size", economy.baltop_page_size)) {
        return false;
    }
    economy.max_balance = clamp_money(economy.max_balance);
    if (economy.starting_balance < 0) {
        result.status = invalid("economy.starting_balance must not be negative");
        return false;
    }
    if (economy.starting_balance > economy.max_balance) {
        result.status = invalid("economy.starting_balance must not exceed economy.max_balance");
        return false;
    }
    if (economy.baltop_page_size <= 0) {
        result.status = invalid("economy.baltop_page_size must be positive");
        return false;
    }
    if (economy.allow_negative) {
        result.warnings.push_back(
            "economy.allow_negative is true, but the schema declares players.balance CHECK (balance >= 0); "
            "writing a negative balance will fail with a constraint error.");
    }
    reader.unknown_keys();
    return true;
}

bool load_shop(const TomlValue &root, ConfigLoadResult &result, ShopConfig &shop)
{
    const TomlValue *table = root.find("shop");
    if (!table) {
        return true;
    }
    if (!table->is_table()) {
        result.status = invalid("shop must be a table");
        return false;
    }
    SectionReader reader(*table, "shop", result);
    if (!reader.boolean("enabled", shop.enabled) || !reader.boolean("buy_enabled", shop.buy_enabled) ||
        !reader.boolean("sell_enabled", shop.sell_enabled) || !reader.integer("page_size", shop.page_size) ||
        !reader.real("sell_refund_ratio", shop.sell_refund_ratio) ||
        !reader.boolean("require_confirm_over", shop.require_confirm_over) ||
        !reader.money("confirm_threshold", shop.confirm_threshold)) {
        return false;
    }
    if (shop.page_size <= 0) {
        result.status = invalid("shop.page_size must be positive");
        return false;
    }
    if (shop.sell_refund_ratio < 0.0 || shop.sell_refund_ratio > 1.0) {
        result.status = invalid("shop.sell_refund_ratio must be between 0 and 1");
        return false;
    }
    if (!load_shop_items(reader.take("items"), result, shop.items)) {
        return false;
    }
    reader.unknown_keys();
    return true;
}

bool load_menu(const TomlValue &root, ConfigLoadResult &result, MenuConfig &menu)
{
    const TomlValue *table = root.find("menu");
    if (!table) {
        return true;
    }
    if (!table->is_table()) {
        result.status = invalid("menu must be a table");
        return false;
    }
    SectionReader reader(*table, "menu", result);
    if (!reader.boolean("enabled", menu.enabled) || !reader.boolean("clock_enabled", menu.clock_enabled) ||
        !reader.text("clock_item", menu.clock_item) || !reader.text("clock_display_name", menu.clock_display_name) ||
        !reader.strings("clock_lore", menu.clock_lore) ||
        !reader.boolean("give_clock_on_join", menu.give_clock_on_join) ||
        !reader.integer("page_size", menu.page_size) || !reader.u32("debounce_ms", menu.debounce_ms) ||
        !reader.boolean("show_balance", menu.show_balance) ||
        !reader.boolean("show_home_count", menu.show_home_count)) {
        return false;
    }
    if (menu.page_size <= 0) {
        result.status = invalid("menu.page_size must be positive");
        return false;
    }
    if (menu.clock_item.empty()) {
        result.status = invalid("menu.clock_item must not be empty");
        return false;
    }
    reader.unknown_keys();
    return true;
}

bool load_storage(const TomlValue &root, ConfigLoadResult &result, StorageConfig &storage)
{
    const TomlValue *table = root.find("storage");
    if (!table) {
        return true;
    }
    if (!table->is_table()) {
        result.status = invalid("storage must be a table");
        return false;
    }
    SectionReader reader(*table, "storage", result);
    if (!reader.text("database_file", storage.database_file) || !reader.u32("busy_timeout_ms", storage.busy_timeout_ms) ||
        !reader.boolean("wal", storage.wal) ||
        !reader.boolean("integrity_check_on_start", storage.integrity_check_on_start) ||
        !reader.u32("backup_interval_minutes", storage.backup_interval_minutes) ||
        !reader.integer("backup_keep", storage.backup_keep) ||
        !reader.u32("transaction_retention_days", storage.transaction_retention_days)) {
        return false;
    }
    if (storage.database_file.empty() || storage.database_file.find('/') != std::string::npos ||
        storage.database_file.find('\\') != std::string::npos || storage.database_file.find(':') != std::string::npos) {
        result.status = invalid("storage.database_file must be a bare file name inside the plugin data folder");
        return false;
    }
    if (storage.busy_timeout_ms == 0) {
        result.status = invalid("storage.busy_timeout_ms must be positive");
        return false;
    }
    if (storage.backup_keep < 1) {
        result.status = invalid("storage.backup_keep must be at least 1");
        return false;
    }
    reader.unknown_keys();
    return true;
}

bool load_messages(const TomlValue &root, ConfigLoadResult &result, MessagesConfig &messages)
{
    const TomlValue *table = root.find("messages");
    if (!table) {
        return true;
    }
    if (!table->is_table()) {
        result.status = invalid("messages must be a table");
        return false;
    }
    SectionReader reader(*table, "messages", result);
    if (!reader.text("default_locale", messages.default_locale) || !reader.strings("locales", messages.locales) ||
        !reader.boolean("use_player_locale", messages.use_player_locale) || !reader.text("prefix", messages.prefix)) {
        return false;
    }
    if (messages.default_locale.empty()) {
        result.status = invalid("messages.default_locale must not be empty");
        return false;
    }
    if (messages.locales.empty()) {
        messages.locales.push_back(messages.default_locale);
    }
    bool found_default = false;
    for (const std::string &locale : messages.locales) {
        if (locale == messages.default_locale) {
            found_default = true;
            break;
        }
    }
    if (!found_default) {
        messages.locales.push_back(messages.default_locale);
        result.warnings.push_back("messages.locales does not list messages.default_locale; appended it");
    }
    reader.unknown_keys();
    return true;
}

}  // namespace

bool Config::module_enabled(ModuleId module) const
{
    switch (module) {
        case ModuleId::core:
            return true;
        case ModuleId::teleport:
            return modules.teleport;
        case ModuleId::home:
            return modules.home;
        case ModuleId::economy:
            return modules.economy;
        case ModuleId::shop:
            return modules.shop;
        case ModuleId::menu:
            return modules.menu;
        case ModuleId::suicide:
            return modules.suicide;
    }
    return false;
}

ConfigLoadResult load_config(std::string_view toml_text, Config &out)
{
    ConfigLoadResult result;
    TomlDocument document = parse_toml(toml_text);
    if (!document.ok) {
        result.status = invalid("config.toml:" + std::to_string(document.error_line) + ": " + document.error);
        return result;
    }
    if (!document.root.is_table()) {
        result.status = invalid("config.toml: the document root must be a table");
        return result;
    }

    Config parsed;
    {
        SectionReader reader(document.root, "", result);
        if (!reader.integer("config_version", parsed.config_version)) {
            return result;
        }
        if (parsed.config_version != 1) {
            result.status = invalid("config_version " + std::to_string(parsed.config_version) +
                                    " is not supported (expected 1)");
            return result;
        }
        // Root-level unknown keys are diagnosed after all known keys were taken.
        if (!load_modules(document.root, result, parsed.modules)) {
            return result;
        }
        (void)reader.take("modules");
        if (!load_spawn(document.root, result, parsed.spawn)) {
            return result;
        }
        (void)reader.take("spawn");
        if (!load_teleport(document.root, result, parsed.teleport)) {
            return result;
        }
        (void)reader.take("teleport");
        if (!load_homes_warps(document.root, result, parsed.homes, parsed.warps)) {
            return result;
        }
        (void)reader.take("homes");
        (void)reader.take("warps");
        if (!load_economy(document.root, result, parsed.economy)) {
            return result;
        }
        (void)reader.take("economy");
        if (!load_shop(document.root, result, parsed.shop)) {
            return result;
        }
        (void)reader.take("shop");
        if (!load_menu(document.root, result, parsed.menu)) {
            return result;
        }
        (void)reader.take("menu");
        if (!load_storage(document.root, result, parsed.storage)) {
            return result;
        }
        (void)reader.take("storage");
        if (!load_messages(document.root, result, parsed.messages)) {
            return result;
        }
        (void)reader.take("messages");
        reader.unknown_keys();
    }
    if (!result.status.ok()) {
        return result;
    }
    out = std::move(parsed);
    return result;
}

std::string default_config_toml()
{
    return R"TOML(# xxhh_edi configuration. Generated on first run; every key is documented
# in docs/architecture.md section 9. Unknown keys are reported as warnings,
# invalid values abort plugin enable and name the offending TOML path.

config_version = 1

[modules]
core = true
teleport = true
home = true
economy = true
shop = true
menu = true
suicide = true

[spawn]
enabled = true
dimension = "overworld"
x = 0.0
y = 64.0
z = 0.0
yaw = 0.0
pitch = 0.0
resolve_safe = true

[teleport]
tpa_cooldown_seconds = 60
tpa_request_ttl_seconds = 120
max_pending_requests = 5
warmup_seconds = 3
back_cooldown_seconds = 10
spawn_cooldown_seconds = 60
cancel_warmup_on_move = true
warmup_move_tolerance = 0.75
allow_cross_dimension = true

[homes]
max_homes = 3
cooldown_seconds = 30
warmup_seconds = 3
allow_numeric_names = true
overwrite_existing = true

[warps]
cooldown_seconds = 30
warmup_seconds = 3
max_name_length = 24

[economy]
currency_name = "金币"
currency_symbol = "¤"
starting_balance = "100.00"
max_balance = "1000000000000.00"
allow_negative = false
allow_offline_pay = true
pay_cooldown_seconds = 2
baltop_page_size = 10

[shop]
enabled = true
buy_enabled = true
sell_enabled = true
page_size = 6
sell_refund_ratio = 0.5
require_confirm_over = true
confirm_threshold = "1000.00"

[[shop.items]]
id = "apple"
item_type = "minecraft:apple"
amount = 16
data = 0
buy_price = "10.00"
sell_price = "4.00"
max_stock = 200
restock_amount = 40
restock_interval_seconds = 600
enabled = true
display_name = "苹果 x16"

[[shop.items]]
id = "torch"
item_type = "minecraft:torch"
amount = 32
data = 0
buy_price = "6.00"
sell_price = "2.00"
max_stock = -1
restock_amount = 0
restock_interval_seconds = 0
enabled = true
display_name = "火把 x32"
permission = ""

[menu]
enabled = true
clock_enabled = true
clock_item = "minecraft:clock"
clock_display_name = "xxhh 菜单"
clock_lore = ["右键打开菜单"]
give_clock_on_join = true
page_size = 7
debounce_ms = 500
show_balance = true
show_home_count = true

[storage]
database_file = "xxhh_edi.db"
busy_timeout_ms = 5000
wal = true
integrity_check_on_start = false
backup_interval_minutes = 0
backup_keep = 7
transaction_retention_days = 30

[messages]
default_locale = "zh_CN"
locales = ["zh_CN", "en_US"]
use_player_locale = false
prefix = "【xxhh】"
)TOML";
}

}  // namespace edi