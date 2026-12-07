// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Economy module contract. Money is always in minor units (see types.h).
// Header-only.

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "edi/core/database.h"
#include "edi/core/types.h"

namespace edi {

class IEconomyService {
public:
    virtual ~IEconomyService() = default;

    /// Create the account with the configured starting balance when missing and
    /// refresh name/locale/last_seen.
    virtual Status ensure_account(const PlayerRef &player) = 0;

    [[nodiscard]] virtual Outcome<Money> balance(const Uuid &uuid) = 0;

    /// /pay. Resolves `target_name` online first, then offline in the database
    /// (config economy.allow_offline_pay). Rejects self-payment and amounts <= 0.
    virtual Status pay(const PlayerRef &from, std::string_view target_name, Money amount,
                       std::string_view note) = 0;

    /// Top balances, ordered by balance DESC then uuid. offset = page * size.
    [[nodiscard]] virtual Outcome<std::vector<BalanceEntry>> top(int limit, int offset) = 0;

    /// /eco. `action` is "give", "take" or "set"; `player_name` may be offline.
    /// Applies atomically and writes the audit + ledger rows.
    virtual Status admin_apply(std::string_view action, std::string_view player_name, Money amount,
                               std::string_view reason, std::string_view actor) = 0;

    [[nodiscard]] virtual std::string format_money(Money amount) const = 0;
    [[nodiscard]] virtual int baltop_page_size() const = 0;
    [[nodiscard]] virtual std::string_view currency_name() const = 0;
};

}  // namespace edi