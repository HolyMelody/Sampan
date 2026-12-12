#include "Snapshot.h"

#include "DiagnosticLog.h"
#include "TextUtil.h"
#include "Win32Util.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <windows.h>

#include <compressapi.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <deque>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace ws::snapshot {

namespace {

// Layout (little endian):
//   magic[8] version:u32
//   volumeCount:u32 { len:u16 root:wchar[len] serial:u32 journalId:u64 usn:i64 }*
//   4 x { count:u32 { len:u16 text:wchar[len] }* }   crawl rules (version 3 on; 5 lists, keptPaths last, version 10 on)
//   nameCount:u32 { bytes:u32 { name:u8[] 0 }[kGroup] }*   (version 6 on; at the end, fewer)
//   entryCount:u32 { backBytes:u32 back:leb[kGroup] flags:u8[kGroup] nameBytes:u32 name:leb[kGroup]
//                    timeBytes:u32 time:leb[kGroup] (version 7 on)
//                    sizeBytes:u32 size:leb[kGroup] (version 8 on: 0 not known, else bytes + 1)
//                    createdBytes:u32 created:leb[kGroup] (version 9 on: UTC seconds, 0 not known) }*
//   tableCount:u32 { root:u32 count:u32 folderBytes:u32 folder:leb[count] recordBytes:u32 record:leb[count] }*
//   attachmentSize:u64 attachment:u8[attachmentSize]   (version 4 on)
//   end:u32
// Entries are in pre-order, so a parent always precedes its children: `back`
// is how many entries before this one it is (0 for a root). Each name is
// once in the list before them (only a third are distinct: index.js,
// __init__.py...), in the order the entries first have them; an entry's
// `name` is 0 for the first one no entry before it has, else the number of
// its name + 1. A table holds the folders' record numbers, by folder: each
// folder's distance from the one before (from 0 for the first), each
// record's from the one before, zigzag encoded. An entry's `time` (FileTime,
// when it was last written) is its distance from the entry's before, zigzag
// encoded too: files side by side were often written together. leb: LEB128.
//
// Like things are kept together, in groups of kGroup names or entries, so
// that the compression (below) finds more alike: 21 MB rather than 29 for
// 3.2 million entries. Version 5 had nameCount:u32 { length:u16 name:u8[length] }*,
// entryCount:u32 { back:leb flags:u8 name:leb }* (`name` the number) and
// tables of { record:u32 folder:u32 }; before that an entry was parent:u32
// flags:u8 nameLength:u16 name:u8[nameLength].
//
// The file holds that packed: packedMagic[8], then blocks of it, each
// rawSize:u32 packedSize:u32 checksum:u64 data[packedSize] compressed on its
// own (XPRESS with Huffman coding, Windows' Compression API; the checksum is
// of the raw bytes), and a block of sizes 0, 0.
// A third of the size (names compress well), so a third written every time
// the index is saved; blocks are packed and unpacked on other threads while
// the index is walked or rebuilt. Files written before are read as they are.
constexpr char kMagic[8] = {'Q', 'F', 'I', 'N', 'D', 'E', 'X', '\0'};
constexpr char kPackedMagic[8] = {'Q', 'F', 'I', 'N', 'D', 'E', 'X', 'Z'};
constexpr std::uint32_t kVersion = 11; // 11: folders that are links are flagged (the format is 10's)
constexpr std::size_t kGroup = 1 << 16;
constexpr std::uint32_t kOldestVersion = 2; // without the rules
constexpr std::uint32_t kEndMarker = 0x21444E45; // "END!"
constexpr std::size_t kBlockSize = 1 << 20;
constexpr std::size_t kMaxBlockSize = 16 << 20; // the most a block in a file may hold
constexpr std::size_t kAhead = 8; // blocks packed or unpacked at a time

struct BlockHeader {
    std::uint32_t rawSize;
    std::uint32_t packedSize;
    std::uint64_t checksum;
};

void putLeb(std::string& out, std::uint64_t v)
{
    for (; v >= 0x80; v >>= 7)
        out.push_back(static_cast<char>(v | 0x80));
    out.push_back(static_cast<char>(v));
}

// The LEB128 numbers in a column, all of its bytes; none if they are not that.
std::optional<std::vector<std::uint64_t>> lebColumn(const char* p, std::size_t bytes, std::size_t count)
{
    if (count > bytes)
        return std::nullopt; // a byte each at least
    std::vector<std::uint64_t> out(count);
    const char* const end = p + bytes;
    for (std::uint64_t& v : out) {
        v = 0;
        for (unsigned shift = 0;; shift += 7) {
            if (p == end || shift >= 64)
                return std::nullopt;
            const auto b = static_cast<unsigned char>(*p++);
            v |= std::uint64_t {b & 0x7Fu} << shift;
            if (!(b & 0x80))
                break;
        }
    }
    if (p != end)
        return std::nullopt;
    return out;
}

// Tells a damaged block (the coding has no check of its own).
std::uint64_t checksum(std::span<const char> data) noexcept
{
    std::uint64_t h = 0x9E37'79B9'7F4A'7C15ull ^ data.size();
    std::size_t i = 0;
    for (; i + 8 <= data.size(); i += 8) {
        std::uint64_t v = 0;
        std::memcpy(&v, data.data() + i, 8);
        h = (h ^ v) * 0xBF58'476D'1CE4'E5B9ull;
        h ^= h >> 31;
    }
    std::uint64_t tail = 0;
    std::memcpy(&tail, data.data() + i, data.size() - i);
    h = (h ^ tail) * 0x94D0'49BB'1331'11EBull;
    return h ^ (h >> 29);
}

std::optional<std::vector<char>> pack(std::span<const char> raw)
{
    COMPRESSOR_HANDLE compressor = nullptr;
    if (!::CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &compressor))
        return std::nullopt;
    std::vector<char> out(sizeof(BlockHeader) + raw.size() + raw.size() / 8 + 4096);
    SIZE_T packed = 0;
    const bool ok = ::Compress(compressor, raw.data(), raw.size(), out.data() + sizeof(BlockHeader),
        out.size() - sizeof(BlockHeader), &packed);
    ::CloseCompressor(compressor);
    if (!ok)
        return std::nullopt;
    const BlockHeader header {
        static_cast<std::uint32_t>(raw.size()), static_cast<std::uint32_t>(packed), checksum(raw)};
    std::memcpy(out.data(), &header, sizeof header);
    out.resize(sizeof header + packed);
    return out;
}

std::optional<std::vector<char>> unpack(std::span<const uchar> packed, std::size_t rawSize, std::uint64_t sum)
{
    DECOMPRESSOR_HANDLE decompressor = nullptr;
    if (!::CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &decompressor))
        return std::nullopt;
    std::vector<char> out(rawSize);
    SIZE_T size = 0;
    const bool ok = ::Decompress(decompressor, packed.data(), packed.size(), out.data(), out.size(), &size);
    ::CloseDecompressor(decompressor);
    if (!ok || size != rawSize || checksum(out) != sum)
        return std::nullopt;
    return out;
}

// Gathers what is written into blocks and packs them on other threads,
// writing them to the device in order.
class Writer {
public:
    explicit Writer(QIODevice& device)
        : m_device(device)
    {
        m_ok = write(kPackedMagic, sizeof kPackedMagic);
        m_buffer.reserve(kBlockSize);
    }

