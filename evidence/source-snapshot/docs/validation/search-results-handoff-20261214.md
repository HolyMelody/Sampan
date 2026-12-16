# 飞舟 Sampan 搜索体验问题交接（2026-12-14）

## 交接目的

本文件最初记录 2026-12-14 对 `hh` 相关性及 `md/pdf` 滚动问题的调查。该调查阶段“停止、不改代码”的授权已被 2026-12-15 的新任务覆盖；下面保留的旧现场结论按其采集时间理解。

## 当前分页收尾状态（2026-12-15）

- Name 列排序使用索引游标分页；Rank 的最匹配、最新、最早、打开最多使用每次扩大 300 条 limit 并重算完整有序前缀，最多 4800 条。达到上限仍有结果时停止续页，状态栏应显示“仅显示前实际条数 · 共 total 条”。
- 修正了时间排序测试夹具：此前使用 10–50 的时间戳被 `knownTime()` 视为无效时间；测试改用有效时间戳，并按完整前缀断言全局顺序。Rank grow 页返回前现在对照查询起止 generation/revision 及索引 Building/Refreshing 状态；非收官页查询中发生变化也返回 stale。
- 使用 `scripts/devshell.ps1` 在 MSVC 环境构建 `WinShunLite`、`tst_searchpresentation`、`tst_namepaging`、`tst_litepaging`；精确 CTest `^(tst_searchpresentation|tst_namepaging|tst_litepaging)$` 通过 3/3。QtTest 明细：`tst_searchpresentation` 16/16、`tst_litepaging` 8/8；`tst_namepaging` 通过。`tst_hhsearch` 未加入本轮命令。旧 `result.txt` 中 10 passed / 1 failed 是修复前记录，不代表本轮结果。
- SearchPresentation 覆盖 Rank 起止快照变化（含查询过程中变更）、Newest/Oldest 完整前缀、All 下 app 与 Place 快捷方式去重及精确 total；LiteApp/LiteWindow 定向测试覆盖迟到请求、整前缀更新、打开次数重排、截断状态与锚点恢复。
- 隔离窗口验收通过真实 `LiteApp`/`LiteWindow` 与定向滚轮消息，覆盖最匹配、最新、最早、打开最多从 300 续到 600、打开次数重排、旧请求过滤和 4800 上限提示/pending 关闭。测试未调用正式产品启动入口、未扫描磁盘，也未读取 `build/pageacc`。原始日志和截图保留在 `build/paging-gui`；人工滚轮手感及真实用户索引规模仍未验收，`md/pdf` 现场投诉也未在产品 GUI 复现。
- 分页收尾代码提交为 `756bf7a9`，已推送 Gitee `feat/product`；精选验收见 [search-paging-20261215](search-paging-20261215/README.md)。此前“未推送/未完成 GUI”的记录是较早状态。`build/pageacc` 及其索引副本均保留。

后续混拼、快捷键及 CLI 维护后的最新构建与定向复跑为 CTest 5/5，LiteApp 用例现 11/11；证据见 [sampan-maintenance-20261215](sampan-maintenance-20261215/README.md)。这组更新后的定向验证仍不代表完整核心套件或全产品验收。

可直接复制给下一位 Agent 的完整提示词另存于 `D:\Wu\codex提示词\Sampan-搜索结果可达性与相关性-下一Agent提示词.md`。该目录只放提示词文件，不放总结、日志或其他材料。

## 原始调查结论（2026-12-14）

