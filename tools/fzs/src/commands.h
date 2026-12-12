// commands.h —— 子命令公共定义
//
// 每个子命令只做三件事：取数据、按 limit 截断、填一个 JsonValue 对象。
// 信封（ok / ms / total / returned）和字段裁剪统一在这里处理，避免各命令各写一套。

#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "json.h"
#include "options.h"
#include "util.h"

// 一次调用的上下文：参数 + 起始时刻（ms 字段和超时都从它算）
// 计时用 QPC（100 ns 精度），GetTickCount64 只有 15.6 ms 一档，
// 零几毫秒的命令会一律报成 0，调用方就没法判断真实开销了。
struct Ctx {
    Options opt;
    ULONGLONG t0 = 0;      // GetTickCount64，只用于超时判断
    long long qpc0 = 0;    // QueryPerformanceCounter 起点，用于 ms 字段

    long long Elapsed() const;
    bool OutOfTime() const {
        return Elapsed() >= static_cast<long long>(opt.timeout_ms);
    }
};

struct CmdResult {
    bool ok = true;
    std::string error;
    std::string code;
    JsonValue body;  // 成功时的载荷对象
};

CmdResult Fail(const char* code, const std::string& error);
CmdResult NeedAdmin();

// 列表信封：total 为满足过滤条件的真实条数，items 已按 limit 截断
JsonValue MakeList(Ctx& ctx, std::vector<JsonValue> items, long long total);
// --fields 裁剪；信封键（ok/ms/total/returned）不受影响
void ApplyFields(JsonValue& record, const std::vector<std::string>& fields);

// 便捷构造：空宽字符串视为“拿不到”，给 null
inline JsonValue JStr(const std::wstring& w) {
    return JsonValue::Str(ToUtf8(w));
}
inline JsonValue JStrOrNull(const std::wstring& w) {
    return w.empty() ? JsonValue::Null() : JsonValue::Str(ToUtf8(w));
}
// -1 表示拿不到
inline JsonValue JIntOrNull(long long v) {
    return v < 0 ? JsonValue::Null() : JsonValue::Int(v);
}

CmdResult CmdVersion(Ctx& ctx);
CmdResult CmdSys(Ctx& ctx);
CmdResult CmdDisks(Ctx& ctx);
CmdResult CmdProcs(Ctx& ctx);
CmdResult CmdServices(Ctx& ctx);
CmdResult CmdStartup(Ctx& ctx);
CmdResult CmdSoft(Ctx& ctx);
CmdResult CmdNet(Ctx& ctx);
CmdResult CmdTasks(Ctx& ctx);
CmdResult CmdAccounts(Ctx& ctx);
CmdResult CmdShares(Ctx& ctx);
CmdResult CmdEnv(Ctx& ctx);
CmdResult CmdSelftest(Ctx& ctx);

// 自检要跑的子命令名（不含 selftest 自身），以 nullptr 结尾
const wchar_t* const* SelfTestSubcommands(size_t* count);