    template <typename T> void put(T v) { bytes(&v, sizeof v); }
    void bytes(const void* p, std::size_t n)
    {
        const auto* c = static_cast<const char*>(p);
        while (n > 0) {
            const std::size_t room = kBlockSize - m_buffer.size();
            const std::size_t take = std::min(room, n);
            m_buffer.insert(m_buffer.end(), c, c + take);
            c += take;
            n -= take;
            if (m_buffer.size() == kBlockSize)
                flush();
        }
    }
    // Packs what is left, writes every block and the end.
    bool finish()
    {
        flush();
        while (!m_pending.empty())
            writeFront();
        const BlockHeader end {0, 0, 0};
        return m_ok && write(&end, sizeof end);
    }

private:
    void flush()
    {
        if (m_buffer.empty())
            return;
        if (m_pending.size() >= kAhead)
            writeFront();
        m_pending.push_back(std::async(std::launch::async, [block = std::move(m_buffer)] { return pack(block); }));
        m_buffer = {};
        m_buffer.reserve(kBlockSize);
    }
    void writeFront()
    {
        const std::optional<std::vector<char>> packed = m_pending.front().get();
        m_pending.pop_front();
        m_ok = m_ok && packed && write(packed->data(), packed->size());
    }
    bool write(const void* data, std::size_t size)
    {
        return m_device.write(static_cast<const char*>(data), static_cast<qint64>(size)) == static_cast<qint64>(size);
    }

    QIODevice& m_device;
    std::vector<char> m_buffer;
    std::deque<std::future<std::optional<std::vector<char>>>> m_pending;
    bool m_ok = true;
};

// The blocks of a packed file, unpacked a few ahead on other threads.
class Unpacker {
public:
    explicit Unpacker(std::span<const uchar> blocks) // after the magic
        : m_rest(blocks)
    {
        while (m_ahead.size() < kAhead && launch()) {}
    }
    // The next block; false at the end, or when the file is damaged.
    bool next(std::vector<char>& out)
    {
        if (m_ahead.empty())
            return false;
        std::optional<std::vector<char>> block = m_ahead.front().get();
        m_ahead.pop_front();
        if (!block) {
            m_ahead.clear(); // waits for the others
            return false;
        }
        out = std::move(*block);
        launch();
        return true;
    }
    // Every block was read, and then the end: the file is whole.
    bool atEnd() const noexcept { return m_ahead.empty() && m_ended; }

private:
    bool launch()
    {
        BlockHeader header {};
        if (m_rest.size() < sizeof header)
            return false;
        std::memcpy(&header, m_rest.data(), sizeof header);
        m_rest = m_rest.subspan(sizeof header);
        if (header.rawSize == 0 && header.packedSize == 0) {
            m_ended = m_rest.empty();
            return false;
        }
        if (header.rawSize == 0 || header.rawSize > kMaxBlockSize || header.packedSize > m_rest.size()) {
            m_rest = {};
            return false;
        }
        const std::span<const uchar> packed = m_rest.first(header.packedSize);
        m_rest = m_rest.subspan(header.packedSize);
        m_ahead.push_back(std::async(std::launch::async,
            [packed, size = header.rawSize, sum = header.checksum] { return unpack(packed, size, sum); }));
        return true;
    }

    std::span<const uchar> m_rest;
    std::deque<std::future<std::optional<std::vector<char>>>> m_ahead;
    bool m_ended = false;
};

// Reads a file as it is, or a packed one as its blocks come.
class Reader {
public:
    Reader(const uchar* data, std::size_t size)
        : m_p(reinterpret_cast<const char*>(data))
        , m_end(m_p + size)
    {
    }
    explicit Reader(Unpacker& blocks)
        : m_blocks(&blocks)
    {
    }

    template <typename T> T get()
    {
        T v {};
        if (const char* p = bytes(sizeof(T)))
            std::memcpy(&v, p, sizeof(T));
        return v;
    }
    std::uint64_t leb()
    {
        std::uint64_t v = 0;
        for (unsigned shift = 0; shift < 64; shift += 7) {
            const char* p = bytes(1);
            if (!p)
                return 0;
            const auto b = static_cast<unsigned char>(*p);
            v |= std::uint64_t {b & 0x7Fu} << shift;
            if (!(b & 0x80))
                return v;
        }
        m_ok = false;
        return 0;
    }
    std::wstring wide()
    {
        const auto len = get<std::uint16_t>();
        const char* p = bytes(len * sizeof(wchar_t));
        std::wstring s;
        if (p) {
            s.resize(len);
            std::memcpy(s.data(), p, len * sizeof(wchar_t));
        }
        return s;
    }
    // n bytes in a row; null (and failed) past the end.
    const char* bytes(std::size_t n)
    {
        if (static_cast<std::size_t>(m_end - m_p) < n && !fill(n)) {
            m_ok = false;
            m_p = m_end;
            return nullptr;
        }
        const char* p = m_p;
        m_p += n;
        return p;
    }
    bool ok() const noexcept { return m_ok; }

private:
    // Makes n bytes from the current position contiguous: what is left of
    // the window, then as many blocks as it takes.
    bool fill(std::size_t n)
    {
        if (!m_blocks)
            return false;
        m_window.erase(m_window.begin(), m_window.begin() + (m_p - m_window.data()));
        while (m_window.size() < n) {
            if (!m_blocks->next(m_block))
                return false;
            m_window.insert(m_window.end(), m_block.begin(), m_block.end());
        }
        m_p = m_window.data();
        m_end = m_p + m_window.size();
        return true;
    }

    const char* m_p = nullptr;
    const char* m_end = nullptr;
    Unpacker* m_blocks = nullptr;
    std::vector<char> m_window; // a packed file's bytes from the current position on
    std::vector<char> m_block;
    bool m_ok = true;
};

// The stored names more than one saved entry has, by where the index stores
// them (entries with the same name share its storage while names are
// interned; a name stored again later has one entry), and the number each
// gets. A name only one entry has needs no number kept: at that entry it is
// always the next one listed. Counting takes two bits per byte of name
// storage, the numbering one, a rank per 512 of them and 4 bytes per shared
// name. Numbering every name in a hash table, with a pointer to an entry of
// each, took 3.7 GB (more while the table doubled) for 182 million entries
// with names stored one each (GitHub #227); this takes ~0.3 GB there.
class SharedNames {
public:
    static constexpr std::uint32_t kUnnumbered = std::numeric_limits<std::uint32_t>::max();

    // Counts the names the live entries have: how many distinct ones.
    std::size_t count(const FileIndex& index)
    {
        const std::size_t words = ((index.nameChunkCount() << FileIndex::kNameChunkBits) + 63) / 64;
        std::vector<std::uint64_t> once(words, 0);
        m_twice.assign(words, 0);
        for (std::size_t c = 0; c < index.chunkCount(); ++c) {
            for (const Entry& e : index.chunk(c)) {
                if (e.isDeleted())
                    continue;
                const std::uint64_t bit = std::uint64_t {1} << (e.nameOffset & 63);
                std::uint64_t& seen = once[e.nameOffset >> 6];
                if (seen & bit)
                    m_twice[e.nameOffset >> 6] |= bit;
                seen |= bit;
            }
        }
        std::size_t distinct = 0;
        for (const std::uint64_t w : once)
            distinct += static_cast<std::size_t>(std::popcount(w));
        once = {}; // gone before the numbers are made
        m_rank.resize(words / kRankWords + 1);
        std::uint32_t shared = 0;
        for (std::size_t w = 0; w < words; ++w) {
            if (w % kRankWords == 0)
                m_rank[w / kRankWords] = shared;
            shared += static_cast<std::uint32_t>(std::popcount(m_twice[w]));
        }
        m_numbers.assign(shared, kUnnumbered);
        return distinct;
    }

