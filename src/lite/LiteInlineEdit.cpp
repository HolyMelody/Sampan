#include "LiteInlineEdit.h"

#include "LiteQuery.h"
#include "LiteTheme.h"

#include <imm.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <cstring>

namespace {

int hp(int v, UINT dpi)
{
    return static_cast<int>((static_cast<long long>(v) * dpi + 48) / 96);
}

// pct% of fg over bg. The card sits on the window background, so a halo can be
// blended against that colour and drawn as a solid hairline: GDI has no alpha
// lines, but on a known backdrop a premixed colour is indistinguishable.
COLORREF mix(COLORREF fg, COLORREF bg, int pct)
{
    const int r = (GetRValue(fg) * pct + GetRValue(bg) * (100 - pct)) / 100;
    const int g = (GetGValue(fg) * pct + GetGValue(bg) * (100 - pct)) / 100;
    const int b = (GetBValue(fg) * pct + GetBValue(bg) * (100 - pct)) / 100;
    return RGB(r, g, b);
}

// Text selection inside a white field: Apple's light-mode selection wash, a
// step lighter than the accent so the dark text stays crisp on top of it.
constexpr COLORREF kSelFill = RGB(0xB4, 0xD7, 0xFF);

constexpr wchar_t kPlaceholder[] = L"搜索文件、文件夹、应用";

bool isHighSurrogate(wchar_t c) { return c >= 0xD800 && c <= 0xDBFF; }
bool isLowSurrogate(wchar_t c) { return c >= 0xDC00 && c <= 0xDFFF; }

} // namespace

void LiteInlineEdit::setDpi(UINT dpi)
{
    m_dpi = dpi;
    m_textHeight = hp(20, dpi);
    relayout();
    measure();
}

void LiteInlineEdit::setFont(HFONT font)
{
    m_font = font;
    measure();
    relayout();
}

void LiteInlineEdit::setCard(const RECT& card)
{
    m_card = card;
    relayout();
    scrollToCaret();
}

void LiteInlineEdit::relayout()
{
    m_padX = hp(ltheme::kPadX, m_dpi);
    m_iconSize = hp(13, m_dpi);
    m_gap = hp(8, m_dpi);
    m_textLeft = m_card.left + m_padX + m_iconSize + m_gap;
    m_textRight = m_card.right - m_padX;
}

void LiteInlineEdit::measure()
{
    if (!m_font)
        return;
    HDC dc = ::GetDC(m_frame);
    if (!dc)
        dc = ::GetDC(nullptr);
    HGDIOBJ old = ::SelectObject(dc, m_font);
    TEXTMETRICW tm {};
    ::GetTextMetricsW(dc, &tm);
    if (tm.tmHeight > 0)
        m_textHeight = tm.tmHeight;
    ::SelectObject(dc, old);
    ::ReleaseDC(m_frame, dc);
}

// Caret offsets for every index, in one call: dx[i] is the width of the first
// i+1 characters, so out[n] is the x of the caret after n characters.
std::vector<int> LiteInlineEdit::extents(HDC use) const
{
    const int n = textLen();
    std::vector<int> out(n + 1, 0);
    if (n == 0 || !m_font)
        return out;
    HDC dc = use;
    bool owned = false;
    if (!dc) {
        dc = ::GetDC(m_frame);
        owned = true;
    }
    HGDIOBJ old = ::SelectObject(dc, m_font);
    std::vector<int> dx(n, 0);
    int fit = 0;
    SIZE sz {};
    ::GetTextExtentExPointW(dc, reinterpret_cast<LPCWSTR>(m_text.utf16()), n, INT_MAX,
        &fit, dx.data(), &sz);
    for (int i = 1; i <= n; ++i)
        out[i] = dx[i - 1];
    ::SelectObject(dc, old);
    if (owned)
        ::ReleaseDC(m_frame, dc);
    return out;
}

int LiteInlineEdit::caretX() const
{
    const std::vector<int> ext = extents();
    return m_textLeft + ext[std::min(m_caret, textLen())] - m_scrollX;
}

