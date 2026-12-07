// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Economy module: /balance (+ bal, money), /pay, /baltop, /eco. Registers the
// balance menu entry and keeps accounts fresh on join/quit. All balance changes
// are delegated to EconomyService, which drives one SQLite transaction per
// mutation and writes the economy_transactions ledger row in the same commit.

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "economy_service_impl.h"

#include "edi/core/internal/module_catalog.h"
#include "edi/core/internal/util.h"

namespace {

constexpr int kBalanceHistory = 5;
constexpr int kMenuOrderBalance = 40;

class EconomyModule final : public edi::IModule {
public:
    [[nodiscard]] edi::ModuleId id() const override { return edi::ModuleId::economy; }
    [[nodiscard]] std::string_view name() const override { return "economy"; }

    edi::Status initialize(edi::ModuleContext &context) override;
    void shutdown() override;

private:
    [[nodiscard]] bool active() const { return config_ != nullptr && config_->economy.enabled; }

    bool cmd_balance(edi::CommandInvocation &invocation);
    bool cmd_pay(edi::CommandInvocation &invocation);
    bool cmd_baltop(edi::CommandInvocation &invocation);
    bool cmd_eco(edi::CommandInvocation &invocation);

    void open_balance(const edi::PlayerRef &player, edi::IFormService &forms);
    void send(edi::CommandInvocation &invocation, std::string_view key, edi::Placeholders placeholders = {},
              bool error = false);
    void send_raw_error(edi::CommandInvocation &invocation, std::string_view text);
    void report_status(edi::CommandInvocation &invocation, const edi::Status &status, std::string_view amount_text,
                       std::string_view target_name);
    [[nodiscard]] std::string locale_of(const edi::ISender &sender) const;