    // The number of a shared name (kUnnumbered until it has one); nullptr
    // for a name only one entry has.
    std::uint32_t* number(std::uint32_t offset) noexcept
    {
        const std::size_t w = offset >> 6;
        const std::uint64_t bit = std::uint64_t {1} << (offset & 63);
        if (!(m_twice[w] & bit))
            return nullptr;
        std::size_t rank = m_rank[w / kRankWords];
        for (std::size_t i = w - w % kRankWords; i < w; ++i)
            rank += static_cast<std::size_t>(std::popcount(m_twice[i]));
        return &m_numbers[rank + static_cast<std::size_t>(std::popcount(m_twice[w] & (bit - 1)))];
    }

private:
    static constexpr std::size_t kRankWords = 8;
    std::vector<std::uint64_t> m_twice; // a bit per byte of name storage: a name more than one entry has starts there
    std::vector<std::uint32_t> m_rank; // shared names before each kRankWords words
    std::vector<std::uint32_t> m_numbers; // by rank
};

// The lists of CrawlRules, in a fixed order: four before version 10.
template <typename Rules, typename F> void forEachList(Rules& rules, std::uint32_t version, F&& f)
{
    f(rules.excludedPaths);
    f(rules.excludedNames);
    f(rules.lowPriorityPaths);
    f(rules.lowPriorityNames);
    if (version >= 10)
        f(rules.keptPaths);
}

// ---- version 12: the index's own blocks, plain, mapped on load ------------
//
// Layout (little endian; every part starts on an 8-byte boundary):
//   magic[8] "QFINDX12" version:u32 headerBytes:u32 epoch:u64
//   volumeCount:u32 rootCount:u32
//   slotCount:u64 liveCount:u64 nameChunks:u64 nameUsed:u64
//   namesOffset:u64 scanOffset:u64 linksOffset:u64 timesOffset:u64 createdOffset:u64
//   priorOffset:u64 tableCount:u64 tablesOffset:u64 attachmentOffset:u64 attachmentBytes:u64 endOffset:u64
//   endMarker:u32 pad:u32
//   volumes: { len:u32 pad:u32 root:wchar[len] serial:u32 pad:u32 journalId:u64 usn:i64 }*
//   roots: EntryId[rootCount]
//   rules: 5 x { count:u32 { len:u16 text:wchar[len] }* }, then padded to headerBytes
//   names:   nameChunks x (kNameChunkSize + text::kReadPastEnd); the last one has nameUsed bytes in use
//   scan:    EntryScan[slotCount]  (nameOffset:u32, parent:EntryId, flags:u8: nine bytes)
//   links:   EntryLinks[slotCount] (childOrSize:u32, nextSibling:EntryId: eight bytes)
//   times:   FileTime[slotCount]
//   created: FileTime[slotCount]
//   prior:   u8[slotCount], the entry's prior class (see ws::PriorClass), written once here
//   tables:  { root:u32 count:u32 slots:u32 pad:u32 { record:u32 id:u32 }[slots] }*
//   attachment: attachmentBytes     end: endMarker:u32
//
// Unlike v11 this is not a packed stream of pre-order entries but the blocks
// the index keeps, as fixed-width arrays: what a load does is a
// CreateFileMapping and a MapViewOfFile, then FileIndex::adopt points the
// index at the columns and the name chunks. Nothing is parsed, decoded or
// copied, and ids are the file's own: an entry removed since keeps its slot
// (flagged) until a save writes the file again.
constexpr char kBlocksMagic[8] = {'Q', 'F', 'I', 'N', 'D', 'X', '1', '2'};
constexpr std::uint32_t kBlocksVersion = 12;
constexpr std::size_t kNameStride = FileIndex::kNameChunkSize + text::kReadPastEnd;

constexpr std::size_t align8(std::size_t bytes) noexcept
{
    return (bytes + 7) & ~std::size_t {7};
}

struct BlocksHeader {
    char magic[8];
    std::uint32_t version;
    std::uint32_t headerBytes;
    std::uint64_t epoch;
    std::uint32_t volumeCount;
    std::uint32_t rootCount;
    std::uint64_t slotCount;
    std::uint64_t liveCount;
    std::uint64_t nameChunks;
    std::uint64_t nameUsed;
    std::uint64_t namesOffset;
    std::uint64_t scanOffset;
    std::uint64_t linksOffset;
    std::uint64_t timesOffset;
    std::uint64_t createdOffset;
    std::uint64_t priorOffset;
    std::uint64_t tableCount;
    std::uint64_t tablesOffset;
    std::uint64_t attachmentOffset;
    std::uint64_t attachmentBytes;
    std::uint64_t endOffset;
    std::uint32_t endMarker;
    std::uint32_t pad;
};
static_assert(sizeof(BlocksHeader) % 8 == 0, "the parts after the header start on an 8-byte boundary");
static_assert(offsetof(BlocksHeader, slotCount) % 8 == 0 && offsetof(BlocksHeader, namesOffset) % 8 == 0
    && offsetof(BlocksHeader, tableCount) % 8 == 0,
    "the 64-bit fields stay aligned");
// The columns are the index's own arrays: a layout change here is a new version.
static_assert(sizeof(EntryScan) == 9 && sizeof(EntryLinks) == 8 && sizeof(FileTime) == 4,
    "the entry columns are the structures the index reads");
// The prior class byte's bits are the format: a change is version 13.
static_assert(PriorClass::DepthMask == 0x03 && PriorClass::Directory == 0x04 && PriorClass::ExtMask == 0x18
        && PriorClass::ExtShift == 3 && PriorClass::Opened == 0x20,
    "the prior class byte keeps bits 0-1 depth, bit 2 folder, bits 3-4 extension, bit 5 opened");

// What the prior class of each slot is, computed once here from the entry as
// the index holds it. An entry removed since is zero: it has no class.
// The opened-files bit has no supplier in the index yet (that list belongs to
// the shell side), so it is written as zero — the field is reserved, and a
// later save fills it without a new version.
std::vector<std::uint8_t> priorClasses(const FileIndex& index)
{
    const std::size_t count = index.slotCount();
    std::vector<std::uint8_t> prior(count, 0);
    if (count == 0)
        return prior;
    std::vector<std::uint8_t> depth(count, 0xFF);
    std::vector<EntryId> chain;
    for (std::size_t i = 0; i < count; ++i) {
        const EntryId id = static_cast<EntryId>(i);
        const EntryScan& e = index.scan(id);
        if (e.isDeleted())
            continue;
        if (depth[id] == 0xFF) {
            chain.clear();
            EntryId at = id;
            while (at != kNoEntry && at < count && depth[at] == 0xFF && chain.size() <= count) {
                chain.push_back(at);
                at = index.scan(at).parent;
            }
            std::uint8_t level = at == kNoEntry || at >= count ? 0 : static_cast<std::uint8_t>(depth[at] + 1);
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
                depth[*it] = level;
                if (level < 0xFF)
                    ++level;
            }
        }
        const std::uint8_t ext = priorExtensionBand(index.name(e), e.isDir());
        prior[i] = static_cast<std::uint8_t>(priorDepthBand(depth[id])
            | (e.isDir() ? PriorClass::Directory : 0) | (ext << PriorClass::ExtShift));
    }
    return prior;
}


