// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "shop_service_impl.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "edi/core/internal/util.h"

namespace edi {
namespace {

constexpr std::int64_t kSubmitDedupeMs = 2'000;
constexpr std::int64_t kConfirmTtlMs = 30'000;

constexpr std::string_view kItemPrefix = "shop:item:";
constexpr std::string_view kPagePrefix = "page:";
constexpr std::string_view kBuyPrefix = "buy:";
constexpr std::string_view kSellPrefix = "sell:";

[[nodiscard]] bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

/// unit * quantity, rejecting overflow past the money cap.
[[nodiscard]] bool mul_money(Money unit, int quantity, Money &out)
{
    if (unit < 0 || quantity < 0) {
        return false;
    }
    const __int128 product = static_cast<__int128>(unit) * static_cast<__int128>(quantity);
    if (product > static_cast<__int128>(kMaxMoney)) {
        return false;
    }
    out = static_cast<Money>(product);
    return true;
}

[[nodiscard]] std::string strip_namespace(std::string_view item_type)
{
    constexpr std::string_view prefix = "minecraft:";
    if (item_type.size() > prefix.size() && item_type.compare(0, prefix.size(), prefix) == 0) {
        return std::string(item_type.substr(prefix.size()));
    }
    return std::string(item_type);
}

/// Truncate to at most `max_bytes`, never splitting a UTF-8 sequence.
[[nodiscard]] std::string truncate_utf8(std::string_view text, std::size_t max_bytes)
{
    if (text.size() <= max_bytes) {
        return std::string(text);
    }
    std::size_t end = max_bytes;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
        --end;
    }
    return std::string(text.substr(0, end));
}

}  // namespace

ShopService::ShopService(IDatabase &db, IShopRepository &shop, IAccountRepository &accounts, IAuditLog &audit,
                         IWorldAccess &world, IFormService &forms, IMessageService &messages,
                         IPermissionService &permissions, ILogger &log, IClock &clock, const Config &config)
    : db_(db),
      shop_(shop),
      accounts_(accounts),
      audit_(audit),
      world_(world),
      forms_(forms),
      messages_(messages),
      permissions_(permissions),
      log_(log),
      clock_(clock),
      config_(config)
{
}

const ShopItemConfig *ShopService::find_item(std::string_view item_id) const
{
    for (const ShopItemConfig &item : config_.shop.items) {
        if (item.id == item_id) {
            return &item;
        }
    }
    return nullptr;
}

std::vector<const ShopItemConfig *> ShopService::visible_items(const Uuid &uuid) const
{
    std::vector<const ShopItemConfig *> items;
    for (const ShopItemConfig &item : config_.shop.items) {
        if (!item.enabled) {
            continue;
        }
        if (!item.permission.empty() && !permissions_.has(uuid, item.permission)) {
            continue;
        }
        if (item.buy_price <= 0 && sell_unit_price(item) <= 0) {
            continue;  // nothing tradeable
        }
        items.push_back(&item);
    }
    return items;
}

std::string ShopService::display_name(const ShopItemConfig &item) const
{
    if (!item.display_name.empty()) {
        return item.display_name;
    }
    return strip_namespace(item.item_type);
}

std::string ShopService::price_text(Money amount) const
{
    return edi::format_money(amount, config_.economy.currency_name);
}

Money ShopService::sell_unit_price(const ShopItemConfig &item) const
{
    if (item.sell_price > 0) {
        return item.sell_price;
    }
    if (item.buy_price <= 0) {
        return 0;
    }
    const double ratio = std::clamp(config_.shop.sell_refund_ratio, 0.0, 1.0);
    const double refund = std::floor(static_cast<double>(item.buy_price) * ratio + 1e-9);
    if (refund <= 0.0) {
        return 0;
    }
    if (refund >= static_cast<double>(kMaxMoney)) {
        return kMaxMoney;
    }
    return static_cast<Money>(refund);
}

Outcome<int> ShopService::read_stock(const ShopItemConfig &item) const
{
    Outcome<int> out;
    if (item.max_stock < 0) {
        out.value = -1;
        out.status = Status::success();
        return out;
    }
    Outcome<std::optional<ShopStockRecord>> stored = shop_.get_stock(item.id);
    if (!stored) {
        out.status = std::move(stored.status);
        return out;
    }
    out.value = stored.value.has_value() ? stored.value->stock : item.max_stock;
    out.status = Status::success();
    return out;
}

Status ShopService::ensure_stock_row(const ShopItemConfig &item)
{
    if (item.max_stock < 0) {
        return Status::success();
    }
    Outcome<std::optional<ShopStockRecord>> current = shop_.get_stock(item.id);
    if (!current) {
        return current.status;
    }
    if (current.value.has_value()) {
        return Status::success();
    }
    return shop_.set_stock(item.id, item.max_stock);
}