1. **代码已确认普通名称搜索只取最多300条结果。** `LiteApp::doSubmitSearch` 将名称请求的 `request.limit` 设为300，完成后 `onResultsReady` 把引擎返回的这批结果交给 `LiteWindow::setNameResults`。
2. **总计数和列表行数来自不同字段。** 状态栏使用 SearchEngine 计算的 `total`。GUI 类型条计数通过单独的 `typeCounts` 通知返回。总数很大并不表示 GUI 已经拿到或绘制了同样多的行。
3. **未找到 GUI 名称结果的后续分页通道。** LiteWindow 的 `maxResultScroll`、滚轮目标和滚动计时器都按当前 `m_rows` 计算。代码中没有列表到底后发起下一页 SearchEngine 请求的机制。当前交互最多只能浏览本次请求载入的300行。**（2026-12-15 补记：这是调查当时的结论，后来已由分页实现及隔离窗口验收取代；当前契约和证据见上方“当前分页收尾状态”。）**
4. **用户所说“滑几十条就滑不动”仍未复现。** 静态代码支持“固定批次、没有续取”的问题，但不足以证明这次可见行数为什么少于300，或滚轮到底时窗口状态如何。不能把二者写成已经确认的同一个根因。
5. **`md/pdf` 的 236,379 仍未现场核实。** 之前关于它可能对应类型条或别的计数口径的判断仍是待核实；本轮新收到的截图是 `hh` 搜索界面，不是 `md/pdf` 现场，不能用它解释 236,379，也不能确认滚动表现。
6. **本轮收到的 `hh` 截图确认了分组顺序，但未闭环具体匹配。** 截图显示“全部”/名称排序时，前四行是系统入口，文件结果排在其后；截图还同时显示“不限 1,231”和底栏“300 个结果”。截图能证明当时画面呈现，不包含完整路径、父目录、索引 revision、匹配通道及分数组成，前四项逐条为何匹配 `hh` 仍待归因。
7. **`hh` 的分类顺序根因已由源码确认。** SearchEngine 对 `Scope::All` 的普通名称查询先收集 apps/places，按它们各自的匹配分数稳定排序，再把索引文件/文件夹结果附在其后；没有将两类合并后按 Name 做全局排序。因而 Name 排序下“系统入口在前、文件在后”是 All 混合结果的实现行为，不等于已证明系统入口比字面文件名更相关。各行的实际命中原因仍需原始记录。
8. **截图中的 1,231/300 在“同一请求、无类型筛选”的条件下与当前代码不相容。** `NameTypeCounts.all` 与主名称匹配共用索引全量计数；`total` 初值也取相同 `out.totalMatches`。即使 All 混合分支从当前返回行中删除与 apps 重复的索引项，`results` 最多只有300行，所以去重最多扣300；匹配 apps/places 只会给 `total` 加项。对截图的 1,231 来说，All 分支之后的 `total` 至少为931，收藏处理也不会把同一项净扣掉。因此状态栏300不能由 `request.limit=300` 解释，也不能在同一常规请求下由已检查的 SearchEngine 路径产生。截图两个数字仍未归因：先确认“不限”数与状态栏是否对应同一 request id、同一输入/范围/过滤和二进制版本；若全部相同，则需要把它当作一个待复现的运行时/代码行为矛盾，继续定位真实生效代码路径。不得直接判为已确认 bug 或将差异归因于分页上限。

## 代码证据入口

