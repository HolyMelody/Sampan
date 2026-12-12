#include "NameSearch.h"

#include "TextUtil.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace ws {

std::atomic<double> g_lastBuildMs {0};
std::atomic<double> g_lastScanMs {0};
std::atomic<long long> g_lastSeenEntries {0};
std::atomic<long long> g_lastCountedEntries {0};
std::atomic<long long> g_lastSlices {0};
std::atomic<long long> g_lastNamesScanned {0};
std::atomic<long long> g_lastBitsSet {0};
std::atomic<long long> g_lastHiddenMatches {0};
std::atomic<long long> g_lastExcludedMatches {0};

namespace {

// SAMPAN_BITS_HASH=1: a fingerprint of the name bits after a pass, printed to
// stderr. Two runs of one query over one snapshot must agree on it; when they
// do not, the pass itself is the thing that moves, not the entry pass after.
bool bitsHashOn()
{
    static const bool on = std::getenv("SAMPAN_BITS_HASH") != nullptr;
    return on;
}

std::uint64_t bitsHash(const std::vector<std::uint64_t>& words)
{
    std::uint64_t hash = 1469598103934665603ull;
    for (const std::uint64_t word : words) {
        hash ^= word;
        hash *= 1099511628211ull;
    }
    return hash;
}

// SAMPAN_NO_WORST=1: build a NameHit for every match, as before the heap's
// worst-kept-score test was asked first on the number. The A/B for that test.
bool worstScoreTestOn()
{
    static const bool on = std::getenv("SAMPAN_NO_WORST") == nullptr;
    return on;
}

constexpr std::size_t kSliceSize = 16384; // divides FileIndex::kChunkSize
static_assert(FileIndex::kChunkSize % kSliceSize == 0);

constexpr int kLowPriorityCost = 35; // under system, program and tool folders

// SAMPAN_TALLY_MASK=0: count the kinds of a match by looking its extension up
// (the pass as it was), for A/B and for going back. On otherwise: the name pass
// leaves a mask per name, and a match is counted by a bit test. Read once.
bool tallyMaskOn()
{
    static const bool on = [] {
        const char* value = std::getenv("SAMPAN_TALLY_MASK");
        return value == nullptr || std::string_view(value) != "0";
    }();
    return on;
}

// SAMPAN_NAME_SCAN=region: scan a whole chunk of names once and map every hit
// back to the name it falls in. Off by default: measured on the 2.2M-name index
// it was slower (build 37.9 against 27.6 for a, 18.4 against 13.8 for png) and
// it lost matches at the edges, so the per-name pass stays the one that runs.
bool nameScanRegionOn()
{
    static const bool region = [] {
        const char* value = std::getenv("SAMPAN_NAME_SCAN");
        return value != nullptr && std::string_view(value) == "region";
    }();
    return region;
}

// Ranking signals that do not depend on the query.
int staticBonus(const EntryScan& e) noexcept
{
    int bonus = 0;
    if (e.isDir())
        bonus += 2;
    if (e.flags & EntryFlag::LowPriority)
        bonus -= kLowPriorityCost;
    if (e.flags & EntryFlag::Hidden)
        bonus -= 15;
    return bonus;
}

// What a file of a type listed first (PreferredTypes) scores more; 0 for
// any other. Named just what was typed, it is the program asked for: what
// being in a program folder took off is given back. Asked for matches only.
int preferredBonus(const FileIndex& index, const EntryScan& e, const NameMatcher& matcher, const PreferredTypes& preferred)
{
    std::size_t extLength = 0;
    const std::string_view name = index.fileName(e, extLength);
    if (extLength == 0 || !preferred.has(name.substr(name.size() - extLength)))
        return 0;
    int bonus = PreferredTypes::kBonus;
    if ((e.flags & EntryFlag::LowPriority) && matcher.isExactName(name, false))
        bonus += kLowPriorityCost;
    return bonus;
}

// When written, as the order wants it: the larger the sooner. Oldest first
// turns the time round; a time not known (0) comes last both ways.
template <RankBy By> constexpr std::uint32_t timeKey(FileTime modified) noexcept
{
    if constexpr (By == RankBy::Oldest)
        return modified == 0 ? 0 : ~modified;
    else
        return modified;
}

// By how well they match, a tie to the one written last; or by when they
// were written, a tie to the better match. Then by id, so that the order
// never depends on how the slices were split.
template <RankBy By> bool better(const NameHit& a, const NameHit& b) noexcept
{
    if constexpr (By == RankBy::Match) {
        if (a.fuzzy != b.fuzzy)
            return !a.fuzzy; // normal hits always rank before fuzzy-only hits
        if (a.score != b.score)
            return a.score > b.score;
        if (a.modified != b.modified)
            return a.modified > b.modified;
    } else {
        if (a.modified != b.modified)
            return timeKey<By>(a.modified) > timeKey<By>(b.modified);
        if (a.score != b.score)
            return a.score > b.score;
    }
    return a.id < b.id;
}

// Fixed-capacity min-heap holding the best hits seen so far.
template <RankBy By> class TopK {
public:
    explicit TopK(std::size_t capacity)
        : m_capacity(capacity)
    {
        m_heap.reserve(capacity);
    }

    // Whether a hit could still make it, from what is known before its last
    // adjustments (they only lower the score).
    bool mayAccept(int score, FileTime modified) const noexcept
    {
        if (m_heap.size() < m_capacity)
            return true;
        if constexpr (By == RankBy::Match)
            return score >= m_heap.front().score;
        else
            return timeKey<By>(modified) >= timeKey<By>(m_heap.front().modified);
    }

    void push(const NameHit& hit)
    {
        if (m_heap.size() < m_capacity) {
            m_heap.push_back(hit);
            std::push_heap(m_heap.begin(), m_heap.end(), better<By>);
        } else if (better<By>(hit, m_heap.front())) {
            std::pop_heap(m_heap.begin(), m_heap.end(), better<By>);
            m_heap.back() = hit;
            std::push_heap(m_heap.begin(), m_heap.end(), better<By>);
        }
    }

    std::vector<NameHit> take() { return std::move(m_heap); }

private:
    std::size_t m_capacity;
    std::vector<NameHit> m_heap;
};

// A plain name's own match score for one literal term: score()'s literal
// branch, whole — with no wildcard, regex or fuzzy term beside it, no folder
// term and no exclusion, and a name without Chinese characters, that is all
// the matcher adds to it (its pinyin and initials readings are tried only on
// such a name, and are the caller's gate). kNoScore: the term is not in it.
constexpr std::uint8_t kNoScore = 0xFF;
constexpr std::uint8_t kSlowName = 0x80; // a name with Chinese characters: the matcher still scores it
constexpr std::uint8_t kScoreMost = 0x7F;

std::uint8_t plainNameScore(std::string_view name, std::size_t extLength, std::string_view term) noexcept
{
    std::size_t pos = text::findFoldedPadded(name, term);
    if (pos == text::npos)
        return kNoScore;
    int score = 4; // inside a word
    if (pos == 0) {
        score = 30; // the name starts with it ("a" for a.txt)
    } else {
        // The occurrence that starts a word, looked for a few places on: "my_a_file" > "deportation".
        for (int tries = 0; tries < 4 && pos != text::npos; ++tries) {
            if (text::isWordStart(name, pos)) {
                score = 18;
                break;
            }
            pos = text::findFolded(name, term, pos + 1);
        }
    }
    // The whole name, with or without its extension: "readme" for README.md.
    const std::size_t stem = extLength > 0 && name.size() > extLength + 1 ? name.size() - extLength - 1 : name.size();
    if (text::equalsFolded(name, term))
        score += 60;
    else if (stem < name.size() && text::equalsFolded(name.substr(0, stem), term))
        score += 45;
    score += static_cast<int>(25 * std::min(term.size(), name.size()) / name.size());
    return static_cast<std::uint8_t>(std::min(score, static_cast<int>(kScoreMost)));
}

// The most an entry's own kind and a listed type add to a match (staticBonus,
// preferredBonus): +2 a folder, +12 a file of a type listed first — a file in a
// system folder that is that very name gets back what the folder took off, and
// that is the same 12, never more.
std::uint8_t bonusRoom(bool isDir, bool preferredFile) noexcept { return isDir ? 2 : preferredFile ? 12 : 0; }

// The least an entry's depth takes off (min(depth, 12)), read off the band a
// v12 snapshot keeps with every entry: 0: two or less, 1: three to five, 2:
// six or more. No band (an index without the column): nothing taken off, and
// the bound is the looser for it, never wrong.
std::uint8_t depthRoom(std::uint8_t prior) noexcept
{
    switch (prior & PriorClass::DepthMask) {
    case 1:
        return 3;
    case 2:
        return 6;
    default:
        return 0;
    }
}

// Which of the index's stored names pass a test: a bit for each byte of the
// name storage, set where such a name starts. A search tests each distinct
// name once this way (a third of the names on a disk are distinct: index.js,
// __init__.py...), reading the names in the order they are stored; the pass
// over the entries then only looks at a bit for most of them. That pass is
// what costs: matching every entry's name took 10 ms for 3.3 million items,
// testing the names first and then a bit each about 2.
class NameBits {
public:
    // False when cancelled. `classify(name, fileExtLength, han)` returns
    // NameMatcher::NameCandidate. When `trackFuzzy` is false, the second
    // bitset is untouched (zero overhead for normal searches).
    template <typename Classify>
    bool build(const FileIndex& index, WorkerPool& pool, const std::function<bool()>& isCancelled, bool trackFuzzy,
        Classify&& classify)
    {
        const std::size_t chunks = index.nameChunkCount();
        // Zeroed for this query, every time: the buffer is this query's, not
        // something to be cleared chunk by chunk inside the pool, where a chunk
        // never reached keeps the bits of the query before it. 1.5 MB memset is
        // a fifth of a millisecond, and a bit from another query is a wrong row.
        m_words.assign(chunks * kWordsPerChunk, 0);
        m_hasFuzzy = trackFuzzy;
        if (trackFuzzy)
            m_fuzzyOnly.assign(chunks * kWordsPerChunk, 0);
        std::atomic<bool> cancelled {false};
        // SAMPAN_AUDIT=1: count the names seen and the bits left set, so that a
        // repeat of one query over one snapshot can be shown to agree.
        static const bool audit = std::getenv("SAMPAN_AUDIT") != nullptr;
        std::atomic<long long> namesHere {0};
        std::atomic<long long> bitsHere {0};
        pool.parallelFor(chunks, [&](std::size_t chunk) {
            if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            long long names = 0;
            long long bits = 0;
            index.forEachName(chunk, [&](std::uint32_t offset, std::string_view name) {
                if (audit)
                    ++names;
                const auto kind = classify(name, index.nameExtLength(offset), index.nameHasHan(offset));
                if (kind != NameMatcher::NameCandidate::None) {
                    const std::size_t bit = bitOf(offset);
                    const std::uint64_t mask = std::uint64_t {1} << (bit & 63);
                    m_words[bit >> 6] |= mask;
                    if (audit)
                        ++bits;
                    if (trackFuzzy && kind == NameMatcher::NameCandidate::FuzzyOnly)
                        m_fuzzyOnly[bit >> 6] |= mask;
                }
            });
            if (audit) {
                namesHere.fetch_add(names, std::memory_order_relaxed);
                bitsHere.fetch_add(bits, std::memory_order_relaxed);
            }
        });
        if (audit) {
            g_lastNamesScanned.store(namesHere.load(), std::memory_order_relaxed);
            g_lastBitsSet.store(bitsHere.load(), std::memory_order_relaxed);
        }
        if (bitsHashOn())
            std::fprintf(stderr, "bitshash build %016llx\n",
                static_cast<unsigned long long>(bitsHash(m_words)));
        return !cancelled.load();
    }

