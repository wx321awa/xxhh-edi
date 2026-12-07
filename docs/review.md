# xxhh_edi 代码审查（round 3：t27 的 P1 修复核验 + 商店 DB↔背包崩溃一致性）

verdict: needs_revision
Findings: P0=0 P1=1 P2=13

只读复审当前工作区（未部署、未改 `src/**`）。本轮按 captain 要求区分「普通异常补偿」与「断电/进程崩溃一致性」：t27 新增的 `fail_remove_item` 用例只能证明前者（异常路径能回滚），不能证明后者（进程在两步之间退出时的状态）。

## 0. t26 三条 P1 的复审判定

| 原 finding | 修复位置 | 判定 |
|---|---|---|
| 原 P1-1 表单服务停用/重载 UAF | `src/core/forms.cpp:211-233`、`src/core/forms.cpp:25`、`src/plugin.cpp:505-507` | pass：先快照全部 uuid 再 `sessions_.clear()`、最后逐个 `closeForm()`；close 回调找不到会话自然 no-op。`closing_` 在 `open()` 入口拒绝新会话，`handle_close`（`forms.cpp:320`）对已清空会话直接返回，shutdown 期间不会再重入模块或复活 handler。 |
| 原 P1-2 坐标越界与下界无落点 | `src/core/world.cpp:203-233` | pass：记录 Y 优先（`clear_pair` 校验）→ 地表向上 → 向下完整回退；`clear_pair`（`world.cpp:179-193`）要求 feet/head 可通行且下方可站立，下界 bedrock 屋顶下也能找到落点。无记录 Y 时回落取该列最高可站立点（与目标洞穴可能不同层，属可接受近似）。 |
| 原 P1-3 商店异常回滚不生效 / 子单位不退款 | `src/modules/shop/shop_service.cpp:690-722`、`tests/economy/test_shop.cpp:352` | pass（仅异常路径）：catch 里显式置 `delivered.status = failure` 且 `value = total_items`，`leftover` 归为全额，全额/子单位比例退款路径均可执行；`test_fakes.h` 的异常注入用例覆盖该分支。但跨存储崩溃窗口仍未闭合（见 P1-1）。 |

## 1. P1（本轮阻塞）

- **P1-1** `src/modules/shop/shop_service.cpp:909` 出售把「SQLite 事务提交」放在「背包扣除」之前：`:872-900` 的事务已提交（加钱/加库存/写流水），`:909` 才调用 `remove_item`，两步之间没有任何持久化的待处理记录；进程在窗口内退出（BDS 崩溃/被 kill/断电）后重启，玩家既拿到钱又保留物品，且无恢复机制能发现这笔账（流水显示已出售、背包仍在），构成可累积的经济通胀。买入是镜像问题：`:676` 提交扣款后 `:685-689` 才发货，崩溃则「扣了钱没收到货」；而 `:690-699` 的 catch 假定发货完全失败并全额退款，若 `give_item` 在部分放入后才抛异常，会按 0 到货退款而部分物品已到手。`compensate_sell_reverse`（`:942-978`，`:920` 调用）失败时只 `log_.error`、不重试也不隔离，普通 DB 失败同样会留下「钱已入账、物品未扣」的状态。修复：在同一个事务里写一条可恢复的待处理交易行（ref/uuid/item/quantity/kind），启动或玩家进入时对账：未完成的 sell 重新扣物后清理、未完成的 buy 发货或退款；或者出售改为先扣物、后提交，把崩溃代价限定为丢物而不是钱货并得；补偿失败必须重试/进隔离表，不能只记日志。

## 2. P2（非阻塞，行号按当前文件校正）

