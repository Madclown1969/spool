#pragma once

#include <QLocalSocket>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

namespace Spool {

struct DiscoveredWorkspace {
    QString repoPath;
    QString repoName;
    QString workspaceName;
    int workspaceId = 0;
    QString windowAddress;
    QString windowClass;
    QString windowTitle;
    QString actorName; // "claude", "codex", "antigravity", "nvim", "zsh", etc.
    QString actorKind; // "agent", "editor", "build", "shell"
    int pid = 0;
    bool focused = false;
};

// Event-driven Hyprland + /proc workspace discoverer.
// Listens to Hyprland's .socket2.sock for window/workspace events, queries
// `hyprctl clients -j` asynchronously, walks Linux /proc/<pid>/task/*/children
// to resolve active working directories and running AI coding agents or editors,
// and dispatches `hyprctl dispatch focuswindow` on request.
class HyprWatcher : public QObject {
    Q_OBJECT

public:
    explicit HyprWatcher(QObject *parent = nullptr, const QString &hyprctlPath = {},
                         const QString &socket2Path = {}, const QString &procRoot = {});
    ~HyprWatcher() override;

    void start();
    void refresh();
    void focusWindow(const QString &address);

    const QVector<DiscoveredWorkspace> &workspaces() const { return m_workspaces; }
    bool hyprlandAvailable() const { return !m_hyprctl.isEmpty(); }

    // Pure helpers exposed for deterministic unit testing.
    struct ActorInfo {
        QString name;
        QString kind; // "agent", "editor", "build", "shell"
        int priority = 0;
    };
    static ActorInfo classifyProcess(const QString &comm, const QString &cmdline, const QString &windowClass = {},
                                     const QString &windowTitle = {});
    static QString findGitRoot(const QString &dirPath);
    static QVector<DiscoveredWorkspace> parseClientsJson(const QByteArray &json, const QString &procRoot);

signals:
    void workspacesChanged(const QVector<Spool::DiscoveredWorkspace> &workspaces);

private:
    void scheduleRefresh();
    void runQuery();

    QString m_hyprctl;
    QString m_socket2Path;
    QString m_procRoot;
    QLocalSocket m_socket;
    QTimer m_reconnect;
    QTimer m_debounce;
    QProcess m_queryProcess;
    QTimer m_queryTimeout;
    bool m_queryAgain = false;
    QVector<DiscoveredWorkspace> m_workspaces;
};

} // namespace Spool
