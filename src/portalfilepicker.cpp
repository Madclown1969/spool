#include "portalfilepicker.h"

#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QRandomGenerator>
#include <QUrl>

namespace {
constexpr const char *kPortalService = "org.freedesktop.portal.Desktop";
constexpr const char *kPortalPath = "/org/freedesktop/portal/desktop";
constexpr const char *kFileChooserIface = "org.freedesktop.portal.FileChooser";
constexpr const char *kRequestIface = "org.freedesktop.portal.Request";
} // namespace

PortalFilePicker::PortalFilePicker(QObject *parent)
    : FilePicker(parent),
      m_watcher(kPortalService, QDBusConnection::sessionBus(), QDBusServiceWatcher::WatchForOwnerChange, this) {
    connect(&m_watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, [this](const QString &, const QString &, const QString &) {
        if (!m_requestPath.isEmpty()) {
            cleanupRequest();
            emit failed(QStringLiteral("Desktop file portal restarted"));
        }
    });
}

PortalFilePicker::~PortalFilePicker() {
    cleanupRequest();
}

void PortalFilePicker::cleanupRequest() {
    if (m_requestPath.isEmpty())
        return;
    QDBusConnection::sessionBus().disconnect(kPortalService, m_requestPath, kRequestIface, "Response", this,
                                             SLOT(onPortalResponse(uint, QVariantMap)));
    m_requestPath.clear();
}

void PortalFilePicker::pickDirectory(const QString &title) {
    cleanupRequest();

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        emit failed(QStringLiteral("Session D-Bus is unavailable"));
        return;
    }

    const QString token = QString("spool_%1").arg(QRandomGenerator::global()->generate());
    QVariantMap options;
    options.insert("handle_token", token);
    options.insert("directory", true);
    options.insert("modal", true);

    // Pre-subscribe to the expected request object path so fast responses are
    // never missed due to a race between OpenFile returning and Response firing.
    QString sender = bus.baseService();
    if (sender.startsWith(':'))
        sender.remove(0, 1);
    sender.replace('.', '_');
    m_requestPath = QString("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
    bus.connect(kPortalService, m_requestPath, kRequestIface, "Response", this,
                SLOT(onPortalResponse(uint, QVariantMap)));

    QDBusMessage call = QDBusMessage::createMethodCall(kPortalService, kPortalPath, kFileChooserIface, "OpenFile");
    call << QString() << title << options;

    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        watcher->deleteLater();
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        if (reply.isError()) {
            cleanupRequest();
            emit failed(reply.error().message());
            return;
        }
        const QString actualPath = reply.value().path();
        if (!actualPath.isEmpty() && actualPath != m_requestPath) {
            QDBusConnection bus = QDBusConnection::sessionBus();
            bus.disconnect(kPortalService, m_requestPath, kRequestIface, "Response", this,
                           SLOT(onPortalResponse(uint, QVariantMap)));
            m_requestPath = actualPath;
            bus.connect(kPortalService, m_requestPath, kRequestIface, "Response", this,
                        SLOT(onPortalResponse(uint, QVariantMap)));
        }
    });
}

void PortalFilePicker::onPortalResponse(uint response, const QVariantMap &results) {
    cleanupRequest();
    if (response != 0)
        return; // Cancelled by user.
    const QStringList uris = results.value("uris").toStringList();
    if (uris.isEmpty())
        return;
    const QString path = QUrl(uris.first()).toLocalFile();
    if (!path.isEmpty())
        emit directoryPicked(path);
}
