# 已验证构建与偏移核对

本文件记录 `myafx_povcard.dll` 里所有硬编码偏移的**依据**，以及版本不匹配时如何重新定位。

## 已验证环境

| 项 | 值 |
|---|---|
| 操作系统 | Windows 10 19045（x64 宿主，游戏进程 32 位） |
| 运行平台 | **HLAE 2.193.2.0**（本项目在此版本上开发与实测） |
| 游戏 | CS:GO Legacy（Steam AppID 4465480 对应的 `csgo_legacy` 客户端） |
| 游戏版本 | **Legacy 最后版本**：`PatchVersion 1.38.8.1`、`ClientVersion/ServerVersion 1575`、`SourceRevision 8413246`、`VersionDate Oct 12 2023`（`csgo\steam.inf`） |
| 游戏资源 | 同上末版；`code.pbin` 内 freezepanel 条目原件 MD5 见 `RESOURCE-PATCH.md` |
| 客户端位数 | 32 位（`client.dll` 为 PE32，ImageBase `0x10000000`） |
| 注入方式 | HLAE 启动 + 同目录 DLL 注入 |
| 使用场景 | GOTV demo 回放，`mirv_pov <index>` 切换 POV |
| 实测版本 | `myafx_povcard.dll` v3.18（v3.19 只改文档与新增资源补丁工具，二进制未变） |

> **末版全网统一**：正常途径拿到的 Legacy 都是上面这一份，所以本文所有 RVA / 字段偏移对大家都成立，不存在"挑版本"的问题。

## client.dll 与 MD5 的关系

源码头部注释记录的校对基线是：

```
client.dll MD5 = F6A4CEFC3587F4DCA63B29394A4ED7A1
```

实测机器上通过的是：

```
client.dll MD5 = D7A36E663B239CBF3BB56264C81D9437   （size 16377192）
```

两者 MD5 不同、特征字节与 RVA 相同——原因是那台机器的 `client.dll` 另做过**内容级**本地修改（bob / viewmodel 等常量），指令与数据布局没变。

所以：

- 能不能用只看**特征字节**（`tools/verify_client.py`），不看 MD5；
- MD5 只是"这份偏移是在哪份文件上反汇编出来的"的记号；
- 真正要重新定位的**唯一情况**：你手上不是末版（`steam.inf` 不是 1.38.8.1 / 1575），而是通过非正常途径拿到的更早构建——那时 RVA 会漂移，注入即崩，必须先重定位。

## 硬编码偏移表

下表适用于 **Legacy 末版**（`1.38.8.1` / `1575`，`SourceRevision 8413246`）——也就是全网统一的那一份，一般拿到就能用。

`P` = `C_BasePlayer` 主对象（`s_pLocalPlayer[0]`）。所有 RVA 都是 ImageBase-independent。

### 数据 / 全局

| 符号 | RVA | 说明 |
|---|---|---|
| `RVA_G_HLTV` | `0x5334828` | `g_bEngineIsHLTV`（单字节；位于 `.data` 未初始化尾部，只在运行时存在） |
| `RVA_S_PLOCAL` | `0x52bf6d8` | `C_BasePlayer::s_pLocalPlayer[0]` |
| `RVA_GPGLOBALS` | `0xdaf8e0` | `gpGlobals*` |
| `RVA_G_RENDER` | `0x5334834` | `IVRenderView* render` |
| `RVA_DELAYCALL` | `0x520ddc` | `PositionPanel` 内 `call 0x4b8ef0`（取 HltvReplayDelay） |
| `RVA_DELAYFN` | `0x4b8ef0` | 上面的被调用函数 |
| `RVA_REPLAYSYS` | `0x5264d60` | 被 `0x4b8ef0` 读取的全局对象（HltvReplaySystem-like） |

### 代码

| 符号 | RVA | 校验特征 |
|---|---|---|
| `RVA_FSN_PATCH` | `0x262b33` | `A2 <ImageBase+0x5334828>`（`mov [g_bEngineIsHLTV], al`），前后字节须为 `0xFF` / `0xD0` |
| `RVA_GETOBVMODE` | `0x209cb0` | `80 B9 34 36 00 00 00`（`cmp byte [ecx+0x3634], 0`），vtable 槽位 `0x498` |
| `RVA_GETOBTARGET` | `0x2099a0` | `80 B9 34 36 00 00 00`（同上），vtable 槽位 `0x49c` |
| `RVA_GET_INTERP` | `0x3ec0e0` | `GetFreezeFrameInterpolant`（滑入插值 0→1） |
| `RVA_POSPANEL` | `0x520ce0` | `CCSGO_HudFreezePanel::PositionPanel` |

