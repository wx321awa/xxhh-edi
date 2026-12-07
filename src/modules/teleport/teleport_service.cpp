// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "teleport_service_impl.h"

#include <algorithm>
#include <utility>

#include "teleport_common.h"

namespace edi::teleport {

TeleportService::TeleportService(TeleportDeps deps) : deps_(deps) {}

TeleportService::~TeleportService() = default;

std::optional<PlayerRef> TeleportService::find_player(std::string_view name) const
{
    if (!is_valid_player_name(name)) {
        return std::nullopt;
    }
    if (std::optional<PlayerRef> exact = deps_.world.find_online(name)) {
        return exact;
    }
    for (const PlayerRef &candidate : deps_.world.online_players()) {
        if (iequals(candidate.name, name)) {
            return candidate;
        }
    }
    return std::nullopt;
}

std::string TeleportService::locale_of(const PlayerRef &player) const
{
    if (player.uuid.empty()) {
        return deps_.config.messages.default_locale;
    }
    return deps_.messages.locale_of(player.uuid);
}

void TeleportService::send(const PlayerRef &player, std::string_view key, const Placeholders &placeholders)
{
    if (!player.uuid.empty()) {
        deps_.messages.send(player.uuid, key, placeholders);
        return;
    }
    deps_.messages.send_console(deps_.messages.translate(key, placeholders, deps_.config.messages.default_locale));
}

void TeleportService::send_error(const PlayerRef &player, std::string_view key, const Placeholders &placeholders)
{
    if (!player.uuid.empty()) {
        deps_.messages.send_error(player.uuid, key, placeholders);
        return;
    }
    deps_.messages.send_console_error(
        deps_.messages.translate(key, placeholders, deps_.config.messages.default_locale));
}

void TeleportService::send_local(const PlayerRef &player, std::string_view en, std::string_view zh, bool error)
{
    if (player.uuid.empty()) {
        return;
    }
    const std::string text = prefix_text(deps_.config, local_text(locale_of(player), en, zh));
    (void)error;  // MessageService exposes no "raw error" sink; raw chat is enough
    deps_.messages.send_raw(player.uuid, text);
}

int TeleportService::prune_expired()
{
    const auto ttl_seconds = static_cast<std::int64_t>(deps_.config.teleport.tpa_request_ttl_seconds);
    const std::int64_t ttl_ms = std::max<std::int64_t>(0, ttl_seconds) * 1000;
    const Timestamp now = deps_.clock.now_ms();
    const auto removed = std::remove_if(requests_.begin(), requests_.end(), [now, ttl_ms](const PendingRequest &request) {
        if (ttl_ms <= 0) {
            return true;
        }
        if (now <= request.created_at) {
            return false;
        }
        return now - request.created_at >= ttl_ms;
    });
    const int count = static_cast<int>(std::distance(removed, requests_.end()));
    requests_.erase(removed, requests_.end());
    return count;
}

int TeleportService::prune_expired_for(const Uuid &player_uuid)
{
    const auto ttl_seconds = static_cast<std::int64_t>(deps_.config.teleport.tpa_request_ttl_seconds);
    const std::int64_t ttl_ms = std::max<std::int64_t>(0, ttl_seconds) * 1000;
    const Timestamp now = deps_.clock.now_ms();
    const auto removed = std::remove_if(requests_.begin(), requests_.end(),
                                        [&player_uuid, now, ttl_ms](const PendingRequest &request) {
                                            if (request.requester.uuid != player_uuid &&
                                                request.target.uuid != player_uuid) {
                                                return false;
                                            }
                                            if (ttl_ms <= 0) {
                                                return true;
                                            }
                                            if (now <= request.created_at) {
                                                return false;
                                            }
                                            return now - request.created_at >= ttl_ms;
                                        });
    const int count = static_cast<int>(std::distance(removed, requests_.end()));
    requests_.erase(removed, requests_.end());
    return count;
}

std::size_t TeleportService::pending_count(const Uuid &target_uuid) const
{
    std::size_t count = 0;
    for (const PendingRequest &request : requests_) {
        if (request.target.uuid == target_uuid) {
            ++count;
        }
    }
    return count;
}

std::vector<PendingView> TeleportService::pending_for(const Uuid &target_uuid)
{
    prune_expired();
    std::vector<PendingView> views;
    for (auto it = requests_.rbegin(); it != requests_.rend(); ++it) {
        if (it->target.uuid != target_uuid) {
            continue;
        }
        views.push_back(PendingView{it->requester.name, it->target_comes_to_requester, it->created_at});
    }
    return views;
}

std::int64_t TeleportService::next_expiry_ms(const Uuid &target_uuid)
{
    prune_expired();
    const auto ttl_seconds = static_cast<std::int64_t>(deps_.config.teleport.tpa_request_ttl_seconds);
    const std::int64_t ttl_ms = std::max<std::int64_t>(1, ttl_seconds) * 1000;
    const Timestamp now = deps_.clock.now_ms();
    std::int64_t soonest = -1;
    for (const PendingRequest &request : requests_) {
        if (request.target.uuid != target_uuid) {
            continue;
        }
        const std::int64_t elapsed = now > request.created_at ? now - request.created_at : 0;
        const std::int64_t remaining = std::max<std::int64_t>(0, ttl_ms - elapsed);
        if (soonest < 0 || remaining < soonest) {
            soonest = remaining;
        }
    }
    return soonest;
}

Status TeleportService::request(const PlayerRef &requester, std::string_view target_name,
                                bool target_comes_to_requester)
{
    if (!deps_.config.teleport.enabled) {
        return Status::failure(StatusCode::not_available, "the teleport module is disabled");
    }
    if (!is_valid_player_name(target_name)) {
        return Status::failure(StatusCode::invalid_argument, "invalid player name");
    }
    prune_expired();
    if (requester.uuid.empty() || !deps_.world.is_online(requester.uuid)) {
        return Status::failure(StatusCode::not_found, "you are not online");
    }
    if (deps_.world.is_dead(requester.uuid)) {
        return Status::failure(StatusCode::not_available, "you are dead");
    }
    const std::optional<PlayerRef> target = find_player(target_name);
    if (!target) {
        return Status::failure(StatusCode::not_found, "unknown player");
    }
    if (target->uuid == requester.uuid) {
        return Status::failure(StatusCode::invalid_argument, "you cannot request a teleport to yourself");
    }

    const int max_pending = deps_.config.teleport.max_pending_requests;
    if (max_pending > 0) {
        const auto aimed_at_target = std::count_if(requests_.begin(), requests_.end(), [&target](const auto &request) {
            return request.target.uuid == target->uuid;
        });
        if (aimed_at_target >= max_pending) {
            return Status::failure(StatusCode::limit_reached, "too many pending teleport requests");
        }
    }

    // Only one pending request per (requester, target) pair; the direction of a
    // repeated request replaces the previous one.
    requests_.erase(std::remove_if(requests_.begin(), requests_.end(),
                                   [&requester, &target](const PendingRequest &request) {
                                       return request.requester.uuid == requester.uuid &&
                                              request.target.uuid == target->uuid;
                                   }),
                    requests_.end());
    requests_.push_back(PendingRequest{requester, *target, target_comes_to_requester, deps_.clock.now_ms()});

    send(requester, "teleport.tpa.sent", {{"target", target->name}});
    if (target_comes_to_requester) {
        send_local(*target,
                   requester.name + " asks you to teleport to them. Use /tpaccept " + requester.name + ".",
                   requester.name + " 请求你传送到他身边。使用 /tpaccept " + requester.name + " 接受。");
    }
    else {
        send(*target, "teleport.tpa.received", {{"player", requester.name}});
    }
    return Status::success();
}

Status TeleportService::accept(const PlayerRef &accepter, std::string_view requester_name)
{
    if (!deps_.config.teleport.enabled) {
        return Status::failure(StatusCode::not_available, "the teleport module is disabled");
    }
    const int expired = prune_expired_for(accepter.uuid);
    if (accepter.uuid.empty() || !deps_.world.is_online(accepter.uuid)) {
        return Status::failure(StatusCode::not_found, "you are not online");
    }
    if (deps_.world.is_dead(accepter.uuid)) {
        return Status::failure(StatusCode::not_available, "you are dead");
    }

    PendingRequest request;
    bool found = false;
    for (auto it = requests_.rbegin(); it != requests_.rend(); ++it) {
        if (it->target.uuid != accepter.uuid) {
            continue;
        }
        if (!requester_name.empty() && !iequals(it->requester.name, requester_name)) {
            continue;
        }
        request = *it;
        found = true;
        break;
    }
    if (!found) {
        return Status::failure(StatusCode::not_found, expired > 0 ? "expired" : "no pending teleport request");
    }
    if (!deps_.world.is_online(request.requester.uuid)) {
        requests_.erase(std::remove_if(requests_.begin(), requests_.end(),
                                       [&request](const PendingRequest &candidate) {
                                           return candidate.requester.uuid == request.requester.uuid &&
                                                  candidate.target.uuid == request.target.uuid;
                                       }),
                        requests_.end());
        return Status::failure(StatusCode::not_found, "requester offline");
    }

    // /tpa: the requester travels to the accepter. /tpahere: the accepter travels
    // to the requester's current position.
    const PlayerRef &mover = request.target_comes_to_requester ? accepter : request.requester;
    const PlayerRef &anchor = request.target_comes_to_requester ? request.requester : accepter;
    const std::optional<Position> destination = deps_.world.player_position(anchor.uuid);
    if (!destination) {
        return Status::failure(StatusCode::not_available, "the destination player has no position");
    }

    const Status started = start_teleport(mover, *destination, TeleportCause::tpa, "tpa", 0, 0);
    if (!started) {
        return started;
    }

    requests_.erase(std::remove_if(requests_.begin(), requests_.end(),
                                   [&request](const PendingRequest &candidate) {
                                       return candidate.requester.uuid == request.requester.uuid &&
                                              candidate.target.uuid == request.target.uuid;
                                   }),
                    requests_.end());

    send(accepter, "teleport.tpa.accepted", {{"player", request.requester.name}});
    send_local(request.requester, accepter.name + " accepted your teleport request.",
               accepter.name + " 已接受你的传送请求。");
    return Status::success();
}

Status TeleportService::deny(const PlayerRef &denier, std::string_view requester_name)
{
    if (!deps_.config.teleport.enabled) {
        return Status::failure(StatusCode::not_available, "the teleport module is disabled");
    }
    const int expired = prune_expired_for(denier.uuid);
    if (denier.uuid.empty() || !deps_.world.is_online(denier.uuid)) {
        return Status::failure(StatusCode::not_found, "you are not online");
    }

    auto match = requests_.end();
    for (auto it = requests_.rbegin(); it != requests_.rend(); ++it) {
        if (it->target.uuid != denier.uuid) {
            continue;
        }
        if (!requester_name.empty() && !iequals(it->requester.name, requester_name)) {
            continue;
        }
        match = std::next(it).base();
        break;
    }
    if (match == requests_.end()) {
        return Status::failure(StatusCode::not_found, expired > 0 ? "expired" : "no pending teleport request");
    }

    const PlayerRef requester = match->requester;
    requests_.erase(match);
    send(denier, "teleport.tpa.denied", {{"player", requester.name}});
    send_local(requester, denier.name + " denied your teleport request.", denier.name + " 已拒绝你的传送请求。");
    return Status::success();
}

Status TeleportService::go_back(const PlayerRef &player)
{
    if (!deps_.config.teleport.enabled) {
        return Status::failure(StatusCode::not_available, "the teleport module is disabled");
    }
    if (player.uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a player is required");
    }
    Outcome<PlayerStateRecord> state = deps_.state.get(player.uuid);
    if (!state) {
        if (state.status.code == StatusCode::not_found) {
            return Status::failure(StatusCode::not_found, "no previous location");
        }
        return state.status;
    }
    if (state.value.back_at == 0) {
        return Status::failure(StatusCode::not_found, "no previous location");
    }
    Position destination = state.value.back_position;
    destination.dimension = normalize_dimension(destination.dimension);
    const bool death = state.value.back_kind == BackKind::death;
    return start_teleport(player, destination, TeleportCause::back, "back",
                          deps_.config.teleport.back_cooldown_seconds, 0, [this, player, death]() {
                              if (death) {
                                  send_local(player, "Returned to your last death location.",
                                             "已返回到上次死亡地点。");
                              }
                              else {
                                  send_local(player, "Returned to your previous location.", "已返回到上一个位置。");
                              }
                          });
}

Status TeleportService::go_spawn(const PlayerRef &player)
{
    if (!deps_.config.spawn.enabled) {
        return Status::failure(StatusCode::not_available, "the spawn point is disabled");
    }
    if (player.uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a player is required");
    }
    Position destination;
    destination.dimension = normalize_dimension(deps_.config.spawn.dimension);
    destination.pos = deps_.config.spawn.position;
    destination.rot = deps_.config.spawn.rotation;
    return start_teleport(player, destination, TeleportCause::spawn, "spawn",
                          deps_.config.teleport.spawn_cooldown_seconds, deps_.config.teleport.warmup_seconds,
                          [this, player]() { send(player, "teleport.spawn.done"); });
}

Status TeleportService::teleport_other(const PlayerRef &actor, std::string_view target_name,
                                       std::optional<std::string_view> destination_name)
{
    if (!deps_.config.teleport.enabled) {
        return Status::failure(StatusCode::not_available, "the teleport module is disabled");
    }
    const std::optional<PlayerRef> target = find_player(target_name);
    if (!target) {
        return Status::failure(StatusCode::not_found, "unknown player");
    }

    Position destination;
    if (destination_name && !destination_name->empty()) {
        const std::optional<PlayerRef> anchor = find_player(*destination_name);
        if (!anchor) {
            return Status::failure(StatusCode::not_found, "unknown destination player");
        }
        const std::optional<Position> position = deps_.world.player_position(anchor->uuid);
        if (!position) {
            return Status::failure(StatusCode::not_available, "the destination player has no position");
        }
        destination = *position;
    }
    else {
        if (actor.uuid.empty()) {
            return Status::failure(StatusCode::invalid_argument,
                                   "the console must name both the target and the destination");
        }
        const std::optional<Position> position = deps_.world.player_position(actor.uuid);
        if (!position) {
            return Status::failure(StatusCode::not_available, "your position is unavailable");
        }
        destination = *position;
    }

    const PlayerRef teleported = *target;
    return start_teleport(teleported, destination, TeleportCause::admin, "tp", 0, 0,
                          [this, teleported, actor]() {
                              send_local(teleported, "You were teleported by " + actor.name + ".",
                                         actor.name + " 将你传送到了指定位置。");
                          });
}

Status TeleportService::teleport_here(const PlayerRef &actor, std::string_view target_name)
{
    if (!deps_.config.teleport.enabled) {
        return Status::failure(StatusCode::not_available, "the teleport module is disabled");
    }
    if (actor.uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a player is required");
    }
    const std::optional<PlayerRef> target = find_player(target_name);
    if (!target) {
        return Status::failure(StatusCode::not_found, "unknown player");
    }
    if (target->uuid == actor.uuid) {
        return Status::failure(StatusCode::invalid_argument, "you cannot teleport yourself to yourself");
    }
    const std::optional<Position> destination = deps_.world.player_position(actor.uuid);
    if (!destination) {
        return Status::failure(StatusCode::not_available, "your position is unavailable");
    }
    const PlayerRef teleported = *target;
    return start_teleport(teleported, *destination, TeleportCause::admin, "tphere", 0, 0,
                          [this, teleported, actor]() {
                              send_local(teleported, "You were teleported to " + actor.name + ".",
                                         actor.name + " 将你传送到了他身边。");
                          });
}

Status TeleportService::start_teleport(const PlayerRef &player, const Position &destination, TeleportCause cause,
                                       std::string_view cooldown_key, std::uint32_t cooldown_seconds,
                                       std::uint32_t warmup_seconds, std::function<void()> on_arrived)
{
    if (!deps_.config.teleport.enabled) {
        return Status::failure(StatusCode::not_available, "the teleport module is disabled");
    }
    if (player.uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "a player is required");
    }
    if (!deps_.world.is_online(player.uuid)) {
        return Status::failure(StatusCode::not_found, "the player is not online");
    }
    if (deps_.world.is_dead(player.uuid)) {
        return Status::failure(StatusCode::not_available, "the player is dead");
    }
    const std::optional<Position> current = deps_.world.player_position(player.uuid);
    if (!current) {
        return Status::failure(StatusCode::not_available, "the player position is unavailable");
    }

