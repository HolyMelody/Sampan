# Sampan Pro 内容搜索归档

> 唯一权威归档文件。仅记录 Sampan Pro 本地内容搜索/BM25；Sampan Light 简繁/OpenCC 与 Sampan Music 不属于本归档。

## 归档范围

- 保留目录：E:/My_New/Sampan-Pro
- 当前已整理对话：1 个
- 来源线程：01a27c88-7322-7213-ad6a-7e984c520cbc（Sampan Pro｜内容搜索愿景）
- 当前只创建归档目录和本文件；未迁移、删除或合并任何工作区/分支。

## 产品愿景与研究依据

Sampan Pro 是独立的 Windows 本机内容搜索线：保留轻量版速度和低资源特性，增加可靠本地全文搜索，让用户和 AI 能从书籍、代码、PDF、Office、网页等资料按内容找到正确材料，而不只依赖文件名。结果应提供可核对原文、来源位置、摘要或预览、高亮、新鲜度、搜索范围说明和可核验排序。

目标是尽可能快，同时不漏、不假、不慢；修改后尽快可搜；兼顾低 CPU、低内存、稳定性、功能完整度和新鲜度，尽量不争抢用户帧与磁盘 IO。过滤/分类、受限范围、批量阅读与进度继续、MCP/CLI 接入属于长期产品价值；本地内容与搜索词不上传外部。格式覆盖逐步验证。扫描 PDF/图片 OCR 是可选重型能力，必须按有效性和准确度验收，不能把未实现或未验收能力说成完成。

需保留的论文/研究资料：

- docs/专题/本地文件搜索.md
- docs/专题/稳定性.md
- docs/调研/外部问题台账.md
- docs/research/sampan-ai-search.md

## 分支边界与路径风险

Pro 候选集成树：C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan，分支 codex/sampan-integrated，历史识别 HEAD f9c3dc0fd86ee3c29409d5aaa04bec1bf2da07c0。Light：D:/Wu/WinShunLite-early，分支 feat/product，历史识别 HEAD 102d25b4。历史审查确认 Light 的 OpenCC 简繁工作没有混入 Pro，Pro 的 BM25 内容搜索没有混入 Light；曾出现调度 cwd 指向 Light、产物却来自 Pro worktree 的路径混淆。以上 HEAD 是历史识别信息，不代表当前状态。

2026-12-16 只读核验：E:/My_New 存在且为空，现已建立 E:/My_New/Sampan-Pro。本 Pro 集成树当前工作区不干净，存在已修改与未跟踪文件；这些 dirty 改动、独有提交和证据仍待清单确认后保全。远端有 gitee、mine、origin；归档发布只允许推 gitee 与 mine，不推 origin。

## 已完成构建、测试和启动证据（历史摘要，未在本线程重跑）

- SEARCH-BUILD-V02：构建目录 C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan/build/search-v03-20261216-a3。2026-12-16 03:59:22–04:16:46 CST，四目标 WinShunLite、tst_lexicalindex、tst_bm25demo、tst_core，CMake exit 0。Sampan.exe SHA256：2A294C597C85A27C07DB5B2B86E02E003A4E71BD6956C55D4FD7DC80D3CD207C。receipt：build/search-build-env-diagnosis/runs/20261216-035922-3292/build-result.json。OcrTable.cpp 与 tst_core.cpp 有警告；OCR、capture、localmodel 未验证。
- SEARCH-TEST-V01：2026-12-16 04:43:15–04:43:20 CST，launcher exit 0；tst_lexicalindex 15 passed，tst_core BM25 slot 3 passed，tst_bm25demo 3 passed，0 fail/skip。汇总：C:/Users/xyh/.codex/tmp/search-test-v01-20261216-044212-a9/final-summary.json。覆盖临时两 TXT、BM25 排名、513 TXT 边界和位置/摘要字段；不等于真实 GUI 预览。
- 历史启动级验收：Sampan Pro r2 曾真实启动，PID 18232，HWND 43452076，ready=true，随后正常退出。按当时用户口径“能启动即验收”记为启动级完成；监控范围报告为 C:，不能证明只搜索两 TXT或交互排序/预览。
- 历史打包：windeployqt PID 27440 exit 0，形成 dist/search-demo-v01-20261216；exe 哈希匹配，CRT 记录 10 个 x64 运行库和 44 条 checksum 匹配。但目录后来被 GUI 运行改写，manifest 43 项、checksum 44 项、实际 63 项，final-validation 清单/hash 陈旧，不能作为最终发布包。

## 失败尝试与遗留问题

- Configure V01 因 llama.cpp b12359 外部归档下载超时/HTTP22 exit 1；V02 在 PowerShell 参数绑定阶段失败；V03 关闭 localmodel/capture 后 Configure exit 0。
- Build V01 因 MSVC 子进程缺少 INCLUDE/LIB/PATH 导致 miniz.c 找不到 stddef.h；V02 使用 devshell 环境后通过。
- GUI V01 把只读自动变量 HOME 当作赋值变量；V02/V03/V04 因 launcher 清单 hash 漂移或 NotchMon 样本超过 10 秒停止；修正版 launcher 静态完成但未成功运行，目录 build/search-gui-plan/a9-v02-20261216，历史 SHA256 D573E81FA02BC6EFBA8B8E482AD680C54BEFE227895C9112FAB9E2DE75F0EE67。
- 尚未证明：两 TXT 真实 GUI 查询、排序/预览滚动与跳行高亮截图；OCR/localmodel；完整 tst_core；candidateRuns 分块/heap 合并；冷/热 p50/p95；索引资源和新鲜度；全格式提取可靠性；相符清单、隔离状态和验收证据的最终发布包。Cargo.lock、target、fingerprint、Rust 工具链与日志需后续核验是否存在。

## 证据位置索引

- Pro worktree：C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan
- 构建 receipt：build/search-build-env-diagnosis/runs/20261216-035922-3292/build-result.json
- 测试汇总：C:/Users/xyh/.codex/tmp/search-test-v01-20261216-044212-a9/final-summary.json
- GUI 目录：build/search-gui-plan/a9-v02-20261216
- 分发候选：dist/search-demo-v01-20261216（清单陈旧）

## 证据边界

本文件当前内容来自已整理线程的背景摘要和历史状态记录，不是本次重新构建、测试或 GUI 运行。后续整理线程必须为每条事实补充原始 thread、turn、时间和证据路径，并持续更新本文件；不得把启动级验收扩展为完整产品验收。

## 来源线程索引与覆盖状态

以下是已提供的 Pro 相关来源线程 ID。对话 ID 去重后共 24 个（其中 23 个来自本次线程清单，另含历史状态汇总来源 01a279dc-0a16-7c80-8839-b4f3194047be）。重复提交的 Search A0 与 A0-0501 ID 各只计一次。愿景线程 01a27c88-7322-7213-ad6a-7e984c520cbc 必须保留为最终对话。仅有 ID 或标题不等于已读取完整原始线程；未提供的 turn ID、精确时间、逐线程发现和原始证据路径均待补。

| 来源 thread | 当前可确认的主题/用途 | 证据与限制 |
|---|---|---|
| 01a27c88-7322-7213-ad6a-7e984c520cbc | Pro 愿景；最终保留的愿景对话 | 线程背景及当前归档摘要已记录；具体原始 turn ID/精确时间待补。 |
| 01a279dc-0a16-7c80-8839-b4f3194047be | 历史构建、测试、启动、打包与缺口状态汇总 | 现有构建/测试/启动信息已按历史报告记载；不是此次重跑，原始执行 turn 与全部日志 receipt 待回溯。 |
| 01a27a1d-92f6-7562-b829-d8b8578f2546 | Search 早期接管/A0 调度 | 当前收到 ID 与标题范围；逐线程发现和来源 turn 待补。 |
| 01a27727-f0d6-73b2-9e55-42470c3cab8e | A0-0501 Sampan Pro 内容搜索 | 同一 ID 在清单中重复出现，只计一次；逐线程发现和来源 turn 待补。 |
| 01a27a4a-8390-7811-a361-1e40d36cf30e | A26 定向验证命令来源清单 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a71-626d-7d02-bd1e-b57003243bc2 | A38 内容搜索定向测试覆盖索引 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a71-c94a-7622-8a90-688bfda15e28 | A39 Lite 隔离 CLI 演示入口运行单 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a71-708d-7390-8b75-e392718b7c5b | A37 根目录与候选树 BM25 提交来源核查 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a71-ae3a-73b0-a2fd-13ba6b6484d4 | A41 内容排名外部可观察证据规格 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a2d-339a-7b90-a3a6-fcb7d1c33a33 | A8 隔离启动与快捷键路径 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a71-9805-7bd1-8c3a-c44aad87e6c3 | A40 Search 目标构建图静态核对 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a3e-92d1-7d72-bc3e-a4021170cc5e | A22 内容预览自动化用例审查 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a2d-51c2-7d71-a018-a63183a3f860 | A9 Configure manifest 静态追溯 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a52-633a-7933-9ee5-516fab2dd4a5 | A29 Lite IPC 查询响应字段 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a31-6e51-77e2-9e2c-0340104303ab | A15 Demo 验收证据矩阵 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a3f-4ffe-7901-a3a8-7e23ad719bd0 | A23 candidateRuns 合并测试设计 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a2f-aab5-7240-b792-90cdcf5b1ce5 | A12 候选 EXE 构建出处 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a4d-6bb2-72a0-af31-0c0ceb68623d | A27 最小真实搜索演示语料规格 | 当前清单 ID 与先前列表记录待核对；按本次收到字面值登记。 |
| 01a27a23-39ef-7c31-80b9-b7b9ee7f4e6c | Search A0 接续总调度 | 清单重复出现，只计一次；逐线程发现、turn、时间与证据路径待补。 |
| 01a27a71-85c5-77f1-af18-a749ec4ddd4e | A42 内容读取截断与命中行可见性静态交叉审查 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a52-eb5f-7f92-a30d-5eba42eb0ef1 | A30 查询级取消与陈旧结果 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a5d-45a1-73e2-9228-356853f44c61 | A35 Offline bundle acceptance | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a5c-8f84-7e40-aae9-68f085131013 | A33 OCR 验收证据运行单 | 逐线程发现、turn、时间与证据路径待补。 |
| 01a27a3d-e3c1-7063-8e1f-97bdf7745e06 | A21 文件变化与索引刷新 | 逐线程发现、turn、时间与证据路径待补。 |

