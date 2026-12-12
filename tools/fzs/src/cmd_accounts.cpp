// cmd_accounts.cpp —— accounts：本地账户与权限
//
// 用户列表走 NetUserEnum(level 3)：一次拿到全名、禁用标志、上次登录时间。
// 管理员组用熟知 SID S-1-5-32-544 反查本地组名（中文系统上组名不一定是
// "Administrators"，写死字符串会查不到），成员走 NetLocalGroupGetMembers(level 1)。
//
// last_logon 是 0 表示从未登录 → null；成员表拿不到时 is_admin 给 null，不猜真假。

#include <windows.h>

#include <lm.h>
#include <sddl.h>

#include <string>
#include <vector>

#include "commands.h"
#include "util.h"

namespace {

// 管理员组的本地化名字
std::wstring AdminGroupName() {
    PSID sid = nullptr;
    if (!::ConvertStringSidToSidW(L"S-1-5-32-544", &sid)) return L"Administrators";
    WCHAR name[256] = {};
    WCHAR domain[256] = {};
    DWORD name_len = 256;
    DWORD domain_len = 256;
    SID_NAME_USE use;
    std::wstring out = L"Administrators";
    if (::LookupAccountSidW(nullptr, sid, name, &name_len, domain, &domain_len, &use)) {
        out = name;
    }
    ::LocalFree(sid);
    return out;
}

bool IsAdminMember(const std::vector<std::wstring>& members, const std::wstring& name) {
    for (const auto& member : members) {
        if (IEqual(member, name)) return true;
    }
    return false;
}

}  // namespace

CmdResult CmdAccounts(Ctx& ctx) {
    (void)ctx;

    // 1. 管理员组成员
    std::vector<std::wstring> members;
    bool members_known = false;
    {
        std::wstring group = AdminGroupName();
        LOCALGROUP_MEMBERS_INFO_1* buffer = nullptr;
        DWORD read = 0;
        DWORD total = 0;
        DWORD rc = ::NetLocalGroupGetMembers(nullptr, group.c_str(), 1,
                                            reinterpret_cast<LPBYTE*>(&buffer),
                                            MAX_PREFERRED_LENGTH, &read, &total, nullptr);
        if (rc == NERR_Success && buffer) {
            members_known = true;
            for (DWORD i = 0; i < read; ++i) {
                if (buffer[i].lgrmi1_name) members.push_back(buffer[i].lgrmi1_name);
            }
        }
        if (buffer) ::NetApiBufferFree(buffer);
    }

    // 2. 用户列表（分页，ERROR_MORE_DATA 时继续要下一页）
    std::vector<JsonValue> items;
    long long total_users = 0;
    LPUSER_INFO_3 buffer = nullptr;
    DWORD read = 0;
    DWORD total = 0;
    DWORD resume = 0;
    DWORD rc = ::NetUserEnum(nullptr, 3, FILTER_NORMAL_ACCOUNT,
                             reinterpret_cast<LPBYTE*>(&buffer), MAX_PREFERRED_LENGTH, &read,
                             &total, &resume);

    while (rc == NERR_Success || rc == ERROR_MORE_DATA) {
        if (buffer) {
            for (DWORD i = 0; i < read; ++i) {
                const USER_INFO_3& user = buffer[i];
                std::wstring name = user.usri3_name ? user.usri3_name : L"";
                if (name.empty()) continue;

                const bool disabled = (user.usri3_flags & UF_ACCOUNTDISABLE) != 0;
                long long last_logon = -1;
                if (user.usri3_last_logon != 0) {
                    last_logon = static_cast<long long>(user.usri3_last_logon);
                }

                JsonValue item = JsonValue::Object();
                item.set("name", JStr(name));
                item.set("full_name", JStrOrNull(user.usri3_full_name ? user.usri3_full_name
                                                                     : L""));
                item.set("disabled", JsonValue::Bool(disabled));
                item.set("last_logon", JIntOrNull(last_logon));
                item.set("is_admin",
                         members_known
                             ? JsonValue::Bool(IsAdminMember(members, name))
                             : JsonValue::Null());
                items.push_back(std::move(item));
                ++total_users;
            }
            ::NetApiBufferFree(buffer);
            buffer = nullptr;
        }
        if (rc != ERROR_MORE_DATA) break;
        read = 0;
        rc = ::NetUserEnum(nullptr, 3, FILTER_NORMAL_ACCOUNT,
                           reinterpret_cast<LPBYTE*>(&buffer), MAX_PREFERRED_LENGTH, &read,
                           &total, &resume);
    }

    if (items.empty() && !members_known) {
        return Fail("runtime_error", "无法枚举本地账户（NetUserEnum 失败）");
    }

    CmdResult r;
    r.body = MakeList(ctx, std::move(items), total_users);

    JsonValue admins = JsonValue::Array();
    for (const auto& name : members) admins.push(JStr(name));
    r.body.set("administrators", std::move(admins));
    // administrators 只有 name 一个字段，--fields 不裁它；裁剪只作用于 users 记录
    return r;
}