    // The same pass for one plain term (NameSearchOptions::fastTerm): a bit for
    // the names the term is in, and beside the bit the score that name matches
    // with — computed here (plainNameScore) for a name without Chinese
    // characters, which is the whole of what the matcher would add to it, and
    // kSlowName for one with them, which the matcher still scores itself. Names
    // without the term are ruled out, the matcher not asked (its other readings
    // are what the caller's gate leaves out).
    bool buildPlain(const FileIndex& index, WorkerPool& pool, const std::function<bool()>& isCancelled,
        const NameMatcher& matcher, const std::string& term, const PreferredTypes& preferred)
    {
        return buildPlain(index, pool, isCancelled, matcher, term, preferred, false,
            [](std::string_view, std::size_t) { return std::uint16_t {0}; });
    }

    // The same, with each matching name's kinds (TallyMap::maskOf) kept beside
    // its score: the entry pass then counts a match by a bit test instead of
    // looking its extension up again, for every one of the million matches a
    // letter like "a" has. `kindOf(name, extLength)`: no allocation.
    template <typename KindOf>
    bool buildPlain(const FileIndex& index, WorkerPool& pool, const std::function<bool()>& isCancelled,
        const NameMatcher& matcher, const std::string& term, const PreferredTypes& preferred, bool trackKinds,
        KindOf&& kindOf)
    {
        const std::size_t chunks = index.nameChunkCount();
        // Owned per query, always zero: see build() above. m_score and
        // m_kindMask are still reused — both are read only for a bit m_words
        // says is set, and a bit is set only after its score is written, and
        // that holds only because m_words starts empty every query.
        m_words.assign(chunks * kWordsPerChunk, 0);
        m_hasFuzzy = false;
        m_fast = true;
        const std::size_t bitsHere = kWordsPerChunk * 64;
        if (m_score.size() < chunks * bitsHere)
            m_score.resize(chunks * bitsHere);
        if (trackKinds && m_kindMask.size() < chunks * bitsHere)
            m_kindMask.resize(chunks * bitsHere);
        m_hasPreferred = !preferred.empty();
        if (m_hasPreferred)
            m_preferred.resize(chunks * kWordsPerChunk);
        std::atomic<bool> cancelled {false};
        // Two ways over the names, one pass either way: per name (a folded
        // search each, the setup paid once per name) or per chunk (one scan of
        // the whole run of names, each hit mapped back to the name it falls
        // in). SAMPAN_NAME_SCAN=name keeps the first, for an A/B.
        const bool scanRegion = nameScanRegionOn() && !term.empty();
        // Thread-local: one chunk's hits at a time, reused.
        thread_local std::vector<std::uint32_t> hits;
        // SAMPAN_AUDIT=1: count what this pass saw and set, so that repeating a
        // query over one snapshot can be shown to give the same numbers.
        static const bool audit = std::getenv("SAMPAN_AUDIT") != nullptr;
        std::atomic<long long> namesHere {0};
        std::atomic<long long> bitsSetHere {0};
        pool.parallelFor(chunks, [&](std::size_t chunk) {
            if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            // m_words is already empty here (assigned above); m_score and
            // m_kindMask are not cleared: both are read only for a bit m_words
            // says is set, and a bit is set only after both are written.
            if (m_hasPreferred)
                std::fill_n(m_preferred.data() + chunk * kWordsPerChunk, kWordsPerChunk, 0);
            if (scanRegion) {
                hits.clear();
                text::collectFoldedHits(index.nameChunk(chunk), term, hits);
                // One word per name: where it starts, and whether it has Chinese
                // characters. The names the scan found nothing in are then two
                // integer compares, not a header read and a folded search.
                const std::vector<std::uint32_t>& starts = index.nameStarts(chunk);
                const auto chunkBase = static_cast<std::uint32_t>(chunk << FileIndex::kNameChunkBits);
                const std::uint32_t termLength = static_cast<std::uint32_t>(term.size());
                std::size_t next = 0;
                for (const std::uint32_t start : starts) {
                    const std::uint32_t offset = start & 0x7FFFFFFFu;
                    const std::uint32_t absolute = chunkBase + offset;
                    const std::size_t extLength = index.nameExtLength(absolute);
                    std::string_view name {};
                    std::uint8_t score = kNoScore;
                    if (start & 0x80000000u) {
                        // A name with Chinese characters is matched by the matcher
                        // whatever its bytes hold (pinyin and initials readings).
                        name = index.nameAt(absolute);
                        if (matcher.classifyName(name, extLength, true) != NameMatcher::NameCandidate::None)
                            score = kSlowName;
                    } else {
                        while (next < hits.size() && hits[next] < offset)
                            ++next;
                        if (next == hits.size())
                            continue; // nothing left to find in this chunk's names
                        // The hits that start inside this name and end inside it.
                        name = index.nameAt(absolute);
                        const std::uint32_t end = offset + static_cast<std::uint32_t>(name.size());
                        const std::size_t first = next;
                        std::size_t last = next;
                        while (last < hits.size() && hits[last] + termLength <= end)
                            ++last;
                        next = last;
                        if (first == last)
                            continue;
                        // plainNameScore()'s literal branch, off the positions the
                        // scan already found instead of searching the name again.
                        score = 4; // inside a word
                        if (hits[first] == offset) {
                            score = 30; // the name starts with it
                        } else {
                            for (std::size_t k = first; k < last && k < first + 4; ++k) {
                                if (text::isWordStart(name, hits[k] - offset)) {
                                    score = 18;
                                    break;
                                }
                            }
                        }
                        const std::size_t stem
                            = extLength > 0 && name.size() > extLength + 1 ? name.size() - extLength - 1 : name.size();
                        if (text::equalsFolded(name, term))
                            score = static_cast<std::uint8_t>(score + 60);
                        else if (stem < name.size() && text::equalsFolded(name.substr(0, stem), term))
                            score = static_cast<std::uint8_t>(score + 45);
                        score = static_cast<std::uint8_t>(
                            score + 25 * std::min(term.size(), name.size()) / name.size());
                        if (score > kScoreMost)
                            score = kScoreMost;
                    }
                    if (score == kNoScore)
                        continue;
                    const std::size_t bit = bitOf(absolute);
                    m_score[bit] = score;
                    m_words[bit >> 6] |= std::uint64_t {1} << (bit & 63);
                    if (trackKinds)
                        m_kindMask[bit] = kindOf(name, extLength);
                    if (m_hasPreferred && extLength > 0 && preferred.has(name.substr(name.size() - extLength)))
                        m_preferred[bit >> 6] |= std::uint64_t {1} << (bit & 63);
                }
                return;
            }
            index.forEachName(chunk, [&](std::uint32_t offset, std::string_view name) {
                if (audit)
                    namesHere.fetch_add(1, std::memory_order_relaxed);
                const std::size_t extLength = index.nameExtLength(offset);
                std::uint8_t score = kNoScore;
                if (index.nameHasHan(offset)) {
                    if (matcher.classifyName(name, extLength, true) != NameMatcher::NameCandidate::None)
                        score = kSlowName;
                } else {
                    score = plainNameScore(name, extLength, term);
                }
                if (score == kNoScore)
                    return;
                const std::size_t bit = bitOf(offset);
                m_score[bit] = score;
                m_words[bit >> 6] |= std::uint64_t {1} << (bit & 63);
                if (audit)
                    bitsSetHere.fetch_add(1, std::memory_order_relaxed);
                if (trackKinds)
                    m_kindMask[bit] = kindOf(name, extLength);
                if (m_hasPreferred && extLength > 0 && preferred.has(name.substr(name.size() - extLength)))
                    m_preferred[bit >> 6] |= std::uint64_t {1} << (bit & 63);
            });
        });
        if (audit) {
            g_lastNamesScanned.store(namesHere.load(std::memory_order_relaxed), std::memory_order_relaxed);
            g_lastBitsSet.store(bitsSetHere.load(std::memory_order_relaxed), std::memory_order_relaxed);
        }
        if (bitsHashOn())
            std::fprintf(stderr, "bitshash plain %016llx\n",
                static_cast<unsigned long long>(bitsHash(m_words)));
        return !cancelled.load();
    }

    // The name's own score (with buildPlain), or kNoScore/kSlowName.
    std::uint8_t scoreAt(std::uint32_t nameOffset) const noexcept { return m_score[bitOf(nameOffset)]; }

    // The kinds that name is of (buildPlain with trackKinds, TallyMap::maskOf).
    std::uint16_t kindMaskAt(std::uint32_t nameOffset) const noexcept { return m_kindMask[bitOf(nameOffset)]; }

    // Whether the name's extension is one of PreferredTypes.
    bool preferredName(std::uint32_t nameOffset) const noexcept
    {
        if (!m_hasPreferred)
            return false;
        const std::size_t bit = bitOf(nameOffset);
        return (m_preferred[bit >> 6] >> (bit & 63)) & 1;
    }

