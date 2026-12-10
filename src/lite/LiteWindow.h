#pragma once

#include "SearchTypes.h"
#include "LiteTheme.h"
#include "LiteInlineEdit.h"
#include "LiteBackdrop.h"

#include <QList>
#include <QString>

#include <atomic>
#include <functional>
#include <string>
#include <vector>
#include <windows.h>
#include <shellapi.h>

// The lite box: a borderless topmost popup with a query line, a result list
// and a status strip, all plain Win32/GDI (no Qt Gui). It owns no engine:
// the app feeds it results and it reports what the user did.
class LiteWindow {
public:
    LiteWindow();
    ~LiteWindow();
    LiteWindow(const LiteWindow&) = delete;
    LiteWindow& operator=(const LiteWindow&) = delete;

    bool create(); // registers the window classes and makes the window (hidden)
    HWND hwnd() const noexcept { return m_frame; }
    HWND shadowHwnd() const noexcept { return m_shadow; } // for cross-thread hide

    void show(const QString& query = {});
    void hide() noexcept;
    bool isVisible() const noexcept;
    void setQuery(const QString& text); // into the box, caret at the end
    QString query() const;

    // Results. Name rows and content rows are kept apart so the view knows a
    // content row has a snippet line.
    void setNameResults(const QList<ws::SearchResult>& results);
    void clearResults(); // a new search of the other mode starts: drop every row
    void addContentResults(const QList<ws::SearchResult>& results);
    void setStatus(const QString& text);
    // The mode badge by the status ("内容" while content search is on).
    void setModeBadge(const QString& text);
    // The current sort, shown beside the badge ("最匹配" etc.).
    void setSortLabel(const QString& text);

    // "Ctrl+Alt+Space" style; empty unregisters. The window toggles itself.
    bool setHotkey(const QString& spec);
    // Every word of the query is a regular expression (Ctrl+R, as WinShun's):
    // the box says so in the badge while it is on. The search itself is the
    // owner's: it reads this when it submits.
    bool regexMode() const noexcept { return m_regexMode; }
    void setRegexMode(bool on);
    // The kinds, as the strip above the list names them: -1 nothing chosen,
    // -2 folders alone, otherwise an index in the kinds table. The search is
    // the owner's: it reads this when it submits.
    int typeChip() const noexcept { return m_typeChip; }
    void setTypeChip(int chip);
    // 窗口材质总闸: 0 自动 / 1 磨砂(抓屏材质) / 2 关闭(纯色 #F5F5F7).
    // The app owns persistence; the window only applies it.
    void setBackdropMode(int mode);
    int backdropMode() const { return m_backdropMode; }
    // The highlighted row's result (empty path when nothing is selected).
    ws::SearchResult selectedResult() const;

    std::function<void(const QString&)> onQuery; // the box's text, ~80 ms after it changed
    std::function<void(const ws::SearchResult&)> onActivate; // Enter / double click
    std::function<void()> onReveal;   // Ctrl+Enter: show in Explorer
    std::function<void()> onTerminal; // Ctrl+T: open containing folder in a terminal
    std::function<void()> onDelete;   // Ctrl+D: delete to the Recycle Bin
    std::function<void()> onToggleContent; // F2, Ctrl+E or Tab: content mode
    std::function<void()> onCycleSort; // Ctrl+Tab: next sort order
    std::function<void()> onToggleRegex; // Ctrl+R: regex mode on or off
    std::function<void(int)> onTypeChip; // a chip of the type strip was clicked
    std::function<void()> onHidden;
    std::function<void()> onQuit; // tray menu "退出"
    std::function<void(int)> onBackdropMode; // tray menu picked a material mode

private:
    struct Row {
        ws::SearchResult result;
        bool content = false;
    };

    static LRESULT CALLBACK frameProc(HWND, UINT, WPARAM, LPARAM);

