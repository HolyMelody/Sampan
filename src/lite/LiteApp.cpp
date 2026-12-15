#include "DiagnosticLog.h"
#include "LiteApp.h"
#include "LiteAi.h"
#include "LiteInstance.h"
#include "LiteProbe.h"
#include "LiteQuery.h"


#include "Ntfs.h"
#include "NameSearch.h"
#include "Win32Util.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <chrono>

#include <windows.h>
#include <aclapi.h>
#include <dbghelp.h>
#include <sddl.h>
#include <shlobj.h>
#include <shellapi.h>

#include <memory>
#include <optional>
#include <string>

using namespace ws;

namespace {

// The default crawl rules, as WinShun's Settings builds them (its own data
// folders excluded too: the index must not index itself).
// The system folders the index never looks in (the 排除目录 of WinShun's
// settings): the empty page counts them and the help page lists them, so both
// read this one list.
QStringList liteExcludedDirs()
{
    const QStringList raw {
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
    QStringList out;
    for (const QString& p : raw)
        out.append(QString::fromStdWString(win32::expandEnvironment(p.toStdWString())));
    return out;
}

CrawlRules liteRules(const QString& dataDir, const QString& indexDir)
{
    CrawlRules rules;
    for (const QString& p : liteExcludedDirs())
        rules.excludedPaths.push_back(p.toStdWString());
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

// The MFT/journal path when the process is elevated (the scheduled task
// starts us that way), else directory walks and ReadDirectoryChangesW.
std::shared_ptr<ntfs::VolumeAccess> pickVolumeAccess()
{
    if (processElevated())
        return std::make_shared<ntfs::DirectVolumeAccess>();
    return std::make_shared<ntfs::NoVolumeAccess>();
}

QString parentPathOf(const QString& path)
{
    const int cut = path.lastIndexOf(u'\\');
    return cut > 0 ? path.left(cut) : QString();
}

// Diagnostics removed for release: the log file grew unbounded and every
// Qt warning anywhere in wscore paid a synchronous file write.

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


// The orders the footer's chips and Ctrl+Tab / Ctrl+S reach. The first three are
// chips of their own, as WinShun's footer has them; the rest live in 更多.
// SortKey::Rank defers to rankBy; the others are the panel's column sorts.
struct SortMode {
    const wchar_t* label;     // the menu's words
    const wchar_t* chipLabel; // the 更多 chip's short word while this one is on
    ws::SortOrder order;
    ws::RankBy rankBy;
    // 打开最多: not a column of the index but a count kept beside it, so the
    // rows are reordered here (reorderByOpenCount) after the engine answers.
    bool byOpenCount = false;
};
const SortMode kSortModes[] = {
    {L"最匹配",     L"最匹配", {ws::SortKey::Rank,     false}, ws::RankBy::Match},
    {L"最新",       L"最新",   {ws::SortKey::Rank,     false}, ws::RankBy::Newest},
    {L"最早",       L"最早",   {ws::SortKey::Rank,     false}, ws::RankBy::Oldest},
    {L"名称",       L"名称",   {ws::SortKey::Name,     false}, ws::RankBy::Match},
    {L"所在文件夹", L"文件夹", {ws::SortKey::Folder,   false}, ws::RankBy::Match},
    {L"类型",       L"类型",   {ws::SortKey::Type,     false}, ws::RankBy::Match},
    {L"大的在前",   L"大在前", {ws::SortKey::Size,     true},  ws::RankBy::Match},
    {L"小的在前",   L"小在前", {ws::SortKey::Size,     false}, ws::RankBy::Match},
    {L"打开最多",   L"打开最多", {ws::SortKey::Rank,   false}, ws::RankBy::Match, true},
};
constexpr int kSortModeCount = sizeof(kSortModes) / sizeof(kSortModes[0]);
constexpr int kSortChips = 3; // 最匹配 / 最新 / 最早; the fourth chip is 更多
constexpr int kMoreSorts = kSortModeCount - kSortChips;
// Type strip ids that are not kinds: 不限 and 文件夹 (the kinds start at 0).
constexpr int kAllChip = -1;
constexpr int kFoldersChip = -2;

} // namespace

LiteApp::LiteApp(LiteSettings& settings, QObject* parent)
    : QObject(parent)
    , m_settings(settings)
{
}

LiteApp::~LiteApp()
{
    m_cliAlive.store(false);
    m_ai.reset(); // cancel AI sessions before the shared index shuts down
    if (m_watchdog.joinable())
        m_watchdog.join();
    if (m_index)
        m_index->shutdown();
}

bool LiteApp::start()
{
    m_window = std::make_unique<LiteWindow>();
    if (!m_window->create())
        return false;

    if (qEnvironmentVariableIsSet("SAMPAN_DIAGNOSTICS"))
        ws::diagnostics::initialize(m_settings.dataDir());
    const QString indexDir = m_settings.indexDir();
    QDir().mkpath(indexDir);
    // A save that was killed mid-write leaves index.bin.<random> behind (QSaveFile
    // writes beside the target and renames on commit). They are useless — the
    // snapshot they were replacing is still intact — but a leftover of hundreds
    // of MB confuses the "what is on disk" accounting, so clear the old ones.
    {
        const QDateTime cutoff = QDateTime::currentDateTime().addSecs(-600);
        const QFileInfoList stale = QDir(indexDir).entryInfoList(
            {QStringLiteral("index.bin.*"), QStringLiteral("scope.json.*")}, QDir::Files | QDir::Hidden);
        for (const QFileInfo& f : stale) {
            if (f.lastModified() < cutoff)
                QFile::remove(f.absoluteFilePath());
        }
    }

    IndexService::Options options;
    options.rules = liteRules(m_settings.dataDir(), indexDir);
    // The empty page says "N 个排除目录没搜" and the help page lists the rules:
    // both read the same crawl rules the index was built with, not a copy.
    {
        QStringList paths;
        QStringList names;
        // Only the system folders and names: the app's own data folders are
        // excluded for its own sake, not something a reader of the help page
        // needs to see.
        for (const QString& path : liteExcludedDirs())
            paths.append(path);
        for (const std::wstring& name : options.rules.excludedNames)
            names.append(QString::fromStdWString(name));
        m_window->setExcludeRules(paths, names);
        // The count behind "N 个排除目录没搜": the ones that exist, so a rule
        // for a folder this machine does not have is not advertised.
        for (const QString& path : liteExcludedDirs()) {
            if (QFileInfo::exists(path))
                m_excludedDirs.append(path);
        }
    }
    options.includeRemovable = false;
    options.rescanOnStartup = true;
    // A box that is typed into while it rebuilds: two folders at a time, so a
    // keystroke still finds a processor. The rebuild takes longer; nobody sees
    // it, and the machine stays usable meanwhile.
    options.walkThreads = 2;
    options.indexPrivateBudget = m_settings.indexPrivateBudget();
    options.volumeAccess = pickVolumeAccess();
    if (const auto folders = m_settings.indexFolders()) {
        options.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
        options.folders = std::vector<std::wstring>();
        for (const QString& path : *folders)
            options.folders->push_back(path.toStdWString());
        if (folders->isEmpty())
            options.selectedDrives = std::vector<std::wstring>();
    }
    // The content index reads the listed types once, in the background, and
    // keeps its segments on disk: a 内容 search then asks it first instead of
    // opening every candidate file each time (which takes minutes).
    options.content.enabled = true;
    options.content.extensions = kContentExtensions;
    options.content.documents = true;
    options.content.local = true;
    // An explicitly selected library may live in a dot/tool folder.
    options.content.includeLowPriority = m_settings.indexFolders().has_value();

    m_index = std::make_unique<IndexService>(indexDir, std::move(options));    // Apps and Windows settings pages join the name search; both catalogs
    // read the shell in the background and cost a few MB, nothing like the
    // QML UI they replace.
    m_apps = std::make_unique<ws::AppCatalog>(this);
    m_places = std::make_unique<ws::SystemCatalog>(this);
    m_apps->refresh();
    m_places->refresh();
    m_engine = std::make_unique<SearchEngine>(m_index.get(), m_apps.get(), m_places.get(), this);

    connect(m_engine.get(), &SearchEngine::resultsReady, this, &LiteApp::onResultsReady);
    connect(m_engine.get(), &SearchEngine::nameLeftOut, this, &LiteApp::onNameLeftOut);
    connect(m_engine.get(), &SearchEngine::contentResults, this, &LiteApp::onContentResults);
    connect(m_engine.get(), &SearchEngine::typeCounts, this, &LiteApp::onTypeCounts);
    connect(m_engine.get(), &SearchEngine::contentProgress, this, &LiteApp::onContentProgress);
    connect(m_engine.get(), &SearchEngine::driveResults, this, &LiteApp::onRevealResults);
    connect(m_engine.get(), &SearchEngine::driveProgress, this, &LiteApp::onRevealProgress);
    connect(m_index.get(), &IndexService::stateChanged, this, &LiteApp::onIndexStateChanged);
    m_contentDebounce.setSingleShot(true);
    m_contentDebounce.setInterval(400);
    connect(&m_contentDebounce, &QTimer::timeout, this,
        [this] { doSubmitSearch(m_window ? m_window->query() : QString()); });

    m_window->onQuery = [this](const QString& text) { submitSearch(text); };
    m_window->onActivate = [this](const ws::SearchResult& r) { activateResult(r); };
    m_window->onToggleContent = [this] { setContentMode(!m_contentMode); };
    m_window->onCycleSort = [this] { cycleSort(); };
    m_window->onToggleRegex = [this] { toggleRegex(); };
    m_window->onTypeChip = [this](int chip) { setTypeChip(chip); };
    m_window->onScopeTab = [this](int tab) { setScopeTab(tab); };
    // The status strip's ⓘ: the same page "?" opens.
    m_window->onHelp = [this] {
        if (m_window)
            m_window->showHelp();
    };
    // The broom: forget the paths 最近打开 counted, and say so.
    m_window->onClearHistory = [this] {
        if (m_history)
            m_history->clear();
        m_settings.setHistory({});
        if (m_window) {
            if (m_window->query().trimmed().isEmpty())
                resubmit(); // 最近打开 has nothing left: the list reloads
            m_window->setStatus(QStringLiteral("已清空打开历史"));
        }
    };
    // The empty page's 也搜这些 / 排除规则….
    m_window->onSearchExcluded = [this] { searchExcluded(); };
    m_window->onShowExcludes = [this] {
        if (m_window)
            m_window->showHelp(true);
    };
    m_window->onFooterChoice = [this](int choice) {
        // At rest the chips are the start lists; with words typed they are the
        // three orders that fit, the fourth chip being 更多 (the window opens
        // its menu itself and never reports that one).
        if (!m_contentMode && m_window->query().trimmed().isEmpty()) {
            // 2 is 最近搜索: the words go back into the box and are searched
            // again — the rows are never replayed, so nothing here can be stale.
            if (choice == 2) {
                if (!m_lastQuery.isEmpty())
                    m_window->setQuery(m_lastQuery);
                return;
            }
            m_startOpened = choice == 1;
            m_settings.setStartList(m_startOpened ? 1 : 0);
            refreshFooter();
            resubmit();
            return;
        }
        m_sortMode = choice;
        applySort();
        resubmit();
    };
    m_window->onMenuChoice = [this](int index) {
        m_sortMode = std::clamp(kSortChips + index, 0, kSortModeCount - 1);
        applySort();
        resubmit();
    };
    m_window->onReveal = [this] { revealSelected(); };
    m_window->onRunAsAdmin = [this] { runAsAdminSelected(); };
    // Summoned with an empty box: list 最近修改 / 最近打开 straight away, as the
    // launcher does. A typed summon brings its own query through onQuery.
    m_window->onShown = [this] {
        if (m_window && m_window->query().trimmed().isEmpty())
            resubmit();
    };
    m_window->onTerminal = [this] { openTerminal(); };
    m_window->onDelete = [this] { deleteSelected(); };
    // 最近搜索 is settled when the box goes away: whatever words are in it then
    // are "the last search" — prefixes and all, because that is what the user
    // was looking at. Per-keystroke recording would only ever keep a prefix.
    m_window->onHidden = [this] {
        if (!m_window)
            return;
        const QString q = m_window->query().trimmed();
        if (q.isEmpty())
            return;
        // '?' is the help page, not a search; a word that starts with it can
        // never be a file name anyway.
        if (q.startsWith(QLatin1Char('?')) || q.startsWith(QChar(0xFF1F)))
            return;
        if (q == m_lastQuery)
            return;
        m_lastQuery = q;
        m_settings.setLastQuery(q);
    };
    m_window->onQuit = [] { QCoreApplication::quit(); };
    // No cancel on hide: a content scan takes minutes, and hiding the box must
    // not kill it — the rows are there when the box comes back.
    m_window->setHotkey(m_settings.hotkey());
    m_window->setBackdropMode(m_settings.backdropMode());
    m_window->onBackdropMode = [this](int mode) { m_settings.setBackdropMode(mode); };
    // The settings page's 预览 switch and the two folders it shows. The page is
    // read-only about the index: it opens the folder, it does not move it.
    m_window->setPreviewEnabled(m_settings.previewEnabled());
    m_window->onPreviewEnabled = [this](bool on) { m_settings.setPreviewEnabled(on); };
    m_window->onAiEnabled = [this](bool on) { return setAiEnabled(on); };
    m_window->setSettingsInfo(m_settings.dataDir(), m_settings.indexDir());
    m_window->setModeBadge({});
    // Saved scope, start list and the paths opened before: the tabs and the
    // chips show them from the first summon. The counts (for 打开最多) live in
    // their own file beside the settings; the settings' plain list is what
    // earlier builds kept, imported once so nothing already opened is lost.
    m_history = std::make_unique<ws::History>(m_settings.dataDir() + QStringLiteral("/history.txt"), 500);
    m_history->load();
    if (m_history->items().isEmpty()) {
        const QStringList legacy = m_settings.history();
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        for (qsizetype i = legacy.size() - 1; i >= 0; --i) // oldest first: the newest ends up on top
            m_history->record(legacy.at(i), QString(), now - i);
    }
    applySort();
    m_lastQuery = m_settings.lastQuery(); // 最近搜索: the words, never the rows
    m_window->setScopeTab(m_scopeTab, false);
    refreshFooter();
    updateStatus();
    startCliServer();
    const bool aiStarted = setAiEnabled(m_settings.aiEnabled());
    m_window->setAiEnabled(aiStarted && m_settings.aiEnabled());

    m_index->start();
    startHangWatchdog();
    return true;
}

bool LiteApp::setAiEnabled(bool enabled)
{
    if (!enabled) {
        m_ai.reset();
        m_settings.setAiEnabled(false);
        return true;
    }
    if (!m_ai)
        m_ai = std::make_unique<LiteAi>();
    QString error;
    const std::wstring pipe = LR"(Sampan.Ai)" + lite_instance::tag();
    if (!m_ai->start(m_index.get(), kContentExtensions, m_settings.aiExcludedFolders(), pipe, &error,
            m_settings.dataDir(), m_settings.semanticEnabled(), m_settings.semanticEndpoint(), m_settings.semanticModel())) {
        qWarning("Sampan AI: %s", qPrintable(error));
        m_ai.reset();
        m_window->setStatus(QStringLiteral("AI connection failed: %1").arg(error));
        return false;
    }
    m_settings.setAiEnabled(true);
    return true;
}

// A hung GUI thread is invisible from inside: every timer and signal rides
// the same thread that is stuck. This worker pings the frame window with
// SendMessageTimeout; a timeout means the UI thread has not pumped messages
// for >1.5 s, which is the "not responding" state users report. On the first
// hang of an episode it writes a minidump so the stall can be diagnosed
// after the fact instead of guessed at.
void LiteApp::startHangWatchdog()
{
    const HWND hwnd = m_window ? m_window->hwnd() : nullptr;
    const HWND shadow = m_window ? m_window->shadowHwnd() : nullptr;
    if (!hwnd)
        return;
    m_watchdog = std::thread([this, hwnd, shadow] {
        bool dumped = false;
        bool restarted = false;
        DWORD hungSince = 0;
        int misses = 0; // consecutive unanswered pings
        while (m_cliAlive.load()) {
            ::Sleep(2000);
            if (!m_cliAlive.load())
                break;
            DWORD_PTR result = 0;
            const BOOL answered = ::SendMessageTimeoutW(
                hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1500, &result);
            if (answered) {
                dumped = false;   // recovered: arm the dump again for the next hang
                restarted = false;
                hungSince = 0;
                misses = 0;
                continue;
            }
            // A cold first run walks 2.2 M entries before the index is Ready,
            // and that walk blocks the UI thread far longer than ten seconds by
            // design. Restarting into it is a livelock: the exe dies mid-build,
            // the next instance starts from zero, and it never reaches Ready.
            // "Not Ready" is work in progress, not a hang — leave the window
            // alone until the index can answer. A script's request (--cli /
            // --batch) is the same kind of work: the box is answering it, not
            // stuck, and a batch of twenty lines used to get the box restarted
            // out from under the very client it was answering.
            if ((m_index && m_index->state() != ws::IndexService::State::Ready) || m_cliBusy.load()) {
                dumped = false;
                restarted = false;
                hungSince = 0;
                misses = 0;
                continue;
            }
            ++misses;
            if (!hungSince)
                hungSince = ::GetTickCount();
            // One unanswered ping is not proof of a hang: a full-core build, a
            // disk clone or a queue full of WM_INPUT can starve the thread for
            // longer than the timeout, and yanking a healthy window off screen
            // is worse than a 2 s delay. Record the first one, act on the
            // second — by then the thread has been silent for ~5 s.
            if (misses < 2) {
                if (!dumped) {
                    dumped = true;
                    writeHangDump();
                }
                continue;
            }
            // The UI thread is dead but the window may still be on top,
            // covering every app. ShowWindow is one of the few calls that is
            // safe cross-thread: yank it off screen first.
            if (::IsWindowVisible(hwnd)) {
                ::ShowWindow(hwnd, SW_HIDE);
                if (shadow && ::IsWindowVisible(shadow))
                    ::ShowWindow(shadow, SW_HIDE);
            }
            if (!dumped) {
                dumped = true;
                writeHangDump();
            }
            // Dead for a minute: the process is a zombie — hotkey, tray and
            // pipe all ride the dead UI thread, so nothing the user does can
            // reach it. Ten seconds was too eager on a 2.2 M-entry index: a
            // snapshot write or a compaction blocks the thread that long on a
            // loaded machine, and the box restarted itself out from under a
            // script that was still being answered. PITFALLS.md has said sixty
            // all along; the code had drifted to ten.
            if (!restarted && ::GetTickCount() - hungSince > 60000) {
                restarted = true;
                restartSelf();
            }
        }
    });
}

void LiteApp::writeHangDump()
{
    const QString path = QDir::tempPath() + QStringLiteral("/SAMPAN_hang_%1.dmp")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    const std::wstring wpath = path.toStdWString();
    HANDLE file = ::CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    ::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(), file,
        static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo
            | MiniDumpWithUnloadedModules),
        nullptr, nullptr, nullptr);
    ::CloseHandle(file);
}

