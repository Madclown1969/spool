#include "inotify_watcher.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <cerrno>
#include <sys/inotify.h>
#include <unistd.h>

namespace Spool {

namespace {

constexpr uint32_t kWatchMask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_MOVED_FROM;
constexpr int kMaxWatchesPerRoot = 1200;
constexpr int kMaxDepth = 10;

} // namespace

bool InotifyWatcher::isIgnoredDirName(const QString &name) {
    static const QSet<QString> ignored{
        ".git",      ".hg",       ".svn",       "node_modules", "build",     "target",
        "dist",      ".next",     ".nuxt",      ".cache",       "__pycache__", ".venv",
        "venv",      ".tox",      ".mypy_cache", ".pytest_cache", "CMakeFiles", ".direnv",
        ".spool",    ".idea",     ".vscode",    "vendor",       "out",       ".gradle",
        "pkg",       "coverage",
    };
    return ignored.contains(name);
}

bool InotifyWatcher::isIgnoredFileName(const QString &name) {
    if (name.isEmpty())
        return true;
    if (name.endsWith('~') || name.endsWith(".swp") || name.endsWith(".swo") || name.endsWith(".swx")
        || name.endsWith(".tmp") || name.endsWith(".temp") || name.endsWith(".orig") || name.endsWith(".rej")
        || name.endsWith(".lock") || name.endsWith(".part") || name.endsWith(".pyc") || name.endsWith(".o")
        || name.endsWith(".a") || name.endsWith(".so"))
        return true;
    if (name.startsWith(".#") || (name.startsWith('#') && name.endsWith('#')))
        return true;
    if (name == "4913") // Vim's write-permission probe file
        return true;
    // QSaveFile temporary files look like "foo.txt.XXXXXX"
    if (name.contains(".QSaveFile") || name.contains(".tmp."))
        return true;
    return false;
}

InotifyWatcher::InotifyWatcher(QObject *parent) : QObject(parent) {
    m_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (m_fd >= 0) {
        m_notifier = new QSocketNotifier(m_fd, QSocketNotifier::Read, this);
        connect(m_notifier, &QSocketNotifier::activated, this, &InotifyWatcher::onInotifyReadable);
    }
    m_coalesceTimer.setSingleShot(true);
    m_coalesceTimer.setInterval(150);
    connect(&m_coalesceTimer, &QTimer::timeout, this, &InotifyWatcher::flushPending);
}

InotifyWatcher::~InotifyWatcher() {
    if (m_notifier) {
        m_notifier->setEnabled(false);
    }
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
}

bool InotifyWatcher::watchRoot(const QString &repoPath) {
    if (m_fd < 0)
        return false;
    const QString canonical = QFileInfo(repoPath).canonicalFilePath();
    const QString root = canonical.isEmpty() ? QDir::cleanPath(repoPath) : canonical;
    if (m_roots.contains(root))
        return true;
    if (!QFileInfo(root).isDir())
        return false;

    m_roots.insert(root);
    return addDirectoryRecursive(root, root, 0);
}

void InotifyWatcher::unwatchRoot(const QString &repoPath) {
    const QString canonical = QFileInfo(repoPath).canonicalFilePath();
    const QString root = canonical.isEmpty() ? QDir::cleanPath(repoPath) : canonical;
    if (!m_roots.remove(root))
        return;
    removeWatchesForRoot(root);
    m_pending.remove(root);
}

bool InotifyWatcher::isWatching(const QString &repoPath) const {
    const QString canonical = QFileInfo(repoPath).canonicalFilePath();
    const QString root = canonical.isEmpty() ? QDir::cleanPath(repoPath) : canonical;
    return m_roots.contains(root);
}

void InotifyWatcher::suppressPath(const QString &absPath, int ms) {
    m_suppressedUntil.insert(QDir::cleanPath(absPath), QDateTime::currentMSecsSinceEpoch() + ms);
}

bool InotifyWatcher::addDirectoryRecursive(const QString &rootPath, const QString &dirPath, int depth) {
    if (m_fd < 0 || depth > kMaxDepth)
        return false;

    int rootWatches = 0;
    for (auto it = m_wdToRoot.constBegin(); it != m_wdToRoot.constEnd(); ++it) {
        if (it.value() == rootPath)
            ++rootWatches;
    }
    if (rootWatches >= kMaxWatchesPerRoot) {
        m_limitHit = true;
        emit watchLimitReached(rootPath);
        return false;
    }

    auto addOne = [&](const QString &path) -> bool {
        if (m_dirToWd.contains(path))
            return true;
        const QByteArray encoded = QFile::encodeName(path);
        const int wd = inotify_add_watch(m_fd, encoded.constData(), kWatchMask);
        if (wd < 0) {
            if (errno == ENOSPC) {
                m_limitHit = true;
                emit watchLimitReached(rootPath);
            }
            return false;
        }
        m_wdToDir.insert(wd, path);
        m_wdToRoot.insert(wd, rootPath);
        m_dirToWd.insert(path, wd);
        ++rootWatches;
        return true;
    };

    if (!addOne(dirPath))
        return false;

    QStringList queue{dirPath};
    QList<int> depths{depth};
    while (!queue.isEmpty() && rootWatches < kMaxWatchesPerRoot) {
        const QString current = queue.takeFirst();
        const int d = depths.takeFirst();
        if (d >= kMaxDepth)
            continue;
        QDir dir(current);
        const QFileInfoList entries = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
        for (const QFileInfo &entry : entries) {
            if (entry.isSymLink())
                continue;
            if (isIgnoredDirName(entry.fileName()))
                continue;
            if (rootWatches >= kMaxWatchesPerRoot) {
                m_limitHit = true;
                emit watchLimitReached(rootPath);
                break;
            }
            const QString sub = entry.absoluteFilePath();
            if (addOne(sub)) {
                queue.append(sub);
                depths.append(d + 1);
            }
        }
    }
    return true;
}

void InotifyWatcher::removeWatchesForRoot(const QString &rootPath) {
    QList<int> toRemove;
    for (auto it = m_wdToRoot.constBegin(); it != m_wdToRoot.constEnd(); ++it) {
        if (it.value() == rootPath)
            toRemove.append(it.key());
    }
    for (int wd : toRemove) {
        inotify_rm_watch(m_fd, wd);
        const QString dir = m_wdToDir.take(wd);
        m_wdToRoot.remove(wd);
        m_dirToWd.remove(dir);
    }
}

void InotifyWatcher::onInotifyReadable() {
    alignas(struct inotify_event) char buf[16384];
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    bool anyQueued = false;

    for (;;) {
        const ssize_t len = ::read(m_fd, buf, sizeof(buf));
        if (len <= 0)
            break;

        ssize_t offset = 0;
        while (offset < len) {
            const auto *ev = reinterpret_cast<const struct inotify_event *>(buf + offset);
            offset += static_cast<ssize_t>(sizeof(struct inotify_event) + ev->len);

            if (ev->mask & IN_IGNORED) {
                const QString dir = m_wdToDir.take(ev->wd);
                m_wdToRoot.remove(ev->wd);
                m_dirToWd.remove(dir);
                continue;
            }

            if (ev->len == 0)
                continue;

            const QString dir = m_wdToDir.value(ev->wd);
            const QString root = m_wdToRoot.value(ev->wd);
            if (dir.isEmpty() || root.isEmpty())
                continue;

            const QString name = QFile::decodeName(ev->name);
            const QString absPath = dir + "/" + name;

            if (ev->mask & IN_ISDIR) {
                if ((ev->mask & (IN_CREATE | IN_MOVED_TO)) && !isIgnoredDirName(name)) {
                    addDirectoryRecursive(root, absPath, 1);
                    // Also pick up any files already placed inside a moved-in directory.
                    QDirIterator it(absPath, QDir::Files, QDirIterator::Subdirectories);
                    while (it.hasNext()) {
                        const QString f = it.next();
                        if (!isIgnoredFileName(QFileInfo(f).fileName())) {
                            m_pending[root].insert(QDir(root).relativeFilePath(f));
                            anyQueued = true;
                        }
                    }
                }
                continue;
            }

            if (isIgnoredFileName(name))
                continue;

            // Only capture finalized writes, renames, or deletes (ignore bare
            // IN_CREATE before bytes are written, which would read 0 bytes).
            if (!(ev->mask & (IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE | IN_MOVED_FROM)))
                continue;

            const QString cleanAbs = QDir::cleanPath(absPath);
            if (const auto sup = m_suppressedUntil.constFind(cleanAbs); sup != m_suppressedUntil.constEnd()) {
                if (now <= sup.value())
                    continue;
                m_suppressedUntil.remove(cleanAbs);
            }

            const QString rel = QDir(root).relativeFilePath(cleanAbs);
            if (!rel.isEmpty() && !rel.startsWith("..")) {
                m_pending[root].insert(rel);
                anyQueued = true;
            }
        }
    }

    if (anyQueued)
        m_coalesceTimer.start();
}

void InotifyWatcher::flushPending() {
    const auto batches = m_pending;
    m_pending.clear();
    for (auto it = batches.constBegin(); it != batches.constEnd(); ++it) {
        QStringList list = it.value().values();
        list.sort();
        if (!list.isEmpty())
            emit filesChanged(it.key(), list);
    }
}

} // namespace Spool
