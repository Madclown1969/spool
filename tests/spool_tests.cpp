#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <unistd.h>

#include "ai_summarizer.h"
#include "backend.h"
#include "cli.h"
#include "diff_engine.h"
#include "filepicker.h"
#include "hypr_watcher.h"
#include "inotify_watcher.h"
#include "tape_store.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray readAll(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

bool runGit(const QString &dir, const QStringList &args) {
    QProcess p;
    p.setWorkingDirectory(dir);
    p.start("git", args);
    return p.waitForFinished(5000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

bool initSampleGitRepo(const QString &dir) {
    if (!runGit(dir, {"init", "-q", "-b", "main"}))
        return false;
    if (!runGit(dir, {"config", "user.email", "test@example.com"}))
        return false;
    if (!runGit(dir, {"config", "user.name", "Test User"}))
        return false;
    if (!write(dir + "/src/auth.cpp",
               "bool verifyToken(const QString &token) {\n"
               "    if (token.isEmpty())\n"
               "        return false;\n"
               "    return token.startsWith(\"ok_\");\n"
               "}\n"))
        return false;
    if (!write(dir + "/README.md", "# Sample\nInitial docs.\n"))
        return false;
    if (!runGit(dir, {"add", "-A"}))
        return false;
    return runGit(dir, {"commit", "-q", "-m", "Initial commit"});
}

class FakeFilePicker : public FilePicker {
    Q_OBJECT
public:
    explicit FakeFilePicker(QObject *parent = nullptr) : FilePicker(parent) {}
    QString nextPath;
    void pickDirectory(const QString &) override {
        if (!nextPath.isEmpty())
            emit directoryPicked(nextPath);
    }
};

QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class SpoolTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void diffEngineComputesUnifiedAndInlineHighlights() {
        const QString before = "int compute(int x) {\n    return x + 1;\n}\n";
        const QString after = "int compute(int x) {\n    return x * 2;\n}\n";
        const Spool::DiffResult diff = Spool::DiffEngine::compute(before, after, 3);
        QCOMPARE(diff.added, 1);
        QCOMPARE(diff.deleted, 1);
        QCOMPARE(diff.hunks.size(), 1);

        bool sawDelHl = false, sawAddHl = false;
        for (const auto &line : diff.lines) {
            if (line.kind == Spool::DiffLine::Del && line.highlightLength > 0)
                sawDelHl = true;
            if (line.kind == Spool::DiffLine::Add && line.highlightLength > 0)
                sawAddHl = true;
        }
        QVERIFY(sawDelHl);
        QVERIFY(sawAddHl);
        QVERIFY(Spool::DiffEngine::formatUnified("calc.cpp", diff).contains("@@"));
    }

    void diffEngineRevertsSingleHunkCleanly() {
        const QString before = "line1\nline2\nline3\nline4\nline5\nline6\nline7\nline8\nline9\nline10\n";
        const QString after = "line1_mod\nline2\nline3\nline4\nline5\nline6\nline7\nline8\nline9\nline10_mod\n";
        const Spool::DiffResult diff = Spool::DiffEngine::compute(before, after, 1);
        QCOMPARE(diff.hunks.size(), 2);

        QString reverted;
        QVERIFY(Spool::DiffEngine::revertHunk(after, diff.hunks[1], &reverted));
        QVERIFY(reverted.contains("line1_mod"));
        QVERIFY(reverted.endsWith("line10\n"));
        QVERIFY(!reverted.contains("line10_mod"));
    }

    void tapeStoreCapturesScrubsComparesAndRewindsAtomically() {
        QTemporaryDir repoDir, stateDir;
        QVERIFY(initSampleGitRepo(repoDir.path()));

        Spool::TapeStore store(repoDir.path(), stateDir.path());
        store.initialize();
        QCOMPARE(store.branch(), QString("main"));
        QVERIFY(store.frames().size() >= 1);

        // Edit #1 by claude
        QVERIFY(write(repoDir.filePath("src/auth.cpp"),
                      "bool verifyToken(const QString &token) {\n"
                      "    if (token.size() < 8)\n"
                      "        return false;\n"
                      "    return token.startsWith(\"ok_\");\n"
                      "}\n"));
        const int f1 = store.captureChanges({"src/auth.cpp"}, "claude", "agent");
        QVERIFY(f1 > 0);

        // Edit #2 by claude introduces a regression
        QVERIFY(write(repoDir.filePath("src/auth.cpp"),
                      "bool verifyToken(const QString &token) {\n"
                      "    return true; // broken shortcut\n"
                      "}\n"));
        const int f2 = store.captureChanges({"src/auth.cpp"}, "claude", "agent");
        QVERIFY(f2 > f1);

        // Range A<->B between baseline and f2 shows the full net diff
        const int idx0 = 0;
        const int idx1 = store.frameIndexById(f1);
        const int idx2 = store.frameIndexById(f2);
        const auto deltas = store.rangeDeltas(idx0, idx2);
        QCOMPARE(deltas.size(), 1);
        QCOMPARE(deltas.first().relPath, QString("src/auth.cpp"));
        QVERIFY(!store.structuralSummary(idx0, idx2).isEmpty());

        // Rewind src/auth.cpp back to f1 (the good intermediate save!)
        QString err;
        int rewindId = -1;
        QVERIFY2(store.rewindFile(idx1, "src/auth.cpp", &err, &rewindId), qPrintable(err));
        QVERIFY(rewindId > f2);
        const QString diskNow = QString::fromUtf8(readAll(repoDir.filePath("src/auth.cpp")));
        QVERIFY(diskNow.contains("token.size() < 8"));
        QVERIFY(!diskNow.contains("broken shortcut"));

        // Reopen TapeStore from disk and verify full persistence
        Spool::TapeStore reloaded(repoDir.path(), stateDir.path());
        reloaded.initialize();
        QCOMPARE(reloaded.frames().size(), store.frames().size());
        QCOMPARE(reloaded.frames().last().actor, QString("rewind"));
    }

    void inotifyWatcherCapturesLiveSavesAndIgnoresSwapFiles() {
        QTemporaryDir dir;
        Spool::InotifyWatcher watcher;
        QVERIFY(watcher.watchRoot(dir.path()));
        QVERIFY(watcher.watchCount() >= 1);

        QSignalSpy spy(&watcher, &Spool::InotifyWatcher::filesChanged);
        // Editor swap files must never emit frames.
        QVERIFY(write(dir.filePath("notes.swp"), "swap"));
        QVERIFY(write(dir.filePath("real.cpp"), "int main() { return 0; }\n"));

        QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);
        const QStringList paths = spy.last().at(1).toStringList();
        QVERIFY(paths.contains("real.cpp"));
        QVERIFY(!paths.contains("notes.swp"));

        // Suppressed paths (e.g. Spool's own atomic rewind) are skipped.
        spy.clear();
        watcher.suppressPath(dir.filePath("real.cpp"), 1000);
        QVERIFY(write(dir.filePath("real.cpp"), "int main() { return 1; }\n"));
        QTest::qWait(350);
        QCOMPARE(spy.count(), 0);
    }

    void hyprWatcherParsesClientsAndClassifiesAgents() {
        QTemporaryDir repoDir, procDir;
        QVERIFY(initSampleGitRepo(repoDir.path()));

        // Build a synthetic Linux /proc tree:
        // PID 100 (foot launching claude from cwd="/") -> child PID 101 (claude running inside repoDir)
        QVERIFY(write(procDir.filePath("100/comm"), "foot\n"));
        QVERIFY(write(procDir.filePath("100/cmdline"),
                      QByteArrayLiteral("foot\0--app-id=org.omarchy.agent\0claude")));
        QVERIFY(::symlink("/", QFile::encodeName(procDir.filePath("100/cwd")).constData()) == 0);
        QVERIFY(write(procDir.filePath("100/task/100/children"), "101\n"));
        QVERIFY(write(procDir.filePath("101/comm"), "node\n"));
        QVERIFY(write(procDir.filePath("101/cmdline"),
                      QByteArrayLiteral("node\0/usr/bin/claude\0--model\0sonnet")));
        QVERIFY(::symlink(QFile::encodeName(repoDir.path()).constData(),
                          QFile::encodeName(procDir.filePath("101/cwd")).constData())
                == 0);

        const QByteArray clientsJson = R"([
            {
                "address": "0x56076f3a5690",
                "workspace": { "id": 4, "name": "4" },
                "class": "org.omarchy.agent",
                "title": "✳ Claude Code",
                "pid": 100,
                "focusHistoryID": 0
            },
            {
                "address": "0x111111111111",
                "workspace": { "id": 2, "name": "2" },
                "class": "spool",
                "title": "Spool",
                "pid": 100,
                "focusHistoryID": 1
            }
        ])";

        const auto workspaces = Spool::HyprWatcher::parseClientsJson(clientsJson, procDir.path());
        QCOMPARE(workspaces.size(), 1);
        QCOMPARE(workspaces.first().workspaceId, 4);
        QCOMPARE(workspaces.first().actorName, QString("claude"));
        QCOMPARE(workspaces.first().actorKind, QString("agent"));
        QCOMPARE(workspaces.first().windowAddress, QString("0x56076f3a5690"));
        QVERIFY(workspaces.first().focused);
    }

    void aiSummarizerPicksPreferredLocalModel() {
        QCOMPARE(Spool::AiSummarizer::pickBestModel({"nomic-embed-text:latest", "llama3.2:3b", "qwen2.5-coder:7b"}),
                 QString("qwen2.5-coder:7b"));
        QCOMPARE(Spool::AiSummarizer::pickBestModel({"nomic-embed-text:latest"}), QString());
    }

    void cliRunsLogSnapshotDiffAndRewindHeadless() {
        QTemporaryDir repoDir, stateDir;
        QVERIFY(initSampleGitRepo(repoDir.path()));

        QCOMPARE(Spool::runCli({"spool", "--version"}, stateDir.path()), 0);
        QCOMPARE(Spool::runCli({"spool", "log", repoDir.path(), "--json"}, stateDir.path()), 0);

        QVERIFY(write(repoDir.filePath("README.md"), "# Sample\nUpdated via CLI test.\n"));
        QCOMPARE(Spool::runCli({"spool", "snapshot", repoDir.path(), "--actor", "codex", "--json"}, stateDir.path()),
                 0);

        Spool::TapeStore store(repoDir.path(), stateDir.path());
        store.initialize();
        QVERIFY(store.frames().size() >= 2);
        const int baseId = store.frames().first().id;
        const int latestId = store.frames().last().id;

        QCOMPARE(Spool::runCli(
                     {"spool", "diff", repoDir.path(), QString::number(baseId), QString::number(latestId), "--json"},
                     stateDir.path()),
                 0);
        QCOMPARE(Spool::runCli({"spool", "rewind", repoDir.path(), QString::number(baseId), "README.md", "--json"},
                               stateDir.path()),
                 0);
        QCOMPARE(QString::fromUtf8(readAll(repoDir.filePath("README.md"))), QString("# Sample\nInitial docs.\n"));
    }

    void backendLiveCaptureScrubRewindAndUndo() {
        QTemporaryDir repoDir, stateDir;
        QVERIFY(initSampleGitRepo(repoDir.path()));

        FakeFilePicker picker;
        Backend backend(nullptr, stateDir.path(), false, &picker, "http://127.0.0.1:1");
        picker.nextPath = repoDir.path();
        backend.pickRepoFolder();

        QCOMPARE(backend.repos().size(), 1);
        QCOMPARE(backend.currentRepoBranch(), QString("main"));
        const int initialFrames = backend.frameCount();

        // Write live to disk and wait for kernel inotify to record a new frame!
        QVERIFY(write(repoDir.filePath("src/auth.cpp"),
                      "bool verifyToken(const QString &token) {\n"
                      "    if (token.size() < 12)\n"
                      "        return false;\n"
                      "    return token.startsWith(\"ok_\");\n"
                      "}\n"));
        QTRY_VERIFY_WITH_TIMEOUT(backend.frameCount() > initialFrames, 2500);
        QCOMPARE(backend.currentFilePath(), QString("src/auth.cpp"));
        QVERIFY(backend.diffLines().size() > 0);

        // Pin Mark A, make a second live save, verify A<->B range compare
        backend.toggleMark();
        QVERIFY(backend.markFrameIndex() >= 0);

        const int beforeSecond = backend.frameCount();
        QVERIFY(write(repoDir.filePath("src/auth.cpp"),
                      "bool verifyToken(const QString &token) {\n"
                      "    return false;\n"
                      "}\n"));
        QTRY_VERIFY_WITH_TIMEOUT(backend.frameCount() > beforeSecond, 2500);

        // Rewind the file back to the previous frame and undo with Ctrl+Z logic
        QVERIFY(backend.rewindCurrentFile());
        QVERIFY(backend.canUndoRewind());
        QVERIFY(QString::fromUtf8(readAll(repoDir.filePath("src/auth.cpp"))).contains("token.size() < 12"));

        QVERIFY(backend.undoLastRewind());
        QVERIFY(QString::fromUtf8(readAll(repoDir.filePath("src/auth.cpp"))).contains("return false;"));

        // Request summary when Ollama is unreachable -> falls back cleanly to structural summary
        backend.requestSummary();
        QTRY_VERIFY_WITH_TIMEOUT(!backend.summaryBusy() && !backend.summaryText().isEmpty(), 3000);
        QVERIFY(!backend.summaryUsedAi());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        QTemporaryDir dir, repoDir, stateDir;
        QVERIFY(initSampleGitRepo(repoDir.path()));

        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, stateDir.path(), false, nullptr, "http://127.0.0.1:1");
        backend.addRepo(repoDir.path(), "4", "claude", "agent", "0x5607", true);

        // Seed two tape frames so scrubbing, compare, and rewind can all be driven.
        QVERIFY(write(repoDir.filePath("src/auth.cpp"),
                      "bool verifyToken(const QString &token) {\n"
                      "    if (token.size() < 10)\n"
                      "        return false;\n"
                      "    return token.startsWith(\"ok_\");\n"
                      "}\n"));
        backend.captureNow();
        QVERIFY(write(repoDir.filePath("README.md"), "# Sample\nAdded architecture section.\n"));
        backend.captureNow();
        QVERIFY(backend.frameCount() >= 3);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // Scrub backward with H, mark A with M, scrub forward with L
        const int latest = backend.currentFrameIndex();
        QTest::keyClick(window, Qt::Key_H);
        QCOMPARE(backend.currentFrameIndex(), latest - 1);
        QTest::keyClick(window, Qt::Key_M);
        QCOMPARE(backend.markFrameIndex(), latest - 1);
        QTest::keyClick(window, Qt::Key_L);
        QVERIFY(backend.comparingRange());

        // Escape clears Mark A
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!backend.comparingRange());

        // Highlighted Rewind File button uses theme.accentForeground
        auto *rewindBtn = item(window->contentItem(), "rewindFileBtn");
        QVERIFY(rewindBtn);
        QCOMPARE(rewindBtn->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        // R opens the rewind confirmation dialog; Escape dismisses safely
        auto *rewindDlg = window->findChild<QObject *>("rewindDialog");
        QVERIFY(rewindDlg);
        QTest::keyClick(window, Qt::Key_R);
        QTRY_VERIFY(rewindDlg->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!rewindDlg->property("visible").toBool());

        // Space toggles pause
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(backend.paused());
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(!backend.paused());

        // ? opens shortcuts overlay; Escape closes it
        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(SpoolTests)
#include "spool_tests.moc"
