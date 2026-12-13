#include "FileIndex.h"
#include "Unc.h"

#include "Pinyin.h"
#include "TextUtil.h"
#include "Wtf8.h"
#include "Win32Util.h"

#include <QDebug>
#include <QDir>
#include <QUuid>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstring>
#include <cwctype>
#include <tuple>
#include <type_traits>

#include <windows.h>

namespace ws {

namespace {

std::uint8_t hanFlag(const FileIndex& index, std::uint32_t nameOffset) noexcept
{
    return index.nameHasHan(nameOffset) ? EntryFlag::Han : 0;
}

// Children a writer's lookup walks through before it builds a ChildTable.
constexpr std::size_t kChildTableMin = 256;

// FNV-1a of the ASCII-folded name: spellings that differ in case collide on purpose.
std::size_t foldedHash(std::string_view name) noexcept
{
    std::uint64_t h = 14695981039346656037ull;
    for (const char c : name)
        h = (h ^ text::fold(c)) * 1099511628211ull;
    return static_cast<std::size_t>(h ^ (h >> 29));
}

} // namespace

std::uint8_t extensionLength(std::string_view name, bool isDir) noexcept
{
    if (isDir)
        return 0;
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot + 1 >= name.size())
        return 0;
    const std::size_t len = name.size() - dot - 1;
    return len > 255 ? 0 : static_cast<std::uint8_t>(len);
}

std::uint8_t priorDepthBand(std::size_t depth) noexcept
{
    return depth <= 2 ? 0 : depth <= 5 ? 1 : 2;
}

// The extensions a person's library is mostly made of: a document, a picture,
// a video, an audio file, an archive, code, an installer. Everything else that
// still looks like an extension is "usual"; a long or punctuated tail is rare.
std::uint8_t priorExtensionBand(std::string_view name, bool isDir) noexcept
{
    constexpr std::uint8_t kNone = 3;
    if (isDir)
        return kNone;
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= name.size())
        return kNone;
    const std::size_t len = name.size() - dot - 1;
    if (len > 8)
        return 2;
    char lower[9] {};
    for (std::size_t i = 0; i < len; ++i) {
        const char c = name[dot + 1 + i];
        if (c >= 'A' && c <= 'Z')
            lower[i] = static_cast<char>(c + 32);
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            lower[i] = c;
        else
            return 2; // a version's tail, a sentence's last word: not an extension
    }
    static constexpr std::string_view kCommon[] = {
        "pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "txt", "md", "rtf", "csv", "epub", "mobi", "azw3",
        "jpg", "jpeg", "png", "gif", "bmp", "webp", "svg", "heic", "tif", "tiff", "raw", "psd",
        "mp4", "mkv", "avi", "mov", "wmv", "flv", "webm", "m4v", "ts", // "ts" is also TypeScript: common either way
        "mp3", "flac", "wav", "m4a", "aac", "ogg", "wma", "ape",
        "zip", "rar", "7z", "tar", "gz", "bz2", "xz", "iso", "cab",
        "exe", "dll", "msi", "apk", "appx", "msix",
        "json", "xml", "html", "htm", "css", "js", "jsx", "tsx", "py", "cpp", "hpp", "h", "c", "java", "go", "rs",
        "cs", "sh", "bat", "cmd", "ps1", "ini", "log", "db", "sqlite", "ttf", "otf", "lnk",
    };
    for (const std::string_view known : kCommon) {
        if (known.size() == len && known == std::string_view(lower, len))
            return 0;
    }
    return 1;
}

std::size_t RecordTable::home(std::uint32_t record) const noexcept
{
    // Record numbers are dense: scatter them (Fibonacci hashing).
    return static_cast<std::size_t>((std::uint64_t {record} * 0x9E3779B97F4A7C15ull) >> 32) & (m_slots.size() - 1);
}

void RecordTable::exportSlots(std::uint32_t* out) const noexcept
{
    static_assert(sizeof(Slot) == 8, "a snapshot copies the slots as they are");
    for (std::size_t i = 0; i < m_slots.size(); ++i) {
        out[i * 2] = m_slots[i].record;
        out[i * 2 + 1] = m_slots[i].id;
    }
}

// The slots a snapshot kept: the same layout set() makes, so nothing rehashes
// (a memcpy and the count of the filled ones).
void RecordTable::adoptSlots(const std::uint32_t* pairs, std::size_t capacity, std::size_t count)
{
    static_assert(sizeof(Slot) == 8, "a snapshot copies the slots as they are");
    m_slots.assign(capacity, Slot {});
    if (capacity > 0)
        std::memcpy(m_slots.data(), pairs, capacity * sizeof(Slot));
    m_count = std::min(count, capacity);
}

EntryId RecordTable::find(std::uint32_t record) const noexcept{
    if (m_slots.empty() || record == 0)
        return kNoEntry;
    const std::size_t mask = m_slots.size() - 1;
    for (std::size_t i = home(record); m_slots[i].record != 0; i = (i + 1) & mask) {
        if (m_slots[i].record == record)
            return m_slots[i].id;
    }
    return kNoEntry;
}

void RecordTable::set(std::uint32_t record, EntryId id)
{
    assert(record != 0);
    if ((m_count + 1) * 4 > m_slots.size() * 3) {
        std::vector<Slot> old(std::max<std::size_t>(m_slots.size() * 2, 1024));
        old.swap(m_slots);
        m_count = 0;
        for (const Slot& s : old) {
            if (s.record != 0)
                set(s.record, s.id);
        }
    }
    const std::size_t mask = m_slots.size() - 1;
    std::size_t i = home(record);
    while (m_slots[i].record != 0 && m_slots[i].record != record)
        i = (i + 1) & mask;
    if (m_slots[i].record == 0)
        ++m_count;
    m_slots[i] = {record, id};
}

void RecordTable::erase(std::uint32_t record) noexcept
{
    if (m_slots.empty() || record == 0)
        return;
    const std::size_t mask = m_slots.size() - 1;
    std::size_t i = home(record);
    while (m_slots[i].record != record) {
        if (m_slots[i].record == 0)
            return;
        i = (i + 1) & mask;
    }
    // Backward-shift deletion: pull later slots of the same run into the gap
    // when their home lies at or before it, so lookups never stop early.
    for (std::size_t j = (i + 1) & mask; m_slots[j].record != 0; j = (j + 1) & mask) {
        const std::size_t h = home(m_slots[j].record);
        const bool movable = i <= j ? (h <= i || h > j) : (h <= i && h > j);
        if (movable) {
            m_slots[i] = m_slots[j];
            i = j;
        }
    }
    m_slots[i] = Slot {};
    --m_count;
}

