# xxhh_edi 架构与接口契约

- 插件名：`xxhh_edi`（Endstone 插件名必须匹配 `^[a-z0-9_]+$`）
- 主命令：`/xedi`
- 目标运行环境：Endstone **0.11.13**（API 版本字符串 `0.11`）+ Bedrock Dedicated Server **1.26.52.3**
- 语言标准：C++20；Windows 构建器必须为 **clang-cl**（见 §8）
- 持久化：SQLite3（amalgamation 静态编译进 DLL）+ TOML 配置/语言文件
- 契约头：`include/edi/**`（仅依赖 C++ 标准库，可独立 include）
- 契约校验器：`tools/check-contract.ps1`

本文档与 `include/edi/core/contract.h` 是**冻结契约**：实现（`src/**`）必须服从；修改命令名、权限节点、表名、事件集合或数值上限时，必须同步修改头文件、本文档、迁移脚本与校验器。

---

## 1. 范围与运行环境

### 1.1 交付范围

首批 6 个功能模块：

| 模块 | 职责 | 主要命令 |
|---|---|---|
| teleport | 玩家互传请求、管理员传送、/back、/spawn | `/tpa` `/tpahere` `/tpaccept` `/tpdeny` `/tphere` `/back` `/spawn` |
| home | 家与传送点（warp） | `/sethome` `/home` `/delhome` `/homes` `/setwarp` `/warp` `/delwarp` `/warps` |
| economy | 余额、转账、排行榜、管理员调账 | `/balance` `/pay` `/baltop` `/eco` |
| shop | 商店 GUI、购买/出售、库存、流水 | `/shop` |
| suicide | 确认后自杀 | `/suicide` |
| menu | 手持钟表菜单、主菜单/分页 | `/menu`、`/xedi` |

另有 **core** 基础层（不直接面向玩家）：插件生命周期、配置、SQLite、i18n、命令分派、事件适配、表单适配、玩家/世界访问、冷却与预热、调度器封装、模块注册表。

### 1.2 运行事实（Endstone 0.11.13 实测源码结论）

| 事实 | 证据（SDK 源码） | 设计后果 |
|---|---|---|
| Windows 仅接受 clang-cl + CMake ≥ 3.29 + Ninja + lld-link | `endstone/CMakeLists.txt` L11-41 | 不能用 cl.exe 构建，必须调整工具链（§8.1） |
| 必须 Release/RelWithDebInfo | `include/endstone/endstone.hpp` L21-25（`_ITERATOR_DEBUG_LEVEL == 0`） | 禁止 Debug 构建 |
| 插件产物名带 `endstone_` 前缀 | `include/CMakeLists.txt` L38-51 | 产物为 `endstone_xxhh_edi.dll` |
| 插件目录**不递归**扫描；入口符号 `init_endstone_plugin`；API 版本必须等于 `0.11` | `src/endstone/core/plugin/cpp_plugin_loader.cpp` | dll 必须直接放在 `plugins/` 根下 |
| 数据目录 = dll 所在目录 / 插件名 | `src/endstone/core/plugin/plugin_manager.cpp` L131-143 | 数据目录 `plugins/xxhh_edi/` |
| 命令由 `PluginDescriptionBuilder` 一次性注册；`Plugin::onCommand` 统一分派；命令权限在 `PluginCommand::execute` 中先校验 | `include/endstone/plugin/plugin.h`、`plugin_command.h` | core 只需在描述构造器中生成命令与权限（§8.4） |
| 事件以 `registerEvent<EventType>(&Class::method, *this, priority, ignore_cancelled)` 注册 | `include/endstone/plugin/plugin.h` L136-152 | core 为每种事件注册一个转发器，再分发给模块 |
| 服务器主线程判定 `Server::isPrimaryThread()` | `include/endstone/server.h` L259 | 所有 API 调用前可断言主线程 |
| 调度器只有 `runTask/runTaskLater/runTaskTimer` 及 Async 变体；Async 明确禁止访问 API | `include/endstone/scheduler/scheduler.h` | 后台任务只允许做数据库/文件工作（§7） |
| 表单：ActionForm 回调 `(Player*, int 按钮序号)`；MessageForm `(Player*, int 0/1)`；ModalForm `(Player*, std::string JSON 数组)` | `src/endstone/core/player.cpp` L892-940、`form_codec.cpp` | 统一归一化为 `FormResponse`（§6） |
| 0.11.13 **没有** 自杀/击杀 API，只有 `Mob::setHealth(int)` | `include/endstone/actor/mob.h` | `/suicide` 用 `setHealth(0)`，死亡由 `PlayerDeathEvent` 记录 |
| 0.11.13 **没有** 世界出生点查询 API | `include/endstone/level/*.h` 无 spawn 接口 | `/spawn` 使用配置坐标 + 安全落点解析（§10.1） |
| 物品类型 `ItemTypeId` 内部持有 `string_view`（非拥有） | `include/endstone/identifier.h` | 不得用临时 `std::string` 构造长期持有的 ItemTypeId |
| 表单会话在玩家死亡/退出时不保证回调 | `player.cpp` L876、L902 | 自杀确认与菜单必须在 Quit/Death 主动清理 |

### 1.3 Endstone C++ API 使用清单（实现对照表）

| 需求 | Endstone API | 头文件 | 注意事项 |
|---|---|---|---|
| 插件入口/元数据 | `ENDSTONE_PLUGIN(name, version, Class)`、`PluginDescriptionBuilder`、`Plugin::onLoad/onEnable/onDisable` | `plugin/plugin.h`、`plugin/plugin_description.h` | 命令/权限在 builder 中注册；API 版本由编译期 `ENDSTONE_API_VERSION` 决定 |
| 命令执行 | `Plugin::onCommand(CommandSender&, const Command&, const std::vector<std::string>&)` | `command/command_executor.h` | 参数是原始 token；权限已由 `PluginCommand` 预检 |
| 消息 | `CommandSender::sendMessage/sendErrorMessage`、`Player::sendPopup/sendTip/sendToast/sendTitle` | `command/command_sender.h`、`player.h` | `Message = std::variant<std::string, Translatable>` |
| 权限 | `Permissible::hasPermission(std::string)`、`PermissionDefault` | `permissions/permissible.h`、`permission_default.h` | 每命令声明节点，处理器内二次校验 |
| 在线玩家 | `Server::getOnlinePlayers()`、`getPlayer(std::string)`、`getPlayer(UUID)` | `server.h` | 返回裸指针，只在主线程使用 |
| 传送 | `Actor::teleport(const Location&)`、`Location(Dimension&, x, y, z, pitch, yaw)` | `actor/actor.h`、`level/location.h` | 0.11.12+ 修复跨维度传送 |
| 维度 | `Server::getLevel()`、`Level::getDimension("overworld"/"nether"/"the_end")` | `level/level.h`、`level/dimension.h` | 无世界出生点 API，`/spawn` 用配置 |
| 安全落点 | `Dimension::getHighestBlockYAt(x,z)`、`getBlockAt(...)`、`Block::getType()` | `level/dimension.h`、`block/block.h` | 无 `isSolid/isPassable`，按方块类型名单判断 |
| 物品 | `ItemStack(ItemTypeId, amount, data)`、`ItemTypeId::minecraft("clock")`、`ItemStack::getType().getId()` | `inventory/item_stack.h`、`item_type.h`、`identifier.h` | `Identifier` 持有 `string_view`，不得指向临时字符串 |
| 背包 | `Player::getInventory()`、`PlayerInventory::getItemInMainHand/addItem/removeItem/containsAtLeast/firstEmpty` | `inventory/player_inventory.h`、`inventory/inventory.h` | `addItem` 返回未放入的余量 |
| 物品文本 | `ItemStack::getItemMeta()/setItemMeta()`、`ItemMeta::setDisplayName/setLore` | `inventory/meta/item_meta.h` | meta 需 `std::unique_ptr<ItemMeta>` |
| 表单 | `ActionForm/MessageForm/ModalForm`、`setOnSubmit/setOnClose`、`Player::sendForm(FormVariant)`、`closeForm()` | `form/*.h`、`player.h` | 回调只在主线程且玩家未死亡时触发 |
| 事件 | `Plugin::registerEvent<EventType>(&Class::method, *this, EventPriority, ignore_cancelled)` | `plugin/plugin.h`、`event/*.h` | 用精确事件类型；可取消事件继承 `Cancellable<>` |
| 调度 | `Server::getScheduler()`：`runTask/runTaskLater/runTaskTimer` 与 Async 变体、`cancelTask/cancelTasks` | `scheduler/scheduler.h`、`task.h` | Async 任务禁止访问任何 Endstone API |
| 主线程 | `Server::isPrimaryThread()` | `server.h` | core 用于断言与服务入口检查 |
| 日志 | `Plugin::getLogger()`：`trace/debug/info/warning/error/critical`，支持 `std::format` | `logger.h` | 占位符用 `{}`，不要拼接用户输入 |
| 数据目录 | `Plugin::getDataFolder()`（`plugins/xxhh_edi/`） | `plugin/plugin.h` | 目录可能不存在，需自行 `create_directories` |

