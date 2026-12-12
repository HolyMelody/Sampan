# fzs（飞舟系统）

只读的系统信息 CLI。一次调用一条命令，向 stdout 打印一行 JSON（NDJSON），供 AI 助手直接解析。
不常驻、不做服务、不写任何文件；拿不到的数据一律给 `null`，不编数字。

产物是单独的 `fzs.exe`：C++17 + 纯 Win32/COM，静态 CRT（`/MT`），除系统 DLL 外没有任何依赖。

## 构建

```bat
cmake -S tools\fzs -B tools\fzs\build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build tools\fzs\build
```

`tools\fzs` 是独立工程：不挂到根 CMakeLists，也不读主仓库的 cmake 模块。
本机需要 VS2022 + CMake + Ninja；MSVC 环境变量由主仓库的 `scripts\devshell.ps1` 引入
（`cd` 到主仓库根后先 `. .\scripts\devshell.ps1`，再跑上面两行）。

编译选项：`/O2 /LTCG /utf-8 /W4`，`/W4` 下零警告。

## 输出契约

- stdout 只有 JSON，一行一个响应；日志和错误提示只走 stderr。
- UTF-8 无 BOM，中文不转成 `\uXXXX`。
- 每个响应必带 `ok`；失败形如 `{"ok":false,"error":"需要管理员权限","code":"need_admin"}`。
- 成功响应末尾带 `ms`（本次调用耗时，整数毫秒，QPC 计时）。
- 时间一律 Unix 秒（整数），大小一律字节（整数），CPU 占用是 0–100 的一位小数。
- 列表型输出固定三段：`total`（满足过滤条件的真实条数）、`returned`（本次返回条数）、`items`。

退出码：

| 退出码 | 含义 |
| --- | --- |
| 0 | 成功 |
| 1 | 参数错误（`code:"bad_arg"`） |
| 2 | 运行时错误（`code:"runtime_error"`） |
| 3 | 需要管理员权限（`code:"need_admin"`） |

## 全局参数

每个子命令都接受：

| 参数 | 说明 |
| --- | --- |
| `--limit N` | 最多返回多少条，默认 100。取值 1–5000，超出范围直接报 `bad_arg`，不做静默截断 |
| `--fields a,b,c` | 只输出这些字段。只裁记录字段，不动信封键（`ok`/`ms`/`total`/`returned`/`items`） |
| `--timeout MS` | 内部超时，默认 3000。`startup` / `tasks` 超时会额外带 `"truncated":true` |
| `--pretty` | 缩进 JSON，仅供人看；也接受 `--pretty 0` / `--pretty 1` |

`procs` 另有 `--sort cpu\|mem\|name`（默认 `cpu`）和 `--filter 名字子串`；
`services` 另有 `--state running\|stopped\|all`（默认 `all`）。

`--fields` 裁到一条记录不留任何字段时，该记录会变成 `{}`（`disks` 的 `physical` 常见），这是裁剪的正常结果，不是缺数据。

## 子命令

下面每个样例都是本机真跑出来的原样输出（机器：i5-11300H / 16 GB / Win10 19045 / 4 核 8 线程）。
样例里的进程数、剩余空间、内存占用会随机器状态变化。

### fzs version

```bat
fzs version
```

```json
{"ok":true,"name":"fzs","version":"0.1.0","build":"2026-12-12","arch":"x64","ms":0}
```

### fzs sys

整机概况，一个对象（不是列表）。数据源：`RtlGetVersion`（ntdll，不读注册表 `CurrentVersion` 那种兼容性谎话）、`GlobalMemoryStatusEx`、`GetTickCount64`、`GetLogicalProcessorInformationEx`、`GetActiveProcessorCount`、`DXGI`、`HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\0`。

```bat
fzs sys --fields os_name,os_build,arch,cpu_cores_physical,cpu_cores_logical,mem_total,mem_used_pct,gpu_name
```

