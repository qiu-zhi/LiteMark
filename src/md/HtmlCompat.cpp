#include "HtmlCompat.h"

#include "app/I18n.h"

#include <QMap>
#include <QRegularExpression>
#include <QStringList>

namespace LiteMark {
namespace HtmlCompat {

namespace {

const char *const kContainerTags =
        "p|div|center|section|article|header|footer|main|aside|figure|figcaption";

bool isContainerTag(const QString &name)
{
    static const QRegularExpression re(
            QStringLiteral("^(?:%1)$").arg(QLatin1String(kContainerTags)),
            QRegularExpression::CaseInsensitiveOption);
    return re.match(name).hasMatch();
}

struct TagInfo {
    bool valid = false;
    bool closing = false;
    bool selfClosing = false;
    QString name;
    QMap<QString, QString> attrs;
};

// 解析标签内部（不含 < >）。支持带引号/不带引号的属性。
TagInfo parseTag(const QString &content)
{
    TagInfo t;
    // "< b >" 这种不是 HTML 标签，别把正文里的比较符号当成粗体吞掉
    if (content.isEmpty() || content.at(0).isSpace())
        return t;
    QString s = content.trimmed();
    if (s.isEmpty())
        return t;
    if (s.startsWith(QLatin1Char('/'))) {
        t.closing = true;
        s = s.mid(1).trimmed();
    }
    const int n = s.size();
    int i = 0;
    while (i < n) {
        const QChar c = s.at(i);
        if (!(c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char(':')))
            break;
        ++i;
    }
    if (i == 0)
        return t;
    t.name = s.left(i).toLower();
    t.valid = true;

    while (i < n) {
        while (i < n && (s.at(i).isSpace() || s.at(i) == QLatin1Char('/'))) {
            if (s.at(i) == QLatin1Char('/'))
                t.selfClosing = true;
            ++i;
        }
        if (i >= n)
            break;
        const int nameStart = i;
        while (i < n) {
            const QChar c = s.at(i);
            if (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_')
                || c == QLatin1Char(':'))
                ++i;
            else
                break;
        }
        if (i == nameStart) {
            ++i;
            continue;
        }
        const QString attrName = s.mid(nameStart, i - nameStart).toLower();
        while (i < n && s.at(i).isSpace())
            ++i;
        QString value;
        if (i < n && s.at(i) == QLatin1Char('=')) {
            ++i;
            while (i < n && s.at(i).isSpace())
                ++i;
            if (i < n && (s.at(i) == QLatin1Char('"') || s.at(i) == QLatin1Char('\''))) {
                const QChar q = s.at(i++);
                const int vs = i;
                while (i < n && s.at(i) != q)
                    ++i;
                value = s.mid(vs, i - vs);
                if (i < n)
                    ++i;
            } else {
                const int vs = i;
                while (i < n && !s.at(i).isSpace() && s.at(i) != QLatin1Char('>'))
                    ++i;
                value = s.mid(vs, i - vs);
            }
        }
        t.attrs.insert(attrName, value);
    }
    return t;
}

// 找标签结束的 '>'，跳过引号里的 '>'。返回 -1 表示没闭合。
int findTagEnd(const QString &text, int from)
{
    QChar quote;
    for (int i = from; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (!quote.isNull()) {
            if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
        } else if (c == QLatin1Char('>')) {
            return i;
        } else if (c == QLatin1Char('<')) {
            return -1;      // 没闭合的标签，不要把后面的内容全吞掉
        }
    }
    return -1;
}

QString safeStyle(const QString &style, bool *hadSafe)
{
    static const QRegularExpression colorRe(
            QStringLiteral("^(?:#[0-9a-fA-F]{3,8}|rgb\\(\\s*\\d{1,3}\\s*,\\s*\\d{1,3}\\s*,\\s*\\d{1,3}\\s*\\)|[a-zA-Z]{3,20})$"));
    static const QRegularExpression weightRe(
            QStringLiteral("^(?:normal|bold|bolder|lighter|[1-9]00)$"));
    static const QRegularExpression styleRe(
            QStringLiteral("^(?:normal|italic|oblique)$"));
    static const QRegularExpression decoRe(
            QStringLiteral("^(?:none|underline|line-through|overline)$"));

    QStringList kept;
    const QStringList decls = style.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString &decl : decls) {
        const int colon = int(decl.indexOf(QLatin1Char(':')));
        if (colon <= 0)
            continue;
        const QString prop = decl.left(colon).trimmed().toLower();
        const QString val = decl.mid(colon + 1).trimmed();
        bool ok = false;
        if (prop == QLatin1String("color") || prop == QLatin1String("background-color"))
            ok = colorRe.match(val).hasMatch();
        else if (prop == QLatin1String("font-weight"))
            ok = weightRe.match(val).hasMatch();
        else if (prop == QLatin1String("font-style"))
            ok = styleRe.match(val).hasMatch();
        else if (prop == QLatin1String("text-decoration"))
            ok = decoRe.match(val).hasMatch();
        if (ok)
            kept.append(prop + QLatin1Char(':') + val);
    }
    if (hadSafe)
        *hadSafe = !kept.isEmpty();
    return kept.join(QLatin1Char(';'));
}

bool safeHref(const QString &raw)
{
    QString s = raw.trimmed();
    if (s.isEmpty())
        return false;
    s.remove(QLatin1Char('\n'));
    s.remove(QLatin1Char('\r'));
    const QString low = s.toLower();
    if (low.startsWith(QLatin1String("javascript:")) || low.startsWith(QLatin1String("data:"))
        || low.startsWith(QLatin1String("vbscript:")))
        return false;
    return true;
}

QString convertTag(const TagInfo &t, bool *handled)
{
    *handled = true;
    const QString &n = t.name;

    if (n == QLatin1String("br")) {
        return t.closing ? QString() : QStringLiteral("<br/>");
    }
    if (n == QLatin1String("hr")) {
        return QString();   // 单独的 <hr> 行走 LineHr；行内出现就当没有
    }
    if (n == QLatin1String("b") || n == QLatin1String("strong"))
        return t.closing ? QStringLiteral("</b>") : QStringLiteral("<b>");
    if (n == QLatin1String("i") || n == QLatin1String("em"))
        return t.closing ? QStringLiteral("</i>") : QStringLiteral("<i>");
    if (n == QLatin1String("u"))
        return t.closing ? QStringLiteral("</u>") : QStringLiteral("<u>");
    if (n == QLatin1String("s") || n == QLatin1String("del")
        || n == QLatin1String("strike"))
        return t.closing ? QStringLiteral("</s>") : QStringLiteral("<s>");
    if (n == QLatin1String("sup"))
        return t.closing ? QStringLiteral("</sup>") : QStringLiteral("<sup>");
    if (n == QLatin1String("sub"))
        return t.closing ? QStringLiteral("</sub>") : QStringLiteral("<sub>");
    if (n == QLatin1String("code") || n == QLatin1String("kbd")
        || n == QLatin1String("tt"))
        return t.closing ? QStringLiteral("</code>") : QStringLiteral("<code>");
    if (n == QLatin1String("a")) {
        if (t.closing)
            return QStringLiteral("</a>");
        const QString href = t.attrs.value(QStringLiteral("href"));
        if (href.isEmpty() || !safeHref(href))
            return QString();
        return QStringLiteral("<a href=\"%1\">").arg(href.toHtmlEscaped());
    }
    if (n == QLatin1String("mark")) {
        return t.closing ? QStringLiteral("</span>")
                         : QStringLiteral("<span style=\"background-color:#fff3a3; color:#17161a;\">");
    }
    if (n == QLatin1String("small")) {
        return t.closing ? QStringLiteral("</span>")
                         : QStringLiteral("<span style=\"font-size:smaller;\">");
    }
    if (n == QLatin1String("big")) {
        return t.closing ? QStringLiteral("</span>")
                         : QStringLiteral("<span style=\"font-size:larger;\">");
    }
    if (n == QLatin1String("font")) {
        if (t.closing)
            return QStringLiteral("</span>");
        const QString color = t.attrs.value(QStringLiteral("color")).trimmed();
        if (!color.isEmpty()) {
            bool safe = false;
            const QString st = safeStyle(QStringLiteral("color:") + color, &safe);
            if (safe)
                return QStringLiteral("<span style=\"%1;\">").arg(st);
        }
        return QStringLiteral("<span>");
    }
    if (n == QLatin1String("span")) {
        if (t.closing)
            return QStringLiteral("</span>");
        bool safe = false;
        const QString st = safeStyle(t.attrs.value(QStringLiteral("style")), &safe);
        if (safe)
            return QStringLiteral("<span style=\"%1;\">").arg(st);
        return QStringLiteral("<span>");
    }
    if (n == QLatin1String("img")) {
        if (t.closing)
            return QString();
        const QString alt = t.attrs.value(QStringLiteral("alt")).trimmed();
        return alt.isEmpty() ? I18n::translate(QStringLiteral("[图片]")) : alt.toHtmlEscaped();
    }
    if (n == QLatin1String("li")) {
        return t.closing ? QString() : QStringLiteral("• ");
    }
    if (n == QLatin1String("h1") || n == QLatin1String("h2")
        || n == QLatin1String("h3") || n == QLatin1String("h4")
        || n == QLatin1String("h5") || n == QLatin1String("h6"))
        return t.closing ? QStringLiteral("</b>") : QStringLiteral("<b>");
    if (isContainerTag(n) || n == QLatin1String("ul") || n == QLatin1String("ol")
        || n == QLatin1String("blockquote") || n == QLatin1String("table")
        || n == QLatin1String("thead") || n == QLatin1String("tbody")
        || n == QLatin1String("tr") || n == QLatin1String("td")
        || n == QLatin1String("th") || n == QLatin1String("details")
        || n == QLatin1String("summary"))
        return QString();

    *handled = false;
    return QString();
}

} // namespace

bool isContainerOnlyLine(const QString &trimmedLine)
{
    QString s = trimmedLine.trimmed();
    if (s.isEmpty() || !s.contains(QLatin1Char('<')))
        return false;

    static const QRegularExpression commentRe(
            QStringLiteral("<!--.*?-->"),
            QRegularExpression::DotMatchesEverythingOption);
    s.remove(commentRe);

    static const QRegularExpression tagRe(
            QStringLiteral("</?(?:%1|br)\\b[^>]*>").arg(QLatin1String(kContainerTags)),
            QRegularExpression::CaseInsensitiveOption);
    bool had = false;
    QString rest = s;
    rest.remove(tagRe);
    if (rest.size() != s.size())
        had = true;
    rest.remove(QRegularExpression(QStringLiteral("&nbsp;|&#160;|&#xA0;"),
                                   QRegularExpression::CaseInsensitiveOption));
    rest = rest.trimmed();
    // 允许行里只有空白；只要确实出现过容器标签，且删完标签什么都没剩
    // （比如只写了个 <br>），就当作无视觉输出的容器行。
    bool onlyWs = true;
    for (const QChar c : rest) {
        if (!c.isSpace()) {
            onlyWs = false;
            break;
        }
    }
    return had && onlyWs;
}

bool hasSupportedTag(const QString &line)
{
    static const QRegularExpression re(
            QStringLiteral("<\\s*/?\\s*(?:b|strong|i|em|u|s|del|strike|code|kbd|tt|a|span|font|mark|sup|sub|small|big|br|img|p|div|center|section|article|header|footer|main|aside|figure|figcaption|hr|h[1-6]|ul|ol|li|blockquote)\\b"),
            QRegularExpression::CaseInsensitiveOption);
    return re.match(line).hasMatch();
}

bool isHtmlHrLine(const QString &trimmedLine)
{
    static const QRegularExpression re(
            QStringLiteral("^<hr\\b[^>]*>\\s*$"),
            QRegularExpression::CaseInsensitiveOption);
    return re.match(trimmedLine.trimmed()).hasMatch();
}

bool isHtmlImageLine(const QString &trimmedLine)
{
    QString s = trimmedLine.trimmed();
    if (!s.contains(QLatin1String("<img"), Qt::CaseInsensitive))
        return false;
    static const QRegularExpression commentRe(
            QStringLiteral("<!--.*?-->"),
            QRegularExpression::DotMatchesEverythingOption);
    s.remove(commentRe);
    static const QRegularExpression tagRe(QStringLiteral("<[^>]*>"));
    QString rest = s;
    rest.remove(tagRe);
    rest.remove(QRegularExpression(QStringLiteral("&nbsp;|&#160;|&#xA0;"),
                                   QRegularExpression::CaseInsensitiveOption));
    return rest.trimmed().isEmpty();
}

QVector<ImageSpec> parseImages(const QString &line)
{
    QVector<ImageSpec> out;
    QString s = line;
    static const QRegularExpression commentRe(
            QStringLiteral("<!--.*?-->"),
            QRegularExpression::DotMatchesEverythingOption);
    s.remove(commentRe);

    static const QRegularExpression imgRe(
            QStringLiteral("<img\\b[^>]*>"),
            QRegularExpression::CaseInsensitiveOption);

    auto parseLen = [](const QString &v, int *px, double *pct) {
        static const QRegularExpression lenRe(
                QStringLiteral("^\\s*([0-9]+(?:\\.[0-9]+)?)\\s*(%|px)?\\s*$"),
                QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch m = lenRe.match(v);
        if (!m.hasMatch())
            return;
        const double num = m.captured(1).toDouble();
        if (num <= 0)
            return;
        if (m.captured(2) == QLatin1String("%")) {
            if (pct)
                *pct = num;
        } else if (px) {
            *px = qRound(num);
        }
    };

    auto it = imgRe.globalMatch(s);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString tagText = m.captured(0);
        const int gt = int(tagText.lastIndexOf(QLatin1Char('>')));
        if (gt <= 1)
            continue;
        const TagInfo t = parseTag(tagText.mid(1, gt - 1));
        if (!t.valid || t.closing)
            continue;
        ImageSpec spec;
        spec.src = t.attrs.value(QStringLiteral("src")).trimmed();
        if (spec.src.isEmpty())
            continue;
        spec.src.replace(QLatin1String("&amp;"), QLatin1String("&"));
        spec.alt = t.attrs.value(QStringLiteral("alt")).trimmed();
        parseLen(t.attrs.value(QStringLiteral("width")), &spec.width,
                 &spec.widthPercent);
        parseLen(t.attrs.value(QStringLiteral("height")), &spec.height,
                 &spec.heightPercent);
        // 有些写法把尺寸写在 style 里：style="width:49%;height:auto"
        if (spec.width == 0 && spec.widthPercent <= 0.0
            || spec.height == 0 && spec.heightPercent <= 0.0) {
            const QString style = t.attrs.value(QStringLiteral("style"));
            if (!style.isEmpty()) {
                const QStringList decls = style.split(QLatin1Char(';'), Qt::SkipEmptyParts);
                for (const QString &decl : decls) {
                    const int colon = int(decl.indexOf(QLatin1Char(':')));
                    if (colon <= 0)
                        continue;
                    const QString prop = decl.left(colon).trimmed().toLower();
                    const QString val = decl.mid(colon + 1).trimmed();
                    if (prop == QLatin1String("width") && spec.width == 0
                        && spec.widthPercent <= 0.0)
                        parseLen(val, &spec.width, &spec.widthPercent);
                    else if (prop == QLatin1String("height") && spec.height == 0
                             && spec.heightPercent <= 0.0)
                        parseLen(val, &spec.height, &spec.heightPercent);
                }
            }
        }
        out.append(spec);
    }
    return out;
}

QString renderInline(const QString &text)
{
    if (text.isEmpty())
        return {};
    // 没有 '<' 也没有 '&' 时走快路径，纯文本只做一次转义。
    if (!text.contains(QLatin1Char('<')) && !text.contains(QLatin1Char('&')))
        return text.toHtmlEscaped();

    QString out;
    out.reserve(text.size() + 16);
    const int n = text.size();
    int i = 0;
    while (i < n) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('<')) {
            if (text.mid(i, 4) == QLatin1String("<!--")) {
                const int end = int(text.indexOf(QLatin1String("-->"), i + 4));
                if (end >= 0) {
                    i = end + 3;
                    continue;
                }
            }
            const int j = findTagEnd(text, i + 1);
            if (j > i) {
                const TagInfo t = parseTag(text.mid(i + 1, j - i - 1));
                if (t.valid) {
                    bool handled = false;
                    const QString converted = convertTag(t, &handled);
                    if (handled) {
                        out += converted;
                        i = j + 1;
                        continue;
                    }
                }
                out += text.mid(i, j - i + 1).toHtmlEscaped();
                i = j + 1;
                continue;
            }
            out += QStringLiteral("&lt;");
            ++i;
            continue;
        }
        if (c == QLatin1Char('&')) {
            const int semi = int(text.indexOf(QLatin1Char(';'), i + 1));
            if (semi > i + 1 && semi - i <= 12) {
                const QString ent = text.mid(i, semi - i + 1);
                static const QRegularExpression entRe(
                        QStringLiteral("^&(?:#[0-9]{1,7}|#x[0-9a-fA-F]{1,6}|[a-zA-Z][a-zA-Z0-9]{1,10});$"));
                if (entRe.match(ent).hasMatch()) {
                    out += ent;
                    i = semi + 1;
                    continue;
                }
            }
            out += QStringLiteral("&amp;");
            ++i;
            continue;
        }
        const int start = i;
        while (i < n && text.at(i) != QLatin1Char('<') && text.at(i) != QLatin1Char('&'))
            ++i;
        out += text.mid(start, i - start).toHtmlEscaped();
    }
    return out;
}

} // namespace HtmlCompat
} // namespace LiteMark