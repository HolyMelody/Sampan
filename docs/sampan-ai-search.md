# Sampan 内容搜索与 AI 接入

Sampan 的搜索版保留本分支基线的轻量搜索能力，提供本机只读 AI 检索。客户端需要支持 MCP stdio。内容搜索提供候选和可核对的原文；模型理解、总结、上下文和费用由所用客户端承担。本页描述工作树中的接口；新 binary 的 A1–A3 验收仍待完成，工具是否可用以实际 tools/list 和状态响应为准。

## 开始使用

启动随包的 Sampan.exe，按 Ctrl+, 进入设置，打开 **AI 连接**。开关默认关闭、即时生效。让 AI 客户端启动同一包中的 SampanMcp.exe。relay 不会自动启动 Sampan，宿主需保持运行。

常见 MCP 客户端配置如下，程序路径换成实际解压目录；配置入口以客户端文档为准。

    {"mcpServers":{"sampan":{"command":"D:/Apps/Sampan/SampanMcp.exe"}}}

独立配置可在启动前用 SAMPAN_HOME 指定数据目录，SAMPAN_INSTANCE 指定实例标签。宿主和 relay 应传入相同值。标签使用简短 ASCII，不含空格和路径分隔符。默认端点为 Sampan.Ai，标签 books 对应 Sampan.Ai.books。SampanMcp.exe --help 可查看参数；手工 --pipe 只接受端点短名。

桌面端有 F2 内容搜索和命中预览路径。A2 cb74a768 已实现 Enter/双击优先打开内置全文命中预览、Shift+Enter 使用默认应用，定向构建曾成功但 GUI 未实跑；新按键行为、真实 page/line 标签和高亮均待新构建验收。旧路径仅将文件路径交给系统，不能承诺默认应用会精确跳到行/页或高亮。请按实际包的提示操作，不把代码中的位置字段当作 UI 已通过的证据。

客户端可在上述 sampan 配置对象中增加 env 对象，分别传入 SAMPAN_HOME 和 SAMPAN_INSTANCE。宿主也须从设置了相同环境变量的进程启动。

## 范围和排除

先通过 search_files 找目录或文件，再通过 search_content 在明确范围内搜内容。示例参数：

    {"query":"缓存失效","folders":["D:/Projects/Example"],"extensions":["cpp","h","md"],"exclude_folders":["D:/Projects/Example/build"],"limit":20,"timeout_ms":5000}

folders 限定目录和子目录；extensions 与查询中 ext:、*.ext 条件取交集；exclude_folders 提前排除子树。先限定项目、书库和格式能减少无关候选、磁盘读取和发给模型的文字。默认系统及工具目录规则以实际工具参数和策略为准。旧验证曾在隐藏 .codex 工作树记录 UI 检查 0 文件；显式范围的设计约束不等于任意目录已通过端到端验收。

AI 专用长期排除项可在该配置的 settings.ini 设置：

    [Ai]
    Enabled=true
    ExcludedFolders=D:/Private, D:/Projects/Secrets

修改文件前关闭使用此配置的 Sampan，再启动使排除规则生效。列表遵循 Qt INI 字符串列表语法，目录名含逗号时用带引号的列表项。排除规则用于 AI 搜索和读取，不代替系统权限，也不能约束客户端自身的其他文件工具。原文是否上传云端取决于 AI 客户端。

测试或限定书库可在同一配置用 [Index] 下的 Folders=D:/Books, D:/Projects 限制名称索引范围。未设置时保留原有范围；显式无效范围不会回退成全盘。

## 工具配合与完成状态

| 工具 | 用途 |
| --- | --- |
| index_status | 索引就绪状态、内容索引是否仍在读取 |
| search_files | 按名称、路径、类型找文件 |
| search_content | 按关键词、短语、正则找片段 |
| read_file_text | 分段读取文本，检查来源版本 |
| list_files | 按格式、目录逐页建立清单 |
| list_documents | 列出内容索引实际持有文本的文件 |
| list_folder、get_file_info、recent_files | 目录、文件信息和近期修改 |
| reading_task_start、reading_tasks、reading_task_status | 建立持久任务快照、列出任务、分页读取状态 |
| reading_task_checkpoint、reading_task_commit（兼容别名） | 保存版本、偏移、完成/不完整状态和客户端摘要 |
| reading_task_retry | 从头重试失败/不完整条目并记录 retry_count |
| ocr_status、scan_ocr、search_ocr | OCR 状态、显式范围扫描和命中；待专项验收 |
| semantic_status、index_semantic、search_semantic | 可选 provider 状态、建索引和语义召回；待专项验收 |