```json
{"ok":true,"os_name":"Windows 10 家庭中文版","os_build":19045,"arch":"x64","cpu_cores_physical":4,"cpu_cores_logical":8,"mem_total":16952647680,"mem_used_pct":84.1,"gpu_name":"Intel(R) Iris(R) Xe Graphics","ms":18}
```

全部字段：`computer_name` / `os_name` / `os_version` / `os_build` / `arch` / `boot_time` / `uptime_sec` / `cpu_name` / `cpu_cores_physical` / `cpu_cores_logical` / `cpu_mhz` / `mem_total` / `mem_available` / `mem_used_pct` / `pagefile_total` / `pagefile_used` / `gpu_name`。
`pagefile_*` 由 `GetPerformanceInfo` 的提交量推算（含物理内存），不是“页面文件文件大小”。`gpu_name` 取 DXGI 第一块非软件适配器，拿不到给 `null`。

### fzs disks

卷（`volumes`）与物理盘（`physical`）两组。卷走 `GetLogicalDriveStringsW` + `GetDriveTypeW` + `GetVolumeInformationW` + `GetDiskFreeSpaceExW`；物理盘走 `\\.\PhysicalDriveN` + `IOCTL_STORAGE_QUERY_PROPERTY`。

```bat
fzs disks --fields letter,label,free,used_pct
```

```json
{"ok":true,"volumes":[{"letter":"C:","label":"Windows-SSD","free":37867335680,"used_pct":82.6},{"letter":"D:","label":"Data","free":33176088576,"used_pct":65.1},{"letter":"E:","label":"西涌客栈E","free":41240526848,"used_pct":79.1}],"physical":[{}],"ms":6}
```

物理盘字段：`index` / `model` / `size` / `interface`（`NVMe`/`SATA`/`USB`/`other`）/ `health`（`ok`/`warning`/`fail`/`unknown`）/ `temp_c`。
非管理员打不开物理盘的读句柄，会退到零访问句柄：型号和容量还能拿到（容量走 `IOCTL_DISK_GET_DRIVE_GEOMETRY_EX`），`health` 与 `temp_c` 拿不到，给 `unknown` / `null`。SATA 的温度一律 `null`（需要 ATA 直通，本工具不做）。

### fzs procs

```bat
fzs procs --limit 1 --sort cpu
```

```json
{"ok":true,"total":304,"returned":1,"items":[{"pid":11428,"ppid":4208,"name":"Doubao.exe","path":"E:\\app\\Doubao\\app\\Doubao.exe","mem_bytes":222580736,"cpu_pct":13.0,"threads":79,"handles":3583,"started":1796904421,"session":1,"user":"LAPTOP-UC93AMMR\\xyh"}],"ms":222}
```

`cpu_pct` 是两次采样（间隔 200 ms，分母用 `GetSystemTimes` 的整机增量）算出来的**整机占比**，不是任务管理器“按单核归一”的口径。受保护进程只能拿到受限句柄，`mem_bytes` / `handles` 会给 `null`；路径和时间仍然有。`--filter` 只匹配进程名子串（不区分大小写），`total` 是过滤后的条数。

### fzs services

```bat
fzs services --state running --limit 1
```

```json
{"ok":true,"total":123,"returned":1,"items":[{"name":"Appinfo","display":"Application Information","state":"running","start_type":"demand","pid":8248,"path":"C:\\windows\\system32\\svchost.exe -k netsvcs -p","account":"LocalSystem"}],"ms":5}
```

`state` 取 `running`/`stopped`/`paused`/`start_pending`/`stop_pending`/`unknown`；`start_type` 取 `boot`/`system`/`auto`/`demand`/`disabled`。停止的服务 `pid` 为 `null`。枚举缓冲区不足时按需翻倍重试，不会截断。

### fzs startup

回答“为什么开机会自己冒东西”。四类来源合并，每条带 `source`。

```bat
fzs startup --limit 2
```

