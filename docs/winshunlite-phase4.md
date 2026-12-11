# WinShunLite Phase 4：一窗到底与材质

本文档记录 Lite 版搜索框这一轮改版的目标、最终做法、实测数据和踩过的坑。看完这份就能上手，
不必去翻逐条提交。

## 一、改之前是什么样

三个窗口各干一件事：输入框窗口、结果列表窗口、阴影窗口。输入是原生 `EDIT` 子控件，
外观跟着系统走，和自绘的列表拼在一起有明显割裂感。背景是纯色 `#F5F5F7`，
窗口四周还有一圈来路不明的黑边。结果行最左边永远空着——图标从来没画出来过。

## 二、改成什么样

### 1. 一个窗口装下全部

结果窗口类与它的 `HWND` 整体删除，改由 `layout()` 算出 `m_inputRect` 与 `m_resultsRect`，
所有绘制都在同一个 `HWND` 上按矩形分区进行。列表绘制以 `m_resultsRect` 为基准并做
`IntersectClipRect`，滚轮、悬停、单击、双击全部迁进主窗口过程，命中计算统一减去
`m_resultsRect.top`。双缓冲只 `BitBlt` 脏矩形，不做整窗重绘。

### 2. 输入框自己画

`LiteInlineEdit` 替换原生 `EDIT`，自带一套文本模型：

- 光标位置用 `GetTextExtentExPointW` 求偏移，2 像素 `#007AFF` 竖条，530 毫秒定时器闪烁，不用 `CreateCaret`
- 选区一条 `#B4D7FF` 圆角带；聚焦时输入卡有双层发丝蓝环
- 中文输入法组合串自绘（2 像素蓝色下划线），`ImmSetCompositionWindow` / `ImmSetCandidateWindow` 跟随光标定位
- 快照式撤销栈 64 步、剪贴板完整、`Ctrl+←/→` 按词移动、代理对成对删除
- `Home` / `End` 保留原行为（跳结果首尾），`Ctrl+Home/End` 才是文本首尾

### 3. 材质：抓屏烤成位图，绘制只做一次拷贝

窗口唤出前（隐藏态）抓一次背屏，降到 1/4，两次 box blur，叠一层白纱（默认 72%），
再放大回全尺寸烘成 DIB。绘制时只对整个矩形做一次 `SRCCOPY`，每帧零成本、每次按键零成本。
抓不到屏（锁屏、远程桌面、DRM 保护表面）就退回纯色 `#F5F5F7`，看起来是"本来就该这样"。
状态栏共享同一张材质，只留一条发丝分隔线。

### 4. 图标修复

原实现把 `SHGetFileInfoW` 的返回值（成功与否的布尔）当成 `HICON` 用，
`DrawIconEx` 拿到的是 `(HICON)1`，必然失败——所以那一列永远是空槽。改为使用
`SHFILEINFO.hIcon`；为空再退 `SHGetStockIconInfo`（文件夹 / 应用程序 / 快捷方式 / 文档）；
仍为空则自绘线稿。全部按扩展名级内存解析，不碰磁盘真实路径。

## 三、坑（按踩到的顺序）

1. **窗口四周的黑边不是阴影，是没画过的像素**。`WM_PAINT` 只画状态栏、不调
   `DefWindowProc`，所以从不发 `WM_ERASEBKGND`，客户区边缘就留成黑的。一窗到底后
   改为整块先铺底再画内容，黑边随之消失。

2. **输入法组合串会重影**。`WM_IME_SETCONTEXT` 里不去掉
   `ISC_SHOWUICOMPOSITIONWINDOW`，系统会在同一个位置再画一遍组合串，和自绘的叠在一起。

3. **抓屏是这个方案的成本底线**。1080×900 区域从屏幕回读，`GetDC(NULL)`、
   桌面窗口 DC、直接 `StretchBlt` 到 1/4 这三种写法实测都是 16–33 毫秒，
   换写法救不回来。原先"先整幅 `BitBlt` 到全尺寸位图、再降采样"等于白搬一次 3.7 MB，
   改成从屏幕 DC 直接 `StretchBlt` 到 1/4 缓冲，冷启动单次采样从 56–60 毫秒降到 30–35 毫秒。

4. **`CAPTUREBLT` 要钱**。加上它多花约 25 毫秒，值为负，已去掉。

5. **全分辨率模糊不可行**。不做降采样直接糊 1080×900，137–151 毫秒，否决。

6. **阴影层是整块填满的，不是环**。阴影窗口是一个独立的 `WS_EX_LAYERED` 窗口，
   `UpdateLayeredWindow` 画的是一整块圆角矩形渐变，内圈 alpha 是峰值 `0x2E`（18% 黑）。
   主窗口目前不透明，所以看不出来；一旦主窗半透明，这层灰会从底下透出来压暗整窗。
   上真毛玻璃之前必须把它改成环形（只有外圈有 alpha）。

7. **圆角与系统材质冲突**。系统材质填满整个矩形，圆角外四个角会露锯齿，
   要么用系统圆角偏好，要么自绘裁剪，二选一。

8. **不要用置顶无效窗口做截图背景**。带 `WS_EX_NOACTIVATE` 的垫板窗口被点击时不改变
   前台窗口，于是 launcher 永远收不到 `WA_INACTIVE`，两者一起留在屏幕上清不掉。
   截图只截窗口本身，跑完要核对没有残留进程和窗口。

9. **不要从后台用 `--show` 往用户屏幕上丢窗口**。前台锁被拒时会在 25 次 × 80 毫秒重试后
   自行隐藏，用户看到的是闪一下，很难受。要测行为就用独立实例
   （`WINSHUNLITE_INSTANCE=dev`）加消息驱动。

10. **仓库是部分克隆（`blob:none`）**。推全量历史时 git 会一边从上游按需下载约 260 MB
    旧文件、一边打包上传，弱网下必然中断。要么先 `git fetch --refetch --no-filter` 补齐
    全部对象再推，要么以当前文件树作为快照起点。