void LiteInlineEdit::scrollToCaret()
{
    const int avail = m_textRight - m_textLeft;
    if (avail <= 0 || m_text.isEmpty()) {
        m_scrollX = 0;
        return;
    }
    const std::vector<int> ext = extents();
    const int total = ext[textLen()];
    if (total <= avail) {
        m_scrollX = 0;
        return;
    }
    const int caret = ext[std::min(m_caret, textLen())];
    const int margin = hp(2, m_dpi);
    if (caret - m_scrollX > avail - margin)
        m_scrollX = caret - avail + margin;
    if (caret - m_scrollX < 0)
        m_scrollX = caret;
    if (m_scrollX < 0)
        m_scrollX = 0;
}

int LiteInlineEdit::indexAtX(int x) const
{
    const int n = textLen();
    if (n == 0)
        return 0;
    const int rel = x - m_textLeft + m_scrollX;
    if (rel <= 0)
        return 0;
    const std::vector<int> ext = extents();
    for (int i = 1; i <= n; ++i)
        if (rel < ext[i])
            return (rel - ext[i - 1] < ext[i] - rel) ? i - 1 : i; // nearest boundary
    return n;
}

void LiteInlineEdit::paint(HDC dc)
{
    if (!m_frame || !m_font || m_card.right - m_card.left <= 2)
        return;

    const int rad = hp(ltheme::kEditCornerRadius, m_dpi) * 2;
    const COLORREF card = ltheme::kEditBg;
    HGDIOBJ oldBrush = ::SelectObject(dc, ::GetStockObject(HOLLOW_BRUSH));

    auto ring = [&](int inset, COLORREF color) {
        HPEN pen = ::CreatePen(PS_SOLID, 1, color);
        HGDIOBJ oldPen = ::SelectObject(dc, pen);
        ::RoundRect(dc, m_card.left - inset, m_card.top - inset,
            m_card.right + inset, m_card.bottom + inset, rad, rad);
        ::SelectObject(dc, oldPen);
        ::DeleteObject(pen);
    };
    if (m_focused) {
        // Two hairlines outside the card: 1px of tint hugging it, one more at
        // half strength. Reads as a soft focus ring without a gradient fill.
        ring(2, mix(ltheme::kCaret, ltheme::kBg, 14));
        ring(1, mix(ltheme::kCaret, ltheme::kBg, 40));
    }

    HBRUSH fill = ::CreateSolidBrush(card);
    HPEN border = ::CreatePen(PS_SOLID, 1,
        m_focused ? mix(ltheme::kCaret, card, 55) : ltheme::kEditBorder);
    ::SelectObject(dc, fill);
    HGDIOBJ oldPen = ::SelectObject(dc, border);
    ::RoundRect(dc, m_card.left, m_card.top, m_card.right, m_card.bottom, rad, rad);
    ::SelectObject(dc, oldPen);
    ::SelectObject(dc, oldBrush);
    ::DeleteObject(border);
    ::DeleteObject(fill);

    // Magnifier. Drawn, not an icon font: 13px of two strokes stays crisp at
    // every dpi and costs no resource.
    const int is = m_iconSize;
    const int ix = m_card.left + m_padX;
    const int iy = m_card.top + ((m_card.bottom - m_card.top) - is) / 2;
    const int glass = is - hp(4, m_dpi);
    const int penW = std::max(1, hp(1.2, m_dpi));
    HPEN glyph = ::CreatePen(PS_SOLID, penW, ltheme::kHintText);
    oldPen = ::SelectObject(dc, glyph);
    ::SelectObject(dc, ::GetStockObject(HOLLOW_BRUSH));
    ::Ellipse(dc, ix, iy, ix + glass, iy + glass);
    ::MoveToEx(dc, ix + glass - penW / 2, iy + glass - penW / 2, nullptr);
    ::LineTo(dc, ix + is - 1, iy + is - 1);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(glyph);

    const int ty = m_card.top + ((m_card.bottom - m_card.top) - m_textHeight) / 2;
    const int save = ::SaveDC(dc);
    ::IntersectClipRect(dc, m_textLeft, m_card.top + 1, m_textRight, m_card.bottom - 1);
    ::SetBkMode(dc, TRANSPARENT);
    ::SelectObject(dc, m_font);
    const std::vector<int> ext = extents(dc);

    if (hasSelection()) {
        const int a = std::min(m_caret, m_anchor);
        const int b = std::max(m_caret, m_anchor);
        const int x1 = m_textLeft + ext[a] - m_scrollX;
        const int x2 = m_textLeft + ext[b] - m_scrollX;
        const int v = hp(6, m_dpi);
        HBRUSH sel = ::CreateSolidBrush(kSelFill);
        HGDIOBJ ob = ::SelectObject(dc, sel);
        HGDIOBJ op = ::SelectObject(dc, ::GetStockObject(NULL_PEN));
        ::RoundRect(dc, x1 - 1, m_card.top + v, x2 + 1, m_card.bottom - v,
            hp(4, m_dpi), hp(4, m_dpi));
        ::SelectObject(dc, op);
        ::SelectObject(dc, ob);
        ::DeleteObject(sel);
    }

    if (m_text.isEmpty() && m_comp.isEmpty()) {
        ::SetTextColor(dc, ltheme::kHintText);
        // Sit the placeholder to the right of the caret instead of under it.
        const int shift = (m_focused && m_caretOn) ? std::max(1, hp(1.5, m_dpi)) + 1 : 0;
        ::TextOutW(dc, m_textLeft + shift, ty, kPlaceholder,
            static_cast<int>(std::wcslen(kPlaceholder)));
    } else {
        ::SetTextColor(dc, ltheme::kTitle);
        if (!m_text.isEmpty())
            ::TextOutW(dc, m_textLeft - m_scrollX, ty,
                reinterpret_cast<LPCWSTR>(m_text.utf16()), textLen());
        if (!m_comp.isEmpty()) {
            const int cx = m_textLeft + ext[std::min(m_caret, textLen())] - m_scrollX;
            ::TextOutW(dc, cx, ty, reinterpret_cast<LPCWSTR>(m_comp.utf16()), m_comp.size());
            SIZE cs {};
            ::GetTextExtentPoint32W(dc, reinterpret_cast<LPCWSTR>(m_comp.utf16()),
                m_comp.size(), &cs);
            RECT ul {cx, ty + m_textHeight - hp(2, m_dpi), cx + cs.cx, ty + m_textHeight};
            HBRUSH ub = ::CreateSolidBrush(ltheme::kCaret);
            ::FillRect(dc, &ul, ub);
            ::DeleteObject(ub);
        }
    }

    if (m_focused && m_caretOn && !hasSelection() && m_comp.isEmpty()) {
        const int cx = m_textLeft + ext[std::min(m_caret, textLen())] - m_scrollX;
        RECT caret {cx, m_card.top + hp(7, m_dpi), cx + std::max(1, hp(1.5, m_dpi)),
            m_card.bottom - hp(7, m_dpi)};
        HBRUSH cb = ::CreateSolidBrush(ltheme::kCaret);
        ::FillRect(dc, &caret, cb);
        ::DeleteObject(cb);
    }
    ::RestoreDC(dc, save);
}

