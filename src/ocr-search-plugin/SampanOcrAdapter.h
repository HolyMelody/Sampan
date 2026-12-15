#pragma once

#include "OcrStore.h"

#include <QJsonObject>
#include <QStringList>

namespace ws::ocrsearch::sampan {

enum class IndexState {
    Disabled,
    Missing,
    NoRecognizedText,
    Ready,
    Error,
};

struct Options {
    // Deliberately false: Sampan never opts into OCR results implicitly.
    bool enabled = false;
    // Must name the directory containing ocr-index.sqlite. Empty does not
    // fall back to another product's default data directory.
    QString dataDir;
    QStringList folders;
    QStringList excludedFolders;
    QStringList extensions;
    QStringList excludedExtensions;
    int limit = 20;
};

struct Result {
    IndexState state = IndexState::Disabled;
    QList<Hit> hits;
    QString indexPath;
    QString message;
    int indexedFiles = 0;
    int indexedPages = 0;
    int indexedAssets = 0;
};

// Query only an existing OCR index. This adapter never scans, starts an OCR
// worker, downloads models or creates a database. Store opens in read-only
// mode, so the OCR plugin remains the sole writer.
Result search(const Options& options, const QString& query, const QJsonObject& filters = {},
    const Cancel& cancel = {});

} // namespace ws::ocrsearch::sampan