Status ShopService::guard_submit(const Uuid &uuid, std::string_view key)
{
    const Timestamp now = clock_.now_ms();
    if (last_submit_.size() > 256) {
        for (auto it = last_submit_.begin(); it != last_submit_.end();) {
            const bool stale = now >= it->second.at && (now - it->second.at) >= 10 * kSubmitDedupeMs;
            if (stale) {
                it = last_submit_.erase(it);
            }
            else {
                ++it;
            }
        }
    }
    const std::string map_key = uuid + "|" + std::string(key);
    const auto found = last_submit_.find(map_key);
    if (found != last_submit_.end() && now >= found->second.at &&
        (now - found->second.at) < kSubmitDedupeMs) {
        return Status::failure(StatusCode::conflict, "duplicate shop submission");
    }
    last_submit_[map_key] = SubmitStamp{now};
    return Status::success();
}

void ShopService::open_shop(const PlayerRef &player)
{
    open_shop(player, forms_);
}

void ShopService::open_shop(const PlayerRef &player, IFormService &forms)
{
    pending_confirm_.erase(player.uuid);
    if (!config_.shop.enabled) {
        messages_.send_error(player.uuid, "shop.disabled");
        return;
    }
    open_catalog(player, 0, &forms);
}

// ---------------------------------------------------------------------------
// Catalog / detail / confirmation forms
// ---------------------------------------------------------------------------

void ShopService::open_catalog(const PlayerRef &player, int page, IFormService *open_with)
{
    if (!config_.shop.enabled) {
        messages_.send_error(player.uuid, "shop.disabled");
        return;
    }
    const std::vector<const ShopItemConfig *> items = visible_items(player.uuid);
    const int page_size = std::max(1, config_.shop.page_size);
    const int total = static_cast<int>(items.size());
    const int page_count = total == 0 ? 0 : (total + page_size - 1) / page_size;
    page = std::clamp(page, 0, std::max(0, page_count - 1));

    const std::string locale = messages_.locale_of(player.uuid);
    FormModel form;
    form.kind = FormKind::action;
    form.title = messages_.translate("shop.title", {}, locale);

    Outcome<AccountRecord> account = accounts_.get(player.uuid);
    const std::string balance_text = account ? price_text(account.value.balance) : std::string("?");
    form.controls.push_back(
        FormLabel{messages_.translate("menu.balance.line", {{"balance", balance_text}}, locale)});

    const int begin = page * page_size;
    const int end = std::min(total, begin + page_size);
    for (int i = begin; i < end; ++i) {
        const ShopItemConfig &item = *items[static_cast<std::size_t>(i)];
        std::string text = messages_.translate(
            "shop.item",
            {{"name", display_name(item)},
             {"buy_price", price_text(item.buy_price)},
             {"sell_price", price_text(sell_unit_price(item))}},
            locale);
        Outcome<int> stock = read_stock(item);
        if (stock && stock.value >= 0) {
            text += " [" + std::to_string(stock.value) + "]";
        }
        if (text.size() > kMaxFormTextLength) {
            text = truncate_utf8(text, kMaxFormTextLength);
        }
        form.controls.push_back(
            FormButton{text, "", std::string(kItemPrefix) + item.id, true});
    }

    if (page > 0) {
        form.controls.push_back(FormButton{messages_.translate("menu.button.prev", {}, locale), "",
                                           std::string(kPagePrefix) + std::to_string(page - 1), true});
    }
    if (page + 1 < page_count) {
        form.controls.push_back(FormButton{messages_.translate("menu.button.next", {}, locale), "",
                                           std::string(kPagePrefix) + std::to_string(page + 1), true});
    }
    form.controls.push_back(
        FormButton{messages_.translate("menu.button.close", {}, locale), "", std::string(kActionClose), true});

    const Status opened =
        (open_with ? *open_with : forms_).open(player.uuid, form, [this, player](const FormResponse &response) {
            on_catalog_response(player, response);
        });
    if (!opened) {
        log_.warning("shop: cannot open catalog: " + opened.message);
    }
}