void LiteApp::restartSelf()
{
    wchar_t exe[MAX_PATH] {};
    if (!::GetModuleFileNameW(nullptr, exe, MAX_PATH))
        return;
    // A new instance cannot start while our mutex is held, so the relaunch
    // must happen after we die: a detached cmd waits ~2 s, then starts us
    // again hidden. ExitProcess skips ~LiteApp — acceptable: the UI thread
    // is already dead, and the index keeps its state on disk.
    const std::wstring cmd =
        std::wstring(L"cmd.exe /c ping 127.0.0.1 -n 3 >nul & start \"\" \"") + exe + L"\"";
    STARTUPINFOW si {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi {};
    if (::CreateProcessW(nullptr, const_cast<LPWSTR>(cmd.c_str()), nullptr, nullptr,
            FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
            nullptr, nullptr, &si, &pi)) {
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
    }
    ::ExitProcess(0);
}

void LiteApp::openQuery(const QString& text)
{
    if (m_window)
        m_window->show(text);
}

void LiteApp::setContentMode(bool on)
{
    // 内容 is the third tab; leaving it goes back to 文件 unless the user had
    // 全部 chosen before.
    setScopeTab(on ? 2 : (m_scopeTab == 2 ? 1 : m_scopeTab));
}

void LiteApp::setScopeTab(int tab)
{
    tab = std::clamp(tab, 0, 2);
    m_scopeTab = tab;
    m_contentMode = tab == 2;
    m_settings.setScope(tab);
    if (m_window) {
        m_window->setScopeTab(tab, m_window->typeChip() == kFoldersChip);
        // The scan's own progress line replaces the key hints while the list is
        // still empty; leaving 内容 puts the hints back.
        m_window->setHintOverride(m_contentMode ? QStringLiteral("正在搜索文件内容…") : QString());
    }
    updateBadge();
    refreshFooter();
    resubmit();
}

// The footer's choices: at rest the two start lists, else the order. Rebuilt
// from the state, never accumulated, so a chip can never show a stale word.
void LiteApp::refreshFooter()
{
    if (!m_window)
        return;
    const bool typed = !m_window->query().trimmed().isEmpty();
    if (!typed && !m_contentMode) {
        // Three resting lists: what was written last, what was opened last,
        // and the last query that had words in it (only when there was one).
        QStringList labels{QStringLiteral("最近修改"), QStringLiteral("最近打开")};
        if (!m_lastQuery.isEmpty())
            labels << QStringLiteral("最近搜索");
        m_window->setFooterChoices(labels, m_startOpened ? 1 : 0, {}, -1);
        return;
    }
    QStringList labels;
    for (int i = 0; i < kSortChips; ++i)
        labels << QString::fromWCharArray(kSortModes[i].chipLabel);
    labels << QString::fromWCharArray(
        m_sortMode >= kSortChips ? kSortModes[m_sortMode].chipLabel : L"更多");
    QStringList menu;
    for (int i = kSortChips; i < kSortModeCount; ++i)
        menu << QString::fromWCharArray(kSortModes[i].label);
    m_window->setFooterChoices(labels, m_sortMode < kSortChips ? m_sortMode : kSortChips,
        menu, m_sortMode >= kSortChips ? m_sortMode - kSortChips : -1);
}

void LiteApp::updateBadge()
{
    if (!m_window)
        return;
    QString badge = m_contentMode ? QStringLiteral("内容") : QString();
    if (!m_typeLabel.isEmpty())
        badge += badge.isEmpty() ? m_typeLabel : QStringLiteral("·") + m_typeLabel;
    // The type strip's choice, as its chip reads: 文件夹 or a kind's name.
    const int chip = m_window->typeChip();
    const QString chipLabel = chip == kFoldersChip ? QStringLiteral("文件夹")
        : (chip >= 0 && fileTypeAt(chip) ? QString::fromWCharArray(fileTypeAt(chip)->name) : QString());
    if (!chipLabel.isEmpty())
        badge += badge.isEmpty() ? chipLabel : QStringLiteral("·") + chipLabel;
    // Every word read as a regular expression changes what the box finds, so
    // the strip says so the whole time it is on.
    if (m_window->regexMode())
        badge += badge.isEmpty() ? QStringLiteral("正则") : QStringLiteral("·正则");
    m_window->setModeBadge(badge);
}

void LiteApp::setTypeChip(int chip)
{
    if (!m_window)
        return;
    m_window->setTypeChip(chip);
    // 文件夹 is a scope, not a kind: choosing it puts 文件 › 文件夹 on the tabs,
    // exactly where WinShun keeps it.
    if (chip == kFoldersChip && m_scopeTab == 0) {
        m_scopeTab = 1;
        m_settings.setScope(1);
    }
    m_window->setScopeTab(m_contentMode ? 2 : m_scopeTab, chip == kFoldersChip);
    updateBadge();
    refreshFooter();
    resubmit();
}

void LiteApp::toggleRegex()
{
    if (!m_window)
        return;
    m_window->setRegexMode(!m_window->regexMode());
    updateBadge();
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
    refreshFooter();
}

void LiteApp::resubmit()
{
    submitSearch(m_window ? m_window->query() : QString());
}

void LiteApp::submitSearch(const QString& text)
{
    if (!m_engine || !m_window)
        return;
    // The chips follow the box: at rest they are the start lists, typed they
    // are the orders, and they must flip on the same keystroke the results do.
    refreshFooter();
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
    lprobe::Scope probe("doSubmitSearch", text.size());
    // "报告 docx": names for 报告, only .docx files (splitTypeWords).
    const std::optional<TypeSuffix> typed = splitTypeWords(text);
    const QString words = typed ? typed->text : text;
    if (typed && typed->label != m_typeLabel) {
        m_typeLabel = typed->label;
        updateBadge();
    } else if (!typed && !m_typeLabel.isEmpty()) {
        m_typeLabel.clear();
        updateBadge();
    }
    const int chip = m_window->typeChip();
    SearchEngine::Request request;
    request.text = words;
    // 全部 also brings apps and settings pages, as WinShun's first tab does;
    // 文件夹 (a chip, or 文件 › 文件夹 on the tabs) narrows to directories.
    request.scope = m_contentMode ? Scope::Content
        : (chip == kFoldersChip ? Scope::Folders
                                : (m_scopeTab == 0 ? Scope::All : Scope::Files));
    request.limit = 300;
    request.regex = m_window->regexMode();
    const SortMode& sort = kSortModes[m_sortMode];
    request.order = sort.order;
    request.rankBy = sort.rankBy;
    request.fuzzyMode = fuzzyModeFromName(m_settings.fuzzyMode());
    request.preferredTypes = kPreferredTypes;
    // The kinds of file to keep: one named in the query wins over the strip
    // (it was just typed), the strip's chip applies when the query names none.
    const QStringList kinds = typed ? typed->extensions
        : (chip >= 0 ? fileTypeExtensions(chip) : QStringList());
    if (!kinds.isEmpty()) {
        if (m_contentMode)
            request.contentTypes = kinds;
        else
            request.extensions = kinds;
    }
    if (words.isEmpty()) {
        // With nothing typed: what was opened last (the footer's 最近打开) or
        // what was written last (最近修改). Opened needs the history we keep;
        // with none yet, the modified list is the honest answer.
        request.startList = m_startOpened ? StartList::Opened : StartList::Modified;
        if (m_startOpened && historyPaths().isEmpty())
            request.startList = StartList::Modified;
        request.history = historyPaths();
        request.limit = 100;
    }
    if (m_contentMode) {
        request.contentExtensions = kContentExtensions;
        request.contentDocuments = true;
        request.contentThreads = 4;
        request.maxContentResults = 300;
        // An explicit index folder is the user's boundary for this profile.
        // It may be a dot/tool directory, so content search must include the
        // same low-priority entries that the indexer was asked to process.
        request.contentInLowPriority = m_settings.indexFolders().has_value();
    }
    // The numbers after the chips: how many rows each kind would bring. One
    // pass of the name search counts them all (Request::countTypes, tallied on
    // the extensions table), and they arrive after the rows, so nothing on the
    // first frame waits for them. Not with 内容 (the numbers would be about
    // names, not contents) and not on the start list (nothing was typed).
    // Typing does not blank them first: the strip would jump on every key and
    // fill back in 100 ms later; the old numbers stand until the new ones
    // replace them, as the rows do.
    if (m_contentMode || words.isEmpty())
        m_window->clearTypeCounts();
    if (!m_contentMode && !words.isEmpty()) {
        for (int i = 0; i < fileTypeCount(); ++i)
            request.countTypes.append({fileTypeExtensions(i), QStringList()});
    }
    // Kept for 也搜这些 (the empty page's "the index did not look there" link):
    // the same search, run over the excluded folders instead.
    m_lastRequest = request;
    m_revealId = 0; // a new search replaces any reveal in flight
    m_requestId = m_engine->submit(std::move(request));
    m_leftOutFiles = 0;
    // The excluded folders did not change with the query; the empty page only
    // needs the count to say what was not looked at.
    if (m_window)
        m_window->setLeftOutFolders(static_cast<int>(m_excludedDirs.size()));
    m_contentBatches = false;
    if (m_contentMode)
        m_window->clearResults();
    else
        m_window->setNameResults({});
    updateStatus();
}

void LiteApp::onResultsReady(quint64 id, const ws::SearchResults& results, qint64 total, qint64 elapsedUs)
{
    lprobe::Scope probe("onResultsReady", static_cast<int>(results.size()));
    if (m_cliActive && id == m_cliActive->requestId && !m_cliActive->content) {
        m_cliActive->rows = results;
        m_cliActive->finished = true;
        m_cliActive->elapsedUs = elapsedUs;
        // The engine's own count, not the rows it handed over: `total` is what
        // matched, `results` is what fits in --limit.
        m_cliActive->totalMatches = total;
        // A --tally request gets its numbers in a pass of their own, which the
        // engine runs after this one (typeCounts, then). Holding the answer
        // here is what lets the JSON carry them; the timeout still closes it
        // if the counting is cancelled.
        if (m_cliActive->tally && m_cliActive->countsRequested && !m_cliActive->countsSeen) {
            m_cliActive->countsPending = true;
            // Never hold longer than it takes to count: a pass cancelled by the
            // next line answers with an empty set, which may already have been
            // seen — and a batch must not lose 90 s a line to a missing signal.
            const quint64 heldId = m_cliActive->requestId;
            QTimer::singleShot(1500, this, [this, heldId] {
                if (m_cliActive && m_cliActive->requestId == heldId && m_cliActive->countsPending) {
                    m_cliActive->countsPending = false;
                    finishCliRequest(true);
                }
            });
            return;
        }
        finishCliRequest(true);
        return;
    }
    if (id != m_requestId || m_contentMode)
        return;
    ws::SearchResults rows = results;
    if (kSortModes[m_sortMode].byOpenCount)
        reorderByOpenCount(rows);
    m_window->setNameResults(rows);
    // What matched, not what the box holds: the status line says the number a
    // reader would count in Explorer, however many rows the list keeps.
    m_statusCount = total >= 0 ? static_cast<int>(std::min<qint64>(total, INT_MAX)) : static_cast<int>(rows.size());
    m_statusElapsedUs = elapsedUs;
    refreshNameStatus();
}

// The status line: how many rows and how long the name search took. The
// excluded folders are said on the empty page, where they answer "why not
// found" (paintHint), not here where the count would read as a result count.
void LiteApp::refreshNameStatus()
{
    m_window->setStatus(QStringLiteral("%1 个结果 · %2 ms")
        .arg(m_statusCount).arg(m_statusElapsedUs / 1000));
}

void LiteApp::searchExcluded()
{
    if (!m_engine || !m_window)
        return;
    // The same search, over the folders the index left out: Request::walkFolders
    // is the engine's "walk these roots on the disk, in this priority order"
    // (excluded folders on demand). The rows stream back through driveResults,
    // with how far it is through driveProgress; nothing touches the index.
    // The small folders go first so the first rows arrive before the walk
    // reaches WinSxS, which is the big one.
    QStringList roots;
    for (const QString& path : m_excludedDirs) {
        if (path.endsWith(QStringLiteral("WinSxS"), Qt::CaseInsensitive)
            || path.endsWith(QStringLiteral("DriverStore"), Qt::CaseInsensitive))
            continue;
        roots.append(path);
    }
    for (const QString& path : m_excludedDirs) {
        if (!roots.contains(path))
            roots.append(path);
    }
    ws::SearchEngine::Request request = m_lastRequest;
    request.nameSet = ws::SearchEngine::NameSet::Shown;
    request.scope = ws::Scope::All;
    request.contentExtensions.clear();
    request.contentDocuments = false;
    request.walkFolders = roots;
    request.limit = 300;
    if (request.text.trimmed().isEmpty() || roots.isEmpty())
        return; // 也搜这些 is meaningless on the start list, or with nothing excluded
    m_revealRows.clear();
    m_revealId = m_engine->submit(std::move(request));
    m_window->clearResults();
    m_window->setHintOverride(QStringLiteral("正在排除目录里找…"));
    m_window->setStatus(QStringLiteral("在排除目录里搜索…"));
}

void LiteApp::onRevealResults(quint64 id, const ws::SearchResults& results)
{
    if (!id || id != m_revealId)
        return;
    for (const ws::SearchResult& row : results) {
        if (m_revealRows.size() < 300)
            m_revealRows.append(row);
    }
}

void LiteApp::onRevealProgress(quint64 id, int seen, bool finished)
{
    if (!id || id != m_revealId || !m_window)
        return;
    if (!finished) {
        m_window->setStatus(QStringLiteral("在排除目录里搜索… 已看 %1 项").arg(seen));
        return;
    }
    m_revealId = 0;
    m_window->setHintOverride({});
    m_window->setNameResults(m_revealRows);
    m_window->setStatus(m_revealRows.isEmpty()
            ? QStringLiteral("排除目录里也没有 · 已看 %1 项").arg(seen)
            : QStringLiteral("排除目录里找到 %1 个 · 已看 %2 项").arg(m_revealRows.size()).arg(seen));
}
void LiteApp::onNameLeftOut(quint64 id, const ws::NameLeftOut& leftOut)
{
    if (id != m_requestId)
        return;
    m_leftOutFolders = leftOut.hiddenFolders;
    m_leftOutFiles = leftOut.excludedFiles;
    refreshNameStatus();
}

void LiteApp::onTypeCounts(quint64 id, const ws::NameTypeCounts& counts)
{
    // A CLI request that asked for --tally keeps the numbers for its own JSON:
    // the strip is not on screen for a script, and "same query, same counts" is
    // something an A/B has to be able to read, not guess.
    if (m_cliActive && id == m_cliActive->requestId) {
        m_cliActive->countsSeen = true;
        if (m_cliActive->tally)
            m_cliActive->counts = counts;
        if (m_cliActive->countsPending) {
            m_cliActive->countsPending = false;
            finishCliRequest(true); // the numbers are in: answer with them
        }
        return;
    }
    if (!m_window || id != m_requestId || m_contentMode)
        return;
    // An empty list is the engine saying "no numbers for this one": its
    // counting pass was cancelled by the next keystroke, or nothing was typed
    // (SearchEngine.cpp emits {} in both). Taking it as zeros would print a
    // strip full of 0 beside a list of hits, so the numbers stay as they were
    // until a pass that actually counted replaces them.
    if (counts.types.isEmpty())
        return;
    m_window->setTypeCounts(counts.all, counts.folders, counts.types);
}

void LiteApp::onContentResults(quint64 id, const ws::SearchResults& results)
{
    if (m_cliActive && id == m_cliActive->requestId) {
        for (const ws::SearchResult& r : results) {
            if (m_cliActive->rows.size() < 1000)
                m_cliActive->rows.append(r);
        }
        return;
    }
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
    if (m_cliActive && id == m_cliActive->requestId) {
        if (finished) {
            m_cliActive->finished = true;
            finishCliRequest(true);
        }
        return;
    }
    if (id != m_requestId || !m_contentMode)
        return;
    m_window->setStatus(finished ? QStringLiteral("内容搜索完成 · 已检查 %1 个文件").arg(scanned)
                                 : QStringLiteral("正在搜索文件内容 %1/%2").arg(scanned).arg(total));
    // The list is empty until the first batch lands: say what is going on.
    m_window->setHintOverride(finished
            ? QString()
            : QStringLiteral("正在搜索文件内容… 已检查 %1 个文件").arg(scanned));
}

void LiteApp::onIndexStateChanged()
{
    updateStatus();
    // A search asked for while the index was still loading answers with an
    // empty list; the moment it is ready, that same question is worth asking
    // again (the start list, and anything typed before the index woke up).
    const bool ready = m_index && m_index->state() == IndexService::State::Ready;
    if (ready && !m_indexWasReady && m_window && ::IsWindowVisible(m_window->hwnd())) {
        m_indexWasReady = true;
        resubmit();
    } else if (!ready) {
        m_indexWasReady = false;
    }
    pumpCliRequests();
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
        // 落后要说出来：一轮重建里新建和改名的文件还没进索引，搜不到不是
        // "没有这个文件"。空列表此刻显示的也正是这一行（见下面的 hint）。
        text = QStringLiteral("正在建立索引 · %1 项 · 刚新建或改名的文件要等扫到").arg(m_index->itemCount());
        break;
    case IndexService::State::Ready:
        text = QStringLiteral("索引就绪 · %1 项").arg(m_index->itemCount());
        // 快照装好那一刻就"就绪"，可启动那趟追赶还在写：这一段里刚新建的文件
        // 要等这一趟走完才进索引（事件在 m_journal 里，扫完才回放）。不说出来，
        // "就绪"就是一句假话。
        if (m_index->isRefreshing())
            text += QStringLiteral(" · 正在追赶启动以来的改动，刚新建的文件要等这一趟走完");
        break;
    }
    if (const auto reading = m_index->readingVolumes(); !reading.empty() && !reading.front().root.empty()) {
        const auto& r = reading.front();
        if (r.percent >= 0)
            text += QStringLiteral(" · 正在读取 %1 %2%").arg(QString::fromStdWString(r.root)).arg(r.percent);
        else
            text += QStringLiteral(" · 正在读取 %1").arg(QString::fromStdWString(r.root));
    }
    // B7: a volume whose root the watcher could not open is followed by its
    // folders, or by nothing but the periodic rescan — and nothing else in the
    // app ever says so. A file just made there is the one that seems not to
    // exist; say it here, where "索引就绪" would otherwise be the whole truth.
    if (const IndexService::Watching watching = m_index->watching(); !watching.replaced.empty()) {
        QStringList rescanOnly;
        QStringList partial;
        for (const IndexService::Watching::Replaced& r : watching.replaced) {
            const QString root = QString::fromStdWString(r.root);
            if (r.held == 0)
                rescanOnly << root;
            else
                partial << root + QStringLiteral(" 只跟了 ") + QString::number(static_cast<qint64>(r.held)) + QStringLiteral(" 个文件夹");
        }
        QString note;
        if (!rescanOnly.isEmpty())
            note = rescanOnly.join(QStringLiteral("、")) + QStringLiteral(" 靠定时重扫（卷根没挂上监听）");
        if (!partial.isEmpty())
            note += (note.isEmpty() ? QString() : QStringLiteral("；")) + partial.join(QStringLiteral("；"));
        if (!note.isEmpty())
            text += QStringLiteral(" · ") + note;
    }
    // Before the snapshot is read nothing has been looked at, so the list's
    // "没有找到 “x”" would be a plain lie — and the one thing a person does with
    // a lie like that is type again. The list itself says what is going on, and
    // the same question is asked again the moment the index is ready (see
    // onIndexStateChanged). Cleared only if we were the ones who set it.
    if (m_index->state() != IndexService::State::Ready) {
        m_loadingHint = true;
        m_window->setHintOverride(text);
    } else if (m_loadingHint) {
        m_loadingHint = false;
        m_window->setHintOverride({});
    }
    m_window->setStatus(text);
}