---

## 2. 模块边界与依赖

### 2.1 模块表

| 模块 id | 中文名 | 代码目录 | 公开服务接口 | 直接依赖 |
|---|---|---|---|---|
| core | 基础层 | `src/core/**`、`src/plugin.cpp` | 全部 `edi/core/*.h` | 无（仅 Endstone SDK + SQLite + toml++） |
| economy | 经济 | `src/modules/economy/**` | `IEconomyService` | core |
| home | 家与传送点 | `src/modules/home/**` | `IHomeService`、`IWarpService` | core |
| shop | 商店 | `src/modules/shop/**` | `IShopService` | core、economy |
| teleport | 传送 | `src/modules/teleport/**` | `ITeleportService` | core |
| suicide | 自杀 | `src/modules/suicide/**` | `ISuicideService` | core |
| menu | 钟表菜单 | `src/modules/menu/**` | `IMenuService` | core、home、economy、shop、teleport、suicide |

依赖是有向无环图，初始化顺序固定为：
`core → economy → home → shop → teleport → suicide → menu`。
关闭顺序严格逆序。任何模块不得被 core 反向依赖；core 只持有各模块服务的基类指针（由 `plugin.cpp` 装配）。

### 2.2 目录与文件所有权（写入范围）

| 路径 | 所有者 | 内容 |
|---|---|---|
| `CMakeLists.txt`、`scripts/**`、`build.ps1`、`deploy.ps1` | build-eng | 工具链、构建、部署 |
| `include/edi/core/**`、`src/core/**`、`src/plugin.cpp` | core-dev | 基础层与装配 |
| `src/modules/economy/**`、`src/modules/shop/**` | economy-dev | 经济与商店 |
| `src/modules/teleport/**`、`src/modules/home/**`、`src/modules/suicide/**` | teleport-dev | 传送、家/传送点、自杀 |
| `src/modules/menu/**` | menu-dev | 菜单与表单编排 |
| `include/edi/**`、`docs/architecture.md`、`tools/check-contract.ps1` | architect | 契约（本文件与头文件） |
| `tests/**` | 对应模块负责人 | 单元测试与模块夹具 |

### 2.3 头文件依赖规则（可独立 include 的保证）

1. `include/edi/**` 只允许 include：C++ 标准库头、`edi/**` 自身头。
2. 禁止 include `<endstone/...>`、`"endstone/..."`、`src/**` 或任何第三方头（SQLite/toml++ 只在 `src/core/*.cpp` 中使用）。
3. 需要 Endstone 类型时只能**前向声明**（目前仅 `endstone::Player`，见 `edi/core/command.h`），接口签名只使用指针/引用。
4. 每个头文件必须 `#pragma once` 且自包含：单独编译一个只 include 该头的 TU 必须通过（`tools/check-contract.ps1 -Strict` 强制执行）。
5. 数值与字符串常量只在 `edi/core/contract.h`、`edi/core/config.h` 中定义，模块不得重复字面量。

### 2.4 接口头一览

| 头文件 | 契约内容 |
|---|---|
| `edi/version.h` | 插件名/版本/目标 API 与 BDS 版本、主命令、数据文件名 |
| `edi/core/contract.h` | **冻结契约**：命令表、权限表、表名、事件集合、菜单 action id、数值上限 |
| `edi/core/types.h` | Uuid/Timestamp/Money/Position/Status/Outcome 与校验函数声明 |
| `edi/core/config.h` | 配置结构体、默认值、TOML 加载签名 |
| `edi/core/database.h` | 记录结构 + `IDatabase` 与 7 个仓储接口 |
| `edi/core/command.h` | `ISender`、`CommandInvocation`、`ICommandRegistrar` |
| `edi/core/event.h` | 6 种事件负载与 `IEventRegistrar` |
| `edi/core/form.h` | `FormModel`/`FormControl`/`FormResponse`/`IFormService` |
| `edi/core/messaging.h` | i18n 与消息投递 `IMessageService` |
| `edi/core/clock.h` | 墙钟/单调钟 `IClock` |
| `edi/core/log.h` | `ILogger` |
| `edi/core/services.h` | 调度器、世界访问、权限、冷却/预热、菜单项注册表 |
| `edi/core/module.h` | `ModuleContext` 与 `IModule` |
| `edi/modules/*/*_service.h` | 6 个模块的公开服务接口 |
| `edi/edi.hpp` | 汇总头（仅便利，不引入实现） |

---

## 3. 命令与权限

### 3.1 命令总表（与 `kCommands` 逐字段一致）

`别名` 为空写 `-`；`权限节点` 为空写 `-`（由处理器内部逐子命令校验）；`默认` 取值 `true`/`false`/`op`/`not_op`/`console`；`冷却/预热` 单位为秒，格式 `冷却/预热`。

| 命令 | 别名 | 模块 | 用法 | 权限节点 | 默认 | 执行者 | 冷却/预热(s) |
|---|---|---|---|---|---|---|---|
| `/xedi` | - | core | `/xedi [help\|reload\|status]` | - | true | 控制台+玩家 | 0/0 |
| `/menu` | - | menu | `/menu` | `xxhh_edi.command.menu` | true | 玩家 | 0/0 |
| `/tpa` | - | teleport | `/tpa <target: player>` | `xxhh_edi.command.tpa` | true | 玩家 | 60/0 |
| `/tpahere` | - | teleport | `/tpahere <target: player>` | `xxhh_edi.command.tpahere` | true | 玩家 | 60/0 |
| `/tpaccept` | - | teleport | `/tpaccept [player: player]` | `xxhh_edi.command.tpaccept` | true | 玩家 | 0/0 |
| `/tpdeny` | - | teleport | `/tpdeny [player: player]` | `xxhh_edi.command.tpdeny` | true | 玩家 | 0/0 |
| `/tphere` | - | teleport | `/tphere <player: player>` | `xxhh_edi.command.tphere` | op | 玩家 | 0/0 |
| `/back` | - | teleport | `/back` | `xxhh_edi.command.back` | true | 玩家 | 10/0 |
| `/spawn` | - | teleport | `/spawn` | `xxhh_edi.command.spawn` | true | 玩家 | 60/3 |
| `/sethome` | - | home | `/sethome [name: string]` | `xxhh_edi.command.sethome` | true | 玩家 | 0/0 |
| `/home` | - | home | `/home [name: string]` | `xxhh_edi.command.home` | true | 玩家 | 30/3 |
| `/delhome` | - | home | `/delhome [name: string]` | `xxhh_edi.command.delhome` | true | 玩家 | 0/0 |
| `/homes` | - | home | `/homes` | `xxhh_edi.command.homes` | true | 玩家 | 0/0 |
| `/setwarp` | - | home | `/setwarp <name: string>` | `xxhh_edi.command.setwarp` | op | 玩家 | 0/0 |
| `/warp` | - | home | `/warp [name: string]` | `xxhh_edi.command.warp` | true | 玩家 | 30/3 |
| `/delwarp` | - | home | `/delwarp <name: string>` | `xxhh_edi.command.delwarp` | op | 控制台+玩家 | 0/0 |
| `/warps` | - | home | `/warps` | `xxhh_edi.command.warps` | true | 控制台+玩家 | 0/0 |
| `/suicide` | - | suicide | `/suicide` | `xxhh_edi.command.suicide` | true | 玩家 | 0/0 |
| `/balance` | bal\|money | economy | `/balance` | `xxhh_edi.command.balance` | true | 玩家 | 0/0 |
| `/pay` | - | economy | `/pay <target: string> <amount: string>` | `xxhh_edi.command.pay` | true | 玩家 | 2/0 |
| `/baltop` | - | economy | `/baltop [page: int]` | `xxhh_edi.command.baltop` | true | 控制台+玩家 | 0/0 |
| `/eco` | - | economy | `/eco <give\|take\|set> <player: string> <amount: string> [reason: message]` | `xxhh_edi.admin.eco` | op | 控制台+玩家 | 0/0 |
| `/shop` | - | shop | `/shop` | `xxhh_edi.command.shop` | true | 玩家 | 0/0 |

