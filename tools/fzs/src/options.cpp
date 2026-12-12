// options.cpp —— 命令行参数解析
//
// 规则：argv[1] 是子命令，其后全是 --key value 或 --key=value。
// 数值参数一律整串校验（"100abc" 直接报错），不做宽容解析。
// --pretty 是开关：只有后面紧跟 0/1 时才吃掉那个参数，否则不影响下一个选项。

#include "options.h"

#include <cerrno>
#include <cwchar>
#include <string>

#include "util.h"

namespace {

bool ParseInt(const std::wstring& s, int min_value, int max_value, int* out) {
    if (s.empty()) return false;
    wchar_t* end = nullptr;
    errno = 0;
    long v = std::wcstol(s.c_str(), &end, 10);
    if (errno != 0 || !end || *end != L'\0') return false;
    if (v < min_value || v > max_value) return false;
    *out = static_cast<int>(v);
    return true;
}

void SplitFields(const std::wstring& value, std::vector<std::string>* out) {
    std::wstring cur;
    for (size_t i = 0; i <= value.size(); ++i) {
        if (i == value.size() || value[i] == L',') {
            std::wstring item = Trim(cur);
            if (!item.empty()) out->push_back(ToUtf8(item));
            cur.clear();
        } else {
            cur.push_back(value[i]);
        }
    }
}

// 需要取值的参数名
bool TakesValue(const std::wstring& key) {
    return key == L"limit" || key == L"fields" || key == L"timeout" ||
           key == L"sort" || key == L"filter" || key == L"state";
}

}  // namespace

ParseOutcome ParseArgs(int argc, wchar_t** argv, Options* opt, std::string* err) {
    if (argc < 2) {
        *err = "缺少子命令";
        return ParseOutcome::kNoCommand;
    }
    opt->cmd = argv[1];
    if (opt->cmd.empty() || opt->cmd[0] == L'-') {
        *err = "第一个参数必须是子命令";
        return ParseOutcome::kBadArg;
    }

    for (int k = 2; k < argc; ++k) {
        std::wstring arg = argv[k];
        if (arg.size() < 3 || arg[0] != L'-' || arg[1] != L'-') {
            *err = "多余的参数：" + ToUtf8(arg);
            return ParseOutcome::kBadArg;
        }
        std::wstring key;
        std::wstring value;
        bool has_value = false;
        size_t eq = arg.find(L'=');
        if (eq == std::wstring::npos) {
            key = Trim(arg.substr(2));
        } else {
            key = Trim(arg.substr(2, eq - 2));
            value = arg.substr(eq + 1);
            has_value = true;
        }

        if (key == L"pretty") {
            opt->pretty = true;
            if (has_value) {
                if (value == L"0") {
                    opt->pretty = false;
                } else if (value != L"1") {
                    *err = "--pretty 只接受 0 或 1";
                    return ParseOutcome::kBadArg;
                }
            } else if (k + 1 < argc &&
                       (std::wstring(argv[k + 1]) == L"0" || std::wstring(argv[k + 1]) == L"1")) {
                opt->pretty = std::wstring(argv[k + 1]) == L"1";
                ++k;
            }
            continue;
        }

        if (!has_value) {
            if (!TakesValue(key)) {
                *err = "未知参数：--" + ToUtf8(key);
                return ParseOutcome::kBadArg;
            }
            if (k + 1 >= argc) {
                *err = "参数缺少取值：--" + ToUtf8(key);
                return ParseOutcome::kBadArg;
            }
            value = argv[k + 1];
            ++k;
        }

        if (key == L"limit") {
            if (!ParseInt(value, 1, 5000, &opt->limit)) {
                *err = "--limit 需要 1~5000 的整数";
                return ParseOutcome::kBadArg;
            }
        } else if (key == L"fields") {
            opt->fields.clear();
            SplitFields(value, &opt->fields);
            if (opt->fields.empty()) {
                *err = "--fields 至少给一个字段名";
                return ParseOutcome::kBadArg;
            }
        } else if (key == L"timeout") {
            if (!ParseInt(value, 1, 600000, &opt->timeout_ms)) {
                *err = "--timeout 需要 1~600000 的整数（毫秒）";
                return ParseOutcome::kBadArg;
            }
        } else if (key == L"sort") {
            opt->sort = value;
        } else if (key == L"filter") {
            opt->filter = value;
        } else if (key == L"state") {
            opt->state = value;
        } else {
            *err = "未知参数：--" + ToUtf8(key);
            return ParseOutcome::kBadArg;
        }
    }
    return ParseOutcome::kOk;
}
