#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QString>

namespace Spool {

// Optional local-only Ollama summarizer (127.0.0.1:11434 by default).
// Never calls any cloud API; if Ollama is not running or has no local models,
// fails fast and lets the caller display its deterministic structural summary.
class AiSummarizer : public QObject {
    Q_OBJECT

public:
    explicit AiSummarizer(QObject *parent = nullptr, const QString &endpoint = {});

    void summarizeDiff(const QString &repoName, const QString &actor, const QString &unifiedDiff,
                       const QString &fallbackSummary);
    void cancel();
    bool busy() const { return m_busy; }

    static QString pickBestModel(const QStringList &availableModels);

signals:
    void finished(const QString &summary, const QString &modelUsed, bool usedAi);
    void busyChanged();

private:
    void requestGenerate(const QString &model, const QString &repoName, const QString &actor,
                         const QString &unifiedDiff, const QString &fallbackSummary);

    QString m_endpoint;
    QNetworkAccessManager m_net;
    bool m_busy = false;
    int m_requestToken = 0;
};

} // namespace Spool
