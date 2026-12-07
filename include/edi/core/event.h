// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Event subscription contract. The core module registers one Endstone listener
// per event kind and fans out to typed subscribers in registration order.
// Subscribers always run on the server primary thread.
// Header-only: standard library + edi headers only.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "edi/core/contract.h"
#include "edi/core/types.h"

namespace edi {

enum class InteractAction : std::uint8_t {
    left_click_block = 0,
    right_click_block,
    left_click_air,
    right_click_air,
};

struct JoinEvent {
    PlayerRef player;
    Timestamp at{0};
};

struct QuitEvent {
    PlayerRef player;
    Timestamp at{0};
};

struct DeathEvent {
    PlayerRef player;
    Position position;
    std::string cause;  // DamageSource::getType()
    PlayerRef killer;   // empty when no actor was involved
    Timestamp at{0};
};

struct TeleportEvent {
    PlayerRef player;
    Position from;
    Position to;
    bool cancelled{false};         // set by another plugin before this listener
    bool plugin_initiated{false};  // true when xxhh_edi performed the teleport
    Timestamp at{0};
};

struct MoveEvent {
    PlayerRef player;
    Position from;
    Position to;
};

struct InteractEvent {
    PlayerRef player;
    InteractAction action{InteractAction::right_click_air};
    bool has_item{false};
    std::string item_type;          // canonical "namespace:key" of the held item
    std::string item_display_name;  // custom name, "" when absent
    Position player_position;
};

using EventToken = std::uint64_t;

class IEventRegistrar {
public:
    virtual ~IEventRegistrar() = default;

    virtual EventToken subscribe_join(std::function<void(const JoinEvent &)> handler) = 0;
    virtual EventToken subscribe_quit(std::function<void(const QuitEvent &)> handler) = 0;
    virtual EventToken subscribe_death(std::function<void(const DeathEvent &)> handler) = 0;
    virtual EventToken subscribe_teleport(std::function<void(const TeleportEvent &)> handler) = 0;
    virtual EventToken subscribe_move(std::function<void(const MoveEvent &)> handler) = 0;
    virtual EventToken subscribe_interact(std::function<void(const InteractEvent &)> handler) = 0;

    /// Remove one subscription. Handlers may unsubscribe themselves.
    virtual void unsubscribe(EventToken token) = 0;
};

}  // namespace edi