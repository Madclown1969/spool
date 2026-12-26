#pragma once

#include <QDateTime>
#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include "diff_engine.h"

namespace Spool {

struct FileDelta {
    QString relPath;
    QString beforeHash; // empty when created
    QString afterHash;  // empty when deleted
    QString status;     // "modified", "created", "deleted"
    int added = 0;
    int deleted = 0;
};

struct TapeFrame {
    int id = 0;
    qint64 timestampMs = 0;
    QString actor;     // e.g. "claude", "nvim", "git", "rewind", "manual"
    QString actorKind; // "agent", "editor", "git", "rewind", "build", "shell"
    QString label;
    QString aiSummary;
    bool isBaseline = false;
    QVector<FileDelta> changes;
    int totalAdded = 0;
    int totalDeleted = 0;
    // Full snapshot of tracked/touched files at this frame so comparing any
    // two arbitrary frames A <-> B is O(1) lookup.
    QMap<QString, QString> snapshot;
};

// Persistent content-addressed tape for a single repository directory.
// Blobs are deduplicated by SHA-256 under `<stateRoot>/<repoHash>/blobs/`, and
// the frame index is persisted atomically in `tape.json` via QSaveFile.
class TapeStore {
public:
    explicit TapeStore(const QString &repoPath, const QString &stateRoot = {});

    QString repoPath() const { return m_repoPath; }
    QString repoName() const { return m_repoName; }
    QString branch() const { return m_branch; }
    QString storageDir() const { return m_storageDir; }

    // Loads existing tape from disk (if any) and seeds baseline/working-tree
    // frames on first open so the tape is immediately useful on launch.
    void initialize(bool syncWorkingTree = true);

    // Captures a new frame for the given relative paths if any file's bytes
    // differ from the latest frame's snapshot. Returns the new frame id or -1
    // when nothing actually changed.
    int captureChanges(const QStringList &relPaths, const QString &actor, const QString &actorKind,
                       const QString &customLabel = {});

    // Scans current git dirty + untracked files and captures a frame if needed.
    int captureWorkingTree(const QString &actor, const QString &actorKind, const QString &customLabel = {});

    const QVector<TapeFrame> &frames() const { return m_frames; }
    const TapeFrame *frameByIndex(int index) const;
    int frameIndexById(int id) const;

    // Reads a stored blob as UTF-8 text (empty string if hash is empty).
    QString readBlob(const QString &hash) const;

    // Computes file deltas between frame index `fromIdx` and `toIdx`.
    // When `fromIdx == toIdx`, returns that frame's own delta against its
    // predecessor (or empty for Frame 0).
    QVector<FileDelta> rangeDeltas(int fromIdx, int toIdx) const;

    // Computes unified diff for `relPath` across `fromIdx` -> `toIdx`.
    DiffResult diffForFile(int fromIdx, int toIdx, const QString &relPath, int contextLines = 3) const;

    // Atomically rewinds `relPath` on disk to its state at `targetFrameIdx`
    // using QSaveFile (setDirectWriteFallback(false)). Records a new "rewind"
    // frame on the tape so the rewind itself is undoable.
    bool rewindFile(int targetFrameIdx, const QString &relPath, QString *errorOut = nullptr,
                    int *newFrameIdOut = nullptr);

    // Atomically reverts a single hunk from `fromIdx` -> `toIdx` on disk.
    bool rewindHunk(int fromIdx, int toIdx, const QString &relPath, int hunkIndex, QString *errorOut = nullptr,
                    int *newFrameIdOut = nullptr);

    void setAiSummary(int frameIndex, const QString &summary);

    // Counts how many times `relPath` was edited in recent frames (churn hint).
    int recentTouches(const QString &relPath, int windowFrames = 12) const;

    // Deterministic structural summary of a frame or A<->B range.
    QString structuralSummary(int fromIdx, int toIdx) const;

    static QString defaultStateRoot();
    static bool isLikelyBinary(const QByteArray &data);
    static QString readGitBranch(const QString &repoPath);

private:
    QString putBlob(const QByteArray &bytes);
    bool loadFromDisk();
    bool saveToDisk() const;
    QStringList discoverDirtyFiles() const;
    QByteArray readGitHeadFile(const QString &relPath) const;
    void seedFromGit();

    QString m_repoPath;
    QString m_repoName;
    QString m_branch;
    QString m_storageDir;
    QVector<TapeFrame> m_frames;
    mutable QHash<QString, QString> m_blobCache;
};

} // namespace Spool
