// cmd_startup.cpp —— startup：开机自启项
//
// 重点是回答“为什么开机会自己冒东西”，所以把四类来源合并到一张表里，每条带 source：
//   hkcu-run / hklm-run / hkcu-runonce / hklm-runonce     注册表 Run/RunOnce
//   startup-folder / common-startup-folder                 启动文件夹里的 .lnk 等
//   task-logon / task-boot                                 计划任务里 AtLogon/AtStartup 触发器
//
// 注册表除了 64 位视图，也读 32 位视图（HKLM\SOFTWARE\WOW6432Node\...\Run），
// 后者同样归到 hklm-run —— 32 位程序的自启项正是“查不出来源”的常见盲区。
//
// enabled 取 Explorer 的 StartupApproved 记录（首字节最低位为 1 表示被用户禁用）；
// 没有记录就是启用状态。RunOnce 条目跑完会自行消失，这里只能看到“还没跑过”的。
//
// 计划任务判断触发器不加载 ITaskDefinition（那会把整棵对象图建起来，187 个任务要几秒），
// 只取一次 XmlText 做标签匹配；命令行从 <Command>/<Arguments> 里取，效果一样但快得多。

#include <windows.h>

#include <comdef.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <taskschd.h>

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

#include "commands.h"
#include "taskwalk.h"
#include "util.h"

namespace {

const wchar_t* const kApprovedRunUser =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
const wchar_t* const kApprovedRunMachine =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
const wchar_t* const kApprovedRunMachine32 =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run32";
const wchar_t* const kApprovedFolder =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder";

// 首字节最低位为 1 表示禁用（02/06 是启用，03/07 是禁用）
bool ApprovedDisabled(HKEY root, const wchar_t* key, const std::wstring& name) {
    std::vector<BYTE> data;
    if (!::RegReadBinary(root, key, name.c_str(), &data)) return false;
    if (data.empty()) return false;
    return (data[0] & 0x01) != 0;
}

bool HasStartupExtension(const std::wstring& name) {
    static const wchar_t* const kExts[] = {L".lnk", L".exe", L".bat", L".cmd",
                                           L".url", L".vbs", L".js"};
    for (const wchar_t* ext : kExts) {
        size_t n = std::wcslen(ext);
        if (name.size() < n) continue;
        if (IEqual(name.substr(name.size() - n), ext)) return true;
    }
    return false;
}

void AppendRunEntries(HKEY root, const wchar_t* subkey, DWORD extra, const char* source,
                      bool machine, std::vector<JsonValue>* items) {
    HKEY key = nullptr;
    if (::RegOpenKeyExW(root, subkey, 0, KEY_READ | extra, &key) != ERROR_SUCCESS) return;

    for (DWORD index = 0;; ++index) {
        WCHAR name[1024];
        BYTE raw[4096];
        DWORD name_len = static_cast<DWORD>(sizeof(name) / sizeof(WCHAR));
        DWORD raw_len = static_cast<DWORD>(sizeof(raw));
        DWORD type = 0;
        LONG rc = ::RegEnumValueW(key, index, name, &name_len, nullptr, &type, raw, &raw_len);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) continue;

        std::wstring value_name(name, name_len);
        std::wstring command;
        if (type == REG_SZ || type == REG_EXPAND_SZ) {
            size_t chars = static_cast<size_t>(raw_len) / sizeof(WCHAR);
            command.assign(reinterpret_cast<WCHAR*>(raw), chars);
            while (!command.empty() && command.back() == L'\0') command.pop_back();
        }
        command = Trim(command);
        if (value_name.empty() || command.empty()) continue;

        bool disabled =
            machine ? (ApprovedDisabled(HKEY_LOCAL_MACHINE, kApprovedRunMachine, value_name) ||
                       ApprovedDisabled(HKEY_LOCAL_MACHINE, kApprovedRunMachine32, value_name))
                    : ApprovedDisabled(HKEY_CURRENT_USER, kApprovedRunUser, value_name);

        JsonValue item = JsonValue::Object();
        item.set("source", JsonValue::Str(source));
        item.set("name", JStr(value_name));
        item.set("command", JStr(command));
        item.set("enabled", JsonValue::Bool(!disabled));
        item.set("publisher", JStrOrNull(FileCompanyName(CommandExePath(command))));
        items->push_back(std::move(item));
    }
    ::RegCloseKey(key);
}

