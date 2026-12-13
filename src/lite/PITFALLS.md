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
  `AttachThreadInput` + `SendInput` ALT 注入 + 8 次重试（80ms 一轮，
  共约 640ms）；重试耗尽**必须 `hide()`**，绝不能留一个
  "看得见但打不了字"的死窗口。早先这里是 25 次 / 2 秒，用户的原话是
  "点了没反应，过两秒它才自己收"——宽限期别再放大。
- `m_everActive`/`m_shownTick`/`m_fgRetries` 是焦点弹跳宽恕逻辑，
  别删。`WA_INACTIVE` 只在"真正激活过又失活"时才隐藏。
- 完整性级别：管理员实例创建的互斥锁/命名管道带高 IL 标签，
  普通进程打不开。`main.cpp`/`LiteApp.cpp` 里的 SDDL +
  `SeSecurityPrivilege` 是修好的，**不要动**。
- 挂死看门狗（`LiteApp::startHangWatchdog`）：UI 线程死 >1.5s 自动
  跨线程隐藏窗口 + 写 `%TEMP%\winshunlite_hang_*.dmp`，死满 60s 自动
  重启。排查卡死先看有没有 dump 文件。

## 输入与滚动：三处踩过的坑（2026-12-10）

用户报了两次、每次都点名"最核心"的两个问题，当时的错判值得写死在这里。

**一、点窗外收不起来，不能只看前台。** 只有"前台不等于我"和"鼠标按钮按下"
两种信号，前者在点桌面空白、任务栏空白、拒绝激活的窗口、提权进程时都可能
不变，于是框就一直盖着。现在两条并行：`RIDEV_INPUTSINK` 的 raw mouse
（`setRawMouseSink`，`show()` 注册、`hide()` 注销）负责"按下就收"，
16ms 一次的 `kOutsideTimer` 负责"前台变了就收"。几条不能改的地方：
`WM_INPUT` 处理完必须 `break` 到 `DefWindowProcW`，否则 raw input 缓冲不释放；
`PtInRect(GetWindowRect())` 判内外，别再引入别的坐标口径；
`m_clickDown` 用来吃掉"按下时框才被唤出"的旧按键状态。

**二、别用注入结果给修复下结论。** 本机 64 位下 `INPUT` 是 40 字节
（`type` 后要补 4 字节对齐）。结构体写窄了 `SendInput` 直接返回 0、
`GetLastError` 87，窗口毫无反应，很容易误判成"钩子/raw input 没生效"。
另外快速点击（按下即抬起）16ms 轮询必然漏——这正是必须上 raw input 的理由，
测的时候也别用"按下-抬起同一瞬间"去验轮询。

**三、帮助页卡顿的真因不在缓动。** 每帧重画 4 张圆角卡 + 23 行 `DrawText`，
外加每帧 `CreateCompatibleBitmap(1080x900)`，UI 线程基本跑满。现在整页在
`buildHelpPage()` 里烘到一张位图上（底色用洋红 `kHelpPageKey`，靠
`TransparentBlt` 抠掉），每帧只剩一次 blit；后缓冲位图也在 `paintBuffered`
里缓存，`hide()` 时随 `releasePaintSurface()`/`releaseHelpPage()` 释放。
改动时注意：key 色不能出现在卡片内容里；`buildHelpPage` 的失效条件是
宽度 / 内容高 / DPI，任一变了要重建。

## 偶发卡顿：五处真凶与量法的坑（2026-12-10 第二轮）

现象是"打字、滚帮助页时整机顿一下，几百毫秒"。外部只能测到"UI 线程不应答
了多久"，测不到是谁吃的，所以先加 `LiteProbe.h`（`WINSHUNLITE_PROBE=1`
才开，写 `%TEMP%\winshunlite-probe-<pid>.log`，只记超过阈值的段落，
关闭时代价是一次环境变量读取 + 一次分支）。五处改动，缺一处指标都不降：

