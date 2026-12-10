#include "LiteSettings.h"

#include <QDir>
#include <QStandardPaths>

#include <algorithm>
#include <cstdlib>

namespace {

// WINSHUNLITE_HOME relocates everything (data, index, settings), for a
// portable copy or a test profile.
QString liteDir()
{
    if (const char* home = std::getenv("WINSHUNLITE_HOME"); home && *home)
        return QDir::fromNativeSeparators(QString::fromLocal8Bit(home));
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath() + QStringLiteral("/WinShunLite");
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
    // 16 MiB: enough that small indexes stay private; past it the columns
    // spill into mapped segment files and leave the process's private bytes.
    const qint64 mb = m_settings.value(QStringLiteral("Index/PrivateBudgetMB"), 16).toLongLong();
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
