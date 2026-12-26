#include "backend.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QVariantMap>
#include <algorithm>

#include "portalfilepicker.h"

Backend::Backend(QObject *parent, const QString &stateRoot, bool enableHyprland, FilePicker *picker,
                 const QString &ollamaEndpoint)
    : QObject(parent),
      m_stateRoot(stateRoot),
      m_monoFontFamily(QFontDatabase::systemFont(QFontDatabase::FixedFont).family()),
      m_picker(picker ? picker : new PortalFilePicker(this)),
      m_summarizer(this, ollamaEndpoint) {
    connect(&m_inotify, &Spool::InotifyWatcher::filesChanged, this, &Backend::onFilesChanged);
    connect(&m_inotify, &Spool::InotifyWatcher::watchLimitReached, this, [this](const QString &repoPath) {
        setNotice(NoticeKind::WatchLimit, QFileInfo(repoPath).fileName(), {}, true);
    });

    connect(m_picker, &FilePicker::directoryPicked, this, [this](const QString &path) {
        const QString gitRoot = Spool::HyprWatcher::findGitRoot(path);
        addRepo(gitRoot.isEmpty() ? path : gitRoot, {}, QStringLiteral("manual"), QStringLiteral("editor"), {}, true);
    });
    connect(m_picker, &FilePicker::failed, this, [this](const QString &msg) {
        setNotice(NoticeKind::ErrorText, msg, {}, true);
    });

    connect(&m_summarizer, &Spool::AiSummarizer::busyChanged, this, &Backend::summaryChanged);
    connect(&m_summarizer, &Spool::AiSummarizer::finished, this,
            [this](const QString &summary, const QString &model, bool usedAi) {
                m_summaryText = summary;
                m_summaryModel = model;
                m_summaryUsedAi = usedAi;
                if (auto *store = currentStore(); store && !comparingRange() && usedAi)
                    store->setAiSummary(m_currentFrame, summary);
                emit summaryChanged();
            });

    if (enableHyprland) {
        m_hyprWatcher = std::make_unique<Spool::HyprWatcher>(this);
        connect(m_hyprWatcher.get(), &Spool::HyprWatcher::workspacesChanged, this, &Backend::onWorkspacesChanged);
        m_hyprWatcher->start();
    }
}

int Backend::findRepoIndexByPath(const QString &repoPath) const {
    const QString canon = QFileInfo(repoPath).canonicalFilePath();
    const QString clean = canon.isEmpty() ? QDir::cleanPath(repoPath) : canon;
    for (int i = 0; i < static_cast<int>(m_repos.size()); ++i) {
        if (m_repos[i].store->repoPath() == clean)
            return i;
    }
    return -1;
}

int Backend::addRepo(const QString &dirPath, const QString &workspaceName, const QString &actorName,
                     const QString &actorKind, const QString &windowAddress, bool selectNow) {
    if (!QFileInfo(dirPath).isDir())
        return -1;

    const int existing = findRepoIndexByPath(dirPath);
    if (existing >= 0) {
        auto &entry = m_repos[existing];
        if (!workspaceName.isEmpty())
            entry.workspaceName = workspaceName;
        if (!actorName.isEmpty())
            entry.actorName = actorName;
        if (!actorKind.isEmpty())
            entry.actorKind = actorKind;
        if (!windowAddress.isEmpty())
            entry.windowAddress = windowAddress;
        emit reposChanged();
        if (existing == m_currentRepo)
            emit currentRepoChanged();
        if (selectNow && existing != m_currentRepo)
            selectRepo(existing);
        return existing;
    }

    auto store = std::make_unique<Spool::TapeStore>(dirPath, m_stateRoot);
    store->initialize();
    const QString repoPath = store->repoPath();

    RepoEntry entry;
    QString inferredActor = actorName;
    QString inferredKind = actorKind;
    if (inferredActor.isEmpty()) {
        // When opened without Hyprland metadata, reflect the latest recorded actor.
        for (int i = static_cast<int>(store->frames().size()) - 1; i >= 0; --i) {
            const auto &f = store->frames()[i];
            if (!f.isBaseline && f.actor != "rewind" && !f.actor.isEmpty()) {
                inferredActor = f.actor;
                inferredKind = f.actorKind;
                break;
            }
        }
    }
    entry.store = std::move(store);
    entry.workspaceName = workspaceName;
    entry.actorName = inferredActor.isEmpty() ? QStringLiteral("editor") : inferredActor;
    entry.actorKind = inferredKind.isEmpty() ? QStringLiteral("editor") : inferredKind;
    entry.windowAddress = windowAddress;
    entry.hyprDiscovered = !windowAddress.isEmpty();

    m_repos.push_back(std::move(entry));
    const int newIdx = static_cast<int>(m_repos.size()) - 1;
    m_inotify.watchRoot(repoPath);

    emit reposChanged();
    if (selectNow || m_currentRepo < 0)
        selectRepo(newIdx);
    return newIdx;
}