void ShopService::open_item(const PlayerRef &player, std::string_view item_id, IFormService *open_with)
{
    const ShopItemConfig *item = find_item(item_id);
    if (!item || !item->enabled || (!item->permission.empty() && !permissions_.has(player.uuid, item->permission))) {
        open_catalog(player, 0);
        return;
    }
    const std::string locale = messages_.locale_of(player.uuid);
    const std::string name = display_name(*item);
    const Money sell_price = sell_unit_price(*item);

    FormModel form;
    form.kind = FormKind::action;
    form.title = name;
    Outcome<AccountRecord> account = accounts_.get(player.uuid);
    const std::string balance_text = account ? price_text(account.value.balance) : std::string("?");
    form.controls.push_back(
        FormLabel{messages_.translate("menu.balance.line", {{"balance", balance_text}}, locale)});
    form.controls.push_back(
        FormLabel{messages_.translate("shop.item",
                                      {{"name", name},
                                       {"buy_price", price_text(item->buy_price)},
                                       {"sell_price", price_text(sell_price)}},
                                      locale)});

    const int max_units = std::max(0, kShopMaxQuantity / item->amount);
    const Outcome<int> stock = read_stock(*item);
    const int stock_value = stock ? stock.value : -1;
    const auto add_buy = [&](int quantity) {
        if (quantity <= 0 || quantity > max_units || item->buy_price <= 0) {
            return;
        }
        const int items_given = quantity * item->amount;
        const bool can_buy = !(stock_value >= 0 && stock_value < quantity);
        form.controls.push_back(
            FormButton{messages_.translate("shop.buy",
                                           {{"name", name}, {"amount", std::to_string(items_given)}},
                                           locale),
                       "", std::string(kBuyPrefix) + item->id + ":" + std::to_string(quantity), can_buy});
    };
    if (config_.shop.buy_enabled && item->buy_price > 0) {
        add_buy(1);
        add_buy(8);
        add_buy(64);
    }
    if (config_.shop.sell_enabled && sell_price > 0) {
        form.controls.push_back(
            FormButton{messages_.translate("shop.sell",
                                           {{"name", name}, {"amount", std::to_string(item->amount)}},
                                           locale),
                       "", std::string(kSellPrefix) + item->id + ":1", true});
        const Outcome<int> held = world_.count_item(player.uuid, item->item_type);
        const bool has_items = held && held.value >= item->amount;
        form.controls.push_back(
            FormButton{messages_.translate("shop.sell", {{"name", name}, {"amount", "all"}}, locale), "",
                       std::string(kSellPrefix) + item->id + ":0", has_items});
    }
    form.controls.push_back(
        FormButton{messages_.translate("menu.button.back", {}, locale), "", std::string(kActionBack), true});
    form.controls.push_back(
        FormButton{messages_.translate("menu.button.close", {}, locale), "", std::string(kActionClose), true});

    const Status opened =
        (open_with ? *open_with : forms_).open(player.uuid, form, [this, player](const FormResponse &response) {
            on_item_response(player, response);
        });
    if (!opened) {
        log_.warning("shop: cannot open item form: " + opened.message);
    }
}

void ShopService::open_confirm(const PlayerRef &player, const ShopItemConfig &item, int quantity)
{
    Money total = 0;
    if (!mul_money(item.buy_price, quantity, total)) {
        messages_.send_error(player.uuid, "common.error.invalid_amount", {{"amount", std::to_string(quantity)}});
        return;
    }
    pending_confirm_[player.uuid] = PendingConfirm{item.id, quantity, clock_.now_ms()};

    const std::string locale = messages_.locale_of(player.uuid);
    const std::string name = display_name(item);
    const std::int64_t items_given =
        static_cast<std::int64_t>(quantity) * static_cast<std::int64_t>(item.amount);
    FormModel form;
    form.kind = FormKind::message;
    form.title = messages_.translate("shop.title", {}, locale);
    form.content = messages_.translate("shop.confirm.title",
                                       {{"name", name}, {"amount", std::to_string(items_given)}, {"total", price_text(total)}},
                                       locale);
    form.controls.push_back(FormButton{
        messages_.translate("shop.buy", {{"name", name}, {"amount", std::to_string(items_given)}}, locale), "",
        "confirm", true});
    form.controls.push_back(
        FormButton{messages_.translate("menu.button.close", {}, locale), "", "cancel", true});

    const Status opened = forms_.open(player.uuid, form, [this, uuid = player.uuid](const FormResponse &response) {
        on_confirm_response(uuid, response);
    });
    if (!opened) {
        pending_confirm_.erase(player.uuid);
        log_.warning("shop: cannot open confirmation: " + opened.message);
    }
}

void ShopService::on_catalog_response(const PlayerRef &player, const FormResponse &response)
{
    // A form session lives for up to ten minutes; re-check the command
    // permission on every action so a revoked permission cannot keep buying.
    if (!permissions_.has(player.uuid, "xxhh_edi.command.shop")) {
        forms_.close(player.uuid);
        return;
    }
    if (response.closed || !response.values_valid) {
        return;
    }
    const auto online = world_.find_online(player.uuid);
    if (!online) {
        return;
    }
    const std::string &action = response.action;
    if (action.empty() || std::string_view(action) == kActionClose) {
        return;
    }
    if (std::string_view(action) == kActionBack) {
        open_catalog(*online, 0);
        return;
    }
    if (starts_with(action, kItemPrefix)) {
        open_item(*online, std::string_view(action).substr(kItemPrefix.size()));
        return;
    }
    if (starts_with(action, kPagePrefix)) {
        int page = 0;
        if (parse_int(std::string_view(action).substr(kPagePrefix.size()), page)) {
            open_catalog(*online, page);
        }
    }
}

