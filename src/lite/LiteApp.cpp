#include "LiteApp.h"

#include "IndexFolder.h"
#include "Ntfs.h"
#include "ServiceVolumeAccess.h"
#include "Win32Util.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>

#include <knownfolders.h>
#include <shlobj.h>
#include <shellapi.h>

using namespace ws;

namespace {

// The default crawl rules, as WinShun's Settings builds them (its own data
// folders excluded too: the index must not index itself).
CrawlRules liteRules(const QString& dataDir, const QString& indexDir)
{
    CrawlRules rules;
    const QStringList excludedPaths {
        QStringLiteral("%WINDIR%/WinSxS"),
        QStringLiteral("%WINDIR%/Installer"),
        QStringLiteral("%WINDIR%/servicing"),
        QStringLiteral("%WINDIR%/SoftwareDistribution"),
        QStringLiteral("%WINDIR%/assembly"),
        QStringLiteral("%WINDIR%/System32/DriverStore"),
        QStringLiteral("%WINDIR%/Prefetch"),
        QStringLiteral("%SystemDrive%/$WinREAgent"),
        QStringLiteral("%TEMP%"),
    };
    for (const QString& p : excludedPaths)
        rules.excludedPaths.push_back(win32::expandEnvironment(p.toStdWString()));
    const QStringList excludedNames {
        QStringLiteral("$Recycle.Bin"), QStringLiteral("System Volume Information"),
        QStringLiteral("$SysReset"), QStringLiteral("Config.Msi"), QStringLiteral(".git/objects"),
        QStringLiteral(".svn/pristine"), QStringLiteral("Code Cache"), QStringLiteral("GPUCache"),
        QStringLiteral("CacheStorage"), QStringLiteral("ScriptCache"), QStringLiteral("DawnCache"),
        QStringLiteral("DawnGraphiteCache"), QStringLiteral("DawnWebGPUCache"), QStringLiteral("GrShaderCache"),
        QStringLiteral("ShaderCache"), QStringLiteral("Crashpad"), QStringLiteral("blob_storage"),
    };
    for (const QString& n : excludedNames)
        rules.excludedNames.push_back(n.toStdWString());
    const QStringList lowPaths {
        QStringLiteral("%WINDIR%"), QStringLiteral("%ProgramFiles%"),
        QStringLiteral("%ProgramFiles(x86)%"), QStringLiteral("%ProgramData%"),
        QStringLiteral("%SystemDrive%/Recovery"), QStringLiteral("%SystemDrive%/PerfLogs"),
    };
    for (const QString& p : lowPaths) {
        std::wstring path = win32::expandEnvironment(p.toStdWString());
        if (path.find(L'%') == std::wstring::npos)
            rules.lowPriorityPaths.push_back(std::move(path));
    }
    const QStringList lowNames {
        QStringLiteral("AppData"), QStringLiteral("node_modules"), QStringLiteral("__pycache__"),
        QStringLiteral("site-packages"), QStringLiteral("Cache"), QStringLiteral("Caches"),
        QStringLiteral("Temp"), QStringLiteral("Logs"), QStringLiteral("vendor"),
        QStringLiteral("bower_components"),
    };
    for (const QString& n : lowNames)
        rules.lowPriorityNames.push_back(n.toStdWString());
    // Our own folders churn; keep them out of the index (as WinShun does).
    for (const QString& own : {dataDir, indexDir}) {
        std::wstring path = own.toStdWString();
        if (path.size() > 2)
            rules.excludedPaths.push_back(std::move(path));
    }
    return rules;
}

// TokenElevation, the same question Integrity::processElevated asks.
bool processElevated()
{
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    const win32::UniqueHandle owned(token);
    TOKEN_ELEVATION elevation {};
    DWORD size = 0;
    if (!::GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size))
        return false;
    return elevation.TokenIsElevated != 0;
}

// The MFT/journal path when it is there (service, or an elevated process),
// else directory walks and ReadDirectoryChangesW, as WinShun falls back.
std::shared_ptr<ntfs::VolumeAccess> pickVolumeAccess()
{
    if (processElevated())
        return std::make_shared<ntfs::DirectVolumeAccess>();
    const ntfs::ServiceState state = ntfs::ServiceVolumeAccess::state();
    if (state != ntfs::ServiceState::NotInstalled && state != ntfs::ServiceState::Disabled) {
        auto service = std::make_shared<ntfs::ServiceVolumeAccess>();
        if (service->probe())
            return service;
    }
    return std::make_shared<ntfs::NoVolumeAccess>();
}

QString parentPathOf(const QString& path)
{
    const int cut = path.lastIndexOf(u'\\');
    return cut > 0 ? path.left(cut) : QString();
}

