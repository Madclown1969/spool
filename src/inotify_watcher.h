#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QSocketNotifier>
#include <QString>
#include <QStringList>
#include <QTimer>

namespace Spool {

// Pure event-driven recursive Linux inotify watcher. Uses a single non-blocking
// inotify fd hooked into Qt's event loop via QSocketNotifier (zero polling),
// coalesces multi-file save bursts into atomic batches, and ignores VCS/build
// churn directories and editor swap/temp files.
class InotifyWatcher : public QObject {
    Q_OBJECT

public:
    explicit InotifyWatcher(QObject *parent = nullptr);
    ~InotifyWatcher() override;

    bool watchRoot(const QString &repoPath);
    void unwatchRoot(const QString &repoPath);
    bool isWatching(const QString &repoPath) const;
    int watchCount() const { return m_wdToDir.size(); }
    bool watchLimitHit() const { return m_limitHit; }

    // Temporarily suppresses emitting events for `absPath` (used when Spool
    // itself writes a rewound file so we don't double-capture the rewind).
    void suppressPath(const QString &absPath, int ms = 600);

    static bool isIgnoredDirName(const QString &name);
    static bool isIgnoredFileName(const QString &name);

signals:
    void filesChanged(const QString &repoPath, const QStringList &relPaths);
    void watchLimitReached(const QString &repoPath);

private slots:
    void onInotifyReadable();
    void flushPending();

private:
    bool addDirectoryRecursive(const QString &rootPath, const QString &dirPath, int depth = 0);
    void removeWatchesForRoot(const QString &rootPath);

    int m_fd = -1;
    QSocketNotifier *m_notifier = nullptr;
    bool m_limitHit = false;

    QHash<int, QString> m_wdToDir;
    QHash<int, QString> m_wdToRoot;
    QHash<QString, int> m_dirToWd;
    QSet<QString> m_roots;

    QHash<QString, QSet<QString>> m_pending; // rootPath -> relPaths
    QHash<QString, qint64> m_suppressedUntil; // absPath -> epoch ms
    QTimer m_coalesceTimer;
};

} // namespace Spool
