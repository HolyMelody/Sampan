// cmd_tasks.cpp —— tasks：计划任务全量列表
//
// 数据源只有 COM ITaskService。枚举（走遍所有文件夹）交给 taskwalk 的并行遍历器，
// 拿到「路径 + 名字 + 任务对象」就停手——每个任务的运行态字段都要几次跨进程调用，
// 187 个任务全量取会把命令拖到秒级。所以分两步：
//   1. 并行枚举全部任务（这一步决定 total）；
//   2. 排序后只对真正要输出的前 limit 条并行补运行态字段（默认 100 条）。
// 拿不到的字段一律 null，不写 0 假装“1970 年跑过”。
//
// 时间：COM 给的 DATE（1899-12-30 起的天数）换算成 Unix 秒。

#include <windows.h>

#include <taskschd.h>

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "commands.h"
#include "taskwalk.h"
#include "util.h"

namespace {

struct TaskRef {
    std::wstring name;
    std::wstring path;
    IRegisteredTask* task = nullptr;  // 枚举阶段 AddRef 过，输出完统一 Release
};

struct TaskFacts {
    std::wstring state;
    long long last_run = -1;
    long long next_run = -1;
    long long last_result = 0;
    std::wstring author;
};

// DATE → Unix 秒；<=0 视为“从未/无”
long long DateToUnix(double date) {
    if (date <= 0.0) return -1;
    const double kEpochOffset = 25569.0;  // 1899-12-30 到 1970-01-01 的天数
    double seconds = (date - kEpochOffset) * 86400.0;
    if (seconds < 0.0) return -1;
    return static_cast<long long>(seconds);
}

std::wstring StateName(int state) {
    switch (state) {
        case TASK_STATE_DISABLED: return L"disabled";
        case TASK_STATE_QUEUED: return L"queued";
        case TASK_STATE_READY: return L"ready";
        case TASK_STATE_RUNNING: return L"running";
        default: return L"unknown";
    }
}

// author 藏在 ITaskDefinition.IRegistrationInfo 里，加载整棵定义对象图每个任务要十几毫秒；
// 改成取一次 Xml 文本再抓 <Author> 标签，省掉大部分开销。
std::wstring ReadAuthor(IRegisteredTask* task) {
    BSTR xml_bstr = nullptr;
    if (FAILED(task->get_Xml(&xml_bstr)) || !xml_bstr) return std::wstring();
    std::wstring xml;
    xml.assign(xml_bstr, ::SysStringLen(xml_bstr));
    ::SysFreeString(xml_bstr);

    const std::wstring open = L"<Author>";
    const std::wstring close = L"</Author>";
    size_t begin = xml.find(open);
    if (begin == std::wstring::npos) return std::wstring();
    begin += open.size();
    size_t end = xml.find(close, begin);
    if (end == std::wstring::npos) return std::wstring();
    // 少数任务的作者字段是资源引用（$(@%systemroot%\system32\x.dll,-801)），原样保留
    return Trim(xml.substr(begin, end - begin));
}

TaskFacts ReadFacts(IRegisteredTask* task) {
    TaskFacts facts;
    TASK_STATE state = TASK_STATE_UNKNOWN;
    if (SUCCEEDED(task->get_State(&state))) facts.state = StateName(static_cast<int>(state));

    DATE when = 0.0;
    if (SUCCEEDED(task->get_LastRunTime(&when))) facts.last_run = DateToUnix(when);
    when = 0.0;
    if (SUCCEEDED(task->get_NextRunTime(&when))) facts.next_run = DateToUnix(when);

    LONG result = 0;
    if (SUCCEEDED(task->get_LastTaskResult(&result))) {
        facts.last_result = static_cast<long long>(result);
    }
    facts.author = ReadAuthor(task);
    return facts;
}

// 把 [begin,end) 区间分给若干线程补字段。每个任务的属性调用互不依赖，天然可并行。
void FillFacts(std::vector<TaskRef>* rows, std::vector<TaskFacts>* facts, Ctx* ctx) {
    const size_t count = rows->size();
    facts->assign(count, TaskFacts());

    // 单条也起线程没必要；两条以下直接串行，省掉建线程的几十微秒
    if (count <= 2) {
        for (size_t i = 0; i < count; ++i) (*facts)[i] = ReadFacts((*rows)[i].task);
        return;
    }

    unsigned hw = std::thread::hardware_concurrency();
    unsigned threads = hw == 0 ? 4u : (hw < 8u ? hw : 8u);
    if (threads > count) threads = static_cast<unsigned>(count);

    auto run = [rows, facts, count, ctx](unsigned index, unsigned step) {
        HRESULT hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        bool need_uninit = SUCCEEDED(hr);
        for (size_t i = index; i < count; i += step) {
            if (ctx->OutOfTime()) break;
            (*facts)[i] = ReadFacts((*rows)[i].task);
        }
        if (need_uninit) ::CoUninitialize();
    };

    std::vector<std::thread> pool;
    pool.reserve(threads - 1);
    for (unsigned i = 1; i < threads; ++i) pool.emplace_back(run, i, threads);
    run(0, threads);
    for (auto& t : pool) t.join();
}

}  // namespace