### 已汇总的共同发现

- 现有历史摘要记录四目标构建、三组定向 BM25 测试及一次真实启动（ready=true）；启动级验收按当时用户口径成立，但不证明两 TXT 查询、交互排序/预览、GUI 截图或完整产品能力已验收。详见上文。
- 历史审查支持已核验候选中的 Light OpenCC 简繁与 Pro BM25 专项没有互相混入；曾有 cwd 指向 Light、构建产物来自 Pro worktree 的路由混淆。结论范围仅限已核验候选。
- A0 archive-review 的交叉污染审查引用尚未收到完整 source thread ID/turn 清单；原始汇总仅给出截断 ID 01a27b... 和标签 search_cross_contamination，因此不纳入 24 个精确来源 ID 计数，待补齐。
- 各审计线程精确 turn、时间戳与原始证据路径尚未逐条提供。当前索引只证明覆盖清单，不代替完整线程审阅。

## 核心交接发现（来自整理协调者提供的历史报告摘要）

本节记录整理协调者在 2026-12-16 提供的核心发现。它们是旧线程报告的转述，不代表本线程重新执行或逐条打开原始线程。收到的摘要没有包含最终 turn ID、精确时间戳或每项的完整文件路径时，明确标注待回填；不推定缺失信息。

### 路线、构建与实际运行

**来源 thread 01a27a1d-92f6-7562-b829-d8b8578f2546（Search A0）**：Pro 集成树历史 HEAD f9c3dc0；四目标构建 exit 0；定向测试 lexical 15 passed、core BM25 3 passed、demo 3 passed；Sampan PID 18232 曾 ready=true 并正常退出，但状态报告 watched=C:。没有两 TXT 真实 query、preview 截图。历史 Configure 失败、GUI quit-response 解析失败/监控范围 C:、package manifest 漂移。摘要证据路径为 build-result.json、search-test final-summary.json、dist/search-demo-v01-20261216；均为历史转述，非本次复验。最终 turn/time 未随摘要提供。

**来源 thread 01a27727-f0d6-73b2-9e55-42470c3cab8e（A0-0501 Pro 内容搜索）**：隔离运行 PID 23548 的请求返回 completed:false、total 0；weak/strong 样本实际包含查询词；窗口 HWND 0。A2 patch 未 build。OCR、语义与 ReadingLedger 端到端能力缺验收证据。具体日志路径及 turn/time 未提供，待原线程核对。

**来源 thread 01a27a71-708d-7390-8b75-e392718b7c5b（A37 BM25 提交来源）**：Light feat/product HEAD 102d25 不含 BM25；Pro 候选 2133b13 与 integrated f9c3dc 有 BM25 历史 patch-id 对应；两处均有 dirty 状态报告。不得将 Light dirty 当作 Pro 改动。提交全哈希、dirty 文件清单与核验路径待补。

**来源 thread 01a27a71-9805-7bd1-8c3a-c44aad87e6c3（A40 构建目标图）**：静态 target 归属只证明被检查的 Light tree，不能外推为 Pro 构建来源或能力证明。

**来源 thread 01a27a2f-aab5-7240-b792-90cdcf5b1ce5（A12 候选 EXE 出处）**：候选 EXE 未能绑定当时 dirty 源码；release 产物时间早于相关修改。不能把二进制当成 dirty 源码的构建验证。元数据路径待回填。

**来源 thread 01a27a4a-8390-7811-a361-1e40d36cf30e（A26 命令来源）**：Configure/build/test 命令来源是静态整理；执行需正确 MSVC 环境和 QTDIR/redist。没有执行证据。

**来源 thread 01a27a2d-51c2-7d71-a018-a63183a3f860（A9 Configure 追溯）**：Configure 历史日志/runner 缺失，无法据此证明成功或失败；工具链预检结论为静态。

**来源 thread 01a27a5d-45a1-73e2-9228-356853f44c61（A35 offline bundle）**：runtime/model/license、portable 冷启动和退出清理证据缺失，bundle 未验收。

### 搜索排序、接口与外部验收

**来源 thread 01a27a52-633a-7933-9ee5-516fab2dd4a5（A29 IPC/CLI 字段）**：CLI 响应提供 path、line、snippet 和数组顺序，但没有逐项 BM25 分数或匹配区间；需通过环境变量 SAMPAN_BM25 启用 BM25。具体源码路径/行号与 turn/time 待补。

**来源 thread 01a27a71-ae3a-73b0-a2fd-13ba6b6484d4（A41 外部可观察证据）**：外部验收应保留实际请求、完整响应、结果数组顺序、line/snippet 和截图。无分数 JSON 只能支持观察到的顺序，不能单独证明数值 BM25。静态 fixture 尚未实跑。

**来源 thread 01a27a4d-6bb2-72a0-af31-0c0ceb68623d（A27 演示语料）**：amber-vault 最初只是设想；后续静态 oracle amber 单词语料给出 short > long，估分约 0.2766 > 0.2031，N=2、df=2、avgdl=60。仍须实际运行，并明确 BM25 已开启、排序模式为 RankBy::Match 等条件。该 ID 以协调者本次报告为准；此前索引 ID 疑点需核验。

**来源 thread 01a27a71-c94a-7622-8a90-688bfda15e28（A39 CLI 演示运行单）**：隔离演示步骤包含 status/query/quit；结果数组顺序可观察但没有数值分数；默认扫描范围未限制为两份 TXT。静态运行单不是实际演示。

**来源 thread 01a27a31-6e51-77e2-9e2c-0340104303ab（A15 证据矩阵）**：旧真实 query、排序和 preview 记录未形成完整端到端证据链；截图缺失，UI 跳行/高亮未证明。

**来源 thread 01a27a3f-4ffe-7901-a3a8-7e23ad719bd0（A23 candidateRuns）**：candidateRuns 合并仅形成回归测试设计，没有实测；相关 delta 来源是 Light dirty，而不是 Pro 集成源码。不得当作 Pro 已实现或已验证。

### 隔离启动、测试范围与内容可见性

**来源 thread 01a27a2d-339a-7b90-a3a6-fcb7d1c33a33（A8 隔离启动）**：SAMPAN_HOME + INSTANCE 可隔离数据目录和实例，但不会关闭默认扫描；不能用 WinShun 的 --profile 参数替代。结论来自静态检查，未实际验证。

**来源 thread 01a27a3e-92d1-7d72-bc3e-a4021170cc5e（A22 Preview 自动化）**：tst_contentpane/tst_contentkinds 不证明 LiteWindow 命中预览；真实 UI 未运行。

**来源 thread 01a27a71-85c5-77f1-af18-a749ec4ddd4e（A42 截断与预览）**：搜索命中可能落在预览 1 MiB 或文档展示 limit 之外；有搜索命中不保证预览可见。具体实现行号/样本路径待回填。

**来源 thread 01a27a71-626d-7d02-bd1e-b57003243bc2（A38 定向测试覆盖）**：纯文本、行号、编码、多词和索引更新已有较丰富测试覆盖；SearchEngine 最终流上限、恢复后的端到端链路仍有空白。该线程还实际产生未编译、未运行测试的改动，必须保留对应 dirty 状态/文件，不能将其描述为通过。具体 dirty 文件清单待盘点。

### 索引更新、取消与 OCR

**来源 thread 01a27a3d-e3c1-7063-8e1f-97bdf7745e06（A21 文件变化与索引刷新）**：静态审查涉及 USN、watcher 与 overflow 机制；watcher 重布防失败，以及非 USN 原地写入后的刷新，是已知缺口。没有运行验证。

**来源 thread 01a27a52-eb5f-7f92-a30d-5eba42eb0ef1（A30 取消/陈旧结果）**：存在取消与信号竞态风险；没有直接取消回归测试。结论来自静态审查摘要。

**来源 thread 01a27a5c-8f84-7e40-aae9-68f085131013（A33 OCR 验收）**：PNG 与扫描 PDF OCR 端到端尚未验收；300 秒超时不是通过证据。

### 调度与范围控制

**来源 thread 01a27a23-39ef-7c31-80b9-b7b9ee7f4e6c（Search A0 接续）**：包含 Pro/Light 分支边界、历史失败与多个只读审计安排；具体可归档结论已在上述条目按主题概括。完整调度过程不逐字复制。

## 本批来源元数据缺口

协调者提供的核心交接摘要没有包含上述每条的最终 turn ID、精确时间戳、所有证据文件绝对路径与 dirty 文件明细。归档保留了摘要中明确给出的证据路径和结论边界；缺失字段待读取对应原始线程或由协调者补充后再更新。此限制不影响已记录的来源 thread ID 计数。

## 最新归档执行回执

**来源**：归档协调者提供的执行回执，日期 2026-12-16；原始 Codex turn ID 与精确时刻未随回执提供。以下状态按该回执记录，不代表本 writer 独立调用删除工具或重新扫描所有资产。