    bool has(std::uint32_t nameOffset) const noexcept
    {
        const std::size_t bit = bitOf(nameOffset);
        return (m_words[bit >> 6] >> (bit & 63)) & 1;
    }

    bool isFuzzyOnly(std::uint32_t nameOffset) const noexcept
    {
        if (!m_hasFuzzy)
            return false;
        const std::size_t bit = bitOf(nameOffset);
        return (m_fuzzyOnly[bit >> 6] >> (bit & 63)) & 1;
    }

    // One per searching thread, reused.
    static NameBits& forThisThread()
    {
        thread_local NameBits bits;
        return bits;
    }

private:
    // A stored name takes 3 bytes at least (FileIndex::storeName), so a bit
    // for every third byte of a chunk is one per name at most: 1.2 MB for
    // 29 MB of names. Each chunk has words of its own (a thread each).
    static constexpr std::size_t kMinRecord = 3;
    static constexpr std::size_t kWordsPerChunk = (FileIndex::kNameChunkSize / kMinRecord + 63) / 64;
    static std::size_t bitOf(std::uint32_t offset) noexcept
    {
        return (offset >> FileIndex::kNameChunkBits) * kWordsPerChunk * 64
            + (offset & (FileIndex::kNameChunkSize - 1)) / kMinRecord;
    }

    bool m_hasFuzzy = false;
    bool m_fast = false; // m_score holds buildPlain's scores
    bool m_hasPreferred = false;
    std::vector<std::uint64_t> m_words;
    std::vector<std::uint64_t> m_fuzzyOnly;
    std::vector<std::uint8_t> m_score; // with buildPlain: a byte per bit position (scores, kSlowName)
    std::vector<std::uint16_t> m_kindMask; // with buildPlain and trackKinds: TallyMap::maskOf per bit
    std::vector<std::uint64_t> m_preferred; // a bit per name whose extension is of PreferredTypes
};

// The best `limit` of `hits`, best first. Picked, then only those sorted:
// ws's limit (50 000) is met by all the slices' hits together, two million
// for "a", which a partial sort took 60 ms for, a selection a few.
template <typename Order> void keepBest(std::vector<NameHit>& hits, std::size_t limit, const Order& order)
{
    if (hits.size() > limit) {
        std::nth_element(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(limit), hits.end(), order);
        hits.resize(limit);
    }
    std::sort(hits.begin(), hits.end(), order);
}

// Fixed-capacity min-heap holding the best hits seen so far, by `order`
// (a comparator: whether the first hit goes before the second). With room
// for all there are to see (`most`: a slice's entries, where ws's limit
// is larger), it keeps them all as they come, in no order: the merge
// picks the best of all (keepBest). Room is taken as it fills, not for
// the limit at once: ws's 55 000 for each of 450 heaps (two a slice) was
// 370 MB more for one search, nearly all of it never used.
template <typename Order> class TopHits {
public:
    TopHits(std::size_t capacity, std::size_t most, const Order& order)
        : m_capacity(capacity)
        , m_all(capacity >= most)
        , m_order(order)
    {
        m_heap.reserve(std::min(capacity, kFirstRoom));
    }

    // Whether a hit could still make it, from what is known before its last
    // adjustments (they only lower the score).
    bool mayAccept(const NameHit& hit) const noexcept
    {
        return m_heap.size() < m_capacity || m_order(hit, m_heap.front());
    }

    // In RankBy::Match, m_heap.front() is the worst hit kept; if it is non-fuzzy,
    // all `m_capacity` slots are filled with normal hits and no fuzzy-only hit
    // can enter the heap.
    bool fullOfNonFuzzy() const noexcept
    {
        return !m_all && m_heap.size() >= m_capacity && !m_heap.front().fuzzy;
    }

    // The score under which nothing can get in, read before a hit is built: the
    // worst one kept, when it is not fuzzy-only (a normal hit always ranks
    // before one). `INT_MIN` while there is room. Equal scores may still win on
    // time or id, so the caller tests `<` this, never `<=`.
    int worstKeptScore() const noexcept
    {
        return fullOfNonFuzzy() ? m_heap.front().score : std::numeric_limits<int>::min();
    }

    // The worst score it holds once all its room is taken (the limit-th of what
    // it saw), and the least one can be: the one no other hit can beat.
    int floorScore() const noexcept
    {
        if (m_all || m_heap.size() < m_capacity)
            return std::numeric_limits<int>::min();
        return m_heap.front().score;
    }

    void push(const NameHit& hit)
    {
        if (m_all) {
            m_heap.push_back(hit);
        } else if (m_heap.size() < m_capacity) {
            m_heap.push_back(hit);
            std::push_heap(m_heap.begin(), m_heap.end(), m_order);
        } else if (m_order(hit, m_heap.front())) {
            std::pop_heap(m_heap.begin(), m_heap.end(), m_order);
            m_heap.back() = hit;
            std::push_heap(m_heap.begin(), m_heap.end(), m_order);
        }
    }

    std::vector<NameHit> take() { return std::move(m_heap); }

private:
    static constexpr std::size_t kFirstRoom = 1024; // the launcher's lists fit
    std::size_t m_capacity;
    bool m_all;
    const Order& m_order;
    std::vector<NameHit> m_heap;
};

// ---- the orders a list can be in (SortOrder) ---------------------------------------

// As the rank says (RankBy): the match, or the time written.
template <RankBy By> struct RankOrder {
    bool operator()(const NameHit& a, const NameHit& b) const noexcept { return better<By>(a, b); }
};

// By size, a size not known (and every folder) last either way; then as a match.
struct SizeOrder {
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.size != b.size) {
            if (a.size == kUnknownSize || b.size == kUnknownSize)
                return b.size == kUnknownSize;
            return descending ? a.size > b.size : a.size < b.size;
        }
        return better<RankBy::Match>(a, b);
    }
};

// Names (WTF-8), ASCII case aside, byte by byte: the order of their code points.
int compareNames(std::string_view a, std::string_view b) noexcept
{
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char x = text::fold(a[i]);
        const unsigned char y = text::fold(b[i]);
        if (x != y)
            return x < y ? -1 : 1;
    }
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

struct NameOrder {
    const FileIndex& index;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.id == b.id)
            return false;
        const int c = compareNames(index.name(a.id), index.name(b.id));
        if (c != 0)
            return descending ? c > 0 : c < 0;
        return a.id < b.id;
    }
};

// By type: the extension (ASCII case aside), then the name. A folder or a
// file with no extension has none, so it comes before "7z" ascending.
struct TypeOrder {
    const FileIndex& index;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.id == b.id)
            return false;
        int c = compareNames(extensionOf(a.id), extensionOf(b.id));
        if (c == 0)
            c = compareNames(index.name(a.id), index.name(b.id));
        if (c != 0)
            return descending ? c > 0 : c < 0;
        return a.id < b.id;
    }

private:
    std::string_view extensionOf(EntryId id) const noexcept
    {
        const Entry& e = index.entry(id);
        if (e.isDir())
            return {};
        std::size_t extLength = 0;
        const std::string_view name = index.fileName(e, extLength);
        return name.substr(name.size() - extLength);
    }
};

struct CreatedOrder {
    const FileIndex& index;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        const FileTime x = knownTime(index.created(a.id)), y = knownTime(index.created(b.id));
        if (x != y) {
            if (x == 0 || y == 0)
                return y == 0;
            return descending ? x > y : x < y;
        }
        return better<RankBy::Match>(a, b);
    }
};

struct FolderOrder {
    const FileIndex& index;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        const EntryId x = index.scan(a.id).parent, y = index.scan(b.id).parent;
        const auto name = [&](EntryId id) { return id == kNoEntry ? std::string_view() : index.name(id); };
        const int compared = compareNames(name(x), name(y));
        return compared != 0 ? (descending ? compared > 0 : compared < 0) : NameOrder {index, descending}(a, b);
    }
};

// The folders in the order of their paths: each folder's place in a walk
// of the tree, roots and children by name (ASCII case aside), parents
// before what is in them. One number a slot (folders alone mean anything):
// a comparison by path is then two reads, not two paths built. Made once
// per search in that order; 425 000 folders take some tens of milliseconds,
// which building a path per comparison took seconds for (measured on 3.3
// million entries: 5 s a browse, now under 100 ms).
std::vector<std::uint32_t> folderRanks(const FileIndex& index)
{
    std::vector<std::uint32_t> ranks(index.slotCount(), 0);
    std::vector<EntryId> stack;
    std::vector<EntryId> children;
    const auto pushSorted = [&](std::vector<EntryId>& folders) {
        std::sort(folders.begin(), folders.end(), [&](EntryId a, EntryId b) {
            const int c = compareNames(index.name(a), index.name(b));
            return c != 0 ? c < 0 : a < b;
        });
        for (auto it = folders.rbegin(); it != folders.rend(); ++it) // the first on top
            stack.push_back(*it);
    };
    std::vector<EntryId> roots(index.roots());
    std::erase_if(roots, [&](EntryId r) { return index.scan(r).isDeleted(); });
    pushSorted(roots);
    std::uint32_t next = 1;
    while (!stack.empty()) {
        const EntryId folder = stack.back();
        stack.pop_back();
        ranks[folder] = next++;
        children.clear();
        for (EntryId c = index.entry(folder).firstChild(); c != kNoEntry; c = index.entry(c).nextSibling) {
            const Entry& e = index.entry(c);
            if (e.isDir() && !e.isDeleted())
                children.push_back(c);
        }
        pushSorted(children);
    }
    return ranks;
}

// By the folder each is in (its path, ASCII case aside: folderRanks), then
// by name: a folder's files stay together.
struct PathOrder {
    const FileIndex& index;
    const std::vector<std::uint32_t>& ranks;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.id == b.id)
            return false;
        const EntryId pa = index.scan(a.id).parent;
        const EntryId pb = index.scan(b.id).parent;
        int c = 0;
        if (pa != pb) {
            const std::uint32_t ra = pa == kNoEntry ? 0 : ranks[pa];
            const std::uint32_t rb = pb == kNoEntry ? 0 : ranks[pb];
            c = ra < rb ? -1 : ra > rb ? 1 : 0;
        }
        if (c == 0)
            c = compareNames(index.name(a.id), index.name(b.id));
        if (c != 0)
            return descending ? c > 0 : c < 0;
        return a.id < b.id;
    }
};

