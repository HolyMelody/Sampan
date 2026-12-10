#include "LiteWindow.h"

#include <windowsx.h>
#include <commctrl.h>

#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <list>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include <QStringList>

namespace {

constexpr wchar_t kFrameClass[] = L"WinShunLiteFrame";
constexpr wchar_t kResultsClass[] = L"WinShunLiteResults";
constexpr wchar_t kShadowClass[] = L"WinShunLiteShadow";
constexpr UINT_PTR kEditSubclassId = 1;
constexpr UINT_PTR kDebounceTimer = 2;
constexpr UINT_PTR kForegroundTimer = 3;
constexpr UINT kShowMessage = WM_APP + 1;
constexpr UINT kTrayMessage = WM_APP + 2;
constexpr UINT kDebounceMs = 80;

// Metrics and colors come from LiteTheme.h (namespace ltheme): the Apple-style
// light palette, 12px window corners, generous padding. All sizes are 96-DPI
// logical pixels scaled through px().

int px(int v, UINT dpi) { return static_cast<int>((static_cast<long long>(v) * dpi + 48) / 96); }

// The "?"-prefixed help page: two cards drawn in the results area. Content is
// static — it is rendered only while the query starts with '?' or '？'.
struct HelpItem {
    const wchar_t* key;
    const wchar_t* text;
};
struct HelpSection {
    const wchar_t* title;
    std::vector<HelpItem> items;
};
const std::vector<HelpSection>& helpSections()
{
    static const std::vector<HelpSection> sections = {
        {L"快捷键", {
            {L"Enter", L"打开文件 / 运行程序"},
            {L"Ctrl+Enter", L"在文件夹中显示"},
            {L"Ctrl+T", L"所在文件夹打开终端"},
            {L"Ctrl+D", L"移入回收站（需确认）"},
            {L"Ctrl+C", L"复制路径"},
            {L"F2 / Ctrl+E", L"内容搜索开关"},
            {L"Ctrl+Tab", L"切换排序方式"},
            {L"Esc", L"关闭窗口"},
        }},
        {L"搜索技巧", {
            {L"直接输入", L"按名称搜索，支持拼音与简拼"},
            {L"关键字/类型", L"如 report/pdf 只找 PDF"},
            {L"内容模式", L"F2 后按文件内容搜索"},
            {L"?", L"本帮助页 · 继续输入即返回搜索"},
        }},
    };
    return sections;
}
// Logical-px card body: 12 pad + 26 title + n*24 rows + 12 pad.
int helpCardHeight(const HelpSection& s) { return 50 + 24 * static_cast<int>(s.items.size()); }
int helpContentHeight(UINT dpi)
{
    const auto& secs = helpSections();
    int h = px(4, dpi);
    for (size_t i = 0; i < secs.size(); ++i) {
        h += px(helpCardHeight(secs[i]), dpi);
        if (i + 1 < secs.size())
            h += px(10, dpi);
    }
    return h;
}

// QString::utf16() is const ushort*; the W APIs want wchar_t* (same 16 bits).
LPCWSTR u16(const QString& s) { return reinterpret_cast<LPCWSTR>(s.utf16()); }

struct HotkeySpec {
    UINT mods = 0;
    UINT vk = 0;
};

UINT namedVk(const QString& name)
{
    static const std::pair<const wchar_t*, UINT> kNamed[] = {
        {L"space", VK_SPACE}, {L"enter", VK_RETURN}, {L"return", VK_RETURN}, {L"esc", VK_ESCAPE},
        {L"escape", VK_ESCAPE}, {L"tab", VK_TAB}, {L"backspace", VK_BACK}, {L"delete", VK_DELETE},
        {L"del", VK_DELETE}, {L"insert", VK_INSERT}, {L"ins", VK_INSERT}, {L"home", VK_HOME},
        {L"end", VK_END}, {L"prior", VK_PRIOR}, {L"next", VK_NEXT}, {L"pgup", VK_PRIOR},
        {L"pgdn", VK_NEXT}, {L"up", VK_UP}, {L"down", VK_DOWN}, {L"left", VK_LEFT}, {L"right", VK_RIGHT},
        {L"plus", VK_ADD}, {L"add", VK_ADD}, {L"minus", VK_SUBTRACT}, {L"multiply", VK_MULTIPLY},
        {L"divide", VK_DIVIDE}, {L"oem_3", VK_OEM_3}, {L"`", VK_OEM_3}, {L"[", VK_OEM_4}, {L"]", VK_OEM_6},
        {L";", VK_OEM_1}, {L"'", VK_OEM_7}, {L",", VK_OEM_COMMA}, {L".", VK_OEM_PERIOD}, {L"/", VK_OEM_2},
        {L"\\", VK_OEM_5}, {L"scrolllock", VK_SCROLL}, {L"scroll", VK_SCROLL},
        {L"pause", VK_PAUSE}, {L"break", VK_PAUSE}, {L"menu", VK_APPS},
        {L"apps", VK_APPS}, {L"application", VK_APPS}, {L"capslock", VK_CAPITAL},
        {L"caps", VK_CAPITAL}, {L"printscreen", VK_SNAPSHOT}, {L"prtsc", VK_SNAPSHOT},
    };
    const std::wstring w = name.toStdWString();
    std::wstring lower = w;
    for (wchar_t& c : lower)
        c = static_cast<wchar_t>(std::towlower(c));
    if (lower.size() == 1) {
        const wchar_t c = lower.front();
        if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9'))
            return static_cast<UINT>(VkKeyScanW(c)) & 0xFF;
        return 0;
    }
    if (lower.size() >= 2 && lower[0] == L'f') {
        int n = 0;
        bool digits = true;
        for (std::size_t i = 1; i < lower.size(); ++i) {
            if (lower[i] < L'0' || lower[i] > L'9') {
                digits = false;
                break;
            }
            n = n * 10 + (lower[i] - L'0');
        }
        if (digits && n >= 1 && n <= 24)
            return VK_F1 + n - 1;
    }
    for (const auto& [n, vk] : kNamed)
        if (lower == n)
            return vk;
    return 0;
}

bool parseHotkey(const QString& spec, HotkeySpec& out)
{
    QStringList parts = spec.split(u'+', Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return false;
    const QString key = parts.takeLast().trimmed();
    const UINT vk = namedVk(key);
    if (!vk)
        return false;
    UINT mods = MOD_NOREPEAT;
    for (const QString& p : parts) {
        const QString m = p.trimmed();
        if (m.compare(u"ctrl", Qt::CaseInsensitive) == 0 || m.compare(u"control", Qt::CaseInsensitive) == 0)
            mods |= MOD_CONTROL;
        else if (m.compare(u"alt", Qt::CaseInsensitive) == 0)
            mods |= MOD_ALT;
        else if (m.compare(u"shift", Qt::CaseInsensitive) == 0)
            mods |= MOD_SHIFT;
        else if (m.compare(u"win", Qt::CaseInsensitive) == 0 || m.compare(u"meta", Qt::CaseInsensitive) == 0)
            mods |= MOD_WIN;
        else
            return false;
    }
    out.mods = mods;
    out.vk = vk;
    return true;
}

QString parentPath(const QString& path)
{
    const int cut = path.lastIndexOf(u'\\');
    return cut > 0 ? path.left(cut) : path;
}

// GDI painting straight into the window DC flickers when results stream in;
// draw into a memory DC once and BitBlt — one present per WM_PAINT.
template <typename Draw>
void paintBuffered(HWND hwnd, Draw&& draw)
{
    PAINTSTRUCT ps;
    HDC dc = ::BeginPaint(hwnd, &ps);
    RECT rc {};
    ::GetClientRect(hwnd, &rc);
    HDC mem = ::CreateCompatibleDC(dc);
    HBITMAP bmp = ::CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ old = ::SelectObject(mem, bmp);
    draw(mem, rc);
    ::BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    ::SelectObject(mem, old);
    ::DeleteObject(bmp);
    ::DeleteDC(mem);
    ::EndPaint(hwnd, &ps);
}

class IconCache {
public:
    // Bounded LRU: every distinct real path used to add an HICON forever —
    // hours of searching piled up thousands. 512 covers any visible page
    // many times over; older entries are destroyed and re-fetched lazily.
    static constexpr std::size_t kMaxIcons = 512;

    struct Entry {
        HICON icon = nullptr;
        std::list<std::wstring>::iterator lru;
    };

    HICON get(const ws::SearchResult& r, bool content)
    {
        const QString key = iconKey(r, content);
        {
            std::lock_guard lock(m_mutex);
            auto it = m_icons.find(key.toStdWString());
            if (it != m_icons.end()) {
                m_lru.splice(m_lru.end(), m_lru, it->second.lru);
                return it->second.icon;
            }
        }
        // Extension-keyed icons only: SHGetFileInfo with USEFILEATTRIBUTES
        // resolves in memory — no disk, no antivirus, safe inside WM_PAINT.
        // Real per-file icons (exe/lnk) were dropped on purpose: they needed
        // disk access, got blank past the prefetch cap, and cost a whole
        // background pipeline to half-work.
        const QString name = r.name.isEmpty() ? r.path : r.name;
        const bool isDir = r.isDir;
        const QString ext = isDir ? QString() : name.mid(name.lastIndexOf(u'.') + 1).toLower();
        const QString probe = isDir ? QStringLiteral("folder")
            : (ext.isEmpty() ? QStringLiteral("noext") : QStringLiteral("x.") + ext);
        const DWORD attr = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        SHFILEINFOW sfi {};
        const HICON icon = reinterpret_cast<HICON>(::SHGetFileInfoW(u16(probe), attr, &sfi,
            sizeof sfi, SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES));
        std::lock_guard lock(m_mutex);
        // Another thread may have filled the same key while we looked it up.
        auto [it, inserted] = m_icons.try_emplace(key.toStdWString());
        if (!inserted) {
            if (icon)
                ::DestroyIcon(icon);
            m_lru.splice(m_lru.end(), m_lru, it->second.lru);
            return it->second.icon;
        }
        it->second.icon = icon;
        it->second.lru = m_lru.insert(m_lru.end(), it->first);
        evictLocked();
        return icon;
    }

    ~IconCache()
    {
        for (auto& [k, e] : m_icons)
            if (e.icon)
                ::DestroyIcon(e.icon);
    }

private:
    // m_mutex held. Front of m_lru is the oldest entry.
    void evictLocked()
    {
        while (m_icons.size() > kMaxIcons) {
            const std::wstring& key = m_lru.front();
            auto it = m_icons.find(key);
            if (it != m_icons.end() && it->second.icon)
                ::DestroyIcon(it->second.icon);
            if (it != m_icons.end())
                m_icons.erase(it);
            m_lru.pop_front();
        }
    }

    static QString iconKey(const ws::SearchResult& r, bool content)
    {
        Q_UNUSED(content);
        if (r.isDir)
            return QStringLiteral("~dir");
        const QString name = r.name.isEmpty() ? r.path : r.name;
        const QString ext = name.mid(name.lastIndexOf(u'.') + 1).toLower();
        return ext.isEmpty() ? QStringLiteral("~noext") : u'~' + ext;
    }

    std::unordered_map<std::wstring, Entry> m_icons;
    std::list<std::wstring> m_lru; // front = oldest; mirrors m_icons keys
    std::mutex m_mutex;
};

IconCache& iconCache()
{
    static IconCache cache;
    return cache;
}

// "Double<X>": two quick taps of a key summon the box, the WPS/文心 trick.
// RegisterHotKey cannot express it, so a low-level keyboard hook watches
// press/release pairs instead. X is a key name ("DoubleF9", "DoubleScrollLock")
// or a modifier ("DoubleCtrl", "DoubleShift", "DoubleAlt", "DoubleWin"), which
// matches either side. One instance only, so a file-static target suffices.
LiteWindow* g_doubleTapTarget = nullptr;
UINT g_doubleTapVk = 0;      // VK_CONTROL/SHIFT/MENU/WIN match both sides
bool g_doubleTapModifier = false;
bool g_tapKeyHeld = false;
DWORD g_lastTapKeyUp = 0;
constexpr DWORD kDoubleTapMs = 350;

bool isDoubleTapKey(DWORD vk)
{
    if (!g_doubleTapModifier)
        return vk == g_doubleTapVk;
    switch (g_doubleTapVk) {
    case VK_CONTROL: return vk == VK_LCONTROL || vk == VK_RCONTROL;
    case VK_SHIFT:   return vk == VK_LSHIFT || vk == VK_RSHIFT;
    case VK_MENU:    return vk == VK_LMENU || vk == VK_RMENU;
    case VK_LWIN:    return vk == VK_LWIN || vk == VK_RWIN;
    default:         return false;
    }
}

LRESULT CALLBACK lowLevelKeyboardProc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION && g_doubleTapTarget && g_doubleTapVk) {
        const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        if (isDoubleTapKey(k->vkCode)) {
            const DWORD now = ::GetTickCount();
            if (wp == WM_KEYDOWN) {
                if (!g_tapKeyHeld) {
                    if (g_lastTapKeyUp && now - g_lastTapKeyUp <= kDoubleTapMs
                        && g_doubleTapTarget->hwnd())
                        ::PostMessageW(g_doubleTapTarget->hwnd(), kShowMessage, 0, 0);
                    g_tapKeyHeld = true;
                }
            } else if (wp == WM_KEYUP && g_tapKeyHeld) {
                g_tapKeyHeld = false;
                g_lastTapKeyUp = now;
            }
        }
    }
    return ::CallNextHookEx(nullptr, code, wp, lp);
}

} // namespace

