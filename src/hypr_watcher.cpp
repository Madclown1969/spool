#include "hypr_watcher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>

namespace Spool {

namespace {

// Linux /proc pseudo-files report st_size == 0, so read directly with POSIX
// open/read rather than relying on QFile::size().
QByteArray readProcBytes(const QString &path) {
    const QByteArray encoded = QFile::encodeName(path);
    const int fd = ::open(encoded.constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return {};
    QByteArray out;
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n <= 0)
            break;
        out.append(buf, static_cast<int>(n));
        if (out.size() >= 65536)
            break;
    }
    ::close(fd);
    return out;
}

QString readTrimmed(const QString &path) {
    return QString::fromUtf8(readProcBytes(path)).trimmed();
}

QString readCmdline(const QString &path) {
    QByteArray raw = readProcBytes(path);
    raw.replace('\0', ' ');
    return QString::fromUtf8(raw).trimmed();
}

QString readSymlinkTarget(const QString &path) {
    char buf[PATH_MAX];
    const QByteArray encoded = QFile::encodeName(path);
    const ssize_t n = ::readlink(encoded.constData(), buf, sizeof(buf) - 1);
    if (n <= 0)
        return {};
    buf[n] = '\0';
    return QFile::decodeName(QByteArray(buf, static_cast<int>(n)));
}

QList<int> directChildren(const QString &procRoot, int pid) {
    QList<int> children;
    const QString taskDir = QString("%1/%2/task").arg(procRoot).arg(pid);
    QDir td(taskDir);
    for (const QString &tid : td.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString text = readTrimmed(taskDir + "/" + tid + "/children");
        for (const QString &tok : text.split(' ', Qt::SkipEmptyParts)) {
            bool ok = false;
            const int c = tok.toInt(&ok);
            if (ok && c > 0 && !children.contains(c))
                children.append(c);
        }
    }
    return children;
}

QList<int> walkProcessSubtree(const QString &procRoot, int rootPid) {
    QList<int> visited;
    QSet<int> seen;
    QList<int> queue{rootPid};
    seen.insert(rootPid);
    while (!queue.isEmpty() && visited.size() < 64) {
        const int p = queue.takeFirst();
        visited.append(p);
        for (int child : directChildren(procRoot, p)) {
            if (!seen.contains(child)) {
                seen.insert(child);
                queue.append(child);
            }
        }
    }
    return visited;
}

QStringList findChildGitRepos(const QString &dirPath, int maxRepos = 3) {
    if (dirPath.isEmpty())
        return {};
    const QString clean = QDir::cleanPath(dirPath);
    const QString home = QDir::cleanPath(QDir::homePath());
    if (clean == "/" || clean == home || clean.startsWith("/proc") || clean.startsWith("/tmp"))
        return {};

    QDir dir(clean);
    if (!dir.exists())
        return {};

    struct Candidate {
        QString path;
        qint64 mtime;
    };
    QVector<Candidate> found;
    const QFileInfoList entries = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &entry : entries) {
        if (entry.isSymLink())
            continue;
        const QString gitPath = entry.absoluteFilePath() + "/.git";
        if (!QFileInfo::exists(gitPath))
            continue;
        // Prefer repos with the most recent git index/HEAD or directory activity.
        qint64 mtime = entry.lastModified().toMSecsSinceEpoch();
        const QFileInfo idxInfo(gitPath + "/index");
        if (idxInfo.exists())
            mtime = std::max(mtime, idxInfo.lastModified().toMSecsSinceEpoch());
        const QString canon = entry.canonicalFilePath();
        found.append({canon.isEmpty() ? entry.absoluteFilePath() : canon, mtime});
    }

    std::sort(found.begin(), found.end(), [](const Candidate &a, const Candidate &b) { return a.mtime > b.mtime; });
    QStringList out;
    for (int i = 0; i < std::min<int>(found.size(), maxRepos); ++i)
        out.append(found[i].path);
    return out;
}

bool isRelevantHyprEvent(const QByteArray &line) {
    return line.startsWith("openwindow>>") || line.startsWith("closewindow>>") || line.startsWith("movewindow>>")
           || line.startsWith("activewindow>>") || line.startsWith("workspace>>")
           || line.startsWith("windowtitlev2>>");
}

} // namespace

