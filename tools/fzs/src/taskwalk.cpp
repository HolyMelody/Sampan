// taskwalk.cpp —— 计划任务的并行遍历
//
// 实现要点：
//   1. 队列里放的是 ITaskFolder 指针（AddRef 过），不是路径。
//      重新按路径取文件夹要再走一次 GetFolder，等于多花一次跨进程调用。
//   2. 线程数取 8 与逻辑核数的较小值：再多也只是排队在服务端的同一个接口上。
//   3. 工作线程只用到文件夹对象，不需要各自 Connect 一个 ITaskService。
//   4. 退出条件：队列空且没有线程在干活。用条件变量等待，不轮询。

#include "taskwalk.h"

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace {

struct FolderNode {
    std::wstring path;
    ITaskFolder* folder = nullptr;
};

struct Shared {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<FolderNode> queue;
    int active = 0;
    bool truncated = false;
    bool failed = false;
    std::wstring error;
};

std::wstring BstrToWString(BSTR text) {
    std::wstring out;
    if (text) {
        out.assign(text, ::SysStringLen(text));
        ::SysFreeString(text);
    }
    return out;
}

VARIANT IndexVariant(long index) {
    VARIANT v;
    ::VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = index;
    return v;
}

void PushChildren(Shared* shared, ITaskFolder* folder) {
    ITaskFolderCollection* children = nullptr;
    if (FAILED(folder->GetFolders(0, &children)) || !children) return;

    LONG count = 0;
    children->get_Count(&count);
    std::deque<FolderNode> fresh;
    for (LONG i = 1; i <= count; ++i) {
        ITaskFolder* sub = nullptr;
        if (FAILED(children->get_Item(IndexVariant(i), &sub)) || !sub) continue;
        BSTR path_bstr = nullptr;
        FolderNode node;
        if (SUCCEEDED(sub->get_Path(&path_bstr))) node.path = BstrToWString(path_bstr);
        node.folder = sub;  // 引用转交给队列，由消费者释放
        fresh.push_back(std::move(node));
    }
    children->Release();

    if (fresh.empty()) return;
    {
        std::lock_guard<std::mutex> lock(shared->mu);
        while (!fresh.empty()) {
            shared->queue.push_back(std::move(fresh.front()));
            fresh.pop_front();
        }
    }
    shared->cv.notify_all();
}

void ProcessFolder(Shared* shared, FolderNode* node, const TaskVisitor& visit, Ctx* ctx) {
    IRegisteredTaskCollection* tasks = nullptr;
    if (SUCCEEDED(node->folder->GetTasks(1, &tasks)) && tasks) {  // 1 = 含隐藏任务
        LONG count = 0;
        tasks->get_Count(&count);
        for (LONG i = 1; i <= count; ++i) {
            if (ctx->OutOfTime()) {
                std::lock_guard<std::mutex> lock(shared->mu);
                shared->truncated = true;
                break;
            }
            IRegisteredTask* task = nullptr;
            if (FAILED(tasks->get_Item(IndexVariant(i), &task)) || !task) continue;
            std::wstring name;
            BSTR name_bstr = nullptr;
            if (SUCCEEDED(task->get_Name(&name_bstr))) name = BstrToWString(name_bstr);
            visit(node->path, name, task);
            task->Release();
        }
        tasks->Release();
    }

    PushChildren(shared, node->folder);
}

void Worker(Shared* shared, const TaskVisitor* visit, Ctx* ctx) {
    HRESULT hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool need_uninit = SUCCEEDED(hr);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        std::lock_guard<std::mutex> lock(shared->mu);
        shared->failed = true;
        if (shared->error.empty()) shared->error = L"工作线程初始化 COM 失败";
        shared->truncated = true;
        return;
    }

    for (;;) {
        FolderNode node;
        {
            std::unique_lock<std::mutex> lock(shared->mu);
            if (shared->queue.empty()) {
                if (shared->active == 0) break;
                shared->cv.wait(lock);
                continue;
            }
            node = std::move(shared->queue.front());
            shared->queue.pop_front();
            ++shared->active;
        }

        if (node.folder) {
            ProcessFolder(shared, &node, *visit, ctx);
            node.folder->Release();
        }

        {
            std::lock_guard<std::mutex> lock(shared->mu);
            --shared->active;
        }
        shared->cv.notify_all();
    }

    if (need_uninit) ::CoUninitialize();
}

}  // namespace

bool WalkTasksParallel(const TaskVisitor& visit, Ctx& ctx, bool* truncated,
                       std::wstring* error) {
    HRESULT hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool need_uninit = SUCCEEDED(hr);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        if (error) *error = L"CoInitializeEx 失败";
        return false;
    }

    ITaskService* service = nullptr;
    hr = ::CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                            __uuidof(ITaskService), reinterpret_cast<void**>(&service));
    if (FAILED(hr) || !service) {
        if (need_uninit) ::CoUninitialize();
        if (error) *error = L"创建计划任务 COM 对象失败";
        return false;
    }

    VARIANT empty;
    ::VariantInit(&empty);
    hr = service->Connect(empty, empty, empty, empty);
    if (FAILED(hr)) {
        service->Release();
        if (need_uninit) ::CoUninitialize();
        if (error) *error = L"连接计划任务服务失败";
        return false;
    }

    Shared shared;
    BSTR root = ::SysAllocString(L"\\");
    ITaskFolder* root_folder = nullptr;
    bool ok = false;
    if (SUCCEEDED(service->GetFolder(root, &root_folder)) && root_folder) {
        FolderNode node;
        node.path = L"\\";
        node.folder = root_folder;
        shared.queue.push_back(std::move(node));
        ok = true;
    }
    ::SysFreeString(root);

    if (ok) {
        // 8 个线程相互重叠的跨进程调用足以把 40 个文件夹的枚举摊平
        unsigned hw = std::thread::hardware_concurrency();
        unsigned threads = hw == 0 ? 4u : (hw < 8u ? hw : 8u);
        if (threads < 2u) threads = 2;

        std::vector<std::thread> pool;
        pool.reserve(threads);
        for (unsigned i = 0; i < threads; ++i) {
            pool.emplace_back(Worker, &shared, &visit, &ctx);
        }
        for (auto& t : pool) t.join();
    } else if (error) {
        *error = L"打开计划任务根目录失败";
    }

    service->Release();
    if (need_uninit) ::CoUninitialize();

    if (truncated) *truncated = shared.truncated;
    if (shared.failed && error) *error = shared.error;
    return ok && !shared.failed;
}