// .lnk 解析：拿目标路径与参数。拿不到（UWP 应用的 ms-* 链接等）就保留 .lnk 自身路径
bool ResolveShortcut(const std::wstring& lnk, std::wstring* target, std::wstring* args) {
    IShellLinkW* link = nullptr;
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(IShellLinkW),
                                  reinterpret_cast<void**>(&link))) ||
        !link) {
        return false;
    }
    bool ok = false;
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(__uuidof(IPersistFile),
                                       reinterpret_cast<void**>(&file))) &&
        file) {
        if (SUCCEEDED(file->Load(lnk.c_str(), STGM_READ))) {
            WCHAR path[MAX_PATH] = {};
            WIN32_FIND_DATAW find{};
            if (SUCCEEDED(link->GetPath(path, MAX_PATH, &find, SLGP_RAWPATH)) && path[0]) {
                *target = path;
                ok = true;
            }
            WCHAR arguments[MAX_PATH] = {};
            if (SUCCEEDED(link->GetArguments(arguments, MAX_PATH))) *args = arguments;
        }
        file->Release();
    }
    link->Release();
    return ok;
}

void AppendStartupFolder(const std::wstring& folder, const char* source, bool machine,
                         std::vector<JsonValue>* items) {
    if (folder.empty()) return;
    std::wstring pattern = folder + L"\\*";
    WIN32_FIND_DATAW find{};
    HANDLE h = ::FindFirstFileW(pattern.c_str(), &find);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = find.cFileName;
        if (!HasStartupExtension(name)) continue;

        std::wstring full = folder + L"\\" + name;
        std::wstring command = full;
        std::wstring target;
        std::wstring args;
        if (IEqual(name.substr(name.size() - 4), L".lnk") &&
            ResolveShortcut(full, &target, &args)) {
            std::wstring suffix = args.empty() ? std::wstring() : std::wstring(L" ") + args;
            command = QuotePath(target) + suffix;
        }

        HKEY approved_root = machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
        bool disabled = ApprovedDisabled(approved_root, kApprovedFolder, name);

        JsonValue item = JsonValue::Object();
        item.set("source", JsonValue::Str(source));
        item.set("name", JStr(name));
        item.set("command", JStr(command));
        item.set("enabled", JsonValue::Bool(!disabled));
        item.set("publisher", JStrOrNull(target.empty() ? std::wstring()
                                                       : FileCompanyName(target)));
        items->push_back(std::move(item));
    } while (::FindNextFileW(h, &find));
    ::FindClose(h);
}

std::wstring BstrText(BSTR text) {
    std::wstring out;
    if (text) {
        out.assign(text, ::SysStringLen(text));
        ::SysFreeString(text);
    }
    return out;
}

void ReplaceAll(std::wstring* text, const wchar_t* from, const wchar_t* to) {
    const size_t from_len = std::wcslen(from);
    size_t pos = 0;
    while ((pos = text->find(from, pos)) != std::wstring::npos) {
        text->replace(pos, from_len, to);
        pos += std::wcslen(to);
    }
}

// 计划任务定义是 XML，取单个标签的文本比建对象图便宜得多
std::wstring TagText(const std::wstring& xml, const wchar_t* tag) {
    std::wstring open = std::wstring(L"<") + tag + L">";
    std::wstring close = std::wstring(L"</") + tag + L">";
    size_t begin = xml.find(open);
    if (begin == std::wstring::npos) return L"";
    begin += open.size();
    size_t end = xml.find(close, begin);
    if (end == std::wstring::npos) return L"";
    std::wstring value = xml.substr(begin, end - begin);
    ReplaceAll(&value, L"&quot;", L"\"");
    ReplaceAll(&value, L"&apos;", L"'");
    ReplaceAll(&value, L"&lt;", L"<");
    ReplaceAll(&value, L"&gt;", L">");
    ReplaceAll(&value, L"&amp;", L"&");
    return Trim(value);
}

// 计划任务里凡是 AtLogon / AtStartup 触发的，都算自启项。
// 在 187 个任务上逐个加载 ITaskDefinition 要好几秒，所以取一次 XML 文本做标签匹配；
// 动作是 ComHandler 的任务（典型如 .NET NGEN）没有命令行，command 给 null。
bool TaskStartsAtBootOrLogon(const std::wstring& folder_path, const std::wstring& name,
                             IRegisteredTask* task, JsonValue* out) {
    BSTR xml_bstr = nullptr;
    if (FAILED(task->get_Xml(&xml_bstr)) || !xml_bstr) return false;
    std::wstring xml = BstrText(xml_bstr);

    bool boot = xml.find(L"<BootTrigger") != std::wstring::npos;
    bool logon = xml.find(L"<LogonTrigger") != std::wstring::npos;
    if (!boot && !logon) return false;

    std::wstring exe = TagText(xml, L"Command");
    std::wstring args = TagText(xml, L"Arguments");
    // 启用状态就在 XML 的 <Settings><Enabled> 里，不必再单独调一次 get_Enabled
    std::wstring enabled_text = TagText(xml, L"Enabled");
    bool enabled = !IEqual(enabled_text, L"false");

    std::wstring suffix = args.empty() ? std::wstring() : std::wstring(L" ") + args;
    std::wstring command = exe.empty() ? std::wstring() : QuotePath(exe) + suffix;

    JsonValue item = JsonValue::Object();
    item.set("source", JsonValue::Str(boot ? "task-boot" : "task-logon"));
    item.set("name", JStr(name.empty() ? folder_path : name));
    item.set("command", JStrOrNull(command));
    item.set("enabled", JsonValue::Bool(enabled));
    item.set("publisher", JStrOrNull(exe.empty() ? std::wstring() : FileCompanyName(exe)));
    *out = std::move(item);
    return true;
}

