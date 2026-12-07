// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// The menu module: wires the controller into the core event bus and command
// registrar, and exposes IMenuService to the composition root.

#pragma once

#include <memory>

#include "edi/core/config.h"
#include "edi/core/event.h"
#include "edi/core/module.h"
#include "edi/core/services.h"
#include "edi/modules/menu/menu_service.h"

#include "menu_controller.h"

namespace edi {

class MenuModule final : public IModule, public IMenuService {
public:
    MenuModule() = default;
    MenuModule(const MenuModule &) = delete;
    MenuModule &operator=(const MenuModule &) = delete;
    ~MenuModule() override = default;

    [[nodiscard]] ModuleId id() const override { return ModuleId::menu; }
    [[nodiscard]] std::string_view name() const override { return "menu"; }

    Status initialize(ModuleContext &context) override;
    void shutdown() override;

    void open_main(const PlayerRef &player) override;
    void open_page(const PlayerRef &player, int page) override;

private:
    std::unique_ptr<menu::MenuController> controller_;
    IEventRegistrar *events_{nullptr};
    IWorldAccess *world_{nullptr};
    const Config *config_{nullptr};
    EventToken interact_token_{0};
    EventToken quit_token_{0};
    EventToken death_token_{0};
    EventToken join_token_{0};
};

}  // namespace edi