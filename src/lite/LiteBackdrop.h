#pragma once

#include <windows.h>

#include <vector>

// Real DWM window material for the lite box, layered on top of the baked
// screenshot backdrop (LiteWindow::sampleBackdrop). Four tiers, best first:
//
//   1. Win11 22621+: DWMWA_SYSTEMBACKDROP_TYPE = DWMSBT_TRANSIENTWINDOW
//      (Desktop Acrylic — blurs what is actually behind the window, unlike
//      Mica which mostly samples the wallpaper).
//   2. Win10 1803+ / Win11 21H2: SetWindowCompositionAttribute with
//      ACCENT_ENABLE_ACRYLICBLURBEHIND, resolved via GetProcAddress — no
//      new import library for it.
//   3. The baked screenshot material that already exists. Always kept as
//      the fallback; a real material is only ever a layer on top.
//   4. Solid #F5F5F7, when even the screenshot cannot be taken.
//
// Tiers 1 and 2 make the window's own pixels matter: the frame opts in to
// per-pixel alpha (DwmEnableBlurBehindWindow with a one-pixel region just
// outside the client area) and must paint premultiplied alpha. The paint
// side lives in LiteWindow.
namespace litebackdrop {

enum class Tier {
    None = 0,          // no real material; the baked path decides
    SystemBackdrop,    // tier 1: DWMWA_SYSTEMBACKDROP_TYPE
    AccentAcrylic,     // tier 2: SetWindowCompositionAttribute
};

// Version + environment probe: OS build via RtlGetVersion (GetVersionEx
// lies on Win10), remote session, DWM composition, transparency effects.
// Cheap; callers cache and re-run on the re-probe window messages.
Tier probeTier();

// Apply (or clear) the real material on `hwnd`. Works while the window is
// hidden. Returns the tier actually applied — possibly lower than asked
// when an attribute call fails, Tier::None when clearing or when every
// attempt failed.
Tier apply(HWND hwnd, Tier tier);

// The veil painted over the real material so body text keeps its contrast
// on any wallpaper. COLORREF (#FCFCFE, the theme's kBgGlass tint).
unsigned long tintColor();

// Alpha of the painted veil over the material, 0-255. Chosen against the
// worst case the spec pins down — body text #1F1D1D on a pure black
// backdrop: the veil must lift the effective background to >= 4.5:1, which
// needs alpha >= ~0x48; 0x80 keeps a wide margin (measured ~8:1) while
// leaving half the material visible so the frost actually reads.
constexpr int kVeilAlpha = 0x80;

// Capture a screen rect into a top-down 32bpp BGRA buffer, downsampled by
// `div` (1 = full resolution). Used by the launch self-check to compare
// what the window shows against what was behind it. False when the screen
// cannot be read (locked session, DRM-protected surface).
bool captureRegion(int x, int y, int w, int h, int div,
    std::vector<BYTE>& outBgra, int& outW, int& outH);

} // namespace litebackdrop
