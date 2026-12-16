# Sampan Pro 核心交接档案

唯一权威文件：E:/My_New/Sampan-Pro/PROJECT-ARCHIVE.md。更新日期：2026-12-16（北京时间）。当前只做归档保全，未进行产品开发、构建、测试或GUI验证。历史重复调度、资源窗口与状态回报已压缩；原详细摘要保存在 evidence/history-summary.json，仅作来源证据，不是第二份权威档案。

## 最初真实愿景

飞舟 Sampan Pro 是独立的 Windows 本机内容搜索线：保留轻量版能力与速度，增加可靠全文检索，让用户与AI从代码、书籍、PDF、Office、网页等本地资料找到正确材料。结果须能核对原文、来源位置、摘要/高亮、搜索范围、新鲜度及排序。目标是尽可能快，同时不漏、不假、不慢，修改后尽快可搜，兼顾低CPU、低内存、稳定性和功能完整，尽量不争抢用户帧与磁盘IO。本地内容与查询不上传外部。

格式覆盖逐项验收；扫描PDF/图片OCR是可选重型能力，准确度与有效性优先，不能用依赖数量或启动成功代替完成。过滤/分类、受限范围、批量阅读与进度继续、MCP/CLI是长期价值。早期性能数字是预算/目标，不是实测；早期Claude/豆包比较因条件不同被纠正，不作基准。

原始来源 thread：01a27559-d0b4-7540-8041-d7a8be4f4759；审阅涵盖全部13 turns，索引 evidence/source-reviews/01a27559-d0b4-7540-8041-d7a8be4f4759.json。关键 turns：01a2755a-575e-7430-ba97-8c7325525b81、01a2755d-1849-7632-9f71-0e51735baae5、01a2755f-e816-77f3-8e3f-0d9cd0d2cfca、01a27571-56e5-7d03-9c2d-df73da2b2ea0、01a27574-6846-7e52-8172-440ce55bcf6c、01a2757c-8ec7-7b52-87b5-4cf3ff6ae5d2、01a27703-e710-7193-828d-df9315ca59f9、01a27713-e552-7cd2-b576-af9ea638b7f8；分线讨论来源01a2756d-2501-7b70-911b-a407ea102e1d。原始愿景和当前愿景/执行线程01a27c88-7322-7213-ad6a-7e984c520cbc暂保留。

## 产品线、源码与分支边界

Pro主候选：C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan，codex/sampan-integrated，2026-12-16本轮核验HEAD f9c3dc0fd86ee3c29409d5aaa04bec1bf2da07c0，存在17个tracked dirty文件和15个展开后的untracked文件（5个顶层untracked路径）。源码尚未整体迁到E盘，也未合并各候选分支。归档目录的存在不等于产品迁移完成。

Light归属D:/Wu/WinShunLite-early，feat/product，历史HEAD 102d25b4；ChineseForms/OpenCC台湾词表归Light。历史审查只支持已检查候选中Light简繁专项与Pro BM25没有互相带入，不代表所有历史均审完。曾出现cwd在Light、构建和产物却来自Pro worktree的路由混淆；必须以源码、提交、产物和真实路径辨归属，不能仅看标题或cwd。Music原版/Studio、Skill/desktop-tree全部排除。D:/Wu/Sampan*曾被报告处于共享Skills仓库，未纳入Pro迁移或清理。

Pro各树与HEAD已保存在 evidence/git-preservation/refs.json；全部11个codex/ai-search或codex/sampan相关分支（含归档分支）已保存为 pro-branches.bundle，98,040,447 bytes，git bundle create及verify均exit0。原Git仓库和原工作树仍保留。归档专用分支codex/sampan-pro-archive位于 C:/Users/xyh/.codex/worktrees/sampan-pro-archive/Sampan；各次归档提交只包含根目录PROJECT-ARCHIVE.md，未纳入产品dirty文件。只推gitee（xyh0817/Sampan）和mine（GitHub HolyMelody/Sampan），从未推origin（LingCore）。最新commit及双远端结果见 evidence/git-publication.json（待本次最终提交回填），不要把旧提交号当最新。

