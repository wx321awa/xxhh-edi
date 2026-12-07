// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "adapters.h"

#include <utility>

#include "edi/core/internal/util.h"

#include "endstone/event/actor/player_death_event.h"
#include "endstone/event/player/player_interact_event.h"
#include "endstone/event/player/player_join_event.h"
#include "endstone/event/player/player_move_event.h"
#include "endstone/event/player/player_quit_event.h"
#include "endstone/event/player/player_teleport_event.h"

namespace edi {
namespace {

[[nodiscard]] PlayerRef player_ref(const endstone::Player &player)
{
    return PlayerRef{from_endstone_uuid(player.getUniqueId()), player.getName()};
}

[[nodiscard]] InteractAction interact_action(endstone::PlayerInteractEvent::Action action)
{
    switch (action) {
        case endstone::PlayerInteractEvent::Action::LeftClickBlock:
            return InteractAction::left_click_block;
        case endstone::PlayerInteractEvent::Action::RightClickBlock:
            return InteractAction::right_click_block;
        case endstone::PlayerInteractEvent::Action::LeftClickAir:
            return InteractAction::left_click_air;
        case endstone::PlayerInteractEvent::Action::RightClickAir:
            return InteractAction::right_click_air;
    }
    return InteractAction::right_click_air;
}

}  // namespace

EventToken EndstoneEventBus::subscribe_join(std::function<void(const JoinEvent &)> handler)
{
    return hub_.subscribe_join(std::move(handler));
}

EventToken EndstoneEventBus::subscribe_quit(std::function<void(const QuitEvent &)> handler)
{
    return hub_.subscribe_quit(std::move(handler));
}

EventToken EndstoneEventBus::subscribe_death(std::function<void(const DeathEvent &)> handler)
{
    return hub_.subscribe_death(std::move(handler));
}

EventToken EndstoneEventBus::subscribe_teleport(std::function<void(const TeleportEvent &)> handler)
{
    return hub_.subscribe_teleport(std::move(handler));
}

EventToken EndstoneEventBus::subscribe_move(std::function<void(const MoveEvent &)> handler)
{
    return hub_.subscribe_move(std::move(handler));
}

EventToken EndstoneEventBus::subscribe_interact(std::function<void(const InteractEvent &)> handler)
{
    return hub_.subscribe_interact(std::move(handler));
}

void EndstoneEventBus::unsubscribe(EventToken token)
{
    hub_.unsubscribe(token);
}

void EndstoneEventBus::register_listeners()
{
    plugin_.registerEvent<endstone::PlayerJoinEvent>(
        [this](endstone::PlayerJoinEvent &event) {
            JoinEvent join;
            join.player = player_ref(event.getPlayer());
            join.at = system_now_ms();
            hub_.dispatch_join(join);
        },
        endstone::EventPriority::Normal, false);

    plugin_.registerEvent<endstone::PlayerQuitEvent>(
        [this](endstone::PlayerQuitEvent &event) {
            QuitEvent quit;
            quit.player = player_ref(event.getPlayer());
            quit.at = system_now_ms();
            hub_.dispatch_quit(quit);
        },
        endstone::EventPriority::Monitor, false);

    plugin_.registerEvent<endstone::PlayerDeathEvent>(
        [this](endstone::PlayerDeathEvent &event) {
            DeathEvent death;
            death.player = player_ref(event.getPlayer());
            death.position = to_position(event.getPlayer().getLocation());
            death.cause = std::string(event.getDamageSource().getType());
            if (endstone::Actor *actor = event.getDamageSource().getActor()) {
                if (endstone::Player *killer = actor->asPlayer()) {
                    death.killer = player_ref(*killer);
                }
            }
            death.at = system_now_ms();
            hub_.dispatch_death(death);
        },
        endstone::EventPriority::Normal, false);

    plugin_.registerEvent<endstone::PlayerTeleportEvent>(
        [this](endstone::PlayerTeleportEvent &event) {
            TeleportEvent teleport;
            teleport.player = player_ref(event.getPlayer());
            teleport.from = to_position(event.getFrom());
            teleport.to = to_position(event.getTo());
            teleport.cancelled = event.isCancelled();
            teleport.plugin_initiated = false;
            teleport.at = system_now_ms();
            hub_.dispatch_teleport(teleport);
        },
        endstone::EventPriority::Monitor, true);

    plugin_.registerEvent<endstone::PlayerMoveEvent>(
        [this](endstone::PlayerMoveEvent &event) {
            MoveEvent move;
            move.player = player_ref(event.getPlayer());
            move.from = to_position(event.getFrom());
            move.to = to_position(event.getTo());
            hub_.dispatch_move(move);
        },
        endstone::EventPriority::Normal, false);

    plugin_.registerEvent<endstone::PlayerInteractEvent>(
        [this](endstone::PlayerInteractEvent &event) {
            InteractEvent interact;
            interact.player = player_ref(event.getPlayer());
            interact.action = interact_action(event.getAction());
            interact.has_item = event.hasItem();
            if (event.hasItem()) {
                if (const auto &stack = event.getItem()) {
                    interact.item_type = std::string(stack->getType().getId());
                    if (const auto meta = stack->getItemMeta()) {
                        if (meta->hasDisplayName()) {
                            interact.item_display_name = meta->getDisplayName();
                        }
                    }
                }
            }
            interact.player_position = to_position(event.getPlayer().getLocation());
            hub_.dispatch_interact(interact);
        },
        endstone::EventPriority::Normal, false);
}

}  // namespace edi