> 表内 `/eco` 的用法单元格写作 `/eco <give\|take\|set> ...` 是为了不把竖线当列分隔符；头文件中的真实 usage 为 `/eco <give|take|set> <player: string> <amount: string> [reason: message]`。校验器会把文档单元格中的 `\|` 还原为 `|` 再比较。

### 3.2 分派规则

1. Endstone 在命令注册时按 usage 语法做 BDS 侧参数校验；进入 `Plugin::onCommand` 的 `args` 是**已切分的原始 token**，不保证数量与类型。
2. core 的 `CommandDispatcher` 按 `command.getName()` 查 `kCommands`，按别名归一化；未声明命令返回 false。
3. 处理器入口统一执行：
   - 玩家专用命令（`player_only=true`）拒绝控制台/命令方块；
   - 再次调用 `sender.hasPermission(spec.permission)`（纵深防御，`/xedi` 的子命令在这里逐项校验）；
   - 冷却检查（`ICooldownService::remaining_ms`），带 `xxhh_edi.teleport.bypass.cooldown` 的管理员绕过；
   - 调用模块绑定的 `CommandHandler`；返回 false 时发送 usage。
4. 参数解析在模块内进行：整数用 `std::from_chars`，金额用 `parse_money`，玩家名先在线查找、再按需离线查库。
5. `/xedi` 子命令：`help`（默认，控制台输出命令列表）、`reload`（管理员）、`status`（管理员，输出 schema 版本、账号数、家/传送点数、任务数）。玩家无参数时打开主菜单。

### 3.3 权限总表（与 `kPermissions` 逐字段一致）

| 权限节点 | 默认 | 模块 | 说明 |
|---|---|---|---|
| `xxhh_edi.command.menu` | true | menu | 打开主菜单 |
| `xxhh_edi.menu.clock` | true | menu | 用钟表右键打开菜单 |
| `xxhh_edi.command.tpa` | true | teleport | 发起传送请求 |
| `xxhh_edi.command.tpahere` | true | teleport | 请求对方传送到自己 |
| `xxhh_edi.command.tpaccept` | true | teleport | 接受请求 |
| `xxhh_edi.command.tpdeny` | true | teleport | 拒绝请求 |
| `xxhh_edi.command.tphere` | op | teleport | 把玩家传送到自己 |
| `xxhh_edi.command.back` | true | teleport | /back |
| `xxhh_edi.command.spawn` | true | teleport | /spawn |
| `xxhh_edi.teleport.bypass.cooldown` | op | teleport | 无视传送冷却 |
| `xxhh_edi.teleport.bypass.warmup` | op | teleport | 无视传送预热 |
| `xxhh_edi.command.sethome` | true | home | 设置家 |
| `xxhh_edi.command.home` | true | home | 回家 |
| `xxhh_edi.command.delhome` | true | home | 删除家 |
| `xxhh_edi.command.homes` | true | home | 列出家 |
| `xxhh_edi.homes.unlimited` | false | home | 绕过家数量上限 |
| `xxhh_edi.command.setwarp` | op | home | 创建传送点 |
| `xxhh_edi.command.warp` | true | home | 传送到传送点 |
| `xxhh_edi.command.delwarp` | op | home | 删除传送点 |
| `xxhh_edi.command.warps` | true | home | 列出传送点 |
| `xxhh_edi.command.suicide` | true | suicide | 使用 /suicide |
| `xxhh_edi.command.balance` | true | economy | 查询余额 |
| `xxhh_edi.command.pay` | true | economy | 转账 |
| `xxhh_edi.command.baltop` | true | economy | 余额排行 |
| `xxhh_edi.admin.eco` | op | economy | 管理员调账 |
| `xxhh_edi.command.shop` | true | shop | 打开商店 |
| `xxhh_edi.admin.reload` | op | core | 重载配置/语言 |
| `xxhh_edi.admin.status` | op | core | 诊断信息 |

### 3.4 默认值与判定

- `PermissionDefault` 与 Endstone 枚举一一对应：`True→PermissionDefault::True`、`False→False`、`Operator→Operator`、`NotOperator→NotOperator`、`Console→Console`。
- 插件级 `default_permission` 设为 `Operator`，但每个权限都显式声明默认值，因此上表即为最终行为。
- 命令级权限：Endstone `PluginCommand::execute` 先用 `Command::testPermission` 检查（`any_of`）；core 在处理器内再做一次精确检查。
- 控制台执行 `/delwarp` `/warps` `/baltop` `/eco` `/xedi` 时，`ISender::uuid()` 为空，模块必须走控制台分支，不允许构造空 UUID 的玩家账户。

---

## 4. SQLite 数据契约

### 4.1 文件、PRAGMA 与迁移

- 文件：`plugins/xxhh_edi/xxhh_edi.db`（`StorageConfig::database_file` 可改）。
- 打开时依次执行：

```sql
PRAGMA journal_mode = WAL;
PRAGMA synchronous = NORMAL;
PRAGMA foreign_keys = ON;
PRAGMA busy_timeout = 5000;
PRAGMA temp_store = MEMORY;
PRAGMA wal_autocheckpoint = 1000;
```

- 版本存于 `PRAGMA user_version`，当前 `kSchemaVersion = 1`；`meta.schema_version` 同步记录便于诊断。
- 迁移只允许**前向**：`v0 → v1` 创建全部表与索引；每个迁移在一个事务内执行，失败回滚且插件不启用。
- 启动时 `foreign_keys=ON` 后执行 `PRAGMA foreign_key_check`，`-IntegrityCheckOnStart` 可开启 `PRAGMA quick_check`。
- 关闭前执行一次 `PRAGMA wal_checkpoint(TRUNCATE)`；备份用 `sqlite3_backup` 写到 `plugins/xxhh_edi/backups/xxhh_edi-<utc>.db`。

### 4.2 表清单（与 `kSchemaTables` 一致）

| 表 | 用途 | 关键索引/约束 |
|---|---|---|
| `meta` | 插件版本、schema 版本、创建时间、货币名等键值 | 主键 key |
| `players` | 玩家账户（余额与登录信息） | 主键 uuid；name NOCASE；balance DESC |
| `homes` | 家 | `UNIQUE(owner_uuid,name)`；owner 索引；级联删除 |
| `warps` | 传送点 | 主键 name NOCASE |
| `economy_transactions` | 资金流水（含商店、转账、调账） | (uuid,at)；ref 幂等唯一 |
| `deaths` | 死亡记录（/back 与审计） | (uuid,at DESC) |
| `player_state` | /back 目标（死亡或最近传送原点） | 主键 uuid；级联删除 |
| `shop_stock` | 商店有限库存 | 主键 item_id；CHECK stock>=0 |
| `shop_ledger` | 商店买卖流水 | (item_id,at)、(uuid,at) |
| `audit_log` | 管理操作审计 | 时间顺序自增 |

