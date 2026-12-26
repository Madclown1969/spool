#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVector>
#include <memory>

#include "ai_summarizer.h"
#include "diff_engine.h"
#include "filepicker.h"
#include "hypr_watcher.h"
#include "inotify_watcher.h"
#include "tape_store.h"

class Backend : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList repos READ repos NOTIFY reposChanged)
    Q_PROPERTY(int currentRepoIndex READ currentRepoIndex NOTIFY currentRepoChanged)
    Q_PROPERTY(QString currentRepoName READ currentRepoName NOTIFY currentRepoChanged)
    Q_PROPERTY(QString currentRepoPath READ currentRepoPath NOTIFY currentRepoChanged)
    Q_PROPERTY(QString currentRepoBranch READ currentRepoBranch NOTIFY currentRepoChanged)
    Q_PROPERTY(QString currentRepoActor READ currentRepoActor NOTIFY currentRepoChanged)
    Q_PROPERTY(QString currentRepoActorKind READ currentRepoActorKind NOTIFY currentRepoChanged)
    Q_PROPERTY(QString currentRepoWorkspace READ currentRepoWorkspace NOTIFY currentRepoChanged)
    Q_PROPERTY(QString currentRepoWindowAddress READ currentRepoWindowAddress NOTIFY currentRepoChanged)
    Q_PROPERTY(bool hyprlandAvailable READ hyprlandAvailable CONSTANT)

    Q_PROPERTY(QVariantList frames READ frames NOTIFY framesChanged)
    Q_PROPERTY(int frameCount READ frameCount NOTIFY framesChanged)
    Q_PROPERTY(int currentFrameIndex READ currentFrameIndex NOTIFY selectionChanged)
    Q_PROPERTY(int currentFrameId READ currentFrameId NOTIFY selectionChanged)
    Q_PROPERTY(QString currentFrameActor READ currentFrameActor NOTIFY selectionChanged)
    Q_PROPERTY(QString currentFrameActorKind READ currentFrameActorKind NOTIFY selectionChanged)
    Q_PROPERTY(QString currentFrameLabel READ currentFrameLabel NOTIFY selectionChanged)
    Q_PROPERTY(qint64 currentFrameTimestamp READ currentFrameTimestamp NOTIFY selectionChanged)
    Q_PROPERTY(int currentFrameAdded READ currentFrameAdded NOTIFY diffChanged)
    Q_PROPERTY(int currentFrameDeleted READ currentFrameDeleted NOTIFY diffChanged)
    Q_PROPERTY(bool currentFrameIsBaseline READ currentFrameIsBaseline NOTIFY selectionChanged)

    Q_PROPERTY(int markFrameIndex READ markFrameIndex NOTIFY selectionChanged)
    Q_PROPERTY(bool comparingRange READ comparingRange NOTIFY selectionChanged)
    Q_PROPERTY(int markFrameId READ markFrameId NOTIFY selectionChanged)

    Q_PROPERTY(QVariantList changedFiles READ changedFiles NOTIFY diffChanged)
    Q_PROPERTY(int currentFileIndex READ currentFileIndex NOTIFY diffChanged)
    Q_PROPERTY(QString currentFilePath READ currentFilePath NOTIFY diffChanged)
    Q_PROPERTY(QString currentFileStatus READ currentFileStatus NOTIFY diffChanged)
    Q_PROPERTY(int currentFileAdded READ currentFileAdded NOTIFY diffChanged)
    Q_PROPERTY(int currentFileDeleted READ currentFileDeleted NOTIFY diffChanged)
    Q_PROPERTY(int currentFileTouches READ currentFileTouches NOTIFY diffChanged)

    Q_PROPERTY(QVariantList diffLines READ diffLines NOTIFY diffChanged)
    Q_PROPERTY(int hunkCount READ hunkCount NOTIFY diffChanged)
    Q_PROPERTY(int currentHunkIndex READ currentHunkIndex NOTIFY hunkChanged)
    Q_PROPERTY(int currentHunkRow READ currentHunkRow NOTIFY hunkChanged)

    Q_PROPERTY(bool followLive READ followLive NOTIFY modeChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY modeChanged)
    Q_PROPERTY(bool fullContext READ fullContext NOTIFY modeChanged)
    Q_PROPERTY(bool canUndoRewind READ canUndoRewind NOTIFY undoChanged)

    Q_PROPERTY(QString summaryText READ summaryText NOTIFY summaryChanged)
    Q_PROPERTY(QString summaryModel READ summaryModel NOTIFY summaryChanged)
    Q_PROPERTY(bool summaryUsedAi READ summaryUsedAi NOTIFY summaryChanged)
    Q_PROPERTY(bool summaryBusy READ summaryBusy NOTIFY summaryChanged)

    Q_PROPERTY(QString statusNotice READ statusNotice NOTIFY noticeChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY noticeChanged)
    Q_PROPERTY(QString monoFontFamily READ monoFontFamily CONSTANT)

