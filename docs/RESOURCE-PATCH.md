# 资源侧配套补丁（`code.pbin`）

`myafx_povcard.dll` 只负责**让原生 freeze panel 跑起来**（挟持视角、置位 freezecam 标志、驱动滑入）。卡片的**外观**——模糊背景、全屏压暗红、400px 卡片宽度、隐藏伤害行与国家提示——由 HUD 资源决定，落在：

```
csgo\panorama\code.pbin
    ├─ panorama\layout\hud\hudfreezepanel.xml
    └─ panorama\styles\hud\hudfreezepanel.css
```

所以完整复现需要两样东西：

| 组成 | 作用 | 缺了会怎样 |
|---|---|---|
| `myafx_povcard.dll` + `myafx_povcard.ini` | 触发链路、镜头挟持、滑入插值 | 没有卡片，或卡片不滑入 |
| `code.pbin` 内两个 freezepanel 条目 | 模糊 / 压暗 / 卡片尺寸 / 隐藏冗余元素 | 流程照旧，但外观回落到原生样式 |

> 依据：`src\myafx_povcard.cpp` 全文**没有**引用 `FreezePanelBlur` / `FreezePanelDeathRed` / `FreezePanelMain` 这些节点名，DLL 与资源补丁互不依赖，缺资源不会崩、只是不好看；反过来只打资源补丁也不会凭空出卡片。
> 未打补丁时的具体观感差异**没有单独实测**（本机从调试到发布一直带补丁），上表"缺了会怎样"是按 `hudfreezepanel.patch` 的 diff 推断的。

## 版本基线（重要）

游戏资源目前**全网统一就是 CS:GO Legacy 最后版本**：

| 项 | 值 |
|---|---|
| `PatchVersion` | `1.38.8.1` |
| `ClientVersion` / `ServerVersion` | `1575` |
| `SourceRevision` | `8413246` |
| `VersionDate` | `Oct 12 2023` |
| 来源 | `csgo\steam.inf` |

也就是说：正常下载到的 Legacy，这两个条目的内容都是同一份，本补丁的 `resources\freezepanel\orig\` 就是它的原件，别人机器上直接 `--apply` 即可，不需要重新做 diff。

**只有当你用非正常手段拿到更早的 Legacy 构建时**，`orig` 才对不上——那种情况要自己按下面的"手工合并"重做一次 diff，并且 `client.dll` 的 RVA 也要按 `VERIFIED-BUILDS.md` 重新定位。

原始条目指纹（末版，用于核对）：

| 条目 | 大小 | MD5 |
|---|---|---|
| `panorama/layout/hud/hudfreezepanel.xml` | 5722 | `b819e91ff18753ae5874508d65bf4c43` |
| `panorama/styles/hud/hudfreezepanel.css` | 8139 | `a19aa9f9daa71200733ab1a2a9499638` |

补丁后指纹：

| 条目 | 大小 | MD5 |
|---|---|---|
| `panorama/layout/hud/hudfreezepanel.xml` | 6139 | `cffebf23044593e4095f67a9cae9f38a` |
| `panorama/styles/hud/hudfreezepanel.css` | 9378 | `adfb86622f3288eca46b4dbb0efdd4aa` |

整包 MD5 只能当**参考**，不要拿它当判断依据：`code.pbin` 里通常还有别人的其它 HUD 改动（本机就有 `buymenu.*`，见后文），整包哈希必然各不相同。

### 发布 / 传包用哪一份

**基线是「改 `buymenu` 之前的那份 `code.pbin`」**，即纯净末版 + 只打本补丁，不夹带任何个人 HUD 改造：

| 状态 | 大小 | 整包 MD5 | 用途 |
|---|---|---|---|
| 末版原始（本仓库 `orig` 状态） | 4704516 | `fa6a8c66f80f58cbe8d7d6ae43836ef0` | diff 的来源，回滚的目标 |
| 原始 + 本补丁（无其它改动） | 4706172 | `120c01807303151e549d63bb83c87a33` | **就是这个：发布 / 传包基线** |
| 本机在用的那份（原始 + 本补丁 + `buymenu.*` 等早前小改动） | 4708215 | `ac941bfe9672acd39fd270c5718066cd` | 只代表作者本机，**不要当基线、不要整包发给别人** |

本机那份比基线多出来的 `buymenu.*` 是早前做的买枪菜单改造（见文末），与本工具无关。**别把本机整包 `code.pbin` 当"成品"发出去**——别人会连带继承那些跟本功能无关的改动；要发就发「末版原始 + 本补丁」这一份，或者干脆只发两个条目文件 + 脚本。

判断是否打好补丁：只看那两个条目的 MD5，或直接跑 `--check`。

## 改了什么

### `hudfreezepanel.xml`

```diff
+ <CSGOHudBlurTarget id="FreezePanelBlur" class="FreezePanelBlur" blurrects="FreezePanel FreezePanelSS">
+     <CSGOBackbufferImagePanel class="full-width full-height" />
+ </CSGOHudBlurTarget>
+
+ <Panel id="FreezePanelDeathRed" class="FreezePanelDeathRed" />
+
  <Panel id="FreezePanel">