void Backend::pickRepoFolder() {
    if (m_picker)
        m_picker->pickDirectory(tr("Watch repository folder"));
}

void Backend::selectRepo(int index) {
    if (index < 0 || index >= static_cast<int>(m_repos.size()))
        return;
    m_currentRepo = index;
    m_markFrame = -1;
    m_summarizer.cancel();
    m_summaryText.clear();
    m_summaryModel.clear();
    m_summaryUsedAi = false;

    const auto *store = currentStore();
    m_currentFrame = (store && !store->frames().isEmpty()) ? static_cast<int>(store->frames().size()) - 1 : -1;
    if (store && m_currentFrame >= 0) {
        const auto *f = store->frameByIndex(m_currentFrame);
        if (f && !f->aiSummary.isEmpty()) {
            m_summaryText = f->aiSummary;
            m_summaryUsedAi = true;
        }
    }

    emit currentRepoChanged();
    emit framesChanged();
    emit selectionChanged();
    emit summaryChanged();
    rebuildDiff();
}

void Backend::nextRepo() {
    if (m_repos.size() <= 1)
        return;
    selectRepo((m_currentRepo + 1) % static_cast<int>(m_repos.size()));
}

void Backend::selectFrame(int index) {
    const auto *store = currentStore();
    if (!store || store->frames().isEmpty())
        return;
    const int clamped = std::clamp(index, 0, static_cast<int>(store->frames().size()) - 1);
    if (clamped == m_currentFrame)
        return;
    const QString prevFile = currentFilePath();
    m_currentFrame = clamped;
    if (m_currentFrame < static_cast<int>(store->frames().size()) - 1 && m_followLive) {
        m_followLive = false;
        emit modeChanged();
    }
    m_summarizer.cancel();
    const auto *f = store->frameByIndex(m_currentFrame);
    if (f && !comparingRange() && !f->aiSummary.isEmpty()) {
        m_summaryText = f->aiSummary;
        m_summaryUsedAi = true;
    } else {
        m_summaryText.clear();
        m_summaryModel.clear();
        m_summaryUsedAi = false;
    }
    emit selectionChanged();
    emit summaryChanged();
    rebuildDiff(prevFile);
}

void Backend::stepFrame(int delta) {
    if (m_currentFrame < 0)
        return;
    selectFrame(m_currentFrame + delta);
}

void Backend::jumpFirstFrame() {
    selectFrame(0);
}

void Backend::jumpLatestFrame() {
    const auto *store = currentStore();
    if (!store || store->frames().isEmpty())
        return;
    selectFrame(static_cast<int>(store->frames().size()) - 1);
}

void Backend::toggleMark() {
    if (m_currentFrame < 0)
        return;
    if (m_markFrame == m_currentFrame || m_markFrame >= 0) {
        m_markFrame = (m_markFrame == m_currentFrame) ? -1 : m_currentFrame;
    } else {
        m_markFrame = m_currentFrame;
    }
    const QString prevFile = currentFilePath();
    m_summaryText.clear();
    m_summaryModel.clear();
    m_summaryUsedAi = false;
    emit selectionChanged();
    emit summaryChanged();
    rebuildDiff(prevFile);
}

void Backend::clearMark() {
    if (m_markFrame < 0)
        return;
    const QString prevFile = currentFilePath();
    m_markFrame = -1;
    emit selectionChanged();
    rebuildDiff(prevFile);
}

