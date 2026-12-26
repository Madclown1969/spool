#pragma once

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVector>

namespace Spool {

struct DiffLine {
    enum Kind { Context, Add, Del, HunkHeader };
    Kind kind = Context;
    int oldLine = 0; // 1-based, 0 when not applicable
    int newLine = 0; // 1-based, 0 when not applicable
    int hunkIndex = -1;
    QString text;
    // Character offset/length inside `text` that changed when paired with an
    // adjacent opposite-sign line, so QML can highlight exact modified tokens.
    int highlightStart = -1;
    int highlightLength = 0;
};

struct DiffHunk {
    int index = 0;
    int oldStart = 0; // 1-based
    int oldCount = 0;
    int newStart = 0; // 1-based
    int newCount = 0;
    QStringList oldLines;
    QStringList newLines;
    QString header;
    int firstRow = 0; // Row index in DiffResult::lines
};

struct DiffResult {
    QVector<DiffLine> lines;
    QVector<DiffHunk> hunks;
    int added = 0;
    int deleted = 0;
};

class DiffEngine {
public:
    // Computes a unified diff between `before` and `after`. Set `contextLines`
    // to -1 to include every context line in the file.
    static DiffResult compute(const QString &before, const QString &after, int contextLines = 3);

    // Formats a DiffResult as standard unified diff text (for CLI / AI prompt).
    static QString formatUnified(const QString &relPath, const DiffResult &diff);

    // Applies the inverse of a single hunk from `diff` (going from `after` back
    // toward `before`) onto `currentContent`. Returns true on clean match.
    static bool revertHunk(const QString &currentContent, const DiffHunk &hunk, QString *outContent);

    // Deterministically extracts function/class/section hints from a diff so
    // the user gets instant structural context even without a local LLM.
    static QStringList touchedSymbols(const DiffResult &diff);

    static QVariantList toVariantList(const DiffResult &diff);
};

} // namespace Spool
