// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Shop module contract. Catalog/prices come from config.toml (shop.items);
// stock and the purchase ledger persist in SQLite. Purchases are atomic with
// the economy module: one transaction updates balance, stock and both ledgers.
// Header-only.

#pragma once

#include <string>
#include <string_view>

#include "edi/core/types.h"

namespace edi {

struct ShopQuote {
    std::string item_id;
    bool is_buy{true};
    int quantity{0};
    Money unit_price{0};
    Money total{0};
};

class IShopService {
public:
    virtual ~IShopService() = default;

    /// Open the shop form at page 0. Called by /shop and the menu entry.
    virtual void open_shop(const PlayerRef &player) = 0;

    /// Buy `quantity` of `item_id`. Validates permission, stock, balance and
    /// inventory space; charges, decrements stock and appends ledgers inside a
    /// single database transaction, then delivers the items.
    virtual Status purchase(const PlayerRef &player, std::string_view item_id, int quantity) = 0;

    /// Sell `quantity` (0 = everything the player holds of the item). Removes
    /// items first, then credits, restocks and appends ledgers atomically.
    virtual Status sell(const PlayerRef &player, std::string_view item_id, int quantity) = 0;

    [[nodiscard]] virtual Outcome<ShopQuote> quote(std::string_view item_id, bool is_buy, int quantity) = 0;

    /// Current stock; -1 when the item has no finite stock.
    [[nodiscard]] virtual Outcome<int> stock_of(std::string_view item_id) = 0;
};

}  // namespace edi