void Backend::selectFile(int index) {
    if (index < 0 || index >= m_cachedDeltas.size() || index == m_currentFile)
        return;
    m_currentFile = index;
    m_currentHunk = 0;

    int fromIdx = 0, toIdx = 0;
    rangeBounds(&fromIdx, &toIdx);
    const auto *store = currentStore();
    m_cachedDiff = store ? store->diffForFile(fromIdx, toIdx, m_cachedDeltas[m_currentFile].relPath,
                                              m_fullContext ? -1 : 3)
                         : Spool::DiffResult{};
    m_cachedDiffLines = Spool::DiffEngine::toVariantList(m_cachedDiff);
    emit diffChanged();
    emit hunkChanged();
}

void Backend::stepFile(int delta) {
    if (m_cachedDeltas.isEmpty())
        return;
    const int next = std::clamp(m_currentFile + delta, 0, static_cast<int>(m_cachedDeltas.size()) - 1);
    selectFile(next);
}

void Backend::stepHunk(int delta) {
    if (m_cachedDiff.hunks.isEmpty())
        return;
    const int count = m_cachedDiff.hunks.size();
    m_currentHunk = (m_currentHunk + delta % count + count) % count;
    emit hunkChanged();
}

void Backend::toggleFollow() {
    m_followLive = !m_followLive;
    emit modeChanged();
    if (m_followLive)
        jumpLatestFrame();
}

void Backend::togglePause() {
    m_paused = !m_paused;
    emit modeChanged();
}

void Backend::toggleFullContext() {
    m_fullContext = !m_fullContext;
    emit modeChanged();
    rebuildDiff(currentFilePath());
}

void Backend::jumpToHyprlandWindow() {
    if (!m_hyprWatcher)
        return;
    const QString addr = currentRepoWindowAddress();
    if (!addr.isEmpty())
        m_hyprWatcher->focusWindow(addr);
}

void Backend::requestSummary() {
    const auto *store = currentStore();
    if (!store || m_currentFrame < 0)
        return;

    int fromIdx = 0, toIdx = 0;
    rangeBounds(&fromIdx, &toIdx);
    const QString fallback = store->structuralSummary(fromIdx, toIdx);

    QString combinedPatch;
    for (const Spool::FileDelta &d : m_cachedDeltas) {
        const Spool::DiffResult diff = store->diffForFile(fromIdx, toIdx, d.relPath, 2);
        combinedPatch += Spool::DiffEngine::formatUnified(d.relPath, diff) + "\n";
        if (combinedPatch.size() > 6400)
            break;
    }

    if (combinedPatch.trimmed().isEmpty()) {
        m_summaryText = fallback;
        m_summaryModel.clear();
        m_summaryUsedAi = false;
        emit summaryChanged();
        return;
    }

    m_summarizer.summarizeDiff(store->repoName(), currentFrameActor(), combinedPatch, fallback);
}

void Backend::clearSummary() {
    m_summarizer.cancel();
    if (!m_summaryText.isEmpty() || !m_summaryModel.isEmpty()) {
        m_summaryText.clear();
        m_summaryModel.clear();
        m_summaryUsedAi = false;
        emit summaryChanged();
    }
}

void Backend::clearNotice() {
    if (m_noticeKind == NoticeKind::None)
        return;
    m_noticeKind = NoticeKind::None;
    m_noticeArg1.clear();
    m_noticeArg2.clear();
    m_statusNotice.clear();
    m_statusIsError = false;
    emit noticeChanged();
}

