# Sampan AI 内容搜索研究与执行记录

日期：2026-12-15。状态：实现与定向验证已完成；工作树仍有未提交改动，未推送、未发布。

## 隔离与产品目标

工作区 C:/Users/xyh/.codex/worktrees/ai-search/Sampan，当前分支名 codex/sampan-storage-paths，HEAD/共同基线 ef7741294630d6ef0e505ebd75c1f836b4d1ca20。该提交同时由 codex/ai-search 与 feat/product 引用。原 D:/Wu/WinShunLite-early 的未提交改动未复制、未覆盖、未清理；本轮没有在原目录写入。原有名称分页 API/UI/索引版本修改互相依赖，本分支不声称已包含。

面向 AI 优先的本地内容检索，保留轻量版基线能力。检索解决去哪儿读，分段读取解决实际读了什么。命中片段不等于读完一百本书；模型推理时间、上下文和费用仍然存在。

## 审查和路线修订

泛化方案原拟引入 rg、换 SQLite FTS5、重建 MCP。代码审查发现仓库已有 ContentIndex 持久 gram 倒排索引、ContentScanner 验证、隔离 WinShunExtract 和原 Win顺 MCP/CLI；Sampan 尚未托管 AI 服务。保留现有索引，优先补接入、结构化过滤、来源版本和文档完整性；不新增强制 rg/向量库/OCR 依赖。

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

## 里程碑

- [x] 审查原修改依赖，建立附加隔离 worktree。
- [x] 开源、文档、论文、社区问题研究，修订路线。
- [x] M1：Sampan 只读 AI 宿主、独立 stdio relay、接入说明及端到端调用；AI 默认关闭，独立查询引擎。
- [x] M2：扩展名/排除目录与查询条件相交；MCP 端到端样本通过。
- [x] M3：source_version/expected_version 分段读取；来源变化拒绝续读。
- [x] M4：EPUB spine/正文、损坏 XML、ZIP 预算、DOCX 位置真实性回归。
- [x] M5：隔离生成语料、CPU/内存样本、设置 UI、便携包依赖与 SHA256 已验证；性能样本不代表冷缓存或大书库，见验证记录限制。
- [x] M6：使用说明、架构说明、验证记录与原工作区保护状态已核对。用户要求不提交、不推送，因此 Git 远端同步留待用户另行安排。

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

验证样本为 1000 个自动生成 Markdown 文件（17,513,620 字节）与少量排除/EPUB fixture。索引就绪等待 2.147 秒；4 次查询往返 18.77–843.14 ms；主进程工作集 36.11 MiB、私有内存 16.81 MiB、累计 CPU 1.969 秒。该样本没有严格冷缓存、没有 p95，也没有覆盖大型 PDF 书库或提取子进程峰值，不能据此承诺普适性能。完整口径见 docs/validation/ai-search/README.md。2026-12-15 补强了分段读取版本门槛；`ctest -R ^tst_mcp$` 通过（57 passed, 0 failed）。便携验证目录 dist/ai-search/validation 含 Sampan、MCP relay、WinShunExtract、Qt/PDFium 依赖、许可证与 SHA256 清单；不是安装包或正式发布包。

索引成本受文本量、文件数、gram 基数和更新频率影响。OCR 增加解码/栅格/识别成本，向量方案增加模型/库/重建成本。不默认全盘 OCR 或加载大模型。全库摘要还需要清单、进度账本和失败重试，不能用命中片段冒充通读。AI 宿主默认关闭，设置显式开启。