### 旧对话删除状态

协调者报告已向 delete_thread 发起 22 个归档来源旧线程删除，其中 21 个成功确认。线程 01a27a4d-6bb2-72a0-af31-0c0ceb68623d 返回 “No Codex thread found”，其状态未知，不计为成功删除。愿景线程 01a27c88-7322-7213-ad6a-7e984c520cbc 与当前归档执行对话保留。不得把失败返回解释为已删除，也不在此补推测。

### Pro worktree 库存与保全边界

协调者报告的 tracked dirty / untracked 计数如下。它们属于不同 Pro 候选 worktree；在完成内容、哈希和独有提交核验前，应分别保全，不能把某一 worktree 的计数或状态套用到其他树。

| Pro worktree/分支 | tracked dirty | untracked |
|---|---:|---:|
| ai-search / storage-paths | 49 | 44 |
| BM25-fallback-b1 | 49 | 45 |
| b3-contract | 0 | 1 |
| integrated | 17 | 15 |
| offline-runtime | 51 | 45 |
| reading-ledger | 49 | 43 |
| ocr-ui | 51 | 45 |

各树 build/ 与 dist/ 均报告含有独有日志、EXE 和工具链产物。未逐项比对哈希、来源和可再生性前，不得删除或合并这些文件。以上库存数字来自协调者回执，尚未由本 writer 重新运行 git status 或文件清单核验。

### 跨产品线隔离

- D:/Wu/Sampan* 路径均被回执指出位于共享且 dirty 的 Wu Skills 仓库，不属于 Sampan Pro 归档来源。不得迁入 Pro 归档。
- Sampan Light 的 D:/Wu/WinShunLite-early 是独立工作树，回执报告 dirty 11；禁止将其 dirty 改动迁入 Pro。
- Sampan Music W06 信息属于 Music archive。已将该信息路由到对应 Music 归档，不并入本 Pro 文件。
- E:/tmp-work 顶层据回执为空；本次未对其执行清理或写入。

本回执仅补充归档处置状态与保全边界，不改变此前产品能力验收结论；也不授权清理任何文件、目录、分支或 worktree。

## 研究资料与验收证据迁移回执

**来源**：归档协调者提供的已执行复制/校验结果；报告日期 2026-12-16。具体执行 turn ID 与精确时间未提供。以下记录为协调者报告的实际迁移结果，本 writer 未独立重跑复制或全量哈希。

### 研究资料

已迁移 research/ 下 7 份论文/报告，共 272,331 bytes。来源分别为 Pro 的 ai-search 与 integrated worktree；每份源文件和归档目标文件 SHA256 一致，7/7 匹配。搜索论文、稳定性报告与外部问题台账在多个 Pro worktree 中同 hash；另外两份 research report 与两个 guide 的版本内容不同，已按版本分别保留，不将其合并覆盖。报告未列明 7 份文件的完整清单、逐项 hash、源 worktree 路径和目标相对路径，待补充迁移 manifest。

### 构建、测试、GUI 与分发证据

已复制到 evidence/integrated-worktree/ 的 9 个目录。源与目标 9 组目录文件数量一致；逐文件 SHA256 对比差异为 0。按报告给出的各目录计数合计 1,585 files、471,548,560 bytes。

| 证据目录 | 文件数 | 字节数 |
|---|---:|---:|
| build/search-v03 | 1,449 | 360,936,624 |
| build/search-test-plan | 20 | 61,330 |
| build/search-gui-plan | 9 | 34,584 |
| build/search-build-env-diagnosis | 13 | 59,967 |
| build/demo-corpus | 4 | 14,852 |
| build/demo-evidence | 2 | 14,361 |
| build/preview-integration | 10 | 334,759 |
| build/bm25-activation | 1 | 3,310 |
| dist/search-demo-v01-20261216 | 77 | 110,088,773 |
| **合计** | **1,585** | **471,548,560** |

上述数字和零差异结果由迁移执行报告提供；归档尚未附逐文件 manifest 或 SHA256 清单，后续可补入以便独立复核。此迁移只证明列出的 7 份研究资料与 9 组证据目录已复制并通过所述校验，不证明整棵项目树、全部 dirty 文件或所有独有分支已迁移。不得据此删除任何源工作树、分支、构建目录或其他证据。

## 已补查旧线程的产品线判定

**来源**：归档协调者在 2026-12-16 提供的旧线程补查报告。该报告称对应 turn/time 元数据已记录在父线程；本段没有收到具体 turn ID 与精确时间值，后续如需逐条引用应回查父线程报告。以下条目仅用于产品线归属和保留理由，不收录其实现结论为 Pro 能力证据。

| 旧线程 | 产品线判定 | 归档处理 |
|---|---|---|
| A7 — 01a27a2d-2201-70b0-9ecd-0908aeaa62d9 | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A11 — 01a27a2f-fab9-7593-b3e2-d63e32b9872f | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A14 — 01a27a30-f4cb-7212-bfc5-2510bb33e687 | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A17 — 01a27a38-150d-7592-974e-f81fc4676dd0 | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A18 — 01a27a38-5106-7d30-bb3b-26994182795d | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A20 — 01a27a3d-5f29-7113-85e1-eb45ce90b3ab | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A24 — 01a27a40-1416-7991-b988-76d5ff908de3 | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A25 — 01a27a4a-3189-7a83-9c7a-03213975561b | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A28 — 01a27a49-92ae-7b11-b866-96920732018d | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A31 — 01a27a53-a517-7992-a85e-23ec1a6c89f1 | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A32 — 01a27a53-f935-7300-83cf-c99d2b17db61 | cwd 为 D:/Wu/WinShunLite-early；Light 侧静态审查 | 不作为 Pro 功能证据；不迁入其实现结论。 |
| A33 — 01a27a58-5559-7451-abf6-9baec1982696 | 报告为 Light checkout；读取返回 429，未形成结论 | 未删除；不作为 Pro 功能证据，也不迁入任何结论。 |

以上为 12 个新增识别的来源线程引用；其中 11 个归为 Light 侧静态审查，另 1 个因 429 无结论。它们不改变 Pro 专属内容证据覆盖计数 24；若按本文件所有来源引用（含跨产品线排除项）统计，则累计记录 36 个去重 thread ID。此分类不授权删除对话或改动源工作树。


## 后续来源原始交付回执（2026-12-16）

本节按来源记录独有结果、提交、失败和未验收边界。正文为历史报告，不代表本次重新构建/测试/运行。元数据时间按 UTC+08:00 换算，正文自述时间保留为历史陈述。cwd 名称与实际目标存在混淆：只有指向 Pro 候选的交付作为 Pro 证据；Light 静态发现仅作范围排除。Skill/desktop-tree 完全排除。旁置 JSON 仅保存来源元数据、最终交付与失败回执摘录，并非完整原始会话备份。

### 飞舟 Search｜02-A2 OCR UI 验收｜A2-OCR 与搜索 UI 交互验收

来源 thread：01a2791e-2400-7021-bd70-e8960a7600fd；cwd：C:\Users\xyh\.codex\worktrees\e936\WinShunLite-early；创建 2026-12-15 17:52:35 UTC+08:00；最后更新 2026-12-16 01:33:41 UTC+08:00。

来源 turn：01a27abd-1653-7fa2-a3f4-6cf92e7526ed；2026-12-16 01:25:42 UTC+08:00 至 2026-12-16 01:33:41 UTC+08:00。历史结果报告：

已按评审修复 `loadThumb()` 的异常清理：成功取得 shell 缩略图后立即由局部 `BitmapOwner` 持有；异常和提前返回会释放句柄，成功返回前才把所有权交给 `Content.bitmap`。接口和成功路径行为未变。

增量 patch：[loader-bitmap-raii.patch](C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan/build/search-final-review/loader-bitmap-raii.patch)，SHA256：`2921efaf9a5189a67578cfdacc44a3730a5cad571c26e26137f0ebd3f1e24b4f`。它基于原四文件最终 patch `90368486…37c8a` 叠加；原始字节备份在 [LitePreview.cpp.before-raii](C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan/build/search-final-review/LitePreview.cpp.before-raii)。

最终 `LitePreview.cpp` SHA256：`f2c87a195e3a2ffe5fee73482247c4cd8b6470fb9b37f5c6e7bb7d4749e1d5c5`。其余三个预览文件未改。Patch 反向检查通过，差异检查未报告空白错误；未运行构建、测试或 GUI，也未提交或推送。已同步 A0 与 Global。

来源 turn：01a27a80-d480-7c41-8c85-b7fd54fa04e9；2026-12-16 00:19:53 UTC+08:00 至 2026-12-16 01:02:43 UTC+08:00。历史结果报告：

已于 **2026-12-16 01:00:44（北京时间）冻结并停止写入**，已同步 A0。HEAD：`f9c3dc0`。

最终 [task-only.patch](C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan/build/search-preview-integration/task-only.patch)，4 文件 **+134/-36**，SHA256：

```text
90368486170c03d28512a06b9d2b256fb7f3bb3ad6753d7a2a6e475e28337c8a
```

最终文件 SHA256：

| 文件 | SHA256 |
|---|---|
| LiteWindow.cpp | `c8ee93e293d7001a949b69844f1ff4d71a6ead0ae42b7db9558949b660dd8db5` |
| LiteWindow.h | `071b32085936f7166e91b66e526849e33a3c1f87b95365ed565d51448333677a` |
| LitePreview.cpp | `9808079bc0814cab0f5a65c6d83fffbfe2071d95d0612640d2d131e1583af0c0` |
| LitePreview.h | `0bb7c630607e4beb5610d5a346518964ebe55eb84273af6d3fee00ee9221e7a7` |

