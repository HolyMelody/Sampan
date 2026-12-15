#include "SampanOcrService.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <exception>

using namespace Qt::StringLiterals;

namespace ws::ocrsearch::sampan {
namespace {

QString normalizedDirectory(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool isDriveRoot(const QString& path)
{
    const QFileInfo info(path);
    return info.isRoot() || (path.size() == 3 && path.at(1) == u':' && (path.at(2) == u'/' || path.at(2) == u'\\'));
}

QStringList normalizedPaths(const QStringList& paths)
{
    QStringList result;
    for (const QString& path : paths) {
        const QString trimmed = path.trimmed();
        if (trimmed.isEmpty())
            continue;
        const QString absolute = normalizedDirectory(trimmed);
        if (!result.contains(absolute, Qt::CaseInsensitive))
            result.push_back(absolute);
    }
    return result;
}

QJsonObject filtersWithScope(QJsonObject filters, const QStringList& folders, const QStringList& excludedFolders)
{
    if (!folders.isEmpty()) {
        QJsonArray values;
        for (const QString& folder : folders)
            values.append(folder);
        filters.insert(u"folders"_s, values);
    }
    if (!excludedFolders.isEmpty()) {
        QJsonArray values;
        for (const QString& folder : excludedFolders)
            values.append(folder);
        filters.insert(u"excludedFolders"_s, values);
    }
    return filters;
}

} // namespace

bool validateScanScope(const ScanRequest& request, const QString& dataDir, ScanRequest* normalized, QString* error)
{
    const auto fail = [&](QString message) {
        if (error)
            *error = std::move(message);
        return false;
    };
    if (!normalized)
        return fail(u"A scan scope output is required"_s);
    if (request.folders.isEmpty())
        return fail(u"Provide at least one folder to scan; an empty scope never means the whole computer"_s);
    if (request.folders.size() > 128 || request.excludedFolders.size() > 512)
        return fail(u"The scan scope contains too many folders"_s);

    ScanRequest result;
    result.retry = request.retry;
    result.folders = normalizedPaths(request.folders);
    result.excludedFolders = normalizedPaths(request.excludedFolders);
    if (result.folders.isEmpty())
        return fail(u"Provide at least one folder to scan"_s);
    const QString storeDir = normalizedDirectory(dataDir);
    for (const QString& folder : result.folders) {
        const QFileInfo info(folder);
        if (!info.exists() || !info.isDir())
            return fail(u"Every scan folder must be an existing directory: %1"_s.arg(folder));
        if (isDriveRoot(folder))
            return fail(u"Choose a library folder below the drive root"_s);
        if (ws::ocrsearch::inside(folder, storeDir))
            return fail(u"The OCR index folder cannot be scanned as a source"_s);
    }

    // A source that is itself excluded must not be passed to scan(): its
    // pruning pass would otherwise treat the whole selected root as unseen.
    for (qsizetype i = result.folders.size(); i > 0; --i) {
        const QString& folder = result.folders.at(i - 1);
        if (std::any_of(result.excludedFolders.cbegin(), result.excludedFolders.cend(),
                [&](const QString& excluded) { return ws::ocrsearch::inside(folder, excluded); }))
            result.folders.removeAt(i - 1);
    }
    if (result.folders.isEmpty())
        return fail(u"Every selected scan folder is excluded"_s);
    *normalized = std::move(result);
    if (error)
        error->clear();
    return true;
}

ScanReport scan(const QString& appDir, const QString& dataDir, const QString& workerProgram,
    const ScanRequest& request, std::stop_token stop, const ScanProgress& progress)
{
    ScanReport report;
    report.indexPath = QDir::cleanPath(QDir(dataDir).absoluteFilePath(u"ocr-index.sqlite"_s));
    ScanRequest scope;
    QString validationError;
    if (!validateScanScope(request, dataDir, &scope, &validationError)) {
        report.state = u"error"_s;
        report.message = validationError;
        return report;
    }

    ws::ocrsearch::ScanProgress latest;
    try {
        ws::ocrsearch::ScanOptions options;
        options.folders = scope.folders;
        options.excluded = scope.excludedFolders;
        options.workerProgram = workerProgram;
        options.retry = scope.retry;
        options.preserveUnselected = true;
        ws::ocrsearch::scan(appDir, dataDir, options, [&] { return stop.stop_requested(); },
            [&](const ws::ocrsearch::ScanProgress& state) {
                latest = state;
                if (progress)
                    progress(state);
            });
        report.state = u"ready"_s;
        report.message = latest.message;
        report.checked = latest.checked;
        report.recognized = latest.recognized;
        report.recheck = latest.recheck;
        Options statusOptions;
        statusOptions.enabled = true;
        statusOptions.dataDir = dataDir;
        const Result current = sampan::search(statusOptions, QString());
        report.indexedFiles = current.indexedFiles;
        report.indexedPages = current.indexedPages;
        report.indexedAssets = current.indexedAssets;
    } catch (const ScanStopped& stopped) {
        report.state = stop.stop_requested() ? u"cancelled"_s : u"error"_s;
        report.message = QString::fromUtf8(stopped.what());
    } catch (const std::exception& exception) {
        report.state = u"error"_s;
        report.message = QString::fromUtf8(exception.what());
    }
    return report;
}

Result search(const QString& dataDir, const QString& query, const QJsonObject& filters,
    const QStringList& folders, const QStringList& excludedFolders, int limit, std::stop_token stop)
{
    Options options;
    options.enabled = true;
    options.dataDir = dataDir;
    options.folders = normalizedPaths(folders);
    options.excludedFolders = normalizedPaths(excludedFolders);
    options.limit = limit;
    return sampan::search(options, query, filtersWithScope(filters, options.folders, options.excludedFolders),
        [&] { return stop.stop_requested(); });
}

Result status(const QString& dataDir, const QStringList& folders, const QStringList& excludedFolders)
{
    Options options;
    options.enabled = true;
    options.dataDir = dataDir;
    options.folders = normalizedPaths(folders);
    options.excludedFolders = normalizedPaths(excludedFolders);
    return sampan::search(options, QString());
}

} // namespace ws::ocrsearch::sampan
