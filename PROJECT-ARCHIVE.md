# Sampan Light 项目对话与证据归档

- 更新日期：2026-12-16（北京时间）
- 范围：飞舟 Sampan Light，Windows 本机文件名/路径搜索及简繁专项。
- 状态：持续归档；当前覆盖 3 条已完成整理的历史对话。其他旧对话仍待盘点和整理。
- 唯一归档文件：E:/My_New/Sampan-Light/PROJECT-ARCHIVE.md
- 产品边界：只把文件名/路径搜索的实现与证据归入 Light。PDF、Office、图片等文件内容全文搜索、OCR、内容索引与 BM25 属于 Sampan Pro，单独保留，不把 Pro 证据算作 Light 验收。

## 愿景与验收原则

Sampan Light 专注 Windows 本地文件名和路径搜索，借鉴并移植 Everything、WinShun 等产品的优秀搜索能力，也吸收市面开源搜索库中有价值的功能；目标是尽可能快、少占 CPU 和内存，同时功能全面、结果不漏不假、文件变化后尽快可搜，并尽量少争抢用户帧率和磁盘 IO。中文简繁专项应让简体或繁体输入都能找到对应文件名，同时保留真实路径和结果准确性。内容全文搜索另属 Pro，Light 保持轻量。

记录区分任务要求、静态代码审查、历史交付报告、可定位的编译/测试日志、真实程序启动、GUI/用户体验验收。来源对话没有提供原始文件或回执时，只能写成历史报告或线索，不升级成独立验证结论。负结果与未完成项保留。

愿景来源：本项目愿景对话 01a27c88-7f38-7460-9d9e-72f89d001ca3（2026-12-16，北京时间；当前会话收到其背景摘要，尚未完整读取其历史，因此只作为愿景来源，不计入以下已整理历史对话数量）。

## 历史对话记录

### 1. 名称搜索分页工作与转向 Pro

- 来源对话：01a27529-e739-7800-a057-843c950436fb。
- 整理线程完整读取 2 turns；用户任务时间为 2026-12-14 23:26（北京时间）。
- 用户任务 turn 01a27529-fa8e-7020-817e-4c6a17bdd26c：要求审查和修复名称搜索分页，覆盖四种 Rank 排序、去重、索引快照与刷新、迟到请求、状态清理及 4,800 条上限；计划构建相关目标、运行 tst_searchpresentation 和 tst_namepaging，再做隔离 GUI 验收。提示词列出的代码入口为 src/core/SearchEngine.cpp/.h、src/lite/LiteApp.cpp、src/lite/LiteWindow.cpp、tests/tst_searchpresentation.cpp、tests/tst_namepaging.cpp。这些内容证明的是任务范围和实现线索，不是任务完成。
- 当时可见的状态回执：工作树 HEAD ef774129，分支 feat/product，存在多项 dirty 修改及未跟踪测试文件；这条对话没有可用的构建、测试或 GUI 验收结果。对话要求核对 docs/validation/search-results-handoff-20261214.md 与 docs/专题/本地文件搜索.md，但不能证明核对或更新已经完成。
- 同对话后续 Pro 转向：用户 turn 01a27555-188d-7f71-9af9-46b8b77d87b8（2026-12-15 00:13，北京时间）要求内容搜索接管提示，涉及 PDF、Office、图片、TXT、EPUB、HTML、Markdown 等。只记录为产品线分界，不算 Light 实现或验收成果。
- 整理结论：分页任务在该对话中尚未执行；没有可记为通过的 build/test/GUI 结果。
- 证据路径：docs/validation/search-results-handoff-20261214.md、docs/专题/本地文件搜索.md（对话提及的待核对路径，不等同于本次复核过的原始证据）。

### 2. 结果可达性调查及早期分页尝试

