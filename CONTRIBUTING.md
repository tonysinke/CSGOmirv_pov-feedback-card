# 贡献指南

## 报告问题（Issue）

请先跑一遍校验，并在 issue 里附上：

1. `tools\verify_client.py` 的完整输出（含 `client.dll` MD5、大小、ImageBase）；
2. `myafx_povcard.ini` 全文；
3. `myafx_povcard.log` 中一次完整的死亡片段（`[death]` → `[event]` → `[ep end]`，或失败处的前后各 30 行）；
4. CS:GO Legacy 客户端版本号 / 构建号，以及 HL AE 版本；
5. 现象描述 + 录屏或截图（有则更好）。

缺 1、3 两项的 issue 基本无法定位，请务必附上。

## 不接受的内容

- 任何绕过 VAC / 线上对战使用、注入他人进程、破坏性内存改写的需求；
- 要求把游戏本体文件（`client.dll`、VPK、`code.pbin`）**提交进仓库**。资源侧改动只接受 `resources/freezepanel/` 下的 xml / css / diff 形式，以及 `docs/RESOURCE-PATCH.md` 的说明；
- 与 CS2 相关的适配（本项目只针对 32 位 CS:GO Legacy，见 README「已知限制」）。

## 代码约定

- 单文件实现（`src/myafx_povcard.cpp`），**不引入 STL / 额外依赖**，只用 Win32 + CRT；
- 目标是 MSVC x86（`/MT`），保持可直接 `scripts\build.bat` 编译通过；
- 新增偏移必须同时提供：符号名、RVA、校验特征字节、定位依据（哪条指令 / 哪个函数），写进 `docs/VERIFIED-BUILDS.md`；
- 所有 hook 都必须带特征字节校验，校验失败只写日志并放弃 hook，**不允许**"赌一把"直接写内存；
- 游戏线程回调里不要做阻塞调用（文件 IO 只允许走现有 `Log()`，且不要放大调用频率）；
- 版本号三处必须同步：源码头部注释、`MYAFX_VERSION` 宏、`CHANGELOG.md`。

## 提交 Pull Request

请说明：

- 解决什么问题 / 适配哪个客户端构建；
- 实测方式（游戏内验证步骤）与日志证据；
- 是否改变了默认配置行为（改了要同步 `config/myafx_povcard.ini` 与 README 配置表）。

## 许可

贡献即视为同意以 MIT 许可证发布。