// Whether an entry lies under one of some folders (sorted ids), remembered
// by its parent: siblings ask about the same one.
class UnderAny {
public:
    UnderAny(const FileIndex& index, const std::vector<EntryId>& folders)
        : m_index(index)
        , m_folders(folders)
    {
        m_cache.fill({kNoEntry, false});
    }
    bool operator()(const EntryScan& e)
    {
        const EntryId parent = e.parent;
        if (parent == kNoEntry)
            return false;
        Slot& slot = m_cache[parent & (m_cache.size() - 1)];
        if (slot.parent != parent) {
            bool under = false;
            for (EntryId cur = parent; cur != kNoEntry && !under; cur = m_index.parent(cur))
                under = std::binary_search(m_folders.begin(), m_folders.end(), cur);
            slot = {parent, under};
        }
        return slot.under;
    }

private:
    struct Slot {
        EntryId parent;
        bool under;
    };
    const FileIndex& m_index;
    const std::vector<EntryId>& m_folders;
    std::array<Slot, 4096> m_cache {};
};

// Which kinds (TypeTally) a file is of, by its extension: asked for every
// match, so a lookup by the folded extension, no walk through the kinds.
class TallyMap {
public:
    explicit TallyMap(const TypeTally& tally)
        : m_generation(s_nextGeneration.fetch_add(1, std::memory_order_relaxed) + 1)
    {
        for (std::size_t type = 0; type < tally.types.size(); ++type) {
            const auto kind = static_cast<std::uint16_t>(type);
            const std::vector<std::string>& extensions = tally.types[type].extensions;
            if (std::ranges::find(extensions, std::string_view(kEveryFileExtension)) != extensions.end()) {
                m_everyFile.push_back(kind); // its other extensions are files too: counted once
                continue;
            }
            for (const std::string& extension : extensions) {
                std::vector<std::uint16_t>& of = m_kinds[extension];
                if (std::ranges::find(of, kind) == of.end())
                    of.push_back(kind);
            }
        }
    }
    // `extension` as the name has it; none for one no kind lists.
    //
    // Asked once for every match — 1.5 million times for "a" — so it must not
    // allocate: the extension is folded into a buffer on the stack and looked
    // up in a per-thread memo first (a handful of distinct extensions account
    // for all of them). Only a miss, at most a few dozen per search, goes to
    // the map.
    const std::vector<std::uint16_t>* kindsOf(std::string_view extension) const
    {
        if (extension.empty() || extension.size() > kLongest)
            return nullptr;
        char folded[kLongest];
        const std::size_t length = text::foldAsciiInto(extension, folded);
        const unsigned hash = hashOf(folded, length);
        struct Memo {
            unsigned generation = 0;
            char key[kLongest] {};
            std::size_t length = 0;
            const std::vector<std::uint16_t>* kinds = nullptr;
        };
        thread_local std::array<Memo, kMemoSize> memo;
        Memo& slot = memo[hash & (kMemoSize - 1)];
        if (slot.generation == m_generation && slot.length == length
            && std::memcmp(slot.key, folded, length) == 0)
            return slot.kinds;
        const auto found = m_kinds.find(std::string(folded, length));
        slot.generation = m_generation;
        slot.length = length;
        std::memcpy(slot.key, folded, length);
        slot.kinds = found == m_kinds.end() ? nullptr : &found->second;
        return slot.kinds;
    }
    // The kinds every file is of, whatever its extension.
    const std::vector<std::uint16_t>& everyFile() const noexcept { return m_everyFile; }

    // One mask for the name pass (buildPlain): the kinds this extension is of,
    // so the entry pass adds a bit test and a counter instead of folding,
    // hashing and comparing an extension for every match. Types 0..14 use their
    // own bit; kEveryFileBit stands for the kinds every file is of.
    std::uint16_t maskOf(std::string_view extension) const noexcept
    {
        std::uint16_t mask = 0;
        if (const std::vector<std::uint16_t>* kinds = kindsOf(extension)) {
            for (const std::uint16_t kind : *kinds)
                mask |= static_cast<std::uint16_t>(std::uint16_t {1} << kind);
        }
        if (!m_everyFile.empty())
            mask |= kEveryFileBit;
        return mask;
    }
    static constexpr std::size_t kMaxMaskTypes = 15; // 15 is the every-file bit
    static constexpr std::uint16_t kEveryFileBit = std::uint16_t {1} << 15;

private:
    static constexpr std::size_t kLongest = 32;
    static constexpr std::size_t kMemoSize = 1024;
    static unsigned hashOf(const char* text, std::size_t length) noexcept
    {
        unsigned hash = 2166136261u;
        for (std::size_t i = 0; i < length; ++i)
            hash = (hash ^ static_cast<unsigned char>(text[i])) * 16777619u;
        return hash;
    }
    const unsigned m_generation;
    static inline std::atomic<unsigned> s_nextGeneration {0};
    std::unordered_map<std::string, std::vector<std::uint16_t>> m_kinds;
    std::vector<std::uint16_t> m_everyFile;
};

// The hits in the folder typed in first (NameSearchOptions::insideFirst),
// then the others, each part in `order`: one key more in front of it, so the
// slices' heaps and their merge keep the best of the folder's own first.
template <typename Order> struct InsideFirst {
    Order order;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.inside != b.inside)
            return a.inside;
        return order(a, b);
    }
};