LiteWindow::LiteWindow() = default;

LiteWindow::~LiteWindow()
{
    if (m_kbHook) {
        ::UnhookWindowsHookEx(m_kbHook);
        g_doubleTapTarget = nullptr;
        g_doubleTapVk = 0;
    }
    if (m_hotkeyRegistered)
        ::UnregisterHotKey(m_frame, m_hotkeyId);
    if (m_fontTitle)
        ::DeleteObject(m_fontTitle);
    if (m_fontName)
        ::DeleteObject(m_fontName);
    if (m_fontSub)
        ::DeleteObject(m_fontSub);
    if (m_fontStatus)
        ::DeleteObject(m_fontStatus);
    if (m_brushBg)
        ::DeleteObject(m_brushBg);
    if (m_brushEdit)
        ::DeleteObject(m_brushEdit);
    if (m_brushSel)
        ::DeleteObject(m_brushSel);
    if (m_brushHover)
        ::DeleteObject(m_brushHover);
    if (m_shadow)
        ::DestroyWindow(m_shadow);
    destroyTrayIcon();
}

bool LiteWindow::create()
{
    WNDCLASSEXW frame {};
    frame.cbSize = sizeof frame;
    frame.style = CS_HREDRAW | CS_VREDRAW;
    frame.lpfnWndProc = &LiteWindow::frameProc;
    frame.hInstance = GetModuleHandleW(nullptr);
    frame.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    frame.hbrBackground = CreateSolidBrush(ltheme::kBg);
    frame.lpszClassName = kFrameClass;
    if (!RegisterClassExW(&frame) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    WNDCLASSEXW results {};
    results.cbSize = sizeof results;
    results.style = CS_HREDRAW | CS_VREDRAW;
    results.lpfnWndProc = &LiteWindow::resultsProc;
    results.hInstance = frame.hInstance;
    results.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    results.lpszClassName = kResultsClass;
    if (!RegisterClassExW(&results) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    // The drop shadow is a separate layered window: WS_EX_TRANSPARENT makes it
    // click-through, WS_EX_NOACTIVATE keeps it from stealing focus, and
    // UpdateLayeredWindow supplies the per-pixel alpha (see updateShadow()).
    WNDCLASSEXW shadow {};
    shadow.cbSize = sizeof shadow;
    shadow.lpfnWndProc = DefWindowProcW;
    shadow.hInstance = frame.hInstance;
    shadow.lpszClassName = kShadowClass;
    if (!RegisterClassExW(&shadow) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    m_frame = ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kFrameClass, L"WinShunLite",
        WS_POPUP | WS_CLIPCHILDREN, 0, 0, ltheme::kWindowWidth, 460,
        nullptr, nullptr, frame.hInstance, nullptr);
    if (!m_frame)
        return false;
    ::SetWindowLongPtrW(m_frame, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    // NOTE: DwmExtendFrameIntoClientArea(-1) made the whole window glass on Win10
    // and broke input — do not re-add without the ULW repaint path.
    m_dpi = ::GetDpiForWindow(m_frame);

    m_edit = ::CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_LEFT,
        0, 0, 10, 10, m_frame, reinterpret_cast<HMENU>(static_cast<INT_PTR>(1001)),
        frame.hInstance, nullptr);
    if (!m_edit)
        return false;
    ::SetWindowLongPtrW(m_edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    ::SetWindowSubclass(m_edit, &LiteWindow::editProc, kEditSubclassId, 0);

    m_results = ::CreateWindowExW(0, kResultsClass, L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 10, 10, m_frame,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(1002)), frame.hInstance, nullptr);
    if (!m_results)
        return false;
    ::SetWindowLongPtrW(m_results, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    m_shadow = ::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        kShadowClass, L"", WS_POPUP, 0, 0, 10, 10,
        nullptr, nullptr, frame.hInstance, nullptr);

    m_brushBg = ::CreateSolidBrush(ltheme::kBg);
    m_brushEdit = ::CreateSolidBrush(ltheme::kEditBg);
    m_brushSel = ::CreateSolidBrush(ltheme::kRowSelected);
    m_brushHover = ::CreateSolidBrush(ltheme::kRowHover);
    layout();
    fitWindowHeight();
    createTrayIcon();
    return true;
}

void LiteWindow::createTrayIcon()
{
    // The resident box is invisible 99% of the time; a tray icon is the only
    // proof it is alive — and the only way to quit it without the hotkey.
    // Reuses the frame window for callbacks, so a dead UI thread means a dead
    // tray too; that is what the hang watchdog's auto-hide is for.
    wchar_t exePath[MAX_PATH] {};
    ::GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    HICON icon = ::ExtractIconW(nullptr, exePath, 0);
    if (!icon || icon == reinterpret_cast<HICON>(1) || icon == reinterpret_cast<HICON>(2))
        icon = ::LoadIconW(nullptr, IDI_APPLICATION);
    m_tray = NOTIFYICONDATAW {};
    m_tray.cbSize = sizeof m_tray;
    m_tray.hWnd = m_frame;
    m_tray.uID = 1;
    m_tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_tray.uCallbackMessage = kTrayMessage;
    m_tray.hIcon = icon;
    wcscpy_s(m_tray.szTip, L"WinShunLite — Ctrl+F9 呼出");
    ::Shell_NotifyIconW(NIM_ADD, &m_tray);
}

void LiteWindow::destroyTrayIcon()
{
    if (m_tray.hWnd)
        ::Shell_NotifyIconW(NIM_DELETE, &m_tray);
}

void LiteWindow::showTrayMenu()
{
    HMENU menu = ::CreatePopupMenu();
    if (!menu)
        return;
    ::AppendMenuW(menu, MF_STRING, 1, L"显示搜索框");
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING, 2, L"退出 WinShunLite");
    POINT pt {};
    ::GetCursorPos(&pt);
    ::SetForegroundWindow(m_frame); // TrackPopupMenu needs an active window
    const int cmd = ::TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, m_frame, nullptr);
    ::DestroyMenu(menu);
    if (cmd == 1) {
        show();
    } else if (cmd == 2 && onQuit) {
        onQuit();
    }
}