// Temporary diagnostics; remove before release.
void logLine(const QString& text)
{
    wchar_t path[MAX_PATH] {};
    ::GetTempPathW(MAX_PATH, path);
    ::lstrcatW(path, L"winshunlite_app.log");
    const std::wstring w = text.toStdWString();
    HANDLE f = ::CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    ::WriteFile(f, w.c_str(), static_cast<DWORD>(w.size() * sizeof(wchar_t)), &written, nullptr);
    ::WriteFile(f, L"\r\n", 4, &written, nullptr);
    ::CloseHandle(f);
}

void debugLog(const QString& text)
{
    logLine(text);
}

void installLogHandler()
{
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext&, const QString& msg) {
        logLine(QStringLiteral("qt[%1] %2").arg(int(type)).arg(msg));
    });
}

const QStringList kContentExtensions {
    QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("log"), QStringLiteral("csv"),
    QStringLiteral("tsv"), QStringLiteral("ini"), QStringLiteral("cfg"), QStringLiteral("conf"),
    QStringLiteral("c"), QStringLiteral("cpp"), QStringLiteral("h"), QStringLiteral("hpp"),
    QStringLiteral("py"), QStringLiteral("js"), QStringLiteral("ts"), QStringLiteral("java"),
    QStringLiteral("cs"), QStringLiteral("go"), QStringLiteral("rs"), QStringLiteral("qml"),
    QStringLiteral("cmake"), QStringLiteral("bat"), QStringLiteral("cmd"), QStringLiteral("ps1"),
    QStringLiteral("sh"), QStringLiteral("sql"), QStringLiteral("json"), QStringLiteral("xml"),
    QStringLiteral("yaml"), QStringLiteral("yml"), QStringLiteral("toml"), QStringLiteral("html"),
    QStringLiteral("htm"), QStringLiteral("css"), QStringLiteral("svg"), QStringLiteral("srt"),
};

const QStringList kPreferredTypes {QStringLiteral("exe"), QStringLiteral("bat"), QStringLiteral("cmd"),
    QStringLiteral("ps1"), QStringLiteral("msi")};

// The sort orders Ctrl+Tab cycles through. SortKey::Rank defers to rankBy;
// the rest are the panel's column sorts (SearchTypes.h SortOrder).
struct SortMode {
    const wchar_t* label;
    ws::SortOrder order;
    ws::RankBy rankBy;
};
const SortMode kSortModes[] = {
    {L"最匹配",  {ws::SortKey::Rank,     false}, ws::RankBy::Match},
    {L"最新",    {ws::SortKey::Rank,     false}, ws::RankBy::Newest},
    {L"最早",    {ws::SortKey::Rank,     false}, ws::RankBy::Oldest},
    {L"名称",    {ws::SortKey::Name,     false}, ws::RankBy::Match},
    {L"大小",    {ws::SortKey::Size,     true},  ws::RankBy::Match},
    {L"修改时间",{ws::SortKey::Modified, true},  ws::RankBy::Match},
};
constexpr int kSortModeCount = sizeof(kSortModes) / sizeof(kSortModes[0]);

// WinShun's own index folder, to seed ours on the first run:
// %LOCALAPPDATA%\WinShun holds index.bin and scope.json for the installed
// and portable copies alike when no custom index folder was chosen.
QString winshunIndexDir()
{
    PWSTR local = nullptr;
    if (FAILED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) || !local)
        return {};
    const QString dir = QDir::fromNativeSeparators(QString::fromWCharArray(local))
        + QStringLiteral("/WinShun");
    ::CoTaskMemFree(local);
    return dir;
}

} // namespace

LiteApp::LiteApp(LiteSettings& settings, QObject* parent)
    : QObject(parent)
    , m_settings(settings)
{
}

LiteApp::~LiteApp()
{
    if (m_index)
        m_index->shutdown();
}

