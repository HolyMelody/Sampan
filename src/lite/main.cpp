// WinShunLite: file search only. wscore's engine (index, pinyin, filters,
// content search) behind a small Win32 box. See docs or README.lite.md.
#include "LiteApp.h"
#include "LiteSettings.h"

#include <QCoreApplication>
#include <QString>

#include <windows.h>

namespace {

const wchar_t kSingleInstance[] = L"WinShunLite.SingleInstance.v1";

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

} // namespace

int main(int argc, char** argv)
{
    // Only --help-like text; everything else is the hotkey's business.
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("WinShun"));
    QCoreApplication::setApplicationName(QStringLiteral("WinShunLite"));
    QCoreApplication::setApplicationVersion(QStringLiteral(WINSHUN_VERSION));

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
