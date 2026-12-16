# Sampan 搜索分页验收（2026-12-15）

代码提交：`756bf7a9`。Name 列排序使用索引游标分页；Rank 最匹配、最新、最早、打开最多扩大 limit、重算并替换完整前缀，步长 300、上限 4800。

本页记录分页实现当时的定向验收（3 个 CTest 目标、LiteApp 测试 8/8）。后续快捷键、CLI 生命周期及混拼改动已在[维护验收](../sampan-maintenance-20261215/README.md)中重建并复跑：5 个相关 CTest 目标全部通过，LiteApp 分页测试现为 11/11；两次结果对应不同测试集，不相互覆盖。

时间排序原失败来自夹具：10–50 的 modified 值被 `knownTime()` 视为无效时间。测试使用有效时间戳后按产品的最新/最早语义断言完整前缀，并未迁就实际值改预期。Rank grow 所有页面返回前验证查询起止 generation/revision 和 Ready/Refreshing 状态；查询中变更答 stale。cap 答案立即关闭 LiteApp 与窗口续页状态。

## 验证

PowerShell 7，先 `. ./scripts/devshell.ps1`：

```powershell
cmake --build build/paging-gui --target WinShunLite tst_searchpresentation tst_namepaging tst_litepaging
ctest --test-dir build/paging-gui -R '^(tst_searchpresentation|tst_namepaging|tst_litepaging)$' --output-on-failure
```

四个目标此前成功构建，收尾复核为 `ninja: no work to do`；精确 CTest 3/3 通过。未构建的 `tst_hhsearch` 不在本轮命令内。精选结果见 `ctest.txt`、`searchpresentation.txt` 和 `litepaging.txt`；旧 `build/paging-gui/result.txt` 是修复前失败日志。

`tst_searchpresentation` 16/16：包含时间排序、查询过程中快照变化、All 下 app 文件及 Place 快捷方式去重、total 与唯一行数，以及分页客户端策略。`tst_namepaging` 通过，覆盖列排序游标分页。

`tst_litepaging` 8/8：独立 `SAMPAN_HOME`、无卷访问/扫描的 5105 条合成索引，直接组装真实 LiteApp/LiteWindow，禁用托盘、不注册全局热键、窗口不抢焦点。定向滚轮消息使四种 Rank 从 300 续到 600，断言全局顺序、真实 History 次数重排和整前缀替换；另覆盖查询/排序切换后的旧答案过滤、4800 cap 时 hasMore/pending 关闭与实际条数文案。

![隔离窗口 cap 状态栏](cap-status.jpg)

## 证据边界

这是合成索引下真实窗口的自动化验收。真实用户索引规模、人工滚轮手感以及原 `md/pdf` 现场投诉未验证，不能据此标为通过。没有调用正式产品启动入口、操作用户运行实例或访问用户数据/`D:/Wu/frozen-index`。`build/pageacc` 保留；原始 BMP、profile 与完整日志保留在 `build/paging-gui`，本目录只收精选小型证据。