    void layout();
    void rebuildFonts(); // on create and on a scale change, never on a resize
    void paintBackground(HDC dc, const RECT& rc); // the window material
    // P4.2-A: sample + blur + veil what sits behind the box, once per show.
    void sampleBackdrop();
    void releaseBackdrop();
    // Real DWM material (LiteBackdrop): resolve the four-tier chain, apply
    // it while hidden, verify it after show, degrade on failure.
    struct QuarterBackdrop {
        std::vector<BYTE> px; // top-down BGRA at quarter resolution
        int w = 0, h = 0;
        bool ok = false;
    };
    QuarterBackdrop grabQuarterBackdrop();
    void bakeQuarterBackdrop(const QuarterBackdrop& q, int veil);
    litebackdrop::Tier resolveMaterialWant(); // caches the probe (mutable state)
    void refreshMaterial();
    void runMaterialCheck();
    void fixAlphaForMaterial(BYTE* bits, int w, const RECT& dirty);
    void ensureVeilBrush();
    void releaseVeilBrush();
    void onEnvironmentChange(); // re-probe on DWM/theme/display/session msgs
    void paintStatus(HDC dc, const RECT& rc);
    // The type strip: chips drawn once per change, never per frame.
    void paintTypeStrip(HDC dc);
    void invalidateTypeStrip();
    // The chips' rects, in strip order (index 0 is 不限, 1 文件夹, then the
    // kinds); what paintTypeStrip draws and a click tests against.
    void layoutTypeChips();
    int typeChipAt(int x, int y) const;
    struct Chip {
        int id = -1;
        RECT rc {};
        QString text;
    };
    std::vector<Chip> m_chips;
    void paintResults(HDC dc, const RECT& rc, const RECT& dirty);
    // The empty-list hint: wrapped once per width, then drawn line by line.
    void paintHint(HDC dc);
    void wrapHint(int boxW);
    void paintHelp(HDC dc, const RECT& rc); // the "?"-prefixed help page
    void drawHelpCards(HDC dc, int originX, int originY); // the page's cards only
    void buildHelpPage();   // bake the page once: a frame then costs one blit
    void releaseHelpPage();
    int helpMaxScroll() const; // logical px the help page overflows by
    void scrollHelp(int dy);
    void armQueryDebounce();
    void invalidateInputRegion(); // the query card: focus ring, caret, text
    void imeMessage(UINT msg, WPARAM wp, LPARAM lp, LRESULT& result);
    void submitQuery();
    void activateSelected();
    void toggleMode();
    void copySelectedPath();
    void moveSelection(int delta);
    void selectEdge(bool last);
    void pageSelection(int direction);
    void ensureVisible(int index); // returns via m_scrollChanged
    bool m_scrollChanged = false;
    void invalidateRowRange(int first, int last); // dirty-rect: only these rows
    void invalidateResultsRegion(); // whole list area, still not the whole window
    void invalidateStatusStrip(); // the bottom bar is the only thing that changed
    int rowAt(int y) const;
    void selectionChanged();
    int rowHeight(const Row& row) const;
    // Ctrl+D arms a confirm bar first; Enter confirms, Esc/timeout cancels.
    void armDelete();
    void disarmDelete();
    // Chrome: fit the window height to the result count (capped), keep the
    // drop-shadow layered window in sync, and re-apply the rounded region.
    void fitWindowHeight();
    void updateShadow();
    void applyRoundRegion();

