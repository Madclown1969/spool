// spool — Live edit & agent time-machine for Omarchy.

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "cli.h"
#include "hypr_watcher.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    // Headless CLI commands run without a display so agents and scripts can
    // inspect or rewind tapes even outside Wayland.
    if (Spool::isHeadlessCliCommand(argc, argv)) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        QCoreApplication cliApp(argc, argv);
        cliApp.setApplicationName("spool");
        cliApp.setApplicationVersion("0.1.0");
        return Spool::runCli(cliApp.arguments(), qEnvironmentVariable("SPOOL_STATE_DIR"));
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("spool");
    app.setApplicationVersion("0.1.0");

    // Matches the window to spool.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("spool");
    app.setWindowIcon(QIcon::fromTheme("spool", QIcon(":/spool.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    const QString stateDir = qEnvironmentVariable("SPOOL_STATE_DIR");
    const bool enableHypr = qEnvironmentVariableIsEmpty("SPOOL_NO_HYPRLAND")
                            && qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT");
    Backend backend(nullptr, stateDir, enableHypr);

    // Accept `spool [open] <path> [path2...]` so users, tests, and
    // `omarchy agent look app` can open specific repositories directly.
    const QStringList args = app.arguments();
    bool addedExplicit = false;
    for (int i = 1; i < args.size(); ++i) {
        const QString &arg = args[i];
        if (arg == "open" || arg.startsWith("--"))
            continue;
        if (QFileInfo(arg).isDir()) {
            const QString gitRoot = Spool::HyprWatcher::findGitRoot(arg);
            backend.addRepo(gitRoot.isEmpty() ? arg : gitRoot, {}, {}, {}, {}, !addedExplicit);
            addedExplicit = true;
        }
    }
    if (!addedExplicit) {
        const QString cwdRoot = Spool::HyprWatcher::findGitRoot(QDir::currentPath());
        if (!cwdRoot.isEmpty())
            backend.addRepo(cwdRoot, {}, {}, {}, {}, true);
    }

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