void LiteWindow::layout()
{
    if (!m_frame)
        return;
    RECT rc {};
    ::GetClientRect(m_frame, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int inputH = px(ltheme::kInputHeight, m_dpi);
    const int statusH = px(ltheme::kStatusHeight, m_dpi);
    const int padx = px(ltheme::kWindowPadX, m_dpi);
    const int pady = px(ltheme::kWindowPadY, m_dpi);
    const int gap = px(ltheme::kGap, m_dpi);
    ::MoveWindow(m_edit, padx, pady, w - padx * 2, inputH, TRUE);
    ::MoveWindow(m_results, padx, pady + inputH + gap, w - padx * 2,
        h - pady * 2 - inputH - statusH - gap, TRUE);
    // Fonts follow the dpi: input/title, result names, sub-lines, status strip.
    if (m_fontTitle)
        ::DeleteObject(m_fontTitle);
    if (m_fontName)
        ::DeleteObject(m_fontName);
    if (m_fontSub)
        ::DeleteObject(m_fontSub);
    if (m_fontStatus)
        ::DeleteObject(m_fontStatus);
    const wchar_t* face = ltheme::kFontFamily;
    m_fontTitle = ::CreateFontW(-px(ltheme::kTitleSize, m_dpi), 0, 0, 0, ltheme::kTitleWeight,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    m_fontName = ::CreateFontW(-px(ltheme::kNameSize, m_dpi), 0, 0, 0, ltheme::kNameWeight,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    m_fontSub = ::CreateFontW(-px(ltheme::kPathSize, m_dpi), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    m_fontStatus = ::CreateFontW(-px(ltheme::kStatusSize, m_dpi), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    ::SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(m_fontTitle), TRUE);
    applyRoundRegion();
    updateShadow();
}

void LiteWindow::applyRoundRegion()
{
    if (!m_frame)
        return;
    RECT rc {};
    ::GetClientRect(m_frame, &rc);
    const int d = px(ltheme::kCornerRadius, m_dpi) * 2;
    // SetWindowRgn takes ownership of the region. Aliased (no anti-aliasing)
    // corners are the accepted Win10 trade-off; child controls stay inside
    // the silhouette because padx/pady >= the corner radius.
    ::SetWindowRgn(m_frame, ::CreateRoundRectRgn(0, 0, rc.right + 1, rc.bottom + 1, d, d), TRUE);
}

void LiteWindow::fitWindowHeight()
{
    if (!m_frame)
        return;
    const int chrome = px(ltheme::kWindowPadY * 2 + ltheme::kInputHeight
        + ltheme::kStatusHeight + ltheme::kGap, m_dpi);
    const int maxResults = std::max(1, px(ltheme::kWindowMaxHeight, m_dpi) - chrome);
    const int minResults = px(140, m_dpi); // enough room for the empty-state hint
    int content = 0;
    if (m_helpMode) {
        content = helpContentHeight(m_dpi);
    } else {
        for (const Row& r : m_rows) {
            content += rowHeight(r);
            if (content >= maxResults) {
                content = maxResults;
                break;
            }
        }
    }
    const int h = chrome + std::max(minResults, std::min(content, maxResults));
    RECT wr {};
    ::GetWindowRect(m_frame, &wr);
    const int w = wr.right - wr.left;
    const int current = wr.bottom - wr.top;
    // Per-keystroke result churn must not make the window breathe: only
    // resize on a change of at least one full row (or when results appear
    // or vanish entirely, which changes what the strip is for).
    const int oneRow = px(ltheme::kRowHeight, m_dpi);
    const bool edge = (m_rows.isEmpty()) != (current <= chrome + minResults + oneRow);
    if (std::abs(h - current) >= oneRow || (m_rows.isEmpty() && h != current) || edge) {
        if (h != current)
            ::SetWindowPos(m_frame, nullptr, wr.left, wr.top, w, h,
                SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void LiteWindow::updateShadow()
{
    if (!m_shadow)
        return;
    if (!m_frame || !::IsWindowVisible(m_frame)) {
        ::ShowWindow(m_shadow, SW_HIDE);
        return;
    }
    RECT wr {};
    ::GetWindowRect(m_frame, &wr);
    const int w = wr.right - wr.left;
    const int h = wr.bottom - wr.top;
    const int margin = px(ltheme::kShadowBlur, m_dpi) + px(4, m_dpi);
    const int offset = px(ltheme::kShadowOffsetY, m_dpi);
    const int sw = w + margin * 2;
    const int sh = h + margin * 2;
    const int sx = wr.left - margin;
    const int sy = wr.top - margin + offset;
    // Skip only when the shadow is already shown at this exact geometry —
    // a hidden shadow must fall through and be re-presented.
    if (::IsWindowVisible(m_shadow) && sw == m_shadowW && sh == m_shadowH
        && sx == m_shadowX && sy == m_shadowY)
        return;

    // Per-pixel alpha bitmap: black silhouette of the rounded window, alpha
    // falling off smoothly with distance from the edge. Black means the RGB
    // channels are zero, so the premultiplied-alpha requirement of
    // UpdateLayeredWindow is trivially satisfied.
    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = sw;
    bmi.bmiHeader.biHeight = -sh; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = ::CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        if (bmp)
            ::DeleteObject(bmp);
        return;
    }
    auto* pxls = static_cast<BYTE*>(bits);

    // The window rect inside the canvas: the canvas is shifted down by
    // `offset`, so the object sits `offset` px above center — the shadow
    // visually hangs below the window like a real drop shadow.
    // float, not double: this loop runs ~500k times per resize and double
    // precision buys nothing a shadow alpha channel can show.
    const float cx = margin + w / 2.0f;
    const float cy = margin - offset + h / 2.0f;
    const float hw = w / 2.0f;
    const float hh = h / 2.0f;
    const float radius = std::min<float>(px(ltheme::kCornerRadius, m_dpi), std::min(hw, hh));
    const float peak = static_cast<float>((ltheme::kShadowColor >> 24) & 0xFF) / 255.0f;
    const float fade = static_cast<float>(margin);

    for (int y = 0; y < sh; ++y) {
        BYTE* row = pxls + static_cast<size_t>(y) * sw * 4;
        const float py = std::fabs(y + 0.5f - cy) - (hh - radius);
        for (int x = 0; x < sw; ++x) {
            const float qx = std::fabs(x + 0.5f - cx) - (hw - radius);
            const float ox = std::max(qx, 0.0f);
            const float oy = std::max(py, 0.0f);
            const float d = std::sqrt(ox * ox + oy * oy)
                + std::min(std::max(qx, py), 0.0f) - radius;
            float t = 1.0f - d / fade;
            t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
            const float a = peak * t * t * (3.0f - 2.0f * t); // smoothstep falloff
            row[x * 4 + 0] = 0;
            row[x * 4 + 1] = 0;
            row[x * 4 + 2] = 0;
            row[x * 4 + 3] = static_cast<BYTE>(a * 255.0f + 0.5f);
        }
    }

    HDC scr = ::GetDC(nullptr);
    HDC mem = ::CreateCompatibleDC(scr);
    HGDIOBJ old = ::SelectObject(mem, bmp);
    POINT dst {sx, sy};
    POINT src {0, 0};
    SIZE sz {sw, sh};
    BLENDFUNCTION bf {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    ::ShowWindow(m_shadow, SW_SHOWNOACTIVATE);
    ::UpdateLayeredWindow(m_shadow, scr, &dst, &sz, mem, &src, 0, &bf, ULW_ALPHA);
    // Sit directly below the frame in z-order (both are topmost).
    ::SetWindowPos(m_shadow, m_frame, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    ::SelectObject(mem, old);
    ::DeleteDC(mem);
    ::DeleteObject(bmp);
    ::ReleaseDC(nullptr, scr);
    m_shadowW = sw;
    m_shadowH = sh;
    m_shadowX = sx;
    m_shadowY = sy;
}

void LiteWindow::show(const QString& query)
{
    if (!m_frame)
        return;
    m_everActive = false;
    m_fgRetries = 0;
    m_shownTick = ::GetTickCount();
    if (!query.isNull())
        setQuery(query);
    // Top center of the monitor the frame is on.
    HMONITOR monitor = ::MonitorFromWindow(m_frame, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi {sizeof mi};
    ::GetMonitorInfoW(monitor, &mi);
    RECT wr {};
    ::GetWindowRect(m_frame, &wr);
    const int w = wr.right - wr.left;
    const int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
    const int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top) / 8;
    ::SetWindowPos(m_frame, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    ::ShowWindow(m_frame, SW_SHOW);
    updateShadow(); // position + reveal the drop shadow under the frame
    // Take the foreground like a launcher does: plain SetForegroundWindow is
    // refused for a process that does not own the foreground, leaving the box
    // visible but inactive — untypable, and hidden by the next deactivate.
    // Attaching to the foreground thread's input queue gets us the right.
    const HWND fg = ::GetForegroundWindow();
    const DWORD fgThread = fg ? ::GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD myThread = ::GetCurrentThreadId();
    const bool attached = fgThread && fgThread != myThread
        && ::AttachThreadInput(myThread, fgThread, TRUE);
    // A synthesized ALT tap counts as recent user input, which is what
    // Windows actually checks before granting SetForegroundWindow rights.
    // SendInput is the supported injection API (keybd_event is legacy).
    INPUT alt[2] {};
    alt[0].type = INPUT_KEYBOARD;
    alt[0].ki.wVk = VK_MENU;
    alt[1].type = INPUT_KEYBOARD;
    alt[1].ki.wVk = VK_MENU;
    alt[1].ki.dwFlags = KEYEVENTF_KEYUP;
    ::SendInput(2, alt, sizeof(INPUT));
    ::SetForegroundWindow(m_frame);
    ::SetActiveWindow(m_frame);
    if (attached)
        ::AttachThreadInput(myThread, fgThread, FALSE);
    ::SetFocus(m_edit);
    ::SendMessageW(m_edit, EM_SETSEL, 0, -1);
    // Windows may still refuse the foreground grab (it only allows it for the
    // process that owns the foreground or received the last input). Retry for
    // a few rounds; an unactivated box is visible but untypable.
    if (::GetForegroundWindow() != m_frame)
        ::SetTimer(m_frame, kForegroundTimer, 80, nullptr);
}

void LiteWindow::hide() noexcept
{
    disarmDelete();
    if (m_frame && ::IsWindowVisible(m_frame)) {
        ::ShowWindow(m_frame, SW_HIDE);
        if (m_shadow)
            ::ShowWindow(m_shadow, SW_HIDE);
        ::KillTimer(m_frame, kDebounceTimer);
        // Hand the trimmed working set back: a burst of searching inflates
        // RSS and Windows only reclaims it lazily, so the idle footprint
        // otherwise sits at whatever peak the last session reached.
        ::SetProcessWorkingSetSize(::GetCurrentProcess(),
            static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
        if (onHidden)
            onHidden();
    }
}

bool LiteWindow::isVisible() const noexcept
{
    return m_frame && ::IsWindowVisible(m_frame);
}

void LiteWindow::setQuery(const QString& text)
{
    ::SetWindowTextW(m_edit, reinterpret_cast<LPCWSTR>(text.utf16()));
    ::SendMessageW(m_edit, EM_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(-1));
    submitQuery();
}

QString LiteWindow::query() const
{
    const int len = ::GetWindowTextLengthW(m_edit);
    QString text;
    text.resize(len);
    if (len > 0)
        ::GetWindowTextW(m_edit, reinterpret_cast<LPWSTR>(text.data()), len + 1);
    return text;
}

void LiteWindow::setNameResults(const QList<ws::SearchResult>& results)
{
    if (m_helpMode)
        return; // a late reply to the pre-'?' query must not cover the help page
    m_rows.clear();
    m_rows.reserve(results.size());
    for (const ws::SearchResult& r : results)
        m_rows.append({r, false});
    m_selected = m_rows.isEmpty() ? -1 : 0;
    m_scroll = 0;
    fitWindowHeight();
    ::InvalidateRect(m_results, nullptr, FALSE);
    selectionChanged();
}

void LiteWindow::clearResults()
{
    disarmDelete();
    m_rows.clear();
    m_selected = -1;
    m_scroll = 0;
    fitWindowHeight();
    ::InvalidateRect(m_results, nullptr, FALSE);
}

void LiteWindow::addContentResults(const QList<ws::SearchResult>& results)
{
    if (m_helpMode)
        return;
    const int firstNew = static_cast<int>(m_rows.size());
    for (const ws::SearchResult& r : results)
        m_rows.append({r, true});
    if (m_selected < 0 && !m_rows.isEmpty())
        m_selected = 0;
    fitWindowHeight();
    // Appends only dirty the tail: rows already on screen stay put.
    invalidateRowRange(firstNew, static_cast<int>(m_rows.size()) - 1);
}

void LiteWindow::setStatus(const QString& text)
{
    m_status = text;
    invalidateStatusStrip();
}

void LiteWindow::setModeBadge(const QString& text)
{
    m_badge = text;
    invalidateStatusStrip();
}

void LiteWindow::setSortLabel(const QString& text)
{
    m_sortLabel = text;
    invalidateStatusStrip();
}

bool LiteWindow::setHotkey(const QString& spec)
{
    if (m_kbHook) {
        ::UnhookWindowsHookEx(m_kbHook);
        m_kbHook = nullptr;
        g_doubleTapTarget = nullptr;
        g_doubleTapVk = 0;
    }
    m_doubleTap = false;
    if (m_hotkeyRegistered)
        ::UnregisterHotKey(m_frame, m_hotkeyId);
    m_hotkeyRegistered = false;
    // The chord-free option: "Double<X>" installs the tap watcher instead of
    // a registered hotkey. X is a modifier (DoubleCtrl/Shift/Alt/Win, either
    // side) or any namedVk key ("DoubleF9", "DoubleScrollLock").
    if (spec.startsWith(QStringLiteral("double"), Qt::CaseInsensitive) && spec.size() > 6) {
        const QString key = spec.mid(6).trimmed();
        UINT vk = 0;
        bool modifier = false;
        if (key.compare(u"ctrl", Qt::CaseInsensitive) == 0
            || key.compare(u"control", Qt::CaseInsensitive) == 0) {
            vk = VK_CONTROL; modifier = true;
        } else if (key.compare(u"shift", Qt::CaseInsensitive) == 0) {
            vk = VK_SHIFT; modifier = true;
        } else if (key.compare(u"alt", Qt::CaseInsensitive) == 0) {
            vk = VK_MENU; modifier = true;
        } else if (key.compare(u"win", Qt::CaseInsensitive) == 0
            || key.compare(u"meta", Qt::CaseInsensitive) == 0) {
            vk = VK_LWIN; modifier = true;
        } else {
            vk = namedVk(key);
        }
        if (!vk)
            return false;
        m_kbHook = ::SetWindowsHookExW(WH_KEYBOARD_LL, &lowLevelKeyboardProc,
            GetModuleHandleW(nullptr), 0);
        if (!m_kbHook)
            return false;
        g_doubleTapTarget = this;
        g_doubleTapVk = vk;
        g_doubleTapModifier = modifier;
        g_tapKeyHeld = false;
        g_lastTapKeyUp = 0;
        m_doubleTap = true;
        return true;
    }
    HotkeySpec parsed;
    if (!parseHotkey(spec, parsed))
        return false;
    if (!::RegisterHotKey(m_frame, ++m_hotkeyId, parsed.mods, parsed.vk))
        return false;
    m_hotkeyRegistered = true;
    m_hotkeyMods = parsed.mods;
    m_hotkeyVk = parsed.vk;
    return true;
}

// ---- internals ------------------------------------------------------------

void LiteWindow::submitQuery()
{
    const QString q = query();
    // '?' (or full-width '？') can never appear in a file name, so a query
    // starting with it unambiguously means "show the help page" — no search
    // is submitted and the engine is never touched.
    const QChar first = q.isEmpty() ? QChar() : q.front();
    const bool help = first == QLatin1Char('?') || first == QChar(0xFF1F);
    if (help) {
        if (!m_helpMode) {
            m_helpMode = true;
            disarmDelete();
            m_rows.clear();
            m_selected = -1;
            m_scroll = 0;
            m_status = QStringLiteral("帮助 · 继续输入返回搜索 · Esc 关闭");
            invalidateStatusStrip();
            fitWindowHeight();
            ::InvalidateRect(m_results, nullptr, FALSE);
        }
        return; // already showing help: the page is static, nothing to redo
    }
    if (m_helpMode) {
        m_helpMode = false;
        m_status.clear();
        invalidateStatusStrip();
        ::InvalidateRect(m_results, nullptr, FALSE); // drop the help page now;
        // setNameResults repaints and re-fits the height when rows arrive.
    }
    if (onQuery)
        onQuery(q);
}

void LiteWindow::activateSelected()
{
    if (m_selected >= 0 && m_selected < m_rows.size() && onActivate)
        onActivate(m_rows.at(m_selected).result);
}

void LiteWindow::toggleMode()
{
    if (onToggleContent)
        onToggleContent();
}

void LiteWindow::copySelectedPath()
{
    if (m_selected < 0 || m_selected >= m_rows.size())
        return;
    const QString path = m_rows.at(m_selected).result.path;
    if (path.isEmpty() || !::OpenClipboard(m_frame))
        return;
    const std::wstring wpath = path.toStdWString();
    const HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, (wpath.size() + 1) * sizeof(wchar_t));
    if (mem) {
        void* dst = ::GlobalLock(mem);
        if (dst) {
            std::memcpy(dst, wpath.c_str(), (wpath.size() + 1) * sizeof(wchar_t));
            ::GlobalUnlock(mem);
            ::EmptyClipboard();
            ::SetClipboardData(CF_UNICODETEXT, mem);
        }
    }
    ::CloseClipboard();
}

void LiteWindow::moveSelection(int delta)
{
    if (m_rows.isEmpty())
        return;
    const int oldSel = m_selected;
    if (m_selected < 0)
        m_selected = delta > 0 ? 0 : static_cast<int>(m_rows.size()) - 1;
    else
        m_selected = std::clamp(m_selected + delta, 0, static_cast<int>(m_rows.size()) - 1);
    m_scrollChanged = false;
    ensureVisible(m_selected);
    if (m_scrollChanged)
        ::InvalidateRect(m_results, nullptr, FALSE);
    else
        invalidateRowRange(std::min(oldSel, m_selected), std::max(oldSel, m_selected));
    selectionChanged();
}

void LiteWindow::selectEdge(bool last)
{
    if (m_rows.isEmpty())
        return;
    const int oldSel = m_selected;
    m_selected = last ? static_cast<int>(m_rows.size()) - 1 : 0;
    m_scrollChanged = false;
    ensureVisible(m_selected);
    if (m_scrollChanged)
        ::InvalidateRect(m_results, nullptr, FALSE);
    else
        invalidateRowRange(std::min(oldSel, m_selected), std::max(oldSel, m_selected));
    selectionChanged();
}

void LiteWindow::pageSelection(int direction)
{
    RECT rc {};
    ::GetClientRect(m_results, &rc);
    int rows = 0;
    int y = m_scroll;
    const int bottom = m_scroll + (rc.bottom - rc.top);
    while (y < bottom && rows < static_cast<int>(m_rows.size())) {
        y += rowHeight(m_rows[rows]);
        ++rows;
    }
    moveSelection(direction * std::max(1, rows));
}

void LiteWindow::ensureVisible(int index)
{
    RECT rc {};
    ::GetClientRect(m_results, &rc);
    const int viewH = rc.bottom - rc.top;
    int top = 0;
    for (int i = 0; i < index && i < m_rows.size(); ++i)
        top += rowHeight(m_rows[i]);
    const int bottom = top + rowHeight(m_rows[index]);
    int next = m_scroll;
    if (top < next)
        next = top;
    else if (bottom > next + viewH)
        next = bottom - viewH;
    next = std::max(0, next);
    if (next != m_scroll) {
        m_scroll = next;
        m_scrollChanged = true;
    }
}

int LiteWindow::rowAt(int y) const
{
    int top = -m_scroll;
    for (int i = 0; i < m_rows.size(); ++i) {
        const int h = rowHeight(m_rows[i]);
        if (y >= top && y < top + h)
            return i;
        top += h;
    }
    return -1;
}

void LiteWindow::invalidateStatusStrip()
{
    if (!m_frame)
        return;
    RECT rc {};
    ::GetClientRect(m_frame, &rc);
    rc.top = rc.bottom - px(ltheme::kStatusHeight, m_dpi);
    ::InvalidateRect(m_frame, &rc, FALSE);
}

void LiteWindow::selectionChanged()
{
    disarmDelete(); // a new selection must never inherit an armed delete
    invalidateStatusStrip(); // only the bottom strip shows the selected path
}

void LiteWindow::armDelete()
{
    if (!onDelete || m_selected < 0 || m_selected >= m_rows.size())
        return;
    const ws::SearchResult& r = m_rows.at(m_selected).result;
    m_deleteName = r.name.isEmpty() ? r.path : r.name;
    m_deleteArmed = true;
    invalidateStatusStrip();
    // No timeout: the bar stays until Enter confirms or Esc/another action
    // cancels — deleting is rare enough that waiting is free.
}

void LiteWindow::disarmDelete()
{
    if (!m_deleteArmed)
        return;
    m_deleteArmed = false;
    invalidateStatusStrip();
}

void LiteWindow::invalidateRowRange(int first, int last)
{
    if (!m_results || first > last || first >= m_rows.size())
        return;
    last = std::min(last, static_cast<int>(m_rows.size()) - 1);
    RECT rc {};
    ::GetClientRect(m_results, &rc);
    // Rows stack from -m_scroll downward; find the pixel span of [first,last].
    int y = -m_scroll;
    LONG top = rc.bottom, bottom = rc.top;
    for (int i = 0; i <= last; ++i) {
        const int h = rowHeight(m_rows[i]);
        if (i >= first) {
            if (i == first)
                top = y;
            bottom = y + h;
        }
        y += h;
    }
    rc.top = std::max<LONG>(rc.top, top);
    rc.bottom = std::min<LONG>(rc.bottom, bottom);
    if (rc.bottom > rc.top)
        ::InvalidateRect(m_results, &rc, FALSE);
}

ws::SearchResult LiteWindow::selectedResult() const
{
    if (m_selected >= 0 && m_selected < m_rows.size())
        return m_rows.at(m_selected).result;
    return {};
}

int LiteWindow::rowHeight(const Row& row) const
{
    // Name + path, and for a content hit an extra snippet line.
    return row.content ? px(ltheme::kRowHeightTall, m_dpi)
                       : px(ltheme::kRowHeight, m_dpi);
}

void LiteWindow::paintStatus(HDC dc, const RECT& rc)
{
    RECT strip {rc.left, rc.bottom - px(ltheme::kStatusHeight, m_dpi), rc.right, rc.bottom};
    ::FillRect(dc, &strip, m_brushBg);
    // Hairline divider between the results area and the status strip.
    RECT div {strip.left, strip.top, strip.right, strip.top + 1};
    HBRUSH divBrush = ::CreateSolidBrush(ltheme::kDivider);
    ::FillRect(dc, &div, divBrush);
    ::DeleteObject(divBrush);
    ::SetBkMode(dc, TRANSPARENT);

    const int edge = px(ltheme::kWindowPadX / 2, m_dpi);
    int x = strip.left + edge;
    const int cy = (strip.top + strip.bottom) / 2;
    if (!m_badge.isEmpty()) {
        RECT badge {x, cy - px(9, m_dpi), x, cy + px(9, m_dpi)};
        HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
        SIZE sz {};
        ::GetTextExtentPoint32W(dc, u16(m_badge), static_cast<int>(m_badge.size()), &sz);
        badge.right = badge.left + sz.cx + px(10, m_dpi);
        badge.top = cy - px(9, m_dpi);
        badge.bottom = cy + px(9, m_dpi);
        HBRUSH badgeBrush = ::CreateSolidBrush(ltheme::kBadgeBg);
        HGDIOBJ oldPen = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
        HGDIOBJ oldBrush = ::SelectObject(dc, badgeBrush);
        ::RoundRect(dc, badge.left, badge.top, badge.right, badge.bottom, px(8, m_dpi), px(8, m_dpi));
        ::SelectObject(dc, oldBrush);
        ::SelectObject(dc, oldPen);
        ::DeleteObject(badgeBrush);
        ::SetTextColor(dc, ltheme::kBadgeText);
        RECT text {badge.left + px(5, m_dpi), badge.top, badge.right - px(5, m_dpi), badge.bottom};
        ::DrawTextW(dc, u16(m_badge), -1, &text, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        ::SelectObject(dc, oldFont);
        x = badge.right + px(6, m_dpi);
    }
    if (!m_sortLabel.isEmpty()) {
        HGDIOBJ f = ::SelectObject(dc, m_fontStatus);
        ::SetTextColor(dc, ltheme::kSub);
        RECT sortRc {x, strip.top, strip.right - px(200, m_dpi), strip.bottom};
        ::DrawTextW(dc, u16(m_sortLabel), -1, &sortRc,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
        ::SelectObject(dc, f);
        SIZE sz {};
        HGDIOBJ f2 = ::SelectObject(dc, m_fontStatus);
        ::GetTextExtentPoint32W(dc, u16(m_sortLabel), static_cast<int>(m_sortLabel.size()), &sz);
        ::SelectObject(dc, f2);
        x += sz.cx + px(10, m_dpi);
    }
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
    if (m_deleteArmed) {
        // The confirm bar takes the status slot, in the accent color so it
        // reads as an action waiting for Enter — not just another message.
        ::SetTextColor(dc, ltheme::kBadgeBg);
        const QString confirm = QStringLiteral("将「%1」移入回收站？Enter 确认 · Esc 取消")
            .arg(m_deleteName);
        RECT text {x, strip.top, strip.right - px(200, m_dpi), strip.bottom};
        ::DrawTextW(dc, u16(confirm), -1, &text,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    } else {
        ::SetTextColor(dc, ltheme::kSub);
        RECT text {x, strip.top, strip.right - px(200, m_dpi), strip.bottom};
        ::DrawTextW(dc, u16(m_status), -1, &text,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    ::SelectObject(dc, oldFont);

    // The selected row's path, right aligned.
    if (m_selected >= 0 && m_selected < m_rows.size()) {
        const QString path = m_rows.at(m_selected).result.path;
        if (!path.isEmpty()) {
            HGDIOBJ f2 = ::SelectObject(dc, m_fontStatus);
            ::SetTextColor(dc, ltheme::kSub);
            RECT right {strip.right - px(400, m_dpi), strip.top, strip.right - edge, strip.bottom};
            ::DrawTextW(dc, u16(path), -1, &right, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS | DT_NOPREFIX);
            ::SelectObject(dc, f2);
        }
    }
}

void LiteWindow::paintResults(HDC dc, const RECT& rc)
{
    if (m_helpMode) {
        paintHelp(dc, rc);
        return;
    }
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    int top = -m_scroll;
    int rowIndex = 0;
    for (int i = 0; i < m_rows.size(); ++i) {
        const Row& row = m_rows[i];
        const int rh = rowHeight(row);
        const bool visible = top + rh > 0 && top < h;
        if (visible) {
            const RECT rowRc {rc.left, top, rc.left + w, top + rh};
            if (i == m_selected)
                ::FillRect(dc, &rowRc, m_brushSel);
            else if (i == m_hover)
                ::FillRect(dc, &rowRc, m_brushHover);
            const int padX = px(ltheme::kPadX, m_dpi);
            const int iconSize = px(ltheme::kIconSize, m_dpi);
            const int iconY = top + (rh - iconSize) / 2;
            const int textX = rc.left + padX + iconSize + px(8, m_dpi);
            const QString name = row.result.name.isEmpty() ? row.result.path : row.result.name;
            const HICON icon = iconCache().get(row.result, row.content);
            if (icon)
                ::DrawIconEx(dc, rc.left + padX, iconY, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
            // Text bands (px, relative to row top): name 4-23 (19px for the
            // 14px font), then 12px lines of 16px each. Two-line rows are
            // kRowHeight=48, three-line content rows kRowHeightTall=60.
            RECT titleRc {textX, top + px(4, m_dpi), rc.right - padX, top + px(23, m_dpi)};
            HGDIOBJ oldFont = ::SelectObject(dc, m_fontName);
            ::SetTextColor(dc, ltheme::kTitle);
            ::DrawTextW(dc, u16(name), -1, &titleRc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
            ::SelectObject(dc, oldFont);
            const QString dir = parentPath(row.result.path);
            if (row.content) {
                const int line = row.result.line;
                const QString where = line > 0 ? QStringLiteral("行 %1").arg(line) : QString();
                RECT sub1 {textX, top + px(24, m_dpi), rc.right - padX, top + px(40, m_dpi)};
                oldFont = ::SelectObject(dc, m_fontSub);
                ::SetTextColor(dc, ltheme::kSub);
                QString sub = dir;
                if (!where.isEmpty())
                    sub += QStringLiteral("  ·  ") + where;
                ::DrawTextW(dc, u16(sub), -1, &sub1, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (!row.result.snippet.isEmpty()) {
                    RECT sub2 {textX, top + px(41, m_dpi), rc.right - padX, top + rh - px(3, m_dpi)};
                    ::SetTextColor(dc, ltheme::kSnippet);
                    ::DrawTextW(dc, u16(row.result.snippet), -1, &sub2,
                        DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
                }
                ::SelectObject(dc, oldFont);
            } else {
                RECT sub {textX, top + px(24, m_dpi), rc.right - padX, top + rh - px(4, m_dpi)};
                oldFont = ::SelectObject(dc, m_fontSub);
                ::SetTextColor(dc, ltheme::kSub);
                ::DrawTextW(dc, u16(dir), -1, &sub, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
                ::SelectObject(dc, oldFont);
            }
        }
        top += rh;
        ++rowIndex;
        if (top > h + rh)
            break;
    }
    if (m_rows.isEmpty()) {
        HGDIOBJ oldFont = ::SelectObject(dc, m_fontSub);
        ::SetTextColor(dc, ltheme::kSub);
        RECT hint {rc.left + px(ltheme::kPadX, m_dpi), rc.top + px(10, m_dpi),
            rc.right - px(ltheme::kPadX, m_dpi), rc.bottom};
        ::DrawTextW(dc,
            L"输入以搜索文件、文件夹和应用\r\n"
            L"Enter 打开 · Ctrl+Enter 文件位置 · Ctrl+T 终端 · Ctrl+D 删除 · Ctrl+C 路径 · F2 内容搜索",
            -1, &hint, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
        ::SelectObject(dc, oldFont);
    }
}

void LiteWindow::paintHelp(HDC dc, const RECT& rc)
{
    ::SetBkMode(dc, TRANSPARENT);
    const int keyW = px(104, m_dpi);
    const int padX = px(14, m_dpi);
    const int radius = px(10, m_dpi) * 2;
    HPEN borderPen = ::CreatePen(PS_SOLID, 1, ltheme::kEditBorder);
    HGDIOBJ oldPen = ::SelectObject(dc, borderPen);
    int y = px(4, m_dpi);
    for (const HelpSection& sec : helpSections()) {
        const int cardH = px(helpCardHeight(sec), m_dpi);
        RECT card {rc.left, y, rc.right, y + cardH};
        HGDIOBJ oldBrush = ::SelectObject(dc, m_brushEdit);
        ::RoundRect(dc, card.left, card.top, card.right - 1, card.bottom - 1,
            radius, radius); // white card + hairline border on the gray bg
        ::SelectObject(dc, oldBrush);
        int cy = card.top + px(12, m_dpi);
        HGDIOBJ oldFont = ::SelectObject(dc, m_fontName);
        ::SetTextColor(dc, ltheme::kTitle);
        RECT tr {card.left + padX, cy, card.right - padX, cy + px(26, m_dpi)};
        ::DrawTextW(dc, sec.title, -1, &tr,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        cy += px(26, m_dpi);
        ::SelectObject(dc, m_fontSub);
        for (const HelpItem& item : sec.items) {
            RECT kr {card.left + padX, cy, card.left + padX + keyW, cy + px(24, m_dpi)};
            ::SetTextColor(dc, ltheme::kTitle);
            ::DrawTextW(dc, item.key, -1, &kr,
                DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
            RECT dr {kr.right + px(10, m_dpi), cy, card.right - padX, cy + px(24, m_dpi)};
            ::SetTextColor(dc, ltheme::kSub);
            ::DrawTextW(dc, item.text, -1, &dr,
                DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
            cy += px(24, m_dpi);
        }
        ::SelectObject(dc, oldFont);
        y += cardH + px(10, m_dpi);
    }
    ::SelectObject(dc, oldPen);
    ::DeleteObject(borderPen);
}

// ---- window procedures -----------------------------------------------------

LRESULT CALLBACK LiteWindow::resultsProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    LiteWindow* self = reinterpret_cast<LiteWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paintBuffered(hwnd, [self](HDC dc, const RECT& rc) {
            HBRUSH bg = ::CreateSolidBrush(ltheme::kBg);
            ::FillRect(dc, &rc, bg);
            ::DeleteObject(bg);
            if (self)
                self->paintResults(dc, rc);
        });
        return 0;
    case WM_MOUSEWHEEL: {
        if (!self)
            break;
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const int step = std::max(1, self->rowHeight(self->m_rows.isEmpty() ? LiteWindow::Row {} : self->m_rows.first()) / 2);
        self->m_scroll = std::max(0, self->m_scroll - delta / WHEEL_DELTA * step * 3);
        ::InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!self)
            break;
        const POINT pt {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        const int row = self->rowAt(pt.y);
        if (row != self->m_hover) {
            const int old = self->m_hover;
            self->m_hover = row;
            TRACKMOUSEEVENT tme {sizeof tme, TME_LEAVE, hwnd, 0};
            ::TrackMouseEvent(&tme);
            if (old >= 0 || row >= 0)
                ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (self && self->m_hover >= 0) {
            self->m_hover = -1;
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        if (!self)
            break;
        const POINT pt {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        const int row = self->rowAt(pt.y);
        if (row >= 0 && row != self->m_selected) {
            const int oldSel = self->m_selected;
            self->m_selected = row;
            self->m_scrollChanged = false;
            self->ensureVisible(row);
            if (self->m_scrollChanged)
                ::InvalidateRect(hwnd, nullptr, FALSE);
            else
                self->invalidateRowRange(std::min(oldSel, row), std::max(oldSel, row));
            self->selectionChanged();
        } else {
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        ::SetCapture(hwnd);
        TRACKMOUSEEVENT tme {sizeof tme, TME_LEAVE, hwnd, 0};
        ::TrackMouseEvent(&tme);
        return 0;
    }
    case WM_LBUTTONUP:
        if (::GetCapture() == hwnd)
            ::ReleaseCapture();
        return 0;
    case WM_LBUTTONDBLCLK: {
        if (!self)
            break;
        const POINT pt {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        const int row = self->rowAt(pt.y);
        if (row >= 0) {
            self->m_selected = row;
            self->activateSelected();
        }
        return 0;
    }
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK LiteWindow::editProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
    UINT_PTR, DWORD_PTR)
{
    LiteWindow* self = reinterpret_cast<LiteWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_KEYDOWN && self) {
        if (self->m_deleteArmed) {
            if (wp == VK_RETURN) {
                self->disarmDelete();
                if (self->onDelete)
                    self->onDelete();
                return 0;
            }
            if (wp == VK_ESCAPE) {
                self->disarmDelete();
                return 0;
            }
            self->disarmDelete(); // any other key cancels, then behaves normally
        }
        switch (wp) {
        case VK_UP: self->moveSelection(-1); return 0;
        case VK_DOWN: self->moveSelection(1); return 0;
        case VK_PRIOR: self->pageSelection(-1); return 0;
        case VK_NEXT: self->pageSelection(1); return 0;
        case VK_HOME: self->selectEdge(false); return 0;
        case VK_END: self->selectEdge(true); return 0;
        case VK_RETURN:
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                if (self->onReveal)
                    self->onReveal();
            } else {
                self->activateSelected();
            }
            return 0;
        case VK_ESCAPE: self->hide(); return 0;
        case VK_F2: self->toggleMode(); return 0;
        case VK_TAB:
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                if (self->onCycleSort)
                    self->onCycleSort();
            } else {
                self->toggleMode();
            }
            return 0;
        case 'E':
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                self->toggleMode();
                return 0;
            }
            break;
        case 'T':
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                if (self->onTerminal)
                    self->onTerminal();
                return 0;
            }
            break;
        case 'D':
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                self->armDelete();
                return 0;
            }
            break;
        case 'C': {
            if (::GetKeyState(VK_CONTROL) & 0x8000) { // with a selection: copy the text as usual
                const DWORD sel = static_cast<DWORD>(::SendMessageW(hwnd, EM_GETSEL, 0, 0));
                if (LOWORD(sel) == HIWORD(sel)) { // caret only: the path instead
                    self->copySelectedPath();
                    return 0;
                }
            }
            break;
        }
        }
    }
    return ::DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK LiteWindow::frameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    LiteWindow* self = reinterpret_cast<LiteWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE:
        return 0;
    case WM_SIZE:
        if (self)
            self->layout();
        return 0;
    case WM_DPICHANGED: {
        if (self) {
            self->m_dpi = HIWORD(wp);
            self->layout();
            RECT* suggested = reinterpret_cast<RECT*>(lp);
            ::SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    case WM_ERASEBKGND: {
        HDC dc = reinterpret_cast<HDC>(wp);
        RECT rc {};
        ::GetClientRect(hwnd, &rc);
        HBRUSH bg = ::CreateSolidBrush(ltheme::kBg);
        ::FillRect(dc, &rc, bg);
        ::DeleteObject(bg);
        return 1;
    }
    case WM_PAINT:
        paintBuffered(hwnd, [self](HDC dc, const RECT& rc) {
            if (self)
                self->paintStatus(dc, rc);
        });
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wp);
        ::SetTextColor(dc, ltheme::kTitle);
        ::SetBkColor(dc, ltheme::kEditBg);
        return reinterpret_cast<LRESULT>(self && self->m_brushEdit ? self->m_brushEdit : ::GetStockObject(BLACK_BRUSH));
    }
    case WM_COMMAND: {
        if (HIWORD(wp) == EN_CHANGE && self) {
            ::KillTimer(hwnd, kDebounceTimer);
            ::SetTimer(hwnd, kDebounceTimer, kDebounceMs, nullptr);
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == kDebounceTimer && self) {
            ::KillTimer(hwnd, kDebounceTimer);
            self->submitQuery();
        } else if (wp == kForegroundTimer && self) {
            ::KillTimer(hwnd, kForegroundTimer);
            if (self->isVisible() && ::GetForegroundWindow() != hwnd) {
                if (self->m_fgRetries < 25) {
                    ++self->m_fgRetries;
                    ::SetForegroundWindow(hwnd);
                    ::SetFocus(self->m_edit);
                    ::SetTimer(hwnd, kForegroundTimer, 80, nullptr);
                } else {
                    // Gave up grabbing the foreground: a visible box that can
                    // never be typed into is worse than no box — hide it.
                    self->hide();
                }
            }
        }
        return 0;
    case kTrayMessage:
        if (self) {
            if (lp == WM_LBUTTONUP || lp == WM_CONTEXTMENU)
                self->showTrayMenu();
        }
        return 0;
    case WM_HOTKEY:
    case kShowMessage:
        // Summon, never dismiss: the hotkey's job is "give me the box". Hiding
        // is Esc / clicking away, so a press can never look like it did nothing.
        if (self)
            self->show();
        return 0;
    case WM_ACTIVATE:
        // WA_INACTIVE also arrives for a window that was *shown* without ever
        // becoming active (a refused foreground grab looks exactly like this).
        // Only a window that really had focus and then lost it should hide.
        if (self) {
            if (LOWORD(wp) == WA_ACTIVE) {
                self->m_everActive = true;
            } else if (LOWORD(wp) == WA_INACTIVE && self->m_everActive) {
                // Right after a summon another app may hand the foreground
                // straight back (it still owns foreground rights). That is a
                // bounce, not the user clicking away — take it back instead.
                if (::GetTickCount() - self->m_shownTick < 600) {
                    ::SetTimer(hwnd, kForegroundTimer, 50, nullptr);
                } else {
                    self->m_everActive = false;
                    self->hide();
                }
            }
        }
        return 0;
    case WM_CLOSE:
        if (self)
            self->hide();
        return 0;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}
