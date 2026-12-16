# 简繁名称合成验收契约

`name-cases.json` 仅描述合成输入与期望，不是执行记录；本目录用例尚未运行。
不读取用户文件、索引或正式 profile，不涉及正文检索。

`match` 表示普通名称匹配；`rank` 要求同一次结果中原字面命中在转换命中之前；
`folder`/`exclude-folder` 使用查询解析器的目录边界，不能把相似名称目录当成同一路径。
`着`/`著` 台湾异体转换已接入候选实现；当前回归在接入前曾证实“睡着的猫”
无法命中“睡著的貓”。修复版本尚未构建，不能标为通过。

后续实际入口：`tst_core simplifiedTraditionalBookNames` 和
`tst_litepaging simplifiedAndTraditionalBookNamesReachRealWindow`。
二者需要最终增量构建，GUI 用例等待全机资源窗口。
预备串行脚本为 `verify-han.ps1`；统一窗口批准后可运行
`pwsh -NoProfile -File build/parallel-prep-light/verify-han.ps1 -Build -Core -Paging -Gui`。
脚本只构建四个相关目标（MSVC 并行数 1），只运行五个核心函数、
SearchPresentation/NamePaging 定向套件，以及一个隔离 LiteApp 简繁用例；
不包含 `tst_hhsearch` 或全量 `tst_core`。