- 来源对话：01a272f3-bfea-7b11-9c3a-fcf208f1dea8。整理线程分页读取了相关 turns；时间采用更正后的北京时间。
- 用户问题 turn 01a272f3-c45d-76f1-924a-0e296d218f2c（2026-12-14 13:08:27）：用户看到搜索结果并询问列表是否异常，随后启动结果可达性/相关性调查。
- 静态审查 turn 01a2739e-c2e7-7f40-a42e-d04cc65bc934（16:15:14）：报告称分页 API 草稿存在，但 SearchEngine 到 LiteWindow 调用链未闭合；尚需统一跨来源排序、总数/续页语义、失效处理并验证 GUI 触发。续接提示词见 turn 01a2737d-026f-7823-b601-2c6195a63e7f（15:38:22），路径 D:/Wu/codex提示词/Sampan-搜索结果可达性与相关性-下一Agent提示词-续接.md。
- 计数问题审查 turn 01a273fd-5739-7193-953d-51164106e88c（更正后 2026-12-14 17:58:33）：审查未通过，后续页中的 app/place 重复项虽从结果去重，total 却只扣第一页；本轮源码未构建，旧测试二进制不能证明当前源码，GUI 未验收。用户要求跨页去重与总数一致回归、相关构建/测试和隔离 GUI 验收，见 turn 01a27401-1c92-7181-8c5d-d393ca8bf5cd（18:02:40）。
- 隔离 GUI 记录：turn 01a27498-4a78-7520-87f6-7d7d07d977db（更正后 20:47:47）称分页去重修复和测试已写，但主要依据 Devin 回报、未重新运行；GUI log 中会话重置后首页仅 25 条，根因不明；SAMPAN_INSTANCE 隐藏豁免运行态未独立核实。用户后续报告 turn 01a274e8-8068-79a1-b0ac-6a024b9b9cb0（21:08:44）称隔离 GUI 出现“仅显示前 300 条 · 共 7xx”提示，截图 D:/Wu/WinShunLite-early/build/pageacc/trunc2.png。同一报告称四种 Rank 顺序最初无法安全分页，曾转为显式截断提示；用户随后要求参考扩大 limit 重取/续页，见 turn 01a27504-05c2-7030-b0c2-d8177e77c56e（22:45:28）及 01a2751c（23:12:36）。
- 后续回报：turn 01a2772a-d45f-7773-a8c4-6c73bc5e0e13（2026-12-15 08:47:05）称写入 6 项修复，但尚未编译验证。最终报告 turn 01a27736-0efe-7850-9256-8bde741177b0（08:59:23）记录 tst_searchpresentation 为 10 pass/1 fail，rankGrowPagesByNewestAndOldest 期望 tn2.txt、实际 tn0.txt；tst_namepaging 报告通过，但 CTest 尝试时缺少 tst_hhsearch.exe，整体不能记作通过。GUI 续页未验收。另有 grow 查询仅在收官页校验 generation/revision，存在混合索引快照线索。
- 报告所列证据路径：build/paging-gui/result.txt、build/paging-gui/Testing/Temporary/LastTest.log、build/paging-gui/build-targeted.log、build/paging-gui/build-release-targeted.log。Sampan.exe 和两个测试 EXE 被报告为存在，但日志显示构建可能未完整完成。本归档记录的是对话内报告，未独立读取这些文件。
- 未完成项：四种 Rank 续页与全量前缀行为、GUI 续页体验、索引版本变化期间快照一致性尚无完整通过证据。该混合对话中的 Pro BM25/OCR/内容搜索不可归入 Light。

### 3. 分页维护、简繁专项及验收状态