    edi::Config *config_{nullptr};
    edi::ILogger *log_{nullptr};
    edi::IAccountRepository *accounts_{nullptr};
    edi::ITransactionLog *transactions_{nullptr};
    edi::IMessageService *messages_{nullptr};
    edi::IEventRegistrar *events_{nullptr};
    edi::IMenuEntryRegistry *menu_entries_{nullptr};
    std::unique_ptr<edi::EconomyService> service_;
    edi::EventToken join_token_{0};
    edi::EventToken quit_token_{0};
};

edi::Status EconomyModule::initialize(edi::ModuleContext &context)
{
    config_ = &context.config;
    log_ = &context.log;
    accounts_ = &context.accounts;
    transactions_ = &context.transactions;
    messages_ = &context.messages;
    events_ = &context.events;
    menu_entries_ = &context.menu_entries;

    service_ = std::make_unique<edi::EconomyService>(context.db, context.accounts, context.audit, context.world,
                                                     context.messages, context.clock, context.config);

    context.commands.bind("balance", [this](edi::CommandInvocation &inv) { return cmd_balance(inv); });
    context.commands.bind("pay", [this](edi::CommandInvocation &inv) { return cmd_pay(inv); });
    context.commands.bind("baltop", [this](edi::CommandInvocation &inv) { return cmd_baltop(inv); });
    context.commands.bind("eco", [this](edi::CommandInvocation &inv) { return cmd_eco(inv); });

    join_token_ = context.events.subscribe_join([this](const edi::JoinEvent &event) {
        if (!active()) {
            return;
        }
        const edi::Status status = service_->ensure_account(event.player);
        if (!status) {
            log_->warning("economy: cannot create account for " + event.player.name + ": " + status.message);
        }
    });
    quit_token_ = context.events.subscribe_quit([this](const edi::QuitEvent &event) {
        if (!active()) {
            return;
        }
        edi::Outcome<edi::AccountRecord> account = accounts_->get(event.player.uuid);
        if (!account) {
            return;
        }
        (void)accounts_->touch_login(event.player.uuid, event.player.name, account.value.locale, event.at);
    });

    edi::MenuEntry entry;
    entry.id = std::string(edi::kMenuEntryBalance);
    entry.label = context.messages.translate("menu.entry.balance", {}, context.config.messages.default_locale);
    entry.icon.clear();
    entry.order = kMenuOrderBalance;
    entry.permission = std::string("xxhh_edi.command.balance");
    entry.visible = [this](const edi::MenuContext &) { return active(); };
    entry.open = [this](const edi::MenuContext &menu) { open_balance(menu.player, menu.forms); };
    context.menu_entries.add(std::move(entry));

    log_->info("economy module initialized");
    return edi::Status::success();
}

void EconomyModule::shutdown()
{
    if (events_ != nullptr) {
        if (join_token_ != 0) {
            events_->unsubscribe(join_token_);
        }
        if (quit_token_ != 0) {
            events_->unsubscribe(quit_token_);
        }
    }
    if (menu_entries_ != nullptr) {
        menu_entries_->remove(edi::kMenuEntryBalance);
    }
    join_token_ = 0;
    quit_token_ = 0;
    service_.reset();
    config_ = nullptr;
    log_ = nullptr;
    accounts_ = nullptr;
    transactions_ = nullptr;
    messages_ = nullptr;
    events_ = nullptr;
    menu_entries_ = nullptr;
}

// ---------------------------------------------------------------------------
// Command handling
// ---------------------------------------------------------------------------

std::string EconomyModule::locale_of(const edi::ISender &sender) const
{
    if (sender.is_player()) {
        return messages_->locale_of(sender.uuid());
    }
    return config_->messages.default_locale;
}

void EconomyModule::send(edi::CommandInvocation &invocation, std::string_view key, edi::Placeholders placeholders,
                         bool error)
{
    if (invocation.sender.is_player()) {
        if (error) {
            messages_->send_error(invocation.sender.uuid(), key, placeholders);
        }
        else {
            messages_->send(invocation.sender.uuid(), key, placeholders);
        }
        return;
    }
    const std::string text = messages_->translate(key, placeholders, config_->messages.default_locale);
    if (error) {
        messages_->send_console_error(text);
    }
    else {
        messages_->send_console(text);
    }
}

void EconomyModule::send_raw_error(edi::CommandInvocation &invocation, std::string_view text)
{
    invocation.sender.send_error(text);
}

void EconomyModule::report_status(edi::CommandInvocation &invocation, const edi::Status &status,
                                  std::string_view amount_text, std::string_view target_name)
{
    switch (status.code) {
        case edi::StatusCode::insufficient_funds:
            send(invocation, "economy.pay.insufficient", {}, true);
            return;
        case edi::StatusCode::invalid_argument:
            if (!amount_text.empty()) {
                send(invocation, "common.error.invalid_amount", {{"amount", std::string(amount_text)}}, true);
            }
            else if (!target_name.empty()) {
                send(invocation, "common.error.invalid_name", {{"name", std::string(target_name)}}, true);
            }
            else {
                send_raw_error(invocation, status.message);
            }
            return;
        case edi::StatusCode::not_found:
            if (!target_name.empty()) {
                send(invocation, "common.error.unknown_player", {{"name", std::string(target_name)}}, true);
            }
            else {
                send_raw_error(invocation, status.message);
            }
            return;
        case edi::StatusCode::not_available:
            send(invocation, "common.error.not_available", {}, true);
            return;
        case edi::StatusCode::permission_denied:
            send(invocation, "common.error.no_permission", {}, true);
            return;
        default:
            send_raw_error(invocation, status.message);
            return;
    }
}

bool EconomyModule::cmd_balance(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    (void)service_->ensure_account(player);
    edi::Outcome<edi::Money> balance = service_->balance(player.uuid);
    if (!balance) {
        report_status(invocation, balance.status, "", "");
        return true;
    }
    send(invocation, "economy.balance", {{"balance", service_->format_money(balance.value)}});
    return true;
}

bool EconomyModule::cmd_pay(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() < 2) {
        return false;
    }
    edi::Money amount = 0;
    if (!edi::parse_money(invocation.args[1], amount)) {
        send(invocation, "common.error.invalid_amount", {{"amount", invocation.args[1]}}, true);
        return true;
    }
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    const edi::Status status = service_->pay(player, invocation.args[0], amount, "");
    if (!status) {
        report_status(invocation, status, invocation.args[1], invocation.args[0]);
        return true;
    }
    return true;
}

