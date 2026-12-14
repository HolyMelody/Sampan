// WinShunLite: file search only. wscore's engine (index, pinyin, filters,
// content search) behind a small Win32 box. See docs or README.lite.md.
#include "LiteApp.h"
#include "LiteInstance.h"
#include "LiteProbe.h"
#include "LiteSettings.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QString>
#include <QStringList>
#include <QTextStream>
#include <QThread>

#include <windows.h>
#include <sddl.h>

#include <memory>
#include <string>

#include <algorithm>

namespace {

// 探针用的事件派发外壳：队列信号的参数拷贝（几百条结果的路由串）发生在
// Qt 派发里，不在我们自己的窗口过程里，所以这一层也要能计时。
// 关闭时只是每个事件一次布尔判断。
class ProbeApp : public QCoreApplication {
public:
    ProbeApp(int& argc, char** argv) : QCoreApplication(argc, argv) {}

    bool notify(QObject* receiver, QEvent* event) override
    {
        if (!lprobe::on())
            return QCoreApplication::notify(receiver, event);
        const long long start = lprobe::nowUs();
        const bool done = QCoreApplication::notify(receiver, event);
        const long long spent = lprobe::nowUs() - start;
        if (spent >= 5000)
            lprobe::line("event", spent, static_cast<int>(event->type()), false);
        return done;
    }
};

// Both names come from LiteInstance.h: unchanged unless SAMPAN_INSTANCE
// is set, which scopes them so a development build can run beside the
// installed copy.
const std::wstring kSingleInstance = lite_instance::mutexName();
const std::wstring kCliPipe = lite_instance::pipeName();

// Owner-only DACL plus a LOW mandatory-integrity label: without the label,
// a medium-integrity copy cannot open the mutex an elevated copy created
// (and vice versa is fine), so both would think they are alone. With it,
// any integrity level of the same user sees the same mutex.
// A SACL (the mandatory label below) needs SeSecurityPrivilege enabled;
// only an elevated copy has it. Without it the secured mutex creation fails
// and the plain fallback still works — just with a medium label.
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

// Same rule as the CLI pipe: name the user SID, not "OW" — an elevated
// process may own the object as Administrators, whose SID is deny-only in a
// non-elevated token and would lock the normal copy out of its own mutex.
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

SECURITY_ATTRIBUTES* singleInstanceSecurity()
{
    static SECURITY_ATTRIBUTES sa {};
    static PSECURITY_DESCRIPTOR sd = [] {
        PSECURITY_DESCRIPTOR p = nullptr;
        std::wstring who = currentUserSid();
        if (who.empty())
            who = L"OW";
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

// One box at a time: a second start hands its query line to nobody and just
// exits (its hotkey belongs to the first instance).
HANDLE singleInstance()
{
    enableSecurityPrivilege();
    HANDLE mutex = ::CreateMutexW(singleInstanceSecurity(), TRUE, kSingleInstance.c_str());
    if (!mutex) // SACL rights missing: fall back to the default descriptor
        mutex = ::CreateMutexW(nullptr, TRUE, kSingleInstance.c_str());
    if (!mutex)
        return nullptr;
    if (::GetLastError() == ERROR_ALREADY_EXISTS) {
        ::CloseHandle(mutex);
        return reinterpret_cast<HANDLE>(-1); // sentinel: another copy runs
    }
    return mutex;
}

void cliOut(const QByteArray& text)
{
    if (::AttachConsole(ATTACH_PARENT_PROCESS))
        ::SetConsoleOutputCP(CP_UTF8);
    HANDLE out = ::GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == nullptr || out == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    ::WriteFile(out, text.constData(), static_cast<DWORD>(text.size()), &written, nullptr);
}

void cliErr(const QString& text)
{
    if (::AttachConsole(ATTACH_PARENT_PROCESS))
        ::SetConsoleOutputCP(CP_UTF8);
    HANDLE err = ::GetStdHandle(STD_ERROR_HANDLE);
    if (err == nullptr || err == INVALID_HANDLE_VALUE)
        return;
    const QByteArray utf8 = text.toUtf8();
    DWORD written = 0;
    ::WriteFile(err, utf8.constData(), static_cast<DWORD>(utf8.size()), &written, nullptr);
}

// Sampan --cli <words...> [--content] [--limit N]
// Asks the resident instance (spawning it hidden when none runs) and prints
// one JSON line: {"ok":bool,"completed":bool,"total":n,"results":[...]}.
// One JSON line down the pipe; the resident instance answers with one JSON
// line back. Connecting, writing and reading share the caller's deadline.
bool cliExchange(const QByteArray& payload, QByteArray& response, int timeoutMs)
{
    response.clear();
    if (timeoutMs <= 0)
        return false;
    const ULONGLONG deadline = ::GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
    const auto remaining = [&]() -> DWORD {
        const ULONGLONG now = ::GetTickCount64();
        return now < deadline ? static_cast<DWORD>(deadline - now) : 0;
    };
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (;;) {
        if (!remaining())
            return false;
        pipe = ::CreateFileW(kCliPipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (pipe != INVALID_HANDLE_VALUE)
            break;
        if (::GetLastError() != ERROR_PIPE_BUSY)
            return false;
        const DWORD waitMs = remaining();
        // Zero means the server's default timeout to WaitNamedPipe.
        if (!waitMs || !::WaitNamedPipeW(kCliPipe.c_str(), waitMs))
            return false;
    }
    const auto closePipe = qScopeGuard([&] { ::CloseHandle(pipe); });
    HANDLE event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event)
        return false;
    const auto closeEvent = qScopeGuard([&] { ::CloseHandle(event); });
    const auto transfer = [&](const auto& start, DWORD& transferred) -> DWORD {
        if (!remaining())
            return ERROR_TIMEOUT;
        ::ResetEvent(event);
        OVERLAPPED pending {};
        pending.hEvent = event;
        if (start(&pending, &transferred))
            return ERROR_SUCCESS;
        const DWORD error = ::GetLastError();
        if (error != ERROR_IO_PENDING)
            return error;
        const DWORD waitMs = remaining();
        const DWORD waited = waitMs ? ::WaitForSingleObject(event, waitMs) : WAIT_TIMEOUT;
        if (waited == WAIT_OBJECT_0) {
            if (::GetOverlappedResult(pipe, &pending, &transferred, FALSE))
                return ERROR_SUCCESS;
            return ::GetLastError();
        }
        // Cancellation is asynchronous. Keep both OVERLAPPED and its buffer
        // alive until Windows has completed it, including a completion race.
        ::CancelIoEx(pipe, &pending);
        ::GetOverlappedResult(pipe, &pending, &transferred, TRUE);
        return waited == WAIT_TIMEOUT ? ERROR_TIMEOUT : ERROR_GEN_FAILURE;
    };
    for (qsizetype at = 0; at < payload.size();) {
        DWORD written = 0;
        const DWORD size = static_cast<DWORD>(std::min<qsizetype>(payload.size() - at, MAXDWORD));
        const DWORD error = transfer([&](OVERLAPPED* pending, DWORD* count) {
            return ::WriteFile(pipe, payload.constData() + at, size, count, pending);
        }, written);
        if (error != ERROR_SUCCESS || written == 0)
            return false;
        at += written;
    }
    QByteArray all;
    for (;;) {
        char buf[16384];
        DWORD count = 0;
        const DWORD error = transfer([&](OVERLAPPED* pending, DWORD* n) {
            return ::ReadFile(pipe, buf, sizeof buf, n, pending);
        }, count);
        if (error != ERROR_SUCCESS)
            return false;
        if (count == 0)
            return false;
        all.append(buf, count);
        const qsizetype end = all.indexOf('\n');
        if (end >= 0) {
            response = all.left(end + 1);
            return true;
        }
    }
}

// Asks the resident instance (which may be running elevated, where a posted
// WM_APP is dropped by UIPI) to show its box: write the request and hang up. No
// answer is read — a launcher must never be able to wait on a busy box, and the
// server's reply would only confirm what the user can already see.
bool askShow()
{
    if (!::WaitNamedPipeW(kCliPipe.c_str(), 600))
        return false;
    HANDLE pipe = ::CreateFileW(kCliPipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE)
        return false;
    // One JSON line, newline included: the server reads until it has a line and
    // treats a payload without one as "still arriving".
    const QByteArray payload = QByteArrayLiteral("{\"show\":true}\n");
    DWORD written = 0;
    const bool sent = ::WriteFile(pipe, payload.constData(),
        static_cast<DWORD>(payload.size()), &written, nullptr) && written == payload.size();
    ::CloseHandle(pipe);
    return sent;
}

// The flags both --cli and --batch take, parsed once. --fields is served here
// rather than by the instance: the answer is already JSON, and a caller that
// wants three columns should not pay for the rest of the bytes.
struct CliOptions {
    QString query;
    bool content = false;
    bool regex = false;
    bool tally = false; // count the type chips too, as the box does while typing
    int chip = -1; // the type strip: -1 不限, -2 文件夹, 0.. kinds
    int limit = 100;
    // --fg: ask as the box does, ahead of any script's request (a diagnostic,
    // for timing a keystroke while a --batch runs). Default: give way to typing.
    bool foreground = false;
    QStringList fields; // empty: everything the instance sends
};

CliOptions parseCli(const QStringList& args)
{
    CliOptions options;
    for (int i = 0; i < args.size(); ++i) {
        const QString& a = args.at(i);
        if (a == QLatin1String("--content")) {
            options.content = true;
        } else if (a == QLatin1String("--fg")) {
            options.foreground = true;
        } else if (a == QLatin1String("--tally")) {
            options.tally = true;
        } else if (a == QLatin1String("--regex")) {
            options.regex = true; // every word is a regular expression, as Ctrl+R
        } else if (a == QLatin1String("--chip") && i + 1 < args.size()) {
            options.chip = args.at(++i).toInt(); // what a click on the type strip does
        } else if (a == QLatin1String("--limit") && i + 1 < args.size()) {
            options.limit = args.at(++i).toInt();
        } else if (a == QLatin1String("--fields") && i + 1 < args.size()) {
            options.fields = args.at(++i).split(QLatin1Char(','), Qt::SkipEmptyParts);
            for (QString& f : options.fields)
                f = f.trimmed();
        } else if (!a.startsWith(QLatin1Char('-'))) {
            if (!options.query.isEmpty())
                options.query += u' ';
            options.query += a;
        }
    }
    options.limit = std::clamp(options.limit, 1, 1000);
    return options;
}

QByteArray requestOf(const CliOptions& options, const QString& text)
{
    QJsonObject request;
    request.insert(QStringLiteral("text"), text);
    request.insert(QStringLiteral("content"), options.content);
    request.insert(QStringLiteral("regex"), options.regex);
    request.insert(QStringLiteral("tally"), options.tally);
    request.insert(QStringLiteral("chip"), options.chip);
    request.insert(QStringLiteral("limit"), options.limit);
    if (options.foreground)
        request.insert(QStringLiteral("fg"), true);
    return QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
}

// --fields: keep only the named keys. `results` is a list, so each of its
// objects is trimmed the same way; the envelope keys a caller needs to know
// what it got (ok, completed, total, ms, build_ms, scan_ms, error) stay.
void pruneFields(QByteArray& line, const QStringList& fields)
{
    if (fields.isEmpty())
        return;
    while (!line.isEmpty() && (line.endsWith('\n') || line.endsWith('\r')))
        line.chop(1);
    const QJsonDocument document = QJsonDocument::fromJson(line);
    if (!document.isObject())
        return;
    static const QStringList keep {QStringLiteral("ok"), QStringLiteral("completed"), QStringLiteral("total"),
        QStringLiteral("ms"), QStringLiteral("build_ms"), QStringLiteral("scan_ms"), QStringLiteral("error")};
    QJsonObject out;
    const QJsonObject in = document.object();
    for (const QString& key : keep) {
        if (in.contains(key))
            out.insert(key, in.value(key));
    }
    for (const QString& field : fields) {
        if (in.contains(field))
            out.insert(field, in.value(field));
    }
    if (in.value(QStringLiteral("results")).isArray()) {
        QJsonArray trimmed;
        for (const QJsonValue& value : in.value(QStringLiteral("results")).toArray()) {
            if (!value.isObject())
                continue;
            const QJsonObject row = value.toObject();
            QJsonObject kept;
            for (const QString& field : fields) {
                if (row.contains(field))
                    kept.insert(field, row.value(field));
            }
            trimmed.append(kept);
        }
        out.insert(QStringLiteral("results"), trimmed);
    }
    line = QJsonDocument(out).toJson(QJsonDocument::Compact);
}

// Starts a resident instance and waits for its pipe: used by --cli and --batch
// when nothing answers, the index may still be building (the server queues).
bool spawnAndWait(const QByteArray& payload, QByteArray& response, int timeoutMs)
{
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {QStringLiteral("--hide")});
    for (int i = 0; i < 90; ++i) {
        QThread::msleep(500);
        if (cliExchange(payload, response, timeoutMs))
            return true;
    }
    return false;
}

int runCli(const QStringList& args)
{
    const CliOptions options = parseCli(args);
    const QByteArray payload = requestOf(options, options.query);

    QByteArray response;
    const int timeoutMs = options.content ? 310000 : 100000;
    if (!cliExchange(payload, response, timeoutMs)) {
        // No resident instance: start one hidden and give its pipe time to come
        // up; the index may still be building — the server queues the request.
        if (!spawnAndWait(payload, response, timeoutMs)) {
            cliErr(QStringLiteral("Sampan: no resident instance answered\n"));
            return 2;
        }
    }
    pruneFields(response, options.fields);
    cliOut(response);
    return 0;
}

// --batch: one process answers many queries, one JSON line each, in order.
// The process start (~100 ms) and the pipe handshake are what make a loop of
// twenty --cli calls feel slow; here both are paid once. Requests are handed
// over one at a time on purpose: the instance answers queries from one thread,
// so pipelining them would only queue in the pipe.
int runBatch(const QStringList& args)
{
    const CliOptions options = parseCli(args);
    QTextStream in(stdin);
    in.setEncoding(QStringConverter::Utf8);
    const int timeoutMs = options.content ? 310000 : 100000;
    bool spawned = false;
    std::size_t done = 0;
    std::size_t failed = 0;
    while (!in.atEnd()) {
        QString line = in.readLine();
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const QByteArray payload = requestOf(options, line);
        QByteArray response;
        if (!cliExchange(payload, response, timeoutMs)) {
            // The instance may have been quit between lines, or may not exist
            // yet: spawn once, and only once, for the whole batch.
            if (!spawned && spawnAndWait(payload, response, timeoutMs)) {
                spawned = true;
            } else {
                response = QByteArrayLiteral("{\"ok\":false,\"error\":\"no instance\"}");
            }
        }
        if (response.contains("\"ok\":true"))
            ++done;
        else
            ++failed;
        pruneFields(response, options.fields);
        while (!response.isEmpty() && (response.endsWith('\n') || response.endsWith('\r')))
            response.chop(1);
        response += '\n';
        cliOut(response);
    }
    if (done + failed > 0)
        cliErr(QStringLiteral("Sampan: batch %1 answered, %2 failed\n")
                   .arg(static_cast<qulonglong>(done))
                   .arg(static_cast<qulonglong>(failed)));
    return failed > 0 && done == 0 ? 2 : 0;
}

// --status / --quit: the two things a tray icon with a broken context menu
// cannot answer. Both are one request to the resident instance, which is the
// only process that knows the index; with no instance running the answer is
// still a well-formed JSON line, so a caller can always parse it.
int runControl(const char* request, int timeoutMs)
{
    QByteArray response;
    if (cliExchange(QByteArray(request) + '\n', response, timeoutMs)) {
        cliOut(response);
        return QJsonDocument::fromJson(response).object().value(QStringLiteral("ok")).toBool() ? 0 : 1;
    }
    cliOut(QByteArrayLiteral("{\"ok\":false,\"running\":false,\"error\":\"no instance\"}\n"));
    return 3;
}

} // namespace

int main(int argc, char** argv)
{
    // Per-monitor v2 DPI awareness, asked for before any window exists. Without
    // it Windows takes the box for a 96-DPI program: it is drawn at 720x600 and
    // then stretched 1.5x on a 150% screen (soft glyphs, hairline borders gone),
    // and every mouse position comes back in virtual pixels. The fallbacks cover
    // builds of Windows older than 10 1703.
    if (HMODULE user32 = ::GetModuleHandleW(L"user32.dll")) {
        using SetCtx = BOOL(WINAPI*)(HANDLE);
        if (auto setCtx = reinterpret_cast<SetCtx>(
                ::GetProcAddress(user32, "SetProcessDpiAwarenessContext"))) {
            // -4: PER_MONITOR_AWARE_V2, -3: PER_MONITOR_AWARE
            if (!setCtx(reinterpret_cast<HANDLE>(-4)))
                setCtx(reinterpret_cast<HANDLE>(-3));
        }
    }
    // Only --help-like text; everything else is the hotkey's business.
    ProbeApp app(argc, argv);    QCoreApplication::setOrganizationName(QStringLiteral("WinShun"));
    QCoreApplication::setApplicationName(QStringLiteral("Sampan"));
    QCoreApplication::setApplicationVersion(QStringLiteral(WINSHUN_VERSION));
    // Qt decodes the Windows command line as UTF-16. Decoding argv through
    // the active ANSI code page loses characters such as emoji in search terms.
    const QStringList arguments = QCoreApplication::arguments();

    // --cli: headless query for other programs; never the resident instance.
    for (int i = 1; i < arguments.size(); ++i) {
        if (arguments[i] == QLatin1String("--cli")) {
            QStringList rest;
            for (int j = i + 1; j < arguments.size(); ++j)
                rest << arguments[j];
            return runCli(rest);
        }
        if (arguments[i] == QLatin1String("--batch")) {
            QStringList rest;
            for (int j = i + 1; j < arguments.size(); ++j)
                rest << arguments[j];
            return runBatch(rest);
        }
    }

    // --status / --quit: answered before anything else, and before the single
    // instance check — they are requests to the instance that is already there.
    for (int i = 1; i < arguments.size(); ++i) {
        if (arguments[i] == QLatin1String("--status"))
            return runControl("{\"status\":true}", 3000);
        if (arguments[i] == QLatin1String("--quit")) {
            const bool waitSave = arguments.contains(QStringLiteral("--wait-save"));
            return waitSave ? runControl("{\"quit\":true,\"wait_save\":true}", 310000)
                            : runControl("{\"quit\":true}", 8000);
        }
    }

    QString query;
    // Resident until asked: the box appears on the hotkey (or --show / a query
    // argument), never on its own — otherwise the first hotkey press would just
    // hide the window that startup opened. A launch with no arguments at all is
    // a double-click, though, and a double-click that shows nothing is
    // indistinguishable from an exe that does not start: that one shows.
    bool wantShow = arguments.size() <= 1;
    for (int i = 1; i < arguments.size(); ++i) {
        const QString arg = arguments[i];
        if (arg == QLatin1String("--show"))
            wantShow = true;
        else if (arg == QLatin1String("--hide"))
            wantShow = false;
        else if (arg == QLatin1String("--version")) {
            QCoreApplication::exit(0);
            std::fputs(WINSHUN_VERSION "\n", stdout);
            return 0;
        } else if (arg == QLatin1String("--help") || arg == QLatin1String("-h")) {
            QCoreApplication::exit(0);
            std::fputs("飞舟 Sampan - file search\n"
                       "  --show     show the box once, then stay resident\n"
                       "  --hide     stay resident without showing\n"
                       "  --cli      query the resident index, JSON on stdout:\n"
                       "               Sampan --cli <words...> [--content] [--limit N]\n"
                       "               [--regex] [--tally] [--fg] [--chip N] [--fields a,b]\n"
                       "  --batch    many queries in one process: one query per line on\n"
                       "             stdin, one JSON line each on stdout (same flags as\n"
                       "             --cli). The pipe and process start are paid once.\n"
                       "  --status   is it running? JSON: running, version, entries, ready\n"
                       "  --quit     request exit (save may still be pending)\n"
                       "             --wait-save waits for saving and reports failure\n"
                       "  --version  print the version\n", stdout);
            return 0;
        } else if (!arg.startsWith(QLatin1String("-"))) {
            wantShow = true;
            if (query.isEmpty())
                query = arg;
        }
    }

    const HANDLE instance = singleInstance();
    if (instance == reinterpret_cast<HANDLE>(-1)) {
        // Already resident: a second launch is a launcher, not a no-op.
        // The pipe first — it crosses integrity levels, so it also reaches an
        // instance started by the logon task (elevated). A posted WM_APP would
        // be dropped by UIPI in that case; it stays as the fallback for a build
        // too old to know the show request.
        ::AllowSetForegroundWindow(ASFW_ANY);
        // The resident may be in the middle of loading or scanning, and a pipe
        // accept that is one moment late looks exactly like a dead instance:
        // ask again a few times before deciding it is not answering.
        bool asked = false;
        for (int attempt = 0; attempt < 4 && !asked; ++attempt) {
            if (attempt)
                QThread::msleep(400);
            asked = askShow();
        }
        if (!asked) {
            if (HWND frame = ::FindWindowW(lite_instance::kFrameClass, nullptr))
                ::PostMessageW(frame, WM_APP + 1, 1 /* from a launcher */, 0);
            // Neither the pipe nor a posted message got through: the resident is
            // loading, scanning, or wedged. Exit quietly — a modal "already
            // running, end it?" box here blocks every scripted start (and, with
            // several starting at once, the desktop), and the usual answer is
            // the one thing a launcher must not do behind the user's back.
        }
        return 0;
    }
    if (!instance)
        return 1;

    LiteSettings settings{QString()};
    LiteApp lite(settings);
    if (!lite.start())
        return 1;
    if (wantShow)
        lite.openQuery(query);

    return QCoreApplication::exec();
}

