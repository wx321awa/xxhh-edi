// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Economy business logic (balances, /pay, /baltop, /eco). The class depends only
// on the edi contracts, never on an Endstone SDK header, so the headless tests
// exercise the exact code the plugin runs.
//
// Every mutation goes through IAccountRepository, which performs the balance
// update and the economy_transactions row inside one BEGIN IMMEDIATE
// transaction. The audit row for /eco joins that same transaction via IDatabase.

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "edi/core/clock.h"
#include "edi/core/config.h"
#include "edi/core/database.h"
#include "edi/core/log.h"
#include "edi/core/messaging.h"
#include "edi/core/services.h"
#include "edi/modules/economy/economy_service.h"

namespace edi {

class EconomyService final : public IEconomyService {
public:
    EconomyService(IDatabase &db, IAccountRepository &accounts, IAuditLog &audit, IWorldAccess &world,
                   IMessageService &messages, IClock &clock, const Config &config);

    Status ensure_account(const PlayerRef &player) override;

    [[nodiscard]] Outcome<Money> balance(const Uuid &uuid) override;

    Status pay(const PlayerRef &from, std::string_view target_name, Money amount, std::string_view note) override;

    [[nodiscard]] Outcome<std::vector<BalanceEntry>> top(int limit, int offset) override;

    Status admin_apply(std::string_view action, std::string_view player_name, Money amount, std::string_view reason,
                       std::string_view actor) override;

    [[nodiscard]] std::string format_money(Money amount) const override;
    [[nodiscard]] int baltop_page_size() const override;
    [[nodiscard]] std::string_view currency_name() const override;

private:
    struct Resolved {
        Uuid uuid{};
        std::string name{};
        bool online{false};
    };

    /// Resolve a name online first, then in the players table. An online player
    /// without an account row gets one at the configured starting balance.
    [[nodiscard]] Outcome<Resolved> resolve_player(std::string_view name) const;

    IDatabase &db_;
    IAccountRepository &accounts_;
    IAuditLog &audit_;
    IWorldAccess &world_;
    IMessageService &messages_;
    IClock &clock_;
    const Config &config_;
};

}  // namespace edi