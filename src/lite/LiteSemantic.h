#pragma once

#include "Embedder.h"
#include "Store.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Sampan-side adapter for the existing optional winshun.semantic components.
// This class does not launch the WinShun plugin host or an embedding server.
class LiteSemantic final {
public:
    enum class State { Disabled, ModelUnavailable, Ready, Indexing, Error };

    struct Status {
        State state = State::Disabled;
        bool enabled = false;
        bool modelConfigured = false;
        bool storeOpen = false;
        std::size_t files = 0;
        std::size_t passages = 0;
        std::size_t pending = 0;
        std::string error;
    };

    struct SearchResponse {
        State state = State::Error;
        std::vector<semantic::Hit> hits;
        std::string error;
    };

    using Embed = std::function<semantic::Embedded(
        const semantic::Provider&, const std::vector<std::string>&, bool query, bool chinese)>;

    explicit LiteSemantic(Embed embed = {});
    ~LiteSemantic();
    LiteSemantic(const LiteSemantic&) = delete;
    LiteSemantic& operator=(const LiteSemantic&) = delete;

    // Profile data is split by the complete provider signature, so changing
    // models never compares vectors produced by different models.
    void configure(std::wstring profileData, bool enabled, semantic::Provider provider);
    void stop();

    // stamp must be the current list_documents stamp, compared for equality
    // only. A matching stamp makes this a no-op and avoids reading/embedding
    // unchanged documents again.
    bool upsertDocument(const std::string& path, std::uint32_t stamp, const std::string& text,
        std::string* error = nullptr, bool complete = true);

    // Call only after an authoritative, settled document inventory says the
    // file is gone or has left the configured scope.
    bool removeDocument(const std::string& path, std::string* error = nullptr);

    SearchResponse search(const std::string& query, std::size_t limit, bool chinese = true);
    Status status() const;

private:
    struct Snapshot {
        std::shared_ptr<semantic::Store> store;
        semantic::Provider provider;
        std::uint64_t generation = 0;
        State state = State::Disabled;
        std::string error;
        bool enabled = false;
        bool configured = false;
    };

    Snapshot snapshot() const;
    void rememberError(std::uint64_t generation, std::string error, State state);
    static std::string baseName(const std::string& path);

    Embed m_embed;
    mutable std::mutex m_stateMutex;
    std::mutex m_writerMutex; // Store supports readers alongside one writer
    std::shared_ptr<semantic::Store> m_store;
    semantic::Provider m_provider;
    std::wstring m_profileData;
    std::string m_lastError;
    State m_state = State::Disabled;
    std::uint64_t m_generation = 0;
    std::atomic<std::size_t> m_writers {0};
};
