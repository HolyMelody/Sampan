#pragma once
// 阶段计时探针：查明 UI 线程那几百毫秒去哪儿了。
//
// 默认关闭。关闭时代价只有一次环境变量读取和一次分支判断，留在发布版里也安全；
// 打开（WINSHUNLITE_PROBE=1）时，凡超过阈值的段落都追加一行到
// %TEMP%\winshunlite-probe-<pid>.log：耗时、标签、可选的整数参数。
//
// 为什么要它：外部只能测到"UI 线程不应答了几百毫秒"，测不到是谁吃的。
// 把结果到达、改高、重算阴影、重画、事件派发分别计时，一次复现就能指认。
#include <windows.h>

#include <cstdio>
#include <cstdlib>

namespace lprobe {

inline bool on() noexcept
{
    static const bool value = [] {
        wchar_t buf[8] {};
        const DWORD n = ::GetEnvironmentVariableW(L"WINSHUNLITE_PROBE", buf, 8);
        return n > 0 && buf[0] != L'0';
    }();
    return value;
}

// 单独一次性的开关（验证用），例如 WINSHUNLITE_SHADOW_CHECK=1。
inline bool flag(const wchar_t* name) noexcept
{
    wchar_t buf[8] {};
    const DWORD n = ::GetEnvironmentVariableW(name, buf, 8);
    return n > 0 && buf[0] != L'0';
}

inline long long nowUs() noexcept
{
    static const long long freq = [] {
        LARGE_INTEGER f {};
        ::QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER c {};
    ::QueryPerformanceCounter(&c);
    return freq ? (c.QuadPart * 1000000LL / freq) : 0;
}

inline FILE* logFile()
{
    static FILE* file = [] {
        wchar_t dir[MAX_PATH] {};
        if (!::GetTempPathW(MAX_PATH, dir))
            return static_cast<FILE*>(nullptr);
        wchar_t path[MAX_PATH * 2] {};
        ::swprintf(path, MAX_PATH * 2, L"%swinshunlite-probe-%lu.log", dir, ::GetCurrentProcessId());
        FILE* opened = nullptr;
        // _wfopen_s instead of _wfopen: the plain one is deprecation-warned and
        // this is a diagnostic path, not a hot one.
        return _wfopen_s(&opened, path, L"a") == 0 ? opened : nullptr;
    }();
    return file;
}

inline void line(const char* tag, long long us, int arg, bool hex)
{
    if (FILE* f = logFile()) {
        if (arg >= 0)
            std::fprintf(f, "%8lldus  %s=%s%X\n", us, tag, hex ? "0x" : "", arg);
        else
            std::fprintf(f, "%8lldus  %s\n", us, tag);
        std::fflush(f);
    }
}

// 一段作用域：出作用域时超过 thresholdUs 才记一行。arg 供区分同类段落
// （结果条数、窗口消息号）。
class Scope {
public:
    explicit Scope(const char* tag, int arg = -1, long long thresholdUs = 5000, bool hex = false)
        : m_tag(tag), m_arg(arg), m_hex(hex), m_threshold(thresholdUs),
          m_start(on() ? nowUs() : 0)
    {
    }
    ~Scope()
    {
        if (!m_start)
            return;
        const long long spent = nowUs() - m_start;
        if (spent >= m_threshold)
            line(m_tag, spent, m_arg, m_hex);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    void arg(int value) noexcept { m_arg = value; }

private:
    const char* m_tag;
    int m_arg;
    bool m_hex;
    long long m_threshold;
    long long m_start;
};

} // namespace lprobe