bool Backend::rewindCurrentFile() {
    auto *store = currentStore();
    const QString rel = currentFilePath();
    if (!store || m_currentFrame < 0 || rel.isEmpty()) {
        setNotice(NoticeKind::NothingToRewind);
        return false;
    }

    // Determine which frame we are rewinding TO:
    // - If comparing A <-> B, rewind to the earlier mark/frame.
    // - If inspecting a single live frame, rewind to its state BEFORE that
    //   frame (i.e. undo that frame's edit), or if inspecting an older frame,
    //   restore the file to that older frame's snapshot!
    const int latestIdx = static_cast<int>(store->frames().size()) - 1;
    int targetIdx = m_currentFrame;
    if (comparingRange()) {
        targetIdx = std::min(m_markFrame, m_currentFrame);
    } else if (m_currentFrame == latestIdx && m_currentFrame > 0) {
        targetIdx = m_currentFrame - 1;
    }

    const int preRewindFrameId = store->frames().last().id;
    const QString absPath = store->repoPath() + "/" + rel;
    m_inotify.suppressPath(absPath, 800);

    QString err;
    int newFrameId = -1;
    if (!store->rewindFile(targetIdx, rel, &err, &newFrameId)) {
        setNotice(NoticeKind::ErrorText, err, {}, true);
        return false;
    }

    if (newFrameId < 0) {
        setNotice(NoticeKind::NothingToRewind);
        return false;
    }

    m_undoStack.append({store->repoPath(), rel, preRewindFrameId});
    emit undoChanged();

    m_markFrame = -1;
    m_currentFrame = static_cast<int>(store->frames().size()) - 1;
    emit framesChanged();
    emit selectionChanged();
    rebuildDiff(rel);

    const int targetId = store->frameByIndex(targetIdx) ? store->frameByIndex(targetIdx)->id : targetIdx;
    setNotice(NoticeKind::RewoundFile, QFileInfo(rel).fileName(), QString::number(targetId));
    return true;
}

bool Backend::rewindCurrentHunk() {
    auto *store = currentStore();
    const QString rel = currentFilePath();
    if (!store || m_currentFrame < 0 || rel.isEmpty() || m_cachedDiff.hunks.isEmpty()) {
        setNotice(NoticeKind::NothingToRewind);
        return false;
    }

    int fromIdx = 0, toIdx = 0;
    rangeBounds(&fromIdx, &toIdx);
    const int preRewindFrameId = store->frames().last().id;
    const QString absPath = store->repoPath() + "/" + rel;
    m_inotify.suppressPath(absPath, 800);

    QString err;
    int newFrameId = -1;
    if (!store->rewindHunk(fromIdx, toIdx, rel, m_currentHunk, &err, &newFrameId)) {
        setNotice(NoticeKind::ErrorText, err, {}, true);
        return false;
    }

    if (newFrameId < 0) {
        setNotice(NoticeKind::NothingToRewind);
        return false;
    }

    m_undoStack.append({store->repoPath(), rel, preRewindFrameId});
    emit undoChanged();

    m_markFrame = -1;
    m_currentFrame = static_cast<int>(store->frames().size()) - 1;
    emit framesChanged();
    emit selectionChanged();
    rebuildDiff(rel);
    setNotice(NoticeKind::RewoundHunk, QString::number(m_currentHunk + 1), QFileInfo(rel).fileName());
    return true;
}

bool Backend::undoLastRewind() {
    if (m_undoStack.isEmpty())
        return false;
    const UndoRewindEntry entry = m_undoStack.takeLast();
    emit undoChanged();

    const int repoIdx = findRepoIndexByPath(entry.repoPath);
    if (repoIdx < 0)
        return false;
    if (repoIdx != m_currentRepo)
        selectRepo(repoIdx);

    auto *store = m_repos[repoIdx].store.get();
    const int targetIdx = store->frameIndexById(entry.preRewindFrameId);
    if (targetIdx < 0)
        return false;

    const QString absPath = store->repoPath() + "/" + entry.relPath;
    m_inotify.suppressPath(absPath, 800);

    QString err;
    int newFrameId = -1;
    if (!store->rewindFile(targetIdx, entry.relPath, &err, &newFrameId)) {
        setNotice(NoticeKind::ErrorText, err, {}, true);
        return false;
    }

    m_markFrame = -1;
    m_currentFrame = static_cast<int>(store->frames().size()) - 1;
    emit framesChanged();
    emit selectionChanged();
    rebuildDiff(entry.relPath);
    setNotice(NoticeKind::UndidRewind, QFileInfo(entry.relPath).fileName());
    return true;
}

