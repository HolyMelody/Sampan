// Micro-benchmark for the backdrop sample: same GDI calls the box makes at wake,
// timed warm. Not part of the product - a scratch probe to pick the cheap path.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <vector>

static double nowMs()
{
    static LARGE_INTEGER f {};
    static bool init = false;
    if (!init) {
        QueryPerformanceFrequency(&f);
        init = true;
    }
    LARGE_INTEGER t {};
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) * 1000.0 / double(f.QuadPart);
}

static void blurBox(BYTE* buf, int w, int h, int radius)
{
    if (radius < 1 || w < 2 || h < 2)
        return;
    std::vector<BYTE> tmp(size_t(w) * h * 4);
    const int win = radius * 2 + 1;
    for (int y = 0; y < h; ++y) {
        const BYTE* src = buf + size_t(y) * w * 4;
        BYTE* dst = tmp.data() + size_t(y) * w * 4;
        int sb = 0, sg = 0, sr = 0;
        for (int i = -radius; i <= radius; ++i) {
            const int x = std::clamp(i, 0, w - 1) * 4;
            sb += src[x]; sg += src[x + 1]; sr += src[x + 2];
        }
        for (int x = 0; x < w; ++x) {
            dst[x * 4] = BYTE((sb + win / 2) / win);
            dst[x * 4 + 1] = BYTE((sg + win / 2) / win);
            dst[x * 4 + 2] = BYTE((sr + win / 2) / win);
            dst[x * 4 + 3] = 255;
            const int add = std::clamp(x + radius + 1, 0, w - 1) * 4;
            const int sub = std::clamp(x - radius, 0, w - 1) * 4;
            sb += src[add] - src[sub];
            sg += src[add + 1] - src[sub + 1];
            sr += src[add + 2] - src[sub + 2];
        }
    }
    for (int x = 0; x < w; ++x) {
        int sb = 0, sg = 0, sr = 0;
        for (int i = -radius; i <= radius; ++i) {
            const BYTE* s = tmp.data() + (size_t(std::clamp(i, 0, h - 1)) * w + x) * 4;
            sb += s[0]; sg += s[1]; sr += s[2];
        }
        for (int y = 0; y < h; ++y) {
            BYTE* d = buf + (size_t(y) * w + x) * 4;
            d[0] = BYTE((sb + win / 2) / win);
            d[1] = BYTE((sg + win / 2) / win);
            d[2] = BYTE((sr + win / 2) / win);
            d[3] = 255;
            const BYTE* sa = tmp.data() + (size_t(std::clamp(y + radius + 1, 0, h - 1)) * w + x) * 4;
            const BYTE* ss = tmp.data() + (size_t(std::clamp(y - radius, 0, h - 1)) * w + x) * 4;
            sb += sa[0] - ss[0]; sg += sa[1] - ss[1]; sr += sa[2] - ss[2];
        }
    }
}

static void veil(BYTE* buf, int w, int h, int percent)
{
    for (size_t i = 0, n = size_t(w) * h; i < n; ++i) {
        BYTE* p = buf + i * 4;
        p[0] = BYTE(p[0] + (255 - p[0]) * percent / 100);
        p[1] = BYTE(p[1] + (255 - p[1]) * percent / 100);
        p[2] = BYTE(p[2] + (255 - p[2]) * percent / 100);
    }
}

struct Src {
    HDC dc;
    HBITMAP bmp;
    HGDIOBJ old;
    void* bits;
    int w, h;
};

static Src makeDib(HDC ref, int w, int h)
{
    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    Src s {};
    s.w = w;
    s.h = h;
    s.bmp = CreateDIBSection(ref, &bi, DIB_RGB_COLORS, &s.bits, nullptr, 0);
    s.dc = CreateCompatibleDC(ref);
    s.old = SelectObject(s.dc, s.bmp);
    return s;
}

