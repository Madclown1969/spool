#pragma once

#include "filepicker.h"

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QDBusServiceWatcher>
#include <QVariantMap>

// Native directory chooser via org.freedesktop.portal.FileChooser over D-Bus.
// Pattern adapted from Omacut (MIT, David Heinemeier Hansson), handling portal
// replacement or disappearance mid-dialog cleanly.
class PortalFilePicker : public FilePicker {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr);
    ~PortalFilePicker() override;

    void pickDirectory(const QString &title) override;

private slots:
    void onPortalResponse(uint response, const QVariantMap &results);

private:
    void cleanupRequest();

    QDBusServiceWatcher m_watcher;
    QString m_requestPath;
};
