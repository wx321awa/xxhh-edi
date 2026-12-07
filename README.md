# xxhh_edi

**XXHH 出品的 Endstone 基岩版（BDS）CMI 风格综合插件。**

`xxhh_edi` 用 C++20 为 [Endstone](https://endstone.dev/) 0.11.13 / BDS 1.26.52.3 编写，目标是把 CMI 的核心服管功能带到基岩版专用服务器：

| 模块 | 功能 | 状态 |
|---|---|---|
| `teleport` | `/tpa` `/tpahere` `/tpaccept` `/tpdeny` `/tphere` `/back` `/spawn` | ✅ |
| `home` | `/sethome` `/home` `/delhome` `/homes` `/setwarp` `/warp` `/delwarp` `/warps` | ✅ |
| `suicide` | `/suicide`（15s 二次确认） | ✅ |
| `economy` | `/balance` `/pay` `/baltop` `/eco give\|take\|set` | ✅ |
| `shop` | `/shop` 表单 GUI 商店，库存 / 补货 / 防刷 | ✅ |
| `menu` | `/menu` + 手持钟右键打开全 GUI 菜单，入服发钟 | ✅ |

主命令 `/xedi`（`help|reload|status`）。
契约冻结：**23 条命令 / 28 个权限**，SQLite schema v1（10 张表），6 个订阅事件。

> `/tp` 与 BDS 内置命令同名，插件**不声明**该命令，管理员传送使用原版 `/tp`。

## 构建

Windows 下 Endstone 强制要求 **clang-cl + lld-link + Ninja + CMake ≥ 3.29**，只允许 Release（`_ITERATOR_DEBUG_LEVEL=0`），`cl.exe` 会直接 configure 失败。

```powershell
# 1. 注入便携工具链（D:\C++\vs，不改系统 PATH）
. .\scripts\env.ps1

# 2. 依赖走本地源码目录，避免 git 拉取失败
#    D:\C++\deps\endstone-0.11.13 / expected-lite / sqlite

# 3. 构建
.\build.ps1
```

产物：`build/Release/endstone_xxhh_edi.dll`（导出 `init_endstone_plugin`）。

## 部署

```powershell
.\deploy.ps1            # 构建 → scp 暂存 → 校验 → 停机换入 → 启动 → 轮询日志
.\deploy.ps1 -DryRun    # 只打印步骤
```

目标目录：`<BDS>/plugins/`（插件数据在 `plugins/xxhh_edi/`：`config.toml`、`xxhh_edi.db`、`lang/`）。

**Endstone 必须在交互式 Windows 会话中运行**（DLL 注入绑定会话语义，SSH/Session 0 启动会 `0xC0000005`）。服务器侧用计划任务在登录会话中启动。

## 目录结构

```
xxhh-edi/
├── include/edi/          冻结契约（core/modules 接口，仅标准库依赖）
├── src/
│   ├── core/             插件入口、配置、SQLite、命令/事件/表单/权限/i18n
│   └── modules/          teleport / home / suicide / economy / shop / menu
├── tests/                独立 CMake + fakes 单元测试（core/teleport/economy/menu）
├── tools/                check-contract.ps1、review-report.ps1
├── docs/                 architecture.md、toolchain.md、review.md、verification.md
└── third_party/          sqlite3 amalgamation
```

## 已知问题

质量门第 3 轮复审仍有 **1 条 P1 未解**：

- 商店的 SQLite 事务与背包变更是两阶段。若进程在「扣款 → 发货」或「到账 → 扣物」之间退出，可能钱货不一致。普通异常路径已有补偿（全额/比例退款、反向冲正），但**断电/崩溃一致性**还需要持久化 pending trade + 启动对账。

其余 P2（每移动构建事件、每消息查 locale、主线程备份等）见 `docs/review.md`。

## 许可

MIT，版权 **XXHH**。构建前置的 Endstone 头文件与 sqlite3 遵循各自许可（Apache-2.0 / Public Domain）。