### `C_BasePlayer` 字段偏移

> 注意：`C_BasePlayer::PostDataUpdate` 里 `edi == P + 8`，其 `[edi + X]` 实际落在 `P + X + 8`。v2 曾少减 8 导致 `m_bCanShowFreezeFrameNow` 写到了错误地址，v3 已修正。

| 常量 | 偏移（P 起） | 字段 |
|---|---|---|
| `P_OFF_ENTINDEX` | `+0x64` | 实体索引 |
| `P_OFF_CANSHOW` | `+0x3320` | `m_bCanShowFreezeFrameNow`（`PostDataUpdate` 里是 `[edi+0x3318]`） |
| `P_OFF_OBSMODE` | `+0x3388` | `m_iObserverMode`（getter 里直接 `[P+0x3388]`） |
| `P_OFF_OBSTARGET` | `+0x339c` | `m_hObserverTarget`（getter 里直接 `[P+0x339c]`） |
| `P_OFF_FREEZE_VEC` | `+0x33b4` | `m_vecFreezeFrameStart`（`[edi+0x33ac]`） |
| `P_OFF_FREEZE_TIME` | `+0x33c0` | `m_flFreezeFrameStartTime`（`[edi+0x33b8]`） |
| `P_OFF_FREEZE_DIST` | `+0x33c4` | `m_flFreezeFrameDistance`（`[edi+0x33bc]`） |
| `P_OFF_WASFREEZE` | `+0x33c8` | `m_bWasFreezeFraming`（`[edi+0x33c0]`） |
| `P_OFF_DEATHTIME` | `+0x33d4` | `m_flDeathTime` |
| `P_OFF_ABORTED` | `+0x35e1` | `m_bAbortedFreezeFrame`（`[edi+0x35d9]`） |
| `P_OFF_SENT` | `+0x35e2` | `m_bSentFreezeFrame`（`[edi+0x35da]` word clear） |
| `P_OFF_STARTED` | `+0x35e3` | `m_bStartedFreezeFrame`（`[edi+0x35db]` word clear） |
| `P_OFF_ZOFFSET` | `+0x35e4` | `m_flFreezeZOffset`（`[edi+0x35dc]`） |
| `P_OFF_ISLOCAL` | `+0x3634` | `m_bIsLocalPlayer`（两个 getter 的 `cmp byte [ecx+0x3634]`） |

## 重新定位流程（只有非末版才需要）

**先确认你确实需要这一步**：打开 `csgo\steam.inf`，如果 `PatchVersion=1.38.8.1`、`ClientVersion=1575`，那就是末版，上面的偏移表直接可用，**不要**往下走。

只有当 `steam.inf` 不是末版（即用特殊手段拿到的更早构建）时，才按下列流程重做：

1. **确认目标文件**：`csgo\bin\client.dll`，PE32，ImageBase `0x10000000`。
2. **定位 `g_bEngineIsHLTV` 写入点**：在 `CHLClient::FrameStageNotify` 内搜 `A2 ?? ?? ?? ??`（`mov [imm32], al`），确认 `imm32` 落在 `.data` 且被多个函数引用；记下该指令 RVA，并核对前后字节是 `FF` / `D0`。
3. **定位 `g_bEngineIsHLTV` 数据地址**：即上一步 `imm32 - ImageBase`。
4. **定位 `s_pLocalPlayer`**：从 `C_BasePlayer::GetLocalPlayer` 或任意 `m_bIsLocalPlayer` 判定点回溯静态指针。
5. **定位观察者 getter**：搜 `80 B9 34 36 00 00 00`（`cmp byte [ecx+0x3634], 0`），命中两处即为 `GetObserverMode` / `GetObserverTarget`；用 vtable 槽位（`0x498` / `0x49c`）交叉确认。
6. **定位 freezecam 字段**：在 `C_BasePlayer::PostDataUpdate` 中找访问 `m_bCanShowFreezeFrameNow` / `m_flFreezeFrameStartTime` 的位置，套用 `edi == P + 8` 的换算。
7. **更新源码常量**：改 `src/myafx_povcard.cpp` 顶部 `RVA_*` 与 `P_OFF_*` 定义。
8. **验证**：
   - `python tools\verify_client.py <client.dll>` 通过；
   - 重新 `scripts\build.bat`；
   - 日志确认 `patchOk=1`、`SHOWN (forced=0)`。

## 提交新版本适配时请附上

- 目标 `client.dll` 的 MD5、大小、ImageBase；
- `tools/verify_client.py` 的完整输出；
- 一段包含 `[death]` / `[event]` / `[ep end]` 的日志；
- 改了哪些常量、依据是哪条指令/哪个函数。
