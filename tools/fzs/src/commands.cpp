// commands.cpp —— 子命令公共信封与字段裁剪
//
// 列表型输出的 total / returned / items 三元组只在这里拼一次：
// 各子命令负责把“满足过滤条件的全量”和“已截断的前 limit 条”分别传进来。

#include "commands.h"

#include <algorithm>
#include <cstddef>
#include <string>

// 毫秒耗时：QPC 换算，跨线程只读，不需要同步
long long Ctx::Elapsed() const {
    LARGE_INTEGER now{};
    ::QueryPerformanceCounter(&now);
    static const long long freq = [] {
        LARGE_INTEGER f{};
        ::QueryPerformanceFrequency(&f);
        return f.QuadPart ? f.QuadPart : 1;
    }();
    return (now.QuadPart - qpc0) * 1000 / freq;
}

CmdResult Fail(const char* code, const std::string& error) {    CmdResult r;
    r.ok = false;
    r.code = code;
    r.error = error;
    return r;
}

CmdResult NeedAdmin() {
    return Fail("need_admin", "需要管理员权限");
}

JsonValue MakeList(Ctx& ctx, std::vector<JsonValue> items, long long total) {
    // 超过 limit 的部分在这里截断，调用方不必关心 limit
    size_t limit = static_cast<size_t>(ctx.opt.limit);
    if (items.size() > limit) items.resize(limit);

    JsonValue arr = JsonValue::Array();
    for (auto& item : items) {
        if (!ctx.opt.fields.empty()) ApplyFields(item, ctx.opt.fields);
        arr.push(std::move(item));
    }

    JsonValue out = JsonValue::Object();
    out.set("total", JsonValue::Int(total));
    out.set("returned", JsonValue::Int(static_cast<long long>(arr.arr.size())));
    out.set("items", std::move(arr));
    return out;
}

void ApplyFields(JsonValue& record, const std::vector<std::string>& fields) {
    // 判“有没有记录字段”而不判 kind：CmdResult 的 body 是从空值上 set 出来的，
    // 它的 kind 可能还是 kNull，但 obj 里确实有字段，只看 kind 会把裁剪整个跳过
    if (record.obj.empty()) return;
    std::vector<std::pair<std::string, JsonValue>> kept;
    kept.reserve(record.obj.size());
    for (auto& kv : record.obj) {
        if (std::find(fields.begin(), fields.end(), kv.first) != fields.end()) {
            kept.push_back(kv);
        }
    }
    record.obj = std::move(kept);
}

namespace {

// 必须与 main.cpp 的分发表一致：自检就是照着这张表挨个跑
const wchar_t* const kSubcommands[] = {
    L"version", L"sys",     L"disks",  L"procs",    L"services", L"startup",
    L"soft",    L"net",     L"tasks",  L"accounts", L"shares",   L"env",
};

}  // namespace

const wchar_t* const* SelfTestSubcommands(size_t* count) {
    if (count) *count = sizeof(kSubcommands) / sizeof(kSubcommands[0]);
    return kSubcommands;
}
