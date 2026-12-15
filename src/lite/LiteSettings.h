#pragma once

#include <QSettings>
#include <QString>

#include <cstddef>
#include <optional>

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

    // Alt+P 预览面板的开关 (设置页 Ctrl+, 写)。关掉后 Alt+P 不响应。
    bool previewEnabled() const;
    void setPreviewEnabled(bool on);

    // 范围标签: 0 全部 / 1 文件 / 2 内容 (the tabs at the right of the query row).
    int scope() const;
    void setScope(int tab);
    // At rest: 0 最近修改 / 1 最近打开.
    int startList() const;
    void setStartList(int which);
    // The query the user last searched with words: what 最近搜索 brings back.
    // Text only — the rows are never stored, they are searched again, so the
    // list can never show a file that has since been deleted or renamed.
    QString lastQuery() const;
    void setLastQuery(const QString& text);
    // Opened paths, newest first: what 最近打开 lists, and what the engine
    // resolves through RecentOnDisk.
    QStringList history() const;
    void setHistory(const QStringList& paths);

    // Read-only AI access is opt-in per profile. Folder exclusions apply to
    // every shared search and read tool.
    bool aiEnabled() const;
    void setAiEnabled(bool enabled);
    std::optional<QStringList> indexFolders() const;
    QStringList aiExcludedFolders() const;
    bool semanticEnabled() const;
    void setSemanticEnabled(bool enabled);
    QString semanticEndpoint() const;
    void setSemanticEndpoint(const QString& endpoint);
    QString semanticModel() const;
    void setSemanticModel(const QString& model);

    QString dataDir() const { return m_dir; }
    QString indexDir() const { return m_dir + QStringLiteral("/index"); }

private:
    QSettings m_settings;
    QString m_dir;
};
