# fzs 补充指令（贴给负责开发的那个 AI）

现有 `tools\fzs` 已经能跑（12 个子命令 + selftest，JSON 信封合格）。下面三件事还没做，另外有两个性能项超预算。只在这个目录里改，不要碰 `<repo>` 的 `src\`、`CMakeLists.txt` 根文件、`<deploy>`。

## 一、我这边实测到的现状（本机 11 代 i5-11300H，Windows 10 19045）

| 子命令 | 引擎 ms | 含进程启动的墙钟 ms |
|---|---|---|
| sys | 47 | 191 |
| disks | 0 | 89 |
| procs | 250 | 304 |
| services | 16 | 103 |
| startup | **1235** | **2286** |
| net | 31 | 111 |
| tasks | **500** | 547 |
| accounts | 32 | 82 |
| shares | 0 | 65 |
| env | 16 | 71 |
| soft | 141 | 182 |

一次进程的固定开销约 50–70 ms；`selftest` 跑完 12 条要 7.6 s。这不是"能跑就行"的东西：AI 一次开机盘点要调六七条，按现在的算法就是 2 秒以上，人手动敲也一样。

## 二、必须补的三项能力

### 1. `all`：一次进程给全部

```
fzs all [--sections sys,disks,procs,services,startup,net,accounts,shares,env,tasks,soft] [--limit N] [--fields a,b]
```

- 一个进程、一个 JSON 对象输出，每个 section 作为顶层键：`{"ok":true,"sys":{...},"disks":{...},"procs":{...},"ms":312}`。
- 不传 `--sections` 时默认给"不需要管理员、又不太慢"的那一组：`sys,disks,net,accounts,shares,env`（+`procs`，若 250 ms 压到 150 ms 以内）。
- 需要管理员的 section 失败时**不要**让整体 `ok:false`：那一节写成 `{"ok":false,"error":"需要管理员权限","code":"need_admin"}`，其余照给。
- 预算：默认组合 ≤ 400 ms（引擎时间，含进程启动 ≤ 500 ms）。
- 这是"AI 一次调用给全"的主入口——上下文成本只付一次、进程只起一次。

### 2. `batch --stdin`：一次进程连跑多条

```
fzs batch [--stdin]        # 每行一条命令，如 "procs --limit 5 --sort mem"
```

- stdin 一行一条，UTF-8；空行和 `#` 开头跳过。
- stdout 一行一个应答，顺序与输入一致、行数对得上。
- 单条失败不影响后面（该行给 `{"ok":false,...}`）。
- 结束时 stderr 打一行 `fzs: batch N answered, M failed`（stdout 只有 JSON）。
- 预算：20 条 `sys` 级命令 ≤ 600 ms（省掉 19 次进程启动）。

### 3. 异步只给一对：`--async` / `poll`

只给慢命令用（`startup --with-tasks`、`soft`、`procs` 深扫这类可能上秒的）：

```
fzs startup --with-tasks --async      → {"ok":true,"job":"7f3a","state":"running"}
fzs poll 7f3a                          → {"ok":true,"state":"running"}  或 {"ok":true,"state":"done","result":{...}}
```

- `--async` 必须在 30 ms 内返回（只做登记 + 起子进程，不做事）。
- job 文件放 `%TEMP%\fzs-jobs\<id>.json`：写 pid、开始时间、结果或错误；`poll` 读它，进程没了还没结果就报 `state:"done"` + `error:"crashed"`。
- 超过 10 分钟的 job 由 `poll` 顺手清掉。
- 不要做"回调/长连接/服务化"。`--batch` 已经解决批量，异步只解决"单条可能很慢"。

## 三、两个超预算项怎么改

1. **`startup` 1235 ms**：现在无条件走 COM `ITaskService` 扫计划任务。改成默认只读注册表 Run/RunOnce + 启动文件夹（目标 ≤ 120 ms），计划任务那部分挂到 `--with-tasks` 后面（或交给 `tasks`）；`tasks` 自己的 500 ms 也压一压——递归所有文件夹取 `IRegisteredTask` 时只取 `Name/Path/State/LastRunTime/NextRunTime`，不要逐个 `get_Definition`（那是几十次跨进程调用，正是 500 ms 的来源）。
2. **`procs` 250 ms**：`CreateToolhelp32Snapshot` 之后每个 pid 都开了 `OpenProcess` 取内存/命令行。改成只对"已经要输出"的前 `limit` 条开句柄（先按 CPU/内存粗排不了就先按 pid 顺序截取，再补齐字段），或直接分两趟：`--sort name` 时不取内存。

## 四、验收（我这边会照着做）

```powershell
$f = '<repo>\tools\fzs\build\fzs.exe'
& $f version                       # 一行 JSON，exit 0
& $f all                           # 单进程、单 JSON、各 section 齐全、need_admin 不拖整体
& $f batch  < q.txt                # 20 行进、20 行出，顺序对齐
& $f startup --async               # <30 ms 返回 job
& $f poll <job>                    # running → done，两次结果一致
& $f selftest                      # 全绿，且总时长 < 4 s
```

外加：

- `dumpbin /dependents fzs.exe` 里不能出现 Qt6*.dll、VCRUNTIME140.dll、MSVCP140.dll（要静态 CRT）。
- 静态扫：源码里不许出现 `powershell`、`wmic`、`system(`、`ShellExecute` 拉外部命令。
- `startup` ≤ 120 ms、`procs` ≤ 150 ms、`all` 默认组合 ≤ 400 ms、`batch` 20 条 ≤ 600 ms（引擎 ms，不是墙钟）。
- 失败信封统一 `{"ok":false,"error":"...","code":"...","ms":N}`，退出码 0/1/2/3 与现在一致。
- 改完只提交 `tools/fzs/**`，不要动别的路径；不要推 `origin`（那是上游）。