void ShopService::on_item_response(const PlayerRef &player, const FormResponse &response)
{
    if (!permissions_.has(player.uuid, "xxhh_edi.command.shop")) {
        forms_.close(player.uuid);
        return;
    }
    if (response.closed || !response.values_valid) {
        return;
    }
    const auto online = world_.find_online(player.uuid);
    if (!online) {
        return;
    }
    const std::string &action = response.action;
    if (action.empty() || std::string_view(action) == kActionClose) {
        return;
    }
    if (std::string_view(action) == kActionBack) {
        open_catalog(*online, 0);
        return;
    }
    const auto parse_item_action = [&](std::string_view prefix, std::string &item_id, int &quantity) -> bool {
        if (!starts_with(action, prefix)) {
            return false;
        }
        const std::string_view rest = std::string_view(action).substr(prefix.size());
        const std::size_t last = rest.rfind(':');
        if (last == std::string_view::npos) {
            return false;
        }
        item_id = std::string(rest.substr(0, last));
        return parse_int(rest.substr(last + 1), quantity);
    };

    std::string item_id;
    int quantity = 0;
    if (parse_item_action(kBuyPrefix, item_id, quantity)) {
        if (quantity <= 0) {
            return;
        }
        const ShopItemConfig *item = find_item(item_id);
        if (!item || !item->enabled) {
            open_catalog(*online, 0);
            return;
        }
        execute_buy(*online, *item, quantity);
        return;
    }
    if (parse_item_action(kSellPrefix, item_id, quantity)) {
        if (quantity < 0) {
            return;
        }
        const ShopItemConfig *item = find_item(item_id);
        if (!item || !item->enabled) {
            open_catalog(*online, 0);
            return;
        }
        execute_sell(*online, *item, quantity);
    }
}

void ShopService::on_confirm_response(const Uuid &uuid, const FormResponse &response)
{
    if (!permissions_.has(uuid, "xxhh_edi.command.shop")) {
        forms_.close(uuid);
        pending_confirm_.erase(uuid);
        return;
    }
    const auto found = pending_confirm_.find(uuid);
    if (found == pending_confirm_.end()) {
        return;
    }
    const PendingConfirm pending = found->second;
    pending_confirm_.erase(found);
    if (response.closed || response.message_button != 0) {
        return;  // cancel / closed
    }
    if (clock_.now_ms() >= pending.created_at && clock_.now_ms() - pending.created_at > kConfirmTtlMs) {
        messages_.send_raw(uuid, "Shop: the confirmation expired; please try again.");
        return;
    }
    const auto online = world_.find_online(uuid);
    if (!online) {
        return;
    }
    const ShopItemConfig *item = find_item(pending.item_id);
    if (!item || !item->enabled) {
        messages_.send_error(uuid, "common.error.not_available");
        return;
    }
    const Status status = purchase(*online, item->id, pending.quantity);
    if (!status) {
        report_status(uuid, status);
    }
}

void ShopService::execute_buy(const PlayerRef &player, const ShopItemConfig &item, int quantity)
{
    const int max_units = std::max(0, kShopMaxQuantity / item.amount);
    if (quantity <= 0 || quantity > max_units) {
        report_status(player.uuid,
                      Status::failure(StatusCode::invalid_argument, "quantity exceeds the per-purchase limit"));
        return;
    }
    Money total = 0;
    if (!mul_money(item.buy_price, quantity, total)) {
        report_status(player.uuid, Status::failure(StatusCode::invalid_argument, "total price is too large"));
        return;
    }
    if (config_.shop.require_confirm_over && total >= config_.shop.confirm_threshold) {
        open_confirm(player, item, quantity);
        return;
    }
    const Status status = purchase(player, item.id, quantity);
    if (!status) {
        report_status(player.uuid, status);
    }
}

void ShopService::execute_sell(const PlayerRef &player, const ShopItemConfig &item, int quantity)
{
    const Status status = sell(player, item.id, quantity);
    if (!status) {
        report_status(player.uuid, status);
    }
}

