# Sampan AI 内容搜索研究与执行记录

日期：2026-12-15。状态：上游事实核对与文档框架完成；基线已有实现及历史样本，本轮 A1–A3 新 binary 尚未验收。未推送、未发布。

## 隔离与产品目标

产品快照来源 C:/Users/xyh/.codex/worktrees/ai-search/Sampan，分支 codex/sampan-storage-paths，共同基线 ef7741294630d6ef0e505ebd75c1f836b4d1ca20。文档独立工作树 C:/Users/xyh/.codex/worktrees/codex/sampan-research/WinShunLite-early，分支 codex/sampan-research；只提交本页及另三份授权文档，继承产品改动不属于文档提交。该提交同时由 codex/ai-search 与 feat/product 引用。原 D:/Wu/WinShunLite-early 的未提交改动未复制、未覆盖、未清理；本轮没有在原目录写入。原有名称分页 API/UI/索引版本修改互相依赖，本分支不声称已包含。

面向 AI 优先的本地内容检索，保留轻量版基线能力。检索解决去哪儿读，分段读取解决实际读了什么。命中片段不等于读完一百本书；模型推理时间、上下文和费用仍然存在。

## 审查和路线修订

泛化方案原拟引入 rg、换 SQLite FTS5、重建 MCP。代码审查发现仓库已有 ContentIndex 持久 gram 倒排索引、ContentScanner 验证、隔离 WinShunExtract 和原 Win顺 MCP/CLI；Sampan 尚未托管 AI 服务。保留现有索引，优先补接入、结构化过滤、来源版本和文档完整性；保留该阶段不替换核心索引的决策。后续 OCR worker 和可选语义 provider 已有接入路径；当前包脚本强制要求 OCR 运行时/模型，不能继续把 OCR 描述为完全未集成。

调用链：LiteQuery/ToolHost → SearchEngine → FileIndex 范围/类型过滤 → ContentIndex 候选 → ContentScanner/DocExtractor → 摘要 → LiteWindow/MCP。AI 使用独立引擎，避免取消 GUI 请求。文件名哈希命中的复杂度不能当成全文搜索性能。

## 资料与决策

| 来源 | 证据与影响 |
| --- | --- |
| https://github.com/BurntSushi/ripgrep/blob/master/GUIDE.md | 实时递归文本检索和忽略规则；用作对照工具，暂不增加第二套引擎 |
| https://www.sqlite.org/fts5.html | trigram 短查询限制和 external-content 同步；不盲目替换中文短查询索引 |
| https://github.com/phiresky/ripgrep-all | 格式适配和转换缓存先例；复用现有受限提取进程 |
| https://arxiv.org/abs/2005.11401 | RAG 检索与生成分工；提供可追溯片段 |
| https://arxiv.org/abs/2307.03172 | 长上下文的位置影响利用效果；分段、来源绑定阅读 |
| https://tesseract-ocr.github.io/tessdoc/ImproveQuality.html | 倾斜、分辨率和布局影响识别；OCR 后置按需预算 |
| https://modelcontextprotocol.io/specification/2025-11-25/server/tools | 官方页面本次直连失败，不当成完整取证；以代码和协议测试核验 |

前六项已通过 HTTP 取得原文或论文摘要页。原始网页保留在 build/ai-search/research。社区 issue 是用户报告，未在本机复现，不作普适测量：

- https://github.com/BurntSushi/ripgrep/issues/3648 ：显式范围与忽略规则语义需要明确，AI 过滤采用结构化边界。
- https://github.com/BurntSushi/ripgrep/issues/3641 ：二进制命中后停止扫描提醒，有命中不代表完整扫描。
- https://github.com/ocrmypdf/OCRmyPDF/issues/1810 ：sidecar 跳页标记不能视作已阅读。
- https://github.com/ocrmypdf/OCRmyPDF/issues/1807 ：异常 DPI 可造成巨幅栅格，OCR 应限制像素和内存。
- https://github.com/ocrmypdf/OCRmyPDF/issues/1812 ：文本读取顺序随提取器变化，需要布局样例验收。

没有证据支持某家客户端独占毫秒级理解。豆包等能否获得加成取决于其是否允许 MCP/本地工具调用；未接入不会自动获得能力。

## 上游产品对照与验收边界

SAG-Wiki/SAG2、Zarc、RAGFlow/DeepDoc 和 PageIndex 的上游能力、来源、许可证、依赖/模型条件及可比性见[中英对照表](ai-search-competitors.md)。对照表按 2026-12-15 可访问的官方 README、许可证和依赖清单整理；项目 `main` 分支可变，研究论文与产品/SDK 也分别标记。

本报告的本地构建和定向验证记录不自动等同于 A1–A3 的竞品对照验收。收到 A1–A3 报告后再更新 Sampan 行为状态和证据映射；此前保留“待复核”，不把代码路径、benchmark 数字或上游能力移作 Sampan 功能结论。
## 实现与验收分层

历史 M1–M6 记录描述基线实现和当时的定向样本，不构成本轮功能验收。以下状态依据本地源码、原验证记录及各 owner 的交付说明；未编译、mock/fixture 和超时均不记为通过。