void LiteInlineEdit::positionIme()
{
    if (!m_frame)
        return;
    POINT pt {caretX(), (m_card.top + m_card.bottom) / 2};
    ::ClientToScreen(m_frame, &pt);
    HIMC imc = ::ImmGetContext(m_frame);
    if (!imc)
        return;
    COMPOSITIONFORM cf {};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos = pt;
    ::ImmSetCompositionWindow(imc, &cf);
    CANDIDATEFORM cand {};
    cand.dwIndex = 0;
    cand.dwStyle = CFS_CANDIDATEPOS;
    cand.ptCurrentPos = pt;
    cand.ptCurrentPos.y += hp(26, m_dpi); // the candidate list hangs below the card
    ::ImmSetCandidateWindow(imc, &cand);
    ::ImmReleaseContext(m_frame, imc);
}

bool LiteInlineEdit::inCard(int x, int y) const
{
    return x >= m_card.left && x < m_card.right && y >= m_card.top && y < m_card.bottom;
}

void LiteInlineEdit::setFocused(bool on)
{
    if (m_focused == on)
        return;
    m_focused = on;
    wakeCaret();
    notifyRepaint();
}

void LiteInlineEdit::setText(const QString& text, bool selectAllText)
{
    m_text = text;
    m_comp.clear();
    m_caret = selectAllText ? 0 : textLen();
    m_anchor = selectAllText ? textLen() : m_caret;
    m_scrollX = 0;
    m_undo.clear();
    wakeCaret();
    notifyRepaint();
}