bool LiteApp::start()
{
    m_window = std::make_unique<LiteWindow>();
    if (!m_window->create())
        return false;

    // First run: borrow WinShun's snapshot so the box is searchable at once;
    // the startup pass brings it up to date either way.
    installLogHandler();
    const QString indexDir = m_settings.indexDir();
    QDir().mkpath(indexDir);
    if (!indexfolder::hasIndex(indexDir)) {
        const QString seed = winshunIndexDir();
        if (QFileInfo::exists(indexfolder::snapshotPath(seed)))
            indexfolder::copy(seed, indexDir);
    }

    IndexService::Options options;
    options.rules = liteRules(m_settings.dataDir(), indexDir);
    options.includeRemovable = false;
    options.rescanOnStartup = true;
    options.indexPrivateBudget = m_settings.indexPrivateBudget();
    options.volumeAccess = pickVolumeAccess();
    // The content index reads the listed types once, in the background, and
    // keeps its segments on disk: a 内容 search then asks it first instead of
    // opening every candidate file each time (which takes minutes).
    options.content.enabled = true;
    options.content.extensions = kContentExtensions;
    options.content.documents = true;
    options.content.local = true;

    m_index = std::make_unique<IndexService>(indexDir, std::move(options));
    // Apps and Windows settings pages join the name search; both catalogs
    // read the shell in the background and cost a few MB, nothing like the
    // QML UI they replace.
    m_apps = std::make_unique<ws::AppCatalog>(this);
    m_places = std::make_unique<ws::SystemCatalog>(this);
    m_apps->refresh();
    m_places->refresh();
    m_engine = std::make_unique<SearchEngine>(m_index.get(), m_apps.get(), m_places.get(), this);

    connect(m_engine.get(), &SearchEngine::resultsReady, this, &LiteApp::onResultsReady);
    connect(m_engine.get(), &SearchEngine::contentResults, this, &LiteApp::onContentResults);
    connect(m_engine.get(), &SearchEngine::contentProgress, this, &LiteApp::onContentProgress);
    connect(m_index.get(), &IndexService::stateChanged, this, &LiteApp::onIndexStateChanged);
    m_contentDebounce.setSingleShot(true);
    m_contentDebounce.setInterval(400);
    connect(&m_contentDebounce, &QTimer::timeout, this,
        [this] { doSubmitSearch(m_window ? m_window->query() : QString()); });

    m_window->onQuery = [this](const QString& text) { submitSearch(text); };
    m_window->onActivate = [this](const ws::SearchResult& r) { activateResult(r); };
    m_window->onToggleContent = [this] { setContentMode(!m_contentMode); };
    m_window->onCycleSort = [this] { cycleSort(); };
    m_window->onReveal = [this] { revealSelected(); };
    m_window->onTerminal = [this] { openTerminal(); };
    m_window->onDelete = [this] { deleteSelected(); };
    // No cancel on hide: a content scan takes minutes, and hiding the box must
    // not kill it — the rows are there when the box comes back.
    m_window->setHotkey(m_settings.hotkey());
    m_window->setModeBadge({});
    applySort();
    updateStatus();

    m_index->start();
    return true;
}

void LiteApp::openQuery(const QString& text)
{
    if (m_window)
        m_window->show(text);
}

void LiteApp::setContentMode(bool on)
{
    m_contentMode = on;
    if (m_window)
        m_window->setModeBadge(on ? QStringLiteral("内容") : QString());
    resubmit();
}

void LiteApp::cycleSort()
{
    m_sortMode = (m_sortMode + 1) % kSortModeCount;
    applySort();
    resubmit();
}

void LiteApp::applySort()
{
    if (!m_window)
        return;
    const SortMode& mode = kSortModes[m_sortMode];
    m_window->setSortLabel(QString::fromWCharArray(mode.label));
}

void LiteApp::resubmit()
{
    submitSearch(m_window ? m_window->query() : QString());
}

void LiteApp::submitSearch(const QString& text)
{
    if (!m_engine || !m_window)
        return;
    if (m_contentMode) {
        // A content scan reads hundreds of thousands of files: restarting it
        // per keystroke means it never finishes. Wait for a pause in typing.
        m_contentDebounce.start();
        return;
    }
    doSubmitSearch(text);
}

void LiteApp::doSubmitSearch(const QString& text)
{
    SearchEngine::Request request;
    request.text = text;
    request.scope = m_contentMode ? Scope::Content : Scope::Files;
    request.limit = 300;
    const SortMode& sort = kSortModes[m_sortMode];
    request.order = sort.order;
    request.rankBy = sort.rankBy;
    request.fuzzyMode = fuzzyModeFromName(m_settings.fuzzyMode());
    request.preferredTypes = kPreferredTypes;
    if (text.isEmpty()) {
        request.startList = StartList::Modified; // with nothing typed: what was written last
        request.limit = 100;
    }
    if (m_contentMode) {
        request.contentExtensions = kContentExtensions;
        request.contentDocuments = true;
        request.contentThreads = 4;
        request.maxContentResults = 300;
    }
    m_requestId = m_engine->submit(std::move(request));
    debugLog(QStringLiteral("submit id=%1 text='%2' content=%3").arg(m_requestId).arg(text).arg(m_contentMode));
    m_contentBatches = false;
    if (m_contentMode)
        m_window->clearResults();
    else
        m_window->setNameResults({});
    updateStatus();
}