void ShopService::report_status(const Uuid &uuid, const Status &status)
{
    switch (status.code) {
        case StatusCode::out_of_stock:
            messages_.send_error(uuid, "shop.out_of_stock");
            return;
        case StatusCode::insufficient_funds:
            messages_.send_error(uuid, "shop.insufficient_funds");
            return;
        case StatusCode::inventory_full:
            messages_.send_error(uuid, "shop.inventory_full");
            return;
        case StatusCode::permission_denied:
            messages_.send_error(uuid, "common.error.no_permission");
            return;
        case StatusCode::not_available:
            messages_.send_error(uuid, config_.shop.enabled ? "common.error.not_available" : "shop.disabled");
            return;
        case StatusCode::conflict:
            messages_.send_raw(uuid, "Shop: please wait a moment before repeating that.");
            return;
        default:
            messages_.send_raw(uuid, "Shop: " + status.message);
            return;
    }
}

// ---------------------------------------------------------------------------
// Purchase
// ---------------------------------------------------------------------------

Status ShopService::purchase(const PlayerRef &player, std::string_view item_id, int quantity)
{
    if (!config_.shop.enabled) {
        return Status::failure(StatusCode::not_available, "the shop is disabled");
    }
    if (!config_.shop.buy_enabled) {
        return Status::failure(StatusCode::not_available, "buying is disabled");
    }
    const ShopItemConfig *item = find_item(item_id);
    if (!item || !item->enabled) {
        return Status::failure(StatusCode::not_found, "unknown shop item: " + std::string(item_id));
    }
    if (item->buy_price <= 0) {
        return Status::failure(StatusCode::not_available, "this item cannot be bought");
    }
    if (!item->permission.empty() && !permissions_.has(player.uuid, item->permission)) {
        return Status::failure(StatusCode::permission_denied, "missing item permission");
    }
    if (quantity <= 0) {
        return Status::failure(StatusCode::invalid_argument, "quantity must be positive");
    }
    if (!world_.is_online(player.uuid)) {
        return Status::failure(StatusCode::not_available, "player is not online");
    }
    if (world_.is_dead(player.uuid)) {
        return Status::failure(StatusCode::not_available, "player is dead");
    }
    const std::int64_t total_items = static_cast<std::int64_t>(quantity) * static_cast<std::int64_t>(item->amount);
    if (total_items <= 0 || total_items > kShopMaxQuantity) {
        return Status::failure(StatusCode::invalid_argument, "quantity exceeds the per-purchase limit");
    }
    Money total = 0;
    if (!mul_money(item->buy_price, quantity, total)) {
        return Status::failure(StatusCode::invalid_argument, "total price is too large");
    }
    const std::string key = "buy:" + std::string(item_id);
    if (const Status guard = guard_submit(player.uuid, key); !guard) {
        return guard;
    }
    Outcome<bool> capacity =
        world_.can_add_item(player.uuid, item->item_type, static_cast<int>(total_items), item->data);
    if (!capacity) {
        return capacity.status;
    }
    if (!capacity.value) {
        return Status::failure(StatusCode::inventory_full, "inventory cannot hold the purchase");
    }

    const std::string item_key(item_id);
    const std::string ref = make_uuid_v4();
    const bool finite_stock = item->max_stock >= 0;
    const int max_stock = item->max_stock;
    const Money unit_price = item->buy_price;
    int stock_after = -1;
    Money balance_after = 0;

    Status status = db_.transaction([&]() -> Status {
        Status ensured = ensure_stock_row(*item);
        if (!ensured) {
            return ensured;
        }
        Outcome<Money> debit = accounts_.apply_delta(player.uuid, -total, "shop.buy", "", ref, item_key);
        if (!debit) {
            return debit.status;
        }
        balance_after = debit.value;
        if (finite_stock) {
            Outcome<int> consumed = shop_.try_consume(item_key, quantity);
            if (!consumed) {
                return consumed.status;
            }
            stock_after = consumed.value;
        }
        ShopLedgerRecord ledger;
        ledger.at = clock_.now_ms();
        ledger.uuid = player.uuid;
        ledger.item_id = item_key;
        ledger.is_buy = true;
        ledger.quantity = quantity;
        ledger.unit_price = unit_price;
        ledger.total = total;
        ledger.stock_after = stock_after;
        ledger.balance_after = balance_after;
        Status appended = shop_.append_ledger(ledger);
        if (!appended) {
            return appended;
        }
        if (config_.shop.confirm_threshold > 0 && total >= config_.shop.confirm_threshold) {
            const std::string detail =
                item_key + " x" + std::to_string(quantity) + " total=" + price_text(total);
            const std::string actor = player.name.empty() ? player.uuid : player.name;
            return audit_.append(actor, "shop.buy", player.uuid, detail, clock_.now_ms());
        }
        return Status::success();
    });
    if (!status) {
        return status;
    }

    // Delivery happens after the commit; whatever could not be placed is
    // refunded (with stock restored and an extra ledger row) in a new
    // transaction, so money and stock stay consistent. A throwing inventory
    // call must take the same refund path instead of losing the payment.
    Outcome<int> delivered;
    try {
        delivered = world_.give_item(player.uuid, item->item_type, static_cast<int>(total_items), item->data,
                                     item->display_name, item->lore);
    }
    catch (const std::exception &e) {
        log_.error("shop: delivery threw, refunding the whole purchase: " + std::string(e.what()));
        delivered.status = Status::failure(StatusCode::internal_error, "delivery threw");
        delivered.value = static_cast<int>(total_items);
    }
    catch (...) {
        log_.error("shop: delivery threw an unknown exception, refunding the whole purchase");
        delivered.status = Status::failure(StatusCode::internal_error, "delivery threw");
        delivered.value = static_cast<int>(total_items);
    }
    int leftover = static_cast<int>(total_items);
    if (delivered) {
        leftover = std::clamp(delivered.value, 0, static_cast<int>(total_items));
    }
    const int refund_units = leftover > 0 ? leftover / item->amount : 0;
    Money refund = 0;
    bool refund_ok = true;
    if (leftover > 0) {
        if (refund_units > 0) {
            (void)mul_money(unit_price, refund_units, refund);
        }
        const int remainder = leftover % item->amount;
        if (remainder > 0) {
            // A partial unit cannot be restocked, but its proportional share
            // must still be refunded (floor, so the shop never overpays).
            refund += static_cast<Money>(static_cast<std::int64_t>(unit_price) * remainder / item->amount);
        }
        if (refund > 0) {
            refund_ok = compensate_buy(player, item_key, unit_price, item->amount, leftover, ref, finite_stock, max_stock);
        }
    }
    const int delivered_items = static_cast<int>(total_items) - leftover;
    const Money charged = total - (refund_ok ? refund : 0);

    if (!refund_ok) {
        // The purchase itself committed, but the shortage refund did not: never
        // claim a successful purchase that would hide the lost refund.
        messages_.send_raw(player.uuid,
                           "Shop: refund after a failed delivery could not be applied; please contact an administrator.");
    }
    else {
        messages_.send(player.uuid, "shop.bought",
                       {{"name", display_name(*item)},
                        {"amount", std::to_string(delivered_items)},
                        {"total", price_text(charged)}});
    }
    return Status::success();
}

