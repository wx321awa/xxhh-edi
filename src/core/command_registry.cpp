// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/internal/runtime.h"

#include <utility>

#include "edi/core/internal/util.h"

namespace edi {
namespace {
constexpr std::string_view kBypassCooldown = "xxhh_edi.teleport.bypass.cooldown";
}

CommandRegistry::CommandRegistry(ILogger &log) : log_(log)
{
    for (const CommandSpec &spec : kCommands) {
        by_name_.emplace(to_lower(spec.name), &spec);
        std::string_view aliases = spec.aliases;
        while (!aliases.empty()) {
            const std::size_t pos = aliases.find('|');
            const std::string_view alias = pos == std::string_view::npos ? aliases : aliases.substr(0, pos);
            if (!alias.empty()) {
                by_name_.emplace(to_lower(alias), &spec);
            }
            aliases = pos == std::string_view::npos ? std::string_view{} : aliases.substr(pos + 1);
        }
    }
}

void CommandRegistry::bind(std::string_view command_name, CommandHandler handler)
{
    const CommandSpec *spec = find(command_name);
    if (!spec) {
        log_.warning("refusing to bind unknown command: " + std::string(command_name));
        return;
    }
    if (!handler) {
        log_.warning("refusing to bind an empty handler for command: " + std::string(command_name));
        return;
    }
    const std::string canonical(spec->name);
    if (handlers_.count(canonical) != 0) {
        log_.warning("command handler replaced: " + canonical);
    }
    handlers_[canonical] = std::move(handler);
}

bool CommandRegistry::is_bound(std::string_view command_name) const
{
    const CommandSpec *spec = find(command_name);
    return spec != nullptr && handlers_.count(std::string(spec->name)) != 0;
}

const CommandSpec *CommandRegistry::find(std::string_view name) const
{
    const auto it = by_name_.find(to_lower(name));
    return it == by_name_.end() ? nullptr : it->second;
}

bool CommandRegistry::dispatch(std::string_view name, ISender &sender, const std::vector<std::string> &args,
                               IPermissionService &permissions, ICooldownService &cooldowns,
                               IMessageService &messages)
{
    (void)permissions;  // permission checks use the sender's own effective permissions
    const CommandSpec *spec = find(name);
    if (!spec) {
        log_.debug("unknown command dispatched: " + std::string(name));
        sender.send_error("Unknown command: " + std::string(name));
        return false;
    }
    const std::string locale = messages.locale_of(sender.uuid());

    if (spec->player_only && !sender.is_player()) {
        sender.send_error(messages.translate("common.error.player_only", {}, locale));
        return false;
    }
    if (!spec->console_allowed && !sender.is_player()) {
        sender.send_error(messages.translate("common.error.console_only", {}, locale));
        return false;
    }
    if (!spec->permission.empty() && !sender.has_permission(spec->permission)) {
        sender.send_error(messages.translate("common.error.no_permission", {}, locale));
        return false;
    }
    if (sender.is_player() && spec->cooldown_seconds > 0 &&
        !sender.has_permission(kBypassCooldown)) {
        const std::int64_t remaining = cooldowns.remaining_ms(sender.uuid(), spec->name);
        if (remaining > 0) {
            const std::string seconds = std::to_string((remaining + 999) / 1000);
            sender.send_error(messages.translate("common.error.cooldown", {{"seconds", seconds}}, locale));
            return true;
        }
    }

    const auto it = handlers_.find(std::string(spec->name));
    if (it == handlers_.end() || !it->second) {
        log_.debug("command has no bound handler: " + std::string(spec->name));
        return false;
    }

    CommandInvocation invocation{sender, *spec, args};
    bool handled = false;
    try {
        handled = it->second(invocation);
    }
    catch (const std::exception &e) {
        log_.error("command '" + std::string(spec->name) + "' threw an exception: " + e.what());
        return false;
    }
    catch (...) {
        log_.error("command '" + std::string(spec->name) + "' threw an unknown exception");
        return false;
    }

    if (handled && sender.is_player() && spec->cooldown_seconds > 0) {
        cooldowns.set(sender.uuid(), spec->name, spec->cooldown_seconds);
    }
    if (!handled) {
        sender.send_error(messages.translate("common.error.usage", {{"usage", std::string(spec->usage)}}, locale));
    }
    return handled;
}

}  // namespace edi