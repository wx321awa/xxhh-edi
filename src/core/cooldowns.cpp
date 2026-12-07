// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "edi/core/internal/runtime.h"

#include <cmath>
#include <utility>

namespace edi {

CooldownService::CooldownService(IClock &clock, ITaskScheduler &tasks) : clock_(clock), tasks_(tasks)
{
}

std::int64_t CooldownService::remaining_ms(const Uuid &player_uuid, std::string_view key)
{
    const std::string combined = player_uuid + "|" + std::string(key);
    const auto it = deadlines_.find(combined);
    if (it == deadlines_.end()) {
        return 0;
    }
    const std::int64_t remaining = it->second - clock_.steady_ms();
    if (remaining <= 0) {
        deadlines_.erase(it);
        return 0;
    }
    return remaining;
}

void CooldownService::set(const Uuid &player_uuid, std::string_view key, std::uint32_t seconds)
{
    if (seconds == 0 || player_uuid.empty()) {
        return;
    }
    deadlines_[player_uuid + "|" + std::string(key)] = clock_.steady_ms() + static_cast<std::int64_t>(seconds) * 1000;
}

void CooldownService::clear(const Uuid &player_uuid)
{
    const std::string prefix = player_uuid + "|";
    for (auto it = deadlines_.begin(); it != deadlines_.end();) {
        if (it->first.compare(0, prefix.size(), prefix) == 0) {
            it = deadlines_.erase(it);
        }
        else {
            ++it;
        }
    }
    erase_warmup(player_uuid);
}

bool CooldownService::is_warming_up(const Uuid &player_uuid)
{
    return warmups_.find(player_uuid) != warmups_.end();
}

Status CooldownService::begin_warmup(const PlayerRef &player, const Position &anchor, std::uint32_t seconds,
                                     std::function<void()> on_complete)
{
    if (player.uuid.empty()) {
        return Status::failure(StatusCode::invalid_argument, "warmup requires a player uuid");
    }
    erase_warmup(player.uuid);
    Warmup warmup;
    warmup.anchor = anchor;
    warmup.on_complete = std::move(on_complete);
    warmup.generation = ++generation_seq_;
    const std::uint64_t generation = warmup.generation;
    const std::string uuid_key = player.uuid;
    warmup.token = tasks_.run_later(seconds * 1000U, [this, uuid_key, generation]() {
        const auto it = warmups_.find(uuid_key);
        if (it == warmups_.end() || it->second.generation != generation) {
            return;
        }
        std::function<void()> callback = std::move(it->second.on_complete);
        warmups_.erase(it);
        if (callback) {
            try {
                callback();
            }
            catch (...) {
                // A module callback must never take down the server loop.
            }
        }
    });
    warmups_.emplace(player.uuid, std::move(warmup));
    return Status::success();
}

void CooldownService::cancel_warmup(const Uuid &player_uuid, std::string_view reason)
{
    (void)reason;  // reasons are logged by the calling module; the timer is cancelled here
    erase_warmup(player_uuid);
}

void CooldownService::erase_warmup(const Uuid &player_uuid)
{
    const auto it = warmups_.find(player_uuid);
    if (it == warmups_.end()) {
        return;
    }
    if (it->second.token != 0) {
        tasks_.cancel(it->second.token);
    }
    warmups_.erase(it);
}

void CooldownService::on_player_move(const Uuid &player_uuid, const Position &to, double tolerance)
{
    const auto it = warmups_.find(player_uuid);
    if (it == warmups_.end()) {
        return;
    }
    const Position &anchor = it->second.anchor;
    bool cancel = false;
    if (anchor.dimension != to.dimension) {
        cancel = true;
    }
    else {
        const double dx = anchor.pos.x - to.pos.x;
        const double dy = anchor.pos.y - to.pos.y;
        const double dz = anchor.pos.z - to.pos.z;
        cancel = (dx * dx + dy * dy + dz * dz) > tolerance * tolerance;
    }
    if (cancel) {
        erase_warmup(player_uuid);
    }
}

void CooldownService::on_player_gone(const Uuid &player_uuid)
{
    clear(player_uuid);
}

void CooldownService::clear_all()
{
    for (auto &entry : warmups_) {
        if (entry.second.token != 0) {
            tasks_.cancel(entry.second.token);
        }
    }
    warmups_.clear();
    deadlines_.clear();
}

}  // namespace edi