// selftest.cpp —— selftest：自检
//
// 不搞“自己说自己没问题”的假自检：这里用 CreateProcess 把 fzs 自己重新拉起来，
// 一个子命令一个子进程，把 stdout 收回来，再用 json.cpp 的严格解析器逐行复验。
// 这样验的是真实命令行路径 + 真实编码 + 真实信封，而不是内存里的对象树。
//
// 判定规则：
//   ① 每个子命令只应输出一行，且必须是合法 JSON；
//   ② ok 为 true，或者 code 为 need_admin（无权限视为通过）；
//   ③ 带 total/returned 的，returned ≤ total、returned ≤ limit 且等于 items 长度。
//
// 子进程超时会被 TerminateProcess 打断并记失败，避免把调用方一起卡死。

#include <windows.h>

#include <cstddef>
#include <string>
#include <vector>

#include "commands.h"
#include "json.h"
#include "util.h"

namespace {

struct RunOutcome {
    bool started = false;
    bool timed_out = false;
    DWORD exit_code = 0;
    std::string output;
};

// 读管道直到子进程退出且管道排空；期间不能阻塞等，否则超过 64 KB 就会互相卡死
void DrainPipe(HANDLE pipe, const HANDLE process, std::string* out, bool* timed_out,
               long long deadline_ms) {
    std::string data;
    char buf[4096];
    while (true) {
        DWORD available = 0;
        if (::PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available > 0) {
            DWORD to_read = available > sizeof(buf) ? static_cast<DWORD>(sizeof(buf)) : available;
            DWORD got = 0;
            if (::ReadFile(pipe, buf, to_read, &got, nullptr) && got > 0) {
                data.append(buf, got);
                continue;
            }
        }
        if (::WaitForSingleObject(process, 0) == WAIT_OBJECT_0) {
            // 进程已退出：把管道里剩下的读干净再收工
            while (::PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) &&
                   available > 0) {
                DWORD to_read =
                    available > sizeof(buf) ? static_cast<DWORD>(sizeof(buf)) : available;
                DWORD got = 0;
                if (!::ReadFile(pipe, buf, to_read, &got, nullptr) || got == 0) break;
                data.append(buf, got);
            }
            break;
        }
        if (::GetTickCount64() >= static_cast<ULONGLONG>(deadline_ms)) {
            *timed_out = true;
            break;
        }
        ::Sleep(1);
    }
    *out = std::move(data);
}

RunOutcome RunChild(const std::wstring& exe, const std::wstring& args, int timeout_ms) {
    RunOutcome outcome;

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!::CreatePipe(&read_pipe, &write_pipe, &sa, 0)) return outcome;
    ::SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;  // stderr 也并进来：它本该为空，出现内容就是要暴露的问题
    si.hStdInput = nullptr;

    std::wstring command_line = L"\"" + exe + L"\" " + args;
    std::vector<wchar_t> mutable_cmd(command_line.begin(), command_line.end());
    mutable_cmd.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL created = ::CreateProcessW(exe.c_str(), mutable_cmd.data(), nullptr, nullptr, TRUE,
                                    CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    ::CloseHandle(write_pipe);  // 父进程不写，必须关掉，否则读端永远等不到 EOF
    if (!created) {
        ::CloseHandle(read_pipe);
        return outcome;
    }
    outcome.started = true;

    long long deadline = static_cast<long long>(::GetTickCount64()) + timeout_ms + 2000;
    DrainPipe(read_pipe, pi.hProcess, &outcome.output, &outcome.timed_out, deadline);

    if (outcome.timed_out) {
        ::TerminateProcess(pi.hProcess, 1);
        ::WaitForSingleObject(pi.hProcess, 1000);
    }
    DWORD code = 0;
    if (::GetExitCodeProcess(pi.hProcess, &code)) outcome.exit_code = code;
    ::CloseHandle(pi.hThread);
    ::CloseHandle(pi.hProcess);
    ::CloseHandle(read_pipe);
    return outcome;
}