- 来源对话：01a27738-ca57-7cb3-994e-47cd104c50ce，标题“0201-维护与完善”。整理线程报告完整读取 20 turns，覆盖 2026-12-15 09:02–22:06（北京时间）。
- 早期现象：名称搜索显示约 236,379 个结果，但用户向下滚动数十条后认为列表没有继续。静态源码审查确认 GUI 单次最多取 300 条且没有滚动续载通道；用户现场“只看到几十条”的表现当时没有独立复现。证据路径 docs/validation/search-results-handoff-20261214.md。来源 turns 01a27795-1b92-70c0-85b8-b9e7a14111ef、01a27738-e16a-74c2-92f1-8b69eb078629。
- 后续分页方案约定：Name 列按游标分页；四种 Rank 排序逐次扩大 limit，每次重算并替换完整结果前缀；每页校验索引快照；每批增加 300 条，最多 4,800 条；到上限后结束续页/pending，并显示实际显示数量和 total。来源 turns 01a27769-d9ef-72d0-bc3f-b6aac720542a、01a27795-1b92-70c0-85b8-b9e7a14111ef、01a27738-e16a-74c2-92f1-8b69eb078629。
- 早期 Rank 时间排序用例失败，整理报告称夹具时间戳 10–50 被 knownTime() 视为未知时间；后来改用有效时间戳并保留完整排序断言。索引 revision/generation 变化时的 stale 检查也补了定向用例。来源 turns 01a27769-d9ef-72d0-bc3f-b6aac720542a、01a27738-e16a-74c2-92f1-8b69eb078629。
- 对话内交付回报称 WinShunLite、tst_searchpresentation、tst_namepaging 构建成功，早期定向测试 2/2 通过；后续隔离 LiteApp/LiteWindow 合成索引测试覆盖四种 Rank 滚轮续页、全局前缀、旧请求过滤和 4,800 上限提示，记录路径 docs/validation/search-paging-20261215/README.md。属于对话中的交付回报，没有附可在本归档中独立复核的原始日志。
- 合成隔离窗口不能证明真实用户索引规模、人工滚轮手感或原 md/pdf 反馈已解决。曾因可用索引副本会显示真实用户目录路径而停止 GUI 验收；对话要求保留 build/pageacc、D:/Wu/frozen-index 和隔离副本。来源 turns 01a27738-e16a-74c2-92f1-8b69eb078629、01a27769-d9ef-72d0-bc3f-b6aac720542a。
- 简繁专项：对话报告提交 102d25b4 已推送 Gitee feat/product；其后没有新的构建、核心定向测试、分页测试或 GUI 验收回执。build/paging-gui/han-simplifiedTraditionalBookNames.txt 报告 3 passed、0 failed，但早于该提交，不能作为提交后验收；其他旧日志含失败。预备脚本 build/parallel-prep-light/verify-han.ps1 提供 -Build、-Core、-Paging、-Gui 阶段，计划构建并行数为 1。来源 turns 01a279ce-c8eb-7212-a19c-9588bddb9dd9、01a279e6-bac7-7062-98ee-5c36e9451290、01a27a00-87eb-7813-9ea1-71bf6f9b923a、01a27a04-b3d3-7b23-bf1b-b11eb7ff0c56。
- 曾把“剪贴板混输入”误列为 Lite 待办；后确认 Sampan Lite 是文件搜索模块，没有剪贴板历史搜索，该误述已在当时文档删除。对话报告 git diff --check 通过，未运行测试。来源 turn 01a2788b-c24f-7581-a8a1-905a5d36be2b。
- 未完成项：简繁提交后的构建及真实查询验收；真实用户索引规模和人工滚动体验；原 md/pdf 现场现象；固定负载资源测量。来源 turns 01a27795-1b92-70c0-85b8-b9e7a14111ef、01a279ce-c8eb-7212-a19c-9588bddb9dd9。
- 构建环境/安全记录：对话称使用 PowerShell 7，通过 scripts/devshell.ps1 进入 MSVC 环境；多次要求不操作正式运行实例、不触碰用户数据和 D:/Wu/frozen-index，不清理 build/pageacc。来源 turns 01a27769-d9ef-72d0-bc3f-b6aac720542a、01a279ce-c8eb-7212-a19c-9588bddb9dd9。
- Light/Pro 边界来源 turns 01a279e6-bac7-7062-98ee-5c36e9451290、01a27a00-87eb-7813-9ea1-71bf6f9b923a：简繁工作指文件名搜索；正文简繁与内容索引属于另一条线。

## 当前整理覆盖与待续项目

本文件目前收录 3 条已完整整理的历史对话：

1. 01a27529-e739-7800-a057-843c950436fb
2. 01a272f3-bfea-7b11-9c3a-fcf208f1dea8
3. 01a27738-ca57-7cb3-994e-47cd104c50ce

以上材料来自对应只读整理线程的完整分页阅读结果；尚未在本归档线程独立重读所有原始对话，也尚未独立复核所列工作区证据文件。其余历史对话、相关工作区/分支的 dirty 状态、独有提交与可再生文件仍待逐项盘点。当前阶段没有执行开发、构建、测试、GUI、清理、分支删除或远端推送。
## 已归档并删除的历史对话

下列来源 ID 已核对存在于本文件后，通过 Codex 删除接口返回 deleted=true。只删除这三条已归档来源；保留当前 Light 愿景对话及尚未确认归档的其他对话。

- 01a27529-e739-7800-a057-843c950436fb
- 01a272f3-bfea-7b11-9c3a-fcf208f1dea8
- 01a27738-ca57-7cb3-994e-47cd104c50ce
## 补档：论文愿景与早期验收交接

来源对话：`01a27053-cef9-7a72-b3e5-25090fbcabfe`；关键交接 turn：`01a272e0-f0dd-7d40-9c9e-c91b12d5de1d`，用户现场问题 turn：`01a272e1-7611-7523-828e-83f6c56d5176`；日期 2026-12-14（北京时间）。此段仅归档 Light 文件名/路径搜索；同一对话里的全文内容搜索、OCR、BM25 和 Pro 验收材料均排除。

