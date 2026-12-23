# Changelog

## v3.20 / 发布口径定稿：pbin 基线、个人资源移植、HLAE DLL 不用改（DLL 二进制未变）

- **发布 / 传包基线明确为「改 `buymenu` 之前的那份 `code.pbin`」**：末版原始 `fa6a8c66…`（4704516 B）→ 只打本补丁 `120c0180…`（4706172 B）。作者本机那份 `ac941bfe…`（4708215 B）含早前的 `buymenu.*` 改造，只代表本机，不再作为基线、也不再当作分发版本。
- `docs/RESOURCE-PATCH.md`：整包 MD5 表增加「用途」列，把三份分别是「diff 来源 / **发布基线** / 本机自用」写清；`buymenu.*` 一节改名为「本机其它小改动（不进发布包）」。
- 新增「你自己的 `code.pbin` 里已经有别的改动怎么办」：说明脚本只替换两个 freezepanel 条目、其余条目逐字节搬运，因此**可以直接 `--apply` 到自己那份带个人资源的 pbin**，不需要先准备干净包；`MIXED` / `REFUSED` 时才走手工合并。
- 新增「只想把关键内容移植到自己的 pbin（可交给 AI 做）」：给出"只让它输出新增/修改清单 → 合并进你自己文件"的四步流程与现成提示词，并写明四条关键改动（模糊 `CSGOHudBlurTarget`、压暗 `FreezePanelDeathRed`、`#FreezePanelMain` 的 `scale3d`、`.FreezePanel--FadeIn` 的 `animation-duration`），同时提醒不要让 AI 整包重建 `code.pbin`。
- **HLAE 侧口径核实并写入 README**：本项目**不需要修改、也不替换 HLAE 的任何 DLL**。`myafx_povcard.dll` 只用标准 Source 接口（`CreateInterface` / `GetModuleHandleA`），源码无 `mirv_*`、`AfxHook*` 调用；HLAE `AfxHookSource.dll` / `HLAE.exe` 保持 2.193.2.0 原版。
- 补充实测结论：走非 `HLAE.exe` 的启动方式（第三方 loader / 注入器直拉 `csgo.exe`）时 `mirv_*` 命令不注册，控制台报 `Unknown command "mirv_loadlibrary"`——这不是 DLL 损坏，也不需要改 HLAE 的 DLL，把 `myafx_povcard.dll` 放进注入器 / 注入目录即可。README 安装第 2 步新增「关于 HLAE 的 DLL（不用改）」。
- README 第 0 步补一句：资源补丁脚本只动两个条目，不会冲掉你 pbin 里原有改动；第 3 步补一句 `pov=0` 自动跟随本地玩家、不敲 `mirv_pov` 也能工作。

## v3.19 / 配套资源补丁与环境基线（DLL 二进制未变）

> 只改文档与工具，`myafx_povcard.dll` 不重新编译，仍是 `MD5 DEAAEF32B706723688F57BAFB6342DBD`。

- **纠正 v3.18 的错误口径**：原文写"不修改任何游戏文件""改 `code.pbin` 解决不了问题"。实际分工是——**触发**靠 DLL，**外观**（模糊背景、全屏压暗、400px 卡片宽度、隐藏伤害行）靠 `code.pbin` 里 `panorama/layout/hud/hudfreezepanel.xml` 与 `panorama/styles/hud/hudfreezepanel.css` 两个条目。只装 DLL 出卡片但没有这些样式。
- 新增 `resources/freezepanel/`：`orig/`（末版原件）、`patched/`（改后文件）、`hudfreezepanel.patch`（完整 diff，4551 字节）。
- 新增 `tools/apply_pbin_patch.py`：`--check` / `--apply` / `--revert`，只替换上述两个 zip 条目、保留其余条目与 `ZipInfo`，写盘前自动备份 `code.pbin.bak.<时间戳>`；条目既非 orig 也非 patched（用户自改过 HUD）时拒绝覆盖。
- **修复 `apply_pbin_patch.py` 的容器保留缺陷（发布前自查发现）**：`code.pbin` 不是裸 zip——文件头有 516 字节 `PAN\x02` 头、EOCD 之后还有 5 字节尾巴（`39 36 00 00 02`）。初版 `rebuild()` 直接重建 zip，会把这两段丢掉，产出游戏读不了的文件。现改为保留头/尾原样，只把中央目录里的每个条目偏移与 EOCD 的目录偏移平移 516 字节，并对 zip64 直接拒绝。
- 该脚本已在副本上做双向实测：从末版原始 `code.pbin`（`fa6a8c66…`，4704516 字节）`--apply` → `120c0180…`（4706172 字节），除目标两条目外 724 个条目的 local header 与数据区与原件逐字节一致；`--revert` 后两条目回到 `b819e91f…` / `a19aa9f9…`。整包 MD5 不再作为判据（本机因另有 `buymenu.*` 改动为 `ac941bfe…`）。
- 新增 `docs/RESOURCE-PATCH.md`：改动逐项说明、装法（脚本 / loose / 手工合并）、指纹表、回滚、与 `buymenu.*` 无关的说明、风险边界。
- 明确**环境基线**：HLAE **2.193.2.0**；游戏为 **Legacy 最后版本** `PatchVersion 1.38.8.1` / `ClientVersion 1575` / `SourceRevision 8413246`；游戏资源全网统一为该末版，因此偏移与资源 diff 对所有人都成立。
- 收敛偏移口径：README「适用版本 / 版本校验（重要）」（含"版本不匹配会直接崩溃"）改为「偏移与校验（末版不用折腾）」；`docs/VERIFIED-BUILDS.md` 的「重新定位流程」加前置条件——只有 `steam.inf` 不是 1.38.8.1 / 1575（即特殊手段拿到的旧版）才需要重定位；`verify_client.py` 输出补一句"末版预期即 OK"。
- README 安装章节新增「第 0 步：配套资源补丁」，故障排查新增两行（无模糊 / 无压暗 → 没打补丁；打完仍不对 → 第三方 HUD 改动），FAQ 拆为"改 `huddeathnotice` 能不能弹名片"与"为什么还要配 `code.pbin` 补丁"两问。

