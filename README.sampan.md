# 飞舟 Sampan · AI 内容搜索版

Windows 本地文件搜索和内容检索，面向支持 MCP 的 AI 客户端，也保留轻量原生搜索界面。当前为独立分支的便携预览版，来源于 WinShun，保留 MIT 署名。

![AI 连接设置](docs/validation/ai-search/settings-100.png)

- 文件名、路径、拼音、文件类型、内容关键词、短语和正则检索。
- AI 使用独立查询引擎；提供只读 MCP stdio 中继 SampanMcp.exe。
- 按目录、扩展名和排除目录过滤；显式内容范围保持硬边界。
- 分段读取附带来源版本，文件变化后拒绝继续混读。
- 支持文本、代码、现有 Office/WPS/PDF 提取，以及按章节顺序读取 EPUB。

解压便携包后直接运行 Sampan.exe，按 Ctrl+, 打开设置中的 AI 连接。默认 AI 关闭。MCP 配置示例、范围设置和完整阅读流程见 [接入指南](docs/sampan-ai-search.md)。若希望数据与程序一起存放，使用 Start-Sampan.ps1；AI 中继也要传相同的 SAMPAN_HOME 和 SAMPAN_INSTANCE。

构建：在 PowerShell 7 进入 MSVC 环境，配置本项目 CMake 后构建 WinShunLite、SampanMcp、WinShunExtract。scripts/package-sampan.ps1 从独立 Release 构建目录生成含运行库、许可和 SHA256 的便携 ZIP；不执行安装、更新或公开发布。

本轮不包含扫描件 OCR、语义向量模型、DRM EPUB 或自动全库摘要。命中片段不等于读完书；提取上限、损坏及超时会在工具结果中说明。性能与验证范围见 [验证记录](docs/validation/ai-search/README.md)，取舍和后续计划见 [研究报告](docs/research/sampan-ai-search.md)。原工作区尚未提交的分页修改未合入本分支。

## English

Sampan is a native Windows file and content search app with a read-only stdio MCP bridge. Run Sampan.exe, enable AI in Settings (Ctrl+,), and configure your MCP client to run SampanMcp.exe. Narrow requests by folders, extensions and exclusions. Read long documents in version-bound chunks. OCR, vector search and automatic whole-library summaries are outside this preview.

The portable archive includes dependencies, licenses and checksums. No installer, updater or public Release is published by this branch. See the [AI guide](docs/sampan-ai-search.md) for environment/profile isolation and completeness limits.
