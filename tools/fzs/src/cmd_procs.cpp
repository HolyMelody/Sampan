// cmd_procs.cpp —— procs：进程列表
//
// 数据源：CreateToolhelp32Snapshot 拿 pid/ppid/线程数，
// OpenProcess + QueryFullProcessImageNameW 拿路径，
// GetProcessTimes / GetProcessMemoryInfo / GetProcessHandleCount 拿时间、内存、句柄。
//
// CPU 占用必须两次采样：先记一遍各进程的累计内核+用户时间，Sleep 到 200 ms 再记一遍，
// 分母用 GetSystemTimes 的整机增量（这才是“整机占比 0~100”，不是任务管理器那种
// 按单核算的口径）。直接拿累计值当百分比是错的。
//
// 权限分层：PROCESS_QUERY_INFORMATION 拿不到（别的用户/受保护进程）时退到
// PROCESS_QUERY_LIMITED_INFORMATION，此时内存、句柄、令牌用户给 null，不编数字。

#include <windows.h>

#include <psapi.h>
#include <sddl.h>
#include <tlhelp32.h>

#include <algorithm>
#include <string>
#include <vector>

#include "commands.h"
#include "util.h"

namespace {

struct ProcRow {
    DWORD pid = 0;
    DWORD ppid = 0;
    DWORD threads = 0;
    std::wstring name;
    double cpu = 0.0;
    long long mem = -1;
    long long handles = -1;
    long long started = -1;
    long long session = -1;
    std::wstring path;
    std::wstring user;
};

long long CpuTicks(const FILETIME& kernel, const FILETIME& user) {
    ULARGE_INTEGER k{};
    ULARGE_INTEGER u{};
    k.LowPart = kernel.dwLowDateTime;
    k.HighPart = kernel.dwHighDateTime;
    u.LowPart = user.dwLowDateTime;
    u.HighPart = user.dwHighDateTime;
    return static_cast<long long>(k.QuadPart + u.QuadPart);
}

long long FileTimeTicks(const FILETIME& ft) {
    ULARGE_INTEGER v{};
    v.LowPart = ft.dwLowDateTime;
    v.HighPart = ft.dwHighDateTime;
    return static_cast<long long>(v.QuadPart);
}

std::wstring ProcessUser(HANDLE process, std::vector<std::pair<std::wstring, std::wstring>>* cache) {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(process, TOKEN_QUERY, &token)) return L"";
    DWORD size = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::wstring out;
    if (size > 0) {
        std::vector<BYTE> buf(static_cast<size_t>(size));
        if (::GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
            auto* user = reinterpret_cast<TOKEN_USER*>(buf.data());
            // SID 字符串当缓存键：三百个进程其实只有两三种账户，
            // 每次都 LookupAccountSid 会白花几百毫秒（域查询尤其慢）
            LPWSTR sid_ptr = nullptr;
            if (::ConvertSidToStringSidW(user->User.Sid, &sid_ptr) && sid_ptr) {
                std::wstring key = sid_ptr;
                ::LocalFree(sid_ptr);
                for (const auto& kv : *cache) {
                    if (kv.first == key) {
                        out = kv.second;
                        ::CloseHandle(token);
                        return out;
                    }
                }
                WCHAR name[256] = {};
                WCHAR domain[256] = {};
                DWORD name_len = 256;
                DWORD domain_len = 256;
                SID_NAME_USE use;
                if (::LookupAccountSidW(nullptr, user->User.Sid, name, &name_len, domain,
                                        &domain_len, &use)) {
                    out = domain_len > 0 ? std::wstring(domain) + L"\\" + name
                                         : std::wstring(name);
                    cache->emplace_back(key, out);
                }
            }
        }
    }
    ::CloseHandle(token);
    return out;
}

HANDLE OpenForQuery(DWORD pid, char* limited) {
    *limited = 0;
    HANDLE h = ::OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (h) return h;
    h = ::OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (h) return h;
    // 受保护进程只给“有限查询”：路径和时间还能拿，内存/句柄/令牌拿不到
    h = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    *limited = 1;
    return h;
}

}  // namespace

