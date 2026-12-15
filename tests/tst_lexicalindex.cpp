#include "LexicalIndex.h"
#include "ContentScanner.h"
#include <cstring>

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <string>

class LexicalIndexTests : public QObject {
    Q_OBJECT

private slots:
    void tokenizesEnglishAndChinese();
    void ranksByTermFrequencyAndLength();
    void replacementAndRemovalUpdateStatistics();
    void streamingPreservesTokensAcrossEveryBoundary();
    void streamingHandlesSupplementaryCjk();
    void streamingDoesNotTruncateLongAsciiIntoQueryTerms();
    void streamingCountsWholeSourceBeyondDisplayedSnippet();
    void statisticsReplacementAndRemovalMatchFreshIndex();
    void scannerObservesFullSourceOnce();
    void scannerIncompleteSourcesNeverComplete();
};

void LexicalIndexTests::tokenizesEnglishAndChinese()
{
    const auto tokens = ws::LexicalIndex::tokenize("Budget BUDGET 财务报告");
    QVERIFY(std::ranges::find(tokens, "budget") != tokens.end());
    QVERIFY(std::ranges::find(tokens, "财") != tokens.end());
    QVERIFY(std::ranges::find(tokens, "财务") != tokens.end());
    QVERIFY(std::ranges::find(tokens, "务报") != tokens.end());
    QVERIFY(std::ranges::find(tokens, "报告") != tokens.end());
}

void LexicalIndexTests::ranksByTermFrequencyAndLength()
{
    ws::LexicalIndex index;
    index.upsert("precise", "annual report annual report finance budget");
    index.upsert("diluted", "annual report " + std::string(100, 'x') + " unrelated terms");
    index.upsert("other", "quarterly spending forecast");

    const auto hits = index.search("annual report");
    QCOMPARE(hits.size(), std::size_t(2));
    QCOMPARE(QString::fromStdString(hits.front().documentId), QStringLiteral("precise"));
    QVERIFY(hits[0].score > hits[1].score);
}

void LexicalIndexTests::replacementAndRemovalUpdateStatistics()
{
    ws::LexicalIndex index;
    index.upsert("a", "rare phrase rare phrase");
    index.upsert("b", "common phrase");
    QCOMPARE(index.documentCount(), std::size_t(2));
    QVERIFY(index.search("rare").size() == std::size_t(1));

    index.upsert("a", "new subject");
    QVERIFY(index.search("rare").empty());
    QCOMPARE(index.search("new").size(), std::size_t(1));
    QVERIFY(index.remove("b"));
    QVERIFY(!index.remove("b"));
    QCOMPARE(index.documentCount(), std::size_t(1));
    QVERIFY(index.search("phrase").empty());
}

void LexicalIndexTests::streamingPreservesTokensAcrossEveryBoundary()
{
    const QString source = QStringLiteral("BUDGET_2026 财务报告 budget_2026, 财务");
    for (qsizetype split = 0; split <= source.size(); ++split) {
        ws::LexicalIndex::StatisticsBuilder builder("budget_2026 财务 报告");
        builder.feed(QStringView(source).first(split));
        builder.feed(QStringView {});
        builder.feed(QStringView(source).sliced(split));
        const auto statistics = builder.finish();
        QCOMPARE(statistics.length, std::size_t(12));
        QCOMPARE(statistics.termFrequency.size(), std::size_t(7));
        QCOMPARE(statistics.termFrequency.at("budget_2026"), std::size_t(2));
        QCOMPARE(statistics.termFrequency.at("财"), std::size_t(2));
        QCOMPARE(statistics.termFrequency.at("财务"), std::size_t(2));
        QCOMPARE(statistics.termFrequency.at("务"), std::size_t(2));
        QCOMPARE(statistics.termFrequency.at("报"), std::size_t(1));
        QCOMPARE(statistics.termFrequency.at("报告"), std::size_t(1));
        QCOMPARE(statistics.termFrequency.at("告"), std::size_t(1));
        QVERIFY(!statistics.termFrequency.contains("务报"));
    }
}

