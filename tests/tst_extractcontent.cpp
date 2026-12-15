#include "Extract.h"
#include "Writer.h"
#include "Xml.h"
#include "miniz.h"

#include <QtTest>

#include <cstring>

using namespace ws;

namespace {
QByteArray zipOf(const std::vector<std::pair<std::string, std::string>>& entries)
{
    mz_zip_archive zip {};
    if (!mz_zip_writer_init_heap(&zip, 0, 0))
        return {};
    for (const auto& [name, data] : entries) {
        if (!mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(), MZ_BEST_SPEED)) {
            mz_zip_writer_end(&zip);
            return {};
        }
    }
    void* bytes = nullptr;
    size_t count = 0;
    const bool ok = mz_zip_writer_finalize_heap_archive(&zip, &bytes, &count);
    QByteArray out;
    if (ok) out = QByteArray(static_cast<const char*>(bytes), static_cast<qsizetype>(count));
    mz_free(bytes);
    mz_zip_writer_end(&zip);
    return out;
}

QByteArray word(const std::string& body)
{
    return zipOf({{"_rels/.rels", R"(<Relationships><Relationship Id="r1" Type="x/officeDocument" Target="word/document.xml"/></Relationships>)"},
        {"word/document.xml", body}});
}

QByteArray epub(const std::string& opf, const std::vector<std::pair<std::string, std::string>>& chapters)
{
    std::vector<std::pair<std::string, std::string>> entries {
        {"mimetype", "application/epub+zip"},
        {"META-INF/container.xml", R"(<container><rootfiles><rootfile full-path="OPS/book.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)"},
        {"OPS/book.opf", opf}};
    entries.insert(entries.end(), chapters.begin(), chapters.end());
    return zipOf(entries);
}

struct Result { extract::Status status; doctext::DocText doc; };
Result read(const QByteArray& bytes, std::uint64_t budget = 1ull << 30, std::size_t maxText = 1u << 20)
{
    extract::MemorySource source({bytes.constData(), static_cast<std::size_t>(bytes.size())});
    extract::Options options;
    options.unpackBudget = budget;
    options.maxText = maxText;
    Result out;
    out.status = extract::extract(source, options, out.doc);
    return out;
}
}

class ExtractContentTest : public QObject {
    Q_OBJECT
private slots:
    void epubUsesSpineAndOnlyBody()
    {
        const auto bytes = epub(
            R"(<package><manifest><item id="a" href="a%20one.xhtml" media-type="application/xhtml+xml"/><item id="b" href="b.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="b"/><itemref idref="a"/></spine></package>)",
            {{"OPS/a one.xhtml", "<html><head><title>Hidden title</title></head><body><h1>First &amp; second</h1><p>Alpha</p><script>hidden script</script><style>hidden style</style></body></html>"},
             {"OPS/b.xhtml", "<html><body><p>Beta</p></body></html>"}});
        const auto out = read(bytes);
        QCOMPARE(out.status, extract::Status::Ok);
        QCOMPARE(out.doc.text, std::string("Beta\nFirst & second\nAlpha\n"));
        QVERIFY(!out.doc.truncated);
        QCOMPARE(doctext::locate(out.doc, 1).kind, doctext::PlaceKind::None);
    }
    void epubMissingChapterMarksPartial()
    {
        const auto out = read(epub(
            R"(<package><manifest><item id="a" href="a.xhtml" media-type="application/xhtml+xml"/><item id="b" href="missing.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="a"/><itemref idref="b"/></spine></package>)",
            {{"OPS/a.xhtml", "<html><body><p>Surviving chapter</p></body></html>"}}));
        QCOMPARE(out.status, extract::Status::Ok);
        QCOMPARE(out.doc.text, std::string("Surviving chapter\n"));
        QVERIFY(out.doc.truncated);
    }
    void epubMissingSpineFails()
    {
        const auto out = read(epub("<package><manifest/></package>", {}));
        QCOMPARE(out.status, extract::Status::Broken);
        QVERIFY(out.doc.text.empty());
    }
    void docxWithoutPaginationHasNoPage()
    {
        const auto out = read(word("<w:document><w:body><w:p><w:r><w:t>Evidence</w:t></w:r></w:p></w:body></w:document>"));
        QCOMPARE(out.status, extract::Status::Ok);
        QCOMPARE(out.doc.text, std::string("Evidence\n"));
        QCOMPARE(doctext::locate(out.doc, 1).kind, doctext::PlaceKind::None);
    }
    void malformedDocxMarksPartial()
    {
        const auto out = read(word("<w:document><w:p><w:r><w:t>Survives</w:t></w:r></w:p><broken"));
        QCOMPARE(out.status, extract::Status::Ok);
        QCOMPARE(out.doc.text, std::string("Survives\n"));
        QVERIFY(out.doc.truncated);
        QVERIFY(read(word("<w:document><w:p></wrong></w:document>")).status != extract::Status::Ok);
    }
    void zipBudgetMarksPartial()
    {
        const auto out = read(word("<w:document><w:p><w:r><w:t>Prefix</w:t></w:r></w:p>" + std::string(2000, ' ') + "</w:document>"), 300);
        QCOMPARE(out.status, extract::Status::Ok);
        QVERIFY(out.doc.text.find("Prefix") != std::string::npos);
        QVERIFY(out.doc.truncated);
    }
    void sheetNameStopsAtWholeUtf8Character()
    {
        doctext::DocText doc;
        extract::Writer writer(doc, 100);
        const std::string name = std::string(254, 'a') + "中";
        writer.addSheet(name);
        QCOMPARE(doc.sheets.at(0), std::string(254, 'a'));
    }
    void xmlRejectsUnclosedAndMismatchedElements()
    {
        for (const std::string text : {"<root><x>text", "<root><x></root>", "<root><!-- unfinished", "<root/><second/>"}) {
            std::size_t at = 0;
            extract::XmlReader reader([&](char* out, std::size_t n) {
                n = std::min(n, text.size() - at); std::memcpy(out, text.data() + at, n); at += n; return n;
            });
            while (reader.next() != extract::XmlReader::Token::Done) {}
            QVERIFY2(reader.failed(), text.c_str());
        }
    }
};
QTEST_APPLESS_MAIN(ExtractContentTest)
#include "tst_extractcontent.moc"
