#include "ReadingLedger.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <utility>

namespace ws::mcp {
using namespace Qt::StringLiterals;
namespace {
constexpr int kSchemaVersion = 1;
constexpr int kMaxSummaryChars = 50'000;
constexpr int kMaxTasks = 500;
constexpr int kMaxItemsPerTask = 100'000;

QJsonObject emptyState()
{
    return {{u"schema_version"_s, kSchemaVersion}, {u"tasks"_s, QJsonArray {}}};
}
QString nowIso() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
bool nonEmpty(const QString& value) { return !value.trimmed().isEmpty(); }
QMutex& processLedgerMutex()
{
    static QMutex mutex;
    return mutex;
}

int taskIndex(const QJsonArray& tasks, const QString& id)
{
    for (qsizetype i = 0; i < tasks.size(); ++i)
        if (tasks.at(i).toObject().value(u"task_id"_s).toString() == id)
            return static_cast<int>(i);
    return -1;
}
int itemIndex(const QJsonArray& items, const QString& path)
{
    const QString wanted = QDir::fromNativeSeparators(QDir::cleanPath(path)).toCaseFolded();
    for (qsizetype i = 0; i < items.size(); ++i)
        if (QDir::fromNativeSeparators(QDir::cleanPath(items.at(i).toObject().value(u"path"_s).toString())).toCaseFolded() == wanted)
            return static_cast<int>(i);
    return -1;
}
QString statusFor(const QJsonArray& items)
{
    bool pending = false, reading = false, failed = false, incomplete = false;
    for (const QJsonValue& value : items) {
        const QString status = value.toObject().value(u"status"_s).toString();
        pending |= status == u"pending"_s || status == u"retry"_s;
        reading |= status == u"reading"_s;
        failed |= status == u"failed"_s;
        incomplete |= status == u"incomplete"_s;
    }
    if (pending || reading) return u"running"_s;
    if (failed || incomplete) return u"needs_review"_s;
    return u"complete"_s;
}
} // namespace

ReadingLedger::ReadingLedger(QString filePath)
    : m_filePath(filePath.isEmpty() ? defaultFilePath() : QDir::fromNativeSeparators(std::move(filePath)))
{}

QString ReadingLedger::defaultFilePath()
{
    QString root = qEnvironmentVariable("SAMPAN_HOME");
    if (root.isEmpty()) root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (root.isEmpty()) root = QDir::tempPath() + QStringLiteral("/Sampan");
    return QDir::cleanPath(root + QStringLiteral("/reading-ledger.json"));
}

bool ReadingLedger::startTask(const QString& taskId, const QString& title,
                              const QVector<ReadingSource>& sources, QString* error)
{
    return transact([&](QJsonObject& state, QString& problem) {
        if (!nonEmpty(taskId) || taskId.size() > 128 || taskId.contains(u'\\') || taskId.contains(u'/')) {
            problem = u"task_id must be a non-empty short identifier without path separators"_s; return false;
        }
        if (sources.isEmpty() || sources.size() > kMaxItemsPerTask) {
            problem = u"A task must contain between 1 and 100000 source files"_s; return false;
        }
        QJsonArray all = state.value(u"tasks"_s).toArray();
        if (taskIndex(all, taskId) >= 0) { problem = u"task_id already exists"_s; return false; }
        if (all.size() >= kMaxTasks) { problem = u"The reading ledger has reached its task limit"_s; return false; }
        QJsonArray items;
        for (const ReadingSource& source : sources) {
            if (!nonEmpty(source.path) || !QFileInfo(source.path).isAbsolute()) {
                problem = u"Every source must be an absolute file path"_s; return false;
            }
            const QString normalizedPath = QDir::fromNativeSeparators(QDir::cleanPath(source.path));
            if (itemIndex(items, normalizedPath) >= 0) { problem = u"The source list contains a duplicate path"_s; return false; }
            items.append(QJsonObject {{u"path"_s, normalizedPath},
                {u"stamp"_s, source.stamp}, {u"size"_s, source.size}, {u"modified"_s, source.modified},
                {u"status"_s, u"pending"_s}, {u"source_version"_s, QString {}}, {u"next_offset"_s, 0},
                {u"cut"_s, false}, {u"retry_count"_s, 0}, {u"error"_s, QString {}}, {u"summary"_s, QString {}}});
        }
        const QString now = nowIso();
        all.append(QJsonObject {{u"task_id"_s, taskId}, {u"title"_s, title.left(300)},
            {u"status"_s, u"running"_s}, {u"created_at"_s, now}, {u"updated_at"_s, now}, {u"items"_s, items}});
        state.insert(u"tasks"_s, all);
        return true;
    }, error);
}

bool ReadingLedger::checkpoint(const QString& taskId, const QString& path, const QString& sourceVersion,
                               qint64 nextOffset, bool finished, bool cut, const QString& readError, QString* error)
{
    return transact([&](QJsonObject& state, QString& problem) {
        if (!nonEmpty(sourceVersion) || nextOffset < 0) {
            problem = u"source_version is required and next_offset cannot be negative"_s; return false;
        }
        QJsonArray all = state.value(u"tasks"_s).toArray();
        const int ti = taskIndex(all, taskId);
        if (ti < 0) { problem = u"task_id was not found"_s; return false; }
        QJsonObject job = all.at(ti).toObject();
        QJsonArray items = job.value(u"items"_s).toArray();
        const int ii = itemIndex(items, path);
        if (ii < 0) { problem = u"path is not part of this task"_s; return false; }
        QJsonObject item = items.at(ii).toObject();
        const QString oldVersion = item.value(u"source_version"_s).toString();
        const qint64 oldOffset = item.value(u"next_offset"_s).toInteger();
        if (!oldVersion.isEmpty() && oldVersion != sourceVersion && nextOffset != 0) {
            problem = u"source_version changed; restart this item at offset 0"_s; return false;
        }
        if (oldVersion == sourceVersion && nextOffset < oldOffset) {
            problem = u"next_offset cannot move backwards for the same source_version"_s; return false;
        }
        if (oldVersion != sourceVersion) { item.insert(u"summary"_s, QString {}); item.insert(u"retry_count"_s, 0); }
        item.insert(u"source_version"_s, sourceVersion);
        item.insert(u"next_offset"_s, nextOffset);
        item.insert(u"cut"_s, cut);
        item.insert(u"error"_s, readError.left(2000));
        item.insert(u"status"_s, !readError.isEmpty() ? u"failed"_s : cut && finished ? u"incomplete"_s
                               : finished ? u"done"_s : u"reading"_s);
        items.replace(ii, item); job.insert(u"items"_s, items);
        job.insert(u"status"_s, statusFor(items)); job.insert(u"updated_at"_s, nowIso());
        all.replace(ti, job); state.insert(u"tasks"_s, all);
        return true;
    }, error);
}

bool ReadingLedger::retryItem(const QString& taskId, const QString& path, QString* error)
{
    return transact([&](QJsonObject& state, QString& problem) {
        QJsonArray all = state.value(u"tasks"_s).toArray();
        const int ti = taskIndex(all, taskId);
        if (ti < 0) { problem = u"task_id was not found"_s; return false; }
        QJsonObject job = all.at(ti).toObject(); QJsonArray items = job.value(u"items"_s).toArray();
        const int ii = itemIndex(items, path);
        if (ii < 0) { problem = u"path is not part of this task"_s; return false; }
        QJsonObject item = items.at(ii).toObject(); const QString old = item.value(u"status"_s).toString();
        if (old != u"failed"_s && old != u"incomplete"_s) {
            problem = u"Only failed or incomplete items can be retried"_s; return false;
        }
        item.insert(u"status"_s, u"retry"_s); item.insert(u"retry_count"_s, item.value(u"retry_count"_s).toInt() + 1);
        item.insert(u"error"_s, QString {}); item.insert(u"cut"_s, false); item.insert(u"source_version"_s, QString {});
        item.insert(u"next_offset"_s, 0); item.insert(u"summary"_s, QString {});
        items.replace(ii, item); job.insert(u"items"_s, items); job.insert(u"status"_s, u"running"_s);
        job.insert(u"updated_at"_s, nowIso()); all.replace(ti, job); state.insert(u"tasks"_s, all);
        return true;
    }, error);
}

bool ReadingLedger::saveSummary(const QString& taskId, const QString& path, const QString& sourceVersion,
                                const QString& summary, QString* error)
{
    return transact([&](QJsonObject& state, QString& problem) {
        if (summary.size() > kMaxSummaryChars) { problem = u"summary exceeds the 50000 character limit"_s; return false; }
        QJsonArray all = state.value(u"tasks"_s).toArray(); const int ti = taskIndex(all, taskId);
        if (ti < 0) { problem = u"task_id was not found"_s; return false; }
        QJsonObject job = all.at(ti).toObject(); QJsonArray items = job.value(u"items"_s).toArray();
        const int ii = itemIndex(items, path);
        if (ii < 0) { problem = u"path is not part of this task"_s; return false; }
        QJsonObject item = items.at(ii).toObject();
        if (item.value(u"status"_s).toString() != u"done"_s || item.value(u"source_version"_s).toString() != sourceVersion) {
            problem = u"summary requires a completed read of the current source_version"_s; return false;
        }
        item.insert(u"summary"_s, summary); items.replace(ii, item); job.insert(u"items"_s, items);
        job.insert(u"updated_at"_s, nowIso()); all.replace(ti, job); state.insert(u"tasks"_s, all);
        return true;
    }, error);
}

QJsonObject ReadingLedger::task(const QString& taskId, QString* error) const
{
    QJsonObject result;
    const bool ok = transact([&](QJsonObject& state, QString& problem) {
        const QJsonArray all = state.value(u"tasks"_s).toArray(); const int ti = taskIndex(all, taskId);
        if (ti < 0) { problem = u"task_id was not found"_s; return false; }
        result = all.at(ti).toObject(); return true;
    }, error);
    return ok ? result : QJsonObject {};
}

QJsonArray ReadingLedger::tasks(int limit, QString* error) const
{
    QJsonArray result;
    const bool ok = transact([&](QJsonObject& state, QString&) {
        const QJsonArray all = state.value(u"tasks"_s).toArray(); const int count = std::clamp(limit, 1, 500);
        for (qsizetype i = std::max<qsizetype>(0, all.size() - count); i < all.size(); ++i) result.append(all.at(i));
        return true;
    }, error);
    return ok ? result : QJsonArray {};
}

bool ReadingLedger::validateState(const QJsonObject& state, QString& error)
{
    if (state.value(u"schema_version"_s).toInt(-1) != kSchemaVersion || !state.value(u"tasks"_s).isArray()) {
        error = u"reading ledger has an unsupported or invalid schema"_s; return false;
    }
    const QJsonArray all = state.value(u"tasks"_s).toArray();
    if (all.size() > kMaxTasks) { error = u"reading ledger exceeds its task limit"_s; return false; }
    for (const QJsonValue& taskValue : all) {
        const QJsonObject job = taskValue.toObject(); const QJsonArray items = job.value(u"items"_s).toArray();
        if (!taskValue.isObject() || !nonEmpty(job.value(u"task_id"_s).toString()) || items.size() > kMaxItemsPerTask) {
            error = u"reading ledger contains an invalid task"_s; return false;
        }
        for (const QJsonValue& itemValue : items) {
            const QJsonObject item = itemValue.toObject();
            if (!itemValue.isObject() || !nonEmpty(item.value(u"path"_s).toString()) || item.value(u"next_offset"_s).toInteger(-1) < 0) {
                error = u"reading ledger contains an invalid item"_s; return false;
            }
        }
    }
    return true;
}

bool ReadingLedger::transact(const std::function<bool(QJsonObject&, QString&)>& operation, QString* error) const
{
    // QLockFile coordinates separate processes. Serialize threads in this
    // process first, since Windows file locking semantics are process-scoped.
    QMutexLocker processGuard(&processLedgerMutex());
    if (!QDir().mkpath(QFileInfo(m_filePath).absolutePath())) {
        if (error) *error = u"Could not create the reading ledger directory"_s; return false;
    }
    QLockFile lock(m_filePath + QStringLiteral(".lock")); lock.setStaleLockTime(30'000);
    if (!lock.tryLock(10'000)) { if (error) *error = u"Could not lock the reading ledger"_s; return false; }
    QJsonObject state = emptyState(); QFile input(m_filePath);
    if (input.exists()) {
        if (!input.open(QIODevice::ReadOnly)) { if (error) *error = u"Could not read the reading ledger"_s; return false; }
        QJsonParseError parseError; const QJsonDocument document = QJsonDocument::fromJson(input.readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            if (error) *error = u"Reading ledger JSON is corrupt; preserved without overwrite"_s; return false;
        }
        state = document.object();
        input.close();
    }
    QString problem;
    if (!validateState(state, problem) || !operation(state, problem)) { if (error) *error = problem; return false; }
    if (QFile::exists(m_filePath)) {
        QFile current(m_filePath);
        if (current.open(QIODevice::ReadOnly) && QJsonDocument::fromJson(current.readAll()).object() == state) return true;
    }
    QSaveFile output(m_filePath); output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly)) { if (error) *error = u"Could not write the reading ledger"_s; return false; }
    const QByteArray bytes = QJsonDocument(state).toJson(QJsonDocument::Indented);
    if (output.write(bytes) != bytes.size() || !output.commit()) {
        if (error) *error = u"Could not atomically save the reading ledger"_s; return false;
    }
    if (error) error->clear(); return true;
}

} // namespace ws::mcp