- `src/lite/LiteApp.cpp:703` 普通名称查询上限 `request.limit = 300`。
- `src/lite/LiteApp.cpp:734` 内容搜索 `maxContentResults = 300`，它与本次名称搜索分页问题不同。
- `src/lite/LiteApp.cpp:768` 起的 `onResultsReady` 接收一批结果和总命中数。
- `src/lite/LiteApp.cpp:807` 状态计数读取 `total`，不是 `results.size()`。
- `src/lite/LiteApp.cpp:892` 起 `onTypeCounts` 处理类型条的独立计数。
- `src/lite/LiteQuery.cpp:259-270` `md/pdf` 语法会被解析为名称词 `md` 加 `.pdf` 类型筛选；因此该输入的“不限”总候选计数与当前 PDF 结果数可能不同。它不适用于本轮 `hh` 截图。
- `src/core/SearchEngine.cpp:2123-2334` All 混合结果路径：收集 apps/places、按匹配分数稳定排序、把该组置于索引结果前，并仅截返回的 `results` 行数；Name 排序没有对合并列表全局重排。
- `src/core/SearchEngine.cpp:1982` 索引名称匹配的 `total` 取 `out.totalMatches`；`:2264-2276` All 分支随后增加 app/place 数，并减去与应用重复的索引行；`:2600` 将结果与 `total` 一起发出。
- `src/lite/LiteApp.cpp:807` 状态数使用 SearchEngine `total`，没有裁到 `request.limit`；`:736-749` 为类型条独立请求各类计数。
- `src/lite/LiteWindow.cpp:1812` `setNameResults` 清空并设置当前行集合。
- `src/lite/LiteWindow.cpp:2175` `pageSelection` 只基于已持有 `m_rows` 做键盘分页。
- `src/lite/LiteWindow.cpp:2665` `maxResultScroll` 把当前所有行高度相加，减去可视区高度。
- `src/lite/LiteWindow.cpp:5338` 起 `WM_MOUSEWHEEL` 只调整当前列表的滚动目标。
- `src/lite/LiteWindow.cpp:5728` 起滚动计时器将位置限制到 `maxResultScroll()`。
- `src/core/SearchEngine.h` 与 `src/core/NameSearch.h` 应作为后续 API 设计入口。当前已查到的 GUI 代码没有暴露 offset/cursor 接口。
- `src/lite/LiteQuery.cpp` 定义类型/扩展名语法。`md/pdf` 的具体解析结果需要结合完整解析代码和运行样本确认，不应未经验证就当作类型条中的一个“文档”标签。

## 这轮实际操作与证据界限

- 仓库状态读取：分支 `feat/product`，HEAD `ee35370a2f28e8b0bfc20a33be6a87ea8aa04aea`。
- 当前有一个名为 `Sampan` 的进程 PID 13428，但 `MainWindowHandle=0`、窗口标题为空，进程路径不可读。没有发消息、模拟滚轮或更改用户界面。该 PID 不是边界提示中的部署实例 PID 20608。
- desktop-tree 技能只读 doctor 执行成功，16 PASS、1 WARN、0 FAIL、5 SKIP。其 `look.ps1 -App Sampan.exe` 返回 `APP_NOT_FOUND`，因此没有得到现场 GUI 树或 OCR 原文。另收到用户提供的 `hh` 截图并据画面记录当前显示；截图素材不在仓库，也未复制。Doctor 输出未保存到验收日志，不能称为产品实测证据。
- 没有运行 Sampan 查询、CLI、构建、测试、性能测量或索引扫描。`hh` 的截图观察是用户提供的静态画面，不是本 Agent 现场复现；`md/pdf` 与“几十条停止滚动”的现场现象仍为 **NOT RUN / 待现场复现**。
- 本轮只做只读源码和日志查阅以及用户要求的文档保存。两份仓库文档单独提交，未暂存已有九个代码文件的修改，未推送。本文所列 HEAD 为调查开始时状态，交接后的文档提交以 `git log -1` 为准。静态代码证据原文另存于 `D:\Wu\accept\E\E-search-results-handoff-20261214.log`，其中记录了 git 状态、代码行位置和进程读数，不代表 GUI 实测通过。

## `hh` 搜索相关性上下文

此前提交 `9a35cbf1` 在论文 §10.11 写入短词投诉线索，提交 `ee35370a` 补充 WAND、BM25F 和短词评测边界。核心结论如下。

