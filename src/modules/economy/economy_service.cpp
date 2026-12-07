// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "economy_service_impl.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "edi/core/internal/util.h"

namespace edi {
namespace {

[[nodiscard]] std::string trim_copy(std::string_view text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    const auto is_space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (begin < end && is_space(text[begin])) {
        ++begin;
    }
    while (end > begin && is_space(text[end - 1])) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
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

EconomyService::EconomyService(IDatabase &db, IAccountRepository &accounts, IAuditLog &audit, IWorldAccess &world,
                               IMessageService &messages, IClock &clock, const Config &config)
    : db_(db),
      accounts_(accounts),
      audit_(audit),
      world_(world),
      messages_(messages),
      clock_(clock),
      config_(config)
{
}

Status EconomyService::ensure_account(const PlayerRef &player)
{
    Outcome<AccountRecord> account = accounts_.get_or_create(player, config_.economy.starting_balance);
    return account.status;
}

Outcome<Money> EconomyService::balance(const Uuid &uuid)
{
    Outcome<Money> out;
    Outcome<AccountRecord> account = accounts_.get(uuid);
    if (!account) {
        out.status = std::move(account.status);
        return out;
    }
    out.value = account.value.balance;
    out.status = Status::success();
    return out;
}

Outcome<EconomyService::Resolved> EconomyService::resolve_player(std::string_view raw_name) const
{
    Outcome<Resolved> out;
    const std::string name = trim_copy(raw_name);
    if (!is_valid_player_name(name)) {
        out.status = Status::failure(StatusCode::invalid_argument, "invalid player name: " + name);
        return out;
    }

    if (const auto online = world_.find_online(name)) {
        // The player is online: make sure the account exists before any
        // transfer touches the players table.
        Outcome<AccountRecord> account = accounts_.get_or_create(*online, config_.economy.starting_balance);
        if (!account) {
            out.status = std::move(account.status);
            return out;
        }
        out.value = Resolved{online->uuid, online->name, true};
        out.status = Status::success();
        return out;
    }

    Outcome<AccountRecord> stored = accounts_.get_by_name(name);
    if (!stored) {
        out.status = Status::failure(StatusCode::not_found, "unknown player: " + name);
        return out;
    }
    out.value = Resolved{stored.value.uuid, stored.value.name, false};
    out.status = Status::success();
    return out;
}

Status EconomyService::pay(const PlayerRef &from, std::string_view target_name, Money amount, std::string_view note)
{
    if (!is_valid_uuid(from.uuid)) {
        return Status::failure(StatusCode::invalid_argument, "sender has no valid player identity");
    }
    if (amount <= 0) {
        return Status::failure(StatusCode::invalid_argument, "amount must be positive");
    }
    if (amount > config_.economy.max_balance) {
        return Status::failure(StatusCode::invalid_argument, "amount exceeds the configured maximum");
    }
    if (!from.name.empty() && iequals(trim_copy(target_name), from.name)) {
        return Status::failure(StatusCode::invalid_argument, "cannot pay yourself");
    }

    Outcome<Resolved> target = resolve_player(target_name);
    if (!target) {
        return target.status;
    }
    if (target.value.uuid == from.uuid) {
        return Status::failure(StatusCode::invalid_argument, "cannot pay yourself");
    }
    if (!target.value.online && !config_.economy.allow_offline_pay) {
        return Status::failure(StatusCode::not_available, "offline payments are disabled");
    }

    Outcome<AccountRecord> sender = accounts_.get_or_create(from, config_.economy.starting_balance);
    if (!sender) {
        return sender.status;
    }

    const std::string trimmed_note = trim_copy(note);
    const std::string reason =
        trimmed_note.empty() ? std::string("pay") : std::string("pay:") + truncate_utf8(trimmed_note, kMaxReasonLength);
    const std::string ref = make_uuid_v4();

    const Status transferred = accounts_.transfer(from.uuid, target.value.uuid, amount, reason, ref);
    if (!transferred) {
        return transferred;
    }

    const std::string amount_text = format_money(amount);
    messages_.send(from.uuid, "economy.pay.sent",
                   {{"amount", amount_text}, {"target", target.value.name}});
    messages_.send(target.value.uuid, "economy.pay.received",
                   {{"amount", amount_text}, {"player", from.name.empty() ? std::string("?") : from.name}});
    return Status::success();
}

Outcome<std::vector<BalanceEntry>> EconomyService::top(int limit, int offset)
{
    Outcome<std::vector<BalanceEntry>> out;
    if (limit <= 0) {
        out.status = Status::failure(StatusCode::invalid_argument, "limit must be positive");
        return out;
    }
    if (offset < 0) {
        out.status = Status::failure(StatusCode::invalid_argument, "offset must not be negative");
        return out;
    }
    return accounts_.top_balances(limit, offset);
}

Status EconomyService::admin_apply(std::string_view action, std::string_view player_name, Money amount,
                                   std::string_view reason, std::string_view actor)
{
    const std::string op = to_lower(trim_copy(action));
    if (op != "give" && op != "take" && op != "set") {
        return Status::failure(StatusCode::invalid_argument, "action must be give, take or set");
    }
    if (op != "set" && amount <= 0) {
        return Status::failure(StatusCode::invalid_argument, "amount must be positive");
    }
    if (amount < 0) {
        return Status::failure(StatusCode::invalid_argument, "amount must not be negative");
    }
    if (amount > config_.economy.max_balance) {
        return Status::failure(StatusCode::invalid_argument, "amount exceeds the configured maximum");
    }

    Outcome<Resolved> target = resolve_player(player_name);
    if (!target) {
        return target.status;
    }

    const std::string trimmed_reason = trim_copy(reason);
    const std::string why = trimmed_reason.empty() ? ("eco." + op) : truncate_utf8(trimmed_reason, kMaxReasonLength);
    const std::string target_uuid = target.value.uuid;
    const std::string target_name_text = target.value.name;
    const std::string audit_actor(actor.empty() ? "CONSOLE" : actor);

    return db_.transaction([&]() -> Status {
        Outcome<AccountRecord> account = accounts_.get(target_uuid);
        if (!account) {
            return account.status;
        }
        Money delta = 0;
        if (op == "give") {
            delta = amount;
        }
        else if (op == "take") {
            // Never drive the account below zero; the ledger records the amount
            // that was actually removed.
            delta = -std::min<Money>(account.value.balance, amount);
        }
        else {
            delta = amount - account.value.balance;
        }

        // Always apply (even a zero delta) so every /eco invocation leaves a
        // traceable economy_transactions row.
        Outcome<Money> applied = accounts_.apply_delta(target_uuid, delta, why, "", "", "");
        if (!applied) {
            return applied.status;
        }
        const std::string detail = why + " " + format_money(amount);
        return audit_.append(audit_actor, "eco." + op, target_name_text, detail, clock_.now_ms());
    });
}

std::string EconomyService::format_money(Money amount) const
{
    return edi::format_money(amount, config_.economy.currency_name);
}

int EconomyService::baltop_page_size() const
{
    return std::max(1, config_.economy.baltop_page_size);
}

std::string_view EconomyService::currency_name() const
{
    return config_.economy.currency_name;
}

}  // namespace edi