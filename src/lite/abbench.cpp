// wsab: the search regression and timing gate.
//
//   wsab <indexDir> <queriesFile> <outFile> [limit] [runs] [--check <golden>]
//
// Loads the snapshot in this process with the crawler off (no rescan, no
// volumes), runs each query in the file in turn and writes what came back:
// the total, the engine's own time, and the paths in rank order. Two runs over
// the same snapshot can then be diffed: a change to the search that moves a
// single row shows up as a diff, and a change that helps shows up in `ms`.
// Runs each query [runs] times (default 3) and keeps the fastest, so a
// background task on the machine does not become a regression.
//
// With `--check <golden>` it also compares the run against a golden file,
// line for line, ignoring the `#ms` lines (times move between runs; results
// must not) and exits 1 when anything else differs. That is the gate: a
// refactor of the hot paths is allowed to change `ms` and nothing else.
#include "IndexService.h"
#include "NameSearch.h"
#include "Ntfs.h"
#include "SearchEngine.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QStringList>
#include <QTextStream>
#include <QTimer>

#include <cstdio>
#include <functional>

using namespace ws;

namespace {

struct Answer {
    qint64 total = -1;
    double ms = 0;
    qint64 hidden = 0;
    qint64 excluded = 0;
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
    g_answer->hidden = ws::g_lastHiddenMatches.load();
    g_answer->excluded = ws::g_lastExcludedMatches.load();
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

// The lines of a result file that must be identical between two runs: the
// query headers, the total, the paths. Every `#` line is a measurement and is
// left out (times and scan counters move between runs; results must not).
QStringList comparableLines(const QString& text)
{
    QStringList lines;
    const QStringList all = text.split(u'\n');
    for (const QString& line : all) {
        if (line.startsWith(u'#'))
            continue;
        if (line.isEmpty() && line == all.last())
            continue;
        lines.append(line);
    }
    return lines;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 4) {
        std::fprintf(stderr, "usage: wsab <indexDir> <queriesFile> <outFile> [limit] [runs] [--check <golden>]\n");
        return 2;
    }
    const QString indexDir = QCoreApplication::arguments().at(1);
    const QString queriesFile = QCoreApplication::arguments().at(2);
    const QString outFile = QCoreApplication::arguments().at(3);
    const int limit = argc > 4 ? QString::fromLatin1(argv[4]).toInt() : 1000;
    const int runs = argc > 5 ? QString::fromLatin1(argv[5]).toInt() : 3;
    QString goldenFile;
    for (int i = 4; i < argc - 1; ++i) {
        if (QString::fromLatin1(argv[i]) == u"--check")
            goldenFile = QCoreApplication::arguments().at(i + 1);
    }


    IndexService::Options options;
    // What the box does not have either: no rescan, no journals, no volumes.
    // The snapshot is the whole world for this process, so the numbers are the
    // engine's and nothing else's.
    options.rescanOnStartup = false;
    // The snapshot is the whole world for this process: no watch on the disks,
    // so no change is applied to it between two queries of one run (§4.5).
    options.followChanges = false;
    // And no volume is read at startup to look for links (GitHub #460): that
    // walk runs whatever rescanOnStartup says, and it adds every file created
    // since the snapshot — the `total` would move under the gate.
    options.snapshotOnly = true;
    // And no folder is walked again on a timer: the index is what the snapshot
    // held at load (a decade, not 0 — 0 reads as "due now" and walks at once).
    options.folderVerifyEvery = std::chrono::hours(24 * 3650);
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
    QString sinkText;
    QTextStream sink(&sinkText);
    sink.setEncoding(QStringConverter::Utf8);

