# 接手须知（AI 与人都适用）

这几条是踩过坑之后定下的，动手前先读完。

## 1. 身份与署名

- 仓库主人：`HolyMelody <2798425127@qq.com>`。所有提交用这个身份。
- `LingCore` 是**上游原作者**，不是本仓库作者。把改动署成 `LingCore` 是署名污染，
  哪怕邮箱是对的也不行。
- 提交命令：`git -c user.name=HolyMelody -c user.email=2798425127@qq.com commit`

## 2. "完整历史"指的是什么

指**本仓库自己的提交历史**，不含上游 `LingCore/WinShun` 那两千余条历史。
不要为了"补全历史"去下载上游全量对象（约 260 MB），那是白折腾，
弱网下还会把任务拖死。上游只在 `UPSTREAM.md` 里写明来源即可。

## 3. 仓库与推送

- 本仓库：`https://github.com/HolyMelody/WinShun`，远端名 `mine`
- `origin` 指向上游，只用于读，**永远不要往 origin 推**
- 默认分支 `main`，功能开发在 `feat/*` 分支
- 推送前先跑 `git ls-remote --heads mine` 确认目标仓库是 `HolyMelody` 名下那个
- 可见性：2026-12-10 实测仍是 **private**——匿名 `ls-remote` 要凭据、网页匿名访问
  404（同时间上游 `LingCore/WinShun` 返回 200，说明不是网络问题），个人主页的公开
  仓库列表里也没有它。用户认为它是公开的，两者不一致时以实测为准，并告诉他改法：
  GitHub → 仓库 Settings → Danger Zone → Change visibility。
- 推不上去先分辨是哪一层：SSH 22 端口在本机会被掐（`kex_exchange_identification:
  Connection closed`），走 `https://github.com/...` 且凭据管理器里有令牌时能推；
  `ssh.github.com:443` 能连但公钥被拒。别在端口上反复试。

## 4. 构建与部署

```
. scripts\devshell.ps1
cmake --build build\lite --target WinShunLite --config Release
```

首次配置必须带 `-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=D:\Qt\6.10.3\msvc2022_64`，
否则拿到缺 `Qt6Cored.dll` 的 Debug 版。`build/` 里的第三方依赖约 138 MB，别删。

部署：`schtasks /end /tn WinShunLite` → 覆盖 `D:\Wu\WinShunLite\WinShunLite.exe` → `/run`。
`/end` 之后进程不一定马上死，exe 仍被占用时 `Copy-Item` 会报 "being used by another
process"：按 PID 结束再覆盖，别反复重试同一个写入。部署目录只留**最新一个**
`WinShunLite.exe.bak-<日期>`，旧的删掉（曾经堆了四个、十几 MB）。
覆盖后核对哈希与构建产物一致，再报"已部署"。

## 5. 不要在用户屏幕上做实验

- 不许放置顶的辅助窗口当背景板（`WS_EX_NOACTIVATE` 会导致点击不改变前台，窗口收不掉）
- 不许从后台用 `--show` 往用户当前桌面丢窗口
- 测试用独立实例：`WINSHUNLITE_INSTANCE=dev`、`WINSHUNLITE_HOME=<临时目录>`
- 每次跑完核对没有残留进程和窗口

## 6. 回滚点

- `pre-theme-p4`：主题改造之前
- `pre-author-fix`：改署名之前
- `legacy-upstream-main`：带上游祖先的那条老线
