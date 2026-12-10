// WinShunLite: file search only. wscore's engine (index, pinyin, filters,
// content search) behind a small Win32 box. See docs or README.lite.md.
#include "LiteApp.h"
#include "LiteSettings.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QThread>

#include <windows.h>

#include <condition_variable>
#include <mutex>
#include <thread>

#include <algorithm>

namespace {

const wchar_t kSingleInstance[] = L"WinShunLite.SingleInstance.v1";
const wchar_t kCliPipe[] = L"\\\\.\\pipe\\WinShunLite";

// One box at a time: a second start hands its query line to nobody and just
// exits (its hotkey belongs to the first instance).
HANDLE singleInstance()
{
    HANDLE mutex = ::CreateMutexW(nullptr, TRUE, kSingleInstance);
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

// WinShunLite --cli <words...> [--content] [--limit N]
// Asks the resident instance (spawning it hidden when none runs) and prints
// one JSON line: {"ok":bool,"completed":bool,"total":n,"results":[...]}.
// One JSON line down the pipe; the resident instance answers with one JSON
// line back. WaitNamedPipe covers "server busy accepting" for a moment.
bool cliExchange(const QByteArray& payload, QByteArray& response, int timeoutMs)
{
    if (!::WaitNamedPipeW(kCliPipe, 60000))
        return false;
    HANDLE pipe = ::CreateFileW(kCliPipe, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const bool sent = ::WriteFile(pipe, payload.constData(),
        static_cast<DWORD>(payload.size()), &written, nullptr) && written == payload.size();
    if (!sent) {
        ::CloseHandle(pipe);
        return false;
    }
    // Read on a helper thread so the wait can time out; the server closes the
    // pipe right after its one answer, so ReadFile normally ends on its own.
    std::mutex m;
    std::condition_variable cv;
    bool got = false;
    std::thread reader([&] {
        char buf[16384];
        QByteArray all;
        for (;;) {
            DWORD n = 0;
            if (!::ReadFile(pipe, buf, sizeof buf, &n, nullptr) || n == 0)
                break;
            all.append(buf, n);
        }
        std::lock_guard lock(m);
        response = std::move(all);
        got = true;
        cv.notify_one();
    });
    reader.detach();
    std::unique_lock lock(m);
    const bool done = cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return got; });
    ::CloseHandle(pipe); // unblocks the reader if we timed out
    return done;
}

int runCli(const QStringList& args)
{
    QString query;
    bool content = false;
    int limit = 100;
    for (int i = 0; i < args.size(); ++i) {
        const QString& a = args.at(i);
        if (a == QLatin1String("--content")) {
            content = true;
        } else if (a == QLatin1String("--limit") && i + 1 < args.size()) {
            limit = args.at(++i).toInt();
        } else if (!a.startsWith(QLatin1Char('-'))) {
            if (!query.isEmpty())
                query += u' ';
            query += a;
        }
    }
    limit = std::clamp(limit, 1, 1000);

    QJsonObject request;
    request.insert(QStringLiteral("text"), query);
    request.insert(QStringLiteral("content"), content);
    request.insert(QStringLiteral("limit"), limit);
    const QByteArray payload = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';

    QByteArray response;
    const int timeoutMs = content ? 310000 : 100000;
    if (cliExchange(payload, response, timeoutMs)) {
        cliOut(response);
        return 0;
    }
    // No resident instance: start one hidden and give its pipe time to come
    // up; the index may still be building — the server queues the request.
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {QStringLiteral("--hide")});
    for (int i = 0; i < 90; ++i) {
        QThread::msleep(500);
        if (cliExchange(payload, response, timeoutMs)) {
            cliOut(response);
            return 0;
        }
    }
    cliErr(QStringLiteral("WinShunLite: no resident instance answered\n"));
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    // Only --help-like text; everything else is the hotkey's business.
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("WinShun"));
    QCoreApplication::setApplicationName(QStringLiteral("WinShunLite"));
    QCoreApplication::setApplicationVersion(QStringLiteral(WINSHUN_VERSION));

    // --cli: headless query for other programs; never the resident instance.
    for (int i = 1; i < argc; ++i) {
        if (QByteArray(argv[i]) == "--cli") {
            QStringList rest;
            for (int j = i + 1; j < argc; ++j)
                rest << QString::fromLocal8Bit(argv[j]);
            return runCli(rest);
        }
    }

    QString query;
    // Resident until asked: the box appears on the hotkey (or --show / a query
    // argument), never on its own — otherwise the first hotkey press would just
    // hide the window that startup opened.
    bool wantShow = false;
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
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
            std::fputs("WinShunLite - file search\n"
                       "  --show     show the box once, then stay resident\n"
                       "  --hide     stay resident without showing\n"
                       "  --cli      query the resident index, JSON on stdout:\n"
                       "               WinShunLite --cli <words...> [--content] [--limit N]\n"
                       "  --version  print the version\n", stdout);
            return 0;
        } else if (!arg.startsWith(QLatin1String("-"))) {
            wantShow = true;
            if (query.isEmpty())
                query = arg;
        }
    }

    const HANDLE instance = singleInstance();
    if (instance == reinterpret_cast<HANDLE>(-1))
        return 0; // already running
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