// A mapped snapshot: the file, its section and the view the index's blocks
// point into. Let go of once the last block goes; the index holds it.
struct Region {
    win32::UniqueHandle file;
    win32::UniqueHandle mapping;
    const char* base = nullptr;
    std::size_t bytes = 0;

    ~Region()
    {
        if (base)
            ::UnmapViewOfFile(base);
    }
};

// The epoch of the file already there (0: none, or one written before v12).
std::uint64_t epochOf(const QString& filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    BlocksHeader header {};
    if (file.read(reinterpret_cast<char*>(&header), static_cast<qint64>(sizeof header)) != static_cast<qint64>(sizeof header))
        return 0;
    if (std::memcmp(header.magic, kBlocksMagic, sizeof kBlocksMagic) != 0 || header.version != kBlocksVersion)
        return 0;
    return header.epoch;
}

bool savePacked(const FileIndex& index, const std::vector<VolumeInfo>& volumes,
    const std::vector<JournalPosition>& journals, const CrawlRules& rules, const QString& filePath,
    const Attachment& attachment)
{
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QSaveFile file(filePath); // atomic replace: a crash never leaves half a snapshot
    if (!file.open(QIODevice::WriteOnly))
        return false;

    Writer w(file);
    w.bytes(kMagic, sizeof kMagic);
    w.put(kVersion);
    w.put(static_cast<std::uint32_t>(volumes.size()));
    for (std::size_t i = 0; i < volumes.size(); ++i) {
        const auto& v = volumes[i];
        const JournalPosition journal = i < journals.size() ? journals[i] : JournalPosition {};
        w.put(static_cast<std::uint16_t>(v.root.size()));
        w.bytes(v.root.data(), v.root.size() * sizeof(wchar_t));
        w.put(v.serial);
        w.put(journal.journalId);
        w.put(journal.usn);
    }
    forEachList(rules, kVersion, [&](const std::vector<std::wstring>& list) {
        w.put(static_cast<std::uint32_t>(list.size()));
        for (const std::wstring& s : list) {
            const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(s.size(), 0xFFFF));
            w.put(len);
            w.bytes(s.data(), len * sizeof(wchar_t));
        }
    });
    // Pre-order walks from the roots: parents come before children, and
    // deleted entries are unreachable, so the file is compact.
    const auto forEachEntry = [&](auto&& f) {
        std::vector<EntryId> stack;
        for (const EntryId root : index.roots()) {
            stack.push_back(root);
            while (!stack.empty()) {
                const EntryId id = stack.back();
                stack.pop_back();
                const Entry& e = index.entry(id);
                if (e.isDeleted())
                    continue;
                f(id, e);
                for (EntryId c = e.firstChild(); c != kNoEntry; c = index.entry(c).nextSibling)
                    stack.push_back(c);
            }
        }
    };
    // The names, in the order the entries first have them: counted in one
    // pass over the entries, listed in a walk, used in another.
    SharedNames shared;
    const std::size_t nameCount = shared.count(index);
    w.put(static_cast<std::uint32_t>(nameCount));
    std::uint32_t listed = 0;
    std::uint32_t entryCount = 0;
    std::string nameGroup;
    std::size_t inGroup = 0;
    const auto putNames = [&] {
        w.put(static_cast<std::uint32_t>(nameGroup.size()));
        w.bytes(nameGroup.data(), nameGroup.size());
        nameGroup.clear();
        inGroup = 0;
    };
    forEachEntry([&](EntryId, const Entry& e) {
        ++entryCount;
        if (std::uint32_t* number = shared.number(e.nameOffset)) {
            if (*number != SharedNames::kUnnumbered)
                return; // listed already
            *number = listed;
        }
        ++listed;
        nameGroup.append(index.name(e));
        nameGroup.push_back('\0');
        if (++inGroup == kGroup)
            putNames();
    });
    if (inGroup > 0)
        putNames();
    w.put(entryCount);
    std::vector<EntryId> newId(index.slotCount(), kNoEntry); // by the folder tables and the attachment too
    std::uint32_t next = 0;
    std::string backs;
    std::string flags;
    std::string names;
    std::string times;
    std::string sizes;
    std::string created;
    const auto group = [&] {
        w.put(static_cast<std::uint32_t>(backs.size()));
        w.bytes(backs.data(), backs.size());
        w.bytes(flags.data(), flags.size());
        w.put(static_cast<std::uint32_t>(names.size()));
        w.bytes(names.data(), names.size());
        w.put(static_cast<std::uint32_t>(times.size()));
        w.bytes(times.data(), times.size());
        w.put(static_cast<std::uint32_t>(sizes.size()));
        w.bytes(sizes.data(), sizes.size());
        w.put(static_cast<std::uint32_t>(created.size()));
        w.bytes(created.data(), created.size());
        backs.clear();
        flags.clear();
        names.clear();
        times.clear();
        sizes.clear();
        created.clear();
    };
    std::uint32_t written = 0;
    std::uint32_t firstUnused = 0; // the number of the first name no entry so far has
    FileTime timeBefore = 0;
    forEachEntry([&](EntryId id, const Entry& e) {
        newId[id] = next++; // a parent's is set already: it comes first
        putLeb(backs, e.parent == kNoEntry ? 0 : newId[id] - newId[e.parent]);
        flags.push_back(static_cast<char>(e.flags & EntryFlag::Persistent));
        // A name only this entry has is the next one listed, as is a shared
        // one the first time.
        const std::uint32_t* number = shared.number(e.nameOffset);
        const bool firstTime = !number || *number == firstUnused;
        putLeb(names, firstTime ? 0 : std::uint64_t {*number} + 1);
        firstUnused += firstTime ? 1 : 0;
        const FileTime time = index.modified(id);
        const std::int64_t step = std::int64_t {time} - timeBefore;
        putLeb(times, step < 0 ? (static_cast<std::uint64_t>(-step) << 1) - 1 : static_cast<std::uint64_t>(step) << 1);
        timeBefore = time;
        // Sizes as bytes (what the packed float stands for; packs back to the
        // same): a few bytes each, where the packed bits would take five.
        const FileSize size = index.size(id);
        putLeb(sizes, size == kUnknownSize ? 0 : unpackSize(size) + 1);
        putLeb(created, index.created(id));
        if (++written % kGroup == 0)
            group();
    });
    if (written % kGroup != 0)
        group();
    shared = {};

    // Folder record numbers, for the folders that made it into the file.
    const auto saved = [&](EntryId id) { return id < newId.size() && newId[id] != kNoEntry && index.scan(id).isDir(); };
    std::uint32_t tables = 0;
    for (const EntryId root : index.roots())
        tables += index.folderRecords(root) && saved(root) ? 1 : 0;
    w.put(tables);
    std::vector<std::pair<EntryId, std::uint32_t>> folders; // with their records
    for (const EntryId root : index.roots()) {
        const RecordTable* table = index.folderRecords(root);
        if (!table || !saved(root))
            continue;
        folders.clear();
        table->forEach([&](std::uint32_t record, EntryId id) {
            if (saved(id))
                folders.emplace_back(newId[id], record);
        });
        std::sort(folders.begin(), folders.end());
        std::string folderColumn;
        std::string recordColumn;
        std::pair<EntryId, std::uint32_t> before {0, 0};
        for (const auto& f : folders) {
            putLeb(folderColumn, f.first - before.first);
            const auto step = static_cast<std::int64_t>(f.second) - static_cast<std::int64_t>(before.second);
            putLeb(recordColumn, step < 0 ? (static_cast<std::uint64_t>(-step) << 1) - 1 : static_cast<std::uint64_t>(step) << 1);
            before = f;
        }
        w.put(newId[root]);
        w.put(static_cast<std::uint32_t>(folders.size()));
        w.put(static_cast<std::uint32_t>(folderColumn.size()));
        w.bytes(folderColumn.data(), folderColumn.size());
        w.put(static_cast<std::uint32_t>(recordColumn.size()));
        w.bytes(recordColumn.data(), recordColumn.size());
    }

    const std::vector<char> attached = attachment ? attachment(newId) : std::vector<char>();
    w.put(static_cast<std::uint64_t>(attached.size()));
    w.bytes(attached.data(), attached.size());

    w.put(kEndMarker);
    // Every live entry reached from a root, each name listed once.
    if (!w.finish() || next != index.liveCount() || next != entryCount || listed != nameCount) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