### 4.3 DDL（迁移 v1 的权威定义）

```sql
CREATE TABLE meta (
  key   TEXT PRIMARY KEY,
  value TEXT NOT NULL
) STRICT;

CREATE TABLE players (
  uuid       TEXT PRIMARY KEY,
  name       TEXT NOT NULL,
  locale     TEXT NOT NULL DEFAULT 'en_US',
  balance    INTEGER NOT NULL DEFAULT 0 CHECK (balance >= 0),
  first_seen INTEGER NOT NULL,
  last_seen  INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
) STRICT;
CREATE INDEX players_name_idx ON players (name COLLATE NOCASE);
CREATE INDEX players_balance_idx ON players (balance DESC, uuid);

CREATE TABLE homes (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  owner_uuid TEXT NOT NULL REFERENCES players(uuid) ON DELETE CASCADE,
  name       TEXT NOT NULL COLLATE NOCASE,
  dimension  TEXT NOT NULL,
  x          REAL NOT NULL,
  y          REAL NOT NULL,
  z          REAL NOT NULL,
  yaw        REAL NOT NULL DEFAULT 0,
  pitch      REAL NOT NULL DEFAULT 0,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL,
  UNIQUE (owner_uuid, name)
) STRICT;
CREATE INDEX homes_owner_idx ON homes (owner_uuid, name);

CREATE TABLE warps (
  name       TEXT PRIMARY KEY COLLATE NOCASE,
  dimension  TEXT NOT NULL,
  x          REAL NOT NULL,
  y          REAL NOT NULL,
  z          REAL NOT NULL,
  yaw        REAL NOT NULL DEFAULT 0,
  pitch      REAL NOT NULL DEFAULT 0,
  created_by TEXT,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
) STRICT;

CREATE TABLE economy_transactions (
  id            INTEGER PRIMARY KEY AUTOINCREMENT,
  at            INTEGER NOT NULL,
  uuid          TEXT NOT NULL,
  delta         INTEGER NOT NULL,
  balance_after INTEGER NOT NULL,
  reason        TEXT NOT NULL,
  counterparty  TEXT,
  ref           TEXT,
  detail        TEXT
) STRICT;
CREATE INDEX economy_tx_uuid_at_idx ON economy_transactions (uuid, at DESC);
CREATE UNIQUE INDEX economy_tx_ref_uuid_idx ON economy_transactions (ref, uuid) WHERE ref IS NOT NULL;

CREATE TABLE deaths (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  uuid        TEXT NOT NULL,
  name        TEXT NOT NULL,
  dimension   TEXT NOT NULL,
  x           REAL NOT NULL,
  y           REAL NOT NULL,
  z           REAL NOT NULL,
  yaw         REAL NOT NULL DEFAULT 0,
  pitch       REAL NOT NULL DEFAULT 0,
  cause       TEXT NOT NULL,
  killer_uuid TEXT,
  killer_name TEXT,
  message     TEXT,
  at          INTEGER NOT NULL
) STRICT;
CREATE INDEX deaths_uuid_at_idx ON deaths (uuid, at DESC);

CREATE TABLE player_state (
  uuid       TEXT PRIMARY KEY REFERENCES players(uuid) ON DELETE CASCADE,
  back_kind  TEXT NOT NULL CHECK (back_kind IN ('death', 'teleport')),
  dimension  TEXT NOT NULL,
  x          REAL NOT NULL,
  y          REAL NOT NULL,
  z          REAL NOT NULL,
  yaw        REAL NOT NULL DEFAULT 0,
  pitch      REAL NOT NULL DEFAULT 0,
  back_at    INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
) STRICT;

CREATE TABLE shop_stock (
  item_id    TEXT PRIMARY KEY,
  stock      INTEGER NOT NULL CHECK (stock >= 0),
  updated_at INTEGER NOT NULL
) STRICT;

CREATE TABLE shop_ledger (
  id            INTEGER PRIMARY KEY AUTOINCREMENT,
  at            INTEGER NOT NULL,
  uuid          TEXT NOT NULL,
  item_id       TEXT NOT NULL,
  direction     TEXT NOT NULL CHECK (direction IN ('buy', 'sell')),
  quantity      INTEGER NOT NULL CHECK (quantity > 0),
  unit_price    INTEGER NOT NULL,
  total         INTEGER NOT NULL,
  stock_after   INTEGER NOT NULL,
  balance_after INTEGER NOT NULL
) STRICT;
CREATE INDEX shop_ledger_item_at_idx ON shop_ledger (item_id, at DESC);
CREATE INDEX shop_ledger_uuid_at_idx ON shop_ledger (uuid, at DESC);

CREATE TABLE audit_log (
  id     INTEGER PRIMARY KEY AUTOINCREMENT,
  at     INTEGER NOT NULL,
  actor  TEXT NOT NULL,
  action TEXT NOT NULL,
  target TEXT,
  detail TEXT
) STRICT;
```

### 4.4 金额、时间与文本规范

- 金额一律 `INTEGER` 分单位（`kMoneyScale = 100`，即 1 金币 = 100）。TOML/命令输入十进制字符串，落库前转分；显示时固定两位小数并去掉多余的 `.00` 以外的尾零规则见 `format_money`。
- 上限 `kMaxMoney = 10^14` 分（= 10^12 金币），任何加法在事务内先 clamp，超限返回 `invalid_argument`。
- 时间一律 Unix epoch 毫秒（`INTEGER`）；坐标 `REAL`；维度文本只接受 `overworld`、`nether`、`the_end`（`normalize_dimension` 会剥离 `minecraft:` 前缀并小写）。
- 玩家名 1–16 字符；家/传送点名 1–24 字符，允许中文与 `[A-Za-z0-9_-]`，禁止 `/`、空白开头结尾与控制字符；UUID 统一小写 36 位。
- 商店 `item_id` 是配置键（如 `apple`），物品类型是 `minecraft:apple`，两者分离以便改名不影响流水。

### 4.5 事务与并发规则

1. `IDatabase::transaction` 使用 `BEGIN IMMEDIATE`，回调返回失败或抛异常即 `ROLLBACK`；嵌套调用加入外层事务（保存点）。
2. **一次资金变化 = 一个事务**：余额、`economy_transactions`、`shop_stock`、`shop_ledger` 必须同事务提交。
3. 只读查询可在事务外执行；`top_balances`、`count_accounts` 使用 LIMIT/OFFSET，禁止全表排序进内存。
4. 连接只由主线程使用（§7）；`busy_timeout=5000` 用于容忍备份线程的瞬时锁。
5. 幂等：转账、商店购买生成唯一 `ref`（UUID v4 风格 hex），`economy_transactions(ref,uuid)` 唯一索引阻止重放；重试命中唯一冲突视为成功。
6. 流水保留期 `storage.transaction_retention_days`（默认 30 天），维护任务按 `at < cutoff` 分批删除（每批 ≤ 500 行）。

---

## 5. 事件清单

### 5.1 订阅表（与 `kEvents` 一致）

“责任模块”指 `kEvents` 中声明的归属与首个注册者；事件会按注册顺序分发给**所有**订阅模块（例如 economy 订阅 Join，suicide 订阅 Death/Quit 做清理）。

