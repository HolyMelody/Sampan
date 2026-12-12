// options.h —— 命令行参数
//
// 所有子命令共享一套全局参数（--limit / --fields / --timeout / --pretty），
// 子命令私有参数（--sort / --filter / --state）也在这里统一收下，
// 由对应子命令自己校验取值，避免解析器里塞一堆 if。

#pragma once

#include <string>
#include <vector>

struct Options {
    std::wstring cmd;
    int limit = 100;
    std::vector<std::string> fields;  // UTF-8 字段名；空表示输出全部
    int timeout_ms = 3000;
    bool pretty = false;

    // 子命令私有
    std::wstring sort = L"cpu";     // procs：cpu|mem|name
    std::wstring filter;            // procs：名字子串
    std::wstring state = L"all";    // services：running|stopped|all
};

enum class ParseOutcome { kOk, kNoCommand, kBadArg };

// 解析 argv（argv[0] 是自身路径）。失败时把原因写进 err（UTF-8）
ParseOutcome ParseArgs(int argc, wchar_t** argv, Options* opt, std::string* err);
