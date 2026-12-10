// liteprobe: headless check that the wscore engine answers a content search
// with the same options LiteApp uses. Usage: liteprobe <indexDir> <query> [seconds]
#include "IndexService.h"
#include "Ntfs.h"
#include "SearchEngine.h"

#include <QCoreApplication>
#include <QTimer>

#include <cstdio>

using namespace ws;

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QString indexDir = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("D:/Book/_tmp/litehome/index");
    const QString query = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QStringLiteral("winshun");
    const int runSeconds = argc > 3 ? QString::fromLatin1(argv[3]).toInt() : 60;

    IndexService::Options options;
    options.rescanOnStartup = argc > 4 && QString::fromLatin1(argv[4]) == QLatin1String("rescan");
    options.indexPrivateBudget = 16ull << 20;
    options.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    options.content.enabled = false;

    IndexService index(indexDir, std::move(options));
    SearchEngine engine(&index, nullptr, nullptr, &app);

    QObject::connect(&engine, &SearchEngine::contentResults,
        [](quint64, const SearchResults& r) { std::printf("contentResults n=%d\n", r.size()); std::fflush(stdout); });
    QObject::connect(&engine, &SearchEngine::contentProgress,
        [](quint64, int s, int t, bool f) { std::printf("progress %d/%d fin=%d\n", s, t, int(f)); std::fflush(stdout); });
    QObject::connect(&engine, &SearchEngine::resultsReady,
        [](quint64, const SearchResults& r, qint64, qint64) { std::printf("resultsReady n=%d\n", r.size()); std::fflush(stdout); });
    QObject::connect(&index, &IndexService::stateChanged, [&] {
        std::printf("index state=%d items=%lld\n", int(index.state()), qint64(index.itemCount())); std::fflush(stdout);
    });

    index.start();

    auto* submitTimer = new QTimer(&app);
    QObject::connect(submitTimer, &QTimer::timeout, [&] {
        if (index.state() != IndexService::State::Ready)
            return;
        submitTimer->stop();
        SearchEngine::Request request;
        request.text = query;
        request.scope = Scope::Content;
        request.limit = 50;
        request.rankBy = RankBy::Match;
        request.contentExtensions = {QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("cpp"),
            QStringLiteral("h"), QStringLiteral("json"), QStringLiteral("md")};
        request.contentDocuments = true;
        request.contentThreads = 4;
        request.maxContentResults = 50;
        engine.submit(std::move(request));
        std::printf("submitted\n");
        std::fflush(stdout);
    });
    submitTimer->start(500);

    QTimer::singleShot(runSeconds * 1000, &app, &QCoreApplication::quit);
    return app.exec();
}