CmdResult CmdProcs(Ctx& ctx) {
    const std::wstring& sort_by = ctx.opt.sort;
    if (sort_by != L"cpu" && sort_by != L"mem" && sort_by != L"name") {
        return Fail("bad_arg", "sort 只能是 cpu、mem、name");
    }

    // 1. 进程清单
    std::vector<ProcRow> rows;
    HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return Fail("runtime_error", "CreateToolhelp32Snapshot 失败");
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (::Process32FirstW(snapshot, &entry)) {
        do {
            ProcRow row;
            row.pid = entry.th32ProcessID;
            row.ppid = entry.th32ParentProcessID;
            row.threads = entry.cntThreads;
            row.name = entry.szExeFile;
            rows.push_back(std::move(row));
        } while (::Process32NextW(snapshot, &entry));
    }
    ::CloseHandle(snapshot);
    if (rows.empty()) return Fail("runtime_error", "进程快照为空");

    // 2. 采样窗口开头：记整机时间与各进程累计 CPU 时间，
    //    顺手把路径、内存、句柄、账户、会话这些“静态”字段也在窗口内填掉。
    //    它们跟 CPU 百分比无关，放在窗口里做等于让它们的耗时被 200 ms 窗口吸收，
    //    否则窗口结束后还要再花七八十毫秒，整条命令就稳超 250 ms 预算。
    std::vector<HANDLE> handles(rows.size(), nullptr);
    std::vector<char> limited(rows.size(), 0);  // 用 char 而不是 vector<bool>，取地址才合法
    std::vector<long long> ticks1(rows.size(), -1);

    FILETIME idle1{}, kernel1{}, user1{};
    ::GetSystemTimes(&idle1, &kernel1, &user1);
    ULONGLONG sample_start = ::GetTickCount64();

    std::vector<std::pair<std::wstring, std::wstring>> user_cache;
    for (size_t i = 0; i < rows.size(); ++i) {
        handles[i] = OpenForQuery(rows[i].pid, &limited[i]);
        if (!handles[i]) continue;
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!::GetProcessTimes(handles[i], &created, &exited, &kernel, &user)) continue;
        ticks1[i] = CpuTicks(kernel, user);
        bool valid = false;
        long long started = ::FileTimeToUnix(created, &valid);
        if (valid && started > 0) rows[i].started = started;

        WCHAR path[1024] = {};
        DWORD path_len = 1024;
        if (::QueryFullProcessImageNameW(handles[i], 0, path, &path_len)) {
            rows[i].path.assign(path, path_len);
        }

        if (!limited[i]) {
            PROCESS_MEMORY_COUNTERS_EX counters{};
            if (::GetProcessMemoryInfo(handles[i],
                                       reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                       sizeof(counters))) {
                rows[i].mem = static_cast<long long>(counters.WorkingSetSize);
            }
            DWORD handle_count = 0;
            if (::GetProcessHandleCount(handles[i], &handle_count)) {
                rows[i].handles = static_cast<long long>(handle_count);
            }
        }
        rows[i].user = ProcessUser(handles[i], &user_cache);

        DWORD session = 0;
        if (::ProcessIdToSessionId(rows[i].pid, &session)) {
            rows[i].session = static_cast<long long>(session);
        }
    }

    // 3. 采样窗口固定 200 ms（从开头那次 GetSystemTimes 算起，上一步已经在窗口里跑）
    ULONGLONG elapsed = ::GetTickCount64() - sample_start;
    if (elapsed < 200) ::Sleep(static_cast<DWORD>(200 - elapsed));

    FILETIME idle2{}, kernel2{}, user2{};
    ::GetSystemTimes(&idle2, &kernel2, &user2);

    // 整机忙碌时间 = 内核 + 用户 - 空闲（空闲已经算在内核里）
    long long busy = (FileTimeTicks(kernel2) - FileTimeTicks(kernel1)) +
                     (FileTimeTicks(user2) - FileTimeTicks(user1)) -
                     (FileTimeTicks(idle2) - FileTimeTicks(idle1));

    // 4. 第二次采样：只取 CPU 累计时间，窗口后面越轻越好
    for (size_t i = 0; i < rows.size(); ++i) {
        HANDLE h = handles[i];
        if (!h) continue;
        FILETIME created{}, exited{}, kernel{}, user{};
        if (::GetProcessTimes(h, &created, &exited, &kernel, &user)) {
            long long ticks2 = CpuTicks(kernel, user);
            if (ticks1[i] >= 0 && ticks2 >= ticks1[i] && busy > 0) {
                double pct = static_cast<double>(ticks2 - ticks1[i]) * 100.0 /
                             static_cast<double>(busy);
                rows[i].cpu = pct > 100.0 ? 100.0 : pct;
            }
        }
    }
    for (auto h : handles) {
        if (h) ::CloseHandle(h);
    }

    // 5. 过滤 + 排序 + 截断
    std::vector<ProcRow*> filtered;
    for (auto& row : rows) {
        if (!ctx.opt.filter.empty() && !IContains(row.name, ctx.opt.filter)) continue;
        filtered.push_back(&row);
    }

    if (sort_by == L"cpu") {
        std::stable_sort(filtered.begin(), filtered.end(),
                         [](const ProcRow* a, const ProcRow* b) { return a->cpu > b->cpu; });
    } else if (sort_by == L"mem") {
        std::stable_sort(filtered.begin(), filtered.end(), [](const ProcRow* a, const ProcRow* b) {
            return a->mem > b->mem;
        });
    } else {
        std::stable_sort(filtered.begin(), filtered.end(), [](const ProcRow* a, const ProcRow* b) {
            std::wstring la = a->name;
            std::wstring lb = b->name;
            std::transform(la.begin(), la.end(), la.begin(),
                           [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
            std::transform(lb.begin(), lb.end(), lb.begin(),
                           [](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
            if (la != lb) return la < lb;
            return a->pid < b->pid;
        });
    }

    std::vector<JsonValue> items;
    items.reserve(filtered.size());
    for (const ProcRow* row : filtered) {
        JsonValue item = JsonValue::Object();
        item.set("pid", JsonValue::Int(static_cast<long long>(row->pid)));
        item.set("ppid", JsonValue::Int(static_cast<long long>(row->ppid)));
        item.set("name", JStr(row->name));
        item.set("path", JStrOrNull(row->path));
        item.set("mem_bytes", JIntOrNull(row->mem));
        item.set("cpu_pct", JsonValue::Real(row->cpu));
        item.set("threads", JsonValue::Int(static_cast<long long>(row->threads)));
        item.set("handles", JIntOrNull(row->handles));
        item.set("started", JIntOrNull(row->started));
        item.set("session", JIntOrNull(row->session));
        item.set("user", JStrOrNull(row->user));
        items.push_back(std::move(item));
    }

    CmdResult r;
    r.body = MakeList(ctx, std::move(items), static_cast<long long>(filtered.size()));
    return r;
}