## 四、实测数据（Windows 10 22H2，150% 缩放，2240×1400 桌面）

| 项目 | 数值 |
| --- | --- |
| 单次采样（冷启动，720×600 逻辑窗） | 30–35 ms |
| ├ 屏幕回读 | 16–33 ms（随桌面内容浮动） |
| ├ 降采样 / 上采样 | 各 7–9 ms |
| └ 两次模糊 + 白纱 | 3 ms + 0.5 ms |
| 全分辨率模糊（已否决） | 137–151 ms |
| 查询 300 条命中 | 68 ms |
| Release 可执行文件 | 3,144,192 字节 |

## 五、构建

```
. scripts\devshell.ps1
cmake --build build\lite --target WinShunLite --config Release
```

首次配置必须显式给 Release 和 Qt 路径，否则拿到的是缺 `Qt6Cored.dll` 的 Debug 版：

```
cmake -S . -B build/lite -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_PREFIX_PATH=D:\Qt\6.10.3\msvc2022_64
```

`build/` 里的第三方依赖（pdfium、onnxruntime、llama、libarchive、slanet）约 138 MB，
删了要重下，别随手清。

## 六、部署

```
schtasks /end /tn WinShunLite
copy build\lite\WinShunLite.exe D:\Wu\WinShunLite\
schtasks /run /tn WinShunLite
```

运行中的实例可能是提权进程（`ExecutablePath` 为空即是），`/end` 失败时按 PID 结束再覆盖。

## 七、开发期开关

默认全不设，行为与改版前逐字节一致：

- `WINSHUNLITE_INSTANCE=<tag>`：互斥名与管道名加后缀，用于隔离出第二个实例
- `WINSHUNLITE_HOME=<dir>`：数据目录
- `WINSHUNLITE_GLASS=0`：关闭材质，回纯色
- `WINSHUNLITE_GLASS_VEIL=0..100`：白纱厚度，默认 72

## 八、回滚

主题改造前的状态打了标签 `pre-theme-p4`，`git reset --hard pre-theme-p4` 即可回到改版前。

## 九、帮助页（后补）

原来两张卡一共 12 条，只覆盖最常用的几个键：翻页、区间选择、输入框编辑、类型语法全没写。
现在四张卡 23 条，按用途分组：

| 卡 | 内容 |
|---|---|
| 打开与操作 | Enter、双击、Ctrl+Enter、Ctrl+C、Ctrl+T、Ctrl+D |
| 浏览与选择 | ↑↓、PgUp/PgDn、Home/End、滚轮、单击、Esc |
| 输入框 | Ctrl+A、Ctrl+Z、Ctrl+X/V、Ctrl+←→、Tab、Ctrl+Tab |
| 搜索 | 直接输入、名称/类型、八组类型、内容模式、`?` |

加满之后内容高 786 逻辑 px，列表区上限 518，所以帮助页改成可滚动的：
`m_helpScroll` 偏移、只画落在视口里的卡、右侧一条 3px 滚动指示条（不溢出就不画）。
滚轮一格 72 px，↑↓ 一次两行，PgUp/PgDn 一屏，Home/End 到两端。

帮助态下 `setStatus` 直接丢弃外来状态：否则后台"索引就绪 · N 项"会把
"帮助 · 滚轮或 ↑↓ 翻看 · 继续输入返回搜索 · Esc 关闭"顶掉——这是实拍才发现的，
纯看代码看不出来。

滚动顺滑是用户点名的"最核心"问题，做了两件事，都不是调参数：

- 整页只画一次。`buildHelpPage()` 把四张卡烘到一张洋红打底的位图上，每帧
  `TransparentBlt` 切一段出来；尺寸/内容高/DPI 变了才重建。之前每帧重画
  4 张圆角卡 + 23 行 `DrawText`，UI 线程被填满。
- 后缓冲位图缓存。`paintBuffered` 原来每帧 `CreateCompatibleBitmap(1080x900)`，
  现在按尺寸复用，`hide()` 里随 `releasePaintSurface()` 释放，空闲不占内存。

滚轮增量按余数累加（触控板零碎增量不会被整除吞掉），动画 10ms 一帧、
每帧走剩余距离的 1/3、最小 1px。

## 十、偶发卡顿清零（后补）

用户的原话是"打字、滚帮助页时整机顿一下"，外部只量到 UI 线程不应答了 350–430 ms。
为此加了阶段计时探针 `src/lite/LiteProbe.h`（`WINSHUNLITE_PROBE=1` 才开，
写 `%TEMP%\winshunlite-probe-<pid>.log`），把结果到达、改高、重算阴影、重画、
Qt 事件派发分别计时，一次复现就能指认。

五处开销，全部是"每次都要付"的固定成本，不是参数调优：

| 位置 | 之前 | 之后 | 手段 |
|---|---|---|---|
| 字体 | `layout()` 每次 `DeleteObject` + 4×`CreateFontW` | 只在 `create()`/`WM_DPICHANGED` | `rebuildFonts()` |
| 阴影 | 50 万像素逐像素 `sqrt` ≈ 12 ms | 中间整行 `memcpy`、四角才用距离公式 | `ShadowShape` + 逐字节自检 |
| 行文本 | `DT_END_ELLIPSIS` 整串排两遍 | 量宽放得下就撤该 flag | `drawFittedText()` |
| 行图标 | `WM_PAINT` 内同步 `SHGetFileInfo`（8.8 ms，最坏 118 ms） | `peek()` 只查表，miss 入队，worker `WM_APP+3` 回来重画 | `IconCache::peek/request/run` |
| 空列表提示 | `DT_WORDBREAK` 每帧 13.4 ms | 按宽度折行一次，逐行 `DT_SINGLELINE` | `wrapHint()`/`paintHint()` |