具体参数以客户端 tools/list 为准。Sampan AI 宿主不提供修改源文档、改设置、系统打开文件、剪贴板或截屏工具；OCR/语义索引和阅读账本会写入自身 profile 数据，不能把“源文档只读”理解成零磁盘写入。GUI 与 AI 使用独立查询引擎，AI 查询不会取消界面当前搜索。

search_content 的 complete=false 表示超时；queued=true 表示整个超时期间都在排队、尚未搜索；truncated=true 表示命中数超过结果上限。均不能当作已检查全部文件。complete=true 描述搜索调用完成，不保证每个受损或受限文档都已完整提取。

## 长文档和批量书籍

先调用 read_file_text，传入 path、offset: 0 和 max_chars: 20000。如返回 next_offset，下一段将它作为 offset，同时必须将上段 source_version 原样作为 expected_version；缺少版本时服务会拒绝续读。来源变化时返回 source_changed，不混入新文字；重新从头读并更新阅读记录。

版本标记基于文件身份、元数据和提取文本，是不透明的读取版本，不能当作原文件 SHA256。没有 next_offset 表示已到本次可读文本结尾；cut=true 仍表示因限制或损坏等原因未完整提取。

总结一百本书应先用 list_files 建立清单，逐本分段阅读，记录文件、版本、偏移、是否 cut 和失败原因。list_documents 只列索引已有文本，不能当作磁盘全部书籍清单；索引仍读取时项目可能增加。检索命中用于回答具体问题，完整阅读用于全书总结，完成判据不同。Sampan 的 reading_task_* 工具持久化任务清单、来源版本、偏移、完成状态和客户端提交的摘要；Agent 负责安排逐段读取、判断是否可总结并生成 summary。账本本身不会理解内容或自动生成摘要，持久化和恢复也不能证明模型已理解全文。A1 fb074a7e 已交付 additive、atomic、retry_count 和协议修复，定向构建与 ledger 单测通过；实时 MCP/PG19、同 profile 新宿主恢复仍未验。reading_task_commit 与 checkpoint 共用输入，旧包不保证具有此别名。


A1 新接口约定（fb074a7e，实时宿主仍待验）：

| 工具 | 输入与输出要点 |
| --- | --- |
| reading_task_start | task_id?/title? 和 paths 或 files；两者同时给出必须完全一致。返回 task_id/status/files/item_count |
| reading_task_status | task_id/cursor?/limit?；返回可见分页 items、item_count、returned、visible_files、next_cursor?、标题/状态/时间戳；无可见条目不直接等于持久化丢失 |
| reading_task_checkpoint / reading_task_commit | task_id/path/source_version/next_offset/finished/cut，另可 error?/summary?；返回 task_id/task_status/item_status/summary_saved |
| reading_task_retry | task_id/path；返回 task_id/status/retry_count |
| reading_tasks | limit?；保留 tasks/items 及兼容任务 items/item_count；计数、时间戳和可见条目仍受当前权限检查 |

The A1 protocol accepts paths or files in reading_task_start (both must match if supplied together). reading_task_status paginates currently visible items with cursor/limit and reports visible_files/returned/next_cursor. checkpoint and commit share the same version/offset/finished/cut/error/summary input; retry reports retry_count. reading_tasks keeps compatibility aliases and counts. Empty visible items alone do not establish ledger data loss; visibility checks still apply.

## 文档边界

支持文本、代码及现有 Word、Excel、PowerPoint、WPS、PDF 提取。EPUB 按 OPF spine 顺序提取 XHTML 正文，过滤脚本和样式，保留段落及图片替代文字，不提供虚构页码。DRM、纯 SVG 正文、复杂版面还原不在覆盖范围。Word 没有真实分页标记时显示文档位置。

PDF 有可提取文字时可直接搜索，扫描图像需要 OCR。当前工作树已出现 Sampan OCR adapter/worker 和语义 provider 的接入路径；原 WinShun 插件能力不能代替 Sampan 的专项验收。OCR 使用需显式扫描与可用模型；当前包脚本强制包含 OCR worker、ONNX Runtime 和 PP-OCR 模型。语义搜索需启用并配置可用 endpoint/model，不由关键词搜索自动获得。损坏 XML、缺失章节、ZIP 预算等需检查不完整状态。A2 的旧 OCR 样本只覆盖 MCP 命中，未覆盖 UI；新的隔离复跑 scan_ocr 300 秒超时、ok:false，尚不能宣称新包或 UI OCR 已通过。