void LiteInlineEdit::selectAll()
{
    m_anchor = 0;
    m_caret = textLen();
    scrollToCaret();
    m_scrollX = 0; // show the head of the query, not its tail
    wakeCaret();
    notifyRepaint();
}

QString LiteInlineEdit::selectedText() const
{
    const int a = std::min(m_caret, m_anchor);
    const int b = std::max(m_caret, m_anchor);
    return b > a ? m_text.mid(a, b - a) : QString();
}

void LiteInlineEdit::notifyRepaint()
{
    if (onRepaint)
        onRepaint();
}

void LiteInlineEdit::notifyChanged()
{
    scrollToCaret();
    wakeCaret();
    notifyRepaint();
    if (onTextChanged)
        onTextChanged();
}

void LiteInlineEdit::pushUndo()
{
    if (!m_undo.empty() && m_undo.back() == m_text)
        return;
    m_undo.push_back(m_text);
    if (m_undo.size() > 64)
        m_undo.erase(m_undo.begin());
}

void LiteInlineEdit::undo()
{
    if (m_undo.empty())
        return;
    m_text = m_undo.back();
    m_undo.pop_back();
    m_caret = m_anchor = textLen();
    notifyChanged();
}

void LiteInlineEdit::replaceSelection(const QString& insert)
{
    const int a = std::min(m_caret, m_anchor);
    const int b = std::max(m_caret, m_anchor);
    if (a == b && insert.isEmpty())
        return;
    pushUndo();
    m_text.replace(a, b - a, insert);
    m_caret = m_anchor = a + insert.size();
    notifyChanged();
}

void LiteInlineEdit::moveCaret(int index, bool extend)
{
    m_caret = std::clamp(index, 0, static_cast<int>(textLen()));
    if (!extend)
        m_anchor = m_caret;
    scrollToCaret();
    wakeCaret();
    notifyRepaint();
}

void LiteInlineEdit::wordStep(int direction, bool extend)
{
    const int n = textLen();
    int i = m_caret;
    if (direction < 0) {
        while (i > 0 && m_text[i - 1].isSpace())
            --i;
        while (i > 0 && !m_text[i - 1].isSpace())
            --i;
    } else {
        while (i < n && m_text[i].isSpace())
            ++i;
        while (i < n && !m_text[i].isSpace())
            ++i;
    }
    moveCaret(i, extend);
}

void LiteInlineEdit::copySelection(bool cut)
{
    const QString sel = selectedText();
    if (sel.isEmpty())
        return;
    if (::OpenClipboard(m_frame)) {
        ::EmptyClipboard();
        const int bytes = (sel.size() + 1) * static_cast<int>(sizeof(wchar_t));
        if (HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, bytes)) {
            if (void* dst = ::GlobalLock(mem)) {
                std::memcpy(dst, sel.utf16(), bytes);
                ::GlobalUnlock(mem);
                ::SetClipboardData(CF_UNICODETEXT, mem);
            }
        }
        ::CloseClipboard();
    }
    if (cut)
        replaceSelection(QString());
}

void LiteInlineEdit::paste()
{
    if (!::IsClipboardFormatAvailable(CF_UNICODETEXT) || !::OpenClipboard(m_frame))
        return;
    QString text;
    if (HANDLE h = ::GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* src = static_cast<const wchar_t*>(::GlobalLock(h))) {
            text = QString::fromWCharArray(src);
            ::GlobalUnlock(h);
        }
    }
    ::CloseClipboard();
    // A query is one line: a multi-line paste becomes its visible shape.
    for (QChar& ch : text)
        if (ch == u'\r' || ch == u'\n' || ch == u'\t')
            ch = u' ';
    if (!text.isEmpty())
        replaceSelection(text);
}