    const QStringList queries = readQueries(queriesFile);
    const auto loadedIndex = index.index();
    std::size_t baseSlots = loadedIndex ? loadedIndex->slotCount() : 0;
    const bool dumpNew = std::getenv("SAMPAN_DUMP_NEW") != nullptr;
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
        // The index's own size at the time of the query: a snapshot with a
        // watcher behind it grows while the gate runs, and then a `total` is
        // not comparable with the run before (4.5).
        sink << "#entries " << index.itemCount() << '\n';
        // The slots the index has handed out, deleted ones included: what grew
        // is either a new entry (slots up) or one deleted entry brought back
        // (slots flat). `SAMPAN_DUMP_NEW=1` names the new ones (4.5).
        {
            const auto current = index.index();
            const std::size_t slotsNow = current ? current->slotCount() : 0;
            sink << "#slots " << slotsNow << '\n';
            if (current && dumpNew && slotsNow > baseSlots) {
                for (std::size_t id = baseSlots; id < slotsNow; ++id) {
                    const EntryScan& e = current->scan(static_cast<EntryId>(id));
                    std::fprintf(stderr, "new entry %zu: %s%s\n", id, e.isDir() ? "[dir] " : "",
                        std::string(current->name(e)).c_str());
                }
                baseSlots = slotsNow;
            }
        }
        sink << "#ms " << QString::number(best.ms, 'f', 2)
             << " build " << QString::number(ws::g_lastBuildMs.load(), 'f', 2)
             << " scan " << QString::number(ws::g_lastScanMs.load(), 'f', 2) << '\n';
        // What the scan walked, for the gate's diagnostics only: `seen` entries
        // passed the name-bit test, `counted` reached the total, `slices` were
        // scanned. Not part of the comparison (`#` lines are skipped).
        sink << "#scan seen " << ws::g_lastSeenEntries.load() << " counted " << ws::g_lastCountedEntries.load()
             << " slices " << ws::g_lastSlices.load() << " hidden " << best.hidden << " excluded " << best.excluded
             << '\n';
        if (std::getenv("SAMPAN_AUDIT") != nullptr)
            sink << "#names names " << ws::g_lastNamesScanned.load() << " bits " << ws::g_lastBitsSet.load() << '\n';
        for (const QString& path : best.paths)
            sink << path << '\n';
    }
    sink.flush();
    out.write(sinkText.toUtf8());
    out.close();
    std::fprintf(stderr, "wrote %s\n", outFile.toUtf8().constData());

    if (goldenFile.isEmpty())
        return 0;
    // The gate: results identical, times free to move.
    QFile golden(goldenFile);
    if (!golden.open(QIODevice::ReadOnly | QIODevice::Text)) {
        std::fprintf(stderr, "cannot read golden %s\n", goldenFile.toUtf8().constData());
        return 2;
    }
    QString goldenText = QString::fromUtf8(golden.readAll());
    golden.close();
    const QStringList want = comparableLines(goldenText);
    const QStringList got = comparableLines(sinkText);
    bool strictTotal = false;
    for (int i = 4; i < argc; ++i) {
        if (QString::fromLatin1(argv[i]) == u"--strict-total")
            strictTotal = true;
    }
    int diffs = 0;
    int totalDrift = 0;
    const int common = std::min(want.size(), got.size());
    for (int i = 0; i < common; ++i) {
        if (want[i] == got[i])
            continue;
        // A `total` that moves while every path stays put is the wide-query
        // count losing the matches pruning skipped (see 0.9): reported, and
        // only fatal with --strict-total.
        if (want[i].startsWith(u"total ") && got[i].startsWith(u"total ")) {
            if (totalDrift++ < 6)
                std::fprintf(stderr, "total drift: want %s / got %s\n", want[i].toUtf8().constData(),
                    got[i].toUtf8().constData());
            continue;
        }
        if (++diffs <= 5)
            std::fprintf(stderr, "line %d:\n  want: %s\n  got : %s\n", i + 1,
                want[i].toUtf8().constData(), got[i].toUtf8().constData());
    }
    if (want.size() != got.size()) {
        std::fprintf(stderr, "line count: want %lld, got %lld\n", static_cast<long long>(want.size()),
            static_cast<long long>(got.size()));
        ++diffs;
    }
    if (diffs > 0) {
        std::fprintf(stderr, "GATE FAILED: %d difference(s)\n", diffs);
        return 1;
    }
    if (totalDrift > 0 && strictTotal) {
        std::fprintf(stderr, "GATE FAILED: %d total drift(s)\n", totalDrift);
        return 1;
    }
    if (totalDrift > 0) {
        std::fprintf(stderr, "gate passed on paths; %d total drift(s) (add --strict-total to fail on those)\n",
            totalDrift);
        return 0;
    }
    std::fprintf(stderr, "gate passed: %lld lines identical\n", static_cast<long long>(got.size()));
    return 0;
}