// Writes the index's blocks as they are (version 12): the columns are copied
// chunk by chunk, the names chunk by chunk, and nothing is compressed, so a
// load maps them straight. Written to the same file atomically, one epoch on.
bool saveBlocks(const FileIndex& index, const std::vector<VolumeInfo>& volumes,
    const std::vector<JournalPosition>& journals, const CrawlRules& rules, const QString& filePath,
    const Attachment& attachment)
{
    // The header's variable part (volumes, roots, rules) comes first, so that
    // where each column goes is known before a byte is written.
    std::string variable;
    const auto putValue = [&variable](const auto& v) { variable.append(reinterpret_cast<const char*>(&v), sizeof v); };
    for (std::size_t i = 0; i < volumes.size(); ++i) {
        const auto& v = volumes[i];
        const JournalPosition journal = i < journals.size() ? journals[i] : JournalPosition {};
        const auto rootBytes = static_cast<std::uint32_t>(v.root.size() * sizeof(wchar_t));
        putValue(rootBytes);
        putValue(std::uint32_t {0});
        variable.append(reinterpret_cast<const char*>(v.root.data()), rootBytes);
        putValue(v.serial);
        putValue(std::uint32_t {0});
        putValue(journal.journalId);
        putValue(journal.usn);
    }
    for (const EntryId root : index.roots())
        putValue(root);
    forEachList(rules, kBlocksVersion, [&](const std::vector<std::wstring>& list) {
        putValue(static_cast<std::uint32_t>(list.size()));
        for (const std::wstring& s : list) {
            const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(s.size(), 0xFFFF));
            putValue(len);
            variable.append(reinterpret_cast<const char*>(s.data()), len * sizeof(wchar_t));
        }
    });

    // One class byte per slot, computed here and never again: a loader takes
    // it back as it was (see priorClasses).
    const std::vector<std::uint8_t> prior = priorClasses(index);

    BlocksHeader header;
    std::memset(&header, 0, sizeof header);
    std::memcpy(header.magic, kBlocksMagic, sizeof kBlocksMagic);
    header.version = kBlocksVersion;
    header.epoch = epochOf(filePath) + 1;
    header.volumeCount = static_cast<std::uint32_t>(volumes.size());
    header.rootCount = static_cast<std::uint32_t>(index.roots().size());
    header.slotCount = index.slotCount();
    header.liveCount = index.liveCount();
    header.nameChunks = index.nameChunkCount();
    header.nameUsed = index.nameChunkCount() == 0 ? 0 : index.nameUsed();
    header.tableCount = 0;
    header.endMarker = kEndMarker;
    header.headerBytes = static_cast<std::uint32_t>(align8(sizeof header + variable.size()));

    const auto offsetAfter = [](std::size_t at, std::size_t bytes) { return align8(at + bytes); };
    header.namesOffset = header.headerBytes;
    header.scanOffset = offsetAfter(header.namesOffset, static_cast<std::size_t>(header.nameChunks) * kNameStride);
    header.linksOffset = offsetAfter(header.scanOffset, static_cast<std::size_t>(header.slotCount) * sizeof(EntryScan));
    header.timesOffset = offsetAfter(header.linksOffset, static_cast<std::size_t>(header.slotCount) * sizeof(EntryLinks));
    header.createdOffset = offsetAfter(header.timesOffset, static_cast<std::size_t>(header.slotCount) * sizeof(FileTime));
    header.priorOffset = offsetAfter(header.createdOffset, static_cast<std::size_t>(header.slotCount) * sizeof(FileTime));
    header.tablesOffset = offsetAfter(header.priorOffset, static_cast<std::size_t>(header.slotCount));

    struct TableOut {
        EntryId root;
        std::uint32_t count;
        std::uint32_t slotCount;
        std::vector<std::uint32_t> pairs;
    };
    std::vector<TableOut> tables;
    std::size_t tablesBytes = 0;
    for (const EntryId root : index.roots()) {
        const RecordTable* table = index.folderRecords(root);
        if (!table || table->storedSlots() == 0)
            continue;
        const std::size_t stored = table->storedSlots();
        TableOut out {root, static_cast<std::uint32_t>(table->size()), static_cast<std::uint32_t>(stored),
            std::vector<std::uint32_t>(stored * 2)};
        table->exportSlots(out.pairs.data());
        tablesBytes += 16 + out.pairs.size() * sizeof(std::uint32_t);
        tables.push_back(std::move(out));
    }
    header.tableCount = tables.size();
    header.attachmentOffset = offsetAfter(header.tablesOffset, tablesBytes);

    const std::vector<char> attached = attachment ? attachment([&] {
        // Ids are the file's own: only removed slots have none.
        std::vector<EntryId> ids(index.slotCount(), kNoEntry);
        for (std::size_t i = 0; i < ids.size(); ++i)
            if (!index.scan(static_cast<EntryId>(i)).isDeleted())
                ids[i] = static_cast<EntryId>(i);
        return ids;
    }()) : std::vector<char>();
    header.attachmentBytes = attached.size();
    header.endOffset = header.attachmentOffset + header.attachmentBytes;

    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QSaveFile file(filePath); // atomic replace: a crash never leaves half a snapshot
    if (!file.open(QIODevice::WriteOnly))
        return false;
    std::size_t at = 0;
    const auto put = [&](const void* p, std::size_t n) {
        if (n > 0 && file.write(static_cast<const char*>(p), static_cast<qint64>(n)) != static_cast<qint64>(n))
            return false;
        at += n;
        return true;
    };
    const auto padTo = [&](std::size_t to) {
        static const char zeros[4096] {};
        while (at < to) {
            const std::size_t n = std::min<std::size_t>(to - at, sizeof zeros);
            if (!put(zeros, n))
                return false;
        }
        return true;
    };
    bool ok = put(&header, sizeof header) && put(variable.data(), variable.size());
    ok = ok && padTo(header.namesOffset);
    for (std::size_t c = 0; ok && c < header.nameChunks; ++c) {
        const std::size_t used = c + 1 == header.nameChunks ? header.nameUsed : FileIndex::kNameChunkSize;
        ok = put(index.nameChunkData(c), used) && padTo(header.namesOffset + (c + 1) * kNameStride);
    }
    const std::size_t chunks = (header.slotCount + FileIndex::kChunkSize - 1) >> FileIndex::kChunkBits;
    const auto chunkEntries = [&](std::size_t c) {
        const std::size_t first = c << FileIndex::kChunkBits;
        return std::min<std::size_t>(FileIndex::kChunkSize, header.slotCount - first);
    };
    ok = ok && padTo(header.scanOffset);
    for (std::size_t c = 0; ok && c < chunks; ++c)
        ok = put(index.scanBlock(c), chunkEntries(c) * sizeof(EntryScan));
    ok = ok && padTo(header.linksOffset);
    for (std::size_t c = 0; ok && c < chunks; ++c)
        ok = put(index.linksBlock(c), chunkEntries(c) * sizeof(EntryLinks));
    ok = ok && padTo(header.timesOffset);
    for (std::size_t c = 0; ok && c < chunks; ++c)
        ok = put(index.timesBlock(c), chunkEntries(c) * sizeof(FileTime));
    ok = ok && padTo(header.createdOffset);
    for (std::size_t c = 0; ok && c < chunks; ++c)
        ok = put(index.createdBlock(c), chunkEntries(c) * sizeof(FileTime));
    ok = ok && padTo(header.priorOffset);
    ok = ok && put(prior.data(), prior.size());
    ok = ok && padTo(header.tablesOffset);
    for (const TableOut& table : tables) {
        if (!ok)
            break;
        std::string record;
        record.append(reinterpret_cast<const char*>(&table.root), sizeof table.root);
        record.append(reinterpret_cast<const char*>(&table.count), sizeof table.count);
        record.append(reinterpret_cast<const char*>(&table.slotCount), sizeof table.slotCount);
        record.append(sizeof(std::uint32_t), '\0');
        ok = put(record.data(), record.size())
            && put(table.pairs.data(), table.pairs.size() * sizeof(std::uint32_t));
    }
    ok = ok && padTo(header.attachmentOffset)
        && (attached.empty() || put(attached.data(), attached.size())) && put(&header.endMarker, sizeof header.endMarker);
    if (!ok || at != header.endOffset + sizeof header.endMarker) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