- **P2-1** `src/core/database.cpp:32` DDL `CHECK (balance >= 0)` 与 `economy.allow_negative`（`config.cpp:388`、`database.cpp:1106`）冲突：开启负余额后写负值必触发 `SQLITE_CONSTRAINT`。
- **P2-2** `src/modules/menu/menu_common.cpp:46` teleport 段可见性节点仍含已删除的 `xxhh_edi.command.tp`（当前 28 权限表已无此节点）。
- **P2-3** `src/core/config.cpp:288` 的 `spawn.resolve_safe` 与 `src/core/config.cpp:315` 的 `teleport.cancel_warmup_on_move` 只被解析/校验，业务侧从未读取（全库仅 config 默认值出现）；开关无效果。
- **P2-4** `src/core/world.cpp:117` `resolve_safe` 失败时回落到未消毒的原目的地；`src/core/world.cpp:127-138` 在 teleport 真正成功前就覆盖 `/back` 原点，传送被拒会污染回程点。
- **P2-5** `src/modules/teleport/teleport_module.cpp:618` 关闭表单分支不 `cancel_refresh`，`:693-699` 的定时器仍会在关闭后重开页面（当前 hub 由 menu 接管，属潜伏问题）。
- **P2-6** `src/core/world.cpp:302` `remove_item` 部分移除后返回 failure 时已移除部分不回滚（`containsAtLeast` 只按 canonical type，`display/data` 不匹配时可出现部分扣除）；`src/core/world.cpp:348-353` `can_add_item` 用无 `display_name/lore` 的探针估算容量。
- **P2-7** `src/modules/shop/shop_module.cpp:91` 只取消补货定时器，没有 quit 清理；`shop_service.cpp:362` 的 `pending_confirm_` 与 `shop_service.cpp:181-198` 的 `last_submit_` 对已退玩家条目滞留（有 256 上限但无退出即清）。
- **P2-8** `src/modules/economy/economy_module.cpp:267` `/baltop` 页码无上限，极大 page 使 `(page-1)*page_size` 发生 int 溢出（UB）。
- **P2-9** `src/modules/teleport/teleport_service.cpp:506` warmup 起点与落地后各 set 一次 cooldown，实际冷却为 warmup+cooldown，与配置语义不一致（`home_service.cpp:212-239` 同型）。
- **P2-10** `src/core/event_bus.cpp:125` 每 tick/每消息固定开销：无条件注册 PlayerMove，每次移动构建 MoveEvent（uuid/name/位置字符串）而消费方只在 warmup 时使用；`plugin.cpp:270` 每条命令/消息的 locale 解析都查一次 accounts；`plugin.cpp:396` 全库 `sqlite3_backup` 在主线程执行；`menu_controller.cpp:544` 每次传送页渲染都通过 `capture_pending` 完整构建并丢弃 teleport 模块页。
- **P2-11** `src/modules/home/home_service.cpp:483` 模块 home 页设家不复核 `sethome` 权限；`:519` 删除使用 `home` 节点而非 `delhome`（menu 接管后不可达，属潜伏）。
- **P2-12** `src/core/forms.cpp:266` disabled button 仍保留 action、仅置 `values_valid=false`；当前 handler 都先查 `values_valid`，但契约脆弱，一旦有新 handler 不查即绕过。
- **P2-13** `src/modules/shop/shop_service.cpp:931` `compensate_sell`（声明在 `shop_service_impl.h:83`）在改为「先事务后扣物」后已无调用方，属死代码，应删除以免误用。

## 3. 无回归核验

- 相邻改动（23:31–23:40）涉及 `forms.cpp`、`adapters.h`、`config.cpp`、`config.h`、`menu_module.*`、`menu_controller.cpp` 与 core/menu 测试；已核对：`Session::uuid` 仅由 `forms.cpp` 赋值消费，无其它聚合初始化；menu shutdown（`menu_controller.cpp:176-190`）清空 `teleport_sessions_`、refresh token 与 generation；`open()` 的 `closing_` 守卫不会在正常启用时误伤（服务实例在 shutdown 后重建）。
- t27 声明的 `world.cpp`/`shop_service.cpp`/`shop_service_impl.h`/`tests-economy` 改动与工作区一致；`World::give_item/remove_item/count_item` 签名未变，teleport/home/menu 调用方无需同步改。
- 未发现新的权限绕过：shop 三个动作入口仍复检 `xxhh_edi.command.shop`（`shop_service.cpp:393/426/487`），item 权限与命令派发路径未变。
- SQL 仍全部参数化（仅 `database.cpp` 的数值 cutoff 为拼接常量）；`BEGIN IMMEDIATE` + savepoint + `(ref,uuid)` 幂等形状未变。
- 契约未变：`kCommands == 23`、`kPermissions == 28`、无 `/tp`；`tools/review-report.ps1` 实跑 18 组检查通过。

## 4. 结论

- t26 的三条 P1 中，表单生命周期与坐标落点已完整修复，商店异常/子单位退款路径已修复并通过单测；因此这三点可判定为 pass。
- 但商店的 DB↔背包两步提交没有持久化意图与恢复机制：出售方向在进程崩溃时产生「钱货并得」，买入方向产生「扣款未发货」，补偿失败只记日志。按 captain 要求，这条不计入 t27 的异常补偿证据，单独记为 P1-1。
- verdict=needs_revision：需要为跨存储交易补待处理记录/启动对账（或改为安全的提交顺序）后再复审。t27 的 `remove_item` 失败用例建议保留，但它只覆盖普通异常补偿。