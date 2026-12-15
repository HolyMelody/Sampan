# OCR 接入内容搜索的研究与验收边界

## 当前能力

仓库已经有 winshun.ocr-search。它复用 PaddleOcr 与 ONNX Runtime，可识别独立图片、PDF 渲染页和 Office 内嵌图片；OcrSource::extractImages 提取图像，OCR worker 在独立进程处理，OcrStore 将识别结果写入带 FTS5 的 SQLite 库，并保留 PDF 页码或 Office 位置。

这套能力目前是 OCR 搜索插件自己的扫描、数据库和 UI。Sampan 的正文索引仍由 ContentIndex 与 wsextract 维护，MCP search_content 查询正文索引；两边没有连接。PDF 中可提取的文本已可进入正文索引；扫描件页和独立图片没有进入 MCP 正文结果。因此“仓库有 OCR”不等于“Sampan AI 能搜索 OCR 文本”。

代码证据：src/ocr-search-plugin/OcrSource.cpp 的 extractImages；src/ocr-search-plugin/OcrWorker.cpp 的 workerMain；src/ocr-search-plugin/OcrStore.cpp 的 FTS5 建表和 Store::search；src/extract/Pdf.cpp 的 PDF 文字层提取；src/mcp/McpTools.cpp 的 search_content。

## 建议的接入方式

优先复用 OCR 插件的独立索引和识别进程，不把 PaddleOCR、ONNX Runtime、Qt Gui 或模型装载到常驻的 Sampan 主进程。Sampan 的 OCR 选项默认关闭；用户启用后由后台 OCR 插件索引指定目录，MCP 查询把 OCR 命中与正文命中合并，并明确标示来源为 OCR、文件路径、页码/图片位置、内容新鲜度和部分失败状态。

需要保持两种来源的语义清晰：正文可搜索 PDF 继续走 PDFium 文本层；扫描 PDF 走渲染与 OCR；图片 OCR 以图像文件为范围。若同一 PDF 混有文本页与扫描页，应逐页跳过已可靠提取的文本页，避免重复命中。OCR 识别失败或达到页数/像素/超时上限时，搜索结果必须显示不完整，不能宣称覆盖全文件。

集成接口的最小形状：从 OcrStore::search(query, limit, filters) 读回 Hit，映射为 MCP 内容结果；OCR 索引更新继续使用已有的 Worker 与 scan 路径。OCR 数据库位于 dataDir/ocr-index.sqlite；若使用独立 OCR 配置，宿主与 OCR 插件必须指向相同数据目录。

本轮新增 SampanOcrAdapter，只读查询已有 OCR Store，默认禁用，数据目录必须由调用方显式传入；适配器本身不自动运行 OCR 插件、不建立库、不识别文件。返回状态区分禁用、库缺失、无识别文字、可查询和错误，并传回 Store::Hit 来源。Store 查询新增 folders/excludedFolders 多目录范围过滤。适配器尚未从 Sampan MCP 接入；MCP 映射与 OCR 开关由集成层完成。

## 成本与限制

- OCR 模型可选安装，默认不下载、不加载；已有模型组件和离线缓存策略可复用。
- 每个扫描页需 PDFium 渲染和识别。现有 OCR 实现将识别放在低优先级 worker，单图上限 1 亿像素、单文件 500 页/张，并在回答中返回部分失败。接入时要保留这些边界。
- PaddleOcr 需要 Qt Gui、ONNX Runtime 与模型文件；把它静态链接到轻量 src/lite 会破坏轻量目标当前无 Qt Gui 的边界。独立 worker/index 是当前仓库中已有的隔离执行路径。
- OcrStore 现为 OCR 插件独立数据库。直接从 MCP 读它会引入新库依赖与更新同步语义；需确认同一用户配置、文件新鲜度和正在索引状态。
- OCR 的识别文本不是原始文档文字。MCP 结果要注明 source=ocr，保留页码/图片序号，以便用户核验原图。

## 资料

- PaddleOCR 原始论文：Du et al., “PP-OCR: A Practical Ultra Lightweight OCR System”, arXiv:2009.09941，https://arxiv.org/abs/2009.09941。该论文报告轻量检测/识别模型与中文字符识别实验；它支撑采用按需 OCR 组件的结构，不构成对本机扫描书籍准确率的保证。
- PaddleOCR 官方实现与模型说明：https://github.com/PaddlePaddle/PaddleOCR 。仓库中 src/app/platform/PaddleOcr.cpp 已封装当前使用的 PP-OCRv6 ONNX 模型。
- ONNX Runtime 官方性能与线程说明：https://onnxruntime.ai/docs/performance/tune-performance/threading.html 。线程数和并发会影响 CPU 使用；现有 OCR reader 设为 2 线程，应保留低优先级和取消能力。
- PDFium 上游源码及公共 API：https://pdfium.googlesource.com/pdfium/ 。现有插件已经通过 PDFium 渲染每页；正文提取也通过 PDFium 读文本层。
- OCRmyPDF 文档：https://ocrmypdf.readthedocs.io/ 。OCRmyPDF 可为扫描 PDF 增加 OCR 文本层，但作为文件改写工具不适合在只读搜索路径中覆盖原文件；本项目更适合使用 OCR sidecar/index。

## 验收项

1. 默认不开 OCR 时，安装的 OCR 组件不被加载，主程序内存和启动成本与当前内容搜索基线一致。
2. 启用后，对 PNG/JPEG 和中文扫描 PDF 查询已知关键词，命中包含准确路径、页码/图片位置、可核验片段；PDF 原件保持不变。
3. 普通文本 PDF 不重复产生 OCR 命中；混合 PDF 能搜到扫描页文字并显示正确页码。
4. OCR worker 缺失、模型缺失、源文件变化、取消、超时、加密 PDF、超大页和 500 页上限均有可见错误或 incomplete 状态。
5. OCR 查询仅在明确目录/扩展范围内检索；排除目录生效；过滤、排序和结果上限同正文搜索保持一致。
6. 重启后 OCR 结果可复用；文件变化或识别引擎版本变化后旧命中失效并重建。

本轮完成源码复用性审查、只读 adapter、独立回归测试源码与研究文档。adapter 已随 wsocrsearch 静态库编译；完整 WinShunOcrSearchApp 构建随后被 QML 资源目录生成失败阻断，测试源码尚需纳入共享测试构建并运行。MCP 查询集成和上述 OCR 识别端到端验收仍需由集成层完成。
