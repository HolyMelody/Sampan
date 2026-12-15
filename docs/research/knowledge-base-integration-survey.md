# 本地知识库与 Agent 检索方案调查

Date: 2026-12-15. Scope: compare retrieval and knowledge-base projects that may complement Sampan's local file search, OCR and MCP work. The upstream SAG projects were rechecked against their current repositories on this date.

## Recommendation

用户要求拿到一个完整产品，不再分别安装搜索器、OCR、模型服务或 MCP 客户端运行时。因此优先把可复用能力融入 Sampan 自己的索引、UI、MCP 与一个便携包：桌面搜索和编码 Agent 共用索引，结果携带路径、页码/行号、片段和源版本。SAG-Wiki 与 SAG-Benchmark 仓库采用 MIT；可以在保留版权和许可文本后复用代码，但其整个 Rust core 带入 AnyDoc、PDFium、SQLite、Jieba、MCP/HTTP 及其他依赖，会重复 Sampan 的提取和服务栈。优先只移植或重写 BM25、中文切词、查询扩展和证据选择中的可独立部分，并逐项审核依赖和模型许可。

SAG-Wiki 桌面应用与 SAG-Benchmark 中的 SAG2 方法是相关但不同的实现：前者是 Rust/Tauri 应用，后者的可复现 SAG2 检索代码是 Python。SAG2 的 SQLite FTS5/BM25 索引和 quick search 无需 LLM 或 embeddings；多跳证据筛选仍会按查询调用 JEV。官方 benchmark Quick Start 要求 Python 3.11+、uv、C 编译器，并示例配置 OpenRouter 的 JEV endpoint；如改用本地 decision model，需要另行配置并测 CPU 资源。不要把“零模型建索引”宣传成“整个 SAG2 零模型或零外部依赖”。编码 Agent 自身生成答案是另一项独立模型调用。

## 候选方案

| 项目/技术 | 值得借用的能力 | 成本和边界 | 对 Sampan 的判断 |
|---|---|---|---|
| SAG-Wiki / SAG2 | 原文索引与出处、BM25 快速搜索、Jieba 中文处理、跨文档证据检索、CLI/Skill/Agent 接口；SAG-Wiki 和 SAG-Benchmark 仓库均为 MIT | 两个实现需分开看：SAG-Wiki 的 Rust core 带 AnyDoc、PDFium、SQLite、Jieba、MCP/HTTP 等依赖，桌面安装包的识别/转换组件按需下载；SAG2 可复现算法在 Python benchmark 项目中，需 Python 3.11+、uv、C 编译器，深搜示例需要 JEV endpoint；另一个 Agent CLI 安装流程需 Node.js 18+ 和 npm | 学其检索排序和证据追踪；抽取可独立 BM25/中文处理逻辑并纳入 Sampan 的共享索引。整套应用、Python benchmark 或 CLI 都不作为 Sampan 用户的第二个产品依赖 |
| Zarc-RAG | 精确向量 Top-k 与权限预过滤/后过滤对照 | MIT 纯 NumPy 参考实现与 MS MARCO 实验，不是产品级 ANN 库；作者在该数据/查询集 1% 权限选择率的实验中报告 HNSW 后过滤 Recall@10 20.7%、FAISS IVF-Flat 59.6%、Zarc/CertEx 100% | 用作未来多租户/ACL 过滤顺序的回归基准。Sampan 当前本地单用户 passage 搜索不使用 ANN，数字不能外推为 Sampan 召回指标 |
| RAGFlow / DeepDoc | 复杂 PDF、OCR、版面及表格抽取 | 服务/容器栈及相当资源；常见 RAG 工作流配置 embedding 与聊天模型 | 只对难解析 PDF 做抽取对照，不作为轻量默认依赖 |
| PageIndex | PDF 目录树/章节层级检索，保留长文结构和页级出处 | 无向量，但本地树索引会调用 LLM 总结；检索也用 LLM；文档说明扫描件流程依赖云端 | 长篇文本 PDF 的可选专项；不符合零模型目标 |
| 本地 reranker (Qwen/Jina) | 对词法初筛的少量候选重排 | 模型文件、推理运行时、内存、模型许可；基准文档标注 Jina 权重为非商用 | 作为后续可选质量档，先测 CPU 延迟与商业分发许可 |
| Sampan 当前索引与 MCP | 本机内容搜索、原文读取、OCR 与 MCP 接入；OCR 推理和 PDF 组件纳入便携包 | 当前语义适配器仍要求兼容 embedding 服务；当前产品包尚未包含可自行启动的 embedding 推理服务及模型 | 保持内建主路径。将本地 embedding 运行时和可再分发模型纳入同一个完整包之前，先核对大小、许可、CPU 内存、冷启动时间和真实书库效果；云服务仅保留为用户明确选择的选项 |