// The one-plain-term pass (NameSearchOptions::fastTerm): the old pass, with a
// name's own score read off in the pass that already reads every stored name
// instead of asked of the matcher for every entry, and an entry only visited
// where its bound — that score, the most its kind and type add, the least its
// depth takes off — can still reach the list. A letter most names hold ("a":
// 1.5 million entries) stops costing a score each. Everything else is the old
// pass's: the same filters, the same skipped and counted sets, the same order,
// and the bound is never under what the old pass scores, so the same list comes
// out. The caller clears fastTerm to have the old pass itself (A/B).
template <typename MakeOrder>
NameSearchOutput searchPlain(const FileIndex& index, const NameMatcher& matcher, const NameSearchOptions& options,
    WorkerPool& pool, const std::function<bool()>& isCancelled, MakeOrder&& makeOrder)
{
    NameSearchOutput output;
    const std::size_t limit = options.limit;
    const std::size_t slotCount = index.slotCount();
    const std::size_t slices = (slotCount + kSliceSize - 1) / kSliceSize;
    const bool apart = options.kindsApart && !options.foldersOnly;
    const bool prefer = !options.preferred.empty() && !options.foldersOnly;
    const bool checkExcluded = !options.excludedExtensions.empty() || !options.excludedFileNames.empty();
    const EntryFilter& filter = options.filter;
    const bool wantSize = filter.bySize() || options.order.key == SortKey::Size;
    const std::size_t parts = std::min(slices, static_cast<std::size_t>(pool.size()));
    const TypeTally* tally = options.tally;
    const std::optional<TallyMap> tallyMap = tally ? std::optional<TallyMap>(std::in_place, *tally) : std::nullopt;
    const std::size_t tallied = tally ? tally->types.size() : 0;
    // Nothing is looked at for the list when nothing of it is wanted: a count alone.
    const bool visiting = !options.countOnly && limit > 0;

    NameBits& bits = NameBits::forThisThread();
    const auto started = std::chrono::steady_clock::now();
    g_lastSeenEntries.store(0, std::memory_order_relaxed);
    g_lastCountedEntries.store(0, std::memory_order_relaxed);
    g_lastSlices.store(0, std::memory_order_relaxed);
    // With the kinds of a name kept in the name pass, a match is counted by a
    // bit test: the extension is folded and looked up once per distinct name,
    // not once per match ("a" has 1.5 million). Left to the old lookup for a
    // tally of more kinds than a mask holds.
    const bool maskKinds = tallyMap.has_value() && tallied <= TallyMap::kMaxMaskTypes && tallyMaskOn();
    if (!bits.buildPlain(index, pool, isCancelled, matcher, options.fastTerm, options.preferred, maskKinds,
            [&](std::string_view name, std::size_t extLength) {
                return maskKinds ? tallyMap->maskOf(name.substr(name.size() - extLength)) : std::uint16_t {0};
            })) {
        output.cancelled = true;
        return output;
    }
    const auto built = std::chrono::steady_clock::now();
    g_lastBuildMs.store(std::chrono::duration<double, std::milli>(built - started).count(), std::memory_order_relaxed);

    std::vector<std::vector<NameHit>> partial(parts);
    std::vector<std::vector<NameHit>> partialFolders(apart ? parts : 0);
    std::atomic<std::size_t> nextSlice {0};
    std::atomic<std::size_t> total {0};
    std::atomic<std::size_t> hiddenFolderTotal {0};
    std::atomic<std::size_t> excludedFileTotal {0};
    std::atomic<std::size_t> folderTotal {0};
    std::vector<std::atomic<std::size_t>> typeTotals(tallied);
    std::atomic<bool> cancelled {false};
    // The worst score a worker's heap holds already (the limit-th of what it saw,
    // so the list's own or less). An entry whose bound is under it is left
    // without being scored.
    std::atomic<int> floorFiles {std::numeric_limits<int>::min()};
    std::atomic<int> floorFolders {std::numeric_limits<int>::min()};

    pool.parallelFor(parts, [&](std::size_t part) {
        const auto order = makeOrder(index);
        TopHits<decltype(order)> top(limit, slotCount, order);
        TopHits<decltype(order)> folders(apart ? limit : 0, slotCount, order);
        // Only the names with Chinese characters are asked of the matcher: their
        // folders, and a name a hidden folder or a file rule leaves out.
        NameMatcher::Folders seen;
        HiddenFolders::Memo hiddenMemo;
        UnderAny under(index, filter.folders);
        std::optional<UnderAny> typeScope;
        if (!options.typeFolders.empty())
            typeScope.emplace(index, options.typeFolders);
        std::optional<UnderAny> withinScope;
        if (!options.within.empty())
            withinScope.emplace(index, options.within);
        std::size_t matches = 0;
        std::size_t seenEntries = 0;
        std::size_t scannedSlices = 0;
        std::size_t hiddenFolders = 0;
        std::size_t excludedFiles = 0;
        std::size_t folderMatches = 0;
        std::vector<std::size_t> typeMatches(tallied);
        std::vector<std::optional<UnderAny>> typeUnder(tallied);
        for (std::size_t type = 0; type < tallied; ++type) {
            if (!tally->types[type].folders.empty())
                typeUnder[type].emplace(index, tally->types[type].folders);
        }
        for (std::size_t slice = nextSlice.fetch_add(1, std::memory_order_relaxed); slice < slices;
            slice = nextSlice.fetch_add(1, std::memory_order_relaxed)) {
            if (cancelled.load(std::memory_order_relaxed))
                return;
            if (isCancelled && isCancelled()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            ++scannedSlices;
            const std::size_t first = slice * kSliceSize;
            const std::size_t count = std::min(kSliceSize, slotCount - first);
            const EntryScan* entries
                = index.scanChunk(first >> FileIndex::kChunkBits).data() + (first & (FileIndex::kChunkSize - 1));
            const std::uint8_t* priors = index.priorBlock(first >> FileIndex::kChunkBits);
            const std::size_t priorAt = first & (FileIndex::kChunkSize - 1);
            for (std::size_t i = 0; i < count; ++i) {
                const EntryScan& e = entries[i];
                if (e.flags & (EntryFlag::Deleted | EntryFlag::Root))
                    continue;
                if (options.foldersOnly && !e.isDir())
                    continue;
                if (options.filesOnly && e.isDir())
                    continue;
                if (!bits.has(e.nameOffset))
                    continue;
                ++seenEntries;
                const auto id = static_cast<EntryId>(first + i);
                const FileTime modified = knownTime(index.modified(id));
                const FileSize size = wantSize && !e.isDir() ? index.size(id) : kUnknownSize;
                if (!filter.fits(modified, size, e.isDir()))
                    continue;
                if (!filter.folders.empty() && !under(e))
                    continue;
                if (typeScope && !(*typeScope)(e))
                    continue;
                if (withinScope && !std::ranges::binary_search(options.within, id) && !(*withinScope)(e))
                    continue;
                if (filter.directIn != kNoEntry && e.parent != filter.directIn)
                    continue;
                const std::uint8_t own = bits.scoreAt(e.nameOffset);
                int score = own;
                bool fuzzy = false;
                if (own == kSlowName) {
                    // A name with Chinese characters: the matcher scores it, and says
                    // whether a hidden folder or a file rule leaves it out.
                    NameMatcher::SkipReason skipped = NameMatcher::SkipReason::None;
                    const NameMatcher::MatchResult matched
                        = matcher.matchDetailed(index, e, seen, id, skipped, checkExcluded, false);
                    if (!matched.matched())
                        continue;
                    if (skipped == NameMatcher::SkipReason::HiddenFolder) {
                        ++hiddenFolders;
                        continue;
                    }
                    if (skipped == NameMatcher::SkipReason::ExcludedFile) {
                        ++excludedFiles;
                        continue;
                    }
                    score = matched.score;
                    fuzzy = matched.fuzzy;
                } else {
                    // The same two the matcher tests, at the same places: an excluded
                    // extension or name, and a hidden folder.
                    bool excluded = false;
                    if (checkExcluded && !e.isDir()) {
                        std::size_t extLength = 0;
                        const std::string_view name = index.fileName(e, extLength);
                        excluded = (extLength > 0
                                       && std::any_of(options.excludedExtensions.begin(), options.excludedExtensions.end(),
                                           [&](const std::string& x) {
                                               return text::equalsFolded(name.substr(name.size() - extLength), x);
                                           }))
                            || (!options.excludedFileNames.empty() && nameMatchesAny(name, options.excludedFileNames));
                    }
                    const bool hidden = options.hiddenFolders && options.hiddenFolders->hides(index, e, hiddenMemo);
                    if (excluded && hidden)
                        continue; // left out by both: shown by neither, counted as neither
                    if (excluded) {
                        ++excludedFiles;
                        continue;
                    }
                    if (hidden) {
                        ++hiddenFolders;
                        continue;
                    }
                }
                ++matches;
                if (tallyMap) {
                    const auto tallyKind = [&](std::uint16_t type) {
                        if (!typeUnder[type] || (*typeUnder[type])(e))
                            ++typeMatches[type];
                    };
                    if (e.isDir()) {
                        ++folderMatches;
                    } else if (maskKinds) {
                        // Read off the name pass: no extension folded per match.
                        std::uint16_t mask = bits.kindMaskAt(e.nameOffset);
                        if (mask & TallyMap::kEveryFileBit) {
                            for (const std::uint16_t type : tallyMap->everyFile())
                                tallyKind(type);
                            mask = static_cast<std::uint16_t>(mask & ~TallyMap::kEveryFileBit);
                        }
                        for (std::size_t type = 0; mask; ++type, mask = static_cast<std::uint16_t>(mask >> 1)) {
                            if (mask & 1)
                                tallyKind(static_cast<std::uint16_t>(type));
                        }
                    } else {
                        std::size_t extLength = 0;
                        const std::string_view name = index.fileName(e, extLength);
                        if (const auto* kinds = tallyMap->kindsOf(name.substr(name.size() - extLength)))
                            std::ranges::for_each(*kinds, tallyKind);
                        std::ranges::for_each(tallyMap->everyFile(), tallyKind);
                    }
                }
                if (!visiting)
                    continue;
                const std::uint8_t prior = priors ? priors[priorAt + i] : 0;
                // The most this entry could score: its name's own, the most its kind
                // and a listed type add, less the least its depth takes off.
                const int most = score + bonusRoom(e.isDir(), bits.preferredName(e.nameOffset)) - depthRoom(prior);
                std::atomic<int>& floor = apart && e.isDir() ? floorFolders : floorFiles;
                if (most < floor.load(std::memory_order_relaxed))
                    continue;
                if (own != kSlowName && e.isDir()) {
                    // A folder's name has no extension to leave out of the term: one
                    // ending in one that is the term scores a touch lower ("a" for a.b).
                    const std::uint8_t ownDir = plainNameScore(index.name(e), 0, options.fastTerm);
                    if (ownDir != kNoScore)
                        score = ownDir;
                }
                int hitScore = score + staticBonus(e);
                if (prefer && !e.isDir())
                    hitScore += preferredBonus(index, e, matcher, options.preferred);
                TopHits<decltype(order)>& heap = apart && e.isDir() ? folders : top;
                // The heap's own worst kept score, before a NameHit is built for
                // it: a letter like "a" reaches this line a million times, and
                // the struct plus the order's compare is most of what is left.
                if (hitScore < heap.worstKeptScore() && worstScoreTestOn())
                    continue;
                NameHit hit {.id = id,
                    .score = hitScore,
                    .modified = modified > options.trustedUntil ? FileTime {0} : modified,
                    .inside = false,
                    .fuzzy = fuzzy,
                    .size = size};
                if (!heap.mayAccept(hit))
                    continue;
                hit.score -= std::min(index.depth(id), 12);
                heap.push(hit);
                const int held = heap.floorScore();
                if (held > floor.load(std::memory_order_relaxed))
                    floor.store(held, std::memory_order_relaxed);
            }
        }
        total.fetch_add(matches, std::memory_order_relaxed);
        g_lastSeenEntries.fetch_add(static_cast<long long>(seenEntries), std::memory_order_relaxed);
        g_lastSlices.fetch_add(static_cast<long long>(scannedSlices), std::memory_order_relaxed);
        g_lastCountedEntries.fetch_add(static_cast<long long>(matches), std::memory_order_relaxed);
        if (tallyMap) {
            folderTotal.fetch_add(folderMatches, std::memory_order_relaxed);
            for (std::size_t type = 0; type < tallied; ++type)
                typeTotals[type].fetch_add(typeMatches[type], std::memory_order_relaxed);
        }
        if (hiddenFolders > 0)
            hiddenFolderTotal.fetch_add(hiddenFolders, std::memory_order_relaxed);
        if (excludedFiles > 0)
            excludedFileTotal.fetch_add(excludedFiles, std::memory_order_relaxed);
        partial[part] = top.take();
        if (apart)
            partialFolders[part] = folders.take();
    });

    output.cancelled = cancelled.load();
    if (output.cancelled)
        return output;

    const auto order = makeOrder(index);
    const auto merge = [&](std::vector<std::vector<NameHit>>& lists) {
        std::vector<NameHit> hits;
        std::size_t merged = 0;
        for (const auto& p : lists)
            merged += p.size();
        const std::size_t budget = limit > merged / 8 ? merged : limit * 8;
        hits.reserve(budget);
        for (auto& p : lists) {
            if (hits.size() + p.size() > budget && hits.size() > limit) {
                std::nth_element(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(limit), hits.end(), order);
                hits.resize(limit);
            }
            hits.insert(hits.end(), p.begin(), p.end());
            std::vector<NameHit>().swap(p);
        }
        keepBest(hits, limit, order);
        if (hits.capacity() > hits.size() * 2)
            return std::vector<NameHit>(hits.begin(), hits.end());
        return hits;
    };
    output.hits = merge(partial);
    if (apart) {
        const std::vector<NameHit> folderHits = merge(partialFolders);
        output.hits.insert(output.hits.end(), folderHits.begin(), folderHits.end());
        std::inplace_merge(output.hits.begin(), output.hits.end() - static_cast<std::ptrdiff_t>(folderHits.size()),
            output.hits.end(), order);
    }
    output.totalMatches = total.load();
    g_lastScanMs.store(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - built).count(),
        std::memory_order_relaxed);
    if (tally) {
        output.typeCounts.all = output.totalMatches;
        output.typeCounts.folders = folderTotal.load();
        for (const std::atomic<std::size_t>& count : typeTotals)
            output.typeCounts.types.push_back(count.load());
    }
    output.hiddenFolderMatches = hiddenFolderTotal.load();
    g_lastHiddenMatches.store(static_cast<long long>(output.hiddenFolderMatches), std::memory_order_relaxed);
    g_lastExcludedMatches.store(static_cast<long long>(excludedFileTotal.load()), std::memory_order_relaxed);
    output.excludedFileMatches = excludedFileTotal.load();
    return output;
}

