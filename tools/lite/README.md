# tools/lite — 改 Lite 版界面时用的探针

都是开发期工具，不参与构建。全部只在 **dev 实例**上用，别对正在用的生产实例动手。

## 先决条件

这个 PowerShell 宿主的 PATH 被剥过（`System32`、`Windows`、`Git` 都不在），
`scripts/devshell.ps1` 因此拿不到 Windows SDK，编译会报
`fatal error C1083: 无法打开包括文件: "stddef.h"`。每个新 shell 先补：

```powershell
$env:PATH = "C:\Windows\System32;C:\Windows;C:\Windows\System32\Wbem;C:\Program Files\Git\cmd;" + $env:PATH
```

dev 实例的开关（不设就是生产实例，两个进程互不干扰，各有自己的索引目录）：

```powershell
$env:WINSHUNLITE_INSTANCE = 'dev'
$env:WINSHUNLITE_HOME     = 'D:\Book\_tmp\WinShunLite-devhome'
$env:PATH = "D:\Qt\6.10.3\msvc2022_64\bin;" + $env:PATH
```

## shot.ps1 — 拍一张

把窗口唤到前台，立刻抓图，再把前台还给原来那个窗口（窗口于是自己收起来）。

```powershell
.\shot.ps1 -Out D:\tmp\shot.png -ProcessId 1234 -Margin 20 [-Query "win"]
```

- `-Out` **必须给绝对路径**：脚本内部用 .NET 存图，走的是进程工作目录，
  相对路径会落在意料之外的地方（曾经掉进仓库根目录）。
- `-Query` 先灌一段查询再拍，省一次 drive。
- `-Stays` 不还前台，窗口留着——只在你要手动接着操作时用。

## drive.ps1 — 往框里打字

直接往 frame 窗口投 `WM_CHAR`，不抢前台，也不依赖当前焦点在哪。

```powershell
.\drive.ps1 -ProcessId 1234 -Text '?' -DelayMs 100
```

自绘输入框之后，字符必须打到 frame 上（以前的 EDIT 子窗口已经不存在）。

## smoke.ps1 — 一次拍三态

空态 / 查询命中 / 帮助页，一条命令出三张，用来做改动前后的肉眼对比。

## probe-sampling.ps1 — 量唤出耗时

反复"隐藏→唤出"，读进程内的采样耗时（材质抓屏那一段）。改材质前后各跑一次，
对比 30ms 上下的那个数。注意它会刻意隐藏窗口，别在用户正在用的实例上跑。

## bench-backdrop.cpp — 抓屏链路基准

独立小程序，把屏幕回读的几种写法拉到同一张表里比：`BitBlt(screen)`、
`BitBlt(desktop)`、`StretchBlt` 直接缩到 1/4、`CAPTUREBLT` 开关、全分辨率模糊。
结论留在 `docs/winshunlite-phase4.md`：屏幕回读是硬底线，`CAPTUREBLT` 多耗约 25 ms，
全分辨率模糊 137–151 ms 已否决，改成直接 `StretchBlt` 到 1/4 后冷启动降到 30–47 ms。

重编（先 `devshell.ps1`）：

```powershell
cl /nologo /std:c++17 /O2 /EHsc /DNOMINMAX bench-backdrop.cpp /Fe:bench.exe /link user32.lib gdi32.lib
```
