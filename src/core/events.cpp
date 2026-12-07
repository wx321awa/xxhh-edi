// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/internal/runtime.h"

#include <utility>

namespace edi {

template <typename EventType>
void EventHub::fan_out(const std::vector<Handler<EventType>> &handlers, const EventType &event, ILogger *log)
{
    for (const Handler<EventType> &handler : handlers) {
        if (!handler.callback) {
            continue;
        }
        try {
            handler.callback(event);
        }
        catch (const std::exception &e) {
            if (log) {
                log->error(std::string("event subscriber threw an exception: ") + e.what());
            }
        }
        catch (...) {
            if (log) {
                log->error("event subscriber threw an unknown exception");
            }
        }
    }
}

template <typename EventType>
void EventHub::erase(const std::vector<Handler<EventType>> &handlers, EventToken token)
{
    auto &mutable_handlers = const_cast<std::vector<Handler<EventType>> &>(handlers);
    for (auto it = mutable_handlers.begin(); it != mutable_handlers.end(); ++it) {
        if (it->token == token) {
            mutable_handlers.erase(it);
            return;
        }
    }
}

EventToken EventHub::subscribe_join(std::function<void(const JoinEvent &)> handler)
{
    const EventToken token = ++next_token_;
    join_.push_back(Handler<JoinEvent>{token, std::move(handler)});
    return token;
}

EventToken EventHub::subscribe_quit(std::function<void(const QuitEvent &)> handler)
{
    const EventToken token = ++next_token_;
    quit_.push_back(Handler<QuitEvent>{token, std::move(handler)});
    return token;
}

EventToken EventHub::subscribe_death(std::function<void(const DeathEvent &)> handler)
{
    const EventToken token = ++next_token_;
    death_.push_back(Handler<DeathEvent>{token, std::move(handler)});
    return token;
}

EventToken EventHub::subscribe_teleport(std::function<void(const TeleportEvent &)> handler)
{
    const EventToken token = ++next_token_;
    teleport_.push_back(Handler<TeleportEvent>{token, std::move(handler)});
    return token;
}

EventToken EventHub::subscribe_move(std::function<void(const MoveEvent &)> handler)
{
    const EventToken token = ++next_token_;
    move_.push_back(Handler<MoveEvent>{token, std::move(handler)});
    return token;
}

EventToken EventHub::subscribe_interact(std::function<void(const InteractEvent &)> handler)
{
    const EventToken token = ++next_token_;
    interact_.push_back(Handler<InteractEvent>{token, std::move(handler)});
    return token;
}

void EventHub::unsubscribe(EventToken token)
{
    erase(join_, token);
    erase(quit_, token);
    erase(death_, token);
    erase(teleport_, token);
    erase(move_, token);
    erase(interact_, token);
}

void EventHub::clear()
{
    join_.clear();
    quit_.clear();
    death_.clear();
    teleport_.clear();
    move_.clear();
    interact_.clear();
}

void EventHub::dispatch_join(const JoinEvent &event)
{
    fan_out(join_, event, log_);
}

void EventHub::dispatch_quit(const QuitEvent &event)
{
    fan_out(quit_, event, log_);
}

void EventHub::dispatch_death(const DeathEvent &event)
{
    fan_out(death_, event, log_);
}

void EventHub::dispatch_teleport(const TeleportEvent &event)
{
    fan_out(teleport_, event, log_);
}

void EventHub::dispatch_move(const MoveEvent &event)
{
    fan_out(move_, event, log_);
}

void EventHub::dispatch_interact(const InteractEvent &event)
{
    fan_out(interact_, event, log_);
}

std::size_t EventHub::subscriber_count() const
{
    return join_.size() + quit_.size() + death_.size() + teleport_.size() + move_.size() + interact_.size();
}

}  // namespace edi