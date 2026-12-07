// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Home and warp service implementations behind edi::IHomeService /
// edi::IWarpService. Homes and warps persist in SQLite through the core
// repositories; teleporting goes through IWorldAccess so /back recording, safe
// landing resolution and the Endstone teleport event chain stay in core.
//
// The menu-aware overloads let the clock menu pass its decorated IFormService
// (which injects the "back to main menu" button) and the permission service of
// the current menu session; the plain interface methods use the module-level
// services from ModuleContext.

#pragma once

#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "edi/core/clock.h"
#include "edi/core/config.h"
#include "edi/core/database.h"
#include "edi/core/form.h"
#include "edi/core/log.h"
#include "edi/core/messaging.h"
#include "edi/core/services.h"
#include "edi/core/types.h"

#include "edi/modules/home/home_service.h"

namespace edi::home {

/// Everything the home module needs; also the shape used by the unit tests.
struct HomeDeps {
    const Config &config;
    ILogger &log;
    IClock &clock;
    IMessageService &messages;
    ICooldownService &cooldowns;
    IWorldAccess &world;
    IPermissionService &permissions;
    IHomeRepository &homes;
    IWarpRepository &warps;
    IFormService &forms;
};

/// Warmups this module started, so shutdown can cancel its own timers before
/// the module object (and the callbacks capturing it) goes away.
class WarmupRegistry {
public:
    void track(const Uuid &player_uuid);
    void untrack(const Uuid &player_uuid);
    void cancel_all(ICooldownService &cooldowns, std::string_view reason);
    void clear() { players_.clear(); }

private:
    std::vector<Uuid> players_;
};

/// Shared teleport path: cross-dimension policy, safe landing resolution,
/// configured cooldown (with xxhh_edi.teleport.bypass.cooldown) and warmup (with
/// xxhh_edi.teleport.bypass.warmup), then IWorldAccess::teleport.
Status begin_teleport(const HomeDeps &deps, WarmupRegistry &warmups, const PlayerRef &player,
                      const Position &destination, TeleportCause cause, std::string_view cooldown_key,
                      std::uint32_t cooldown_seconds, std::uint32_t warmup_seconds,
                      std::function<void()> on_arrived);

class HomeService final : public IHomeService {
public:
    HomeService(HomeDeps deps, WarmupRegistry &warmups);

    Status set_home(const PlayerRef &player, std::string_view name, const Position &position) override;
    Status delete_home(const Uuid &uuid, std::string_view name) override;
    [[nodiscard]] Outcome<HomeRecord> get_home(const Uuid &uuid, std::string_view name) override;
    [[nodiscard]] Outcome<std::vector<HomeRecord>> list_homes(const Uuid &uuid) override;
    [[nodiscard]] int max_homes(const Uuid &uuid) override;
    Status teleport_home(const PlayerRef &player, std::string_view name) override;
    void open_home_menu(const PlayerRef &player, int page) override;

    /// Menu-aware variant used by the "home" menu entry.
    void open_home_menu(const PlayerRef &player, int page, IFormService &forms, IPermissionService &permissions);

    /// Drop every open form reference this service owns (module shutdown).
    void clear();

private:
    [[nodiscard]] Outcome<HomeRecord> resolve_home(const Uuid &uuid, std::string_view name);
    [[nodiscard]] std::string locale_of(const Uuid &player_uuid) const;
    void send(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders = {});
    void send_error(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders = {});

    HomeDeps deps_;
    WarmupRegistry &warmups_;
};

class WarpService final : public IWarpService {
public:
    WarpService(HomeDeps deps, WarmupRegistry &warmups);

    Status set_warp(std::string_view name, const Position &position, std::string_view created_by) override;
    Status delete_warp(std::string_view name) override;
    [[nodiscard]] Outcome<WarpRecord> get_warp(std::string_view name) override;
    [[nodiscard]] Outcome<std::vector<WarpRecord>> list_warps() override;
    Status teleport_warp(const PlayerRef &player, std::string_view name) override;
    void open_warp_menu(const PlayerRef &player, int page) override;

    /// Menu-aware variant used by the "warp" menu entry.
    void open_warp_menu(const PlayerRef &player, int page, IFormService &forms, IPermissionService &permissions);

    void clear();

private:
    void send(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders = {});
    void send_error(const Uuid &player_uuid, std::string_view key, const Placeholders &placeholders = {});

    HomeDeps deps_;
    WarmupRegistry &warmups_;
};

// Permission nodes owned by the home module (see contract.h).
inline constexpr std::string_view kPermissionHomeCommand = "xxhh_edi.command.home";
inline constexpr std::string_view kPermissionWarpCommand = "xxhh_edi.command.warp";
inline constexpr std::string_view kPermissionHomeUnlimited = "xxhh_edi.homes.unlimited";

}  // namespace edi::home