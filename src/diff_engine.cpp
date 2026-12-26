#include "diff_engine.h"

#include <QHash>
#include <QRegularExpression>
#include <QVariantMap>
#include <algorithm>

namespace Spool {

namespace {

enum class EditOp { Equal, Delete, Insert };

struct RawEdit {
    EditOp op;
    int oldIdx; // 0-based in a, -1 if Insert
    int newIdx; // 0-based in b, -1 if Delete
};

QStringList splitLines(const QString &text, bool *hadTrailingNewline = nullptr) {
    if (hadTrailingNewline)
        *hadTrailingNewline = text.endsWith('\n');
    if (text.isEmpty())
        return {};
    QString normalized = text;
    normalized.replace("\r\n", "\n");
    QStringList parts = normalized.split('\n');
    if (normalized.endsWith('\n') && !parts.isEmpty())
        parts.removeLast();
    return parts;
}

// Myers O((N+M)D) shortest edit script with a bounded edit distance cap so
// multi-thousand-line generated files never stall the UI thread.
QVector<RawEdit> myersDiff(const QStringList &a, const QStringList &b) {
    const int n = a.size();
    const int m = b.size();

    // Trim common prefix and suffix first: most editor/agent saves touch a
    // localized slice of a file, shrinking the Myers problem dramatically.
    int prefix = 0;
    while (prefix < n && prefix < m && a[prefix] == b[prefix])
        ++prefix;
    int suffix = 0;
    while (suffix < (n - prefix) && suffix < (m - prefix) && a[n - 1 - suffix] == b[m - 1 - suffix])
        ++suffix;

    const int nMid = n - prefix - suffix;
    const int mMid = m - prefix - suffix;

    QVector<RawEdit> result;
    result.reserve(std::max(n, m) + 16);
    for (int i = 0; i < prefix; ++i)
        result.append({EditOp::Equal, i, i});

    if (nMid == 0) {
        for (int j = 0; j < mMid; ++j)
            result.append({EditOp::Insert, -1, prefix + j});
    } else if (mMid == 0) {
        for (int i = 0; i < nMid; ++i)
            result.append({EditOp::Delete, prefix + i, -1});
    } else {
        const int maxD = std::min(nMid + mMid, 2400);
        const int offset = maxD;
        const int vSize = 2 * maxD + 1;
        QVector<int> v(vSize, 0);
        QVector<QVector<int>> trace;
        bool solved = false;

        for (int d = 0; d <= maxD; ++d) {
            trace.append(v);
            for (int k = -d; k <= d; k += 2) {
                int x = 0;
                if (k == -d || (k != d && v[offset + k - 1] < v[offset + k + 1]))
                    x = v[offset + k + 1];
                else
                    x = v[offset + k - 1] + 1;
                int y = x - k;
                while (x < nMid && y < mMid && a[prefix + x] == b[prefix + y]) {
                    ++x;
                    ++y;
                }
                v[offset + k] = x;
                if (x >= nMid && y >= mMid) {
                    solved = true;
                    break;
                }
            }
            if (solved)
                break;
        }

        if (!solved) {
            // Fallback for massive divergent files: emit clean delete/insert block.
            for (int i = 0; i < nMid; ++i)
                result.append({EditOp::Delete, prefix + i, -1});
            for (int j = 0; j < mMid; ++j)
                result.append({EditOp::Insert, -1, prefix + j});
        } else {
            QVector<RawEdit> mid;
            int x = nMid;
            int y = mMid;
            for (int d = trace.size() - 1; d > 0; --d) {
                const QVector<int> &prev = trace[d];
                const int k = x - y;
                int prevK = 0;
                if (k == -d || (k != d && prev[offset + k - 1] < prev[offset + k + 1]))
                    prevK = k + 1;
                else
                    prevK = k - 1;
                const int prevX = prev[offset + prevK];
                const int prevY = prevX - prevK;
                while (x > prevX && y > prevY) {
                    --x;
                    --y;
                    mid.append({EditOp::Equal, prefix + x, prefix + y});
                }
                if (x == prevX) {
                    --y;
                    mid.append({EditOp::Insert, -1, prefix + y});
                } else {
                    --x;
                    mid.append({EditOp::Delete, prefix + x, -1});
                }
            }
            while (x > 0 && y > 0) {
                --x;
                --y;
                mid.append({EditOp::Equal, prefix + x, prefix + y});
            }
            std::reverse(mid.begin(), mid.end());
            result.append(mid);
        }
    }

    for (int i = 0; i < suffix; ++i)
        result.append({EditOp::Equal, n - suffix + i, m - suffix + i});
    return result;
}

void computeInlineHighlight(DiffLine &delLine, DiffLine &addLine) {
    const QString &a = delLine.text;
    const QString &b = addLine.text;
    int pre = 0;
    const int minLen = std::min(a.size(), b.size());
    while (pre < minLen && a[pre] == b[pre])
        ++pre;
    int suf = 0;
    while (suf < (a.size() - pre) && suf < (b.size() - pre) && a[a.size() - 1 - suf] == b[b.size() - 1 - suf])
        ++suf;
    const int delLen = a.size() - pre - suf;
    const int addLen = b.size() - pre - suf;
    // Highlight only when the lines share real structure, otherwise the whole
    // row tint already communicates a replacement.
    if (pre + suf >= 3) {
        if (delLen > 0) {
            delLine.highlightStart = pre;
            delLine.highlightLength = delLen;
        }
        if (addLen > 0) {
            addLine.highlightStart = pre;
            addLine.highlightLength = addLen;
        }
    }
}

void annotateInlinePairs(QVector<DiffLine> &lines) {
    int i = 0;
    while (i < lines.size()) {
        if (lines[i].kind != DiffLine::Del) {
            ++i;
            continue;
        }
        const int delStart = i;
        while (i < lines.size() && lines[i].kind == DiffLine::Del)
            ++i;
        const int delEnd = i;
        const int addStart = i;
        while (i < lines.size() && lines[i].kind == DiffLine::Add)
            ++i;
        const int addEnd = i;
        const int pairCount = std::min(delEnd - delStart, addEnd - addStart);
        if (pairCount > 0 && pairCount <= 8) {
            for (int p = 0; p < pairCount; ++p)
                computeInlineHighlight(lines[delStart + p], lines[addStart + p]);
        }
    }
}

} // namespace

DiffResult DiffEngine::compute(const QString &before, const QString &after, int contextLines) {
    DiffResult res;
    const QStringList a = splitLines(before);
    const QStringList b = splitLines(after);
    const QVector<RawEdit> edits = myersDiff(a, b);

    // Find ranges of edits that contain at least one Delete or Insert.
    struct Range {
        int start;
        int end; // exclusive in `edits`
    };
    QVector<Range> ranges;
    const int total = edits.size();
    const bool full = contextLines < 0;

    if (full) {
        if (total > 0)
            ranges.append({0, total});
    } else {
        int i = 0;
        while (i < total) {
            if (edits[i].op == EditOp::Equal) {
                ++i;
                continue;
            }
            const int hunkStart = std::max(0, i - contextLines);
            int lastChange = i;
            ++i;
            while (i < total) {
                if (edits[i].op != EditOp::Equal)
                    lastChange = i;
                else if (i - lastChange > contextLines * 2)
                    break;
                ++i;
            }
            const int hunkEnd = std::min(total, lastChange + contextLines + 1);
            if (!ranges.isEmpty() && hunkStart <= ranges.last().end)
                ranges.last().end = std::max(ranges.last().end, hunkEnd);
            else
                ranges.append({hunkStart, hunkEnd});
        }
    }

    int hunkIndex = 0;
    for (const Range &r : ranges) {
        int oldStart = 0, newStart = 0;
        int oldCount = 0, newCount = 0;
        bool hasChanges = false;
        for (int idx = r.start; idx < r.end; ++idx) {
            const RawEdit &e = edits[idx];
            if (e.op != EditOp::Equal)
                hasChanges = true;
            if (e.oldIdx >= 0) {
                if (oldStart == 0)
                    oldStart = e.oldIdx + 1;
                ++oldCount;
            }
            if (e.newIdx >= 0) {
                if (newStart == 0)
                    newStart = e.newIdx + 1;
                ++newCount;
            }
        }
        if (!full && !hasChanges)
            continue;

        DiffHunk hunk;
        hunk.index = hunkIndex;
        hunk.oldStart = oldStart > 0 ? oldStart : 1;
        hunk.oldCount = oldCount;
        hunk.newStart = newStart > 0 ? newStart : 1;
        hunk.newCount = newCount;
        hunk.header = QString("@@ -%1,%2 +%3,%4 @@")
                          .arg(hunk.oldStart)
                          .arg(hunk.oldCount)
                          .arg(hunk.newStart)
                          .arg(hunk.newCount);
        hunk.firstRow = res.lines.size();

        if (!full) {
            DiffLine hdr;
            hdr.kind = DiffLine::HunkHeader;
            hdr.hunkIndex = hunkIndex;
            hdr.text = hunk.header;
            res.lines.append(hdr);
        }

        for (int idx = r.start; idx < r.end; ++idx) {
            const RawEdit &e = edits[idx];
            DiffLine line;
            line.hunkIndex = hunkIndex;
            if (e.op == EditOp::Equal) {
                line.kind = DiffLine::Context;
                line.oldLine = e.oldIdx + 1;
                line.newLine = e.newIdx + 1;
                line.text = a[e.oldIdx];
                hunk.oldLines.append(a[e.oldIdx]);
                hunk.newLines.append(b[e.newIdx]);
            } else if (e.op == EditOp::Delete) {
                line.kind = DiffLine::Del;
                line.oldLine = e.oldIdx + 1;
                line.text = a[e.oldIdx];
                hunk.oldLines.append(a[e.oldIdx]);
                ++res.deleted;
            } else {
                line.kind = DiffLine::Add;
                line.newLine = e.newIdx + 1;
                line.text = b[e.newIdx];
                hunk.newLines.append(b[e.newIdx]);
                ++res.added;
            }
            res.lines.append(line);
        }

        if (hasChanges) {
            res.hunks.append(hunk);
            ++hunkIndex;
        }
    }

    annotateInlinePairs(res.lines);
    return res;
}

QString DiffEngine::formatUnified(const QString &relPath, const DiffResult &diff) {
    QString out;
    out += "--- a/" + relPath + "\n";
    out += "+++ b/" + relPath + "\n";
    for (const DiffLine &line : diff.lines) {
        switch (line.kind) {
        case DiffLine::HunkHeader:
            out += line.text + "\n";
            break;
        case DiffLine::Context:
            out += " " + line.text + "\n";
            break;
        case DiffLine::Add:
            out += "+" + line.text + "\n";
            break;
        case DiffLine::Del:
            out += "-" + line.text + "\n";
            break;
        }
    }
    return out;
}

bool DiffEngine::revertHunk(const QString &currentContent, const DiffHunk &hunk, QString *outContent) {
    if (!outContent)
        return false;
    bool trailingNewline = false;
    QStringList lines = splitLines(currentContent, &trailingNewline);

    const int expectedStart = std::max(0, hunk.newStart - 1);
    const int needleLen = hunk.newLines.size();

    auto matchesAt = [&](int pos) {
        if (pos < 0 || pos + needleLen > lines.size())
            return false;
        for (int i = 0; i < needleLen; ++i) {
            if (lines[pos + i] != hunk.newLines[i])
                return false;
        }
        return true;
    };

    int matchPos = -1;
    if (matchesAt(expectedStart)) {
        matchPos = expectedStart;
    } else {
        // Allow modest line drift when earlier hunks shifted line numbers.
        for (int delta = 1; delta <= 40; ++delta) {
            if (matchesAt(expectedStart - delta)) {
                matchPos = expectedStart - delta;
                break;
            }
            if (matchesAt(expectedStart + delta)) {
                matchPos = expectedStart + delta;
                break;
            }
        }
    }

    if (matchPos < 0)
        return false;

    QStringList updated;
    updated.reserve(lines.size() - needleLen + hunk.oldLines.size());
    for (int i = 0; i < matchPos; ++i)
        updated.append(lines[i]);
    for (const QString &l : hunk.oldLines)
        updated.append(l);
    for (int i = matchPos + needleLen; i < lines.size(); ++i)
        updated.append(lines[i]);

    QString joined = updated.join('\n');
    if ((trailingNewline || !currentContent.isEmpty()) && !updated.isEmpty())
        joined += '\n';
    *outContent = joined;
    return true;
}

QStringList DiffEngine::touchedSymbols(const DiffResult &diff) {
    static const QRegularExpression symPattern(
        R"re((?:^|\s)(?:def|fn|func|function|class|struct|enum|interface|component|void|bool|int|QString|auto|export\s+(?:async\s+)?function|async\s+def)\s+([A-Za-z_][A-Za-z0-9_:~]*)\s*[\(\{:])re");
    static const QRegularExpression mdHeading(R"re(^#{1,3}\s+(.+)$)re");

    QStringList symbols;
    for (const DiffLine &line : diff.lines) {
        if (line.kind != DiffLine::Add && line.kind != DiffLine::Del)
            continue;
        auto m = symPattern.match(line.text);
        if (m.hasMatch()) {
            const QString s = m.captured(1);
            if (!symbols.contains(s))
                symbols.append(s);
        } else {
            auto h = mdHeading.match(line.text.trimmed());
            if (h.hasMatch()) {
                const QString s = h.captured(1).trimmed();
                if (!symbols.contains(s))
                    symbols.append(s);
            }
        }
        if (symbols.size() >= 6)
            break;
    }
    return symbols;
}

QVariantList DiffEngine::toVariantList(const DiffResult &diff) {
    QVariantList out;
    out.reserve(diff.lines.size());
    for (const DiffLine &line : diff.lines) {
        QVariantMap row;
        row.insert("kind", static_cast<int>(line.kind));
        row.insert("oldLine", line.oldLine);
        row.insert("newLine", line.newLine);
        row.insert("hunkIndex", line.hunkIndex);
        row.insert("text", line.text);
        row.insert("hlStart", line.highlightStart);
        row.insert("hlLen", line.highlightLength);
        out.append(row);
    }
    return out;
}

} // namespace Spool
