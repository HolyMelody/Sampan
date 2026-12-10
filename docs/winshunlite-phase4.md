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

## 十、还没做

- 真毛玻璃（DWM 实时背景材质）：四档降级链、上线自检、粘性降级、用户总闸，
  以及必须先做的阴影环化与圆角处理
