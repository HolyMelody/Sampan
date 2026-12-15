#include "LiteWindow.h"

#include "LiteProbe.h"
#include "LiteQuery.h"



#include <windowsx.h>
#include <commctrl.h>
#include <imm.h>
#include <objbase.h>

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <deque>
#include <list>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <vector>

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QStringList>

namespace {

// A count as a person reads it: thousands apart (1,500,000), none for the
// small ones. Built by hand rather than with the locale's own grouping so
// the same string is measured and drawn whatever the machine's settings.
QString groupedCount(qint64 n)
{
    const QString digits = QString::number(n < 0 ? -n : n);
    QString out;
    out.reserve(digits.size() + digits.size() / 3 + 1);
    for (qsizetype i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0)
            out.append(QLatin1Char(','));
        out.append(digits.at(i));
    }
    return n < 0 ? QStringLiteral("-") + out : out;
}

constexpr wchar_t kFrameClass[] = L"SampanFrame";
constexpr wchar_t kShadowClass[] = L"SampanShadow";
constexpr wchar_t kMenuOwnerClass[] = L"SampanMenuOwner";
// The menu's own thread needs a class of its own: the owner class above is
// registered once at start-up with DefWindowProc, and re-registering it would
// fail, silently leaving a window that answers nothing.
constexpr wchar_t kMenuThreadClass[] = L"SampanMenuThread";

constexpr UINT_PTR kDebounceTimer = 2;
constexpr UINT_PTR kForegroundTimer = 3;
constexpr UINT_PTR kCaretTimer = 4;
constexpr UINT_PTR kOutsideTimer = 5; // click-away watchdog; see WM_TIMER
constexpr UINT_PTR kScrollTimer = 6;  // help-page scroll animation, ~60 fps
// One shot, 60 ms after a hide: takes back a shadow that a queued message put
// back on screen. See the note in hide().
constexpr UINT_PTR kShadowSweepTimer = 7;
constexpr UINT_PTR kListScrollTimer = 8; // result-list scroll animation (same easing)
constexpr UINT kShowMessage = WM_APP + 1;
constexpr UINT kTrayMessage = WM_APP + 2;
constexpr UINT kIconMessage = WM_APP + 3; // an icon finished resolving off-thread
constexpr UINT kPreviewMessage = WM_APP + 4; // the preview loader has an answer
constexpr UINT kMenuPickedMessage = WM_APP + 21; // the tray menu's own thread chose an item
// Ctrl+, opens the settings page. The chord is read through GetKeyState, which
// only sees hardware input, so the same action is also reachable as a message:
// the tray menu posts it, and a screenshot script can drive the page without
// injecting keys into whatever window happens to be in front.
constexpr UINT kToggleSettingsMessage = WM_APP + 9;
constexpr UINT kDebounceMs = 80;
constexpr UINT kCaretBlinkMs = 530; // half of the ~1.06 s system blink cycle
constexpr UINT kOutsidePollMs = 16;  // click-away: one tick per frame while shown
constexpr UINT kScrollFrameMs = 16;  // scroll animation: one frame per 60 Hz refresh
constexpr UINT kForegroundGraceMs = 700; // summon may spend this long grabbing focus
constexpr int kForegroundRetries = 8;
// The card carries the placeholder, so the list only teaches the keys that are
// not discoverable from the field.
constexpr wchar_t kHintText[] =
    L"Enter 打开 · Ctrl+Enter 文件位置 · Tab 换范围 · Ctrl+Tab 换类型 · Ctrl+S 换排序 · F2 内容搜索";
// Text and shapes cannot express "leave this pixel alone" in GDI, so the cached
// help page is drawn on this colour and blitted with TransparentBlt.
constexpr COLORREF kHelpPageKey = RGB(255, 0, 255);

// A scripted instance (SAMPAN_INSTANCE) is photographed from a script: it is
// summoned by a message and never owns the foreground, so the click-away braces
// would hide it in the middle of a shot — half the screenshots came back black.
// The exemption only exists when that variable is set; a normal run never sees it.
bool scriptedInstance()
{
    static const bool on = [] {
        wchar_t buf[64] {};
        return ::GetEnvironmentVariableW(L"SAMPAN_INSTANCE", buf, 64) > 0;
    }();
    return on;
}

// Mouse sink for the click-away rule: register the frame for raw mouse input
// while the box is on screen, so every button press reaches us as WM_INPUT
// whether or not we hold the focus and however briefly the button is held.
// (A 16 ms poll can walk straight past a quick click; a low-level hook would
// work too but puts our process in the input path of every app on the desktop.
// Raw input neither injects nor chains, and unregisters with the box.)
void setRawMouseSink(HWND hwnd, bool on)
{
    RAWINPUTDEVICE rid {};
    rid.usUsagePage = 0x01; // generic desktop
    rid.usUsage = 0x02;     // mouse
    rid.dwFlags = on ? RIDEV_INPUTSINK : RIDEV_REMOVE;
    rid.hwndTarget = on ? hwnd : nullptr;
    ::RegisterRawInputDevices(&rid, 1, sizeof rid);
}

// Any window of this process: the box, its shadow, and the popup menus it opens.
// The click-away rules must count those as "inside" — a menu is a window of its
// own, so a press on a menu item is geometrically outside the frame and used to
// close the box on the very click that chose something.
bool windowIsOurs(HWND w)
{
    if (!w)
        return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(w, &pid);
    return pid == ::GetCurrentProcessId();
}

// Metrics and colors come from LiteTheme.h (namespace ltheme): the Apple-style
// light palette, 12px window corners, generous padding. All sizes are 96-DPI
// logical pixels scaled through px().

int px(int v, UINT dpi) { return static_cast<int>((static_cast<long long>(v) * dpi + 48) / 96); }

// Separable box blur over a top-down 32bpp buffer (alpha is ignored: the
// backdrop is opaque once it is painted into the frame). Two of these give a
// smooth, gaussian-looking falloff, which is all a frosted panel needs.
void blurBox(BYTE* buf, int w, int h, int radius)
{
    if (radius < 1 || w < 2 || h < 2)
        return;
    std::vector<BYTE> tmp(static_cast<size_t>(w) * h * 4);
    const int win = radius * 2 + 1;
    for (int y = 0; y < h; ++y) {
        const BYTE* src = buf + static_cast<size_t>(y) * w * 4;
        BYTE* dst = tmp.data() + static_cast<size_t>(y) * w * 4;
        int sb = 0, sg = 0, sr = 0;
        for (int i = -radius; i <= radius; ++i) {
            const int x = std::clamp(i, 0, w - 1) * 4;
            sb += src[x];
            sg += src[x + 1];
            sr += src[x + 2];
        }
        for (int x = 0; x < w; ++x) {
            dst[x * 4] = static_cast<BYTE>((sb + win / 2) / win);
            dst[x * 4 + 1] = static_cast<BYTE>((sg + win / 2) / win);
            dst[x * 4 + 2] = static_cast<BYTE>((sr + win / 2) / win);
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
            const BYTE* s = tmp.data() + (static_cast<size_t>(std::clamp(i, 0, h - 1)) * w + x) * 4;
            sb += s[0];
            sg += s[1];
            sr += s[2];
        }
        for (int y = 0; y < h; ++y) {
            BYTE* d = buf + (static_cast<size_t>(y) * w + x) * 4;
            d[0] = static_cast<BYTE>((sb + win / 2) / win);
            d[1] = static_cast<BYTE>((sg + win / 2) / win);
            d[2] = static_cast<BYTE>((sr + win / 2) / win);
            d[3] = 255;
            const BYTE* sa = tmp.data() + (static_cast<size_t>(std::clamp(y + radius + 1, 0, h - 1)) * w + x) * 4;
            const BYTE* ss = tmp.data() + (static_cast<size_t>(std::clamp(y - radius, 0, h - 1)) * w + x) * 4;
            sb += sa[0] - ss[0];
            sg += sa[1] - ss[1];
            sr += sa[2] - ss[2];
        }
    }
}

// Veil the backdrop towards white so text on top keeps its contrast while the
// colour of whatever is behind still reads through.
void veilWhite(BYTE* buf, int w, int h, int percent)
{
    const int a = std::clamp(percent, 0, 100);
    if (a <= 0)
        return;
    for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
        BYTE* p = buf + i * 4;
        p[0] = static_cast<BYTE>(p[0] + (255 - p[0]) * a / 100);
        p[1] = static_cast<BYTE>(p[1] + (255 - p[1]) * a / 100);
        p[2] = static_cast<BYTE>(p[2] + (255 - p[2]) * a / 100);
    }
}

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
// The 排除规则 card is filled from the crawl rules the app hands us (see
// setExcludeRules), so the page says what "N 个排除目录没搜" kept out instead
// of only counting it. The strings live in function statics: the card holds
// pointers, and they have to outlive the paint that reads them.
QStringList g_excludeCard; // one "key\ttext" line per rule
std::vector<std::wstring> g_excludeKeys;
std::vector<std::wstring> g_excludeTexts;
std::vector<HelpItem> g_excludeItems;
bool g_excludeCardBuilt = false;

const HelpSection* excludeCard()
{
    if (g_excludeCard.isEmpty())
        return nullptr;
    if (!g_excludeCardBuilt) {
        g_excludeKeys.reserve(g_excludeCard.size());
        g_excludeTexts.reserve(g_excludeCard.size());
        for (const QString& line : g_excludeCard) {
            const int cut = line.indexOf(u'\t');
            g_excludeKeys.push_back((cut < 0 ? QString() : line.left(cut)).toStdWString());
            g_excludeTexts.push_back((cut < 0 ? line : line.mid(cut + 1)).toStdWString());
        }
        g_excludeItems.reserve(g_excludeCard.size());
        for (size_t i = 0; i < g_excludeKeys.size(); ++i)
            g_excludeItems.push_back({g_excludeKeys[i].c_str(), g_excludeTexts[i].c_str()});
        g_excludeCardBuilt = true;
    }
    static HelpSection card;
    card = HelpSection {L"排除规则", g_excludeItems};
    return &card;
}

std::vector<HelpSection> helpSections()
{
    static const std::vector<HelpSection> base = [] {
        std::vector<HelpSection> sections;
        sections.push_back({L"移动", {
            {L"↑ ↓", L"逐行移动选择"},
            {L"PgUp / PgDn", L"整页翻动"},
            {L"Home / End", L"跳到首行 / 末行"},
            {L"滚轮", L"滚动结果列表"},
            {L"单击", L"选中这一行"},
            {L"双击 exe", L"唤出搜索框：已经在跑就把它叫到前面，没在跑就直接开给你看"},
            {L"托盘右键", L"显示搜索框 / 设置 / 窗口材质 / 退出飞舟"},
        }});
        sections.push_back({L"范围与筛选", {
            {L"Tab / Shift+Tab", L"切换范围：全部 → 文件 → 内容"},
            {L"全部 / 文件 / 内容", L"窗口右上角，点一下只留那一类结果"},
            {L"Ctrl+Tab", L"换类型：不限 → 文件夹 → 文档 → 图片…"},
            {L"Ctrl+S", L"换排序：最匹配 → 最新 → 最早 → 更多里的各项"},
            {L"Ctrl+1 … 9", L"类型条：文件夹、文档、图片…逐格选"},
            {L"Ctrl+0", L"类型条回到「不限」"},
            {L"Ctrl+R", L"正则模式：整个查询按正则解释"},
        }});
        sections.push_back({L"预览", {
            {L"Alt+P", L"预览选中项，再按一次关闭"},
            {L"Esc", L"先关预览，再按才关窗口"},
            {L"↑ ↓", L"预览跟着选中的行走，不用关掉重开"},
            {L"滚轮", L"指针在预览卡上时翻预览，不翻列表"},
            {L"文字 · 图片", L"自己解，最多读 192 KB / 按面板尺寸解码"},
            {L"Office · PDF · 视频", L"用这台机器装的预览组件取缩略图，没有就退信息卡"},
            {L"Ctrl+,, 预览开关", L"设置页里可以关掉，关掉后 Alt+P 不响应"},
        }});
        sections.push_back({L"打开与操作", {
            {L"Enter", L"打开文件 · 运行程序"},
            {L"双击", L"打开这一行，同 Enter"},
            {L"Alt+1 … 9", L"直接打开第几行（Ctrl+数字归类型条）"},
            {L"Ctrl+Enter", L"在文件夹中显示"},
            {L"Ctrl+Shift+Enter", L"以管理员身份运行（会弹一次 UAC）"},
            {L"Ctrl+C", L"复制选中项的完整路径"},
            {L"Ctrl+Shift+C", L"复制文件本身，粘到别的程序即落地"},
            {L"按住拖出去", L"拖到资源管理器、微信、邮件里就是复制/移动那个文件"},
            {L"右键这一行", L"打开 · 所在文件夹 · 管理员 · 复制路径 · 复制文件 · 删除"},
            {L"Ctrl+T", L"在所在文件夹打开终端"},
            {L"Ctrl+D", L"移入回收站（需确认）"},
        }});
        sections.push_back({L"输入框", {
            {L"Ctrl+A", L"全选"},
            {L"Ctrl+Z", L"撤销上一次改动"},
            {L"Ctrl+X / V", L"剪切 · 粘贴"},
            {L"Ctrl+← →", L"按词移动光标"},
            {L"?", L"本帮助页 · 继续输入即返回搜索"},
        }});
        sections.push_back({L"窗口", {
            {L"Esc", L"关闭窗口"},
            {L"Ctrl+F9", L"从任何地方呼出"},
            {L"点窗外", L"收起窗口"},
            {L"托盘图标", L"单击呼出 · 右键菜单"},
            {L"Ctrl+,", L"设置页：窗口材质 · 预览开关 · 索引与数据位置"},
            {L"窗口材质", L"设置页或托盘右键：自动 / 磨砂 / 关闭"},
            {L"状态条 ⓘ", L"打开本帮助页，不用敲问号"},
            {L"状态条扫帚", L"清空「最近打开」的历史"},
        }});
        sections.push_back({L"搜索", {
            {L"直接输入", L"按名称匹配，支持拼音与简拼"},
            {L"空输入", L"底部「最近修改 / 最近打开 / 最近搜索」：最近写过的、最近开过的、上一次搜过的"},
            {L"排序条", L"底部「最匹配 / 最新 / 最早」，或「更多」里按名称、文件夹、类型、大小"},
            {L"类型条", L"点顶上一排格子，只留这一类；再点「不限」放开"},
            {L"格子后面的数字", L"点它会剩多少条（不限、文件夹也算），打字时跟着结果走"},
            {L"空格+类型", L"报告 docx · 报告 文档 · 报告 pdf,docx"},
            {L"文件夹/", L"只在这里面找：book/ · 工作/abc/"},
            {L"内容模式", L"F2 后按文件内容搜索，可再限定类型"},
            {L"没找到 + 也搜这些", L"索引不看的排除目录里再走一遍，边找边报进度"},
            {L"没找到 + 排除规则…", L"看被排除的目录和名称（本页最后一张卡）"},
        }});
        sections.push_back({L"搜索语法", {
            {L"documents:", L"类型在任意位置：documents: 报告 · 报告 :documents"},
            {L"文档:", L"用中文名也行：文档: 报告 · 图片,视频: 头像"},
            {L"类型+空格", L"打完类型按空格自动补冒号：documents␣→ documents:␣"},
            {L"ext:", L"扩展名：ext:pdf,docx"},
            {L"!词", L"排除：!draft · !node_modules\\"},
            {L"\"…\"", L"整句一个词，空格也算：\"annual report\""},
            {L"*  ?", L"通配符：*.pdf · a?c"},
            {L"size:", L">10mb · 1mb..5mb · tiny · large"},
            {L"dm:", L"7d · today · 2026-01 · >2026-01-15"},
            {L"regex:", L"名称按正则：regex:^IMG_\\d+"},
            {L"fz:", L"模糊子序列：fz:rpt 找到 bug_rpt"},
            {L"a | b", L"或者：合同 | 协议"},
            {L"C:\\…", L"按路径找：D:\\Book\\ 报告"},
        }});
        return sections;
    }();
    std::vector<HelpSection> out = base;
    // The 关于 card is the one that cannot be a plain constant: the version comes
    // from the build, and a help page claiming a version it is not is worse than
    // no version at all. The card holds raw pointers, so the strings live in
    // function statics that outlive every paint.
    static const std::wstring versionLine =
        QStringLiteral("飞舟 Sampan %1 · 上游 WinShun · MIT")
            .arg(QStringLiteral(WINSHUN_VERSION)).toStdWString();
    static const std::wstring originLine =
        QStringLiteral("LingCore/WinShun 的私有衍生版 · HolyMelody/Sampan").toStdWString();
    static const std::wstring creedLine =
        QStringLiteral("我们就这样乘着飞舟遨游 —— 潇梦临《飞舟》").toStdWString();
    out.push_back({L"关于与理念", {
        {L"版本", versionLine.c_str()},
        {L"来源", originLine.c_str()},
        {L"理念", creedLine.c_str()},
    }});
    if (const HelpSection* card = excludeCard())
        out.push_back(*card);
    return out;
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
void drawFittedText(HDC dc, const QString& text, const RECT& rc, UINT flags);

QString contentLocation(const ws::SearchResult& result)
{
    const int number = result.placeNumber > 0 ? result.placeNumber : result.line;
    switch (result.where) {
    case ws::SearchResult::Where::Page:
        return number > 0 ? QStringLiteral("第 %1 页").arg(number) : QStringLiteral("PDF 正文");
    case ws::SearchResult::Where::Slide:
        return number > 0 ? QStringLiteral("第 %1 张幻灯片").arg(number) : QStringLiteral("幻灯片正文");
    case ws::SearchResult::Where::Row:
        return number > 0 ? (result.sheet.isEmpty()
                ? QStringLiteral("第 %1 行").arg(number)
                : QStringLiteral("%1 · 第 %2 行").arg(result.sheet).arg(number))
                          : result.sheet;
    case ws::SearchResult::Where::Document:
        return result.line > 0 ? QStringLiteral("正文文本行 %1").arg(result.line) : QStringLiteral("正文片段");
    case ws::SearchResult::Where::Line:
    default:
        return result.line > 0 ? QStringLiteral("行 %1").arg(result.line) : QString();
    }
}

void drawHighlightedSnippet(HDC dc, const QString& text,
    const QList<std::pair<qsizetype, qsizetype>>& matches, const RECT& rc)
{
    if (matches.isEmpty()) {
        drawFittedText(dc, text, rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
        return;
    }
    const int saved = ::SaveDC(dc);
    ::IntersectClipRect(dc, rc.left, rc.top, rc.right, rc.bottom);
    TEXTMETRICW tm {};
    ::GetTextMetricsW(dc, &tm);
    int x = rc.left;
    const int y = rc.top + std::max(0, (static_cast<int>(rc.bottom - rc.top) - static_cast<int>(tm.tmHeight)) / 2);
    qsizetype cursor = 0;
    const auto drawPart = [&](qsizetype from, qsizetype length, COLORREF color) {
        if (length <= 0)
            return;
        const QString part = text.mid(from, length);
        SIZE size {};
        ::GetTextExtentPoint32W(dc, u16(part), static_cast<int>(part.size()), &size);
        ::SetTextColor(dc, color);
        ::TextOutW(dc, x, y, u16(part), static_cast<int>(part.size()));
        x += size.cx;
    };
    for (const auto& [start, length] : matches) {
        const qsizetype from = std::clamp(start, cursor, text.size());
        const qsizetype to = std::clamp(start + length, from, text.size());
        drawPart(cursor, from - cursor, ltheme::kSnippet);
        drawPart(from, to - from, ltheme::kCaret);
        cursor = to;
    }
    drawPart(cursor, text.size() - cursor, ltheme::kSnippet);
    ::RestoreDC(dc, saved);
}

// DrawText with DT_END_ELLIPSIS lays the whole string out twice — it measures
// every glyph run to find where the "+" belongs. On a 150% display a path line
// costs about a millisecond that a row only needs to pay when the text really
// is too long. So measure once (one GetTextExtent, a fraction of that) and drop
// the ellipsis flag when the text fits, which is the common case.
void drawFittedText(HDC dc, const QString& text, const RECT& rc, UINT flags)
{
    const int len = static_cast<int>(text.size());
    SIZE sz {0, 0};
    if (len > 0 && ::GetTextExtentPoint32W(dc, u16(text), len, &sz)
        && sz.cx <= rc.right - rc.left) {
        RECT fitted = rc;
        ::DrawTextW(dc, u16(text), len, &fitted, flags & ~static_cast<UINT>(DT_END_ELLIPSIS));
        return;
    }
    RECT clipped = rc;
    ::DrawTextW(dc, u16(text), len, &clipped, flags);
}

// Material diagnostics, only when SAMPAN_MATERIAL_DEBUG is set: one
// appended line per event in %TEMP%\SAMPAN_material.log. Verification
// aid for the real-material path; costs nothing when unset.
void debugMaterial(const QString& line)
{
    wchar_t env[8] {};
    if (::GetEnvironmentVariableW(L"SAMPAN_MATERIAL_DEBUG", env, 8) == 0)
        return;
    wchar_t temp[MAX_PATH] {};
    const DWORD n = ::GetTempPathW(MAX_PATH, temp);
    if (!n || n >= MAX_PATH)
        return;
    const QString path = QString::fromWCharArray(temp) + QStringLiteral("SAMPAN_material.log");
    const QByteArray utf8 = QDateTime::currentDateTime().toString(Qt::ISODate).toUtf8()
        + " " + line.toUtf8() + "\n";
    if (HANDLE f = ::CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), FILE_APPEND_DATA,
            FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        f != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        ::WriteFile(f, utf8.constData(), static_cast<DWORD>(utf8.size()), &written, nullptr);
        ::CloseHandle(f);
    }
}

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
//
// The surface is kept between paints. Scrolling repaints the list area every
// 10 ms, and allocating a 1080x900 compatible bitmap per frame was itself a
// visible part of the jank. Freed when the box hides, so idle memory is not
// affected.
struct PaintSurface {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    int w = 0;
    int h = 0;
};
PaintSurface g_paintSurface;

void releasePaintSurface()
{
    if (!g_paintSurface.dc)
        return;
    ::SelectObject(g_paintSurface.dc, g_paintSurface.old);
    ::DeleteObject(g_paintSurface.bmp);
    ::DeleteDC(g_paintSurface.dc);
    g_paintSurface = PaintSurface {};
}

// Two rects share a pixel. Used to skip whole paint stages when the damaged
// region is only the list: repainting the input card and the status strip on
// every scroll frame was most of the 8 ms a frame cost.
bool intersects(const RECT& a, const RECT& b)
{
    return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

template <typename Draw>
void paintBuffered(HWND hwnd, Draw&& draw)
{
    lprobe::Scope probe("paint");
    PAINTSTRUCT ps;
    HDC dc = ::BeginPaint(hwnd, &ps);
    RECT rc {};
    ::GetClientRect(hwnd, &rc);
    // What Windows actually asked for, handed down to the drawing: a one-row
    // hover move then repaints one row instead of twelve, and a row is a fill,
    // an icon and up to three text lines on a 150% display.
    RECT dirty = ps.rcPaint;
    if (dirty.right <= dirty.left || dirty.bottom <= dirty.top)
        dirty = rc;
    if (!g_paintSurface.dc || g_paintSurface.w != rc.right || g_paintSurface.h != rc.bottom) {
        releasePaintSurface();
        g_paintSurface.dc = ::CreateCompatibleDC(dc);
        g_paintSurface.bmp = ::CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        if (g_paintSurface.dc && g_paintSurface.bmp) {
            g_paintSurface.old = ::SelectObject(g_paintSurface.dc, g_paintSurface.bmp);
            g_paintSurface.w = rc.right;
            g_paintSurface.h = rc.bottom;
            dirty = rc; // a fresh surface holds nothing: everything must be drawn
        } else {
            releasePaintSurface();
        }
    }
    if (!g_paintSurface.dc) { // no buffer: paint straight into the window
        draw(dc, rc, dirty);
        ::EndPaint(hwnd, &ps);
        return;
    }
    draw(g_paintSurface.dc, rc, dirty);
    // Present only what Windows asked for.
    ::BitBlt(dc, dirty.left, dirty.top, dirty.right - dirty.left, dirty.bottom - dirty.top,
        g_paintSurface.dc, dirty.left, dirty.top, SRCCOPY);
    ::EndPaint(hwnd, &ps);
}

// Real-material mode: the memory DC is a 32bpp DIB section, because a
// compatible bitmap has no defined alpha and the BitBlt into the window
// surface must carry premultiplied alpha for DWM to composite it. GDI
// writes alpha 0 wherever it touches, so after all drawing fixAlpha
// rewrites the alpha channel: veil pixels keep their translucency, every
// content pixel becomes opaque.
//
// The DIB is kept between paints, exactly like the opaque path's back
// buffer: creating a 720x600 section costs a fresh 1.7 MB allocation plus
// the zeroing GDI does on it, and a keystroke paints several times. Only a
// size change rebuilds it, and the alpha repair only walks the rect that
// will be blitted.
struct MaterialSurface {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    BYTE* bits = nullptr;
    int w = 0;
    int h = 0;
};
MaterialSurface g_materialSurface;

void releaseMaterialSurface()
{
    if (!g_materialSurface.dc)
        return;
    ::SelectObject(g_materialSurface.dc, g_materialSurface.old);
    ::DeleteObject(g_materialSurface.bmp);
    ::DeleteDC(g_materialSurface.dc);
    g_materialSurface = MaterialSurface {};
}

template <typename Draw, typename FixAlpha>
void paintBufferedMaterial(HWND hwnd, Draw&& draw, FixAlpha&& fixAlpha)
{
    lprobe::Scope probe("paint");
    PAINTSTRUCT ps;
    HDC dc = ::BeginPaint(hwnd, &ps);
    RECT rc {};
    ::GetClientRect(hwnd, &rc);
    RECT dirty = ps.rcPaint;
    if (dirty.right <= dirty.left || dirty.bottom <= dirty.top)
        dirty = rc;
    if (!g_materialSurface.dc || g_materialSurface.w != rc.right || g_materialSurface.h != rc.bottom) {
        releaseMaterialSurface();
        BITMAPINFO bmi {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = rc.right - rc.left;
        bmi.bmiHeader.biHeight = -(rc.bottom - rc.top); // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        g_materialSurface.bmp = ::CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        g_materialSurface.dc = g_materialSurface.bmp ? ::CreateCompatibleDC(dc) : nullptr;
        if (g_materialSurface.dc && bits) {
            g_materialSurface.old = ::SelectObject(g_materialSurface.dc, g_materialSurface.bmp);
            g_materialSurface.bits = static_cast<BYTE*>(bits);
            g_materialSurface.w = rc.right;
            g_materialSurface.h = rc.bottom;
            dirty = rc; // a fresh DIB holds nothing: everything must be drawn
        } else {
            releaseMaterialSurface();
        }
    }
    if (!g_materialSurface.dc) { // no DIB: paint straight through, alpha degraded
        draw(dc, rc, dirty);
        ::EndPaint(hwnd, &ps);
        return;
    }
    draw(g_materialSurface.dc, rc, dirty);
    fixAlpha(g_materialSurface.bits, rc.right - rc.left, dirty);
    ::BitBlt(dc, dirty.left, dirty.top, dirty.right - dirty.left, dirty.bottom - dirty.top,
        g_materialSurface.dc, dirty.left, dirty.top, SRCCOPY);
    ::EndPaint(hwnd, &ps);
}

// The shell's icon services (SHGetFileInfo, SHGetStockIconInfo) need a COM
// apartment on the calling thread. Without one they do not fail loudly — they
// return no icon at all, which is why every row used to have an empty slot
// where the icon should be. Initialised once, on first use, and never released
// (the cache lives as long as the process).
void shellIconsReady()
{
    static const bool once = [] {
        const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        (void)hr; // RPC_E_CHANGED_MODE: someone else already chose the mode
        return true;
    }();
    (void)once;
}

// When the shell hands back no icon at all, the row still gets a mark: a flat
// line glyph at the same weight as the magnifier in the query card. A real
// icon set would shout over the file names 300 rows deep; one hairline does not.
void drawRowGlyph(HDC dc, int x, int y, int size, bool isDir, COLORREF color)
{
    const int penW = std::max(1, size / 12);
    HPEN pen = ::CreatePen(PS_SOLID, penW, color);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(HOLLOW_BRUSH));
    if (isDir) {
        const int body = std::max(2, size * 22 / 100);
        const int tab = size * 42 / 100;
        ::RoundRect(dc, x, y + body, x + size - 1, y + size - 1, size / 4, size / 4);
        ::MoveToEx(dc, x + 1, y + body, nullptr);
        ::LineTo(dc, x + 1, y + body - body);
        ::LineTo(dc, x + tab, y + body - body);
        ::LineTo(dc, x + tab + size * 14 / 100, y + body);
        ::LineTo(dc, x + size - 2, y + body);
    } else {
        const int fold = size * 36 / 100;
        ::MoveToEx(dc, x + 2, y + 1, nullptr);
        ::LineTo(dc, x + size - fold, y + 1);
        ::LineTo(dc, x + size - 2, y + fold);
        ::LineTo(dc, x + size - 2, y + size - 2);
        ::LineTo(dc, x + 2, y + size - 2);
        ::LineTo(dc, x + 2, y + 1);
        ::MoveToEx(dc, x + size - fold, y + 1, nullptr);
        ::LineTo(dc, x + size - fold, y + fold);
        ::LineTo(dc, x + size - 2, y + fold);
    }
    ::SelectObject(dc, oldPen);
    ::SelectObject(dc, oldBrush);
    ::DeleteObject(pen);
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
        return peek(r, content);
    }

    // Paint only ever peeks. A hit returns the icon; a miss returns nothing and
    // queues the lookup, and the row draws the fallback glyph until the answer
    // arrives. The shell call itself reads no disk (USEFILEATTRIBUTES) but still
    // costs 0.5-1 ms per extension and up to ~100 ms when the shell's icon map is
    // cold: measured inside WM_PAINT it was 8.8 ms for one 11-row list, 118 ms
    // at worst — the single largest thing the UI thread ever did. It belongs on
    // a thread that is allowed to be slow.
    HICON peek(const ws::SearchResult& r, bool content)
    {
        const QString key = iconKey(r, content);
        std::lock_guard lock(m_mutex);
        auto it = m_icons.find(key.toStdWString());
        if (it == m_icons.end())
            return nullptr;
        m_lru.splice(m_lru.end(), m_lru, it->second.lru);
        return it->second.icon;
    }

    // Ask for a missing icon; the answer arrives as a posted message.
    void request(const ws::SearchResult& r, bool content)
    {
        const QString key = iconKey(r, content);
        const QString name = r.name.isEmpty() ? r.path : r.name;
        const bool isDir = r.isDir;
        const QString ext = isDir ? QString() : name.mid(name.lastIndexOf(u'.') + 1).toLower();
        const QString probe = isDir ? QStringLiteral("folder")
            : (ext.isEmpty() ? QStringLiteral("noext") : QStringLiteral("x.") + ext);
        {
            std::lock_guard lock(m_mutex);
            if (m_icons.count(key.toStdWString()))
                return;
            if (!m_waiting.insert(key.toStdWString()).second)
                return; // already queued
            m_queue.emplace_back();
            m_queue.back().key = key.toStdWString();
            m_queue.back().probe = probe;
            m_queue.back().attr = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            m_queue.back().ext = ext;
            ensureWorkerLocked();
        }
        m_cv.notify_one();
    }

    void setNotify(HWND hwnd, UINT message)
    {
        std::lock_guard lock(m_mutex);
        m_notifyHwnd = hwnd;
        m_notifyMessage = message;
    }

    ~IconCache()
    {
        {
            std::lock_guard lock(m_mutex);
            m_quit = true;
        }
        m_cv.notify_all();
        if (m_worker.joinable())
            m_worker.join();
        for (auto& [k, e] : m_icons)
            if (e.icon)
                ::DestroyIcon(e.icon);
    }

private:
    struct Job {
        std::wstring key;
        QString probe;
        DWORD attr = FILE_ATTRIBUTE_NORMAL;
        QString ext;
    };

    void ensureWorkerLocked()
    {
        if (m_worker.joinable())
            return;
        m_worker = std::thread([this] { run(); });
    }

    void run()
    {
        for (;;) {
            Job job;
            HWND notify = nullptr;
            UINT message = 0;
            {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [this] { return m_quit || !m_queue.empty(); });
                if (m_quit)
                    return;
                job = std::move(m_queue.front());
                m_queue.pop_front();
                notify = m_notifyHwnd;
                message = m_notifyMessage;
            }
            const HICON icon = resolve(job);
            {
                std::lock_guard lock(m_mutex);
                m_waiting.erase(job.key);
                auto [it, inserted] = m_icons.try_emplace(job.key);
                if (inserted) {
                    it->second.icon = icon;
                    it->second.lru = m_lru.insert(m_lru.end(), it->first);
                    evictLocked();
                } else if (icon) {
                    ::DestroyIcon(icon);
                }
            }
            if (notify && message)
                ::PostMessageW(notify, message, 0, 0);
        }
    }

    // The shell lookups, on the worker. Extension-keyed only:
    // SHGetFileInfo with USEFILEATTRIBUTES resolves through the shell's
    // extension map without touching the file (no disk, no antivirus).
    static HICON resolve(const Job& job)
    {
        shellIconsReady();
        SHFILEINFOW sfi {};
        ::SHGetFileInfoW(u16(job.probe), job.attr, &sfi, sizeof sfi,
            SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
        // SHGetFileInfo returns "non-zero on success", NOT the icon: reading the
        // return value as a HICON gave every row a bogus handle, DrawIconEx
        // failed on it and the icon column stayed empty on every row, always.
        HICON icon = sfi.hIcon;
        if (icon)
            return icon;
        // USEFILEATTRIBUTES resolves through the shell's extension map and comes
        // back empty on machines where that map is not populated — which is why
        // the list had an empty icon slot on every row. The stock icon set is
        // in-memory, needs no disk and no shell session.
        const SHSTOCKICONID id = job.attr == FILE_ATTRIBUTE_DIRECTORY ? SIID_FOLDER
            : (job.ext == u"exe" || job.ext == u"msi" || job.ext == u"bat" || job.ext == u"cmd"
                      ? SIID_APPLICATION
                      : (job.ext == u"lnk" || job.ext == u"url" ? SIID_LINK : SIID_DOCASSOC));
        SHSTOCKICONINFO sii {sizeof sii};
        if (SUCCEEDED(::SHGetStockIconInfo(id, SHGSI_ICON | SHGSI_SMALLICON, &sii)))
            icon = sii.hIcon;
        return icon;
    }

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
    std::condition_variable m_cv;
    std::deque<Job> m_queue;
    std::set<std::wstring> m_waiting; // queued, not yet resolved
    std::thread m_worker;
    bool m_quit = false;
    HWND m_notifyHwnd = nullptr;
    UINT m_notifyMessage = 0;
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
    // Before the window goes: the loader posts to it from another thread.
    m_previewLoader.stop();
    releasePreviewBitmap();
    m_previewLines.clear();
    releaseBackdrop();
    releaseVeilBrush();
    releaseHelpPage();
    releaseSettingsPage();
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
    if (m_brushSel)
        ::DeleteObject(m_brushSel);
    if (m_brushHover)
        ::DeleteObject(m_brushHover);
    if (m_brushCard)
        ::DeleteObject(m_brushCard);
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
    frame.hbrBackground = nullptr; // the frame paints every pixel it owns
    frame.lpszClassName = kFrameClass;
    if (!RegisterClassExW(&frame) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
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

    // The tray menu's owner: a 1x1 window parked off screen, so a popup menu
    // has something on screen to be owned by (see menuOwner()).
    WNDCLASSEXW owner {};
    owner.cbSize = sizeof owner;
    owner.lpfnWndProc = DefWindowProcW;
    owner.hInstance = frame.hInstance;
    owner.lpszClassName = kMenuOwnerClass;
    if (!RegisterClassExW(&owner) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    m_frame = ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kFrameClass, L"飞舟",
        WS_POPUP | WS_CLIPCHILDREN, 0, 0, ltheme::kWindowWidth, 460,
        nullptr, nullptr, frame.hInstance, nullptr);    if (!m_frame)
        return false;
    ::SetWindowLongPtrW(m_frame, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    // The shell draws these on the taskbar, Alt+Tab and the window's own
    // corner: the .rc's icon, not the one Windows picks when the exe carries
    // none. Set here, not in WM_CREATE: that arrives before GWLP_USERDATA
    // points at us, i.e. while there is no `self` to ask.
    if (HICON big = appIcon(false))
        ::SendMessageW(m_frame, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
    if (HICON compact = appIcon(true))
        ::SendMessageW(m_frame, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(compact));

    // NOTE: DwmExtendFrameIntoClientArea(-1) made the whole window glass on Win10
    // and broke input — do not re-add without the ULW repaint path.
    m_dpi = ::GetDpiForWindow(m_frame);
    // The window was created before the scale was known (DPI awareness is set
    // by main before any window, so this is the monitor's real scale): give it
    // the DIP-scaled size now instead of leaving a 720-pixel box on a 150%
    // screen.
    ::SetWindowPos(m_frame, nullptr, 0, 0, px(ltheme::kWindowWidth, m_dpi),
        px(460, m_dpi), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    // The query line is drawn by us into the frame's back buffer: no child
    // window, so the card, the magnifier and the caret are one surface.
    m_input.attach(m_frame);
    m_input.setDpi(m_dpi);
    m_input.onTextChanged = [this] { armQueryDebounce(); };
    m_input.onRepaint = [this] { invalidateInputRegion(); };

    m_shadow = ::CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        kShadowClass, L"", WS_POPUP, 0, 0, 10, 10,
        nullptr, nullptr, frame.hInstance, nullptr);
    // Icons resolve on a worker thread; it pings this window when one is ready.
    iconCache().setNotify(m_frame, kIconMessage);
    // The preview card's loader works the same way: one line posted back, the
    // panel repaints itself.
    m_previewLoader.attach(m_frame, kPreviewMessage);

    m_brushBg = ::CreateSolidBrush(ltheme::kBg);
    m_brushSel = ::CreateSolidBrush(ltheme::kRowSelected);
    m_brushHover = ::CreateSolidBrush(ltheme::kRowHover);
    m_brushCard = ::CreateSolidBrush(ltheme::kEditBg);
    rebuildFonts();
    layout();
    fitWindowHeight();
    createTrayIcon();
    return true;
}

static void trayNote(const char* what, long a, long b);

void LiteWindow::createTrayIcon()
{
    // The resident box is invisible 99% of the time; a tray icon is the only
    // proof it is alive — and the only way to quit it without the hotkey.
    // Reuses the frame window for callbacks, so a dead UI thread means a dead
    // tray too; that is what the hang watchdog's auto-hide is for.
    //
    // Identity is still (hWnd, uID): a GUID looks tidier but on Windows 10 the
    // shell does not let a fresh process delete a dead one's slot by GUID, and
    // an add on a GUID that a stale icon still holds can be refused — losing
    // the icon is worse than a leftover one. Dead icons from a killed process
    // are the shell's to clear (they go on the first hover over the tray, or
    // with an Explorer restart); what we control is that a normal quit deletes
    // its own.
    const HICON icon = appIcon(true);
    // The box is started by a task with HighestAvailable, so it runs elevated
    // while Explorer does not. UIPI drops the shell's callback message on the
    // way in, and the result is indistinguishable from a dead icon: the click
    // lands in the tray and absolutely nothing happens. Only the two messages
    // the shell needs are opened up; everything else stays filtered.
    ::ChangeWindowMessageFilterEx(m_frame, kTrayMessage, MSGFLT_ALLOW, nullptr);
    static const UINT kTaskbarCreatedMsg = ::RegisterWindowMessageW(L"TaskbarCreated");
    if (kTaskbarCreatedMsg)
        ::ChangeWindowMessageFilterEx(m_frame, kTaskbarCreatedMsg, MSGFLT_ALLOW, nullptr);
    m_tray = NOTIFYICONDATAW {};
    m_tray.cbSize = sizeof m_tray;
    m_tray.hWnd = m_frame;
    m_tray.uID = 1;
    m_tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    m_tray.uCallbackMessage = kTrayMessage;
    m_tray.hIcon = icon;
    wcscpy_s(m_tray.szTip, L"飞舟 · 载着我到山河中穿行");
    // Same slot re-added (a second create(), a reload): clear it first so the
    // shell replaces rather than appends.
    ::Shell_NotifyIconW(NIM_DELETE, &m_tray);
    bool added = ::Shell_NotifyIconW(NIM_ADD, &m_tray) != FALSE;
    if (!added) {
        // A stale slot from a killed instance can refuse the add; one more
        // delete+add is the only thing we can do about it from here.
        ::Shell_NotifyIconW(NIM_DELETE, &m_tray);
        added = ::Shell_NotifyIconW(NIM_ADD, &m_tray) != FALSE;
        lprobe::line("tray.add.retry", 0, added ? 1 : 0, 0);
    }
    if (added) {
        // Version 4 hands clicks over as NIN_* and keeps the tooltip alive;
        // without SETVERSION a replaced slot can stay on the old protocol.
        m_tray.uVersion = NOTIFYICON_VERSION_4;
        ::Shell_NotifyIconW(NIM_SETVERSION, &m_tray);
    } else {
        lprobe::line("tray.add.fail", 0, static_cast<int>(::GetLastError()), 0);
    }
    trayNote("add", added ? 1 : 0, 0);
}

// The window and tray icon, from the .rc this target now compiles. Falls back
// to the stock application icon only if the resource is gone, which is what
// every build before resources/winshunlite.rc looked like.
HICON LiteWindow::appIcon(bool compact) const
{
    const int cx = compact ? ::GetSystemMetrics(SM_CXSMICON) : ::GetSystemMetrics(SM_CXICON);
    int res = 101;
    if (compact) {
        // The tray does not tint what we give it. A single flat glyph on a
        // light taskbar and the same glyph on a dark one cannot both work, so
        // there are two files and the taskbar colour decides. This is also why
        // the icon carries no tile: a pale square disappears on a pale tray.
        DWORD light = 0;
        DWORD bytes = sizeof light;
        HKEY key {};
        if (::RegOpenKeyExW(HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
            ::RegQueryValueExW(key, L"SystemUsesLightTheme", nullptr, nullptr,
                reinterpret_cast<LPBYTE>(&light), &bytes);
            ::RegCloseKey(key);
        }
        res = light ? 102 : 103; // 102 = dark glyph, 103 = pale glyph
    }
    HICON icon = static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(res),
        IMAGE_ICON, cx, cx, LR_DEFAULTCOLOR));
    if (!icon && res != 101)
        icon = static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
            IMAGE_ICON, cx, cx, LR_DEFAULTCOLOR));
    if (!icon)
        icon = ::LoadIconW(nullptr, IDI_APPLICATION);
    return icon;
}

void LiteWindow::destroyTrayIcon()
{
    if (m_tray.hWnd)
        ::Shell_NotifyIconW(NIM_DELETE, &m_tray);
}

// A tray click that "does nothing" leaves no evidence anywhere: no window, no
// error, nothing to look at afterwards. These notes go to a small file in TEMP
// so the next report of "nothing happened" can be answered with what actually
// arrived instead of a guess. Cheap enough to leave in.
static void trayNote(const char* what, long a, long b)
{
    wchar_t path[MAX_PATH] {};    if (!::GetTempPathW(MAX_PATH, path))
        return;
    wcscat_s(path, L"sampan-tray.log");
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"a") == 0 && f) {
        SYSTEMTIME st {};
        ::GetLocalTime(&st);
        std::fprintf(f, "%02d:%02d:%02d %s a=%ld b=%ld\n", st.wHour, st.wMinute, st.wSecond, what, a, b);
        std::fclose(f);
    }
}

