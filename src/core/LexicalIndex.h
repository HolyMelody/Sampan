#pragma once

#include <QString>
#include <QStringView>

#include <cstddef>
#include <cstdint>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ws {

// A hit from the independent lexical index. The id is an opaque caller key;
// location and source metadata stay with the caller and are not inferred here.
struct LexicalHit {
    std::string documentId;
    double score = 0.0;
};

// An in-memory BM25 index for extracted text. It deliberately has no storage
// schema or file-index dependency, so it can be fed from different sources
// without changing ContentIndex's gram candidate format.
class LexicalIndex {
public:
    struct Options {
        double k1 = 1.2;
        double b = 0.75;
    };

    struct Statistics {
        std::size_t length = 0;
        std::unordered_map<std::string, std::size_t> termFrequency;
    };

    // Streams decoded source text and retains only total token length and
    // frequencies for the query's tokens.
    class StatisticsBuilder {
    public:
        explicit StatisticsBuilder(std::string_view query);
        void feed(QStringView decodedText);
        Statistics finish();

    private:
        void acceptToken(std::string token);
        void acceptCodePoint(char32_t cp);
        void flushAscii();
        std::vector<std::string> m_queryTerms;
        std::unordered_map<std::string, std::size_t> m_termFrequency;
        std::string m_asciiToken;
        std::size_t m_asciiLength = 0;
        std::size_t m_maxQueryBytes = 0;
        char16_t m_highSurrogate = 0;
        QString m_cjkPending;
        std::size_t m_length = 0;
        bool m_finished = false;
    };

    LexicalIndex() = default;
    explicit LexicalIndex(Options options);
    LexicalIndex(const LexicalIndex&) = delete;
    LexicalIndex& operator=(const LexicalIndex&) = delete;

    // Insert or replace a document. Empty ids are ignored.
    void upsert(std::string_view documentId, std::string_view text);
    void upsert(std::string_view documentId, Statistics statistics);
    bool remove(std::string_view documentId);
    std::vector<LexicalHit> search(std::string_view query, std::size_t limit = 20) const;
    std::size_t documentCount() const;

    // Tokenization is deterministic and locale independent. ASCII words are
    // case folded; CJK runs yield single characters and adjacent bigrams.
    static std::vector<std::string> tokenize(std::string_view text);

private:
    struct Document {
        std::size_t length = 0;
        std::unordered_map<std::string, std::size_t> termFrequency;
    };

    void eraseLocked(const std::string& id);

    Options m_options;
    mutable std::shared_mutex m_mutex;
    std::unordered_map<std::string, Document> m_documents;
    std::unordered_map<std::string, std::unordered_map<std::string, std::size_t>> m_postings;
    std::size_t m_totalLength = 0;
};

} // namespace ws