呼出路径的抓屏也降级了一次：4 倍下采样 `HALFTONE` → `COLORONCOLOR`（26 → 18.5 ms），
回贴放大 9.7 → 1.6 ms，整段 38 → 24 ms。画面在 72% 白纱 + 两遍方框模糊之后看不出差别。

实测（3 轮 × 6 次呼出/输入/帮助/滚轮/Esc，`SendMessageTimeout(WM_NULL)` 打点）：
停顿中位数 0.2 ms、p90 0.3–3.8 ms、最坏 12.7–35.9 ms，**没有一次 ≥100 ms**；
此前最坏 430 ms。呼出整条路径 ~55 ms，其中抓屏 20 ms 是 GDI 读回屏的硬底。

量法本身的三个坑写在 `src/lite/PITFALLS.md`：`Scope` 默认只记 ≥5 ms 的段落
（拿它的 p50 当典型值会读错优先级）、日志耗时不能按字符串排序、
解析标签的正则不能用贪婪 `\S+`。

## 十一、搜索语法：空格定类型，斜杠定文件夹（后补）

引擎（wscore 的 `parseQuery`）本来就带全套语法，之前只有一层自己写的
"/类型" 后缀挡在前面，把这套语法里"斜杠 = 文件夹"的意思吃掉了：
`book/` 想找 Book 里的东西，却被读成"名字 book + 类型 ?"。改法是把类型
从斜杠挪到**空格后的最后一个词**，斜杠整块还给引擎。

| 写法 | 意思 |
|---|---|
| `报告 docx` | 名字含报告，只要 .docx |
| `报告 文档` | 只要"文档"这组类型（32 个扩展名） |
| `报告 pdf,docx` | 两种都要 |
| `文档` | 中文类型名单独出现：列出该组全部文件 |
| `book/` · `工作/abc/` · `/abc` | 这些文件夹里（引擎原生） |
| `book/ docx` | 两者叠加：Book 里的 .docx |
| `report final` | 两个词都要在名字里（不是类型） |
| `docx` 单独一个 | 还是在找名字含 docx 的文件，不是类型 |

判定一个词是不是类型，看的是一张表（`LiteQuery.cpp`）：八组类型的中文名/
英文关键字，加上它们覆盖的扩展名。表外的词一律当名字，所以 `报告 final`
不会被吃掉；表外的扩展名用 `ext:foobar`。

顺带把 `dongj/pdf` 的老写法留着（斜杠后是类型、且只有一个斜杠）。旧习惯
按下去突然变成"找文件夹"，比少一个功能更难受；而文件夹的写法永远以斜杠结
尾，两者不冲突。

引擎这一侧已经能用、无需改动的（逐条用 `--cli` 验过）：`ext:`、`size:`、
`dm:`、`!`、引号整句、`*`/`?` 通配、`regex:`、`fz:`、`a | b`、路径词
（`D:\Book\ 报告`）、拼音与简拼。

`?` 帮助页加了一张"搜索语法"卡（`kHelpText` 同级：`helpSections()`），
四张卡变五张，页面高度自动跟着条数走。

## 十二、点窗外留下的那块"玻璃"（后补）

现象：搜索框收起了，屏幕上还剩一块柔和的深色圆角色块，停下来看一两眼才没。

框其实是两个窗口：帧（`WinShunLiteFrame`）和它背后的阴影（`m_shadow`）。
两个窗口各自合成，谁先消失不受 `hide()` 里的代码顺序以外的任何东西保证。
用 `WM_CLOSE` → `hide()` 的确定性路径、10 ms 采样两个窗口的 `IsWindowVisible`
抓到了中间态：修前 172 ms 帧已不可见、192 ms 阴影才不可见——
那 20 ms 里屏幕上就只剩一块裸阴影，正是用户说的玻璃。

改了三处：

- `hide()` 先 `ShowWindow(m_shadow, SW_HIDE)` 再隐藏帧。帧还在的时候盖着阴影的
  位置，反过来先撤帧就必然露出一块裸阴影。
- 帧隐藏之后再加 60 ms 的一次性定时器（`kShadowSweepTimer`）：把被排队消息
  重新显示出来的阴影再收一次，同时把工作集回收挪到这里。
- `SetProcessWorkingSetSize(-1,-1)` 原来就在 `hide()` 里同步执行，几百毫秒的
  阻塞正好落在"点了窗外"这一刻，手感上就是"过一会才收干净"。挪到定时器里，
  且只在仍然隐藏时执行。

改后采样只剩两帧：`frame=True shadow=True` → `frame=False shadow=False`，
中间态消失。这条路是确定性的，不依赖前台窗口。

## 十三、类型条与上游那套提示（后补）

上游 WinShun 在输入框下面常驻一排类型格子，用户的验收口径是"他们有的我们
都要有，再加我们自己的写法"。

- 类型条：`不限 / 文件夹 / 文档 / 图片 / 视频 / 音频 / 压缩包 / 程序 / 电子书 / 代码`，
  高 `kTypeStripHeight`，结果区相应下移。格子宽度在 `layout()` 里量一次缓存
  （`layoutTypeChips`），绘制与点击共用同一份矩形。
- 选"文件夹"走引擎原生的 `Scope::Folders`，选某一类把该组的扩展名交给
  `Request::extensions`；内容搜索下同样的选择落到 `contentTypes`。
- 查询里写了类型（`报告 docx`、`documents: 报告`）时以查询为准，格子不动，
  徽章把两者都写出来，用户看得见谁在生效。
- `Ctrl+0` 回"不限"，`Ctrl+1` 选"文件夹"，`Ctrl+2…9` 依次选八组类型。
- 空结果的提示语里带上"Tab 换范围 · Ctrl+Tab 换排序 · Ctrl+1…9 换类型"；
  状态栏在有目录被索引跳过时补一句"`N 个排除目录没搜`"（数据来自
  `SearchEngine::nameLeftOut`），免得把"没搜"看成"没有"。