// Packaged (MSIX) apps live under WindowsApps, which is ACL-locked: the exe
// inside cannot be launched directly — ShellExecute fails, Windows dings,
// and nothing opens (this is what "fluent/exe" hit). The supported route is
// the app's user model id "<PackageFamilyName>!<ApplicationId>", launched
// through the AppsFolder shell namespace. The AppId comes from the package's
// AppxManifest.xml, matching the <Application> whose Executable is our file.
QString packagedAppUserModelId(const QString& path)
{
    static const QRegularExpression pkgRe(
        QStringLiteral(R"rx((?:^|\\)WindowsApps\\([^\\]+)\\)rx"),
        QRegularExpression::CaseInsensitiveOption);
    const auto m = pkgRe.match(path);
    if (!m.hasMatch())
        return {};
    const QString pkgName = m.captured(1);
    const QString pkgDir = path.left(m.capturedEnd(1));
    const QStringList parts = pkgName.split(u'_');
    if (parts.size() < 5)
        return {};
    // Name_Version_Arch_ResourceId_PublisherHash -> Name_PublisherHash
    const QString pfn = parts.first() + u'_' + parts.last();

    QFile manifest(pkgDir + QStringLiteral("/AppxManifest.xml"));
    if (!manifest.open(QIODevice::ReadOnly))
        return {};
    const QString xml = QString::fromUtf8(manifest.readAll());
    // Relative path of our exe inside the package, e.g. "app\Fluent Reader.exe".
    QString rel = path.mid(m.capturedEnd(1) + 1);
    rel.replace(u'/', u'\\');

    static const QRegularExpression appRe(QStringLiteral(R"(<Application\b[^>]*>)"));
    QString firstId;
    auto it = appRe.globalMatch(xml);
    while (it.hasNext()) {
        const QString tag = it.next().captured(0);
        static const QRegularExpression idRe(QStringLiteral(R"rx(Id="([^"]+)")rx"));
        static const QRegularExpression exeRe(QStringLiteral(R"rx(Executable="([^"]+)")rx"));
        const auto idm = idRe.match(tag);
        if (!idm.hasMatch())
            continue;
        if (firstId.isEmpty())
            firstId = idm.captured(1);
        const auto exem = exeRe.match(tag);
        if (exem.hasMatch()) {
            QString exe = exem.captured(1);
            exe.replace(u'/', u'\\');
            if (exe.compare(rel, Qt::CaseInsensitive) == 0)
                return pfn + u'!' + idm.captured(1);
        }
    }
    return firstId.isEmpty() ? QString() : pfn + u'!' + firstId;
}

// ShellExecuteExW wrapper: 0 on success, else the SE_ERR/Win32 code.
INT_PTR shellLaunch(const wchar_t* file, const wchar_t* params = nullptr)
{
    SHELLEXECUTEINFOW info {};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_ASYNCOK | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.lpFile = file;
    info.lpParameters = params;
    info.nShow = SW_SHOWNORMAL;
    ::ShellExecuteExW(&info);
    const INT_PTR inst = reinterpret_cast<INT_PTR>(info.hInstApp);
    if (inst > 32)
        return 0;
    return inst ? inst : static_cast<INT_PTR>(::GetLastError());
}

QString shellErrorText(INT_PTR code)
{
    switch (code) {
    case 2: return QStringLiteral("找不到文件");
    case 3: return QStringLiteral("找不到路径");
    case 5: return QStringLiteral("访问被拒绝");
    case 8: return QStringLiteral("内存不足");
    case 26: return QStringLiteral("文件被占用");
    case 27: return QStringLiteral("文件关联不完整");
    case 30: return QStringLiteral("DDE 关联失败");
    case 31: case 1155: return QStringLiteral("没有关联的打开方式");
    case 740: return QStringLiteral("需要管理员权限");
    case 1223: return QStringLiteral("操作已取消");
    default: return QStringLiteral("系统错误 %1").arg(static_cast<qlonglong>(code));
    }
}

// A failed launch keeps the box open and says why in the status strip —
// the old "ding, then the window vanishes" hid every failure (the
// WindowsApps exe that started this).
void LiteApp::actionFailed(const QString& what, INT_PTR err)
{
    m_window->setStatus(QStringLiteral("%1失败：%2").arg(what).arg(shellErrorText(err)));
}

void LiteApp::runFileOp(std::function<INT_PTR()>&& work, std::function<void(INT_PTR)>&& done)
{
    std::thread([this, work = std::move(work), done = std::move(done)]() mutable {
        const INT_PTR rc = work();
        if (!m_cliAlive.load())
            return;
        QMetaObject::invokeMethod(this,
            [done = std::move(done), rc]() mutable { done(rc); },
            Qt::QueuedConnection);
    }).detach();
}

void LiteApp::activateResult(const ws::SearchResult& result)
{
    const QString path = result.path;
    if (path.isEmpty())
        return;
    runFileOp([path]() -> INT_PTR {
        const QString aumid = packagedAppUserModelId(path);
        if (!aumid.isEmpty()) {
            const std::wstring params =
                (QStringLiteral("shell:AppsFolder\\") + aumid).toStdWString();
            return shellLaunch(L"explorer.exe", params.c_str());
        }
        // "open" on a folder opens Explorer; on a file its default program.
        return shellLaunch(path.toStdWString().c_str());
    }, [this, path](INT_PTR err) {
        if (err == 0) {
            noteOpened(path);
            m_window->hide();
        }
        else
            actionFailed(QStringLiteral("打开"), err);
    });
}

// 最近打开 is only as good as what we remember being opened: keep the paths
// this box launched, newest first, with how often and how lately — the last
// two are what 打开最多 sorts by. The query that found it is kept too, so the
// same search can put its own hits on top later.
void LiteApp::noteOpened(const QString& path)
{
    if (path.isEmpty() || !m_history)
        return;
    const QString typed = m_window ? m_window->query() : QString();
    m_history->record(path, typed, QDateTime::currentMSecsSinceEpoch());
    // The plain list in the settings is what earlier builds read; kept in step
    // so a downgrade does not lose the history it knows how to show.
    m_settings.setHistory(historyPaths());
}

QStringList LiteApp::historyPaths() const
{
    return m_history ? m_history->items() : QStringList();
}

// Stable: rows nothing was opened from keep the engine's order (it has already
// decided what best matches), and only the ones with a count move up, each by
// its own — the same rule the launcher uses for its 打开最多.
void LiteApp::reorderByOpenCount(ws::SearchResults& rows) const
{
    if (!m_history || rows.size() < 2)
        return;
    const ws::History::Affinities counts = m_history->counts();
    if (counts.isEmpty())
        return;
    // One lookup per row, not per comparison: the sort would otherwise hash the
    // same path O(n log n) times while the UI thread waits. The count travels
    // with its row because the sort moves rows and any pointer to them would
    // stop pointing at the same one.
    struct Ranked {
        ws::SearchResult row;
        int count = 0;
    };
    std::vector<Ranked> ranked;
    ranked.reserve(static_cast<std::size_t>(rows.size()));
    for (const ws::SearchResult& row : rows)
        ranked.push_back({row, int(ws::History::affinity(counts, row.path).weight)});
    std::stable_sort(ranked.begin(), ranked.end(),
        [](const Ranked& a, const Ranked& b) { return a.count > b.count; });
    rows.clear();
    for (Ranked& r : ranked)
        rows.append(std::move(r.row));
}

void LiteApp::revealSelected()
{
    const ws::SearchResult r = m_window ? m_window->selectedResult() : ws::SearchResult {};
    const QString path = r.path;
    if (path.isEmpty())
        return;
    runFileOp([path]() -> INT_PTR {
        ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        INT_PTR rc = 1; // 1 = cannot locate, anything >32 = shell error
        if (!packagedAppUserModelId(path).isEmpty()) {
            // Packaged apps have no folder to reveal; the apps list is closest.
            rc = shellLaunch(L"explorer.exe", L"shell:AppsFolder");
        } else {
            // Select the item inside its parent folder (files and folders).
            LPITEMIDLIST pidl = nullptr;
            if (SUCCEEDED(::SHParseDisplayName(path.toStdWString().c_str(), nullptr,
                    &pidl, 0, nullptr))
                && SUCCEEDED(::SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0)))
                rc = 0;
            if (pidl)
                ::CoTaskMemFree(pidl);
        }
        ::CoUninitialize();
        return rc;
    }, [this](INT_PTR rc) {
        if (rc == 0) {
            m_window->hide();
        } else if (rc == 1) {
            m_window->setStatus(QStringLiteral("无法定位：路径无效或没有访问权限"));
        } else {
            actionFailed(QStringLiteral("打开应用列表"), rc);
        }
    });
}

// Ctrl+Shift+Enter / the row menu: launch it elevated. ShellExecuteEx's "runas"
// verb shows the one UAC prompt Windows insists on; a refusal comes back as
// ERROR_CANCELLED and is reported in the strip instead of closing the box, so
// nothing looks like it silently failed.
void LiteApp::runAsAdminSelected()
{
    const ws::SearchResult r = m_window ? m_window->selectedResult() : ws::SearchResult {};
    const QString path = r.path;
    if (path.isEmpty())
        return;
    if (!packagedAppUserModelId(path).isEmpty()) {
        m_window->setStatus(QStringLiteral("应用商店应用没有单独的提权入口"));
        return;
    }
    runFileOp([path]() -> INT_PTR {
        const std::wstring exe = QDir::toNativeSeparators(path).toStdWString();
        SHELLEXECUTEINFOW info {};
        info.cbSize = sizeof info;
        info.fMask = SEE_MASK_ASYNCOK | SEE_MASK_FLAG_NO_UI;
        info.lpVerb = L"runas";
        info.lpFile = exe.c_str();
        info.nShow = SW_SHOWNORMAL;
        if (::ShellExecuteExW(&info))
            return 0;
        return static_cast<INT_PTR>(::GetLastError());
    }, [this, path](INT_PTR err) {
        if (err == 0) {
            noteOpened(path);
            m_window->hide();
        } else {
            actionFailed(QStringLiteral("以管理员身份运行"), err);
        }
    });
}

void LiteApp::openTerminal()
{
    const ws::SearchResult r = m_window ? m_window->selectedResult() : ws::SearchResult {};
    const QString path = r.path;
    if (path.isEmpty())
        return;
    const QString dir = r.isDir ? path : parentPathOf(path);
    if (dir.isEmpty())
        return;
    runFileOp([dir]() -> INT_PTR {
        // cmd /k leaves a usable prompt in the folder; works with or without
        // Windows Terminal installed.
        const std::wstring cmd =
            (QStringLiteral("/k cd /d \"") + dir + QStringLiteral("\"")).toStdWString();
        return shellLaunch(L"cmd.exe", cmd.c_str());
    }, [this](INT_PTR err) {
        if (err == 0)
            m_window->hide();
        else
            actionFailed(QStringLiteral("打开终端"), err);
    });
}

void LiteApp::deleteSelected()
{
    const ws::SearchResult r = m_window ? m_window->selectedResult() : ws::SearchResult {};
    const QString path = r.path;
    if (path.isEmpty())
        return;
    runFileOp([path, isDir = r.isDir]() -> INT_PTR {
        // Recycle Bin, not a hard delete: FOF_ALLOWUNDO keeps it recoverable
        // and FOF_NOCONFIRMATION|FOF_SILENT skip the dialogs (the bin is the
        // safety). SHFileOperation wants directories with a trailing
        // backslash — and it blocks for seconds on big folders, which is why
        // it must not run on the UI thread.
        std::wstring from = path.toStdWString();
        if (isDir)
            from.push_back(L'\\');
        from.push_back(L'\0');
        SHFILEOPSTRUCTW op {};
        op.wFunc = FO_DELETE;
        op.pFrom = from.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
        return static_cast<INT_PTR>(::SHFileOperationW(&op));
    }, [this](INT_PTR rc) {
        if (rc != 0) {
            m_window->setStatus(QStringLiteral("删除失败：系统错误 %1").arg(rc));
            return;
        }
        // The index watcher will drop the row; re-running the query refreshes now.
        resubmit();
    });
}


// ---- CLI queries ------------------------------------------------------------
// Sampan --cli talks to the resident instance over a named pipe, so an
// AI caller gets answers from the already-loaded index instead of paying for
// a second one. One request at a time; the rest queue, and wait for the index
// to be Ready. The pipe thread only does IO; the search runs here on the
// GUI thread like the box's own queries.

namespace {
const std::wstring kCliPipeName = lite_instance::pipeName();

// Owner-only pipe: any local process could otherwise enumerate filenames
// through --cli. Same user (elevated or not) keeps working; other users and
// services are denied. The LOW mandatory label matters as much as the DACL:
// without it a medium-integrity --cli cannot write to a pipe an elevated
// instance created (No-Write-Up policy), silently breaking every query.
// Writing a SACL (the mandatory label) needs SeSecurityPrivilege enabled —
// an elevated instance has it, a normal one doesn't (and doesn't need it:
// its objects are already medium-integrity). Without this the secured pipe
// creation fails and the fallback leaves a HIGH-label pipe that medium
// --cli clients cannot write to.
void enableSecurityPrivilege()
{
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token))
        return;
    TOKEN_PRIVILEGES tp {};
    tp.PrivilegeCount = 1;
    if (::LookupPrivilegeValueW(nullptr, SE_SECURITY_NAME, &tp.Privileges[0].Luid)) {
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        ::AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
    }
    ::CloseHandle(token);
}

// The DACL must name the USER sid, not "OW": an elevated process can end up
// owning objects as the Administrators group, and a non-elevated token's
// Administrators SID is deny-only — it satisfies deny ACEs but never allow
// ones, so "GA;;;OW" locked every normal --cli client out.
std::wstring currentUserSid()
{
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return {};
    DWORD len = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &len);
    std::wstring sid;
    if (len) {
        auto buf = std::make_unique<BYTE[]>(len);
        if (::GetTokenInformation(token, TokenUser, buf.get(), len, &len)) {
            LPWSTR text = nullptr;
            if (::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf.get())->User.Sid, &text)) {
                sid = text;
                ::LocalFree(text);
            }
        }
    }
    ::CloseHandle(token);
    return sid;
}

SECURITY_ATTRIBUTES* cliPipeSecurity()
{
    static SECURITY_ATTRIBUTES sa {};
    static PSECURITY_DESCRIPTOR sd = [] {
        PSECURITY_DESCRIPTOR p = nullptr;
        std::wstring who = currentUserSid();
        if (who.empty())
            who = L"OW"; // owner unknown: keep the old behavior
        const std::wstring sddl = L"D:P(A;;GA;;;" + who + L")S:(ML;;NW;;;LW)";
        if (::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.c_str(), SDDL_REVISION_1, &p, nullptr))
            return p;
        return static_cast<PSECURITY_DESCRIPTOR>(nullptr);
    }();
    if (!sd)
        return nullptr;
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;
    return &sa;
}
}