已保留内容命中 Enter 预览、Shift+Enter 默认打开契约。静态 `diff --check`、最终文件反向 patch 检查通过。

**旧 README 和 `37bac28b` 哈希已过时。未运行构建、测试或 GUI；运行验收仍待排期，无提交或推送。**

来源 turn：01a27a2c-3d7b-74e1-86c2-83646d4691c1；2026-12-15 22:47:29 UTC+08:00 至 2026-12-15 22:49:44 UTC+08:00。历史结果报告：

是，A2 worktree 里有尚未提交的替代改动，可供整合参考，但它们未构建、未实测：

- `LiteWindow.cpp/.h`、`LitePreview.cpp/.h` 相对 `cb74a768` 有未提交修改，统计为 84 insertions、27 deletions。包括预览关闭时取消旧请求、读取异常回退、保留加载结果路径，以及刷新同路径的新命中时先更新 metadata，再按命中变化重置跳转与滚动。文件仍留在我自己的 worktree。
- 所需接口：`Loader::request(path, maxW, maxH, wantThumb, contentHit)`；文档命中用 `DocExtractor::extractFile()`。取消逻辑新增 `Loader::cancel()`。
- `drawHighlightedSnippet` 在 A2 源码中是 `LiteWindow.cpp` 内部 helper，签名为 `void drawHighlightedSnippet(HDC, const QString&, const QList<std::pair<qsizetype, qsizetype>>&, const RECT&)`。`cb74` 的 LiteWindow-only patch 假定该 helper 和 `contentLocation()` 已存在于基线；若当前主仓缺少它们，单独套用 patch 会缺实现，需要从 A2 源码一并移植或在目标树补齐。

没有改当前工作树或交接文件，也未运行 build/test/GUI。

来源 turn：01a27a13-28c9-7693-867e-18e2388abf2b；2026-12-15 22:20:05 UTC+08:00 至 2026-12-15 22:25:33 UTC+08:00。历史结果报告：

只读核查已完成并同步 A0。Configure 在 2026-12-15 12:09:59 UTC 以 exit 1 结束；CMake 在 `src/localmodel-plugin/CMakeLists.txt:52` 报未能从 `VCToolsRedistDir` 找到 x64 VC++ runtime。CMP0135 只是警告。runner 记录的 `VCToolsRedistDir` 下实际存在 `msvcp140.dll`，但现有证据无法解释 CMake 为何未发现它。

指定日志目录只有这一次失败记录：没有修复后的新 manifest，没有 `build.ninja`，runner 也未进入 build 或 test。BM25 实现在 `4d41a4cb` 中，相关测试源码存在，但没有通过验证证据。当前 `SearchEngine.cpp` 另有未提交的范围过滤改动，后续验证需覆盖它。

证据位于 [result.json](/C:/Users/xyh/.codex/worktrees/sampan-ai-search/WinShunLite-early/build/sampan-a3-focused/logs/20261215-200743-28228/result.json) 和同目录的 `configure.stderr.log`、`configure.stdout.log`。未运行 configure/build/test，未修改源码或整合树。

来源 turn：01a27a00-824c-71c0-bc80-9e5894dcfd86；2026-12-15 21:59:43 UTC+08:00 至 2026-12-15 22:03:03 UTC+08:00。历史结果报告：

没有新增交互实测：当前仍无“查询 → 命中 → 预览”的 GUI 通过证据。已存在的候选程序是：

`C:\Users\xyh\.codex\worktrees\codex-sampan-ocr-ui\Sampan\build\ocr-ui\Sampan.exe`

它对应 `cb74a768` 的成功定向构建，SHA-256 为 `14D4BAF106146E2B0325540CF774D00E714AAE86512D6F48C7DE05A206354093`。它不是整合 HEAD `f9c3dc0f` 的构建；`WinShunExtract.exe` 也不在该目录。因此适合做 TXT/Markdown/HTML/CSV 的内容预览候选演示，不能据此验收 PDF/Office 文档预览或 OCR。

现成文本 fixture 在 `C:\Users\xyh\.codex\worktrees\codex-sampan-ocr-ui\Sampan\docs\validation\ocr-ui\fixtures`，预期命中行分别是 TXT 7、Markdown 11、HTML 17、CSV 9。清单 `expected.json` 的 SHA-256 是 `93f50675fc8979711bb0afcbefed79f411c07ed2353d3fa2f2e2584b504fc238`。这些是输入预期，不是观测到的搜索结果。

候选启动命令如下；它使用 `SAMPAN_HOME` 隔离设置和索引，应用没有 `--profile` 参数。新 profile 需先在 `settings.ini` 的 `[Index]` 下将 `Folders` 指向上述 fixture 目录，避免默认扫描其他位置。

```powershell
$env:SAMPAN_HOME = 'C:\Users\xyh\.codex\worktrees\codex-sampan-ocr-ui\Sampan\build\ocr-ui\profile-preview'
$env:SAMPAN_INSTANCE = 'preview-a2'
$env:PATH = 'D:\Qt\6.10.3\msvc2022_64\bin;' + $env:PATH
& 'C:\Users\xyh\.codex\worktrees\codex-sampan-ocr-ui\Sampan\build\ocr-ui\Sampan.exe' --show
```

**剩余工作与时间估计：** 获准执行窗口后，复用候选程序完成文本 fixture 的隔离 profile 交互、采集实际结果字段及截图，约需 10–15 分钟；若要求以整合树源码重建并验收，另需约 5–10 分钟定向构建和 5–10 分钟 GUI 验收。最高阻塞是共享机器调度窗口；文档和 OCR 验收还受缺少 `WinShunExtract.exe`、上次 OCR validator 超时 `ok:false` 的限制。未启动验证，未改整合树。

来源 turn：01a279f7-b8c5-7ea2-bff1-e6db757485e1；2026-12-15 21:50:07 UTC+08:00 至 2026-12-15 21:52:47 UTC+08:00。历史结果报告：

Created the independent two-file patch relative to `6f836615`:

[litewindow-task-only-cb74a768.patch](/C:/Users/xyh/.codex/worktrees/codex-sampan-ocr-ui/Sampan/build/ocr-ui/litewindow-task-only-cb74a768.patch)

`git apply --check` passed against the current integration HEAD. The integration tree’s two `LiteWindow` files remain unchanged.

- `LiteWindow.cpp`: 64 insertions, 10 deletions; SHA-256 `1c6aa674d74a23bd3bbf9c58314e7f4e43aaa70bcc6691e345e4725cd6ca7631`
- `LiteWindow.h`: 3 insertions; SHA-256 `2e5ddefb63195c1274d41737d7f8fc7af41947251b1142d98e42713545b3abdf`
- Patch SHA-256: `7a8542a55fde163860c486fe967af2f2aca24b21110ec5c11365c50ecc4b29a3`

The earlier `cb74a768` build evidence is preserved. No build or GUI was run for this step.

来源 turn：01a279d8-0de2-70a2-a530-ae6702e00565；2026-12-15 21:15:32 UTC+08:00 至 2026-12-15 21:28:59 UTC+08:00。历史结果报告：

Task-only patch is [ui-task-only-cb74a768.patch](/C:/Users/xyh/.codex/worktrees/codex-sampan-ocr-ui/Sampan/build/ocr-ui/ui-task-only-cb74a768.patch), relative to `6f836615` and limited to the four UI files. It is 257 lines; SHA-256 `2fd73c87c45c7c5327f1490e89227a62bc915f0dfe978c507977227a252468c0`. The older [window-delta.patch](/C:/Users/xyh/.codex/worktrees/codex-sampan-ocr-ui/Sampan/build/ocr-ui/window-delta.patch) covers only `LiteWindow.cpp`, so it is not the complete patch.

At integrated HEAD `f9c3dc0f`, `LiteWindow.cpp` has no changes relative to `6f836615`; its task patch applies cleanly. The relevant merge contexts are `contentLocation()` (around line 386: strict `where`-based labels), `activateSelected()` (around 2045: Enter opens content preview, Shift+Enter uses the existing activation), and `requestPreview()`/`paintPreview()` (around 4721 and 4946: hit metadata, line jump, and body highlights). There is no current three-way conflict in that file.

The full four-file patch does not apply cleanly as a whole because the integrated worktree already contains the `LitePreview.cpp/.h` changes from this patch. I made no changes to the integration tree and ran no build or GUI.

来源 turn：01a2799c-122c-7081-8d58-5401bcdb1bfb；2026-12-15 20:10:01 UTC+08:00 至 2026-12-15 20:15:14 UTC+08:00。历史结果报告：

已提交 `3815abef`，仅更新 [fixture](/C:/Users/xyh/.codex/worktrees/codex-sampan-ocr-ui/Sampan/tests/fixtures/content-preview-contract.json)，未改生产码。

- 基线：`721f61a2`；源码契约基线：`cb74a768`。
- 覆盖同路径刷新、多词高亮、旧请求取消、读取失败，均标记 `mock/unrun`。
- Fixture SHA-256：`2c2842e75c95a5d27a5bd1b9428919119a983786cd28003f96169b60766d9fb6`
- [完整新增 patch](/C:/Users/xyh/.codex/worktrees/codex-sampan-ocr-ui/Sampan/build/ocr-ui/content-preview-contract-3815abef.patch) 已同步 A0。

可供今晚隔离 profile 测试使用；尚无 GUI 实测通过证据，OCR 仍为超时 `ok:false`。

来源 turn：01a2791e-46a5-7280-b70b-edd8e197e661；2026-12-15 17:52:37 UTC+08:00 至 2026-12-15 19:52:25 UTC+08:00。历史结果报告：