| 项目 | 已有证据 | 当前状态与门禁 |
| --- | --- | --- |
| 基础只读接入、范围、版本续读、EPUB | 基线 McpTools/Extract 实现；[历史验证记录](../validation/ai-search/README.md)中的样本 | 历史样本可引用；新 binary 仍需逐项核对，不能外推任意书库/UI 通过 |
| A1 持久阅读账本 | ReadingLedger、reading_task_*；owner 提交 fb074a7e40d6db9a21cdcf365a848b9f7138036e，含 additive/atomic/retry_count 和协议修复 | Sampan 持久化状态与客户端摘要，Agent 调度并生成 summary；定向构建 exit0，tst_readingledger 1/1 通过（4.52s），node --check/diff 通过；fixture/validator 状态为 not_run；实时 MCP/PG19 和同 profile 新宿主恢复未跑 |
| A2 内容定位与 OCR | owner 首批提交 cb74a768；[交付记录](C:/Users/xyh/.codex/worktrees/codex-sampan-ocr-ui/Sampan/docs/validation/ocr-ui/README.md) | WinShunLite 定向构建曾成功，GUI 未实跑；Enter/双击预览和 Shift+Enter 默认应用尚待 UI 验收；外部打开只传 path，无精确位置承诺 |
| A2 OCR 样本 | 旧记录仅为 MCP 命中 PNG ZEPHYR/扫描 PDF QUARTZ；新隔离复跑 ok:false、scan_ocr 300 秒超时（timed_out） | 本轮 PNG/PDF、UI 高亮、真实 page/line 均未通过；NEBULA 7/11/17/9 仅输入 fixture；重复 line3 未复现 |
| A3 matching-hit-set BM25 | owner 提交 4d41a4cb51fd019adb90722e52df3cd1bda12d2f 与 terminology-only 术语修正 5454a7093c0ad6585e6891b52aa87ef14e7617d7（仅两行注释，无行为变化）；仅静态 diff 检查通过 | 尚未编译/运行测试或 PG19；不宣称 UI/MCP 可用或性能提升 |
| 可选语义与打包 | LiteSemantic/provider 与 package 脚本入口 | 模型可用性、实际包依赖/许可、离线启动和召回需另验；不声称单包完成 |

A3 设计边界：同一遍 ReadFn 对实际扫描全文累计 length/query TF，不保存全文或再次打开。SAMPAN_BM25=1 为 opt-in；仅 RankBy::Match、候选≤512、候选数小于 maxResults、自然扫描完成且每个命中统计有效时整批重排。N/df/avgdl 来自扫描完成后的实际命中文档，故称 **matching-hit-set BM25**，不是全候选集或全库精确 BM25。取消、缺统计、ANSI、抽取截断、regex、超 512、结果上限风险按 owner 说明回退旧排序；新 binary 尚待验证这些门禁。

A1 的 [LastTest.log](C:/Users/xyh/.codex/worktrees/sampan-reading-ledger/build/reading-ledger/Testing/Temporary/LastTest.log) 是其 owner 提供的单测证据；PG19 validator 覆盖分页、兼容入口、失败重试、摘要/计数和同 profile 新宿主恢复，但本次未运行。旧 PG19 只证明历史 ledger 曾持久化 done/摘要，不能把“当前无可见 items”直接判为持久化丢失；真实新宿主权限分支仍待复现，不放宽权限来掩盖问题。

共享机器调度暂停新增重型验收；本次文档工作只做事实/静态检查，不构建、打包或运行大索引。

## 失败与修正

| 失败/现象 | 修正 |
| --- | --- |
| 未审查即拟替换 FTS5 | 审查后保留 gram 索引 |
| 首次构建 tst_extractcontent 报 unknown target | 源码已写但尚未注册，补 CMake 再重配，不算通过 |
| 默认 python 缺少 urllib.request | 改为 Node fetch，资料实际取得 |
| MCP 官方网页连接失败 | 记录未取证，不编造内容 |
| 对象文件写入 Permission denied | 发现另一路并行构建，请代理停止重复编译，再集中构建 |
| 分段读取允许省略 expected_version | 将 offset > 0 设为必须带上第一页 source_version；更新所有续页调用并通过 MCP 回归 |

## 资源口径与后续边界

以下为历史验证记录摘述，未在文档分支重跑，也不是 A1–A3 新提交验收。验证样本为 1000 个自动生成 Markdown 文件（17,513,620 字节）与少量排除/EPUB fixture。索引就绪等待 2.147 秒；4 次查询往返 18.77–843.14 ms；主进程工作集 36.11 MiB、私有内存 16.81 MiB、累计 CPU 1.969 秒。该样本没有严格冷缓存、没有 p95，也没有覆盖大型 PDF 书库或提取子进程峰值，不能据此承诺普适性能。完整口径见 docs/validation/ai-search/README.md；其中 PG19 193 本书样本与隐藏 .codex 路径 UI 检查 0 文件的记录，不能省略成全书库/UI 已通过。2026-12-15 补强了分段读取版本门槛；`ctest -R ^tst_mcp$` 通过（57 passed, 0 failed）。便携验证目录 dist/ai-search/validation 含 Sampan、MCP relay、WinShunExtract、Qt/PDFium 依赖、许可证与 SHA256 清单；不是安装包或正式发布包。

索引成本受文本量、文件数、gram 基数和更新频率影响。OCR 增加解码/栅格/识别成本，向量方案增加模型/库/重建成本。不默认全盘 OCR 或加载大模型。全库摘要还需要清单、进度账本和失败重试，不能用命中片段冒充通读。AI 宿主默认关闭，设置显式开启。
