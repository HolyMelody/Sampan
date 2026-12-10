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
    // Two quick F9 taps summon the box: F9 is unbound in nearly every app,
    // unlike the modifier keys other launchers double-tap (WinShun owns
    // double-Ctrl, Ctrl+Shift flips input methods). Any "Double<Key>" or
    // "Ctrl+Alt+X" chord works through the Hotkey setting.
    return m_settings.value(QStringLiteral("Hotkey"), QStringLiteral("DoubleF9")).toString();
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
