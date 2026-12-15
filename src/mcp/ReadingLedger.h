#pragma once

#include <QJsonArray>
#include <QString>
#include <QVector>

#include <functional>

namespace ws::mcp {

struct ReadingSource {
    QString path;
    qint64 stamp = 0;
    qint64 size = 0;
    qint64 modified = 0;
};

// Durable progress store. The caller supplies summaries; Sampan does not call a model.
class ReadingLedger final {
public:
    explicit ReadingLedger(QString filePath = {});
    static QString defaultFilePath();
    QString filePath() const { return m_filePath; }

    bool startTask(const QString& taskId, const QString& title,
                   const QVector<ReadingSource>& sources, QString* error = nullptr);
    bool checkpoint(const QString& taskId, const QString& path,
                    const QString& sourceVersion, qint64 nextOffset,
                    bool finished, bool cut, const QString& readError = {},
                    QString* error = nullptr);
    bool retryItem(const QString& taskId, const QString& path, QString* error = nullptr);
    bool saveSummary(const QString& taskId, const QString& path,
                     const QString& sourceVersion, const QString& summary,
                     QString* error = nullptr);
    QJsonObject task(const QString& taskId, QString* error = nullptr) const;
    QJsonArray tasks(int limit = 50, QString* error = nullptr) const;

private:
    bool transact(const std::function<bool(QJsonObject&, QString&)>& operation,
                  QString* error) const;
    static bool validateState(const QJsonObject& state, QString& error);
    QString m_filePath;
};

} // namespace ws::mcp
