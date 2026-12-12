// cmd_env.cpp —— env：环境变量
//
// 直接读注册表的 Environment 键（HKLM 的 Session Manager\Environment 与 HKCU 的 Environment），
// 不读当前进程的 GetEnvironmentVariable —— 那样分不清一个变量属于用户还是机器，
// 也没法把重名变量都列出来（PATH 就是典型的两个都有）。
//
// value 给的是注册表里存的原样文本（REG_EXPAND_SZ 不展开），这样调用方还能看出
// %SystemRoot% 这类引用；要展开得自己再处理，本工具不替它做主。

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "commands.h"
#include "util.h"

namespace {

void CollectEnv(HKEY root, const wchar_t* subkey, const char* scope, DWORD extra,
                std::vector<JsonValue>* items) {
    HKEY key = nullptr;
    if (::RegOpenKeyExW(root, subkey, 0, KEY_READ | extra, &key) != ERROR_SUCCESS) return;

    for (DWORD index = 0;; ++index) {
        WCHAR name[1024];
        BYTE raw[8192];
        DWORD name_len = static_cast<DWORD>(sizeof(name) / sizeof(WCHAR));
        DWORD raw_len = static_cast<DWORD>(sizeof(raw));
        DWORD type = 0;
        LONG rc = ::RegEnumValueW(key, index, name, &name_len, nullptr, &type, raw, &raw_len);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc != ERROR_SUCCESS) continue;

        std::wstring value;
        if (type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ) {
            size_t chars = static_cast<size_t>(raw_len) / sizeof(WCHAR);
            std::wstring text(reinterpret_cast<WCHAR*>(raw), chars);
            while (!text.empty() && text.back() == L'\0') text.pop_back();
            if (type == REG_MULTI_SZ) {
                // 多字符串用换行显示，JSON 序列化会转成 \n
                std::wstring joined;
                for (size_t i = 0; i < text.size(); ++i) {
                    if (text[i] == L'\0') {
                        if (!joined.empty()) joined.push_back(L'\n');
                    } else {
                        joined.push_back(text[i]);
                    }
                }
                value = joined;
            } else {
                value = text;
            }
        } else if (type == REG_DWORD) {
            DWORD dword = 0;
            if (raw_len >= sizeof(DWORD)) {
                ::memcpy(&dword, raw, sizeof(DWORD));
                value = std::to_wstring(dword);
            } else {
                continue;
            }
        } else {
            // 二进制等无法用字符串表达的类型跳过，避免给出假的“值”
            continue;
        }

        JsonValue item = JsonValue::Object();
        item.set("scope", JsonValue::Str(scope));
        item.set("name", JStrOrNull(std::wstring(name, name_len)));
        item.set("value", JStr(value));
        items->push_back(std::move(item));
    }
    ::RegCloseKey(key);
}

}  // namespace

CmdResult CmdEnv(Ctx& ctx) {
    std::vector<JsonValue> items;
    CollectEnv(HKEY_LOCAL_MACHINE,
               L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", "machine",
               KEY_WOW64_64KEY, &items);
    CollectEnv(HKEY_CURRENT_USER, L"Environment", "user", KEY_WOW64_64KEY, &items);

    const long long total = static_cast<long long>(items.size());

    // 机器层在前、用户层在后（覆盖顺序的反面），同层内按名字排列
    std::stable_sort(items.begin(), items.end(), [](const JsonValue& a, const JsonValue& b) {
        const JsonValue* sa = a.find("scope");
        const JsonValue* sb = b.find("scope");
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
    return r;
}