- **愿景与论文口径（用户任务书/验收定义，不代表实测通过）：** Windows 本机文件名与路径搜索，对标并希望超越 Everything/WinShun，专注搜索；同时追求速度、内存、稳定和功能全面，做到不漏、不假、不慢，文件变化后尽快可搜，并尽量不争抢用户帧与磁盘 IO。权威依据为 `docs/专题/本地文件搜索.md`；稳定性口径在 `docs/专题/稳定性.md`；外部问题对照在 `docs/调研/外部问题台账.md`。实测结论必须可从日志取回原文，待归因事项保留为线索，负结果保留。
- **结果可达性（用户现场反馈 + 静态代码审查）：** 用户搜索 `md/pdf` 时看到约 236,379 个结果，滚动数十条后认为列表不再继续。代码审查报告确认当时 GUI 单次最多取 300 条且没有滚动续页通道，可解释总数与可达结果数不一致；用户现场只看到几十条的现象没有独立复现，不能声称已确定根因。历史证据路径：`docs/validation/search-results-handoff-20261214.md`。该线程报告未改产品代码、未构建或跑测。
- **短词相关性（静态审查/未归因线索）：** 用户认为 `hh` 查询前列结果不相关。审查报告称该查询可能进入中文名称拼音首字母匹配并按手工相关性分数排序；所报入口为 `src/core/Query.cpp:1224`、`src/core/Pinyin.cpp:106`、`src/core/NameSearch.cpp:110`、`src/core/SearchEngine.cpp:805`。缺少用户所见结果的完整路径、命中方式与分数，故未证实具体原因。
- **论文验收门槛（标准，不代表已执行）：** 冻结索引与金标准差异可解释；重复重启后新增为零、无漏项且索引稳定；1万/10万/100万命中规模拉全结果并验证无重复；有界子树与独立 Win32 真值差集为空；新建/修改/改名/删除满足新鲜度阈值且旧名语义正确；热/冷查询、空闲 CPU、RSS、启动时间及追赶窗口按论文测量；证据可回取并保留负结果。具体数值门槛以本地论文原文为准，以上不构成测试回执。

## 补档：简繁专项历史调度与 OpenCC 研究

来源对话：`01a27968-d415-7170-a3fc-40d71a61262f`；关键调度 turn：`01a2796a-6605-7d13-a786-bb7eeecd21c6`，时间 2026-12-15 15:15:45（北京时间）。此为 Light/Pro 混合调度对话；本节只记 Light 简繁专项。Pro 的 BM25、OCR、scope fixture 与内容搜索均排除。

- **用户调度偏好：** 遇到卡点时原负责人继续处理，同时并行准备后续接口、验收材料和备选路线；这是调度要求，不是产品验收证据。
- **失败回执（历史交付报告）：** Light 复用 OpenCC revision `5c764a5a886f46eb365656ed91a0410d7162fac6` 的 TS 简繁表后，定向查询“睡着的猫”不能命中“睡著的貓”，因当前 TS 表未覆盖台湾异体“著→着”。首个定向测试失败；其余定向测试、构建和 GUI 未运行。回执称仍缺 gram 召回、scanner 规范化、高亮映射和旧索引重建。不得记为修复或通过。
- **上游只读研究（建议，未改源码/未构建）：** 固定 OpenCC revision 的 `tw2s.json` 顺序为 `TWVariantsRevPhrases`、由 `TWVariants.txt` 生成的 `TWVariantsRev`、`TSPhrases`、`TSCharacters`。短语先行可保护“名著、著作、著者、合著者”等，再处理普通“睡著→睡着”，随后简繁字符转换；勿用正向 `TWVariantsPhrases` 替代，勿全局硬编码“著→着”。`乾隆` 等同样依赖短语先于单字映射。HK 使用独立转换链；本期目标无证据要求混入 HK 表。
- **语义边界（设计建议，未验收）：** 通用字符阶段会合并“髮/发”“後/后”等字形，单一 canonical key 不能无损表达这些区别。建议把归一化作为低优先级别名，保留原文件名和原始命中位置，字面命中优先，并按原文映射展示/高亮。
- **历史工作区状态（不能当成当前状态）：** 当时 `git status --short --untracked-files=all` 回执称 `ChineseForms.cpp/.h`、OpenCC README 与词表为未跟踪文件，并报告多处搜索源码、测试和构建脚本有修改。该历史快照不代表当前工作树状态。调度对话明确未改源码、未启动构建或推送。

## 对话删除回执（2026-12-16，北京时间）

- `01a27053-cef9-7a72-b3e5-25090fbcabfe`：覆盖依据为本文件“补档：论文愿景与早期验收交接”；调用 `delete_thread(source=codex)` 返回 `deleted:true`。
- `01a27968-d415-7170-a3fc-40d71a61262f`：覆盖依据为本文件“补档：简繁专项历史调度与 OpenCC 研究”；调用 `delete_thread(source=codex)` 返回 `deleted:true`。
- 此前三条 `01a27529-e739-7800-a057-843c950436fb`、`01a272f3-bfea-7b11-9c3a-fcf208f1dea8`、`01a27738-ca57-7cb3-994e-47cd104c50ce` 已有早先回执记录为 `deleted:true`。本轮重试均返回 `No Codex thread found`，属于未找到/非删除回执，未重复计数。

