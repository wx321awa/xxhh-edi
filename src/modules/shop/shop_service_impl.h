// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Shop logic: TOML price table, SQLite stock and ledgers, the ActionForm
// catalog/details GUI, MessageForm confirmation and the anti-replay guard.
// The class depends only on edi contracts, so the headless tests drive the same
// purchase/sell/forms code paths the plugin uses.
//
// Invariants:
//   * every purchase/sell runs balance, stock and both ledger rows in one
//     BEGIN IMMEDIATE transaction (IAccountRepository/IShopRepository join it);
//   * prices and quantities are recomputed server side from config, never taken
//     from the form payload;
//   * delivery failures are compensated with a refund transaction + ledger row.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "edi/core/clock.h"
#include "edi/core/config.h"
#include "edi/core/database.h"
#include "edi/core/form.h"
#include "edi/core/log.h"
#include "edi/core/messaging.h"
#include "edi/core/services.h"
#include "edi/modules/shop/shop_service.h"

namespace edi {

class ShopService final : public IShopService {
public:
    ShopService(IDatabase &db, IShopRepository &shop, IAccountRepository &accounts, IAuditLog &audit,
                IWorldAccess &world, IFormService &forms, IMessageService &messages,
                IPermissionService &permissions, ILogger &log, IClock &clock, const Config &config);

    void open_shop(const PlayerRef &player) override;
    /// Same, but the immediately opened catalog uses `forms` (the menu module
    /// hands out a decorated form service with a "return to hub" button).
    void open_shop(const PlayerRef &player, IFormService &forms);

    Status purchase(const PlayerRef &player, std::string_view item_id, int quantity) override;
    Status sell(const PlayerRef &player, std::string_view item_id, int quantity) override;

    [[nodiscard]] Outcome<ShopQuote> quote(std::string_view item_id, bool is_buy, int quantity) override;
    [[nodiscard]] Outcome<int> stock_of(std::string_view item_id) override;

    /// Advance the periodic restock schedule. Driven by the module timer and
    /// called directly by the tests.
    void restock_tick();

private:
    struct SubmitStamp {
        Timestamp at{0};
    };

    struct PendingConfirm {
        std::string item_id{};
        int quantity{0};
        Timestamp created_at{0};
    };

    [[nodiscard]] const ShopItemConfig *find_item(std::string_view item_id) const;
    [[nodiscard]] std::vector<const ShopItemConfig *> visible_items(const Uuid &uuid) const;
    [[nodiscard]] std::string display_name(const ShopItemConfig &item) const;
    [[nodiscard]] std::string price_text(Money amount) const;
    [[nodiscard]] Money sell_unit_price(const ShopItemConfig &item) const;
    [[nodiscard]] Outcome<int> read_stock(const ShopItemConfig &item) const;

    /// Inside the caller's transaction: create the stock row at max_stock the
    /// first time a finite-stock item is touched.
    Status ensure_stock_row(const ShopItemConfig &item);

    [[nodiscard]] Status guard_submit(const Uuid &uuid, std::string_view key);

    [[nodiscard]] bool compensate_buy(const PlayerRef &player, const std::string &item_id, Money unit_price,
                                      int item_amount, int leftover_items, const std::string &ref, bool finite,
                                      int max_stock);
    void compensate_sell(const PlayerRef &player, const ShopItemConfig &item, int items);
    /// Undo a committed sale when the items could not be removed afterwards.
    void compensate_sell_reverse(const PlayerRef &player, const ShopItemConfig &item, int units, Money total,
                                 const std::string &ref);

    void open_catalog(const PlayerRef &player, int page, IFormService *open_with = nullptr);
    void open_item(const PlayerRef &player, std::string_view item_id, IFormService *open_with = nullptr);
    void open_confirm(const PlayerRef &player, const ShopItemConfig &item, int quantity);

    void on_catalog_response(const PlayerRef &player, const FormResponse &response);
    void on_item_response(const PlayerRef &player, const FormResponse &response);
    void on_confirm_response(const Uuid &uuid, const FormResponse &response);

    void execute_buy(const PlayerRef &player, const ShopItemConfig &item, int quantity);
    void execute_sell(const PlayerRef &player, const ShopItemConfig &item, int quantity);
    void report_status(const Uuid &uuid, const Status &status);

    IDatabase &db_;
    IShopRepository &shop_;
    IAccountRepository &accounts_;
    IAuditLog &audit_;
    IWorldAccess &world_;
    IFormService &forms_;
    IMessageService &messages_;
    IPermissionService &permissions_;
    ILogger &log_;
    IClock &clock_;
    const Config &config_;

    std::unordered_map<std::string, SubmitStamp> last_submit_;
    std::unordered_map<Uuid, PendingConfirm> pending_confirm_;
    std::unordered_map<std::string, Timestamp> last_restock_;
};

}  // namespace edi