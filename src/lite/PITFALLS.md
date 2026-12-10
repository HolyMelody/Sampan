# WinShunLite 禁区与教训（合并/改 UI 前必读）

> 硬规矩以仓库根 `AGENT-RULES.md` 为准（署名、推送目标、屏幕实验禁令）；
> 这份文件是 `src/lite/` 的详细背景：红线、契约、已知不修边界。
> 两者冲突时按 `AGENT-RULES.md` 来，并回来把这里改对。

写给任何要动 `src/lite/` 的人（包括美化 AI）。每一条都是用"用户被卡死/白屏/误删"
换来的，不是风格偏好。改之前先读，改完必须编译通过。

## UI 线程红线（违反 = "没有响应"）

UI 线程上**禁止**出现可能阻塞的调用：

- `SHGetFileInfo` 真实路径、`SHParseDisplayName`、`SHFileOperation`、
  `ShellExecuteEx`、`CreateProcess`、任何文件 I/O、网络 I/O。
- 现状：打开/定位/终端/删除已全部走 `LiteApp::runFileOp`（工作线程 +
  `QMetaObject::invokeMethod` 回 GUI 线程）。**新操作照抄这个模式，
  不许直接在 GUI 线程调 Win32/Shell API。**
- 图标只允许扩展名级内存解析（`IconCache`，key 是 `~ext`），
  真实路径图标已被砍掉，不要加回来。

## 绘制红线

- `WM_PAINT` 里只允许画缓存数据。离屏缓冲 `paintBuffered`、
  脏矩形 `invalidateRowRange`/`invalidateStatusStrip` 是现有方案，
  **不要退回整窗 `InvalidateRect`**（状态栏三处更新已窄化，保持住）。
- 阴影 `updateShadow` 每次调用要算 ~50 万像素（float 已优化），
  只在窗口几何变化时调用；**不要在 WM_PAINT/每帧路径里调它**。
  它依赖 `m_frame` 可见性，隐藏时提前 return，别破坏这个顺序。
- `fitWindowHeight` 有防抖（小于一行高不 resize、有无结果切换才动）。
  结果区内容增长（内容搜索批量追加）会频繁触发 resize → 阴影重建，
  这是已知成本；要优化就减少 resize 次数，不要去掉防抖。

## 生命周期/焦点（最容易复发的坑）

- `SetForegroundWindow` 会被 Windows 前台锁拒绝。现有三层兜底：
  `AttachThreadInput` + `SendInput` ALT 注入 + 25 次重试；
  重试耗尽**必须 `hide()`**，绝不能留一个"看得见但打不了字"的死窗口。
- `m_everActive`/`m_shownTick`/`m_fgRetries` 是焦点弹跳宽恕逻辑，
  别删。`WA_INACTIVE` 只在"真正激活过又失活"时才隐藏。
- 完整性级别：管理员实例创建的互斥锁/命名管道带高 IL 标签，
  普通进程打不开。`main.cpp`/`LiteApp.cpp` 里的 SDDL +
  `SeSecurityPrivilege` 是修好的，**不要动**。
- 挂死看门狗（`LiteApp::startHangWatchdog`）：UI 线程死 >1.5s 自动
  跨线程隐藏窗口 + 写 `%TEMP%\winshunlite_hang_*.dmp`，死满 60s 自动
  重启。排查卡死先看有没有 dump 文件。

## 功能契约（用户已验收，别改行为）

- `?`/`？` 开头 = 帮助页（`m_helpMode`），不提交引擎；
  帮助期间 `setNameResults`/`addContentResults` 会丢弃迟到结果。
- Ctrl+D 删除确认条常驻直到 Enter/Esc/换选中/新结果。
- 商店应用（`WindowsApps` 路径）走 `packagedAppUserModelId` +
  `shell:AppsFolder`，不要直接 ShellExecute exe。
- 热键默认 Ctrl+F9（RegisterHotKey，有前台豁免）；
  `Double<X>` 才走 WH_KEYBOARD_LL（无豁免，慎用）。
- 托盘图标在 `LiteWindow::createTrayIcon`，左键呼出、右键菜单
  显示/退出。退出走 `onQuit` → `QCoreApplication::quit()`。

## 已知的"不修"边界

- exe/lnk 显示通用扩展名图标（真实图标要碰磁盘，已评估砍掉）。
- 图标 LRU 上限 512。
- 内容搜索是分钟级后台扫描，期间打字不卡但结果慢——正常。
- 静态 Qt 单文件化已评估放弃（官方无静态库，要编译 qtbase）。
