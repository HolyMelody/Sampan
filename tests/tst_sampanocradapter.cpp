#include "SampanOcrAdapter.h"
#include "SampanOcrService.h"
#include "OcrStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

using namespace ws::ocrsearch;
using namespace Qt::StringLiterals;

namespace {

QString writeFile(const QString& path, QByteArray bytes = "fixture")
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
        return {};
    file.close();
    return QFileInfo(file).absoluteFilePath();
}

bool addOcrPage(const QString& dataDir, const QString& path, QString recognizedText, int page)
{
    const QFileInfo info(path);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray digest = QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
    Store store(dataDir, 16);
    store.beginFile(path, info.size(), info.lastModified().toMSecsSinceEpoch(), digest, pipelineEngine(), 1);
    ws::OcrPiece piece;
    piece.text = std::move(recognizedText);
    const qint64 asset = store.putAsset(digest, QSize(640, 900), {piece});
    store.addPage(asset, u"第 %1 页"_s.arg(page), {{u"kind"_s, u"pdf"_s}, {u"page"_s, page}});
    store.finishFile();
    return true;
}

} // namespace

class SampanOcrAdapterTest : public QObject {
    Q_OBJECT
private slots:
    void disabledByDefaultDoesNotCreateIndex();
    void reportsMissingIndexWithoutStartingScanner();
    void distinguishesIndexWithNoRecognizedText();
    void searchesOnlyScopedFilesAndReturnsPageSource();
    void ignoresSourceChangedAfterOcrIndexing();
    void scanRequiresExplicitNarrowScope();
    void scopedScanPreservesUnselectedLibraryRows();
};

void SampanOcrAdapterTest::disabledByDefaultDoesNotCreateIndex()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const sampan::Options options {.dataDir = temp.path()};

    const auto result = sampan::search(options, u"scanword"_s);

    QCOMPARE(result.state, sampan::IndexState::Disabled);
    QVERIFY(!QFileInfo::exists(QDir(temp.path()).filePath(u"ocr-index.sqlite"_s)));
}

void SampanOcrAdapterTest::reportsMissingIndexWithoutStartingScanner()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sampan::Options options;
    options.enabled = true;
    options.dataDir = temp.path();

    const auto result = sampan::search(options, u"scanword"_s);

    QCOMPARE(result.state, sampan::IndexState::Missing);
    QVERIFY(result.message.contains(u"run the OCR search plugin scan"_s));
    QVERIFY(!QFileInfo::exists(result.indexPath));
}

void SampanOcrAdapterTest::distinguishesIndexWithNoRecognizedText()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    {
        Store store(temp.path(), 16);
    }
    sampan::Options options;
    options.enabled = true;
    options.dataDir = temp.path();

    const auto result = sampan::search(options, u"scanword"_s);

    QCOMPARE(result.state, sampan::IndexState::NoRecognizedText);
    QCOMPARE(result.indexedPages, 0);
    QCOMPARE(result.indexedAssets, 0);
}

void SampanOcrAdapterTest::searchesOnlyScopedFilesAndReturnsPageSource()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString library = QDir(temp.path()).filePath(u"library"_s);
    const QString books = QDir(library).filePath(u"books"_s);
    const QString privateFolder = QDir(library).filePath(u"private"_s);
    const QString inside = writeFile(QDir(books).filePath(u"scan.pdf"_s));
    const QString excluded = writeFile(QDir(privateFolder).filePath(u"scan.pdf"_s));
    QVERIFY(!inside.isEmpty());
    QVERIFY(!excluded.isEmpty());
    QVERIFY(addOcrPage(temp.path(), inside, u"scanword 星河"_s, 3));
    QVERIFY(addOcrPage(temp.path(), excluded, u"scanword private"_s, 5));

    sampan::Options options;
    options.enabled = true;
    options.dataDir = temp.path();
    options.folders = {books};
    options.excludedFolders = {privateFolder};
    options.extensions = {u".pdf"_s};
    options.limit = 10;
    const auto result = sampan::search(options, u"scanword"_s);

    QCOMPARE(result.state, sampan::IndexState::Ready);
    QCOMPARE(result.hits.size(), 1);
    QCOMPARE(QDir::toNativeSeparators(result.hits.first().path), QDir::toNativeSeparators(inside));
    QCOMPARE(result.hits.first().source.value(u"kind"_s).toString(), u"pdf"_s);
    QCOMPARE(result.hits.first().source.value(u"page"_s).toInt(), 3);
    QVERIFY(result.hits.first().location.contains(u"3"_s));
}