**一、字体不该在 `layout()` 里重建。** 每次改高都 `DeleteObject` + 4 次
`CreateFontW`（含字宽测量）≈ 4–6 ms。字体只跟 DPI 有关，挪进
`rebuildFonts()`，只有 `create()` 和 `WM_DPICHANGED` 调。**新加字体/字号
校验一律走 `rebuildFonts`，不要在 `layout` 里碰字体。**

**二、浮动阴影不要逐像素算平方根。** 每次改高重建 50 万像素、每像素
`sqrt` ≈ 12 ms。改成按形状分解：中间整行 `memcpy`、四角才用距离公式
（`ShadowShape`/`shadowShape()`/`fillShadowAlpha()`），旧的逐像素实现
保留为 `fillShadowAlphaReference()`，`WINSHUNLITE_SHADOW_CHECK=1` 时逐字节
自检（实测 51 次重建 mismatch=0）。注意 `far` 是 `windows.h` 的空宏，
局部变量不能起这个名字（`C2513`）。

**三、`DrawTextW` 的 `DT_END_ELLIPSIS` 会把整串排布两遍。** 行内文本先
`GetTextExtentPoint32W` 量宽，放得下就撤掉该 flag 再画（`drawFittedText()`）。
省下的是每行 0.5–1 ms，单看不致命，但它和第四条叠在一起才看得出差别。

**四、`WM_PAINT` 里同步问 shell 要图标——最大的元凶。** `SHGetFileInfo` +
`SHGetStockIconInfo` 单次 0.5–1 ms，图标映射冷时 118 ms，一次 11 行列表
就是 8.8 ms。`IconCache` 现在分三件事：`peek()` 只查表（绘制路径唯一允许
的调用）、`request()` 去重入队并懒启动工作线程、worker 解析完
`PostMessage(WM_APP+3)` 回来重画结果区。**绘制路径永远不许出现 shell 调用，
也不许等锁里做 I/O。**

**五、空列表提示语的 `DT_WORDBREAK` 每帧 13.4 ms。** 一句中英混排的
"Enter 打开 · Ctrl+Enter …"，带 `DT_WORDBREAK` 排版一次 13.4 ms——搜索词
没有结果的每一次重画都在付这笔钱。按宽度折行一次（`wrapHint()`，用
`GetTextExtentPoint32W` 逐块量），之后逐行 `DT_SINGLELINE` 画，降到 1.4 ms。
**凡是常量文案又要换行的，先折行缓存，不要交给 `DrawText` 每帧排。**

顺带把呼出路径的抓屏降级：`sampleBackdrop()` 里 4 倍下采样的
`HALFTONE` 26 ms → `COLORONCOLOR` 18.5 ms，回贴放大 9.7 ms → 1.6 ms，
整段 38 ms → 24 ms。画面在 72% 白纱 + 两遍方框模糊之后看不出差别，
但别把这个结论推广到需要保真的缩略图。

**量法本身的三个坑（比结论更容易重犯）**：

1. `Scope` 默认阈值 5 ms，只记录慢的那部分。拿它的 p50 当"典型值"会把
   中位数读成慢尾的中位数，误判优先级。要分布就把阈值临时调 0 跑一轮。
2. 日志里的耗时不能用字符串排序：`175430us` 会排在 `89095us` 前面。
   必须转数值再排。
3. 解析标签的正则别用贪婪 `\S+`，`rows.loop=11` 会被整段吃成标签名，
   分组后一个都匹配不上——一度以为"探针没生效"，其实是解析错了。

改完必须**重测同一指标**：第三条改完 `paint.results` 的 p50 纹丝不动，
说明归因错了，真凶是第四条。一次只改一处、一次只认一个数。

## 收起后残留一块"玻璃"与搜索语法（2026-12-10 第三轮）

用户的原话是"点别处页面走了，屏幕上还留一块玻璃，过一会才消失"。这一轮还有
两件与搜索语法有关的事，一起写死。

