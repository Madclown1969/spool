#include "ai_summarizer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace Spool {

namespace {

QString resolveLocalEndpoint(const QString &explicitEndpoint) {
    if (!explicitEndpoint.isEmpty())
        return explicitEndpoint;
    const QString env = qEnvironmentVariable("OLLAMA_HOST");
    if (!env.isEmpty()) {
        // Strictly restrict to loopback so Spool stays local-first.
        QUrl u = env.startsWith("http") ? QUrl(env) : QUrl("http://" + env);
        if (u.host() == "127.0.0.1" || u.host() == "localhost" || u.host() == "::1")
            return u.toString();
    }
    return QStringLiteral("http://127.0.0.1:11434");
}

} // namespace

AiSummarizer::AiSummarizer(QObject *parent, const QString &endpoint)
    : QObject(parent), m_endpoint(resolveLocalEndpoint(endpoint)) {}

QString AiSummarizer::pickBestModel(const QStringList &availableModels) {
    if (availableModels.isEmpty())
        return {};
    const QString forced = qEnvironmentVariable("SPOOL_OLLAMA_MODEL");
    if (!forced.isEmpty() && availableModels.contains(forced))
        return forced;

    // Prefer fast local instruct/coder models first for snappy timeline labels.
    static const QStringList preferred{
        "qwen2.5-coder", "qwen3", "qwen2.5", "qwen", "llama3.2", "llama3.1",
        "gemma3",        "gemma", "mistral", "phi",  "deepseek",
    };
    for (const QString &prefix : preferred) {
        for (const QString &m : availableModels) {
            if (m.toLower().contains(prefix) && !m.toLower().contains("embed"))
                return m;
        }
    }
    for (const QString &m : availableModels) {
        if (!m.toLower().contains("embed"))
            return m;
    }
    return {};
}

void AiSummarizer::cancel() {
    ++m_requestToken;
    if (m_busy) {
        m_busy = false;
        emit busyChanged();
    }
}

void AiSummarizer::summarizeDiff(const QString &repoName, const QString &actor, const QString &unifiedDiff,
                                 const QString &fallbackSummary) {
    const int token = ++m_requestToken;
    if (!m_busy) {
        m_busy = true;
        emit busyChanged();
    }

    QNetworkRequest req(QUrl(m_endpoint + "/api/tags"));
    req.setTransferTimeout(1500);
    QNetworkReply *reply = m_net.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, token, repoName, actor, unifiedDiff, fallbackSummary] {
        reply->deleteLater();
        if (token != m_requestToken)
            return;
        if (reply->error() != QNetworkReply::NoError) {
            m_busy = false;
            emit busyChanged();
            emit finished(fallbackSummary, QString(), false);
            return;
        }
        const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
        QStringList models;
        for (const QJsonValue &v : root.value("models").toArray()) {
            const QString name = v.toObject().value("name").toString();
            if (!name.isEmpty())
                models.append(name);
        }
        const QString model = pickBestModel(models);
        if (model.isEmpty()) {
            m_busy = false;
            emit busyChanged();
            emit finished(fallbackSummary, QString(), false);
            return;
        }
        requestGenerate(model, repoName, actor, unifiedDiff, fallbackSummary);
    });
}

void AiSummarizer::requestGenerate(const QString &model, const QString &repoName, const QString &actor,
                                   const QString &unifiedDiff, const QString &fallbackSummary) {
    const int token = m_requestToken;
    const QString clipped = unifiedDiff.size() > 6000 ? unifiedDiff.left(6000) + "\n... (truncated)" : unifiedDiff;
    const QString prompt =
        QString("You are summarizing a live code edit in repository '%1' (actor: %2).\n"
                "Write ONE crisp engineering sentence (max 24 words) explaining what changed and flag any obvious bug "
                "or deleted safeguard. No markdown, no quotes, no preamble.\n\n%3")
            .arg(repoName, actor, clipped);

    QJsonObject body;
    body.insert("model", model);
    body.insert("prompt", prompt);
    body.insert("stream", false);
    QJsonObject opts;
    opts.insert("temperature", 0.1);
    opts.insert("num_predict", 70);
    body.insert("options", opts);

    QNetworkRequest req(QUrl(m_endpoint + "/api/generate"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setTransferTimeout(15000);

    QNetworkReply *reply = m_net.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, token, model, fallbackSummary] {
        reply->deleteLater();
        if (token != m_requestToken)
            return;
        m_busy = false;
        emit busyChanged();
        if (reply->error() != QNetworkReply::NoError) {
            emit finished(fallbackSummary, QString(), false);
            return;
        }
        const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
        QString text = root.value("response").toString().simplified();
        // Strip thinking blocks if a reasoning model emitted them inline.
        const int thinkEnd = text.indexOf("</think>");
        if (thinkEnd >= 0)
            text = text.mid(thinkEnd + 8).simplified();
        if (text.isEmpty()) {
            emit finished(fallbackSummary, QString(), false);
            return;
        }
        emit finished(text, model, true);
    });
}

} // namespace Spool