```json
{"ok":true,"total":71,"returned":2,"items":[{"source":"hkcu-run","name":"AltairAppStore","command":"\"E:\\app\\Altair App Store\\altair.exe\"","enabled":true,"publisher":null},{"source":"hkcu-run","name":"ClashOfRust","command":"\"E:\\app\\Clash of Rust\\clash-of-rust.exe\"","enabled":true,"publisher":"Clash of Rust contributors"}],"ms":497}
```

`source` 取值：`hkcu-run` / `hklm-run` / `hkcu-runonce` / `hklm-runonce` / `startup-folder` / `common-startup-folder` / `task-logon` / `task-boot`。

- 注册表读四个 Run/RunOnce 键，另外补读 `HKLM\SOFTWARE\WOW6432Node\...\Run` 与 `RunOnce`（32 位程序的自启项常落在这里），归到 `hklm-run` / `hklm-runonce`。
- 启动文件夹用 `SHGetKnownFolderPath(FOLDERID_Startup / FOLDERID_CommonStartup)`，`.lnk` 用 `IShellLink` 解析目标与参数；解析不了的（UWP 的 `ms-*` 链接等）保留 `.lnk` 自身路径。
- `enabled` 取 Explorer 的 `StartupApproved` 记录（首字节最低位为 1 表示被用户禁用），没有记录就算启用；计划任务则读任务 XML 里的 `<Enabled>`。
- 计划任务只看触发器含 `<BootTrigger>` / `<LogonTrigger>` 的，命令行从 XML 的 `<Command>` / `<Arguments>` 里取。动作是 ComHandler（如 .NET NGEN）的任务没有命令行，`command` 给 `null`。
- `publisher` 来自 exe 的版本资源；文件没有 CompanyName 就是 `null`。
- 计划任务部分失败不影响整条命令：仍返回 `ok:true`，另给 `tasks_error`。

### fzs soft

```bat
fzs soft --limit 1
```

```json
{"ok":true,"total":115,"returned":1,"items":[{"name":"7-Zip 21.03 beta (x64)","version":"21.03 beta","publisher":"Igor Pavlov","install_date":null,"install_location":"C:\\Program Files\\7-Zip\\","uninstall_string":"\"C:\\Program Files\\7-Zip\\Uninstall.exe\"","scope":"machine","arch":"x64"}],"ms":148}
```

只读三处 Uninstall 键（HKLM 64 位、HKLM\WOW6432Node、HKCU），只取有 `DisplayName` 的，跳过 `SystemComponent=1` 与带 `ParentKeyName` 的补丁记录。**没有用 WMI 的 `Win32_Product`**——那玩意会触发 MSI 重配置，几十秒起步。

### fzs net

```bat
fzs net --limit 1
```

```json
{"ok":true,"total":310,"returned":1,"items":[{"proto":"tcp","local_addr":"0.0.0.0","local_port":135,"remote_addr":"0.0.0.0","remote_port":null,"state":"listen","pid":1492,"process":"svchost.exe"}],"ms":27}
```

`GetExtendedTcpTable` / `GetExtendedUdpTable` 四张表（IPv4/IPv6 × TCP/UDP）。默认只留 `listen` 和 `established`，跳过 `time_wait` 之类的噪声。UDP 没有连接状态，统一记 `listen`。`process` 由 PID 反查进程名，查不到给 `null`。

### fzs tasks

计划任务全量（不只自启项）。

```bat
fzs tasks --limit 1
```

```json
{"ok":true,"total":187,"returned":1,"items":[{"name":"S-1-5-21-2958794054-2723366691-2579871899-1001","path":"\\Agent Activation Runtime\\S-1-5-21-2958794054-2723366691-2579871899-1001","state":"disabled","last_run":1640515604,"next_run":null,"last_result":0,"author":"Microsoft Corporation"}],"ms":286}
```

`state` 取 `ready`/`running`/`queued`/`disabled`/`unknown`。`last_run` / `next_run` 是 COM 的 DATE 换算成 Unix 秒，从未运行过或没有下次运行时间给 `null`。`last_result` 是 Win32 错误码原样（如 `1073807364` = `0x40010004`）。
枚举走并行（多线程各自认领文件夹），运行态字段只对要输出的前 `limit` 条取，避免 187 个任务 × 5 次跨进程调用把命令拖成几秒。