**一、框是两个窗口，隐藏顺序不是风格问题。** 帧（`WinShunLiteFrame`）和阴影
（`m_shadow`）各自合成，代码里先隐藏谁、后隐藏谁，屏幕上是看得见的。用
`WM_CLOSE` → `hide()` 的确定性路径 10 ms 采样 `IsWindowVisible` 抓到了中间态：
修前 172 ms 帧已不可见、192 ms 阴影才不可见，那 20 ms 屏幕上只剩一块裸阴影，
正是"玻璃"。规矩：**任何隐藏路径都必须先影后帧**（帧还在时它盖着阴影的位置）；
帧隐藏之后挂 60 ms 的一次性清扫（`kShadowSweepTimer`）把被排队消息重新显示
出来的阴影再收一次。不要在每个分支里各写一遍隐藏，会漏。

**二、`SetProcessWorkingSetSize` 不许留在 `hide()` 里。** 它同步回收整个进程
工作集，几百毫秒，正好落在"用户刚点了窗外"这一刻，手感上就是"过一会才收干净"。
挪到 60 ms 定时器里，并且只在仍隐藏时执行（60 ms 内又被唤出就别收）。

**三、斜杠曾经有两个意思。** 引擎（`parseQuery`）里 `book/`、`工作/abc/`、`/abc`
都是"在这些文件夹里"，而 `LiteApp` 自己又在斜杠后读文件类型，把文件夹的意思
吃掉了。类型挪到**空格后的最后一个词**（`LiteQuery.cpp: splitTypeWords`），
斜杠整块还给引擎；`dongj/pdf` 作为旧写法保留（斜杠后是类型、且只有一个斜杠），
因为文件夹的写法永远以斜杠结尾，两者不冲突。

**四、空格语法必须只认表内的词。** 只按"像不像扩展名"判，`报告 final` 会被
读成"类型 = final"，一个结果都不给。判定表是八组类型的中文名/英文关键字 +
它们覆盖的扩展名，表外的词一律当名字；表外的扩展名走 `ext:foobar`。单个
`docx` 也仍是名字（`ext:docx` 才是"所有 docx"），只有中文类型名单独出现
（`文档`）才当类型——中文类型名不会是文件名。

**五、从没有 MSVC 运行库的 shell 起 dev 实例，它立刻退出。** 表现是
`Start-Process` 后进程消失、`hide-watch`/截图脚本报 "dev instance did not
start"，退出码 `-1073741515`（0xC0000135，DLL 未找到）。先
`. .\scripts\devshell.ps1` 再 `Start-Process`，否则 `vcruntime140` 一类找不到。

## 类型条、冒号语法与"推的到底是谁的历史"（2026-12-10 第四轮）

**一、类型条的格子只在布局时量一次。** 十个格子的宽度靠
`GetTextExtentPoint32W` 得到，而 `WM_PAINT` 每次重画都会走 `paintTypeStrip`。
如果在那里现量，每帧多十次 GDI 文本量宽；所以 `layoutTypeChips()` 在
`layout()` 里算好并缓存 `m_chips`（id + rect + 文本），绘制和点击**共用同一份
矩形**——点击命中用另一套坐标算出来的话，格子会"看着在那儿、点不动"。

**二、格子顺序就是快捷键顺序。** `不限 / 文件夹 / 八组类型` 固定这个次序，
`Ctrl+0` 回不限、`Ctrl+1` 文件夹、`Ctrl+2…9` 依次是类型；任何一侧改了顺序，
另一侧必须同步，否则快捷键会选错格子。

**三、类型条的筛选必须让位给查询里写的类型。** 用户刚打了 `报告 docx`，
手指还在输入框里，这时类型条上的旧选择不该把它覆盖掉：
`typed ? typed->extensions : (chip >= 0 ? 类型扩展名 : 空)`。
`文件夹` 格走 `Scope::Folders`（引擎原生 folders-only），不是"扩展名为空"。

