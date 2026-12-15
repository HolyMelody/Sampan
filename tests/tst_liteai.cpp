#include "IndexService.h"
#include "LiteAi.h"
#include "LiteSettings.h"
#include <QSettings>

#include <QCoreApplication>
#include <QTemporaryDir>
#include <QTest>

class LiteAiTest : public QObject {
    Q_OBJECT
private slots:
    void readOnlyHostStartsStopsAndRestarts()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        ws::IndexService::Options options;
        options.content.enabled = false;
        ws::IndexService index(temporary.path() + QStringLiteral("/index"), options);
        LiteAi host;
        QString error;
        const std::wstring pipe = LR"(Sampan.Ai.Test.)"
            + std::to_wstring(QCoreApplication::applicationPid());
        QVERIFY2(host.start(&index, {QStringLiteral("txt")}, {}, pipe, &error), qPrintable(error));
        QVERIFY(host.listening());
        const QStringList tools = host.toolNames();
        for (const QString& tool : {QStringLiteral("search_files"), QStringLiteral("search_content"),
                 QStringLiteral("read_file_text"), QStringLiteral("list_documents"),
                 QStringLiteral("list_files"), QStringLiteral("index_status")})
            QVERIFY2(tools.contains(tool), qPrintable(tool));
        for (const QString& tool : {QStringLiteral("open_item"), QStringLiteral("show_in_folder"),
                 QStringLiteral("take_screenshot"), QStringLiteral("change_settings"),
                 QStringLiteral("clipboard_history")})
            QVERIFY2(!tools.contains(tool), qPrintable(tool));
        host.stop();
        QVERIFY(!host.listening());
        QVERIFY(host.toolNames().isEmpty());
        QVERIFY2(host.start(&index, {QStringLiteral("txt")}, {}, pipe, &error), qPrintable(error));
        QVERIFY(host.listening());
    }

    void settingsAreOptInAndScoped()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString ini = temporary.path() + QStringLiteral("/settings.ini");
        LiteSettings settings(ini);
        QVERIFY(!settings.aiEnabled());
        QVERIFY(!settings.indexFolders().has_value());
        settings.setAiEnabled(true);
        QVERIFY(LiteSettings(ini).aiEnabled());
        settings.setAiEnabled(false);
        QVERIFY(!LiteSettings(ini).aiEnabled());
        {
            QSettings raw(ini, QSettings::IniFormat);
            raw.setValue(QStringLiteral("Index/Folders"), QStringList {QStringLiteral("relative/path"), QStringLiteral("C:relative")});
        }
        LiteSettings invalid(ini);
        QVERIFY(invalid.indexFolders().has_value());
        QVERIFY(invalid.indexFolders()->isEmpty());
        {
            QSettings raw(ini, QSettings::IniFormat);
            raw.setValue(QStringLiteral("Index/Folders"), QStringList {QStringLiteral("C:/Books/../Code"), QStringLiteral("C:/Code")});
        }
        const auto scope = LiteSettings(ini).indexFolders();
        QVERIFY(scope.has_value());
        QCOMPARE(*scope, QStringList {QStringLiteral("C:\\Code")});
    }

    void invalidStartLeavesNoService()
    {
        LiteAi host;
        QString error;
        QVERIFY(!host.start(nullptr, {}, {}, {}, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!host.listening());
    }
};

QTEST_GUILESS_MAIN(LiteAiTest)
#include "tst_liteai.moc"