| Endstone 事件 | 责任模块 | 优先级 | 忽略已取消 | 可取消 | 处理动作 |
|---|---|---|---|---|---|
| `PlayerJoinEvent` | core | Normal | false | false | 建/更新账户、刷新 locale、可选发钟表、恢复 /back 状态 |
| `PlayerQuitEvent` | core | Monitor | false | false | 更新 last_seen、清理会话/请求/预热/冷却/表单 |
| `PlayerDeathEvent` | core | Normal | false | false | 写 deaths、更新 player_state(back_kind=death)、取消预热与自杀确认 |
| `PlayerTeleportEvent` | teleport | Monitor | true | true | 若未被取消且 cause≠back：更新 player_state(back_kind=teleport)；取消预热 |
| `PlayerMoveEvent` | core | Normal | false | true | 有预热时判断位移 > 容差则取消预热（无预热直接返回） |
| `PlayerInteractEvent` | menu | Normal | false | true | 右手持钟表（右击空气/方块）→ 防抖后打开菜单；不取消事件 |

### 5.2 处理规则

- 所有订阅都发生在主线程；core 在入口断言 `ITaskScheduler::is_primary_thread()`（Release 下退化为 debug 日志）。
- 事件转发器内部用 `try/catch` 包住每个模块回调；单模块异常只记录日志，不阻断其他模块。
- `PlayerTeleportEvent` 是 `PlayerMoveEvent` 的子类，注册时必须使用精确类型名 `PlayerTeleportEvent`，且 `ignore_cancelled=true` 仅用于记录 /back；若事件已被其他插件取消，不得改写 player_state。
- `PlayerMoveEvent` 触发频率最高：core 先检查 `ICooldownService::is_warming_up(uuid)`，无预热立即返回，不做任何坐标计算。
- 死亡事件里读取 `event.getActor().getLocation()` 作为死亡点；`getDamageSource().getType()` 写 `cause`，`getActor()` 若是玩家写 killer。字段缺失时留空而不是失败。
- 钟表菜单只在 `RightClickAir`/`RightClickBlock` 且 `has_item=true` 时处理；物品类型与配置 `menu.clock_item` 比较（`minecraft:` 前缀可选）。

---

## 6. 表单交互

### 6.1 表单模型与 Endstone 映射

| `FormKind` | Endstone 类型 | 控件 | 提交回调归一化 |
|---|---|---|---|
| `action` | `ActionForm`（`type="form"`） | Button/Label/Header/Divider | `selection` → `button_index`，按按钮顺序解析 `action` |
| `modal` | `ModalForm`（`type="custom_form"`） | Dropdown/Input/Toggle/Slider/StepSlider/Label/Header/Divider | JSON 数组 → `values`（按控件顺序的字符串） |
| `message` | `MessageForm`（`type="modal"`） | 两个按钮 | `0/1` → `message_button`（0=确认，1=取消） |

- `FormModel` 由模块构造；core 的 `FormService` 负责转成 Endstone 类型、分配 `request_id`、保存会话（含按钮 action 映射与过期时间）。
- 每个会话保存：`request_id`、玩家 UUID、`FormKind`、按钮 action 向量、创建时间、提交处理器。TTL `kFormSessionTtlSeconds`，过期后忽略响应。
- 响应处理顺序：会话存在 → 玩家仍在线且未死亡 → TTL 未过 → 归一化 → 调用处理器 → 删除会话。
- 关闭（`on_close`）归一化为 `closed=true`，`button_index=-1`；自杀确认依赖关闭事件取消计时。

### 6.2 响应解析规则

- ActionForm 的 `selection` 只统计 Button 控件（Endstone `player.cpp` L915-926），因此 `FormModel.controls` 中的非按钮控件不占索引；core 建立 `buttons[]` 映射。
- ModalForm 的 `std::string` 是 JSON 数组；core 用内置极简解析器只接受标量（数字/字符串/布尔/null），禁止嵌套对象/数组，解析失败 `values_valid=false`。
- 所有金额/数量输入由模块按字符串重新解析，不信任客户端类型。

### 6.3 菜单树

```text
主菜单（ActionForm，每页 7 个入口 + 上一页/下一页/关闭）
├─ 家        → 家列表页（ActionForm，分页；点击=传送，长列表显示坐标）
├─ 传送点    → 传送点列表页（ActionForm，分页；点击=传送）
├─ 商店      → 商店目录页（ActionForm，分页；点击=物品详情）
│              └─ 物品详情（购买 x1 / x8 / x64、出售 x1 / 全部、返回）
│                   └─ 金额超过阈值 → 确认（MessageForm）
├─ 余额      → 余额页（ActionForm：余额、最近 5 条流水、返回）
└─ 自杀      → 确认页（MessageForm：确认 / 取消；15 秒未确认失效）
```

- 入口可见性由 `IMenuEntryRegistry::visible_entries` 过滤：权限节点 + `visible` 谓词（如经济模块关闭则隐藏余额）。
- 分页按钮 action 固定为 `prev` / `next` / `back` / `close`；页码 1 起，越界 clamp。
- 菜单按钮文本不超过 `kMaxFormTextLength`，图标默认空（不引用外部 URL）。

### 6.4 关键流程

**家/传送点传送**：点击按钮 → 模块重新校验玩家在线、权限、目标存在、预热/冷却 → `begin_warmup(anchor, seconds)` → 完成后 `IWorldAccess::teleport` → 若落点解析失败则报错且不扣冷却。

**商店购买**：
1. 用配置价格（不读客户端）计算总价；校验 `can_add_item` 精确容量。
2. 单事务：读余额与库存 → 校验 → 扣款 → 扣库存 → 写 `economy_transactions` 与 `shop_ledger` → 提交。
3. 提交成功后 `give_item`；若 `give_item` 返回未放入数量（理论上为 0），把余量折算退款并写补偿流水（同一 `ref` 后缀 `:refund`）。
4. 超过 `shop.confirm_threshold` 先走 MessageForm 确认，确认会话 30 秒有效。

**商店出售**：先 `remove_item`（不足则失败），再单事务加余额、回库存、写双流水；事务失败则把物品加回（补偿），并报错。

**/suicide**：命令或菜单 → MessageForm（按钮 1 确认、按钮 2 取消）→ 提交 0 且仍在 15 秒窗口内 → `kill_player()`；关闭/取消/死亡/退出都清理。

**/pay**：解析目标（在线优先，离线按 `players.name`）→ 校验非本人、金额 > 0、双方账户存在 → 单事务双向更新 + 两条流水（共享 `ref`）→ 双方消息。

### 6.5 防作弊与一致性

- 客户端只能回传按钮序号/控件值；价格、数量上限、权限、余额、库存全部服务端重算。
- 表单打开时不扣任何资源；资源变更只发生在提交回调内，且必须再次检查在线状态（玩家可能已退出）。
- 同一玩家同一时间只保留一个活动表单；打开新表单会关闭旧表单（旧会话标记 superseded，不触发业务）。
- 表单文案中的玩家名/家名必须按纯文本渲染，禁止把用户输入拼进 JSON/命令。

---

## 7. 线程模型

### 7.1 主线程（server primary thread）

以下回调**全部**在主线程执行，允许访问 Endstone API 与 SQLite 连接：

- `Plugin::onLoad/onEnable/onDisable`
- `Plugin::onCommand` 与所有模块命令处理器
- 所有事件订阅器（§5）
- `ITaskScheduler::run_later` / `run_timer` 的回调
- 所有表单 `on_submit` / `on_close` 回调（Endstone 游戏线程钩子内）
- SQLite 全部读写、备份触发、配置/语言热重载

core 在 `onEnable` 记录主线程 id；`IWorldAccess::is_primary_thread()` 暴露 `Server::isPrimaryThread()`。Debug 构建在所有服务入口断言；Release 只在关键路径（资金事务、传送、表单提交）记录一次越界错误并拒绝执行。

### 7.2 异步线程（仅文件维护）

SQLite 连接与所有仓储**只在主线程**使用。异步线程只允许处理已经落盘、已关闭的普通文件：

