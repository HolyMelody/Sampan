# Sampan Light 项目交接档案

更新：2026-12-16（北京时间）。唯一权威档案：E:/My_New/Sampan-Light/PROJECT-ARCHIVE.md。范围仅限 Windows 本机文件名/路径搜索（Light）；正文全文检索、OCR、BM25 属 Sampan Pro。Skill/desktop-tree 全项目排除。

## 愿景与分界

Light 是本机文件名/路径搜索的轻量缝合产品：借鉴 Everything、WinShun 及市面开源搜索库中表现好的能力，追求最快、最低 CPU/内存、全面且稳定；不漏、不假、不慢，变化后尽快可搜，并尽量不争抢前台帧与磁盘 IO。简繁输入应互相找到对应文件名，同时保留真实路径、字面优先、命中位置准确。Pro 独立负责文件内容全文搜索。只将有日志/源码/可复现回执支持的事实记为证据；静态分析、历史报告、构建、进程启动、GUI交互分别标注，不相互替代。

权威论文与验收口径：D:/Wu/WinShunLite-early/docs/专题/本地文件搜索.md、docs/专题/稳定性.md、docs/调研/外部问题台账.md。早期结果可达性记录：docs/validation/search-results-handoff-20261214.md。稳定验收需核对无漏/重复、快照与更新新鲜度、规模增长、CPU/RSS/IO及冷/热查询；具体阈值以论文原文为准。

## 核心发现、失败及验证边界

- 用户曾见名称搜索约236,379条结果但滚动几十条后认为不再继续。静态代码审查确认当时GUI单次最多取300条且没有滚动续载通道；用户现场只看到几十条未独立复现。后续分页历史材料报告合成窗口四种Rank排序、前缀续页及上限测试，但不能代表真实用户索引/手感完整验收。历史报告还记录一次排序测试失败（期望tn2.txt、实际tn0.txt）、CTest缺失tst_hhsearch.exe；后续旧批次测试报告通过不能代替简繁改动后的结果。
- 简繁专项日志真实结果为2 passed、1 failed：“睡着的猫”未命中“睡著的貓”。日志596字节，SHA256 148DDC064DF1A02EB384D0FF5445101D2E4B0E4B0317C844E023348BC0B7AB6D。OpenCC固定revision 5c764a5a886f46eb365656ed91a0410d7162fac6 的只读研究建议 tw2s.json 采用逆向台湾短语、逆向异体、简繁短语、字符表顺序；不能全局硬编码“著→着”。转换可能合并髮/发、後/后，建议保留原名与原始偏移、规范化仅作低优先级别名。此建议未实测；gram召回、scanner规范化、高亮映射、旧索引重建及准确性仍未验收。
- 代码静态审查发现名称分页六入口的部分间接测试覆盖与常规pageFingerprint/禁用条件直测缺口；不代表最新源码测试结果。来源见A13条目。
- A16隔离GUI审查：隔离profile需唯一，ExplorerMenu/UriProtocol关闭；桌面run脚本可能改桌面主题/壁纸，不宜当作无影响启动器。A20静态query审查：词项AND、引号、未引号竖线OR、过滤器与ASCII折叠等解析规则；foldAscii不是完整Unicode规范化。A36审查：竞品数据样本与scope差异不足以证明性能优势；部署/许可未核实。这些都是静态/文档审查，未证明真实查询/GUI/部署验收。
- A8共享ContentScanner静态审查：LF/CRLF行数与1-based匹配行；range为snippet内QString UTF-16 code units偏移，省略片段会修正。空行、UTF-8 CRLF、中文前缀range、scanner跨chunk/奇数字节边界有测试缺口；未构建或测试。它是共享代码线索，不作为Light正文搜索能力或Pro交付证明。

## 来源与删除状态

本档案覆盖且已有历史deleted:true记录的9个来源ID：01a27529-e739-7800-a057-843c950436fb、01a272f3-bfea-7b11-9c3a-fcf208f1dea8、01a27738-ca57-7cb3-994e-47cd104c50ce、01a27053-cef9-7a72-b3e5-25090fbcabfe、01a27968-d415-7170-a3fc-40d71a61262f、01a27a30-36d4-7ef3-b9d4-3444e6949f36、01a27a2f-7dd3-7652-a16a-f9202e19d99a、01a27a3d-5f29-7113-85e1-eb45ce90b3ab、01a27a5d-721f-7972-8bf8-6de66113191e。A16/A20/A36已由Pro负责人确认其Pro边界事实也落入E:/My_New/Sampan-Pro/PROJECT-ARCHIVE.md；Light为唯一删除owner。当前重试三条均返回“No Codex thread found”，完整历史分页未列出这些ID；这是无新增删除回执，不重复计数。Pro负责人提供的Pro档案复核值：64,425字节，SHA256 e5d5679b027a808b1cffabc3a248a28b8ce6f4bef783d3ed43f0e16a8c41d151。