// A bounded heap tier for ordinary indexes, then file-backed segments. A
// segment lives as long as any of its chunks: compaction can release old
// names and tail entries without invalidating the chunks that remain.
struct FileIndex::Storage {
    struct Usage {
        std::size_t privateBytes = 0;
        std::size_t mappedBytes = 0;
        std::size_t failures = 0;
    };
    struct Segment {
        win32::UniqueHandle file;
        win32::UniqueHandle mapping;
        void* data = nullptr;
        std::size_t used = 0;
        std::size_t size = 0;
        std::shared_ptr<Usage> usage;

        ~Segment()
        {
            if (data) {
                ::UnmapViewOfFile(data);
                usage->mappedBytes -= size;
            }
        }
    };
    static constexpr std::size_t kSegmentBytes = 16u << 20;
    std::shared_ptr<Usage> usage = std::make_shared<Usage>();
    std::weak_ptr<Segment> current;
    const std::size_t budget;
    // The mapped snapshot the index borrowed its blocks from (see
    // FileIndex::adopt): where it lies, so a write can tell a borrowed chunk.
    const char* borrowedBase = nullptr;
    std::size_t borrowedBytes = 0;
    std::shared_ptr<void> borrowedOwner;

    explicit Storage(std::size_t privateBudget) : budget(privateBudget) {}

    bool borrowed(const void* p) const noexcept
    {
        return borrowedBase && reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(borrowedBase)
            < borrowedBytes;
    }

    std::shared_ptr<Segment> segment()
    {
        auto block = std::make_shared<Segment>();
        const QString path = QDir::temp().filePath(QStringLiteral("WinShun-index-%1.tmp")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        block->file = win32::UniqueHandle(::CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),
            GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr));
        if (!block->file.valid())
            return {};
        block->mapping = win32::UniqueHandle(::CreateFileMappingW(block->file.get(), nullptr,
            PAGE_READWRITE, 0, static_cast<DWORD>(kSegmentBytes), nullptr));
        if (!block->mapping.valid())
            return {};
        block->data = ::MapViewOfFile(block->mapping.get(), FILE_MAP_WRITE, 0, 0, kSegmentBytes);
        if (!block->data)
            return {};
        block->size = kSegmentBytes;
        block->usage = usage;
        usage->mappedBytes += block->size;
        return block;
    }

    template <typename T> std::shared_ptr<T[]> allocate(std::size_t count)
    {
        static_assert(std::is_trivially_destructible_v<T>);
        const std::size_t bytes = count * sizeof(T);
        assert(bytes <= kSegmentBytes);
        if (bytes > budget || usage->privateBytes > budget - bytes) {
            auto block = current.lock();
            std::size_t offset = block ? (block->used + alignof(T) - 1) & ~(alignof(T) - 1) : 0;
            if (!block || offset + bytes > block->size) {
                block = segment();
                current = block;
                offset = 0;
            }
            if (block) {
                auto* data = reinterpret_cast<T*>(static_cast<char*>(block->data) + offset);
                std::uninitialized_value_construct_n(data, count);
                block->used = offset + bytes;
                return std::shared_ptr<T[]>(std::move(block), data);
            }
            // Disk full/unavailable: preserve the index instead of losing it.
            // Count it in diagnostics; never silently call this file-backed.
            if (usage->failures++ == 0)
                qWarning("File index could not allocate mapped storage (error %lu); using private memory", ::GetLastError());
        }
        T* data = new T[count]();
        usage->privateBytes += bytes;
        return std::shared_ptr<T[]>(data, [usage = usage, bytes](T* p) {
            delete[] p;
            usage->privateBytes -= bytes;
        });
    }
};

std::size_t FileIndex::defaultPrivateBudget() noexcept
{
    MEMORYSTATUSEX memory {sizeof memory};
    constexpr std::size_t mb = 1u << 20;
    return ::GlobalMemoryStatusEx(&memory)
        ? static_cast<std::size_t>(std::clamp<std::uint64_t>(memory.ullAvailPhys / 32, 16 * mb, 128 * mb))
        : 64 * mb;
}

FileIndex::FileIndex(std::size_t privateBudget) : m_storage(std::make_unique<Storage>(privateBudget)) {}
FileIndex::~FileIndex() = default;

FileIndex::Chunk FileIndex::chunk(std::size_t index) const noexcept
{
    const std::size_t first = index << kChunkBits;
    return {m_scan[index].get(), m_links[index].get(), std::min(kChunkSize, m_count - first)};
}

std::span<const EntryScan> FileIndex::scanChunk(std::size_t index) const noexcept
{
    const std::size_t first = index << kChunkBits;
    return {m_scan[index].get(), std::min(kChunkSize, m_count - first)};
}

FileIndex::MemoryUse FileIndex::memoryUse() const noexcept
{
    MemoryUse use;
    use.entries = m_scan.size() * kChunkSize * (sizeof(EntryScan) + sizeof(EntryLinks));
    use.times = (m_times.size() + m_created.size()) * kChunkSize * sizeof(FileTime);
    use.names = m_names.size() * (kNameChunkSize + text::kReadPastEnd);
    use.nameBytes = m_names.empty() ? 0 : (m_names.size() - 1) * kNameChunkSize + m_nameUsed; // roughly: chunks end early
    for (const auto& [root, table] : m_folderRecords)
        use.folderRecords += table.capacity() * 8;
    for (const auto& [folder, table] : m_childTables)
        use.childTables += (table.buckets.capacity() + table.previous.capacity()) * sizeof(EntryId);
    use.intern = m_intern.capacity() * sizeof(std::uint64_t);
    use.privateChunks = m_storage->usage->privateBytes;
    use.mappedFiles = m_storage->usage->mappedBytes;
    use.mappingFailures = m_storage->usage->failures;
    return use;
}

std::vector<std::pair<const void*, std::size_t>> FileIndex::memoryBlocks() const
{
    std::vector<std::pair<const void*, std::size_t>> blocks;
    blocks.reserve(m_scan.size() * 4 + m_names.size());
    const auto held = [&](std::size_t chunk, std::size_t stride) { return heldIn(chunk) * stride; };
    for (std::size_t c = 0; c < m_scan.size(); ++c)
        blocks.emplace_back(m_scan[c].get(), held(c, sizeof(EntryScan)));
    for (std::size_t c = 0; c < m_links.size(); ++c)
        blocks.emplace_back(m_links[c].get(), held(c, sizeof(EntryLinks)));
    for (std::size_t c = 0; c < m_times.size(); ++c)
        blocks.emplace_back(m_times[c].get(), held(c, sizeof(FileTime)));
    for (std::size_t c = 0; c < m_created.size(); ++c)
        blocks.emplace_back(m_created[c].get(), held(c, sizeof(FileTime)));
    for (const auto& n : m_names)
        blocks.emplace_back(n.get(), kNameChunkSize + text::kReadPastEnd);
    return blocks;
}