CmdResult CmdTasks(Ctx& ctx) {
    // 主线程自己保持 COM 在场的，遍历器结束后任务对象还要在主线程补字段
    HRESULT hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool need_uninit = SUCCEEDED(hr);

    std::vector<TaskRef> rows;
    std::mutex rows_mu;

    bool truncated = false;
    std::wstring error;
    bool walk_ok = WalkTasksParallel(
        [&rows, &rows_mu](const std::wstring& folder_path, const std::wstring& name,
                          IRegisteredTask* task) {
            TaskRef ref;
            ref.name = name;
            // 根目录的路径就是 "\"，拼出来是 "\任务名"
            ref.path = folder_path == L"\\" ? L"\\" + name : folder_path + L"\\" + name;
            ref.task = task;
            ref.task->AddRef();  // 枚举结束就释放任务对象，这里先留住
            std::lock_guard<std::mutex> lock(rows_mu);
            rows.push_back(std::move(ref));
        },
        ctx, &truncated, &error);

    if (!walk_ok) {
        for (auto& row : rows) {
            if (row.task) row.task->Release();
        }
        if (need_uninit) ::CoUninitialize();
        return Fail("runtime_error",
                    error.empty() ? std::string("计划任务枚举不可用") : ToUtf8(error));
    }

    std::stable_sort(rows.begin(), rows.end(), [](const TaskRef& a, const TaskRef& b) {
        return a.path < b.path;
    });

    const long long total = static_cast<long long>(rows.size());
    const size_t limit = static_cast<size_t>(ctx.opt.limit);
    const size_t returned = rows.size() < limit ? rows.size() : limit;

    std::vector<TaskRef> head(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(returned));
    std::vector<TaskFacts> facts;
    FillFacts(&head, &facts, &ctx);

    std::vector<JsonValue> items;
    items.reserve(returned);
    for (size_t i = 0; i < returned; ++i) {
        const TaskRef& ref = head[i];
        const TaskFacts& fact = facts[i];
        JsonValue item = JsonValue::Object();
        item.set("name", JStrOrNull(ref.name.empty() ? ref.path : ref.name));
        item.set("path", JStrOrNull(ref.path));
        item.set("state", JStr(fact.state));
        item.set("last_run", JIntOrNull(fact.last_run));
        item.set("next_run", JIntOrNull(fact.next_run));
        item.set("last_result", JsonValue::Int(fact.last_result));
        item.set("author", JStrOrNull(fact.author));
        items.push_back(std::move(item));
    }

    for (auto& row : rows) {
        if (row.task) row.task->Release();
    }
    if (need_uninit) ::CoUninitialize();

    CmdResult r;
    r.body = MakeList(ctx, std::move(items), total);
    if (truncated) r.body.set("truncated", JsonValue::Bool(true));
    return r;
}
