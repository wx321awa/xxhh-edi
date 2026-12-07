// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// /suicide module: confirmation form + death request. The actual death record is
// owned by the core PlayerDeathEvent handler (deaths + player_state); this
// module only cancels pending confirmations and adds the audit trail.

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "suicide_service_impl.h"

#include "modules/teleport/teleport_common.h"

#include "edi/core/internal/module_catalog.h"

namespace {

constexpr int kMenuOrderSuicide = 60;

class SuicideModule final : public edi::IModule {
public:
    [[nodiscard]] edi::ModuleId id() const override { return edi::ModuleId::suicide; }
    [[nodiscard]] std::string_view name() const override { return "suicide"; }

    edi::Status initialize(edi::ModuleContext &context) override;
    void shutdown() override;

private:
    bool cmd_suicide(edi::CommandInvocation &invocation);
    void send(edi::CommandInvocation &invocation, std::string_view key, edi::Placeholders placeholders = {},
              bool error = false);
    [[nodiscard]] std::string locale_of(const edi::ISender &sender) const;

    edi::Config *config_{nullptr};
    edi::ILogger *log_{nullptr};
    edi::IMessageService *messages_{nullptr};
    edi::IEventRegistrar *events_{nullptr};
    edi::IMenuEntryRegistry *menu_entries_{nullptr};
    std::unique_ptr<edi::suicide::SuicideService> service_;
    edi::EventToken death_token_{0};
    edi::EventToken quit_token_{0};
};

std::string SuicideModule::locale_of(const edi::ISender &sender) const
{
    if (sender.is_player()) {
        return messages_->locale_of(sender.uuid());
    }
    return config_->messages.default_locale;
}

void SuicideModule::send(edi::CommandInvocation &invocation, std::string_view key, edi::Placeholders placeholders,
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

edi::Status SuicideModule::initialize(edi::ModuleContext &context)
{
    config_ = &context.config;
    log_ = &context.log;
    messages_ = &context.messages;
    events_ = &context.events;
    menu_entries_ = &context.menu_entries;

    edi::suicide::SuicideDeps deps{context.config, context.log,   context.clock,       context.messages,
                                   context.forms,  context.world, context.permissions, context.tasks,
                                   context.audit};
    service_ = std::make_unique<edi::suicide::SuicideService>(deps);

    context.commands.bind("suicide", [this](edi::CommandInvocation &inv) { return cmd_suicide(inv); });

    death_token_ = context.events.subscribe_death([this](const edi::DeathEvent &event) {
        if (service_) {
            service_->cancel(event.player.uuid);
        }
    });
    quit_token_ = context.events.subscribe_quit([this](const edi::QuitEvent &event) {
        if (service_) {
            service_->cancel(event.player.uuid);
        }
    });

    edi::MenuEntry entry;
    entry.id = std::string(edi::kMenuEntrySuicide);
    entry.label = context.messages.translate("menu.entry.suicide", {}, context.config.messages.default_locale);
    entry.order = kMenuOrderSuicide;
    entry.permission = std::string("xxhh_edi.command.suicide");
    entry.visible = [this](const edi::MenuContext &) {
        return config_ != nullptr && config_->modules.suicide;
    };
    entry.open = [this](const edi::MenuContext &menu) {
        if (service_ != nullptr) {
            service_->open_confirm_menu(menu.player, menu.forms);
        }
    };
    context.menu_entries.add(std::move(entry));

    log_->info("suicide module initialized (confirmation expires after " +
               std::to_string(edi::kSuicideConfirmSeconds) + "s)");
    return edi::Status::success();
}

void SuicideModule::shutdown()
{
    if (events_ != nullptr) {
        if (death_token_ != 0) {
            events_->unsubscribe(death_token_);
        }
        if (quit_token_ != 0) {
            events_->unsubscribe(quit_token_);
        }
    }
    death_token_ = 0;
    quit_token_ = 0;
    if (service_) {
        service_->clear();
    }
    service_.reset();
    if (menu_entries_ != nullptr) {
        menu_entries_->remove(edi::kMenuEntrySuicide);
    }
    config_ = nullptr;
    log_ = nullptr;
    messages_ = nullptr;
    events_ = nullptr;
    menu_entries_ = nullptr;
}

bool SuicideModule::cmd_suicide(edi::CommandInvocation &invocation)
{
    if (!config_->modules.suicide) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    if (!invocation.args.empty()) {
        return false;
    }
    const edi::PlayerRef player{invocation.sender.uuid(), invocation.sender.name()};
    const edi::Status status = service_->request(player);
    if (status) {
        return true;
    }
    if (status.code == edi::StatusCode::not_found || status.code == edi::StatusCode::not_available) {
        send(invocation, "common.error.not_available", {}, true);
        return true;
    }
    invocation.sender.send_error(
        edi::teleport::local_text(locale_of(invocation.sender), "Cannot start the confirmation: ",
                                  "无法开始确认：") +
        status.message);
    return true;
}

}  // namespace

EDI_REGISTER_MODULE(edi::ModuleId::suicide, SuicideModule)