void LiteApp::startCliServer()
{
    enableSecurityPrivilege();
    // Detached on purpose: the accept loop blocks in ConnectNamedPipe for the
    // process's lifetime; ~LiteApp only flips m_cliAlive so queued lambdas
    // stop touching members, and Qt drops posted events for the dead object.
    std::thread([this] { cliAcceptLoop(); }).detach();
    connect(&m_cliTimeout, &QTimer::timeout, this, [this] { finishCliRequest(false); });
}

void LiteApp::cliAcceptLoop()
{
    for (;;) {
        HANDLE pipe = ::CreateNamedPipeW(kCliPipeName.c_str(),
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES, 256 * 1024, 256 * 1024, 0, cliPipeSecurity());
        if (pipe == INVALID_HANDLE_VALUE) // SACL rights missing: default descriptor
            pipe = ::CreateNamedPipeW(kCliPipeName.c_str(),
                PIPE_ACCESS_DUPLEX,
                PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                PIPE_UNLIMITED_INSTANCES, 256 * 1024, 256 * 1024, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE)
            return;
        if (!::ConnectNamedPipe(pipe, nullptr) && ::GetLastError() != ERROR_PIPE_CONNECTED) {
            ::CloseHandle(pipe);
            return;
        }
        std::thread([this, pipe] { cliClient(pipe); }).detach();
    }
}