**四、推的只能是本地提交，一次都不能碰上游历史。** 用户说"完整历史"指的是
自己在 `D:\Wu\WinShunLite-phase4` 上的提交，上游 `LingCore/WinShun` 的对象
一个都不要下载、不要推。曾误按"把仓库历史搬一遍"理解，被明确纠正。
规矩：`git log` 只看本地分支；`git push https://github.com/HolyMelody/WinShun.git`
只推当前 HEAD（`<sha>:refs/heads/main`），永远不要 `--mirror`、不要
`git fetch` 上游后再推。

**五、`Get-Process` 的对象没有 `ProcessId` 字段。** 截图脚本里按
`$t.ProcessId` 取 pid 会拿到空串，随后 `Find(0)` 返回 0、截图尺寸 0×0，
报错却是"bitmap 参数无效"。用 `$t.Id`；顺手把"新起的进程"判成
"启动前后 pid 差集"，别再依赖 `ExecutablePath`（这台机器上提权进程与普通
进程的 `ExecutablePath` 都可能读成空）。

## 真毛玻璃（2026-12-10 第五轮，从 Devin 的 `feat/acrylic` 合进来）

**一、GDI 画出来的位图没有 alpha。** 材质档靠 DWM 在窗口下面合成，背景必须交
预乘 alpha：`CreateDIBSection` 的像素在 GDI 绘制后 alpha 全是 0，直接
`UpdateLayeredWindow`/`DwmExtendFrameIntoClientArea` 的结果是整窗不可见或整窗纯黑。
`fixAlphaForMaterial(bits, w, dirty)` 把脏矩形范围内的 alpha 改写成 255
（白纱本来就有不透明底，颜色不动），**必须只扫脏矩形**——全窗 43 万像素逐点写
在每次重画里都是白烧的毫秒。

**二、材质模式不要每帧新建 DIB。** 早先每帧 `CreateDIBSection` 一张 1.7 MB 位图，
1 ms 起步还带内存抖动。现在 `g_materialSurface` 缓存 HDC/HBITMAP/像素指针，
尺寸变了才重建（`releaseMaterialSurface()` 负责放），和 `paintBuffered` 的后缓冲
同一个思路。**新加缓冲一律沿用"按尺寸复用"，不要在绘制路径里分配大对象。**

**三、`EnableTransparency = 0` 时材质永不启用，不是 bug。** `probeTier()` 会看
系统"透明效果"开关（用户关掉就是不想看半透明），本机正是关着的，所以正常启动
拿到的是第 0 档纯色。验绘制路径要 `WINSHUNLITE_MATERIAL_FORCE=1`；这个开关
只跳过透明效果门槛，远控会话与无 DWM 仍然拒绝，不要把它做成"随时强制开"。

**四、材质装成功之后要把烘好的抓屏位图放掉。** `releaseBackdrop()` 在
`refreshMaterial()` 里紧跟成功分支，不然后台常驻两三兆——抓屏材质和 DWM 材质
二选一，两套都留着纯属浪费。同理 `WM_DPICHANGED` 必须调 `refreshMaterial()`
而不是 `sampleBackdrop()`，否则换了缩放比例后仍停在旧材质的观感上。

**五、上线自检要能自己摘掉自己。** 120 ms 后抓一次屏幕和窗口比：全黑
（`mean<12 && var<100`）或与背景平均差 `<8`（几乎全透）判这一档不可用，连续两次
`m_materialBanned = true`，本次运行不再尝试。别把自检写成"只记日志"——
DWM 在远控/虚拟机里会把亚克力渲染成近实心，用户看到的就是一块灰板。

**六、启动路径上不要重复装材质。** `LiteApp::start()` 会先把保存的
`BackdropMode` 递进来，紧接着第一次 `show()` 又装一遍，等于多抓一次屏（约 30 ms）
加一次自检。`setBackdropMode` 在值没变时直接 return，把这件事留给 `show()`。

## 范围标签 / 排序条 / 起始列表（2026-12-10 第六轮）

