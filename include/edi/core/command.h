// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Command dispatch contract. The core module adapts an Endstone
// CommandSender to ISender; modules only see ISender and CommandInvocation.
// Header-only: standard library + edi headers; Endstone types are only
// forward-declared.

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "edi/core/contract.h"
#include "edi/core/types.h"

namespace endstone {
class Player;
}  // namespace endstone

namespace edi {

enum class SenderKind : std::uint8_t {
    player = 0,
    console,
    block,
};

class ISender {
public:
    virtual ~ISender() = default;

    [[nodiscard]] virtual SenderKind kind() const = 0;
    [[nodiscard]] virtual bool is_player() const = 0;
    [[nodiscard]] virtual bool is_console() const = 0;

    /// Display name: player name, "CONSOLE" or a block description.
    [[nodiscard]] virtual std::string name() const = 0;

    /// Player UUID; empty for console and block senders.
    [[nodiscard]] virtual Uuid uuid() const = 0;

    /// Native player handle for modules that must call Endstone APIs.
    /// Returns nullptr for console/block senders. The pointer is valid only
    /// during the current primary-thread callback.
    [[nodiscard]] virtual endstone::Player *as_player() const = 0;

    [[nodiscard]] virtual bool has_permission(std::string_view node) const = 0;

    virtual void send_message(std::string_view text) const = 0;
    virtual void send_error(std::string_view text) const = 0;
};

struct CommandInvocation {
    ISender &sender;
    const CommandSpec &spec;
    std::vector<std::string> args;  // raw tokens after the command name

    [[nodiscard]] bool is_player() const { return sender.is_player(); }
};

/// Return true when the command was handled successfully. Returning false
/// makes the core layer send the usage line to the sender.
using CommandHandler = std::function<bool(CommandInvocation &)>;

class ICommandRegistrar {
public:
    virtual ~ICommandRegistrar() = default;

    /// Bind the handler for a command declared in `kCommands`. Called once by
    /// each module during initialize(). Unknown names are rejected.
    virtual void bind(std::string_view command_name, CommandHandler handler) = 0;

    [[nodiscard]] virtual bool is_bound(std::string_view command_name) const = 0;
};

}  // namespace edi