void LiteApp::cliClient(void* pipe)
{
    auto ctx = std::make_shared<CliPipeCtx>();
    ctx->pipe = pipe;
    // One request per connection: a single JSON line.
    std::string bytes;
    char buf[8192];
    for (;;) {
        DWORD got = 0;
        if (!::ReadFile(pipe, buf, sizeof buf, &got, nullptr) || got == 0)
            break;
        bytes.append(buf, got);
        if (bytes.find('\n') != std::string::npos)
            break;
        if (bytes.size() > 1024 * 1024) // a request is small; don't buffer forever
            break;
    }
    const auto nl = bytes.find('\n');
    if (nl == std::string::npos) {
        ::CloseHandle(pipe);
        return;
    }
    const QString line = QString::fromUtf8(bytes.data(), static_cast<qsizetype>(nl));
    if (!m_cliAlive.load()) {
        ::CloseHandle(pipe);
        return;
    }
    QMetaObject::invokeMethod(this, [this, ctx, line] { onCliRequest(ctx, line); }, Qt::QueuedConnection);
    {
        std::unique_lock lock(ctx->mutex);
        ctx->cv.wait_for(lock, std::chrono::seconds(320), [&] { return ctx->done; });
    }
    QByteArray out;
    {
        std::lock_guard lock(ctx->mutex);
        out = ctx->response;
    }
    if (!out.isEmpty()) {
        DWORD written = 0;
        ::WriteFile(pipe, out.constData(), static_cast<DWORD>(out.size()), &written, nullptr);
    }
    ::CloseHandle(pipe);
}