### fzs accounts

```bat
fzs accounts --limit 1
```

```json
{"ok":true,"total":8,"returned":1,"items":[{"name":"Administrator","full_name":null,"disabled":false,"last_logon":1697554225,"is_admin":true}],"administrators":["Administrator","xyh"],"ms":20}
```

`NetUserEnum`（含普通账户）+ `NetLocalGroupGetMembers`。管理员组名不写死 `Administrators`：用熟知 SID `S-1-5-32-544` 反查出本机语言下的组名。`is_admin` 在成员表取不到时给 `null`，不猜。

### fzs shares

```bat
fzs shares --limit 1
```

```json
{"ok":true,"total":5,"returned":1,"items":[{"name":"ADMIN$","path":"C:\\windows","remark":"远程管理","type":"disk"}],"ms":159}
```

`type` 取 `disk`/`print`/`device`/`ipc`/`special`。`NetShareEnum` 先试 level 2（带 remark），不行退 level 1。`IPC$` 没有路径，`path` 给 `null`。

### fzs env

```bat
fzs env --limit 1
```

```json
{"ok":true,"total":89,"returned":1,"items":[{"scope":"machine","name":"APPCODE_VM_OPTIONS","value":"E:\\app\\JetBrains\\PyCharm 2023.2.1\\jetbra\\vmoptions\\appcode.vmoptions"}],"ms":34}
```

读注册表 `HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment` 与 `HKCU\Environment`，两层都列（重名会出现两条，靠 `scope` 区分）。**不读当前进程的环境块**，那样分不清层次。`value` 是注册表原文，`REG_EXPAND_SZ` 不展开，调用方自己按 `%VAR%` 展开。

### fzs selftest

把上面 12 个子命令各跑一遍（`procs` 传 `--limit 5`），校验：输出是合法 JSON 且 `ok:true`（`need_admin` 算通过）、`total >= returned`、`returned == items 长度`、不崩溃不卡住。

```bat
fzs selftest
```

```json
{"ok":true,"passed":12,"failed":0,"results":[{"cmd":"version","ok":true,"ms":0},{"cmd":"sys","ok":true,"ms":22},{"cmd":"disks","ok":true,"ms":6},{"cmd":"procs","ok":true,"ms":233},{"cmd":"services","ok":true,"ms":141},{"cmd":"startup","ok":true,"ms":536},{"cmd":"soft","ok":true,"ms":154},{"cmd":"net","ok":true,"ms":36},{"cmd":"tasks","ok":true,"ms":709},{"cmd":"accounts","ok":true,"ms":21},{"cmd":"shares","ok":true,"ms":3},{"cmd":"env","ok":true,"ms":2}],"ms":3591}
```

子命令用 `CreateProcessW` + 管道重新拉起自身（不是线程里递归调用，避免全局状态串味）。任一子命令失败则整体 `ok:false` + `code:"selftest_failed"`，退出码 2，并保留 `passed`/`failed`/`results` 明细。

## 权限要求

本机（`xyh`，非管理员）实测：**所有子命令都返回 `ok:true`**，没有任何一条走 `need_admin`。差别只在“字段完整度”：

| 子命令 | 非管理员能不能出数据 | 非管理员缺什么 |
| --- | --- | --- |
| version / sys / services / startup / soft / net / tasks / accounts / shares / env | 完整 | 无 |
| disks | 卷完整 | 物理盘 `health` = `unknown`，`temp_c` = `null`（`SMART` 需要管理员） |
| procs | 基本完整 | 受保护/其他用户的进程 `mem_bytes`、`handles` 为 `null`；`path`、`started`、`user` 仍可拿 |
| tasks | 完整 | 个别受保护任务的 `author` 为 `null` |

以管理员运行时，`disks` 的 `health` 会变成真实的 `ok`/`warning`/`fail`，NVMe 盘还能出 `temp_c`。

