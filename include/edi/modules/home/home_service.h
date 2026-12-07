// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Home and warp module contract. Homes and warps persist in SQLite; teleporting
// reuses IWorldAccess so warmups, cooldowns and /back recording stay in core.
// Header-only.

#pragma once

#include <string_view>
#include <vector>

#include "edi/core/database.h"
#include "edi/core/types.h"

namespace edi {

class IHomeService {
public:
    virtual ~IHomeService() = default;

    /// Create or overwrite a home at the player's current position.
    virtual Status set_home(const PlayerRef &player, std::string_view name, const Position &position) = 0;
    virtual Status delete_home(const Uuid &uuid, std::string_view name) = 0;

    /// `name` empty selects the only home or the default (first by name) home.
    [[nodiscard]] virtual Outcome<HomeRecord> get_home(const Uuid &uuid, std::string_view name) = 0;
    [[nodiscard]] virtual Outcome<std::vector<HomeRecord>> list_homes(const Uuid &uuid) = 0;

    /// Configured limit, bypassed by xxhh_edi.homes.unlimited.
    [[nodiscard]] virtual int max_homes(const Uuid &uuid) = 0;

    /// /home: warmup + cooldown + safe-landing teleport.
    virtual Status teleport_home(const PlayerRef &player, std::string_view name) = 0;

    /// Form page listing homes, opened from the menu and /homes.
    virtual void open_home_menu(const PlayerRef &player, int page) = 0;
};

class IWarpService {
public:
    virtual ~IWarpService() = default;

    virtual Status set_warp(std::string_view name, const Position &position, std::string_view created_by) = 0;
    virtual Status delete_warp(std::string_view name) = 0;
    [[nodiscard]] virtual Outcome<WarpRecord> get_warp(std::string_view name) = 0;
    [[nodiscard]] virtual Outcome<std::vector<WarpRecord>> list_warps() = 0;
    virtual Status teleport_warp(const PlayerRef &player, std::string_view name) = 0;
    virtual void open_warp_menu(const PlayerRef &player, int page) = 0;
};

}  // namespace edi