- WAND 降低既定评分模型下 Top-K 的求值工作量，不能判断拼音首字母命中是不是用户意图。
- BM25/BM25F 可用于内容和多字段文本相关性研究，不能替代文件名字面、前缀、拼音、缩写之间的意图区分。
- 后续需要固定索引和查询集，逐条人工标相关等级，测 Precision@10、NDCG@10、完整召回，并保存命中通道和分数解释。
- 本轮 `hh` 截图显示前四行是系统入口、文件结果在其后，并可见“不限 1,231”与底栏“300 个结果”。这确认了画面层面的类别顺序和两个数字；没有完整路径、父目录及实际 query request 记录，不能把任一入口归因成拼音首字母、拼音、弱匹配、模糊、历史提升或字面命中。
- 排序机制已定位：`SearchEngine::search` 普通 All 查询在 `src/core/SearchEngine.cpp:2123-2334` 将 apps/places 放入 `ranked`，按其匹配 score 排序后整体置于索引结果前；没有按 `SortKey::Name` 对合并列表调用 `ResultOrder`。`ResultOrder` 的调用 `:2098` 仅属于 typed path 磁盘列举的 `byChoice` 合并分支，不能拿来说明普通 `hh` All 列表。
- 计数差异仍未归因。无类型筛选时，类型条 `all` 与主名称匹配 `out.totalMatches` 共用索引匹配计数；All 后处理会加 apps/places 等条目，且最多只能对当前不超过300条的返回页扣除重复应用行。因此在 chip 为1231时，同一请求的 All 状态数至少为931；截图的300无法由当前已核实路径产生。需要先核实 query/scope/filter/request id、运行版本和屏幕中的计数是否同属一次请求。若相同，必须进一步复现并跟踪运行时代码。

论文当前位置为 `docs/专题/本地文件搜索.md` §10.11。当前已在该节补入“名称结果列表的可达性投诉”条目，区分了固定300条和“几十条就停”的未归因状态。完整报告写在本文件。

## 仓库与验收总线索

- 工作区并不干净。已有未提交修改在 `src/core/FileIndex.cpp`、`src/core/FileIndex.h`、`src/core/IndexService.cpp`、`src/core/IndexService.h`、`src/core/SearchEngine.cpp`、`src/lite/LiteApp.cpp`、`src/lite/LiteApp.h`、`tests/product-consistency.ps1`、`tests/tst_core.cpp`。不得用 `git restore .`、`git reset --hard` 或批量暂存覆盖这些修改。
- 现有脏改动大体涉及 FileIndex 语义修订号、内容候选的分段排序以减少额外大分配、CLI named-pipe 生命周期、B3 快照/真值对账脚本和相应测试。请先逐项读取实时 diff 和 `docs/validation/phase-20261214.md`，再判断是否与当前任务有关。不要因为本交接把这些代码改动并入本次文档提交。
- 最近文档提交：`9a35cbf1` 与 `ee35370a`。`mine` 和 `gitee` 是允许写入的远端；`origin` 的 LingCore/WinShun 只读。此前用户明确要求 GitHub 与 Gitee 同步。
- 基线冻结文件 `D:\Wu\frozen-index` 不得写入。部署实例 PID 20608 不得触碰。探针实例可以按先前授权停止，但本次交接没有必要停进程。
- `tests/acceptance.md` 是 2026-12-14 冻结判据，不许跑完后改阈值或范围。日志应放 `D:\Wu\accept\A-E`，命名唯一，不覆盖旧记录。代码修改要记录 MODIFIED、DIFF、VERIFICATION、ROLLBACK。

已有阶段证据摘要，不能扩大为产品全绿。