void SampanOcrAdapterTest::ignoresSourceChangedAfterOcrIndexing()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = writeFile(QDir(temp.path()).filePath(u"scan.pdf"_s));
    QVERIFY(!path.isEmpty());
    QVERIFY(addOcrPage(temp.path(), path, u"staleword"_s, 1));
    QVERIFY(writeFile(path, "changed bytes") == path);

    sampan::Options options;
    options.enabled = true;
    options.dataDir = temp.path();
    const auto result = sampan::search(options, u"staleword"_s);

    QCOMPARE(result.state, sampan::IndexState::Ready);
    QVERIFY(result.hits.isEmpty());
}

void SampanOcrAdapterTest::scanRequiresExplicitNarrowScope()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString library = QDir(temp.path()).filePath(u"library"_s);
    const QString privateFolder = QDir(library).filePath(u"private"_s);
    QVERIFY(QDir().mkpath(privateFolder));
    const QString dataDir = QDir(temp.path()).filePath(u"ocr"_s);
    QVERIFY(QDir().mkpath(dataDir));

    sampan::ScanRequest normalized;
    QString error;
    QVERIFY(!sampan::validateScanScope({}, dataDir, &normalized, &error));
    QVERIFY(error.contains(u"empty scope never means the whole computer"_s));

    sampan::ScanRequest driveRoot;
    driveRoot.folders = {QDir::rootPath()};
    QVERIFY(!sampan::validateScanScope(driveRoot, dataDir, &normalized, &error));
    QVERIFY(error.contains(u"drive root"_s));

    sampan::ScanRequest storedData;
    storedData.folders = {dataDir};
    QVERIFY(!sampan::validateScanScope(storedData, dataDir, &normalized, &error));
    QVERIFY(error.contains(u"OCR index folder"_s));

    sampan::ScanRequest excluded;
    excluded.folders = {library};
    excluded.excludedFolders = {library};
    QVERIFY(!sampan::validateScanScope(excluded, dataDir, &normalized, &error));
    QVERIFY(error.contains(u"Every selected scan folder is excluded"_s));

    sampan::ScanRequest valid;
    valid.folders = {library};
    valid.excludedFolders = {privateFolder};
    QVERIFY(sampan::validateScanScope(valid, dataDir, &normalized, &error));
    QCOMPARE(normalized.folders, QStringList {QFileInfo(library).absoluteFilePath()});
    QCOMPARE(normalized.excludedFolders, QStringList {QFileInfo(privateFolder).absoluteFilePath()});
}

void SampanOcrAdapterTest::scopedScanPreservesUnselectedLibraryRows()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString selected = QDir(temp.path()).filePath(u"selected"_s);
    const QString otherLibrary = QDir(temp.path()).filePath(u"other-library"_s);
    const QString dataDir = QDir(temp.path()).filePath(u"ocr"_s);
    QVERIFY(QDir().mkpath(selected));
    QVERIFY(QDir().mkpath(otherLibrary));
    const QString existing = writeFile(QDir(otherLibrary).filePath(u"book.pdf"_s));
    QVERIFY(!existing.isEmpty());
    QVERIFY(addOcrPage(dataDir, existing, u"preservedword"_s, 1));

    sampan::ScanRequest request;
    request.folders = {selected};
    const sampan::ScanReport report = sampan::scan(QCoreApplication::applicationDirPath(), dataDir, {}, request, {});
    QCOMPARE(report.state, u"ready"_s);

    sampan::Options options;
    options.enabled = true;
    options.dataDir = dataDir;
    const auto result = sampan::search(options, u"preservedword"_s);
    QCOMPARE(result.hits.size(), 1);
    QCOMPARE(QDir::toNativeSeparators(result.hits.first().path), QDir::toNativeSeparators(existing));
}

QTEST_GUILESS_MAIN(SampanOcrAdapterTest)
#include "tst_sampanocradapter.moc"