    Position target = destination;
    target.dimension = normalize_dimension(target.dimension);
    if (!deps_.config.teleport.allow_cross_dimension &&
        target.dimension != normalize_dimension(current->dimension)) {
        return Status::failure(StatusCode::not_available, "cross-dimension teleporting is disabled");
    }

    // Resolve the landing position before any cooldown is charged: a destination
    // with no safe standing place must fail without side effects. This runs for
    // every dimension, so a nether/end destination is resolved with the same
    // highest-block + free-feet/head check the overworld uses.
    Outcome<Position> safe = deps_.world.resolve_safe(target);
    if (!safe) {
        return Status::failure(StatusCode::not_available, "there is no safe landing position at the destination");
    }
    Position landing = safe.value;
    landing.dimension = normalize_dimension(landing.dimension);
    landing.rot = target.rot;

    const bool bypass_cooldown = deps_.permissions.has(player.uuid, kPermissionBypassCooldown);
    if (!bypass_cooldown && cooldown_seconds > 0) {
        const std::int64_t remaining = deps_.cooldowns.remaining_ms(player.uuid, cooldown_key);
        if (remaining > 0) {
            const std::string seconds = std::to_string((remaining + 999) / 1000);
            return Status::failure(StatusCode::cooldown, seconds);
        }
    }
    const bool bypass_warmup = deps_.permissions.has(player.uuid, kPermissionBypassWarmup);
    const std::uint32_t effective_warmup = bypass_warmup ? 0U : warmup_seconds;
    const std::string key(cooldown_key);

