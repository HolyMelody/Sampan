#pragma once

#include "AppCatalog.h"
#include "History.h"
#include "IndexService.h"
#include "LiteSettings.h"
#include "LiteWindow.h"
#include "SearchEngine.h"
#include "SystemCatalog.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

class LiteAi;

// Wires the pieces together on the GUI thread: the index service keeps the
// FileIndex current, the search engine answers, the window shows. The only
// Qt event loop needed is QCoreApplication's (signals across threads).
class LiteApp : public QObject {
    Q_OBJECT

public:
    LiteApp(LiteSettings& settings, QObject* parent = nullptr);
    ~LiteApp() override;

    bool start(); // index + engine + window; false when the window cannot be made
    void openQuery(const QString& text); // show the box with this text

private:
    void submitSearch(const QString& text);
    void doSubmitSearch(const QString& text); // the request itself; content mode debounces into it
    void resubmit(); // same text, other mode or sort
    void setContentMode(bool on);
    // 全部 / 文件 / 内容, as the tabs at the right of the query row do it.
    void setScopeTab(int tab);
    // The footer's chips: 更多 opens the menu, released as onMenuChoice.
    void refreshFooter();
    void updateBadge(); // the mode badge: 内容, the type a word named, and 正则
    void cycleSort();
    void toggleRegex(); // Ctrl+R: every word of the query is a regex
    void setTypeChip(int chip); // a chip of the type strip
    void applySort(); // write the current mode into the window and the next request
    void updateStatus();
    bool setAiEnabled(bool enabled);

    // IndexService / SearchEngine signals (queued to this thread).
    void onResultsReady(quint64 id, const ws::SearchResults& results, qint64 total, qint64 elapsedUs);
    void onNameLeftOut(quint64 id, const ws::NameLeftOut& leftOut);
    void onTypeCounts(quint64 id, const ws::NameTypeCounts& counts);
    void refreshNameStatus();
    qsizetype m_statusCount = 0;
    qint64 m_statusElapsedUs = 0;
    int m_leftOutFolders = 0;
    int m_leftOutFiles = 0;
    void onContentResults(quint64 id, const ws::SearchResults& results);
    void onContentProgress(quint64 id, int scanned, int total, bool finished);
    void onIndexStateChanged();
    // 也搜这些: the same query, run over the folders the index leaves out.
    // The rows come through driveResults; nothing is shown until the walk is
    // done (batching them in would make the list jump once per second).
    void searchExcluded();
    void onRevealResults(quint64 id, const ws::SearchResults& results);
    void onRevealProgress(quint64 id, int seen, bool finished);
    ws::SearchEngine::Request m_lastRequest; // the last name search, for searchExcluded
    quint64 m_revealId = 0;
    ws::SearchResults m_revealRows;
    QStringList m_excludedDirs; // existing excluded folders, for the empty page's line

    void activateResult(const ws::SearchResult& result);
    void noteOpened(const QString& path); // feeds 最近打开 and the 打开最多 counts
    // 打开最多: the rows opened most often first, each by its own count, the
    // rest (never opened) in the order the engine ranked them. App-side, as
    // the engine has no column for it and needs none.
    void reorderByOpenCount(ws::SearchResults& rows) const;
    QStringList historyPaths() const; // 最近打开, newest first
    void revealSelected();   // Explorer, item selected
    void runAsAdminSelected(); // ShellExecute "runas": one UAC prompt
    void openTerminal();     // cmd in the result's folder
    void deleteSelected();   // to the Recycle Bin, then re-run the query
    void actionFailed(const QString& what, INT_PTR err); // status-bar reason, window stays
    // File operations (launch/reveal/terminal/delete) run on a worker thread:
    // SHFileOperation on a folder or a slow ShellExecute can block for seconds,
    // and a blocked UI thread is the "not responding" freeze users hit. The
    // completion is marshalled back here on the GUI thread.
    void runFileOp(std::function<INT_PTR()>&& work, std::function<void(INT_PTR)>&& done);