// The tray menu lives on a thread of its own.
//
// TrackPopupMenu is a modal loop that waits for a click. Taken in the frame's
// own message loop it wedged the box outright on this machine: nineteen
// right-clicks reached the callback (sampan-tray.log has every one) and not a
// single menu was ever painted, because the foreground handover the menu needs
// never happened — SetForegroundWindow from a background process is refused,
// and the loop then waits forever for an activation that will not come.
//
// Off the UI thread, the worst case is a helper thread parked in a loop nobody
// can see, which is strictly better than a dead search box. The helper owns a
// 1x1 shown window (menus need a real owner), and a 20-second timer ends a menu
// that never became visible, so the thread is never stuck for good either.
namespace {
constexpr UINT kMenuOpen = WM_APP + 20;
constexpr UINT kMenuTimer = 7;
std::atomic<HWND> g_menuFrame {nullptr};
std::atomic<int> g_menuMode {0};
std::atomic<bool> g_menuBusy {false};
}

LRESULT CALLBACK LiteWindow::menuProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case kMenuOpen: {
        if (g_menuBusy.exchange(true))
            return 0;
        HMENU menu = ::CreatePopupMenu();
        if (!menu) {
            g_menuBusy = false;
            return 0;
        }
        ::AppendMenuW(menu, MF_STRING, 1, L"显示搜索框");
        ::AppendMenuW(menu, MF_STRING, 3, L"设置…");
        ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"窗口材质");
        const int mode = g_menuMode.load();
        static const struct { UINT id; const wchar_t* label; } kModes[] = {
            {10, L"自动"}, {11, L"磨砂"}, {12, L"关闭"},
        };
        for (const auto& m : kModes)
            ::AppendMenuW(menu, MF_STRING | (m.id - 10 == static_cast<UINT>(mode) ? MF_CHECKED : 0), m.id, m.label);
        ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        // The line of the song the product is named after, as a fixed label:
        // greyed, not clickable, nothing invented around it.
        ::AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"我们就这样乘着飞舟遨游");
        ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(menu, MF_STRING, 2, L"退出飞舟");
        POINT pt {};
        ::GetCursorPos(&pt);
        // The menu's own window has to be active or Windows tears the popup down
        // before it is painted; borrowing the foreground thread's input queue is
        // the only way a background process can get there.
        const HWND fg = ::GetForegroundWindow();
        const DWORD fgThread = fg ? ::GetWindowThreadProcessId(fg, nullptr) : 0;
        const DWORD mine = ::GetCurrentThreadId();
        const bool attached = fgThread && fgThread != mine && ::AttachThreadInput(fgThread, mine, TRUE);
        ::SetForegroundWindow(hwnd);
        if (attached)
            ::AttachThreadInput(fgThread, mine, FALSE);
        ::SetTimer(hwnd, kMenuTimer, 20000, nullptr); // a menu nobody can see must not live forever
        const DWORD t0 = ::GetTickCount();
        const int cmd = ::TrackPopupMenu(
            menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        const DWORD spent = ::GetTickCount() - t0;
        ::KillTimer(hwnd, kMenuTimer);
        // The documented tray-menu dance: without a message after the menu
        // closes, the next click on the icon does nothing.
        ::PostMessageW(hwnd, WM_NULL, 0, 0);
        ::DestroyMenu(menu);
        g_menuBusy = false;
        trayNote("menu", static_cast<long>(cmd), static_cast<long>(spent));
        if (cmd && g_menuFrame.load())
            ::PostMessageW(g_menuFrame.load(), kMenuPickedMessage, static_cast<WPARAM>(cmd), 0);
        return 0;
    }
    case WM_TIMER:
        if (wp == kMenuTimer)
            ::EndMenu(); // same thread: allowed, and it breaks the modal loop
        return 0;
    default:
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void LiteWindow::showTrayMenu()
{
    // Hand the menu to the helper thread and return at once: the shell's click
    // callback must not be the thing that blocks, whatever the menu does.
    static std::atomic<HWND> helper {nullptr};
    static std::once_flag madeOnce;
    std::call_once(madeOnce, [] {
        std::thread([] {
            const HINSTANCE inst = ::GetModuleHandleW(nullptr);
            WNDCLASSEXW wc {};
            wc.cbSize = sizeof wc;
            wc.lpfnWndProc = &LiteWindow::menuProc;
            wc.hInstance = inst;
            wc.lpszClassName = kMenuThreadClass;
            ::RegisterClassExW(&wc);
            HWND w = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kMenuThreadClass, L"", WS_POPUP,
                -32000, -32000, 1, 1, nullptr, nullptr, inst, nullptr);
            if (!w)
                return;
            ::ShowWindow(w, SW_SHOWNA);
            helper.store(w);
            MSG msg {};
            while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
                ::TranslateMessage(&msg);
                ::DispatchMessageW(&msg);
            }
        }).detach();
    });
    // First click waits for the helper's window; a menu that is a moment late
    // is still a menu, so this is a short bounded wait, not a handshake.
    for (int i = 0; i < 100 && !helper.load(); ++i)
        ::Sleep(10);
    const HWND w = helper.load();
    if (!w)
        return;
    g_menuFrame.store(m_frame);
    g_menuMode.store(m_backdropMode);
    ::PostMessageW(w, kMenuOpen, 0, 0);
}

void LiteWindow::layout()
{
    lprobe::Scope probe("layout");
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
    (void)gap;
    m_inputRect = {padx, pady, w - padx, pady + inputH};
    // The scope tabs take the right end of the query row, as WinShun's do: the
    // card ends where they begin.
    layoutScopeTabs();
    // The type strip sits under the card, one line of chips; the results take
    // what is left down to the status strip.
    const int stripH = px(ltheme::kTypeStripHeight, m_dpi);
    m_typeStripRect = {padx, pady + inputH + px(4, m_dpi), w - padx,
        pady + inputH + px(4, m_dpi) + stripH};
    m_resultsRect = {padx, m_typeStripRect.bottom + px(2, m_dpi), w - padx, h - pady - statusH};
    // Editing the line and getting results both resize the box, and this used
    // to rebuild all four fonts on every one of those resizes: four
    // DeleteObject/CreateFontW round trips inside the UI thread, ~10 ms before
    // the shadow was even touched. Fonts follow the scale, not the size, so
    // they are rebuilt in setDpi() and only handed over here.
    m_input.setDpi(m_dpi);
    m_input.setFont(m_fontTitle);
    m_input.setCard(m_inputRect);
    layoutTypeChips();
    layoutFooterChips();
    layoutFooterIcons();
    layoutPreview();
    applyRoundRegion();
    updateShadow();
}