- A：冻结索引 SHA-256 为 `45E0E9954BC6FEBF1F22CB41C84DE731A18B6AD982AC6E139E5CFEA4CC349CA2`，确认日志 `D:\Wu\accept\A\A-baseline-confirmed-20261214-032500.log`。
- 金标准：原始字节解析器对 `a=1,277,809`、`png=68,398`、`.ini=1,812`；旧金标准11条 total 与新 wsab 对照11/11相同。证据 `D:\Wu\accept\A\P0-raw-parser-20261214-0114.log` 和 `D:\Wu\accept\A\P0-golden-diff-20261214-0140.log`。它们证明这三条计数及所列比较，不代表全查询或GUI完整性。
- B2：15/15查询完整返回，大小写敏感路径重复0，日志和完整结果位于 `D:\Wu\accept\B\B-B2-20261214-104717-102-dcae94f0.log` 及同名目录。
- B3：当前结果 INCONCLUSIVE。`D:\Wu\accept\B\B-B3-20261214-114400-930-f34a070b\summary.json` 显示真值集合发生变化，System32 有17个枚举错误；因此差集相等仍不能形成稳定真值的 PASS。CLI普通上限1000，也没有代表全量导出。
- S3：`D:\Wu\accept\B\stability-20261214-100106-9d4b594a.log` 记录本轮20/20扫描期文件命中。以前的0/20失败仍应保留。
- C：`D:\Wu\accept\C\C-C-20261214-112158-734-dcc20fe1.log` 显示创建、内容修改、改名、删除各20次。各类P50/P95/max分别为0.174/0.528/0.704秒、1.517/3.282/8.751秒、0.211/0.288/0.293秒、0.156/0.173/0.191秒。该工具将S3单列为 NOT RUN，不能宣称完整C总体验收结束。
- 完整产品验收仍未完成。2026-12-15 已按原日志复核 `tests/acceptance.md`：所测 23 条 entry-consistency total、该轮 S1–S5 和 C 四类样本有通过证据；B3 为 INCONCLUSIVE，B1、完整 gate、C 总体验收、D 和 E 仍有未完成项。产品四腿、新鲜度和稳定性没有可支持“完美产品”或极高失效率保证的完整证据。

## 剩余交接项

1. 合成索引下四种 Rank 续页与 cap 提示已由隔离窗口测试通过；后续仍需在另行授权的环境验证真实用户索引规模和人工滚轮体验，不能把本轮窗口测试扩大为这些场景已通过。
2. 若继续排查原始体验投诉，另行复现 `md/pdf` 的滚动与计数，以及 `hh` 首屏相关性；当前分页测试不构成这些现场问题的实测证据。

## 用户合作偏好

- 用户很看重速度和直接结论，时间紧，会多开窗口并安排多个 Agent。回答中文，先结论，避免长篇过程复述和反复询问常规选择。
- 用户希望合理并行，尤其把耗时查询与性能测试尽早启动，同时把稳定性、搜索准确度和体验作为核心。开新窗口前要留下可直接复制、足够具体的提示词。
- 用户强调“用户体验第一”，现在最关注搜索结果排序、命中数量与滚动到底能不能继续访问结果。解释时区分事实、机制推断、待归因和未测项。
- 用户要求相关结论回写论文，负结果保留，不能为了让闸门通过修改判据、阈值、scope或基线。
- 用户曾明确要求持续提交以及 GitHub/Gitee 同步。保护工作区其他人的未提交修改，按功能拆小提交。origin 只读。
- 用户授权充分利用本机工具、FastSH、桌面技能和可用算力；但仍须保护冻结索引和 PID 20608。

## 调查阶段的历史记录（2026-12-14）

- **MODIFIED**：`docs/专题/本地文件搜索.md` §10.11 加入结果列表可达性投诉，并链接本报告；新增本报告和下一 Agent 提示词文件。
- **DIFF**：该调查报告当时把“名称搜索最多300行、没有 GUI 后续分页通道”记为源码现状；这是实现前的历史状态，当前分页契约以本节顶部和专题文档 §10.11 为准。“滚几十条就停”“236,379 的意义”和具体 `hh` 命中细节仍是待复现调查项。
- **VERIFICATION**：调查阶段只查看 `LiteApp.cpp`、`LiteWindow.cpp`、`LiteQuery.cpp` 与既有验收日志，没有运行查询、构建、测试或性能测量。该阶段的 NOT RUN 不代表 2026-12-15 收尾验证状态。
- **ROLLBACK**：论文改动可按 `git diff -- docs/专题/本地文件搜索.md` 审阅，再用 `git restore -- docs/专题/本地文件搜索.md` 回退该文件；本报告可独立删除；外部提示词可独立删除。执行回退前检查并保留任何后续文档修改。