新增并本地提交验收契约 fixture：`721f61a2`，基于 `cb74a768`。文件为 [content-preview-contract.json](/C:/Users/xyh/.codex/worktrees/codex-sampan-ocr-ui/Sampan/tests/fixtures/content-preview-contract.json)。覆盖同路径新命中刷新、多处高亮、Line/Page/Row 标签及缺字段、预览失败回退和旧请求取消；记录了 `cb74a768` 时四个 UI 源文件的 SHA-256。

本次 fixture 未运行，也未构建。OCR validator 仍为 `ok:false`：`scan_ocr` 超时 300 秒，PNG `ZEPHYR` 和扫描 PDF `QUARTZ` 均未验证。重复显示第 3 行的根因仍未确认。

fixture 提交未包含 UI 生产码。前一阶段留下的 `LiteWindow` 和 `LitePreview` 四个文件仍有未提交修改；fixture 提交将它们排除。未推送，未触碰 PID 5556 或 D 盘原工作区。


### 飞舟 Search｜01-A1 阅读账本｜A1-阅读账本与 PG19 验收

来源 thread：01a2791d-f3ef-79f0-a73d-9c4e81a045f7；cwd：C:\Users\xyh\.codex\worktrees\63e5\WinShunLite-early；创建 2026-12-15 17:52:23 UTC+08:00；最后更新 2026-12-15 22:04:53 UTC+08:00。

来源 turn：01a279f6-5208-7050-9b9c-af69eaf44918；2026-12-15 21:48:36 UTC+08:00 至 2026-12-15 21:51:42 UTC+08:00。历史结果报告：

只读检查确认，193 本 PG-19 语料可直接供 ledger validator 作为只读输入，无需复制：

`C:\Users\xyh\.codex\worktrees\ai-search\Sampan\build\ai-search\real-library\pg19-sample\books`

目录内有 **193 个 `.txt` 文件，共 82,710,204 字节**，与既有 PG-19 记录一致。公共 scope 路径和 ledger worktree 的默认语料路径当前不存在。已将路径、证据和复用方式回执 A0；没有启动索引或 validator，也没有修改文件或访问用户 profile。

来源 turn：01a279bd-084b-7e70-aa5b-b4137d16e0d1；2026-12-15 20:46:01 UTC+08:00 至 2026-12-15 21:02:21 UTC+08:00。历史结果报告：

已把静态诊断和 preflight 片段同步给 A0、A3。本次没有运行配置、构建或测试。

查到的失败发生在 **2026-12-15 20:07**：配置阶段退出码 1，MSVC/CMake 探测已通过；失败点是 `src/localmodel-plugin/CMakeLists.txt:52` 找不到 `VCToolsRedistDir` 下的 x64 VC 运行库。[configure.stderr.log](C:/Users/xyh/.codex/worktrees/sampan-ai-search/WinShunLite-early/build/sampan-a3-focused/logs/20261215-200743-28228/configure.stderr.log) 对应的旧报告没有记录 `vcToolsRedistDir`，脚本 SHA 与当前 runner 不同。

正确来源是 VS 安装目录下的两个版本文件：

- `VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt`：`14.44.35207`
- `VC/Auxiliary/Build/Microsoft.VCRedistVersion.default.txt`：`14.44.35112`

VS 的 `vcvars.bat` 根据第二个值设置 `VCToolsRedistDir` 为 `VC/Redist/MSVC/14.44.35112/`。它应指向这个版本根目录；CMake 再从其 `x64/Microsoft.VC*.CRT` 子目录选取 DLL。本机该目录存在，并包含 `msvcp140.dll`、`msvcp140_2.dll`、`vcruntime140.dll` 等运行库。当前 [A3 runner](C:/Users/xyh/.codex/worktrees/sampan-ai-search/WinShunLite-early/tools/run-sampan-a3-focused.ps1) 已设置这个路径，但尚无修复后的配置运行证据。

可放在 configure 前的 PowerShell 7 preflight：

```powershell
$vc = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC'
$toolVersion = (Get-Content (Join-Path $vc 'Auxiliary\Build\Microsoft.VCToolsVersion.default.txt') -Raw).Trim()
$redistVersion = (Get-Content (Join-Path $vc 'Auxiliary\Build\Microsoft.VCRedistVersion.default.txt') -Raw).Trim()

if ($toolVersion -ne '14.44.35207') { throw "Unexpected MSVC tools version: $toolVersion" }
if ($redistVersion -ne '14.44.35112') { throw "Unexpected VC redist version: $redistVersion" }

$env:VCToolsRedistDir = Join-Path (Join-Path $vc 'Redist\MSVC') $redistVersion
$cl = Join-Path (Join-Path (Join-Path $vc 'Tools\MSVC') $toolVersion) 'bin\Hostx64\x64\cl.exe'
if (-not (Test-Path -LiteralPath $cl -PathType Leaf)) { throw "Missing x64 compiler: $cl" }

$crtDirs = @(Get-ChildItem (Join-Path $env:VCToolsRedistDir 'x64') `
    -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction Stop |
    Where-Object {
        (Test-Path (Join-Path $_.FullName 'vcruntime140.dll')) -and
        (Test-Path (Join-Path $_.FullName 'msvcp140.dll'))
    } | Sort-Object Name -Descending)

if ($crtDirs.Count -eq 0) {
    throw "No x64 VC CRT with vcruntime140.dll and msvcp140.dll under $env:VCToolsRedistDir"
}

$crt = $crtDirs[0].FullName
$dlls = @(Get-ChildItem $crt -File -Filter '*.dll' |
    Where-Object { $_.Name -match '^(msvcp140|vcruntime140)' })

