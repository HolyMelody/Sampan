// wsab: the search regression and timing gate.
//
//   wsab <indexDir> <queriesFile> <outFile> [limit] [runs]
//
// Loads the snapshot in this process with the crawler off (no rescan, no
// volumes), runs each query in the file in turn and writes what came back:
// the total, the engine's own time, and the paths in rank order. Two runs over
// the same snapshot can then be diffed: a change to the search that moves a
// single row shows up as a diff, and a change that helps shows up in `ms`.
// Runs each query [runs] times (default 3) and keeps the fastest, so a
// background task on the machine does not become a regression.
#include "IndexService.h"
#include "NameSearch.h"
#include "Ntfs.h"
#include "SearchEngine.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTextStream>
#include <QTimer>

#include <cstdio>
#include <functional>

using namespace ws;

namespace {

struct Answer {
    qint64 total = -1;
    double ms = 0;
    QStringList paths;
    bool got = false;
};

QEventLoop* g_waiting = nullptr;
Answer* g_answer = nullptr;

void onResults(quint64, const SearchResults& results, qint64 totalMatches, qint64 elapsedUs)
{
    if (!g_answer)
        return;
    g_answer->total = totalMatches;
    g_answer->ms = double(elapsedUs) / 1000.0;
    g_answer->paths.clear();
    for (const SearchResult& r : results)
        g_answer->paths.append(r.path);
    g_answer->got = true;
    if (g_waiting)
        g_waiting->quit();
}

QStringList readQueries(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    QStringList queries;
    QTextStream in(&file);
    in.setEncoding(QStringConverter::Utf8);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(u'#'))
            continue;
        queries.append(line);
    }
    return queries;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 4) {
        std::fprintf(stderr, "usage: wsab <indexDir> <queriesFile> <outFile> [limit] [runs]\n");
        return 2;
    }
    const QString indexDir = QString::fromLocal8Bit(argv[1]);
    const QString queriesFile = QString::fromLocal8Bit(argv[2]);
    const QString outFile = QString::fromLocal8Bit(argv[3]);
    const int limit = argc > 4 ? QString::fromLatin1(argv[4]).toInt() : 1000;
    const int runs = argc > 5 ? QString::fromLatin1(argv[5]).toInt() : 3;

    IndexService::Options options;
    // What the box does not have either: no rescan, no journals, no volumes.
    // The snapshot is the whole world for this process, so the numbers are the
    // engine's and nothing else's.
    options.rescanOnStartup = false;
    options.indexPrivateBudget = 16ull << 20;
    options.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    options.content.enabled = false;

    IndexService index(indexDir, std::move(options));
    SearchEngine engine(&index, nullptr, nullptr, &app);
    QObject::connect(&engine, &SearchEngine::resultsReady, &app, &onResults);

    index.start();
    QElapsedTimer startup;
    startup.start();
    {
        QEventLoop loop;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, [&] {
            if (index.state() == IndexService::State::Ready)
                loop.quit();
        });
        poll.start(20);
        QTimer::singleShot(120000, &loop, &QEventLoop::quit);
        loop.exec();
    }
    std::fprintf(stderr, "ready in %lld ms, entries %lld\n", static_cast<long long>(startup.elapsed()),
        static_cast<long long>(index.itemCount()));

    QFile out(outFile);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        std::fprintf(stderr, "cannot write %s\n", outFile.toUtf8().constData());
        return 2;
    }
    QTextStream sink(&out);
    sink.setEncoding(QStringConverter::Utf8);

    const QStringList queries = readQueries(queriesFile);
    for (const QString& query : queries) {
        Answer best;
        for (int run = 0; run < runs; ++run) {
            Answer answer;
            QEventLoop loop;
            g_answer = &answer;
            g_waiting = &loop;
            QTimer::singleShot(60000, &loop, &QEventLoop::quit);
            SearchEngine::Request request;
            request.text = query;
            request.scope = Scope::Files;
            request.limit = limit;
            request.rankBy = RankBy::Match;
            engine.submit(std::move(request));
            loop.exec();
            g_waiting = nullptr;
            g_answer = nullptr;
            if (!answer.got)
                break;
            if (!best.got || answer.ms < best.ms)
                best = answer;
        }
        sink << "== " << query << '\n';
        if (!best.got) {
            sink << "#failed\n";
            continue;
        }
        sink << "total " << best.total << '\n';
        sink << "#ms " << QString::number(best.ms, 'f', 2)
             << " build " << QString::number(ws::g_lastBuildMs.load(), 'f', 2)
             << " scan " << QString::number(ws::g_lastScanMs.load(), 'f', 2) << '\n';
        for (const QString& path : best.paths)
            sink << path << '\n';
    }
    sink.flush();
    out.close();
    std::fprintf(stderr, "wrote %s\n", outFile.toUtf8().constData());
    return 0;
}