bool LiteInlineEdit::onChar(wchar_t ch)
{
    if (ch < 0x20 || ch == 0x7F)
        return true; // control characters are handled as keys, never as text
    // A kind of file's keyword, then a space: "documents: ", so naming a kind
    // never needs a colon typed by hand (WinShun's TypeKeywordSpace). Only a
    // whole word that is exactly a keyword completes; anything else is a space.
    if ((ch == L' ' || ch == 0x3000) && !hasSelection() && completesWordBeforeCaret()) {
        replaceSelection(QStringLiteral(": "));
        return true;
    }
    replaceSelection(QString(ch));
    return true;
}

// Whether the word ending at the caret is a kind's keyword (or a comma list
// of them), which a space completes to "keyword: ".
bool LiteInlineEdit::completesWordBeforeCaret() const
{
    int start = m_caret;
    while (start > 0 && !m_text[start - 1].isSpace())
        --start;
    if (start == m_caret)
        return false;
    return completesTypeKeyword(QStringView(m_text).mid(start, m_caret - start));
}

bool LiteInlineEdit::onKeyDown(WPARAM vk)
{
    const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;

    switch (vk) {
    case VK_LEFT:
        if (ctrl)
            wordStep(-1, shift);
        else
            moveCaret(m_caret - 1, shift);
        return true;
    case VK_RIGHT:
        if (ctrl)
            wordStep(1, shift);
        else
            moveCaret(m_caret + 1, shift);
        return true;
    case VK_HOME:
        // Bare Home/End belong to the result list (documented behaviour);
        // with Ctrl they are the text's ends, which the list never used.
        if (!ctrl)
            return false;
        moveCaret(0, shift);
        return true;
    case VK_END:
        if (!ctrl)
            return false;
        moveCaret(textLen(), shift);
        return true;
    case VK_BACK:
        if (hasSelection()) {
            replaceSelection(QString());
        } else if (m_caret > 0) {
            const int unit = (m_caret >= 2 && isLowSurrogate(m_text[m_caret - 1].unicode())
                                 && isHighSurrogate(m_text[m_caret - 2].unicode()))
                ? 2
                : 1;
            m_anchor = m_caret - unit;
            replaceSelection(QString());
        }
        return true;
    case VK_DELETE:
        if (hasSelection()) {
            replaceSelection(QString());
        } else if (m_caret < textLen()) {
            const int unit = (m_caret + 1 < textLen()
                                 && isHighSurrogate(m_text[m_caret].unicode())
                                 && isLowSurrogate(m_text[m_caret + 1].unicode()))
                ? 2
                : 1;
            m_anchor = m_caret + unit;
            replaceSelection(QString());
            m_caret = m_anchor = std::min(m_caret, static_cast<int>(textLen()));
        }
        return true;
    default:
        break;
    }

    if (!ctrl)
        return false;
    switch (vk) {
    case 'A':
        selectAll();
        return true;
    case 'C':
        if (hasSelection()) {
            copySelection(false);
            return true;
        }
        return false; // no selection: the caller copies the selected path
    case 'X':
        copySelection(true);
        return true;
    case 'V':
        paste();
        return true;
    case 'Z':
        undo();
        return true;
    default:
        return false;
    }
}

bool LiteInlineEdit::onMouseDown(int x, int y)
{
    if (!inCard(x, y))
        return false;
    m_caret = m_anchor = indexAtX(x);
    m_dragging = true;
    scrollToCaret();
    wakeCaret();
    notifyRepaint();
    return true;
}

void LiteInlineEdit::onMouseMove(int x)
{
    if (!m_dragging)
        return;
    m_caret = indexAtX(x);
    scrollToCaret();
    wakeCaret();
    notifyRepaint();
}

void LiteInlineEdit::setComposition(const QString& text)
{
    m_comp = text;
    scrollToCaret();
    wakeCaret();
    notifyRepaint();
}

void LiteInlineEdit::commitComposition(const QString& text)
{
    m_comp.clear();
    if (text.isEmpty())
        notifyRepaint();
    else
        replaceSelection(text);
}

void LiteInlineEdit::endComposition()
{
    if (m_comp.isEmpty())
        return;
    m_comp.clear();
    notifyRepaint();
}