- 帮助页按上游的写法重排成 `移动 / 范围与筛选 / 打开与操作 / 输入框 / 窗口 /
  搜索 / 搜索语法` 七张卡，高度按条目数自动推；冒号语法、中文类型名、
  `Ctrl+R` 正则、类型条都写进去了。

开销：格子的文本与胶囊都在变更时重画，`WM_PAINT` 里只多十次 `DrawText`，
整窗重画仍是 5 ms 量级；呼出时多一次类型条的重绘，不引入新的抓屏或 shell 调用。
真正的成本只有一条——类型条占了 30 px，结果区少显示半行。

## 十四、真毛玻璃（DWM 实时背景材质）

窗口背景不再只有"抓屏烘一张位图"这一档，而是四档降级链，按机器能力从上往下取
第一个能用的：

| 档 | 条件 | 实现 |
|---|---|---|
| 1 系统材质 | Win11 22621+，DWM 合成开启 | `DWMWA_SYSTEMBACKDROP_TYPE` = `DWMSBT_TRANSIENTWINDOW` |
| 2 亚克力 | Win10 1803+，DWM 合成开启 | `SetWindowCompositionAttribute` + `ACCENT_ENABLE_ACRYLICBLURBEHIND` |
| 3 抓屏材质 | 以上都不行 | 抓四分之一屏、模糊两遍、盖一层白纱，再放大绘制 |
| 0 纯色 | 远控会话 / 无 DWM / 高对比度 / 用户关掉材质 | 原来的不透明底 |

- 版本判定用 `RtlGetVersion`（`GetVersionEx` 会被兼容层骗），阈值
  `kBuildWin10_1803 = 17134`、`kBuildWin11_22H2 = 22621`。
- 第 1、2 档是 DWM 直接在窗口底下合成，**绘制层必须交预乘 alpha**：GDI 写出来的
  alpha 是 0，`fixAlphaForMaterial` 把整块改成 `a = 255`、颜色不动（预乘下
  白纱本身已是不透明），只扫脏矩形，不全窗遍历。
- 上线 120 ms 自检（`kMaterialCheckTimer`）：抓一次屏幕和窗口比，全黑
  （`mean<12 && var<100`）或与背景平均差 `<8`（几乎全透）即判这一档不可用，
  连续两次就 `m_materialBanned = true`，本次运行不再尝试，回落到抓屏材质。
- `WM_DWMCOMPOSITIONCHANGED / WM_THEMECHANGED / WM_DISPLAYCHANGE /
  WM_WTSSESSION_CHANGE` 都会重探一次，远控进来就把材质摘掉，退出远控再装回来。
- 托盘右键多一项 `窗口材质：自动 / 磨砂 / 关闭`，存 `Window/BackdropMode`；
  "磨砂"强制走第 3 档，"关闭"走第 0 档，都给用户一条退路。
- 阴影跟着改：材质模式下窗口边缘若还是整块填满的方角阴影，会在窗口四周漏出
  四条硬边，所以 `ShadowShape::alpha()` 在 `d <= 0`（落在窗口内部）处直接返回 0，
  阴影成环。这一处改动同时覆盖快路径与 `fillShadowAlphaReference`，两条路径
  逐字节一致的老约束还在。

性能：材质模式下 `WM_PAINT` 只把缓存好的那张表面贴上去，`g_materialSurface`
（HDC/HBITMAP/像素指针）按尺寸复用，尺寸不变就不重建——早先每帧 `CreateDIBSection`
一张 1.7 MB 位图，1 ms 起步且不断抖动；材质装成功后立刻 `releaseBackdrop()`
把不再使用的烘屏位图放掉，省掉常驻的两三兆。整窗重画仍在 5 ms 量级，
探针标签沿用 `paint.*`，材质抓屏与模糊分别记 `glass.capture / glass.blur /
glass.upscale`。

一个必须知道的坑：**系统"透明效果"关掉时（`EnableTransparency = 0`），
`probeTier()` 返回 0，真材质永远不启用**，看起来像"功能没做"。这是有意的——
用户关掉透明效果就是不想看半透明。开发验证时设 `WINSHUNLITE_MATERIAL_FORCE=1`
可以跳过这道门槛（远控与无 DWM 仍然拒绝），配合 `WINSHUNLITE_MATERIAL_DEBUG=1`
把每次装/自检结果写进 `%TEMP%\winshunlite_material.log`。

## 十五、范围标签、排序条与起始列表（对标上游搜索界面）

上游的搜索界面有三处"选择器"，本次全部补齐：

**右上角范围标签**（对应 `ScopeTabs.qml`）：`全部 / 文件 / 内容` 贴在查询卡右侧，
查询卡把右端让给它们。`全部` 并入应用与系统设置页，`文件` 只留文件与文件夹，
`内容` 走内容扫描。选 `文件夹` 时 `文件` 会变成更小的 `文件夹`（宽度按"文件夹"
预留，不跳动）。`Tab / Shift+Tab` 在三个范围之间轮转。

**左下角排序条**（对应 `Footer.qml` 的 `Choices`）：空输入时是起始列表
`最近修改 / 最近打开`，有输入时是 `最匹配 / 最新 / 最早` 加一个 `更多 ▾`。
`更多` 弹出五项：名称、所在文件夹、类型、大的在前、小的在前；选中菜单项后
第四格直接显示该项短名（`文件夹`、`大在前` 这种），与上游一致。`Ctrl+S`
轮换全部八档排序，`Ctrl+Tab` 轮换类型条。

**起始列表**：空输入不再是白板。召唤时按 `最近修改`（索引里最新的文件）或
`最近打开`（自己记的打开历史，存 `Window/History`，上限 20 条，路径失效自动剔除）
各出一份清单；两枚芯片切换，选择存 `Window/StartList`。

三处都按"结果里没有就不画"的原则处理宽度：范围标签在卡片被挤到不足 200 px 时
整排不画（此时查询框优先），排序芯片在状态条里自左向右排，`更多` 的菜单底边
贴在状态条上沿、超出右缘自动左移。

