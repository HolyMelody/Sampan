# Sampan 内容搜索与 AI 接入

Sampan 的搜索版保留本分支基线的轻量搜索能力，提供本机只读 AI 检索。客户端需要支持 MCP stdio。内容搜索提供候选和可核对的原文；模型理解、总结、上下文和费用由所用客户端承担。

## 开始使用

启动随包的 Sampan.exe，按 Ctrl+, 进入设置，打开 **AI 连接**。开关默认关闭、即时生效。让 AI 客户端启动同一包中的 SampanMcp.exe。relay 不会自动启动 Sampan，宿主需保持运行。

常见 MCP 客户端配置如下，程序路径换成实际解压目录；配置入口以客户端文档为准。

    {"mcpServers":{"sampan":{"command":"D:/Apps/Sampan/SampanMcp.exe"}}}

独立配置可在启动前用 SAMPAN_HOME 指定数据目录，SAMPAN_INSTANCE 指定实例标签。宿主和 relay 应传入相同值。标签使用简短 ASCII，不含空格和路径分隔符。默认端点为 Sampan.Ai，标签 books 对应 Sampan.Ai.books。SampanMcp.exe --help 可查看参数；手工 --pipe 只接受端点短名。

桌面端按 F2 进入内容搜索。内容模式使用更宽的窗口；选中命中项后会在右侧预览显示命中片段并强调命中词，同时显示文本行、PDF 页、幻灯片或工作表位置。Enter 仍会用系统默认应用打开文件；不同应用没有统一的外部跳转接口，因此预览中的命中片段是跨格式一致的定位反馈。

客户端可在上述 sampan 配置对象中增加 env 对象，分别传入 SAMPAN_HOME 和 SAMPAN_INSTANCE。宿主也须从设置了相同环境变量的进程启动。

## 范围和排除

先通过 search_files 找目录或文件，再通过 search_content 在明确范围内搜内容。示例参数：

    {"query":"缓存失效","folders":["D:/Projects/Example"],"extensions":["cpp","h","md"],"exclude_folders":["D:/Projects/Example/build"],"limit":20,"timeout_ms":5000}

folders 限定目录和子目录；extensions 与查询中 ext:、*.ext 条件取交集；exclude_folders 提前排除子树。先限定项目、书库和格式能减少无关候选、磁盘读取和发给模型的文字。默认跳过的系统及工具目录，可通过明确指定目录或 include_system 调整。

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

具体参数以客户端 tools/list 为准。Sampan AI 宿主不提供写文件、改设置、打开文件、剪贴板或截屏能力。GUI 与 AI 使用独立查询引擎，AI 查询不会取消界面当前搜索。

search_content 的 complete=false 表示超时；queued=true 表示整个超时期间都在排队、尚未搜索；truncated=true 表示命中数超过结果上限。均不能当作已检查全部文件。complete=true 描述搜索调用完成，不保证每个受损或受限文档都已完整提取。

## 长文档和批量书籍

先调用 read_file_text，传入 path、offset: 0 和 max_chars: 20000。如返回 next_offset，下一段将它作为 offset，同时必须将上段 source_version 原样作为 expected_version；缺少版本时服务会拒绝续读。来源变化时返回 source_changed，不混入新文字；重新从头读并更新阅读记录。

版本标记基于文件身份、元数据和提取文本，是不透明的读取版本，不能当作原文件 SHA256。没有 next_offset 表示已到本次可读文本结尾；cut=true 仍表示因限制或损坏等原因未完整提取。

总结一百本书应先用 list_files 建立清单，逐本分段阅读，记录文件、版本、偏移、是否 cut 和失败原因。list_documents 只列索引已有文本，不能当作磁盘全部书籍清单；索引仍读取时项目可能增加。检索命中用于回答具体问题，完整阅读用于全书总结，完成判据不同。当前提供基础工具；持久阅读账本和自动摘要流水线由调用它的 Agent 维护。

## 文档边界

支持文本、代码及现有 Word、Excel、PowerPoint、WPS、PDF 提取。EPUB 按 OPF spine 顺序提取 XHTML 正文，过滤脚本和样式，保留段落及图片替代文字，不提供虚构页码。DRM、纯 SVG 正文、复杂版面还原不在覆盖范围。Word 没有真实分页标记时显示文档位置。

PDF 有可提取文字时可直接搜索，扫描图像需要 OCR。本轮没有将 OCR 或语义向量模型强制集成进 Sampan；原 Win顺 插件不能视为已经接入。损坏 XML、缺失章节、ZIP 预算等会标记不完整，避免把部分文本冒充全文。

速度取决于索引、候选量、冷/热缓存、格式、磁盘和范围。文件名命中速度不能等同正文检索或模型理解速度。测试证据见 [验证记录](validation/ai-search/)，执行状态见 [研究报告](research/sampan-ai-search.md)。

## English quick start

Run Sampan.exe, open Settings with Ctrl+, and enable AI 连接. Configure a stdio MCP client to run the packaged SampanMcp.exe. The relay requires a running Sampan. Use identical SAMPAN_HOME and SAMPAN_INSTANCE values for both processes when using a separate profile.

Prefer explicit folders, extensions, and exclude_folders. Inspect complete, queued, and truncated before claiming search coverage. For long files, pass next_offset as the next offset and must pass source_version as expected_version; a missing version is rejected. Restart if the source changes. No next_offset ends the available text; cut=true still means incomplete extraction. The calling agent maintains reading ledgers and summaries. OCR, semantic models, DRM EPUB and layout-faithful rendering are outside this implementation.