-     <Panel class="left-right-flow overflow-noclip">
-         <Panel class="FreezePanel__Content overflow-noclip">
+     <Panel id="FreezePanelMain" class="left-right-flow overflow-noclip">
+         <Panel id="FreezePanelBlurRect" class="FreezePanel__Content overflow-noclip">
...
-         <Panel class="FreezePanelSS__Content overflow-noclip">
+         <Panel id="FreezePanelSSBlurRect" class="FreezePanelSS__Content overflow-noclip">
```

- 新增 `CSGOHudBlurTarget`：卡片背后做引擎 fastgaussian 模糊（与主菜单 navbar 同一套模糊管线），`blurrects` 指向卡片自身两块区域；
- 新增 `FreezePanelDeathRed` 全屏节点：死亡压暗/渐红层；
- 给卡片主体和两块内容面板加 `id`，供样式定向（不改变节点层级，原生查找路径不受影响）。

### `hudfreezepanel.css`

| 改动 | 原值 | 现值 | 目的 |
|---|---|---|---|
| `FreezePanel__Content` / `FreezePanelSS__Content` 底色 | 无 | `rgba(40,40,40,0.3)` | 卡片底板轻微提亮，压住背后场景 |
| 两块 `__BG` 渐变 | `#00000000 → #000000cc` 等线性渐变 | `none` | 去掉原生左右黑条，改由模糊层承担背景 |
| `#FreezePanelMain` | 无 | `scale3d(0.78431, 0.78431, 1)`，`transform-origin: 50% 0%` | 510px 原生卡按比例缩到 400px，位置不变 |
| `.FreezePanelDeathRed` | 无 | 径向渐变 + `opacity` 1.0，`1.0s ease-out` 过渡 | 死亡渐红全屏叠加 |
| `.FreezePanelRoot--Hidden .FreezePanelDeathRed` | 无 | `opacity: 0` | 名片隐藏时压暗层同步消失 |
| `.FreezePanel__Damage`、`#NavigationSnapshot` | 可见 | `visibility: collapse` | 藏掉伤害明细行与截图提示（**保留节点本身**，原生查找不失效） |
| `.FreezePanel--FadeIn` | 原生 `0.3s` | `0.06s` | 缩短原生淡入，避免滑入起始段上半截被淡掉、看起来像"从屏幕中间开始" |
| 击杀者/死亡标题 `font-size` | `20px` / `25px` | `18px` | 配合 0.784 缩放后的观感 |

完整 diff 见 `resources/freezepanel/hudfreezepanel.patch`。

## 怎么装

### 方式 A：脚本（推荐，只动两个条目）

```bat
:: 先看状态（不会写盘）
python tools\apply_pbin_patch.py --check

:: 打补丁（自动备份 code.pbin.bak.YYYYmmdd_HHMMSS）
python tools\apply_pbin_patch.py --apply

:: 回滚
python tools\apply_pbin_patch.py --revert
```

默认路径 `D:\steam\steamapps\common\csgo legacy\csgo\panorama\code.pbin`，路径不同就 `--pbin "<你的路径>"`。

脚本行为：

- 只替换 `hudfreezepanel.xml` / `hudfreezepanel.css` 两个 zip 条目；其余 724 个条目的 local header 与数据区与原件**逐字节一致**（已实测比对），顺序与 `compress_type` 不变；
- `code.pbin` 不是裸 zip：文件头有 **516 字节 `PAN\x02` 头**，EOCD 之后还有 **5 字节尾巴**（`39 36 00 00 02`），Valve 的读取器需要它们。脚本会原样保留这两段，只把中央目录里的偏移整体平移 516 字节；
- `--check` / `--apply` 前比对条目 MD5：**如果条目既不是 `orig` 也不是 `patched`（即你自己改过 HUD），直接拒绝覆盖**，请走方式 C；
- 改完打印逐条目状态与整包 MD5。

### 方式 B：loose 覆盖（可选，需自测）

Legacy 的 Panorama 通常优先读磁盘上的 loose 资源，因此可把

```
resources\freezepanel\patched\hudfreezepanel.xml  ->  csgo\panorama\layout\hud\hudfreezepanel.xml
resources\freezepanel\patched\hudfreezepanel.css  ->  csgo\panorama\styles\hud\hudfreezepanel.css
```

放进去，**不动 `code.pbin`**。好处是零风险、随时删掉即复原。

