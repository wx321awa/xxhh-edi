# xxhh_edi 构建工具链（Windows x64 / D:\C++）

> 用途：为 Endstone 0.11.13 / BDS 1.26.52.3 编译插件 `xxhh_edi`（最终 `endstone_xxhh_edi.dll`）。
> 本机为 Windows 11 家庭版（build 10.0.26300），当前登录令牌无管理员权限，因此工具链全部解包到 `D:\C++`，**不修改系统 PATH**，只在会话内注入环境。

## 1. 组成与版本

| 组件 | 版本 | 位置 |
|------|------|------|
| MSVC Build Tools（toolset） | 14.44.35207（cl 19.44.35230） | `D:\C++\vs\VC\Tools\MSVC\14.44.35207` |
| Windows SDK | 10.0.26100.0 | `D:\C++\vs\Windows Kits\10` |
| CMake | 3.31.6-msvc6 | `D:\C++\vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe` |
| Ninja | 1.12.1 | `D:\C++\vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\Ninja\ninja.exe` |
| LLVM（clang-cl / lld-link / lld） | 19.1.5（target x86_64-pc-windows-msvc） | `D:\C++\vs\VC\Tools\Llvm\x64\bin` |

## 2. 安装方式（可复现）

### 2.1 VS Build Tools layout
```powershell
D:\C++\downloads\vs_BuildTools.exe --layout D:\C++\vs-layout --lang en-us ^
  --add Microsoft.VisualStudio.Workload.VCTools ^
  --add Microsoft.VisualStudio.Component.VC.CMake.Project ^
  --add Microsoft.VisualStudio.Component.Windows11SDK.26100 ^
  --quiet --wait --norestart
```
- VSIX 包（VC toolset / CRT / CMake）用 `tar -xf payload.vsix` + `robocopy ... D:\C++\vs /E` 解包。
- SDK 的 MSI 包用 `msiexec /a <msi> /qn TARGETDIR=D:\C++\vs` 解包（无管理员权限可用）。
- 早期缺失 `clui.dll`，已从 `Microsoft.VC.14.44…Tools.HostX64.TargetX64.Res.base` 包补回 `...\bin\Hostx64\x64\1033\clui.dll`。

### 2.2 LLVM clang-cl / lld
- 来源：Microsoft CDN（Catalog 里 `Microsoft.VisualStudio.VC.Llvm.Clang` payload，2,224,434,987 字节）；
- 用分片并发下载（4 连接 `curl --range`，支持断点续传）→ `copy /b` 合并 → SHA256 校验
  `3f4c2578467784756f3706848d8ebec3f0b1f6705c062b2be769f4138534115f` 与 Catalog 一致 → `tar -xf` 解包 → robocopy 合并到 `D:\C++\vs`；
- 解包后 `D:\C++\vs\VC\Tools\Llvm\x64\bin` 包含 `clang-cl.exe`（87,168,080 字节）、`clang.exe`、`lld-link.exe`、`lld.exe`，实测：
  - `clang-cl --version` → `clang version 19.1.5` / `Target: x86_64-pc-windows-msvc`
  - `lld-link --version` → `LLD 19.1.5`

## 3. 使用方式（不落系统 PATH）

```powershell
# 会话内注入（交互式；脚本未签名，需先放开本进程执行策略）
Set-ExecutionPolicy -Scope Process Bypass -Force
. .\xxhh-edi\scripts\env.ps1
clang-cl --version
cmake --version
ninja --version

# 一条命令自检 + 编译 hello.dll（CI 方式）
pwsh -File xxhh-edi\scripts\build-env.ps1 -CheckOnly
```
- `env.ps1` 会设置 `PATH`/`INCLUDE`/`LIB`/`CMAKE_*`/`XXHH_*`（仅当前进程），并读取 `D:\C++\msvc\toolchain.json` 清单。
- `build-env.ps1 -CheckOnly` 依次检查 cl、clang-cl、lld-link、cmake>=3.29、ninja、SDK，并用 clang-cl + lld-link 编译 Release `hello.dll`（`/std:c++20 /O2 /EHsc /MD /D_ITERATOR_DEBUG_LEVEL=0`），再做一次 CMake+Ninja 端到端构建。

## 4. Endstone 插件构建硬约束

- 生成器 **Ninja**；编译器 **clang-cl**（`CMAKE_CXX_COMPILER_ID=Clang` 且 `CMAKE_CXX_COMPILER_FRONTEND_VARIANT=MSVC`），链接器 **lld-link**；CMake **>= 3.29**。
- 仅允许 `Release` / `RelWithDebInfo`；`_ITERATOR_DEBUG_LEVEL=0`（Debug ABI 与 BDS 不兼容）。
- 依赖拉取不走 git（本地代理失败）：`curl` 下载源码 zip 解到 `D:\C++\deps\endstone-0.11.13`，配置时传
  `-DFETCHCONTENT_SOURCE_DIR_ENDSTONE=D:\C++\deps\endstone-0.11.13`
  （SQLite3 同理用 `-DFETCHCONTENT_SOURCE_DIR_SQLITE3=...`）。
- 产物：`endstone_add_plugin` 自动加 `endstone_` 前缀 → `endstone_xxhh_edi.dll`；插件名必须匹配 `^[a-z0-9_]+$`；API 版本字符串精确 `"0.11"`；插件数据目录 `plugins/xxhh_edi/`；loader 只扫描 `plugins` 顶层。

## 5. 验证记录

2026-12-07 实测（`pwsh -File xxhh-edi\scripts\build-env.ps1 -CheckOnly`，退出码 0，8/8 通过）：

| 检查项 | 结果 |
|--------|------|
| MSVC cl.exe | `19.44.35230`，`D:\C++\vs\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\cl.exe` |
| clang-cl（MSVC 前端） | `19.1.5`，target `x86_64-pc-windows-msvc` |
| lld-link | `19.1.5` |
| CMake >= 3.29 | `3.31.6` |
| Ninja | `1.12.1` |
| Windows SDK | `10.0.26100.0`，`windows.h=True`，`rc.exe=True` |
| clang-cl 编译 Release hello.dll | `D:\C++\build\toolchain-selftest\hello-clang\hello.dll`（10,752 字节，MZ=True，导出 `xxhh_hello`） |
| CMake+Ninja 端到端（Release） | `D:\C++\build\toolchain-selftest\cmake-build\hello.dll` |

清单文件：`D:\C++\msvc\toolchain.json`（由 build-env.ps1 生成，含 msvc/sdk/llvm/cmake/ninja 实际路径与版本）。

### 已知坑

- 本机 `pwsh` 是 PowerShell 5.1 的 shim：脚本必须兼容 5.1（不能 `#Requires -Version 7`、不能用 `??`/三元），且含中文的 `.ps1` 必须存成 **UTF-8 带 BOM**，否则 5.1 按 GBK 解析报 `Unexpected token`。
- 向 CMake 传 `-DCMAKE_RC_COMPILER=` 时路径要换成正斜杠（`/`），否则生成的 `CMakeRCCompiler.cmake` 里 `\C` 会被当作非法转义。
- VS CDN 对大文件的分片请求会间歇性限速/断流：下载用 4 连接 + `--speed-limit 2000 --speed-time 30` 快速失败 + 断点续传循环，不要一次开 10 连接（会长时间 0 字节）。