**一、进程不声明 DPI 感知，整窗就是被系统拉伸的。** 没有 manifest、也没调
`SetProcessDpiAwarenessContext` 时，Windows 把 exe 当 96 DPI 程序：窗口按
720×600 逻辑像素绘制，DWM 放大 1.5 倍贴到 1080×900 上（字发虚、1 px 线糊掉），
而且**鼠标坐标回来的是逻辑像素**。自绘控件以物理像素排版、以逻辑像素命中，
点"更多"就点到了列表行。`main()` 第一件事就是声明 `PER_MONITOR_AWARE_V2`
（老系统退 `PER_MONITOR_AWARE`），`create()` 里再补一次
`SetWindowPos(px(kWindowWidth) × px(460))`，因为窗口创建时还不知道缩放。
换机器/换缩放后如果又出现"点不准"，先查这一条，不要去调命中判定的代码。

**二、截图脚本同样要声明 DPI 感知。** PowerShell 进程不声明时
`GetWindowRect` 给逻辑坐标、`CopyFromScreen` 按物理像素取，抓到的永远是窗口
左上角那一块——看起来像"右边缘被裁、右上角标签没画"，其实全是抓歪了。
`material-shot.ps1` 开头已经声明；用别的脚本抓窗口时照抄。

**三、`WM_*BUTTON` 的 lParam 是客户区坐标。** 截图脚本里想把窗口坐标换成屏幕
坐标再塞进 lParam 是个经典错误：命中判定全歪，还会"看起来点到了某一行"。

**四、空输入必须自己去要起始列表。** 首版的空态是白板：只在 `onQuery` 里提交
搜索，而空输入根本不会有 `onQuery`。现在 `LiteWindow::show()` 末尾回调
`onShown`，由 `LiteApp` 在查询为空时 `resubmit()`；另外索引从"读取中"变
`Ready` 时要补一次（`m_indexWasReady` 边沿），否则开机第一次召唤永远是空的。

**五、内容模式的白板要说话。** 内容扫描是分钟级，第一批量结果回来之前列表是空的，
用户看到的就是一块白窗。`setHintOverride()` 在这段时间把键位提示换成
"正在搜索文件内容… 已检查 N 个文件"，扫描结束（`finished`）清空，恢复
"没有找到"与键位提示。

## 功能契约（用户已验收，别改行为）

- `?`/`？` 开头 = 帮助页（`m_helpMode`），不提交引擎；
  帮助期间 `setNameResults`/`addContentResults` 会丢弃迟到结果。
  卡片高度由条目数推（`helpCardHeight`），加一条自动变高，别手写常量。
- 类型由**空格后的最后一个词**限定（`报告 docx`），斜杠只属于文件夹
  （`book/`）；`dongj/pdf` 作旧写法保留。见 `LiteQuery.h`。
- 类型也可以用上游那种冒号写：`documents: 报告` / `报告 :documents` /
  `文档: 报告`（中文名是我们多出来的超集）；打完关键字按空格自动补 `: `。
- 类型条常驻在输入卡下方（`kTypeStripHeight`），点格子筛类型、`Ctrl+0..9`
  同效；查询里写了类型时以查询为准，徽章把两者都写出来。
- 右上角 `全部 / 文件 / 内容` 是**范围**（`Scope`），`Tab`/`Shift+Tab` 轮转；
  `Ctrl+Tab` 轮转类型条，`Ctrl+S` 轮转排序。三者不要互相抢键位。
- 左下角空输入是 `最近修改 / 最近打开 / 最近搜索`（起始列表；第三格只在有
  上一次查询时出现），有输入是 `最匹配 / 最新 / 最早 / 更多`；`更多` 里五项，
  选中后第四格显示短名。芯片表由 `LiteApp::refreshFooter()` 从状态重建，
  不许增量改字。