[pscustomobject]@{
    ToolsVersion    = $toolVersion
    RedistVersion   = $redistVersion
    VCToolsRedistDir = $env:VCToolsRedistDir
    CRTDirectory    = $crt
    RuntimeDlls     = $dlls.Name -join ', '
}
```

失败条件是版本文件或 x64 编译器缺失/不匹配，或该 redist 根目录下没有同时包含 `msvcp140.dll` 与 `vcruntime140.dll` 的 CRT 目录。构建后还可用 `dumpbin /nologo /dependents` 检查打包的 llama 可执行文件导入的 VC runtime DLL 是否随包；当前失败发生在产物生成前，因此这项仍未验证。

来源 turn：01a2799c-0c46-74a0-8be1-6b3ce0a5cd43；2026-12-15 20:09:59 UTC+08:00 至 2026-12-15 20:20:40 UTC+08:00。历史结果报告：

已新增一页 [PG-19 新宿主验收清单](C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/docs/validation/ai-search/reading-ledger-pg19-ready.md)，列明启动命令、隔离 profile、验收断言、依赖和未运行项，并已同步 A0。

当前构建产物存在，但 PG-19 语料目录缺失。本次没有下载语料，也没有运行 validator、MCP 实时调用或新宿主恢复；未改代码。

来源 turn：01a2799c-0c46-74a0-8be1-6b3ce0a5cd43；2026-12-15 20:09:59 UTC+08:00 至 2026-12-15 20:20:40 UTC+08:00。历史结果报告：

已生成仅包含 [reading-ledger-pg19-ready.md](C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/build/reading-ledger-unit/reading-ledger-pg19-ready.patch) 的新增文件补丁（23 行）。

- 文件 SHA256：`7615e7d0c9ee2d631b27bbb5337dfc50550331e1a500bb7a62705a80b89b686f`
- 补丁 SHA256：`448b35c34e36694b60c8f93433eb56ab8edecad1cbc61d007da1c4358db09db4`
- 保存基线上的 `git apply --check`：通过，基线未修改。

来源 turn：01a27995-ca91-75f0-8679-a3657ff050e5；2026-12-15 20:03:09 UTC+08:00 至 2026-12-15 20:06:51 UTC+08:00。历史结果报告：

生成了 task-only 补丁：[a1-task-only.patch](C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/build/reading-ledger-unit/a1-task-only.patch)。

补丁按保存基线 `C:/Users/xyh/.codex/worktrees/ai-search/Sampan`（HEAD `ef7741294630d6ef0e505ebd75c1f836b4d1ca20`）逐文件生成，包含 7 个文件，统计为 **499 行新增、102 行删除**。对该基线执行只读 `git apply --check` 已通过；没有修改基线，也没有构建或运行宿主/PG-19。

SHA256：`0c55bcbc9c34f6ea4bc4b770b933e9d95ed8acd9a92aa7675a118f6fad941060`。

来源 turn：01a27968-c0b1-7322-b304-7164a26fa47b；2026-12-15 19:13:58 UTC+08:00 至 2026-12-15 19:55:00 UTC+08:00。历史结果报告：

已在 `codex/sampan-reading-ledger` 完成本地 ledger 提交，未推送：`fb074a7e40d6db9a21cdcf365a848b9f7138036e`。MCP 文件提交只包含 ledger 区段，工作树里继承的其他修改仍保留。已把接口事实和限制同步给 A0、A4。

构建自然结束，退出码 0；`tst_readingledger` 通过，1/1，4.52 秒。日志在 [LastTest.log](C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/build/reading-ledger/Testing/Temporary/LastTest.log)。Validator 的 `node --check` 和 `git diff --check` 通过。真实 MCP/PG-19 新宿主验收仍待共享调度窗口，尚未判通过。

按最新指示，只新增了 [ledger-atomic-retry-contract.json](C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/tests/fixtures/ledger-atomic-retry-contract.json) 和 [fixtures README](C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/tests/fixtures/README.md)，未改实现、未构建。目标文件原先不存在。fixture 覆盖迁移兼容、原子提交失败回滚、重试计数、分页和路径可见性；failpoint 明确是测试 mock 描述。JSON 解析检查通过，但 fixture 标记为未运行。fixture 前基线为 `fb074a7e40d6db9a21cdcf365a848b9f7138036e`，SHA256 为 `5fad50176065a797429d8902e9c4d6591953473ab2ef26173cb222cdecb58b6b`。

失败 turn：

- 01a2791e-1c00-7e21-a94d-21b94544e90a；2026-12-15 17:52:26 UTC+08:00；stream disconnected before completion: Encrypted function output content could not be decrypted or decoded. The conversation history carries encrypted reasoning from another line; start a new conversation and retry.


### 飞舟 Search｜03-A3 本地检索｜A3-本地检索与离线语义单包

来源 thread：01a2791e-7e12-7693-936b-f5771032e18a；cwd：C:\Users\xyh\.codex\worktrees\bbfb\WinShunLite-early；创建 2026-12-15 17:52:56 UTC+08:00；最后更新 2026-12-15 22:27:04 UTC+08:00。

来源 turn：01a2791e-9e0f-71c3-a8f2-52523db39cb9；2026-12-15 17:52:59 UTC+08:00 至 2026-12-15 19:28:35 UTC+08:00。历史结果报告：

已提交 `4d41a4cb`，分支 `codex/sampan-ai-local-model`，已同步 A0/A4，未推送。

- 代码接入同次读取全文统计与有界 BM25；`SAMPAN_BM25=1` 启用，候选≤512，异常整批回退。
- 9 个文件，排除继承改动及 UI/MCP/OCR/语义包。
- 静态 diff 检查通过；测试已补，受共享调度限制尚未编译、实测或基准验收。
- 基线仍为 `ef774129`，`stderr` 哈希一致。

这是待验证的命中集合重排，不是全库 BM25，也未完成离线语义单包。

失败 turn：

- 01a27a12-25a1-7090-8c87-cb7fbdb39d92；2026-12-15 22:18:59 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a27a0a-3781-7380-963d-8c985de57e98；2026-12-15 22:10:19 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a27a04-b1ac-7a53-81e6-5e69cb2543bd；2026-12-15 22:04:17 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a27a00-7fa7-7f62-8476-44e937a8e1ca；2026-12-15 21:59:42 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a279e9-f031-7db2-9893-da52c6b921b6；2026-12-15 21:35:04 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a279dc-55ac-72c3-9dbc-e5ed384a5057；2026-12-15 21:20:12 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a279cb-037b-7523-85ff-2813686487a5；2026-12-15 21:01:17 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a279bb-6ec6-70f0-92e5-8845e09b6302；2026-12-15 20:44:16 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a27991-7701-70e1-9fd2-12d093f4ab25；2026-12-15 19:58:26 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a27983-a932-7b13-9b97-fcb6330f533d；2026-12-15 19:43:21 UTC+08:00；stream disconnected before completion: Encrypted function output content could not be decrypted or decoded. The conversation history carries encrypted reasoning from another line; start a new conversation and retry.


### 飞舟 Search｜04-A4 研究文档｜A4-研究对比与产品文档

来源 thread：01a2791e-2611-7930-a59a-d72387867817；cwd：C:\Users\xyh\.codex\worktrees\aa69\WinShunLite-early；创建 2026-12-15 17:52:28 UTC+08:00；最后更新 2026-12-15 20:21:43 UTC+08:00。

来源 turn：01a27995-c82e-7601-821d-97df2f3f309f；2026-12-15 20:03:09 UTC+08:00 至 2026-12-15 20:08:51 UTC+08:00。历史结果报告：

已生成 [a4-task-only.patch](C:/Users/xyh/.codex/worktrees/codex/sampan-research/WinShunLite-early/build/research-delivery/a4-task-only.patch)。

SHA256：`b4d161425a84f6c787cd7faaa72c55c74770f2e28ec980806a46e836ba6118e8`

- 仅三份 baseline 文档 delta＋新增 competitors，使用 `a/`、`b/` 相对路径。
- baseline 与整合树的 `git apply --check` 均通过，未应用。
- 四正文未改，未构建；A1 已区分单测通过与实时恢复待验。
- 已同步 A0。

来源 turn：01a2798d-987d-79f0-a2c0-032157b7c0f6；2026-12-15 19:54:12 UTC+08:00 至 2026-12-15 19:59:52 UTC+08:00。历史结果报告：

已本地提交 `f4029d77`，分支 `codex/sampan-research`，基线 `ef774129`；仅含四份授权文档，未推送。

- 补齐上游来源、许可/模型条件、WinShun/Everything 对照及打包取舍。
- 明确 A1 单测通过、A2 GUI/OCR 未验、A3 未编译测试的边界。
- 链接、表格、编码和暂存 diff 检查通过。
- 继承改动及 `stderr` 未纳入提交，PID 5556 仍运行。

提交与待验项已同步 A0，可滚动 review。

来源 turn：01a2791e-517d-7370-aa51-c5f8ee218236；2026-12-15 17:52:39 UTC+08:00 至 2026-12-15 18:15:37 UTC+08:00。历史结果报告：

已按最新指示保留未提交，等待 A1–A3 实测结果后再补 Sampan 状态。

- 分支：`codex/sampan-research`
- 基线：`ef7741294630d6ef0e505ebd75c1f836b4d1ca20`
- 暂存范围仅四个文档：`README.sampan.md`、双语竞品对照表、研究报告和 AI 指南。**尚无新提交，也未推送。**
- `git diff --cached --check` 通过；`stderr` 副本与源工作区 SHA256 一致。未构建或运行测试。

对照表记录了 SAG-Wiki/SAG2、Zarc、RAGFlow/DeepDoc、PageIndex 的上游来源、许可证、依赖和模型条件，并标明 Sampan 对照结论待 A1–A3 复核。工作树已附加到本聊天；收到实测证据后再更新中英文状态并提交。

失败 turn：

- 01a2799c-1438-70b1-8cdd-a95838801283；2026-12-15 20:10:01 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a27980-53d1-7012-a5e4-9a82ddde03e3；2026-12-15 19:39:42 UTC+08:00；stream disconnected before completion: Upstream service temporarily unavailable
- 01a27950-ee5d-7902-8d59-ebed84bc138e；2026-12-15 18:47:56 UTC+08:00；stream disconnected before completion: Encrypted function output content could not be decrypted or decoded. The conversation history carries encrypted reasoning from another line; start a new conversation and retry.


### A5-离线语义运行时与单包验收

来源 thread：01a2795a-7701-7722-9389-f1e5e63f01f2；cwd：C:\Users\xyh\Documents\Codex\2026-12-15\sampan-offline-runtime；创建 2026-12-15 18:58:21 UTC+08:00；最后更新 2026-12-15 22:24:27 UTC+08:00。

来源 turn：01a279f6-39c7-78d3-a990-ae1515ef0607；2026-12-15 21:48:29 UTC+08:00 至 2026-12-15 22:24:27 UTC+08:00。历史结果报告：

分支 `codex/sampan-offline-runtime`，HEAD `72dd0bfc6131acc12786d4ee6646d4f4c149a872`。脏工作树包含继承的 A1–A4 文件；本次 patch 仅涵盖 8 个 A5 文件，未纳入离线资产审计 JSON。

源码 patch：[offline-runtime-source.patch](/C:/Users/xyh/Documents/Codex/2026-12-15/sampan-offline-runtime/outputs/offline-runtime-source.patch)，SHA256 `0b53693eab5e8627a56288262e6b09f8de0fcad2620acf89b478a3ef18594e51`。`git apply --check` 通过；`--numstat` 为 351 行新增、10 行删除；从 dirty baseline 重放后，8 个文件内容均与任务树一致。

静态改动接入受管本地 embedding，保留旧 HTTP 配置，并更新 CMake、package 和 preflight 检查。preflight 因任务树尚无 runtime staging、GGUF、模型许可证和 package 输出而返回 1。基线缓存目录有 runtime，但本轮未复制；模型及其许可证仍未找到，不能视为打包通过。构建、下载、模型运行和打包均未执行。A0 已收到 patch 路径及验证记录。

来源 turn：01a279cb-acfb-7380-a892-fa5581187e29；2026-12-15 21:02:00 UTC+08:00 至 2026-12-15 21:07:51 UTC+08:00。历史结果报告：

已修正 patch，hunk 头为 `@@ -0,0 +1,221 @@`：[offline-assets-audit.patch](/C:/Users/xyh/Documents/Codex/2026-12-15/sampan-offline-runtime/outputs/offline-assets-audit.patch)。

`git apply --check` 通过；`git apply --numstat` 显示 `221  0`。我在临时 Git 目录关闭 `core.autocrlf` 后实际应用，生成的 JSON 为 8,539 字节，SHA256 与源文件一致：`e0a2c5a92f682189dac708770300161d78b6897cdbd64b34aaca3d6daeb53dcd`。

Patch SHA256：`bb4970621623ada6b4aabecb3db77ec426f9bc895e4d9e2cf15dad601b815d63`。A0 已收到修正结果。

来源 turn：01a2799c-0e7b-7e92-b7a4-83af1b3f5eba；2026-12-15 20:10:00 UTC+08:00 至 2026-12-15 20:30:26 UTC+08:00。历史结果报告：

已核对并提交只读缓存清单：[offline-assets-audit.json](C:/Users/xyh/.codex/worktrees/sampan-offline-runtime/Sampan/tools/offline-assets-audit.json)，commit `72dd0bfc6131acc12786d4ee6646d4f4c149a872`。

两处基线缓存都含 llama.cpp b12359 runtime 文件，报告列出了每个文件的准确路径与大小。缓存中有 OpenMP 许可证文件，但没有 llama.cpp `LICENSE`；基线 `build/ai-search` 下没有找到 GGUF、Qwen 模型或模型许可证。检查的 Hugging Face、llama.cpp、Ollama 常见缓存目录也不存在。预计模型大小为 639,150,592 字节，此次未找到。

未下载、启动模型、构建、推理或打包；A0 已收到报告与提交信息。

来源 turn：01a2799c-0e7b-7e92-b7a4-83af1b3f5eba；2026-12-15 20:10:00 UTC+08:00 至 2026-12-15 20:30:26 UTC+08:00。历史结果报告：

已生成单文件审计 patch：[offline-assets-audit.patch](/C:/Users/xyh/Documents/Codex/2026-12-15/sampan-offline-runtime/outputs/offline-assets-audit.patch)。

- `git apply --check`：通过
- 变更统计：1 个文件，新增 221 行
- Patch SHA256：`43991f3366dbcb66dedfa740f921d9105adabdd82b853fc74f5483981c83a507`
- JSON SHA256：`e0a2c5a92f682189dac708770300161d78b6897cdbd64b34aaca3d6daeb53dcd`

报告明确记载 GGUF 模型与模型许可证未找到，且 package/portable 验证未运行、不能据此认定通过。未运行模型、下载或构建；A0 已收到 patch 信息。

来源 turn：01a2795a-834e-79d3-9d72-f8a92b88ae73；2026-12-15 18:58:24 UTC+08:00 至 2026-12-15 19:58:21 UTC+08:00。历史结果报告：

已完成并本地提交静态 preflight 脚本：`750878045a3778b8605b7731f2739d4e5fcd06d9`。脚本会检查设置保留、稳定 provider 身份、loopback/offline 配置、进程清理路径、打包清单和所需文件，并生成 JSON 与文本结果：[preflight-sampan-offline.ps1](C:/Users/xyh/.codex/worktrees/sampan-offline-runtime/Sampan/tools/preflight-sampan-offline.ps1)。

静态检查已运行，没有启动模型、下载或构建。结果指出 runtime/model staging、三份许可证、打包脚本中的离线资产清单和 portable 输出仍缺失；结果文件在 [offline-preflight.json](C:/Users/xyh/.codex/worktrees/sampan-offline-runtime/Sampan/build/ai-search/offline-preflight.json) 和 [offline-preflight.txt](C:/Users/xyh/.codex/worktrees/sampan-offline-runtime/Sampan/build/ai-search/offline-preflight.txt)。

离线 runtime 的生产改动仍未提交，也没有完成实际 embedding、生命周期或 portable 验收；当前没有 A5 进程在运行。重型验证按共享调度要求暂缓，A0 已收到状态、提交和后续验证需求。


### A6-独立审查与滚动验收

来源 thread：01a2795e-3f30-7031-8e47-2ead151fdf28；cwd：C:\Users\xyh\Documents\Codex\2026-12-15\sampan-independent-review；创建 2026-12-15 19:02:29 UTC+08:00；最后更新 2026-12-15 19:57:01 UTC+08:00。

来源 turn：01a27983-ad65-7903-8917-1bc610020d94；2026-12-15 19:43:22 UTC+08:00 至 2026-12-15 19:57:01 UTC+08:00。历史结果报告：

已在独立 worktree 的 `codex/sampan-b3-contract` 分支新增候选契约文件：[sampan-scope-ranking.candidate.test.mjs](C:/Users/xyh/.codex/worktrees/sampan-b3-contract/Sampan/tests/contracts/sampan-scope-ranking.candidate.test.mjs)。

文件基于已核实的源基线 `6f8366153a758e9404cb5e635535205e7801775b`，包含 scope 先于 top 400、少于 limit 时的返回数量、Windows 路径边界、空 query、generation 变化与取消、BM25 命中集合及候选上限和原排序回退等 **mock 契约**。基线哈希、真实 API 签名、A5 适配说明和停线条件也记录在文件头。SAG-Wiki 与 SAG-Benchmark 的指定提交已核对，并标明为研究参考，不是拟嵌入依赖。

目前只有这一个未跟踪文件；未改生产代码、未提交或推送，也未运行测试、构建或索引。该文件是候选测试，不代表真实 runtime 已验证。

来源 turn：01a27975-a3ae-70b0-bdc5-ec4def32a403；2026-12-15 19:28:03 UTC+08:00 至 2026-12-15 19:33:35 UTC+08:00。历史结果报告：

A3 提交 `4d41a4c` 的静态审查已完成，结论和轻量验证需求已发给 A0。**未发现可证的 P1/P2；未运行测试、构建或其他重型任务。**

我核对了候选数上限、默认关闭开关、全文读取统计、rerank 发布时机和回退路径：BM25 只在显式开启、非正则匹配且候选少于结果上限时启用；读取命中后会继续消费同一数据流至 EOF，统计不取自 snippet；扫描未完整结束或统计不完整时会保留旧排序。每个 worker 使用独立 scanner 和统计器，共享 BM25 更新由锁保护。UTF-8/UTF-16 解码跨 chunk 处理，并检查尾部不完整编码。

之前提出的候选 gate 和 ASCII token 分配顾虑，在这次提交中已有相应处理。同文件预览刷新不在这 9 个提交文件内，不能据此确认 A2 的修复。

后续轻量验证重点是并发扫描、Unicode chunk 边界和截断回退；等待共享调度窗口，使用 `jobs=1`。PG-19 验收继续暂缓。

来源 turn：01a2795e-53a9-7a21-814e-9c189da5d9a9；2026-12-15 19:02:34 UTC+08:00 至 2026-12-15 19:16:47 UTC+08:00。历史结果报告：

A1/A4 只读初审已发给 A0。我没有启动测试、构建或后台任务。

- **P2：`reading_tasks` 的输出与 schema 不一致。** [`McpTools.cpp`](C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/src/mcp/McpTools.cpp) 第 2160–2166 行的任务元素 schema 没声明 `items`、`item_count`、`created_at`，但第 3336–3343 行返回这些字段。`reading_task_status` 也会原样返回账本任务对象；第 2179–2192 行的 schema 未声明其中的 `created_at`、`updated_at`。`object()` 默认禁止额外属性（约第 143–149 行），严格客户端可能拒绝这些结果。建议让 schema 覆盖实际返回字段，并做轻量输出契约检查。
- **P2：A4 接入指南的账本说明过时。** [`docs/sampan-ai-search.md`](C:/Users/xyh/.codex/worktrees/codex/sampan-research/WinShunLite-early/docs/sampan-ai-search.md) 第 59、85 行仍称阅读账本由调用 Agent 维护；A1 已提供持久账本工具。建议改为引导使用 `reading_task_*`，并在工具表中列出这些工具；自动摘要仍由 Agent 负责。

A1 的静态审查未发现可证的原子摘要、权限可见性或重试计数问题。PG-19 验收仍应暂缓；轻量单测和 MCP schema 检查待共享调度允许后再运行。


删除调用真实回执：

```json
{
  "sourceThreadId": "01a2791e-2400-7021-bd70-e8960a7600fd",
  "archive": "E:/My_New/Sampan-Pro/PROJECT-ARCHIVE.md",
  "coverage": "后续来源原始交付回执 + evidence/conversation-sources/01a2791e-2400-7021-bd70-e8960a7600fd.json",
  "result": {
    "content": [
      {
        "type": "text",
        "text": "{\"source\":\"codex\",\"threadId\":\"01a2791e-2400-7021-bd70-e8960a7600fd\",\"hostId\":\"local\",\"deleted\":true}"
      }
    ],
    "isError": false
  }
}
```

删除调用真实回执：

```json
{
  "sourceThreadId": "01a2791d-f3ef-79f0-a73d-9c4e81a045f7",
  "archive": "E:/My_New/Sampan-Pro/PROJECT-ARCHIVE.md",
  "coverage": "后续来源原始交付回执 + evidence/conversation-sources/01a2791d-f3ef-79f0-a73d-9c4e81a045f7.json",
  "result": {
    "content": [
      {
        "type": "text",
        "text": "{\"source\":\"codex\",\"threadId\":\"01a2791d-f3ef-79f0-a73d-9c4e81a045f7\",\"hostId\":\"local\",\"deleted\":true}"
      }
    ],
    "isError": false
  }
}
```

删除调用真实回执：

```json
{
  "sourceThreadId": "01a2791e-7e12-7693-936b-f5771032e18a",
  "archive": "E:/My_New/Sampan-Pro/PROJECT-ARCHIVE.md",
  "coverage": "后续来源原始交付回执 + evidence/conversation-sources/01a2791e-7e12-7693-936b-f5771032e18a.json",
  "result": {
    "content": [
      {
        "type": "text",
        "text": "{\"source\":\"codex\",\"threadId\":\"01a2791e-7e12-7693-936b-f5771032e18a\",\"hostId\":\"local\",\"deleted\":true}"
      }
    ],
    "isError": false
  }
}
```

删除调用真实回执：

```json
{
  "sourceThreadId": "01a2791e-2611-7930-a59a-d72387867817",
  "archive": "E:/My_New/Sampan-Pro/PROJECT-ARCHIVE.md",
  "coverage": "后续来源原始交付回执 + evidence/conversation-sources/01a2791e-2611-7930-a59a-d72387867817.json",
  "result": {
    "content": [
      {
        "type": "text",
        "text": "{\"source\":\"codex\",\"threadId\":\"01a2791e-2611-7930-a59a-d72387867817\",\"hostId\":\"local\",\"deleted\":true}"
      }
    ],
    "isError": false
  }
}
```

删除调用真实回执：

```json
{
  "sourceThreadId": "01a2795a-7701-7722-9389-f1e5e63f01f2",
  "archive": "E:/My_New/Sampan-Pro/PROJECT-ARCHIVE.md",
  "coverage": "后续来源原始交付回执 + evidence/conversation-sources/01a2795a-7701-7722-9389-f1e5e63f01f2.json",
  "result": {
    "content": [
      {
        "type": "text",
        "text": "{\"source\":\"codex\",\"threadId\":\"01a2795a-7701-7722-9389-f1e5e63f01f2\",\"hostId\":\"local\",\"deleted\":true}"
      }
    ],
    "isError": false
  }
}
```

删除调用真实回执：

```json
{
  "sourceThreadId": "01a2795e-3f30-7031-8e47-2ead151fdf28",
  "archive": "E:/My_New/Sampan-Pro/PROJECT-ARCHIVE.md",
  "coverage": "后续来源原始交付回执 + evidence/conversation-sources/01a2795e-3f30-7031-8e47-2ead151fdf28.json",
  "result": {
    "content": [
      {
        "type": "text",
        "text": "{\"source\":\"codex\",\"threadId\":\"01a2795e-3f30-7031-8e47-2ead151fdf28\",\"hostId\":\"local\",\"deleted\":true}"
      }
    ],
    "isError": false
  }
}
```


## 补充证据与本轮删除收据

用户指定的早期 heap-merge/BM25 候选文件已作为证据副本保存；D:/Wu/WinShunLite-early 原件未改动、未删除，也未应用到产品工作树。源 git 状态为 SearchEngine.cpp tracked dirty、tst_lexicalindex.cpp untracked。文件、字节数与 SHA256 见 evidence/cross-worktree-bm25/manifest.json，副本位于 evidence/cross-worktree-bm25/；patch 由原工作区 git diff --binary 生成。副本只保全来源，不证明行为已验证或已进入 Pro 集成代码。

- 01a2791e-2400-7021-bd70-e8960a7600fd：归档覆盖确认后调用 delete_thread，工具原始结果 {"source":"codex","threadId":"01a2791e-2400-7021-bd70-e8960a7600fd","hostId":"local","deleted":true}
- 01a2791d-f3ef-79f0-a73d-9c4e81a045f7：归档覆盖确认后调用 delete_thread，工具原始结果 {"source":"codex","threadId":"01a2791d-f3ef-79f0-a73d-9c4e81a045f7","hostId":"local","deleted":true}
- 01a2791e-7e12-7693-936b-f5771032e18a：归档覆盖确认后调用 delete_thread，工具原始结果 {"source":"codex","threadId":"01a2791e-7e12-7693-936b-f5771032e18a","hostId":"local","deleted":true}
- 01a2791e-2611-7930-a59a-d72387867817：归档覆盖确认后调用 delete_thread，工具原始结果 {"source":"codex","threadId":"01a2791e-2611-7930-a59a-d72387867817","hostId":"local","deleted":true}
- 01a2795a-7701-7722-9389-f1e5e63f01f2：归档覆盖确认后调用 delete_thread，工具原始结果 {"source":"codex","threadId":"01a2795a-7701-7722-9389-f1e5e63f01f2","hostId":"local","deleted":true}
- 01a2795e-3f30-7031-8e47-2ead151fdf28：归档覆盖确认后调用 delete_thread，工具原始结果 {"source":"codex","threadId":"01a2795e-3f30-7031-8e47-2ead151fdf28","hostId":"local","deleted":true}


## 与 Light 负责人确认的共享来源边界

来源：Light 愿景线程 01a27c88-7f38-7460-9d9e-72f89d001ca3 在 2026-12-16 发来的协调回执。A16（01a27a2f-7dd3-7652-a16a-f9202e19d99a）是静态隔离 GUI 流程限制；A20（01a27a3d-5f29-7113-85e1-eb45ce90b3ab）是共享 query 语法、ASCII 折叠及引号/OR 解析；A36（01a27a5d-721f-7972-8bf8-6de66113191e）是竞品证据口径及部署许可证尚未核实。该负责人报告已读全部可用 turn，没有新的 Pro 运行交付。这三条核心发现由 Light 唯一档案保存，Pro 仅记录边界引用；唯一删除 owner 为 Light，Pro 不并发删除。

A6 的未跟踪候选契约另已保全：evidence/cross-worktree-bm25/sampan-scope-ranking.candidate.test.mjs，12966 bytes，SHA256 d983bd9cbf50f234ea7ed4b56fe2142b83082c271d3c01a76bbc153695348400；原件仍留在 sampan-b3-contract/Sampan/tests/contracts/。仅保全，未运行测试。


## 原始内容搜索愿景来源完整覆盖（2026-12-16）

来源 thread：01a27559-d0b4-7540-8041-d7a8be4f4759；已读全部可用13个turn（2页turn、5页item）。来源审阅：evidence/source-reviews/01a27559-d0b4-7540-8041-d7a8be4f4759.json。主要来源turn：01a2755a-575e-7430-ba97-8c7325525b81、01a2755d-1849-7632-9f71-0e51735baae5、01a2755f-e816-77f3-8e3f-0d9cd0d2cfca、01a2756d-2501-7b70-911b-a407ea102e1d、01a27571-56e5-7d03-9c2d-df73da2b2ea0、01a27574-6846-7e52-8172-440ce55bcf6c、01a2757c-8ec7-7b52-87b5-4cf3ff6ae5d2、01a27703-e710-7193-828d-df9315ca59f9、01a27713-e552-7cd2-b576-af9ea638b7f8。归档日期：2026-12-16，北京时间。

愿景：原版保持轻量快速；Pro保留原有能力，增加可靠、完全本地的全文检索，面向代码、书籍、PDF、Office等资料。结果应能核对原文与来源位置，并逐步具备过滤、批量阅读、进度继续、新鲜度说明和MCP/CLI接入；搜索词与内容不上传。OCR是可选后台重型能力，语义检索需先证明准确性与资源成本。早期速度、内存和索引成本数字是预算或目标，不是已完成测量。

研究依据：SQLite FTS5、ripgrep、Tesseract/OCRmyPDF、Windows Search、Tree-sitter与MCP资料；保留docs/research/sampan-ai-search.md及既有论文。早期Claude/豆包速度比较因条件不一致已被纠正，不得作性能基准。

历史报告曾称隔离书库索引、EPUB提取、定向测试与MCP调用通过，也出现正文索引为零、立即扫描和构建对象文件权限冲突；这些是历史对话报告，本轮未复现，不能据此认定当前实现或完整验收通过。完整格式提取、新鲜度、资源占用、GUI来源位置仍需独立证据，OCR/语义未证明完成。原来源cwd为D:/Wu/WinShunLite-early，Pro产物来自独立worktree；以具体提交和产物辨归属，不混入Light ChineseForms/OpenCC。

处理：该原始愿景来源暂保留，当前Pro愿景/归档执行对话也保留；不因摘要落盘宣称来源已删除。


### A34 ReadingLedger PG-19 run sheet

来源 thread：01a27a5d-0a22-72a0-af31-0c0ceb68623d；cwd 为 Light 工作区 `D:/Wu/WinShunLite-early`，内容归 Pro。关键 turns：`01a27a5d-2a64-7c61-a179-2a76992b35f3`、`01a27a6e-d78c-7f50-becf-ca9be36cdfdb`。来源只整理 PG-19/new-host run sheet，没有真实 validator、MCP、索引、构建、测试或 GUI 运行。历史 `tst_readingledger` 1/1 是单元测试证据，不能代替 PG-19 或新宿主恢复验收。证据索引：`C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/docs/validation/ai-search/reading-ledger-pg19-ready.md`、`C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/build/reading-ledger/Testing/Temporary/LastTest.log`；PG-19语料：`C:/Users/xyh/.codex/worktrees/ai-search/Sampan/build/ai-search/real-library/pg19-sample/books`，历史统计193 TXT、82,710,204 bytes。执行步骤、响应断言与隔离要求见来源 turns；语料与恢复均未在本轮验证。


### A27 静态BM25演示语料

来源 thread：`01a27a4d-6bb2-72a3-84a1-dc9d0fbc0844`；来源 turn：`01a27a80-d84b-7123-a325-c2b051e4e377`。交付原在 `C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan/build/search-demo-corpus/`，已保全到 `E:/My_New/Sampan-Pro/evidence/search-demo-corpus/`，manifest记录4文件逐文件长度与SHA256，复制后校验一致。静态预期：查询 `amber`，匹配集N=2、avgdl=60、df=2；`02-short.txt`（tf=1,dl=10，score≈0.2766258103）预期高于`01-long.txt`（tf=2,dl=110，score≈0.2030923671）。Oracle、排序和预览均未运行；此包不构成BM25实测验收。


## D盘副本删除核对（2026-12-16）

对唯一提供了来源与逐文件清单的候选 `D:/Wu/WinShunLite-early`，3项均与E盘证据副本长度及SHA256匹配：`src/core/SearchEngine.cpp` 211443 bytes、`tests/tst_lexicalindex.cpp` 2795 bytes、`SearchEngine.cpp.patch` 9067 bytes。核验值见 `evidence/cross-worktree-bm25/manifest.json`；原件/补丁与E盘副本散列全部相同。该D路径是Light活动工作树 `feat/product`，`git status` 显示多个dirty文件（含Light论文/专题、IndexService、SearchEngine、LiteApp、测试，以及Pro归属BM25测试）；其中源文件与测试属于待保全dirty信息，目录不是纯备份。故删除0个D盘文件、0 bytes。工作树与原件继续保留；不得依据此manifest删除整个D目录。其他D盘候选无已核实完整manifest，未删除。