std::vector<std::pair<const void*, std::size_t>> FileIndex::searchBlocks() const
{
    std::vector<std::pair<const void*, std::size_t>> blocks;
    blocks.reserve(m_scan.size() + m_names.size());
    for (std::size_t c = 0; c < m_scan.size(); ++c)
        blocks.emplace_back(m_scan[c].get(), heldIn(c) * sizeof(EntryScan));
    for (const auto& chunk : m_names)
        blocks.emplace_back(chunk.get(), kNameChunkSize);
    return blocks;
}

std::size_t FileIndex::prefetchSearch() const noexcept
{
    std::vector<WIN32_MEMORY_RANGE_ENTRY> ranges;
    std::size_t bytes = 0;
    try {
        const auto blocks = searchBlocks();
        ranges.reserve(blocks.size());
        for (const auto& [address, size] : blocks) {
            ranges.push_back({const_cast<void*>(address), size});
            bytes += size;
        }
    } catch (const std::bad_alloc&) {
        return 0;
    }
    MEMORYSTATUSEX memory {sizeof memory};
    if (ranges.empty() || !::GlobalMemoryStatusEx(&memory) || bytes > memory.ullAvailPhys / 4)
        return 0;
    return ::PrefetchVirtualMemory(::GetCurrentProcess(), ranges.size(), ranges.data(), 0) ? bytes : 0;
}

void FileIndex::warm() const noexcept
{
    // A large index must not fault several GiB back in just because the
    // launcher opened. Demand paging serves searches; dates are only read
    // for matches, and the folders' lists of children (EntryLinks) by none.
    // Keep the fast warm-up for small, privately held indexes.
    if (m_storage->usage->mappedBytes != 0 || m_storage->usage->privateBytes > defaultPrivateBudget())
        return;
    std::vector<WIN32_MEMORY_RANGE_ENTRY> ranges;
    ranges.reserve(m_scan.size() + m_names.size());
    for (const auto& [address, bytes] : searchBlocks())
        ranges.push_back({const_cast<void*>(address), bytes});
    // Pages written out to the pagefile: read in large requests, not one by
    // one. Those on the standby list it leaves alone: the touches below map them.
    ::PrefetchVirtualMemory(::GetCurrentProcess(), ranges.size(), ranges.data(), 0);
    char sink = 0;
    for (const WIN32_MEMORY_RANGE_ENTRY& range : ranges) {
        const auto* p = static_cast<const volatile char*>(range.VirtualAddress);
        for (std::size_t at = 0; at < range.NumberOfBytes; at += 4096)
            sink ^= p[at];
    }
    static_cast<void>(sink);
}

EntryId FileIndex::allocate()
{
    if ((m_count >> kChunkBits) == m_scan.size()) {
        m_scan.push_back(m_storage->allocate<EntryScan>(kChunkSize));
        m_links.push_back(m_storage->allocate<EntryLinks>(kChunkSize));
        m_times.push_back(m_storage->allocate<FileTime>(kChunkSize));
        m_created.push_back(m_storage->allocate<FileTime>(kChunkSize));
        m_prior.push_back(m_storage->allocate<std::uint8_t>(kChunkSize));
    }
    assert(m_count < kNoEntry);
    return static_cast<EntryId>(m_count++);
}

namespace {

// A snapshot's column as the index keeps it: chunks of kChunkSize entries,
// pointing into the mapped file. Nothing is copied; the blocks let go of
// nothing when they are dropped (the mapping outlives them).
template <typename T>
void borrowColumn(std::vector<std::shared_ptr<T[]>>& chunks, const T* data, std::size_t count)
{
    chunks.clear();
    chunks.reserve((count + FileIndex::kChunkSize - 1) >> FileIndex::kChunkBits);
    for (std::size_t first = 0; first < count; first += FileIndex::kChunkSize)
        chunks.emplace_back(std::shared_ptr<T[]>(const_cast<T*>(data) + first, [](T*) {}));
}

} // namespace

bool FileIndex::mapped() const noexcept
{
    return m_adopted;
}

// The entries of a chunk that exist: the last one may be short.
std::size_t FileIndex::heldIn(std::size_t chunk) const noexcept
{
    const std::size_t first = chunk << kChunkBits;
    return first >= m_count ? 0 : std::min(kChunkSize, m_count - first);
}

// A chunk to write into: one borrowed from a mapped snapshot is copied into
// storage of its own first, so the mapping is never written through. At most
// a chunk per changed chunk, never the whole index.
template <typename T>
T& FileIndex::writableBlock(std::vector<std::shared_ptr<T[]>>& chunks, EntryId id) noexcept
{
    const std::size_t chunk = id >> kChunkBits;
    if (m_storage->borrowed(chunks[chunk].get())) {
        std::shared_ptr<T[]> own = m_storage->allocate<T>(kChunkSize);
        std::memcpy(own.get(), chunks[chunk].get(), sizeof(T) * heldIn(chunk));
        chunks[chunk] = std::move(own);
    }
    return chunks[chunk][id & (kChunkSize - 1)];
}

EntryScan& FileIndex::scanMut(EntryId id) noexcept
{
    return writableBlock(m_scan, id);
}

EntryLinks& FileIndex::linksMut(EntryId id) noexcept
{
    return writableBlock(m_links, id);
}

FileTime& FileIndex::timesMut(EntryId id) noexcept
{
    return writableBlock(m_times, id);
}

FileTime& FileIndex::createdMut(EntryId id) noexcept
{
    return writableBlock(m_created, id);
}