> 注意：本项目的全部实测都是在"改 pbin 条目"的状态下完成的，loose 这条路径**没有单独实测**。走这条路请自己确认卡片外观真的变化了（临时把 `.FreezePanelDeathRed` 的 `opacity` 改成 `0` 看压暗层是否消失，是最快的判定方式）。

### 方式 C：手工合并（你已改过 HUD）

1. 从自己的 `code.pbin` 取出这两个条目；
2. 对着 `resources\freezepanel\hudfreezepanel.patch` 把上述改动逐条合进去；
3. 按"改了什么"一节的表逐项核对，尤其是 `#FreezePanelMain` 的 `scale3d` 和 `.FreezePanel--FadeIn` 的 `animation-duration`——这两条直接决定卡片尺寸和滑入观感。

## 你自己的 `code.pbin` 里已经有别的改动怎么办

先说结论：**不用整包替换，也不用手工扒 diff——直接 `--apply` 就行。**

`code.pbin` 里常有自己早前加的小资源。脚本 `tools\apply_pbin_patch.py` 的设计就是**只替换 `hudfreezepanel.xml` / `hudfreezepanel.css` 这两个 zip 条目**，其余条目按字节原样搬运：

- 你原有的其它改动（`buymenu.*`、别处的 HUD 手改）全部保持原样；
- 条目 local header、`compress_type`、顺序不变，只把中央目录偏移整体平移 516 字节；
- 前提是你那两个 freezepanel 条目还是**末版原样**（`orig` 指纹）或**已经打过本补丁**（`patched` 指纹）。

| 你的状态 | `--check` 输出 | 怎么办 |
|---|---|---|
| 两个条目都是末版原样 | `ORIGINAL` | 直接 `--apply` |
| 两个条目都是本补丁 | `PATCHED` | 已完成，不用动 |
| 只改过一个、或自己改过这两个文件 | `MIXED` / `REFUSED` | 走方式 C 手工合并；脚本拒绝覆盖就是为了不冲掉你自己的改动 |

### 只想把「关键内容」移植到自己的 pbin（可交给 AI 做）

不想跑脚本，或者只想要一部分效果（比如只要 400px 卡片宽度、不要全屏压暗），按这个顺序做：

1. 只给 AI 两个文件：`resources\freezepanel\orig\hudfreezepanel.xml`（原版）与 `resources\freezepanel\patched\hudfreezepanel.xml`（改版）；css 同理；
2. 让 AI 输出「**新增 / 修改了哪些节点与规则**」的清单，不输出整份文件。重点就四条：`CSGOHudBlurTarget`（模糊）、`FreezePanelDeathRed`（渐红压暗）、`#FreezePanelMain` 的 `scale3d`（400px）、`.FreezePanel--FadeIn` 的 `animation-duration`（滑入不被淡掉）；
3. 让 AI 把这些改动逐条合并进**你自己**那份同名文件，只新增、不删你原有的节点；
4. 合并完对照「改了什么」一节的表逐项核对，再写回 `code.pbin`（务必保留 `PAN\x02` 头与 5 字节尾巴）。

可以直接用的提示词：

> 这是同一个文件的原版和改版。请只列出被新增或修改的节点与 CSS 规则，不要输出整份文件；然后把这些改动逐条合并到我给的另一份同结构文件里，只做新增，不删除我原有的节点。

> 别让 AI「整包重建 `code.pbin`」。它带 516 字节 `PAN\x02` 头和 5 字节尾巴，丢了游戏直接读不了。

## 本机 `code.pbin` 里的其它小改动（不进发布包）

本机 `code.pbin` 里另有 `buymenu.xml` / `buymenu.css` / `buymenu.js` 三个条目的改动，属**买枪菜单**改造，与本工具无关：

```
panorama/layout/buymenu.xml     14206 -> 14316
panorama/styles/buymenu.css     27564 -> 27917
panorama/scripts/buymenu.js      3640 ->  5220
```

`resources\` 与脚本只处理 freezepanel 两个条目，不会带上它们。

## 风险与边界

- 改 `code.pbin` 属于**修改游戏文件**。本项目红线里明确禁止的是 `pak01_*.vpk`（尤其 `pak01_192.vpk`）和 Steam「验证文件完整性」，改 `code.pbin` 不在红线内，但仍建议每次改动前留备份（脚本已自动做）。
- 不要用 Steam「验证文件完整性」来"还原"HUD——它会连带重下/覆盖整个 `csgo legacy` 目录，把 loose 文件与 VPK 改动一起冲掉。
- `code.pbin` 是**带 `PAN\x02` 文件头和 5 字节尾巴的 zip 容器**，重建时必须保留这两段、条目顺序与 `compress_type`，并同步平移中央目录里的偏移——脚本已处理。手工替换时**不要**用"整包解压再重新打包"的工具（会丢文件头、重排条目、改时间戳），那会把 `code.pbin` 变成游戏读不了的文件。
