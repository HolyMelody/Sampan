# Sampan 产品验收阈值冻结表

冻结日期：2026-12-14（Asia/Shanghai）。本表把交接第七节阈值原样冻结为本轮开跑前判据。跑后不得改阈值、范围、样本来追认通过。论文若对同项规定更严格口径，采用更严格者并注明来源。未真实运行一律记 NOT RUN。

## A 基线

| 项目 | 固定判据 | 状态 | 证据 |
|---|---|---|---|
| 冻结快照 | D:\Wu\frozen-index\index.bin SHA-256 必须等于 45E0E9954BC6FEBF1F22CB41C84DE731A18B6AD982AC6E139E5CFEA4CC349CA2 | 已核对 | 起手审计记录待归档至 A |
| 新旧金标准 | 每项差异逐条解释，必须有原始字节解析、CLI、旧 golden 三方对照，不得用 -Update 自证 | NOT RUN | D:\Wu\accept\A |

## B 一致性

| 项目 | 固定判据 | 样本 | 状态 | 证据 |
|---|---|---:|---|---|
| B1 重启不动点 | 连续 3 次启动；第 2 次起 added==0、MISS==0；entries 三次相同；index.bin 后两次不变 | 3 次完整启动 | NOT RUN | D:\Wu\accept\B |
| B2 同路径重复 | 命中规模约 10,000 / 100,000 / 1,000,000；每尺度 5 查询，拉全结果，路径按大小写敏感分组；重复数为 0 | 15 查询 | PASS | D:\Wu\accept\B\B-B2-20261214-104717-102-dcae94f0.log；同名目录含完整结果与 summary.json。15/15 returned=total，重复行/重复组均为 0；实际命中数范围 9,904–1,087,876，按冻结manifest执行 |
| B3 子树双向对账 | 独立递归真值集合与索引集合双向差集均为空 | 5 子树：D:\Wu\OmniSweep、D:\Wu\skills-backup、E:\考研 下一个界定子树、C:\Windows\System32 下一个界定子树、D:\Melody 下一个界定子树 | NOT RUN | D:\Wu\accept\B |
| B4 gate | 固定 golden 语义、查询集、样本范围并通过 | 全 gate 查询集 | NOT RUN | D:\Wu\accept\B |
| B4 entry-consistency | resident 与 offline total 全等，delta 必须为 0 | 多查询集 | NOT RUN | D:\Wu\accept\B |
| B4 stability | S1-S5 均真实执行并通过，S3 必须真实扫描期写入 | 每场景脚本用例 | NOT RUN | D:\Wu\accept\B |

## C 新鲜度

| 场景 | 固定判据 | 样本 | 状态 | 证据 |
|---|---|---:|---|---|
| 新建、改内容、改名、删除 | 每类 20 次；可搜索 P50≤2s、P95≤10s、max≤30s | 80 次 | NOT RUN | D:\Wu\accept\C |
| 删除/改名残留 | 删除后旧名 0 命中；改名后旧名 0、新名 1 | 逐次记录 | NOT RUN | D:\Wu\accept\C |
| 扫描期写入 | 扫描期创建事件不丢，扫描完成后可搜索 | S3 文件 | NOT RUN | D:\Wu\accept\C |

## D 性能与用户无感

| 项目 | 固定判据 | 测法 | 状态 | 证据 |
|---|---|---|---|---|
| 热查询 | P95≤50ms | 固定完整查询集多轮 | NOT RUN | D:\Wu\accept\D |
| 冷查询 | P95≤500ms | 每轮冷缓存条件可验证，否则标未测 | NOT RUN | D:\Wu\accept\D |
| 文件夹查询 | P95≤100ms；论文更严格则按论文 | 固定文件夹查询多轮 | NOT RUN | D:\Wu\accept\D |
| 静息 CPU | 10 分钟均值≤1% | 记录采样频率与进程 | NOT RUN | D:\Wu\accept\D |
| 调度与 IO | 线程/IO 优先级有系统级证据；索引 IO 不打满整机、不抢前台帧 | 记录优先级、磁盘字节/队列、可复现前台负载 | NOT RUN | D:\Wu\accept\D |
| RSS | 2.2M 与 3.3M 条目分别记录 RSS 且符合论文上限 | 稳定状态 | NOT RUN | D:\Wu\accept\D |
| 启动可查 | ≤3s | ready 且一次查询可用 | NOT RUN | D:\Wu\accept\D |
| 追赶窗口 | 2.2M→3.3M≤60s，refreshing/walk/later 与实际一致 | 长驻采样完整过程 | NOT RUN | D:\Wu\accept\D |
| 保存代价 | 记录保存耗时及保存期查询 P95；本交接未给数值阈值，不得临时编造阈值 | 退出与周期保存、并发查询 | NOT RUN | D:\Wu\accept\D |

## E 文档一致

| 项目 | 固定判据 | 状态 | 证据 |
|---|---|---|---|
| 主张与证据 | 每条实测可从不可覆盖日志取回原文；缺证降为“待归因线索” | NOT RUN | D:\Wu\accept\E |
| 负结果 | 保留失败、反例与证伪 | NOT RUN | D:\Wu\accept\E |
| 外部问题 | WinShun 24 条及 Everything 10 条逐条填写已解决/未解决/不适用，无空白 | NOT RUN | D:\Wu\accept\E |

## 执行规则

- 日志命名 <关>-<项>-<时间>.log，存 A-E 对应目录，禁止覆盖。
- 原始日志包含命令、开始结束时间、退出码与原始输出；产品自身日志不能作为关键结论唯一证据。
- 失败、环境不满足或脚本未覆盖均记 NOT RUN 或 FAIL。不得缩小范围、改基线或改样本追认通过。
- frozen hash、scope、卷集合、扩展名范围和判据在执行后不得修改。