// `makeOrder(index)`: the order for one slice (or the merge), made anew each
// time (PathOrder keeps a slice's folder paths).
template <typename MakeOrder>
NameSearchOutput search(const FileIndex& index, const NameMatcher& matcher, const NameSearchOptions& options,
    WorkerPool& pool, const std::function<bool()>& isCancelled, MakeOrder&& makeOrder)
{
    NameSearchOutput output;
    const std::size_t limit = options.limit;
    // One plain term ("a"): a pass of its own, which scores a name once instead
    // of every entry (searchPlain). The order and the skipping are its only
    // requirements; anything else keeps the pass below, as it was.
    if (!options.fastTerm.empty() && options.skipMode == NameSearchOptions::SkipMode::Shown
        && options.insideFirst == kNoEntry && options.order.key == SortKey::Rank && options.rankBy == RankBy::Match)
        return searchPlain(index, matcher, options, pool, isCancelled, makeOrder);
    // Files and folders apart as the caller asks (KindOrder). The panel asks
    // not to in a column's order: that is one list; the launcher's sorts
    // (#44) keep the kinds apart, each in the order.
    const bool apart = options.kindsApart && !options.foldersOnly;
    // The types listed first: by how well they match only.
    const bool prefer = !options.preferred.empty() && !options.foldersOnly && options.rankBy == RankBy::Match
        && options.order.key == SortKey::Rank;
    const EntryFilter& filter = options.filter;
    // The size of each match is read only when something asks for it.
    const bool wantSize = filter.bySize() || options.order.key == SortKey::Size;
    const std::size_t slotCount = index.slotCount();
    const std::size_t slices = (slotCount + kSliceSize - 1) / kSliceSize;
    // Small result lists keep one heap per worker, reused across slices.
    // Large lists still collect slices without sorting every match through
    // a large heap; the merge below bounds their temporary storage.
    const bool grouped = limit < kSliceSize;
    const std::size_t parts = grouped ? std::min(slices, static_cast<std::size_t>(pool.size())) : slices;
    std::vector<std::vector<NameHit>> partial(parts);
    std::vector<std::vector<NameHit>> partialFolders(apart ? parts : 0);
    std::atomic<std::size_t> nextSlice {0};
    std::atomic<std::size_t> total {0};
    std::atomic<std::size_t> hiddenFolderTotal {0};
    std::atomic<std::size_t> excludedFileTotal {0};
    std::atomic<bool> cancelled {false};
    const auto skipMode = options.skipMode;
    const bool checkExcluded
        = matcher.hasExcludedFiles() && skipMode != NameSearchOptions::SkipMode::OnlyHiddenFolders;
    // The folder typed in (insideFirst), for UnderAny: one, so its test is a
    // compare per folder up the way, remembered by parent as for the filter.
    const std::vector<EntryId> insideOf
        = options.insideFirst == kNoEntry ? std::vector<EntryId>() : std::vector<EntryId> {options.insideFirst};
    // Counted by kind as well (TypeTally): each worker its own counts, added up at its end.
    const TypeTally* tally = options.tally;
    const std::optional<TallyMap> tallyMap = tally ? std::optional<TallyMap>(std::in_place, *tally) : std::nullopt;
    const std::size_t tallied = tally ? tally->types.size() : 0;
    std::vector<std::atomic<std::size_t>> typeTotals(tallied);
    std::atomic<std::size_t> folderTotal {0};

    NameBits* names = nullptr;
    // SAMPAN_NO_BITS=1: the pass over every entry's name instead of a bit test,
    // for a check of the bit pass against the matcher itself.
    const bool skipBits = std::getenv("SAMPAN_NO_BITS") != nullptr;
    const bool rankByMatch = options.order.key == SortKey::Rank && options.rankBy == RankBy::Match;
    const auto started = std::chrono::steady_clock::now();
    if (matcher.filtersNames() && !skipBits) {
        names = &NameBits::forThisThread();
        const bool trackFuzzy = matcher.hasFuzzyTerms();
        const bool built = names->build(
            index, pool, isCancelled, trackFuzzy, [&](std::string_view name, std::size_t extLength, bool han) {
                return matcher.classifyName(name, extLength, han);
            });
        if (!built) {
            output.cancelled = true;
            return output;
        }
    }
    const auto built = std::chrono::steady_clock::now();
    g_lastBuildMs.store(std::chrono::duration<double, std::milli>(built - started).count(),
        std::memory_order_relaxed);
    static const bool auditEntries = std::getenv("SAMPAN_AUDIT") != nullptr;
    if (auditEntries) {
        g_lastSeenEntries.store(0, std::memory_order_relaxed);
        g_lastCountedEntries.store(0, std::memory_order_relaxed);
        g_lastSlices.store(0, std::memory_order_relaxed);
    }

    pool.parallelFor(parts, [&](std::size_t part) {
        const auto order = makeOrder(index);
        const std::size_t most = grouped ? slotCount : kSliceSize;
        TopHits<decltype(order)> top(limit, most, order);
        TopHits<decltype(order)> folders(apart ? limit : 0, most, order);
        NameMatcher::Folders seen;
        UnderAny under(index, filter.folders);
        std::optional<UnderAny> typeScope;
        if (!options.typeFolders.empty())
            typeScope.emplace(index, options.typeFolders);
        std::optional<UnderAny> withinScope;
        if (!options.within.empty())
            withinScope.emplace(index, options.within);
        // Each worker its own, as `under`: their caches are written as they are asked.
        std::optional<UnderAny> inside;
        if (!insideOf.empty())
            inside.emplace(index, insideOf);
        std::size_t matches = 0;
        std::size_t seenEntries = 0;
        std::size_t scannedSlices = 0;
        std::size_t hiddenFolders = 0;
        std::size_t excludedFiles = 0;
        std::size_t folderMatches = 0;
        std::vector<std::size_t> typeMatches(tallied);
        // A kind bound to folders: whether a file lies under them, each kind its own cache.
        std::vector<std::optional<UnderAny>> typeUnder(tallied);
        for (std::size_t type = 0; type < tallied; ++type) {
            if (!tally->types[type].folders.empty())
                typeUnder[type].emplace(index, tally->types[type].folders);
        }
        for (std::size_t slice = grouped ? nextSlice.fetch_add(1, std::memory_order_relaxed) : part; slice < slices;
            slice = grouped ? nextSlice.fetch_add(1, std::memory_order_relaxed) : slices) {
            if (cancelled.load(std::memory_order_relaxed))
                return;
            if (isCancelled && isCancelled()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const std::size_t first = slice * kSliceSize;
            const std::size_t count = std::min(kSliceSize, slotCount - first);
            if (auditEntries)
                ++scannedSlices;
            // What a search reads of each entry, alone (EntryScan): the folders' lists stay where they are.
            const EntryScan* entries
                = index.scanChunk(first >> FileIndex::kChunkBits).data() + (first & (FileIndex::kChunkSize - 1));
            for (std::size_t i = 0; i < count; ++i) {
                const EntryScan& e = entries[i];
                if (e.flags & (EntryFlag::Deleted | EntryFlag::Root))
                    continue;
                if (options.foldersOnly && !e.isDir())
                    continue;
                if (names && !names->has(e.nameOffset))
                    continue;
                if (auditEntries)
                    ++seenEntries;
                // The bounds before the name: a time or a size is one read, a
                // name a search through it.
                const auto id = static_cast<EntryId>(first + i);
                const FileTime modified = knownTime(index.modified(id)); // 1970: none, last either way
                const FileSize size = wantSize && !e.isDir() ? index.size(id) : kUnknownSize;
                if (!filter.fits(modified, size, e.isDir()))
                    continue;
                if (!filter.folders.empty() && !under(e))
                    continue;
                if (typeScope && !(*typeScope)(e))
                    continue;
                if (withinScope && !std::ranges::binary_search(options.within, id) && !(*withinScope)(e))
                    continue;
                if (filter.directIn != kNoEntry && e.parent != filter.directIn)
                    continue;
                TopHits<decltype(order)>& heap = apart && e.isDir() ? folders : top;
                const bool skipFuzzyScore = rankByMatch && !inside && names && names->isFuzzyOnly(e.nameOffset)
                    && heap.fullOfNonFuzzy();
                NameMatcher::SkipReason skipped = NameMatcher::SkipReason::None;
                const NameMatcher::MatchResult matched
                    = matcher.matchDetailed(index, e, seen, id, skipped, checkExcluded, skipFuzzyScore);
                if (!matched.matched())
                    continue;
                if (skipMode == NameSearchOptions::SkipMode::Shown) {
                    if (skipped == NameMatcher::SkipReason::HiddenFolder) {
                        ++hiddenFolders;
                        continue;
                    }
                    if (skipped == NameMatcher::SkipReason::ExcludedFile) {
                        ++excludedFiles;
                        continue;
                    }
                } else if (skipMode == NameSearchOptions::SkipMode::OnlyHiddenFolders) {
                    if (skipped != NameMatcher::SkipReason::HiddenFolder)
                        continue;
                } else {
                    if (skipped != NameMatcher::SkipReason::ExcludedFile)
                        continue;
                }
                ++matches;
                if (tallyMap) {
                    if (e.isDir()) {
                        ++folderMatches;
                    } else {
                        const auto tallyKind = [&](std::uint16_t type) {
                            if (!typeUnder[type] || (*typeUnder[type])(e))
                                ++typeMatches[type];
                        };
                        std::size_t extLength = 0;
                        const std::string_view name = index.fileName(e, extLength);
                        if (const auto* kinds = tallyMap->kindsOf(name.substr(name.size() - extLength)))
                            std::ranges::for_each(*kinds, tallyKind);
                        std::ranges::for_each(tallyMap->everyFile(), tallyKind);
                    }
                    if (options.countOnly)
                        continue;
                }
                int score = matched.score + staticBonus(e);
                // Before mayAccept, which takes the score for the most it can be:
                // asking it first with the most this could add let many more
                // through each slice's heap (1 ms slower for "a", not faster).
                if (prefer && !e.isDir())
                    score += preferredBonus(index, e, matcher, options.preferred);
                // Asked first as if it were in the folder typed in (InsideFirst
                // puts those first), so its parents are walked only for hits
                // that could still make the list; one found elsewhere is asked
                // again before its depth is counted (another walk up).
                // The heap's worst kept score first, on the number: the struct
                // is what a pass over a million matches pays for otherwise.
                if (score < heap.worstKeptScore() && worstScoreTestOn())
                    continue;
                NameHit hit {.id = id,
                    .score = score,
                    .modified = modified > options.trustedUntil ? FileTime {0} : modified,
                    .inside = inside.has_value(),
                    .fuzzy = matched.fuzzy,
                    .size = size};
                if (!heap.mayAccept(hit))
                    continue;
                if (inside) {
                    hit.inside = (*inside)(e);
                    if (!hit.inside && !heap.mayAccept(hit))
                        continue;
                }
                hit.score -= std::min(index.depth(id), 12);
                heap.push(hit);
            }
        }
        total.fetch_add(matches, std::memory_order_relaxed);
        if (auditEntries) {
            g_lastSeenEntries.fetch_add(static_cast<long long>(seenEntries), std::memory_order_relaxed);
            g_lastSlices.fetch_add(static_cast<long long>(scannedSlices), std::memory_order_relaxed);
            g_lastCountedEntries.fetch_add(static_cast<long long>(matches), std::memory_order_relaxed);
        }
        if (tallyMap) {
            folderTotal.fetch_add(folderMatches, std::memory_order_relaxed);
            for (std::size_t type = 0; type < tallied; ++type)
                typeTotals[type].fetch_add(typeMatches[type], std::memory_order_relaxed);
        }
        if (hiddenFolders > 0)
            hiddenFolderTotal.fetch_add(hiddenFolders, std::memory_order_relaxed);
        if (excludedFiles > 0)
            excludedFileTotal.fetch_add(excludedFiles, std::memory_order_relaxed);
        partial[part] = top.take();
        if (apart)
            partialFolders[part] = folders.take();
    });

    output.cancelled = cancelled.load();
    if (output.cancelled)
        return output;

    const auto order = makeOrder(index);
    const auto merge = [&](std::vector<std::vector<NameHit>>& parts) {
        std::vector<NameHit> hits;
        std::size_t merged = 0;
        for (const auto& p : parts)
            merged += p.size();
        // Select in batches instead of duplicating all candidates at once.
        // The limit may exceed the index: cap by what was actually found,
        // and avoid overflowing the multiplication for arbitrary callers.
        const std::size_t budget = limit > merged / 8 ? merged : limit * 8;
        hits.reserve(budget);
        for (auto& p : parts) {
            if (hits.size() + p.size() > budget && hits.size() > limit) {
                std::nth_element(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(limit), hits.end(), order);
                hits.resize(limit);
            }
            hits.insert(hits.end(), p.begin(), p.end());
            std::vector<NameHit>().swap(p);
        }
        keepBest(hits, limit, order);
        // A 50 000-row result must not keep room for millions of matches
        // after the search returns (or while the next search is running).
        if (hits.capacity() > hits.size() * 2)
            return std::vector<NameHit>(hits.begin(), hits.end());
        return hits;
    };
    output.hits = merge(partial);
    if (apart) {
        const std::vector<NameHit> folderHits = merge(partialFolders);
        output.hits.insert(output.hits.end(), folderHits.begin(), folderHits.end());
        std::inplace_merge(output.hits.begin(), output.hits.end() - static_cast<std::ptrdiff_t>(folderHits.size()),
            output.hits.end(), order);
    }
    output.totalMatches = total.load();
    g_lastScanMs.store(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - built).count(),
        std::memory_order_relaxed);
    if (tally) {
        output.typeCounts.all = output.totalMatches;
        output.typeCounts.folders = folderTotal.load();
        for (const std::atomic<std::size_t>& count : typeTotals)
            output.typeCounts.types.push_back(count.load());
    }
    output.hiddenFolderMatches = hiddenFolderTotal.load();
    g_lastHiddenMatches.store(static_cast<long long>(output.hiddenFolderMatches), std::memory_order_relaxed);
    g_lastExcludedMatches.store(static_cast<long long>(excludedFileTotal.load()), std::memory_order_relaxed);
    output.excludedFileMatches = excludedFileTotal.load();
    return output;
}