void LexicalIndexTests::streamingHandlesSupplementaryCjk()
{
    const char32_t characters[] = {0x20000, 0x4e2d, 0x20001, 0x20, 0x20000};
    const QString source = QString::fromUcs4(characters, 5);
    const std::string first = QString::fromUcs4(characters, 1).toStdString();
    const std::string pair = QString::fromUcs4(characters, 2).toStdString();
    const std::string last = QString::fromUcs4(characters + 2, 1).toStdString();
    const std::string otherPair = QString::fromUcs4(characters + 1, 2).toStdString();
    const auto query = source.toUtf8().toStdString();
    ws::LexicalIndex::StatisticsBuilder builder(query);
    // Each feed contains one UTF-16 code unit, splitting both surrogate pairs.
    for (qsizetype i = 0; i < source.size(); ++i)
        builder.feed(QStringView(source).sliced(i, 1));
    const auto statistics = builder.finish();
    QCOMPARE(statistics.length, std::size_t(6));
    QCOMPARE(statistics.termFrequency.size(), std::size_t(5));
    QCOMPARE(statistics.termFrequency.at(first), std::size_t(2));
    QCOMPARE(statistics.termFrequency.at(pair), std::size_t(1));
    QCOMPARE(statistics.termFrequency.at("中"), std::size_t(1));
    QCOMPARE(statistics.termFrequency.at(otherPair), std::size_t(1));
    QCOMPARE(statistics.termFrequency.at(last), std::size_t(1));
}

void LexicalIndexTests::streamingDoesNotTruncateLongAsciiIntoQueryTerms()
{
    const QString longToken(65536, QLatin1Char('X'));
    ws::LexicalIndex::StatisticsBuilder builder("x needle");
    for (qsizetype i = 0; i < longToken.size(); i += 17)
        builder.feed(QStringView(longToken).sliced(i, std::min(qsizetype(17), longToken.size() - i)));
    builder.feed(QStringLiteral(" needle X"));
    const auto statistics = builder.finish();
    QCOMPARE(statistics.length, std::size_t(3));
    QCOMPARE(statistics.termFrequency.size(), std::size_t(2));
    QCOMPARE(statistics.termFrequency.at("x"), std::size_t(1));
    QCOMPARE(statistics.termFrequency.at("needle"), std::size_t(1));

    ws::LexicalIndex::StatisticsBuilder exact(longToken.toUtf8().toStdString());
    exact.feed(QStringView(longToken).first(32768));
    exact.feed(QStringView(longToken).sliced(32768));
    const auto exactStatistics = exact.finish();
    QCOMPARE(exactStatistics.length, std::size_t(1));
    QCOMPARE(exactStatistics.termFrequency.at(std::string(65536, 'x')), std::size_t(1));
}

void LexicalIndexTests::streamingCountsWholeSourceBeyondDisplayedSnippet()
{
    // The same opening snippet appears in both documents. Matches far after
    // it must contribute TF, and unrelated source words must contribute length.
    ws::LexicalIndex::StatisticsBuilder repeated("needle");
    ws::LexicalIndex::StatisticsBuilder single("needle");
    repeated.feed(QStringLiteral("needle opening snippet "));
    single.feed(QStringLiteral("needle opening snippet "));
    for (int i = 0; i < 500; ++i) {
        repeated.feed(QStringLiteral("padding "));
        single.feed(QStringLiteral("padding "));
    }
    for (int i = 0; i < 10; ++i)
        repeated.feed(QStringLiteral("needle "));
    const auto repeatedStatistics = repeated.finish();
    const auto singleStatistics = single.finish();
    QCOMPARE(repeatedStatistics.length, std::size_t(513));
    QCOMPARE(singleStatistics.length, std::size_t(503));
    QCOMPARE(repeatedStatistics.termFrequency.at("needle"), std::size_t(11));
    QCOMPARE(singleStatistics.termFrequency.at("needle"), std::size_t(1));
    QCOMPARE(singleStatistics.termFrequency.size(), std::size_t(1));

    ws::LexicalIndex index;
    index.upsert("repeated", repeatedStatistics);
    index.upsert("single", singleStatistics);
    const auto hits = index.search("needle");
    QCOMPARE(hits.size(), std::size_t(2));
    QCOMPARE(QString::fromStdString(hits[0].documentId), QStringLiteral("repeated"));
    QVERIFY(hits[0].score > hits[1].score);
}

