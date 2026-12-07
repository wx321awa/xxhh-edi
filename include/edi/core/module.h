// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Module boundary contract. Every feature module implements IModule and is
// initialized exactly once, in the order documented in docs/architecture.md.
// Header-only: standard library + edi headers only.

#pragma once

#include <string>
#include <string_view>

#include "edi/core/clock.h"
#include "edi/core/command.h"
#include "edi/core/config.h"
#include "edi/core/contract.h"
#include "edi/core/database.h"
#include "edi/core/event.h"
#include "edi/core/form.h"
#include "edi/core/log.h"
#include "edi/core/messaging.h"
#include "edi/core/services.h"

namespace edi {

/// Every dependency a module may use. The object is owned by the core module
/// and remains valid from initialize() until shutdown() returns.
struct ModuleContext {
    Config &config;
    ILogger &log;
    IClock &clock;

    IDatabase &db;
    IHomeRepository &homes;
    IWarpRepository &warps;
    IAccountRepository &accounts;
    ITransactionLog &transactions;
    IDeathRepository &deaths;
    IPlayerStateRepository &player_state;
    IShopRepository &shop;
    IAuditLog &audit;

    ICommandRegistrar &commands;
    IEventRegistrar &events;
    IFormService &forms;
    IMessageService &messages;
    ICooldownService &cooldowns;
    ITaskScheduler &tasks;
    IWorldAccess &world;
    IPermissionService &permissions;
    IMenuEntryRegistry &menu_entries;
};

class IModule {
public:
    virtual ~IModule() = default;

    [[nodiscard]] virtual ModuleId id() const = 0;
    [[nodiscard]] virtual std::string_view name() const = 0;

    /// Register commands, event handlers and menu entries, and open caches.
    /// Must not perform slow I/O. Returning a failed Status aborts plugin
    /// enable; the core runs shutdown() on already-initialized modules.
    virtual Status initialize(ModuleContext &context) = 0;

    /// Unregister handlers and flush state. Called in reverse initialization
    /// order. Must not throw.
    virtual void shutdown() = 0;
};

}  // namespace edi