| 任务 | 执行线程 | 说明 |
|---|---|---|
| `sqlite3_backup` 快照到 `backups/` | **主线程** timer | `IDatabase::backup_to`，在事务外执行；间隔 `storage.backup_interval_minutes`；小库为毫秒级 |
| 快照 gzip 与保留清理（保留 `backup_keep` 份） | 异步 | 只操作 `backups/` 下的普通文件，不碰 SQLite 与 Endstone |
| 流水清理 `purge_before` | **主线程** timer，每批 ≤ 500 行 | 每 tick 一批，避免长事务与卡顿 |
| 完整性检查 | **主线程** | 启动时或管理员 `/xedi status` |

禁止事项：

1. 异步任务不得调用任何 Endstone API，也不得访问 `IDatabase` 或任何仓储。
2. 异步任务不得持有 `endstone::Player*`、`Level*`、`Block*` 等指针。
3. 异步任务只允许 `std::filesystem` 与纯数据操作；结果通过 `run_later(0, ...)` 投回主线程，并重新查在线状态。
4. 除调度器外不自建 `std::thread`；不用 `std::async`。

### 7.3 关闭顺序（`onDisable`）

1. 设置 `disabling_ = true`：命令/事件/表单回调入口直接返回（Endstone 会先阻止禁用插件的命令，但表单回调可能已排队）。
2. 按逆序调用模块 `shutdown()`：清理会话、取消预热、注销菜单项、停止计时器。
3. `ITaskScheduler` 取消本插件全部任务并等待异步任务结束（`std::atomic<int> inflight` + 5 秒上限）。
4. `FormService::forget_all()`；`CooldownService::clear_all()`；tpa 请求表清空。
5. `PRAGMA wal_checkpoint(TRUNCATE)`；`IDatabase::close()`。
6. 记录 `xxhh_edi disabled in N ms`。任何步骤抛异常只记录，不阻止后续步骤。

### 7.4 冷却与预热实现约定

- 冷却键：`"tpa"`、`"home"`、`"warp"`、`"spawn"`、`"back"`、`"pay"`；按 `(uuid,key)` 存 `steady_ms` 截止时间，玩家退出即清。
- 预热：每个玩家最多一个；记录锚点坐标与截止 `steady_ms`；完成时执行一次回调。移动距离按三维欧氏距离 > `warmup_move_tolerance` 取消；换维度立即取消；死亡/退出/新预热覆盖时取消。
- 管理员权限 `xxhh_edi.teleport.bypass.cooldown` / `.warmup` 在检查处生效，不写入状态。

---

## 8. 构建与部署

### 8.1 工具链硬约束（必须遵守）

| 项目 | 要求 | 原因 |
|---|---|---|
| 编译器 | **clang-cl**（Clang + MSVC 前端，VS Build Tools 组件 `Microsoft.VisualStudio.Component.VC.Llvm.Clang`） | Endstone 0.11.13 顶层 CMake 在 WIN32 下硬性检查 |
| CMake | **≥ 3.29** | 需要 `CMAKE_LINKER_TYPE=LLD` |
| 生成器 | **Ninja** | Endstone 硬性检查，非 Ninja 直接报错 |
| 链接器 | **lld-link** | CMake 设置为 LLD |
| 构建类型 | **Release** 或 RelWithDebInfo | `_ITERATOR_DEBUG_LEVEL` 必须为 0 |
| 语言标准 | C++20，`CMAKE_CXX_EXTENSIONS OFF` | API 使用 `std::format` 等 |
| Windows SDK | 10.0.26100 或更新（随 VS Build Tools） | BDS 目标平台 |

VS Build Tools 安装时至少勾选：`MSVC v143 x64/x86 build tools`、`Windows 11 SDK`、`C++ Clang Compiler for Windows`、`C++ CMake tools for Windows`（或单独安装 CMake/Ninja）。

### 8.2 CMakeLists 结构

```cmake
cmake_minimum_required(VERSION 3.29)
project(xxhh_edi CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Endstone 在子工程里设置 LLD，但变量不会传播到父作用域，必须在这里再设一次
set(CMAKE_LINKER_TYPE LLD)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include(FetchContent)
FetchContent_Declare(
    endstone
    GIT_REPOSITORY https://github.com/EndstoneMC/endstone.git
    GIT_TAG v0.11.13
)
# 离线/代理环境：指向本机已解压的 SDK，跳过网络
# set(FETCHCONTENT_SOURCE_DIR_ENDSTONE "D:/C++/deps/endstone")
FetchContent_MakeAvailable(endstone)

# SQLite3 amalgamation：作为 C 目标静态编入 DLL
add_library(sqlite3 STATIC third_party/sqlite3/sqlite3.c)
target_compile_definitions(sqlite3 PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_DQS=0
    SQLITE_DEFAULT_FOREIGN_KEYS=1)

# 目录内新增 .cpp 时无需改 CMake；CONFIGURE_DEPENDS 会让 Ninja 在重配时重新扫描
file(GLOB_RECURSE EDI_CORE_SOURCES CONFIGURE_DEPENDS "src/core/*.cpp")
file(GLOB_RECURSE EDI_MODULE_SOURCES CONFIGURE_DEPENDS "src/modules/*/*.cpp")
endstone_add_plugin(${PROJECT_NAME}
    src/plugin.cpp
    ${EDI_CORE_SOURCES}
    ${EDI_MODULE_SOURCES})
target_link_libraries(${PROJECT_NAME} PRIVATE sqlite3)
target_include_directories(${PROJECT_NAME} PRIVATE include third_party)
target_compile_definitions(${PROJECT_NAME} PRIVATE EDI_VERSION="${PROJECT_VERSION}")
```

- `endstone_add_plugin` 会设置 `PREFIX "endstone_"`、隐藏符号可见性；不要手写 `add_library` 替代。
- 模块负责人只在各自 `src/modules/<id>/` 下新增文件；core-dev 只在 `src/core/` 下新增。构建脚本应在发布前执行一次干净重配，保证源文件集合可复现。
- 第三方头只在 `src/core/config.cpp`（toml++）与 `src/core/database.cpp`（sqlite3.h）中出现。

### 8.3 依赖获取策略

| 依赖 | 版本 | 获取方式 | 缓存位置 |
|---|---|---|---|
| Endstone SDK | v0.11.13 | `FetchContent`；失败时 `FETCHCONTENT_SOURCE_DIR_ENDSTONE` 指向本地解压目录 | `D:\C++\deps\endstone` |
| expected-lite | v0.8.0（Endstone 依赖） | 同上，`FETCHCONTENT_SOURCE_DIR_EXPECTED-LITE` | `D:\C++\deps\expected-lite` |
| sqlite3 amalgamation | 3.46.x | 一次性下载 `sqlite-amalgamation-*.zip`，解压到 `third_party/sqlite3/` 并纳入仓库 | 仓库内 |
| toml++ | 3.4.0（单头） | 一次性下载 `toml.hpp` 到 `third_party/tomlplusplus/` | 仓库内 |

本机 GitHub 直连经本地代理可用 `curl.exe` 下载 zip，但 `git clone` 可能失败；构建脚本必须支持离线源目录覆盖。**不得**在 configure 阶段依赖网络成功。

### 8.4 插件描述与命令注册（单一事实来源）

`src/plugin.cpp` 用循环从 `kCommands`/`kPermissions` 生成描述，禁止手抄：

```cpp
ENDSTONE_PLUGIN("xxhh_edi", "0.1.0", XxhhEdiPlugin)
{
    description = "Teleport, homes, warps, economy, shop, suicide and clock menu.";
    authors = {"xxhh"};
    prefix = "xxhh";
    load = endstone::PluginLoadOrder::PostWorld;

    for (const auto &spec : edi::kCommands) {
        auto &cmd = command(std::string(spec.name));
        cmd.description(std::string(spec.description)).usages(std::string(spec.usage));
        if (!spec.permission.empty()) {
            cmd.permissions(std::string(spec.permission));
        }
        // aliases 是 '|' 分隔；CommandBuilder::aliases 每次调用都插入 set，可循环单个别名
        std::string_view aliases = spec.aliases;
        while (!aliases.empty()) {
            const auto pos = aliases.find('|');
            cmd.aliases(std::string(aliases.substr(0, pos)));
            aliases = pos == std::string_view::npos ? std::string_view{} : aliases.substr(pos + 1);
        }
    }
    for (const auto &spec : edi::kPermissions) {
        permission(std::string(spec.node))
            .description(std::string(spec.description))
            .default_(to_endstone(spec.default_value));
    }
}
```

