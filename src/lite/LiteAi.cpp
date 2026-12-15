#include "LiteAi.h"

#include "IndexService.h"
#include "McpServer.h"
#include "McpTools.h"
#include "SearchEngine.h"
#include "LiteSemantic.h"
#include "Embedder.h"
#include "SampanOcrService.h"
#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QFileInfo>
#include <algorithm>
using namespace Qt::StringLiterals;

#include <QCoreApplication>

LiteAi::LiteAi() = default;
LiteAi::~LiteAi()
{
    stop();
}

bool LiteAi::start(ws::IndexService* index, const QStringList& contentExtensions,
    const QStringList& excludedFolders, const std::wstring& pipeName, QString* error,
    const QString& profileData, bool semanticEnabled, const QString& semanticEndpoint, const QString& semanticModel)
{
    stop();
    if (!index || pipeName.empty()) {
        if (error)
            *error = QStringLiteral("AI search requires an index and a pipe name");
        return false;
    }
    m_names = std::make_unique<ws::SearchEngine>(index);
    m_content = std::make_unique<ws::SearchEngine>(index);
    m_semantic = std::make_unique<LiteSemantic>();
    semantic::Provider provider;
    provider.id = "ollama";
    provider.name = "Local OpenAI-compatible embeddings";
    provider.endpoint = semanticEndpoint.trimmed().toStdString();
    while (!provider.endpoint.empty() && provider.endpoint.back() == '/') provider.endpoint.pop_back();
    provider.model = semanticModel.trimmed().toStdString();
    provider.local = provider.endpoint.find("://127.0.0.1") != std::string::npos
        || provider.endpoint.find("://localhost") != std::string::npos;
    provider.batch = 10;
    semantic::setModel(provider, provider.model);
    m_semantic->configure(QDir::toNativeSeparators(profileData).toStdWString(),
        semanticEnabled, std::move(provider));
    ws::mcp::Services services;
    services.index = index;
    services.engine = m_names.get();
    services.contentEngine = m_content.get();
    services.version = QCoreApplication::applicationVersion();
    const auto semantic = m_semantic.get();
    services.searchSemantic = [semantic](const QString& query, int limit) {
        const auto response = semantic->search(query.toUtf8().toStdString(), static_cast<std::size_t>(limit), true);
        QJsonArray hits;
        for (const auto& hit : response.hits)
            hits.append(QJsonObject {{u"path"_s, QString::fromUtf8(hit.path.data(), qsizetype(hit.path.size()))},
                {u"where"_s, QString::fromUtf8(hit.where.data(), qsizetype(hit.where.size()))},
                {u"snippet"_s, QString::fromUtf8(hit.snippet.data(), qsizetype(hit.snippet.size()))},
                {u"score"_s, hit.score}, {u"passages"_s, hit.passages}});
        return ws::mcp::ToolResult {QJsonObject {{u"state"_s, response.state == LiteSemantic::State::Ready ? u"ready"_s : u"error"_s},
            {u"hits"_s, hits}, {u"error"_s, QString::fromStdString(response.error)}}};
    };
    services.semanticStatus = [semantic] {
        const auto s = semantic->status();
        QString state = u"disabled"_s;
        switch (s.state) {
        case LiteSemantic::State::ModelUnavailable: state = u"model_unavailable"_s; break;
        case LiteSemantic::State::Ready: state = u"ready"_s; break;
        case LiteSemantic::State::Indexing: state = u"indexing"_s; break;
        case LiteSemantic::State::Error: state = u"error"_s; break;
        case LiteSemantic::State::Disabled: break;
        }
        return ws::mcp::ToolResult {QJsonObject {{u"enabled"_s, s.enabled}, {u"state"_s, state},
            {u"model_configured"_s, s.modelConfigured}, {u"store_open"_s, s.storeOpen},
            {u"files"_s, static_cast<qint64>(s.files)}, {u"passages"_s, static_cast<qint64>(s.passages)},
            {u"pending"_s, static_cast<qint64>(s.pending)}, {u"error"_s, QString::fromStdString(s.error)}}};
    };
    services.indexSemanticDocument = [semantic](const QString& path, quint32 stamp, const QString& text, bool complete, QString* error) {
        std::string detail;
        const bool ok = semantic->upsertDocument(path.toUtf8().toStdString(), stamp, text.toUtf8().toStdString(), &detail, complete);
        if (error) *error = QString::fromStdString(detail);
        return ok;
    };
    services.removeSemanticDocument = [semantic](const QString& path) { semantic->removeDocument(path.toUtf8().toStdString()); };
    // Keep OCR state beside the configured profile's indexes and settings.
    // This honors SAMPAN_HOME and avoids writing into the portable app folder.
    const QString dataDir = QDir(profileData).filePath(u"ocr"_s);
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString worker = QDir(appDir).filePath(u"WinShunOcrSearch.exe"_s);
    services.ocrStatus = [dataDir] {
        const auto s = ws::ocrsearch::sampan::status(dataDir);
        QString state = u"disabled"_s;
        if (s.state == ws::ocrsearch::sampan::IndexState::Missing) state = u"missing"_s;
        else if (s.state == ws::ocrsearch::sampan::IndexState::NoRecognizedText) state = u"no_recognized_text"_s;
        else if (s.state == ws::ocrsearch::sampan::IndexState::Ready) state = u"ready"_s;
        else if (s.state == ws::ocrsearch::sampan::IndexState::Error) state = u"error"_s;
        return ws::mcp::ToolResult {QJsonObject {{u"state"_s, state}, {u"index_path"_s, s.indexPath},
            {u"files"_s, s.indexedFiles}, {u"pages"_s, s.indexedPages}, {u"assets"_s, s.indexedAssets}, {u"message"_s, s.message}}};
    };
    services.searchOcr = [dataDir, excludedFolders](const QString& query, const QJsonObject& filters, std::stop_token stop) {
        const auto s = ws::ocrsearch::sampan::search(dataDir, query, filters, {}, excludedFolders, 20, stop);
        QJsonArray hits; for (const auto& h : s.hits) hits.append(QJsonObject {{u"path"_s, h.path}, {u"location"_s, h.location}, {u"snippet"_s, h.snippet}, {u"source"_s, h.source}});
        QString state = s.state == ws::ocrsearch::sampan::IndexState::Ready ? u"ready"_s : s.state == ws::ocrsearch::sampan::IndexState::Error ? u"error"_s : s.state == ws::ocrsearch::sampan::IndexState::Missing ? u"missing"_s : s.state == ws::ocrsearch::sampan::IndexState::NoRecognizedText ? u"no_recognized_text"_s : u"disabled"_s;
        return ws::mcp::ToolResult {QJsonObject {{u"state"_s, state}, {u"hits"_s, hits},
            {u"indexed_files"_s, s.indexedFiles}, {u"indexed_pages"_s, s.indexedPages}, {u"message"_s, s.message}}};
    };
    services.startOcrScan = [this, appDir, dataDir, worker](std::uint64_t, const ws::mcp::OcrScanRequest& request, std::stop_token stop,
            std::function<void(const ws::mcp::OcrScanProgress&)> progress, std::function<void(ws::mcp::ToolResult)> done) {
        m_ocrWorkers.emplace_back([appDir, dataDir, worker, request, stop, progress = std::move(progress), done = std::move(done)]() mutable {
            ws::ocrsearch::sampan::ScanRequest r {request.folders, request.excludedFolders, request.retry};
            const auto result = ws::ocrsearch::sampan::scan(appDir, dataDir, worker, r, stop, [&](const ws::ocrsearch::ScanProgress& p) {
                if (progress) progress({p.checked, p.recognized, p.recheck, p.current, p.message});
            });
            done({QJsonObject {{u"state"_s, result.state}, {u"message"_s, result.message}, {u"checked"_s, result.checked},
                {u"recognized"_s, result.recognized}, {u"recheck"_s, result.recheck}, {u"indexed_files"_s, result.indexedFiles},
                {u"indexed_pages"_s, result.indexedPages}, {u"indexed_assets"_s, result.indexedAssets}, {u"index_path"_s, result.indexPath}}});
        });
    };
    m_host = std::make_unique<ws::mcp::ToolHost>(std::move(services));

    ws::mcp::Policy policy;
    policy.allowDocuments = true;
    policy.clipboardHistory = false;
    policy.excludedPaths = excludedFolders;
    policy.contentExtensions = contentExtensions;
    m_host->setPolicy(std::move(policy));
    m_server = std::make_unique<ws::mcp::McpServer>(m_host.get(), QCoreApplication::applicationVersion());
    m_server->setIdentity(QStringLiteral("sampan"), QStringLiteral("Sampan"), QStringLiteral("https://gitee.com/xyh0817/Sampan"));
    DWORD code = ERROR_SUCCESS;
    if (!m_server->listen(pipeName, &code)) {
        if (error)
            *error = QStringLiteral("Cannot start AI search pipe (Windows error %1)").arg(code);
        stop();
        return false;
    }
    if (error)
        error->clear();
    return true;
}

void LiteAi::stop()
{
    m_server.reset();
    for (auto& worker : m_ocrWorkers) worker.request_stop();
    // OCR callbacks hold ToolHost-owned completion handlers. Join workers
    // before destroying the host so cancellation cannot call into freed state.
    m_ocrWorkers.clear();
    m_host.reset();
    if (m_semantic) m_semantic->stop();
    m_semantic.reset();
    m_content.reset();
    m_names.reset();
}

bool LiteAi::listening() const
{
    return m_server && m_server->listening();
}

QStringList LiteAi::toolNames() const
{
    return m_host ? m_host->toolNames() : QStringList();
}