bool FileIndex::adopt(const SnapshotBlock& block, const std::vector<SnapshotTable>& tables, std::shared_ptr<void> owner)
{
    if (!owner || m_count != 0 || m_scan.size() != 0 || m_names.size() != 0 || m_folderRecords.size() != 0)
        return false;
    if (block.count == 0 || !block.scan || !block.links || !block.times || !block.created || !block.prior)
        return false;
    if (block.live > block.count)
        return false;
    if (block.nameChunks > 0 && (!block.names || block.nameUsed > kNameChunkSize))
        return false;

    m_storage->borrowedBase = reinterpret_cast<const char*>(block.scan);
    m_storage->borrowedBytes = block.count * sizeof(EntryScan) + block.count * sizeof(EntryLinks)
        + block.count * sizeof(FileTime) * 2; // a lower bound does: only the columns are asked about
    m_storage->borrowedOwner = std::move(owner);
    // Counted as mapped, not as private: what a search faults in comes from
    // the file, and warm() must leave it to demand paging (see Storage).
    m_storage->usage->mappedBytes += m_storage->borrowedBytes;

    borrowColumn(m_scan, block.scan, block.count);
    borrowColumn(m_links, block.links, block.count);
    borrowColumn(m_times, block.times, block.count);
    borrowColumn(m_created, block.created, block.count);
    borrowColumn(m_prior, block.prior, block.count);

    // A new entry lands in the last chunk while it has room: that chunk must
    // not be the mapping's, or appending would write into the file's view.
    // One chunk of each column is copied here, four on the first change.
    const auto ownLast = [this, &block](auto& chunks) {
        if (chunks.empty())
            return;
        const std::size_t last = chunks.size() - 1;
        using Chunk = std::decay_t<decltype(chunks[last])>;
        using Elem = typename Chunk::element_type;
        std::shared_ptr<Elem[]> own = m_storage->allocate<Elem>(kChunkSize);
        // m_count is still zero here: the source block says how much of its last chunk exists.
        assert((last << kChunkBits) <= block.count);
        const std::size_t entries = snapshotChunkEntries(block.count, last, kChunkBits);
        std::memcpy(own.get(), chunks[last].get(), sizeof(Elem) * entries);
        chunks[last] = std::move(own);
    };
    ownLast(m_scan);
    ownLast(m_links);
    ownLast(m_times);
    ownLast(m_created);

    m_names.clear();
    m_names.reserve(block.nameChunks);
    const char* const names = block.names;
    for (std::size_t c = 0; c < block.nameChunks; ++c)
        m_names.emplace_back(std::shared_ptr<char[]>(
            const_cast<char*>(names) + c * (kNameChunkSize + text::kReadPastEnd), [](char*) {}));
    // The last chunk counts as full: the next name opens a chunk of its own,
    // and no mapped byte is ever written.
    m_nameUsed = kNameChunkSize;

    m_count = block.count;
    m_live.store(block.live, std::memory_order_relaxed);
    m_roots = block.roots;
    for (const auto root : m_roots) {
        if (root >= m_count || !m_scan[root >> kChunkBits][root & (kChunkSize - 1)].isDir())
            return false;
    }
    for (const SnapshotTable& t : tables) {
        if (t.root == kNoEntry || t.root >= m_count || t.capacity == 0 || !t.pairs)
            continue;
        m_folderRecords.emplace_back(t.root, RecordTable {}).second.adoptSlots(t.pairs, t.capacity, t.count);
    }
    m_adopted = true;
    return true;
}

namespace {

constexpr std::uint64_t packSlot(std::uint32_t offset, std::size_t length, std::uint16_t tag) noexcept
{
    return (std::uint64_t {offset} << 32) | (std::uint64_t {static_cast<std::uint16_t>(length)} << 16) | tag;
}
constexpr std::uint32_t slotOffset(std::uint64_t s) noexcept
{
    return static_cast<std::uint32_t>(s >> 32);
}
constexpr std::size_t slotLength(std::uint64_t s) noexcept
{
    return static_cast<std::uint16_t>(s >> 16);
}
constexpr std::uint16_t slotTag(std::uint64_t s) noexcept
{
    return static_cast<std::uint16_t>(s);
}
constexpr std::uint16_t tagOf(std::size_t hash) noexcept
{
    return static_cast<std::uint16_t>(hash >> 48);
}

std::size_t hashName(std::string_view name) noexcept
{
    return std::hash<std::string_view> {}(name);
}

} // namespace

void FileIndex::setInterning(bool enabled)
{
    if (!enabled) {
        m_intern = decltype(m_intern)(); // not `= {}`: that keeps the capacity
        m_internCount = 0;
        return;
    }
    if (!m_intern.empty())
        return;
    // Grow with distinct names, not file count: a huge tree can repeat a
    // small vocabulary millions of times (GitHub #227).
    std::size_t capacity = 1u << 16;
    m_intern.assign(capacity, 0);
    m_internCount = 0;
    // Seed with existing names so new entries can share them.
    for (std::size_t i = 0; i < m_count; ++i) {
        const EntryScan& e = scan(static_cast<EntryId>(i));
        if (e.isDeleted())
            continue;
        const std::string_view n = name(e);
        const std::size_t h = hashName(n);
        const std::size_t mask = m_intern.size() - 1;
        bool known = false;
        for (std::size_t s = h & mask; m_intern[s] != 0; s = (s + 1) & mask) {
            const std::uint64_t slot = m_intern[s];
            if (slotLength(slot) == n.size() && slotTag(slot) == tagOf(h) && nameAt(slotOffset(slot)) == n) {
                known = true;
                break;
            }
        }
        if (!known)
            internInsert(packSlot(e.nameOffset, n.size(), tagOf(h)), h);
    }
}

