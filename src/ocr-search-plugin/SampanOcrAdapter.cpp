#include "SampanOcrAdapter.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <exception>

using namespace Qt::StringLiterals;

namespace ws::ocrsearch::sampan {

Result search(const Options& options, const QString& query, const QJsonObject& filters, const Cancel& cancel)
{
    Result result;
    if (!options.enabled) {
        result.message = u"OCR search is disabled"_s;
        return result;
    }

    if (options.dataDir.trimmed().isEmpty()) {
        result.state = IndexState::Missing;
        result.message = u"No OCR index directory is configured"_s;
        return result;
    }

    result.indexPath = QDir::cleanPath(QDir(options.dataDir).absoluteFilePath(u"ocr-index.sqlite"_s));
    if (!QFileInfo::exists(result.indexPath)) {
        result.state = IndexState::Missing;
        result.message = u"OCR index is missing; run the OCR search plugin scan first"_s;
        return result;
    }

    QJsonObject scoped = filters;
    QJsonArray folders;
    for (const QString& folder : options.folders)
        if (!folder.trimmed().isEmpty())
            folders.append(QDir::cleanPath(folder));
    if (!folders.isEmpty())
        scoped.insert(u"folders"_s, folders);

    QJsonArray excludedFolders;
    for (const QString& folder : options.excludedFolders)
        if (!folder.trimmed().isEmpty())
            excludedFolders.append(QDir::cleanPath(folder));
    if (!excludedFolders.isEmpty())
        scoped.insert(u"excludedFolders"_s, excludedFolders);

    QJsonArray extensions;
    for (const QString& extension : options.extensions)
        if (!extension.trimmed().isEmpty())
            extensions.append(extension.trimmed().remove(u'.'));
    if (!extensions.isEmpty())
        scoped.insert(u"extensions"_s, extensions);

    QJsonArray excludedExtensions;
    for (const QString& extension : options.excludedExtensions)
        if (!extension.trimmed().isEmpty())
            excludedExtensions.append(extension.trimmed().remove(u'.'));
    if (!excludedExtensions.isEmpty())
        scoped.insert(u"excludedExtensions"_s, excludedExtensions);

    try {
        Store store(options.dataDir, 0);
        const QJsonObject statistics = store.statistics();
        result.indexedFiles = statistics.value(u"files"_s).toInt();
        result.indexedPages = statistics.value(u"pages"_s).toInt();
        result.indexedAssets = statistics.value(u"assets"_s).toInt();
        if (result.indexedPages == 0 || result.indexedAssets == 0) {
            result.state = IndexState::NoRecognizedText;
            result.message = u"OCR index exists but contains no recognized text"_s;
            return result;
        }

        result.hits = store.search(query, std::clamp(options.limit, 1, 200), scoped, cancel);
        result.state = IndexState::Ready;
        return result;
    } catch (const std::exception& error) {
        result.state = IndexState::Error;
        result.message = QString::fromUtf8(error.what());
        return result;
    }
}

} // namespace ws::ocrsearch::sampan
