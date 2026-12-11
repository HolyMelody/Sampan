#pragma once

// Instance identity.
//
// Shipped behaviour: one box per user session — the mutex is
// "WinShunLite.SingleInstance.v1" and the CLI pipe is "\\.\pipe\WinShunLite",
// both unscoped, so an installed copy and a build in progress would fight over
// the hotkey, the pipe and the single-instance lock.
//
// SAMPAN_INSTANCE=<tag> appends ".tag" to both names, which lets a
// development build run beside the installed one. Unset (the default) is
// byte-for-byte the old names.

#include <cstdlib>
#include <string>

namespace lite_instance {

inline const std::wstring& tag()
{
    static const std::wstring value = [] {
        // _dupenv_s, not getenv: the CRT marks getenv deprecated and the build
        // is warning-free otherwise.
        char* raw = nullptr;
        size_t len = 0;
        if (_dupenv_s(&raw, &len, "SAMPAN_INSTANCE") != 0 || !raw)
            return std::wstring();
        std::wstring out;
        for (const char* p = raw; *p && out.size() < 32; ++p) {
            const unsigned char c = static_cast<unsigned char>(*p);
            // Keep it a valid object name: no separators, no spaces, ASCII only.
            if (c <= 0x20 || c > 0x7E || c == '\\' || c == '/')
                continue;
            out.push_back(static_cast<wchar_t>(c));
        }
        std::free(raw);
        if (out.empty())
            return std::wstring();
        return out.insert(0, L"."); // ".dev"
    }();
    return value;
}

inline std::wstring mutexName()
{
    return L"Sampan" + tag() + L".SingleInstance.v1";
}

// The frame window's class, shared so a second launch can find it.
inline constexpr wchar_t kFrameClass[] = L"SampanFrame";

inline std::wstring pipeName()
{
    return L"\\\\.\\pipe\\Sampan" + tag();
}

} // namespace lite_instance