HyprWatcher::ActorInfo HyprWatcher::classifyProcess(const QString &comm, const QString &cmdline,
                                                    const QString &windowClass, const QString &windowTitle) {
    const QString lowComm = comm.toLower();
    const QString lowCmd = cmdline.toLower();
    const QString lowTitle = windowTitle.toLower();

    struct Pattern {
        const char *needle;
        const char *label;
        const char *kind;
        int priority;
    };
    static const Pattern patterns[] = {
        {"antigravity", "antigravity", "agent", 100},
        {"agy", "antigravity", "agent", 98},
        {"claude", "claude", "agent", 100},
        {"codex", "codex", "agent", 100},
        {"opencode", "opencode", "agent", 100},
        {"aider", "aider", "agent", 100},
        {"gemini", "gemini", "agent", 95},
        {"goose", "goose", "agent", 95},
        {"cursor-agent", "cursor", "agent", 95},
        {"kiro", "kiro", "agent", 95},
        {"pi-coding", "pi", "agent", 95},
        {"nvim", "nvim", "editor", 80},
        {"neovim", "nvim", "editor", 80},
        {"hx", "helix", "editor", 80},
        {"helix", "helix", "editor", 80},
        {"vim", "vim", "editor", 78},
        {"emacs", "emacs", "editor", 78},
        {"zed", "zed", "editor", 76},
        {"code", "code", "editor", 74},
        {"cargo", "cargo", "build", 60},
        {"cmake", "cmake", "build", 60},
        {"ninja", "ninja", "build", 60},
        {"make", "make", "build", 55},
        {"pytest", "pytest", "build", 60},
        {"vitest", "vitest", "build", 60},
        {"git", "git", "build", 50},
        {"python", "python", "build", 45},
        {"node", "node", "build", 40},
        {"zsh", "zsh", "shell", 20},
        {"fish", "fish", "shell", 20},
        {"bash", "bash", "shell", 20},
    };

    // Check wrapped agents in cmdline before generic runtimes like node/python
    // so `node /usr/bin/claude` is attributed to `claude`, not `node`.
    for (const Pattern &p : patterns) {
        if (QString::fromLatin1(p.kind) != "agent")
            continue;
        const QString needle = QString::fromLatin1(p.needle);
        if (lowComm == needle || lowComm.startsWith(needle + "-") || lowComm.startsWith(needle + ".")
            || lowCmd.contains("/" + needle) || lowCmd.contains(" " + needle + " ") || lowCmd.endsWith(" " + needle))
            return {QString::fromLatin1(p.label), "agent", p.priority};
    }

    // Standalone `pi` binary check (avoid matching substrings like "pipewire").
    if (lowComm == "pi" || lowCmd.contains("/pi ") || lowCmd.endsWith("/pi"))
        return {"pi", "agent", 95};

    for (const Pattern &p : patterns) {
        if (QString::fromLatin1(p.kind) == "agent")
            continue;
        const QString needle = QString::fromLatin1(p.needle);
        if (lowComm == needle || lowComm.startsWith(needle + "-") || lowComm.startsWith(needle + "."))
            return {QString::fromLatin1(p.label), QString::fromLatin1(p.kind), p.priority};
    }

    // Omarchy wraps coding agents in windows classed `org.omarchy.agent`.
    if (windowClass == "org.omarchy.agent") {
        if (lowTitle.contains("antigravity"))
            return {"antigravity", "agent", 90};
        if (lowTitle.contains("claude"))
            return {"claude", "agent", 90};
        if (lowTitle.contains("codex"))
            return {"codex", "agent", 90};
        if (lowTitle.contains("gemini"))
            return {"gemini", "agent", 90};
        return {"agent", "agent", 85};
    }

    return {comm.isEmpty() ? QStringLiteral("shell") : comm, "shell", 10};
}

QString HyprWatcher::findGitRoot(const QString &dirPath) {
    if (dirPath.isEmpty())
        return {};
    QDir dir(dirPath);
    if (!dir.exists())
        return {};
    const QString home = QDir::homePath();
    while (true) {
        if (QFileInfo::exists(dir.filePath(".git"))) {
            const QString canon = QFileInfo(dir.absolutePath()).canonicalFilePath();
            return canon.isEmpty() ? dir.absolutePath() : canon;
        }
        const QString cur = dir.absolutePath();
        if (cur == "/" || cur == home || !dir.cdUp())
            break;
    }
    return {};
}