std::size_t FileIndex::compact(bool always, const std::function<void(const Renumber&)>& renumbered)
{
    assert(m_intern.empty());
    const std::size_t oldCount = m_count;
    const std::size_t live = liveCount();
    if (live == oldCount && !always)
        return 0;

    // New id = live slots before the old one, from a live bitmap plus a
    // running count per 64 slots: ~0.2 bytes per slot instead of a 4-byte map.
    const std::size_t words = (oldCount + 63) / 64;
    std::vector<std::uint64_t> liveBits(words, 0);
    std::vector<EntryId> liveBefore(words, 0);
    for (std::size_t i = 0; i < oldCount; ++i) {
        if (!scan(static_cast<EntryId>(i)).isDeleted())
            liveBits[i >> 6] |= std::uint64_t {1} << (i & 63);
    }
    EntryId running = 0;
    for (std::size_t w = 0; w < words; ++w) {
        liveBefore[w] = running;
        running += static_cast<EntryId>(std::popcount(liveBits[w]));
    }
    const auto renumber = [&](EntryId id) -> EntryId {
        if (id == kNoEntry)
            return kNoEntry;
        const std::uint64_t bits = liveBits[id >> 6];
        const std::uint64_t bit = std::uint64_t {1} << (id & 63);
        if (!(bits & bit))
            return kNoEntry; // a removed item; live entries never link to one
        return liveBefore[id >> 6] + static_cast<EntryId>(std::popcount(bits & (bit - 1)));
    };

    // Each name still in use moves to a fresh pool once, so entries that
    // shared a name keep sharing it. Open addressing: (old + 1) << 32 | new.
    // A mapped snapshot's blocks are read, not written: the live entries move
    // into storage of their own (file-backed, so nothing private grows), read
    // through the old ones up to the last of them.
    const bool wasMapped = m_adopted;
    std::vector<std::shared_ptr<EntryScan[]>> oldScan;
    std::vector<std::shared_ptr<EntryLinks[]>> oldLinks;
    std::vector<std::shared_ptr<FileTime[]>> oldTimes;
    std::vector<std::shared_ptr<FileTime[]>> oldCreated;
    std::vector<std::shared_ptr<std::uint8_t[]>> oldPrior;
    if (wasMapped) {
        oldScan = std::move(m_scan);
        oldLinks = std::move(m_links);
        oldTimes = std::move(m_times);
        oldCreated = std::move(m_created);
        oldPrior = std::move(m_prior);
        m_scan.clear();
        m_links.clear();
        m_times.clear();
        m_created.clear();
        m_prior.clear();
        m_count = live;
        for (std::size_t c = 0; c < (live + kChunkSize - 1) >> kChunkBits; ++c) {
            m_scan.push_back(m_storage->allocate<EntryScan>(kChunkSize));
            m_links.push_back(m_storage->allocate<EntryLinks>(kChunkSize));
            m_times.push_back(m_storage->allocate<FileTime>(kChunkSize));
            m_created.push_back(m_storage->allocate<FileTime>(kChunkSize));
            m_prior.push_back(m_storage->allocate<std::uint8_t>(kChunkSize));
        }
    }
    const auto priorAt = [&](EntryId id) -> std::uint8_t {
        return wasMapped ? oldPrior[id >> kChunkBits][id & (kChunkSize - 1)] : prior(id);
    };
    const auto scanAt = [&](EntryId id) -> const EntryScan& {
        return wasMapped ? oldScan[id >> kChunkBits][id & (kChunkSize - 1)] : scan(id);
    };
    const auto linksAt = [&](EntryId id) -> const EntryLinks& {
        return wasMapped ? oldLinks[id >> kChunkBits][id & (kChunkSize - 1)] : links(id);
    };
    const auto timeAt = [&](EntryId id) -> FileTime {
        return wasMapped ? oldTimes[id >> kChunkBits][id & (kChunkSize - 1)] : modified(id);
    };
    const auto createdAt = [&](EntryId id) -> FileTime {
        return wasMapped ? oldCreated[id >> kChunkBits][id & (kChunkSize - 1)] : created(id);
    };

    std::vector<std::shared_ptr<char[]>> oldNames;
    oldNames.swap(m_names);

    m_nameUsed = kNameChunkSize; // the next name starts a new chunk
    std::vector<std::uint64_t> moved(1024, 0); // grows with names actually moved, not repeated entries
    std::size_t movedCount = 0;
    const auto slotFor = [](const std::vector<std::uint64_t>& table, std::uint64_t key) {
        const std::size_t mask = table.size() - 1;
        std::size_t s = static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 32) & mask;
        while (table[s] != 0 && (table[s] >> 32) != key)
            s = (s + 1) & mask;
        return s;
    };
    const auto moveName = [&](const EntryScan& e) -> std::uint32_t {
        const std::uint64_t key = std::uint64_t {e.nameOffset} + 1;
        std::size_t s = slotFor(moved, key);
        if (moved[s] != 0)
            return static_cast<std::uint32_t>(moved[s]);
        if ((movedCount + 1) * 4 > moved.size() * 3) {
            std::vector<std::uint64_t> bigger(moved.size() * 2, 0);
            for (const std::uint64_t m : moved) {
                if (m != 0)
                    bigger[slotFor(bigger, m >> 32)] = m;
            }
            moved.swap(bigger);
            s = slotFor(moved, key);
        }
        const std::uint32_t offset = appendName(storedName(nameRecord(oldNames, e.nameOffset)));
        moved[s] = (key << 32) | offset;
        ++movedCount;
        return offset;
    };

    // Ascending, every live entry moves down or stays, onto a slot already read.
    for (std::size_t i = 0; i < oldCount; ++i) {
        const auto id = static_cast<EntryId>(i);
        if (scanAt(id).isDeleted())
            continue;
        EntryScan e = scanAt(id);
        EntryLinks l = linksAt(id);
        e.parent = renumber(e.parent);
        if (e.isDir())
            l.childOrSize = renumber(l.childOrSize);
        l.nextSibling = renumber(l.nextSibling);
        e.nameOffset = moveName(e);
        const EntryId to = renumber(id);
        scanMut(to) = e;
        linksMut(to) = l;
        setModified(to, timeAt(id));
        setCreated(to, createdAt(id));
        setPrior(to, priorAt(id));
    }
    for (EntryId& r : m_roots)
        r = renumber(r);
    std::erase_if(m_folderRecords, [&](auto& t) {
        t.first = renumber(t.first);
        t.second.remap(renumber);
        return t.first == kNoEntry;
    });

    m_count = live;
    m_scan.resize((live + kChunkSize - 1) >> kChunkBits); // frees the emptied chunks
    m_scan.shrink_to_fit();
    m_links.resize(m_scan.size());
    m_links.shrink_to_fit();
    m_times.resize(m_scan.size());
    m_times.shrink_to_fit();
    m_created.resize(m_scan.size());
    m_created.shrink_to_fit();
    m_prior.resize(m_scan.size());
    m_prior.shrink_to_fit();
    m_adopted = false; // every live entry is the index's own now
    m_childTables = decltype(m_childTables)(); // by old ids; rebuilt on demand
    if (m_tracking)
        loseChanges(); // by old ids too
    m_generation.fetch_add(1, std::memory_order_release);
    if (renumbered)
        renumbered([&](EntryId id) { return id < oldCount ? renumber(id) : kNoEntry; });
    if (wasMapped) {
        // Every live entry and name has its own storage now. Keeping the owner
        // here would pin the old snapshot mapping for the rest of this index's
        // life, making an atomic replace of that same file fail on Windows.
        m_storage->usage->mappedBytes -= m_storage->borrowedBytes;
        m_storage->borrowedBytes = 0;
        m_storage->borrowedBase = nullptr;
        m_storage->borrowedOwner.reset();
    }
    return oldCount - live;
}

void FileIndex::internInsert(std::uint64_t slot, std::size_t hash) noexcept
{
    if ((m_internCount + 1) * 4 > m_intern.size() * 3) {
        std::vector<std::uint64_t> old(m_intern.size() * 2, 0);
        old.swap(m_intern);
        m_internCount = 0;
        for (const std::uint64_t s : old) {
            if (s != 0)
                internInsert(s, hashName(nameAt(slotOffset(s))));
        }
    }
    const std::size_t mask = m_intern.size() - 1;
    std::size_t i = hash & mask;
    while (m_intern[i] != 0)
        i = (i + 1) & mask;
    m_intern[i] = slot;
    ++m_internCount;
}