## 十六、DPI：这一版之前整个窗口是被系统拉伸的

`main()` 现在第一件事是 `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)`
（老系统退到 `PER_MONITOR_AWARE`）。在此之前进程没有 manifest 也没有运行时声明，
Windows 按 96 DPI 程序对待它：窗口按 720×600 逻辑像素绘制，再被 DWM 放大 1.5 倍
贴到 1080×900 的物理窗口上——字形发虚、1 px 分隔线消失，鼠标坐标回来时还是
"逻辑像素"，于是自绘控件的命中判定和新画的芯片对不上（点 `更多` 时命中的是列表行）。

声明之后 `GetDpiForWindow` 返回 144，所有 `px()` 才真正生效于物理像素，字体按 144
重新建，窗口在 `create()` 里补一次 `SetWindowPos` 到 `px(kWindowWidth) × px(460)`。
改完文字是清晰的 1:1 渲染，`WM_DPICHANGED` 的既有处理（重设 `m_dpi`、重建字体、
按建议矩形重排）继续管跨屏移动。

截图脚本同理：PowerShell 进程不声明 DPI 感知时 `GetWindowRect` 给逻辑坐标、
`CopyFromScreen` 按物理像素抓，两张图对不上，抓到的永远是窗口左上角那一块。
`material-shot.ps1` 开头已经补上同一个声明。

## 十七、还没做

- 类型条上的每格计数（上游 chip 带数字），评估后先不做：每次结果变化要重算
  十组扩展名的命中数，代价换不来多少信息。
- 材质档在真·启用透明效果的系统上的观感复核（本机 `EnableTransparency = 0`，
  只能用强制开关验绘制路径，验不了 DWM 的最终合成效果）。
- 上游的范围标签是"文字 + 下划线"，这里是"药丸底"；类型条上游带图标、`不限`
  是一块实心方块。功能对齐了，视觉没有逐像素复刻。
- 上游 `更多` 里的"打开最多"（按打开次数）没有做：引擎的 `SortKey` 没有使用
  次数这一维，只在本地历史里能数，口径与索引不一致，宁缺勿滥。
- 上游"排除设置…"会打开设置界面改规则；这里没有设置界面，改成"排除规则…"
  打开帮助页末尾列出实际规则（见第十九节），只读、不可改。

## 十八、滚动：从"跳一格"到"挪像素"

滚轮原来一个格就是一次 `m_scroll += rowHeight/2*3`，然后整片列表重画，
体感是"一顿一顿地跳"，而且越快越糊。打开探针（`WINSHUNLITE_PROBE=1`）
量下来，问题是两条叠在一起：

- **一行文字约 1 ms**。144 DPI 下三行文本（名称、目录、内容片段）加上省略号
  判断，一屏十一行就是 11–13 ms，加上底图和状态条，一帧 16–25 ms。
  帧间隔 16 ms 时必然丢帧，看起来就是"卡"。
- **10 ms 的滚动计时器**。`WM_TIMER` 每 10 ms 来一次，一帧却要 16 ms，
  UI 线程被自己的动画挤满，滚轮消息排在后面，手感更糟。

改法三条：

1. 每个绘制段先看脏矩形：输入卡、类型条、状态条不在脏区里就整段跳过。
   滚动时脏区只有列表，这一条省掉 4–6 ms。
2. 定时器改 16 ms（60 Hz），`m_scrollTarget` 存目标、每个 tick 走差值的
   三分之一（至少 1 px），连打滚轮是连续滑动而不是逐格跳。
3. 滚动不再重画整列：缓冲位图里已经有这些行，用 `ScrollDC` 把像素整体挪
   `dy`，只重画"新露出来"的那条带（`ScrollDC` 回的 update 矩形），
   再把这条带的磨砂底图补回去。一帧从 12–16 ms 降到 2–3 ms，
   只画一行文字。

背景的归属也随之调整：列表区底图由 `paintResults` 自己画（先擦再画行），
外层 `paintBackground` 用 `ExcludeClipRect` 把列表区排除，否则位移后的
内容会被整块底图盖掉。帮助页是 keyed 透明贴图，必须留着底下那层底图，
所以只在非帮助模式下排除。

任何"内容变了"的场合（新结果、选中、悬停、改窗口大小）走
`invalidateResultsRegion()`，它把 `m_surfScroll` 置 -1，下一次必是整片重画；
只有滚动走 `invalidateListScroll()`，才允许位移。

测量注意：`material-shot.ps1 -Scroll` 发的是 PageDown，走的是
`ensureVisible`（直接落位、不经过缓动），测滚轮要用 `wheel-test.ps1`
发 `WM_MOUSEWHEEL`，否则会得出"一切正常"的假结论。

## 十九、空页面说真话：ⓘ、扫帚、排除目录

上游的空结果页不只说"没有找到"，还会补一句"索引没往这些地方看"，
并给出当场能做的两件事。这一批把这三个部件补齐。

**底栏右侧两个图标。** Segoe MDL2 Assets 里 `0xE946` 是 ⓘ、`0xEA99` 是扫帚
（`0xE894` 是"Clear"的叉号，别混用）。ⓘ 走的是同一张"?"帮助页，只是不用
敲问号（`LiteWindow::showHelp`）；扫帚清空 `Window/History` 里记的打开路径，
空输入时重新取一遍"最近打开"，状态条回一句"已清空打开历史"。

**排除目录横条。** 只在没有结果时出现，位置在换类型提示与键位行之间：
`WinSxS 等 9 个排除目录没搜` + `也搜这些` + `排除规则…`，一条 24 px 的
圆角条。计数不是从索引的回包里数出来的（`NameLeftOut::hiddenFolders` 数的是
"命中藏在被跳过目录里的条数"，语义不同），而是把 `liteRules` 里那九个系统
目录展开、取实际存在的个数：规则没生效的地方不该被说出来。