速度取决于索引、候选量、冷/热缓存、格式、磁盘和范围。文件名命中速度不能等同正文检索或模型理解速度。测试证据见 [验证记录](validation/ai-search/)，执行状态见 [研究报告](research/sampan-ai-search.md)。上游项目的许可、依赖/模型条件与可比性说明见[中英对照表](research/ai-search-competitors.md)。A1 持久账本、A2 定位/OCR、A3 全文同次读取 BM25 统计仍需按新 binary 的证据复核，不能把旧样本外推为本轮验收。

## English guide

### Setup and connection

Run Sampan.exe, open Settings with Ctrl+, and enable AI 连接. Configure a stdio MCP client to run the packaged SampanMcp.exe. The relay requires a running Sampan. When using a separate profile, start both processes with the same SAMPAN_HOME and SAMPAN_INSTANCE values. AI is off by default. This guide describes working-tree interfaces; A1–A3 binary acceptance is pending. Confirm available tools and parameters through the running server.

### Search boundaries and tools

Use search_files to find candidate folders/files, then search_content with explicit folders, extensions, and exclude_folders. Folder and extension filters narrow the search; exclusions remove subtrees. These bounds apply to Sampan tools and do not constrain other tools available to the AI client. The earlier UI validation inspected zero files under a hidden .codex worktree; an explicit-scope design is not evidence of acceptance for every directory.

The MCP surface includes index_status, search_files, search_content, read_file_text, list_files, list_documents, list_folder, get_file_info, and recent_files. The bridge does not modify source documents, change settings, open files through the system, or access clipboard/screenshots. It can write its own profile indexes and reading-ledger state. The working tree also exposes reading_task_start, reading_tasks, reading_task_status, reading_task_checkpoint, reading_task_retry, ocr_status/scan_ocr/search_ocr and semantic_status/index_semantic/search_semantic. A1 fb074a7e adds reading_task_commit as an alias of reading_task_checkpoint; older packages may not have it. Exact parameters come from the running server's tools/list response.

### Completeness and long files

Check complete, queued, and truncated before describing coverage. queued=true means the request stayed queued for its timeout; truncated=true means the result limit was reached. complete=true means the call completed, not that every damaged or restricted file was fully extracted.

For long files, pass next_offset as the next offset and source_version as expected_version; a continuation without the version is rejected. If the source changes, restart from offset zero. No next_offset means the available extracted text ended; cut=true still means extraction is incomplete. Sampan reading_task_* tools persist the task snapshot, versions, offsets, item states and client-submitted summaries. The agent schedules reads and generates the summary; Sampan does not generate it. A1 fb074a7e delivered additive/atomic/retry_count and protocol fixes; its targeted build and ledger unit test passed. Live MCP/PG19 and restoration in a new host using the same profile remain unverified. Neither persistence nor finished status proves model comprehension.

### Formats and limitations

The current extraction path covers text/code, Office/WPS, PDF text, and EPUB spine-ordered XHTML. OCR worker and semantic-provider adapters exist in this working tree but remain subject to focused acceptance. OCR use is optional while OCR binaries/models and ONNX Runtime are mandatory inputs to the current package script. Semantic retrieval needs an enabled, available endpoint/model. DRM EPUB access, SVG-only EPUB body extraction and layout-faithful rendering are outside the documented extraction scope. A hit excerpt helps locate text; it does not establish that a whole book has been read. A2 reports that the old OCR evidence covers MCP hits only; the newer scan rerun timed out after 300 seconds and returned ok:false. UI OCR positioning is unaccepted. A2 cb74a768 implements Enter/double-click preview and Shift+Enter system opening; its targeted build succeeded, but GUI behavior still requires a runtime check. Opening a file in an arbitrary default app cannot promise exact page/line navigation or highlighting.

Use the [validation record](validation/ai-search/README.md) for measured scope and limitations, and the [research report](research/sampan-ai-search.md) for design decisions. The [bilingual upstream comparison](research/ai-search-competitors.md) lists source links, licenses, dependencies, model/network conditions, and comparison caveats. Sampan acceptance remains pending: A1 durable ledger, A2 strict locations/OCR/UI, and A3 full-text BM25 statistics from the same read require their own binary evidence.
