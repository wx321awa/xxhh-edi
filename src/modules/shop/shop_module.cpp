// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Shop module: /shop, the shop menu entry and the periodic restock timer.
// It owns no business rules itself: ShopService recomputes prices from
// config.toml, charges/credits accounts and moves stock inside one SQLite
// transaction per trade.

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "shop_service_impl.h"

#include "edi/core/internal/module_catalog.h"

namespace {

constexpr int kMenuOrderShop = 50;
constexpr std::uint32_t kRestockTickMs = 60U * 1000U;

class ShopModule final : public edi::IModule {
public:
    [[nodiscard]] edi::ModuleId id() const override { return edi::ModuleId::shop; }
    [[nodiscard]] std::string_view name() const override { return "shop"; }

    edi::Status initialize(edi::ModuleContext &context) override;
    void shutdown() override;

private:
    [[nodiscard]] bool active() const { return config_ != nullptr && config_->shop.enabled; }
    bool cmd_shop(edi::CommandInvocation &invocation);

    edi::Config *config_{nullptr};
    edi::ILogger *log_{nullptr};
    edi::IMessageService *messages_{nullptr};
    edi::ITaskScheduler *tasks_{nullptr};
    edi::IMenuEntryRegistry *menu_entries_{nullptr};
    std::unique_ptr<edi::ShopService> service_;
    edi::TaskToken restock_token_{0};
};

edi::Status ShopModule::initialize(edi::ModuleContext &context)
{
    config_ = &context.config;
    log_ = &context.log;
    messages_ = &context.messages;
    tasks_ = &context.tasks;
    menu_entries_ = &context.menu_entries;

    service_ = std::make_unique<edi::ShopService>(context.db, context.shop, context.accounts, context.audit,
                                                  context.world, context.forms, context.messages,
                                                  context.permissions, context.log, context.clock, context.config);

    context.commands.bind("shop", [this](edi::CommandInvocation &inv) { return cmd_shop(inv); });

    const bool needs_restock =
        std::any_of(context.config.shop.items.begin(), context.config.shop.items.end(),
                    [](const edi::ShopItemConfig &item) {
                        return item.enabled && item.max_stock >= 0 && item.restock_amount > 0 &&
                               item.restock_interval_seconds > 0;
                    });
    if (needs_restock) {
        restock_token_ = context.tasks.run_timer(kRestockTickMs, kRestockTickMs, [this]() {
            if (service_) {
                service_->restock_tick();
            }
        });
        log_->info("shop module scheduled the periodic restock tick");
    }

    edi::MenuEntry entry;
    entry.id = std::string(edi::kMenuEntryShop);
    entry.label = context.messages.translate("menu.entry.shop", {}, context.config.messages.default_locale);
    entry.icon.clear();
    entry.order = kMenuOrderShop;
    entry.permission = std::string("xxhh_edi.command.shop");
    entry.visible = [this](const edi::MenuContext &) { return active(); };
    entry.open = [this](const edi::MenuContext &menu) {
        if (service_) {
            service_->open_shop(menu.player, menu.forms);
        }
    };
    context.menu_entries.add(std::move(entry));

    log_->info("shop module initialized (" + std::to_string(context.config.shop.items.size()) + " item(s))");
    return edi::Status::success();
}

void ShopModule::shutdown()
{
    if (tasks_ != nullptr && restock_token_ != 0) {
        try {
            tasks_->cancel(restock_token_);
        }
        catch (...) {
            // The scheduler may already be shutting down.
        }
    }
    restock_token_ = 0;
    if (menu_entries_ != nullptr) {
        menu_entries_->remove(edi::kMenuEntryShop);
    }
    service_.reset();
    config_ = nullptr;
    log_ = nullptr;
    messages_ = nullptr;
    tasks_ = nullptr;
    menu_entries_ = nullptr;
}

bool ShopModule::cmd_shop(edi::CommandInvocation &invocation)
{
    if (!invocation.sender.is_player()) {
        return false;
    }
    if (!active()) {
        messages_->send_error(invocation.sender.uuid(), "shop.disabled");
        return true;
    }
    service_->open_shop(edi::PlayerRef{invocation.sender.uuid(), invocation.sender.name()});
    return true;
}

}  // namespace

EDI_REGISTER_MODULE(edi::ModuleId::shop, ShopModule)