# Sampan 混拼与运行维护验收（2026-12-15）

本轮在现有脏工作区完成定向验证，不代表干净发布包或完整产品验收。没有操作用户运行实例、用户数据、`D:/Wu/frozen-index`，没有清理 `build/pageacc`。

实现提交：`0cb54eb2`（混拼与候选预算）、`3dc4d441`（快捷键及 CLI 生命周期）、`8e701bbd`（补齐基线 SearchEngine 已使用的 PlaceHit::named 定义及 HHSearch 测试）。原有内容候选 heap merge、revision 状态输出、product-consistency 脚本及 revision 测试保留在工作区，未混入这些提交。

后续简繁专项仍在工作区开发，不能沿用下方旧批次通过结果表示最新版本已通过：最新 `tst_core simplifiedTraditionalBookNames` 曾失败于“睡着的猫”没有命中“睡著的貓”，负结果见 [han-name-regression-before.txt](han-name-regression-before.txt)。确认原词表缺台湾异体链后，已按固定 OpenCC tw2s 顺序补表并加入短语内部区间、发/髮、后/後与语义保护回归，但当前改动尚未构建或运行。`tst_litepaging` 也新增隔离简繁窗口用例，尚未构建/运行。

## 实现与根因

- 当前简繁名称实现按 OpenCC tw2s 的台湾异体→繁转简顺序执行，各阶段短语优先、单字回退，字面命中保持更高排序；排除词、目录词、`matchPath`、`matchName` 和精确名称判断沿用同一规则。名称原文不改写，转换可能有损合并同形字，最终回归尚未完成。混拼示例为 `年度bg`、`报g`；同音展开仍最多 8 个候选，读音表每字最多 3 音。正文内容的 gram 召回、正文匹配与高亮尚未简繁化或验收，固定负载资源测量也未完成。
- 快捷键替换先取得新绑定，冲突或无效输入保留原绑定；只有成功后才保存设置。设置页与托盘提供更改入口，失败提示不覆盖搜索结果状态。
- CLI accept/client 线程由 LiteApp 持有并支持停止事件取消。复核发现提前连接的客户端返回 `ERROR_PIPE_CONNECTED` 后被失败分支覆盖；新增确定性测试先复现失败，再修正判断。负结果保留在 `cli-regression-before.txt`。
- 曾因本机 MSVC 的中文 `/showIncludes` 输出与构建目录记录的英文前缀不符，导致 Ninja 漏记头文件依赖，类布局变化后复用旧对象。已修正任务构建目录的前缀并完整重编相关依赖。最终 `Query.cpp.obj` 记录 154 项依赖，包含 `Pinyin.h` 和 `Query.h`；探针、配置备份、依赖表和完整构建日志保留在 `build/paging-gui`。这项修复属于本机构建状态。

## 构建与测试

PowerShell 7，经 `. ./scripts/devshell.ps1` 进入 MSVC，成功构建 `WinShunLite tst_core tst_hhsearch tst_searchpresentation tst_namepaging tst_litepaging tst_litecli`。完整日志：`build/paging-gui/dependency-rebuild-final.txt`，退出码 0。构建仍有既存警告，未将其清零当作本轮目标。

精确 CTest：

```powershell
ctest --test-dir build/paging-gui -R '^(tst_hhsearch|tst_searchpresentation|tst_litepaging|tst_litecli|tst_namepaging)$' --output-on-failure
```

结果 5/5，见 `ctest-final.txt`。为保留可核对的 QtTest 明细，同一组已构建目标另输出文本日志：

| 目标 | QtTest 结果（包含 init/cleanup） | 证据 |
|---|---|---|
| tst_searchpresentation | 16 passed，0 failed | tst_searchpresentation-final.txt |
| tst_namepaging | 6 passed，0 failed | tst_namepaging-final.txt |
| tst_litepaging | 11 passed，0 failed | tst_litepaging-final.txt |
| tst_litecli | 7 passed，0 failed | tst_litecli-final.txt |
| tst_hhsearch | 7 passed，0 failed | tst_hhsearch-final.txt |
| tst_core 定向 | 8 passed，0 failed | core-focused-final.txt |

核心只取 `pinyinBasics pinyinFind pinyinSearch homophoneQueriesCoverEarlyPolyphonicCharacters homophoneQueries indexRevisionTracksSemanticChanges` 六个函数。中途误含整个 `tst_core` 的 CTest 命令已中断，不记作通过；完整核心套件未验收。直接启动未配置 Qt 路径的早期失败也不计入通过证据。

## 隔离窗口与边界

`tst_litepaging` 使用专属 `SAMPAN_HOME`、无卷访问/扫描的合成索引和真实 LiteApp/LiteWindow。四种 Rank 均经滚轮消息从 300 续到 600；断言完整前缀、真实打开次数重排、迟到请求过滤、4800 cap 时 hasMore/pending 关闭与总数文案。新增混拼/多音查询也通过真实窗口路径。

本轮重新生成并检查的 cap 截图如下；原始 BMP 与 profile 保留在 `build/paging-gui/window-acceptance-583aa13f-6da1-4b0e-837e-5b208f04b870`。简繁名称专项使用 `tst_core simplifiedTraditionalBookNames` 定向验证；尚无简繁 GUI 证据。

![当前隔离窗口 cap 文案](cap-current.jpg)

这是自动化合成索引窗口验收。人工滚轮手感、真实用户规模、原 md/pdf 投诉、安装与升级、完整 startup 时序、长期资源曲线和全部冻结产品门禁仍未完成。本轮未启动正式产品入口，也未替换用户实例。
