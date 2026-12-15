#include "LiteSettings.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>
#include <cstdlib>

namespace {

// SAMPAN_HOME relocates everything (data, index, settings), for a
// portable copy or a test profile.
QString liteDir()
{
    const QString home = qEnvironmentVariable("SAMPAN_HOME");
    if (!home.isEmpty())
        return QDir::fromNativeSeparators(home);
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath() + QStringLiteral("/Sampan");
    return dir;
}

} // namespace

LiteSettings::LiteSettings(const QString& filePath)
    : m_settings(filePath.isEmpty() ? liteDir() + QStringLiteral("/settings.ini") : filePath,
          QSettings::IniFormat)
    , m_dir(liteDir())
{
    QDir().mkpath(m_dir);
}

QString LiteSettings::hotkey() const
{
    // Ctrl+F9: F-keys alone are app territory (F9 opened 设置 here), so the
    // chord keeps it safe; "Double<Key>" tap-watches also work via Hotkey.
    return m_settings.value(QStringLiteral("Hotkey"), QStringLiteral("Ctrl+F9")).toString();
}

void LiteSettings::setHotkey(const QString& value)
{
    m_settings.setValue(QStringLiteral("Hotkey"), value);
}

std::size_t LiteSettings::indexPrivateBudget() const
{
    // 64 MiB: a 2.2M-entry index is ~26 MB on disk and more than 16 MB once it
    // is laid out in memory. At 16 MB the load spilled most of it into mapped
    // segment files while starting — extra file mappings, extra copies, and a
    // visible delay before the first search could be answered. The budget is a
    // memory *ceiling*, not a reservation: small indexes still stay small.
    const qint64 mb = m_settings.value(QStringLiteral("Index/PrivateBudgetMB"), 64).toLongLong();
    return static_cast<std::size_t>(std::clamp<qint64>(mb, 0, 4096)) << 20;
}

QString LiteSettings::fuzzyMode() const
{
    return m_settings.value(QStringLiteral("Search/FuzzyMode"), QStringLiteral("fallback")).toString();
}

int LiteSettings::backdropMode() const
{
    return static_cast<int>(std::clamp<qlonglong>(
        m_settings.value(QStringLiteral("Window/BackdropMode"), 0).toLongLong(), 0, 2));
}

void LiteSettings::setBackdropMode(int mode)
{
    m_settings.setValue(QStringLiteral("Window/BackdropMode"), std::clamp(mode, 0, 2));
}

bool LiteSettings::previewEnabled() const
{
    return m_settings.value(QStringLiteral("Window/Preview"), true).toBool();
}

void LiteSettings::setPreviewEnabled(bool on)
{
    m_settings.setValue(QStringLiteral("Window/Preview"), on);
}

int LiteSettings::scope() const
{
    return static_cast<int>(std::clamp<qlonglong>(
        m_settings.value(QStringLiteral("Window/Scope"), 0).toLongLong(), 0, 2));
}

void LiteSettings::setScope(int tab)
{
    m_settings.setValue(QStringLiteral("Window/Scope"), std::clamp(tab, 0, 2));
}

int LiteSettings::startList() const
{
    return static_cast<int>(std::clamp<qlonglong>(
        m_settings.value(QStringLiteral("Window/StartList"), 0).toLongLong(), 0, 1));
}

void LiteSettings::setStartList(int which)
{
    m_settings.setValue(QStringLiteral("Window/StartList"), std::clamp(which, 0, 1));
}

QString LiteSettings::lastQuery() const
{
    // Only the words: a leading blank or a stray newline is not what was meant.
    return m_settings.value(QStringLiteral("Window/LastQuery")).toString().trimmed();
}

void LiteSettings::setLastQuery(const QString& text)
{
    m_settings.setValue(QStringLiteral("Window/LastQuery"), text.trimmed());
}

QStringList LiteSettings::history() const
{
    QStringList paths = m_settings.value(QStringLiteral("Window/History")).toStringList();
    // A path that no longer exists is not worth a row at rest.
    paths.erase(std::remove_if(paths.begin(), paths.end(),
                    [](const QString& p) { return !QFileInfo::exists(p); }),
        paths.end());
    return paths;
}

void LiteSettings::setHistory(const QStringList& paths)
{
    m_settings.setValue(QStringLiteral("Window/History"), paths);
}

bool LiteSettings::aiEnabled() const
{
    return m_settings.value(QStringLiteral("Ai/Enabled"), false).toBool();
}

QStringList LiteSettings::aiExcludedFolders() const
{
    return m_settings.value(QStringLiteral("Ai/ExcludedFolders")).toStringList();
}

bool LiteSettings::semanticEnabled() const
{
    return m_settings.value(QStringLiteral("Semantic/Enabled"), false).toBool();
}

void LiteSettings::setSemanticEnabled(bool enabled)
{
    m_settings.setValue(QStringLiteral("Semantic/Enabled"), enabled);
    m_settings.sync();
}

QString LiteSettings::semanticEndpoint() const
{
    return m_settings.value(QStringLiteral("Semantic/Endpoint"),
        QStringLiteral("http://127.0.0.1:11434/v1")).toString().trimmed();
}

void LiteSettings::setSemanticEndpoint(const QString& endpoint)
{
    m_settings.setValue(QStringLiteral("Semantic/Endpoint"), endpoint.trimmed());
    m_settings.sync();
}

QString LiteSettings::semanticModel() const
{
    return m_settings.value(QStringLiteral("Semantic/Model"),
        QStringLiteral("qwen3-embedding:0.6b")).toString().trimmed();
}

void LiteSettings::setSemanticModel(const QString& model)
{
    m_settings.setValue(QStringLiteral("Semantic/Model"), model.trimmed());
    m_settings.sync();
}

void LiteSettings::setAiEnabled(bool enabled)
{
    m_settings.setValue(QStringLiteral("Ai/Enabled"), enabled);
    m_settings.sync();
}

std::optional<QStringList> LiteSettings::indexFolders() const
{
    if (!m_settings.contains(QStringLiteral("Index/Folders")))
        return std::nullopt;
    QStringList folders;
    for (const QString& entry : m_settings.value(QStringLiteral("Index/Folders")).toStringList()) {
        const QString path = QDir::cleanPath(QDir::fromNativeSeparators(entry.trimmed()));
        // Explicit local paths only. An invalid scope fails closed.
        if (path.size() < 3 || !path.at(0).isLetter() || path.at(1) != u':' || path.at(2) != u'/')
            continue;
        folders.append(QDir::toNativeSeparators(path));
    }
    folders.removeDuplicates();
    return folders;
}