// Maps a version 12 snapshot: the file, the section, the view, then the
// header read in place and FileIndex::adopt on top. What a cold start then
// costs is the file's first page faults, not its parse.
std::optional<Contents> loadBlocks(const QString& filePath, std::size_t privateBudget)
{
    const std::wstring native = win32::longPath(QDir::toNativeSeparators(filePath).toStdWString());
    auto region = std::make_shared<Region>();
    region->file = win32::UniqueHandle(::CreateFileW(native.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!region->file.valid())
        return std::nullopt;
    LARGE_INTEGER size {};
    if (!::GetFileSizeEx(region->file.get(), &size) || size.QuadPart < static_cast<LONGLONG>(sizeof(BlocksHeader)))
        return std::nullopt;
    region->bytes = static_cast<std::size_t>(size.QuadPart);
    region->mapping = win32::UniqueHandle(::CreateFileMappingW(region->file.get(), nullptr, PAGE_READONLY, 0, 0, nullptr));
    if (!region->mapping.valid())
        return std::nullopt;
    region->base = static_cast<const char*>(::MapViewOfFile(region->mapping.get(), FILE_MAP_READ, 0, 0, 0));
    if (!region->base)
        return std::nullopt;

    BlocksHeader header;
    std::memcpy(&header, region->base, sizeof header);
    if (std::memcmp(header.magic, kBlocksMagic, sizeof kBlocksMagic) != 0 || header.version != kBlocksVersion)
        return std::nullopt;
    const auto fits = [&](std::uint64_t offset, std::uint64_t bytes) {
        return offset >= header.headerBytes && offset <= region->bytes && bytes <= region->bytes - offset;
    };
    const auto nameBytes = header.nameChunks * kNameStride;
    if (header.headerBytes < sizeof header || header.headerBytes > region->bytes || header.slotCount == 0
        || header.liveCount > header.slotCount || header.nameUsed > FileIndex::kNameChunkSize
        || !fits(header.namesOffset, nameBytes)
        || !fits(header.scanOffset, header.slotCount * sizeof(EntryScan))
        || !fits(header.linksOffset, header.slotCount * sizeof(EntryLinks))
        || !fits(header.timesOffset, header.slotCount * sizeof(FileTime))
        || !fits(header.createdOffset, header.slotCount * sizeof(FileTime))
        || !fits(header.priorOffset, header.slotCount)
        || !fits(header.tablesOffset, 0) || !fits(header.attachmentOffset, header.attachmentBytes)
        || !fits(header.endOffset, sizeof header.endMarker))
        return std::nullopt;
    std::uint32_t marker = 0;
    std::memcpy(&marker, region->base + header.endOffset, sizeof marker);
    if (marker != kEndMarker)
        return std::nullopt;

    Contents contents;
    // The header's variable part, in the order saveBlocks wrote it. A read
    // past it, or a short one, leaves `ok` false.
    std::size_t at = sizeof header;
    const auto take = [&](std::size_t n) -> const char* {
        if (at > header.headerBytes || n > header.headerBytes - at) {
            at = header.headerBytes;
            return nullptr;
        }
        const char* p = region->base + at;
        at += n;
        return p;
    };
    const auto readValue = [&](auto& v) {
        const char* p = take(sizeof v);
        if (p)
            std::memcpy(&v, p, sizeof v);
        return p != nullptr;
    };
    std::uint32_t rootBytes = 0;
    std::uint32_t padding = 0;
    for (std::uint32_t i = 0; i < header.volumeCount; ++i) {
        VolumeInfo volume;
        JournalPosition journal;
        if (!readValue(rootBytes) || !readValue(padding) || rootBytes > 0xFFFF * sizeof(wchar_t))
            return std::nullopt;
        const char* root = take(rootBytes);
        if (!root)
            return std::nullopt;
        volume.root.assign(reinterpret_cast<const wchar_t*>(root), rootBytes / sizeof(wchar_t));
        if (!readValue(volume.serial) || !readValue(padding) || !readValue(journal.journalId) || !readValue(journal.usn))
            return std::nullopt;
        contents.volumes.push_back(std::move(volume));
        contents.journals.push_back(journal);
    }
    FileIndex::SnapshotBlock block;
    for (std::uint32_t i = 0; i < header.rootCount; ++i) {
        EntryId root = kNoEntry;
        if (!readValue(root))
            return std::nullopt;
        block.roots.push_back(root);
    }
    CrawlRules rules;
    bool parsed = true;
    forEachList(rules, kBlocksVersion, [&](std::vector<std::wstring>& list) {
        if (!parsed)
            return;
        std::uint32_t n = 0;
        if (!readValue(n)) {
            parsed = false;
            return;
        }
        for (std::uint32_t k = 0; k < n; ++k) {
            std::uint16_t len = 0;
            if (!readValue(len)) {
                parsed = false;
                return;
            }
            const char* text = take(len * sizeof(wchar_t));
            if (!text) {
                parsed = false;
                return;
            }
            list.emplace_back(reinterpret_cast<const wchar_t*>(text), len);
        }
    });
    if (!parsed || at > header.headerBytes)
        return std::nullopt;
    contents.rules = std::move(rules);

    block.scan = reinterpret_cast<const EntryScan*>(region->base + header.scanOffset);
    block.links = reinterpret_cast<const EntryLinks*>(region->base + header.linksOffset);
    block.times = reinterpret_cast<const FileTime*>(region->base + header.timesOffset);
    block.created = reinterpret_cast<const FileTime*>(region->base + header.createdOffset);
    block.prior = reinterpret_cast<const std::uint8_t*>(region->base + header.priorOffset);
    block.names = header.nameChunks > 0 ? region->base + header.namesOffset : nullptr;
    block.nameChunks = static_cast<std::size_t>(header.nameChunks);
    block.nameUsed = static_cast<std::size_t>(header.nameUsed);
    block.count = static_cast<std::size_t>(header.slotCount);
    block.live = static_cast<std::size_t>(header.liveCount);

    std::vector<FileIndex::SnapshotTable> tables;
    std::size_t tableAt = static_cast<std::size_t>(header.tablesOffset);
    for (std::uint64_t t = 0; t < header.tableCount; ++t) {
        FileIndex::SnapshotTable table;
        std::uint32_t count = 0;
        std::uint32_t capacity = 0;
        std::uint32_t pad = 0;
        if (tableAt + 16 > region->bytes)
            return std::nullopt;
        std::memcpy(&table.root, region->base + tableAt, 4);
        std::memcpy(&count, region->base + tableAt + 4, 4);
        std::memcpy(&capacity, region->base + tableAt + 8, 4);
        std::memcpy(&pad, region->base + tableAt + 12, 4);
        tableAt += 16;
        if (capacity > (1u << 26) || count > capacity || tableAt + static_cast<std::size_t>(capacity) * 8 > region->bytes)
            return std::nullopt;
        table.capacity = capacity;
        table.count = count;
        table.pairs = reinterpret_cast<const std::uint32_t*>(region->base + tableAt);
        tableAt += static_cast<std::size_t>(capacity) * 8;
        tables.push_back(table);
    }

    auto index = std::make_unique<FileIndex>(privateBudget ? privateBudget : FileIndex::defaultPrivateBudget());
    if (!index->adopt(block, tables, std::shared_ptr<void>(region, region.get()))) {
        return std::nullopt;
    }
    contents.attachment.assign(region->base + header.attachmentOffset,
        region->base + header.attachmentOffset + header.attachmentBytes);
    index->setEpoch(header.epoch);
    index->setInterning(false);
    contents.times = true;
    contents.created = true;
    contents.linkFlags = true;
    contents.index = std::move(index);
    return contents;
}

} // namespace