本轮可见历史分页共 26 条，包含愿景对话 1 条和 25 条内容搜索/Pro 相关线程；它们属于混合项目空间中的 Pro 线索，不纳入 Sampan Light 删除范围。当前仅按已记录真实成功回执累计 5 条删除；本轮新增成功 2 条。

## 工作树保全盘点（只读，2026-12-16 北京时间）

依据 `git worktree list --porcelain`、各工作树 `git rev-parse`、`git status --short --untracked-files=all` 与相对 main 的提交计数。所有下列项目均是与 `D:/Wu/WinShun` 共用 Git 元数据的 linked worktree；盘点不代表副本已归并，亦不授权删除。

- `D:/Wu/WinShunLite-early`：`feat/product`，HEAD `102d25b4873f8f185a3522fd7fe930cab91622ac`，dirty 11 项；含搜索论文/维护 README、IndexService/SearchEngine/LiteApp、测试/脚本，以及 `han-name-regression-before.txt`、`tst_lexicalindex.cpp` 未跟踪项。
- `D:/Wu/WinShunLite-acrylic`：`feat/acrylic`，HEAD `be21725e2069f6ddb48d2bd413dc49bb1f2382e5`，dirty 8 项，含 LiteApp/Settings/Window 与新 LiteBackdrop。
- `D:/Wu/WinShunLite-fgp`：`feat/fields-priority`，HEAD `818d2b249db71071eb8169eebd4db1c43e274407`，dirty 0，相对 main 有 28 个独有提交。
- `D:/Wu/WinShunLite-phase4`：`feat/v12-mapped`，HEAD `85e8099bbf23086636d36ffaf5ed43a908cd08cb`，dirty 39 项，含 tools/fzs/build 目录；相对 main 有 25 个独有提交。
- `C:/Users/xyh/.codex/worktrees/*/WinShunLite-early` 下 8 个 detached worktree（0b17、1414、63e5、8619、aa69、bbfb、c627、e936）：均 HEAD `474aefafc7a57607e0b3429ca6d0d30a5033d428`，均 dirty 16 项，盘点报告称 dirty 文件集相同；相对 main 有 104 个提交。重复 hash/状态并不能证明可删除，仍须保存每个工作树的 dirty patch 与未跟踪文件并逐项核对。

结论：尚未完成工作树/分支合并，也没有删除任何仓库、工作树、分支或项目文件。优先阻塞是完整保全并验证 dirty/未跟踪内容、独有提交和唯一验收/失败证据；共享 `.git` 不能通过移动单个子目录来安全整合。

## 文件与运行证据核验（只读，2026-12-16 北京时间）

本节依据实际读取文件并计算 SHA-256 的只读盘点结果；这是文件/历史报告证据，不代表重新运行测试或启动程序。

**更正先前简繁日志描述：** `build/paging-gui/han-simplifiedTraditionalBookNames.txt` 与 `docs/validation/sampan-maintenance-20261215/han-name-regression-before.txt` 是相同的 596 字节文件，SHA-256 `148DDC064DF1A02EB384D0FF5445101D2E4B0E4B0317C844E023348BC0B7AB6D`；实际报告 **2 passed、1 failed**，失败为“睡着的猫”未命中“睡著的貓”（`tests/tst_core.cpp:7114`）。这覆盖并更正旧归档中关于同名日志“3 passed、0 failed”的表述。

**论文与关键文档（均在 `D:/Wu/WinShunLite-early/`，当前未复制到 E 盘归档目录）：**

| 相对路径 | 字节 | SHA-256 |
|---|---:|---|
| `docs/专题/本地文件搜索.md` | 168418 | `F1B71BF97C1DA55A14032D732D2CED392652019BF796E6FDB800E86BB5743C12` |
| `docs/专题/稳定性.md` | 55290 | `EA000B29B6E9F52CECDE0008C38DFA96D29918EF98B796E0C145E2F6AAB75016` |
| `docs/调研/外部问题台账.md` | 16449 | `A3486DBEB0971D18E571A99CD001F142D6E9B38CD2B3B7B6682F7D716B8F1663` |
| `docs/validation/search-results-handoff-20261214.md` | 17878 | `D8D704F2A35BE96292DBB3C6E1797D7B10330A1FF35816D0A3DF6D490B9DC595` |
| `docs/validation/search-paging-20261215/README.md` | 2725 | `55DAE0B72E19AA9EB011E7BE0D6BBBD7CC83DF6A19805D9198D5D89E60E40E5C` |
| `docs/validation/sampan-maintenance-20261215/README.md` | 5092 | `F823C9BF7A28CDBE4B3B52030CA204A96A95413A2B37D19D0C5EACCFF4F7BD86` |