void Backend::captureNow() {
    auto *store = currentStore();
    if (!store)
        return;
    const int id = store->captureWorkingTree(currentRepoActor(), currentRepoActorKind());
    if (id < 0) {
        setNotice(NoticeKind::NoChangesToCapture);
        return;
    }
    m_repos[m_currentRepo].lastPulseMs = QDateTime::currentMSecsSinceEpoch();
    m_currentFrame = static_cast<int>(store->frames().size()) - 1;
    emit reposChanged();
    emit framesChanged();
    emit selectionChanged();
    rebuildDiff(currentFilePath());
    setNotice(NoticeKind::ManualSnapshot, QString::number(id));
}

void Backend::onFilesChanged(const QString &repoPath, const QStringList &relPaths) {
    if (m_paused)
        return;
    const int idx = findRepoIndexByPath(repoPath);
    if (idx < 0)
        return;

    auto &entry = m_repos[idx];
    const int newId = entry.store->captureChanges(relPaths, entry.actorName, entry.actorKind);
    if (newId < 0)
        return;

    entry.lastPulseMs = QDateTime::currentMSecsSinceEpoch();
    emit reposChanged();

    if (idx == m_currentRepo) {
        const QString prevFile = currentFilePath();
        if (m_followLive) {
            m_markFrame = -1;
            m_currentFrame = static_cast<int>(entry.store->frames().size()) - 1;
        }
        emit framesChanged();
        emit selectionChanged();
        if (m_followLive)
            rebuildDiff(prevFile);
    }
}

void Backend::onWorkspacesChanged(const QVector<Spool::DiscoveredWorkspace> &workspaces) {
    for (const Spool::DiscoveredWorkspace &ws : workspaces) {
        const bool selectFirst = (m_currentRepo < 0);
        addRepo(ws.repoPath, ws.workspaceName, ws.actorName, ws.actorKind, ws.windowAddress, selectFirst);
    }
}

void Backend::rangeBounds(int *fromIdx, int *toIdx) const {
    if (comparingRange()) {
        *fromIdx = std::min(m_markFrame, m_currentFrame);
        *toIdx = std::max(m_markFrame, m_currentFrame);
    } else {
        *fromIdx = m_currentFrame;
        *toIdx = m_currentFrame;
    }
}

void Backend::rebuildDiff(const QString &preferredFilePath) {
    const auto *store = currentStore();
    if (!store || m_currentFrame < 0) {
        m_cachedDeltas.clear();
        m_cachedDiff = {};
        m_cachedDiffLines.clear();
        m_currentFile = -1;
        m_currentHunk = 0;
        emit diffChanged();
        emit hunkChanged();
        return;
    }

    int fromIdx = 0, toIdx = 0;
    rangeBounds(&fromIdx, &toIdx);
    m_cachedDeltas = store->rangeDeltas(fromIdx, toIdx);

    if (m_cachedDeltas.isEmpty()) {
        m_currentFile = -1;
        m_cachedDiff = {};
        m_cachedDiffLines.clear();
        m_currentHunk = 0;
        emit diffChanged();
        emit hunkChanged();
        return;
    }

    int targetFile = 0;
    if (!preferredFilePath.isEmpty()) {
        for (int i = 0; i < m_cachedDeltas.size(); ++i) {
            if (m_cachedDeltas[i].relPath == preferredFilePath) {
                targetFile = i;
                break;
            }
        }
    }
    m_currentFile = targetFile;
    m_currentHunk = 0;
    m_cachedDiff =
        store->diffForFile(fromIdx, toIdx, m_cachedDeltas[m_currentFile].relPath, m_fullContext ? -1 : 3);
    m_cachedDiffLines = Spool::DiffEngine::toVariantList(m_cachedDiff);
    emit diffChanged();
    emit hunkChanged();
}

void Backend::setNotice(NoticeKind kind, const QString &arg1, const QString &arg2, bool isError) {
    m_noticeKind = kind;
    m_noticeArg1 = arg1;
    m_noticeArg2 = arg2;
    m_statusIsError = isError;
    refreshNoticeText();
}

void Backend::retranslate() {
    refreshNoticeText();
}

