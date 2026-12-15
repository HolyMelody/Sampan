#include "LiteSemantic.h"

#include "Chunker.h"

#include <QCryptographicHash>
#include <QDir>
#include <QString>

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace {

QString storePath(const std::wstring& root, const std::string& signature)
{
    const QByteArray digest = QCryptographicHash::hash(QByteArray::fromStdString(signature), QCryptographicHash::Sha256).toHex();
    return QDir(QString::fromStdWString(root)).filePath(QStringLiteral("semantic/") + QString::fromLatin1(digest));
}

} // namespace

LiteSemantic::LiteSemantic(Embed embed)
    : m_embed(embed ? std::move(embed) : semantic::embed)
{
}

LiteSemantic::~LiteSemantic()
{
    stop();
}

void LiteSemantic::configure(std::wstring profileData, bool enabled, semantic::Provider provider)
{
    // A single writer prevents Store::open/add/remove from overlapping. A
    // searching thread keeps its old shared Store alive until it returns.
    const std::lock_guard writer(m_writerMutex);
    std::shared_ptr<semantic::Store> store;
    bool configured = provider.configured();
    State state = enabled ? State::ModelUnavailable : State::Disabled;
    std::string error;

    if (enabled && configured) {
        const QString folder = storePath(profileData, provider.signature());
        std::error_code ec;
        std::filesystem::create_directories(folder.toStdWString(), ec);
        if (ec) {
            configured = false;
            state = State::Error;
            error = "cannot create semantic index directory";
        } else {
            store = std::make_shared<semantic::Store>(folder.toStdWString());
            if (!store->open(provider.signature())) {
                store.reset();
                configured = false;
                state = State::Error;
                error = "cannot open semantic index";
            } else {
                state = State::Ready;
            }
        }
    }

    const std::lock_guard lock(m_stateMutex);
    ++m_generation;
    m_profileData = std::move(profileData);
    m_provider = std::move(provider);
    m_store = std::move(store);
    m_state = state;
    m_lastError = std::move(error);
}

void LiteSemantic::stop()
{
    const std::lock_guard writer(m_writerMutex);
    const std::lock_guard lock(m_stateMutex);
    ++m_generation;
    m_store.reset();
    m_provider = {};
    m_state = State::Disabled;
    m_lastError.clear();
}

LiteSemantic::Snapshot LiteSemantic::snapshot() const
{
    const std::lock_guard lock(m_stateMutex);
    return {m_store, m_provider, m_generation, m_state, m_lastError,
        m_state != State::Disabled, m_provider.configured()};
}

void LiteSemantic::rememberError(std::uint64_t generation, std::string error, State state)
{
    const std::lock_guard lock(m_stateMutex);
    if (m_generation != generation)
        return;
    m_lastError = std::move(error);
    m_state = state;
}