bool ShopService::compensate_buy(const PlayerRef &player, const std::string &item_id, Money unit_price,
                                 int item_amount, int leftover_items, const std::string &ref, bool finite,
                                 int max_stock)
{
    if (item_amount <= 0) {
        return true;
    }
    const int whole_units = leftover_items / item_amount;
    const int remainder = leftover_items % item_amount;
    Money refund = 0;
    if (whole_units > 0 && !mul_money(unit_price, whole_units, refund)) {
        return false;
    }
    if (remainder > 0) {
        // A partial unit cannot be restocked, but its price must still come
        // back; floor the proportional share so the shop never overpays.
        const std::int64_t partial = static_cast<std::int64_t>(unit_price) * remainder / item_amount;
        refund += partial;
    }
    if (refund <= 0) {
        log_.warning("shop: " + std::to_string(leftover_items) +
                     " item(s) could not be delivered and cost less than one minor unit; no refund emitted");
        messages_.send_raw(player.uuid, "Shop: some items could not be delivered.");
        return true;
    }
    const std::string refund_ref = ref + ":refund";
    const Status status = db_.transaction([&]() -> Status {
        Outcome<Money> credited =
            accounts_.apply_delta(player.uuid, refund, "shop.buy.refund", "", refund_ref, item_id);
        if (!credited) {
            return credited.status;
        }
        int stock_after = -1;
        if (finite && whole_units > 0) {
            Outcome<int> increased = shop_.increase(item_id, whole_units, max_stock);
            if (!increased) {
                return increased.status;
            }
            stock_after = increased.value;
        }
        if (whole_units <= 0) {
            // A remainder-only refund (< one unit) cannot be restocked and a
            // shop_ledger row requires quantity > 0, so only the money ledger
            // (written by apply_delta) records this proportional refund.
            return Status::success();
        }
        ShopLedgerRecord record;
        record.at = clock_.now_ms();
        record.uuid = player.uuid;
        record.item_id = item_id;
        record.is_buy = false;  // a return to the shop
        record.quantity = whole_units;
        record.unit_price = unit_price;
        record.total = refund;
        record.stock_after = stock_after;
        record.balance_after = credited.value;
        return shop_.append_ledger(record);
    });
    if (!status) {
        log_.error("shop: refund after a failed delivery failed: " + status.message);
        return false;
    }
    messages_.send_raw(player.uuid, "Shop: " + std::to_string(leftover_items) +
                                        " item(s) could not be delivered; " + price_text(refund) + " refunded.");
    return true;
}

