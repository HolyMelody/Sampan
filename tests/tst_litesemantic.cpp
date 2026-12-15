#include "LiteSemantic.h"

#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace {

semantic::Provider provider(std::string model = "fake-embed-v1")
{
    semantic::Provider p;
    p.id = "custom";
    p.name = "Deterministic test endpoint";
    p.endpoint = "http://127.0.0.1:9/v1";
    p.model = std::move(model);
    p.key = "test-only";
    p.batch = 16;
    return p;
}

semantic::Embedded fakeEmbed(const semantic::Provider&, const std::vector<std::string>& texts, bool query, bool)
{
    semantic::Embedded result;
    for (const std::string& text : texts) {
        const bool travel = text.find("travel") != std::string::npos || text.find("reimbursement") != std::string::npos;
        const bool queryTravel = query && (text.find("expense") != std::string::npos || text.find("repay") != std::string::npos);
        result.vectors.push_back(travel || queryTravel ? std::vector<float> {1.0f, 0.0f} : std::vector<float> {0.0f, 1.0f});
    }
    return result;
}

} // namespace

class TestLiteSemantic final : public QObject {
    Q_OBJECT

private slots:
    void disabledAndMissingModelAreExplicit()
    {
        LiteSemantic service(fakeEmbed);
        QCOMPARE(service.status().state, LiteSemantic::State::Disabled);
        QCOMPARE(service.search("expense policy", 5).state, LiteSemantic::State::Disabled);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        semantic::Provider noModel;
        service.configure(dir.path().toStdWString(), true, noModel);
        QCOMPARE(service.status().state, LiteSemantic::State::ModelUnavailable);
        QCOMPARE(service.search("expense policy", 5).state, LiteSemantic::State::ModelUnavailable);
    }

