#pragma once

#include <QSettings>
#include <QString>

#include <cstddef>

// The lite box's few settings, in <data>/settings.ini (QSettings INI).
class LiteSettings {
public:
    explicit LiteSettings(const QString& filePath);

    // Global hotkey as "Ctrl+Alt+Space" (Ctrl/Alt/Shift/Win + key name).
    QString hotkey() const;
    void setHotkey(const QString& value);

    // FileIndex private chunk budget in bytes (indexPrivateBudget): the big
    // columns stay in mapped files past this. 0: FileIndex's default.
    std::size_t indexPrivateBudget() const;

    // FuzzyMode name for SearchEngine::Request::fuzzyMode ("off"/"fallback"/"on").
    QString fuzzyMode() const;

    // 窗口材质总闸: 0 自动 / 1 磨砂(抓屏材质) / 2 关闭(纯色). Tray menu writes.
    int backdropMode() const;
    void setBackdropMode(int mode);

    QString dataDir() const { return m_dir; }
    QString indexDir() const { return m_dir + QStringLiteral("/index"); }

private:
    QSettings m_settings;
    QString m_dir;
};