`to_endstone(PermissionDefault)` 是 core 的 5 分支映射函数。命令处理器在 `onEnable` 时通过 `edi::ICommandRegistrar` 绑定，未绑定的命令返回 false（发送 usage）。

### 8.5 部署与验证

1. 产物：`build/Release/endstone_xxhh_edi.dll`（CMake 前缀自动添加）。
2. 目标：`C:\Endstone12652\server\bedrock_server\plugins\endstone_xxhh_edi.dll`（**目录顶层**；加载器不递归）。
3. 数据目录首次运行自动创建：`plugins/xxhh_edi/`（`config.toml`、`lang/`、`xxhh_edi.db`、`backups/`）。
4. 重启：`C:\Endstone12652\stop-endstone.cmd` → 复制 dll → `start-endstone.cmd`。
5. 日志验收：出现 `Enabling xxhh_edi v0.1.0`，无 `Failed to load c++ plugin`、无 `incompatible API version`。
6. 命令验收：`/xedi status` 输出 schema=1、modules=6、db=ok；`/help xedi` 可见全部 23 条命令。
7. 数据验收：执行 `/sethome`、`/pay`、`/shop` 后 `xxhh_edi.db` 中对应表行数增加，重启后仍在。

---

## 9. 配置（config.toml）

首次运行生成带注释的默认文件；未知键告警、非法值拒绝启用并指出 TOML 路径。价格为**金币字符串**，解析为分存储。

```toml
config_version = 1

[modules]
core = true
teleport = true
home = true
economy = true
shop = true
menu = true
suicide = true

[spawn]
enabled = true
dimension = "overworld"
x = 0.0
y = 64.0
z = 0.0
yaw = 0.0
pitch = 0.0
resolve_safe = true

[teleport]
tpa_cooldown_seconds = 60
tpa_request_ttl_seconds = 120
max_pending_requests = 5
warmup_seconds = 3
back_cooldown_seconds = 10
spawn_cooldown_seconds = 60
cancel_warmup_on_move = true
warmup_move_tolerance = 0.75
allow_cross_dimension = true

[homes]
max_homes = 3
cooldown_seconds = 30
warmup_seconds = 3
allow_numeric_names = true
overwrite_existing = true

[warps]
cooldown_seconds = 30
warmup_seconds = 3
max_name_length = 24

[economy]
currency_name = "金币"
currency_symbol = "¤"
starting_balance = "100.00"
max_balance = "1000000000000.00"
allow_negative = false
allow_offline_pay = true
pay_cooldown_seconds = 2
baltop_page_size = 10

[shop]
buy_enabled = true
sell_enabled = true
page_size = 6
sell_refund_ratio = 0.5
require_confirm_over = true
confirm_threshold = "1000.00"

[[shop.items]]
id = "apple"
item_type = "minecraft:apple"
amount = 16
data = 0
buy_price = "10.00"
sell_price = "4.00"
max_stock = 200
restock_amount = 40
restock_interval_seconds = 600
enabled = true
display_name = "苹果 x16"

[[shop.items]]
id = "torch"
item_type = "minecraft:torch"
amount = 32
buy_price = "6.00"
sell_price = "2.00"
max_stock = -1

[menu]
clock_enabled = true
clock_item = "minecraft:clock"
clock_display_name = "xxhh 菜单"
clock_lore = ["右键打开菜单"]
give_clock_on_join = false
page_size = 7
debounce_ms = 500
show_balance = true
show_home_count = true

[storage]
database_file = "xxhh_edi.db"
busy_timeout_ms = 5000
wal = true
integrity_check_on_start = false
backup_interval_minutes = 0
backup_keep = 7
transaction_retention_days = 30

[messages]
default_locale = "zh_CN"
locales = ["zh_CN", "en_US"]
use_player_locale = true
prefix = "[xxhh]"
```

重载 `/xedi reload` 的原子性：先解析到临时 `Config`，校验通过后一次性替换；存储路径/端口类不可热改项只在日志提示重启。语言文件可独立热重载。

---

## 10. 六模块详细契约

### 10.1 传送模块（teleport）

- **命令**：`/tpa` `/tpahere` `/tpaccept` `/tpdeny` `/tphere` `/back` `/spawn`（字段见 §3.1）。
- **权限**：`xxhh_edi.command.tpa`、`.tpahere`、`.tpaccept`、`.tpdeny`、`.tphere`、`.back`、`.spawn`、`xxhh_edi.teleport.bypass.cooldown`、`.bypass.warmup`。
- **数据表**：`player_state`（/back，back_kind=death/teleport）、`deaths`（只读最近死亡）；tpa 请求仅内存（TTL 120s，最多 5 条/人）。
- **事件**：订阅 `PlayerTeleportEvent`（Monitor，ignore_cancelled=true）记录传送原点；`PlayerDeathEvent`（由 core 统一写状态）。
- **表单**：无（纯命令）；菜单中的传送点列表由 home 模块的 `open_warp_menu` 提供，传送模块不直接建表单。
- **规则**：同请求方向只保留一条同目标请求；接受/拒绝后可再次请求；`/tpahere` 与 `/tpa` 共用请求池，方向字段区分；跨维度在 `allow_cross_dimension=false` 时拒绝。
- **失败码**：`permission_denied`、`cooldown`、`warmup`、`not_found`（目标/请求）、`not_available`（跨维度）、`internal_error`（落点解析失败）。

### 10.2 家与传送点模块（home）

- **命令**：`/sethome` `/home` `/delhome` `/homes` `/setwarp` `/warp` `/delwarp` `/warps`。
- **权限**：`xxhh_edi.command.sethome/.home/.delhome/.homes/.setwarp/.warp/.delwarp/.warps`、`xxhh_edi.homes.unlimited`。
- **数据表**：`homes`（owner、name NOCASE、坐标、时间）；`warps`（name NOCASE、坐标、created_by）。
- **事件**：不直接订阅；传送经 `IWorldAccess::teleport`（触发 TeleportEvent 记录 /back）。
- **表单**：`open_home_menu(player, page)`、`open_warp_menu(player, page)`（ActionForm，分页 7，按钮 action `home:<name>` / `warp:<name>` / `prev` / `next` / `back`）。
- **规则**：家名缺省时：只有 1 个家则选它，多个则要求显式名称；设置同名家按 `overwrite_existing` 覆盖；数量上限检查在插入前，`homes.unlimited` 绕过；传送点创建/删除需管理员权限；传送点列表对普通玩家可见但点击仍校验 `warp` 权限与存在性。

### 10.3 经济模块（economy）

- **命令**：`/balance`（别名 `bal`、`money`）、`/pay`、`/baltop`、`/eco`。
- **权限**：`xxhh_edi.command.balance/.pay/.baltop`、`xxhh_edi.admin.eco`。
- **数据表**：`players.balance`、`economy_transactions`、`audit_log`。
- **事件**：`PlayerJoinEvent`（确保账户、刷新 name/locale/last_seen）、`PlayerQuitEvent`（last_seen）。
- **表单**：余额页（菜单）显示余额 + 最近 5 条流水；不提供输入控件。
- **规则**：`/pay` 金额必须 > 0 且 ≤ 余额；同一 `ref` 双流水；`/eco take` 使余额低于 0 时夹到 0 并把实际扣减额写流水；`set` 直接设为目标值（含 0）；所有管理操作写 `audit_log` 与流水，`reason` 缺省 `eco.<action>`。
- **失败码**：`insufficient_funds`、`invalid_argument`、`not_found`、`permission_denied`、`conflict`（并发余额变化重试一次后放弃）。