## 关键实现、失败与有效尝试

| 来源 | 核心事实与边界 |
|---|---|
| A1 01a2791d-f3ef-79f0-a73d-9c4e81a045f7 | ReadingLedger本地提交fb074a7e40d6db9a21cdcf365a848b9f7138036e；定向构建exit0、tst_readingledger 1/1、4.52秒。原子/重试fixture仅JSON解析通过，真实MCP/PG19和同profile新宿主恢复未验。task-only patch SHA256 0c55bcbc9c34f6ea4bc4b770b933e9d95ed8acd9a92aa7675a118f6fad941060。 |
| A2 01a2791e-2400-7021-bd70-e8960a7600fd | OCR/UI与预览修改有静态patch/合同交付；不能扩展为扫描PDF、真实GUI预览或完整OCR验收。逐turn历史回执保存在evidence/conversation-sources/同ID.json及history-summary.json。 |
| A3 01a2791e-7e12-7693-936b-f5771032e18a | 4d41a4cb接入匹配集合BM25：SAMPAN_BM25=1，候选≤512，异常整批回退；当时未编译实测。不是全库BM25。后续分支HEAD5454a709；实际集成树与测试结果另列。 |
| A4 01a2791e-2611-7930-a59a-d72387867817 | 研究文档独有提交f4029d77，后续HEAD8e6b3b3c；a4-task-only.patch SHA256 b4d161425a84f6c787cd7faaa72c55c74770f2e28ec980806a46e836ba6118e8，静态apply --check通过。研究结论必须保留许可、模型与未验边界。 |
| A5 01a2795a-7701-7722-9389-f1e5e63f01f2 | offline-runtime HEAD72dd0bfc6131acc12786d4ee6646d4f4c149a872；静态preflight发现runtime staging/GGUF/模型与许可证/package缺项，未实际运行embedding或portable验收。源码patch SHA256 0b53693eab5e8627a56288262e6b09f8de0fcad2620acf89b478a3ef18594e51。缓存有llama.cpp b12359 runtime不等于模型可用。 |
| A6 01a2795e-3f30-7031-8e47-2ead151fdf28 | 独立滚动审查；完整最终回执与失败摘录见evidence/conversation-sources/同ID.json。不得用历史报告代替当前复验。 |
| A34 01a27a5d-0a22-72a0-af31-0c0ceb68623d | 仅PG-19 run sheet；关键turns 01a27a5d-2a64-7c61-a179-2a76992b35f3、01a27a6e-d78c-7f50-becf-ca9be36cdfdb。tst_readingledger单测不能代替PG19/new-host；该来源没有validator/MCP/index/build/test/GUI执行。ready页与LastTest.log在sampan-reading-ledger工作树；语料ai-search/Sampan/build/ai-search/real-library/pg19-sample/books，历史193 TXT、82,710,204 bytes。 |
| A27 01a27a4d-6bb2-72a3-84a1-dc9d0fbc0844 | turn01a27a80-d84b-7123-a325-c2b051e4e377：静态amber oracle，N=2、avgdl=60、df=2；short tf1/dl10分数≈0.2766258103，大于long tf2/dl110≈0.2030923671。两TXT、expected.json与README已逐文件hash保全至evidence/search-demo-corpus。oracle/实际排序/GUI预览均未运行。旧字面ID01a27a4d-6bb2-72a0-af31-0c0ceb68623d是错误ID，其not-found不算删除。 |

原始愿景历史报告曾有EPUB/书库索引与MCP调用通过，也有正文索引为零、立即扫描、对象文件权限冲突；均为历史报告，本轮未重现。Search A0来源01a27a1d-92f6-7562-b829-d8b8578f2546及01a27727-f0d6-73b2-9e55-42470c3cab8e记录隔离请求completed:false/total0与未验OCR/语义/ledger等问题。初期502/服务断流/加密历史解码错误等工具失败只保存在history-summary.json，不当产品故障。

