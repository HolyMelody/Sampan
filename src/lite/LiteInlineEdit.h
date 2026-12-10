#pragma once

#include <QString>

#include <functional>
#include <vector>

#include <windows.h>

// The query line, drawn by us instead of a child EDIT control.
//
// Why not EDIT: the stock control is a separate HWND with its own client
// background, its own caret and its own focus rectangle. It can never sit on
// the card as part of the same surface — you always see a white rectangle
// with a grey 3D edge on top of a white card, and its caret is whatever
// Windows decides. Here the card, the magnifier, the text, the selection, the
// caret and the IME composition underline are one drawing into the frame's
// back buffer, so there is nothing to compositing away.
//
// Focus and IME still belong to the frame window: it holds the keyboard focus
// and receives WM_CHAR / WM_IME_*, and hands them here.
class LiteInlineEdit {
public:
    void attach(HWND frame) { m_frame = frame; }
    void setDpi(UINT dpi);
    void setFont(HFONT font);
    void setCard(const RECT& card); // client coords of the white card

    void paint(HDC dc);
    void positionIme(); // composition + candidate window under the caret
    bool inCard(int x, int y) const;

    void setFocused(bool on);
    bool focused() const { return m_focused; }
    void tickBlink() { m_caretOn = !m_caretOn; }
    void wakeCaret() { m_caretOn = true; }

    void setText(const QString& text, bool selectAll);
    const QString& text() const { return m_text; }
    void selectAll();
    bool hasSelection() const { return m_caret != m_anchor; }
    QString selectedText() const;

    // Return true when the key was consumed here. Anything that is not text
    // editing (Enter, Esc, Up/Down, F2, Tab, Ctrl+C with no selection…) is
    // left to the caller, which owns the box's behaviour.
    bool onChar(wchar_t ch);
    bool onKeyDown(WPARAM vk);

    bool onMouseDown(int x, int y); // true when the click landed in the card
    void onMouseMove(int x);        // drag select; caller holds the capture
    void onMouseUp() { m_dragging = false; }

    // IME
    void setComposition(const QString& text);
    void commitComposition(const QString& text);
    void endComposition();
    bool composing() const { return !m_comp.isEmpty(); }

    std::function<void()> onTextChanged; // re-search (debounced by the owner)
    std::function<void()> onRepaint;     // caret or selection moved

private:
    int textLen() const { return static_cast<int>(m_text.size()); }
    bool completesWordBeforeCaret() const;
    void relayout();
    void measure();
    void scrollToCaret();
    std::vector<int> extents(HDC use = nullptr) const; // caret x offsets, size() == text.size()+1
    int indexAtX(int x) const;
    void replaceSelection(const QString& insert);
    void pushUndo();
    void undo();
    void notifyChanged();
    void notifyRepaint();
    void moveCaret(int index, bool extend);
    void wordStep(int direction, bool extend);
    void copySelection(bool cut);
    void paste();
    int caretX() const;

    HWND m_frame = nullptr;
    UINT m_dpi = 96;
    HFONT m_font = nullptr;
    RECT m_card {};
    int m_padX = 12;
    int m_iconSize = 13;
    int m_gap = 8;
    int m_textLeft = 0;
    int m_textRight = 0;
    int m_textHeight = 16;

    QString m_text;
    QString m_comp; // IME composition in flight
    int m_caret = 0;
    int m_anchor = 0;
    int m_scrollX = 0;
    bool m_focused = false;
    bool m_caretOn = true;
    bool m_dragging = false;

    // Undo is a plain snapshot stack: a query line is a handful of characters,
    // and a full snapshot per edit is smaller than the bookkeeping that would
    // track deltas.
    std::vector<QString> m_undo;
};
