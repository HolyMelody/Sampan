#include "LiteApp.h"
#include "LiteInstance.h"
#include "LiteProbe.h"


#include "Ntfs.h"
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

// The "/type" suffix ("dongj/pdf"): kinds of file a query is narrowed to,
// the same groups WinShun's 文件类型 strip offers, as name + keyword +
// extensions. A part after the slash that is a type's name or keyword takes
// its whole extension list; one that is a known extension (or looks like
// one: 3+ letters/digits) is taken as that extension itself.
struct LiteFileType {
    const wchar_t* name;
    const char* keyword;
    const char* extensions;
};
const LiteFileType kLiteFileTypes[] = {
    {L"文档",   "documents", "doc docx docm dot dotx rtf odt wps wpd txt md pdf xls xlsx xlsm xlsb csv ods et ppt pptx pptm pps ppsx odp dps vsd vsdx one pages numbers key"},
    {L"图片",   "pictures",  "jpg jpeg jfif png gif bmp webp heic heif avif tif tiff ico svg psd ai raw cr2 cr3 nef arw dng orf rw2"},
    {L"视频",   "videos",    "mp4 mkv avi mov wmv flv webm m4v mpg mpeg ts m2ts 3gp rm rmvb vob"},
    {L"音频",   "audio",     "mp3 wav flac aac m4a ogg opus wma ape aiff alac mid midi amr"},
    {L"压缩包", "archives",  "zip rar 7z tar gz tgz bz2 xz zst iso cab lzh arj"},
    {L"程序",   "programs",  "exe msi msix appx bat cmd ps1 vbs com lnk"},
    {L"电子书", "ebooks",    "epub mobi azw azw3 fb2 djvu chm cbz cbr"},
    {L"代码",   "code",      "c h cpp hpp cc cxx cs java kt py js mjs ts jsx tsx go rs swift rb php lua html htm css scss json xml yaml yml toml ini sql sh ps1 qml vue"},
};

const QSet<QString>& knownTypeExtensions()
{
    static const QSet<QString> set = [] {
        QSet<QString> out;
        for (const LiteFileType& t : kLiteFileTypes)
            for (const QString& e : QString::fromLatin1(t.extensions).split(u' ', Qt::SkipEmptyParts))
                out.insert(e);
        return out;
    }();
    return set;
}

bool plausibleExtension(const QString& word)
{
    // Letters and digits only; short ones must be on the list above ("or" in
    // "and/or" is no extension), longer ones are taken as asked ("/foobar").
    if (word.isEmpty() || word.size() > 10)
        return false;
    for (const QChar c : word) {
        // ASCII only: extensions are latin; a CJK word after "/" is a name,
        // not a type ("搜索/文件管理" stays literal).
        if (c.unicode() >= 128 || !c.isLetterOrNumber())
            return false;
    }
    return word.size() >= 3 || knownTypeExtensions().contains(word);
}

// "dongj/pdf" -> names "dongj", extensions {pdf}. The slash must not be part
// of a path (what precedes it holds no ':' or '\'), and every comma-part
// after it must name a type or an extension; else the query is literal.
struct TypeSuffix {
    QString text;
    QStringList extensions;
    QString label;
};

std::optional<TypeSuffix> splitTypeSuffix(const QString& query)
{
    const int slash = query.lastIndexOf(u'/');
    if (slash < 0)
        return std::nullopt;
    const QString prefix = query.left(slash);
    if (prefix.contains(u':') || prefix.contains(u'\\'))
        return std::nullopt; // a path, not "name/type"
    QString suffix = query.mid(slash + 1).trimmed();
    if (suffix.isEmpty())
        return std::nullopt;
    TypeSuffix out;
    out.text = prefix.trimmed();
    QStringList labels;
    for (const QString& raw : suffix.split(QRegularExpression(QStringLiteral("[,，、;；]+")), Qt::SkipEmptyParts)) {
        const QString part = raw.trimmed();
        if (part.isEmpty())
            continue;
        const QString lower = part.toLower();
        const LiteFileType* type = nullptr;
        for (const LiteFileType& t : kLiteFileTypes) {
            if (lower == QString::fromLatin1(t.keyword) || part == QString::fromWCharArray(t.name)) {
                type = &t;
                break;
            }
        }
        if (type) {
            const QStringList exts = QString::fromLatin1(type->extensions).split(u' ', Qt::SkipEmptyParts);
            for (const QString& e : exts) {
                if (!out.extensions.contains(e))
                    out.extensions.append(e);
            }
            labels.append(part == QString::fromWCharArray(type->name) ? part : QString::fromWCharArray(type->name));
            continue;
        }
        QString ext = lower;
        while (ext.startsWith(u'.'))
            ext.remove(0, 1);
        if (!plausibleExtension(ext))
            return std::nullopt; // not a type: the "/" was just a character
        if (!out.extensions.contains(ext))
            out.extensions.append(ext);
        labels.append(ext);
    }
    if (out.extensions.isEmpty())
        return std::nullopt;
    out.label = labels.join(u',');
    return out;
}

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

} // namespace

LiteApp::LiteApp(LiteSettings& settings, QObject* parent)
    : QObject(parent)
    , m_settings(settings)
{
}

