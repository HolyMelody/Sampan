// cmd_shares.cpp —— shares：共享
//
// NetShareEnum 取 level 2（一次拿全名字、类型、备注、路径），拿不到再退回 level 1
// （level 1 没有路径字段）。分页按 ERROR_MORE_DATA 继续。
//
// type 取低字节：0 disk / 1 print / 2 device / 3 ipc；临时共享与特殊共享的
// 高位标志（STYPE_SPECIAL / STYPE_TEMPORARY）不影响这个归类。

#include <windows.h>

#include <lm.h>

#include <string>
#include <vector>

#include "commands.h"
#include "util.h"

namespace {

std::wstring ShareTypeName(DWORD type) {
    switch (type & 0x000000FF) {
        case STYPE_DISKTREE: return L"disk";
        case STYPE_PRINTQ: return L"print";
        case STYPE_DEVICE: return L"device";
        case STYPE_IPC: return L"ipc";
        default: return L"other";
    }
}

}  // namespace

CmdResult CmdShares(Ctx& ctx) {
    std::vector<JsonValue> items;
    long long total_count = 0;
    bool any_level = false;
    DWORD last_error = 0;

    // 先用 level 2，失败再退 level 1
    for (int level = 2; level >= 1; --level) {
        LPBYTE buffer = nullptr;
        DWORD read = 0;
        DWORD total = 0;
        DWORD resume = 0;
        DWORD rc = ::NetShareEnum(nullptr, level, &buffer, MAX_PREFERRED_LENGTH, &read, &total,
                                  &resume);
        if (rc != NERR_Success && rc != ERROR_MORE_DATA) {
            last_error = rc;
            continue;
        }
        any_level = true;
        while (rc == NERR_Success || rc == ERROR_MORE_DATA) {
            if (buffer) {
                for (DWORD i = 0; i < read; ++i) {
                    JsonValue item = JsonValue::Object();
                    if (level == 2) {
                        const SHARE_INFO_2& share = reinterpret_cast<SHARE_INFO_2*>(buffer)[i];
                        item.set("name", JStrOrNull(share.shi2_netname ? share.shi2_netname
                                                                       : L""));
                        item.set("path", JStrOrNull(share.shi2_path ? share.shi2_path : L""));
                        item.set("remark",
                                 JStrOrNull(share.shi2_remark ? share.shi2_remark : L""));
                        item.set("type", JStr(ShareTypeName(share.shi2_type)));
                    } else {
                        const SHARE_INFO_1& share = reinterpret_cast<SHARE_INFO_1*>(buffer)[i];
                        item.set("name", JStrOrNull(share.shi1_netname ? share.shi1_netname
                                                                       : L""));
                        // level 1 没有路径：明确给 null，不拿空串冒充
                        item.set("path", JsonValue::Null());
                        item.set("remark",
                                 JStrOrNull(share.shi1_remark ? share.shi1_remark : L""));
                        item.set("type", JStr(ShareTypeName(share.shi1_type)));
                    }
                    items.push_back(std::move(item));
                    ++total_count;
                }
                ::NetApiBufferFree(buffer);
                buffer = nullptr;
            }
            if (rc != ERROR_MORE_DATA) break;
            read = 0;
            rc = ::NetShareEnum(nullptr, level, &buffer, MAX_PREFERRED_LENGTH, &read, &total,
                                &resume);
        }
        if (!items.empty()) break;
    }

    if (!any_level) {
        if (last_error == ERROR_ACCESS_DENIED) return NeedAdmin();
        return Fail("runtime_error", "NetShareEnum 失败，错误码 " +
                                         std::to_string(static_cast<int>(last_error)));
    }

    CmdResult r;
    r.body = MakeList(ctx, std::move(items), total_count);
    return r;
}
