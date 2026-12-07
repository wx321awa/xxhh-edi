// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.

#include "adapters.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "edi/core/internal/util.h"

namespace edi {
namespace {

[[nodiscard]] std::string canonical_item_type(std::string_view item_type)
{
    std::string type = to_lower(item_type);
    if (type.find(':') == std::string::npos) {
        type = "minecraft:" + type;
    }
    return type;
}

[[nodiscard]] bool same_item_type(const endstone::ItemStack &stack, std::string_view item_type)
{
    const std::string wanted = canonical_item_type(item_type);
    const std::string actual = to_lower(std::string(stack.getType().getId()));
    return actual == wanted;
}

[[nodiscard]] bool unsafe_type(std::string_view type)
{
    return type.find("water") != std::string_view::npos || type.find("lava") != std::string_view::npos ||
           type.find("fire") != std::string_view::npos;
}

/// Non-solid blocks that a player may occupy (feet/head). Liquids and fire are
/// deliberately excluded: a landing inside them is never safe.
[[nodiscard]] bool passable_type(std::string_view type)
{
    std::string_view key = type;
    const std::size_t separator = key.find(':');
    if (separator != std::string_view::npos) {
        key = key.substr(separator + 1);
    }
    return key == "air" || key == "cave_air" || key == "void_air" || key == "short_grass" || key == "grass" ||
           key == "fern" || key == "large_fern" || key == "tall_grass" || key == "dead_bush" ||
           key == "seagrass" || key == "tall_seagrass" || key == "kelp" || key == "snow_layer" ||
           key == "torch" || key == "wall_torch" || key == "soul_torch" || key == "soul_wall_torch" ||
           key == "redstone_wire" || key == "rail" || key == "golden_rail" || key == "detector_rail" ||
           key == "activator_rail";
}

/// A support block must be a real, non-passable block (stone/dirt/...); air,
/// plants and liquids cannot carry a landing.
[[nodiscard]] bool standable_type(std::string_view type)
{
    return !unsafe_type(type) && !passable_type(type);
}

}  // namespace

std::optional<PlayerRef> EndstoneWorldAccess::find_online(std::string_view name) const
{
    const endstone::Player *player = server_.getPlayer(std::string(name));
    if (!player) {
        return std::nullopt;
    }
    return PlayerRef{from_endstone_uuid(player->getUniqueId()), player->getName()};
}

std::optional<PlayerRef> EndstoneWorldAccess::find_online(const Uuid &uuid) const
{
    const endstone::Player *player = this->player(uuid);
    if (!player) {
        return std::nullopt;
    }
    return PlayerRef{from_endstone_uuid(player->getUniqueId()), player->getName()};
}

std::vector<PlayerRef> EndstoneWorldAccess::online_players() const
{
    std::vector<PlayerRef> result;
    for (const endstone::Player *player : server_.getOnlinePlayers()) {
        if (player) {
            result.push_back(PlayerRef{from_endstone_uuid(player->getUniqueId()), player->getName()});
        }
    }
    return result;
}

std::optional<Position> EndstoneWorldAccess::player_position(const Uuid &uuid) const
{
    const endstone::Player *player = this->player(uuid);
    if (!player) {
        return std::nullopt;
    }
    return to_position(player->getLocation());
}

bool EndstoneWorldAccess::is_online(const Uuid &uuid) const
{
    return player(uuid) != nullptr;
}

bool EndstoneWorldAccess::is_dead(const Uuid &uuid) const
{
    const endstone::Player *player = this->player(uuid);
    return player != nullptr && player->isDead();
}

Status EndstoneWorldAccess::teleport(const Uuid &uuid, const Position &destination, TeleportCause cause)
{
    endstone::Player *player = this->player(uuid);
    if (!player) {
        return Status::failure(StatusCode::not_found, "player is not online");
    }
    Position target = destination;
    Outcome<Position> safe = resolve_safe(destination);
    if (safe) {
        target = safe.value;
    }
    endstone::Dimension *dim = dimension(target.dimension);
    if (!dim) {
        return Status::failure(StatusCode::not_available, "unknown dimension: " + target.dimension);
    }

    if (cause != TeleportCause::back) {
        PlayerStateRecord record;
        record.uuid = uuid;
        record.back_kind = BackKind::teleport;
        record.back_position = to_position(player->getLocation());
        record.back_at = system_now_ms();
        record.updated_at = record.back_at;
        const Status stored = state_.record_back(record);
        if (!stored) {
            log_.warning("could not record /back origin: " + stored.message);
        }
    }

    endstone::Location location(*dim, target.pos.x, target.pos.y, target.pos.z,
                                static_cast<float>(target.rot.pitch), static_cast<float>(target.rot.yaw));
    if (!player->teleport(location)) {
        return Status::failure(StatusCode::not_available, "the server rejected the teleport");
    }
    return Status::success();
}

Outcome<Position> EndstoneWorldAccess::resolve_safe(const Position &position)
{
    Outcome<Position> out;
    endstone::Dimension *dim = dimension(position.dimension);
    if (!dim) {
        out.status = Status::failure(StatusCode::not_available, "unknown dimension: " + position.dimension);
        return out;
    }
    constexpr double kWorldLimit = 29999999.0;
    const double px = position.pos.x;
    const double pz = position.pos.z;
    if (!std::isfinite(px) || !std::isfinite(pz) || std::fabs(px) > kWorldLimit ||
        std::fabs(pz) > kWorldLimit) {
        out.status = Status::failure(StatusCode::invalid_argument, "position is outside the world border");
        return out;
    }

    // Endstone 0.11 has no build-height query, so clamp per dimension. The
    // upper bound is exclusive for the head block: a landing whose head would
    // cross it is not safe, which also fixes the nether bedrock roof case.
    const bool is_nether = position.dimension.find("nether") != std::string::npos;
    const bool is_end = position.dimension.find("the_end") != std::string::npos;
    const int min_y = is_nether ? 0 : (is_end ? 0 : -64);
    const int max_y = is_nether ? 128 : (is_end ? 256 : 320);

    const int x = static_cast<int>(std::floor(px));
    const int z = static_cast<int>(std::floor(pz));
    const int top = dim->getHighestBlockYAt(x, z);

    // A landing needs two passable blocks (feet + head) inside the build range
    // and a standable support block underneath.
    const auto clear_pair = [&](int y) -> bool {
        if (y < min_y || y + 1 > max_y - 1) {
            return false;
        }
        const std::unique_ptr<endstone::Block> feet = dim->getBlockAt(x, y, z);
        const std::unique_ptr<endstone::Block> head = dim->getBlockAt(x, y + 1, z);
        const std::unique_ptr<endstone::Block> below = y > min_y ? dim->getBlockAt(x, y - 1, z) : nullptr;
        if (!feet || !head || !below) {
            return false;
        }
        if (!passable_type(feet->getType()) || !passable_type(head->getType())) {
            return false;
        }
        return standable_type(below->getType());
    };
    const auto accept = [&](int y) {
        Position safe = position;
        safe.pos.x = static_cast<double>(x) + 0.5;
        safe.pos.y = static_cast<double>(y);
        safe.pos.z = static_cast<double>(z) + 0.5;
        out.value = safe;
        out.status = Status::success();
    };

    // 1) Honour a recorded Y (homes, warps and spawn carry one) when it is a
    //    legal standing position: it is the only way to keep indoor/underground
    //    destinations stable instead of snapping to the column surface.
    const double py = position.pos.y;
    // Range-check the double before the float-to-int conversion (huge finite
    // values would otherwise overflow/UB).
    if (std::isfinite(py) && py >= static_cast<double>(min_y) && py <= static_cast<double>(max_y)) {
        const int preferred = static_cast<int>(std::floor(py));
        if (preferred >= min_y && preferred <= max_y - 2 && clear_pair(preferred)) {
            accept(preferred);
            return out;
        }
    }

    // 2) Just above the column surface.
    for (int y = std::min(top + 1, max_y - 2); y <= max_y - 2 && y <= top + 4; ++y) {
        if (clear_pair(y)) {
            accept(y);
            return out;
        }
    }

    // 3) Fall back downwards: the nether roof is bedrock at y=127, so the first
    //    air pair is *below* the highest block, not above it.
    const int below_start = std::min(top, max_y - 2);
    for (int y = below_start; y >= min_y; --y) {
        if (clear_pair(y)) {
            accept(y);
            return out;
        }
    }
    out.status = Status::failure(StatusCode::not_available, "no safe landing position");
    return out;
}

bool EndstoneWorldAccess::kill_player(const Uuid &uuid)
{
    endstone::Player *player = this->player(uuid);
    if (!player) {
        return false;
    }
    player->setHealth(0);
    return true;
}

Outcome<int> EndstoneWorldAccess::give_item(const Uuid &uuid, std::string_view item_type, int amount, int data,
                                            std::string_view display_name, const std::vector<std::string> &lore)
{
    Outcome<int> out;
    if (amount <= 0) {
        out.status = Status::failure(StatusCode::invalid_argument, "amount must be positive");
        return out;
    }
    endstone::Player *player = this->player(uuid);
    if (!player) {
        out.status = Status::failure(StatusCode::not_found, "player is not online");
        return out;
    }
    std::optional<endstone::ItemStack> stack = build_item(item_type, amount, data, display_name, lore);
    if (!stack) {
        out.status = Status::failure(StatusCode::not_found, "unknown item type: " + std::string(item_type));
        return out;
    }
    std::vector<endstone::ItemStack> items;
    items.push_back(std::move(*stack));
    const std::unordered_map<int, endstone::ItemStack> leftover = player->getInventory().addItem(std::move(items));
    int remaining = 0;
    for (const auto &entry : leftover) {
        remaining += entry.second.getAmount();
    }
    out.value = remaining;
    out.status = Status::success();
    return out;
}

Outcome<int> EndstoneWorldAccess::remove_item(const Uuid &uuid, std::string_view item_type, int amount, int data)
{
    Outcome<int> out;
    if (amount <= 0) {
        out.status = Status::failure(StatusCode::invalid_argument, "amount must be positive");
        return out;
    }
    endstone::Player *player = this->player(uuid);
    if (!player) {
        out.status = Status::failure(StatusCode::not_found, "player is not online");
        return out;
    }
    endstone::PlayerInventory &inventory = player->getInventory();
    if (!inventory.containsAtLeast(canonical_item_type(item_type), amount)) {
        out.status = Status::failure(StatusCode::not_found, "the player does not hold enough items");
        return out;
    }
    std::optional<endstone::ItemStack> stack = build_item(item_type, amount, data, {}, {});
    if (!stack) {
        out.status = Status::failure(StatusCode::not_found, "unknown item type: " + std::string(item_type));
        return out;
    }
    std::vector<endstone::ItemStack> items;
    items.push_back(std::move(*stack));
    const std::unordered_map<int, endstone::ItemStack> leftover = inventory.removeItem(std::move(items));
    int remaining = 0;
    for (const auto &entry : leftover) {
        remaining += entry.second.getAmount();
    }
    if (remaining > 0) {
        out.status = Status::failure(StatusCode::not_found, "the player does not hold enough items");
        return out;
    }
    out.value = 0;
    out.status = Status::success();
    return out;
}

Outcome<int> EndstoneWorldAccess::count_item(const Uuid &uuid, std::string_view item_type)
{
    Outcome<int> out;
    endstone::Player *player = this->player(uuid);
    if (!player) {
        out.status = Status::failure(StatusCode::not_found, "player is not online");
        return out;
    }
    int total = 0;
    for (const std::optional<endstone::ItemStack> &stack : player->getInventory().getContents()) {
        if (stack && same_item_type(*stack, item_type)) {
            total += stack->getAmount();
        }
    }
    out.value = total;
    out.status = Status::success();
    return out;
}

Outcome<bool> EndstoneWorldAccess::can_add_item(const Uuid &uuid, std::string_view item_type, int amount, int data)
{
    Outcome<bool> out;
    if (amount <= 0) {
        out.value = true;
        out.status = Status::success();
        return out;
    }
    endstone::Player *player = this->player(uuid);
    if (!player) {
        out.status = Status::failure(StatusCode::not_found, "player is not online");
        return out;
    }
    const std::optional<endstone::ItemStack> probe = build_item(item_type, 1, data, {}, {});
    if (!probe) {
        out.status = Status::failure(StatusCode::not_found, "unknown item type: " + std::string(item_type));
        return out;
    }
    const int max_stack = probe->getMaxStackSize();
    int capacity = 0;
    int empty_slots = 0;
    for (const std::optional<endstone::ItemStack> &stack : player->getInventory().getContents()) {
        if (!stack) {
            ++empty_slots;
            continue;
        }
        if (same_item_type(*stack, item_type)) {
            capacity += std::max(0, stack->getMaxStackSize() - stack->getAmount());
        }
    }
    capacity += empty_slots * max_stack;
    out.value = capacity >= amount;
    out.status = Status::success();
    return out;
}

endstone::Player *EndstoneWorldAccess::player(const Uuid &uuid) const
{
    endstone::UUID id{};
    if (!to_endstone_uuid(uuid, id)) {
        return nullptr;
    }
    return server_.getPlayer(id);
}

endstone::Dimension *EndstoneWorldAccess::dimension(std::string_view name) const
{
    endstone::Level *level = server_.getLevel();
    if (!level) {
        return nullptr;
    }
    return level->getDimension(std::string(name));
}

bool EndstoneWorldAccess::unsafe_block(const endstone::Block *block)
{
    return block == nullptr || unsafe_type(block->getType());
}

std::optional<endstone::ItemStack> EndstoneWorldAccess::build_item(std::string_view item_type, int amount, int data,
                                                                   std::string_view display_name,
                                                                   const std::vector<std::string> &lore) const
{
    try {
        const endstone::ItemTypeId id{item_type};
        endstone::ItemStack stack(id, amount, data);
        if (!display_name.empty() || !lore.empty()) {
            std::unique_ptr<endstone::ItemMeta> meta = server_.getItemFactory().getItemMeta(id);
            if (meta) {
                if (!display_name.empty()) {
                    meta->setDisplayName(std::string(display_name));
                }
                if (!lore.empty()) {
                    meta->setLore(lore);
                }
                stack.setItemMeta(meta.get());
            }
        }
        return stack;
    }
    catch (const std::exception &) {
        return std::nullopt;
    }
}

}  // namespace edi