**也搜这些。** 走 `Request::walkFolders`——引擎里"按优先级在盘上走这几个
根"的那条路，边扫边用 `driveProgress` 报进度、`driveResults` 回行。不是
`NameSet::HiddenFolders`：那个是在索引里找"当年因为目录被跳过而没进索引的
条目"，走的是名字 lane，索引里没有的盘和目录它一样看不见。顺序上把小目录
（Temp、Prefetch、$WinREAgent）排在 WinSxS、DriverStore 前面，前几行来得早
一点；整轮走完 570k 项约一分钟，期间状态条一直显示"已看 N 项"，按 Esc
或重新输入即取消（新请求会让旧的走盘任务自己停）。

行不边扫边刷：`m_revealRows` 攒着，走完一次性上屏。否则列表每秒抖一次，
而且中途的 "N 个结果" 会误导。

**排除规则卡。** 帮助页的最后一张卡，由 `setExcludeRules` 把实际规则塞进
`g_excludeCard`（每行 `键\t值`，目录与名称两类），`helpSections()` 因此改成
按值返回：静态的四类键位卡 + 动态的这张。点"排除规则…"打开帮助页并直接
落到末尾（`showHelp(true)`），因为卡在最下面。


## 二十、类型条带数字、托盘图标、应用图标

**类型条带上的数字**。上游的类型条每个 chip 后面跟一个数，"点它会剩多少条"。
引擎本来就支持：`Request::countTypes`（每个类型一组扩展名）+ 名字搜索里的
`TypeTally`，在同一次扫描里按扩展名归类累加，扫完 `emit typeCounts(job.id, …)`
（`NameTypeCounts{all, folders, types[]}`）。所以不是"十组扩展名各扫一遍"。

- 窗口侧：`Chip` 多出 `count`/`countW`，`layoutTypeChips()` 量一遍名字、再按
  `m_fontSub` 量一遍数字，把数字的宽度算进 chip；`paintTypeStrip()` 名字居中在
  剩下的宽度里、数字右对齐小一号，激活态数字用 `kBadgeBg`。
- 应用侧：查询非空、不在 内容 模式时给 `request.countTypes` 填八组扩展名，
  `typeCounts` 信号回来后 `setTypeCounts()`。打字时**不清空**旧数字——
  清空会让整条 chip 每敲一个键就缩一下再长回来；旧数字站到新数字来为止，
  和列表里的行一样。切换 内容 / 清空输入才清。
- 一个坑（见 PITFALLS）：引擎在"这一轮没数成"（计数那一遍被下一次输入打断）
  时发的是**空** `types`，不是一组 0。当成 0 画就会出现"下面一列结果、
  上面一排 0"。现在空数组直接忽略。

**托盘：为什么"冒出好多同一个图标"**。`createTrayIcon()` 每个进程只
`NIM_ADD` 一次，`WM_DESTROY` 里 `NIM_DELETE`；正常退出不会留。留下的是
**被强杀的进程**：窗口被内核拆掉，shell 里的图标却留在自己的列表里，要等鼠标
划过托盘区或重启资源管理器才清。试过用 `NIF_GUID`（按实例名派生固定 GUID）来
"启动先把上一个清掉"，在 Windows 10 上不成立：shell 认的是 (hWnd, uID)，新进程
既删不掉死进程的那一格，同 GUID 的 ADD 还可能被拒——那会连图标都没有，比留一个
还糟。所以保留 (hWnd, uID)，把能控的控好：ADD 前先 DELETE 同一格（重复
`create()` 不会叠加）、`NIM_SETVERSION(NOTIFYICON_VERSION_4)`、菜单关掉后
`PostMessage(WM_NULL)`（不补这一下，下一次点托盘没反应）、回调同时认
`NIN_SELECT`（v4 下左键是这个，不是 `WM_LBUTTONUP`）。

**应用图标**。以前 lite 目标一个 `.rc` 都没编（`CMakeLists.txt` 里只有别的目标的
`WinShunMemReport.rc`），`ExtractIconW` 拿不到东西就退回 `IDI_APPLICATION`——
默认图标。现在：

- `resources/app-lite.ico`：16/20/24/32/40/48/64/128/256 九档，小尺寸是 32 位
  DIB、128 以上是 PNG。做法是圆角方块（#609CFF→#2856D6 斜向渐变 + 顶部一层
  渐隐高光）加白色圆头放大镜，不是拿位图缩放。
- `resources/winshunlite.rc`：`IDI_ICON1` + 版本块（`Win顺 Lite`、
  `CompanyName=HolyMelody`、`LegalCopyright = MIT · based on LingCore/WinShun`）。
- 窗口：`create()` 里 `WM_SETICON` 大/小两个（`LoadImageW(…, 101, …)`）。
  注意不能写在 `WM_CREATE`——那时 `GWLP_USERDATA` 还没指到自己，`self` 是空。
- 托盘：`appIcon(true)` 取同一枚 16 px，`LoadIconW` 的内存图标不用释放。

**Explorer 重启、以及托盘里那堆死图标**。用户看到的"冒出好多图标"不是代码重复
`NIM_ADD`：枚举托盘（`Shell_TrayWnd`/`NotifyIconOverflowWindow` → `SysPager` →
`ToolbarWindow32` 的 `TB_GETBUTTONTEXTW` 文本）数到 9–13 个同一句 tooltip，全是被
强杀的进程留下的死格子，而且不会自己衰减。按 `NIF_GUID` 派生固定 GUID 让新进程
去删旧格子在 Win10 19045 上不成立（见 `PITFALLS.md`），所以能做的是三件：

- 正常退出必 `NIM_DELETE`；同一格 `NIM_ADD` 前先 `NIM_DELETE`，重复 `create()`
  只替换不叠加；
