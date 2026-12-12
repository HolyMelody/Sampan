// cmd_soft.cpp —— soft：已安装程序
//
// 三个位置逐个枚举 Uninstall 键：HKLM 原生视图、HKLM\WOW6432Node（32 位程序）、HKCU。
// 只取有 DisplayName 的条目；SystemComponent=1 与带 ParentKeyName 的是补丁/组件，
// 不算“程序”，一并跳过（不然列表里会混进几十条 KB 更新）。
//
// 明确不用 Win32_Product：它会触发 MSI 重新配置，几十秒起步，是这类工具的头号坑。

#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

#include "commands.h"
#include "util.h"

namespace {

void EnumUninstall(HKEY root, const wchar_t* subkey, DWORD extra, const char* scope,
                   const char* arch, std::vector<JsonValue>* items) {
    HKEY key = nullptr;
    if (::RegOpenKeyExW(root, subkey, 0, KEY_READ | extra, &key) != ERROR_SUCCESS) return;

    for (DWORD index = 0;; ++index) {
        WCHAR name[512];
        DWORD name_len = 512;
        LONG rc =
            ::RegEnumKeyExW(key, index, name, &name_len, nullptr, nullptr, nullptr, nullptr);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) continue;

        HKEY entry = nullptr;
        if (::RegOpenKeyExW(key, name, 0, KEY_READ | extra, &entry) != ERROR_SUCCESS) continue;

        DWORD component = 0;
        bool has_component = ::RegValueDword(entry, L"SystemComponent", &component);
        std::wstring parent;
        bool has_parent = ::RegValueString(entry, L"ParentKeyName", &parent);

        std::wstring display;
        ::RegValueString(entry, L"DisplayName", &display);
        // 组件与补丁不露面
        if ((has_component && component == 1) || (has_parent && !parent.empty()) ||
            Trim(display).empty()) {
            ::RegCloseKey(entry);
            continue;
        }

        std::wstring version;
        std::wstring publisher;
        std::wstring install_date;
        std::wstring install_location;
        std::wstring uninstall;
        ::RegValueString(entry, L"DisplayVersion", &version);
        ::RegValueString(entry, L"Publisher", &publisher);
        ::RegValueString(entry, L"InstallDate", &install_date);
        ::RegValueString(entry, L"InstallLocation", &install_location);
        ::RegValueString(entry, L"UninstallString", &uninstall);

        JsonValue item = JsonValue::Object();
        item.set("name", JStr(Trim(display)));
        item.set("version", JStrOrNull(Trim(version)));
        item.set("publisher", JStrOrNull(Trim(publisher)));
        item.set("install_date", JStrOrNull(Trim(install_date)));
        item.set("install_location", JStrOrNull(Trim(install_location)));
        item.set("uninstall_string", JStrOrNull(Trim(uninstall)));
        item.set("scope", JsonValue::Str(scope));
        item.set("arch", JsonValue::Str(arch));
        items->push_back(std::move(item));

        ::RegCloseKey(entry);
    }
    ::RegCloseKey(key);
}

}  // namespace

CmdResult CmdSoft(Ctx& ctx) {
    std::vector<JsonValue> items;
    EnumUninstall(HKEY_LOCAL_MACHINE,
                  L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", KEY_WOW64_64KEY,
                  "machine", "x64", &items);
    EnumUninstall(HKEY_LOCAL_MACHINE,
                  L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
                  KEY_WOW64_64KEY, "machine", "x86", &items);
    EnumUninstall(HKEY_CURRENT_USER,
                  L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", KEY_WOW64_64KEY,
                  "user", "x64", &items);

    const long long total = static_cast<long long>(items.size());

    // 排序按名字的 UTF-8 字节序：英文名等于字典序，中文名不是拼音序但顺序稳定，
    // 调用方要的是“多次调用结果一致”，不是漂亮的中文排序。
    std::stable_sort(items.begin(), items.end(), [](const JsonValue& a, const JsonValue& b) {
        const JsonValue* na = a.find("name");
        const JsonValue* nb = b.find("name");
        const std::string an = na ? na->s : std::string();
        const std::string bn = nb ? nb->s : std::string();
        if (an != bn) return an < bn;
        const JsonValue* va = a.find("version");
        const JsonValue* vb = b.find("version");
        const std::string av = va ? va->s : std::string();
        const std::string bv = vb ? vb->s : std::string();
        return av < bv;
    });

    CmdResult r;
    r.body = MakeList(ctx, std::move(items), total);
    return r;
}