std::vector<std::string> SplitLines(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size()) {
        size_t nl = text.find('\n', start);
        std::string line = nl == std::string::npos ? text.substr(start)
                                                   : text.substr(start, nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(line);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

}  // namespace

CmdResult CmdSelftest(Ctx& ctx) {
    WCHAR exe_path[MAX_PATH] = {};
    DWORD len = ::GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return Fail("runtime_error", "拿不到自身路径，无法启动子进程");
    }
    std::wstring exe = exe_path;

    size_t count = 0;
    const wchar_t* const* commands = SelfTestSubcommands(&count);

    std::vector<JsonValue> results;
    long long passed = 0;
    long long failed = 0;

    for (size_t i = 0; i < count; ++i) {
        std::wstring name = commands[i];
        std::wstring args = name;
        // 进程列表只需要验通路，别让自检也去数几百个进程
        if (name == L"procs") args += L" --limit 5 --timeout 1000";

        RunOutcome run = RunChild(exe, args, ctx.opt.timeout_ms);

        JsonValue result = JsonValue::Object();
        result.set("cmd", JStr(name));

        bool ok = true;
        std::string problem;
        long long child_ms = -1;
        JsonValue parsed;

        if (!run.started) {
            ok = false;
            problem = "子进程启动失败";
        } else if (run.timed_out) {
            ok = false;
            problem = "子进程超时";
        } else {
            std::vector<std::string> lines = SplitLines(run.output);
            if (lines.empty()) {
                ok = false;
                problem = "没有任何输出";
            } else if (lines.size() > 1) {
                ok = false;
                problem = "输出了 " + std::to_string(lines.size()) + " 行，只允许一行";
            } else if (!JsonParse(lines[0], &parsed) || parsed.kind != JsonValue::kObj) {
                ok = false;
                problem = "输出不是合法 JSON 对象";
            } else {
                const JsonValue* ok_field = parsed.find("ok");
                const JsonValue* code_field = parsed.find("code");
                const bool declared_ok = ok_field && ok_field->kind == JsonValue::kBool &&
                                         ok_field->b;
                const bool need_admin = code_field && code_field->kind == JsonValue::kStr &&
                                        code_field->s == "need_admin";
                if (!declared_ok && !need_admin) {
                    ok = false;
                    const JsonValue* error_field = parsed.find("error");
                    problem = "ok 不为 true";
                    if (error_field && error_field->kind == JsonValue::kStr) {
                        problem += "：" + error_field->s;
                    }
                } else {
                    // total / returned / items 的关系
                    const JsonValue* total_field = parsed.find("total");
                    const JsonValue* returned_field = parsed.find("returned");
                    const JsonValue* items_field = parsed.find("items");
                    if (returned_field && returned_field->kind == JsonValue::kInt) {
                        long long returned = returned_field->i;
                        if (returned > static_cast<long long>(ctx.opt.limit)) {
                            ok = false;
                            problem = "returned 超过 limit";
                        } else if (items_field && items_field->kind == JsonValue::kArr &&
                                   static_cast<long long>(items_field->arr.size()) != returned) {
                            ok = false;
                            problem = "returned 与 items 条数不一致";
                        }
                    }
                    if (ok && total_field && returned_field &&
                        total_field->kind == JsonValue::kInt &&
                        returned_field->kind == JsonValue::kInt &&
                        total_field->i < returned_field->i) {
                        ok = false;
                        problem = "total 小于 returned";
                    }
                }
                const JsonValue* ms_field = parsed.find("ms");
                if (ms_field && ms_field->kind == JsonValue::kInt) child_ms = ms_field->i;
            }
        }

        result.set("ok", JsonValue::Bool(ok));
        result.set("ms", child_ms >= 0 ? JsonValue::Int(child_ms) : JsonValue::Null());
        if (!ok) {
            result.set("error", JsonValue::Str(problem));
            ++failed;
        } else {
            ++passed;
        }
        results.push_back(std::move(result));
    }

    CmdResult r;
    JsonValue arr = JsonValue::Array();
    for (auto& item : results) arr.push(std::move(item));
    r.body.set("passed", JsonValue::Int(passed));
    r.body.set("failed", JsonValue::Int(failed));
    r.body.set("results", std::move(arr));
    if (failed > 0) {
        r.ok = false;
        r.code = "selftest_failed";
        r.error = std::to_string(failed) + " 个子命令未通过自检";
    }
    return r;
}