- `NIM_SETVERSION` 到 4，回调认 `NIN_SELECT`/`NIN_KEYSELECT`/`WM_LBUTTONUP`/
  `WM_CONTEXTMENU`，菜单关掉后补一个 `PostMessageW(WM_NULL)`（不补下一次点托盘
  没反应）；
- 响应 `RegisterWindowMessageW(L"TaskbarCreated")`：Explorer 重启会清空所有
  `NOTIFYICON` 注册，不响应就"图标消失到下次启动"。收到后清空 `m_tray` 再
  `createTrayIcon()` 一次。这条也是清死图标的安全前提——只有能自愈，才敢重启
  Explorer。

已有死图标由 shell 清：鼠标划过托盘一次，或重启 Explorer。


## 二十一、「打开最多」、类型条图标与计数

上游的「打开最多」不是引擎的排序维度：`SortKey` 里没有使用次数，`Launcher.cpp`
把 `m_history->counts()` 塞进 `request.historyAffinity`，再在 `showRows` 里按各自
的 count 重排。这里照同一条路走，索引与快照格式完全不动。

- `LiteApp` 持有一份 `ws::History`（`dataDir()/history.txt`，容量 500），启动时
  `load()`，并把旧 `settings.history()` 一次性迁进去（倒序 `record`，`last` 用
  `now - index`）。`settings` 里的那份继续同步写，只为回退时还有得读。
- `submitSearch` 把 `historyPaths()` 交给 `request.history`；结果回来后若当前排序
  是「打开最多」，`reorderByOpenCount` 先给每行算一次 count 存成 vector，再
  `stable_sort`——排序会移动元素，指向 `SearchResult` 的指针会失效。
- 菜单末位加「打开最多」，`kSortModes` 从 8 项变 9 项，`kMoreSorts` 随之变 6。
- 语义边界：只覆盖"从本程序打开过"的路径，不做全盘热度——全盘热度要进索引
  （+10 MB 内存、+3–5 MB 文件、快照版本 +1 与迁移），不值。

**类型条 chip**：结构照上游 `TypeStrip.qml`（图标 14 px + 名字 + 淡色计数药丸）。
图标是 `Segoe MDL2 Assets` 的字形，按关键字映射（文件夹 E8B7、文档 E8A5、图片
EB9F、视频 E714、音频 E8D6、压缩包 E7B8、程序 E756、电子书 E82D、代码 E943），
「不限」用实心圆角方块。计数药丸用 `mixColor(底色, 字色, 6% / 12%)` 近似上游的
alpha 0.06/0.12；数字为 0 时药丸更淡。

窗口窄到放不下时不再丢计数（丢过一次，数字全没了），改成整条可以横向滚：内容宽
记在 `m_stripContentW`，滚轮移 `m_stripShift` 并夹在 `0..内容宽-可视宽`，
`paintTypeStrip` 先 `IntersectClipRect` 再左移绘制，`typeChipAt` 命中测试同步减去
位移。滚轮在类型条上时只滚类型条，列表不动。

**修正：菜单点开不出现。** `paintSortMenu()` 原先收在 `paintStatus()` 末尾。
菜单盖在列表上，而打开菜单只失效菜单矩形，那段矩形不与状态条相交，`paintStatus()`
不会被调用，于是点「更多」毫无反应。现在两个绘制分支都在最后单独画菜单：列表、
类型条、状态条都画完之后，再叠菜单。同一处修正也顺带解决"菜单被行重绘擦掉"。

## 二十二、结果行的操作：菜单、复制文件、提权、拖出

上游那套"打开第几项 / 复制文件 / 管理员运行"补齐了，入口是三个键加一个右键菜单，全部复用已有的动作，没有第二套行为。

- **右键菜单**：`WM_RBUTTONUP` 落在某一行上就选中它并弹菜单——打开 / 打开所在文件夹 / 以管理员身份运行 / 复制路径 / 复制文件 / 删除（回收站）。菜单项编号直接对上已有的动作，所以键盘和菜单永远走同一条路。
- **Ctrl+Shift+C 复制文件本体**：`CF_HDROP`（`DROPFILES` 头 + 双 `\0` 结尾的宽路径），粘到资源管理器是复制，粘到邮件/微信是附件。`Ctrl+C` 仍然是复制路径。
- **Ctrl+Shift+Enter 管理员运行**：`ShellExecuteExW` 的 `runas`，UAC 拒绝按错误码 1223 报在状态条里，窗口不关。
- **Alt+1…9 打开第 N 项**：`Ctrl+1…9` 已经是类型条的，所以"数到第几行"搬到 Alt。走 `WM_SYSKEYDOWN`，用 lParam 的第 29 位（ALT 上下文码）判定，Alt+F4、Alt+Space 等照旧交给系统。
- **拖出去**：按住某一行移动超过系统拖拽阈值（`SM_CXDRAG`/`SM_CYDRAG`）才起拖，走 `SHParseDisplayName` + `SHBindToParent` 拿 `IDataObject`，再 `SHDoDragDrop`——数据对象由 shell 自己造，目标拿到的东西和从资源管理器拖过去完全一样。没超过阈值就还是普通单击，选中行为不变。

**顺带修掉的**：点窗外收起的看门狗原先把"前台不是本窗口"一律当成用户走开，而右键菜单是另一个窗口，于是菜单一弹出窗口就收起。现在判定改成"前台是不是本进程的窗口"，鼠标判据也认本进程窗口，菜单和它上面的点击都算"在里面"。


## 二十三、预览面板（Alt+P）

上游没有预览。这里补一个，但只补交互，不补"每种格式自带查看器"那套架构
（那等于给每种文件写一个渲染器，且各家查看器的许可证并不都比 MIT 宽松）。

- **键位**：`Alt+P` 开、再按关，`Esc` 也关，`Enter` 直接打开文件。空格在这个程序里
  用不了——焦点永远在输入框，空格是输入的一部分。
