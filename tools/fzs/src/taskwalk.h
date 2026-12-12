// taskwalk.h —— 计划任务的并行遍历（tasks 与 startup 共用）
//
// 为什么需要它：Task Scheduler 的每个文件夹至少要两次跨进程调用
// （GetTasks 取任务、GetFolders 取子文件夹），本机实测每次 15–20 ms，
// 40 个文件夹单线程走完就 1.5 s 以上，稳稳超掉 400 ms 的预算。
// 这里改成“文件夹当任务队列、多个线程各自认领”：
// 根文件夹由调用方塞进队列，谁空闲谁取，子文件夹处理完再入队，
// 因此每个文件夹仍然只被处理一次，只是不再排队等。
//
// 注意：回调会在工作线程上执行，回调里用到的东西必须是线程安全的；
// 回调返回后框架负责 Release 任务对象，回调不要再持有它。
// 输出顺序不保证（所以调用方要自己排序）。

#pragma once

#include <windows.h>

#include <taskschd.h>

#include <functional>
#include <string>

#include "commands.h"

// 单个任务的访问回调：文件夹路径、任务名、任务对象
using TaskVisitor = std::function<void(const std::wstring& folder_path,
                                       const std::wstring& name,
                                       IRegisteredTask* task)>;

// 并行遍历全部计划任务文件夹。
// 返回 false 表示计划任务 COM 不可用（原因写在 *error，可为 nullptr）；
// 超时报废时把 *truncated 置 true，已经拿到的部分仍然通过回调交付。
bool WalkTasksParallel(const TaskVisitor& visit, Ctx& ctx, bool* truncated,
                       std::wstring* error);
