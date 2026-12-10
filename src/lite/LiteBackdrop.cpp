#include "LiteBackdrop.h"

#include <dwmapi.h>
#include <winternl.h>

#include <algorithm>
#include <cstring>

namespace litebackdrop {

namespace {

// Values from the Windows 11 SDK, spelled out so older SDKs still build —
// the same convention as src/app/platform/WindowEffects.cpp.
constexpr DWORD kSystemBackdropType = 38; // DWMWA_SYSTEMBACKDROP_TYPE
constexpr DWORD kCornerPreference = 33;   // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr int kBackdropAcrylic = 3;       // DWMSBT_TRANSIENTWINDOW
constexpr int kBackdropNone = 1;          // DWMSBT_NONE
constexpr int kCornerRound = 2;           // DWMWCP_ROUND
constexpr int kCornerSquare = 1;          // DWMWCP_DONOTROUND
constexpr int kAccentAcrylic = 4;         // ACCENT_ENABLE_ACRYLICBLURBEHIND
constexpr int kAccentDisabled = 0;        // ACCENT_DISABLED
constexpr DWORD kAccentPolicy = 19;       // WCA_ACCENT_POLICY
constexpr int kBuildWin10_1803 = 17134;   // acrylic accent arrived in RS4
constexpr int kBuildWin11_22H2 = 22621;   // DWMWA_SYSTEMBACKDROP_TYPE

struct OsVersion {
    DWORD major = 0;
    DWORD minor = 0;
    DWORD build = 0;
};

// RtlGetVersion is the only version API that cannot be lied to by
// compatibility shims; GetVersionEx reports 6.2 on Windows 10+.
OsVersion osVersion()
{
    static const OsVersion v = [] {
        OsVersion out {};
        using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
        const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
        const auto fn = ntdll
            ? reinterpret_cast<RtlGetVersionFn>(::GetProcAddress(ntdll, "RtlGetVersion"))
            : nullptr;
        if (fn) {
            RTL_OSVERSIONINFOW info {sizeof info};
            if (fn(&info) == 0) {
                out.major = info.dwMajorVersion;
                out.minor = info.dwMinorVersion;
                out.build = info.dwBuildNumber;
            }
        }
        return out;
    }();
    return v;
}

bool remoteSession()
{
    return ::GetSystemMetrics(SM_REMOTESESSION) != 0;
}

bool dwmComposing()
{
    BOOL enabled = FALSE;
    return SUCCEEDED(::DwmIsCompositionEnabled(&enabled)) && enabled;
}

// Transparency effects on (Settings > Personalization > Colors) and no
// high-contrast theme — the same gate the main app uses for its backdrop.
bool materialsEnabled()
{
    HIGHCONTRASTW contrast {sizeof contrast};
    if (::SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof contrast, &contrast, 0)
        && (contrast.dwFlags & HCF_HIGHCONTRASTON))
        return false;
    DWORD transparency = 1;
    DWORD size = sizeof transparency;
    ::RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &transparency, &size);
    return transparency != 0;
}

using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, PVOID);

SetWindowCompositionAttributeFn compositionAttribute()
{
    static const auto fn = [] {
        const HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
        return user32
            ? reinterpret_cast<SetWindowCompositionAttributeFn>(
                  ::GetProcAddress(user32, "SetWindowCompositionAttribute"))
            : nullptr;
    }();
    return fn;
}

// Undocumented user32 structs; layout is stable since 1803.
struct AccentPolicy {
    int accentState;
    int accentFlags;
    COLORREF gradientColor; // 0xAABBGGRR
    int animationId;
};
struct CompositionAttribute {
    DWORD attribute;
    PVOID data;
    DWORD size;
};

// Opt the window into per-pixel alpha compositing: DWM only reads the alpha
// byte of the redirection surface after this call. The blur region is one
// pixel just outside the client area, so nothing is actually blurred — the
// call is the documented way to switch on alpha compositing without a blur
// region (a NULL or empty region darkens instead).
void optInAlpha(HWND hwnd)
{
    HRGN region = ::CreateRectRgn(0, 0, -1, -1);
    if (!region)
        return;
    DWM_BLURBEHIND bb {};
    bb.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
    bb.fEnable = TRUE;
    bb.hRgnBlur = region;
    ::DwmEnableBlurBehindWindow(hwnd, &bb);
    ::DeleteObject(region);
}

void optOutAlpha(HWND hwnd)
{
    DWM_BLURBEHIND bb {};
    bb.dwFlags = DWM_BB_ENABLE;
    bb.fEnable = FALSE;
    ::DwmEnableBlurBehindWindow(hwnd, &bb);
}