两份历史验证 README 报告：分页提交 `756bf7a9` 曾通过 3 个 CTest 目标、合成窗口分页 8/8；维护提交 `0cb54eb2`、`3dc4d441`、`8e701bbd` 曾报告五个 CTest 目标、LiteApp 分页 11/11、六个核心函数定向 8/8。它们是旧批次且来自脏工作区定向验证，不证明后续简繁改动或真实用户索引体验已通过；本次未重跑。

**构建/失败证据及可运行文件（均未迁移）：**

- `build/paging-gui/dependency-rebuild-final.txt`：17,806 字节，SHA-256 `BC802FBACA832FA0C0FAEE1EC3DE3C638295E511F945AA31D3F6484E664C4039`。
- `build/paging-gui/CMakeCache.txt`：62,616 字节，SHA-256 `F9542EA05AC99E06FFA5858B10197D7692CE246CD62816C5F584E7FEE5DC2049`。
- `build/paging-gui/ctest-final.txt`：658 字节，SHA-256 `66644DEC6BECC8B61A0668AAA82F7E88A5F509BBF8743158AADAACD90CCDD7A1`。
- `build/paging-gui/result.txt`：1,849 字节，SHA-256 `B2DF149AC389A18BDF811885EF0EE82532B80FD473B55F67AE972401109AC9FA`。
- `build/parallel-prep-light/verify-han.ps1`：2,177 字节，SHA-256 `9735D8B83F96501421C9542A4A736ACBFC57E5E580A7575C3A7088BA4F999EF8`。
- `build/paging-gui/Sampan.exe`：4,255,744 字节，SHA-256 `1F869DCE3FC631699ADE90A93211FDF005A2477F5D42EEC41737BE4633B0E366`。只证实 EXE 文件存在及哈希；没有本轮启动或交互证据。

六个相关目录合计 3,014 个文件、1,274,586,120 字节，当前均只在 D 盘源树：`build/pageacc` 75 个/187,105,700 字节；`build/paging-gui` 2,910 个/911,732,844 字节；`build/paging-gui-acceptance` 7 个/175,666,664 字节；`build/parallel-prep-light` 6 个/21,724 字节；两个 validation 目录共 16 个/59,188 字节。`build/pageacc/home/index/index.bin` 与 content gram 文件可能包含真实用户路径/索引数据，列为保全对象，不能当普通可再生构建垃圾清理。当前 `E:/My_New/Sampan-Light` 只有归档 Markdown，尚无上述文件副本。

本次未移动或删除任何源文件。整批 3,014 个文件尚未逐项区分可再生中间产物、唯一验收材料与可能的用户索引数据，因此不能宣称已安全归并或清理。

## 已复制的 Light 证据快照（2026-12-16，北京时间）

从 `D:/Wu/WinShunLite-early` 只读核验为普通文件后，已复制 14 个选定文件到 `E:/My_New/Sampan-Light/evidence/source-snapshot/`。每个副本与源文件逐个 SHA-256 相同；源文件仍保留。包括三份专题/调研论文、结果交接文档、两个验证 README、简繁失败日志、构建配置与日志、失败回执、简繁脚本及 `Sampan.exe`。该快照共 15 个文件（含 `COPY-MANIFEST.json`），4,610,410 字节；清单 SHA-256 为 `660B29FE69C606DD36CE1A2C66D655C815DF033E1C95440CF47A3489C3B3A1D6`。这只证明文件保全和哈希一致，不证明 GUI/程序已运行。

尚未迁移的构建证据目录仍有 3,014 个文件、约 1.27 GB；`build/pageacc` 含疑似用户路径索引数据。未分类内容与工作树 dirty/独有提交仍保留在源位置，尚不能清理旧工作区。

Selected Light validation artifacts were also copied to the evidence snapshot: complete paging and maintenance validation directories and the Light-only `parallel-prep-light` materials. Existing identical README/script copies were hash-checked and reused; Python `__pycache__` was excluded as regenerable. The snapshot manifest now contains 31 source-file entries; with `COPY-MANIFEST.json`, the evidence directory has 32 files totaling 4,673,634 bytes. Manifest SHA-256: `1D8089DC23E4D5DB42DB3BF7575E18853B7732D55E68F3A836B0057BB78F2F38`. Every copied/confirmed file matched its source hash. No source was deleted.

## 归属更正与分页六函数审查来源

先前仅按标题/摘要将余下25条统称Pro是不准确的；直接读取得到至少一条Light分页审查来源，应覆盖该更正。未逐条读完的其他来源不能仅凭工作目录或统一项目标签确定产品线。Skill/desktop-tree整体不属于本归档范围，本档案未纳入其内容。

