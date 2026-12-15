#include "LexicalIndex.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>

namespace ws {
namespace {

struct CodePoint {
    std::uint32_t value = 0;
    std::size_t bytes = 1;
};

CodePoint nextCodePoint(std::string_view text, std::size_t at) noexcept
{
    const auto first = static_cast<unsigned char>(text[at]);
    if (first < 0x80)
        return {first, 1};
    const std::size_t count = (first & 0xe0) == 0xc0 ? 2 : (first & 0xf0) == 0xe0 ? 3 : (first & 0xf8) == 0xf0 ? 4 : 1;
    if (count == 1 || at + count > text.size())
        return {first, 1};
    std::uint32_t value = first & (count == 2 ? 0x1f : count == 3 ? 0x0f : 0x07);
    for (std::size_t i = 1; i < count; ++i) {
        const auto byte = static_cast<unsigned char>(text[at + i]);
        if ((byte & 0xc0) != 0x80)
            return {first, 1};
        value = (value << 6) | (byte & 0x3f);
    }
    return {value, count};
}

bool cjk(std::uint32_t cp) noexcept
{
    return (cp >= 0x3400 && cp <= 0x9fff) || (cp >= 0xf900 && cp <= 0xfaff)
        || (cp >= 0x20000 && cp <= 0x3134f);
}

bool asciiWord(unsigned char ch) noexcept
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_';
}

bool delimiter(std::uint32_t cp) noexcept
{
    if (cp <= 0x20 || (cp >= 0x7f && cp <= 0x9f))
        return true;
    if (cp < 0x80)
        return !asciiWord(static_cast<unsigned char>(cp));
    return (cp >= 0x2000 && cp <= 0x206f) || (cp >= 0x3000 && cp <= 0x303f)
        || cp == 0x00a0 || cp == 0x00b7 || cp == 0x00d7 || cp == 0x00f7
        || (cp >= 0x2010 && cp <= 0x2027);
}

std::string foldedAscii(std::string_view text)
{
    std::string result(text);
    for (char& ch : result) {
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    }
    return result;
}

} // namespace

LexicalIndex::LexicalIndex(Options options)
    : m_options(options)
{
    if (!std::isfinite(m_options.k1) || m_options.k1 <= 0.0)
        m_options.k1 = 1.2;
    if (!std::isfinite(m_options.b) || m_options.b < 0.0 || m_options.b > 1.0)
        m_options.b = 0.75;
}

LexicalIndex::StatisticsBuilder::StatisticsBuilder(std::string_view query)
    : m_queryTerms(LexicalIndex::tokenize(query))
{
    for (const auto& term : m_queryTerms)
        m_maxQueryBytes = std::max(m_maxQueryBytes, term.size());
    std::ranges::sort(m_queryTerms);
    m_queryTerms.erase(std::unique(m_queryTerms.begin(), m_queryTerms.end()), m_queryTerms.end());
}

void LexicalIndex::StatisticsBuilder::acceptToken(std::string token)
{
    ++m_length;
    if (std::ranges::binary_search(m_queryTerms, token))
        ++m_termFrequency[std::move(token)];
}

void LexicalIndex::StatisticsBuilder::flushAscii()
{
    if (m_asciiLength == 0) return;
    ++m_length;
    if (m_asciiLength <= m_maxQueryBytes && std::ranges::binary_search(m_queryTerms, m_asciiToken))
        ++m_termFrequency[m_asciiToken];
    m_asciiToken.clear();
    m_asciiLength = 0;
}

void LexicalIndex::StatisticsBuilder::acceptCodePoint(char32_t cp)
{
    if (cjk(cp)) {
        const QString character = QString::fromUcs4(&cp, 1);
        flushAscii();
        if (!m_cjkPending.isEmpty()) {
            acceptToken(m_cjkPending.toUtf8().toStdString());
            acceptToken((m_cjkPending + character).toUtf8().toStdString());
        }
        m_cjkPending = character;
    } else {
        if (!m_cjkPending.isEmpty()) {
            acceptToken(m_cjkPending.toUtf8().toStdString());
            m_cjkPending.clear();
        }
        if (cp < 0x80 && asciiWord(static_cast<unsigned char>(cp))) {
            ++m_asciiLength;
            if (m_asciiLength <= m_maxQueryBytes) m_asciiToken.push_back(static_cast<char>(cp >= 'A' && cp <= 'Z' ? cp - 'A' + 'a' : cp));
        } else {
            flushAscii();
            if (!delimiter(cp)) acceptToken(QString::fromUcs4(&cp, 1).toUtf8().toStdString());
        }
    }
}

void LexicalIndex::StatisticsBuilder::feed(QStringView text)
{
    if (m_finished) return;
    for (const QChar ch : text) {
        if (m_highSurrogate) {
            const char16_t high = std::exchange(m_highSurrogate, 0);
            if (ch.isLowSurrogate()) {
                acceptCodePoint(QChar::surrogateToUcs4(high, ch.unicode()));
                continue;
            }
            acceptCodePoint(0xfffd);
        }
        if (ch.isHighSurrogate()) m_highSurrogate = ch.unicode();
        else acceptCodePoint(ch.isLowSurrogate() ? 0xfffd : ch.unicode());
    }
}