    if (effective_warmup > 0) {
        const Status started = deps_.cooldowns.begin_warmup(
            player, *current, effective_warmup,
            [this, player, landing, cause, key, cooldown_seconds, bypass_cooldown, on_arrived = std::move(on_arrived)]() {
                warmup_players_.erase(std::remove(warmup_players_.begin(), warmup_players_.end(), player.uuid),
                                      warmup_players_.end());
                const Status teleported = execute_teleport(player, landing, cause);
                if (!teleported) {
                    send_error(player, "teleport.failed", {{"reason", teleported.message}});
                    return;
                }
                if (!bypass_cooldown && cooldown_seconds > 0) {
                    deps_.cooldowns.set(player.uuid, key, cooldown_seconds);
                }
                if (on_arrived) {
                    on_arrived();
                }
            });
        if (!started) {
            return started;
        }
        if (std::find(warmup_players_.begin(), warmup_players_.end(), player.uuid) == warmup_players_.end()) {
            warmup_players_.push_back(player.uuid);
        }
        if (!bypass_cooldown && cooldown_seconds > 0) {
            deps_.cooldowns.set(player.uuid, key, cooldown_seconds);
        }
        send(player, "teleport.warmup", {{"seconds", std::to_string(effective_warmup)}});
        return Status::success();
    }