Configure V01因llama.cpp b12359下载超时/HTTP22 exit1，V02为PowerShell绑定错误；V03关localmodel/capture后成功。Build V01缺MSVC INCLUDE/LIB/PATH，miniz.c找不到stddef.h；使用进程级devshell环境后V02成功。GUI尝试曾误赋只读HOME变量、launcher清单hash漂移、监控样本超时；实际runner又出现quit-response解析失败及范围C:，没有完整搜索/预览截图。修正版launcher历史SHA256 D573E81FA02BC6EFBA8B8E482AD680C54BEFE227895C9112FAB9E2DE75F0EE67，静态完成不等于运行通过。

## 可复用产物与真实验证范围

- SEARCH-BUILD-V02：2026-12-16 03:59:22–04:16:46，北京时间，四目标WinShunLite、tst_lexicalindex、tst_bm25demo、tst_core构建exit0；源build/search-v03-20261216-a3。Sampan.exe SHA256 2A294C597C85A27C07DB5B2B86E02E003A4E71BD6956C55D4FD7DC80D3CD207C；build/search-build-env-diagnosis/runs/20261216-035922-3292/build-result.json。OcrTable.cpp/tst_core.cpp有警告，OCR/capture/localmodel未验。
- SEARCH-TEST-V01：2026-12-16 04:43:15–04:43:20，北京时间，launcher exit0；lexical15 passed（含init/cleanup），core仅BM25 slot3 passed，demo3 passed；0fail/skip。覆盖临时两TXT、全篇BM25排名、513TXT边界及位置/摘要字段，不等于真实GUI。原汇总 C:/Users/xyh/.codex/tmp/search-test-v01-20261216-044212-a9/final-summary.json；Qt原始日志在build/search-test-plan/v02-static-a9-2026-12-15T20-27-26-796Z/future-runs/20261215T204315252Z-d8fa0bf97fe24326a1ca1fd486694e3e/{lexical,core-bm25,bm25-demo}/qt.txt。
- 启动级验收：历史PID18232、HWND43452076、ready=true，随后退出；按用户“能启动即验收”口径成立。报告监控C:，不能证明只搜两TXT、排序/预览或完整产品。历史PID/HWND不是当前进程状态。
- 分发候选：evidence/integrated-worktree/dist/search-demo-v01-20261216；windeployqt PID27440 exit0，exe哈希匹配。目录后来经GUI改写，早期manifest/checksum/实际项数不一致；后续包记录还有PID29564/HWND37225764、启动后未做搜索/预览断言。多份历史清单版本不可合并成完整验收；重新发布前必须重建清单并独立核验。本轮没有启动Demo。

复制证据位于evidence/integrated-worktree，历史复制报告9组、1585文件、471,548,560 bytes、逐文件hash差异0：build/search-v03、search-test-plan、search-gui-plan、search-build-env-diagnosis、demo-corpus、demo-evidence、preview-integration、bm25-activation和dist/search-demo-v01-20261216。该报告未留下完整统一manifest，不能据此删除全部源目录。

本轮另行保全8棵Pro树dirty及untracked普通文件，共594份文件、15,271,947 bytes；各项源路径、HEAD、长度/SHA256见evidence/git-preservation/{integrated,storage-paths,bm25-fallback-b1,b3-contract,offline-runtime,reading-ledger,ocr-ui,research}/manifest.json。每树保留status.txt、working-vs-head.patch与staged.patch，副本回读hash匹配，无跳过非普通文件。不同树的同名文件分别保存，不相互覆盖。bundle覆盖独有提交，dirty副本覆盖非ignored内容；ignored build/target/工具链缓存并未全部复制，原件保留。

Light活动树内Pro归属文件仅保全、不应用：evidence/cross-worktree-bm25/SearchEngine.cpp（211443 bytes，SHA256 3e2cd07118ea5d67f9c514f0ea7c20739bb37eaa798352d4a58eeea6fa6b1975）、tst_lexicalindex.cpp（2795，065f1353dff51007aae21614c74ef7ad8dc9454c4886b97c96858b3e0fb351ed）、SearchEngine.cpp.patch（9067，d80590145e03c23f5c936de4854a357fcc6386af079a017778c3076c7c106521）；2026-12-16再次核对D原件/当前diff与E副本3/3相同。合同sampan-scope-ranking.candidate.test.mjs 12966 bytes，d983bd9cbf50f234ea7ed4b56fe2142b83082c271d3c01a76bbc153695348400，也已保全，mock/unrun。

