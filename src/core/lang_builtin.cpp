// Copyright (c) 2026, xxhh-edi contributors. All rights reserved.
//
// Built-in en_US / zh_CN language documents. cn_CN is shipped so the first run
// works without any network or extra files; a lang/<locale>.toml on disk
// overrides these templates key by key.

#include <string_view>
#include <vector>

#include "edi/core/internal/runtime.h"

namespace edi {
namespace {

constexpr std::string_view kEnUs = R"TOML([messages]
common.error.player_only = "This command can only be used by a player."
common.error.console_only = "This command can only be used from the console."
common.error.no_permission = "You do not have permission to do that."
common.error.unknown_player = "Unknown player: ${name}"
common.error.invalid_amount = "Invalid amount: ${amount}"
common.error.invalid_name = "Invalid name: ${name}"
common.error.usage = "Usage: ${usage}"
common.error.cooldown = "Please wait ${seconds}s before using this again."
common.error.not_available = "This feature is not available on this server."
teleport.tpa.sent = "Teleport request sent to ${target}."
teleport.tpa.received = "${player} requested to teleport to you."
teleport.tpa.accepted = "Accepted the teleport request from ${player}."
teleport.tpa.denied = "Denied the teleport request from ${player}."
teleport.tpa.expired = "The teleport request expired."
teleport.tpa.none = "There is no pending teleport request."
teleport.tpa.limit = "Too many pending teleport requests."
teleport.warmup = "Teleporting in ${seconds}s. Do not move."
teleport.cancelled = "Teleport cancelled: ${reason}"
teleport.failed = "Teleport failed: ${reason}"
teleport.back.none = "There is no previous location to return to."
teleport.spawn.done = "Teleported to spawn."
home.set = "Home \"${name}\" has been set."
home.deleted = "Home \"${name}\" has been deleted."
home.not_found = "Home \"${name}\" was not found."
home.limit = "You have reached the home limit (${limit})."
home.none = "You do not have any homes yet."
home.list.header = "Homes of ${player}:"
warp.set = "Warp \"${name}\" has been set."
warp.deleted = "Warp \"${name}\" has been deleted."
warp.not_found = "Warp \"${name}\" was not found."
warp.none = "No warps have been defined yet."
warp.list.header = "Warps:"
economy.balance = "Balance: ${balance}"
economy.balance.other = "${player}'s balance: ${balance}"
economy.pay.sent = "You paid ${amount} to ${target}."
economy.pay.received = "You received ${amount} from ${player}."
economy.pay.insufficient = "Insufficient funds."
economy.pay.self = "You cannot pay yourself."
economy.eco.applied = "Applied ${action} ${amount} to ${target}."
economy.baltop.header = "Top balances:"
economy.baltop.row = "${rank}. ${player}: ${balance}"
economy.baltop.empty = "No accounts yet."
shop.title = "Shop"
shop.item = "${name} - buy ${buy_price}, sell ${sell_price}"
shop.buy = "Buy ${name} x${amount}"
shop.sell = "Sell ${name} x${amount}"
shop.bought = "Bought ${name} x${amount} for ${total}."
shop.sold = "Sold ${name} x${amount} for ${total}."
shop.out_of_stock = "This item is out of stock."
shop.insufficient_funds = "You do not have enough money."
shop.inventory_full = "Your inventory is full."
shop.disabled = "The shop is disabled."
shop.confirm.title = "Confirm buying ${name} x${amount} for ${total}?"
suicide.confirm.title = "Are you sure you want to die? This cannot be undone."
suicide.confirm.button = "Die"
suicide.cancel.button = "Cancel"
suicide.done = "You died."
suicide.expired = "The suicide confirmation expired."
suicide.failed = "Could not apply the suicide."
menu.title = "xxhh menu"
menu.entry.home = "Homes"
menu.entry.warp = "Warps"
menu.entry.shop = "Shop"
menu.entry.balance = "Balance"
menu.entry.suicide = "Suicide"
menu.button.prev = "Previous"
menu.button.next = "Next"
menu.button.back = "Back"
menu.button.close = "Close"
menu.balance.line = "Balance: ${balance}"
menu.closed = "Menu closed."
menu.no_permission = "You do not have permission to use this menu entry."
)TOML";

constexpr std::string_view kZhCn = R"TOML([messages]
common.error.player_only = "该命令只能由玩家使用。"
common.error.console_only = "该命令只能从控制台使用。"
common.error.no_permission = "你没有权限这样做。"
common.error.unknown_player = "未知玩家：${name}"
common.error.invalid_amount = "无效金额：${amount}"
common.error.invalid_name = "无效名称：${name}"
common.error.usage = "用法：${usage}"
common.error.cooldown = "请等待 ${seconds} 秒后再试。"
common.error.not_available = "此功能在当前服务器不可用。"
teleport.tpa.sent = "已向 ${target} 发送传送请求。"
teleport.tpa.received = "${player} 请求传送到你身边。"
teleport.tpa.accepted = "已接受 ${player} 的传送请求。"
teleport.tpa.denied = "已拒绝 ${player} 的传送请求。"
teleport.tpa.expired = "传送请求已过期。"
teleport.tpa.none = "当前没有待处理的传送请求。"
teleport.tpa.limit = "待处理的传送请求过多。"
teleport.warmup = "${seconds} 秒后传送，请不要移动。"
teleport.cancelled = "传送已取消：${reason}"
teleport.failed = "传送失败：${reason}"
teleport.back.none = "没有可以返回的位置。"
teleport.spawn.done = "已传送到出生点。"
home.set = "家 \"${name}\" 已设置。"
home.deleted = "家 \"${name}\" 已删除。"
home.not_found = "未找到家 \"${name}\"。"
home.limit = "家的数量已达到上限（${limit}）。"
home.none = "你还没有设置任何家。"
home.list.header = "${player} 的家："
warp.set = "传送点 \"${name}\" 已设置。"
warp.deleted = "传送点 \"${name}\" 已删除。"
warp.not_found = "未找到传送点 \"${name}\"。"
warp.none = "还没有任何传送点。"
warp.list.header = "传送点："
economy.balance = "余额：${balance}"
economy.balance.other = "${player} 的余额：${balance}"
economy.pay.sent = "你向 ${target} 支付了 ${amount}。"
economy.pay.received = "你收到了来自 ${player} 的 ${amount}。"
economy.pay.insufficient = "余额不足。"
economy.pay.self = "不能给自己转账。"
economy.eco.applied = "已对 ${target} 执行 ${action} ${amount}。"
economy.baltop.header = "余额排行榜："
economy.baltop.row = "${rank}. ${player}：${balance}"
economy.baltop.empty = "还没有任何账户。"
shop.title = "商店"
shop.item = "${name} - 买入 ${buy_price}，卖出 ${sell_price}"
shop.buy = "购买 ${name} x${amount}"
shop.sell = "出售 ${name} x${amount}"
shop.bought = "已购买 ${name} x${amount}，花费 ${total}。"
shop.sold = "已出售 ${name} x${amount}，获得 ${total}。"
shop.out_of_stock = "该商品库存不足。"
shop.insufficient_funds = "你的余额不足。"
shop.inventory_full = "你的背包已满。"
shop.disabled = "商店已禁用。"
shop.confirm.title = "确认购买 ${name} x${amount}，花费 ${total}？"
suicide.confirm.title = "确定要自杀吗？此操作无法撤销。"
suicide.confirm.button = "自杀"
suicide.cancel.button = "取消"
suicide.done = "你已经死亡。"
suicide.expired = "自杀确认已过期。"
suicide.failed = "无法执行自杀。"
menu.title = "xxhh 菜单"
menu.entry.home = "家"
menu.entry.warp = "传送点"
menu.entry.shop = "商店"
menu.entry.balance = "余额"
menu.entry.suicide = "自杀"
menu.button.prev = "上一页"
menu.button.next = "下一页"
menu.button.back = "返回"
menu.button.close = "关闭"
menu.balance.line = "余额：${balance}"
menu.closed = "菜单已关闭。"
menu.no_permission = "你没有权限使用该菜单项。"
)TOML";

}  // namespace

std::string_view builtin_lang_toml(std::string_view locale)
{
    if (locale == "en_US") {
        return kEnUs;
    }
    if (locale == "zh_CN") {
        return kZhCn;
    }
    return {};
}

const std::vector<std::string> &builtin_locales()
{
    static const std::vector<std::string> locales{"en_US", "zh_CN"};
    return locales;
}

}  // namespace edi