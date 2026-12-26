#include "cli.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <cstdio>

#include "diff_engine.h"
#include "hypr_watcher.h"
#include "tape_store.h"

namespace Spool {

namespace {

bool isKnownSubcommand(const QString &arg) {
    return arg == "status" || arg == "log" || arg == "diff" || arg == "rewind" || arg == "snapshot" || arg == "--help"
           || arg == "-h" || arg == "--version" || arg == "-v";
}

QString resolveRepoArg(const QString &maybePath) {
    const QString base = maybePath.isEmpty() ? QDir::currentPath() : maybePath;
    const QString gitRoot = HyprWatcher::findGitRoot(base);
    if (!gitRoot.isEmpty())
        return gitRoot;
    const QString canon = QFileInfo(base).canonicalFilePath();
    return canon.isEmpty() ? QDir::cleanPath(base) : canon;
}

void printHelp() {
    QTextStream out(stdout);
    out << "spool 0.1.0 — Live edit & agent time-machine for Omarchy\n\n"
        << "Usage:\n"
        << "  spool [open] [repo-path]             Launch the Spool desktop window\n"
        << "  spool status [--json]                List Hyprland workspaces & active agent repos\n"
        << "  spool log [repo] [--limit N] [--json] Show recorded tape frames\n"
        << "  spool diff <repo> <frameA> <frameB> [--file path] [--json]\n"
        << "                                       Show unified diff between two frames\n"
        << "  spool snapshot [repo] [--actor name] [--label text] [--json]\n"
        << "                                       Capture a working-tree checkpoint frame\n"
        << "  spool rewind <repo> <frame> <file> [--json]\n"
        << "                                       Atomically rewind a file to a recorded frame\n";
}

} // namespace

bool isHeadlessCliCommand(int argc, char *argv[]) {
    if (argc < 2)
        return false;
    return isKnownSubcommand(QString::fromLocal8Bit(argv[1]));
}

int runCli(const QStringList &args, const QString &stateRoot) {
    QTextStream out(stdout);
    QTextStream err(stderr);

    if (args.size() < 2 || args[1] == "--help" || args[1] == "-h") {
        printHelp();
        return 0;
    }
    if (args[1] == "--version" || args[1] == "-v") {
        out << "spool 0.1.0\n";
        return 0;
    }

    const QString cmd = args[1];
    const bool jsonMode = args.contains("--json");

    auto optionValue = [&](const QString &flag) -> QString {
        const int idx = args.indexOf(flag);
        if (idx >= 0 && idx + 1 < args.size())
            return args[idx + 1];
        return {};
    };

    QStringList positional;
    for (int i = 2; i < args.size(); ++i) {
        if (args[i] == "--json")
            continue;
        if (args[i] == "--limit" || args[i] == "--file" || args[i] == "--actor" || args[i] == "--label") {
            ++i;
            continue;
        }
        positional.append(args[i]);
    }

    if (cmd == "status") {
        QVector<DiscoveredWorkspace> workspaces;
        const QString hyprctl = QStandardPaths::findExecutable("hyprctl");
        if (!hyprctl.isEmpty() && !qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE")) {
            QProcess p;
            p.start(hyprctl, {"clients", "-j"});
            if (p.waitForFinished(1500) && p.exitCode() == 0)
                workspaces = HyprWatcher::parseClientsJson(p.readAllStandardOutput(), "/proc");
        }
        if (jsonMode) {
            QJsonArray arr;
            for (const DiscoveredWorkspace &ws : workspaces) {
                TapeStore store(ws.repoPath, stateRoot);
                store.initialize();
                QJsonObject o;
                o.insert("repoPath", ws.repoPath);
                o.insert("repoName", ws.repoName);
                o.insert("branch", store.branch());
                o.insert("workspace", ws.workspaceName);
                o.insert("actor", ws.actorName);
                o.insert("actorKind", ws.actorKind);
                o.insert("windowAddress", ws.windowAddress);
                o.insert("frames", static_cast<int>(store.frames().size()));
                arr.append(o);
            }
            out << QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Indented));
        } else {
            if (workspaces.isEmpty()) {
                out << "No Hyprland git workspaces discovered.\n";
            } else {
                for (const DiscoveredWorkspace &ws : workspaces) {
                    out << QString("WS %1  %-12s  %2  (%3)\n")
                               .arg(ws.workspaceName, ws.repoName, ws.repoPath)
                               .replace("%-12s", ws.actorName.leftJustified(12));
                }
            }
        }
        return 0;
    }

    if (cmd == "log") {
        const QString repo = resolveRepoArg(positional.value(0));
        if (!QFileInfo(repo).isDir()) {
            err << "spool: directory not found: " << repo << "\n";
            return 1;
        }
        TapeStore store(repo, stateRoot);
        store.initialize();
        const int limit = optionValue("--limit").isEmpty() ? 30 : std::max(1, optionValue("--limit").toInt());
        const auto &frames = store.frames();
        const int start = std::max(0, static_cast<int>(frames.size()) - limit);

        if (jsonMode) {
            QJsonArray arr;
            for (int i = start; i < frames.size(); ++i) {
                const TapeFrame &f = frames[i];
                QJsonObject o;
                o.insert("id", f.id);
                o.insert("timestampMs", f.timestampMs);
                o.insert("actor", f.actor);
                o.insert("actorKind", f.actorKind);
                o.insert("label", f.label);
                o.insert("added", f.totalAdded);
                o.insert("deleted", f.totalDeleted);
                o.insert("files", static_cast<int>(f.changes.size()));
                arr.append(o);
            }
            out << QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Indented));
        } else {
            for (int i = frames.size() - 1; i >= start; --i) {
                const TapeFrame &f = frames[i];
                out << QString("#%1  %2  +%3 -%4  %5\n")
                           .arg(f.id)
                           .arg(f.actor.leftJustified(10))
                           .arg(f.totalAdded)
                           .arg(f.totalDeleted)
                           .arg(f.label);
            }
        }
        return 0;
    }

    if (cmd == "snapshot") {
        const QString repo = resolveRepoArg(positional.value(0));
        if (!QFileInfo(repo).isDir()) {
            err << "spool: directory not found: " << repo << "\n";
            return 1;
        }
        TapeStore store(repo, stateRoot);
        store.initialize(false);
        const QString actor = optionValue("--actor").isEmpty() ? QStringLiteral("cli") : optionValue("--actor");
        const auto actorInfo = HyprWatcher::classifyProcess(actor, {});
        const QString label = optionValue("--label");
        const int id = store.captureWorkingTree(actor, actorInfo.kind, label);
        if (jsonMode) {
            QJsonObject o;
            o.insert("repo", repo);
            o.insert("captured", id >= 0);
            o.insert("frameId", id);
            o.insert("totalFrames", static_cast<int>(store.frames().size()));
            out << QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented));
        } else {
            if (id >= 0)
                out << QString("Captured frame #%1 in %2\n").arg(id).arg(store.repoName());
            else
                out << QString("No new changes in %1\n").arg(store.repoName());
        }
        return 0;
    }

    if (cmd == "diff") {
        if (positional.size() < 3) {
            err << "spool: usage: spool diff <repo> <frameA> <frameB> [--file path] [--json]\n";
            return 1;
        }
        const QString repo = resolveRepoArg(positional[0]);
        TapeStore store(repo, stateRoot);
        store.initialize();
        const int idxA = store.frameIndexById(positional[1].toInt());
        const int idxB = store.frameIndexById(positional[2].toInt());
        if (idxA < 0 || idxB < 0) {
            err << "spool: frame id not found\n";
            return 1;
        }
        const QString onlyFile = optionValue("--file");
        const auto deltas = store.rangeDeltas(idxA, idxB);
        if (jsonMode) {
            QJsonArray arr;
            for (const FileDelta &d : deltas) {
                if (!onlyFile.isEmpty() && d.relPath != onlyFile)
                    continue;
                const DiffResult diff = store.diffForFile(idxA, idxB, d.relPath);
                QJsonObject o;
                o.insert("file", d.relPath);
                o.insert("status", d.status);
                o.insert("added", d.added);
                o.insert("deleted", d.deleted);
                o.insert("patch", DiffEngine::formatUnified(d.relPath, diff));
                arr.append(o);
            }
            out << QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Indented));
        } else {
            for (const FileDelta &d : deltas) {
                if (!onlyFile.isEmpty() && d.relPath != onlyFile)
                    continue;
                const DiffResult diff = store.diffForFile(idxA, idxB, d.relPath);
                out << DiffEngine::formatUnified(d.relPath, diff);
            }
        }
        return 0;
    }

    if (cmd == "rewind") {
        if (positional.size() < 3) {
            err << "spool: usage: spool rewind <repo> <frameId> <file> [--json]\n";
            return 1;
        }
        const QString repo = resolveRepoArg(positional[0]);
        TapeStore store(repo, stateRoot);
        store.initialize();
        const int idx = store.frameIndexById(positional[1].toInt());
        if (idx < 0) {
            err << "spool: frame id not found: " << positional[1] << "\n";
            return 1;
        }
        QString errMsg;
        int newId = -1;
        if (!store.rewindFile(idx, positional[2], &errMsg, &newId)) {
            err << "spool: rewind failed: " << errMsg << "\n";
            return 1;
        }
        if (jsonMode) {
            QJsonObject o;
            o.insert("rewound", true);
            o.insert("file", positional[2]);
            o.insert("targetFrame", positional[1].toInt());
            o.insert("newFrameId", newId);
            out << QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented));
        } else {
            out << QString("Rewound %1 to frame #%2 (recorded as #%3)\n")
                       .arg(positional[2])
                       .arg(positional[1].toInt())
                       .arg(newId);
        }
        return 0;
    }

    err << "spool: unknown command '" << cmd << "'\n";
    return 1;
}

} // namespace Spool
