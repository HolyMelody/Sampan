# 飞舟 Sampan · AI 内容搜索版

Windows 本地文件搜索和内容检索，面向支持 MCP 的 AI 客户端，保留原生搜索界面。当前为独立分支的便携预览，来源于 WinShun，保留 [MIT 署名](LICENSE)。

![AI 连接设置](docs/validation/ai-search/settings-100.png)

当前工作树有以下实现路径；本轮 A1–A3 新 binary 的验收尚未完成，不能将列表当作发布验收清单：

- 文件名、路径、拼音、类型，以及正文关键词、短语和正则检索。
- 独立 AI 查询引擎和 SampanMcp.exe stdio 中继，按目录、扩展名、排除目录约束内容访问。
- 带来源版本的分段读取；Sampan 工具持久化阅读任务、检查点和客户端生成的摘要。
- 文本、代码、Office/WPS/PDF 提取及 EPUB spine 顺序读取。
- OCR worker 与可选语义 provider 的接入路径；模型、扫描完整性、UI 定位及包内容均须分别验收。

解压与源码版本对应的预览包，运行 Sampan.exe，按 Ctrl+, 打开 **AI 连接**；默认关闭。宿主需保持运行，AI 客户端运行同包 SampanMcp.exe。独立数据目录通过 SAMPAN_HOME 指定，实例标签用 SAMPAN_INSTANCE，宿主和中继须一致。Start-Sampan.ps1 提供便携启动入口。配置、工具表、完成判据和限制见[中英文接入指南](docs/sampan-ai-search.md)。

源码构建入口为 PowerShell 7 / MSVC / CMake；当前 scripts/package-sampan.ps1 要求 Sampan、MCP relay、提取器、PDFium、OCR worker、ONNX Runtime、OCR 模型，并部署 Qt/MSVC 运行库、许可和 SHA256。OCR 使用可选，但该脚本的包资产目前是必需项。脚本存在不表示新包已验收；本次文档工作未构建、打包或发布。

命中片段不等于读完书。提取上限、损坏、超时和来源变化必须检查；摘要由 AI 客户端生成，其模型、联网与费用由客户端决定。DRM EPUB、完整版面还原和自动全库总结没有验收承诺。旧[验证记录](docs/validation/ai-search/README.md)只覆盖其注明的样本；隐藏 .codex 路径的 UI 零文件记录仍是覆盖限制。A2 已回报 OCR 新复跑超时，不能用旧 MCP 命中宣称 UI 通过。

[研究与验收边界](docs/research/sampan-ai-search.md)区分历史证据和本轮门禁；[功能与上游对照](docs/research/ai-search-competitors.md)列出为什么选择 Sampan、WinShun/Everything 能力、许可证、模型条件及嵌入取舍。

## English

Sampan is a native Windows file/content search preview for MCP clients, derived from WinShun under MIT. This working tree contains search, bounded content access, a stdio relay, version-bound reads, durable reading tasks, an OCR worker adapter and an optional semantic provider. These are implementation paths; acceptance of the A1–A3 binaries remains pending.

Run Sampan.exe, enable AI in Settings (Ctrl+,), and configure the client to run SampanMcp.exe from the same package. Keep the host running. Use matching SAMPAN_HOME and SAMPAN_INSTANCE values for both processes. The [bilingual guide](docs/sampan-ai-search.md) covers setup, tools, completeness, and privacy.

Sampan tools persist task state/checkpoints and store client-generated summaries; the client schedules reading and generates summaries. Tools do not edit source documents, while indexing and ledger operations write profile data. OCR use is optional, but the current packaging script requires OCR binaries/models and ONNX Runtime alongside Qt/PDFium/MSVC dependencies and notices. A script or older archive is not evidence that a new package passed acceptance.

Search hits do not prove complete reading. Check truncation, extraction failures, source versions and timeouts. The old validation record has a hidden-path UI coverage gap; a newer A2 OCR rerun timed out, and the earlier MCP sample does not establish UI positioning. External application opening cannot promise exact page/line navigation. See the [research status](docs/research/sampan-ai-search.md) and [source-backed comparison](docs/research/ai-search-competitors.md). No build, packaging, push or release was performed for this documentation change.