QVector<DiscoveredWorkspace> HyprWatcher::parseClientsJson(const QByteArray &json, const QString &procRoot) {
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isArray())
        return {};

    // Deduplicate by repo path, preferring the highest-priority actor (AI agent
    // > editor > build > shell) and most recently focused window.
    QHash<QString, DiscoveredWorkspace> byRepo;
    QHash<QString, int> priorityByRepo;
    QHash<QString, int> focusOrderByRepo;

    for (const QJsonValue &val : doc.array()) {
        const QJsonObject obj = val.toObject();
        const int pid = obj.value("pid").toInt();
        if (pid <= 0)
            continue;
        const QString winClass = obj.value("class").toString();
        // Never treat Spool itself as a discovered workspace target.
        if (winClass == "spool")
            continue;
        const QString winTitle = obj.value("title").toString();
        const QString address = obj.value("address").toString();
        const QJsonObject wsObj = obj.value("workspace").toObject();
        const int wsId = wsObj.value("id").toInt();
        const QString wsName = wsObj.value("name").toString();
        const int focusHist = obj.value("focusHistoryID").toInt(999);

        const QList<int> subtree = walkProcessSubtree(procRoot, pid);
        QString bestRepo;
        QString bestWorkspaceDir;
        ActorInfo bestActor{"shell", "shell", 0};
        int bestDepth = -1;

        for (int idx = 0; idx < subtree.size(); ++idx) {
            const int p = subtree[idx];
            const QString pDir = QString("%1/%2").arg(procRoot).arg(p);
            const QString cwd = readSymlinkTarget(pDir + "/cwd");
            const QString repo = findGitRoot(cwd);
            const QString comm = readTrimmed(pDir + "/comm");
            const QString cmdline = readCmdline(pDir + "/cmdline");
            const ActorInfo actor = classifyProcess(comm, cmdline, winClass, winTitle);

            if (!repo.isEmpty()) {
                // Deeper child processes inside the same repo win over their
                // parent shell; higher-priority actors always win.
                if (bestRepo.isEmpty() || actor.priority > bestActor.priority
                    || (actor.priority == bestActor.priority && idx > bestDepth)) {
                    bestRepo = repo;
                    bestActor = actor;
                    bestDepth = idx;
                }
            } else {
                const bool usefulCwd = !cwd.isEmpty() && cwd != "/" && cwd != QDir::homePath();
                if (actor.priority > bestActor.priority) {
                    bestActor = actor;
                    if (usefulCwd)
                        bestWorkspaceDir = cwd;
                } else if (actor.priority == bestActor.priority && usefulCwd) {
                    bestWorkspaceDir = cwd;
                } else if (bestWorkspaceDir.isEmpty() && usefulCwd) {
                    bestWorkspaceDir = cwd;
                }
            }
        }

        QStringList reposToAdd;
        if (!bestRepo.isEmpty()) {
            reposToAdd.append(bestRepo);
        } else if ((bestActor.kind == "agent" || winClass == "org.omarchy.agent") && !bestWorkspaceDir.isEmpty()) {
            // Coding agents are frequently launched in a multi-repo parent
            // directory (such as ~/Work); surface its most active child repos.
            reposToAdd = findChildGitRepos(bestWorkspaceDir, 3);
        }

        for (const QString &repoPath : reposToAdd) {
            DiscoveredWorkspace ws;
            ws.repoPath = repoPath;
            ws.repoName = QFileInfo(repoPath).fileName();
            ws.workspaceId = wsId;
            ws.workspaceName = wsName.isEmpty() ? QString::number(wsId) : wsName;
            ws.windowAddress = address;
            ws.windowClass = winClass;
            ws.windowTitle = winTitle;
            ws.actorName = bestActor.name;
            ws.actorKind = bestActor.kind;
            ws.pid = pid;
            ws.focused = (focusHist == 0);

            const bool replace = !byRepo.contains(repoPath) || bestActor.priority > priorityByRepo.value(repoPath)
                                 || (bestActor.priority == priorityByRepo.value(repoPath)
                                     && focusHist < focusOrderByRepo.value(repoPath, 999));
            if (replace) {
                byRepo.insert(repoPath, ws);
                priorityByRepo.insert(repoPath, bestActor.priority);
                focusOrderByRepo.insert(repoPath, focusHist);
            }
        }
    }

    QVector<DiscoveredWorkspace> out = byRepo.values().toVector();
    std::sort(out.begin(), out.end(), [](const DiscoveredWorkspace &a, const DiscoveredWorkspace &b) {
        if (a.focused != b.focused)
            return a.focused;
        if (a.workspaceId != b.workspaceId)
            return a.workspaceId < b.workspaceId;
        return a.repoName.compare(b.repoName, Qt::CaseInsensitive) < 0;
    });
    return out;
}