std::string LiteSemantic::baseName(const std::string& path)
{
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

namespace {

std::string foldedPath(std::string path)
{
    std::ranges::transform(path, path.begin(), [](unsigned char c) {
        return c < 0x80 ? static_cast<char>(std::tolower(c)) : static_cast<char>(c);
    });
    return path;
}

} // namespace

bool LiteSemantic::upsertDocument(const std::string& path, std::uint32_t stamp, const std::string& text,
    std::string* error, bool complete)
{
    const std::lock_guard writer(m_writerMutex);
    const Snapshot current = snapshot();
    if (!current.enabled || !current.store) {
        if (error)
            *error = !current.enabled ? "semantic search is disabled"
                                      : current.state == State::Error ? current.error : "embedding model is unavailable or not configured";
        return false;
    }
    if (path.empty()) {
        if (error)
            *error = "document path is empty";
        return false;
    }
    if (!complete) {
        if (error)
            *error = "document text is incomplete; refusing to replace its semantic passages";
        return false;
    }

    const auto old = current.store->stamps();
    const std::string folded = foldedPath(path);
    if (const auto it = std::ranges::find_if(old, [&](const auto& entry) { return foldedPath(entry.first) == folded; });
        it != old.end() && it->second == stamp)
        return true;

    m_writers.fetch_add(1, std::memory_order_relaxed);
    struct WriterGuard {
        std::atomic<std::size_t>& count;
        ~WriterGuard() { count.fetch_sub(1, std::memory_order_relaxed); }
    } writerGuard {m_writers};

    semantic::NewFile file;
    file.path = path;
    file.stamp = stamp;
    const std::vector<semantic::Passage> parts = semantic::passages(text);
    if (!parts.empty()) {
        std::vector<std::string> inputs;
        inputs.reserve(parts.size());
        const std::string name = baseName(path);
        for (const semantic::Passage& part : parts)
            inputs.push_back(name + "\n" + part.text);
        const semantic::Embedded embedded = m_embed(current.provider, inputs, false, true);
        if (!embedded.error.empty()) {
            if (error)
                *error = embedded.error;
            rememberError(current.generation, embedded.error, State::ModelUnavailable);
            return false;
        }
        if (embedded.vectors.size() != parts.size()) {
            if (error)
                *error = "embedding service returned an incomplete vector batch";
            rememberError(current.generation, "embedding service returned an incomplete vector batch", State::Error);
            return false;
        }
        const std::size_t dimensions = embedded.vectors.front().size();
        if (dimensions == 0 || std::ranges::any_of(embedded.vectors, [dimensions](const auto& vector) {
                return vector.size() != dimensions;
            })) {
            if (error)
                *error = "embedding service returned vectors with inconsistent dimensions";
            rememberError(current.generation, "embedding service returned vectors with inconsistent dimensions", State::Error);
            return false;
        }
        const std::size_t storedDimensions = current.store->dimensions();
        if (storedDimensions != 0 && storedDimensions != dimensions) {
            const std::string message = "embedding vector dimensions changed from "
                + std::to_string(storedDimensions) + " to " + std::to_string(dimensions)
                + "; refusing to replace the semantic index";
            if (error)
                *error = message;
            rememberError(current.generation, message, State::Error);
            return false;
        }
        for (std::size_t i = 0; i < parts.size(); ++i) {
            file.passages.push_back({parts[i].where, semantic::snippet(parts[i].text, 160), embedded.vectors[i]});
        }
    }

    const Snapshot afterEmbed = snapshot();
    if (afterEmbed.generation != current.generation || afterEmbed.store != current.store) {
        if (error)
            *error = "semantic configuration changed during indexing";
        return false;
    }
    current.store->add(std::move(file));
    if (!current.store->flush()) {
        if (error)
            *error = "cannot save semantic index";
        rememberError(current.generation, "cannot save semantic index", State::Error);
        return false;
    }
    current.store->compactIfWorth();
    rememberError(current.generation, {}, State::Ready);
    if (error)
        error->clear();
    return true;
}

bool LiteSemantic::removeDocument(const std::string& path, std::string* error)
{
    const std::lock_guard writer(m_writerMutex);
    const Snapshot current = snapshot();
    if (!current.enabled || !current.store) {
        if (error)
            *error = !current.enabled ? "semantic search is disabled"
                                      : current.state == State::Error ? current.error : "embedding model is unavailable or not configured";
        return false;
    }
    if (path.empty()) {
        if (error)
            *error = "document path is empty";
        return false;
    }
    current.store->remove(path);
    if (!current.store->flush()) {
        if (error)
            *error = "cannot save semantic index";
        rememberError(current.generation, "cannot save semantic index", State::Error);
        return false;
    }
    rememberError(current.generation, {}, State::Ready);
    if (error)
        error->clear();
    return true;
}

LiteSemantic::SearchResponse LiteSemantic::search(const std::string& query, std::size_t limit, bool chinese)
{
    const Snapshot current = snapshot();
    if (!current.enabled)
        return {State::Disabled, {}, "semantic search is disabled"};
    if (current.state == State::Error)
        return {State::Error, {}, current.error};
    if (!current.configured || !current.store)
        return {State::ModelUnavailable, {}, "embedding model is unavailable or not configured"};
    if (current.store->files() == 0)
        return {State::Ready, {}, "semantic index is empty"};
    if (query.empty() || limit == 0)
        return {State::Error, {}, "query and limit must be non-empty"};

    const semantic::Embedded embedded = m_embed(current.provider, {query}, true, chinese);
    if (!embedded.error.empty()) {
        rememberError(current.generation, embedded.error, State::ModelUnavailable);
        return {State::ModelUnavailable, {}, embedded.error};
    }
    if (embedded.vectors.size() != 1 || embedded.vectors.front().empty()) {
        const std::string message = "embedding service returned no query vector";
        rememberError(current.generation, message, State::Error);
        return {State::Error, {}, message};
    }

    const Snapshot afterEmbed = snapshot();
    if (afterEmbed.generation != current.generation || afterEmbed.store != current.store)
        return {State::Error, {}, "semantic configuration changed during search"};
    const std::size_t storedDimensions = current.store->dimensions();
    if (storedDimensions != 0 && storedDimensions != embedded.vectors.front().size()) {
        const std::string message = "embedding query dimensions changed from "
            + std::to_string(storedDimensions) + " to " + std::to_string(embedded.vectors.front().size())
            + "; semantic search cannot compare these vectors";
        rememberError(current.generation, message, State::Error);
        return {State::Error, {}, message};
    }
    std::vector<semantic::Hit> hits = current.store->search(embedded.vectors.front(), limit);
    const Snapshot afterSearch = snapshot();
    if (afterSearch.generation != current.generation || afterSearch.store != current.store)
        return {State::Error, {}, "semantic configuration changed during search"};
    rememberError(current.generation, {}, State::Ready);
    return {State::Ready, std::move(hits), {}};
}

LiteSemantic::Status LiteSemantic::status() const
{
    const Snapshot current = snapshot();
    Status result;
    result.enabled = current.enabled;
    result.modelConfigured = current.configured;
    result.storeOpen = static_cast<bool>(current.store);
    result.pending = m_writers.load(std::memory_order_relaxed);
    if (current.store) {
        result.files = current.store->files();
        result.passages = current.store->passages();
    }
    {
        const std::lock_guard lock(m_stateMutex);
        if (m_generation == current.generation) {
            result.state = result.pending > 0 ? State::Indexing : m_state;
            result.error = m_lastError;
        } else {
            result.state = State::Error;
            result.error = "semantic configuration changed while reading status";
        }
    }
    return result;
}