void LiteApp::onCliRequest(const std::shared_ptr<CliPipeCtx>& ctx, const QString& line)
{
    if (!m_cliAlive.load())
        return;
    const QJsonObject obj = QJsonDocument::fromJson(line.toUtf8()).object();
    // --status: what the tray icon cannot say. Answered from what the app knows
    // without touching the index, so it stays cheap even while a scan is going.
    if (obj.value(QStringLiteral("status")).toBool()) {
        const auto stateName = [](ws::IndexService::State state) {
            switch (state) {
            case ws::IndexService::State::Ready:
                return "ready";
            case ws::IndexService::State::Building:
                return "building";
            case ws::IndexService::State::Loading:
                return "loading";
            default:
                return "idle";
            }
        };
        QString out = QStringLiteral("{\"ok\":true,\"running\":true,\"version\":\"%1\",\"pid\":%2,\"state\":\"%3\"")
                          .arg(QStringLiteral(WINSHUN_VERSION))
                          .arg(QCoreApplication::applicationPid())
                          .arg(QLatin1String(m_index ? stateName(m_index->state()) : "idle"));
        if (m_index) {
            const bool ready = m_index->state() == IndexService::State::Ready;
            out += QStringLiteral(",\"ready\":%1,\"entries\":%2")
                       .arg(ready ? QStringLiteral("true") : QStringLiteral("false"))
                       .arg(static_cast<qint64>(m_index->itemCount()));
            // ready 是"索引能查"，不是"索引最新"：快照装好后的启动追赶（一轮
            // syncWithDisk）里，新文件的事件先进 m_journal，扫完才回放。这一段
            // 里新文件搜不到而 --status 仍说 ready，只有 refreshing 说得出来。
            out += QStringLiteral(",\"refreshing\":") + (m_index->isRefreshing() ? QStringLiteral("true") : QStringLiteral("false"));
            out += QStringLiteral(",\"refresh_pending\":") + (m_index->hasDeferredWalk() ? QStringLiteral("true") : QStringLiteral("false"));
            // B7: what the change watcher really holds against what it was asked
            // to hold — the only place the silent fallback (a volume root that
            // could not be opened, replaced by its folders or by nothing) shows.
            // New keys only: an older reader of this line ignores them.
            const IndexService::Watching watching = m_index->watching();
            QJsonArray watched;
            for (const std::wstring& root : watching.watched)
                watched.append(QString::fromStdWString(root));
            QJsonArray fallback;
            for (const IndexService::Watching::Replaced& r : watching.replaced) {
                QJsonArray folders;
                for (const std::wstring& folder : r.folders)
                    folders.append(QString::fromStdWString(folder));
                fallback.append(QJsonObject {{QStringLiteral("root"), QString::fromStdWString(r.root)},
                    {QStringLiteral("folders"), folders}, {QStringLiteral("held"), static_cast<qint64>(r.held)}});
            }
            QJsonArray suspended;
            for (const std::wstring& root : watching.suspended)
                suspended.append(QString::fromStdWString(root));
            const auto compact = [](const QJsonArray& a) {
                return QString::fromUtf8(QJsonDocument(a).toJson(QJsonDocument::Compact));
            };
            out += QStringLiteral(",\"follow_changes\":") + (watching.changes ? QStringLiteral("true") : QStringLiteral("false"))
                + QStringLiteral(",\"watched\":") + compact(watched)
                + QStringLiteral(",\"fallback\":") + compact(fallback)
                + QStringLiteral(",\"suspended\":") + compact(suspended);
            // B8: per volume, the position the snapshot carried against the
            // journal's range — the numbers behind "this one is read whole".
            QJsonArray journals;
            for (const IndexService::JournalPlan& plan : m_index->journalPlan()) {
                journals.append(QJsonObject {
                    {QStringLiteral("root"), QString::fromStdWString(plan.root)},
                    {QStringLiteral("id"), static_cast<qint64>(plan.id)},
                    {QStringLiteral("position"), static_cast<qint64>(plan.position)},
                    {QStringLiteral("first"), static_cast<qint64>(plan.first)},
                    {QStringLiteral("next"), static_cast<qint64>(plan.next)},
                    {QStringLiteral("current"), plan.current},
                    {QStringLiteral("walk"), plan.walk},
                    {QStringLiteral("later"), plan.later},
                    {QStringLiteral("error"), plan.error},
                    {QStringLiteral("pass"), plan.pass}});
            }
            out += QStringLiteral(",\"journals\":") + compact(journals);
        }
        out += QStringLiteral("}\n");
        {
            std::lock_guard lock(ctx->mutex);
            ctx->response = out.toUtf8();
            ctx->done = true;
        }
        ctx->cv.notify_one();
        return;
    }
    // --quit: the documented way out when no menu can be reached.
    if (obj.value(QStringLiteral("quit")).toBool()) {
        const bool waitSave = obj.value(QStringLiteral("wait_save")).toBool();
        const bool saved = !waitSave || !m_index || m_index->shutdown();
        {
            std::lock_guard lock(ctx->mutex);
            if (!waitSave)
                ctx->response = QByteArrayLiteral("{\"ok\":true,\"quitting\":true,\"saved\":null}\n");
            else if (saved)
                ctx->response = QByteArrayLiteral("{\"ok\":true,\"quitting\":true,\"saved\":true}\n");
            else
                ctx->response = QByteArrayLiteral("{\"ok\":false,\"quitting\":true,\"saved\":false,\"error\":\"snapshot save failed\"}\n");
            ctx->done = true;
        }
        ctx->cv.notify_one();
        // After the reply is on the pipe: give the client a moment to read it,
        // then close the app the same way the tray's 退出 does.
        QTimer::singleShot(300, this, [this] { QCoreApplication::quit(); });
        return;
    }
    // A second launch (double-click on the exe) asks for the box, nothing else.
    if (obj.value(QStringLiteral("show")).toBool()) {
        {
            std::lock_guard lock(ctx->mutex);
            ctx->response = QByteArrayLiteral("{\"ok\":true,\"shown\":true}\n");
            ctx->done = true;
        }
        ctx->cv.notify_one();
        openQuery(QString());
        if (m_window)
            m_window->noteLauncherSummon();
        return;
    }
    CliRequest req;
    req.ctx = ctx;
    req.text = obj.value(QStringLiteral("text")).toString();
    req.content = obj.value(QStringLiteral("content")).toBool();
    req.regex = obj.value(QStringLiteral("regex")).toBool();
    req.limit = std::clamp(obj.value(QStringLiteral("limit")).toInt(100), 1, 1000);
    req.chip = obj.value(QStringLiteral("chip")).toInt(-1);
    req.tally = obj.value(QStringLiteral("tally")).toBool();
    req.foreground = obj.value(QStringLiteral("fg")).toBool();
    if (m_cliQueue.size() >= 8) {
        {
            std::lock_guard lock(ctx->mutex);
            ctx->response = QByteArrayLiteral("{\"ok\":false,\"error\":\"busy\"}\n");
            ctx->done = true;
        }
        ctx->cv.notify_one();
        return;
    }
    m_cliQueue.push_back(req);
    // --fg (a diagnostic standing in for a keystroke) goes before whatever a
    // script has waiting: the queue is one request at a time, and a batch's
    // next query otherwise sits in front of it.
    if (req.foreground && m_cliQueue.size() > 1)
        std::rotate(m_cliQueue.begin(), m_cliQueue.end() - 1, m_cliQueue.end());
    pumpCliRequests();
}