## 核心问题与后续接手事项

1. 先以正确Pro路径恢复现状，核对HEAD/dirty和8树manifest；bundle verify已通过但未做全新独立clone恢复。源码合并、整体搬迁及各树ignored缓存尚未完成，不能删除原worktree。
2. 尚缺真实两TXT query→排序→预览滚动/跳行/高亮的同一次证据链；CLI有path/line/snippet和数组次序，缺数值BM25与匹配区间，仅截图次序不能证明数值算法。SAMPAN_BM25=1、RankBy::Match与完整匹配集门槛须记录。
3. candidateRuns heap合并是未验候选；全库BM25、完整tst_core、OCR/localmodel、各格式提取、p50/p95、索引资源/新鲜度与最终发布包均未证明。搜索命中可能超出预览1MiB/展示limit；USN/watcher重布防、非USN原地写入刷新、取消/陈旧结果竞态仍有静态风险。
4. ReadingLedger真实MCP/PG19/new-host恢复未验；不得把JSON解析、validator语法、mock fixture或旧PG19 UI搜索当作它们通过。语义包GGUF/许可与runtime staging还需核实。
5. 后续若用户另行授权开发，再处理上述产品验证。本次收口仅交接，停止主动产品工作，等待用户/下一位AI指令。

论文必须保留：docs/专题/本地文件搜索.md、docs/专题/稳定性.md、docs/调研/外部问题台账.md、docs/research/sampan-ai-search.md。E盘research/有7份原文/不同版本（合计272331 bytes的历史复制报告）：本地文件搜索.md、稳定性.md、外部问题台账.md、sampan-ai-search-research-{D7E1BB54,DD906CA3}.md、sampan-ai-search-guide-{115E318E,FF7D294D}.md。研究资料与缓存不要因压缩摘要而删除；Rust/Cargo.lock/target/fingerprint/工具链与运行共享缓存未完成全盘定位，原目录继续保留。

## 来源删除与跨线交接

本轮可直接回读工具回执的成功删除8条：A1、A2、A3、A4、A5、A6、A27、A34，完整ID见上表及evidence/delete-receipts.jsonl。均在核心覆盖确认后返回deleted:true。另有前轮协调报告21条成功，其报告及原来源ID清单在evidence/history-summary.json；尚未重建完整全工作区总数/原始逐条回执，不能把未找到或已列ID计作新增删除，也不能给出可靠全项目覆盖百分比。

A16 01a27a2f-7dd3-7652-a16a-f9202e19d99a（静态隔离GUI限制）、A20 01a27a3d-5f29-7113-85e1-eb45ce90b3ab（共享query语法/ASCII折叠/引号OR）、A36 01a27a5d-721f-7972-8bf8-6de66113191e（竞品证据/部署许可未核实），核心由Light保存，Pro仅记边界，无新增Pro运行交付；唯一删除owner是Light，Pro未并发删除。Light负责人01a27c88-7f38-7460-9d9e-72f89d001ca3。

A10 01a27a30-8136-7673-a78f-4aa5805762f0全部1turn/29items已读，审阅JSON在evidence/source-reviews/同ID.json（50623 bytes，D4F26EC546E2AA85DB9A2A55A50D8238DE7102B8145FF02825C5D3956EF967EB）。历史content-preview-contract.json未找到、CMake未传入，命令实际只针对Light，不能外推Pro；已请Light确认覆盖与删除owner，未自行删除。