// 计划任务部分失败不影响整条命令：注册表与启动文件夹已经拿到的东西照常返回
std::wstring AppendStartupTasks(std::vector<JsonValue>* items, Ctx& ctx, bool* truncated,
                                bool* failed) {
    std::mutex items_mu;
    std::wstring error;
    bool walk_ok = WalkTasksParallel(
        [items, &items_mu](const std::wstring& folder_path, const std::wstring& name,
                           IRegisteredTask* task) {
            JsonValue item = JsonValue::Object();
            if (!TaskStartsAtBootOrLogon(folder_path, name, task, &item)) return;
            std::lock_guard<std::mutex> lock(items_mu);
            items->push_back(std::move(item));
        },
        ctx, truncated, &error);
    if (!walk_ok) *failed = true;
    return walk_ok ? std::wstring() : (error.empty() ? L"计划任务枚举不可用" : error);
}

}  // namespace

CmdResult CmdStartup(Ctx& ctx) {
    std::vector<JsonValue> items;

    AppendRunEntries(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                     KEY_WOW64_64KEY, "hkcu-run", false, &items);
    AppendRunEntries(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce",
                     KEY_WOW64_64KEY, "hkcu-runonce", false, &items);
    AppendRunEntries(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                     KEY_WOW64_64KEY, "hklm-run", true, &items);
    AppendRunEntries(HKEY_LOCAL_MACHINE,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce",
                     KEY_WOW64_64KEY, "hklm-runonce", true, &items);
    // 32 位程序的自启项在 WOW6432Node 下，归到同一类来源
    AppendRunEntries(HKEY_LOCAL_MACHINE,
                     L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run",
                     KEY_WOW64_64KEY, "hklm-run", true, &items);
    AppendRunEntries(HKEY_LOCAL_MACHINE,
                     L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\RunOnce",
                     KEY_WOW64_64KEY, "hklm-runonce", true, &items);

    PWSTR startup_user = nullptr;
    PWSTR startup_common = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Startup, 0, nullptr, &startup_user)) &&
        startup_user) {
        AppendStartupFolder(startup_user, "startup-folder", false, &items);
        ::CoTaskMemFree(startup_user);
    }
    if (SUCCEEDED(
            ::SHGetKnownFolderPath(FOLDERID_CommonStartup, 0, nullptr, &startup_common)) &&
        startup_common) {
        AppendStartupFolder(startup_common, "common-startup-folder", true, &items);
        ::CoTaskMemFree(startup_common);
    }

    bool truncated = false;
    bool task_failed = false;
    std::wstring task_error = AppendStartupTasks(&items, ctx, &truncated, &task_failed);

    const long long total = static_cast<long long>(items.size());

    // 排序：先按来源分组（同一类自启项挨在一起），再按名字的 UTF-8 字节序
    std::stable_sort(items.begin(), items.end(), [](const JsonValue& a, const JsonValue& b) {
        const JsonValue* sa = a.find("source");
        const JsonValue* sb = b.find("source");
        const std::string as = sa ? sa->s : std::string();
        const std::string bs = sb ? sb->s : std::string();
        if (as != bs) return as < bs;
        const JsonValue* na = a.find("name");
        const JsonValue* nb = b.find("name");
        const std::string an = na ? na->s : std::string();
        const std::string bn = nb ? nb->s : std::string();
        return an < bn;
    });

    CmdResult r;
    r.body = MakeList(ctx, std::move(items), total);
    if (task_failed) {
        r.body.set("tasks_error", JStrOrNull(task_error.empty() ? L"计划任务枚举不可用"
                                                                : task_error));
    }
    if (truncated) r.body.set("truncated", JsonValue::Bool(true));
    return r;
}
