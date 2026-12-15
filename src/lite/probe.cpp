// liteprobe: headless checks that need no window.
//
//   liteprobe --parse <query>...   what the box makes of each query
//   liteprobe <indexDir> <query> [seconds] [rescan]
//                                  a content search, with LiteApp's options
#include "IndexService.h"
#include "LiteQuery.h"
#include "Ntfs.h"
#include "SearchEngine.h"

#include <QCoreApplication>
#include <QTimer>

#include <cstdio>

using namespace ws;

// The query as the box reads it: what is left to search for, and the kinds of
// file the last word narrowed it to. Run before the engine ever sees the text,
// so it needs no index.
static int parseMain(int argc, char** argv)
{
    for (int i = 2; i < argc; ++i) {
        const QString query = QCoreApplication::arguments().at(i);
        const std::optional<TypeSuffix> typed = splitTypeWords(query);
        if (!typed) {
            std::printf("%-28s text=\"%s\" kinds=none\n", argv[i], query.toUtf8().constData());
            continue;
        }
        const QByteArray text = typed->text.toUtf8();
        std::printf("%-28s text=\"%s\" label=\"%s\" n=%lld keyword=%d chinese=%d\n", argv[i],
            text.constData(), typed->label.toUtf8().constData(), qint64(typed->extensions.size()),
            int(typed->keyword), int(typed->chinese));
    }
    std::fflush(stdout);
    return 0;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc > 2 && QByteArray(argv[1]) == "--parse")
        return parseMain(argc, argv);
    const QString indexDir = argc > 1 ? QCoreApplication::arguments().at(1) : QStringLiteral("D:/Book/_tmp/litehome/index");
    const QString query = argc > 2 ? QCoreApplication::arguments().at(2) : QStringLiteral("winshun");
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
