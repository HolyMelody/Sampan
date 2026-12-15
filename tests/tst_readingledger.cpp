#include "ReadingLedger.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <thread>
#include <vector>

using namespace ws::mcp;

class ReadingLedgerTest : public QObject {
    Q_OBJECT
private slots:
    void checkpointsResumeAndBindSummaryToVersion()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString file = temp.filePath(QStringLiteral("profile/reading-ledger.json"));
        ReadingLedger first(file);
        QString error;
        QVERIFY2(first.startTask(QStringLiteral("books-1"), QStringLiteral("Books"),
                                 {{QStringLiteral("C:/Books/a.txt"), 13, 4096, 100}}, &error), qPrintable(error));
        QVERIFY2(first.checkpoint(QStringLiteral("books-1"), QStringLiteral("C:/Books/a.txt"),
                                  QStringLiteral("v1"), 1000, false, false, {}, &error), qPrintable(error));
        ReadingLedger resumed(file);
        const QJsonObject before = resumed.task(QStringLiteral("books-1"), &error);
        QCOMPARE(before.value(QStringLiteral("status")).toString(), QStringLiteral("running"));
        QJsonArray items = before.value(QStringLiteral("items")).toArray();
        QCOMPARE(items.at(0).toObject().value(QStringLiteral("next_offset")).toInteger(), qint64(1000));
        QVERIFY(!resumed.checkpoint(QStringLiteral("books-1"), QStringLiteral("C:/Books/a.txt"),
                                    QStringLiteral("v2"), 2000, false, false, {}, &error));
        QVERIFY(error.contains(QStringLiteral("restart")));
        QVERIFY2(resumed.checkpoint(QStringLiteral("books-1"), QStringLiteral("C:/Books/a.txt"),
                                    QStringLiteral("v1"), 2000, true, false, {}, &error), qPrintable(error));
        QVERIFY2(resumed.saveSummary(QStringLiteral("books-1"), QStringLiteral("C:/Books/a.txt"),
                                     QStringLiteral("v1"), QStringLiteral("Chapter summary"), &error), qPrintable(error));
        QVERIFY(!resumed.saveSummary(QStringLiteral("books-1"), QStringLiteral("C:/Books/a.txt"),
                                     QStringLiteral("v0"), QStringLiteral("Stale summary"), &error));
        QVERIFY(error.contains(QStringLiteral("source_version")));
        QVERIFY2(resumed.checkpoint(QStringLiteral("books-1"), QStringLiteral("C:/Books/a.txt"),
                                    QStringLiteral("v2"), 0, false, false, {}, &error), qPrintable(error));
        const QJsonObject after = resumed.task(QStringLiteral("books-1"), &error);
        items = after.value(QStringLiteral("items")).toArray();
        QCOMPARE(items.at(0).toObject().value(QStringLiteral("summary")).toString(), QString());
        QCOMPARE(items.at(0).toObject().value(QStringLiteral("next_offset")).toInteger(), qint64(0));
    }

    void cutErrorsRetryAndSummaryCompletion()
    {
        QTemporaryDir temp;
        ReadingLedger ledger(temp.filePath(QStringLiteral("reading-ledger.json")));
        QString error;
        QVERIFY(ledger.startTask(QStringLiteral("retry"), {}, {{QStringLiteral("D:/Book.pdf")}}, &error));
        QVERIFY(ledger.checkpoint(QStringLiteral("retry"), QStringLiteral("D:/Book.pdf"),
                                  QStringLiteral("v1"), 80, true, true, {}, &error));
        QJsonObject job = ledger.task(QStringLiteral("retry"), &error);
        QCOMPARE(job.value(QStringLiteral("status")).toString(), QStringLiteral("needs_review"));
        QJsonObject item = job.value(QStringLiteral("items")).toArray().at(0).toObject();
        QCOMPARE(item.value(QStringLiteral("status")).toString(), QStringLiteral("incomplete"));
        QVERIFY(!ledger.saveSummary(QStringLiteral("retry"), QStringLiteral("D:/Book.pdf"),
                                    QStringLiteral("v1"), QStringLiteral("summary"), &error));
        QVERIFY(ledger.retryItem(QStringLiteral("retry"), QStringLiteral("D:/Book.pdf"), &error));
        job = ledger.task(QStringLiteral("retry"), &error);
        item = job.value(QStringLiteral("items")).toArray().at(0).toObject();
        QCOMPARE(item.value(QStringLiteral("retry_count")).toInt(), 1);
        QCOMPARE(item.value(QStringLiteral("status")).toString(), QStringLiteral("retry"));
        QVERIFY(ledger.checkpoint(QStringLiteral("retry"), QStringLiteral("D:/Book.pdf"),
                                  QStringLiteral("v2"), 100, true, false, {}, &error));
        QCOMPARE(ledger.task(QStringLiteral("retry"), &error).value(QStringLiteral("status")).toString(), QStringLiteral("complete"));
        QVERIFY(ledger.saveSummary(QStringLiteral("retry"), QStringLiteral("D:/Book.pdf"),
                                   QStringLiteral("v2"), QStringLiteral("summary"), &error));
        QVERIFY(ledger.startTask(QStringLiteral("failed"), {}, {{QStringLiteral("D:/Bad.pdf")}}, &error));
        QVERIFY(ledger.checkpoint(QStringLiteral("failed"), QStringLiteral("D:/Bad.pdf"),
                                  QStringLiteral("v1"), 0, true, false,
                                  QStringLiteral("extractor failed"), &error));
        job = ledger.task(QStringLiteral("failed"), &error);
        item = job.value(QStringLiteral("items")).toArray().at(0).toObject();
        QCOMPARE(job.value(QStringLiteral("status")).toString(), QStringLiteral("needs_review"));
        QCOMPARE(item.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
        QCOMPARE(item.value(QStringLiteral("error")).toString(), QStringLiteral("extractor failed"));
    }

    void rejectsUnsafeInputsAndPreservesCorruptFile()
    {
        QTemporaryDir temp;
        const QString file = temp.filePath(QStringLiteral("reading-ledger.json"));
        ReadingLedger ledger(file);
        QString error;
        QVERIFY(!ledger.startTask(QStringLiteral("../bad"), {}, {{QStringLiteral("C:/Book.txt")}}, &error));
        QVERIFY(!ledger.startTask(QStringLiteral("relative"), {}, {{QStringLiteral("relative.txt")}}, &error));
        QVERIFY(!ledger.startTask(QStringLiteral("duplicate"), {},
                                  {{QStringLiteral("C:/Book.txt")}, {QStringLiteral("c:/book.TXT")}}, &error));
        QFile corrupt(file);
        QVERIFY(corrupt.open(QIODevice::WriteOnly));
        const QByteArray bytes("{broken");
        QCOMPARE(corrupt.write(bytes), qint64(bytes.size()));
        corrupt.close();
        QVERIFY(!ledger.startTask(QStringLiteral("safe"), {}, {{QStringLiteral("C:/Book.txt")}}, &error));
        QVERIFY(error.contains(QStringLiteral("corrupt")));
        QVERIFY(corrupt.open(QIODevice::ReadOnly));
        QCOMPARE(corrupt.readAll(), bytes);
    }

    void concurrentProfilesDoNotLoseTasks()
    {
        QTemporaryDir temp;
        const QString file = temp.filePath(QStringLiteral("reading-ledger.json"));
        constexpr int count = 12;
        std::vector<std::thread> threads;
        std::vector<int> results(count, 0);
        std::vector<QString> errors(count);
        threads.reserve(count);
        for (int i = 0; i < count; ++i) {
            threads.emplace_back([&, i] {
                ReadingLedger ledger(file);
                const QString id = QStringLiteral("task-%1").arg(i);
                results[i] = ledger.startTask(id, id, {{QStringLiteral("C:/Book-%1.txt").arg(i)}}, &errors[i]) ? 1 : 0;
            });
        }
        for (std::thread& thread : threads) thread.join();
        for (int i = 0; i < count; ++i) QVERIFY2(results[i], qPrintable(errors[i]));
        ReadingLedger check(file);
        QCOMPARE(check.tasks(500).size(), count);
        QFile persisted(file);
        QVERIFY(persisted.open(QIODevice::ReadOnly));
        QJsonParseError parseError;
        QVERIFY(QJsonDocument::fromJson(persisted.readAll(), &parseError).isObject());
        QCOMPARE(parseError.error, QJsonParseError::NoError);
    }
};

QTEST_GUILESS_MAIN(ReadingLedgerTest)
#include "tst_readingledger.moc"
