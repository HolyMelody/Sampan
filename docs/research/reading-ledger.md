# 自动批量阅读与摘要账本

## 设计与边界

批量阅读必须区分“搜索命中”和“清单内每个文件都读完”。本项目已有分页文件清单、分页内容清单，以及带 source_version / expected_version 的分段读取工具。账本把清单快照、每个文件的读取版本、下一个偏移、完成/截断/失败状态、重试次数和摘要持久化，使调用方能在进程重启后继续工作。

阅读账本是状态存储，不是摘要模型。MCP 客户端负责按文件和段落调用现有读取工具，并在每段后 checkpoint；读完且 cut=false 后，客户端可将其生成的摘要写回账本。Win顺不内置模型、不自动把全部书籍送往云端，也不把不完整提取标记成已完成。

账本位于 profile 的 reading-ledger.json：设置了 SAMPAN_HOME 时写入该目录；否则使用 Qt 的应用本地数据位置。写操作持有 QLockFile，通过 QSaveFile 原子提交。损坏 JSON、未知 schema 或写入失败时保留现有文件并返回错误。来源路径必须为绝对路径，MCP 工具层仍须使用既有可见性/排除规则验证所有输入路径。

## 研究依据

- MCP 工具由客户端通过 tools/list 发现、通过 tools/call 调用；协议本身不承诺客户端如何调度一批长任务。因而批处理进度必须显式存储，而不能假设 MCP 会恢复被中断的调用。
- 长上下文研究显示，模型对位于上下文不同位置的信息利用不均；按来源分段、保存来源版本并允许重读，比把很多全文合并成一次上下文更可追踪。见 Liu 等人的 Lost in the Middle。
- 原子替换可避免进程在写账本时被中断后留下半个 JSON。这里使用 Qt QSaveFile 的临时文件提交语义，并用 QLockFile 串行化不同进程/实例的更新。

## 一手资料

- MCP 官方规范：<https://modelcontextprotocol.io/specification/2025-11-25/server/tools>
- Qt QSaveFile：<https://doc.qt.io/qt-6/qsavefile.html>
- Qt QLockFile：<https://doc.qt.io/qt-6/qlockfile.html>
- Liu et al., 2023, Lost in the Middle: How Language Models Use Long Contexts: <https://arxiv.org/abs/2307.03172>

## 验收重点

- 进程重启后任务和 offset 可恢复；source_version 变化时不允许从旧 offset 续读，重启到 offset 0 会清除旧摘要。
- cut=true 与读取错误进入需复核状态；只有版本一致且完整读取完成后才接受摘要。
- 失败项重试会从头开始并递增次数；重复路径、相对路径和重复 task id 被拒绝。
- 并发写入保留所有任务；JSON 损坏时原始字节不被覆盖；写入使用原子提交。