    const Status teleported = execute_teleport(player, landing, cause);
    if (!teleported) {
        return teleported;
    }
    if (!bypass_cooldown && cooldown_seconds > 0) {
        deps_.cooldowns.set(player.uuid, key, cooldown_seconds);
    }
    if (on_arrived) {
        on_arrived();
    }
    return Status::success();
}

Status TeleportService::execute_teleport(const PlayerRef &player, const Position &landing, TeleportCause cause)
{
    const Status status = deps_.world.teleport(player.uuid, landing, cause);
    if (!status) {
        return Status::failure(status.code, status.message.empty() ? "the server rejected the teleport" : status.message);
    }
    return Status::success();
}

void TeleportService::forget(const Uuid &player_uuid)
{
    requests_.erase(std::remove_if(requests_.begin(), requests_.end(),
                                   [&player_uuid](const PendingRequest &request) {
                                       return request.requester.uuid == player_uuid || request.target.uuid == player_uuid;
                                   }),
                    requests_.end());
    if (std::find(warmup_players_.begin(), warmup_players_.end(), player_uuid) != warmup_players_.end()) {
        deps_.cooldowns.cancel_warmup(player_uuid, "player left");
        warmup_players_.erase(std::remove(warmup_players_.begin(), warmup_players_.end(), player_uuid),
                              warmup_players_.end());
    }
}

void TeleportService::clear()
{
    for (const Uuid &uuid : warmup_players_) {
        deps_.cooldowns.cancel_warmup(uuid, "module shutdown");
    }
    warmup_players_.clear();
    requests_.clear();
}

}  // namespace edi::teleport