void Backend::refreshNoticeText() {
    switch (m_noticeKind) {
    case NoticeKind::None:
        m_statusNotice.clear();
        break;
    case NoticeKind::RewoundFile:
        m_statusNotice = tr("Rewound %1 to frame #%2 — Ctrl+Z to undo").arg(m_noticeArg1, m_noticeArg2);
        break;
    case NoticeKind::RewoundHunk:
        m_statusNotice = tr("Rewound hunk %1 in %2 — Ctrl+Z to undo").arg(m_noticeArg1, m_noticeArg2);
        break;
    case NoticeKind::UndidRewind:
        m_statusNotice = tr("Restored %1 to pre-rewind state").arg(m_noticeArg1);
        break;
    case NoticeKind::NothingToRewind:
        m_statusNotice = tr("File already matches that frame");
        break;
    case NoticeKind::WatchLimit:
        m_statusNotice = tr("inotify watch limit reached for %1").arg(m_noticeArg1);
        break;
    case NoticeKind::ManualSnapshot:
        m_statusNotice = tr("Captured snapshot #%1").arg(m_noticeArg1);
        break;
    case NoticeKind::NoChangesToCapture:
        m_statusNotice = tr("No new working-tree changes to capture");
        break;
    case NoticeKind::ErrorText:
        m_statusNotice = m_noticeArg1;
        break;
    }
    emit noticeChanged();
}

Spool::TapeStore *Backend::currentStore() {
    if (m_currentRepo < 0 || m_currentRepo >= static_cast<int>(m_repos.size()))
        return nullptr;
    return m_repos[m_currentRepo].store.get();
}

const Spool::TapeStore *Backend::currentStore() const {
    if (m_currentRepo < 0 || m_currentRepo >= static_cast<int>(m_repos.size()))
        return nullptr;
    return m_repos[m_currentRepo].store.get();
}

QVariantList Backend::repos() const {
    QVariantList out;
    out.reserve(static_cast<int>(m_repos.size()));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (int i = 0; i < static_cast<int>(m_repos.size()); ++i) {
        const auto &r = m_repos[i];
        QVariantMap m;
        m.insert("index", i);
        m.insert("name", r.store->repoName());
        m.insert("path", r.store->repoPath());
        m.insert("branch", r.store->branch());
        m.insert("workspace", r.workspaceName);
        m.insert("actor", r.actorName);
        m.insert("actorKind", r.actorKind);
        m.insert("windowAddress", r.windowAddress);
        m.insert("frameCount", static_cast<int>(r.store->frames().size()));
        m.insert("recentPulse", (now - r.lastPulseMs) < 15000);
        out.append(m);
    }
    return out;
}

QString Backend::currentRepoName() const {
    return currentStore() ? currentStore()->repoName() : QString();
}

QString Backend::currentRepoPath() const {
    return currentStore() ? currentStore()->repoPath() : QString();
}

QString Backend::currentRepoBranch() const {
    return currentStore() ? currentStore()->branch() : QString();
}

QString Backend::currentRepoActor() const {
    return (m_currentRepo >= 0 && m_currentRepo < static_cast<int>(m_repos.size())) ? m_repos[m_currentRepo].actorName
                                                                                    : QString();
}

QString Backend::currentRepoActorKind() const {
    return (m_currentRepo >= 0 && m_currentRepo < static_cast<int>(m_repos.size())) ? m_repos[m_currentRepo].actorKind
                                                                                    : QString();
}

QString Backend::currentRepoWorkspace() const {
    return (m_currentRepo >= 0 && m_currentRepo < static_cast<int>(m_repos.size()))
               ? m_repos[m_currentRepo].workspaceName
               : QString();
}

QString Backend::currentRepoWindowAddress() const {
    return (m_currentRepo >= 0 && m_currentRepo < static_cast<int>(m_repos.size()))
               ? m_repos[m_currentRepo].windowAddress
               : QString();
}

QVariantList Backend::frames() const {
    QVariantList out;
    const auto *store = currentStore();
    if (!store)
        return out;
    const auto &list = store->frames();
    out.reserve(list.size());
    for (int i = 0; i < list.size(); ++i) {
        const auto &f = list[i];
        QVariantMap m;
        m.insert("index", i);
        m.insert("id", f.id);
        m.insert("timestamp", f.timestampMs);
        m.insert("actor", f.actor);
        m.insert("actorKind", f.actorKind);
        m.insert("label", f.label);
        m.insert("isBaseline", f.isBaseline);
        m.insert("added", f.totalAdded);
        m.insert("deleted", f.totalDeleted);
        m.insert("fileCount", static_cast<int>(f.changes.size()));
        out.append(m);
    }
    return out;
}

