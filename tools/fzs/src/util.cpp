// util.cpp —— 通用小工具的实现
//
// 这些函数被多个子命令复用，所以刻意保持“无状态、失败返回 false/空”，不抛异常。

#include "util.h"

#include <cwchar>
#include <cwctype>
#include <string>
#include <winver.h>

std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int need = ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (need <= 0) return std::string();
    std::string out(static_cast<size_t>(need), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), need,
                          nullptr, nullptr);
    return out;
}

std::wstring FromAnsi(const char* s) {
    if (!s || !*s) return L"";
    int need = ::MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    if (need <= 0) return L"";
    std::wstring out(static_cast<size_t>(need), L'\0');
    ::MultiByteToWideChar(CP_ACP, 0, s, -1, out.data(), need);
    while (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

std::wstring Trim(const std::wstring& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::iswspace(s[b])) ++b;
    while (e > b && std::iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

namespace {

wchar_t LowerAscii(wchar_t c) {
    if (c >= L'A' && c <= L'Z') return static_cast<wchar_t>(c - L'A' + L'a');
    return c;
}

// 注册表字符串值统一读成宽字符串（MULTI_SZ 用换行拼接）
void AssignString(const std::wstring& buf, DWORD type, DWORD bytes, std::wstring* out) {
    size_t chars = static_cast<size_t>(bytes) / sizeof(wchar_t);
    if (chars > buf.size()) chars = buf.size();
    std::wstring v = buf.substr(0, chars);
    while (!v.empty() && v.back() == L'\0') v.pop_back();
    if (type == REG_MULTI_SZ) {
        std::wstring joined;
        for (size_t i = 0; i < v.size(); ++i) {
            if (v[i] == L'\0') {
                if (!joined.empty()) joined.push_back(L'\n');
            } else {
                joined.push_back(v[i]);
            }
        }
        v = joined;
    }
    *out = v;
}

}  // namespace

bool IContains(const std::wstring& haystack, const std::wstring& needle) {
    if (needle.empty()) return true;
    if (needle.size() > haystack.size()) return false;
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && LowerAscii(haystack[i + k]) == LowerAscii(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

bool IEqual(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (LowerAscii(a[i]) != LowerAscii(b[i])) return false;
    }
    return true;
}

long long UnixNow() {
    FILETIME ft{};
    ::GetSystemTimeAsFileTime(&ft);
    bool valid = false;
    long long t = FileTimeToUnix(ft, &valid);
    return valid ? t : 0;
}

long long FileTimeToUnix(const FILETIME& ft, bool* valid) {
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    // 1601-01-01 到 1970-01-01 的 100ns 计数
    const ULONGLONG kEpochDiff = 116444736000000000ULL;
    if (u.QuadPart < kEpochDiff) {
        if (valid) *valid = false;
        return 0;
    }
    if (valid) *valid = true;
    return static_cast<long long>((u.QuadPart - kEpochDiff) / 10000000ULL);
}

bool RegValueString(HKEY key, const wchar_t* name, std::wstring* out) {
    if (!key || !out) return false;
    DWORD type = 0;
    DWORD bytes = 0;
    if (::RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS) {
        return false;
    }
    if (bytes == 0 || (type != REG_SZ && type != REG_EXPAND_SZ && type != REG_MULTI_SZ)) {
        return false;
    }
    std::wstring buf(static_cast<size_t>(bytes) / sizeof(wchar_t) + 2, L'\0');
    DWORD cap = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
    if (::RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()),
                           &cap) != ERROR_SUCCESS) {
        return false;
    }
    AssignString(buf, type, cap, out);
    return true;
}

bool RegValueDword(HKEY key, const wchar_t* name, DWORD* out) {
    if (!key || !out) return false;
    DWORD type = 0;
    DWORD bytes = sizeof(DWORD);
    DWORD value = 0;
    if (::RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &bytes) !=
        ERROR_SUCCESS) {
        return false;
    }
    if (type != REG_DWORD) return false;
    *out = value;
    return true;
}

bool RegValueBinary(HKEY key, const wchar_t* name, std::vector<BYTE>* out) {
    if (!key || !out) return false;
    DWORD type = 0;
    DWORD bytes = 0;
    if (::RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS) {
        return false;
    }
    if (bytes == 0) return false;
    std::vector<BYTE> buf(static_cast<size_t>(bytes));
    DWORD cap = bytes;
    if (::RegQueryValueExW(key, name, nullptr, &type, buf.data(), &cap) != ERROR_SUCCESS) {
        return false;
    }
    buf.resize(cap);
    *out = std::move(buf);
    return true;
}

namespace {

bool OpenKey(HKEY root, const wchar_t* subkey, DWORD extra, HKEY* out) {
    return ::RegOpenKeyExW(root, subkey, 0, KEY_READ | extra, out) == ERROR_SUCCESS;
}

}  // namespace

bool RegReadString(HKEY root, const wchar_t* subkey, const wchar_t* name, std::wstring* out,
                   DWORD extra) {
    HKEY key = nullptr;
    if (!OpenKey(root, subkey, extra, &key)) return false;
    bool ok = RegValueString(key, name, out);
    ::RegCloseKey(key);
    return ok;
}

bool RegReadDword(HKEY root, const wchar_t* subkey, const wchar_t* name, DWORD* out,
                  DWORD extra) {
    HKEY key = nullptr;
    if (!OpenKey(root, subkey, extra, &key)) return false;
    bool ok = RegValueDword(key, name, out);
    ::RegCloseKey(key);
    return ok;
}

bool RegReadBinary(HKEY root, const wchar_t* subkey, const wchar_t* name,
                   std::vector<BYTE>* out, DWORD extra) {
    HKEY key = nullptr;
    if (!OpenKey(root, subkey, extra, &key)) return false;
    bool ok = RegValueBinary(key, name, out);
    ::RegCloseKey(key);
    return ok;
}

std::wstring CommandExePath(const std::wstring& command) {
    std::wstring s = Trim(command);
    if (s.empty()) return s;
    if (s[0] == L'"') {
        size_t close = s.find(L'"', 1);
        if (close == std::wstring::npos) return s.substr(1);
        return s.substr(1, close - 1);
    }
    // 没有引号时按 ".exe" 截断，退而求其次按第一个空格截断
    size_t from = 0;
    while (true) {
        size_t found = s.find(L".exe", from);
        if (found == std::wstring::npos) break;
        size_t after = found + 4;
        if (after >= s.size() || s[after] == L' ' || s[after] == L'\t') {
            return s.substr(0, after);
        }
        from = after;
    }
    size_t space = s.find_first_of(L" \t");
    return space == std::wstring::npos ? s : s.substr(0, space);
}

std::wstring FileCompanyName(const std::wstring& path) {
    if (path.empty()) return L"";
    DWORD dummy = 0;
    DWORD size = ::GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (size == 0) return L"";
    std::vector<BYTE> buf(static_cast<size_t>(size));
    if (!::GetFileVersionInfoW(path.c_str(), 0, size, buf.data())) return L"";

    struct LangCp {
        WORD lang;
        WORD cp;
    };
    LangCp* trans = nullptr;
    UINT trans_len = 0;
    std::wstring out;
    if (::VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation",
                         reinterpret_cast<void**>(&trans), &trans_len) &&
        trans && trans_len >= sizeof(LangCp)) {
        wchar_t sub[128];
        ::swprintf_s(sub, L"\\StringFileInfo\\%04x%04x\\CompanyName",
                     static_cast<unsigned int>(trans[0].lang),
                     static_cast<unsigned int>(trans[0].cp));
        wchar_t* value = nullptr;
        UINT value_len = 0;
        if (::VerQueryValueW(buf.data(), sub, reinterpret_cast<void**>(&value), &value_len) &&
            value && value_len > 0) {
            out.assign(value, value_len);
        }
    }
    if (out.empty()) {
        wchar_t* value = nullptr;
        UINT value_len = 0;
        if (::VerQueryValueW(buf.data(), L"\\StringFileInfo\\040904B0\\CompanyName",
                             reinterpret_cast<void**>(&value), &value_len) &&
            value && value_len > 0) {
            out.assign(value, value_len);
        }
    }
    // 版本资源里的字符串长度带着结尾的 NUL，这里去掉，别让 JSON 里出现 \u0000
    while (!out.empty() && (out.back() == L'\0' || std::iswspace(out.back()))) out.pop_back();
    return out;
}

std::wstring QuotePath(const std::wstring& path) {
    if (path.empty()) return path;
    if (path.find(L' ') == std::wstring::npos) return path;
    if (path.front() == L'"') return path;
    return L"\"" + path + L"\"";
}

std::wstring JoinMultiSz(const std::vector<std::wstring>& parts) {
    std::wstring out;
    for (const auto& p : parts) {
        if (!out.empty()) out += L"; ";
        out += p;
    }
    return out;
}
