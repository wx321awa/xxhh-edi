// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Teleport service implementation behind edi::ITeleportService. It owns the
// in-memory pending /tpa request table (TTL config.teleport.tpa_request_ttl_seconds,
// at most config.teleport.max_pending_requests requests per target), resolves a
// safe landing position through IWorldAccess before charging a cooldown and
// defers /home, /warp and /spawn through ICooldownService warmups.
//
// The command registry already performs the declaration checks (player-only,
// permission node, configured cooldown) before a handler runs. This service
// repeats the cooldown check for menu-driven teleports and for handlers that
// bypass the registry cooldown (accept / admin teleport), and it enforces
// xxhh_edi.teleport.bypass.cooldown / .bypass.warmup at the single place where a
// teleport actually starts.

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "edi/core/clock.h"
#include "edi/core/config.h"
#include "edi/core/database.h"
#include "edi/core/log.h"
#include "edi/core/messaging.h"
#include "edi/core/services.h"
#include "edi/core/types.h"

#include "edi/modules/teleport/teleport_service.h"

namespace edi::teleport {

/// One pending /tpa request as rendered by the teleport menu page.
struct PendingView {
    std::string requester_name;
    bool target_comes_to_requester{false};
    Timestamp created_at{0};
};

/// Everything the service needs. The core hands the same objects out in
/// ModuleContext; unit tests build this struct from fakes.
struct TeleportDeps {
    const Config &config;
    ILogger &log;
    IClock &clock;
    IMessageService &messages;
    ICooldownService &cooldowns;
    IWorldAccess &world;
    IPermissionService &permissions;
    IPlayerStateRepository &state;
};

class TeleportService final : public ITeleportService {
public:
    explicit TeleportService(TeleportDeps deps);

    TeleportService(const TeleportService &) = delete;
    TeleportService &operator=(const TeleportService &) = delete;
    ~TeleportService() override;

    Status request(const PlayerRef &requester, std::string_view target_name,
                   bool target_comes_to_requester) override;
    Status accept(const PlayerRef &accepter, std::string_view requester_name) override;
    Status deny(const PlayerRef &denier, std::string_view requester_name) override;

    Status go_back(const PlayerRef &player) override;
    Status go_spawn(const PlayerRef &player) override;

    Status teleport_other(const PlayerRef &actor, std::string_view target_name,
                          std::optional<std::string_view> destination_name) override;
    Status teleport_here(const PlayerRef &actor, std::string_view target_name) override;

    void forget(const Uuid &player_uuid) override;

    /// Drop expired requests; returns the number of removed entries (diagnostic).
    int prune_expired();

    /// Number of pending requests aimed at `target_uuid` (tests / diagnostics).
    [[nodiscard]] std::size_t pending_count(const Uuid &target_uuid) const;

    /// Pending requests aimed at a player, newest first, expired entries purged.
    [[nodiscard]] std::vector<PendingView> pending_for(const Uuid &target_uuid);

    /// Milliseconds until the earliest pending request aimed at the player
    /// expires; -1 when there is none. Used to refresh the teleport page so an
    /// expired request row disappears without reopening the menu.
    [[nodiscard]] std::int64_t next_expiry_ms(const Uuid &target_uuid);

    /// Drop every request and cancel every warmup started by this service.
    void clear();

    /// Teleport `player` to `destination` after the configured warmup, applying
    /// the cooldown named `cooldown_key`. `on_arrived` runs on the primary
    /// thread after a successful teleport (immediately or when the warmup ends).
    /// Shared with the home and warp services so cooldown, warmup, permission
    /// bypass and safe-landing rules stay identical everywhere.
    Status start_teleport(const PlayerRef &player, const Position &destination, TeleportCause cause,
                          std::string_view cooldown_key, std::uint32_t cooldown_seconds,
                          std::uint32_t warmup_seconds, std::function<void()> on_arrived = {});

private:
    struct PendingRequest {
        PlayerRef requester{};
        PlayerRef target{};
        bool target_comes_to_requester{false};
        Timestamp created_at{0};
    };

    [[nodiscard]] std::optional<PlayerRef> find_player(std::string_view name) const;
    [[nodiscard]] std::string locale_of(const PlayerRef &player) const;

    void send(const PlayerRef &player, std::string_view key, const Placeholders &placeholders = {});
    void send_error(const PlayerRef &player, std::string_view key, const Placeholders &placeholders = {});
    void send_local(const PlayerRef &player, std::string_view en, std::string_view zh, bool error = false);

    /// Remove expired requests (optionally only those involving one player).
    int prune_expired_for(const Uuid &player_uuid);

    [[nodiscard]] Status execute_teleport(const PlayerRef &player, const Position &landing, TeleportCause cause);

    TeleportDeps deps_;
    std::vector<PendingRequest> requests_;
    std::vector<Uuid> warmup_players_;
};

}  // namespace edi::teleport