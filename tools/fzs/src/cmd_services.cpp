// cmd_services.cpp —— services：系统服务
//
// 枚举走 OpenSCManager + EnumServicesStatusExW(SC_ENUM_PROCESS_INFO)：
// 这个信息级别一次就给状态、pid 和显示名，不用对每个服务再查一遍状态。
// QueryServiceConfigW 只在真正要输出的条目上调用（默认 100 条），否则空转几百次太亏。
//
// 缓冲区不足要按 ERROR_MORE_DATA 一路翻倍重试，不能调一次就当拿全了。
// 另外枚举缓冲区会重分配，条目里的字符串指针会失效，所以边枚举边把名字拷成 std::wstring。

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "commands.h"
#include "util.h"

namespace {

struct ServiceEntry {
    std::wstring name;
    std::wstring display;
    DWORD state = SERVICE_STOPPED;
    DWORD pid = 0;
};

std::wstring StateName(DWORD state) {
    switch (state) {
        case SERVICE_STOPPED: return L"stopped";
        case SERVICE_START_PENDING: return L"start_pending";
        case SERVICE_STOP_PENDING: return L"stop_pending";
        case SERVICE_RUNNING: return L"running";
        case SERVICE_CONTINUE_PENDING: return L"continue_pending";
        case SERVICE_PAUSE_PENDING: return L"pause_pending";
        case SERVICE_PAUSED: return L"paused";
        default: return L"unknown";
    }
}

std::wstring StartTypeName(DWORD type) {
    switch (type) {
        case SERVICE_AUTO_START: return L"auto";
        case SERVICE_DEMAND_START: return L"demand";
        case SERVICE_DISABLED: return L"disabled";
        case SERVICE_BOOT_START: return L"boot";
        case SERVICE_SYSTEM_START: return L"system";
        default: return L"unknown";
    }
}

bool StateMatches(const std::wstring& want, DWORD state) {
    if (want == L"all") return true;
    if (want == L"running") return state == SERVICE_RUNNING;
    if (want == L"stopped") return state == SERVICE_STOPPED;
    return true;
}

// QueryServiceConfigW 同样会因缓冲区不足失败；调用方持有 storage，保证指针有效
bool QueryConfig(SC_HANDLE service, QUERY_SERVICE_CONFIGW* out, std::vector<BYTE>* storage) {
    DWORD needed = 0;
    ::QueryServiceConfigW(service, nullptr, 0, &needed);
    if (needed == 0) return false;
    storage->assign(static_cast<size_t>(needed), 0);
    DWORD written = 0;
    if (!::QueryServiceConfigW(
            service, reinterpret_cast<QUERY_SERVICE_CONFIGW*>(storage->data()), needed,
            &written)) {
        return false;
    }
    *out = *reinterpret_cast<QUERY_SERVICE_CONFIGW*>(storage->data());
    return true;
}

}  // namespace

CmdResult CmdServices(Ctx& ctx) {
    const std::wstring& want_state = ctx.opt.state;
    if (want_state != L"running" && want_state != L"stopped" && want_state != L"all") {
        return Fail("bad_arg", "state 只能是 running、stopped、all");
    }

    SC_HANDLE scm = ::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE);
    if (!scm) {
        if (::GetLastError() == ERROR_ACCESS_DENIED) return NeedAdmin();
        return Fail("runtime_error", "OpenSCManager 失败");
    }

    std::vector<BYTE> buffer(64 * 1024);
    DWORD bytes_needed = 0;
    DWORD returned = 0;
    DWORD resume = 0;
    std::vector<ServiceEntry> all;

    while (true) {
        BOOL ok = ::EnumServicesStatusExW(
            scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, buffer.data(),
            static_cast<DWORD>(buffer.size()), &bytes_needed, &returned, &resume, nullptr);
        if (ok) {
            if (returned > 0) {
                auto* items = reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buffer.data());
                for (DWORD i = 0; i < returned; ++i) {
                    ServiceEntry entry;
                    entry.name = items[i].lpServiceName ? items[i].lpServiceName : L"";
                    entry.display = items[i].lpDisplayName ? items[i].lpDisplayName : L"";
                    entry.state = items[i].ServiceStatusProcess.dwCurrentState;
                    entry.pid = items[i].ServiceStatusProcess.dwProcessId;
                    all.push_back(std::move(entry));
                }
            }
            if (resume == 0) break;  // 枚举结束
            continue;
        }
        DWORD err = ::GetLastError();
        if (err == ERROR_MORE_DATA) {
            buffer.resize(static_cast<size_t>(bytes_needed) * 2 + 4096);
            continue;
        }
        ::CloseServiceHandle(scm);
        return Fail("runtime_error", "EnumServicesStatusExW 失败，错误码 " +
                                          std::to_string(static_cast<int>(err)));
    }

    // 状态过滤 + 按名字排序，输出稳定
    std::vector<ServiceEntry*> filtered;
    for (auto& entry : all) {
        if (StateMatches(want_state, entry.state)) filtered.push_back(&entry);
    }
    std::stable_sort(filtered.begin(), filtered.end(),
                     [](const ServiceEntry* a, const ServiceEntry* b) {
                         return _wcsicmp(a->name.c_str(), b->name.c_str()) < 0;
                     });

    long long total = static_cast<long long>(filtered.size());
    size_t limit = static_cast<size_t>(ctx.opt.limit);

    std::vector<JsonValue> items;
    for (size_t k = 0; k < filtered.size() && k < limit; ++k) {
        const ServiceEntry& entry = *filtered[k];
        JsonValue item = JsonValue::Object();
        item.set("name", JStrOrNull(entry.name));
        item.set("display", JStrOrNull(entry.display));
        item.set("state", JStr(StateName(entry.state)));

        std::wstring start_type;
        std::wstring path;
        std::wstring account;

        SC_HANDLE service =
            ::OpenServiceW(scm, entry.name.c_str(), SERVICE_QUERY_CONFIG);
        if (service) {
            std::vector<BYTE> storage;
            QUERY_SERVICE_CONFIGW config{};
            if (QueryConfig(service, &config, &storage)) {
                start_type = StartTypeName(config.dwStartType);
                if (config.lpBinaryPathName) path = config.lpBinaryPathName;
                if (config.lpServiceStartName) account = config.lpServiceStartName;
            }
            ::CloseServiceHandle(service);
        }

        item.set("start_type", JStrOrNull(start_type));
        item.set("pid",
                 entry.pid != 0 ? JsonValue::Int(static_cast<long long>(entry.pid))
                                : JsonValue::Null());
        item.set("path", JStrOrNull(path));
        item.set("account", JStrOrNull(account));
        items.push_back(std::move(item));
    }

    ::CloseServiceHandle(scm);

    CmdResult r;
    r.body = MakeList(ctx, std::move(items), total);
    return r;
}