// ---------------------------------------------------------------------------
// Selling
// ---------------------------------------------------------------------------

Status ShopService::sell(const PlayerRef &player, std::string_view item_id, int quantity)
{
    if (!config_.shop.enabled) {
        return Status::failure(StatusCode::not_available, "the shop is disabled");
    }
    if (!config_.shop.sell_enabled) {
        return Status::failure(StatusCode::not_available, "selling is disabled");
    }
    const ShopItemConfig *item = find_item(item_id);
    if (!item || !item->enabled) {
        return Status::failure(StatusCode::not_found, "unknown shop item: " + std::string(item_id));
    }
    const Money unit_price = sell_unit_price(*item);
    if (unit_price <= 0) {
        return Status::failure(StatusCode::not_available, "this item cannot be sold");
    }
    if (!item->permission.empty() && !permissions_.has(player.uuid, item->permission)) {
        return Status::failure(StatusCode::permission_denied, "missing item permission");
    }
    if (quantity < 0) {
        return Status::failure(StatusCode::invalid_argument, "quantity must not be negative");
    }
    if (!world_.is_online(player.uuid)) {
        return Status::failure(StatusCode::not_available, "player is not online");
    }
    if (world_.is_dead(player.uuid)) {
        return Status::failure(StatusCode::not_available, "player is dead");
    }

    const int max_units = std::max(0, kShopMaxQuantity / item->amount);
    Outcome<int> held = world_.count_item(player.uuid, item->item_type);
    if (!held) {
        return held.status;
    }
    const int held_units = held.value / item->amount;
    if (quantity == 0) {
        quantity = held_units;
    }
    else {
        quantity = std::min(quantity, held_units);
    }
    quantity = std::min(quantity, max_units);
    if (quantity <= 0) {
        return Status::failure(StatusCode::not_found, "you do not hold enough of this item");
    }

    const int total_items = quantity * item->amount;
    Money total = 0;
    if (!mul_money(unit_price, quantity, total)) {
        return Status::failure(StatusCode::invalid_argument, "total price is too large");
    }
    const std::string key = "sell:" + std::string(item_id);
    if (const Status guard = guard_submit(player.uuid, key); !guard) {
        return guard;
    }

    const std::string item_key(item_id);
    const std::string ref = make_uuid_v4();
    const bool finite_stock = item->max_stock >= 0;
    int stock_after = -1;
    Money balance_after = 0;

    Status status = db_.transaction([&]() -> Status {
        Status ensured = ensure_stock_row(*item);
        if (!ensured) {
            return ensured;
        }
        if (finite_stock) {
            Outcome<int> increased = shop_.increase(item_key, quantity, item->max_stock);
            if (!increased) {
                return increased.status;
            }
            stock_after = increased.value;
        }
        Outcome<Money> credited = accounts_.apply_delta(player.uuid, total, "shop.sell", "", ref, item_key);
        if (!credited) {
            return credited.status;
        }
        balance_after = credited.value;
        ShopLedgerRecord ledger;
        ledger.at = clock_.now_ms();
        ledger.uuid = player.uuid;
        ledger.item_id = item_key;
        ledger.is_buy = false;
        ledger.quantity = quantity;
        ledger.unit_price = unit_price;
        ledger.total = total;
        ledger.stock_after = stock_after;
        ledger.balance_after = balance_after;
        return shop_.append_ledger(ledger);
    });
    if (!status) {
        return status;  // payment never committed, nothing left the inventory
    }

    // Items leave the inventory only after the payment committed. If the
    // removal fails, a compensating transaction gives the money and stock back.
    Outcome<int> removed;
    try {
        removed = world_.remove_item(player.uuid, item->item_type, total_items, item->data);
    }
    catch (const std::exception &e) {
        log_.error("shop: removing sold items threw: " + std::string(e.what()));
        removed.status = Status::failure(StatusCode::internal_error, "remove threw");
    }
    catch (...) {
        log_.error("shop: removing sold items threw an unknown exception");
        removed.status = Status::failure(StatusCode::internal_error, "remove threw");
    }
    if (!removed) {
        compensate_sell_reverse(player, *item, quantity, total, ref);
        return Status::failure(StatusCode::internal_error, "could not take the sold items");
    }

    messages_.send(player.uuid, "shop.sold",
                   {{"name", display_name(*item)},
                    {"amount", std::to_string(total_items)},
                    {"total", price_text(total)}});
    return Status::success();
}