    // CLI queries (Sampan --cli): a named pipe serves them through the
    // same engine, so an AI caller pays no second index. One request at a
    // time; the rest queue. CliPipeCtx hands the answer back to the pipe
    // thread, which does the actual WriteFile.
    struct CliPipeCtx {
        void* pipe = nullptr;
        std::mutex mutex;
        std::condition_variable cv;
        QByteArray response;
        bool done = false;
    };
    struct CliRequest {
        std::shared_ptr<CliPipeCtx> ctx;
        QString text;
        bool content = false;
        bool regex = false;
        int chip = -1; // the type strip's chip: -1 不限, -2 文件夹, 0.. kinds
        bool tally = false; // count the type chips too (what typing asks for)
        ws::NameTypeCounts counts; // with tally: the numbers the chips would show
        bool countsRequested = false; // the engine was asked to count (text typed)
        bool countsPending = false; // results are in; the counting pass is not
        bool countsSeen = false; // this request's numbers already arrived (empty or not)
        // A diagnostic: ask as the box does, as a keystroke that outranks
        // whatever else is running (--fg). Default: a script's request, which
        // gives way to typing (SearchEngine::Request::background).
        bool foreground = false;
        int limit = 100;
        quint64 requestId = 0;
        QList<ws::SearchResult> rows;
        qint64 totalMatches = -1; // what the engine counted; rows may be cut by limit
        bool finished = false;
        qint64 elapsedUs = 0; // the engine's own time, echoed as "ms" so a script
                              // can time a query without the pipe and spawn noise
    };
    void startCliServer();
    void startHangWatchdog();
    void writeHangDump();
    void restartSelf(); // relaunch via a detached helper, then ExitProcess
    void cliAcceptLoop();
    void cliClient(void* pipe);
    void onCliRequest(const std::shared_ptr<CliPipeCtx>& ctx, const QString& line);
    void pumpCliRequests(); // start the next queued request once the index is Ready
    void finishCliRequest(bool completed);

    LiteSettings& m_settings;
    std::unique_ptr<LiteWindow> m_window;
    std::unique_ptr<ws::IndexService> m_index;
    std::unique_ptr<ws::AppCatalog> m_apps;
    std::unique_ptr<ws::SystemCatalog> m_places;
    std::unique_ptr<ws::SearchEngine> m_engine;
    std::unique_ptr<LiteAi> m_ai;
    bool m_contentMode = false;
    int m_sortMode = 0;       // index into kSortModes (LiteApp.cpp)
    int m_scopeTab = 0;       // 0 全部 / 1 文件 / 2 内容 (Window/Scope)
    bool m_startOpened = false; // at rest: 最近打开 (yes) or 最近修改 (no)
    // The last query that had words in it (Window/LastQuery): the box's third
    // resting chip, 最近搜索. Depends on nothing else — no rows are kept.
    QString m_lastQuery;
    quint64 m_requestId = 0;
    bool m_contentBatches = false; // content rows of the current request arrived
    bool m_indexWasReady = false; // the loading→ready edge was already answered
    bool m_loadingHint = false; // the list is showing "正在读取索引…" because we set it
    QString m_typeLabel; // the "/type" suffix of the current query, for the badge
    // Opened paths with how often and how lately, kept in <data>/history.txt:
    // 最近打开 lists items(), 打开最多 ranks by counts(). Small by design (a
    // few hundred paths), so a request copies it rather than a shared pointer.
    std::unique_ptr<ws::History> m_history;
    QTimer m_contentDebounce; // a content scan costs minutes: one per pause in typing, not per key
    std::deque<CliRequest> m_cliQueue;
    std::optional<CliRequest> m_cliActive;
    QTimer m_cliTimeout;
    std::atomic<bool> m_cliAlive {true};
    // A script's request is being served: the UI thread is busy on purpose, not
    // hung, and the hang watchdog must not restart the box under it.
    std::atomic<bool> m_cliBusy {false};
    std::thread m_watchdog;
};