来源thread `01a27a30-36d4-7ef3-b9d4-3444e6949f36`，turn `01a27a30-5912-76c1-8cfc-510ed25fee4e`，2026-12-15；本次使用read_thread读取完整可用turn（hasMore=false，无nextItemCursor）。其任务是只读审查Light分页六函数与旧定向证据，没有改文件、构建、测试或GUI。来源指出README的六个tst_core定向项目不是六个分页core函数，不能混称。

源码中识别的六个分页策略入口为 `pageableNameSearch`、`pageFingerprint`、`growableNameSearch`、`growPageFingerprint`、`runNameSearch`、`runPagedNameSearch`（当时SearchEngine.cpp:1884起）。原交接没有逐字清单，因此只能称源码识别候选集合。测试映射：pageableNameSearch由cursorRequiresPresentationOrder/pagesMatchWholePresentationOrderForModes/oneShotOrderReportsTruncation间接覆盖；growableNameSearch由rankOrderGrowsLimitAndAnswersPrefixes/rankGrowPagesByNewestAndOldest/rankGrowInAllScopeCountsUniqueRows覆盖；growPageFingerprint由rankOrderGrowPageGoesStaleOnSnapshotChange/rankGrowPageGoesStaleWhenSnapshotChangesDuringQuery覆盖。runNameSearch/runPagedNameSearch通过公开请求和tst_litepaging窗口链路间接覆盖，无逐函数单测。

独有缺口：未找到直接针对常规 `pageFingerprint` 的变化/过期token测试；未见pageableNameSearch所有禁用条件逐项验证。来源引用维护目录的tst_searchpresentation 16、tst_namepaging 6、tst_litepaging 11与指定CTest 5/5历史报告，只核对已有记录未重跑；不能代替最新简繁验收。证据目录 `docs/validation/sampan-maintenance-20261215/` 已保存在本项目evidence/source-snapshot中。

A13来源 01a27a30-36d4-7ef3-b9d4-3444e6949f36 在上述核心内容落盘核验后，delete_thread返回deleted:true；累计真实删除6条。剩余24条混合工作区来源已向Pro愿景负责人对接，Pro专属删除owner请求为Pro负责人；混合Light独有内容需双方覆盖后再删除。Skill/desktop-tree整个项目排除。

## Dirty归属审查与分支保全

early HEAD `102d25b4873f8f185a3522fd7fe930cab91622ac` 当前9个tracked修改、2个未跟踪文件，不能视为纯Light快照。`src/core/SearchEngine.cpp` 全部diff在runContentSearch中，是Pro候选分块heap merge；未跟踪 `tests/tst_lexicalindex.cpp` 是Pro BM25三测，2795字节，SHA256 `065F1353DFF51007AAE21614C74EF7AD8DC9454C4886B97C96858B3E0FB351ED`。已请求Pro负责人保全它们，原件没有删除。IndexService indexRevision、LiteApp CLI index_revision及tst_core revision用例为共享基础设施，Light按原件单独保全，不混入产品实现提交。product-consistency.ps1是名称索引验收脚本，其中可请求实例退出，本任务仅复制保全，绝不执行。paper-claims-20261214.md中L11叙述失败/未重跑但§10表格仍暗示通过，存在内部不一致，不能当通过证据。

已生成并通过git bundle verify的 `preservation/light-branches.bundle`，包含feat/product、feat/acrylic、feat/fields-priority、feat/v12-mapped、feat/early-exit、feat/fzs、feat/phase4-glass七个Light refs和它们完整历史；没有纳入codex/sampan-* Pro refs。未进行产品分支合并或删分支。early的8个Light/共享dirty原件及独立binary patch已保全于preservation/early-light-dirty，并与源文件逐个hash匹配；Pro两项和混合paper-claims未放入该dirty保全目录。原仓库工作树保持原样。

## 待双方覆盖确认的共享来源

完整读取了以下三条来源全部可用turn（hasMore=false，无nextItemCursor）；均是静态审查，未构建/测试/GUI。它们的Pro边界已发Pro愿景负责人，待确认后由Light作为唯一删除owner；此时尚未删除。

