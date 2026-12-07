// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Teleport module contract: /tpa /tpahere /tpaccept /tpdeny /tp /tphere /back
// /spawn. Pending requests live in memory only (TTL kTpaRequestTtlSeconds).
// Header-only.

#pragma once

#include <optional>
#include <string_view>

#include "edi/core/types.h"

namespace edi {

class ITeleportService {
public:
    virtual ~ITeleportService() = default;

    /// /tpa and /tpahere. `target_comes_to_requester` flips the direction.
    virtual Status request(const PlayerRef &requester, std::string_view target_name,
                           bool target_comes_to_requester) = 0;

    /// /tpaccept and /tpdeny. `requester_name` empty selects the newest request.
    virtual Status accept(const PlayerRef &accepter, std::string_view requester_name) = 0;
    virtual Status deny(const PlayerRef &denier, std::string_view requester_name) = 0;

    /// /back. Uses the player_state row (newest of death / teleport origin).
    virtual Status go_back(const PlayerRef &player) = 0;

    /// /spawn. Uses config spawn + safe landing resolution.
    virtual Status go_spawn(const PlayerRef &player) = 0;

    /// /tp and /tphere (operator). Console senders must supply both names.
    virtual Status teleport_other(const PlayerRef &actor, std::string_view target_name,
                                  std::optional<std::string_view> destination_name) = 0;
    virtual Status teleport_here(const PlayerRef &actor, std::string_view target_name) = 0;

    /// Drop expired requests and all state for a player (quit / disable).
    virtual void forget(const Uuid &player_uuid) = 0;
};

}  // namespace edi