- `最近搜索` 只存**词**（`Window/LastQuery`），不存行：点它把词放回输入框
  重搜一遍，所以列表里的文件不可能已删已改名。词在 `onHidden` 落盘——盒子
  收起时框里是什么就算什么，逐键记录只会留下一个前缀。
- 滚动**不许重画整列**：这些行已经在缓冲位图里，用 `ScrollDC` 挪像素、只重画
  `ScrollDC` 回的 update 条带。144 DPI 下 `DrawText` 一行三处文本约 1 ms，
  一屏 11 行就是 11–13 ms，整列重画一帧 16 ms 以上，必然卡。见
  `invalidateListScroll()` 与 `paintResults` 的位移分支。
- 列表区的底图归 `paintResults` 画，外层 `paintBackground` 必须
  `ExcludeClipRect` 掉列表区，否则位移后的像素被整块底图盖掉（帮助页例外：
  它是 keyed 透明贴图，底下得有底图）。
- 每个绘制段先判脏区再画（输入卡 / 类型条 / 状态条），滚动时三样都不在脏区，
  这一条省 4–6 ms 一帧。
- 滚动计时器 16 ms（60 Hz）。10 ms 会让 UI 线程被动画占满、滚轮消息排队。
- 测滚动要用 `wheel-test.ps1` 发 `WM_MOUSEWHEEL`；`material-shot.ps1 -Scroll`
  发的是 PageDown，走 `ensureVisible` 直接落位，测不出缓动与位移路径。
- 帮助页（`m_helpMode`）底栏只属于帮助页自己：`paintFooterChips()` 直接
  return，状态条从最左边起排；否则上一轮的"最近修改/最近打开"会跟帮助
  的键位提示挤在一起。
- `Ctrl+R` 正则模式：整个查询按正则解释，徽章追加"正则"；
  `--cli` 侧对应 `--regex`。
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

- **`NameSet::HiddenFolders` 不是"再搜排除目录"**。它是在索引里翻"当年因为
  目录被跳过而没进索引的条目"，走名字 lane；索引看不见的盘、按规则排除的
  系统目录，它一样看不见。要真的去盘上找，用 `Request::walkFolders`
  （按优先级走多个根，进度走 `driveProgress`、行走 `driveResults`）。
- **`NameLeftOut::hiddenFolders` 是命中条数，不是目录个数**。想显示
  "N 个排除目录没搜"，得从自己的规则表里算（展开 `%WINDIR%` 这类变量、
  判存在），别拿这个数当目录数。
- **PostMessage 点击要先声明 DPI 感知**。不声明时同一条 `WM_LBUTTONDOWN`
  到窗口里坐标被放大 1.5 倍（144 DPI），看着"点了没反应"，其实是打偏了；
  抓图脚本先 `SetProcessDpiAwarenessContext(-4)`，点击坐标才是窗口坐标。
- **用户正在用电脑时不要 `CopyFromScreen`**。抓到的会是别人窗口；用
  `PrintWindow(hwnd, dc, 2)`（`PW_RENDERFULLCONTENT`）拿本窗口的像素，
  不抢焦点、不动屏幕，分层窗口也能取到内容。
- **帮助页的卡片拼装**：`helpSections()` 现在是按值返回（静态键位卡 +
  `excludeCard()` 动态卡）。往里加卡用 `sections.push_back({L"标题", {...}})`，
  漏了 `push_back` 编译会从结构体处一路报语法错，看不出真实原因。

- **引擎的 `typeCounts` 空数组 = "这一轮没数"，不是"全是 0"**。计数那一遍
  被下一次输入打断时（`SearchEngine.cpp` 末尾那个 `else if`），发的是默认
  `NameTypeCounts{}`；当成 0 画就会是"一列结果 + 一排 0"。判 `types.isEmpty()`
  直接忽略。
- **`small` 是 `rpcndr.h` 的宏（= `char`）**。函数参数、局部变量叫 `small`
  会得到 C2632「"bool"后面的"char"非法」，报的位置还离真因很远；叫
  `compact` 之类。