- A16 thread `01a27a2f-7dd3-7652-a16a-f9202e19d99a`，turn `01a27a2f-8c31-7600-8d8b-68d6be1e17e6`（2026-12-15）。可复用隔离流程为唯一--profile，配置WinShun/WinShun.ini的Launcher ExplorerMenu=false、UriProtocol=false；-OutputDir仅是部署位置，不是profile。目标exe/参数/唯一窗口未知，不能给已验收命令。--quit需配目标profile；tools/lite/smoke.ps1会先杀匹配进程不宜直接复用；截图shot.ps1需绝对Out及目标PID。preview-* / renderer d3d11属于离屏静态证据，桌面run.ps1会接管桌面并改主题壁纸，用F:/wswt/ui.lock及恢复逻辑，不能当无影响通用启动器。依据docs/architecture.md:45、tools/verify-dialog-autojump.ps1:144、tools/screenshots/README.md:31、tools/lite/README.md:12。
- A20 thread `01a27a3d-5f29-7113-85e1-eb45ce90b3ab`，turns `01a27a3d-8d99-7cc3-86bb-e6db6f017dd3`、`01a27a67-0f93-79d3-a844-0a2ae54f5f2a`、`01a27a6a-87e9-7251-836e-4e958bd70603`（2026-12-15）。Query.cpp:808 parseQuery，经ContentPattern.cpp:13 queryWords、tst_querysyntax.cpp:15/20/170静态映射：空白词AND、引号包空格、独立未quoted竖线OR、引号内竖线普通字符；ext:PDF折叠pdf、size:>10mb、dm:7d过滤；fz:Rpt fuzzy、!draft排除、*.pdf通配、^IMG或regex:显式正则。普通词项/路径/扩展名解析调用foldAscii，不是完整Unicode归一化；引号无转义机制，未闭合引号使余下空白留在同词项；regex/re/fz/fuzzy只对未quoted词识别，过滤器走前置分支。空/空白双引号无有效词项，不完整OR和无效正则报解析错。这是解析静态结论，不证明真实索引结果、UI提示或Pro Demo已验收。
- A36 thread `01a27a5d-721f-7972-8bf8-6de66113191e`，turns `01a27a5d-7fc2-7da2-8f34-e28a256ffaec`、`01a27a6e-dea9-7501-8b14-2a67ca90bbbb`（2026-12-15）。仅查已有竞品/研究文档无联网：外部台账2026-12-14样本640 issue/101命中，未逐条读正文评论，根因未知；Everything版本史抽样仅作风险线索，不能迁移成Sampan解决/性能优势证明。固定卷Everything和配置文件夹Sampan的scope不同，命中数不可直接判正确性；历史计时/语义/原始记录限制不能外推倍数。独立Sampan target/EXE不代表受支持安装包/便携包/升级路径，干净机器运行库及自身许可未确认；不能由上游WinShun许可直接推断。名称/拼音/正文能力应分开，旧批次名称混拼通过不代表最新简繁通过，正文端到端验收仍缺。引用docs/sampan-development.md Delivery status、外部台账来源限制、本地搜索专题§10.10/§11、paper-claims§10.2/10.10及维护README；全部属于历史文档审校，不是新实跑回执。

## Git归档提交范围

在E:/My_New/Sampan-Light新建独立归档仓库，分支codex/light-archive-20261216，仅提交权威档案和精选证据，不提交原工作树dirty产品代码、preservation中的branch bundle、源码ZIP或用户索引。Gitee远端同名目标分支查询成功且不存在；GitHub HTTPS查询没有及时返回，已中断该只读查询，不能声称GitHub目标已确认。原始证据中的空行/上游Python空白保留，不因归档改写原件；Git工作区关闭换行转换，入库blob须与COPY-MANIFEST及文件原字节相同。

## 共享来源删除与完整证据保全回执

Pro负责人已确认A16/A20/A36的Pro部分覆盖于E:/My_New/Sampan-Pro/PROJECT-ARCHIVE.md，并指定Light唯一删除owner。Light部分已在本文件覆盖。以下delete_thread逐条返回deleted:true：
- A16 01a27a2f-7dd3-7652-a16a-f9202e19d99a
- A20 01a27a3d-5f29-7113-85e1-eb45ce90b3ab
- A36 01a27a5d-721f-7972-8bf8-6de66113191e

累计真实删除9条，not-found未重复计数。

六个Light证据目录3014个文件、1274586120字节已全部复制到preservation/complete-evidence并逐文件匹配源与副本SHA256。COPY-MANIFEST.json SHA256 ACA888F421853A06F63EF6AAB9C598502D902C3BAC23818530457F100C208438。源文件未删除。完整副本含用户索引，保存在本机忽略目录，不提交或推送。

acrylic dirty 8个文件157578字节、phase4 dirty 39个文件19896488字节已分别保全并核验，manifest分别82F11C6D29613CD12A52D6AE25D8075A0BA61F38487AA2C20AE1EB722DEA580C和C2F874B5B9892E9BDB3A82192DF04CED251FCC41FE9ED0417B87083256DD5E1F。

七个feat refs的bundle只是共享仓库workspace历史保全，未逐个审计为纯Light；bundle及源码ZIP均在本机忽略目录中，不进入归档提交。Pro SearchEngine正文diff及BM25未跟踪测试已由Pro负责人原样复制到E:/My_New/Sampan-Pro/evidence/cross-worktree-bm25；D盘原件均未删改。