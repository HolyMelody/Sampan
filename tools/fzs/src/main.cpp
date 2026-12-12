// main.cpp —— fzs 入口
//
// 流程：解析参数 → 分发表分发 → 组装信封（ok 在前、ms 在后）→ 一行 JSON 写 stdout。
// stdout 严格只放 JSON：诊断信息写 stderr，或者干脆不写，因为调用方会按行解析。
//
// 退出码：0 成功 / 1 参数错误 / 2 运行时错误 / 3 需要管理员权限。

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "commands.h"
#include "json.h"
#include "options.h"
#include "util.h"

namespace {

CmdResult Dispatch(Ctx& ctx) {
    const std::wstring& cmd = ctx.opt.cmd;
    if (cmd == L"version") return CmdVersion(ctx);
    if (cmd == L"sys") return CmdSys(ctx);
    if (cmd == L"disks") return CmdDisks(ctx);
    if (cmd == L"procs") return CmdProcs(ctx);
    if (cmd == L"services") return CmdServices(ctx);
    if (cmd == L"startup") return CmdStartup(ctx);
    if (cmd == L"soft") return CmdSoft(ctx);
    if (cmd == L"net") return CmdNet(ctx);
    if (cmd == L"tasks") return CmdTasks(ctx);
    if (cmd == L"accounts") return CmdAccounts(ctx);
    if (cmd == L"shares") return CmdShares(ctx);
    if (cmd == L"env") return CmdEnv(ctx);
    if (cmd == L"selftest") return CmdSelftest(ctx);
    return Fail("bad_arg", "未知子命令：" + ToUtf8(cmd));
}

void WriteLine(const JsonValue& out, bool pretty) {
    std::string text = JsonSerialize(out, pretty);
    text.push_back('\n');
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout);
}

// 失败信封：ok=false + error/code/ms
JsonValue MakeError(const std::string& error, const std::string& code, long long ms) {
    JsonValue out = JsonValue::Object();
    out.set("ok", JsonValue::Bool(false));
    out.set("error", JsonValue::Str(error));
    out.set("code", JsonValue::Str(code));
    out.set("ms", JsonValue::Int(ms));
    return out;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    ULONGLONG t0 = ::GetTickCount64();
    LARGE_INTEGER qpc0{};
    ::QueryPerformanceCounter(&qpc0);

    Options opt;
    std::string parse_error;
    ParseOutcome parsed = ParseArgs(argc, argv, &opt, &parse_error);
    if (parsed != ParseOutcome::kOk) {
        long long ms = static_cast<long long>(::GetTickCount64() - t0);
        WriteLine(MakeError(parse_error, "bad_arg", ms), opt.pretty);
        return 1;
    }

    Ctx ctx;
    ctx.opt = opt;
    ctx.t0 = t0;
    ctx.qpc0 = qpc0.QuadPart;

    CmdResult result = Dispatch(ctx);

    JsonValue out = JsonValue::Object();
    out.set("ok", JsonValue::Bool(result.ok));
    if (result.ok) {
        for (auto& kv : result.body.obj) {
            out.set(kv.first.c_str(), std::move(kv.second));
        }
    } else {
        out.set("error", JsonValue::Str(result.error));
        out.set("code", JsonValue::Str(result.code));
        // 自检失败时结果明细还要留着，否则调用方只能看到“有东西挂了”却不知道是哪条
        for (auto& kv : result.body.obj) {
            out.set(kv.first.c_str(), std::move(kv.second));
        }
    }
    out.set("ms", JsonValue::Int(ctx.Elapsed()));
    WriteLine(out, opt.pretty);

    if (result.ok) return 0;
    if (result.code == "need_admin") return 3;
    if (result.code == "bad_arg") return 1;
    return 2;
}