LexicalIndex::Statistics LexicalIndex::StatisticsBuilder::finish()
{
    if (!m_finished) {
        if (m_highSurrogate) acceptCodePoint(0xfffd);
        flushAscii();
        if (!m_cjkPending.isEmpty()) acceptToken(m_cjkPending.toUtf8().toStdString());
        m_cjkPending.clear();
        m_finished = true;
    }
    return {m_length, std::move(m_termFrequency)};
}

std::vector<std::string> LexicalIndex::tokenize(std::string_view text)
{
    std::vector<std::string> terms;
    std::vector<std::string> cjkRun;
    const auto flushCjk = [&] {
        for (std::size_t i = 0; i < cjkRun.size(); ++i) {
            terms.push_back(cjkRun[i]);
            if (i + 1 < cjkRun.size())
                terms.push_back(cjkRun[i] + cjkRun[i + 1]);
        }
        cjkRun.clear();
    };

    for (std::size_t i = 0; i < text.size();) {
        const CodePoint cp = nextCodePoint(text, i);
        if (cjk(cp.value)) {
            cjkRun.emplace_back(text.substr(i, cp.bytes));
            i += cp.bytes;
            continue;
        }
        if (cp.value < 0x80 && asciiWord(static_cast<unsigned char>(cp.value))) {
            flushCjk();
            const std::size_t start = i;
            do {
                ++i;
            } while (i < text.size() && static_cast<unsigned char>(text[i]) < 0x80
                && asciiWord(static_cast<unsigned char>(text[i])));
            terms.push_back(foldedAscii(text.substr(start, i - start)));
            continue;
        }
        flushCjk();
        if (!delimiter(cp.value))
            terms.emplace_back(text.substr(i, cp.bytes));
        i += cp.bytes;
    }
    flushCjk();
    return terms;
}

void LexicalIndex::eraseLocked(const std::string& id)
{
    const auto found = m_documents.find(id);
    if (found == m_documents.end())
        return;
    m_totalLength -= found->second.length;
    for (const auto& [term, _] : found->second.termFrequency) {
        const auto postings = m_postings.find(term);
        if (postings == m_postings.end())
            continue;
        postings->second.erase(id);
        if (postings->second.empty())
            m_postings.erase(postings);
    }
    m_documents.erase(found);
}

void LexicalIndex::upsert(std::string_view documentId, std::string_view text)
{
    if (documentId.empty())
        return;
    Document document;
    for (std::string& term : tokenize(text))
        ++document.termFrequency[std::move(term)];
    for (const auto& [_, frequency] : document.termFrequency)
        document.length += frequency;

    const std::string id(documentId);
    std::unique_lock lock(m_mutex);
    eraseLocked(id);
    m_totalLength += document.length;
    for (const auto& [term, frequency] : document.termFrequency)
        m_postings[term].emplace(id, frequency);
    m_documents.emplace(id, std::move(document));
}

void LexicalIndex::upsert(std::string_view documentId, Statistics statistics)
{
    if (documentId.empty())
        return;
    Document document;
    document.length = statistics.length;
    document.termFrequency = std::move(statistics.termFrequency);
    const std::string id(documentId);
    std::unique_lock lock(m_mutex);
    eraseLocked(id);
    m_totalLength += document.length;
    for (const auto& [term, frequency] : document.termFrequency)
        m_postings[term].emplace(id, frequency);
    m_documents.emplace(id, std::move(document));
}

bool LexicalIndex::remove(std::string_view documentId)
{
    std::unique_lock lock(m_mutex);
    const std::string id(documentId);
    if (!m_documents.contains(id))
        return false;
    eraseLocked(id);
    return true;
}

std::vector<LexicalHit> LexicalIndex::search(std::string_view query, std::size_t limit) const
{
    if (limit == 0)
        return {};
    const std::vector<std::string> tokens = tokenize(query);
    if (tokens.empty())
        return {};
    std::shared_lock lock(m_mutex);
    if (m_documents.empty())
        return {};

    std::vector<std::string> queryTerms;
    queryTerms.reserve(tokens.size());
    for (const auto& token : tokens) {
        if (std::ranges::find(queryTerms, token) == queryTerms.end())
            queryTerms.push_back(token);
    }

    const double count = static_cast<double>(m_documents.size());
    const double averageLength = static_cast<double>(m_totalLength) / count;
    std::unordered_map<std::string, double> scores;
    for (const std::string& term : queryTerms) {
        const auto posting = m_postings.find(term);
        if (posting == m_postings.end())
            continue;
        const double df = static_cast<double>(posting->second.size());
        const double idf = std::log1p((count - df + 0.5) / (df + 0.5));
        for (const auto& [id, frequency] : posting->second) {
            const double length = static_cast<double>(m_documents.at(id).length);
            const double norm = averageLength > 0.0 ? length / averageLength : 0.0;
            const double tf = static_cast<double>(frequency);
            scores[id] += idf * (tf * (m_options.k1 + 1.0))
                / (tf + m_options.k1 * (1.0 - m_options.b + m_options.b * norm));
        }
    }

    std::vector<LexicalHit> hits;
    hits.reserve(scores.size());
    for (const auto& [id, score] : scores)
        hits.push_back({id, score});
    std::ranges::sort(hits, [](const LexicalHit& a, const LexicalHit& b) {
        return a.score != b.score ? a.score > b.score : a.documentId < b.documentId;
    });
    if (hits.size() > limit)
        hits.resize(limit);
    return hits;
}

std::size_t LexicalIndex::documentCount() const
{
    std::shared_lock lock(m_mutex);
    return m_documents.size();
}

} // namespace ws