void ShopService::compensate_sell(const PlayerRef &player, const ShopItemConfig &item, int items)
{
    Outcome<int> returned =
        world_.give_item(player.uuid, item.item_type, items, item.data, item.display_name, item.lore);
    if (!returned || returned.value > 0) {
        log_.error("shop: could not give sold items back after a failed transaction");
        return;
    }
    log_.warning("shop: sell transaction failed; items were returned to the player");
}

void ShopService::compensate_sell_reverse(const PlayerRef &player, const ShopItemConfig &item, int units,
                                          Money total, const std::string &ref)
{
    const std::string item_key(item.id);
    const std::string revert_ref = ref + ":revert";
    const Status status = db_.transaction([&]() -> Status {
        Outcome<Money> debited =
            accounts_.apply_delta(player.uuid, -total, "shop.sell.revert", "", revert_ref, item_key);
        if (!debited) {
            return debited.status;
        }
        int stock_after = -1;
        if (item.max_stock >= 0) {
            Outcome<int> consumed = shop_.try_consume(item_key, units);
            if (!consumed) {
                return consumed.status;
            }
            stock_after = consumed.value;
        }
        ShopLedgerRecord record;
        record.at = clock_.now_ms();
        record.uuid = player.uuid;
        record.item_id = item_key;
        record.is_buy = true;
        record.quantity = units;
        record.unit_price = sell_unit_price(item);
        record.total = total;
        record.stock_after = stock_after;
        record.balance_after = debited.value;
        return shop_.append_ledger(record);
    });
    if (!status) {
        log_.error("shop: could not revert a failed sell: " + status.message);
        return;
    }
    log_.warning("shop: sold items could not be taken; payment and stock were reverted");
}

// ---------------------------------------------------------------------------
// Quote / stock / restock
// ---------------------------------------------------------------------------

Outcome<ShopQuote> ShopService::quote(std::string_view item_id, bool is_buy, int quantity)
{
    Outcome<ShopQuote> out;
    const ShopItemConfig *item = find_item(item_id);
    if (!item || !item->enabled) {
        out.status = Status::failure(StatusCode::not_found, "unknown shop item: " + std::string(item_id));
        return out;
    }
    if (quantity <= 0) {
        out.status = Status::failure(StatusCode::invalid_argument, "quantity must be positive");
        return out;
    }
    if (is_buy && (!config_.shop.buy_enabled || item->buy_price <= 0)) {
        out.status = Status::failure(StatusCode::not_available, "this item cannot be bought");
        return out;
    }
    if (!is_buy && (!config_.shop.sell_enabled || sell_unit_price(*item) <= 0)) {
        out.status = Status::failure(StatusCode::not_available, "this item cannot be sold");
        return out;
    }
    const int max_units = std::max(0, kShopMaxQuantity / item->amount);
    if (quantity > max_units) {
        out.status = Status::failure(StatusCode::invalid_argument, "quantity exceeds the per-purchase limit");
        return out;
    }
    const Money unit_price = is_buy ? item->buy_price : sell_unit_price(*item);
    Money total = 0;
    if (!mul_money(unit_price, quantity, total)) {
        out.status = Status::failure(StatusCode::invalid_argument, "total price is too large");
        return out;
    }
    out.value.item_id = item->id;
    out.value.is_buy = is_buy;
    out.value.quantity = quantity;
    out.value.unit_price = unit_price;
    out.value.total = total;
    out.status = Status::success();
    return out;
}

Outcome<int> ShopService::stock_of(std::string_view item_id)
{
    Outcome<int> out;
    const ShopItemConfig *item = find_item(item_id);
    if (!item) {
        out.status = Status::failure(StatusCode::not_found, "unknown shop item: " + std::string(item_id));
        return out;
    }
    return read_stock(*item);
}

void ShopService::restock_tick()
{
    if (!config_.shop.enabled) {
        return;
    }
    const Timestamp now = clock_.now_ms();
    for (const ShopItemConfig &item : config_.shop.items) {
        if (!item.enabled || item.max_stock < 0 || item.restock_amount <= 0 || item.restock_interval_seconds == 0) {
            continue;
        }
        const auto found = last_restock_.find(item.id);
        if (found == last_restock_.end()) {
            last_restock_.emplace(item.id, now);
            continue;
        }
        if (now >= found->second &&
            (now - found->second) < static_cast<Timestamp>(item.restock_interval_seconds) * 1000) {
            continue;
        }
        found->second = now;
        const Status status = db_.transaction([&]() -> Status {
            Status ensured = ensure_stock_row(item);
            if (!ensured) {
                return ensured;
            }
            Outcome<int> increased = shop_.increase(item.id, item.restock_amount, item.max_stock);
            return increased ? Status::success() : increased.status;
        });
        if (!status) {
            log_.warning("shop: restock failed for " + item.id + ": " + status.message);
        }
    }
}

}  // namespace edi