HyprWatcher::HyprWatcher(QObject *parent, const QString &hyprctlPath, const QString &socket2Path,
                         const QString &procRoot)
    : QObject(parent), m_procRoot(procRoot.isEmpty() ? QStringLiteral("/proc") : procRoot) {
    const bool hasSig = !qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE");
    m_hyprctl = !hyprctlPath.isEmpty() ? hyprctlPath : (hasSig ? QStandardPaths::findExecutable("hyprctl") : QString());
    m_socket2Path = !socket2Path.isEmpty()
                        ? socket2Path
                        : (hasSig ? qEnvironmentVariable("XDG_RUNTIME_DIR") + "/hypr/"
                                        + qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE") + "/.socket2.sock"
                                  : QString());

    m_debounce.setSingleShot(true);
    m_debounce.setInterval(200);
    connect(&m_debounce, &QTimer::timeout, this, &HyprWatcher::runQuery);

    m_queryTimeout.setSingleShot(true);
    m_queryTimeout.setInterval(1500);
    connect(&m_queryTimeout, &QTimer::timeout, &m_queryProcess, &QProcess::kill);
    connect(&m_queryProcess, &QProcess::errorOccurred, this, [this] { m_queryTimeout.stop(); });
    connect(&m_queryProcess, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        m_queryTimeout.stop();
        if (code == 0 && status == QProcess::NormalExit) {
            const QByteArray payload = m_queryProcess.readAllStandardOutput();
            m_workspaces = parseClientsJson(payload, m_procRoot);
            emit workspacesChanged(m_workspaces);
        }
        if (m_queryAgain) {
            m_queryAgain = false;
            runQuery();
        }
    });

    connect(&m_socket, &QLocalSocket::readyRead, this, [this] {
        bool relevant = false;
        while (m_socket.canReadLine()) {
            if (isRelevantHyprEvent(m_socket.readLine()))
                relevant = true;
        }
        if (relevant)
            scheduleRefresh();
    });
    connect(&m_socket, &QLocalSocket::connected, this, [this] {
        m_reconnect.setInterval(1000);
        scheduleRefresh();
    });

    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(1000);
    connect(&m_socket, &QLocalSocket::disconnected, &m_reconnect, qOverload<>(&QTimer::start));
    connect(&m_socket, &QLocalSocket::errorOccurred, &m_reconnect, qOverload<>(&QTimer::start));
    connect(&m_reconnect, &QTimer::timeout, this, [this] {
        if (m_socket2Path.isEmpty())
            return;
        m_reconnect.setInterval(std::min(m_reconnect.interval() * 2, 60000));
        m_socket.abort();
        m_socket.connectToServer(m_socket2Path, QIODevice::ReadOnly);
    });
}

HyprWatcher::~HyprWatcher() {
    m_socket.disconnect();
    m_queryProcess.disconnect();
    if (m_queryProcess.state() != QProcess::NotRunning) {
        m_queryProcess.kill();
        m_queryProcess.waitForFinished(500);
    }
}

void HyprWatcher::start() {
    if (!m_socket2Path.isEmpty())
        m_socket.connectToServer(m_socket2Path, QIODevice::ReadOnly);
    refresh();
}

void HyprWatcher::refresh() {
    runQuery();
}

void HyprWatcher::scheduleRefresh() {
    m_debounce.start();
}

void HyprWatcher::runQuery() {
    if (m_hyprctl.isEmpty())
        return;
    if (m_queryProcess.state() != QProcess::NotRunning) {
        m_queryAgain = true;
        return;
    }
    m_queryProcess.start(m_hyprctl, {"clients", "-j"});
    m_queryTimeout.start();
}

void HyprWatcher::focusWindow(const QString &address) {
    if (m_hyprctl.isEmpty() || address.isEmpty())
        return;
    QProcess::startDetached(m_hyprctl, {"dispatch", "focuswindow", "address:" + address});
}

} // namespace Spool