A8来源 01a27a42-2bae-75a0-ba2e-c4ceaca0662e，turn 01a27a42-710f-77b2-9dbe-49a065cbe1ff，2026-12-15 23:11:44–23:26:55（北京时间）。本档案已补入上述静态审查摘要；该来源删除结果见下方实际回执。唯一愿景线程01a27c88-7f38-7460-9d9e-72f89d001ca3保留。除愿景和已覆盖来源外，剩余历史中大量为Pro材料；不要按标题误删。Skill来源均不纳入。

## 分支、dirty与可复用产物

归档仓库分支 codex/light-archive-20261216，工作区 E:/My_New/Sampan-Light。当前D盘主工作树 D:/Wu/WinShunLite-early 是 feat/product，HEAD 102d25b4873f8f185a3522fd7fe930cab91622ac；含共享基础设施、Light与Pro dirty内容，禁止把整个快照作为纯Light产品提交。Pro正文搜索源码diff及BM25测试由Pro保存在 E:/My_New/Sampan-Pro/evidence/cross-worktree-bm25；Pro原件未动。

本机保全路径（未纳入归档Git提交，避免推送索引/构建数据）：
- preservation/light-branches.bundle：7个Light相关refs及历史，已报告git bundle verify通过；未完成产品分支合并/删除。
- preservation/early-light-dirty、preservation/acrylic-dirty、preservation/phase4-dirty：对应dirty快照/patch/manifest。acrylic 8文件、phase4 39文件的副本及hash此前已核验；原工作树保留。
- preservation/complete-evidence：六个证据目录共3,014文件、1,274,586,120字节；含可能含用户路径的索引，只在本机保全。本轮对副本逐项复核manifest：缺失0、大小或SHA不匹配0；manifest SHA256 ACA888F421853A06F63EF6AAB9C598502D902C3BAC23818530457F100C208438。此前回执称源与副本逐项hash相同；本轮未重新读取源盘文件，源文件未删除。
- evidence/source-snapshot：精选论文、验证README、失败/构建材料及EXE的31条清单项；manifest SHA256 1D8089DC23E4D5DB42DB3BF7575E18853B7732D55E68F3A836B0057BB78F2F38。Sampan.exe SHA256 1F869DCE3FC631699ADE90A93211FDF005A2477F5D42EEC41737BE4633B0E366；仅证明文件存在，不能证明本轮启动。
- 早期核心日志：build/paging-gui/dependency-rebuild-final.txt、CMakeCache.txt、ctest-final.txt、result.txt；维护论文与历史验证见上方路径。完整原文均在D盘源工作树且其副本在上述快照目录。

## 交接状态与剩余项

本轮未开发、编译、测试、启动GUI、合并产品分支或删除源工作区/构建文件；目录与索引数据均保留。3,014文件副本完成并已核验。尚未完成 detached worktree dirty逐项保全/产品线归属、分支合并、旧工作区重复清理；不得删除有dirty内容、独有提交、用户索引或唯一证据的目录。A8已覆盖，待本轮真实删除回执。简繁查询、最新build/test/GUI及真实规模资源指标仍待后续负责人验收。

归档提交边界：仅PROJECT-ARCHIVE.md及精选小型证据，不含preservation、用户索引或构建缓存。远端只允许gitee与mine（GitHub HolyMelody/Sampan），禁止origin。愿景线程保持等待用户/后续AI指令。

- A8 01a27a42-2bae-75a0-ba2e-c4ceaca0662e：核心摘要落盘并核实后调用 delete_thread(source=codex)，实际回执 deleted:true（host local），2026-12-16北京时间。

8个 detached worktree（C:/Users/xyh/.codex/worktrees/{0b17,1414,63e5,8619,aa69,bbfb,c627,e936}/WinShunLite-early）均为HEAD 474aefafc7a57607e0b3429ca6d0d30a5033d428，16项dirty清单hash相同（manifest SHA256 7129BD04193FC42DE3C0A15F14280AEC053ADB5147B9370B3B66B8562054D561），但内容混有Light、Pro及共享改动。E盘只证明精确保全其中4项，ChineseForms.cpp/.h、OpenCC README/TSPhrases.txt及其他tracked patch尚无完整逐文件副本证明；不得据相同hash或bundle推断dirty已全保全，也不得回收这些worktree。