- **形态**：结果区右侧的浮层卡片，不改窗口尺寸、不动材质与阴影。鼠标落在卡片上
  不选中底下的行、不弹底下行的菜单、不点亮悬停；点卡片以外仍然照旧收起窗口。
  选中行变化时卡片跟着换内容，所以上下键就是在翻看。
- **三路加载**（`LitePreview`，独立工作线程）：
  - 文本：读上限 192 KB，BOM 判 UTF-8/UTF-16LE，UTF-8 严格解码失败退 `CP_ACP`
    （GBK 走这条），控制字节超过 3% 判二进制；`tidyText` 统一换行、Tab 展开、去掉
    其余控制符，上限 6000 行。
  - 图片：WIC 解码第一帧，按面板能显示的尺寸等比缩放（`Fant`），转
    `32bppPBGRA` 后落到 `CreateDIBSection`（负高度=自上而下）。一张 6000 px 的
    照片不该变成 144 MB 的表面。
  - 其它（Office/PDF/视频/图标）：`IShellItemImageFactory::GetImage`，宿主在
    `prevhost.exe`，解析崩了不碰 UI 线程。
- **线程与作废**：单工作线程 + 条件变量，永远只算最新一次请求；每次请求带一个
  生成号，回来的结果号对不上就地丢弃并释放位图。切行时旧请求自然被新请求顶掉，
  不等它跑完。
- **降级如实说**：没有预览组件就写"这台机器没有它的预览组件"；云端占位的文件
  （`0x80070005`）写"文件还在云端，本机读不到"；组件返回一张全白的页
  （没有 Office 时 Word 的处理程序会这样）写"预览组件给了一张空白页"；图片
  解不开写"这个图片解不开"。设 `WINSHUNLITE_PREVIEW_DEBUG=1` 时改印十六进制错误码。
- **成本**（同一台机器实测，测试实例带开发索引）：打开一次预览 `WS +4~6 MB`、
  一次性 `CPU +78~125 ms`，空闲 5 s 为 0 ms。文本与缩略图只留一张位图；图片按
  显示尺寸解码。
- **绘制**：卡片先用背景刷擦掉底下的行再画圆角矩形，否则行会从圆角与边缘透出来；
  正文区一律 `IntersectClipRect` 到正文矩形，滚动的半行被裁在分隔线，不会盖住
  文件名。
- 帮助页新增「预览」一卡，六行：`Alt+P`、`Esc`、`↑↓`、`滚轮`、`文字·图片`、
  `Office·PDF·视频`。

## 二十四、设置页（Ctrl+,）

设置不是第二个窗口。程序只有一个 `WinShunLiteFrame`，帮助页（`?`）已经确立了做法：
在结果区的矩形里画一页面的内容，bake 成一张带键色的位图，`TransparentBlt` 一次贴出。
设置页沿用同一条路（`m_settingsMode` + `m_settingsPageDc`），代价是零个新 HWND、零套新
布局，Esc 关页时行数据仍在那儿，不必重新搜索。

**页面结构**（三张卡，几何只在 `settingsGeom(HDC, dpi, pageW)` 一处给出，绘制与命中测试
共用同一份，改一处不会出现"看着在这里、点着在那儿"）：

- 窗口材质：三枚 chip（自动 / 磨砂 / 关闭）+ 一行随选择变化的说明。选中的 chip 用
  `kCaret` 描边与字色，其余用编辑框边线色。
- 预览：左名 `Alt+P 预览选中的文件`，右侧 44×24 药丸开关，状态字 开 / 关，说明行随状态
  换（关掉后写"Alt+P 不响应，列表只剩文件名"）。
- 存放位置：索引目录、数据目录两行路径（`DT_PATH_ELLIPSIS`，中间省略），各自一个"打开"
  链接，第三行版本 `WinShunLite 0.79.0 · 上游 WinShun · MIT`。

**交互接线**

- `Ctrl+,`（`VK_OEM_COMMA` + `GetKeyState(VK_CONTROL)`）开 / 关；同一个动作还有
  `WM_APP+9` 一条消息入口，托盘菜单「设置…」与截图脚本都走它——组合键读的是
  `GetKeyState`，只认真实键盘，脚本注入不进来。
- Esc 的优先级：先关预览卡，再关设置页，最后才收起窗口。
- 在输入框里打字会先把设置页关掉（`submitQuery()` 开头 `closeSettings()`），不出现
  "字打到列表后面"的怪状态。
- 设置模式下滚轮与悬停行都不作用：页面不滚动，行也不该亮。
- 状态条在设置模式里忽略外部状态，只写 `设置 · 改了就生效 · Esc 关闭`。
- 每张卡的点击都落在 `m_setChips / m_setSwitch / m_setOpenIndex / m_setOpenData`
  这四个矩形上，先按矩形判命中再改值，改完释放页面缓存并只重画结果区。

**材质即时切换的边界**：窗口可见时不能重新抓屏（会把自己抓进去），所以 chip 只改模式并
落盘、释放旧的磨砂位图，自动模式顺手试一次 DWM 真材质；真正的抓屏留到下次呼出。页面上
的说明行也如实写"换壁纸要重新呼出"。

**页面底色**：贴图前先用背景刷把页面矩形铺一遍。页面不是透镜，卡片之间的缝必须读作窗口
自己的底色；不铺的时候缝里露出的是没画过的缓冲，在这些机器上就是一条条黑缝（详见
`PITFALLS.md` 第 19 条）。

**成本**（同一台机器实测，测试实例带开发索引，窗口 1044×552）：打开一次设置页
`WS 151 → 150 MB`（页面位图约 2.3 MB，落在已有余量里，没有净增长），一次性
`CPU +31 ms`；页面开着空闲 3 s 为 `0 ms`。页面位图只在打开与尺寸变化时重建，滚动与
重画都是一次 `BitBlt` + 一次 `TransparentBlt`。

帮助页同步补两行：预览卡加 `Ctrl+, 预览开关`，窗口卡加 `Ctrl+,` 一条指向设置页。