## 单包产品的集成形状

1. 在 Sampan UI 中选择项目文档、PDF 和源码目录；复用已有内容索引和源版本管理。
2. 在同一索引中增加 BM25 chunk 检索与可追溯的位置记录，并通过内置 MCP 暴露只读搜索/读取工具。
3. Codex 连接 Sampan 随包提供的 MCP 服务；搜索工具返回路径、页码/行号、原文片段和版本标记，Agent 再读源文件核实。
4. SAG-Wiki 作为离线开发参考和验收对照，不作为用户运行时必须安装的第二个产品。其公开结果先作为待复现实验，不替代 Sampan 自己的数据集验收。

如果评估证明 SAG-Wiki 某项功能明显胜出，再按 MIT 源码、公开协议或干净实现移入 Sampan；不要只因其有 MCP 就让用户额外运行一个应用。保留唯一的 Sampan 索引和源版本核验，避免双份索引和结果漂移。若本地模型体积或许可阻止将其纳入一个安装包，优先提供降级明确的词法检索；把外部模型服务标作可选增强，不能把它算作开箱即用的完整离线产品。

## 检索模式要分开报告

- 精确文本/代码符号：固定字符串、正则或 `rg`，随后核对原文行。
- 零模型广泛搜索：BM25/FTS quick search，是 no-model 基线。
- 多跳证据检索：SAG2，记录 Jev/本地模型、数据是否离机、延迟与成本。
- 向量语义检索：保留 Sampan 可选 embedding，记录模型及索引/查询文本是否离机。
- 扫描 PDF/图片：先单独测 OCR 抽取质量，再测检索和页码出处。
- 答案撰写：Agent 模型与检索器分开；答案必须可回读到返回的原始段落。

## 基准口径与验收集

SAG-Benchmark 仓库将 SAG2 描述为 SQLite FTS5/BM25 与 JEV 在查询时连接原文证据，不在建索引时调用模型。仓库报告 MuSiQue、2WikiMultiHopQA、HotpotQA 各 1,000 个固定问题子集，MuSiQue 用于方法开发；EnterpriseRAG-Bench 有 511,962 份文档和 470 个标注问题。Recall@10 是标注证据召回，不是答案正确率。作者指出数据集、问题集和运行预算决定结果；在 Sampan 的中英文书籍、源码和扫描 PDF 上需要自己的盲测。Zarc-RAG 仓库报告其 20,000 个 MS MARCO passage、300 个人工相关性查询的对照；ACL 过滤选择率、向量维数、机器与实现均属于该实验设定。

本地验收集按问题标注目标文件和确切段落，报告 Recall@5/10、MRR、段落命中率、无结果/短结果率、p50/p95 延迟、索引刷新、OCR 质量及内容是否发给模型。查询覆盖中英文、代码符号、原句、改写、多文件、受限路径和只有扫描图像的页面。

## Primary sources

- SAG-Wiki: https://github.com/Zleap-AI/SAG-Wiki
- SAG-Wiki Rust core dependencies: https://github.com/Zleap-AI/SAG-Wiki/blob/main/core/Cargo.toml
- SAG-Benchmark: https://github.com/Zleap-AI/SAG-Benchmark
- SAG-Wiki built-in MCP tools: https://github.com/Zleap-AI/SAG-Wiki/blob/main/docs/zh-CN/SAG%E5%86%85%E7%BD%AEMCP%E5%B7%A5%E5%85%B7.md
- SAG CLI/Agent setup: https://github.com/Zleap-AI/SAG-Wiki/tree/main/cli/skills/sag
- SAG-Wiki current technology, optional components, and model requirements: https://github.com/Zleap-AI/SAG-Wiki#sag-wiki-in-one-minute
- SAG-Wiki current core dependencies: https://github.com/Zleap-AI/SAG-Wiki/blob/main/core/Cargo.toml
- SAG current repository (separate SAG architecture and app): https://github.com/Zleap-AI/SAG
- Zarc-RAG: https://github.com/atveit/zarc-rag
- RAGFlow: https://github.com/infiniflow/ragflow
- PageIndex: https://github.com/VectifyAI/PageIndex