public:
    explicit Backend(QObject *parent = nullptr, const QString &stateRoot = {}, bool enableHyprland = true,
                     FilePicker *picker = nullptr, const QString &ollamaEndpoint = {});
    ~Backend() override = default;

    // Adds a directory to watch & record. Returns its repo index or -1.
    Q_INVOKABLE int addRepo(const QString &dirPath, const QString &workspaceName = {},
                            const QString &actorName = {}, const QString &actorKind = {},
                            const QString &windowAddress = {}, bool selectNow = true);
    Q_INVOKABLE void pickRepoFolder();
    Q_INVOKABLE void selectRepo(int index);
    Q_INVOKABLE void nextRepo();

    Q_INVOKABLE void selectFrame(int index);
    Q_INVOKABLE void stepFrame(int delta);
    Q_INVOKABLE void jumpFirstFrame();
    Q_INVOKABLE void jumpLatestFrame();
    Q_INVOKABLE void toggleMark();
    Q_INVOKABLE void clearMark();

    Q_INVOKABLE void selectFile(int index);
    Q_INVOKABLE void stepFile(int delta);
    Q_INVOKABLE void stepHunk(int delta);

    Q_INVOKABLE void toggleFollow();
    Q_INVOKABLE void togglePause();
    Q_INVOKABLE void toggleFullContext();
    Q_INVOKABLE void jumpToHyprlandWindow();
    Q_INVOKABLE void requestSummary();
    Q_INVOKABLE void clearSummary();
    Q_INVOKABLE void clearNotice();

    // Surgical rewind operations (all atomic via QSaveFile and undoable).
    Q_INVOKABLE bool rewindCurrentFile();
    Q_INVOKABLE bool rewindCurrentHunk();
    Q_INVOKABLE bool undoLastRewind();
    Q_INVOKABLE void captureNow();

    // Called when the Omarchy language changes so any cached status text
    // re-renders in the new language.
    void retranslate();

    QVariantList repos() const;
    int currentRepoIndex() const { return m_currentRepo; }
    QString currentRepoName() const;
    QString currentRepoPath() const;
    QString currentRepoBranch() const;
    QString currentRepoActor() const;
    QString currentRepoActorKind() const;
    QString currentRepoWorkspace() const;
    QString currentRepoWindowAddress() const;
    bool hyprlandAvailable() const { return m_hyprWatcher && m_hyprWatcher->hyprlandAvailable(); }

    QVariantList frames() const;
    int frameCount() const;
    int currentFrameIndex() const { return m_currentFrame; }
    int currentFrameId() const;
    QString currentFrameActor() const;
    QString currentFrameActorKind() const;
    QString currentFrameLabel() const;
    qint64 currentFrameTimestamp() const;
    int currentFrameAdded() const;
    int currentFrameDeleted() const;
    bool currentFrameIsBaseline() const;

    int markFrameIndex() const { return m_markFrame; }
    bool comparingRange() const { return m_markFrame >= 0 && m_markFrame != m_currentFrame; }
    int markFrameId() const;

    QVariantList changedFiles() const;
    int currentFileIndex() const { return m_currentFile; }
    QString currentFilePath() const;
    QString currentFileStatus() const;
    int currentFileAdded() const;
    int currentFileDeleted() const;
    int currentFileTouches() const;

    QVariantList diffLines() const { return m_cachedDiffLines; }
    int hunkCount() const { return m_cachedDiff.hunks.size(); }
    int currentHunkIndex() const { return m_currentHunk; }
    int currentHunkRow() const;

    bool followLive() const { return m_followLive; }
    bool paused() const { return m_paused; }
    bool fullContext() const { return m_fullContext; }
    bool canUndoRewind() const { return !m_undoStack.isEmpty(); }

    QString summaryText() const { return m_summaryText; }
    QString summaryModel() const { return m_summaryModel; }
    bool summaryUsedAi() const { return m_summaryUsedAi; }
    bool summaryBusy() const { return m_summarizer.busy(); }

    QString statusNotice() const { return m_statusNotice; }
    bool statusIsError() const { return m_statusIsError; }
    QString monoFontFamily() const { return m_monoFontFamily; }

    // Exposed for tests that verify live file capture directly.
    Spool::TapeStore *currentStore();
    const Spool::TapeStore *currentStore() const;