- **`WM_CREATE` 里拿不到 `self`**。`GWLP_USERDATA` 是在 `CreateWindowEx`
  返回之后才设的，`WM_CREATE` 早于它；凡是要 `this` 的初始化（设图标、建托盘）
  放 `create()` 里 `SetWindowLongPtrW` 之后。
- **lite 目标原先没编任何 `.rc`**，所以 exe 没有图标资源，`ExtractIconW` 拿到
  空、退回 `IDI_APPLICATION`。加 `.rc` 后还要给 rc 找得到 `.ico`：把
  `resources` 加进目标的 include 目录（rc 按 include 路径解析 `"app-lite.ico"`）。
- **托盘图标在 Win10 上删不掉"死进程的那一格"**。`NIF_GUID` 看着能行，实测
  不行（shell 认 (hWnd, uID)，新进程的 DELETE 打不到旧格，同 GUID 的 ADD 还可能
  被拒）。被强杀的进程留下的图标只能等鼠标划过托盘、或重启资源管理器。
- **PowerShell 里 `byte[]` 从函数返回会被展开**。生成 `.ico` 时
  `return $ms.ToArray()` 到了调用方变成"一堆 byte 对象"，`Length` 是元素个数，
  拼出来 159 字节的假图标；用 `,$arr` 或干脆每一档先写成临时文件再拼。
- **量托盘图标用工具栏枚举**（`Shell_TrayWnd`/`NotifyIconOverflowWindow` →
  `SysPager` → `ToolbarWindow32` → `TB_GETBUTTONTEXTW`）。它只能数"名字对得上
  的几个"，explorer 刷新的时序会让数在 ±1 之间飘，别拿单次读数当结论。

8. **Explorer 重启会清空全部 `NOTIFYICON` 注册。** 不响应 `TaskbarCreated`
   广播，托盘图标就消失到下次启动；而"重启 Explorer 清死图标"又正需要这一条，
   所以先补自愈再清残留。判断依据：重启后 `tray-list.ps1` 数不到本程序的
   tooltip。

9. **菜单画在状态条里就永远不会出现。** 「更多」菜单原先由
   `paintStatus()` 末尾那句 `paintSortMenu()` 画。可它盖在列表上：`openSortMenu()`
   只失效菜单那一小块矩形，`WM_PAINT` 里那一块既不与输入框、类型条相交，也不与
   状态条相交，`paintStatus()` 根本不跑，于是点「更多」什么也看不见——点一下、
   什么也没发生。菜单是浮在最上面的东西，必须放在整块绘制的最后一步（列表、类型条、
   状态条都画完之后），并且不要挂在任何一个分区函数里。

10. **滚轮方向：正值是"回到开头"。** `WM_MOUSEWHEEL` 里 `notches > 0` 表示向上滚，
    类型条已经在最左时再向上滚是空动作；验收"能不能滚出右半边"要发负 `delta`。
    用 `+120` 去测只能得到"没反应"，很容易误判成功能没接上。

11. **底部 chip 的横坐标不能按文字位置估。** 每个 chip 的宽度是
    `文本宽 + 12 + 3`（末位「更多」再加 10 给箭头），从 `x = 6` 累加；文字在 chip
    里居中，看到的字位置和命中矩形差着十几像素。估出来的点会落到相邻 chip 或列表
    上（表现为"点更多却选了某一行"）。要确认落点，临时在 `WM_LBUTTONDOWN` 里用
    `lprobe::line` 打一行 `footerChoiceAt(x, y)`，比反复试点快得多。

12. **"点窗外就收起"会把自家的菜单一起关掉。** 收起规则看两件事：鼠标按下的位置在不在窗口矩形里，前台窗口是不是自己。右键菜单是另一个窗口（类名 `#32768`、同进程），两条都判成"用户走开了"——菜单一弹出，窗口就收起，选单还没画出来就没了。凡是判断"在不在我这儿"，要认**本进程的所有窗口**（`GetWindowThreadProcessId` 对比 `GetCurrentProcessId`），不能只对比那一个 HWND。

