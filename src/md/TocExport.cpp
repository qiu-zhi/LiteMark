#include "TocExport.h"

#include "MarkdownLines.h"
#include "MarkdownRenderer.h"
#include "app/I18n.h"

#include <QColor>
#include <QRegularExpression>

namespace LiteMark {

namespace {

bool isFenceLine(const QString &line, QChar *marker, int *runLen)
{
    int i = 0;
    while (i < line.size() && line.at(i) == QLatin1Char(' ') && i < 3)
        ++i;
    if (i >= line.size())
        return false;
    const QChar c = line.at(i);
    if (c != QLatin1Char('`') && c != QLatin1Char('~'))
        return false;
    int j = i;
    while (j < line.size() && line.at(j) == c)
        ++j;
    const int len = j - i;
    if (len < 3)
        return false;
    if (marker)
        *marker = c;
    if (runLen)
        *runLen = len;
    return true;
}

bool isClosingFence(const QString &line, QChar marker, int openLen)
{
    const QString t = line.trimmed();
    if (t.size() < openLen)
        return false;
    for (int i = 0; i < openLen; ++i) {
        if (t.at(i) != marker)
            return false;
    }
    for (int i = openLen; i < t.size(); ++i) {
        if (t.at(i) != marker && !t.at(i).isSpace())
            return false;
    }
    return true;
}

// @[TOC](标题)：与 MarkdownLines.cpp 的 isTocLine 保持一致（括号必须完整）。
bool parseTocLine(const QString &line, QString *title)
{
    if (!isTocLine(QStringView(line)))
        return false;
    if (title)
        *title = tocLineTitle(QStringView(line));
    return true;
}

QString stripInlineMarkdown(QString s)
{
    s = s.trimmed();
    // 图片 / 链接：[text](url) -> text
    s.remove(QRegularExpression(QStringLiteral("!\\[([^\\]]*)\\]\\([^)]*\\)")));
    static const QRegularExpression linkRe(QStringLiteral("\\[([^\\]]*)\\]\\([^)]*\\)"));
    s.replace(linkRe, QStringLiteral("\\1"));
    s.remove(QStringLiteral("**"));
    s.remove(QStringLiteral("__"));
    s.remove(QStringLiteral("~~"));
    s.remove(QRegularExpression(QStringLiteral("`([^`]*)`")));
    s.remove(QLatin1Char('`'));
    s = s.trimmed();
    return s;
}

QString cssHex(const QColor &c)
{
    const QColor use = c.isValid() ? c : QColor(0x1f, 0x23, 0x28);
    return use.name(QColor::HexRgb);
}

// 导出（PDF / DOCX）里的目录条目上限。超大文档（比如几万个小节）如果
// 把每条标题都塞进同一个 QTextDocument，目录本身就能吃掉上 GB 内存；
// 预览侧仍有懒加载列表展示全量标题，导出只保留前 5000 条并注明总数。
constexpr int kExportTocMaxEntries = 5000;

} // namespace

QString TocExport::prepareMarkdown(const QString &markdown, QStringList *tocTitles)
{
    // 大文档快速路径：没有 @[TOC] 时直接共享原串，不做逐行拆分/重组。
    if (!markdown.contains(QLatin1String("@[TOC]"), Qt::CaseSensitive))
        return markdown;
    const int n = markdown.size();
    QString out;
    out.reserve(markdown.size() + 32);
    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;
    int pos = 0;
    while (pos < n) {
        const int nl = markdown.indexOf(QLatin1Char('\n'), pos);
        const int lineEnd = nl < 0 ? n : nl;
        const int next = nl < 0 ? n : nl + 1;
        int contentEnd = lineEnd;
        if (contentEnd > pos && markdown.at(contentEnd - 1) == QLatin1Char('\r'))
            --contentEnd;
        const QStringView line(markdown.constData() + pos, contentEnd - pos);
        const bool hadNewline = nl >= 0;

        if (inFence) {
            const QString ls = line.toString();
            if (isClosingFence(ls, fenceChar, fenceLen)) {
                inFence = false;
                fenceLen = 0;
            }
            out.append(line);
            if (hadNewline)
                out.append(QLatin1Char('\n'));
            pos = next;
            if (nl < 0)
                break;
            continue;
        }

        int k = 0;
        while (k < line.size() && k < 3 && line.at(k) == QLatin1Char(' '))
            ++k;
        if (k < line.size() && (line.at(k) == QLatin1Char('`') || line.at(k) == QLatin1Char('~'))) {
            const QString ls = line.toString();
            QChar m;
            int len = 0;
            if (isFenceLine(ls, &m, &len)) {
                inFence = true;
                fenceChar = m;
                fenceLen = len;
                out.append(line);
                if (hadNewline)
                    out.append(QLatin1Char('\n'));
                pos = next;
                if (nl < 0)
                    break;
                continue;
            }
        }

        if (line.indexOf(QLatin1String("@[TOC]")) >= 0) {
            const QString ls = line.toString();
            QString title;
            if (parseTocLine(ls, &title)) {
                const int idx = tocTitles ? tocTitles->size() : 0;
                if (tocTitles)
                    tocTitles->append(title);
                out.append(QLatin1Char('\n'));
                out.append(QStringLiteral("LITEMARKTOCTOKEN%1").arg(idx));
                out.append(QLatin1Char('\n'));
                if (hadNewline)
                    out.append(QLatin1Char('\n'));
                pos = next;
                if (nl < 0)
                    break;
                continue;
            }
        }

        out.append(line);
        if (hadNewline)
            out.append(QLatin1Char('\n'));
        pos = next;
        if (nl < 0)
            break;
    }
    return out;
}

QVector<TocExport::Heading> TocExport::collectHeadings(const QString &markdown)
{
    QVector<Heading> res;
    const int n = markdown.size();
    if (n <= 0)
        return res;
    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;
    static const QRegularExpression setextRe(QStringLiteral("^\\s{0,3}(=+|-+)\\s*$"));
    static const QRegularExpression atxRe(QStringLiteral("^ {0,3}(#{1,6})(?:[ \\t]+(.*?))?[ \\t]*$"));
    static const QRegularExpression closingRe(QStringLiteral("[ \\t]+#+[ \\t]*$"));

    auto nextBounds = [&markdown, n](int start, int *lineEnd, int *next) {
        const int nl = markdown.indexOf(QLatin1Char('\n'), start);
        if (nl < 0) {
            *lineEnd = n;
            *next = n;
        } else {
            *lineEnd = nl;
            *next = nl + 1;
        }
    };
    auto viewOf = [&markdown](int begin, int end) {
        if (end > begin && markdown.at(end - 1) == QLatin1Char('\r'))
            --end;
        return QStringView(markdown.constData() + begin, end - begin);
    };

    int pos = 0;
    while (pos < n) {
        int lineEnd = 0, next = 0;
        nextBounds(pos, &lineEnd, &next);
        const QStringView lineView = viewOf(pos, lineEnd);

        if (inFence) {
            int k = 0;
            while (k < lineView.size() && lineView.at(k).isSpace())
                ++k;
            if (k < lineView.size() && lineView.at(k) == fenceChar
                    && isClosingFence(lineView.toString(), fenceChar, fenceLen)) {
                inFence = false;
                fenceLen = 0;
            }
            pos = next;
            if (next >= n)
                break;
            continue;
        }

        int spaces = 0;
        while (spaces < lineView.size() && lineView.at(spaces) == QLatin1Char(' '))
            ++spaces;
        if (spaces <= 3 && spaces < lineView.size()
                && (lineView.at(spaces) == QLatin1Char('`')
                    || lineView.at(spaces) == QLatin1Char('~'))) {
            const QString line = lineView.toString();
            QChar m;
            int len = 0;
            if (isFenceLine(line, &m, &len)) {
                inFence = true;
                fenceChar = m;
                fenceLen = len;
                pos = next;
                if (next >= n)
                    break;
                continue;
            }
        }

        if (spaces <= 3 && spaces < lineView.size() && lineView.at(spaces) == QLatin1Char('#')) {
            const QRegularExpressionMatch am = atxRe.match(lineView.toString());
            if (am.hasMatch()) {
                const int level = am.captured(1).size();
                QString text = am.captured(2).trimmed();
                text.remove(closingRe);
                res.append({ level, stripInlineMarkdown(text) });
                pos = next;
                if (next >= n)
                    break;
                continue;
            }
        }

        // Setext 标题：标题行 + === / ---；先做廉价过滤，避免给每行都跑正则。
        if (next < n && !lineView.trimmed().isEmpty() && spaces < 4) {
            const QString t = lineView.trimmed().toString();
            const bool plainPara = !t.isEmpty() && !t.startsWith(QLatin1Char('#'))
                    && !t.startsWith(QLatin1Char('>')) && !t.startsWith(QLatin1Char('|'))
                    && !t.startsWith(QLatin1String("- ")) && !t.startsWith(QLatin1String("* "))
                    && !t.contains(QLatin1Char('|'));
            if (plainPara) {
                int nlEnd = 0, nNext = 0;
                nextBounds(next, &nlEnd, &nNext);
                const QString nextTrim = viewOf(next, nlEnd).trimmed().toString();
                const QRegularExpressionMatch sm = setextRe.match(nextTrim);
                if (sm.hasMatch()) {
                    const QString underline = sm.captured(1);
                    const int level = underline.startsWith(QLatin1Char('=')) ? 1 : 2;
                    res.append({ level, stripInlineMarkdown(t) });
                    pos = nNext;
                    if (pos >= n)
                        break;
                    continue;
                }
            }
        }

        pos = next;
        if (pos >= n)
            break;
    }
    return res;
}

QString TocExport::injectIntoHtml(const QString &html, const RenderTheme &theme,
                                  const QVector<Heading> &headings,
                                  const QStringList &tocTitles,
                                  int headingOffset, int *headingCount)
{
    if (headingCount)
        *headingCount = 0;
    const bool hasToken = html.contains(QLatin1String("LITEMARKTOCTOKEN"));
    static const QRegularExpression hRe(QStringLiteral("<h([1-6])\\b([^>]*)>(.*?)</h\\1>"),
                                        QRegularExpression::DotMatchesEverythingOption);
    QString out;
    int last = 0;
    int localCount = 0;
    QVector<Heading> localHeadings;   // 兜底：headings 为空时用 HTML 里的标题
    QRegularExpressionMatchIterator it = hRe.globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        ++localCount;
        const QString level = m.captured(1);
        const QString attrs = m.captured(2);
        const QString inner = m.captured(3);
        QString plain = inner;
        plain.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
        plain = plain.trimmed();
        localHeadings.append({ level.toInt(), plain });
        out += html.mid(last, m.capturedStart() - last);
        const int anchorIdx = headingOffset + localCount;
        out += QStringLiteral("<h%1%2><a name=\"lmtoc_%3\"></a>%4</h%1>")
                       .arg(level, attrs).arg(anchorIdx).arg(inner);
        last = m.capturedEnd();
    }
    out += html.mid(last);
    if (headingCount)
        *headingCount = localCount;