    void incompleteSourceNeverReplacesAnIndexedVersion()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LiteSemantic service(fakeEmbed);
        service.configure(dir.path().toStdWString(), true, provider());
        QVERIFY(service.upsertDocument("C:\\Books\\one.md", 19, "travel reimbursement", nullptr));
        std::string error;
        QVERIFY(!service.upsertDocument("C:\\Books\\one.md", 20, "partial changed text", &error, false));
        QVERIFY(error.find("incomplete") != std::string::npos);
        const auto result = service.search("expense repayment", 5);
        QCOMPARE(result.hits.size(), std::size_t(1));
        QCOMPARE(result.hits.front().snippet, std::string("travel reimbursement"));
    }

    void embeddingEndpointFailureHasUnavailableState()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LiteSemantic service([](const semantic::Provider& p, const std::vector<std::string>& texts, bool query, bool chinese) {
            semantic::Embedded result;
            if (query) {
                result.error = "embedding model endpoint is not responding";
                result.retryLater = true;
                return result;
            }
            return fakeEmbed(p, texts, query, chinese);
        });
        service.configure(dir.path().toStdWString(), true, provider());
        QVERIFY(service.upsertDocument("C:\\Books\\one.md", 1, "travel reimbursement", nullptr));
        const auto result = service.search("expense policy", 5);
        QCOMPARE(result.state, LiteSemantic::State::ModelUnavailable);
        QCOMPARE(QString::fromStdString(result.error), QStringLiteral("embedding model endpoint is not responding"));
    }

    void unchangedStampSkipsEmbeddingAndChangedStampReplaces()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        std::atomic<int> calls {0};
        LiteSemantic service([&](const semantic::Provider& p, const std::vector<std::string>& texts, bool query, bool chinese) {
            ++calls;
            return fakeEmbed(p, texts, query, chinese);
        });
        service.configure(dir.path().toStdWString(), true, provider());

        std::string error;
        QVERIFY(service.upsertDocument("C:\\Books\\expenses.md", 123, "Travel reimbursement policy", &error));
        QCOMPARE(calls.load(), 1);
        QVERIFY(service.upsertDocument("c:\\books\\EXPENSES.md", 123, "This text must not replace the indexed source", &error));
        QCOMPARE(calls.load(), 1);
        QCOMPARE(service.status().files, std::size_t(1));

        const auto first = service.search("expense repayment", 5);
        QCOMPARE(first.state, LiteSemantic::State::Ready);
        QCOMPARE(first.hits.size(), std::size_t(1));

        QVERIFY(service.upsertDocument("C:\\Books\\expenses.md", 124, "Vehicle maintenance notes", &error));
        QCOMPARE(service.status().files, std::size_t(1));
        const auto replaced = service.search("expense repayment", 5);
        QCOMPARE(replaced.state, LiteSemantic::State::Ready);
        QCOMPARE(replaced.hits.size(), std::size_t(1));
        QCOMPARE(replaced.hits.front().snippet, std::string("Vehicle maintenance notes"));

        QVERIFY(service.removeDocument("C:\\Books\\expenses.md", &error));
        QCOMPARE(service.status().files, std::size_t(0));
    }

    void dimensionChangeNeverSilentlyDropsReplacement()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        bool wideVectors = false;
        LiteSemantic service([&](const semantic::Provider& p, const std::vector<std::string>& texts, bool query, bool chinese) {
            if (!wideVectors)
                return fakeEmbed(p, texts, query, chinese);
            semantic::Embedded result;
            for (const std::string& text : texts) {
                const bool travel = text.find("travel") != std::string::npos || text.find("reimbursement") != std::string::npos;
                const bool queryTravel = query && (text.find("expense") != std::string::npos || text.find("repay") != std::string::npos);
                result.vectors.push_back(travel || queryTravel ? std::vector<float> {1.0f, 0.0f, 0.0f}
                                                               : std::vector<float> {0.0f, 1.0f, 0.0f});
            }
            return result;
        });
        service.configure(dir.path().toStdWString(), true, provider());
        QVERIFY(service.upsertDocument("C:\\Books\\one.md", 1, "travel reimbursement", nullptr));

        wideVectors = true;
        std::string error;
        QVERIFY(!service.upsertDocument("C:\\Books\\one.md", 2, "updated travel reimbursement", &error));
        QVERIFY(error.find("dimensions changed") != std::string::npos);
        QCOMPARE(service.status().files, std::size_t(1));

        wideVectors = false;
        service.configure(dir.path().toStdWString(), true, provider());
        const auto result = service.search("expense repayment", 5);
        QCOMPARE(result.state, LiteSemantic::State::Ready);
        QCOMPARE(result.hits.size(), std::size_t(1));
        QCOMPARE(result.hits.front().snippet, std::string("travel reimbursement"));
    }

    void queryDimensionChangeIsAnErrorInsteadOfEmptySuccess()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LiteSemantic service([](const semantic::Provider& p, const std::vector<std::string>& texts, bool query, bool chinese) {
            if (!query)
                return fakeEmbed(p, texts, query, chinese);
            semantic::Embedded result;
            result.vectors.push_back({1.0f, 0.0f, 0.0f});
            return result;
        });
        service.configure(dir.path().toStdWString(), true, provider());
        QVERIFY(service.upsertDocument("C:\\Books\\one.md", 1, "travel reimbursement", nullptr));

        const auto result = service.search("expense repayment", 5);
        QCOMPARE(result.state, LiteSemantic::State::Error);
        QVERIFY(result.hits.empty());
        QVERIFY(result.error.find("query dimensions changed") != std::string::npos);
        QCOMPARE(service.status().files, std::size_t(1));
    }

    void modelSignatureGetsAnIndependentPersistentStore()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LiteSemantic service(fakeEmbed);
        service.configure(dir.path().toStdWString(), true, provider("fake-a"));
        QVERIFY(service.upsertDocument("C:\\Books\\one.md", 7, "travel reimbursement", nullptr));
        QCOMPARE(service.status().files, std::size_t(1));

        service.configure(dir.path().toStdWString(), true, provider("fake-b"));
        QCOMPARE(service.status().state, LiteSemantic::State::Ready);
        QCOMPARE(service.status().files, std::size_t(0));
        QVERIFY(service.search("expense", 5).hits.empty());

        service.configure(dir.path().toStdWString(), true, provider("fake-a"));
        QCOMPARE(service.status().files, std::size_t(1));
    }

    void concurrentSearchAndSingleWriterStaySafe()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LiteSemantic service(fakeEmbed);
        service.configure(dir.path().toStdWString(), true, provider());
        QVERIFY(service.upsertDocument("C:\\Books\\one.md", 1, "travel reimbursement", nullptr));

        std::atomic<bool> failed {false};
        std::thread reader([&] {
            for (int i = 0; i < 80; ++i) {
                const auto result = service.search("expense repayment", 5);
                if (result.state != LiteSemantic::State::Ready)
                    failed = true;
            }
        });
        for (std::uint32_t i = 2; i < 18; ++i) {
            if (!service.upsertDocument("C:\\Books\\one.md", i, "travel reimbursement revision", nullptr))
                failed = true;
        }
        reader.join();
        QVERIFY(!failed.load());
        QCOMPARE(service.status().files, std::size_t(1));
    }

    void providerSwitchDiscardsAnInFlightOldModelQuery()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        std::mutex mutex;
        std::condition_variable cv;
        bool entered = false;
        bool release = false;
        LiteSemantic service([&](const semantic::Provider& p, const std::vector<std::string>& texts, bool query, bool chinese) {
            if (query) {
                std::unique_lock lock(mutex);
                entered = true;
                cv.notify_all();
                cv.wait(lock, [&] { return release; });
            }
            return fakeEmbed(p, texts, query, chinese);
        });
        service.configure(dir.path().toStdWString(), true, provider("model-old"));
        QVERIFY(service.upsertDocument("C:\\Books\\one.md", 1, "travel reimbursement", nullptr));

        LiteSemantic::SearchResponse response;
        std::thread reader([&] { response = service.search("expense", 5); });
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return entered; });
        }
        service.configure(dir.path().toStdWString(), true, provider("model-new"));
        {
            std::lock_guard lock(mutex);
            release = true;
        }
        cv.notify_all();
        reader.join();
        QCOMPARE(response.state, LiteSemantic::State::Error);
        QVERIFY(response.error.find("configuration changed") != std::string::npos);
        QCOMPARE(service.status().files, std::size_t(0));
    }
};

QTEST_GUILESS_MAIN(TestLiteSemantic)
#include "tst_litesemantic.moc"
