#pragma once

#include <QString>
#include <QStringList>

#include <memory>
#include <thread>
#include <vector>
#include <string>

namespace ws {
class IndexService;
class SearchEngine;
namespace mcp {
class McpServer;
class ToolHost;
}
}

class LiteSemantic;

// Read-only access to the shared index, with engines separate from the UI.
// Constructed only when the profile explicitly enables [Ai] Enabled.
class LiteAi {
public:
    LiteAi();
    ~LiteAi();
    LiteAi(const LiteAi&) = delete;
    LiteAi& operator=(const LiteAi&) = delete;

    bool start(ws::IndexService* index, const QStringList& contentExtensions,
        const QStringList& excludedFolders, const std::wstring& pipeName, QString* error = nullptr,
        const QString& profileData = {}, bool semanticEnabled = false,
        const QString& semanticEndpoint = {}, const QString& semanticModel = {});
    void stop();
    bool listening() const;
    QStringList toolNames() const;

private:
    // The server, host, then engines are destroyed before the shared index.
    std::unique_ptr<ws::SearchEngine> m_names;
    std::unique_ptr<ws::SearchEngine> m_content;
    std::unique_ptr<LiteSemantic> m_semantic;
    std::vector<std::jthread> m_ocrWorkers;
    std::unique_ptr<ws::mcp::ToolHost> m_host;
    std::unique_ptr<ws::mcp::McpServer> m_server;
};