void LexicalIndexTests::statisticsReplacementAndRemovalMatchFreshIndex()
{
    const auto statistics = [](const QString& text) {
        ws::LexicalIndex::StatisticsBuilder builder("rare common new");
        builder.feed(text);
        return builder.finish();
    };
    ws::LexicalIndex index;
    index.upsert("a", statistics(QStringLiteral("rare rare rare old")));
    index.upsert("b", statistics(QStringLiteral("common common")));
    index.upsert("c", statistics(QStringLiteral("common new filler filler")));
    index.upsert("a", statistics(QStringLiteral("new new common")));
    QVERIFY(index.search("rare").empty());
    QCOMPARE(index.documentCount(), std::size_t(3));
    QVERIFY(index.remove("b"));
    QVERIFY(!index.remove("b"));

    ws::LexicalIndex fresh;
    fresh.upsert("a", "new new common");
    fresh.upsert("c", "common new filler filler");
    const auto actual = index.search("common new");
    const auto expected = fresh.search("common new");
    QCOMPARE(index.documentCount(), fresh.documentCount());
    QCOMPARE(actual.size(), expected.size());
    for (std::size_t i = 0; i < actual.size(); ++i) {
        QCOMPARE(QString::fromStdString(actual[i].documentId), QString::fromStdString(expected[i].documentId));
        QVERIFY(std::abs(actual[i].score - expected[i].score) < 1e-12);
    }
    QVERIFY(index.remove("a"));
    QVERIFY(index.remove("c"));
    QCOMPARE(index.documentCount(), std::size_t(0));
    QVERIFY(index.search("common new").empty());
}

void LexicalIndexTests::scannerObservesFullSourceOnce()
{
    // Exactly a multiple of the chunk size, including a hit in the first
    // window: the observer must drain the same reader through the final EOF.
    const QByteArray source = QByteArray("needle ") + QByteArray(1010, 'x') + QByteArray(" needle");
    QCOMPARE(source.size(), qsizetype(1024));
    ws::ContentScanner scanner(QStringLiteral("needle"));
    ws::LexicalIndex::StatisticsBuilder builder("needle");
    QString observed;
    ws::ContentScanner::TextSink sink {[&](QStringView text) { observed += text; builder.feed(text); }};
    scanner.setTextSink(&sink);
    std::size_t at = 0;
    const auto match = scanner.scan([&](char* buffer, std::size_t capacity) {
        const auto count = std::min(capacity, static_cast<std::size_t>(source.size()) - at);
        std::memcpy(buffer, source.constData() + at, count);
        at += count;
        return count;
    }, 32, {});
    QVERIFY(match);
    QVERIFY(sink.complete);
    QCOMPARE(observed, QString::fromUtf8(source));
    const auto statistics = builder.finish();
    QCOMPARE(statistics.length, std::size_t(3));
    QCOMPARE(statistics.termFrequency.at("needle"), std::size_t(2));
}

void LexicalIndexTests::scannerIncompleteSourcesNeverComplete()
{
    const auto scan = [](const QByteArray& source, bool cancel) {
        ws::ContentScanner scanner(QStringLiteral("needle"));
        ws::ContentScanner::TextSink sink;
        scanner.setTextSink(&sink);
        std::size_t at = 0;
        scanner.scan([&](char* buffer, std::size_t capacity) {
            const auto count = std::min(capacity, static_cast<std::size_t>(source.size()) - at);
            std::memcpy(buffer, source.constData() + at, count);
            at += count;
            return count;
        }, 16, [&] { return cancel && at >= 16; });
        return sink.complete;
    };
    QVERIFY(!scan(QByteArray("needle ") + QByteArray(50, 'x') + QByteArray::fromHex("e4b8"), false));
    QVERIFY(!scan(QByteArray::fromHex("fffe6e006500650064006c006500200000d8"), false));
    QVERIFY(!scan(QByteArray::fromHex("fffe6e006500650064006c006500200061"), false));
    QVERIFY(!scan(QByteArray("needle ") + QByteArray(50, 'x'), true));
    QVERIFY(!scan(QByteArray("needle ") + QByteArray::fromHex("ff"), false)); // legacy ANSI: no statistics
}

QTEST_APPLESS_MAIN(LexicalIndexTests)
#include "tst_lexicalindex.moc"
