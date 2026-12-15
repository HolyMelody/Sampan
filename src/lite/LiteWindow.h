#pragma once

#include "SearchTypes.h"
#include "LiteTheme.h"
#include "LiteInlineEdit.h"
#include "LiteBackdrop.h"
#include "LitePreview.h"

#include <QList>
#include <QString>
#include <QStringList>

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
    void noteLauncherSummon(); // a second launch summoned us: forgive the click that started it
    void hide() noexcept;
    bool isVisible() const noexcept;
    void setQuery(const QString& text); // into the box, caret at the end
    void showHelp(bool atEnd = false);  // the ⓘ button: the "?" page, no keystroke
    QString query() const;

    // Results. Name rows and content rows are kept apart so the view knows a
    // content row has a snippet line.
    void setNameResults(const QList<ws::SearchResult>& results);
    void clearResults(); // a new search of the other mode starts: drop every row
    void addContentResults(const QList<ws::SearchResult>& results);
    void setStatus(const QString& text);
    // What the empty list says while the content scan is still running ("正在
    // 搜索文件内容… 12 340 个文件"), instead of the key hints. Empty clears it.
    void setHintOverride(const QString& text);
    // The mode badge by the status ("内容" while content search is on).
    void setModeBadge(const QString& text);
    // The footer's choices, bottom left: 最匹配 / 最新 / 最早 / 更多 while words
    // are typed, 最近修改 / 最近打开 while the box is empty (WinShun's two start
    // lists). `menu` is what 更多 opens; `current` / `menuCurrent` say which one
    // is on (-1: none, and the 更多 chip keeps its own word).
    void setFooterChoices(const QStringList& labels, int current, const QStringList& menu,
        int menuCurrent);
    // The scope tabs at the right of the query row: 0 全部 / 1 文件 / 2 内容. With
    // 文件夹 chosen on the type strip, 文件 carries it as a smaller label.
    void setScopeTab(int tab, bool folders);
    // The empty page's honesty line: how many excluded folders this search
    // skipped, so "没有找到" is not read as "the file is gone". 0 hides it.
    void setLeftOutFolders(int count);
    // What the excluded rules actually are, for the help page's 排除规则 card
    // (the empty page's "排除规则…" link lands there).
    void setExcludeRules(const QStringList& paths, const QStringList& names);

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
    // How many rows each kind would bring, as the engine counted them
    // (Request::countTypes): drawn after the chip's name, nothing when 0.
    // Cleared when a new search starts, so the strip never shows a number of
    // the query before.
    void setTypeCounts(qint64 all, qint64 folders, const QList<qint64>& types);
    // Whether those numbers are exact or only close (a scan stopped early).
    // Not set: exact, drawn as they are counted.
    void setCountsApproximate(bool approximate);
    void clearTypeCounts();
    // 窗口材质总闸: 0 自动 / 1 磨砂(抓屏材质) / 2 关闭(纯色 #F5F5F7).
    // The app owns persistence; the window only applies it.
    void setBackdropMode(int mode);
    int backdropMode() const { return m_backdropMode; }
    // Alt+P 的开关 (the settings page's second switch). Off: the key does
    // nothing and an open card closes. The app owns persistence.
    void setPreviewEnabled(bool on);
    bool previewEnabled() const noexcept { return m_previewEnabled; }
    void setAiEnabled(bool on);
    // Where the index and the data live, for the settings page's 存放位置 card.
    // Read-only: the page shows them and opens the folder, nothing else.
    void setSettingsInfo(const QString& dataDir, const QString& indexDir);
    // Ctrl+, (and the tray menu's 设置…): the settings page replaces the list,
    // the rows stay behind it, Esc comes back to them.
    void showSettings();
    // The highlighted row's result (empty path when nothing is selected).
    ws::SearchResult selectedResult() const;

    std::function<void(const QString&)> onQuery; // the box's text, ~80 ms after it changed
    std::function<void(const ws::SearchResult&)> onActivate; // Enter / double click
    std::function<void()> onReveal;   // Ctrl+Enter: show in Explorer
    std::function<void()> onTerminal; // Ctrl+T: open containing folder in a terminal
    std::function<void()> onDelete;   // Ctrl+D: delete to the Recycle Bin
    std::function<void()> onRunAsAdmin; // Ctrl+Shift+Enter / context menu
    std::function<void()> onToggleContent; // F2, Ctrl+E or Tab: content mode
    std::function<void()> onCycleSort; // Ctrl+Tab / Ctrl+S: next sort order
    std::function<void()> onToggleRegex; // Ctrl+R: regex mode on or off
    std::function<void(int)> onTypeChip; // a chip of the type strip was clicked
    std::function<void(int)> onFooterChoice; // a footer chip: 0..2 a sort, 3 the 更多 chip
    std::function<void(int)> onMenuChoice;   // an item of the 更多 menu
    std::function<void(int)> onScopeTab;     // 0 全部 / 1 文件 / 2 内容
    // The status strip's two icons, right: ⓘ opens this help page, the broom
    // clears the query history the start list counts.
    std::function<void()> onHelp;
    std::function<void()> onClearHistory;
    // The empty page's two links: search the excluded folders after all, and
    // look at the rules that kept them out.
    std::function<void()> onSearchExcluded;
    std::function<void()> onShowExcludes;
    std::function<void()> onHidden;
    std::function<void()> onShown; // the box just came up: the start list is due
    std::function<void()> onQuit; // tray menu "退出"
    std::function<void(int)> onBackdropMode; // tray menu picked a material mode
    std::function<bool(bool)> onAiEnabled;
    std::function<void(bool)> onPreviewEnabled; // the settings page's 预览 switch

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
    // The bottom-left choices and the menu 更多 opens.
    void layoutFooterChips();
    void layoutScopeTabs();
    void paintFooterChips(HDC dc, int& x);
    void paintScopeTabs(HDC dc);
    void paintSortMenu(HDC dc);
    int footerChoiceAt(int x, int y) const;
    int footerIconAt(int x, int y) const; // 0 ⓘ, 1 清历史 broom; -1 neither
    void layoutFooterIcons();
    int scopeTabAt(int x, int y) const;
    int menuItemAt(int x, int y) const;
    void openSortMenu();
    void closeSortMenu();
    void chooseMenuRow(int index); // keyboard: the arrow keys then Enter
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
        QString count; // "12": how many rows this kind has, empty when unknown
        int countW = 0;
        // Its icon: a glyph of the icon face, or (不限) a solid block. The box
        // is an even square the ink never fills, and the name is laid out after
        // it — the same rule the upstream strip uses, so the names line up.
        wchar_t glyph = 0;
        bool square = false;
        int iconX = 0;    // the icon's box, from rc.left
        int iconSide = 0;
        int nameX = 0; // from rc.left
        int nameW = 0;
        int pillX = 0; // the wash behind the count, from rc.left
        int pillW = 0;
    };
    std::vector<Chip> m_chips;
    // The strip scrolls sideways when the chips do not fit (a narrow window,
    // a query whose numbers run to five digits): a wheel over it moves the
    // row instead of the list, as the upstream strip does.
    int m_stripShift = 0;
    int m_stripContentW = 0;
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
    // Ctrl+,: the settings page, drawn in the list's rect like the help page
    // and baked for the same reason (it is a page, not a list).
    void closeSettings();
    void paintSettings(HDC dc);
    void drawSettingsCards(HDC dc, int originX, int originY);
    void buildSettingsPage();
    void releaseSettingsPage();
    int settingsContentHeight() const;
    // A click on the page: 0..2 a material, 3 the preview switch, 4/5 open
    // index / data folder. -1 nothing.
    int settingsHitAt(int x, int y) const;
    void settingsClickAt(int x, int y);
    void applyBackdropModeLive(int mode); // switch material without a capture
    QString materialEffectText() const;   // the line under the chips
    // Alt+P: the preview card over the right of the list. It follows the
    // selection, so the arrow keys walk files with the card open.
    void togglePreview();
    void closePreview();
    void layoutPreview();     // its rect, from the list's
    void requestPreview();    // the selected row, off-thread
    void applyPreviewResult(int generation);
    void paintPreview(HDC dc);
    void invalidatePreview();
    void scrollPreview(int dy);
    void buildPreviewLines(int textW);
    void releasePreviewBitmap();
    // True while a card covers that point: the list under it must not take
    // the click, the wheel goes to the preview.
    bool previewHolds(int x, int y) const;
    void armQueryDebounce();
    void invalidateInputRegion(); // the query card: focus ring, caret, text
    void imeMessage(UINT msg, WPARAM wp, LPARAM lp, LRESULT& result);
    void submitQuery();
    void activateSelected();
    void toggleMode();
    void copySelectedPath();
    // Ctrl+Shift+C: the file itself on the clipboard (CF_HDROP), so a paste in
    // Explorer, a mail client or a chat window lands a real attachment.
    void copySelectedFile();
    // The row's context menu: 打开 / 所在文件夹 / 管理员 / 复制路径 / 复制文件 /
    // 删除, the same actions the keys reach.
    void showRowMenu(int row);
    void moveSelection(int delta);
    void selectEdge(bool last);
    void pageSelection(int direction);
    void ensureVisible(int index); // returns via m_scrollChanged
    bool m_scrollChanged = false;
    void invalidateRowRange(int first, int last); // dirty-rect: only these rows
    void invalidateResultsRegion(); // whole list area, still not the whole window
    // A pure scroll: the buffer already holds the rows, so the paint shifts it
    // with ScrollDC and draws only the strip that came into view instead of
    // laying out every visible row's text again (~1 ms a row).
    void invalidateListScroll();
    int m_surfScroll = -1;      // scroll offset the buffer currently shows (-1: unknown)
    bool m_scrollShift = false; // the pending damage is a scroll, not a content change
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
    // A press on a row may still become a drag: the row only leaves the box
    // once the pointer passes the system drag threshold, not on a click.
    int m_dragCandidate = -1;
    POINT m_dragStart {0, 0};
    void dragSelected();
    int m_scroll = 0; // pixels from the top
    // A wheel notch sets the target and the timer glides m_scroll toward it, the
    // way the help page already scrolls. Jumping a whole notch per message is
    // what read as "卡": the list moved 72 px in one frame with no in-between.
    int m_scrollTarget = 0;
    int maxResultScroll() const;
    void startListScroll();
    QString m_status;
    QString m_hintOverride;
    bool m_deleteArmed = false; // the status strip is asking "delete X?"
    QString m_deleteName;
    QString m_badge;
    // Footer: the choices drawn bottom left, and the 更多 menu's rows. Both are
    // measured in layout (one DrawText each per change), never per frame.
    QStringList m_footerLabels;
    QStringList m_menuItems;
    int m_footerCurrent = -1;
    int m_menuCurrent = -1;
    int m_footerHover = -1;
    bool m_menuOpen = false;
    int m_menuHover = -1;
    RECT m_menuRect {};
    std::vector<Chip> m_footerChips; // ids: index in m_footerLabels
    // Scope tabs: 0 全部 / 1 文件 / 2 内容, ids match their indices.
    std::vector<Chip> m_scopeChips;
    int m_scopeTab = 0;
    bool m_scopeFolders = false;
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
    // Preview card: one loader thread (newest wins), one decoded picture at a
    // time, and the wrapped text lines of whatever is showing. All freed when
    // the box hides, so the resident cost stays where it was.
    bool m_previewOpen = false;
    RECT m_previewRect {};
    lpreview::Loader m_previewLoader;
    lpreview::Content m_previewData;
    int m_previewGen = 0;
    int m_previewScroll = 0;
    std::vector<std::wstring> m_previewLines;
    int m_previewLinesW = 0;   // the width they were wrapped at
    int m_previewLineH = 0;    // one line's advance, from the body font
    std::wstring m_previewName;   // header, known before the content lands
    std::wstring m_previewSub;    // "12.3 KB · 2026-12-10 14:22 · PDF 文档"
    std::wstring m_previewNote;   // what the loader had to say ("只显示前 192 KB")
    QString m_previewHitSnippet;
    QList<std::pair<qsizetype, qsizetype>> m_previewHitMatches;
    // Click-away: the mouse button is sampled every frame, so a press that lands
    // outside the frame closes it at once — regardless of who owns the foreground.
    bool m_clickDown = false;
    // Settings page (Ctrl+,). The rows stay behind it: closing the page is a
    // repaint, not a new search.
    bool m_settingsMode = false;
    bool m_previewEnabled = true;
    bool m_aiEnabled = false;
    QString m_settingsDataDir;
    QString m_settingsIndexDir;
    QString m_statusBeforeSettings;
    RECT m_setChips[3] {};   // 自动 / 磨砂 / 关闭
    RECT m_setAiSwitch {};
    RECT m_setSwitch {};     // the 预览 switch
    RECT m_setOpenIndex {};  // 打开 the index folder
    RECT m_setOpenData {};
    HDC m_settingsPageDc = nullptr; // the baked page, keyed like the help one
    HBITMAP m_settingsPageBmp = nullptr;
    HGDIOBJ m_settingsPageOld = nullptr;
    int m_settingsPageW = 0, m_settingsPageH = 0;
    UINT m_settingsPageDpi = 0;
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
    HBRUSH m_brushCard = nullptr; // the preview card's fill: one white panel

    void createTrayIcon();
    void destroyTrayIcon();
    HICON appIcon(bool compact) const; // compact: the 16 px tray/title size (rpcndr.h owns "small")
    void showTrayMenu();
    // The tray menu's own window procedure, on the thread that shows the menu
    // (TrackPopupMenu blocks until a choice; never the frame's loop).
    static LRESULT CALLBACK menuProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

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
    // The per-kind numbers behind the chips (setTypeCounts); empty when none.
    QList<qint64> m_typeCounts;
    qint64 m_countAll = -1;
    qint64 m_countFolders = -1;
    // Counts that a stopped-early scan only estimated: drawn as "约 1,500,000".
    bool m_countsApproximate = false;
    DWORD m_shownTick = 0; // GetTickCount at show(); focus bounces right after are forgiven
    DWORD m_launcherGrace = 0; // a summon from a second launch: forgive the click that started it
    // Status strip, right end: ⓘ and the clear-history broom, drawn as glyphs
    // from Segoe MDL2 Assets (present on every Windows 10), hit-tested on the
    // same rects they are painted into.
    RECT m_iconInfo {};
    RECT m_iconBroom {};
    HFONT m_fontGlyph = nullptr;
    // The type strip's icons: the same face, two pixels smaller than the
    // status strip's, so a 14 px box holds an even square of ink.
    HFONT m_fontChipGlyph = nullptr;
    int m_iconHover = -1; // 0 ⓘ, 1 broom, -1 none
    // Empty page: the excluded-folders line and its two links.
    int m_leftOutFolders = 0;
    RECT m_excludeBar {};
    RECT m_linkSearch {};
    RECT m_linkRules {};
    // Help page's 排除规则 card content, straight from the crawl rules.
    QStringList m_excludePaths;
    QStringList m_excludeNames;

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