## v3.18 / 开源发布整理

> 不改变已实测死亡卡片行为，仅做发布必须的一致性修复与补充。

- 源码头部版本号 `v3.2` → `v3.18`，新增 `MYAFX_VERSION` 宏，启动日志改为打印该宏（此前日志硬编码 `v3.6`，与 CHANGELOG 版本号长期不一致）。
- `slideMs` 代码默认值 `1500` → `350`，与 `config/myafx_povcard.ini`、README 配置表一致（ini 存在时行为本就不受该默认值影响）。
- `strncpy` 补齐终止符：`wpnCopy`、`g_szIniPath`、`g_szLogPath` 在超长路径下可能出现未终止字符串。
- 新增 `tools/verify_client.py`：加载前校验 `client.dll` 的 FSN patch 站点、`GetObserverMode` 特征字节，输出 MD5 / ImageBase / SizeOfImage，`RESULT: OK|UNSUPPORTED`（退出码 0/1/2）。修正其判定：`mov [g_bEngineIsHLTV], al` 的 `imm32` 是**绝对 VA**（`ImageBase + 0x5334828`），不是 RVA。
- 新增 `docs/VERIFIED-BUILDS.md`：完整 RVA / 字段偏移表（含 `PostDataUpdate` 的 `edi == P + 8` 换算）、已验证环境、MD5 与"能不能用"的判定口径、版本不匹配时的重新定位流程。
- 新增 `CONTRIBUTING.md`、`.gitattributes`；README 重写，补充实测状态、运行自检日志序列、故障排查表、FAQ、已知限制（仅 32 位 Legacy、仅 GOTV demo、不支持运行中卸载）。
- 修正 ini 注释：头部 `[v3.1]` → `[v3.18]`，`fallbackShowMs` 行破损括号（残留 `v3: 500`），补 `slideMs` 注释。
- 重新编译发布 DLL，与本次源码逐字节对应。

## v3.17

- `fallbackShowMs` 默认 500 → 60：实战服务器要等 `spec_freeze_deathanim_time`（默认 0.8s）才发原生 `show_freezepanel`，改小后死亡几乎立刻强制触发，消除“等一会再突然滑入”。
- 两份 ini 更新为 `fallbackShowMs = 60`、`slideMs = 350`；
- 击杀卡片滑入 / 死亡镜头挟持 / 观战面板防闪现等沿用 v3.16。

## v3.x 历史要点

- v3：修正 `C_BasePlayer::PostDataUpdate` 中 freezecam 字段偏移（`P + X + 8`）；修正 `IVRenderView::GetViewEntity` 虚表槽位（byte 0x80）。
- v3.1：加入 `holdMs = 3000` 主视角挟持 3 秒不切视角，恢复原生全屏渐红与 `POST_EFFECT_DEATH_CAM`。
- v3.2：`GetObserverMode/GetObserverTarget` 函数入口 detour 因 LTCG 内联失效，改为在每个 `FrameStageNotify` 里直接改写观察者字段（`m_iObserverMode=1`、`m_hObserverTarget=-1`、`m_bWasFreezeFraming=0`）。
- v3.3+：抑制观战面板在名片滑入期间闪现；支持 `slideMs` 滑入时长、死亡遮罩配色与大小由 `code.pbin` 侧配合调整。
- v3.17：`fallbackShowMs = 60`。

更细的调试日志与每版反汇编依据见 `src/myafx_povcard.cpp` 注释。