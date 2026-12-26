#include "MermaidExport.h"

#include "MermaidDiagram.h"
#include "MarkdownRenderer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QUrl>

#include <cmath>

namespace LiteMark {

namespace {

bool isFenceLine(const QString &line, QChar *marker, int *runLen, QString *info)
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
    if (info)
        *info = line.mid(j).trimmed();
    return true;
}

bool isClosingFence(const QString &line, QChar marker, int openLen)
{
    QString t = line.trimmed();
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

QString fenceLanguage(const QString &info)
{
    const QString t = info.trimmed();
    int end = 0;
    while (end < t.size() && !t.at(end).isSpace())
        ++end;
    QString lang = t.left(end);
    // 去掉 ```{mermaid} 这类写法里的花括号
    if (lang.startsWith(QLatin1Char('{')) && lang.endsWith(QLatin1Char('}')))
        lang = lang.mid(1, lang.size() - 2);
    return lang.toLower();
}

} // namespace

QImage MermaidExport::renderImage(const QString &source, const RenderTheme &theme,
                                  qreal maxWidth, qreal dpr, QString *error)
{
    QString err;
    const int px = qMax(10, theme.bodySize);
    auto dg = MermaidDiagram::build(source, theme.bodyFamily, px, maxWidth, &err);
    if (!dg) {
        if (error)
            *error = err;
        return QImage();
    }
    const QSizeF sz = dg->size();
    if (sz.width() <= 0 || sz.height() <= 0)
        return QImage();

    MermaidTheme mt;
    mt.text = theme.text.isValid() ? theme.text : QColor(0x1f, 0x23, 0x28);
    mt.muted = theme.muted.isValid() ? theme.muted : QColor(0x6b, 0x72, 0x80);
    mt.edge = theme.muted.isValid() ? theme.muted : QColor(0x6b, 0x72, 0x80);
    mt.nodeBorder = theme.border.isValid() ? theme.border : QColor(0xd0, 0xd7, 0xde);
    mt.nodeFill = QColor(0xff, 0xff, 0xff);
    mt.background = QColor(0xff, 0xff, 0xff);
    mt.accent = theme.link.isValid() ? theme.link : QColor(0x8b, 0x5c, 0x8a);

    const qreal pad = 8.0;
    const qreal scale = qBound<qreal>(1.0, dpr, 4.0);
    const int pw = int(std::ceil((sz.width() + pad * 2) * scale));
    const int ph = int(std::ceil((sz.height() + pad * 2) * scale));
    QImage img(pw, ph, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::white);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.scale(scale, scale);
        dg->paint(&p, QPointF(pad, pad), mt);
    }
    img.setDevicePixelRatio(scale);
    return img;
}

QString MermaidExport::replaceBlocksWithImages(const QString &markdown, const RenderTheme &theme,
                                               const QString &outDir, qreal maxWidth, qreal dpr)
{
    // 大文档快速路径：不含 mermaid 关键字时无需按行拆分/重组，直接共享原串，
    // 避免几十 MB 文档在导出预处理阶段产生成百上千个 QString 行对象。
    if (!markdown.contains(QLatin1String("mermaid"), Qt::CaseInsensitive))
        return markdown;
    QDir().mkpath(outDir);
    const int n = markdown.size();
    auto lineText = [&markdown](int begin, int end) {
        if (end > begin && markdown.at(end - 1) == QLatin1Char('\r'))
            --end;
        return markdown.mid(begin, end - begin);
    };
    auto lineBounds = [&markdown, n](int start, int *lineEnd, int *next) {
        const int e = markdown.indexOf(QLatin1Char('\n'), start);
        if (e < 0) {
            *lineEnd = n;
            *next = n;
        } else {
            *lineEnd = e;
            *next = e + 1;
        }
    };

    QString out;
    int copyFrom = 0;
    int imageIndex = 0;
    bool changed = false;
    int pos = 0;
    while (pos < n) {
        int lineEnd = 0, next = 0;
        lineBounds(pos, &lineEnd, &next);
        // 只有首字符（最多前 3 个空格后）是 ` 或 ~ 的行才可能是围栏。
        int k = pos;
        while (k < lineEnd && k - pos < 3 && markdown.at(k) == QLatin1Char(' '))
            ++k;
        if (k < lineEnd && (markdown.at(k) == QLatin1Char('`')
                            || markdown.at(k) == QLatin1Char('~'))) {
            const QString line = lineText(pos, lineEnd);
            QChar marker;
            int runLen = 0;
            QString info;
            if (isFenceLine(line, &marker, &runLen, &info)) {
                int closeBegin = -1;
                int closeNext = -1;
                int scan = next;
                while (scan < n) {
                    int slEnd = 0, sNext = 0;
                    lineBounds(scan, &slEnd, &sNext);
                    int sk = scan;
                    while (sk < slEnd && markdown.at(sk) == QLatin1Char(' '))
                        ++sk;
                    if (sk < slEnd && markdown.at(sk) == marker) {
                        const QString l = lineText(scan, slEnd);
                        if (isClosingFence(l, marker, runLen)) {
                            closeBegin = scan;
                            closeNext = sNext;
                            break;
                        }
                    }
                    scan = sNext;
                }
                if (closeBegin >= 0) {
                    if (fenceLanguage(info) == QLatin1String("mermaid")) {
                        QString source;
                        bool firstLine = true;
                        int b = next;
                        while (b < closeBegin) {
                            int be = 0, bn = 0;
                            lineBounds(b, &be, &bn);
                            if (be > closeBegin)
                                be = closeBegin;
                            if (!firstLine)
                                source += QLatin1Char('\n');
                            source += lineText(b, be);
                            firstLine = false;
                            if (bn <= b)
                                break;
                            b = bn;
                        }
                        const QString pngPath = QDir(outDir).filePath(
                                QStringLiteral("mermaid_%1.png").arg(imageIndex));
                        QString err;
                        const QImage img = renderImage(source, theme, maxWidth, dpr, &err);
                        if (!img.isNull() && img.save(pngPath, "PNG")) {
                            if (!changed) {
                                out.reserve(markdown.size() + 256);
                                changed = true;
                            }
                            const int logicalW = qRound(img.width() / img.devicePixelRatio());
                            const QString url = QUrl::fromLocalFile(
                                    QFileInfo(pngPath).absoluteFilePath()).toString();
                            out += markdown.mid(copyFrom, pos - copyFrom);
                            out += QStringLiteral("![mermaid](<%1> \"=%2\")").arg(url).arg(logicalW);
                            out += QStringLiteral("\n\n");
                            copyFrom = closeNext;
                            ++imageIndex;
                        }
                        // 解析失败：不改原串，保留原代码块。
                    }
                    pos = closeNext;
                    continue;
                }
                // 未闭合围栏：保留首行，继续扫描后面内容。
            }
        }
        pos = next;
    }
    if (!changed)
        return markdown;
    out += markdown.mid(copyFrom);
    return out;
}

} // namespace LiteMark