void LiteApp::pumpCliRequests()
{
    if (m_cliActive || m_cliQueue.empty() || !m_engine || !m_index || !m_cliAlive.load())
        return;
    if (m_index->state() != IndexService::State::Ready)
        return; // onIndexStateChanged calls again
    CliRequest req = std::move(m_cliQueue.front());
    m_cliQueue.pop_front();
    if (!req.ctx) {
        pumpCliRequests();
        return;
    }
    m_cliBusy.store(true); // the watchdog's "busy on purpose", until finishCliRequest
    // The same request the box builds, minus its window state; the type word
    // ("报告 docx") and the type strip's chip work here too.
    const std::optional<TypeSuffix> typed = splitTypeWords(req.text);
    SearchEngine::Request request;
    request.text = typed ? typed->text : req.text;
    request.scope = req.content ? Scope::Content
        : (req.chip == kFoldersChip ? Scope::Folders : Scope::Files);
    request.limit = req.content ? std::min(req.limit * 4, 1000) : req.limit;
    request.regex = req.regex;
    const SortMode& sort = kSortModes[m_sortMode];
    request.order = sort.order;
    request.rankBy = sort.rankBy;
    request.fuzzyMode = fuzzyModeFromName(m_settings.fuzzyMode());
    request.preferredTypes = kPreferredTypes;
    const QStringList kinds = typed ? typed->extensions
        : (req.chip >= 0 ? fileTypeExtensions(req.chip) : QStringList());
    if (!kinds.isEmpty()) {
        if (req.content)
            request.contentTypes = kinds;
        else
            request.extensions = kinds;
    }
    if (request.text.isEmpty() && !req.content) {
        request.startList = StartList::Modified;
        request.limit = std::min(req.limit, 200);
    }
    // --tally: the same counting pass the box asks for while typing, so a script
    // can time the real per-keystroke cost (it is not free: one tally per match).
    if (req.tally && !req.content && !request.text.isEmpty()) {
        for (int i = 0; i < fileTypeCount(); ++i)
            request.countTypes.append({fileTypeExtensions(i), QStringList()});
        req.countsRequested = true; // the answer waits for typeCounts to land
    }
    if (req.content) {
        request.contentExtensions = kContentExtensions;
        request.contentDocuments = true;
        request.contentThreads = 4;
        request.maxContentResults = req.limit;
    }
    // A script's request: it gives way to whatever is being typed (the
    // engine runs it only while no keystroke waits, and stops it at the next
    // slice when one arrives), so a running --batch costs a keystroke nothing
    // but one slice of waiting. --fg asks it the other way, as the box would,
    // for timing what typing really costs while a batch runs.
    request.background = !req.foreground;
    req.requestId = m_engine->submit(std::move(request));
    m_cliActive = std::move(req);
    m_cliTimeout.setSingleShot(true);
    m_cliTimeout.start(m_cliActive->content ? 300000 : 90000);
}