void LiteWindow::rebuildFonts()
{
    if (m_fontTitle)
        ::DeleteObject(m_fontTitle);
    if (m_fontName)
        ::DeleteObject(m_fontName);
    if (m_fontSub)
        ::DeleteObject(m_fontSub);
    if (m_fontStatus)
        ::DeleteObject(m_fontStatus);
    if (m_fontGlyph)
        ::DeleteObject(m_fontGlyph);
    if (m_fontChipGlyph)
        ::DeleteObject(m_fontChipGlyph);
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
    m_input.setFont(m_fontTitle);
    m_hintWrapW = 0; // the wrap was measured with the old faces
    // The status strip's two icons: ⓘ and the broom, as glyphs of the icon
    // face Windows 10 ships (E946 Info, E894 Clear).
    m_fontGlyph = ::CreateFontW(-px(16, m_dpi), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe MDL2 Assets");
    // The strip's own: a 14 px box, so the ink sits inside it rather than
    // touching its edges (the upstream formula: an even square, 2 x 35%).
    m_fontChipGlyph = ::CreateFontW(-px(13, m_dpi), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe MDL2 Assets");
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
    lprobe::Scope probe("fitWindowHeight", static_cast<int>(m_rows.size()));
    if (!m_frame)
        return;
    const int chrome = px(ltheme::kWindowPadY * 2 + ltheme::kInputHeight
        + ltheme::kTypeStripHeight + ltheme::kStatusHeight + ltheme::kGap + 6, m_dpi);
    const int maxResults = std::max(1, px(ltheme::kWindowMaxHeight, m_dpi) - chrome);
    const int minResults = px(140, m_dpi); // enough room for the empty-state hint
    int content = 0;
    if (m_settingsMode) {
        content = settingsContentHeight();
    } else if (m_helpMode) {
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
    // The settings page is a fixed-size form: it must land at its own height
    // on the first frame, not one row later.
    if (m_settingsMode) {
        if (h != current)
            ::SetWindowPos(m_frame, nullptr, wr.left, wr.top, w, h,
                SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    if (std::abs(h - current) >= oneRow || (m_rows.isEmpty() && h != current) || edge) {
        if (h != current)
            ::SetWindowPos(m_frame, nullptr, wr.left, wr.top, w, h,
                SWP_NOZORDER | SWP_NOACTIVATE);
    }
}// The soft shadow's alpha, built the way the shape actually decomposes:
// a solid interior, four straight bands whose alpha varies along one axis
// only, and four corner patches — the only pixels that need a distance.
// It is the same image as the per-pixel loop it replaces, to the byte
// (see shadowSelfCheck), but a 900x470 canvas stops being 420k square roots:
// the interior becomes a memcpy of one precomputed row and the corners cost
// a few thousand sqrt calls. That loop took 13-21 ms per rebuild, and the
// box rebuilds on every keystroke's resize.
struct ShadowShape {
    float cx = 0, cy = 0, hw = 0, hh = 0, radius = 0, peak = 0, fade = 1;
    BYTE alpha(float qx, float py) const
    {
        const float ox = qx > 0 ? qx : 0.0f;
        const float oy = py > 0 ? py : 0.0f;
        // Not `far`: windows.h still has that as an empty macro.
        const float outer = qx > py ? qx : py;
        const float d = std::sqrt(ox * ox + oy * oy) + (outer < 0 ? outer : 0.0f) - radius;
        // Ring only: inside the window silhouette the shadow must be fully
        // transparent. The box used to be opaque, so a solid peak there was
        // invisible; with a real material it would gray the whole window.
        if (d <= 0.0f)
            return 0;
        float t = 1.0f - d / fade;
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        const float a = peak * t * t * (3.0f - 2.0f * t); // smoothstep falloff
        return static_cast<BYTE>(a * 255.0f + 0.5f);
    }
};

ShadowShape shadowShape(int w, int h, int margin, int offset, float radiusPx)
{
    ShadowShape s;
    s.cx = margin + w / 2.0f;
    s.cy = margin - offset + h / 2.0f;
    s.hw = w / 2.0f;
    s.hh = h / 2.0f;
    s.radius = std::min<float>(radiusPx, std::min(s.hw, s.hh));
    s.peak = static_cast<float>((ltheme::kShadowColor >> 24) & 0xFF) / 255.0f;
    s.fade = margin > 0 ? static_cast<float>(margin) : 1.0f;
    return s;
}

void fillShadowAlpha(BYTE* pxls, int sw, int sh, const ShadowShape& s)
{
    // One row for the straight middle band: there the alpha depends on x
    // alone (py <= 0 makes the y term vanish), so every such row is this row.
    std::vector<uint32_t> midRow(static_cast<size_t>(sw));
    for (int x = 0; x < sw; ++x) {
        const float qx = std::fabs(x + 0.5f - s.cx) - (s.hw - s.radius);
        // -1e9 stands in for "py far inside": the same arithmetic the full
        // formula does, without a second pass over the row.
        const BYTE a = s.alpha(qx, -1e9f);
        midRow[static_cast<size_t>(x)] = static_cast<uint32_t>(a) << 24;
    }
    // The span where qx <= 0: its alpha comes from py alone.
    const int xFirst = static_cast<int>(std::ceil(s.cx - (s.hw - s.radius) - 0.5f));
    const int xLast = static_cast<int>(std::floor(s.cx + (s.hw - s.radius) - 0.5f));
    const int bandFirst = std::max(0, xFirst);
    const int bandLast = std::min(sw - 1, xLast);

    for (int y = 0; y < sh; ++y) {
        auto* row = reinterpret_cast<uint32_t*>(pxls + static_cast<size_t>(y) * sw * 4);
        const float py = std::fabs(y + 0.5f - s.cy) - (s.hh - s.radius);
        if (py <= 0.0f) {
            std::memcpy(row, midRow.data(), static_cast<size_t>(sw) * 4);
            continue;
        }
        // Above or below the straight band: the middle is one value, the two
        // sides are the rounded corners.
        if (bandLast >= bandFirst) {
            const uint32_t flat = static_cast<uint32_t>(s.alpha(-1e9f, py)) << 24;
            for (int x = bandFirst; x <= bandLast; ++x)
                row[x] = flat;
        }
        for (int x = 0; x < bandFirst; ++x) {
            const float qx = std::fabs(x + 0.5f - s.cx) - (s.hw - s.radius);
            row[x] = static_cast<uint32_t>(s.alpha(qx, py)) << 24;
        }
        for (int x = bandLast + 1; x < sw; ++x) {
            const float qx = std::fabs(x + 0.5f - s.cx) - (s.hw - s.radius);
            row[x] = static_cast<uint32_t>(s.alpha(qx, py)) << 24;
        }
    }
}

// The loop this replaced, kept so the decomposition can prove itself: with
// SAMPAN_SHADOW_CHECK=1 every rebuild also builds this and compares.
void fillShadowAlphaReference(BYTE* pxls, int sw, int sh, const ShadowShape& s)
{
    for (int y = 0; y < sh; ++y) {
        BYTE* row = pxls + static_cast<size_t>(y) * sw * 4;
        const float py = std::fabs(y + 0.5f - s.cy) - (s.hh - s.radius);
        for (int x = 0; x < sw; ++x) {
            const float qx = std::fabs(x + 0.5f - s.cx) - (s.hw - s.radius);
            row[x * 4 + 3] = s.alpha(qx, py);
        }
    }
}

void LiteWindow::updateShadow()
{
    lprobe::Scope probe("updateShadow");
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
    const ShadowShape shape = shadowShape(w, h, margin, offset,
        static_cast<float>(px(ltheme::kCornerRadius, m_dpi)));
    fillShadowAlpha(pxls, sw, sh, shape);
    if (lprobe::flag(L"SAMPAN_SHADOW_CHECK")) {
        std::vector<BYTE> reference(static_cast<size_t>(sw) * sh * 4);
        fillShadowAlphaReference(reference.data(), sw, sh, shape);
        int wrong = 0;
        int worst = 0;
        for (size_t i = 3; i < reference.size(); i += 4) {
            const int diff = std::abs(static_cast<int>(pxls[i]) - static_cast<int>(reference[i]));
            if (diff) {
                ++wrong;
                worst = std::max(worst, diff);
            }
        }
        lprobe::line("shadowcheck-mismatch", 0, wrong, false);
        lprobe::line("shadowcheck-worst", 0, worst, false);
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
    m_clickDown = false; // a button held from before the summon is not a click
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
    refreshMaterial(); // real DWM material, or the baked screenshot fallback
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
    ::SetFocus(m_frame);
    m_input.setFocused(true);
    m_input.selectAll();
    m_input.positionIme();
    // Windows may still refuse the foreground grab (it only allows it for the
    // process that owns the foreground or received the last input). Retry for
    // a few rounds; an unactivated box is visible but untypable.
    if (::GetForegroundWindow() != m_frame)
        ::SetTimer(m_frame, kForegroundTimer, 80, nullptr);
    // Click-away watchdog. WM_ACTIVATE/WA_INACTIVE is not enough on its own:
    // clicking the desktop, the taskbar, or a window that refuses activation
    // leaves us active-but-unnotified, and the box just sits there covering the
    // screen. One tick per frame samples the mouse button and the foreground —
    // two cheap API calls, and the press closes the box the moment it happens.
    ::SetTimer(m_frame, kOutsideTimer, kOutsidePollMs, nullptr);
    setRawMouseSink(m_frame, true);
    // Nothing typed yet: the start list (最近修改 / 最近打开) has to be asked
    // for on every summon — the newest files are not the same as last time.
    if (onShown)
        onShown();
}

void LiteWindow::noteLauncherSummon()
{
    // Double-clicking the exe lands a press outside the box; the click-away
    // belt would take that as 'the user moved on' and hide it before it settles.
    m_launcherGrace = ::GetTickCount();
}

void LiteWindow::hide() noexcept
{
    disarmDelete();
    // An open 更多 menu never outlives the box.
    m_menuOpen = false;
    m_menuHover = -1;
    // Neither does the preview card, nor the picture it decoded.
    closePreview();
    // The shadow goes first. It sits *under* the frame, so the frame keeps
    // covering that area until it goes; hiding the frame first left the bare
    // shadow composited on the desktop for as long as the frame's own hide
    // took — a soft dark rounded block where the box used to be, which reads
    // as "the glass did not go away". Measured: frame gone at 172 ms, shadow
    // still on screen, both gone at 192 ms.
    if (m_shadow && ::IsWindowVisible(m_shadow))
        ::ShowWindow(m_shadow, SW_HIDE);
    if (m_frame && ::IsWindowVisible(m_frame)) {
        ::ShowWindow(m_frame, SW_HIDE);
        ::KillTimer(m_frame, kDebounceTimer);
        ::KillTimer(m_frame, kCaretTimer);
        ::KillTimer(m_frame, kOutsideTimer);
        ::KillTimer(m_frame, kScrollTimer);
        ::KillTimer(m_frame, kForegroundTimer);
        ::KillTimer(m_frame, kMaterialCheckTimer);
        setRawMouseSink(m_frame, false);
        m_clickDown = false;
        m_helpTarget = m_helpScroll;
        // A page left open when the box goes away is not a state worth keeping:
        // the next summon starts on the results (or the start list).
        if (m_settingsMode) {
            m_settingsMode = false;
            m_status = m_statusBeforeSettings;
            m_statusBeforeSettings.clear();
        }
        // The back buffer and the baked help page are only worth their memory
        // while the box is on screen; both are rebuilt on the next summon.
        releasePaintSurface();
        releaseHelpPage();
        releaseSettingsPage();
        m_input.setFocused(false);
        // Trimming the working set pages the whole process out and can take
        // hundreds of milliseconds — not something to do between "the user
        // clicked away" and "the box is gone". It rides the same 60 ms sweep as
        // the shadow, which also takes back a shadow that a queued message put
        // back on screen after this function returned.
        if (m_frame)
            ::SetTimer(m_frame, kShadowSweepTimer, 60, nullptr);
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
    m_input.setText(text, true);
    submitQuery();
}

QString LiteWindow::query() const
{
    return m_input.text();
}

// The ⓘ in the status strip does what typing "?" does, without the keystroke.
// atEnd lands on the page's last card — the 排除规则 one the empty page's
// "排除规则…" link points at.
void LiteWindow::showHelp(bool atEnd)
{
    setQuery(QStringLiteral("?"));
    if (!m_helpMode)
        return;
    if (atEnd) {
        m_helpScroll = helpMaxScroll();
        m_helpTarget = m_helpScroll;
        invalidateResultsRegion();
    }
}

void LiteWindow::setNameResults(const QList<ws::SearchResult>& results)
{
    lprobe::Scope probe("setNameResults", static_cast<int>(results.size()));
    if (m_helpMode)
        return; // a late reply to the pre-'?' query must not cover the help page
    m_rows.clear();
    m_rows.reserve(results.size());
    for (const ws::SearchResult& r : results)
        m_rows.append({r, false});
    m_selected = m_rows.isEmpty() ? -1 : 0;
    m_scroll = 0;
    m_scrollTarget = 0;
    fitWindowHeight();
    invalidateResultsRegion();
    selectionChanged();
}

void LiteWindow::clearResults()
{
    disarmDelete();
    m_rows.clear();
    m_selected = -1;
    m_scroll = 0;
    m_scrollTarget = 0;
    fitWindowHeight();
    invalidateResultsRegion();
    if (m_previewOpen)
        closePreview(); // no row under the card any more
}

void LiteWindow::addContentResults(const QList<ws::SearchResult>& results)
{
    if (m_helpMode)
        return;
    const int firstNew = static_cast<int>(m_rows.size());
    for (const ws::SearchResult& r : results)
        m_rows.append({r, true});
    if (m_selected < 0 && !m_rows.isEmpty()) {
        m_selected = 0;
        selectionChanged(); // opens the hit preview in content mode, or refreshes an open card
    }
    fitWindowHeight();
    // Appends only dirty the tail: rows already on screen stay put.
    invalidateRowRange(firstNew, static_cast<int>(m_rows.size()) - 1);
}

void LiteWindow::setStatus(const QString& text)
{
    if (m_helpMode)
        return; // the help page owns the strip; a late search reply must not steal it
    if (m_settingsMode)
        return; // same for the settings page's own line
    m_status = text;
    invalidateStatusStrip();
}

void LiteWindow::setHintOverride(const QString& text)
{
    if (m_hintOverride == text)
        return;
    m_hintOverride = text;
    if (m_rows.isEmpty())
        invalidateResultsRegion();
}

void LiteWindow::setModeBadge(const QString& text)
{
    m_badge = text;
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
    // Typing is a request for results, not for the page: the settings page
    // steps aside and the usual path (below) takes the text.
    if (m_settingsMode)
        closeSettings();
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
            m_scrollTarget = 0;
            m_helpScroll = 0;
            m_helpTarget = 0;
            m_wheelRest = 0;
            m_status = QStringLiteral("帮助 · 滚轮或 ↑↓ 翻看 · 继续输入返回搜索 · Esc 关闭");
            invalidateStatusStrip();
            fitWindowHeight();
            invalidateResultsRegion();
        }
        return; // already showing help: the page is static, nothing to redo
    }
    if (m_helpMode) {
        m_helpMode = false;
        m_helpScroll = 0;
        m_helpTarget = 0;
        // The baked page is ~5 MB and only useful while the page is up; typing
        // again usually means the user is done with it.
        releaseHelpPage();
        m_status.clear();
        invalidateStatusStrip();
        invalidateResultsRegion(); // drop the help page now;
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

void LiteWindow::setRegexMode(bool on)
{
    if (m_regexMode == on)
        return;
    m_regexMode = on;
    invalidateStatusStrip(); // the badge says "正则" while it is on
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

// The file itself, not its path: a DROPFILES block with one wide path, which
// Explorer pastes as a copy, mail clients as an attachment and chat windows as
// a file. Same clipboard slot a drag writes, so Ctrl+V after a drag-to-nowhere
// still works.
void LiteWindow::copySelectedFile()
{
    if (m_selected < 0 || m_selected >= m_rows.size())
        return;
    const QString path = m_rows.at(m_selected).result.path;
    if (path.isEmpty())
        return;
    const std::wstring wpath = QDir::toNativeSeparators(path).toStdWString();
    const SIZE_T bytes = sizeof(DROPFILES) + (wpath.size() + 2) * sizeof(wchar_t);
    if (!::OpenClipboard(m_frame))
        return;
    HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (mem) {
        if (auto* drop = static_cast<DROPFILES*>(::GlobalLock(mem))) {
            drop->pFiles = sizeof(DROPFILES);
            drop->fWide = TRUE;
            wchar_t* list = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(drop)
                + sizeof(DROPFILES));
            std::memcpy(list, wpath.c_str(), wpath.size() * sizeof(wchar_t));
            list[wpath.size()] = L'\0';
            list[wpath.size() + 1] = L'\0'; // double-terminated, as CF_HDROP wants
            ::GlobalUnlock(mem);
            ::EmptyClipboard();
            if (!::SetClipboardData(CF_HDROP, mem))
                ::GlobalFree(mem);
        } else {
            ::GlobalFree(mem);
        }
    }
    ::CloseClipboard();
    setStatus(QStringLiteral("已复制文件"));
}

// The row's right-click menu. Items carry the numbers the keys already use, so
// the menu is a second way to the same actions, never a third behaviour.
void LiteWindow::showRowMenu(int row)
{
    if (row < 0 || row >= m_rows.size() || !m_frame)
        return;
    const Row& r = m_rows.at(row);
    const QString path = r.result.path;
    if (path.isEmpty())
        return;

    HMENU menu = ::CreatePopupMenu();
    if (!menu)
        return;
    ::AppendMenuW(menu, MF_STRING, 1, L"打开");
    ::AppendMenuW(menu, MF_STRING, 2, L"打开所在文件夹");
    ::AppendMenuW(menu, MF_STRING, 3, L"以管理员身份运行");
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING, 4, L"复制路径");
    ::AppendMenuW(menu, MF_STRING, 5, L"复制文件");
    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(menu, MF_STRING, 6, L"删除（回收站）");

    POINT pt {};
    ::GetCursorPos(&pt);
    ::SetForegroundWindow(m_frame); // a popup needs an active owner or it hangs
    const int cmd = ::TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        pt.x, pt.y, 0, m_frame, nullptr);
    ::DestroyMenu(menu);
    if (cmd <= 0)
        return;
    switch (cmd) {
    case 1: activateSelected(); break;
    case 2: if (onReveal) onReveal(); break;
    case 3: if (onRunAsAdmin) onRunAsAdmin(); break;
    case 4: copySelectedPath(); break;
    case 5: copySelectedFile(); break;
    case 6: armDelete(); break;
    }
}

// Leaving the box with the file held down: the shell builds the data object, so
// the drop target gets exactly what Explorer would hand it (a copy, a move, a
// shortcut — the target decides).
void LiteWindow::dragSelected()
{
    if (m_selected < 0 || m_selected >= m_rows.size() || !m_frame)
        return;
    const QString path = m_rows.at(m_selected).result.path;
    if (path.isEmpty())
        return;
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(::SHParseDisplayName(QDir::toNativeSeparators(path).toStdWString().c_str(),
            nullptr, &pidl, 0, nullptr))
        || !pidl)
        return;
    IShellFolder* folder = nullptr;
    PCUITEMID_CHILD child = nullptr;
    IDataObject* data = nullptr;
    if (SUCCEEDED(::SHBindToParent(pidl, IID_IShellFolder, reinterpret_cast<void**>(&folder), &child))
        && folder) {
        folder->GetUIObjectOf(m_frame, 1, &child, IID_IDataObject, nullptr,
            reinterpret_cast<void**>(&data));
        folder->Release();
    }
    ::CoTaskMemFree(pidl);
    if (!data)
        return;
    if (lprobe::on())
        lprobe::line("drag.start", 0, 0, false); // the gesture reached the shell
    DWORD effect = 0;
    ::SHDoDragDrop(m_frame, data, nullptr,
        DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
    data->Release();
}

void LiteWindow::moveSelection(int delta)
{    if (m_rows.isEmpty())
        return;
    const int oldSel = m_selected;
    if (m_selected < 0)
        m_selected = delta > 0 ? 0 : static_cast<int>(m_rows.size()) - 1;
    else
        m_selected = std::clamp(m_selected + delta, 0, static_cast<int>(m_rows.size()) - 1);
    m_scrollChanged = false;
    ensureVisible(m_selected);
    if (m_scrollChanged)
        invalidateResultsRegion();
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
        invalidateResultsRegion();
    else
        invalidateRowRange(std::min(oldSel, m_selected), std::max(oldSel, m_selected));
    selectionChanged();
}

void LiteWindow::pageSelection(int direction)
{
    const int viewH = m_resultsRect.bottom - m_resultsRect.top;
    int rows = 0;
    int y = m_scroll;
    const int bottom = m_scroll + viewH;
    while (y < bottom && rows < static_cast<int>(m_rows.size())) {
        y += rowHeight(m_rows[rows]);
        ++rows;
    }
    moveSelection(direction * std::max(1, rows));
}

void LiteWindow::ensureVisible(int index)
{
    const int viewH = m_resultsRect.bottom - m_resultsRect.top;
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
        m_scrollTarget = next; // keyboard paging lands at once, no glide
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

void LiteWindow::armQueryDebounce()
{
    if (!m_frame)
        return;
    ::KillTimer(m_frame, kDebounceTimer);
    ::SetTimer(m_frame, kDebounceTimer, kDebounceMs, nullptr);
}

void LiteWindow::invalidateInputRegion()
{
    if (!m_frame || m_inputRect.right <= m_inputRect.left)
        return;
    // Two pixels of slack for the focus ring drawn outside the card.
    RECT rc = m_inputRect;
    ::InflateRect(&rc, px(3, m_dpi), px(3, m_dpi));
    ::InvalidateRect(m_frame, &rc, FALSE);
}

// The footer's chips and the 更多 menu, measured once per layout: a click tests
// the same rects the paint drew, so the two can never disagree.
// ⓘ and the clear-history broom, at the right end of the status strip. Fixed
// positions (no measuring, no font metrics needed for the glyphs): the two
// squares are what paintStatus draws and what a click tests.
void LiteWindow::layoutFooterIcons()
{
    m_iconInfo = RECT {};
    m_iconBroom = RECT {};
    if (!m_frame)
        return;
    RECT rc {};
    ::GetClientRect(m_frame, &rc);
    const int statusH = px(ltheme::kStatusHeight, m_dpi);
    const int size = px(22, m_dpi);
    const int gap = px(2, m_dpi);
    const int edge = px(8, m_dpi);
    const int top = rc.bottom - statusH + (statusH - size) / 2;
    m_iconBroom = RECT {rc.right - edge - size, top, rc.right - edge, top + size};
    m_iconInfo = RECT {m_iconBroom.left - gap - size, top, m_iconBroom.left - gap, top + size};
}

int LiteWindow::footerIconAt(int x, int y) const
{
    const POINT pt {x, y};
    if (::PtInRect(&m_iconInfo, pt))
        return 0;
    if (::PtInRect(&m_iconBroom, pt))
        return 1;
    return -1;
}

void LiteWindow::setLeftOutFolders(int count)
{
    if (m_leftOutFolders == count)
        return;
    m_leftOutFolders = count;
    if (m_rows.isEmpty() && !m_helpMode)
        invalidateResultsRegion(); // the empty page's honesty line changed
}

void LiteWindow::setExcludeRules(const QStringList& paths, const QStringList& names)
{
    m_excludePaths = paths;
    m_excludeNames = names;
    g_excludeCard.clear();
    for (const QString& path : paths)
        g_excludeCard.append(QStringLiteral("目录\t%1").arg(path));
    for (const QString& name : names)
        g_excludeCard.append(QStringLiteral("名称\t%1").arg(name));
    g_excludeKeys.clear();
    g_excludeTexts.clear();
    g_excludeItems.clear();
    g_excludeCardBuilt = false;
    releaseHelpPage(); // rebuilt with the 排除规则 card on the next paint
}

void LiteWindow::layoutFooterChips()
{
    m_footerChips.clear();
    if (!m_frame || !m_fontStatus || m_footerLabels.isEmpty())
        return;
    RECT rc {};
    ::GetClientRect(m_frame, &rc);
    const int statusH = px(ltheme::kStatusHeight, m_dpi);
    RECT strip {0, rc.bottom - statusH, rc.right, rc.bottom};
    HDC dc = ::GetDC(m_frame);
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
    const int gapX = px(3, m_dpi);
    const int padX = px(12, m_dpi);
    int x = strip.left + px(6, m_dpi);
    for (int i = 0; i < m_footerLabels.size(); ++i) {
        SIZE sz {};
        ::GetTextExtentPoint32W(dc, u16(m_footerLabels[i]),
            static_cast<int>(m_footerLabels[i].size()), &sz);
        // The 更多 chip carries a caret after its word.
        const int extra = i == m_footerLabels.size() - 1 && !m_menuItems.isEmpty() ? px(10, m_dpi) : 0;
        const int w = sz.cx + padX + extra;
        m_footerChips.push_back({i, {x, strip.top, x + w, strip.bottom}, m_footerLabels[i]});
        x += w + gapX;
    }
    // The menu sits above the 更多 chip, as tall as its rows.
    if (!m_menuItems.isEmpty() && m_footerChips.size() == static_cast<std::size_t>(m_footerLabels.size())) {
        const Chip& more = m_footerChips.back();
        const int itemH = px(28, m_dpi);
        const int w = px(150, m_dpi);
        RECT r {more.rc.left, strip.top - px(4, m_dpi) - itemH * static_cast<int>(m_menuItems.size()),
            more.rc.left + w, strip.top - px(4, m_dpi)};
        if (r.right > rc.right - px(6, m_dpi)) { // keep it inside the window
            const int shift = r.right - (rc.right - px(6, m_dpi));
            r.left -= shift;
            r.right -= shift;
        }
        m_menuRect = r;
    }
    ::SelectObject(dc, oldFont);
    ::ReleaseDC(m_frame, dc);
}

// 全部 / 文件 / 内容 at the right of the query row: the card ends where they
// begin, so the typed words never run underneath. 文件 reserves the width of
// 文件夹: the smaller label must not make the row jump when it appears.
void LiteWindow::layoutScopeTabs()
{
    m_scopeChips.clear();
    if (!m_frame || !m_fontStatus)
        return;
    RECT rc {};
    ::GetClientRect(m_frame, &rc);
    const int padx = px(ltheme::kWindowPadX, m_dpi);
    const int inputH = px(ltheme::kInputHeight, m_dpi);
    const int tabH = std::min(inputH - px(4, m_dpi), px(26, m_dpi));
    const int padX = px(12, m_dpi);
    const int gap = px(3, m_dpi);
    const QStringList labels {QStringLiteral("全部"), QStringLiteral("文件"),
        QStringLiteral("内容")};

    HDC dc = ::GetDC(m_frame);
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
    int widths[3] {};
    SIZE sz {};
    ::GetTextExtentPoint32W(dc, u16(labels[0]), static_cast<int>(labels[0].size()), &sz);
    widths[0] = sz.cx + padX;
    ::GetTextExtentPoint32W(dc, u16(QStringLiteral("文件夹")), 3, &sz);
    widths[1] = sz.cx + padX;
    ::GetTextExtentPoint32W(dc, u16(labels[2]), static_cast<int>(labels[2].size()), &sz);
    widths[2] = sz.cx + padX;
    ::SelectObject(dc, oldFont);
    ::ReleaseDC(m_frame, dc);

    int right = rc.right - padx;
    int left = right - (widths[0] + widths[1] + widths[2] + gap * 2);
    // Nothing typed and nothing to choose: the box still shows them, as the
    // upstream launcher does, but never at the cost of the field itself.
    if (left < rc.left + px(200, m_dpi))
        return;
    const int top = px(ltheme::kWindowPadY, m_dpi) + (inputH - tabH) / 2;
    for (int i = 0; i < 3; ++i) {
        const QString text = (i == 1 && m_scopeFolders) ? QStringLiteral("文件夹") : labels[i];
        m_scopeChips.push_back({i, {left, top, left + widths[i], top + tabH}, text});
        left += widths[i] + gap;
    }
    // The card gives its right end to them.
    m_inputRect.right = m_scopeChips.front().rc.left - px(8, m_dpi);
}

void LiteWindow::setFooterChoices(const QStringList& labels, int current,
    const QStringList& menu, int menuCurrent)
{
    const bool same = labels == m_footerLabels && current == m_footerCurrent
        && menu == m_menuItems && menuCurrent == m_menuCurrent;
    m_footerLabels = labels;
    m_footerCurrent = current;
    m_menuItems = menu;
    m_menuCurrent = menuCurrent;
    if (!same) {
        if (m_menuOpen && menu.isEmpty())
            m_menuOpen = false;
        m_footerHover = -1;
        layoutFooterChips();
        invalidateStatusStrip();
    }
}

void LiteWindow::setScopeTab(int tab, bool folders)
{
    tab = std::clamp(tab, 0, 2);
    const bool changed = tab != m_scopeTab || folders != m_scopeFolders;
    if (!changed)
        return;
    m_scopeTab = tab;
    m_scopeFolders = folders;
    if (m_frame) {
        RECT wr {};
        if (::GetWindowRect(m_frame, &wr)) {
            const int targetW = px(tab == 2 ? ltheme::kContentWindowWidth : ltheme::kWindowWidth, m_dpi);
            const int currentW = wr.right - wr.left;
            if (currentW != targetW) {
                const int x = wr.left - (targetW - currentW) / 2;
                ::SetWindowPos(m_frame, nullptr, x, wr.top, targetW, wr.bottom - wr.top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
    }
    layout(); // the 文件 tab's width may change, and so may the card's
    invalidateInputRegion();
    invalidateStatusStrip();
}

int LiteWindow::footerChoiceAt(int x, int y) const
{
    POINT pt {x, y};
    for (const Chip& chip : m_footerChips)
        if (::PtInRect(&chip.rc, pt))
            return chip.id;
    return -1;
}

int LiteWindow::scopeTabAt(int x, int y) const
{
    POINT pt {x, y};
    for (const Chip& chip : m_scopeChips)
        if (::PtInRect(&chip.rc, pt))
            return chip.id;
    return -1;
}

int LiteWindow::menuItemAt(int x, int y) const
{
    if (!m_menuOpen || m_menuItems.isEmpty())
        return -1;
    POINT pt {x, y};
    if (!::PtInRect(&m_menuRect, pt))
        return -1;
    const int itemH = (m_menuRect.bottom - m_menuRect.top) / static_cast<int>(m_menuItems.size());
    const int index = (y - m_menuRect.top) / std::max(1, itemH);
    return index >= 0 && index < m_menuItems.size() ? index : -1;
}

void LiteWindow::openSortMenu()
{
    if (m_menuItems.isEmpty() || m_menuOpen)
        return;
    m_menuOpen = true;
    m_menuHover = -1;
    layoutFooterChips();
    RECT rc = m_menuRect;
    ::InflateRect(&rc, px(2, m_dpi), px(2, m_dpi));
    ::InvalidateRect(m_frame, &rc, FALSE);
}

void LiteWindow::closeSortMenu()
{
    if (!m_menuOpen)
        return;
    m_menuOpen = false;
    m_menuHover = -1;
    RECT rc = m_menuRect;
    ::InflateRect(&rc, px(2, m_dpi), px(2, m_dpi));
    ::InvalidateRect(m_frame, &rc, FALSE);
}

void LiteWindow::chooseMenuRow(int index)
{
    if (index < 0 || index >= m_menuItems.size())
        return;
    closeSortMenu();
    if (onMenuChoice)
        onMenuChoice(index);
}

void LiteWindow::paintFooterChips(HDC dc, int& x)
{
    // The help page owns the strip: its own line of keys, not the sort chips.
    if (m_footerChips.empty() || m_helpMode)
        return;
    ::SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
    HPEN pen = ::CreatePen(PS_SOLID, 1, ltheme::kEditBorder);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    HBRUSH pill = ::CreateSolidBrush(ltheme::kEditBg);
    HBRUSH hover = ::CreateSolidBrush(ltheme::kRowHover);
    for (const Chip& chip : m_footerChips) {
        const bool active = chip.id == m_footerCurrent;
        const bool hot = chip.id == m_footerHover;
        RECT rc = chip.rc;
        ::InflateRect(&rc, 0, -px(4, m_dpi));
        if (active || hot) {
            HGDIOBJ oldBrush = ::SelectObject(dc, active ? pill : hover);
            ::RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom,
                px(9, m_dpi), px(9, m_dpi));
            ::SelectObject(dc, oldBrush);
        }
        ::SetTextColor(dc, active ? ltheme::kTitle : ltheme::kSub);
        RECT tr = chip.rc;
        const bool caret = chip.id == m_footerChips.size() - 1 && !m_menuItems.isEmpty();
        if (caret)
            tr.right -= px(10, m_dpi);
        ::DrawTextW(dc, u16(chip.text), -1, &tr,
            DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
        if (caret) {
            // A small triangle, not a font glyph: nothing here may trigger
            // system font fallback.
            const int cx = tr.right + px(5, m_dpi);
            const int cy = (rc.top + rc.bottom) / 2;
            POINT tri[3] {{cx - px(3, m_dpi), cy - px(2, m_dpi)},
                {cx + px(3, m_dpi), cy - px(2, m_dpi)}, {cx, cy + px(3, m_dpi)}};
            HGDIOBJ oldB = ::SelectObject(dc, ::GetStockObject(NULL_BRUSH));
            HBRUSH solid = ::CreateSolidBrush(ltheme::kSub);
            HGDIOBJ oldBB = ::SelectObject(dc, solid);
            ::Polygon(dc, tri, 3);
            ::SelectObject(dc, oldBB);
            ::DeleteObject(solid);
            ::SelectObject(dc, oldB);
        }
    }
    ::SelectObject(dc, oldPen);
    ::DeleteObject(pill);
    ::DeleteObject(hover);
    ::DeleteObject(pen);
    ::SelectObject(dc, oldFont);
    x = m_footerChips.back().rc.right + px(10, m_dpi);
}

void LiteWindow::paintScopeTabs(HDC dc)
{
    if (m_scopeChips.empty())
        return;
    ::SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
    HPEN pen = ::CreatePen(PS_SOLID, 1, ltheme::kEditBorder);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    HBRUSH pill = ::CreateSolidBrush(ltheme::kEditBg);
    for (const Chip& chip : m_scopeChips) {
        const bool active = chip.id == m_scopeTab;
        if (active) {
            HGDIOBJ oldBrush = ::SelectObject(dc, pill);
            ::RoundRect(dc, chip.rc.left, chip.rc.top, chip.rc.right, chip.rc.bottom,
                px(10, m_dpi), px(10, m_dpi));
            ::SelectObject(dc, oldBrush);
        }
        ::SetTextColor(dc, active ? ltheme::kTitle : ltheme::kSub);
        RECT tr = chip.rc;
        ::DrawTextW(dc, u16(chip.text), -1, &tr,
            DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    }
    ::SelectObject(dc, oldPen);
    ::DeleteObject(pill);
    ::DeleteObject(pen);
    ::SelectObject(dc, oldFont);
}

// The 更多 menu: a card over the list, above the chip that opened it.
void LiteWindow::paintSortMenu(HDC dc)
{
    if (!m_menuOpen || m_menuItems.isEmpty())
        return;
    const int rad = px(10, m_dpi) * 2;
    // Its own soft edge: a hairline plus a white card, no shadow window.
    HBRUSH card = ::CreateSolidBrush(ltheme::kEditBg);
    HPEN pen = ::CreatePen(PS_SOLID, 1, ltheme::kEditBorder);
    HGDIOBJ oldBrush = ::SelectObject(dc, card);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    ::RoundRect(dc, m_menuRect.left, m_menuRect.top, m_menuRect.right, m_menuRect.bottom, rad, rad);
    ::SelectObject(dc, oldBrush);
    ::SelectObject(dc, oldPen);

    HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
    ::SetBkMode(dc, TRANSPARENT);
    const int itemH = (m_menuRect.bottom - m_menuRect.top) / static_cast<int>(m_menuItems.size());
    HBRUSH hot = ::CreateSolidBrush(ltheme::kRowHover);
    for (int i = 0; i < m_menuItems.size(); ++i) {
        RECT row {m_menuRect.left, m_menuRect.top + itemH * i, m_menuRect.right,
            m_menuRect.top + itemH * (i + 1)};
        if (i == m_menuHover) {
            HGDIOBJ oldB = ::SelectObject(dc, hot);
            HGDIOBJ oldP = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
            RECT in = row;
            ::InflateRect(&in, -px(4, m_dpi), 0);
            ::RoundRect(dc, in.left, in.top, in.right, in.bottom, px(6, m_dpi), px(6, m_dpi));
            ::SelectObject(dc, oldB);
            ::SelectObject(dc, oldP);
        }
        if (i == m_menuCurrent) { // the one in force: a bar, not a font tick
            RECT bar {row.left + px(8, m_dpi), row.top + px(8, m_dpi),
                row.left + px(10, m_dpi), row.bottom - px(8, m_dpi)};
            HBRUSH accent = ::CreateSolidBrush(ltheme::kBadgeBg);
            ::FillRect(dc, &bar, accent);
            ::DeleteObject(accent);
        }
        ::SetTextColor(dc, i == m_menuCurrent ? ltheme::kTitle : ltheme::kSub);
        RECT text {row.left + px(18, m_dpi), row.top, row.right - px(10, m_dpi), row.bottom};
        ::DrawTextW(dc, u16(m_menuItems[i]), -1, &text,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    }
    ::DeleteObject(hot);
    ::SelectObject(dc, oldFont);
    ::DeleteObject(card);
    ::DeleteObject(pen);
}

void LiteWindow::invalidateStatusStrip(){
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
    if (m_scopeTab == 2 && m_previewEnabled && m_selected >= 0 && m_selected < m_rows.size()
        && m_rows.at(m_selected).content && !m_previewOpen) {
        m_previewOpen = true;
        layoutPreview();
    }
    // The card follows the selection: walking the list with the arrow keys
    // re-previews, which is the point of having it open.
    if (m_previewOpen)
        requestPreview();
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

void LiteWindow::invalidateResultsRegion()
{
    // Content changed: whatever the buffer shows is stale, so the next paint
    // has to lay the rows out again instead of shifting them.
    m_surfScroll = -1;
    m_scrollShift = false;
    if (!m_frame || m_resultsRect.right <= m_resultsRect.left)
        return;
    ::InvalidateRect(m_frame, &m_resultsRect, FALSE);
}

void LiteWindow::invalidateListScroll()
{
    if (!m_frame || m_resultsRect.right <= m_resultsRect.left)
        return;
    m_scrollShift = true;
    ::InvalidateRect(m_frame, &m_resultsRect, FALSE);
}

// How far the list can scroll before the last row sits at the bottom edge.
int LiteWindow::maxResultScroll() const
{
    const int viewH = m_resultsRect.bottom - m_resultsRect.top;
    if (viewH <= 0)
        return 0;
    int total = 0;
    for (const Row& row : m_rows)
        total += rowHeight(row);
    return std::max(0, total - viewH);
}

// One timer for the glide; each tick moves a fraction of what is left, so a
// burst of wheel notches lands as one smooth run instead of per-notch jumps.
void LiteWindow::startListScroll()
{
    if (!m_frame)
        return;
    if (m_scrollTarget != m_scroll)
        ::SetTimer(m_frame, kListScrollTimer, kScrollFrameMs, nullptr);
    else
        ::KillTimer(m_frame, kListScrollTimer);
}

void LiteWindow::invalidateTypeStrip()
{
    if (!m_frame || m_typeStripRect.right <= m_typeStripRect.left)
        return;
    ::InvalidateRect(m_frame, &m_typeStripRect, FALSE);
}

// The chips, left to right: 不限, 文件夹, then the kinds. Measured once per
// layout (not per frame): a chip is one short string, and a click tests the
// same rects the paint drew.
namespace {

// One kind's icon, from the face Windows 10 ships. The strip is laid out by
// the box, not the ink, so the names line up whether a glyph is wider or
// narrower than its cell (upstream's TypeStrip.qml does the same).
wchar_t typeGlyph(const char* keyword)
{
    const QString id = QString::fromLatin1(keyword);
    if (id == QLatin1String("documents"))
        return 0xE8A5; // a page
    if (id == QLatin1String("pictures"))
        return 0xEB9F; // a photo
    if (id == QLatin1String("videos"))
        return 0xE714; // a camera
    if (id == QLatin1String("audio"))
        return 0xE8D6; // notes
    if (id == QLatin1String("archives"))
        return 0xE7B8; // a box
    if (id == QLatin1String("programs"))
        return 0xE756; // a window with a prompt
    if (id == QLatin1String("ebooks"))
        return 0xE82D; // a book
    if (id == QLatin1String("code"))
        return 0xE943; // braces
    return 0;
}

// A colour laid over another at `percent` of the way (0..100): the count's wash
// and the rest are drawn flat, so the mix is computed rather than alpha-blended
// — one solid brush instead of a layer per chip.
COLORREF mixColor(COLORREF base, COLORREF ink, int percent)
{
    const auto part = [percent](int b, int i) {
        return (b * (100 - percent) + i * percent + 50) / 100;
    };
    return RGB(part(GetRValue(base), GetRValue(ink)), part(GetGValue(base), GetGValue(ink)),
        part(GetBValue(base), GetBValue(ink)));
}

} // namespace

void LiteWindow::layoutTypeChips()
{
    m_chips.clear();
    if (!m_frame || !m_fontStatus || m_typeStripRect.right <= m_typeStripRect.left)
        return;
    HDC dc = ::GetDC(m_frame);
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
    const int lead = px(9, m_dpi);      // from the chip's left edge to its icon
    const int iconBox = px(14, m_dpi);  // the even square the glyph sits in
    const int iconGap = px(4, m_dpi);   // icon to name
    const int tail = px(9, m_dpi);      // after the name (or the count)
    const int pillGap = px(5, m_dpi);   // name to the count's wash
    const int pillPad = px(4, m_dpi);   // wash beside its number
    const int pillMin = px(16, m_dpi);  // a one-digit wash is still this wide
    // The strip has no scroll of its own, so it has to fit: the roomiest
    // arrangement that does wins. Numbers go before icons do (they are the
    // extra), and the gaps tighten before either is dropped.
    const auto build = [&](bool withCounts, int gapX, int chipLead, int chipTail) {
        std::vector<Chip> chips;
        int x = m_typeStripRect.left + px(1, m_dpi);
        const auto add = [&](const QString& text, int id, qint64 count, wchar_t glyph, bool square) {
            Chip chip;
            chip.id = id;
            chip.text = text;
            chip.glyph = glyph;
            chip.square = square;
            chip.iconX = chipLead;
            chip.iconSide = iconBox;
            SIZE sz {};
            ::GetTextExtentPoint32W(dc, u16(text), static_cast<int>(text.size()), &sz);
            chip.nameW = sz.cx;
            int w = chipLead;
            if (glyph || square) {
                chip.nameX = chipLead + iconBox + iconGap;
                w = chip.nameX;
            } else {
                chip.nameX = chipLead;
            }
            w += sz.cx;
            // The count rides after the name in its own wash: a preview of what
            // clicking the chip would leave, not part of the name. 0 is shown as
            // 0 — a chip that silently dropped its number would read as "still
            // counting" and its width would jump when the numbers arrived.
            if (withCounts && count >= 0 && m_fontSub) {
                // Grouped, not "9999+": a wide query really has a million and
                // a half of matches, and a number that big is read in thousands
                // (1,500,000) rather than truncated to a placeholder that says
                // nothing about how much was left.
                chip.count = groupedCount(count);
                if (m_countsApproximate)
                    chip.count.prepend(QStringLiteral("约 "));
                HGDIOBJ sub = ::SelectObject(dc, m_fontSub);
                SIZE cs {};
                ::GetTextExtentPoint32W(dc, u16(chip.count), static_cast<int>(chip.count.size()), &cs);
                ::SelectObject(dc, sub);
                chip.countW = cs.cx;
                chip.pillX = w + pillGap;
                chip.pillW = std::max(pillMin, static_cast<int>(cs.cx) + 2 * pillPad);
                w = chip.pillX + chip.pillW;
            }
            w += chipTail;
            chip.rc = RECT {x, m_typeStripRect.top, x + w, m_typeStripRect.bottom};
            chips.push_back(std::move(chip));
            x += w + gapX;
        };
        add(QStringLiteral("不限"), -1, m_countAll, 0, true);
        add(QStringLiteral("文件夹"), -2, m_countFolders, 0xE8B7, false);
        for (int i = 0; i < fileTypeCount(); ++i) {
            const LiteFileType* type = fileTypeAt(i);
            add(QString::fromWCharArray(type->name), i,
                i < m_typeCounts.size() ? m_typeCounts[i] : -1, typeGlyph(type->keyword), false);
        }
        return chips;
    };
    // Always the roomiest arrangement: the strip scrolls instead of dropping
    // its numbers, so what a chip would leave is never hidden just because the
    // window is narrow.
    m_chips = build(true, px(4, m_dpi), lead, tail);
    m_stripContentW = m_chips.empty() ? 0 : static_cast<int>(m_chips.back().rc.right)
            - m_typeStripRect.left;
    const int room = static_cast<int>(m_typeStripRect.right - m_typeStripRect.left) - px(6, m_dpi);
    m_stripShift = std::clamp(m_stripShift, 0, std::max(0, m_stripContentW - room));
    ::SelectObject(dc, oldFont);
    ::ReleaseDC(m_frame, dc);
}

void LiteWindow::setTypeCounts(qint64 all, qint64 folders, const QList<qint64>& types)
{
    m_countAll = all;
    m_countFolders = folders;
    m_typeCounts = types;
    layoutTypeChips();
    invalidateTypeStrip();
}

void LiteWindow::setCountsApproximate(bool approximate)
{
    if (m_countsApproximate == approximate)
        return;
    m_countsApproximate = approximate;
    layoutTypeChips();
    invalidateTypeStrip();
}

void LiteWindow::clearTypeCounts()
{
    if (m_typeCounts.isEmpty() && m_countAll < 0 && m_countFolders < 0)
        return;
    m_countAll = -1;
    m_countFolders = -1;
    m_typeCounts.clear();
    layoutTypeChips();
    invalidateTypeStrip();
}

int LiteWindow::typeChipAt(int x, int y) const
{
    POINT pt {x, y};
    for (const Chip& chip : m_chips) {
        RECT rc = chip.rc;
        rc.left -= m_stripShift;
        rc.right -= m_stripShift;
        if (::PtInRect(&rc, pt))
            return chip.id;
    }
    return -3; // no chip there
}

void LiteWindow::setTypeChip(int chip)
{
    if (m_typeChip == chip)
        return;
    m_typeChip = chip;
    invalidateTypeStrip();
}

void LiteWindow::paintTypeStrip(HDC dc)
{
    if (m_typeStripRect.right <= m_typeStripRect.left)
        return;
    // The strip is part of the material: nothing to fill, only the chips.
    ::SetBkMode(dc, TRANSPARENT);
    // Clipped to its own band: a scrolled row must not paint over the query
    // row above or the list below.
    const int savedDc = ::SaveDC(dc);
    ::IntersectClipRect(dc, m_typeStripRect.left, m_typeStripRect.top, m_typeStripRect.right,
        m_typeStripRect.bottom);
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
    HPEN pen = ::CreatePen(PS_SOLID, 1, ltheme::kEditBorder);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    HBRUSH pill = ::CreateSolidBrush(ltheme::kEditBg);
    const int blockSide = px(9, m_dpi);
    const int pillRadius = px(8, m_dpi);
    for (const Chip& chip : m_chips) {
        const bool active = chip.id == m_typeChip;
        RECT rc = chip.rc;
        rc.left -= m_stripShift;
        rc.right -= m_stripShift;
        if (rc.right < m_typeStripRect.left || rc.left > m_typeStripRect.right)
            continue; // scrolled out of the band
        if (active) {
            HGDIOBJ oldBrush = ::SelectObject(dc, pill);
            ::RoundRect(dc, rc.left, rc.top + px(3, m_dpi), rc.right, rc.bottom - px(3, m_dpi),
                px(9, m_dpi), px(9, m_dpi));
            ::SelectObject(dc, oldBrush);
        }
        const COLORREF ink = active ? ltheme::kTitle : ltheme::kSub;
        // 不限 has no glyph: a solid block, the same ink as the name it stands
        // for. Every other chip's icon is a glyph in the icon face, coloured
        // one step quieter than its name until the chip is on.
        if (chip.glyph) {
            HGDIOBJ glyphFont = ::SelectObject(dc, m_fontChipGlyph);
            ::SetTextColor(dc, ink);
            RECT ib {rc.left + chip.iconX, rc.top, rc.left + chip.iconX + chip.iconSide, rc.bottom};
            const wchar_t ch[2] {chip.glyph, 0};
            ::DrawTextW(dc, ch, 1, &ib, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
            ::SelectObject(dc, glyphFont);
        } else if (chip.square) {
            const int cx = rc.left + chip.iconX + chip.iconSide / 2;
            const int cy = (rc.top + rc.bottom) / 2;
            HBRUSH block = ::CreateSolidBrush(ink);
            HGDIOBJ oldBrush = ::SelectObject(dc, block);
            HGDIOBJ brushPen = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
            ::RoundRect(dc, cx - blockSide / 2, cy - blockSide / 2, cx + blockSide / 2 + 1,
                cy + blockSide / 2 + 1, px(3, m_dpi), px(3, m_dpi));
            ::SelectObject(dc, brushPen);
            ::SelectObject(dc, oldBrush);
            ::DeleteObject(block);
        }
        ::SetTextColor(dc, ink);
        RECT tr = rc;
        tr.left = rc.left + chip.nameX;
        ::DrawTextW(dc, u16(chip.text), -1, &tr,
            DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_NOPREFIX);
        if (!chip.count.isEmpty()) {
            // The number sits in a faint wash of its own name's colour, a
            // shade quieter while it is 0 — there, but not shouting.
            const bool any = chip.count != QLatin1String("0");
            HBRUSH wash = ::CreateSolidBrush(
                mixColor(ltheme::kEditBg, ink, any ? 12 : 6));
            HGDIOBJ oldBrush = ::SelectObject(dc, wash);
            HGDIOBJ brushPen = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
            const int top = (rc.top + rc.bottom) / 2 - px(8, m_dpi);
            ::RoundRect(dc, rc.left + chip.pillX, top, rc.left + chip.pillX + chip.pillW,
                top + px(16, m_dpi), pillRadius, pillRadius);
            ::SelectObject(dc, brushPen);
            ::SelectObject(dc, oldBrush);
            ::DeleteObject(wash);
            HGDIOBJ sub = ::SelectObject(dc, m_fontSub);
            RECT cr = rc;
            cr.left = rc.left + chip.pillX;
            cr.right = cr.left + chip.pillW;
            ::SetTextColor(dc, ink);
            ::DrawTextW(dc, u16(chip.count), -1, &cr,
                DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
            ::SelectObject(dc, sub);
        }
    }
    ::SelectObject(dc, oldPen);
    ::DeleteObject(pen);
    ::DeleteObject(pill);
    ::SelectObject(dc, oldFont);
    ::RestoreDC(dc, savedDc);
}

void LiteWindow::invalidateRowRange(int first, int last)
{
    if (!m_frame || first > last || first >= m_rows.size())
        return;
    last = std::min(last, static_cast<int>(m_rows.size()) - 1);
    RECT rc = m_resultsRect;
    // Rows stack from -m_scroll downward; find the pixel span of [first,last]
    // inside the list area, then map it to client coords for the frame.
    int y = m_resultsRect.top - m_scroll;
    LONG top = m_resultsRect.bottom, bottom = m_resultsRect.top;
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
        ::InvalidateRect(m_frame, &rc, FALSE);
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

void LiteWindow::releaseBackdrop()
{
    if (m_glassDc) {
        if (m_glassOld)
            ::SelectObject(m_glassDc, m_glassOld);
        ::DeleteDC(m_glassDc);
        m_glassDc = nullptr;
        m_glassOld = nullptr;
    }
    if (m_glassBmp) {
        ::DeleteObject(m_glassBmp);
        m_glassBmp = nullptr;
    }
    m_glassW = 0;
    m_glassH = 0;
}

// One screen read-back at quarter resolution: what sits behind the box,
// before we cover it. Shared by the baked material (sampleBackdrop) and
// the real-material self-check, which needs the same picture to compare
// against once the window is up.
LiteWindow::QuarterBackdrop LiteWindow::grabQuarterBackdrop()
{
    QuarterBackdrop q;
    if (!m_frame || ::IsWindowVisible(m_frame))
        return q; // a visible box would photograph itself

    RECT wr {};
    ::GetWindowRect(m_frame, &wr);
    const int w = wr.right - wr.left;
    const int h = px(ltheme::kWindowMaxHeight, m_dpi); // tallest the box can get
    if (w <= 1 || h <= 1)
        return q;

    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    const int sw = std::max(1, w / 4);
    const int sh = std::max(1, h / 4);
    bmi.bmiHeader.biWidth = sw;
    bmi.bmiHeader.biHeight = -sh;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC screen = ::GetDC(nullptr);
    if (!screen)
        return q;
    void* bits = nullptr;
    HBITMAP bmp = ::CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HDC dc = bmp ? ::CreateCompatibleDC(screen) : nullptr;
    bool ok = dc && bits;
    HGDIOBJ old = nullptr;
    if (ok) {
        old = ::SelectObject(dc, bmp);
        // Nearest-neighbour, not HALFTONE: the readback is the expensive part and
        // HALFTONE here cost 26 ms against 5 ms. Two box passes smear the result
        // anyway, so the filtering bought nothing anyone can see under the veil.
        ::SetStretchBltMode(dc, COLORONCOLOR);
        // A locked session, a DRM surface or a remote desktop gives nothing
        // back here; the box then keeps its flat #F5F5F7 and looks intentional.
        lprobe::Scope cap("glass.capture");
        ok = ::StretchBlt(dc, 0, 0, sw, sh, screen, wr.left, wr.top, w, h, SRCCOPY) != FALSE;
    }
    ::ReleaseDC(nullptr, screen);
    if (ok) {
        const auto* p = static_cast<const BYTE*>(bits);
        q.px.assign(p, p + static_cast<size_t>(sw) * sh * 4);
        q.w = sw;
        q.h = sh;
        q.ok = true;
    }
    if (dc) {
        ::SelectObject(dc, old);
        ::DeleteDC(dc);
    }
    if (bmp)
        ::DeleteObject(bmp);
    return q;
}

// Blur + veil + upscale a quarter-res capture into the full-size material
// bitmap paintBackground blits. No screen read here, so it also serves the
// self-check's fallback: the pre-show capture is still good.
void LiteWindow::bakeQuarterBackdrop(const QuarterBackdrop& q, int veil)
{
    if (!q.ok || !m_frame)
        return;
    RECT wr {};
    ::GetWindowRect(m_frame, &wr);
    const int w = wr.right - wr.left;
    const int h = px(ltheme::kWindowMaxHeight, m_dpi);
    if (w <= 1 || h <= 1 || q.w <= 0 || q.h <= 0)
        return;

    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    // Stage the quarter-res capture in its own DC so the blur reads pixels,
    // not file state.
    BITMAPINFO qbi = bmi;
    qbi.bmiHeader.biWidth = q.w;
    qbi.bmiHeader.biHeight = -q.h;
    void* qbits = nullptr;
    HDC refDc = ::GetDC(nullptr);
    HBITMAP qbmp = refDc ? ::CreateDIBSection(refDc, &qbi, DIB_RGB_COLORS, &qbits, nullptr, 0) : nullptr;
    HDC qdc = qbmp ? ::CreateCompatibleDC(refDc) : nullptr;
    if (refDc)
        ::ReleaseDC(nullptr, refDc);
    if (!qdc || !qbits) {
        if (qbmp)
            ::DeleteObject(qbmp);
        if (qdc)
            ::DeleteDC(qdc);
        return;
    }
    HGDIOBJ qold = ::SelectObject(qdc, qbmp);
    std::memcpy(qbits, q.px.data(), q.px.size());

    auto* sp = static_cast<BYTE*>(qbits);
    {
        lprobe::Scope bl("glass.blur");
        blurBox(sp, q.w, q.h, 3);
        blurBox(sp, q.w, q.h, 3);
        veilWhite(sp, q.w, q.h, veil);
    }

    void* glassBits = nullptr;
    HBITMAP glass = ::CreateDIBSection(qdc, &bmi, DIB_RGB_COLORS, &glassBits, nullptr, 0);
    HDC glassDc = glass ? ::CreateCompatibleDC(qdc) : nullptr;
    HGDIOBJ glassOld = nullptr;
    if (glass && glassDc) {
        glassOld = ::SelectObject(glassDc, glass);
        ::SetStretchBltMode(glassDc, COLORONCOLOR);
        bool upOk = false;
        {
            lprobe::Scope up("glass.upscale");
            upOk = ::StretchBlt(glassDc, 0, 0, w, h, qdc, 0, 0, q.w, q.h, SRCCOPY) != FALSE;
        }
        if (upOk) {
            m_glassDc = glassDc;
            m_glassBmp = glass;
            m_glassOld = glassOld;
            m_glassW = w;
            m_glassH = h;
        } else {
            ::SelectObject(glassDc, glassOld);
            ::DeleteObject(glass);
            ::DeleteDC(glassDc);
        }
    } else if (glass) {
        ::DeleteObject(glass);
    }
    ::SelectObject(qdc, qold);
    ::DeleteDC(qdc);
    ::DeleteObject(qbmp);
}

// P4.2-A: one mugshot of the desktop behind the box, blurred and veiled, baked
// into a bitmap. Painting is then a single SRCCOPY per dirty rect, so the
// material costs nothing per frame and nothing per keystroke.
void LiteWindow::sampleBackdrop()
{
    releaseBackdrop();
    if (!m_frame || ::IsWindowVisible(m_frame))
        return; // a visible box would photograph itself

    wchar_t env[16] {};
    if (::GetEnvironmentVariableW(L"SAMPAN_GLASS", env, 16) > 0 && std::wcscmp(env, L"0") == 0)
        return; // material off: keep the solid #F5F5F7
    int veil = 72; // 0 = raw backdrop, 100 = flat white
    if (::GetEnvironmentVariableW(L"SAMPAN_GLASS_VEIL", env, 16) > 0)
        veil = std::clamp(static_cast<int>(std::wcstol(env, nullptr, 10)), 0, 100);

    bakeQuarterBackdrop(grabQuarterBackdrop(), veil);
}

// ---- real DWM material ---------------------------------------------------

litebackdrop::Tier LiteWindow::resolveMaterialWant()
{
    if (m_materialBanned || m_backdropMode == 2)
        return litebackdrop::Tier::None;
    // SAMPAN_GLASS=0 stays the dev escape hatch: no material at all.
    wchar_t env[16] {};
    if (::GetEnvironmentVariableW(L"SAMPAN_GLASS", env, 16) > 0 && std::wcscmp(env, L"0") == 0)
        return litebackdrop::Tier::None;
    if (m_backdropMode == 1)
        return litebackdrop::Tier::None; // 磨砂: the baked capture only
    if (!m_probeValid) {
        m_probeTier = litebackdrop::probeTier();
        m_probeValid = true;
    }
    return m_probeTier;
}

// Called before every show (window hidden) and when the tray setting
// changes. Applies the best tier the OS offers; the baked material is only
// sampled when no real material took the window.
void LiteWindow::refreshMaterial()
{
    if (!m_frame)
        return;
    const litebackdrop::Tier want = resolveMaterialWant();
    m_materialTier = litebackdrop::Tier::None;
    if (want != litebackdrop::Tier::None) {
        m_materialTier = litebackdrop::apply(m_frame, want);
        if (m_materialTier != litebackdrop::Tier::None) {
            // The baked capture is not drawn in this mode; keeping it would hold
            // a full-size bitmap (about 2 MB) for nothing.
            releaseBackdrop();
            ensureVeilBrush();
            // The backdrop the window is about to cover: the self-check
            // compares against it, and a failed check bakes it into the
            // fallback material without a second screen read.
            m_checkBackdrop = grabQuarterBackdrop();
            debugMaterial(QStringLiteral("material applied tier=%1")
                .arg(static_cast<int>(m_materialTier)));
        }
    }
    if (m_materialTier == litebackdrop::Tier::None) {
        litebackdrop::apply(m_frame, litebackdrop::Tier::None);
        debugMaterial(QStringLiteral("material none (mode=%1 want=%2)")
            .arg(m_backdropMode).arg(static_cast<int>(want)));
        sampleBackdrop();
    }
    if (::IsWindowVisible(m_frame))
        ::InvalidateRect(m_frame, nullptr, FALSE);
    if (m_materialTier != litebackdrop::Tier::None)
        ::SetTimer(m_frame, kMaterialCheckTimer, 120, nullptr);
}

void LiteWindow::setBackdropMode(int mode)
{
    const int previous = m_backdropMode;
    m_backdropMode = std::clamp(mode, 0, 2);
    // Startup passes the saved value in before the first show, and that show
    // applies it anyway: refreshing here would pay a screen capture for nothing.
    if (previous == m_backdropMode)
        return;
    refreshMaterial();
}

void LiteWindow::setPreviewEnabled(bool on)
{
    if (m_previewEnabled == on)
        return;
    m_previewEnabled = on;
    if (!on)
        closePreview();
}

void LiteWindow::setAiEnabled(bool on)
{
    if (m_aiEnabled == on)
        return;
    m_aiEnabled = on;
    releaseSettingsPage();
    if (m_settingsMode)
        invalidateResultsRegion();
}

void LiteWindow::setSettingsInfo(const QString& dataDir, const QString& indexDir)
{
    if (m_settingsDataDir == dataDir && m_settingsIndexDir == indexDir)
        return;
    m_settingsDataDir = dataDir;
    m_settingsIndexDir = indexDir;
    if (m_settingsMode) {
        releaseSettingsPage(); // the paths changed: the baked page is stale
        invalidateResultsRegion();
    }
}

// Post-show verification, ~120 ms after the material had time to composite.
// The window is captured through the screen DC — what DWM actually put on
// the desktop, not what we asked it to draw. Two failure shapes:
//   black window   — mean luminance ~0 with almost no variance;
//   fully clear    — pixels nearly identical to the backdrop behind it.
// Either one drops this show to the baked material; two in a row bans real
// material for the rest of the process so it cannot flicker forever.
void LiteWindow::runMaterialCheck()
{
    ::KillTimer(m_frame, kMaterialCheckTimer);
    if (m_materialTier == litebackdrop::Tier::None || !m_frame || !::IsWindowVisible(m_frame))
        return;

    RECT wr {};
    ::GetWindowRect(m_frame, &wr);
    const int w = wr.right - wr.left;
    const int h = wr.bottom - wr.top;
    if (w <= 0 || h <= 0)
        return;

    std::vector<BYTE> winPx;
    int ww = 0, wh = 0;
    const bool gotWin = litebackdrop::captureRegion(wr.left, wr.top, w, h, 4, winPx, ww, wh);

    bool black = false;
    bool identical = false;
    if (gotWin && ww > 0 && wh > 0) {
        const size_t n = static_cast<size_t>(ww) * wh;
        double sum = 0.0, sumSq = 0.0, diff = 0.0;
        size_t compared = 0;
        // Compare against the pre-show backdrop where it exists; the window
        // may have grown since, so only the overlapping top-left counts.
        const bool haveBg = m_checkBackdrop.ok && m_checkBackdrop.w > 0 && m_checkBackdrop.h > 0;
        const int cw = haveBg ? std::min(ww, m_checkBackdrop.w) : 0;
        const int ch = haveBg ? std::min(wh, m_checkBackdrop.h) : 0;
        for (int y = 0; y < wh; ++y) {
            const BYTE* row = winPx.data() + static_cast<size_t>(y) * ww * 4;
            for (int x = 0; x < ww; ++x) {
                const BYTE* p = row + static_cast<size_t>(x) * 4;
                const double lum = 0.299 * p[2] + 0.587 * p[1] + 0.114 * p[0];
                sum += lum;
                sumSq += lum * lum;
                if (x < cw && y < ch) {
                    const BYTE* b = m_checkBackdrop.px.data()
                        + (static_cast<size_t>(y) * m_checkBackdrop.w + x) * 4;
                    diff += std::abs(int(p[0]) - int(b[0]))
                        + std::abs(int(p[1]) - int(b[1]))
                        + std::abs(int(p[2]) - int(b[2]));
                    ++compared;
                }
            }
        }
        const double mean = sum / n;
        const double var = sumSq / n - mean * mean;
        black = mean < 12.0 && var < 100.0;
        identical = compared > 0 && diff / (compared * 3.0) < 8.0;
    } else {
        black = true; // cannot read the screen: cannot verify, do not trust it
    }

    if (black || identical) {
        ++m_materialFails;
        debugMaterial(QStringLiteral("material check FAILED black=%1 identical=%2 fails=%3")
            .arg(black).arg(identical).arg(m_materialFails));
        litebackdrop::apply(m_frame, litebackdrop::Tier::None);
        m_materialTier = litebackdrop::Tier::None;
        if (m_checkBackdrop.ok) {
            wchar_t env[16] {};
            int veil = 72;
            if (::GetEnvironmentVariableW(L"SAMPAN_GLASS_VEIL", env, 16) > 0)
                veil = std::clamp(static_cast<int>(std::wcstol(env, nullptr, 10)), 0, 100);
            bakeQuarterBackdrop(m_checkBackdrop, veil);
        }
        m_checkBackdrop = QuarterBackdrop {};
        if (m_materialFails >= 2)
            m_materialBanned = true;
        ::InvalidateRect(m_frame, nullptr, FALSE);
        return;
    }
    m_materialFails = 0;
    m_checkBackdrop = QuarterBackdrop {}; // verified: the capture is spent
    debugMaterial(QStringLiteral("material check ok"));
}

// Repair the alpha channel after GDI drawing. GDI writes alpha 0 (or
// garbage) everywhere it touches, which under alpha compositing means
// "fully clear". Pixels still holding the exact veil tint are the untouched
// background: they get the veil's translucency with premultiplied channels.
// Everything else becomes opaque — its RGB is already full-strength, which
// is what premultiplied alpha 255 wants.
void LiteWindow::fixAlphaForMaterial(BYTE* bits, int w, const RECT& dirty)
{
    if (!bits || w <= 0 || dirty.right <= dirty.left || dirty.bottom <= dirty.top)
        return;
    const COLORREF tint = static_cast<COLORREF>(litebackdrop::tintColor());
    const int a = litebackdrop::kVeilAlpha;
    const BYTE tintR = static_cast<BYTE>(tint & 0xFF);
    const BYTE tintG = static_cast<BYTE>((tint >> 8) & 0xFF);
    const BYTE tintB = static_cast<BYTE>((tint >> 16) & 0xFF);
    const BYTE veilB = static_cast<BYTE>(tintB * a / 255);
    const BYTE veilG = static_cast<BYTE>(tintG * a / 255);
    const BYTE veilR = static_cast<BYTE>(tintR * a / 255);
    for (int y = dirty.top; y < dirty.bottom; ++y) {
        BYTE* row = bits + static_cast<size_t>(y) * w * 4;
        for (int x = dirty.left; x < dirty.right; ++x) {
            BYTE* p = row + static_cast<size_t>(x) * 4;
            if (p[2] == tintR && p[1] == tintG && p[0] == tintB) {
                p[0] = veilB;
                p[1] = veilG;
                p[2] = veilR;
                p[3] = static_cast<BYTE>(a);
            } else {
                p[3] = 255;
            }
        }
    }
}

void LiteWindow::ensureVeilBrush()
{
    if (m_brushVeil)
        return;
    // A solid brush of the veil tint: FillRect marks the background pixels,
    // and fixAlphaForMaterial turns exactly those into translucent
    // premultiplied pixels after drawing. (A pattern brush would not carry
    // the alpha byte reliably through GDI fills.)
    m_brushVeil = ::CreateSolidBrush(static_cast<COLORREF>(litebackdrop::tintColor()));
}

void LiteWindow::releaseVeilBrush()
{
    if (m_brushVeil) {
        ::DeleteObject(m_brushVeil);
        m_brushVeil = nullptr;
    }
}

void LiteWindow::onEnvironmentChange()
{
    // DWM composition toggled, theme/display/session changed: capabilities
    // may differ now. Re-probe; if a real material is up, re-resolve it.
    m_probeValid = false;
    if (m_materialTier != litebackdrop::Tier::None && ::IsWindowVisible(m_frame)) {
        const litebackdrop::Tier want = resolveMaterialWant();
        const litebackdrop::Tier applied = litebackdrop::apply(m_frame, want);
        if (applied == litebackdrop::Tier::None) {
            m_materialTier = litebackdrop::Tier::None;
            releaseBackdrop(); // no capture possible while we cover the screen
            ::InvalidateRect(m_frame, nullptr, FALSE);
        } else {
            m_materialTier = applied;
            ::InvalidateRect(m_frame, nullptr, FALSE);
        }
    }
    // The tray glyph is one flat colour, so a light/dark switch has to pick the
    // other file; without this the icon goes invisible on the new taskbar.
    if (m_tray.hWnd)
        createTrayIcon();
}

void LiteWindow::paintBackground(HDC dc, const RECT& rc)
{
    if (m_materialTier != litebackdrop::Tier::None) {
        // The real material is drawn by DWM behind the window; our pixels
        // only carry the veil that keeps text contrast. The pattern brush
        // writes premultiplied alpha, which is what the surface needs.
        if (m_brushVeil)
            ::FillRect(dc, &rc, m_brushVeil);
        else
            ::FillRect(dc, &rc, m_brushBg);
        return;
    }
    if (m_glassDc) {
        // Baked at sample time: the material is a plain blit, clipped to the
        // dirty rect the caller handed us.
        ::BitBlt(dc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
            m_glassDc, rc.left, rc.top, SRCCOPY);
        return;
    }
    ::FillRect(dc, &rc, m_brushBg); // no backdrop available: the solid base
}

void LiteWindow::paintStatus(HDC dc, const RECT& rc)
{
    RECT strip {rc.left, rc.bottom - px(ltheme::kStatusHeight, m_dpi), rc.right, rc.bottom};
    // With a material behind it the strip stays part of the same surface (only
    // the hairline marks it off); without one it needs its own flat fill.
    if (!m_glassDc)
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
    // Bottom left first: how the list is chosen (WinShun's chips).
    paintFooterChips(dc, x);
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
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontStatus);
    // The selected row's path owns the right end; the status stops short of it
    // so the two never overprint each other.
    const bool pathShown = m_selected >= 0 && m_selected < m_rows.size()
        && !m_rows.at(m_selected).result.path.isEmpty();
    const int statusRight = pathShown ? strip.right - px(400, m_dpi) - px(12, m_dpi)
                                      : strip.right - px(12, m_dpi);
    if (m_deleteArmed) {
        // The confirm bar takes the status slot, in the accent color so it
        // reads as an action waiting for Enter — not just another message.
        ::SetTextColor(dc, ltheme::kBadgeBg);
        const QString confirm = QStringLiteral("将「%1」移入回收站？Enter 确认 · Esc 取消")
            .arg(m_deleteName);
        RECT text {x, strip.top, statusRight, strip.bottom};
        ::DrawTextW(dc, u16(confirm), -1, &text,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    } else {
        ::SetTextColor(dc, ltheme::kSub);
        RECT text {x, strip.top, statusRight, strip.bottom};
        ::DrawTextW(dc, u16(m_status), -1, &text,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    ::SelectObject(dc, oldFont);

    // The selected row's path, right aligned — it stops where the icons begin.
    const int pathRight = m_iconInfo.left > strip.left ? m_iconInfo.left - px(8, m_dpi)
                                                       : strip.right - edge;
    if (m_selected >= 0 && m_selected < m_rows.size()) {
        const QString path = m_rows.at(m_selected).result.path;
        if (!path.isEmpty()) {
            HGDIOBJ f2 = ::SelectObject(dc, m_fontStatus);
            ::SetTextColor(dc, ltheme::kSub);
            RECT right {strip.right - px(400, m_dpi), strip.top, pathRight, strip.bottom};
            ::DrawTextW(dc, u16(path), -1, &right, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS | DT_NOPREFIX);
            ::SelectObject(dc, f2);
        }
    }
    // The status strip's own icons: ⓘ (this help page) and the broom (clear
    // the query history). Right end, where WinShun keeps them.
    if (m_fontGlyph && m_iconBroom.right > m_iconBroom.left) {
        const auto glyph = [&](const RECT& box, wchar_t code, bool on) {
            if (on) {
                HBRUSH hover = ::CreateSolidBrush(ltheme::kRowHover);
                HGDIOBJ ob = ::SelectObject(dc, hover);
                HGDIOBJ op = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
                const int r = px(6, m_dpi) * 2;
                ::RoundRect(dc, box.left, box.top, box.right, box.bottom, r, r);
                ::SelectObject(dc, op);
                ::SelectObject(dc, ob);
                ::DeleteObject(hover);
            }
            HGDIOBJ f = ::SelectObject(dc, m_fontGlyph);
            ::SetTextColor(dc, on ? ltheme::kTitle : ltheme::kSub);
            RECT t = box;
            const wchar_t text[2] {code, 0};
            ::DrawTextW(dc, text, 1, &t, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
            ::SelectObject(dc, f);
        };
        glyph(m_iconInfo, 0xE946, m_iconHover == 0);
        glyph(m_iconBroom, 0xEA99, m_iconHover == 1); // Broom, not Clear (0xE894)
    }
}

void LiteWindow::paintResults(HDC dc, const RECT& rc, const RECT& dirty)
{
    if (m_settingsMode) {
        paintSettings(dc);
        return;
    }
    if (m_helpMode) {
        paintHelp(dc, rc);
        return;
    }
    // A shorter result set (or a taller window) can leave the offset past the
    // end; both the drawn offset and the glide's target follow it down so the
    // list can never sit on empty space.
    {
        const int maxScroll = maxResultScroll();
        if (m_scroll > maxScroll)
            m_scroll = maxScroll;
        if (m_scrollTarget > maxScroll)
            m_scrollTarget = maxScroll;
    }
    // rc is the frame's client rect; the list lives in m_resultsRect. Rows are
    // clipped to it, so a half-scrolled row never bleeds into the query card
    // above or the status strip below.
    const RECT area = m_resultsRect;
    const long long enterAt = lprobe::on() ? lprobe::nowUs() : 0;
    const int save = ::SaveDC(dc);
    ::IntersectClipRect(dc, area.left, area.top, area.right, area.bottom);
    // Scrolling is a shift, not a re-layout: the buffer already holds the rows
    // (they are GDI text, ~1 ms a row), so move the pixels and draw only the
    // strip that came into view. Anything else — new results, a hover, a
    // selection — comes through invalidateResultsRegion(), which clears
    // m_surfScroll and lands here as a full repaint.
    RECT rowsDirty = dirty;
    {
        const int viewH = area.bottom - area.top;
        const int dy = m_scroll - m_surfScroll;
        if (lprobe::on())
            lprobe::line("scrollshift", m_scrollShift ? 1 : 0, m_surfScroll * 100000 + m_scroll, false);
        if (m_scrollShift && m_surfScroll >= 0 && dy != 0 && std::abs(dy) < viewH) {
            RECT update {};
            ::ScrollDC(dc, 0, -dy, &area, &area, nullptr, &update);
            RECT band {};
            if (::IntersectRect(&band, &update, &area)) {
                paintBackground(dc, band); // the frosted texture came from elsewhere
                rowsDirty = band;
            } else {
                rowsDirty = RECT {area.left, area.top, area.left, area.top}; // nothing new
            }
        } else {
            paintBackground(dc, area);
            rowsDirty = area;
        }
    }
    m_surfScroll = m_scroll;
    m_scrollShift = false;
    int top = area.top - m_scroll;
    int rowIndex = 0;
    // Probe-only split: what a row actually costs. Three QPC pairs a row when
    // the probe is on, nothing when it is off.
    const bool timed = lprobe::on();
    long long spentFill = 0, spentIcon = 0, spentGlyph = 0, spentText = 0, mark = 0;
    const long long loopStart = timed ? lprobe::nowUs() : 0;
    int rowsPainted = 0;
    for (int i = 0; i < m_rows.size(); ++i) {
        const Row& row = m_rows[i];
        const int rh = rowHeight(row);
        const bool visible = top + rh > area.top && top < area.bottom
            && top + rh > rowsDirty.top && top < rowsDirty.bottom; // and inside the dirty rect
        if (visible) {
            ++rowsPainted;
            if (timed)
                mark = lprobe::nowUs();
            const RECT rowRc {area.left, top, area.right, top + rh};
            if (i == m_selected)
                ::FillRect(dc, &rowRc, m_brushSel);
            else if (i == m_hover)
                ::FillRect(dc, &rowRc, m_brushHover);
            if (timed) {
                const long long now = lprobe::nowUs();
                spentFill += now - mark;
                mark = now;
            }
            const int padX = px(ltheme::kPadX, m_dpi);
            const int iconSize = px(ltheme::kIconSize, m_dpi);
            const int iconY = top + (rh - iconSize) / 2;
            const int textX = area.left + padX + iconSize + px(8, m_dpi);
            const QString name = row.result.name.isEmpty() ? row.result.path : row.result.name;
            HICON icon = iconCache().peek(row.result, row.content);
            if (!icon) {
                // Not cached yet: draw the glyph now, let the shell answer on
                // its own thread, repaint when it does.
                iconCache().request(row.result, row.content);
            }
            if (timed) {
                const long long now = lprobe::nowUs();
                spentIcon += now - mark;
                mark = now;
            }
            if (icon) {
                ::DrawIconEx(dc, area.left + padX, iconY, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
            } else {
                drawRowGlyph(dc, area.left + padX, iconY, iconSize, row.result.isDir,
                    i == m_selected ? ltheme::kSub : ltheme::kHintText);
            }
            if (timed) {
                const long long now = lprobe::nowUs();
                spentGlyph += now - mark;
                mark = now;
            }
            // Text bands (px, relative to row top): name 4-23 (19px for the
            // 14px font), then 12px lines of 16px each. Two-line rows are
            // kRowHeight=48, three-line content rows kRowHeightTall=60.
            RECT titleRc {textX, top + px(4, m_dpi), area.right - padX, top + px(23, m_dpi)};
            HGDIOBJ oldFont = ::SelectObject(dc, m_fontName);
            ::SetTextColor(dc, ltheme::kTitle);
            drawFittedText(dc, name, titleRc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
            ::SelectObject(dc, oldFont);
            const QString dir = parentPath(row.result.path);
            if (row.content) {
                const QString where = contentLocation(row.result);
                RECT sub1 {textX, top + px(24, m_dpi), area.right - padX, top + px(40, m_dpi)};
                oldFont = ::SelectObject(dc, m_fontSub);
                ::SetTextColor(dc, ltheme::kSub);
                QString sub = dir;
                if (!where.isEmpty())
                    sub += QStringLiteral("  ·  ") + where;
                drawFittedText(dc, sub, sub1, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (!row.result.snippet.isEmpty()) {
                    RECT sub2 {textX, top + px(41, m_dpi), area.right - padX, top + rh - px(3, m_dpi)};
                    drawHighlightedSnippet(dc, row.result.snippet, row.result.snippetMatches, sub2);
                }
                ::SelectObject(dc, oldFont);
            } else {
                RECT sub {textX, top + px(24, m_dpi), area.right - padX, top + rh - px(4, m_dpi)};
                oldFont = ::SelectObject(dc, m_fontSub);
                ::SetTextColor(dc, ltheme::kSub);
                drawFittedText(dc, dir, sub, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
                ::SelectObject(dc, oldFont);
            }
            if (timed)
                spentText += lprobe::nowUs() - mark;
        }
        top += rh;
        ++rowIndex;
        if (top > area.bottom + rh)
            break;
    }
    if (timed) {
        lprobe::line("rows.pre", loopStart - enterAt, rowsPainted, false);
        lprobe::line("rows.loop", lprobe::nowUs() - loopStart, rowsPainted, false);
        lprobe::line("rows.sum", spentFill + spentIcon + spentGlyph + spentText, rowsPainted, false);
    }
    if (timed) {
        lprobe::line("rows.fill", spentFill, rowsPainted, false);
        lprobe::line("rows.icon", spentIcon, rowsPainted, false);
        lprobe::line("rows.glyph", spentGlyph, rowsPainted, false);
        lprobe::line("rows.text", spentText, rowsPainted, false);
    }
    if (m_rows.isEmpty())
        paintHint(dc);
    ::RestoreDC(dc, save);
}

// What the list says when there is nothing in it. One payload of mixed CJK and
// Latin runs through DT_WORDBREAK measured 13.4 ms per paint here — every
// keystroke of a fruitless query paid it. The wrap points belong to a width,
// not to a frame, so they are found once and the lines are drawn single-line.
void LiteWindow::wrapHint(int boxW)
{
    m_hintWrapW = boxW;
    m_hintLines.clear();
    const std::wstring text = kHintText;
    HDC dc = m_frame ? ::GetDC(m_frame) : nullptr;
    HGDIOBJ oldFont = dc ? ::SelectObject(dc, m_fontSub) : nullptr;
    std::wstring line;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t sep = text.find(L" · ", start);
        const std::wstring chunk =
            text.substr(start, sep == std::wstring::npos ? std::wstring::npos : sep - start);
        const std::wstring candidate = line.empty() ? chunk : line + L" · " + chunk;
        SIZE size {};
        if (dc)
            ::GetTextExtentPoint32W(dc, candidate.c_str(), static_cast<int>(candidate.size()), &size);
        if (!line.empty() && size.cx > boxW) { // this chunk starts a new line
            m_hintLines.push_back(line);
            line = chunk;
        } else {
            line = candidate;
        }
        if (sep == std::wstring::npos)
            break;
        start = sep + 3; // past " · "
    }
    if (!line.empty())
        m_hintLines.push_back(line);
    if (dc) {
        ::SelectObject(dc, oldFont);
        ::ReleaseDC(m_frame, dc);
    }
}

void LiteWindow::paintHint(HDC dc)
{
    lprobe::Scope hintProbe("rows.hint");
    const int padX = px(ltheme::kPadX, m_dpi);
    const int boxW = m_resultsRect.right - m_resultsRect.left - 2 * padX;
    if (boxW <= 0)
        return;
    if (m_hintWrapW != boxW || m_hintLines.empty())
        wrapHint(boxW);
    int y = m_resultsRect.top + px(10, m_dpi);
    const int lineH = px(21, m_dpi);
    // A content scan runs over hundreds of thousands of files: while it does,
    // the empty list says so instead of teaching keys over a blank page.
    if (!m_hintOverride.isEmpty()) {
        HGDIOBJ f = ::SelectObject(dc, m_fontStatus);
        const int oldBg = ::SetBkMode(dc, TRANSPARENT);
        ::SetTextColor(dc, ltheme::kSub);
        RECT rc {m_resultsRect.left + padX, y + px(18, m_dpi), m_resultsRect.right - padX,
            y + px(18, m_dpi) + px(24, m_dpi)};
        ::DrawTextW(dc, u16(m_hintOverride), -1, &rc,
            DT_CENTER | DT_SINGLELINE | DT_TOP | DT_END_ELLIPSIS | DT_NOPREFIX);
        ::SetBkMode(dc, oldBg);
        ::SelectObject(dc, f);
        return;
    }
    // Nothing found with words typed: say which query came back empty, and what
    // loosens it, before the key list. (Upstream's "没有找到 “x”" line.)
    const QString typed = query().trimmed();
    if (!typed.isEmpty() && y + lineH * 3 < m_resultsRect.bottom) {
        ::SelectObject(dc, m_fontTitle);
        ::SetBkMode(dc, TRANSPARENT);
        ::SetTextColor(dc, ltheme::kTitle);
        y += px(6, m_dpi);
        RECT head {m_resultsRect.left + padX, y, m_resultsRect.right - padX, y + px(24, m_dpi)};
        const QString line = QStringLiteral("没有找到 “%1”").arg(typed);
        ::DrawTextW(dc, u16(line), -1, &head,
            DT_CENTER | DT_SINGLELINE | DT_TOP | DT_END_ELLIPSIS | DT_NOPREFIX);
        y += px(28, m_dpi);
        ::SelectObject(dc, m_fontSub);
        ::SetTextColor(dc, ltheme::kSub);
        RECT advice {m_resultsRect.left + padX, y, m_resultsRect.right - padX, y + lineH};
        ::DrawTextW(dc, L"按 Ctrl+Tab 换个类型，Tab 切换范围", -1, &advice,
            DT_CENTER | DT_SINGLELINE | DT_TOP | DT_NOPREFIX);
        y += lineH + px(6, m_dpi);
    }
    // The excluded folders, when nothing came back: "没有找到" on its own reads
    // as "the file is gone", and the index never looked there. The same line
    // WinShun shows, with 也搜这些 and 排除规则… as the two things one can do
    // about it.
    m_excludeBar = RECT {};
    m_linkSearch = RECT {};
    m_linkRules = RECT {};
    if (!typed.isEmpty() && m_leftOutFolders > 0 && y + px(30, m_dpi) < m_resultsRect.bottom) {
        HGDIOBJ f = ::SelectObject(dc, m_fontStatus);
        // "%TEMP% 等 9 个排除目录没搜", as WinShun words it: the first folder by
        // name, then the count.
        QString label;
        if (!m_excludePaths.isEmpty()) {
            const QString first = QString(m_excludePaths.first()).replace(u'\\', u'/');
            label = first.section(u'/', -1);
        }
        const QString head = m_leftOutFolders == 1
            ? QStringLiteral("排除目录 %1 没搜").arg(label)
            : QStringLiteral("%1 等 %2 个排除目录没搜").arg(label).arg(m_leftOutFolders);
        const QString search = QStringLiteral("也搜这些");
        const QString rules = QStringLiteral("排除规则…");
        SIZE sHead {}, sSearch {}, sRules {};
        ::GetTextExtentPoint32W(dc, u16(head), static_cast<int>(head.size()), &sHead);
        ::GetTextExtentPoint32W(dc, u16(search), static_cast<int>(search.size()), &sSearch);
        ::GetTextExtentPoint32W(dc, u16(rules), static_cast<int>(rules.size()), &sRules);
        const int inset = px(10, m_dpi);
        const int gap = px(10, m_dpi);
        const int barH = px(24, m_dpi);
        const int barW = sHead.cx + gap + sSearch.cx + gap + sRules.cx + inset * 2;
        const int cx = (m_resultsRect.left + m_resultsRect.right) / 2;
        RECT bar {cx - barW / 2, y, cx + barW / 2, y + barH};
        if (bar.left < m_resultsRect.left + padX) {
            bar.left = m_resultsRect.left + padX;
            bar.right = bar.left + barW;
        }
        if (bar.right > m_resultsRect.right - padX) {
            bar.right = m_resultsRect.right - padX;
            bar.left = bar.right - barW;
        }
        HBRUSH bg = ::CreateSolidBrush(ltheme::kRowSelected);
        HGDIOBJ oldBrush = ::SelectObject(dc, bg);
        HGDIOBJ oldPen = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
        const int radius = px(6, m_dpi) * 2;
        ::RoundRect(dc, bar.left, bar.top, bar.right, bar.bottom, radius, radius);
        ::SelectObject(dc, oldPen);
        ::SelectObject(dc, oldBrush);
        ::DeleteObject(bg);
        int tx = bar.left + inset;
        ::SetTextColor(dc, ltheme::kSub);
        RECT tHead {tx, bar.top, tx + sHead.cx, bar.bottom};
        ::DrawTextW(dc, u16(head), -1, &tHead, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        tx += sHead.cx + gap;
        ::SetTextColor(dc, ltheme::kBadgeBg);
        RECT tSearch {tx, bar.top, tx + sSearch.cx, bar.bottom};
        ::DrawTextW(dc, u16(search), -1, &tSearch, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        tx += sSearch.cx + gap;
        RECT tRules {tx, bar.top, tx + sRules.cx, bar.bottom};
        ::DrawTextW(dc, u16(rules), -1, &tRules, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        ::SelectObject(dc, f);
        m_excludeBar = bar;
        m_linkSearch = tSearch;
        m_linkRules = tRules;
        y += barH + px(10, m_dpi);
    }
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontSub);
    const int oldMode = ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, ltheme::kSub);
    for (const std::wstring& line : m_hintLines) {
        RECT rc {m_resultsRect.left + padX, y, m_resultsRect.right - padX, y + lineH};
        ::DrawTextW(dc, line.c_str(), -1, &rc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        y += lineH;
    }
    ::SetBkMode(dc, oldMode);
    ::SelectObject(dc, oldFont);
}

// Draws every card at (originX, originY) in device pixels. Used both to paint
// the page straight to the back buffer (fallback) and to bake the cached page.
void LiteWindow::drawHelpCards(HDC dc, int originX, int originY)
{
    const int pageW = m_resultsRect.right - m_resultsRect.left;
    const int keyW = px(104, m_dpi);
    const int padX = px(14, m_dpi);
    const int radius = px(10, m_dpi) * 2;
    ::SetBkMode(dc, TRANSPARENT);
    HPEN borderPen = ::CreatePen(PS_SOLID, 1, ltheme::kEditBorder);
    HGDIOBJ oldPen = ::SelectObject(dc, borderPen);
    HBRUSH cardBrush = ::CreateSolidBrush(ltheme::kEditBg);
    int y = originY + px(4, m_dpi);
    for (const HelpSection& sec : helpSections()) {
        const int cardH = px(helpCardHeight(sec), m_dpi);
        RECT card {originX, y, originX + pageW, y + cardH};
        HGDIOBJ oldBrush = ::SelectObject(dc, cardBrush);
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
    ::DeleteObject(cardBrush);
}

// The page is static: text, shapes and colours never change while it is open.
// Bake it once onto a keyed bitmap, then a frame of scrolling is one
// TransparentBlt instead of four rounded rects and 23 DrawText calls.
void LiteWindow::buildHelpPage()
{
    releaseHelpPage();
    if (!m_frame)
        return;
    RECT area = m_resultsRect;
    const int w = area.right - area.left;
    const int h = helpContentHeight(m_dpi);
    if (w <= 0 || h <= 0)
        return;
    HDC ref = ::GetDC(m_frame);
    HDC dc = ::CreateCompatibleDC(ref);
    HBITMAP bmp = ::CreateCompatibleBitmap(ref, w, h);
    ::ReleaseDC(m_frame, ref);
    if (!dc || !bmp) {
        if (dc)
            ::DeleteDC(dc);
        if (bmp)
            ::DeleteObject(bmp);
        return;
    }
    HGDIOBJ old = ::SelectObject(dc, bmp);
    RECT all {0, 0, w, h};
    HBRUSH key = ::CreateSolidBrush(kHelpPageKey);
    ::FillRect(dc, &all, key);
    ::DeleteObject(key);
    drawHelpCards(dc, 0, 0);
    m_helpPageDc = dc;
    m_helpPageBmp = bmp;
    m_helpPageOld = old;
    m_helpPageW = w;
    m_helpPageH = h;
    m_helpPageDpi = m_dpi;
}

void LiteWindow::releaseHelpPage()
{
    if (m_helpPageDc) {
        ::SelectObject(m_helpPageDc, m_helpPageOld);
        ::DeleteObject(m_helpPageBmp);
        ::DeleteDC(m_helpPageDc);
    }
    m_helpPageDc = nullptr;
    m_helpPageBmp = nullptr;
    m_helpPageOld = nullptr;
    m_helpPageW = 0;
    m_helpPageH = 0;
    m_helpPageDpi = 0;
}

void LiteWindow::paintHelp(HDC dc, const RECT& rc)
{
    Q_UNUSED(rc);
    // The help page replaces the result list, so it lives in the list's rect:
    // the query card above and the status strip below stay where they are.
    // It is taller than that rect, so it scrolls — see m_helpScroll.
    m_surfScroll = -1; // the buffer holds a page, not rows: no list shifting
    m_scrollShift = false;
    const RECT area = m_resultsRect;
    const int maxScroll = helpMaxScroll();
    if (m_helpScroll > maxScroll)
        m_helpScroll = maxScroll;
    if (m_helpScroll < 0)
        m_helpScroll = 0;
    m_helpTarget = std::clamp(m_helpTarget, 0, maxScroll);
    const int viewW = area.right - area.left;
    const int viewH = area.bottom - area.top;
    const int pageH = helpContentHeight(m_dpi);
    const int save = ::SaveDC(dc);
    ::IntersectClipRect(dc, area.left, area.top, area.right, area.bottom);
    if (!m_helpPageDc || m_helpPageW != viewW || m_helpPageH != pageH || m_helpPageDpi != m_dpi)
        buildHelpPage();
    if (m_helpPageDc) {
        const int sliceH = std::min(viewH, pageH - m_helpScroll);
        if (sliceH > 0)
            ::TransparentBlt(dc, area.left, area.top, viewW, sliceH,
                m_helpPageDc, 0, m_helpScroll, viewW, sliceH, kHelpPageKey);
    } else {
        drawHelpCards(dc, area.left, area.top - m_helpScroll); // no cache: draw it
    }
    // Scroll indicator: a 3px rail flush with the right edge, shown only when the
    // page actually overflows, so the page does not claim to scroll when it fits.
    if (maxScroll > 0) {
        const int total = viewH + maxScroll;
        const int thumbH = std::max(px(28, m_dpi), viewH * viewH / total);
        const int thumbY = area.top + (viewH - thumbH) * m_helpScroll / maxScroll;
        HBRUSH railBrush = ::CreateSolidBrush(RGB(0xD9, 0xD4, 0xD4));
        HGDIOBJ oldBrush = ::SelectObject(dc, railBrush);
        HGDIOBJ oldPen2 = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
        const int r = px(3, m_dpi) * 2;
        ::RoundRect(dc, area.right - px(5, m_dpi), thumbY, area.right - px(2, m_dpi),
            thumbY + thumbH, r, r);
        ::SelectObject(dc, oldPen2);
        ::SelectObject(dc, oldBrush);
        ::DeleteObject(railBrush);
    }
    ::RestoreDC(dc, save);
}

// Logical px the help page extends past the list viewport (0 when it fits).
int LiteWindow::helpMaxScroll() const
{
    const int viewH = m_resultsRect.bottom - m_resultsRect.top;
    return std::max(0, helpContentHeight(m_dpi) - viewH);
}

void LiteWindow::scrollHelp(int dy)
{
    const int maxScroll = helpMaxScroll();
    const int target = std::clamp(m_helpTarget + dy, 0, maxScroll);
    m_helpTarget = target;
    if (m_frame && target != m_helpScroll)
        ::SetTimer(m_frame, kScrollTimer, kScrollFrameMs, nullptr);
    else if (m_frame && target == m_helpScroll)
        ::KillTimer(m_frame, kScrollTimer);
}

// ---- settings page (Ctrl+,) -----------------------------------------------

namespace {

// The four cards, in logical px. They are fixed: the page is a form, not a
// list, so its height never depends on the content.
constexpr int kSetCard1H = 118; // 窗口材质
constexpr int kSetCard2H = 104; // 预览
constexpr int kSetAiCardH = 104;
constexpr int kSetCard3H = 122; // 存放位置
constexpr int kSetGap = 10;

struct SettingsGeom {
    RECT cards[4] {};
    RECT chips[3] {};  // 自动 / 磨砂 / 关闭
    RECT aiSw {};
    RECT sw {};        // the 预览 switch
    RECT openIndex {}; // 打开 the index folder
    RECT openData {};
    int pageH = 0;
};

int settingsPageHeight(UINT dpi)
{
    return px(4, dpi) + px(kSetCard1H, dpi) + px(kSetGap, dpi) + px(kSetCard2H, dpi)
        + px(kSetGap, dpi) + px(kSetAiCardH, dpi) + px(kSetGap, dpi) + px(kSetCard3H, dpi);
}

// Every rect the page draws is also a rect it hit-tests, so both come from
// here: the bake asks for page-local coords, a click passes the list's origin.
SettingsGeom settingsGeom(HDC dc, UINT dpi, int pageW)
{
    SettingsGeom g;
    const int padX = px(14, dpi);
    const int hs[4] = {px(kSetCard1H, dpi), px(kSetCard2H, dpi), px(kSetAiCardH, dpi), px(kSetCard3H, dpi)};
    int y = px(4, dpi);
    for (int i = 0; i < 4; ++i) {
        g.cards[i] = RECT {0, y, pageW, y + hs[i]};
        y += hs[i] + px(kSetGap, dpi);
    }
    g.pageH = settingsPageHeight(dpi);
    // Card 1: three chips, sized by their own text plus the padding the
    // upstream pills use, so the three read as one segmented control.
    {
        const RECT& c = g.cards[0];
        const wchar_t* names[3] = {L"自动", L"磨砂", L"关闭"};
        int x = c.left + padX;
        const int chipH = px(28, dpi);
        for (int i = 0; i < 3; ++i) {
            SIZE sz {0, 0};
            ::GetTextExtentPoint32W(dc, names[i], static_cast<int>(wcslen(names[i])), &sz);
            const int w = std::max(px(62, dpi), static_cast<int>(sz.cx) + px(28, dpi));
            g.chips[i] = RECT {x, c.top + px(40, dpi), x + w, c.top + px(40, dpi) + chipH};
            x += w + px(8, dpi);
        }
    }
    // Card 2: the switch, flush right on its row.
    {
        const RECT& c = g.cards[1];
        const int w = px(44, dpi);
        const int h = px(24, dpi);
        g.sw = RECT {c.right - padX - w, c.top + px(42, dpi), c.right - padX,
            c.top + px(42, dpi) + h};
    }
    g.aiSw = g.sw;
    ::OffsetRect(&g.aiSw, 0, g.cards[2].top - g.cards[1].top);
    // Card 3: the two 打开 links, flush right on their rows.
    {
        const RECT& c = g.cards[3];
        const int lw = px(30, dpi);
        const int lh = px(22, dpi);
        g.openIndex = RECT {c.right - padX - lw, c.top + px(40, dpi), c.right - padX,
            c.top + px(40, dpi) + lh};
        g.openData = RECT {c.right - padX - lw, c.top + px(66, dpi), c.right - padX,
            c.top + px(66, dpi) + lh};
    }
    return g;
}

void openFolderInShell(const QString& dir)
{
    if (dir.isEmpty())
        return;
    const std::wstring path = dir.toStdWString();
    ::ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace

int LiteWindow::settingsContentHeight() const
{
    return settingsPageHeight(m_dpi);
}

QString LiteWindow::materialEffectText() const
{
    switch (m_backdropMode) {
    case 1:
        return QStringLiteral("抓一次桌面做磨砂：哪台机器都能出效果，换壁纸要重新呼出");
    case 2:
        return QStringLiteral("纯色 #F5F5F7：不抓屏、不占位图，老机器最省");
    default:
        return QStringLiteral("先试系统实时材质，这台机器不支持就退回抓屏磨砂");
    }
}

// Switching the material while the page is up cannot re-capture the desktop:
// the box itself is standing where the capture would be taken. So the switch
// records the mode and repaints with what it can paint right now (the real
// DWM material for 自动, flat for the rest); the next summon runs the full
// path and bakes a fresh capture, exactly as every summon does.
void LiteWindow::applyBackdropModeLive(int mode)
{
    mode = std::clamp(mode, 0, 2);
    if (mode == m_backdropMode)
        return;
    m_backdropMode = mode;
    releaseBackdrop();
    m_materialTier = litebackdrop::Tier::None;
    ::litebackdrop::apply(m_frame, litebackdrop::Tier::None);
    if (mode == 0) {
        const litebackdrop::Tier want = resolveMaterialWant();
        if (want != litebackdrop::Tier::None) {
            m_materialTier = ::litebackdrop::apply(m_frame, want);
            if (m_materialTier != litebackdrop::Tier::None)
                ensureVeilBrush();
        }
    }
    if (onBackdropMode)
        onBackdropMode(mode);
    if (m_frame)
        ::InvalidateRect(m_frame, nullptr, FALSE);
}

void LiteWindow::drawSettingsCards(HDC dc, int originX, int originY)
{
    const int pageW = m_resultsRect.right - m_resultsRect.left;
    const SettingsGeom g = settingsGeom(dc, m_dpi, pageW);
    const int padX = px(14, m_dpi);
    ::SetBkMode(dc, TRANSPARENT);
    HPEN borderPen = ::CreatePen(PS_SOLID, 1, ltheme::kEditBorder);
    HGDIOBJ oldPen = ::SelectObject(dc, borderPen);
    HBRUSH cardBrush = ::CreateSolidBrush(ltheme::kEditBg);
    const int radius = px(10, m_dpi) * 2;
    const wchar_t* titles[4] = {L"窗口材质", L"预览", L"AI 连接", L"存放位置"};
    for (int i = 0; i < 4; ++i) {
        RECT card = g.cards[i];
        ::OffsetRect(&card, originX, originY);
        HGDIOBJ oldBrush = ::SelectObject(dc, cardBrush);
        ::RoundRect(dc, card.left, card.top, card.right - 1, card.bottom - 1, radius, radius);
        ::SelectObject(dc, oldBrush);
        HGDIOBJ oldFont = ::SelectObject(dc, m_fontName);
        ::SetTextColor(dc, ltheme::kTitle);
        RECT tr {card.left + padX, card.top + px(12, m_dpi), card.right - padX,
            card.top + px(38, m_dpi)};
        ::DrawTextW(dc, titles[i], -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        ::SelectObject(dc, oldFont);
    }
    // Card 1: the three chips and one line saying what the chosen one does.
    {
        HGDIOBJ oldFont = ::SelectObject(dc, m_fontSub);
        const wchar_t* names[3] = {L"自动", L"磨砂", L"关闭"};
        for (int i = 0; i < 3; ++i) {
            RECT r = g.chips[i];
            ::OffsetRect(&r, originX, originY);
            const bool on = m_backdropMode == i;
            HBRUSH fill = ::CreateSolidBrush(on ? ltheme::kRowSelected : ltheme::kEditBg);
            HGDIOBJ ob = ::SelectObject(dc, fill);
            HPEN pen = ::CreatePen(PS_SOLID, 1, on ? ltheme::kCaret : ltheme::kEditBorder);
            HGDIOBJ op = ::SelectObject(dc, pen);
            const int rr = px(13, m_dpi) * 2;
            ::RoundRect(dc, r.left, r.top, r.right, r.bottom, rr, rr);
            ::SelectObject(dc, op);
            ::DeleteObject(pen);
            ::SelectObject(dc, ob);
            ::DeleteObject(fill);
            ::SetTextColor(dc, on ? ltheme::kCaret : ltheme::kTitle);
            ::DrawTextW(dc, names[i], -1, &r,
                DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        }
        ::SetTextColor(dc, ltheme::kSub);
        RECT e {g.cards[0].left + padX, g.cards[0].top + px(78, m_dpi),
            g.cards[0].right - padX, g.cards[0].top + px(104, m_dpi)};
        ::OffsetRect(&e, originX, originY);
        drawFittedText(dc, materialEffectText(), e,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        ::SelectObject(dc, oldFont);
    }
    // Card 2: one switch, its name on the left and its state word beside it.
    for (int card = 1; card <= 2; ++card) {
        const bool enabled = card == 1 ? m_previewEnabled : m_aiEnabled;
        HGDIOBJ oldFont = ::SelectObject(dc, m_fontSub);
        RECT r = card == 1 ? g.sw : g.aiSw;
        ::OffsetRect(&r, originX, originY);
        HBRUSH fill = ::CreateSolidBrush(enabled ? ltheme::kCaret : RGB(0xCE, 0xC9, 0xC9));
        HGDIOBJ ob = ::SelectObject(dc, fill);
        HGDIOBJ op = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
        const int pillH = r.bottom - r.top;
        ::RoundRect(dc, r.left, r.top, r.right, r.bottom, pillH, pillH);
        ::SelectObject(dc, op);
        ::SelectObject(dc, ob);
        ::DeleteObject(fill);
        const int pad = px(2, m_dpi);
        const int d = pillH - pad * 2;
        const int kx = enabled ? (r.right - pad - d) : (r.left + pad);
        HBRUSH knob = ::CreateSolidBrush(RGB(255, 255, 255));
        HGDIOBJ ob2 = ::SelectObject(dc, knob);
        ::Ellipse(dc, kx, r.top + pad, kx + d, r.bottom - pad);
        ::SelectObject(dc, ob2);
        ::DeleteObject(knob);
        ::SetTextColor(dc, enabled ? ltheme::kTitle : ltheme::kSub);
        RECT w {r.left - px(40, m_dpi), r.top, r.left - px(8, m_dpi), r.bottom};
        ::DrawTextW(dc, enabled ? L"开" : L"关", -1, &w,
            DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
        ::SetTextColor(dc, ltheme::kTitle);
        RECT n {g.cards[card].left + padX + originX, r.top, w.left - px(8, m_dpi), r.bottom};
        ::DrawTextW(dc, card == 1 ? L"Alt+P 预览选中的文件" : L"允许 AI 只读检索本地内容", -1, &n,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        ::SetTextColor(dc, ltheme::kSub);
        RECT d2 {g.cards[card].left + padX, g.cards[card].top + px(74, m_dpi),
            g.cards[card].right - padX, g.cards[card].top + px(98, m_dpi)};
        ::OffsetRect(&d2, originX, originY);
        drawFittedText(dc,
            card == 2 ? QStringLiteral("使用 SampanMcp 接入；排除目录对 AI 搜索和读取生效")
                      : (enabled ? QStringLiteral("打开后按 Alt+P 出右侧浮层卡片，再按一次关闭")
                                 : QStringLiteral("已关闭：Alt+P 不响应，列表只剩文件名")),
            d2, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        ::SelectObject(dc, oldFont);
    }
    // Card 3: where the index and the data are, read-only, plus the version.
    {
        HGDIOBJ oldFont = ::SelectObject(dc, m_fontSub);
        const int keyW = px(34, m_dpi);
        struct Line {
            const wchar_t* key;
            QString value;
            RECT link;
            bool path; // paths get the middle ellipsis, the version line does not
        } lines[3] = {
            {L"索引", m_settingsIndexDir, g.openIndex, true},
            {L"数据", m_settingsDataDir, g.openData, true},
            {L"版本", QStringLiteral("飞舟 Sampan %1 · 上游 WinShun · MIT")
                    .arg(QStringLiteral(WINSHUN_VERSION)),
                RECT {}, false},
        };
        for (int i = 0; i < 3; ++i) {
            RECT row {g.cards[3].left + padX, g.cards[3].top + px(40 + 26 * i, m_dpi),
                g.cards[3].right - padX, g.cards[3].top + px(40 + 26 * i, m_dpi) + px(22, m_dpi)};
            ::OffsetRect(&row, originX, originY);
            ::SetTextColor(dc, ltheme::kSub);
            RECT kr {row.left, row.top, row.left + keyW, row.bottom};
            ::DrawTextW(dc, lines[i].key, -1, &kr,
                DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
            RECT vr {kr.right + px(10, m_dpi), row.top, row.right, row.bottom};
            if (lines[i].path) {
                RECT link = lines[i].link;
                ::OffsetRect(&link, originX, originY);
                vr.right = link.left - px(10, m_dpi);
                ::SetTextColor(dc, ltheme::kCaret);
                ::DrawTextW(dc, L"打开", -1, &link,
                    DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
            }
            ::SetTextColor(dc, ltheme::kTitle);
            if (lines[i].path) {
                // A path is read from both ends: DT_PATH_ELLIPSIS keeps the
                // drive and the last folder, which is what identifies it.
                DrawTextW(dc, u16(lines[i].value), -1, &vr,
                    DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_PATH_ELLIPSIS);
            } else {
                drawFittedText(dc, lines[i].value, vr,
                    DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
            }
        }
        ::SelectObject(dc, oldFont);
    }
    ::SelectObject(dc, oldPen);
    ::DeleteObject(borderPen);
    ::DeleteObject(cardBrush);
}

void LiteWindow::buildSettingsPage()
{
    releaseSettingsPage();
    if (!m_frame)
        return;
    RECT area = m_resultsRect;
    const int w = area.right - area.left;
    const int h = settingsContentHeight();
    if (w <= 0 || h <= 0)
        return;
    HDC ref = ::GetDC(m_frame);
    HDC dc = ::CreateCompatibleDC(ref);
    HBITMAP bmp = ::CreateCompatibleBitmap(ref, w, h);
    ::ReleaseDC(m_frame, ref);
    if (!dc || !bmp) {
        if (dc)
            ::DeleteDC(dc);
        if (bmp)
            ::DeleteObject(bmp);
        return;
    }
    HGDIOBJ old = ::SelectObject(dc, bmp);
    RECT all {0, 0, w, h};
    HBRUSH key = ::CreateSolidBrush(kHelpPageKey);
    ::FillRect(dc, &all, key);
    ::DeleteObject(key);
    drawSettingsCards(dc, 0, 0);
    m_settingsPageDc = dc;
    m_settingsPageBmp = bmp;
    m_settingsPageOld = old;
    m_settingsPageW = w;
    m_settingsPageH = h;
    m_settingsPageDpi = m_dpi;
}

void LiteWindow::releaseSettingsPage()
{
    if (m_settingsPageDc) {
        ::SelectObject(m_settingsPageDc, m_settingsPageOld);
        ::DeleteObject(m_settingsPageBmp);
        ::DeleteDC(m_settingsPageDc);
    }
    m_settingsPageDc = nullptr;
    m_settingsPageBmp = nullptr;
    m_settingsPageOld = nullptr;
    m_settingsPageW = 0;
    m_settingsPageH = 0;
    m_settingsPageDpi = 0;
}

void LiteWindow::paintSettings(HDC dc)
{
    m_surfScroll = -1; // the buffer holds a page, not rows
    m_scrollShift = false;
    const RECT area = m_resultsRect;
    const int viewW = area.right - area.left;
    const int pageH = settingsContentHeight();
    if (viewW <= 0 || pageH <= 0)
        return;
    if (!m_settingsPageDc || m_settingsPageW != viewW || m_settingsPageH != pageH
        || m_settingsPageDpi != m_dpi)
        buildSettingsPage();
    const int save = ::SaveDC(dc);
    ::IntersectClipRect(dc, area.left, area.top, area.right, area.bottom);
    if (m_settingsPageDc) {
        // The page sits on its own base, it is not a lens: the gutters between
        // the cards must read as the window's own surface no matter what the
        // glass layer happens to hold there. Without the base they showed the
        // untouched buffer — black gutters on tiers that have no backdrop.
        RECT base {area.left, area.top, area.right, area.top + pageH};
        ::FillRect(dc, &base, m_brushBg);
        ::TransparentBlt(dc, area.left, area.top, viewW, pageH, m_settingsPageDc, 0, 0,
            viewW, pageH, kHelpPageKey);
    } else {
        drawSettingsCards(dc, area.left, area.top); // no cache: draw it
    }
    ::RestoreDC(dc, save);
    // The clickable rects, in client coords: the page never scrolls, so they
    // are the page's plus the list's origin.
    const SettingsGeom g = settingsGeom(dc, m_dpi, viewW);
    for (int i = 0; i < 3; ++i) {
        m_setChips[i] = g.chips[i];
        ::OffsetRect(&m_setChips[i], area.left, area.top);
    }
    m_setAiSwitch = g.aiSw;
    ::OffsetRect(&m_setAiSwitch, area.left, area.top);
    m_setSwitch = g.sw;
    m_setOpenIndex = g.openIndex;
    m_setOpenData = g.openData;
    ::OffsetRect(&m_setSwitch, area.left, area.top);
    ::OffsetRect(&m_setOpenIndex, area.left, area.top);
    ::OffsetRect(&m_setOpenData, area.left, area.top);
}

int LiteWindow::settingsHitAt(int x, int y) const
{
    const POINT pt {x, y};
    for (int i = 0; i < 3; ++i) {
        if (::PtInRect(&m_setChips[i], pt))
            return i;
    }
    if (::PtInRect(&m_setAiSwitch, pt))
        return 6;
    if (::PtInRect(&m_setSwitch, pt))
        return 3;
    if (::PtInRect(&m_setOpenIndex, pt))
        return 4;
    if (::PtInRect(&m_setOpenData, pt))
        return 5;
    return -1;
}

void LiteWindow::settingsClickAt(int x, int y)
{
    const int hit = settingsHitAt(x, y);
    if (hit < 0)
        return;
    if (hit <= 2) {
        if (hit != m_backdropMode)
            applyBackdropModeLive(hit);
    } else if (hit == 3) {
        m_previewEnabled = !m_previewEnabled;
        if (!m_previewEnabled)
            closePreview();
        if (onPreviewEnabled)
            onPreviewEnabled(m_previewEnabled);
    } else if (hit == 6) {
        const bool next = !m_aiEnabled;
        if (onAiEnabled && onAiEnabled(next))
            m_aiEnabled = next;
    } else if (hit == 4) {
        openFolderInShell(m_settingsIndexDir);
        return; // the folder opens instead of the page redrawing
    } else if (hit == 5) {
        openFolderInShell(m_settingsDataDir);
        return;
    }
    releaseSettingsPage(); // a value changed: the page is stale now
    invalidateResultsRegion();
    invalidateStatusStrip();
}

void LiteWindow::showSettings()
{
    if (m_settingsMode)
        return;
    // The '?' page is the other occupant of this rect: drop it, and drop the
    // '?' so closing the settings does not bring it back.
    if (m_helpMode) {
        m_helpMode = false;
        releaseHelpPage();
        m_helpScroll = 0;
        m_helpTarget = 0;
        m_input.setText(QString(), true);
    }
    if (m_previewOpen)
        closePreview();
    if (m_menuOpen)
        closeSortMenu();
    m_settingsMode = true;
    m_hover = -1;
    m_statusBeforeSettings = m_status;
    m_status = QStringLiteral("设置 · 改了就生效 · Esc 返回结果");
    invalidateStatusStrip();
    fitWindowHeight();
    invalidateResultsRegion();
}

void LiteWindow::closeSettings()
{
    if (!m_settingsMode)
        return;
    m_settingsMode = false;
    releaseSettingsPage();
    m_status = m_statusBeforeSettings;
    m_statusBeforeSettings.clear();
    invalidateStatusStrip();
    fitWindowHeight(); // the rows were behind the page the whole time
    invalidateResultsRegion();
}

// ---- preview card ---------------------------------------------------------

namespace {

QString sizeText(qint64 bytes)
{
    if (bytes < 0)
        return {};
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    const double kb = static_cast<double>(bytes) / 1024.0;
    if (kb < 1024.0)
        return QStringLiteral("%1 KB").arg(kb, 0, 'f', kb < 10.0 ? 1 : 0);
    const double mb = kb / 1024.0;
    if (mb < 1024.0)
        return QStringLiteral("%1 MB").arg(mb, 0, 'f', mb < 10.0 ? 1 : 0);
    return QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 2);
}

QString timeText(std::uint32_t epoch)
{
    if (!epoch)
        return {};
    return QDateTime::fromSecsSinceEpoch(static_cast<qint64>(epoch))
        .toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

} // namespace

void LiteWindow::layoutPreview()
{
    m_previewRect = RECT {0, 0, 0, 0};
    if (!m_previewOpen)
        return;
    const RECT area = m_resultsRect;
    const int w = area.right - area.left;
    const int h = area.bottom - area.top;
    if (w <= 0 || h <= 0)
        return;
    // Wide enough to read a code line in, but never more than 60% of the list:
    // the names are what the box is for, the card is a guest.
    const int panelW = std::min(px(400, m_dpi), w * 6 / 10);
    m_previewRect = RECT {area.right - panelW, area.top, area.right, area.bottom};
}

bool LiteWindow::previewHolds(int x, int y) const
{
    if (!m_previewOpen)
        return false;
    const POINT pt {x, y};
    return ::PtInRect(&m_previewRect, pt) != 0;
}

void LiteWindow::releasePreviewBitmap()
{
    if (m_previewData.bitmap) {
        ::DeleteObject(m_previewData.bitmap);
        m_previewData.bitmap = nullptr;
    }
    m_previewData.imageW = m_previewData.imageH = 0;
    m_previewData.alpha = false;
}

void LiteWindow::togglePreview()
{
    if (m_previewOpen) {
        closePreview();
        return;
    }
    if (!m_previewEnabled)
        return; // switched off in the settings: the key is simply not there
    if (m_selected < 0 || m_selected >= static_cast<int>(m_rows.size()))
        return; // nothing selected: the key does nothing rather than open an empty card
    m_previewOpen = true;
    layoutPreview();
    requestPreview();
    invalidatePreview();
}

void LiteWindow::closePreview()
{
    if (!m_previewOpen)
        return;
    m_previewOpen = false;
    m_previewRect = RECT {0, 0, 0, 0};
    // Any answer still in the loader belongs to a card that is gone.
    m_previewGen = -1;
    releasePreviewBitmap();
    m_previewData = lpreview::Content {};
    m_previewLines.clear();
    m_previewLinesW = 0;
    m_previewHitSnippet.clear();
    m_previewHitMatches.clear();
    if (m_frame)
        ::InvalidateRect(m_frame, &m_resultsRect, FALSE);
}

void LiteWindow::invalidatePreview()
{
    if (!m_frame || !m_previewOpen)
        return;
    RECT rc = m_previewRect;
    ::InvalidateRect(m_frame, &rc, FALSE);
}

void LiteWindow::scrollPreview(int dy)
{
    if (!m_previewOpen)
        return;
    const int viewH = m_previewRect.bottom - m_previewRect.top - px(110, m_dpi);
    const int totalH = static_cast<int>(m_previewLines.size()) * m_previewLineH;
    const int maxScroll = std::max(0, totalH - std::max(0, viewH));
    const int next = std::clamp(m_previewScroll + dy, 0, maxScroll);
    if (next == m_previewScroll)
        return;
    m_previewScroll = next;
    invalidatePreview();
}

// The selected row's header lands at once (name, size, date, kind — all from
// the row), the content follows from the loader. That split is what makes the
// card feel instant even for a file that takes 200 ms to decode.
void LiteWindow::requestPreview()
{
    if (!m_previewOpen)
        return;
    if (m_selected < 0 || m_selected >= static_cast<int>(m_rows.size())) {
        closePreview();
        return;
    }
    const Row& row = m_rows.at(m_selected);
    // Same file as the card already shows (a re-sort, a re-run of the query):
    // re-decoding it would only cost a frame.
    if (m_previewData.kind != lpreview::Kind::Loading && !row.result.path.isEmpty()
        && m_previewData.path == row.result.path.toStdWString())
        return;
    releasePreviewBitmap();
    m_previewData = lpreview::Content {};
    m_previewData.kind = lpreview::Kind::Loading;
    m_previewData.path = row.result.path.toStdWString();
    m_previewLines.clear();
    m_previewLinesW = 0;
    m_previewScroll = 0;
    m_previewNote.clear();
    m_previewHitSnippet = row.content ? row.result.snippet : QString();
    m_previewHitMatches = row.content ? row.result.snippetMatches
                                      : QList<std::pair<qsizetype, qsizetype>> {};

    QString name = row.result.name;
    if (name.isEmpty()) {
        const int cut = row.result.path.lastIndexOf(u'\\');
        name = cut >= 0 ? row.result.path.mid(cut + 1) : row.result.path;
    }
    m_previewName = name.toStdWString();
    QStringList bits;
    if (row.result.isDir)
        bits << QStringLiteral("文件夹");
    else if (row.result.size >= 0)
        bits << sizeText(row.result.size);
    const QString when = timeText(row.result.modified);
    if (!when.isEmpty())
        bits << when;
    if (!row.result.isDir)
        bits << QString::fromStdWString(lpreview::typeLabel(m_previewData.path));
    if (row.content) {
        const QString location = contentLocation(row.result);
        if (!location.isEmpty())
            bits << location;
    }
    m_previewSub = bits.join(QStringLiteral("  ·  ")).toStdWString();

    if (row.result.isDir) {
        m_previewData.kind = lpreview::Kind::Meta;
        m_previewData.note = L"文件夹不在这里预览，Enter 打开它";
        return;
    }
    const int innerW = std::max(px(80, m_dpi),
        static_cast<int>(m_previewRect.right - m_previewRect.left) - px(32, m_dpi));
    const int innerH = std::max(px(80, m_dpi),
        static_cast<int>(m_previewRect.bottom - m_previewRect.top) - px(96, m_dpi));
    const bool thumb = lpreview::wantsThumb(m_previewData.path);
    // Twice the box: a 150% screen draws the decoded pixels 1:1 instead of
    // stretching a soft edge; capped so a huge panel cannot ask for a huge DIB.
    const int wantW = std::min(innerW * 2, px(1200, m_dpi));
    const int wantH = std::min(innerH * 2, px(1200, m_dpi));
    m_previewGen = m_previewLoader.request(m_previewData.path, wantW, wantH, thumb);
}

void LiteWindow::applyPreviewResult(int generation)
{
    lpreview::Content content;
    if (!m_previewLoader.take(generation, content))
        return;
    if (!m_previewOpen || generation != m_previewGen) {
        if (content.bitmap)
            ::DeleteObject(content.bitmap); // a card that is no longer showing
        return;
    }
    releasePreviewBitmap();
    const std::wstring note = content.note;
    m_previewData = std::move(content);
    if (!note.empty())
        m_previewNote = note;
    if (m_previewData.kind == lpreview::Kind::Text)
        m_previewLinesW = 0; // wrap on the next paint, for this width
    invalidatePreview();
}

void LiteWindow::buildPreviewLines(int textW)
{
    m_previewLinesW = textW;
    m_previewLines.clear();
    m_previewLineH = 0;
    if (m_previewData.kind != lpreview::Kind::Text || !m_frame || textW <= 0)
        return;
    HDC dc = ::GetDC(m_frame);
    if (!dc)
        return;
    HGDIOBJ old = ::SelectObject(dc, m_fontSub);
    TEXTMETRICW tm {};
    ::GetTextMetricsW(dc, &tm);
    m_previewLineH = tm.tmHeight + px(3, m_dpi);
    const std::wstring& text = m_previewData.text;
    std::size_t start = 0;
    while (start <= text.size() && m_previewLines.size() < 4000) {
        std::size_t end = text.find(L'\n', start);
        const bool last = end == std::wstring::npos;
        if (last)
            end = text.size();
        std::wstring rest = text.substr(start, end - start);
        if (rest.empty())
            m_previewLines.push_back(std::wstring());
        while (!rest.empty()) {
            int fit = 0;
            SIZE sz {0, 0};
            const int len = static_cast<int>(rest.size());
            if (!::GetTextExtentExPointW(dc, rest.c_str(), len, textW, &fit, nullptr, &sz)
                || fit <= 0)
                fit = 1;
            if (fit >= len) {
                m_previewLines.push_back(rest);
                break;
            }
            int cut = fit;
            // Break at the last space of the last fourteen fit characters,
            // so a word is not sliced in half when a space was in reach.
            for (int k = fit; k > std::max(1, fit - 14); --k) {
                if (rest[static_cast<std::size_t>(k)] == L' ') {
                    cut = k + 1;
                    break;
                }
            }
            m_previewLines.push_back(rest.substr(0, static_cast<std::size_t>(cut)));
            rest.erase(0, static_cast<std::size_t>(cut));
            while (!rest.empty() && rest.front() == L' ')
                rest.erase(rest.begin());
        }
        if (last)
            break;
        start = end + 1;
    }
    ::SelectObject(dc, old);
    ::ReleaseDC(m_frame, dc);
}

void LiteWindow::paintPreview(HDC dc)
{
    if (!m_previewOpen)
        return;
    const RECT area = m_previewRect;
    if (area.right <= area.left || area.bottom <= area.top)
        return;
    lprobe::Scope probe("paint.preview");
    const int save = ::SaveDC(dc);
    // The rows under the card are already drawn: erase with the same material
    // the rest of the window has, so the gutter around the card is not text.
    paintBackground(dc, area);
    ::IntersectClipRect(dc, area.left, area.top, area.right, area.bottom);

    RECT card {area.left + px(2, m_dpi), area.top + px(2, m_dpi), area.right - px(2, m_dpi),
        area.bottom - px(2, m_dpi)};
    const int radius = px(10, m_dpi) * 2;
    HPEN pen = ::CreatePen(PS_SOLID, 1, ltheme::kEditBorder);
    HGDIOBJ oldPen = ::SelectObject(dc, pen);
    HGDIOBJ oldBrush = ::SelectObject(dc, m_brushCard);
    ::RoundRect(dc, card.left, card.top, card.right, card.bottom, radius, radius);
    ::SelectObject(dc, oldBrush);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(pen);

    const int textL = card.left + px(12, m_dpi);
    const int textR = card.right - px(12, m_dpi);
    HGDIOBJ oldFont = ::SelectObject(dc, m_fontName);
    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, ltheme::kTitle);
    RECT nameRc {textL, card.top + px(10, m_dpi), textR, card.top + px(31, m_dpi)};
    drawFittedText(dc, QString::fromStdWString(m_previewName), nameRc,
        DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    ::SelectObject(dc, m_fontSub);
    ::SetTextColor(dc, ltheme::kSub);
    RECT subRc {textL, card.top + px(30, m_dpi), textR, card.top + px(47, m_dpi)};
    drawFittedText(dc, QString::fromStdWString(m_previewSub), subRc,
        DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    const int divY = card.top + px(50, m_dpi);
    RECT div {card.left + px(1, m_dpi), divY, card.right - px(1, m_dpi), divY + 1};
    HBRUSH divBrush = ::CreateSolidBrush(ltheme::kDivider);
    ::FillRect(dc, &div, divBrush);
    ::DeleteObject(divBrush);

    RECT body {textL, divY + px(10, m_dpi), textR, card.bottom - px(28, m_dpi)};
    if (!m_previewHitSnippet.isEmpty()) {
        RECT label {body.left, body.top, body.right, body.top + px(16, m_dpi)};
        ::SelectObject(dc, m_fontSub);
        ::SetTextColor(dc, ltheme::kSub);
        drawFittedText(dc, QStringLiteral("搜索命中"), label,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        RECT hit {body.left, label.bottom, body.right, label.bottom + px(22, m_dpi)};
        drawHighlightedSnippet(dc, m_previewHitSnippet, m_previewHitMatches, hit);
        body.top = hit.bottom + px(8, m_dpi);
    }
    const int bodyW = body.right - body.left;
    const int bodyH = body.bottom - body.top;

    if (m_previewData.kind == lpreview::Kind::Image && m_previewData.bitmap && bodyW > 0
        && bodyH > 0) {
        HDC mem = ::CreateCompatibleDC(dc);
        HGDIOBJ oldBmp = ::SelectObject(mem, m_previewData.bitmap);
        const int iw = std::min(m_previewData.imageW, bodyW);
        const int ih = std::min(m_previewData.imageH, bodyH);
        const int x = body.left + (bodyW - iw) / 2;
        const int y = body.top + (bodyH - ih) / 2;
        if (m_previewData.alpha) {
            BLENDFUNCTION bf {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            ::AlphaBlend(dc, x, y, iw, ih, mem, 0, 0, iw, ih, bf);
        } else {
            ::BitBlt(dc, x, y, iw, ih, mem, 0, 0, SRCCOPY);
        }
        ::SelectObject(mem, oldBmp);
        ::DeleteDC(mem);
    } else if (m_previewData.kind == lpreview::Kind::Text) {
        if (m_previewLinesW != bodyW)
            buildPreviewLines(bodyW);
        const int totalH = static_cast<int>(m_previewLines.size()) * m_previewLineH;
        const int maxScroll = std::max(0, totalH - std::max(0, bodyH));
        m_previewScroll = std::clamp(m_previewScroll, 0, maxScroll);
        ::SetTextColor(dc, ltheme::kTitle);
        // Clipped to the body: a half-scrolled line must be cut at the divider,
        // not drawn over the file's name and size.
        const int bodySave = ::SaveDC(dc);
        ::IntersectClipRect(dc, body.left, body.top, body.right, body.bottom);
        int y = body.top - m_previewScroll;
        for (const std::wstring& line : m_previewLines) {
            if (y > body.bottom)
                break;
            if (y + m_previewLineH >= body.top && !line.empty()) {
                ::TextOutW(dc, body.left, y, line.c_str(), static_cast<int>(line.size()));
            }
            y += m_previewLineH;
        }
        ::RestoreDC(dc, bodySave);
    } else {
        // Loading, or a card that has nothing to draw: say so where the
        // content would be, never leave the panel blank.
        const wchar_t* text = m_previewData.kind == lpreview::Kind::Loading ? L"正在读取…"
            : (m_previewData.kind == lpreview::Kind::Meta && !m_previewData.note.empty()
                    ? m_previewData.note.c_str()
                    : L"这类文件不在这里预览，Enter 打开");
        ::SetTextColor(dc, ltheme::kSub);
        RECT note = body;
        ::DrawTextW(dc, text, -1, &note,
            DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
    }

    if (!m_previewNote.empty() && m_previewData.kind != lpreview::Kind::Meta) {
        ::SelectObject(dc, m_fontStatus);
        ::SetTextColor(dc, ltheme::kHintText);
        RECT footer {textL, card.bottom - px(24, m_dpi), textR, card.bottom - px(6, m_dpi)};
        drawFittedText(dc, QString::fromStdWString(m_previewNote), footer,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    ::SelectObject(dc, m_fontStatus);
    ::SetTextColor(dc, ltheme::kHintText);
    RECT hint {textL, card.bottom - px(24, m_dpi), textR, card.bottom - px(6, m_dpi)};
    drawFittedText(dc, QStringLiteral("Alt+P 关闭 · 滚轮翻看"), hint,
        DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
    ::SelectObject(dc, oldFont);
    ::RestoreDC(dc, save);
}

// ---- window procedures -----------------------------------------------------

// IME goes to the focused frame, and the composition string is drawn by us
// (see LiteInlineEdit::paint): the system composition window would otherwise
// paint a second copy of the same characters at the same spot.
void LiteWindow::imeMessage(UINT msg, WPARAM wp, LPARAM lp, LRESULT& result)
{
    switch (msg) {
    case WM_IME_SETCONTEXT:
        result = ::DefWindowProcW(m_frame, msg, wp, lp & ~ISC_SHOWUICOMPOSITIONWINDOW);
        return;
    case WM_IME_STARTCOMPOSITION:
        m_input.positionIme();
        result = 0;
        return;
    case WM_IME_COMPOSITION: {
        HIMC imc = ::ImmGetContext(m_frame);
        if (imc) {
            wchar_t buf[512] {};
            if (lp & GCS_RESULTSTR) {
                const LONG n = ::ImmGetCompositionStringW(imc, GCS_RESULTSTR, buf,
                    sizeof buf - sizeof(wchar_t));
                m_input.commitComposition(
                    n > 0 ? QString::fromWCharArray(buf, n / 2) : QString());
            }
            if (lp & GCS_COMPSTR) {
                const LONG n = ::ImmGetCompositionStringW(imc, GCS_COMPSTR, buf,
                    sizeof buf - sizeof(wchar_t));
                m_input.setComposition(
                    n > 0 ? QString::fromWCharArray(buf, n / 2) : QString());
            }
            ::ImmReleaseContext(m_frame, imc);
        }
        m_input.positionIme();
        invalidateInputRegion();
        result = 0;
        return;
    }
    case WM_IME_ENDCOMPOSITION:
        m_input.endComposition();
        invalidateInputRegion();
        result = 0;
        return;
    default:
        break;
    }
    result = ::DefWindowProcW(m_frame, msg, wp, lp);
}

LRESULT CALLBACK LiteWindow::frameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    // Only a slow message is worth a line: this is what turns "the box did not
    // answer for 400 ms" into a message number.
    lprobe::Scope probe("msg", static_cast<int>(msg), 20000, true);
    LiteWindow* self = reinterpret_cast<LiteWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    // The shell broadcasts this after an Explorer restart: every NOTIFYICON
    // registration is gone at that point, so the box has to put its own back
    // or the tray icon is lost until the next launch.
    static const UINT kTaskbarCreated = ::RegisterWindowMessageW(L"TaskbarCreated");
    if (kTaskbarCreated && msg == kTaskbarCreated) {
        if (self) {
            self->m_tray = NOTIFYICONDATAW {};
            self->createTrayIcon();
        }
        return 0;
    }
    switch (msg) {
    case WM_CREATE:
        return 0;
    case WM_SIZE:
        if (self) {
            // The buffer is rebuilt at the new size, so what it holds is gone:
            // the list must lay its rows out again rather than shift them.
            self->m_surfScroll = -1;
            self->m_scrollShift = false;
            self->layout();
        }
        return 0;
    case WM_DPICHANGED: {
        if (self) {
            self->m_dpi = HIWORD(wp);
            self->releaseBackdrop(); // resample at the new scale on the next show
            self->rebuildFonts();
            self->layout();
            RECT* suggested = reinterpret_cast<RECT*>(lp);
            ::SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            // A visible box must not sit on the flat fallback until the next
            // summon just because the display scale changed underneath it.
            // sampleBackdrop() refuses to photograph a visible box, so drop it
            // for the ~30 ms the capture takes and put it straight back: one
            // blink when the user changes a display scale beats a grey box.
            if (::IsWindowVisible(hwnd)) {
                ::ShowWindow(hwnd, SW_HIDE);
                self->refreshMaterial(); // re-applies the material, or re-bakes
                ::ShowWindow(hwnd, SW_SHOW);
                self->updateShadow();
                ::InvalidateRect(hwnd, nullptr, FALSE); // a resize: every pixel moved
            }
        }
        return 0;
    }
    case WM_ERASEBKGND: {
        // Only reachable before the first WM_PAINT or when Windows resends an
        // erase after a resize; the frame owns every pixel either way.
        HDC dc = reinterpret_cast<HDC>(wp);
        RECT rc {};
        ::GetClientRect(hwnd, &rc);
        if (self)
            self->paintBackground(dc, rc);
        else
            ::FillRect(dc, &rc, reinterpret_cast<HBRUSH>(::GetStockObject(WHITE_BRUSH)));
        return 1;
    }
    case WM_PAINT:
        // One surface: background (the material), the query card, the type
        // strip, the list, then the status strip. Real-material mode needs the
        // DIB path so the alpha we write reaches the window surface; every
        // other mode paints opaque and copies straight out.
        if (self && self->m_materialTier != litebackdrop::Tier::None) {
            paintBufferedMaterial(hwnd, [self](HDC dc, const RECT& rc, const RECT& dirty) {
                {
                    // The list paints its own slice of backdrop (it may be
                    // shifting pixels rather than repainting them), so keep the
                    // general fill out of its rect. The help page, though, is a
                    // keyed transparent blit and needs the backdrop underneath.
                    lprobe::Scope stage("paint.bg");
                    const int bgSave = ::SaveDC(dc);
                    if (!self->m_helpMode) {
                        ::ExcludeClipRect(dc, self->m_resultsRect.left, self->m_resultsRect.top,
                            self->m_resultsRect.right, self->m_resultsRect.bottom);
                    }
                    self->paintBackground(dc, dirty);
                    ::RestoreDC(dc, bgSave);
                }
                if (intersects(dirty, self->m_inputRect)) {
                    lprobe::Scope stage("paint.input");
                    self->m_input.paint(dc);
                    self->paintScopeTabs(dc);
                }
                if (intersects(dirty, self->m_typeStripRect)) {
                    lprobe::Scope stage("paint.type");
                    self->paintTypeStrip(dc);
                }
                if (self->m_helpMode || intersects(dirty, self->m_resultsRect)) {
                    lprobe::Scope stage("paint.results");
                    self->paintResults(dc, rc, dirty);
                }
                if (self->m_previewOpen) {
                    lprobe::Scope stage("paint.preview");
                    self->paintPreview(dc);
                }
                {
                    RECT strip {rc.left, rc.bottom - px(ltheme::kStatusHeight, self->m_dpi),
                        rc.right, rc.bottom};
                    if (intersects(dirty, strip)) {
                        lprobe::Scope stage("paint.status");
                        self->paintStatus(dc, rc);
                    }
                }
                // The 更多 menu sits over the list and the strip, so it goes
                // after both: drawn from paintStatus it never appeared, because
                // opening it only invalidates the menu rect and that path never
                // reaches the strip.
                if (self->m_menuOpen) {
                    lprobe::Scope stage("paint.menu");
                    self->paintSortMenu(dc);
                }
            }, [self](BYTE* bits, int w, const RECT& dirty) {
                self->fixAlphaForMaterial(bits, w, dirty);
            });
        } else {
            paintBuffered(hwnd, [self](HDC dc, const RECT& rc, const RECT& dirty) {
                if (!self)
                    return;
                {
                    // Same split as the material path: the list paints the
                    // backdrop for its own rect (see paintResults).
                    lprobe::Scope stage("paint.bg");
                    const int bgSave = ::SaveDC(dc);
                    if (!self->m_helpMode) {
                        ::ExcludeClipRect(dc, self->m_resultsRect.left, self->m_resultsRect.top,
                            self->m_resultsRect.right, self->m_resultsRect.bottom);
                    }
                    self->paintBackground(dc, dirty);
                    ::RestoreDC(dc, bgSave);
                }
                if (intersects(dirty, self->m_inputRect)) {
                    lprobe::Scope stage("paint.input");
                    self->m_input.paint(dc);
                    self->paintScopeTabs(dc);
                }
                if (intersects(dirty, self->m_typeStripRect)) {
                    lprobe::Scope stage("paint.type");
                    self->paintTypeStrip(dc);
                }
                if (self->m_helpMode || intersects(dirty, self->m_resultsRect)) {
                    lprobe::Scope stage("paint.results");
                    self->paintResults(dc, rc, dirty);
                }
                if (self->m_previewOpen) {
                    lprobe::Scope stage("paint.preview");
                    self->paintPreview(dc);
                }
                {
                    RECT strip {rc.left, rc.bottom - px(ltheme::kStatusHeight, self->m_dpi),
                        rc.right, rc.bottom};
                    if (intersects(dirty, strip)) {
                        lprobe::Scope stage("paint.status");
                        self->paintStatus(dc, rc);
                    }
                }
                if (self->m_menuOpen) {
                    lprobe::Scope stage("paint.menu");
                    self->paintSortMenu(dc);
                }
            });
        }
        return 0;
    case kIconMessage:
        // An icon resolved off-thread: the rows that asked for it are on screen,
        // so the list redraws once with the real icon instead of the glyph.
        if (self && ::IsWindowVisible(hwnd))
            self->invalidateResultsRegion();
        return 0;
    case kPreviewMessage:
        // The card's content is back (or the loader gave up on it). Only the
        // card is dirty: the list did not change.
        if (self)
            self->applyPreviewResult(static_cast<int>(wp));
        return 0;
    case kToggleSettingsMessage:
        // Same toggle as Ctrl+, — one code path, two ways in.
        if (self) {
            if (self->m_settingsMode)
                self->closeSettings();
            else
                self->showSettings();
        }
        return 0;
    case WM_SETFOCUS:
        if (self) {
            self->m_input.setFocused(true);
            ::SetTimer(hwnd, kCaretTimer, kCaretBlinkMs, nullptr);
            self->m_input.positionIme();
        }
        return 0;    case WM_KILLFOCUS:
        if (self) {
            self->m_input.setFocused(false);
            ::KillTimer(hwnd, kCaretTimer);
        }
        return 0;
    case WM_CHAR:
        // Typed text goes straight into our own field.
        if (self && self->m_input.onChar(static_cast<wchar_t>(wp)))
            return 0;
        break;
    case WM_KEYDOWN: {
        if (!self)
            break;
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
        // Help is a scrolled page, not a list: navigation keys page it instead of
        // moving a (nonexistent) selection. Typing still falls through and edits
        // the query, which is how '?' is dismissed.
        if (self->m_helpMode) {
            const int line = px(24, self->m_dpi) * 2;
            switch (wp) {
            case VK_UP: self->scrollHelp(-line); return 0;
            case VK_DOWN: self->scrollHelp(line); return 0;
            case VK_PRIOR: self->scrollHelp(-px(320, self->m_dpi)); return 0;
            case VK_NEXT: self->scrollHelp(px(320, self->m_dpi)); return 0;
            case VK_HOME: self->scrollHelp(-1 << 20); return 0;
            case VK_END: self->scrollHelp(1 << 20); return 0;
            }
        }
        // Editing keys first; everything else is the box's own behaviour.
        if (self->m_input.onKeyDown(wp))
            return 0;
        // The 更多 menu, while it is open, owns the arrow keys, Enter and Esc
        // (Esc closes just the menu, as WinShun's does).
        if (self->m_menuOpen) {
            const int count = static_cast<int>(self->m_menuItems.size());
            switch (wp) {
            case VK_UP:
                self->m_menuHover = self->m_menuHover <= 0 ? count - 1 : self->m_menuHover - 1;
                ::InvalidateRect(hwnd, &self->m_menuRect, FALSE);
                return 0;
            case VK_DOWN:
                self->m_menuHover = (self->m_menuHover + 1) % std::max(1, count);
                ::InvalidateRect(hwnd, &self->m_menuRect, FALSE);
                return 0;
            case VK_RETURN:
                self->chooseMenuRow(self->m_menuHover >= 0 ? self->m_menuHover : self->m_menuCurrent);
                return 0;
            case VK_ESCAPE:
                self->closeSortMenu();
                return 0;
            }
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
                // Ctrl+Shift+Enter runs it elevated; Ctrl+Enter reveals it.
                if (::GetKeyState(VK_SHIFT) & 0x8000) {
                    if (self->onRunAsAdmin)
                        self->onRunAsAdmin();
                } else if (self->onReveal) {
                    self->onReveal();
                }
            } else {
                self->activateSelected();
            }
            return 0;
        case VK_ESCAPE:
            // The card closes first, then the settings page, then the box: an
            // Esc that closes the whole window over a page the user is reading
            // makes both feel like they are in the way.
            if (self->m_previewOpen) {
                self->closePreview();
                return 0;
            }
            if (self->m_settingsMode) {
                self->closeSettings();
                return 0;
            }
            self->hide();
            return 0;
        // Ctrl+, : the settings page. The comma is the system's settings
        // reflex, and the key is free in this box.
        case VK_OEM_COMMA:
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                if (self->m_settingsMode)
                    self->closeSettings();
                else
                    self->showSettings();
                return 0;
            }
            break;
        case VK_F2: self->toggleMode(); return 0;
        case VK_TAB:
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                // Ctrl+Tab walks the type strip, as WinShun's hint says.
                if (self->onTypeChip) {
                    const int count = fileTypeCount();
                    // -1 不限, -2 文件夹, then the kinds: all of them, in order.
                    const int order = self->m_typeChip == -1 ? 0
                        : (self->m_typeChip == -2 ? 1 : self->m_typeChip + 2);
                    const int step = (::GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1;
                    const int next = ((order + step) % (count + 2) + (count + 2)) % (count + 2);
                    self->onTypeChip(next == 0 ? -1 : (next == 1 ? -2 : next - 2));
                }
            } else {
                // Tab alone switches the scope: 全部 → 文件 → 内容 → 全部.
                const int step = (::GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1;
                const int next = ((self->m_scopeTab + step) % 3 + 3) % 3;
                if (self->onScopeTab)
                    self->onScopeTab(next);
            }
            return 0;
        case 'E':
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                self->toggleMode();
                return 0;
            }
            break;
        case 'S':
            // Ctrl+S cycles the order, as WinShun's footer says; Ctrl+Tab keeps
            // working for anyone used to this box.
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                if (self->onCycleSort)
                    self->onCycleSort();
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
        case 'C':
            // With a selection the field already copied the text; reaching here
            // means "caret only". Ctrl+Shift+C puts the file itself on the
            // clipboard (what Explorer's 复制 does), plain Ctrl+C the path.
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                if (::GetKeyState(VK_SHIFT) & 0x8000)
                    self->copySelectedFile();
                else
                    self->copySelectedPath();
                return 0;
            }
            break;
        case 'R':
            if (::GetKeyState(VK_CONTROL) & 0x8000) {
                if (self->onToggleRegex)
                    self->onToggleRegex();
                return 0;
            }
            break;
        // Ctrl+0 clears the strip, Ctrl+1 is 文件夹, Ctrl+2..9 the kinds in
        // strip order — the same order the chips are drawn in.
        case '0': case '1': case '2': case '3': case '4':
        case '5': case '6': case '7': case '8': case '9':
            if ((::GetKeyState(VK_CONTROL) & 0x8000) && self->onTypeChip) {
                const int chip = wp == '0' ? -1 : (wp == '1' ? -2 : static_cast<int>(wp - '2'));
                if (wp == '0' || wp == '1' || wp - '2' < fileTypeCount())
                    self->onTypeChip(chip);
                return 0;
            }
            break;
        }
        break;
    }
    case WM_SYSKEYDOWN: {
        if (!self)
            break;
        // Alt+1..9 opens the nth hit. Ctrl+1..9 are the type strip's, so the
        // old WinShun reflex — number the hit you want — moves to Alt, where
        // nothing else lives. Everything else (Alt+F4, Alt+Space, the system
        // menu) stays Windows' own. lParam bit 29 is the ALT context code, the
        // same thing WM_SYSKEYDOWN itself is defined by.
        const bool alt = (::GetKeyState(VK_MENU) & 0x8000) != 0 || (lp & (1 << 29)) != 0;
        if (alt && (wp == 'P' || wp == 'p')) {
            self->togglePreview();
            return 0;
        }
        if (alt && wp >= '1' && wp <= '9') {
            const int index = static_cast<int>(wp - '1');
            if (index < self->m_rows.size()) {
                self->m_selected = index;
                self->selectionChanged();
                self->activateSelected();
            }
            return 0;
        }
        break;
    }
    case WM_IME_SETCONTEXT:
    case WM_IME_STARTCOMPOSITION:
    case WM_IME_COMPOSITION:
    case WM_IME_ENDCOMPOSITION: {
        if (!self)
            break;
        LRESULT handled = 0;
        self->imeMessage(msg, wp, lp, handled);
        return handled;
    }
    case WM_MOUSEWHEEL: {
        if (!self)
            break;
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        // Precision touchpads report fractions of a notch. Integer-dividing the
        // raw delta would drop them (|delta| < 120 always yields 0), which reads
        // as "the wheel does not work"; carry the remainder instead.
        self->m_wheelRest += delta;
        const int notches = self->m_wheelRest / WHEEL_DELTA;
        if (notches == 0)
            return 0;
        self->m_wheelRest -= notches * WHEEL_DELTA;
        if (self->m_helpMode) {
            self->scrollHelp(-notches * px(72, self->m_dpi));
            return 0;
        }
        if (self->m_settingsMode)
            return 0; // the page fits; nothing under it may move
        // Over the card the wheel scrolls the preview, not the list under it.
        if (self->m_previewOpen) {
            POINT over {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ::ScreenToClient(self->m_frame, &over);
            if (::PtInRect(&self->m_previewRect, over)) {
                const int lineH = self->m_previewLineH > 0 ? self->m_previewLineH
                                                           : px(18, self->m_dpi);
                self->scrollPreview(-notches * lineH * 3);
                return 0;
            }
        }
        // A wheel over the type strip moves the strip, not the list: it is the
        // only way to reach the chips a narrow window leaves off the right.
        POINT pt {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ::ScreenToClient(self->m_frame, &pt);
        if (::PtInRect(&self->m_typeStripRect, pt)
            && self->m_stripContentW > static_cast<int>(self->m_typeStripRect.right
                    - self->m_typeStripRect.left) - px(6, self->m_dpi)) {
            const int room = static_cast<int>(self->m_typeStripRect.right - self->m_typeStripRect.left)
                - px(6, self->m_dpi);
            self->m_stripShift = std::clamp(
                self->m_stripShift - notches * px(40, self->m_dpi), 0,
                self->m_stripContentW - room);
            self->invalidateTypeStrip();
            return 0;
        }
        const int step = std::max(1, self->rowHeight(self->m_rows.isEmpty() ? LiteWindow::Row {} : self->m_rows.first()) / 2);
        // Whole notches (the fractional remainder is carried above), and the
        // glide is the timer's job: a single 108 px jump per wheel message is
        // exactly what felt like stepping instead of scrolling.
        self->m_scrollTarget = std::clamp(
            self->m_scrollTarget - notches * step * 3, 0, self->maxResultScroll());
        if (self->m_scrollTarget == self->m_scroll)
            self->invalidateResultsRegion(); // already at an end: nothing moves
        else
            self->startListScroll();
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!self)
            break;
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        // A press on a row that has travelled past the system drag threshold
        // becomes a drag of that file; until then it is still just a click.
        if (self->m_dragCandidate >= 0 && ::GetCapture() == hwnd) {
            const int dx = std::abs(x - self->m_dragStart.x);
            const int dy = std::abs(y - self->m_dragStart.y);
            if (dx > ::GetSystemMetrics(SM_CXDRAG) || dy > ::GetSystemMetrics(SM_CYDRAG)) {
                self->m_dragCandidate = -1;
                ::ReleaseCapture();
                self->dragSelected();
                return 0;
            }
        }
        if (::GetCapture() == hwnd)
            self->m_input.onMouseMove(x); // drag-select inside the card
        // Hover on the footer's chips and in the 更多 menu: a fill, not a
        // repaint of the list.
        {
            const int overIcon = self->footerIconAt(x, y);
            if (overIcon != self->m_iconHover) {
                self->m_iconHover = overIcon;
                self->invalidateStatusStrip();
            }
        }
        {
            const int over = self->m_menuOpen ? self->menuItemAt(x, y) : -1;
            if (over != self->m_menuHover) {
                self->m_menuHover = over;
                RECT rc = self->m_menuRect;
                ::InvalidateRect(hwnd, &rc, FALSE);
            }
            const int chip = self->footerChoiceAt(x, y);
            if (chip != self->m_footerHover) {
                self->m_footerHover = chip;
                self->invalidateStatusStrip();
            }
        }
        const int row = (self->previewHolds(x, y) || self->m_settingsMode) ? -1
            : self->rowAt(y - self->m_resultsRect.top);
        if (row != self->m_hover) {
            const int old = self->m_hover;
            self->m_hover = row;
            TRACKMOUSEEVENT tme {sizeof tme, TME_LEAVE, hwnd, 0};
            ::TrackMouseEvent(&tme);
            if (old >= 0 || row >= 0)
                self->invalidateResultsRegion();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (self && self->m_hover >= 0) {
            self->m_hover = -1;
            self->invalidateResultsRegion();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        if (!self)
            break;
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        ::SetFocus(hwnd);
        // The card is on top: a press on it belongs to the card (nothing there
        // is clickable yet), not to whatever row it covers.
        if (self->previewHolds(x, y))
            return 0;
        // The settings page takes every press that lands on it; a press in the
        // query card above it still belongs to the field.
        if (self->m_settingsMode) {
            const POINT pt {x, y};
            if (::PtInRect(&self->m_resultsRect, pt)) {
                self->settingsClickAt(x, y);
                return 0;
            }
        }
        // An open 更多 menu takes the click first: on a row it chooses, anywhere
        // else it just closes and the click does what it would have done.
        if (self->m_menuOpen) {
            const int item = self->menuItemAt(x, y);
            self->closeSortMenu();
            if (item >= 0) {
                if (self->onMenuChoice)
                    self->onMenuChoice(item);
                return 0;
            }
        }
        // A scope tab: 全部 / 文件 / 内容.
        const int tab = self->scopeTabAt(x, y);
        if (tab >= 0) {
            if (self->onScopeTab)
                self->onScopeTab(tab);
            return 0;
        }
        // The status strip's ⓘ and broom.
        const int icon = self->footerIconAt(x, y);
        if (icon == 0) {
            if (self->onHelp)
                self->onHelp();
            return 0;
        }
        if (icon == 1) {
            if (self->onClearHistory)
                self->onClearHistory();
            return 0;
        }
        // A footer chip: a sort, or the 更多 chip that opens the menu.
        const int choice = self->footerChoiceAt(x, y);
        if (choice >= 0) {
            const bool more = !self->m_menuItems.isEmpty()
                && choice == static_cast<int>(self->m_footerChips.size()) - 1;
            if (more)
                self->m_menuOpen ? self->closeSortMenu() : self->openSortMenu();
            else if (self->onFooterChoice)
                self->onFooterChoice(choice);
            return 0;
        }
        // The card takes its own clicks: caret placement and drag selection.
        if (self->m_input.onMouseDown(x, y)) {
            ::SetCapture(hwnd);
            return 0;
        }
        // A chip of the type strip: choosing a kind, or 不限 to drop it.
        if (self->typeChipAt(x, y) != -3) {
            if (self->onTypeChip)
                self->onTypeChip(self->typeChipAt(x, y));
            return 0;
        }
        // The empty page's two links sit above the (empty) list.
        if (self->m_rows.isEmpty() && !self->m_helpMode) {
            const POINT pt {x, y};
            if (::PtInRect(&self->m_linkSearch, pt)) {
                if (self->onSearchExcluded)
                    self->onSearchExcluded();
                return 0;
            }
            if (::PtInRect(&self->m_linkRules, pt)) {
                if (self->onShowExcludes)
                    self->onShowExcludes();
                return 0;
            }
        }
        const int row = self->rowAt(y - self->m_resultsRect.top);
        if (row >= 0 && row != self->m_selected) {
            const int oldSel = self->m_selected;
            self->m_selected = row;
            self->m_scrollChanged = false;
            self->ensureVisible(row);
            if (self->m_scrollChanged)
                self->invalidateResultsRegion();
            else
                self->invalidateRowRange(std::min(oldSel, row), std::max(oldSel, row));
            self->selectionChanged();
        } else if (row < 0) {
            self->invalidateResultsRegion();
        }
        ::SetCapture(hwnd);
        self->m_dragCandidate = row;
        self->m_dragStart = POINT {x, y};
        TRACKMOUSEEVENT tme {sizeof tme, TME_LEAVE, hwnd, 0};
        ::TrackMouseEvent(&tme);
        return 0;
    }
    case WM_RBUTTONUP: {
        if (!self)
            break;
        const int y = GET_Y_LPARAM(lp);
        if (self->m_helpMode)
            break;
        // A right click on the card is not a right click on the row beneath it.
        if (self->previewHolds(GET_X_LPARAM(lp), y))
            break;
        const int row = self->rowAt(y - self->m_resultsRect.top);
        if (row < 0)
            break;
        if (row != self->m_selected) {
            const int oldSel = self->m_selected;
            self->m_selected = row;
            self->m_scrollChanged = false;
            self->ensureVisible(row);
            if (self->m_scrollChanged)
                self->invalidateResultsRegion();
            else
                self->invalidateRowRange(std::min(oldSel, row), std::max(oldSel, row));
            self->selectionChanged();
        }
        self->showRowMenu(row);
        return 0;
    }
    case WM_LBUTTONUP:
        if (self) {
            self->m_input.onMouseUp();
            self->m_dragCandidate = -1; // a press that ended without travelling is a click
        }
        if (::GetCapture() == hwnd)
            ::ReleaseCapture();
        return 0;
    case WM_LBUTTONDBLCLK: {
        if (!self)
            break;
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        if (self->m_input.onMouseDown(x, y))
            return 0;
        const int row = self->rowAt(y - self->m_resultsRect.top);
        if (row >= 0) {
            self->m_selected = row;
            self->activateSelected();
        }
        return 0;
    }
    case WM_INPUT: {
        // Raw mouse, see setRawMouseSink: a button pressed outside the frame
        // closes the box immediately. It does not matter who owns the
        // foreground — the desktop, the taskbar's bare strip, a window that
        // refuses activation, an elevated app — and it does not matter how
        // short the press was.
        if (!self)
            break; // fall through: DefWindowProc frees the raw input buffer
        RAWINPUT ri {};
        UINT size = sizeof ri;
        const UINT got = ::GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT,
            &ri, &size, sizeof(RAWINPUTHEADER));
        if (got != static_cast<UINT>(-1) && ri.header.dwType == RIM_TYPEMOUSE) {
            const USHORT flags = ri.data.mouse.usButtonFlags;
            if (flags
                & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_DOWN)) {
                POINT pt {};
                ::GetCursorPos(&pt);
                RECT wr {};
                ::GetWindowRect(hwnd, &wr);
                if (!::PtInRect(&wr, pt))
                    self->hide();
            }
        }
        break;
    }
    case WM_TIMER:
        if (wp == kDebounceTimer && self) {
            ::KillTimer(hwnd, kDebounceTimer);
            self->submitQuery();
        } else if (wp == kCaretTimer && self) {
            self->m_input.tickBlink();
            self->invalidateInputRegion();
        } else if (wp == kMaterialCheckTimer && self) {
            self->runMaterialCheck();
        } else if (wp == kForegroundTimer && self) {
            ::KillTimer(hwnd, kForegroundTimer);
            if (self->isVisible() && ::GetForegroundWindow() != hwnd) {
                if (self->m_fgRetries < kForegroundRetries) {
                    ++self->m_fgRetries;
                    ::SetForegroundWindow(hwnd);
                    ::SetFocus(hwnd);
                    ::SetTimer(hwnd, kForegroundTimer, 80, nullptr);
                } else {
                    // Gave up grabbing the foreground: a visible box that can
                    // never be typed into is worse than no box — hide it.
                    self->hide();
                }
            }
        } else if (wp == kOutsideTimer && self) {
            if (!self->isVisible()) {
                // The box is already gone; this tick is the last one. Anything of
                // ours still composited (the shadow outlives the frame if a
                // message storm interleaves) has to go with it.
                if (self->m_shadow && ::IsWindowVisible(self->m_shadow))
                    ::ShowWindow(self->m_shadow, SW_HIDE);
                ::KillTimer(hwnd, kOutsideTimer);
                return 0;
            }
            // Belt: the mouse button itself. A press that lands outside the frame
            // closes it right here, so it works even when the click changes
            // nothing about the foreground — the desktop, the taskbar's empty
            // strip, a window that refuses activation, an elevated app. Polling
            // the button at frame rate means the reaction is prompt on every
            // press, not just the first one that happened to steal focus.
            const bool down = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0
                || (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0
                || (::GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
            // A launcher summon (double-click on the exe) arrives in the middle
            // of a click that landed outside the box; without this the assembly
            // would hide itself before it finished appearing.
            const bool launcherGrace = self->m_launcherGrace
                && ::GetTickCount() - self->m_launcherGrace < 700;
            if (down && !self->m_clickDown) {
                self->m_clickDown = true;
                POINT pt {};
                ::GetCursorPos(&pt);
                RECT wr {};
                ::GetWindowRect(hwnd, &wr);
                // A press on one of our own windows is not "outside": the row
                // menu is a popup of this process, and closing the box on the
                // click that picks a menu item would eat the choice.
                if (!launcherGrace && !::PtInRect(&wr, pt)
                    && !windowIsOurs(::WindowFromPoint(pt))) {
                    self->hide();
                    return 0;
                }
            } else if (!down) {
                self->m_clickDown = false;
            }
            // Braces: the foreground. Anything other than ourselves holding it
            // means the user moved on — hide, whatever the activation messages
            // said. The grace window belongs to the foreground-grab retry loop:
            // until it expires an inactive window may still be a summon in
            // flight, and hiding mid-grab would eat the keystroke.
            const HWND fg = ::GetForegroundWindow();
            if (fg == hwnd || (self->m_shadow && fg == self->m_shadow)) {
                self->m_everActive = true; // we do own the foreground
            } else if (windowIsOurs(fg)) {
                // Our own popup menu holding the foreground is still us: the
                // menu is a separate window of this process, and treating it as
                // "the user moved on" closed the box the moment the menu opened.
                self->m_everActive = true;
            } else if (!scriptedInstance() && !launcherGrace && (self->m_everActive
                    || self->m_fgRetries >= kForegroundRetries
                    || ::GetTickCount() - self->m_shownTick > kForegroundGraceMs)) {
                self->hide();
            }
        } else if (wp == kShadowSweepTimer && self) {
            ::KillTimer(hwnd, kShadowSweepTimer);
            if (self->isVisible())
                return 0; // summoned again: nothing to sweep, nothing to trim
            if (self->m_shadow && ::IsWindowVisible(self->m_shadow))
                ::ShowWindow(self->m_shadow, SW_HIDE);
            // A burst of searching inflates RSS and Windows only reclaims it
            // lazily; hand it back once the box has been gone for a moment.
            ::SetProcessWorkingSetSize(::GetCurrentProcess(),
                static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
        } else if (wp == kListScrollTimer && self) {
            // Same ease-out as the help page: a third of what is left per frame,
            // at least one pixel, so the list glides whatever the notch size.
            const int diff = std::clamp(self->m_scrollTarget, 0, self->maxResultScroll())
                - self->m_scroll;
            if (diff == 0) {
                ::KillTimer(hwnd, kListScrollTimer);
                return 0;
            }
            int step = std::abs(diff) < 8 ? diff : diff / 3;
            if (step == 0)
                step = diff > 0 ? 1 : -1;
            self->m_scroll = std::clamp(self->m_scroll + step, 0, self->maxResultScroll());
            self->invalidateListScroll();
        } else if (wp == kScrollTimer && self) {
            // Ease-out scroll: a quarter of the remaining distance per frame,
            // at least one pixel, so a wheel notch glides instead of jumping.
            const int diff = self->m_helpTarget - self->m_helpScroll;
            if (diff == 0) {
                ::KillTimer(hwnd, kScrollTimer);
                return 0;
            }
            int step = std::abs(diff) < 8 ? diff : diff / 3;
            if (step == 0)
                step = diff > 0 ? 1 : -1;
            self->m_helpScroll += step;
            self->invalidateResultsRegion();
        }
        return 0;
    case kTrayMessage:
        if (self) {
            // Version 4 hands the event in lParam as NIN_* (a left click is
            // NIN_SELECT, not WM_LBUTTONUP) — older shells still send the raw
            // mouse message, so both are answered here.
            //
            // Left means "give me the box", right means "show me the menu".
            // Both used to open the menu, which made the most common click on
            // a tray icon do the least expected thing.
            trayNote("recv", static_cast<long>(lp), 0);
            // Version 4 packs the icon id in the high word: lParam is
            // MAKELONG(event, uID), so the event has to be taken apart before
            // it can be compared. Comparing the whole lParam is why a right
            // click could reach this line nineteen times and still do nothing.
            const UINT event = LOWORD(lp);
            if (event == NIN_SELECT || event == NIN_KEYSELECT || event == WM_LBUTTONUP) {
                self->show();
            } else if (event == WM_CONTEXTMENU || event == WM_RBUTTONUP) {
                self->showTrayMenu();
            }
        }
        return 0;
    case kMenuPickedMessage:
        // An item chosen in the tray menu, which runs on its own thread: what it
        // picked becomes what the frame does, here, on the UI thread.
        if (self) {
            const int cmd = static_cast<int>(wp);
            if (cmd == 1) {
                self->show();
            } else if (cmd == 3) {
                // The page lives in the list's rect, so the box has to be up
                // first; show() asks for the start list, which lands behind it.
                self->show();
                self->showSettings();
            } else if (cmd >= 10 && cmd <= 12) {
                const int mode = cmd - 10;
                if (mode != self->m_backdropMode) {
                    self->setBackdropMode(mode);
                    if (self->onBackdropMode)
                        self->onBackdropMode(mode);
                }
            } else if (cmd == 2 && self->onQuit) {
                self->onQuit();
            }
        }
        return 0;
    case WM_HOTKEY:
    case kShowMessage:
        // Summon, never dismiss: the hotkey's job is "give me the box". Hiding
        // is Esc / clicking away, so a press can never look like it did nothing.
        // wParam 1 means the summon came from a second launch (a double-click on
        // the exe): the click that started it counts as "outside", so the
        // click-away belt gets a moment of mercy.
        if (self) {
            self->show();
            if (wp)
                self->m_launcherGrace = ::GetTickCount();
        }
        return 0;
    case WM_ACTIVATE:
        // WA_INACTIVE also arrives for a window that was *shown* without ever
        // becoming active (a refused foreground grab looks exactly like this).
        // Only a window that really had focus and then lost it should hide.
        if (self) {
            if (LOWORD(wp) == WA_ACTIVE) {
                self->m_everActive = true;
            } else if (LOWORD(wp) == WA_INACTIVE && self->m_everActive) {
                // A scripted instance (SAMPAN_INSTANCE set, used to drive the box
                // from a console) stays put: the console that launched it owns
                // the foreground and would otherwise hide every capture.
                if (scriptedInstance()) {
                    self->m_everActive = false;
                    ::SetTimer(hwnd, kForegroundTimer, 50, nullptr);
                    return 0;
                }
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
    case WM_DWMCOMPOSITIONCHANGED: // 0x031E
    case WM_THEMECHANGED:          // 0x031A
    case WM_DISPLAYCHANGE:         // 0x007E
    case WM_WTSSESSION_CHANGE:     // 0x02B1
        if (self)
            self->onEnvironmentChange();
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}