const std::vector<std::uint32_t>& FileIndex::nameStarts(std::size_t chunk) const
{
    std::lock_guard lock(m_nameStartsMutex);
    if (m_nameStartsVersion != m_nameVersion) {
        m_nameStarts.clear();
        m_nameStarts.resize(m_names.size());
        for (std::size_t c = 0; c < m_names.size(); ++c) {
            const char* const base = m_names[c].get();
            const auto chunkBase = static_cast<std::uint32_t>(c << kNameChunkBits);
            std::vector<std::uint32_t>& starts = m_nameStarts[c];
            std::size_t at = 0;
            while (at < kNameChunkSize && base[at] != 0) {
                const std::string_view name = storedName(base + at);
                starts.push_back(static_cast<std::uint32_t>(at)
                    | (nameTraits(chunkBase + static_cast<std::uint32_t>(at)) & 0x80 ? 0x80000000u : 0u));
                at = static_cast<std::size_t>(name.data() + name.size() - base);
            }
        }
        m_nameStartsVersion = m_nameVersion;
    }
    return m_nameStarts[chunk];
}

std::uint32_t FileIndex::storeName(std::string_view name)
{
    name = name.substr(0, kMaxName);
    if (m_intern.empty())
        return appendName(name);
    const std::size_t h = hashName(name);
    const std::size_t mask = m_intern.size() - 1;
    for (std::size_t i = h & mask; m_intern[i] != 0; i = (i + 1) & mask) {
        const std::uint64_t slot = m_intern[i];
        if (slotLength(slot) == name.size() && slotTag(slot) == tagOf(h) && nameAt(slotOffset(slot)) == name)
            return slotOffset(slot);
    }
    const std::uint32_t offset = appendName(name);
    internInsert(packSlot(offset, name.size(), tagOf(h)), h);
    return offset;
}

std::uint32_t FileIndex::appendName(std::string_view name)
{
    name = name.substr(0, kMaxName);
    // Length and extension length. An empty name (never on a disk) takes the
    // two-byte length: a zero byte ends the chunk, and every record is 3
    // bytes at least (name searches rely on that).
    const std::size_t head = !name.empty() && name.size() < 0x80 ? 2 : 3;
    if (m_nameUsed + head + name.size() > kNameChunkSize) {
        // Zeroed: the rest of a chunk reads as its end. Padding lets SIMD
        // name matching read a little past the last name.
        m_names.push_back(m_storage->allocate<char>(kNameChunkSize + text::kReadPastEnd));
        m_nameUsed = 0;
    }
    const auto offset = static_cast<std::uint32_t>(((m_names.size() - 1) << kNameChunkBits) + m_nameUsed);
    auto* p = reinterpret_cast<unsigned char*>(m_names.back().get() + m_nameUsed);
    if (head == 2) {
        *p++ = static_cast<unsigned char>(name.size());
    } else {
        *p++ = static_cast<unsigned char>(0x80 | (name.size() >> 8));
        *p++ = static_cast<unsigned char>(name.size() & 0xFF);
    }
    const std::uint8_t ext = extensionLength(name, false);
    *p++ = static_cast<unsigned char>((ext < 0x80 ? ext : 0) | (pinyin::hasHan(name) ? 0x80 : 0));
    std::memcpy(p, name.data(), name.size());
    m_nameUsed += head + name.size();
    ++m_nameVersion; // nameStarts() is out of date now
    return offset;
}

void FileIndex::link(EntryId parent, EntryId child)
{
    EntryLinks& p = linksMut(parent);
    const EntryId first = scan(parent).isDir() ? p.childOrSize : kNoEntry;
    scanMut(child).parent = parent;
    linksMut(child).nextSibling = first;
    p.childOrSize = child;
    if (!m_childTables.empty()) {
        if (const auto it = m_childTables.find(parent); it != m_childTables.end()) {
            ChildTable& table = it->second;
            if (const std::size_t slot = first != kNoEntry ? tableSlot(table, first) : kNoSlot; slot != kNoSlot)
                table.previous[slot] = child;
            tableInsert(table, child, kNoEntry);
        }
    }
}

// Before the child's name changes: its parent's ChildTable finds it by name.
void FileIndex::unlink(EntryId child)
{
    const EntryId parent = scan(child).parent;
    const EntryId next = links(child).nextSibling;
    if (parent == kNoEntry)
        return; // a root: in no list

    // The child before it: from the table of a big folder, else by walking
    // (which makes the table once the folder turns out to be big).
    ChildTable* table = nullptr;
    if (!m_childTables.empty()) {
        if (const auto it = m_childTables.find(parent); it != m_childTables.end())
            table = &it->second;
    }
    EntryId previous = kNoEntry;
    bool found = false;
    if (!table) {
        std::size_t walked = 0;
        for (EntryId c = entry(parent).firstChild(); c != kNoEntry; c = entry(c).nextSibling) {
            found = c == child;
            if (found)
                break;
            previous = c;
            if (++walked == kChildTableMin) {
                table = &buildTable(parent);
                break;
            }
        }
    }
    if (table) {
        const std::size_t slot = tableSlot(*table, child);
        found = slot != kNoSlot;
        previous = found ? table->previous[slot] : kNoEntry;
    }
    linksMut(child).nextSibling = kNoEntry;
    if (!found)
        return; // not in the list (cannot happen)

    if (previous != kNoEntry)
        linksMut(previous).nextSibling = next;
    else
        linksMut(parent).childOrSize = next;
    if (table) {
        if (const std::size_t slot = next != kNoEntry ? tableSlot(*table, next) : kNoSlot; slot != kNoSlot)
            table->previous[slot] = previous;
        tableErase(*table, child);
    }
}

EntryId FileIndex::addRoot(std::string_view name)
{
    return addStored(kNoEntry, storeName(name), 0);
}

EntryId FileIndex::add(EntryId parent, std::string_view name, std::uint8_t flags)
{
    return addStored(parent, storeName(name), flags);
}

EntryId FileIndex::addStored(EntryId parent, std::uint32_t nameOffset, std::uint8_t flags)
{
    const EntryId id = allocate();
    EntryScan& e = scanMut(id);
    e = EntryScan {};
    linksMut(id) = EntryLinks {};
    setModified(id, 0); // a slot freed by compact() may be used again
    setCreated(id, 0);
    e.nameOffset = nameOffset;
    if (parent == kNoEntry) {
        e.flags = static_cast<std::uint8_t>(EntryFlag::Directory | EntryFlag::Root | hanFlag(*this, nameOffset));
        m_roots.push_back(id);
    } else {
        e.flags = static_cast<std::uint8_t>((flags & ~(EntryFlag::Deleted | EntryFlag::Root | EntryFlag::Han)) | hanFlag(*this, nameOffset));
        link(parent, id);
        if (!e.isDir())
            noteChanged(id);
    }
    m_live.fetch_add(1, std::memory_order_relaxed);
    return id;
}