LiteApp::~LiteApp()
{
    m_cliAlive.store(false);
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

    const QString indexDir = m_settings.indexDir();
    QDir().mkpath(indexDir);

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
    m_window->onQuit = [] { QCoreApplication::quit(); };
    // No cancel on hide: a content scan takes minutes, and hiding the box must
    // not kill it — the rows are there when the box comes back.
    m_window->setHotkey(m_settings.hotkey());
    m_window->setModeBadge({});
    applySort();
    updateStatus();
    startCliServer();

    m_index->start();
    startHangWatchdog();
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
            // Dead for a full minute: the process is a zombie — hotkey, tray
            // and pipe all ride the dead UI thread. Reborn is better than
            // waiting for the user to notice and kill it by hand.
            if (!restarted && ::GetTickCount() - hungSince > 60000) {
                restarted = true;
                restartSelf();
            }
        }
    });
}

void LiteApp::writeHangDump()
{
    const QString path = QDir::tempPath() + QStringLiteral("/winshunlite_hang_%1.dmp")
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
    m_contentMode = on;
    updateBadge();
    resubmit();
}

void LiteApp::updateBadge()
{
    if (!m_window)
        return;
    QString badge = m_contentMode ? QStringLiteral("内容") : QString();
    if (!m_typeLabel.isEmpty())
        badge += badge.isEmpty() ? m_typeLabel : QStringLiteral("·") + m_typeLabel;
    m_window->setModeBadge(badge);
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
    lprobe::Scope probe("doSubmitSearch", text.size());
    // "dongj/pdf": names for "dongj", only .pdf files (splitTypeSuffix).
    const std::optional<TypeSuffix> typed = splitTypeSuffix(text);
    const QString words = typed ? typed->text : text;
    if (typed && typed->label != m_typeLabel) {
        m_typeLabel = typed->label;
        updateBadge();
    } else if (!typed && !m_typeLabel.isEmpty()) {
        m_typeLabel.clear();
        updateBadge();
    }
    SearchEngine::Request request;
    request.text = words;
    request.scope = m_contentMode ? Scope::Content : Scope::Files;
    request.limit = 300;
    const SortMode& sort = kSortModes[m_sortMode];
    request.order = sort.order;
    request.rankBy = sort.rankBy;
    request.fuzzyMode = fuzzyModeFromName(m_settings.fuzzyMode());
    request.preferredTypes = kPreferredTypes;
    if (typed) {
        if (m_contentMode)
            request.contentTypes = typed->extensions;
        else
            request.extensions = typed->extensions;
    }
    if (words.isEmpty()) {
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
    Q_UNUSED(total);
    if (m_cliActive && id == m_cliActive->requestId && !m_cliActive->content) {
        m_cliActive->rows = results;
        m_cliActive->finished = true;
        finishCliRequest(true);
        return;
    }
    if (id != m_requestId || m_contentMode)
        return;
    m_window->setNameResults(results);
    m_window->setStatus(QStringLiteral("%1 个结果 · %2 ms")
        .arg(results.size()).arg(elapsedUs / 1000));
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
}

void LiteApp::onIndexStateChanged()
{
    updateStatus();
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
    }, [this](INT_PTR err) {
        if (err == 0)
            m_window->hide();
        else
            actionFailed(QStringLiteral("打开"), err);
    });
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
// WinShunLite --cli talks to the resident instance over a named pipe, so an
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
    CliRequest req;
    req.ctx = ctx;
    req.text = obj.value(QStringLiteral("text")).toString();
    req.content = obj.value(QStringLiteral("content")).toBool();
    req.limit = std::clamp(obj.value(QStringLiteral("limit")).toInt(100), 1, 1000);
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
    // The same request the box builds, minus its window state; the "/type"
    // suffix works here too.
    const std::optional<TypeSuffix> typed = splitTypeSuffix(req.text);
    SearchEngine::Request request;
    request.text = typed ? typed->text : req.text;
    request.scope = req.content ? Scope::Content : Scope::Files;
    request.limit = req.content ? std::min(req.limit * 4, 1000) : req.limit;
    const SortMode& sort = kSortModes[m_sortMode];
    request.order = sort.order;
    request.rankBy = sort.rankBy;
    request.fuzzyMode = fuzzyModeFromName(m_settings.fuzzyMode());
    request.preferredTypes = kPreferredTypes;
    if (typed) {
        if (req.content)
            request.contentTypes = typed->extensions;
        else
            request.extensions = typed->extensions;
    }
    if (request.text.isEmpty() && !req.content) {
        request.startList = StartList::Modified;
        request.limit = std::min(req.limit, 200);
    }
    if (req.content) {
        request.contentExtensions = kContentExtensions;
        request.contentDocuments = true;
        request.contentThreads = 4;
        request.maxContentResults = req.limit;
    }
    req.requestId = m_engine->submit(std::move(request));
    m_cliActive = std::move(req);
    m_cliTimeout.setSingleShot(true);
    m_cliTimeout.start(m_cliActive->content ? 300000 : 90000);
}

void LiteApp::finishCliRequest(bool completed)
{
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
        root.insert(QStringLiteral("total"), qint64(req.rows.size()));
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