void LiteApp::finishCliRequest(bool completed)
{
    m_cliBusy.store(false);
    if (!m_cliActive)
        return;
    CliRequest req = std::move(*m_cliActive);
    m_cliActive.reset();
    m_cliTimeout.stop();
    if (req.ctx) {
        QByteArray out;
        QJsonArray results;
        const qsizetype shown = std::min<qsizetype>(req.rows.size(), 500);
        for (qsizetype i = 0; i < shown; ++i) {
            const ws::SearchResult& r = req.rows.at(i);
            QJsonObject row;
            row.insert(QStringLiteral("name"), r.name);
            row.insert(QStringLiteral("path"), r.path);
            row.insert(QStringLiteral("isDir"), r.isDir);
            row.insert(QStringLiteral("size"), r.size);
            row.insert(QStringLiteral("modified"), qint64(r.modified));
            if (r.created > 0)
                row.insert(QStringLiteral("created"), qint64(r.created));
            // What a script sorting or filtering by kind needs without parsing
            // the name again: the extension (lowercase, without the dot), and
            // what the row is (hidden, offline, on a share, in a program folder).
            if (!r.isDir) {
                const qsizetype dot = r.name.lastIndexOf(QLatin1Char('.'));
                if (dot > 0 && dot + 1 < r.name.size())
                    row.insert(QStringLiteral("ext"), r.name.mid(dot + 1).toLower());
            }
            QJsonArray attrs;
            using ws::EntryFlag::Hidden;
            using ws::EntryFlag::LowPriority;
            using ws::EntryFlag::Offline;
            using ws::EntryFlag::Remote;
            if (r.flags & Hidden)
                attrs.append(QStringLiteral("hidden"));
            if (r.flags & Offline)
                attrs.append(QStringLiteral("offline"));
            if (r.flags & Remote)
                attrs.append(QStringLiteral("remote"));
            if (r.flags & LowPriority)
                attrs.append(QStringLiteral("lowpriority"));
            if (r.emptyFolder)
                attrs.append(QStringLiteral("empty"));
            if (!attrs.isEmpty())
                row.insert(QStringLiteral("attrs"), attrs);
            if (r.line > 0)
                row.insert(QStringLiteral("line"), r.line);
            if (!r.snippet.isEmpty()) {
                QString snippet = r.snippet;
                if (snippet.size() > 200)
                    snippet.truncate(200);
                row.insert(QStringLiteral("snippet"), snippet);
            }
            results.append(row);
        }
        QJsonObject root;
        root.insert(QStringLiteral("ok"), true);
        root.insert(QStringLiteral("completed"), completed && req.finished);
        root.insert(QStringLiteral("total"),
            req.totalMatches >= 0 ? req.totalMatches : qint64(req.rows.size()));
        if (req.elapsedUs > 0)
            root.insert(QStringLiteral("ms"), double(req.elapsedUs) / 1000.0);
        // The engine's own split of that time (NameSearch): the distinct-name
        // pass and the entry pass. Diagnostic — a slow keystroke is then a
        // number to fix, not something to guess about.
        root.insert(QStringLiteral("build_ms"),
            ws::g_lastBuildMs.load(std::memory_order_relaxed));
        root.insert(QStringLiteral("scan_ms"),
            ws::g_lastScanMs.load(std::memory_order_relaxed));
        // --tally: the numbers the type strip would show, so an A/B of the
        // search passes can compare counts instead of trusting them.
        if (req.tally) {
            QJsonArray types;
            for (qint64 count : req.counts.types)
                types.append(count);
            QJsonObject counts;
            counts.insert(QStringLiteral("all"), req.counts.all);
            counts.insert(QStringLiteral("folders"), req.counts.folders);
            counts.insert(QStringLiteral("types"), types);
            root.insert(QStringLiteral("counts"), counts);
        }
        root.insert(QStringLiteral("results"), results);
        out = QJsonDocument(root).toJson(QJsonDocument::Compact) + '\n';
        {
            std::lock_guard lock(req.ctx->mutex);
            req.ctx->response = std::move(out);
            req.ctx->done = true;
        }
        req.ctx->cv.notify_one();
    }
    pumpCliRequests();
}

