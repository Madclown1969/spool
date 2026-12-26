#pragma once

#include <QObject>
#include <QString>

// Abstract directory picker so Backend uses xdg-desktop-portal in production
// and tests can inject a deterministic fake without touching D-Bus.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    ~FilePicker() override = default;

    virtual void pickDirectory(const QString &title) = 0;

signals:
    void directoryPicked(const QString &path);
    void failed(const QString &message);
};