signals:
    void reposChanged();
    void currentRepoChanged();
    void framesChanged();
    void selectionChanged();
    void diffChanged();
    void hunkChanged();
    void modeChanged();
    void undoChanged();
    void summaryChanged();
    void noticeChanged();

private slots:
    void onFilesChanged(const QString &repoPath, const QStringList &relPaths);
    void onWorkspacesChanged(const QVector<Spool::DiscoveredWorkspace> &workspaces);

private:
    struct RepoEntry {
        std::unique_ptr<Spool::TapeStore> store;
        QString workspaceName;
        QString actorName;
        QString actorKind;
        QString windowAddress;
        bool hyprDiscovered = false;
        qint64 lastPulseMs = 0;
    };

    struct UndoRewindEntry {
        QString repoPath;
        QString relPath;
        int preRewindFrameId = -1;
    };

    enum class NoticeKind {
        None,
        RewoundFile,
        RewoundHunk,
        UndidRewind,
        NothingToRewind,
        WatchLimit,
        ManualSnapshot,
        NoChangesToCapture,
        ErrorText,
    };

    void rebuildDiff(const QString &preferredFilePath = {});
    void rangeBounds(int *fromIdx, int *toIdx) const;
    int findRepoIndexByPath(const QString &repoPath) const;
    void setNotice(NoticeKind kind, const QString &arg1 = {}, const QString &arg2 = {}, bool isError = false);
    void refreshNoticeText();

    QString m_stateRoot;
    QString m_monoFontFamily;
    std::vector<RepoEntry> m_repos;
    int m_currentRepo = -1;
    int m_currentFrame = -1;
    int m_markFrame = -1;
    int m_currentFile = -1;
    int m_currentHunk = 0;

    QVector<Spool::FileDelta> m_cachedDeltas;
    Spool::DiffResult m_cachedDiff;
    QVariantList m_cachedDiffLines;

    bool m_followLive = true;
    bool m_paused = false;
    bool m_fullContext = false;

    QVector<UndoRewindEntry> m_undoStack;

    QString m_summaryText;
    QString m_summaryModel;
    bool m_summaryUsedAi = false;

    NoticeKind m_noticeKind = NoticeKind::None;
    QString m_noticeArg1;
    QString m_noticeArg2;
    QString m_statusNotice;
    bool m_statusIsError = false;

    Spool::InotifyWatcher m_inotify;
    std::unique_ptr<Spool::HyprWatcher> m_hyprWatcher;
    FilePicker *m_picker = nullptr;
    Spool::AiSummarizer m_summarizer;
};
