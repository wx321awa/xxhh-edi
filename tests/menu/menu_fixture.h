// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Fixtures shared by the menu tests: one controller-only fixture (controller
// driven through the public service fakes) and one full module fixture that
// builds a ModuleContext from the same fakes plus the real core registries.

#pragma once

#include <string>

#include "edi/core/event.h"
#include "edi/core/internal/runtime.h"

#include "menu_common.h"
#include "menu_module.h"
#include "menu_fakes.h"

namespace menutest {

inline constexpr const char *kPlayerUuid = "11111111-1111-4111-8111-111111111111";

struct Fixture {
    edi::Config config;
    NullLogger logger;
    ManualClock clock;
    FakeForms forms;
    edi::MessageService messages;
    FakePermissions permissions;
    FakeWorld world;
    edi::MenuEntryRegistry entries;
    FakeRegistrar commands;
    FakeScheduler tasks;
    FakeAccounts accounts;
    NullHomes homes;
    NullWarps warps;
    NullTransactions transactions;
    NullPlayerState player_state;
    FakeCooldowns cooldowns;
    std::string locale{"en_US"};
    edi::Uuid player_uuid{kPlayerUuid};
    edi::PlayerRef player{kPlayerUuid, "Steve"};

    Fixture() : messages(logger, config.messages)
    {
        config.modules.menu = true;
        config.menu.enabled = true;
        config.messages.use_player_locale = true;
        messages.set_config(config.messages);
        permissions.allow_all = true;
        messages.load_builtin_locales();
        messages.set_locale_resolver([this](const edi::Uuid &) { return locale; });
    }

    [[nodiscard]] edi::menu::MenuDeps deps()
    {
        return edi::menu::MenuDeps{config,      logger,      clock,        forms,     messages,
                                   permissions, world,       entries,      commands,  tasks,
                                   accounts,    homes,       warps,        transactions,
                                   player_state, cooldowns};
    }
};

struct ModuleFixture {
    edi::Config config;
    NullLogger logger;
    ManualClock clock;
    FakeForms forms;
    edi::MessageService messages;
    FakePermissions permissions;
    FakeWorld world;
    edi::MenuEntryRegistry entries;
    edi::CommandRegistry registry;
    FakeScheduler tasks;
    FakeAccounts accounts;
    NullDatabase db;
    NullHomes homes;
    NullWarps warps;
    NullTransactions transactions;
    NullDeaths deaths;
    NullPlayerState player_state;
    NullShop shop;
    NullAudit audit;
    FakeCooldowns cooldowns;
    edi::EventHub events;
    edi::MenuModule module;
    edi::ModuleContext context;
    std::string locale{"en_US"};
    edi::Uuid player_uuid{kPlayerUuid};

    ModuleFixture()
        : messages(logger, config.messages),
          registry(logger),
          context{config,          logger,      clock,     db,          homes,      warps,
                  accounts,        transactions, deaths,   player_state, shop,      audit,
                  registry,        events,      forms,     messages,    cooldowns,  tasks,
                  world,           permissions, entries}
    {
        config.modules.menu = true;
        config.menu.enabled = true;
        config.messages.use_player_locale = true;
        messages.set_config(config.messages);
        permissions.allow_all = true;
        messages.load_builtin_locales();
        messages.set_locale_resolver([this](const edi::Uuid &) { return locale; });
    }
};

}  // namespace menutest