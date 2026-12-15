#pragma once

#include "SampanOcrAdapter.h"
#include "OcrSource.h"

#include <stop_token>

namespace ws::ocrsearch::sampan {

struct ScanRequest {
    QStringList folders;
    QStringList excludedFolders;
    bool retry = false;
};

struct ScanReport {
    QString state;
    QString message;
    QString indexPath;
    int checked = 0;
    int recognized = 0;
    int recheck = 0;
    int indexedFiles = 0;
    int indexedPages = 0;
    int indexedAssets = 0;
};

using ScanProgress = std::function<void(const ws::ocrsearch::ScanProgress&)>;

// Validates an explicitly supplied scan scope and turns it into absolute,
// normalized paths. Empty scopes, drive roots and paths inside the OCR store
// are rejected; selected parent folders remain valid and the scanner itself
// skips the store directory while walking them.
bool validateScanScope(const ScanRequest& request, const QString& dataDir, ScanRequest* normalized,
    QString* error = nullptr);

// Runs the existing OCR scanner against only the caller's explicit folders.
// Call from a worker thread. Cancellation and progress are passed through to
// OcrSource::scan, and the caller owns callback thread marshalling.
ScanReport scan(const QString& appDir, const QString& dataDir, const QString& workerProgram,
    const ScanRequest& request, std::stop_token stop, const ScanProgress& progress = {});

// Read-only query and status helpers. The data directory contains
// ocr-index.sqlite; the OCR store remains the sole writer.
Result search(const QString& dataDir, const QString& query, const QJsonObject& filters,
    const QStringList& folders, const QStringList& excludedFolders, int limit, std::stop_token stop = {});
Result status(const QString& dataDir, const QStringList& folders = {}, const QStringList& excludedFolders = {});

} // namespace ws::ocrsearch::sampan