### 10.4 商店模块（shop）

- **命令**：`/shop`。
- **权限**：`xxhh_edi.command.shop`；物品可附加 `shop.items[].permission`。
- **数据表**：`shop_stock`（有限库存）、`shop_ledger`、`economy_transactions`（与 economy 同事务）、`audit_log`（可选大额购买）。
- **事件**：无订阅；表单提交驱动。
- **表单**：目录页（每页 6 个物品，显示名称/价格/库存）、详情页（购买 1/8/64、出售 1/全部、返回）、确认页（MessageForm）。
- **规则**：库存 `-1` 表示无限（不建 stock 行）；有限库存首次访问按 `max_stock` 初始化；购买数量上限 `kShopMaxQuantity` 且按堆叠计算；出售数量 0 = 全部，按 `sell_price`，为 0 时按 `buy_price * sell_refund_ratio` 向下取整；物品发放失败必须退款/回滚；同一玩家 2 秒内同物品同方向重复提交由表单会话去重。
- **失败码**：`out_of_stock`、`insufficient_funds`、`inventory_full`、`not_found`（物品/玩家）、`invalid_argument`、`permission_denied`。

### 10.5 /suicide 模块（suicide）

- **命令**：`/suicide`。
- **权限**：`xxhh_edi.command.suicide`。
- **数据表**：不新增；死亡由 `deaths` + `player_state` 记录（core 的 PlayerDeathEvent 处理器）。
- **事件**：订阅 `PlayerDeathEvent`/`PlayerQuitEvent` 仅用于清理确认状态（也可由 core 广播清理，模块必须幂等）。
- **表单**：`MessageForm` 确认页（按钮 1=确认自杀，按钮 2=取消），TTL `kSuicideConfirmSeconds`。
- **规则**：重复 `/suicide` 只刷新计时不叠表单；确认时再次校验在线、未死亡、仍在窗口；`kill_player` 失败（适配器不可用）返回 `not_available` 并清理状态。

### 10.6 钟表菜单模块（menu）

- **命令**：`/menu`、`/xedi`（无参数）。
- **权限**：`xxhh_edi.command.menu`、`xxhh_edi.menu.clock`。
- **数据表**：只读聚合：余额（`players.balance`）、家数量（`homes`）、传送点数量（`warps`）。
- **事件**：`PlayerInteractEvent`（右击空气/方块 + 手持配置的钟表）→ 防抖 500ms → 打开主菜单；`PlayerQuitEvent` 清理。
- **表单**：主菜单 ActionForm；家/传送点/商店/余额/自杀分页由对应模块服务打开；每页 7 项 + prev/next/close。
- **规则**：入口权限过滤在渲染前完成；按钮 action 只使用服务端生成的 id（`entry:<id>`、`menu:page:<n>`），点击后重新校验权限；玩家在表单打开期间退出/死亡，提交直接丢弃。

---

## 11. 消息键与 i18n

- 文件：`plugins/xxhh_edi/lang/<locale>.toml`，顶层 `[messages]`，键如 `teleport.tpa.sent = "已向 ${target} 发送传送请求"`。
- 占位符统一 `${name}`，由 `IMessageService::render` 替换；未知占位符保留原文并在 debug 日志提示。
- 缺失键回退顺序：玩家 locale → `messages.default_locale` → `en_US` → 键名本身；每次启动统计缺失键数量。
- 颜色：模板允许 `§` 颜色码；控制台输出自动去除 `§` 序列。`prefix` 只加在聊天消息前，不加在表单标题/物品名上。
- 核心键清单（实现必须提供 zh_CN 与 en_US 两份）：

```text
common.error.player_only, common.error.no_permission, common.error.unknown_player,
common.error.invalid_amount, common.error.invalid_name, common.error.usage,
teleport.tpa.sent, teleport.tpa.received, teleport.tpa.accepted, teleport.tpa.denied,
teleport.tpa.expired, teleport.tpa.none, teleport.tpa.limit, teleport.warmup,
teleport.cancelled, teleport.failed, teleport.back.none, teleport.spawn.done,
home.set, home.deleted, home.not_found, home.limit, home.none, home.list.header,
warp.set, warp.deleted, warp.not_found, warp.none, warp.list.header,
economy.balance, economy.balance.other, economy.pay.sent, economy.pay.received,
economy.pay.insufficient, economy.pay.self, economy.eco.applied,
economy.baltop.header, economy.baltop.row, economy.baltop.empty,
shop.title, shop.item, shop.buy, shop.sell, shop.bought, shop.sold, shop.out_of_stock,
shop.insufficient_funds, shop.inventory_full, shop.disabled, shop.confirm.title,
suicide.confirm.title, suicide.confirm.button, suicide.cancel.button, suicide.done,
suicide.expired, suicide.failed,
menu.title, menu.entry.home, menu.entry.warp, menu.entry.shop, menu.entry.balance,
menu.entry.suicide, menu.button.prev, menu.button.next, menu.button.back, menu.button.close,
menu.balance.line, menu.closed, menu.no_permission
```

---

## 12. 风险与待验证清单

| 风险 | 影响 | 处理 |
|---|---|---|
| VS Build Tools 只装 MSVC 未装 LLVM | configure 直接失败 | t1 必须加装 `VC.Llvm.Clang` 与 CMake≥3.29/Ninja（已通知） |
| GitHub 经本地代理 `git clone` 失败 | FetchContent 失败 | 用 `curl` 下 zip + `FETCHCONTENT_SOURCE_DIR_*` 覆盖 |
| 0.11.13 无 world spawn API | `/spawn` 行为依赖配置 | 配置 + `resolve_safe`；文档已声明 |
| 无 suicide API | `/suicide` 依赖 `setHealth(0)` | 运行时验证死亡事件是否触发；失败返回 `not_available` |
| `PlayerInteractEvent` 右击钟表可能不触发（BDS 行为） | 钟表菜单不可用 | VPS 实测；兜底 `/menu` 仍可用 |
| ModalForm 返回 JSON 数组字段顺序 | 商店/表单解析错位 | core 极简解析器 + 单元测试固定样本；菜单主体只用 ActionForm |
| SQLite 备份线程与业务写入并发 | 短暂 busy | WAL + busy_timeout=5000 + 备份期间禁止新事务 |
| 服务器 reload 时 DLL 仍被映射 | 数据丢失/崩溃 | 关闭顺序 §7.3；DB 关闭后再返回 |
| `endstone_add_plugin` 前缀与部署名不一致 | 服务器不加载 | 统一使用 `endstone_xxhh_edi.dll` |
| 中文名/表情符号写入物品 lore | 客户端显示异常 | 表单与物品文本只允许 UTF-8 且长度受限；不写控制字符 |

---

## 附录 A：契约校验器

`tools/check-contract.ps1` 执行以下检查（任何一项失败即退出码 1）：

1. 必需文件存在（本文档、`include/edi/core/contract.h`、`include/edi/edi.hpp`）。
2. 本文档章节完整（§1–§12 与 6 个模块小节）。
3. 解析 `kCommands`，逐字段与 §3.1 表格比对（名称、别名、模块、usage、权限、默认、执行者、冷却/预热）。
4. 解析 `kPermissions`，逐字段与 §3.3 表格比对（节点、默认、模块），并验证非空说明。
5. 每个命令的权限节点都存在于权限表（`/xedi` 除外）。
6. `kSchemaTables` 的每个表名在 §4 中出现。
7. `kEvents` 的每个事件名在 §5 中出现。
8. 所有 `include/edi/**/*.h`：存在 `#pragma once`、不含 `endstone/` 或 `src/` include、且（在提供编译器时）可独立编译；`-Strict` 下无编译器即失败。

校验器参数：`-Root <仓库路径>`、`-Strict`、`-Verbose`。