// A: capture -> quarter -> blur -> halftone upscale (what the branch ships)
// B: capture -> full-res blur (single buffer, no rescale)
static double variantA(HDC screen, int x, int y, int w, int h, bool captureBlt, int radius)
{
    const double t0 = nowMs();
    Src shot = makeDib(screen, w, h);
    BitBlt(shot.dc, 0, 0, w, h, screen, x, y, SRCCOPY | (captureBlt ? CAPTUREBLT : 0));
    const int sw = (std::max)(1, w / 4);
    const int sh = (std::max)(1, h / 4);
    Src small = makeDib(screen, sw, sh);
    SetStretchBltMode(small.dc, HALFTONE);
    SetBrushOrgEx(small.dc, 0, 0, nullptr);
    StretchBlt(small.dc, 0, 0, sw, sh, shot.dc, 0, 0, w, h, SRCCOPY);
    blurBox((BYTE*)small.bits, sw, sh, radius);
    blurBox((BYTE*)small.bits, sw, sh, radius);
    veil((BYTE*)small.bits, sw, sh, 72);
    Src out = makeDib(screen, w, h);
    SetStretchBltMode(out.dc, HALFTONE);
    SetBrushOrgEx(out.dc, 0, 0, nullptr);
    StretchBlt(out.dc, 0, 0, w, h, small.dc, 0, 0, sw, sh, SRCCOPY);
    const double t1 = nowMs();
    SelectObject(out.dc, out.old); DeleteObject(out.bmp); DeleteDC(out.dc);
    SelectObject(small.dc, small.old); DeleteObject(small.bmp); DeleteDC(small.dc);
    SelectObject(shot.dc, shot.old); DeleteObject(shot.bmp); DeleteDC(shot.dc);
    return t1 - t0;
}

static double variantB(HDC screen, int x, int y, int w, int h, int radius)
{
    const double t0 = nowMs();
    Src s = makeDib(screen, w, h);
    BitBlt(s.dc, 0, 0, w, h, screen, x, y, SRCCOPY);
    blurBox((BYTE*)s.bits, w, h, radius);
    blurBox((BYTE*)s.bits, w, h, radius);
    veil((BYTE*)s.bits, w, h, 72);
    const double t1 = nowMs();
    SelectObject(s.dc, s.old); DeleteObject(s.bmp); DeleteDC(s.dc);
    return t1 - t0;
}

int main()
{
    const int w = 1080, h = 900; // 720x600 logical at 150 %
    const int x = 200, y = 150;
    HDC screen = GetDC(nullptr);
    HWND desktop = GetDesktopWindow();
    HDC deskDc = GetDC(desktop);
    if (!screen || !deskDc) {
        printf("no dc\n");
        return 1;
    }

    for (int rep = 0; rep < 3; ++rep) {
        // 1: window-station DC (what GetDC(NULL) returns)
        Src a = makeDib(screen, w, h);
        double t = nowMs();
        BitBlt(a.dc, 0, 0, w, h, screen, x, y, SRCCOPY);
        const double v1 = nowMs() - t;

        // 2: the desktop window's DC
        Src b = makeDib(deskDc, w, h);
        t = nowMs();
        BitBlt(b.dc, 0, 0, w, h, deskDc, x, y, SRCCOPY);
        const double v2 = nowMs() - t;

        // 3: capture and quarter in one call, straight into the small buffer
        Src c = makeDib(screen, (std::max)(1, w / 4), (std::max)(1, h / 4));
        t = nowMs();
        SetStretchBltMode(c.dc, HALFTONE);
        SetBrushOrgEx(c.dc, 0, 0, nullptr);
        StretchBlt(c.dc, 0, 0, c.w, c.h, screen, x, y, w, h, SRCCOPY);
        const double v3 = nowMs() - t;

        // 4: same, but the plain (fast) stretch mode
        Src d = makeDib(screen, (std::max)(1, w / 4), (std::max)(1, h / 4));
        t = nowMs();
        SetStretchBltMode(d.dc, COLORONCOLOR);
        StretchBlt(d.dc, 0, 0, d.w, d.h, screen, x, y, w, h, SRCCOPY);
        const double v4 = nowMs() - t;

        printf("rep %d | BitBlt(screen) %.2f | BitBlt(desktop) %.2f | stretch>>quarter(HALFTONE) %.2f | stretch>>quarter(COLORONCOLOR) %.2f\n",
            rep, v1, v2, v3, v4);
        fflush(stdout);

        SelectObject(a.dc, a.old); DeleteObject(a.bmp); DeleteDC(a.dc);
        SelectObject(b.dc, b.old); DeleteObject(b.bmp); DeleteDC(b.dc);
        SelectObject(c.dc, c.old); DeleteObject(c.bmp); DeleteDC(c.dc);
        SelectObject(d.dc, d.old); DeleteObject(d.bmp); DeleteDC(d.dc);
    }
    ReleaseDC(desktop, deskDc);
    ReleaseDC(nullptr, screen);
    return 0;
}