void setAccent(HWND hwnd, int state)
{
    const auto fn = compositionAttribute();
    if (!fn)
        return;
    AccentPolicy policy {};
    policy.accentState = state;
    policy.accentFlags = 0;
    // ABGR tint #FCFCFE at low strength: the acrylic supplies the frost and
    // the blur of whatever is behind; a heavy tint here would just paint the
    // window white and hide the material entirely.
    policy.gradientColor = state == kAccentDisabled ? 0 : 0x40FEFCFC;
    policy.animationId = 0;
    CompositionAttribute attr {};
    attr.attribute = kAccentPolicy;
    attr.data = &policy;
    attr.size = sizeof policy;
    fn(hwnd, &attr);
}

} // namespace

Tier probeTier()
{
    const OsVersion v = osVersion();
    if (v.major < 10 || v.build < kBuildWin10_1803)
        return Tier::None;
    // Dev hatch: WINSHUNLITE_MATERIAL_FORCE=1 skips the transparency switch so
    // the alpha paint path can be exercised on a machine that has it off.
    // Remote sessions and a dead DWM still refuse — those cannot work at all.
    wchar_t force[8] {};
    const bool forced = ::GetEnvironmentVariableW(L"WINSHUNLITE_MATERIAL_FORCE", force, 8) > 0;
    if (remoteSession() || !dwmComposing())
        return Tier::None;
    if (!forced && !materialsEnabled())
        return Tier::None;
    if (v.build >= kBuildWin11_22H2)
        return Tier::SystemBackdrop;
    if (compositionAttribute())
        return Tier::AccentAcrylic;
    return Tier::None;
}

Tier apply(HWND hwnd, Tier tier)
{
    if (!hwnd)
        return Tier::None;
    Tier applied = Tier::None;
    if (tier == Tier::SystemBackdrop) {
        int value = kBackdropAcrylic;
        if (SUCCEEDED(::DwmSetWindowAttribute(hwnd, kSystemBackdropType,
                &value, sizeof value))) {
            applied = Tier::SystemBackdrop;
            // System-rounded corners clip the material anti-aliased; our
            // SetWindowRgn stays as the outer silhouette either way.
            const int round = kCornerRound;
            ::DwmSetWindowAttribute(hwnd, kCornerPreference, &round, sizeof round);
        }
    }
    if (applied == Tier::None && tier != Tier::None && compositionAttribute()) {
        // The 22621+ attribute was rejected (policy, older DWM, a remote
        // session that slipped through): the accent path still works there.
        setAccent(hwnd, kAccentAcrylic);
        applied = Tier::AccentAcrylic;
    }
    if (applied != Tier::None) {
        optInAlpha(hwnd);
        // Refresh DWM's frame-activation state so the material follows the
        // window, the same nudge the main app's backdrops use.
        ::DefWindowProcW(hwnd, WM_NCACTIVATE,
            (::GetForegroundWindow() == hwnd
                || (::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE))
                ? TRUE : FALSE,
            static_cast<LPARAM>(-1));
    } else {
        int none = kBackdropNone;
        ::DwmSetWindowAttribute(hwnd, kSystemBackdropType, &none, sizeof none);
        const int square = kCornerSquare;
        ::DwmSetWindowAttribute(hwnd, kCornerPreference, &square, sizeof square);
        setAccent(hwnd, kAccentDisabled);
        optOutAlpha(hwnd);
    }
    return applied;
}

unsigned long tintColor()
{
    return 0x00FCFCFE; // #FCFCFE, the theme's kBgGlass tint
}

bool captureRegion(int x, int y, int w, int h, int div,
    std::vector<BYTE>& outBgra, int& outW, int& outH)
{
    if (w <= 0 || h <= 0)
        return false;
    div = std::max(1, div);
    const int sw = std::max(1, w / div);
    const int sh = std::max(1, h / div);
    HDC screen = ::GetDC(nullptr);
    if (!screen)
        return false;
    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = sw;
    bmi.bmiHeader.biHeight = -sh; // top-down BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = ::CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HDC mem = bmp ? ::CreateCompatibleDC(screen) : nullptr;
    bool ok = mem && bits;
    HGDIOBJ old = nullptr;
    if (ok) {
        old = ::SelectObject(mem, bmp);
        ::SetStretchBltMode(mem, HALFTONE);
        ::SetBrushOrgEx(mem, 0, 0, nullptr);
        // A locked session, a DRM surface or a remote desktop gives nothing
        // back; the caller treats that as "cannot verify".
        ok = ::StretchBlt(mem, 0, 0, sw, sh, screen, x, y, w, h, SRCCOPY) != FALSE;
    }
    if (ok) {
        outBgra.assign(static_cast<BYTE*>(bits),
            static_cast<BYTE*>(bits) + static_cast<size_t>(sw) * sh * 4);
        outW = sw;
        outH = sh;
    }
    if (old)
        ::SelectObject(mem, old);
    if (mem)
        ::DeleteDC(mem);
    if (bmp)
        ::DeleteObject(bmp);
    ::ReleaseDC(nullptr, screen);
    return ok;
}

} // namespace litebackdrop