// search() in `makeOrder`'s order, or with the hits in the folder typed in
// first (insideFirst): each order is made both ways, so that a search
// without one costs nothing more than before.
template <typename MakeOrder>
NameSearchOutput searchIn(const FileIndex& index, const NameMatcher& matcher, const NameSearchOptions& options,
    WorkerPool& pool, const std::function<bool()>& isCancelled, MakeOrder&& makeOrder)
{
    if (options.insideFirst == kNoEntry)
        return search(index, matcher, options, pool, isCancelled, makeOrder);
    return search(index, matcher, options, pool, isCancelled,
        [&makeOrder](const FileIndex& i) { return InsideFirst<decltype(makeOrder(i))> {makeOrder(i)}; });
}

} // namespace

PreferredTypes::PreferredTypes(const std::vector<std::string>& extensions)
{
    for (const std::string& ext : extensions) {
        if (ext.empty() || ext.size() > kLongest || m_count == kMax || has(ext))
            continue;
        m_keys[m_count++] = keyOf(ext);
        m_lengths |= std::uint32_t {1} << ext.size();
        // Both cases of a letter: has() tests the byte as it is.
        const unsigned char lower = text::fold(ext.front());
        const auto upper = static_cast<unsigned char>(lower >= 'a' && lower <= 'z' ? lower - 32 : lower);
        for (const unsigned char first : {lower, upper})
            m_firsts[first >> 6] |= std::uint64_t {1} << (first & 63);
    }
}

PreferredTypes::Key PreferredTypes::keyOf(std::string_view extension) noexcept
{
    std::array<unsigned char, sizeof(Key)> bytes {};
    for (std::size_t i = 0; i < extension.size(); ++i)
        bytes[i] = text::fold(extension[i]);
    Key key;
    std::memcpy(key.data(), bytes.data(), sizeof key);
    return key;
}

bool PreferredTypes::has(std::string_view extension) const noexcept
{
    if (extension.empty() || extension.size() > kLongest || !(m_lengths >> extension.size() & 1))
        return false;
    const auto first = static_cast<unsigned char>(extension.front());
    if (!(m_firsts[first >> 6] >> (first & 63) & 1))
        return false;
    const Key key = keyOf(extension);
    for (std::size_t i = 0; i < m_count; ++i) {
        if (m_keys[i] == key)
            return true;
    }
    return false;
}

bool PreferredTypes::hasName(std::string_view name) const noexcept
{
    const std::size_t length = extensionLength(name, false); // as the index has it
    return length > 0 && has(name.substr(name.size() - length));
}

NameSearchOutput searchNames(const FileIndex& index, const NameMatcher& matcher, const NameSearchOptions& options,
    WorkerPool& pool, const std::function<bool()>& isCancelled)
{
    if (options.limit == 0)
        return {};
    if (isCancelled && isCancelled())
        return {.cancelled = true};
    const bool down = options.order.descending;
    switch (options.order.key) {
    case SortKey::Name:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return NameOrder {i, down}; });
    case SortKey::Path: {
        const std::vector<std::uint32_t> ranks = folderRanks(index);
        return searchIn(index, matcher, options, pool, isCancelled,
            [down, &ranks](const FileIndex& i) { return PathOrder {i, ranks, down}; });
    }
    case SortKey::Type:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return TypeOrder {i, down}; });
    case SortKey::Created:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return CreatedOrder {i, down}; });
    case SortKey::Folder:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return FolderOrder {i, down}; });
    case SortKey::Source:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return NameOrder {i, down}; });
    case SortKey::Size:
        return searchIn(index, matcher, options, pool, isCancelled, [down](const FileIndex&) { return SizeOrder {down}; });
    case SortKey::Modified:
        if (down)
            return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Newest> {}; });
        return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Oldest> {}; });
    case SortKey::Rank:
        break;
    }
    switch (options.rankBy) {
    case RankBy::Newest:
        return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Newest> {}; });
    case RankBy::Oldest:
        return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Oldest> {}; });
    case RankBy::Match:
        break;
    }
    return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Match> {}; });
}

namespace {

// Whether a folder is, or lies in, one that a build tool or an environment
// fills: a CMake or Ninja build folder, a cache folder so tagged (Cargo's
// target), a Python virtual environment, or by name CMakeFiles and obj. A
// build writes hundreds of files at once there; none is one a person works
// on. Remembered by folder, for one thread.
class OutputTrees {
public:
    explicit OutputTrees(const FileIndex& index)
        : m_index(index)
    {
    }

    bool contains(EntryId folder)
    {
        // Up to a folder known already (or the top), then down again.
        m_chain.clear();
        bool inside = false;
        for (EntryId cur = folder; cur != kNoEntry; cur = m_index.parent(cur)) {
            if (const auto it = m_known.find(cur); it != m_known.end()) {
                inside = it->second;
                break;
            }
            m_chain.push_back(cur);
        }
        for (auto it = m_chain.rbegin(); it != m_chain.rend(); ++it) {
            inside = inside || isOutput(*it);
            m_known.emplace(*it, inside);
        }
        return inside;
    }

private:
    bool isOutput(EntryId folder) const
    {
        static constexpr std::string_view kNames[] {"CMakeFiles", "obj"};
        static constexpr std::string_view kMarkers[] {"CMakeCache.txt", "build.ninja", "CACHEDIR.TAG", "pyvenv.cfg"};
        const std::string_view name = m_index.name(folder);
        return std::any_of(std::begin(kNames), std::end(kNames),
                   [&](std::string_view n) { return text::equalsIgnoreAsciiCase(name, n); })
            || std::any_of(std::begin(kMarkers), std::end(kMarkers),
                [&](std::string_view marker) { return m_index.findChild(folder, marker) != kNoEntry; });
    }

    const FileIndex& m_index;
    std::unordered_map<EntryId, bool> m_known;
    std::vector<EntryId> m_chain;
};

// The tree of folders a folder belongs to, for taking only a few from one:
// in a user's folder (C:\Users\me\Documents\...), the folder in that one
// ("Documents\Project"); elsewhere, the folder at the top of the drive
// ("F:\Project"). Directly in such a place, the place itself.
EntryId workTree(const FileIndex& index, EntryId folder)
{
    std::vector<EntryId> chain; // folder first, the drive last
    for (EntryId cur = folder; cur != kNoEntry; cur = index.parent(cur))
        chain.push_back(cur);
    const auto level = [&](std::size_t k) { return chain[chain.size() - 1 - k]; }; // 0: the drive
    const bool inProfile = chain.size() >= 3 && text::equalsIgnoreAsciiCase(index.name(level(1)), "Users");
    const std::size_t top = inProfile ? 4 : 1; // C:\Users\me\Documents\Project, F:\Project
    return level(std::min(top, chain.size() - 1));
}

} // namespace