void LiteApp::onResultsReady(quint64 id, const ws::SearchResults& results, qint64 total, qint64 elapsedUs)
{
    Q_UNUSED(total);
    debugLog(QStringLiteral("resultsReady id=%1 n=%2 contentMode=%3").arg(id).arg(results.size()).arg(m_contentMode));
    if (id != m_requestId || m_contentMode)
        return;
    m_window->setNameResults(results);
    m_window->setStatus(QStringLiteral("%1 个结果 · %2 ms")
        .arg(results.size()).arg(elapsedUs / 1000));
}

void LiteApp::onContentResults(quint64 id, const ws::SearchResults& results)
{
    debugLog(QStringLiteral("contentResults id=%1 n=%2").arg(id).arg(results.size()));
    if (id != m_requestId || !m_contentMode)
        return;
    if (!m_contentBatches) {
        m_contentBatches = true;
        m_window->clearResults();
    }
    m_window->addContentResults(results);
}

void LiteApp::onContentProgress(quint64 id, int scanned, int total, bool finished)
{
    debugLog(QStringLiteral("contentProgress id=%1 %2/%3 fin=%4").arg(id).arg(scanned).arg(total).arg(finished));
    if (id != m_requestId || !m_contentMode)
        return;
    m_window->setStatus(finished ? QStringLiteral("内容搜索完成 · 已检查 %1 个文件").arg(scanned)
                                 : QStringLiteral("正在搜索文件内容 %1/%2").arg(scanned).arg(total));
}

void LiteApp::onIndexStateChanged()
{
    updateStatus();
}

void LiteApp::updateStatus()
{
    if (!m_window || !m_index)
        return;
    QString text;
    switch (m_index->state()) {
    case IndexService::State::Idle:
    case IndexService::State::Loading:
        text = QStringLiteral("正在读取索引…");
        break;
    case IndexService::State::Building:
        text = QStringLiteral("正在建立索引 · %1 项").arg(m_index->itemCount());
        break;
    case IndexService::State::Ready:
        text = QStringLiteral("索引就绪 · %1 项").arg(m_index->itemCount());
        break;
    }
    if (const auto reading = m_index->readingVolumes(); !reading.empty() && !reading.front().root.empty()) {
        const auto& r = reading.front();
        if (r.percent >= 0)
            text += QStringLiteral(" · 正在读取 %1 %2%").arg(QString::fromStdWString(r.root)).arg(r.percent);
        else
            text += QStringLiteral(" · 正在读取 %1").arg(QString::fromStdWString(r.root));
    }
    m_window->setStatus(text);
}

void LiteApp::activateResult(const ws::SearchResult& result)
{
    if (result.path.isEmpty())
        return;
    // "open" on a folder opens Explorer; on a file its default program.
    const std::wstring path = result.path.toStdWString();
    SHELLEXECUTEINFOW info {};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_ASYNCOK | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.lpFile = path.c_str();
    info.nShow = SW_SHOWNORMAL;
    ::ShellExecuteExW(&info);
    m_window->hide();
}

void LiteApp::revealSelected()
{
    const ws::SearchResult r = m_window ? m_window->selectedResult() : ws::SearchResult {};
    if (r.path.isEmpty())
        return;
    const std::wstring path = r.path.toStdWString();
    // Select the item inside its parent folder (works for files and folders).
    LPITEMIDLIST pidl = nullptr;
    if (SUCCEEDED(::SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr))) {
        ::SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ::CoTaskMemFree(pidl);
    }
    m_window->hide();
}

void LiteApp::openTerminal()
{
    const ws::SearchResult r = m_window ? m_window->selectedResult() : ws::SearchResult {};
    if (r.path.isEmpty())
        return;
    QString dir = r.isDir ? r.path : parentPathOf(r.path);
    if (dir.isEmpty())
        return;
    // cmd /k leaves a usable prompt in the folder; works with or without
    // Windows Terminal installed.
    const std::wstring cmd = (QStringLiteral("/k cd /d \"") + dir + QStringLiteral("\"")).toStdWString();
    SHELLEXECUTEINFOW info {};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_ASYNCOK | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.lpFile = L"cmd.exe";
    info.lpParameters = cmd.c_str();
    info.nShow = SW_SHOWNORMAL;
    ::ShellExecuteExW(&info);
    m_window->hide();
}

void LiteApp::deleteSelected()
{
    const ws::SearchResult r = m_window ? m_window->selectedResult() : ws::SearchResult {};
    if (r.path.isEmpty())
        return;
    // Recycle Bin, not a hard delete: FOF_ALLOWUNDO keeps it recoverable and
    // FOF_NOCONFIRMATION|FOF_SILENT skip the dialogs (the bin is the safety).
    std::wstring from = r.path.toStdWString();
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op {};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    ::SHFileOperationW(&op);
    // The index watcher will drop the row; re-running the query refreshes now.
    resubmit();
}
