#pragma once

#include "AppCatalog.h"
#include "IndexService.h"
#include "LiteSettings.h"
#include "LiteWindow.h"
#include "SearchEngine.h"
#include "SystemCatalog.h"

#include <QObject>
#include <QString>
#include <QTimer>

#include <memory>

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
    void cycleSort();
    void applySort(); // write the current mode into the window and the next request
    void updateStatus();

    // IndexService / SearchEngine signals (queued to this thread).
    void onResultsReady(quint64 id, const ws::SearchResults& results, qint64 total, qint64 elapsedUs);
    void onContentResults(quint64 id, const ws::SearchResults& results);
    void onContentProgress(quint64 id, int scanned, int total, bool finished);
    void onIndexStateChanged();

    void activateResult(const ws::SearchResult& result);
    void revealSelected();   // Explorer, item selected
    void openTerminal();     // cmd in the result's folder
    void deleteSelected();   // to the Recycle Bin, then re-run the query

    LiteSettings& m_settings;
    std::unique_ptr<LiteWindow> m_window;
    std::unique_ptr<ws::IndexService> m_index;
    std::unique_ptr<ws::AppCatalog> m_apps;
    std::unique_ptr<ws::SystemCatalog> m_places;
    std::unique_ptr<ws::SearchEngine> m_engine;
    bool m_contentMode = false;
    int m_sortMode = 0;
    quint64 m_requestId = 0;
    bool m_contentBatches = false; // content rows of the current request arrived
    QTimer m_contentDebounce; // a content scan costs minutes: one per pause in typing, not per key
};
