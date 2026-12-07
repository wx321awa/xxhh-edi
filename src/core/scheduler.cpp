// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "adapters.h"

#include <utility>

#include "edi/core/internal/util.h"

namespace edi {

// ---------------------------------------------------------------------------
// EndstoneLogger
// ---------------------------------------------------------------------------

void EndstoneLogger::log(LogLevel level, std::string_view message)
{
    switch (level) {
        case LogLevel::trace:
            logger_.trace(message);
            break;
        case LogLevel::debug:
            logger_.debug(message);
            break;
        case LogLevel::info:
            logger_.info(message);
            break;
        case LogLevel::warning:
            logger_.warning(message);
            break;
        case LogLevel::error:
            logger_.error(message);
            break;
    }
}

// ---------------------------------------------------------------------------
// EndstoneSender
// ---------------------------------------------------------------------------

SenderKind EndstoneSender::kind() const
{
    if (sender_.asPlayer()) {
        return SenderKind::player;
    }
    if (sender_.asConsole()) {
        return SenderKind::console;
    }
    return SenderKind::block;
}

Uuid EndstoneSender::uuid() const
{
    if (const endstone::Player *player = sender_.asPlayer()) {
        return from_endstone_uuid(player->getUniqueId());
    }
    return {};
}

void EndstoneSender::send_message(std::string_view text) const
{
    const endstone::Message message = std::string(text);
    sender_.sendMessage(message);
}

void EndstoneSender::send_error(std::string_view text) const
{
    const endstone::Message message = std::string(text);
    sender_.sendErrorMessage(message);
}

// ---------------------------------------------------------------------------
// EndstoneScheduler
// ---------------------------------------------------------------------------

std::uint64_t EndstoneScheduler::to_ticks(std::uint32_t milliseconds)
{
    if (milliseconds == 0) {
        return 0;
    }
    const std::uint64_t ticks = (static_cast<std::uint64_t>(milliseconds) + 49) / 50;
    return ticks == 0 ? 1 : ticks;
}

TaskToken EndstoneScheduler::run_later(std::uint32_t delay_ms, std::function<void()> task)
{
    if (!task) {
        return 0;
    }
    endstone::Scheduler &scheduler = server_.getScheduler();
    std::shared_ptr<endstone::Task> handle;
    if (delay_ms == 0) {
        handle = scheduler.runTask(plugin_, std::move(task));
    }
    else {
        handle = scheduler.runTaskLater(plugin_, std::move(task), to_ticks(delay_ms));
    }
    return handle ? static_cast<TaskToken>(handle->getTaskId()) : 0;
}

TaskToken EndstoneScheduler::run_timer(std::uint32_t delay_ms, std::uint32_t period_ms, std::function<void()> task)
{
    if (!task) {
        return 0;
    }
    std::uint64_t delay = to_ticks(delay_ms);
    if (delay == 0) {
        delay = 1;
    }
    std::uint64_t period = to_ticks(period_ms);
    if (period == 0) {
        period = 1;
    }
    std::shared_ptr<endstone::Task> handle =
        server_.getScheduler().runTaskTimer(plugin_, std::move(task), delay, period);
    return handle ? static_cast<TaskToken>(handle->getTaskId()) : 0;
}

TaskToken EndstoneScheduler::run_async(std::function<void()> task)
{
    if (!task) {
        return 0;
    }
    std::shared_ptr<endstone::Task> handle = server_.getScheduler().runTaskAsync(plugin_, std::move(task));
    return handle ? static_cast<TaskToken>(handle->getTaskId()) : 0;
}

void EndstoneScheduler::cancel(TaskToken token)
{
    if (token != 0) {
        server_.getScheduler().cancelTask(static_cast<endstone::TaskId>(token));
    }
}

// ---------------------------------------------------------------------------
// EndstonePermissions
// ---------------------------------------------------------------------------

bool EndstonePermissions::has(const Uuid &player_uuid, std::string_view node) const
{
    endstone::UUID id{};
    if (!to_endstone_uuid(player_uuid, id)) {
        return false;
    }
    const endstone::Player *player = server_.getPlayer(id);
    return player != nullptr && player->hasPermission(std::string(node));
}

bool EndstonePermissions::console_has(std::string_view node) const
{
    return server_.getCommandSender().hasPermission(std::string(node));
}

}  // namespace edi