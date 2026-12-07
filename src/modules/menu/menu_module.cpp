// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "menu_module.h"

#include <string>

#include "edi/core/internal/module_catalog.h"

namespace edi {

Status MenuModule::initialize(ModuleContext &context)
{
    if (!context.config.modules.menu) {
        context.log.info("menu: module disabled by configuration");
        return Status::success();
    }
    if (!context.config.menu.enabled) {
        context.log.info("menu: menu.enabled is false, /menu and the clock stay inactive");
        return Status::success();
    }

    controller_ = std::make_unique<menu::MenuController>(menu::MenuDeps{
        context.config,
        context.log,
        context.clock,
        context.forms,
        context.messages,
        context.permissions,
        context.world,
        context.menu_entries,
        context.commands,
        context.tasks,
        context.accounts,
        context.homes,
        context.warps,
        context.transactions,
        context.player_state,
        context.cooldowns,
    });

    events_ = &context.events;
    interact_token_ = events_->subscribe_interact([this](const InteractEvent &event) {
        if (controller_) {
            controller_->handle_interact(event);
        }
    });
    quit_token_ = events_->subscribe_quit([this](const QuitEvent &event) {
        if (controller_) {
            controller_->handle_quit(event);
        }
    });
    death_token_ = events_->subscribe_death([this](const DeathEvent &event) {
        if (controller_) {
            controller_->handle_death(event);
        }
    });
    world_ = &context.world;
    config_ = &context.config;
    join_token_ = events_->subscribe_join([this](const JoinEvent &event) {
        if (config_ == nullptr || world_ == nullptr || !config_->menu.give_clock_on_join) {
            return;
        }
        const std::string name = config_->menu.clock_display_name;
        (void)world_->give_item(event.player.uuid, config_->menu.clock_item, 1, 0, name,
                                config_->menu.clock_lore);
    });

    context.commands.bind("menu", [this](CommandInvocation &invocation) {
        return controller_ ? controller_->handle_menu_command(invocation) : true;
    });
    context.log.info("menu: /menu and the clock item are active");
    return Status::success();
}

void MenuModule::shutdown()
{
    if (events_ != nullptr) {
        if (interact_token_ != 0) {
            events_->unsubscribe(interact_token_);
        }
        if (quit_token_ != 0) {
            events_->unsubscribe(quit_token_);
        }
        if (death_token_ != 0) {
            events_->unsubscribe(death_token_);
        }
        if (join_token_ != 0) {
            events_->unsubscribe(join_token_);
        }
    }
    interact_token_ = 0;
    quit_token_ = 0;
    death_token_ = 0;
    join_token_ = 0;
    world_ = nullptr;
    config_ = nullptr;
    events_ = nullptr;

    if (controller_) {
        controller_->shutdown();
        controller_.reset();
    }
}

void MenuModule::open_main(const PlayerRef &player)
{
    if (controller_) {
        controller_->open_main(player);
    }
}

void MenuModule::open_page(const PlayerRef &player, int page)
{
    if (controller_) {
        controller_->open_page(player, page);
    }
}

}  // namespace edi

namespace edi {
EDI_REGISTER_MODULE(ModuleId::menu, MenuModule)
}  // namespace edi