bool save(const FileIndex& index, const std::vector<VolumeInfo>& volumes,
    const std::vector<JournalPosition>& journals, const CrawlRules& rules, const QString& filePath,
    const Attachment& attachment)
{
    // SAMPAN_SNAPSHOT_V11=1 writes the packed format instead: what an older
    // build reads, for comparing the two and for the upgrade test (v11 read
    // into v12 here).
    if (qEnvironmentVariableIsSet("SAMPAN_SNAPSHOT_V11"))
        return savePacked(index, volumes, journals, rules, filePath, attachment);
    return saveBlocks(index, volumes, journals, rules, filePath, attachment);
}

std::optional<Contents> load(const QString& filePath, std::size_t privateBudget)
{
    // Version 12 first: mapping it is all that is needed. A file of an older
    // version is not one (its magic differs) and is read below as before.
    if (std::optional<Contents> mapped = loadBlocks(filePath, privateBudget))
        return mapped;
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const qint64 size = file.size();
    if (size < 32)
        return std::nullopt;
    uchar* data = file.map(0, size);
    if (!data)
        return std::nullopt;
    diagnostics::traceStart("snap-mapped");

    struct Unmap {
        QFile& f;
        uchar* p;
        ~Unmap() { f.unmap(p); }
    } unmap {file, data};

    const auto bytes = static_cast<std::size_t>(size);
    const bool packed = std::memcmp(data, kPackedMagic, sizeof kPackedMagic) == 0;
    std::optional<Unpacker> blocks;
    if (packed)
        blocks.emplace(std::span<const uchar>(data + sizeof kPackedMagic, bytes - sizeof kPackedMagic));
    Reader r = packed ? Reader(*blocks) : Reader(data, bytes);
    const char* magic = r.bytes(sizeof kMagic);
    const auto version = r.get<std::uint32_t>();
    if (!magic || std::memcmp(magic, kMagic, sizeof kMagic) != 0 || version < kOldestVersion || version > kVersion)
        return std::nullopt;

    Contents contents;
    const auto volumeCount = r.get<std::uint32_t>();
    if (!r.ok() || volumeCount > 26)
        return std::nullopt;
    for (std::uint32_t i = 0; i < volumeCount; ++i) {
        VolumeInfo volume;
        volume.root = r.wide();
        volume.serial = r.get<std::uint32_t>();
        JournalPosition journal;
        journal.journalId = r.get<std::uint64_t>();
        journal.usn = r.get<std::int64_t>();
        if (!r.ok())
            return std::nullopt;
        contents.volumes.push_back(std::move(volume));
        contents.journals.push_back(journal);
    }
    if (version >= 3) {
        CrawlRules rules;
        forEachList(rules, version, [&](std::vector<std::wstring>& list) {
            const auto n = r.get<std::uint32_t>();
            for (std::uint32_t k = 0; k < n && r.ok(); ++k)
                list.push_back(r.wide());
        });
        if (!r.ok())
            return std::nullopt;
        contents.rules = std::move(rules);
    }
    diagnostics::traceStart("snap-rules");

    auto index = std::make_unique<FileIndex>(privateBudget ? privateBudget : FileIndex::defaultPrivateBudget());
    // Version 5 on: the names once each, stored as they come.
    std::vector<std::uint32_t> names; // where the index stores them
    if (version >= 5) {
        const auto nameCount = r.get<std::uint32_t>();
        if (!r.ok() || nameCount > (1u << 28))
            return std::nullopt;
        names.reserve(nameCount);
        while (version >= 6 && names.size() < nameCount) {
            const std::size_t n = std::min<std::size_t>(kGroup, nameCount - names.size());
            const auto groupBytes = r.get<std::uint32_t>();
            const char* p = r.ok() ? r.bytes(groupBytes) : nullptr;
            if (!p)
                return std::nullopt;
            const char* const end = p + groupBytes;
            for (std::size_t k = 0; k < n; ++k) {
                const auto* zero = static_cast<const char*>(std::memchr(p, 0, static_cast<std::size_t>(end - p)));
                if (!zero || zero == p || zero - p > 0xFFFF)
                    return std::nullopt;
                const auto length = static_cast<std::uint16_t>(zero - p);
                names.push_back(index->storeName({p, length}));
                p = zero + 1;
            }
            if (p != end)
                return std::nullopt;
        }
        while (version == 5 && names.size() < nameCount) {
            const auto length = r.get<std::uint16_t>();
            const char* name = r.bytes(length);
            if (!r.ok() || length == 0)
                return std::nullopt;
            names.push_back(index->storeName({name, length}));
        }
    } else {
        index->setInterning(true); // the same name comes many times
    }
    const auto count = r.get<std::uint32_t>();
    if (!r.ok())
        return std::nullopt;
    diagnostics::traceStart("snap-names");
    // Entry i, its parent `back` entries before it (0: a root).
    const auto add = [&](std::uint32_t i, std::uint64_t back, std::uint8_t flags, std::uint32_t offset) {
        if (back == 0) {
            if (!(flags & EntryFlag::Root))
                return false;
            index->addStored(kNoEntry, offset, flags);
            return true;
        }
        // Ids are assigned sequentially, so file order == entry id.
        const auto parent = static_cast<EntryId>(i - back);
        if (back > i || index->scan(parent).isDeleted() || !index->scan(parent).isDir())
            return false;
        index->addStored(parent, offset, flags);
        return true;
    };
    if (version >= 6) {
        std::uint32_t firstUnused = 0; // the first name no entry so far has
        std::int64_t time = 0; // the entry's before
        for (std::uint32_t start = 0; start < count; start += kGroup) {
            const std::size_t n = std::min<std::size_t>(kGroup, count - start);
            // Each column taken out before the next is read: that may move the window.
            const auto backBytes = r.get<std::uint32_t>();
            const char* p = r.ok() ? r.bytes(backBytes) : nullptr;
            const auto backs = p ? lebColumn(p, backBytes, n) : std::nullopt;
            const char* f = backs ? r.bytes(n) : nullptr;
            if (!f)
                return std::nullopt;
            const std::vector<std::uint8_t> flags(f, f + n);
            const auto nameBytes = r.get<std::uint32_t>();
            p = r.ok() ? r.bytes(nameBytes) : nullptr;
            const auto codes = p ? lebColumn(p, nameBytes, n) : std::nullopt;
            if (!codes)
                return std::nullopt;
            std::optional<std::vector<std::uint64_t>> times;
            if (version >= 7) {
                const auto timeBytes = r.get<std::uint32_t>();
                p = r.ok() ? r.bytes(timeBytes) : nullptr;
                times = p ? lebColumn(p, timeBytes, n) : std::nullopt;
                if (!times)
                    return std::nullopt;
            }
            std::optional<std::vector<std::uint64_t>> sizes;
            if (version >= 8) {
                const auto sizeBytes = r.get<std::uint32_t>();
                p = r.ok() ? r.bytes(sizeBytes) : nullptr;
                sizes = p ? lebColumn(p, sizeBytes, n) : std::nullopt;
                if (!sizes)
                    return std::nullopt;
            }
            std::optional<std::vector<std::uint64_t>> created;
            if (version >= 9) {
                const auto bytes = r.get<std::uint32_t>();
                p = r.ok() ? r.bytes(bytes) : nullptr;
                created = p ? lebColumn(p, bytes, n) : std::nullopt;
                if (!created)
                    return std::nullopt;
            }
            for (std::size_t k = 0; k < n; ++k) {
                const std::uint64_t code = (*codes)[k];
                const std::uint64_t number = code == 0 ? firstUnused++ : code - 1;
                const auto id = start + static_cast<std::uint32_t>(k);
                if (number >= names.size() || (code != 0 && number >= firstUnused)
                    || !add(id, (*backs)[k], flags[k], names[number]))
                    return std::nullopt;
                if (times) {
                    const std::uint64_t z = (*times)[k];
                    time += z & 1 ? -static_cast<std::int64_t>((z + 1) >> 1) : static_cast<std::int64_t>(z >> 1);
                    if (time < 0 || time > std::numeric_limits<FileTime>::max())
                        return std::nullopt;
                    index->setModified(id, static_cast<FileTime>(time));
                }
                if (sizes && (*sizes)[k] != 0)
                    index->setSize(id, packSize((*sizes)[k] - 1));
                if (created) {
                    if ((*created)[k] > std::numeric_limits<FileTime>::max())
                        return std::nullopt;
                    index->setCreated(id, static_cast<FileTime>((*created)[k]));
                }
            }
        }
    }
    for (std::uint32_t i = 0; version < 6 && i < count; ++i) {
        std::uint64_t back = 0;
        std::uint8_t flags = 0;
        std::uint32_t offset = 0;
        if (version == 5) {
            back = r.leb();
            flags = r.get<std::uint8_t>();
            const std::uint64_t number = r.leb();
            if (!r.ok() || number >= names.size())
                return std::nullopt;
            offset = names[number];
        } else {
            const auto parent = r.get<EntryId>();
            back = parent == kNoEntry ? 0 : (parent < i ? i - parent : std::uint64_t {i} + 1);
            flags = r.get<std::uint8_t>();
            const auto length = r.get<std::uint16_t>();
            const char* name = r.bytes(length);
            if (!r.ok() || length == 0)
                return std::nullopt;
            offset = index->storeName({name, length});
        }
        if (!r.ok() || !add(i, back, flags, offset))
            return std::nullopt;
    }
    diagnostics::traceStart("snap-entries");

    const auto tables = r.get<std::uint32_t>();
    for (std::uint32_t t = 0; t < tables && r.ok(); ++t) {
        const auto root = r.get<EntryId>();
        const auto n = r.get<std::uint32_t>();
        if (!r.ok() || root >= count || !(index->scan(root).flags & EntryFlag::Root))
            return std::nullopt;
        if (version >= 6) {
            const auto folderBytes = r.get<std::uint32_t>();
            const char* p = r.ok() ? r.bytes(folderBytes) : nullptr;
            const auto folders = p ? lebColumn(p, folderBytes, n) : std::nullopt;
            const auto recordBytes = folders ? r.get<std::uint32_t>() : 0;
            p = folders && r.ok() ? r.bytes(recordBytes) : nullptr;
            const auto records = p ? lebColumn(p, recordBytes, n) : std::nullopt;
            if (!records)
                return std::nullopt;
            std::uint64_t folder = 0;
            std::int64_t record = 0;
            for (std::uint32_t k = 0; k < n; ++k) {
                folder += (*folders)[k];
                const std::uint64_t z = (*records)[k];
                record += z & 1 ? -static_cast<std::int64_t>((z + 1) >> 1) : static_cast<std::int64_t>(z >> 1);
                if (folder >= count || record < 0 || record > std::numeric_limits<std::uint32_t>::max()
                    || !index->scan(static_cast<EntryId>(folder)).isDir())
                    return std::nullopt;
                index->setFolderRecord(root, static_cast<std::uint32_t>(record), static_cast<EntryId>(folder));
            }
            continue;
        }
        for (std::uint32_t k = 0; k < n; ++k) {
            const auto record = r.get<std::uint32_t>();
            const auto folder = r.get<EntryId>();
            if (!r.ok() || folder >= count || !index->scan(folder).isDir())
                return std::nullopt;
            index->setFolderRecord(root, record, folder);
        }
    }
    diagnostics::traceStart("snap-tables");
    if (version >= 4) {
        const auto attachedSize = static_cast<std::size_t>(r.get<std::uint64_t>());        const char* attached = r.ok() ? r.bytes(attachedSize) : nullptr;
        if (!attached)
            return std::nullopt;
        contents.attachment.assign(attached, attached + attachedSize);
    }
    if (r.get<std::uint32_t>() != kEndMarker || !r.ok() || (blocks && !blocks->atEnd()))
        return std::nullopt;
    index->setInterning(false);
    contents.index = std::move(index);
    contents.times = version >= 7;
    contents.created = version >= 9;
    contents.linkFlags = version >= 11;
    return contents;
}

} // namespace ws::snapshot
