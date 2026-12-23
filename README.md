# csgo-legacy-povcard (myafx_povcard)

CS:GO Legacy（32 位 Legacy 1.38.x / `csgo_legacy`）下，用 **HLAE + `mirv_pov x`** 看 GOTV demo 时，让被击杀后的 **击杀者名片（freeze panel）** 正常弹出、从上方滑入的原生体验恢复工具。

> 单文件 C++、无外部依赖、x86 DLL，客户端侧注入。**DLL 自身不修改任何游戏文件**（不碰 VPK / `code.pbin` / loose 资源）；但**完整外观**需要配套的 `code.pbin` HUD 资源补丁，见 [docs/RESOURCE-PATCH.md](docs/RESOURCE-PATCH.md)。只装 DLL 也能出卡片，只是模糊背景、全屏压暗、400px 卡片宽度这些样式不会出现。

## 下载

不想自己编译：到 [Releases](https://github.com/tonysinke/CSGOmirv_pov-feedback-card/releases) 下最新一版 zip（`csgo-legacy-povcard-v3.20.zip`，约 140 KB），解压即得仓库完整内容——源码、已编译的 `myafx_povcard.dll`、ini 配置、文档、`code.pbin` 资源补丁、构建与校验脚本。仓库本体只放源码与文档，二进制包走 Release，不塞进仓库树。

自己编译：见 [从源码构建](#从源码构建)，需要 VS2022 x86 工具链，`scripts\build.bat` 一键出 DLL。

## 状态

| 项 | 值 |
|---|---|
| 当前版本 | v3.20（文档定稿：pbin 发布基线、个人资源移植、HLAE DLL 不用改；DLL 二进制与 v3.18 相同，未重新编译） |
| 实测平台 | Windows 10 19045 + CS:GO Legacy 32 位客户端（`csgo_legacy`）+ HLAE + `mirv_pov` |
| 实测结果 | GOTV demo 中 32 次 POV 死亡 episode 均正常触发，`show_freezepanel -> SHOWN (forced=0)`，滑入 alpha 0→1、y -123→790，`holdMs` 结束时观察者字段正确还原 |
| 构建产物 | `myafx_povcard.dll`（x86，`/MT` 静态 CRT，142 KB） |
| 二进制指纹 | 仓库内发布构建 `MD5 DEAAEF32B706723688F57BAFB6342DBD`（由本仓库源码 + `scripts\build.bat` 编译）<br>上面那 32 次 episode 的实测跑在 `MD5 A287952023ABB030BE8C43DD8267045A` 上——该构建与发布构建的差异只有：启动日志里的版本字符串、`slideMs` 代码默认值（ini 存在时不生效）、`strncpy` 终止符补齐；**判定路径与绘制逻辑逐行相同**。 |
| 支持范围 | **仅 CS:GO Legacy 32 位**；不支持 CS2（CS2 原生就有中央死亡面板，无需本工具） |

## 环境基线

本工具是**对着一个固定靶子**做的，靶子只有两个，都在下表：

| 组成部分 | 基线 | 说明 |
|---|---|---|
| 运行平台 | **HLAE 2.193.2.0** | 本项目就是在 2.193.2.0 上开发与实测的；`mirv_pov` / `mirv_loadlibrary` 用的是这一版的命令形式 |
| 游戏客户端 | **CS:GO Legacy 最后版本**：`PatchVersion 1.38.8.1`、`ClientVersion/ServerVersion 1575`、`SourceRevision 8413246`、`VersionDate Oct 12 2023`（见 `csgo\steam.inf`） | 硬编码 RVA 与 `code.pbin` 资源补丁的原始 diff 都基于这一版 |
| 游戏资源 | 同上，Legacy 末版 | 「游戏资源目前全网统一都是 Legacy 最后版本」——正常途径拿到的就是这一份，所以 `docs/RESOURCE-PATCH.md` 的原始文件可以直接对着用 |
| HLAE 自身的 DLL | **官方原版，不需要改** | 本项目**不修改、不替换** HLAE 的任何 DLL（`HLAE.exe` / `AfxHookSource.dll`）；只把 `myafx_povcard.dll` 注入 `csgo.exe`。见下方「关于 HLAE 的 DLL」 |
| `client.dll` | Legacy 末版 PE32 / ImageBase `0x10000000` | 被别的 mod 做过内容级修改（bob / viewmodel 等）不影响，RVA 不变 |

结论：**只要你的 Legacy 是末版，就不需要动任何偏移，装 DLL + 打资源补丁即可。**
只有当你通过非正常途径拿到了**更早的 Legacy 构建**（`steam.inf` 不是 1.38.8.1 / 1575），才需要重新定位 RVA、并重做资源 diff——流程见 `docs/VERIFIED-BUILDS.md`。

## 它做什么

GOTV demo 里 `mirv_pov x` 切到某玩家主视角后，该玩家被击杀时原生流程通常是坏的：

- 视角立刻被 HLTV 切走，看不到死亡镜头；
- 全屏渐红 / 死亡后处理不出现；
- 击杀名片没有滑入，或根本不弹。

本 DLL 在客户端侧恢复原生流程：

1. **主视角挟持**：死亡后在 `holdMs`（默认 3000ms）内阻止观战视角切到队友，镜头停在死者死亡镜头；
2. **原生 FREEZECAM**：把 `m_bCanShowFreezeFrameNow` 置位，并兜底强制 `OBS_MODE_FREEZECAM`，触发原生 `show_freezepanel`，名片按原生 `m_flFreezeFrameStartTime` 从上方滑入；
3. **全屏渐变 / 后处理**：观察者模式保持 `OBS_MODE_DEATHCAM`，让 `cc_death` 渐红和 `POST_EFFECT_DEATH_CAM` 生效；
4. **观战面板防闪现**：挟持期间抑制 `spec_target_updated` / `spec_mode_updated` 事件造成的面板闪现；
5. **可配滑入时间**：`slideMs` 控制名片滑入时长。

## 偏移与校验（末版不用折腾）

本工具通过**硬编码 RVA** patch `client.dll`，这些 RVA 是照着 Legacy 末版（`1.38.8.1` / `1575`）反汇编出来的。

**末版全网统一，所以正常情况这些数字对谁都成立**——你不需要改偏移。`tools\verify_client.py` 只是给你 3 秒钟确认"我这份 `client.dll` 的函数布局没被换过"，装之前跑一下心里有底就行。

源码里实际用到的 RVA：

| 符号 | RVA | 用途 |
|---|---|---|
| `RVA_G_HLTV` | `0x5334828` | `g_bEngineIsHLTV`（byte） |
| `RVA_S_PLOCAL` | `0x52bf6d8` | `C_BasePlayer::s_pLocalPlayer[0]` |
| `RVA_GPGLOBALS` | `0xdaf8e0` | `gpGlobals*` |
| `RVA_G_RENDER` | `0x5334834` | `IVRenderView* render` |
| `RVA_FSN_PATCH` | `0x262b33` | `CHLClient::FrameStageNotify` 里的 `mov [g_bEngineIsHLTV], al` |
| `RVA_GETOBVMODE` | `0x209cb0` | `C_BasePlayer::GetObserverMode` |
| `RVA_GETOBTARGET` | `0x2099a0` | `C_BasePlayer::GetObserverTarget` |

核对方式（仓库自带校验脚本，只用 Python 3 标准库）：

```bat
python tools\verify_client.py "D:\steam\steamapps\common\csgo legacy\csgo\bin\client.dll"
```

末版 `client.dll` 一定输出 `RESULT : OK`。真出现 `UNSUPPORTED`，说明这份 `client.dll` 不是末版、或者被换成了别的构建——那就按 `docs/VERIFIED-BUILDS.md` 重新定位，别硬注入。

两个容易误解的点：

- 偏移是按 **RVA** 校对的（ImageBase = `0x10000000`），所以 `client.dll` 被别的 mod 做过**内容级**修改（改 bob / viewmodel 常量这类）**不影响可用性**——脚本认的是特征字节，不是文件 MD5。
- 参考基线 `client.dll` 的 MD5 见 `docs/VERIFIED-BUILDS.md`；那个 MD5 只是"从哪份文件上反汇编的"的记号，不是准入门槛。

## 安装

### 第 0 步：配套资源补丁（决定卡片外观）

卡片的模糊背景、全屏压暗、400px 宽度在 `code.pbin` 里，DLL 管不到。装之前先看一眼状态：

```bat
python tools\apply_pbin_patch.py --check
```

- 这个脚本**只替换 `hudfreezepanel.xml` / `hudfreezepanel.css` 两个条目**，你自己 `code.pbin` 里原有的其它改动（别处的 HUD 手改、`buymenu.*` 之类）逐字节保留，不会被冲掉——不用为了打这个补丁专门准备一份干净的 `code.pbin`；
- `RESULT : ORIGINAL` → 还没打，执行 `python tools\apply_pbin_patch.py --apply`（会自动备份 `code.pbin.bak.<时间戳>`）；
- `RESULT : PATCHED` → 已装好，跳过；
- `REFUSED` / `MIXED` → 你自己改过这两个 HUD 条目，按 [docs/RESOURCE-PATCH.md](docs/RESOURCE-PATCH.md) 的"手工合并"处理。

细节、diff、回滚方式、以及为什么不用 loose 覆盖（本次未实测）都在 [docs/RESOURCE-PATCH.md](docs/RESOURCE-PATCH.md)。

### 第 1 步：DLL + ini

把 `myafx_povcard.dll` 和 `myafx_povcard.ini` 放进**同一个目录**（建议 `steamapps/common/csgo legacy/`，与 `csgo.exe` 同级）。

### 第 2 步：注入

用你平时的方式把 DLL **注入到 `csgo.exe` 进程**（x86）。HLAE **不会**自动注入同目录里的任意 DLL，需要显式加载，例如：

- HLAE 控制台执行 `mirv_loadlibrary "D:\steam\steamapps\common\csgo legacy\myafx_povcard.dll"`；
- 或使用注入器 / 启动器把你的 DLL 加入注入列表。

### 关于 HLAE 的 DLL（不用改）

**结论：HLAE 自带的 DLL 一个都不要动。** `HLAE.exe`、`AfxHookSource.dll` 保持官方 2.193.2.0 原版；本项目只做两件事——注入自己的 `myafx_povcard.dll`、改 `code.pbin` 里两个 HUD 条目。

原因：

- `myafx_povcard.dll` 只用 `CreateInterface` / `GetModuleHandleA("client.dll")` 这类标准 Source 接口，源码里没有任何 `mirv_*` API、`AfxHook*` 调用，不依赖 HLAE 内部结构；
- 改 HLAE 的 DLL 会让 HLAE 失去官方签名与版本校验，出问题时没法判断是自己的问题还是 HLAE 的问题；
- 卡片的触发（死亡镜头挟持、freezecam 置位）全在自己的 DLL 里，外观全在 `code.pbin`，HLAE 侧没有需要打补丁的东西。

如果你的启动方式**不是**用 `HLAE.exe` 启动（例如第三方 loader 或注入器直接拉起 `csgo.exe`），HLAE 的 `mirv_*` 命令就不会注册，控制台报 `Unknown command "mirv_loadlibrary"`——这是**命令没有来源**，不是 DLL 坏了，也不需要改 HLAE 的 DLL。此时把 `myafx_povcard.dll` 放进注入器 / 注入目录即可（本项目作者本机的实测就是这么跑的，日志首行 `dll=` 显示的是该 DLL 的实际绝对路径）。

另一种常见情况：机器上装过多份 HLAE、或多份 `AfxHookSource.dll`（HLAE 目录一份，注入器/loader 的 inject 目录里又塞过一份旧的）。这时可能出现 `mirv_*` 命令时有时无、行为对不上版本。处理办法不是改 DLL，而是**先确认实际注入的是哪一份**——比该文件的字节数与 MD5，统一成 `HLAE.exe` 同目录那份官方 `AfxHookSource.dll` 即可。


### 第 3 步：跑起来看

用 HLAE 2.193.2.0 启动游戏并打开 demo，控制台执行 `mirv_pov <玩家索引>` 切到目标主视角。

> `ini` 里 `pov=0`（默认 auto）时跟随 `engine->GetLocalPlayer()`，也就是你当前观战/接管的那名玩家；不敲 `mirv_pov` 也能工作，`mirv_pov` 只是「跟着 HLAE 指定的 POV 走」的最省事方式。

目标被击杀后应看到：死亡镜头停留 3 秒 → 原生渐红/死亡后处理 → 击杀名片从上方按 `slideMs` 滑入，背后是模糊的场景、整屏被压暗。

⚠️ **ini 与日志都按"DLL 自身所在目录"定位**（`GetModuleFileNameA` 推导），不是按 `csgo.exe` 目录。DLL 放在哪，`myafx_povcard.ini` 就必须放在哪，日志 `myafx_povcard.log` 也产生在那里。旧版本残留的多份同名 DLL 最容易造成"改了 ini 不生效"。

本仓库不含任何注入器、模拟器或游戏文件，注入方式自行准备；`resources/` 里只有 HUD 资源补丁，不含 VPK。

## 运行自检（怎么确认真的生效了）

DLL 同目录的 `myafx_povcard.log` 里，一次正常的死亡应该依次看到：

```text
==== myafx_povcard v3.18 loaded: pid=.... dll=...myafx_povcard.dll ====
[ini] pov=0 hijack=1 holdMs=3000 slideMs=350 fallbackShowMs=60 ...
[init] AddListener player_death=1 (+round_start,+player_spawn), show_freezepanel=1 hide_freezepanel=1, localPlayer=5
[death] #3 victim_uid=134 victimEnt=5 local=5 attacker_uid=122 killerEnt=2 wpn='usp_silencer' hijackCfg=1 patchOk=1
[event] show_freezepanel -> SHOWN (forced=0 mode=2 ...)
[ep arm] hijack ON: mode=2 canShow=0 wasFreeze=0
[hold] field lock ON: mode=1(DEATHCAM) hObs=-1 wasFreeze=0
[event] hide_freezepanel during episode
[ep end] restored snapshot observer fields ... held=3000ms forced=0 rawValid=1
```

排查要点：

- `patchOk=1`：`FrameStageNotify` 的 patch 站点校验通过（`0` 说明版本不匹配，见上一节）。
- `SHOWN (forced=0)`：走的是**原生** freezecam 流程（`forced=1` 表示用了兜底强制）。
- `[spec] suppressed 'spec_target_updated'`：观战面板抑制生效。
- 只有 `[init] waiting for in-game POV` 且没有 `[death]`：说明还没进 POV（demo 没读到 / `mirv_pov` 没执行）。

## 配置 `myafx_povcard.ini`

| 键 | 默认 | 说明 |
|---|---|---|
| `pov` | `0` | `0` = 自动跟随引擎本地玩家（随 `mirv_pov x`）；`>0` = 强制指定实体索引 |
| `hijack` | `1` | `1` = 启用主视角/相机劫持（完整效果）；`0` = 旧版纯定时 show/hide |
| `fallbackShowMs` | `60` | 死亡后多少 ms（游戏时间）兜底强制触发 FREEZECAM；实战服务器要等 `spec_freeze_deathanim_time`（默认 0.8s），设小可避免"等一会才突然滑入" |
| `holdMs` | `3000` | 死亡后保持死亡镜头不切视角的时长（ms） |
| `watchdogMs` | `15000` | 实时看门狗：episode 卡住超过该值强制释放 hijack 并恢复 HLTV |
| `dwellMs` | `5000` | 仅 `hijack = 0` 时有效：名片显示停留时长 |
| `showDelayMs` | `0` | 仅 `hijack = 0` 时有效：额外延迟 |
| `hideOnRoundStart` | `1` | 回合开始 / 本地重生时隐藏名片 |
| `slideMs` | `350` | 名片滑入动画时长（ms） |

ini 缺失或读取失败时使用代码内默认值（并照常写日志），不会报错中断。

## 从源码构建

需要 Visual Studio（MSVC x86 工具链，32 位）：

```bat
scripts\build.bat
```

脚本用 `vswhere` 定位 VS，调用 `vcvars32.bat`，执行：

```bat
cl /nologo /O2 /MT /LD /EHsc /W3 src\myafx_povcard.cpp /Fe:myafx_povcard.dll /link /SUBSYSTEM:WINDOWS kernel32.lib user32.lib
```

产物直接输出到**项目根目录** `myafx_povcard.dll`（不是 `build\`），编译后清理 `*.obj`。

## 目录结构

```
.
├─ myafx_povcard.dll         # 预编译构建（可直接使用）
├─ config/myafx_povcard.ini  # 默认配置
├─ src/myafx_povcard.cpp     # 全部源码（单文件，无外部依赖）
├─ scripts/build.bat         # MSVC x86 构建脚本
├─ resources/freezepanel/    # code.pbin 资源补丁：orig/、patched/、hudfreezepanel.patch
├─ tools/verify_client.py    # client.dll 版本/特征校验脚本
├─ tools/apply_pbin_patch.py # code.pbin 补丁安装/回滚/状态检查
├─ docs/RESOURCE-PATCH.md    # 资源侧配套：改了什么、怎么装、怎么回滚
├─ docs/VERIFIED-BUILDS.md   # 已验证环境、RVA 表与重新定位流程
├─ CHANGELOG.md              # 版本变更记录
├─ CONTRIBUTING.md           # 贡献指南
├─ LICENSE                   # MIT
└─ README.md
```

## 原理简述

见 `src/myafx_povcard.cpp` 顶部注释，包含：

- 对 `CHLClient::FrameStageNotify` 中写 `g_bEngineIsHLTV` 的 5 字节做 detour，劫持期间强制为非 HLTV，从而走本地观察者分支；
- 包装 `IVRenderView::GetViewEntity` 返回 POV 玩家实体；
- 直接改写 `C_BasePlayer` 观察者字段（`m_iObserverMode` / `m_hObserverTarget` / `m_bWasFreezeFraming`）维持 DEATHCAM；
- 在 `player_death` 时置位 `m_bCanShowFreezeFrameNow`，并兜底初始化 `m_vecFreezeFrameStart` / `m_flFreezeFrameStartTime` 后触发 `show_freezepanel`；
- 在 `FrameStageNotify` 里线性驱动 `PositionPanel` 的滑入插值（`slideMs`）。

所有偏移均来自对 Legacy 末版（`1.38.8.1` / `1575`）`client.dll` 的反汇编核对。末版全网统一，正常不需要动；只有拿到更早的构建才按 `docs/VERIFIED-BUILDS.md` 重新定位。

## 已知限制 / 不支持场景

- **仅 32 位 CS:GO Legacy**；CS2、Source SDK 2013、其他 Source 游戏都不适用。
- **仅 GOTV demo 回放**。设计目标是 HLAE `mirv_pov` 场景；线上对战请在 `-insecure` 环境下自行判断风险（见免责声明）。
- **不支持运行中卸载**：DLL 注入后常驻，`FreeLibrary` / HLAE 卸载本 DLL 会导致崩溃——正常关闭游戏进程即可。
- **不支持多开同一进程叠加**：同一进程重复注入会出现双份 hook。
- `hijack=1` 时死亡瞬间会短暂占用相机（`holdMs`），多人观看同一个 demo 的场合请自行协调。
- 观察者字段的写回依赖 GOTV 快照值；极端情况下（快照缺失该玩家）由 `watchdogMs` 兜底释放，日志会写 `[watchdog-thread] episode stuck`。
- 名片**视觉**（模糊、压暗、400px 宽度、隐藏伤害行）由 `code.pbin` 侧 HUD 资源决定，本工具只负责让原生流程跑起来；要一样的观感须打 `docs/RESOURCE-PATCH.md` 的补丁。
- 资源补丁会修改 `code.pbin`（不是 VPK，但仍是游戏文件），脚本自动备份；不打补丁不影响功能，只影响观感。
- **不要**用 Steam「验证文件完整性」来还原 HUD——它会连带重下/覆盖整个 `csgo legacy` 目录，把 loose 文件和 VPK 改动一起冲掉。

## 故障排查

| 现象 | 检查 |
|---|---|
| 注入后游戏闪退 | 先跑 `tools\verify_client.py`；`RESULT: UNSUPPORTED` 说明 `client.dll` 版本不对，立即停止使用 |
| 完全没有 log 文件 | DLL 根本没被注入（HLAE 不会自动加载同目录 DLL，需 `mirv_loadlibrary` 或注入器），或你没有查看 DLL 所在目录 |
| log 有 `[init]` 但从不出现 `[death]` | 没进 POV：demo 未加载完成，或 `mirv_pov` 索引写错 |
| 有 `[death]` 但 `patchOk=0` | `FrameStageNotify` patch 站点不匹配，`hijack` 不会生效 |
| 名片弹出但没有滑入 | 原生 `m_flFreezeFrameStartTime` 未初始化，看是否 `forced=1`；试 `fallbackShowMs=0` |
| 卡片出来了，但没有模糊背景 / 没有整屏压暗 / 宽度还是 510px | 没打 `code.pbin` 资源补丁：跑 `python tools\apply_pbin_patch.py --check`，`ORIGINAL` 就 `--apply` |
| 打完资源补丁观感仍不对 | 你的 `code.pbin` 里有第三方 HUD 改动，脚本会拒绝覆盖；按 `docs/RESOURCE-PATCH.md` 手工合并 |
| 死亡镜头停留太短/太长 | 调 `holdMs` |
| 观战面板仍闪现 | 确认 `hijack=1`；日志应有 `[spec] suppressed` |
| 改了 ini 却不生效 | 存在多份同名 DLL，游戏加载的不是你改的那份；用日志首行 `dll=` 路径核对 |
| 杀软/Defender 报毒或直接删 DLL | 注入型 DLL 的常见误报，自行加白名单；仓库内的发布构建 MD5 见上表，可自行用源码复现 |
| 视频录制软件（OBS 等）下名片不出 | 与本工具无关；先确认窗口模式下正常，再排查捕获方式 |

## FAQ

**Q：和 `mirv_deathmsg` 有什么区别？**
`mirv_deathmsg` 只是把右上角死亡提示 highlight 到本地玩家，不提供 CS:GO 原生中央击杀者名片（freeze panel）。本工具走的是原生 freezecam 链路。

**Q：改 `huddeathnotice.xml` 能让名片弹出来吗？**
不能。`huddeathnotice` 是底部滚动死亡播报，`hudspecplayer` 是观战对象信息面板，都不是击杀者名片。Legacy 里没有独立的 "killcard" 资源（按 CS2 的 `DeathPanel` 名字去搜会误判）。名片的弹出由引擎原生 HUD 驱动，缺的是**触发条件**，所以只改资源不解决"不弹"的问题。

**Q：那为什么还要配 `code.pbin` 补丁？**
两件事分工不同：**触发**靠 DLL（`hudfreezepanel.xml` 里没有开关能让 POV 下卡片弹出来），**外观**靠 HUD 资源（模糊层、压暗层、卡片宽度都在 css/xml 里）。源码里没有引用 `FreezePanelBlur` / `FreezePanelDeathRed` / `FreezePanelMain` 这些节点，所以两者互不依赖：不打补丁照样出卡片，只是长得像原生 510px 黑条样式。补丁内容见 `docs/RESOURCE-PATCH.md`。

**Q：可以拿去线上服 / 官匹用吗？**
不要。这是客户端注入 + 内存改写，任何线上环境都存在封禁风险，见免责声明。

**Q：能支持 CS2 吗？**
hlae同版本有开源项支持，所以做到了同一个版本上

## 免责声明

仅供本地 demo 回放、录像与学习研究使用。请勿用于绕过 VAC / 篡改线上对战；因版本不匹配或修改偏移导致的崩溃/封禁风险由使用者自行承担。本项目不包含任何 Valve 游戏文件或游戏资产。

## License

MIT，见 [LICENSE](LICENSE)。