NewestOutput newestFiles(const FileIndex& index, const NewestOptions& options, WorkerPool& pool,
    const std::function<bool()>& isCancelled)
{
    NewestOutput output;
    if (options.limit == 0)
        return output;
    // Enough to choose from once a busy folder has had its share: at least
    // 80 (a short list lets one folder take little of it). For the 300 of
    // the list to scroll, 4 times as many as listed gave the same list as
    // 16 times, in 7 ms instead of 14 (3.3 million entries).
    const std::size_t kept = std::max<std::size_t>(options.limit * 4, 80);
    const std::size_t slotCount = index.slotCount();
    const std::size_t slices = (slotCount + kSliceSize - 1) / kSliceSize;
    std::vector<std::vector<NameHit>> partial(slices);
    std::atomic<bool> cancelled {false};
    const std::uint8_t skipped = EntryFlag::Deleted | EntryFlag::Root | EntryFlag::LowPriority | EntryFlag::Hidden;

    pool.parallelFor(slices, [&](std::size_t slice) {
        if (cancelled.load(std::memory_order_relaxed))
            return;
        if (isCancelled && isCancelled()) {
            cancelled.store(true, std::memory_order_relaxed);
            return;
        }
        const std::size_t first = slice * kSliceSize;
        const std::size_t count = std::min(kSliceSize, slotCount - first);
        const EntryScan* entries
            = index.scanChunk(first >> FileIndex::kChunkBits).data() + (first & (FileIndex::kChunkSize - 1));
        TopK<RankBy::Newest> top(kept);
        OutputTrees outputs(index);
        for (std::size_t i = 0; i < count; ++i) {
            const EntryScan& e = entries[i];
            if ((e.flags & skipped) || e.isDir())
                continue;
            const auto id = static_cast<EntryId>(first + i);
            const FileTime modified = knownTime(index.modified(id));
            if (modified == 0 || modified > options.notAfter || !top.mayAccept(0, modified))
                continue;
            std::size_t extLength = 0;
            const std::string_view name = index.fileName(e, extLength);
            if (!options.extensions.empty()) {
                const std::string_view ext = name.substr(name.size() - extLength);
                if (extLength == 0 || std::none_of(options.extensions.begin(), options.extensions.end(),
                        [&](const std::string& x) { return text::equalsFolded(ext, x); }))
                    continue;
            }
            if (extLength > 0 && !options.excludedExtensions.empty()) {
                const std::string_view ext = name.substr(name.size() - extLength);
                if (std::any_of(options.excludedExtensions.begin(), options.excludedExtensions.end(),
                        [&](const std::string& x) { return text::equalsFolded(ext, x); }))
                    continue;
            }
            if (!options.excludedFileNames.empty() && nameMatchesAny(name, options.excludedFileNames))
                continue;
            if (isWorkFile(name, false) || outputs.contains(e.parent))
                continue;
            top.push({id, 0, modified});
        }
        partial[slice] = top.take();
    });

    output.cancelled = cancelled.load();
    if (output.cancelled)
        return output;
    std::vector<NameHit> hits;
    for (auto& p : partial)
        hits.insert(hits.end(), p.begin(), p.end());
    // Files: a few from each folder, and from each tree of folders (workTree),
    // so that a clone, an unpacked archive or an export that writes hundreds
    // of files at once leaves room for the rest. Folders: each once. Gone
    // through newest first, put in order a batch at a time: a long list
    // (hundreds of thousands to choose from) is mostly never reached.
    const std::size_t batch = kept;
    std::size_t sorted = 0;
    std::unordered_map<EntryId, std::size_t> perFolder;
    std::unordered_map<EntryId, std::size_t> perTree;
    HiddenFolders::Memo hiddenMemo;
    for (std::size_t i = 0; i < hits.size(); ++i) {
        if (output.hits.size() >= options.limit)
            break;
        if (i == sorted) {
            const auto from = hits.begin() + static_cast<std::ptrdiff_t>(sorted);
            const auto to = hits.begin() + static_cast<std::ptrdiff_t>(std::min(hits.size(), sorted + batch));
            std::nth_element(from, to - 1, hits.end(), better<RankBy::Newest>);
            std::sort(from, to, better<RankBy::Newest>);
            sorted = static_cast<std::size_t>(to - hits.begin());
        }
        const NameHit& hit = hits[i];
        const EntryId parent = index.scan(hit.id).parent;
        if (parent == kNoEntry || (options.hiddenFolders && options.hiddenFolders->hides(index, index.scan(hit.id), hiddenMemo)))
            continue;
        std::size_t& inFolder = perFolder[parent];
        std::size_t& inTree = perTree[workTree(index, parent)];
        if (inFolder >= (options.folders ? 1 : options.perFolder) || inTree >= options.perTree)
            continue;
        ++inFolder;
        ++inTree;
        if (!options.folders)
            output.hits.push_back(hit);
        else if (!(index.scan(parent).flags & EntryFlag::Root)) // a drive is no place one works in
            output.hits.push_back({parent, 0, hit.modified});
    }
    return output;
}

bool isWorkFile(std::string_view name, bool isDir) noexcept
{
    if (name.empty())
        return true;
    // Dot-names (.gitignore, .ninja_log) are tools' settings and records;
    // "~$Report.docx" is Office's lock file, "~WRL0001.tmp" its scratch.
    if (name.front() == '.' || name.front() == '~')
        return true;
    if (isDir)
        return false;
    const std::size_t dot = name.rfind('.');
    // A name that starts with a long hash ("28090b2f866c9be9…", "f76b2d…_t.dat"):
    // a program keeps its data under it. Digits alone may be a date or a
    // count that a person chose.
    const std::string_view stem = name.substr(0, dot);
    const auto hexEnd = std::find_if(stem.begin(), stem.end(), [](char c) {
        return !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
    });
    if (hexEnd - stem.begin() >= 16 && std::any_of(stem.begin(), hexEnd, [](char c) { return c > '9'; }))
        return true;
    if (dot == std::string_view::npos)
        return false;
    const std::string_view ext = name.substr(dot + 1);
    // Downloads under way, scratch and lock files, logs, programs' own data
    // and databases, and what compilers and build tools leave next to the
    // sources.
    static constexpr std::string_view kWorkExtensions[] {
        "tmp", "temp", "bak", "crdownload", "part", "partial", "download", "opdownload", "!ut", "lock", "lck",
        "swp", "swo", "log", "etl", "blf", "regtrans-ms", "dat", "db", "wal",
        "shm", "ldb", "edb", "jfm", "crc", "mmkv", "dmp", "mdmp", "symcache", "obj", "o", "pdb", "ilk", "idb", "iobj", "ipdb", "pch",
        "ipch", "tlog", "lastbuildstate", "exp", "ninja_log", "ninja_deps", "d", "pyc", "class", "cache",
    };
    // A database's side files: "x.db-wal", "x.snapshot-shm".
    static constexpr std::string_view kWorkSuffixes[] {"-wal", "-shm", "-journal"};
    if (ext.size() > 4 && text::equalsIgnoreAsciiCase(ext.substr(0, 4), "bak-")) // a copy kept aside: "x.exe.bak-old"
        return true;
    return std::any_of(std::begin(kWorkExtensions), std::end(kWorkExtensions),
               [&](std::string_view work) { return text::equalsIgnoreAsciiCase(ext, work); })
        || std::any_of(std::begin(kWorkSuffixes), std::end(kWorkSuffixes), [&](std::string_view suffix) {
               return ext.size() > suffix.size()
                   && text::equalsIgnoreAsciiCase(ext.substr(ext.size() - suffix.size()), suffix);
           });
}

std::vector<EntryId> findRelativePath(const FileIndex& index, const std::vector<std::string>& names, bool foldersOnly,
    std::size_t limit, WorkerPool& pool, const std::function<bool()>& isCancelled)
{
    if (names.empty() || limit == 0 || names.back().size() > 0xFFFF)
        return {};
    const std::string& last = names.back();
    const std::size_t slotCount = index.slotCount();
    const std::size_t slices = (slotCount + kSliceSize - 1) / kSliceSize;
    std::vector<std::vector<EntryId>> partial(slices);
    std::atomic<bool> cancelled {false};
    NameBits& named = NameBits::forThisThread();
    if (!named.build(index, pool, isCancelled, false, [&](std::string_view name, std::size_t, bool) {
            return name.size() == last.size() && text::equalsIgnoreAsciiCase(name, last)
                ? NameMatcher::NameCandidate::Normal
                : NameMatcher::NameCandidate::None;
        }))
        return {};

    pool.parallelFor(slices, [&](std::size_t slice) {
        if (cancelled.load(std::memory_order_relaxed))
            return;
        if (isCancelled && isCancelled()) {
            cancelled.store(true, std::memory_order_relaxed);
            return;
        }
        const std::size_t first = slice * kSliceSize;
        const std::size_t count = std::min(kSliceSize, slotCount - first);
        const EntryScan* entries
            = index.scanChunk(first >> FileIndex::kChunkBits).data() + (first & (FileIndex::kChunkSize - 1));
        std::vector<EntryId>& found = partial[slice];
        for (std::size_t i = 0; i < count && found.size() < limit; ++i) {
            const EntryScan& e = entries[i];
            if ((e.flags & (EntryFlag::Deleted | EntryFlag::Root)) || (foldersOnly && !e.isDir())
                || !named.has(e.nameOffset))
                continue;
            // Then the folders it lies in, inside out.
            std::size_t k = names.size() - 1;
            for (EntryId cur = e.parent; k > 0 && cur != kNoEntry; cur = index.parent(cur), --k) {
                if (!text::equalsIgnoreAsciiCase(index.name(cur), names[k - 1]))
                    break;
            }
            if (k == 0)
                found.push_back(static_cast<EntryId>(first + i));
        }
    });

    if (cancelled.load())
        return {};
    std::vector<EntryId> ids;
    for (const auto& p : partial) {
        ids.insert(ids.end(), p.begin(), p.end());
        if (ids.size() >= limit)
            break;
    }
    if (ids.size() > limit)
        ids.resize(limit);
    return ids;
}

} // namespace ws