int Backend::frameCount() const {
    return currentStore() ? static_cast<int>(currentStore()->frames().size()) : 0;
}

int Backend::currentFrameId() const {
    const auto *store = currentStore();
    const auto *f = store ? store->frameByIndex(m_currentFrame) : nullptr;
    return f ? f->id : -1;
}

QString Backend::currentFrameActor() const {
    const auto *store = currentStore();
    const auto *f = store ? store->frameByIndex(m_currentFrame) : nullptr;
    return f ? f->actor : QString();
}

QString Backend::currentFrameActorKind() const {
    const auto *store = currentStore();
    const auto *f = store ? store->frameByIndex(m_currentFrame) : nullptr;
    return f ? f->actorKind : QString();
}

QString Backend::currentFrameLabel() const {
    const auto *store = currentStore();
    const auto *f = store ? store->frameByIndex(m_currentFrame) : nullptr;
    return f ? f->label : QString();
}

qint64 Backend::currentFrameTimestamp() const {
    const auto *store = currentStore();
    const auto *f = store ? store->frameByIndex(m_currentFrame) : nullptr;
    return f ? f->timestampMs : 0;
}

int Backend::currentFrameAdded() const {
    int total = 0;
    for (const auto &d : m_cachedDeltas)
        total += d.added;
    return total;
}

int Backend::currentFrameDeleted() const {
    int total = 0;
    for (const auto &d : m_cachedDeltas)
        total += d.deleted;
    return total;
}

bool Backend::currentFrameIsBaseline() const {
    const auto *store = currentStore();
    const auto *f = store ? store->frameByIndex(m_currentFrame) : nullptr;
    return f ? f->isBaseline : false;
}

int Backend::markFrameId() const {
    const auto *store = currentStore();
    const auto *f = store ? store->frameByIndex(m_markFrame) : nullptr;
    return f ? f->id : -1;
}

QVariantList Backend::changedFiles() const {
    QVariantList out;
    out.reserve(m_cachedDeltas.size());
    const auto *store = currentStore();
    for (int i = 0; i < m_cachedDeltas.size(); ++i) {
        const auto &d = m_cachedDeltas[i];
        QVariantMap m;
        m.insert("index", i);
        m.insert("relPath", d.relPath);
        m.insert("fileName", QFileInfo(d.relPath).fileName());
        m.insert("dirName", QFileInfo(d.relPath).path());
        m.insert("status", d.status);
        m.insert("added", d.added);
        m.insert("deleted", d.deleted);
        m.insert("touches", store ? store->recentTouches(d.relPath) : 0);
        out.append(m);
    }
    return out;
}

QString Backend::currentFilePath() const {
    if (m_currentFile < 0 || m_currentFile >= m_cachedDeltas.size())
        return {};
    return m_cachedDeltas[m_currentFile].relPath;
}

QString Backend::currentFileStatus() const {
    if (m_currentFile < 0 || m_currentFile >= m_cachedDeltas.size())
        return {};
    return m_cachedDeltas[m_currentFile].status;
}

int Backend::currentFileAdded() const {
    if (m_currentFile < 0 || m_currentFile >= m_cachedDeltas.size())
        return 0;
    return m_cachedDeltas[m_currentFile].added;
}

int Backend::currentFileDeleted() const {
    if (m_currentFile < 0 || m_currentFile >= m_cachedDeltas.size())
        return 0;
    return m_cachedDeltas[m_currentFile].deleted;
}

int Backend::currentFileTouches() const {
    const auto *store = currentStore();
    const QString rel = currentFilePath();
    return (store && !rel.isEmpty()) ? store->recentTouches(rel) : 0;
}

int Backend::currentHunkRow() const {
    if (m_currentHunk < 0 || m_currentHunk >= m_cachedDiff.hunks.size())
        return 0;
    return m_cachedDiff.hunks[m_currentHunk].firstRow;
}