std::size_t FileIndex::remove(EntryId id)
{
    if (id >= m_count || scan(id).isDeleted())
        return 0;
    unlink(id);
    if (scan(id).flags & EntryFlag::Root) {
        std::erase(m_roots, id);
        std::erase_if(m_folderRecords, [id](const auto& t) { return t.first == id; });
    }

    std::size_t removed = 0;
    std::vector<EntryId> stack {id};
    while (!stack.empty()) {
        const EntryId cur = stack.back();
        stack.pop_back();
        EntryScan& e = scanMut(cur);
        if (e.isDeleted())
            continue;
        e.flags |= EntryFlag::Deleted;
        ++removed;
        if (!e.isDir())
            noteChanged(cur);
        else if (!m_childTables.empty())
            m_childTables.erase(cur);
        for (EntryId c = e.isDir() ? links(cur).childOrSize : kNoEntry; c != kNoEntry; c = links(c).nextSibling)
            stack.push_back(c);
    }
    m_live.fetch_sub(removed, std::memory_order_relaxed);
    return removed;
}

bool FileIndex::move(EntryId id, EntryId newParent, std::string_view newName)
{
    if (id >= m_count || newParent >= m_count)
        return false;
    if (scan(id).isDeleted() || scan(newParent).isDeleted() || !scan(newParent).isDir())
        return false;
    for (EntryId p = newParent; p != kNoEntry; p = scan(p).parent) {
        if (p == id)
            return false; // would move a folder into itself
    }
    if (!scan(id).isDir())
        noteChanged(id);
    else if (m_tracking && !m_changesLost) {
        if (rootOf(id) != rootOf(newParent))
            loseChanges(); // the files in it are on another volume now
        else if (scan(id).parent != newParent || name(id) != newName)
            m_foldersMoved = true;
    }
    unlink(id); // under the old name
    if (name(id) != newName) {
        const std::uint32_t offset = storeName(newName);
        EntryScan& e = scanMut(id);
        e.nameOffset = offset;
        e.flags = static_cast<std::uint8_t>((e.flags & ~EntryFlag::Han) | hanFlag(*this, offset));
    }
    link(newParent, id); // under the new one
    return true;
}

void FileIndex::setFlags(EntryId id, std::uint8_t flags)
{
    EntryScan& e = scanMut(id);
    // What the index itself tracks stays; the rest comes from the caller.
    constexpr std::uint8_t kOwn = EntryFlag::Deleted | EntryFlag::Root | EntryFlag::Directory | EntryFlag::Han;
    const std::uint8_t before = e.flags;
    e.flags = static_cast<std::uint8_t>((e.flags & kOwn) | (flags & ~kOwn));
    if (e.flags != before && !e.isDir())
        noteChanged(id);
}

EntryId FileIndex::rootOf(EntryId id) const noexcept
{
    while (scan(id).parent != kNoEntry)
        id = scan(id).parent;
    return id;
}

FileIndex::Changes FileIndex::takeChanges()
{
    const std::lock_guard taking(m_changesTaking);
    Changes out;
    out.complete = m_tracking && !m_changesLost;
    if (out.complete) {
        out.files.swap(m_changes);
        std::sort(out.files.begin(), out.files.end());
        out.files.erase(std::unique(out.files.begin(), out.files.end()), out.files.end());
    } else {
        std::vector<EntryId>().swap(m_changes);
    }
    m_tracking = true;
    m_changesLost = false;
    out.foldersMoved = std::exchange(m_foldersMoved, false);
    return out;
}

void FileIndex::setFolderRecord(EntryId root, std::uint32_t record, EntryId folder)
{
    if (record == 0)
        return;
    for (auto& [r, table] : m_folderRecords) {
        if (r == root) {
            table.set(record, folder);
            return;
        }
    }
    m_folderRecords.emplace_back(root, RecordTable {}).second.set(record, folder);
}

EntryId FileIndex::folderByRecord(EntryId root, std::uint32_t record) const noexcept
{
    const RecordTable* table = folderRecords(root);
    const EntryId id = table ? table->find(record) : kNoEntry;
    if (id >= m_count || entry(id).isDeleted() || !entry(id).isDir())
        return kNoEntry; // removed since (deleted, or moved out of the index)
    return id;
}

void FileIndex::forgetFolderRecord(EntryId root, std::uint32_t record) noexcept
{
    for (auto& [r, table] : m_folderRecords) {
        if (r == root)
            table.erase(record);
    }
}

const RecordTable* FileIndex::folderRecords(EntryId root) const noexcept
{
    for (const auto& [r, table] : m_folderRecords) {
        if (r == root)
            return &table;
    }
    return nullptr;
}

EntryId FileIndex::tableFind(const ChildTable& table, std::string_view childName, bool exactCase) const noexcept
{
    const std::size_t mask = table.buckets.size() - 1;
    for (std::size_t i = foldedHash(childName) & mask; table.buckets[i] != kNoEntry; i = (i + 1) & mask) {
        const std::string_view candidate = name(table.buckets[i]);
        if (exactCase ? candidate == childName : text::equalsIgnoreAsciiCase(candidate, childName))
            return table.buckets[i];
    }
    return kNoEntry;
}

std::size_t FileIndex::tableSlot(const ChildTable& table, EntryId child) const noexcept
{
    if (table.buckets.empty())
        return kNoSlot;
    const std::size_t mask = table.buckets.size() - 1;
    for (std::size_t i = foldedHash(name(child)) & mask; table.buckets[i] != kNoEntry; i = (i + 1) & mask) {
        if (table.buckets[i] == child)
            return i;
    }
    return kNoSlot;
}

void FileIndex::tableInsert(ChildTable& table, EntryId child, EntryId previous)
{
    if ((table.count + 1) * 2 > table.buckets.size()) { // at most half full
        std::vector<EntryId> old(std::max<std::size_t>(table.buckets.size() * 2, kChildTableMin * 4), kNoEntry);
        std::vector<EntryId> oldPrevious(old.size(), kNoEntry);
        old.swap(table.buckets);
        oldPrevious.swap(table.previous);
        table.count = 0;
        for (std::size_t i = 0; i < old.size(); ++i) {
            if (old[i] != kNoEntry)
                tableInsert(table, old[i], oldPrevious[i]);
        }
    }
    const std::size_t mask = table.buckets.size() - 1;
    std::size_t i = foldedHash(name(child)) & mask;
    while (table.buckets[i] != kNoEntry)
        i = (i + 1) & mask;
    table.buckets[i] = child;
    table.previous[i] = previous;
    ++table.count;
}

void FileIndex::tableErase(ChildTable& table, EntryId child) noexcept
{
    std::size_t i = tableSlot(table, child);
    if (i == kNoSlot)
        return;
    // Backward-shift deletion, as in RecordTable::erase.
    const std::size_t mask = table.buckets.size() - 1;
    for (std::size_t j = (i + 1) & mask; table.buckets[j] != kNoEntry; j = (j + 1) & mask) {
        const std::size_t h = foldedHash(name(table.buckets[j])) & mask;
        const bool movable = i <= j ? (h <= i || h > j) : (h <= i && h > j);
        if (movable) {
            table.buckets[i] = table.buckets[j];
            table.previous[i] = table.previous[j];
            i = j;
        }
    }
    table.buckets[i] = kNoEntry;
    table.previous[i] = kNoEntry;
    --table.count;
}