    QList<Row> m_rows;
    int m_selected = -1;
    int m_hover = -1;
    int m_scroll = 0; // pixels from the top
    QString m_status;
    bool m_deleteArmed = false; // the status strip is asking "delete X?"
    QString m_deleteName;
    QString m_badge;
    QString m_sortLabel;
    bool m_helpMode = false; // query starts with '?' — results area shows help
    int m_helpScroll = 0;    // the help page is taller than the list: scroll offset
    int m_helpTarget = 0;    // where the smooth scroll is heading
    int m_wheelRest = 0;     // sub-notch wheel delta carried to the next event
    // The help page baked to a keyed bitmap (see kHelpPageKey in the .cpp).
    HDC m_helpPageDc = nullptr;
    HBITMAP m_helpPageBmp = nullptr;
    HGDIOBJ m_helpPageOld = nullptr;
    int m_helpPageW = 0, m_helpPageH = 0;
    UINT m_helpPageDpi = 0;
    // The empty-list hint, wrapped for one width and reused until it changes:
    // DT_WORDBREAK on this mixed CJK/Latin run costs ~13 ms per paint.
    std::vector<std::wstring> m_hintLines;
    int m_hintWrapW = 0;
    // Click-away: the mouse button is sampled every frame, so a press that lands
    // outside the frame closes it at once — regardless of who owns the foreground.
    bool m_clickDown = false;
    int m_hotkeyId = 0;
    UINT m_hotkeyMods = 0;
    UINT m_hotkeyVk = 0;
    bool m_hotkeyRegistered = false;
    UINT m_dpi = 96;
    HFONT m_fontTitle = nullptr;  // input box: kTitleSize/kTitleWeight
    HFONT m_fontName = nullptr;   // result file names: kNameSize/kNameWeight
    HFONT m_fontSub = nullptr;    // path/snippet/hint: kPathSize/kSnippetSize
    HFONT m_fontStatus = nullptr; // status strip + badge: kStatusSize
    HBRUSH m_brushBg = nullptr;
    HBRUSH m_brushSel = nullptr;
    HBRUSH m_brushHover = nullptr;

    void createTrayIcon();
    void destroyTrayIcon();
    void showTrayMenu();

    HWND m_frame = nullptr;
    // The material: an off-screen bitmap holding the veiled, blurred backdrop.
    // Empty means "no backdrop available" and paintBackground falls back to the
    // flat #F5F5F7 — the box must look intentional either way.
    HDC m_glassDc = nullptr;
    HBITMAP m_glassBmp = nullptr;
    HGDIOBJ m_glassOld = nullptr;
    int m_glassW = 0, m_glassH = 0;
    LiteInlineEdit m_input; // the query card, drawn by us (no child control)
    // The results list and the status strip are painted by the frame: one
    // window, one surface, so the whole box can carry a single material and
    // the input card is not a child window floating on top of it.
    RECT m_resultsRect {}; // client coords of the scrollable result area
    RECT m_typeStripRect {}; // client coords of the type strip above it
    RECT m_inputRect {};   // client coords of the query card
    HWND m_shadow = nullptr; // layered window that paints the soft drop shadow
    NOTIFYICONDATAW m_tray {}; // resident tray icon: alive indicator + quit path
    int m_shadowX = 0, m_shadowY = 0, m_shadowW = 0, m_shadowH = 0; // last ULW geometry
    HHOOK m_kbHook = nullptr;
    bool m_doubleTap = false;
    bool m_everActive = false; // had real focus; only then does focus-loss hide us
    int m_fgRetries = 0;
    bool m_regexMode = false; // Ctrl+R: every word of the query is a regex
    int m_typeChip = -1; // the type strip's choice: -1 none, -2 folders, else a kind
    DWORD m_shownTick = 0; // GetTickCount at show(); focus bounces right after are forgiven

    // Material state. m_materialTier is the tier actually applied to the
    // frame (Tier::None = the baked/solid path owns the background).
    int m_backdropMode = 0; // 0 auto / 1 frosted / 2 off (see setBackdropMode)
    litebackdrop::Tier m_materialTier = litebackdrop::Tier::None;
    litebackdrop::Tier m_probeTier = litebackdrop::Tier::None;
    bool m_probeValid = false;
    bool m_materialBanned = false; // two consecutive self-check fails: give up for good
    int m_materialFails = 0;
    QuarterBackdrop m_checkBackdrop; // pre-show capture for the self-check + bake
    HBRUSH m_brushVeil = nullptr;     // 8x8 pattern brush, premultiplied veil pixels
    static constexpr UINT_PTR kMaterialCheckTimer = 5;
};