## 实测耗时

采集时间 2026-12-12，同一台机器（**i5-11300H / 16 GB 内存 / Windows 10 家庭中文版 19045 / 4 核 8 线程 / SATA-SSD 系统盘 + NVMe**）。
采集时系统 CPU 负载 63%（本机有别的程序在跑），所以数字偏保守；每条命令跑 5 次，取中位数：

| 子命令 | 实测中位 | 预算 | 结论 |
| --- | --- | --- | --- |
| version | 0 ms | < 10 ms | 达标 |
| sys | 19 ms | < 50 ms | 达标 |
| disks | 5 ms | < 150 ms | 达标（不含 SMART） |
| procs | 229 ms | < 250 ms | 达标（含 200 ms 采样窗口） |
| services | 126 ms | < 200 ms | 达标 |
| startup | 469 ms | < 400 ms | **超 69 ms** |
| soft | 119 ms | < 300 ms | 达标 |
| net | 24 ms | < 150 ms | 达标 |
| tasks | 632 ms | < 400 ms | **超 232 ms** |
| accounts | 24 ms | < 150 ms | 达标 |
| shares | 7 ms | < 100 ms | 达标 |
| env | 2 ms | < 30 ms | 达标 |
| selftest | 3591 ms（12 个子命令串起来） | — | 全绿 |

`startup` 与 `tasks` 超预算的原因写在“已知限制”里：计划任务每个文件夹至少两次跨进程调用，本机实测每次 15–20 ms，40 个文件夹单线程就要 1.5 s 以上。现在的做法是多线程分folder并行 + 取 XML 文本代替加载 `ITaskDefinition` 对象图，已经把 `startup` 从 10.5 s 压到 0.5 s、`tasks` 从 1.6 s 压到 0.6 s；再往下压只能改数据源（比如直读任务 XML 文件，但非管理员列不出 `C:\Windows\System32\Tasks` 目录内容）。

## 体积与其他实测

| 项目 | 实测 |
| --- | --- |
| `fzs.exe` 体积 | 480,256 字节（0.46 MiB） |
| 依赖 | 只有系统 DLL：ADVAPI32 / NETAPI32 / SHELL32 / ole32 / OLEAUT32 / dxgi / VERSION / WS2_32 / IPHLPAPI / KERNEL32。`dumpbin /dependents` 里没有 `VCRUNTIME*.dll`，也没有任何 Qt |
| 单次运行峰值内存 | 7.0–8.4 MB（`sys` 最高，其余约 7.1–7.3 MB） |
| 进程内耗时（`ms` 字段，`version`） | 0–1 ms |
| 进程创建到退出（墙钟） | 本机当前状态不可信：CPU 负载 63%、进程创建本身很慢（同机 `where.exe` 同类测量最小 377 ms）。`fzs version` 的最小值 111 ms，比 `where.exe` 还快，说明慢的是机器不是程序 |

## 已知限制与取舍

- **`--limit` 超过 5000 直接报错**，不做静默截断。调用方传 99999 会拿到 `bad_arg`，而不是“被悄悄改成 5000”的结果。
- **`startup` / `tasks` 超时**时输出 `"truncated":true`，`total` 是**已经枚举到**的条数，不是系统真实总数。
- **`procs` 的 CPU 口径**是整机占比（分母为 `GetSystemTimes` 的 kernel+user−idle 增量），与任务管理器“按单核归一”的数不同；比任务管理器的百分比小，二者不能直接对比。
- **`disks` 不碰 SMART 的 ATA 直通**：SATA 盘温度一律 `null`，只为 NVMe 读 SMART/Health 日志页（0x02）并做 273–373 K 合理性校验。
- **`tasks` 的 `author`** 从任务 XML 的 `<Author>` 取；个别任务的该字段是资源引用（`$(@%systemroot%\...dll,-801)`），原样返回，不解析。
- **不做桩、不留 TODO**：拿不到的字段就是 `null`，原因写在上面各命令的说明里。
