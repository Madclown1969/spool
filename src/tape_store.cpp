#include "tape_store.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

namespace Spool {

namespace {

constexpr qint64 kMaxFileBytes = 2 * 1024 * 1024; // 2 MiB text cap

QString runGit(const QString &repoPath, const QStringList &args, bool *ok = nullptr) {
    QProcess proc;
    proc.setWorkingDirectory(repoPath);
    proc.start("git", args);
    if (!proc.waitForFinished(3000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (ok)
            *ok = false;
        return {};
    }
    if (ok)
        *ok = true;
    return QString::fromUtf8(proc.readAllStandardOutput());
}

QByteArray runGitBytes(const QString &repoPath, const QStringList &args, bool *ok = nullptr) {
    QProcess proc;
    proc.setWorkingDirectory(repoPath);
    proc.start("git", args);
    if (!proc.waitForFinished(3000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (ok)
            *ok = false;
        return {};
    }
    if (ok)
        *ok = true;
    return proc.readAllStandardOutput();
}

QString hashBytes(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString normalizeRelPath(const QString &repoPath, const QString &path) {
    QString rel = path;
    if (QFileInfo(path).isAbsolute())
        rel = QDir(repoPath).relativeFilePath(path);
    rel = QDir::cleanPath(rel);
    if (rel.startsWith("./"))
        rel = rel.mid(2);
    return rel;
}

} // namespace

QString TapeStore::defaultStateRoot() {
    const QString xdg = qEnvironmentVariable("XDG_STATE_HOME");
    const QString base = xdg.isEmpty() ? QDir::homePath() + "/.local/state" : xdg;
    return base + "/spool/tapes";
}

bool TapeStore::isLikelyBinary(const QByteArray &data) {
    const int checkLen = std::min<int>(data.size(), 4096);
    for (int i = 0; i < checkLen; ++i) {
        if (data[i] == '\0')
            return true;
    }
    return false;
}

QString TapeStore::readGitBranch(const QString &repoPath) {
    bool ok = false;
    QString branch = runGit(repoPath, {"rev-parse", "--abbrev-ref", "HEAD"}, &ok).trimmed();
    if (ok && !branch.isEmpty())
        return branch;
    return {};
}

TapeStore::TapeStore(const QString &repoPath, const QString &stateRoot)
    : m_repoPath(QFileInfo(repoPath).canonicalFilePath().isEmpty() ? QDir::cleanPath(repoPath)
                                                                   : QFileInfo(repoPath).canonicalFilePath()),
      m_repoName(QFileInfo(m_repoPath).fileName()),
      m_branch(readGitBranch(m_repoPath)) {
    const QString root = stateRoot.isEmpty() ? defaultStateRoot() : stateRoot;
    const QString repoHash = hashBytes(m_repoPath.toUtf8()).left(16);
    m_storageDir = root + "/" + repoHash;
}

void TapeStore::initialize(bool syncWorkingTree) {
    QDir().mkpath(m_storageDir + "/blobs");
    m_branch = readGitBranch(m_repoPath);
    const bool loaded = loadFromDisk();
    if (!loaded || m_frames.isEmpty()) {
        seedFromGit();
    } else if (syncWorkingTree) {
        // Sync any edits that happened while Spool was closed.
        captureWorkingTree("external", "shell", QStringLiteral("Working tree sync"));
    }
}

QString TapeStore::putBlob(const QByteArray &bytes) {
    const QString hash = hashBytes(bytes);
    const QString blobPath = m_storageDir + "/blobs/" + hash;
    if (!QFileInfo::exists(blobPath)) {
        QDir().mkpath(m_storageDir + "/blobs");
        QSaveFile sf(blobPath);
        sf.setDirectWriteFallback(false);
        if (sf.open(QIODevice::WriteOnly)) {
            sf.write(bytes);
            sf.commit();
        }
    }
    if (m_blobCache.size() > 512)
        m_blobCache.clear();
    m_blobCache.insert(hash, QString::fromUtf8(bytes));
    return hash;
}

QString TapeStore::readBlob(const QString &hash) const {
    if (hash.isEmpty())
        return {};
    if (auto it = m_blobCache.constFind(hash); it != m_blobCache.constEnd())
        return *it;
    QFile f(m_storageDir + "/blobs/" + hash);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QString text = QString::fromUtf8(f.readAll());
    if (m_blobCache.size() > 512)
        m_blobCache.clear();
    m_blobCache.insert(hash, text);
    return text;
}

QStringList TapeStore::discoverDirtyFiles() const {
    bool ok = false;
    const QString statusOut = runGit(m_repoPath, {"status", "--porcelain=v1", "-uall"}, &ok);
    QStringList files;
    if (!ok)
        return files;
    for (const QString &rawLine : statusOut.split('\n', Qt::SkipEmptyParts)) {
        if (rawLine.size() < 4)
            continue;
        QString path = rawLine.mid(3).trimmed();
        // Handle rename lines: "old -> new"
        const int arrow = path.indexOf(" -> ");
        if (arrow >= 0)
            path = path.mid(arrow + 4);
        if (path.startsWith('"') && path.endsWith('"') && path.size() >= 2)
            path = path.mid(1, path.size() - 2);
        if (!path.isEmpty() && !files.contains(path))
            files.append(path);
    }
    return files;
}

QByteArray TapeStore::readGitHeadFile(const QString &relPath) const {
    bool ok = false;
    return runGitBytes(m_repoPath, {"show", "HEAD:" + relPath}, &ok);
}

void TapeStore::seedFromGit() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QStringList dirty = discoverDirtyFiles();

    // Seed up to 3 recent commits as historical baseline anchors when available
    // so opening a clean repo still immediately shows a rich, scrubbable tape!
    bool logOk = false;
    const QString logOut = runGit(m_repoPath, {"log", "-n", "4", "--reverse", "--format=%H%x1f%ct%x1f%s"}, &logOk);
    QMap<QString, QString> runningSnapshot;

    if (logOk && !logOut.trimmed().isEmpty()) {
        const QStringList commits = logOut.split('\n', Qt::SkipEmptyParts);
        for (int ci = 0; ci < commits.size(); ++ci) {
            const QStringList parts = commits[ci].split(QChar(0x1f));
            if (parts.size() < 3)
                continue;
            const QString sha = parts[0];
            const qint64 tsMs = parts[1].toLongLong() * 1000;
            const QString subject = parts[2].trimmed();

            bool filesOk = false;
            const QString touchedOut =
                runGit(m_repoPath, {"diff-tree", "--no-commit-id", "--name-only", "-r", "--root", sha}, &filesOk);
            QStringList touched = touchedOut.split('\n', Qt::SkipEmptyParts);
            if (touched.size() > 24)
                touched = touched.mid(0, 24);

            TapeFrame frame;
            frame.id = m_frames.size();
            frame.timestampMs = tsMs > 0 ? tsMs : now;
            frame.actor = "git";
            frame.actorKind = "git";
            frame.isBaseline = true;
            frame.label = sha.left(7) + " " + subject;
            frame.snapshot = runningSnapshot;

            for (const QString &rel : touched) {
                bool beforeOk = false;
                QByteArray beforeBytes;
                if (ci > 0) {
                    const QString prevSha = commits[ci - 1].split(QChar(0x1f)).first();
                    beforeBytes = runGitBytes(m_repoPath, {"show", prevSha + ":" + rel}, &beforeOk);
                } else {
                    beforeBytes = runGitBytes(m_repoPath, {"show", sha + "^:" + rel}, &beforeOk);
                }
                bool afterOk = false;
                const QByteArray afterBytes = runGitBytes(m_repoPath, {"show", sha + ":" + rel}, &afterOk);
                if (beforeBytes.size() > kMaxFileBytes || afterBytes.size() > kMaxFileBytes)
                    continue;
                if ((beforeOk && isLikelyBinary(beforeBytes)) || (afterOk && isLikelyBinary(afterBytes)))
                    continue;

                FileDelta delta;
                delta.relPath = rel;
                if (beforeOk)
                    delta.beforeHash = putBlob(beforeBytes);
                if (afterOk) {
                    delta.afterHash = putBlob(afterBytes);
                    runningSnapshot.insert(rel, delta.afterHash);
                    frame.snapshot.insert(rel, delta.afterHash);
                } else {
                    runningSnapshot.remove(rel);
                    frame.snapshot.remove(rel);
                }
                if (delta.beforeHash == delta.afterHash)
                    continue;
                delta.status = delta.beforeHash.isEmpty() ? "created"
                               : delta.afterHash.isEmpty() ? "deleted"
                                                           : "modified";
                const DiffResult d = DiffEngine::compute(beforeOk ? QString::fromUtf8(beforeBytes) : QString(),
                                                         afterOk ? QString::fromUtf8(afterBytes) : QString(), 0);
                delta.added = d.added;
                delta.deleted = d.deleted;
                frame.totalAdded += d.added;
                frame.totalDeleted += d.deleted;
                frame.changes.append(delta);
            }

            if (!frame.changes.isEmpty() || ci == commits.size() - 1)
                m_frames.append(frame);
        }
    }

    // Ensure every currently dirty file has its HEAD baseline recorded in the
    // baseline frame so Frame 1 shows the exact uncommitted working-tree diff.
    if (m_frames.isEmpty()) {
        TapeFrame base;
        base.id = 0;
        base.timestampMs = now;
        base.actor = "git";
        base.actorKind = "git";
        base.isBaseline = true;
        base.label = QStringLiteral("Baseline");
        m_frames.append(base);
    }

    if (!dirty.isEmpty()) {
        TapeFrame &baseFrame = m_frames.last();
        for (const QString &rel : dirty) {
            if (!baseFrame.snapshot.contains(rel)) {
                bool headOk = false;
                const QByteArray headBytes = runGitBytes(m_repoPath, {"show", "HEAD:" + rel}, &headOk);
                if (headOk && headBytes.size() <= kMaxFileBytes && !isLikelyBinary(headBytes)) {
                    const QString h = putBlob(headBytes);
                    baseFrame.snapshot.insert(rel, h);
                }
            }
        }
        captureChanges(dirty, "working", "editor", QStringLiteral("Working tree"));
    }

    saveToDisk();
}

int TapeStore::captureWorkingTree(const QString &actor, const QString &actorKind, const QString &customLabel) {
    const QStringList dirty = discoverDirtyFiles();
    if (dirty.isEmpty())
        return -1;
    return captureChanges(dirty, actor, actorKind, customLabel);
}

int TapeStore::captureChanges(const QStringList &relPaths, const QString &actor, const QString &actorKind,
                              const QString &customLabel) {
    if (relPaths.isEmpty())
        return -1;

    if (m_frames.isEmpty()) {
        TapeFrame base;
        base.id = 0;
        base.timestampMs = QDateTime::currentMSecsSinceEpoch();
        base.actor = "git";
        base.actorKind = "git";
        base.isBaseline = true;
        base.label = QStringLiteral("Baseline");
        m_frames.append(base);
    }

    QMap<QString, QString> prevSnap = m_frames.last().snapshot;
    QMap<QString, QString> nextSnap = prevSnap;
    QVector<FileDelta> deltas;
    int totalAdded = 0;
    int totalDeleted = 0;

    QSet<QString> seen;
    for (const QString &rawPath : relPaths) {
        const QString rel = normalizeRelPath(m_repoPath, rawPath);
        if (rel.isEmpty() || rel.startsWith("..") || rel.startsWith(".git/") || rel == ".git" || seen.contains(rel))
            continue;
        seen.insert(rel);

        const QString absPath = m_repoPath + "/" + rel;
        const QFileInfo fi(absPath);

        // If we've never seen this file in the snapshot before, seed its
        // "before" state from git HEAD when available so the very first edit
        // shows a real diff instead of treating the entire file as newly added.
        QString beforeHash = prevSnap.value(rel);
        if (beforeHash.isEmpty()) {
            bool headOk = false;
            const QByteArray headBytes = runGitBytes(m_repoPath, {"show", "HEAD:" + rel}, &headOk);
            if (headOk && headBytes.size() <= kMaxFileBytes && !isLikelyBinary(headBytes)) {
                beforeHash = putBlob(headBytes);
                m_frames.last().snapshot.insert(rel, beforeHash);
                prevSnap.insert(rel, beforeHash);
            }
        }

        QString afterHash;
        if (fi.exists() && fi.isFile()) {
            if (fi.size() > kMaxFileBytes)
                continue;
            QFile f(absPath);
            if (!f.open(QIODevice::ReadOnly))
                continue;
            const QByteArray bytes = f.readAll();
            if (isLikelyBinary(bytes))
                continue;
            afterHash = putBlob(bytes);
            nextSnap.insert(rel, afterHash);
        } else if (!fi.exists()) {
            nextSnap.remove(rel);
        } else {
            continue;
        }

        if (beforeHash == afterHash)
            continue;

        FileDelta delta;
        delta.relPath = rel;
        delta.beforeHash = beforeHash;
        delta.afterHash = afterHash;
        delta.status = beforeHash.isEmpty() ? "created" : afterHash.isEmpty() ? "deleted" : "modified";

        const DiffResult d = DiffEngine::compute(readBlob(beforeHash), readBlob(afterHash), 0);
        delta.added = d.added;
        delta.deleted = d.deleted;
        totalAdded += d.added;
        totalDeleted += d.deleted;
        deltas.append(delta);
    }

    if (deltas.isEmpty())
        return -1;

    TapeFrame frame;
    frame.id = m_frames.last().id + 1;
    frame.timestampMs = QDateTime::currentMSecsSinceEpoch();
    frame.actor = actor.isEmpty() ? QStringLiteral("editor") : actor;
    frame.actorKind = actorKind.isEmpty() ? QStringLiteral("editor") : actorKind;
    frame.changes = deltas;
    frame.totalAdded = totalAdded;
    frame.totalDeleted = totalDeleted;
    frame.snapshot = nextSnap;

    if (!customLabel.isEmpty()) {
        frame.label = customLabel;
    } else if (deltas.size() == 1) {
        const QString base = QFileInfo(deltas.first().relPath).fileName();
        frame.label = QString("%1 (+%2 -%3)").arg(base).arg(totalAdded).arg(totalDeleted);
    } else {
        const QString base = QFileInfo(deltas.first().relPath).fileName();
        frame.label = QString("%1 +%2 files (+%3 -%4)")
                          .arg(base)
                          .arg(deltas.size() - 1)
                          .arg(totalAdded)
                          .arg(totalDeleted);
    }

    m_frames.append(frame);
    saveToDisk();
    return frame.id;
}

const TapeFrame *TapeStore::frameByIndex(int index) const {
    if (index < 0 || index >= m_frames.size())
        return nullptr;
    return &m_frames[index];
}

int TapeStore::frameIndexById(int id) const {
    for (int i = 0; i < m_frames.size(); ++i) {
        if (m_frames[i].id == id)
            return i;
    }
    return -1;
}

QVector<FileDelta> TapeStore::rangeDeltas(int fromIdx, int toIdx) const {
    if (m_frames.isEmpty())
        return {};
    fromIdx = std::clamp(fromIdx, 0, static_cast<int>(m_frames.size()) - 1);
    toIdx = std::clamp(toIdx, 0, static_cast<int>(m_frames.size()) - 1);

    if (fromIdx == toIdx)
        return m_frames[toIdx].changes;

    if (fromIdx > toIdx)
        std::swap(fromIdx, toIdx);

    const QMap<QString, QString> &snapA = m_frames[fromIdx].snapshot;
    const QMap<QString, QString> &snapB = m_frames[toIdx].snapshot;

    QSet<QString> keys;
    for (auto it = snapA.constBegin(); it != snapA.constEnd(); ++it)
        keys.insert(it.key());
    for (auto it = snapB.constBegin(); it != snapB.constEnd(); ++it)
        keys.insert(it.key());

    QStringList sorted = keys.values();
    sorted.sort();

    QVector<FileDelta> result;
    for (const QString &rel : sorted) {
        const QString a = snapA.value(rel);
        const QString b = snapB.value(rel);
        if (a == b)
            continue;
        FileDelta delta;
        delta.relPath = rel;
        delta.beforeHash = a;
        delta.afterHash = b;
        delta.status = a.isEmpty() ? "created" : b.isEmpty() ? "deleted" : "modified";
        const DiffResult d = DiffEngine::compute(readBlob(a), readBlob(b), 0);
        delta.added = d.added;
        delta.deleted = d.deleted;
        result.append(delta);
    }
    return result;
}

DiffResult TapeStore::diffForFile(int fromIdx, int toIdx, const QString &relPath, int contextLines) const {
    if (m_frames.isEmpty() || relPath.isEmpty())
        return {};
    fromIdx = std::clamp(fromIdx, 0, static_cast<int>(m_frames.size()) - 1);
    toIdx = std::clamp(toIdx, 0, static_cast<int>(m_frames.size()) - 1);

    QString beforeHash;
    QString afterHash;
    if (fromIdx == toIdx) {
        for (const FileDelta &d : m_frames[toIdx].changes) {
            if (d.relPath == relPath) {
                beforeHash = d.beforeHash;
                afterHash = d.afterHash;
                break;
            }
        }
    } else {
        if (fromIdx > toIdx)
            std::swap(fromIdx, toIdx);
        beforeHash = m_frames[fromIdx].snapshot.value(relPath);
        afterHash = m_frames[toIdx].snapshot.value(relPath);
    }
    return DiffEngine::compute(readBlob(beforeHash), readBlob(afterHash), contextLines);
}

bool TapeStore::rewindFile(int targetFrameIdx, const QString &relPath, QString *errorOut, int *newFrameIdOut) {
    const TapeFrame *target = frameByIndex(targetFrameIdx);
    if (!target || relPath.isEmpty()) {
        if (errorOut)
            *errorOut = QStringLiteral("Invalid frame or file path");
        return false;
    }

    const QString absPath = m_repoPath + "/" + relPath;
    const QString targetHash = target->snapshot.value(relPath);

    if (targetHash.isEmpty()) {
        // File did not exist at target frame: remove it cleanly.
        if (QFileInfo::exists(absPath) && !QFile::remove(absPath)) {
            if (errorOut)
                *errorOut = QStringLiteral("Could not remove %1").arg(relPath);
            return false;
        }
    } else {
        const QByteArray bytes = readBlob(targetHash).toUtf8();
        QDir().mkpath(QFileInfo(absPath).absolutePath());
        QSaveFile sf(absPath);
        sf.setDirectWriteFallback(false);
        if (!sf.open(QIODevice::WriteOnly)) {
            if (errorOut)
                *errorOut = sf.errorString();
            return false;
        }
        if (sf.write(bytes) != bytes.size() || !sf.commit()) {
            if (errorOut)
                *errorOut = sf.errorString();
            return false;
        }
    }

    const QString label = QString("Rewind %1 -> #%2").arg(QFileInfo(relPath).fileName()).arg(target->id);
    const int newId = captureChanges({relPath}, "rewind", "rewind", label);
    if (newFrameIdOut)
        *newFrameIdOut = newId;
    return true;
}

bool TapeStore::rewindHunk(int fromIdx, int toIdx, const QString &relPath, int hunkIndex, QString *errorOut,
                           int *newFrameIdOut) {
    const DiffResult diff = diffForFile(fromIdx, toIdx, relPath, 3);
    if (hunkIndex < 0 || hunkIndex >= diff.hunks.size()) {
        if (errorOut)
            *errorOut = QStringLiteral("Hunk out of range");
        return false;
    }

    const QString absPath = m_repoPath + "/" + relPath;
    QFile f(absPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = f.errorString();
        return false;
    }
    const QString current = QString::fromUtf8(f.readAll());
    f.close();

    QString patched;
    if (!DiffEngine::revertHunk(current, diff.hunks[hunkIndex], &patched)) {
        if (errorOut)
            *errorOut = QStringLiteral("Hunk no longer matches the current file on disk");
        return false;
    }

    QSaveFile sf(absPath);
    sf.setDirectWriteFallback(false);
    if (!sf.open(QIODevice::WriteOnly)) {
        if (errorOut)
            *errorOut = sf.errorString();
        return false;
    }
    const QByteArray bytes = patched.toUtf8();
    if (sf.write(bytes) != bytes.size() || !sf.commit()) {
        if (errorOut)
            *errorOut = sf.errorString();
        return false;
    }

    const QString label =
        QString("Rewind hunk %1 in %2").arg(hunkIndex + 1).arg(QFileInfo(relPath).fileName());
    const int newId = captureChanges({relPath}, "rewind", "rewind", label);
    if (newFrameIdOut)
        *newFrameIdOut = newId;
    return true;
}

void TapeStore::setAiSummary(int frameIndex, const QString &summary) {
    if (frameIndex < 0 || frameIndex >= m_frames.size())
        return;
    m_frames[frameIndex].aiSummary = summary;
    saveToDisk();
}

int TapeStore::recentTouches(const QString &relPath, int windowFrames) const {
    int count = 0;
    const int start = std::max(0, static_cast<int>(m_frames.size()) - windowFrames);
    for (int i = start; i < m_frames.size(); ++i) {
        if (m_frames[i].isBaseline)
            continue;
        for (const FileDelta &d : m_frames[i].changes) {
            if (d.relPath == relPath) {
                ++count;
                break;
            }
        }
    }
    return count;
}

QString TapeStore::structuralSummary(int fromIdx, int toIdx) const {
    const QVector<FileDelta> deltas = rangeDeltas(fromIdx, toIdx);
    if (deltas.isEmpty())
        return QStringLiteral("No text changes in this selection.");

    int added = 0, deleted = 0;
    QStringList symbols;
    QStringList hotFiles;
    for (const FileDelta &d : deltas) {
        added += d.added;
        deleted += d.deleted;
        const DiffResult diff = DiffEngine::compute(readBlob(d.beforeHash), readBlob(d.afterHash), 1);
        for (const QString &s : DiffEngine::touchedSymbols(diff)) {
            if (!symbols.contains(s) && symbols.size() < 5)
                symbols.append(s);
        }
        const int touches = recentTouches(d.relPath);
        if (touches >= 3 && hotFiles.size() < 2)
            hotFiles.append(QString("%1 (%2x)").arg(QFileInfo(d.relPath).fileName()).arg(touches));
    }

    QStringList parts;
    parts.append(QString("%1 file%2 (+%3 -%4)")
                     .arg(deltas.size())
                     .arg(deltas.size() == 1 ? "" : "s")
                     .arg(added)
                     .arg(deleted));
    if (!symbols.isEmpty())
        parts.append(QString("symbols: %1").arg(symbols.join(", ")));
    if (!hotFiles.isEmpty())
        parts.append(QString("high churn: %1").arg(hotFiles.join(", ")));
    return parts.join("  ·  ");
}

bool TapeStore::saveToDisk() const {
    QDir().mkpath(m_storageDir);
    QJsonObject root;
    root.insert("version", 1);
    root.insert("repoPath", m_repoPath);
    root.insert("branch", m_branch);

    QJsonArray framesArr;
    // Keep the most recent 250 frames on disk so storage stays crisp and fast.
    const int start = std::max(0, static_cast<int>(m_frames.size()) - 250);
    for (int i = start; i < m_frames.size(); ++i) {
        const TapeFrame &f = m_frames[i];
        QJsonObject fo;
        fo.insert("id", f.id);
        fo.insert("ts", f.timestampMs);
        fo.insert("actor", f.actor);
        fo.insert("actorKind", f.actorKind);
        fo.insert("label", f.label);
        if (!f.aiSummary.isEmpty())
            fo.insert("aiSummary", f.aiSummary);
        fo.insert("baseline", f.isBaseline);
        fo.insert("added", f.totalAdded);
        fo.insert("deleted", f.totalDeleted);

        QJsonArray chArr;
        for (const FileDelta &d : f.changes) {
            QJsonObject co;
            co.insert("p", d.relPath);
            co.insert("b", d.beforeHash);
            co.insert("a", d.afterHash);
            co.insert("s", d.status);
            co.insert("add", d.added);
            co.insert("del", d.deleted);
            chArr.append(co);
        }
        fo.insert("changes", chArr);

        QJsonObject snapObj;
        for (auto it = f.snapshot.constBegin(); it != f.snapshot.constEnd(); ++it)
            snapObj.insert(it.key(), it.value());
        fo.insert("snapshot", snapObj);
        framesArr.append(fo);
    }
    root.insert("frames", framesArr);

    QSaveFile sf(m_storageDir + "/tape.json");
    sf.setDirectWriteFallback(false);
    if (!sf.open(QIODevice::WriteOnly))
        return false;
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    return sf.write(payload) == payload.size() && sf.commit();
}

bool TapeStore::loadFromDisk() {
    QFile f(m_storageDir + "/tape.json");
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    const QJsonArray framesArr = root.value("frames").toArray();
    if (framesArr.isEmpty())
        return false;

    m_frames.clear();
    m_frames.reserve(framesArr.size());
    for (const QJsonValue &v : framesArr) {
        const QJsonObject fo = v.toObject();
        TapeFrame frame;
        frame.id = fo.value("id").toInt();
        frame.timestampMs = fo.value("ts").toVariant().toLongLong();
        frame.actor = fo.value("actor").toString();
        frame.actorKind = fo.value("actorKind").toString();
        frame.label = fo.value("label").toString();
        frame.aiSummary = fo.value("aiSummary").toString();
        frame.isBaseline = fo.value("baseline").toBool();
        frame.totalAdded = fo.value("added").toInt();
        frame.totalDeleted = fo.value("deleted").toInt();

        for (const QJsonValue &cv : fo.value("changes").toArray()) {
            const QJsonObject co = cv.toObject();
            FileDelta d;
            d.relPath = co.value("p").toString();
            d.beforeHash = co.value("b").toString();
            d.afterHash = co.value("a").toString();
            d.status = co.value("s").toString();
            d.added = co.value("add").toInt();
            d.deleted = co.value("del").toInt();
            frame.changes.append(d);
        }

        const QJsonObject snapObj = fo.value("snapshot").toObject();
        for (auto it = snapObj.constBegin(); it != snapObj.constEnd(); ++it)
            frame.snapshot.insert(it.key(), it.value().toString());
        m_frames.append(frame);
    }
    return !m_frames.isEmpty();
}

} // namespace Spool