剩余12条先前被分类Light侧静态来源，现须按双方内容进一步核对，不能仅凭cwd认定排除：A7 01a27a2d-2201-70b0-9ecd-0908aeaa62d9、A11 01a27a2f-fab9-7593-b3e2-d63e32b9872f、A14 01a27a30-f4cb-7212-bfc5-2510bb33e687、A17 01a27a38-150d-7592-974e-f81fc4676dd0、A18 01a27a38-5106-7d30-bb3b-26994182795d、A19 01a27a38-6f0a-7b93-813f-bd14be966245、A24 01a27a40-1416-7991-b988-76d5ff908de3、A25 01a27a4a-3189-7a83-9c7a-03213975561b、A28 01a27a49-92ae-7b11-b866-96920732018d、A31 01a27a53-a517-7992-a85e-23ec1a6c89f1、A32 01a27a53-f935-7300-83cf-c99d2b17db61、A33 01a27a58-5559-7451-abf6-9baec1982696（历史429未形成结论）。A8 01a27a42-2bae-75a0-ba2e-c4ceaca0662e尚无对应新审阅交付。项目专属辅助对话和混合Music来源也未完成全量清理；Skill不处理。未覆盖来源保持原状。

D盘清理实际0文件/0 bytes。唯一有逐项manifest的D:/Wu/WinShunLite-early是活动Light工作树，并含论文/源文件dirty，不属于纯备份，按用户最新规则保留。其他D盘纯备份候选没有完整已核验manifest，不删除。E:/tmp-work历史报告顶层为空，本轮没有删除。没有审批拒绝记录；残留原因是未完成完整迁移/纯副本证明与跨产品归属，不是工具批准失败。


## 最新冗余副本清理回执（2026-12-16）

本次新增删除C:/Users/xyh/.codex/worktrees/sampan-integrated/Sampan下9组已完整保全的构建/交付副本：build/{search-v03-20261216-a3,search-test-plan,search-gui-plan,search-build-env-diagnosis,search-demo-corpus,search-demo-evidence,search-preview-integration,search-bm25-activation}及dist/search-demo-v01-20261216。共1585文件、471548560 bytes，1636个空目录；每个文件删除前均与E盘副本重新核对长度与SHA256，删除后又核验E盘1585/1585、471548560 bytes仍完全匹配。保留位置为evidence/integrated-worktree/相同相对路径。C盘旧产物路径现已删除，历史执行证据请按该E盘路径读取。源码/dirty/论文/分支工作树均未删；D盘活动Light树未删。没有自动审批拒绝或删除错误。

完整逐文件清单：evidence/cleanup-preflight.json；逐文件真实删除回执：evidence/file-cleanup-receipts.jsonl；目录汇总：evidence/file-cleanup-summary.json。以前“缺统一manifest/尚未删除源证据目录”的状态被本段新核验替代；未列入这9组的源材料继续保留。本次新增删除对话0条，已有8条可直接回读deleted:true回执保持原样，未覆盖来源继续保留。


## E盘空间清理回执（2026-12-16）

在逐文件hash与进程占用核验后，清理E盘证据内3组完全同构建副本：onnxruntime.dll、pdfium.dll、Sampan.exe。净删除5个文件、53,258,864 bytes；具体回执 `evidence/e-space-duplicate-deletion-receipts.jsonl`，汇总 `evidence/e-space-duplicate-deletion-summary.json`。可运行分发目录 `evidence/integrated-worktree/dist/search-demo-v01-20261216` 保留这3个文件；构建目录对应副本及`_deps`重复副本清除。其余编译中间物随后按E盘空间清理批次处理；源码、论文、日志、Rust/Cargo与可运行依赖仍保留。D盘活动Light工作树与共享Git未删除。


## E盘可再生编译缓存清理（2026-12-16）

从归档唯一构建树 `evidence/integrated-worktree/build/search-v03-20261216-a3` 删除148个可再生成C++编译中间文件：`.obj` 136,476,053 bytes、`.lib` 115,291,872 bytes，合计251,767,925 bytes。逐文件回执 `evidence/regenerable-object-cleanup.jsonl`，汇总 `evidence/regenerable-object-cleanup-summary.json`。CMakeCache、build.ninja、失败/成功日志、源码/patch、EXE、运行DLL与dist包保留；没有Cargo/Rust文件被触碰。清理前E可用16,055,046,144 bytes，后16,307,064,832 bytes；可用量增长252,018,688 bytes。系统其他活动可能造成读数差异，实际删除量以逐文件回执为准。ARke本轮未使用，未获得可调用入口；实际操作使用Codex Node REPL文件系统和Git CLI。