13. **菜单的命中测试要按 chip 的矩形算，弹出位置要 `SetForegroundWindow`。** 弹 `TrackPopupMenu` 前不把主窗放到前台，菜单会因为所有者不活跃而立刻收掉。

14. **可滚动区域里的 GDI 文本必须自己夹取。** `TextOutW` 不认"这一段属于正文"，滚动后的首行会一路画到文件名和大小上面（实拍里文件名被公式盖掉）。进正文前 `SaveDC` + `IntersectClipRect(body)`，画完 `RestoreDC`：半行被裁在分隔线，头部完好。

15. **`GetImage` 的失败要分型，成功也要验。** `SIIGBF_THUMBNAILONLY` 在没有提供者时给 `0x8004B200`；云端占位（WPS 云盘这类）给 `0x80070005`；两者在屏幕上都表现为"卡片空着"，但该说的话不同。更坑的是"成功"：没有 Office 的机器上 Word 的处理程序会返回一张 32bpp 全白、alpha 全 255 的页——不检测就会得到一张白纸。判据是采样一遍像素，纯白占 99% 以上就当空白页如实写出来；alpha 全 0 的位图改成不透明画，否则 `AlphaBlend` 什么也不画。

16. **异步预览必须有生成号，迟到的结果要连同位图一起释放。** 面板已关或生成号对不上时只 `return` 不 `DeleteObject`，每切一行漏一张位图；位图是 GDI 对象，漏到几万张进程就画不动了。

17. **`Alt+P` 走 `WM_SYSKEYDOWN`，不是 `WM_KEYDOWN`。** 带 Alt 的组合键由系统先过一遍，`WM_KEYDOWN` 里收不到；判定用 lParam 第 29 位（ALT 上下文码），`Alt+F4`/`Alt+Space` 照旧交回系统。测试脚本用 `PostMessageW(WM_SYSKEYDOWN, 'P', (1<<29)|1)` 就能触发。

18. **浮层卡片要先擦底再画。** 圆角矩形只会覆盖中间那块，四角和描边外沿会让底下的结果行透出来，看着像"卡片漏了"。先按卡片矩形用背景刷擦一遍，再画圆角与描边。

19. **"卡片之间的缝是黑的"不是配色问题，是底图没铺。** 缓存页用键色透明贴出，键处露出的是*缓冲里原本有的东西*。页面矩形若没有被背景刷铺过，缝里就是未绘制的缓冲——在这些机器上恰好是纯黑，于是看起来像"页面画了个黑框"。判据：把 `TransparentBlt` 临时换成 `BitBlt` 看源图，源图是干净洋红 + 白卡，就能确定问题在底面而不在页面。修法是贴图前用背景刷把页面矩形铺一遍（`paintSettings()` 里那一行 `FillRect`）。

20. **`GetKeyState` 的组合键，截图脚本驱动不了。** 组合键读的是硬件键状态，`PostMessage` 伪造不出"Ctrl 按下"，`SendKeys` 又只能发给当前前台——测 `Ctrl+,` 这类键，结果是十次里三次打开、七次把 `,` 打进了输入框。做法：把同一个动作再暴露成一条消息（`WM_APP+9`），托盘菜单和脚本都发它，一次代码路径两个入口，测的与用户按的是同一段逻辑。

21. **截图全黑，先查窗口是不是已经藏了。** 脚本实例由消息唤出，前台始终在别的程序手里，"点窗外就收起"的看门逻辑会在几百毫秒后把它藏掉，`PrintWindow` 于是拿到一整帧黑——看上去像绘制坏了，实际窗口已经不显示了。判据：`IsWindowVisible(hwnd)`。做法有两层：截图脚本对黑帧重试并先查可见性；实例模式（`WINSHUNLITE_INSTANCE` 存在时）对面"前台不是自己就收起"这一条豁免，正常启动的程序不受影响。