bool EconomyModule::cmd_baltop(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    int page = 1;
    if (!invocation.args.empty() && !edi::parse_int(invocation.args[0], page)) {
        send(invocation, "common.error.invalid_amount", {{"amount", invocation.args[0]}}, true);
        return true;
    }
    page = std::max(1, page);
    const int page_size = service_->baltop_page_size();
    const int offset = (page - 1) * page_size;
    edi::Outcome<std::vector<edi::BalanceEntry>> top = service_->top(page_size, offset);
    if (!top) {
        send_raw_error(invocation, top.status.message);
        return true;
    }
    const std::string locale = locale_of(invocation.sender);
    if (top.value.empty()) {
        invocation.sender.send_message(messages_->translate("economy.baltop.empty", {}, locale));
        return true;
    }
    invocation.sender.send_message(messages_->translate("economy.baltop.header", {}, locale));
    for (std::size_t i = 0; i < top.value.size(); ++i) {
        const edi::BalanceEntry &entry = top.value[i];
        const int rank = offset + static_cast<int>(i) + 1;
        invocation.sender.send_message(messages_->translate(
            "economy.baltop.row",
            {{"rank", std::to_string(rank)},
             {"player", entry.name},
             {"balance", service_->format_money(entry.balance)}},
            locale));
    }
    return true;
}

bool EconomyModule::cmd_eco(edi::CommandInvocation &invocation)
{
    if (!active()) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (invocation.args.size() < 3) {
        return false;
    }
    edi::Money amount = 0;
    if (!edi::parse_money(invocation.args[2], amount)) {
        send(invocation, "common.error.invalid_amount", {{"amount", invocation.args[2]}}, true);
        return true;
    }
    std::string reason;
    for (std::size_t i = 3; i < invocation.args.size(); ++i) {
        if (!reason.empty()) {
            reason.push_back(' ');
        }
        reason += invocation.args[i];
    }
    const edi::Status status =
        service_->admin_apply(invocation.args[0], invocation.args[1], amount, reason, invocation.sender.name());
    if (!status) {
        report_status(invocation, status, invocation.args[2], invocation.args[1]);
        return true;
    }
    send(invocation, "economy.eco.applied",
         {{"action", edi::to_lower(invocation.args[0])},
          {"amount", service_->format_money(amount)},
          {"target", invocation.args[1]}});
    return true;
}

void EconomyModule::open_balance(const edi::PlayerRef &player, edi::IFormService &forms)
{
    if (!active()) {
        messages_->send_error(player.uuid, "common.error.not_available");
        return;
    }
    const std::string locale = messages_->locale_of(player.uuid);
    edi::FormModel form;
    form.kind = edi::FormKind::action;
    form.title = messages_->translate("menu.entry.balance", {}, locale);

    edi::Outcome<edi::Money> balance = service_->balance(player.uuid);
    const std::string balance_text = balance ? service_->format_money(balance.value) : std::string("?");
    form.controls.push_back(
        edi::FormLabel{messages_->translate("economy.balance", {{"balance", balance_text}}, locale)});

    edi::Outcome<std::vector<edi::TransactionRecord>> recent = transactions_->list(player.uuid, kBalanceHistory, 0);
    if (recent) {
        for (const edi::TransactionRecord &record : recent.value) {
            std::string line = service_->format_money(record.delta) + "  " + record.reason;
            if (!record.counterparty.empty()) {
                line += "  " + record.counterparty;
            }
            form.controls.push_back(edi::FormLabel{line});
        }
    }

    form.controls.push_back(
        edi::FormButton{messages_->translate("menu.button.close", {}, locale), "", std::string(edi::kActionClose), true});
    const edi::Status opened = forms.open(player.uuid, form, [](const edi::FormResponse &) {});
    if (!opened) {
        log_->warning("economy: cannot open the balance form: " + opened.message);
    }
}

}  // namespace

EDI_REGISTER_MODULE(edi::ModuleId::economy, EconomyModule)