    if (!hasToken)
        return out;

    const QVector<Heading> &entries = headings.isEmpty() ? localHeadings : headings;
    const QString textHex = cssHex(theme.text);
    const QString linkHex = cssHex(theme.link.isValid() ? theme.link : theme.text);

    static const QRegularExpression tokenRe(QStringLiteral("<p[^>]*>\\s*LITEMARKTOCTOKEN(\\d+)\\s*</p>"));
    QString result;
    int l = 0;
    QRegularExpressionMatchIterator tit = tokenRe.globalMatch(out);
    while (tit.hasNext()) {
        const QRegularExpressionMatch m = tit.next();
        result += out.mid(l, m.capturedStart() - l);
        const int tidx = m.captured(1).toInt();
        const QString title = tocTitles.value(tidx, QString());
        QString repl;
        if (!title.isEmpty()) {
            repl += QStringLiteral(
                            "<p style=\"margin-top:14px; margin-bottom:6px;\">"
                            "<b style=\"color:#%1;\">%2</b></p>")
                            .arg(textHex, title.toHtmlEscaped());
        }
        const int totalEntries = entries.size();
        const int shownEntries = qMin(totalEntries, kExportTocMaxEntries);
        for (int i = 0; i < shownEntries; ++i) {
            const Heading &h = entries.at(i);
            const int level = qBound(1, h.level, 6);
            const int indentPx = (level - 1) * 18;
            repl += QStringLiteral(
                            "<p style=\"margin-top:0px; margin-bottom:4px; margin-left:%1px;\">"
                            "<a href=\"#lmtoc_%2\" style=\"color:#%3; text-decoration:none;\">%4</a></p>")
                            .arg(indentPx).arg(i + 1).arg(linkHex, h.title.toHtmlEscaped());
        }
        if (totalEntries > shownEntries) {
            repl += QStringLiteral(
                            "<p style=\"margin-top:6px; margin-bottom:4px; color:#%1;\">%2</p>")
                            .arg(textHex,
                                 I18n::translate(QStringLiteral(
                                         "……目录过长，仅列出前 %1 条（共 %2 条）"))
                                         .arg(shownEntries).arg(totalEntries));
        }
        result += repl;
        l = m.capturedEnd();
    }
    result += out.mid(l);
    return result;
}

} // namespace LiteMark