FileIndex::ChildTable& FileIndex::buildTable(EntryId parent)
{
    ChildTable& table = m_childTables[parent];
    EntryId previous = kNoEntry;
    for (EntryId c = entry(parent).firstChild(); c != kNoEntry; c = entry(c).nextSibling) {
        tableInsert(table, c, previous);
        previous = c;
    }
    return table;
}

EntryId FileIndex::findChild(EntryId parent, std::string_view childName, bool exactCase) const
{
    if (parent >= m_count)
        return kNoEntry;
    if (const auto it = m_childTables.find(parent); it != m_childTables.end())
        return tableFind(it->second, childName, exactCase);
    for (EntryId c = entry(parent).firstChild(); c != kNoEntry; c = entry(c).nextSibling) {
        if (exactCase ? name(c) == childName : text::equalsIgnoreAsciiCase(name(c), childName))
            return c;
    }
    return kNoEntry;
}

EntryId FileIndex::childForUpdate(EntryId parent, std::string_view childName, bool exactCase)
{
    if (parent >= m_count)
        return kNoEntry;
    if (const auto it = m_childTables.find(parent); it != m_childTables.end())
        return tableFind(it->second, childName, exactCase);
    std::size_t walked = 0;
    for (EntryId c = entry(parent).firstChild(); c != kNoEntry; c = entry(c).nextSibling) {
        if (exactCase ? name(c) == childName : text::equalsIgnoreAsciiCase(name(c), childName))
            return c;
        if (++walked == kChildTableMin) // a big folder: index its children once, so the next lookups are quick
            return tableFind(buildTable(parent), childName, exactCase);
    }
    return kNoEntry;
}

EntryId FileIndex::findPath(std::wstring_view path) const
{
    return walkPath(path, [this](EntryId parent, std::string_view name, bool exact) { return findChild(parent, name, exact); });
}

EntryId FileIndex::pathForUpdate(std::wstring_view path)
{
    return walkPath(
        path, [this](EntryId parent, std::string_view name, bool exact) { return childForUpdate(parent, name, exact); });
}

// The share root `path` is in ("\\host\share" or a folder in it), and where
// in `path` it ends. With roots for both a share and a folder in it, the
// longer one.
std::pair<EntryId, std::size_t> FileIndex::shareRootOf(std::wstring_view path) const
{
    std::pair<EntryId, std::size_t> best {kNoEntry, 0};
    std::u16string wide;
    for (EntryId r : m_roots) {
        const std::string_view rn = name(r);
        if (!rn.starts_with("\\\\"))
            continue;
        wide.clear();
        wtf8::decodeAppend(wide, rn);
        if (wide.size() <= best.second || path.size() < wide.size()
            || (path.size() > wide.size() && path[wide.size()] != L'\\' && path[wide.size()] != L'/'))
            continue;
        const bool same = !unc::wslDistribution(wtf8::wview(wide)).empty()
            ? unc::contains(wtf8::wview(wide), path)
            : std::equal(wide.begin(), wide.end(), path.begin(), [](char16_t a, wchar_t b) {
            return a == b || (b == L'/' && a == u'\\')
                || std::towupper(static_cast<wint_t>(a)) == std::towupper(static_cast<wint_t>(b));
        });
        if (same)
            best = {r, wide.size()};
    }
    return best;
}

template <typename Lookup> EntryId FileIndex::walkPath(std::wstring_view path, Lookup&& lookup) const
{
    const bool exact = !unc::wslDistribution(path).empty();
    const std::wstring canonical = exact ? unc::normalize(path) : std::wstring();
    if (exact)
        path = canonical;
    EntryId cur = kNoEntry;
    std::size_t i = 2;
    if (path.starts_with(L"\\\\")) {
        std::tie(cur, i) = shareRootOf(path);
    } else {
        if (path.size() < 2 || path[1] != L':')
            return kNoEntry;
        const auto drive = static_cast<unsigned char>(std::towupper(path[0]) & 0x7F);
        for (EntryId r : m_roots) {
            const std::string_view rn = name(r);
            if (rn.size() >= 2 && text::fold(rn[0]) == text::fold(static_cast<char>(drive)) && rn[1] == ':') {
                cur = r;
                break;
            }
        }
    }
    if (cur == kNoEntry)
        return kNoEntry;

    std::string component;
    while (i < path.size()) {
        while (i < path.size() && (path[i] == L'\\' || path[i] == L'/'))
            ++i;
        std::size_t j = i;
        while (j < path.size() && path[j] != L'\\' && path[j] != L'/')
            ++j;
        if (j == i)
            break;
        component.clear();
        wtf8::append(component, wtf8::view(path.substr(i, j - i)));
        cur = lookup(cur, component, exact);
        if (cur == kNoEntry)
            return kNoEntry;
        i = j;
    }
    return cur;
}

std::u16string FileIndex::path16(EntryId id) const
{
    std::u16string out;
    appendPath16(id, out);
    return out;
}

void FileIndex::appendPath16(EntryId id, std::u16string& out) const
{
    EntryId chain[64];
    std::vector<EntryId> deep;
    std::size_t n = 0;
    for (EntryId cur = id; cur != kNoEntry; cur = scan(cur).parent) {
        if (n < std::size(chain))
            chain[n++] = cur;
        else
            deep.push_back(cur);
    }
    const std::size_t start = out.size();
    auto appendName = [&](EntryId e) {
        if (out.size() > start)
            out.push_back(u'\\');
        wtf8::decodeAppend(out, name(e));
    };
    for (auto it = deep.rbegin(); it != deep.rend(); ++it)
        appendName(*it);
    for (std::size_t k = n; k-- > 0;)
        appendName(chain[k]);
    if (n == 1 && deep.empty())
        out.push_back(u'\\'); // a volume root: "C:\"
}

QString FileIndex::path(EntryId id) const
{
    const std::u16string p = path16(id);
    return QString(reinterpret_cast<const QChar*>(p.data()), static_cast<qsizetype>(p.size()));
}

std::wstring FileIndex::wpath(EntryId id) const
{
    const std::u16string p = path16(id);
    return std::wstring(p.begin(), p.end());
}

int FileIndex::depth(EntryId id) const noexcept
{
    int d = 0;
    for (EntryId cur = scan(id).parent; cur != kNoEntry; cur = scan(cur).parent)
        ++d;
    return d;
}

} // namespace ws
