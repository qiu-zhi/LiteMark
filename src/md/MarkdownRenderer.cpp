#include "MarkdownRenderer.h"

#include "CodeHighlighter.h"
#include "HtmlCompat.h"
#include "app/AppSettings.h"
#include "app/I18n.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QTextDocumentFragment>
#include <QUrl>

extern "C" {
#include "md4c.h"
}

namespace LiteMark {

namespace {

QString cssColor(const QColor &c)
{
    return c.name(QColor::HexRgb);
}

QString cssFamily(const QString &family, const QString &fallback)
{
    QString f = family.trimmed();
    if (f.isEmpty())
        f = fallback;
    f.replace(QLatin1Char('\''), QStringLiteral("\\'"));
    return QStringLiteral("'%1'").arg(f);
}

QString attrString(const MD_ATTRIBUTE &a)
{
    if (!a.text || a.size == 0)
        return {};
    return QString::fromUtf8(a.text, int(a.size));
}

// CSDN / 掘金导出文章时会把图片写成 ![alt](https://…/a.gif =700x)，
// 尺寸提示用空格跟在地后面。Markdown 的链接目标不允许裸空格，md4c 认不出
// 这是图片，会原样吐成文本加自动链接 —— 预览里满篇图片变成一串源码，
// 看着就像内容断了一半。
//
// 这里把尺寸提示挪进 title（![alt](url "=700")），既让 md4c 重新认出图片，
// 又把宽度保留下来：md4c 能读到 MD_SPAN_IMG_DETAIL::title，渲染时就能
// 输出 <img width="700">，图片不会被一律拉满到可用宽度。
QString imageSizeToTitle(const QString &line)
{
    static const QRegularExpression re(
            QStringLiteral("(!?\\[[^\\]]*\\]\\()\\s*([^)\\s]+)\\s+=\\s*(\\d+)(?:x\\d*)?\\s*(\\))"));
    QString out = line;
    out.replace(re, QStringLiteral("\\1\\2 \"=\\3\"\\4"));
    return out;
}

// 很多 Markdown 文章用裸 HTML 排版图片（<p align=center><img ...></p>）。
// md4c 在禁用 HTML 时会把它们当普通文本，这里把 <img> 转成 Markdown 图片，
// 并去掉 p/div/br 这些外壳，让网络图片也能进入正常的图片渲染流程。
// 只在围栏代码块之外处理，避免改坏代码示例。
QString expandHtmlImages(const QString &markdown)
{
    static const QRegularExpression imgRe(
            QStringLiteral("<img\\b[^>]*\\bsrc\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s>]+))[^>]*>"),
            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression brRe(QStringLiteral("<br\\s*/?>"),
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression shellRe(
            QStringLiteral("</?(?:p|div|center)\\b[^>]*>"),
            QRegularExpression::CaseInsensitiveOption);

    QStringList lines = markdown.split(QLatin1Char('\n'));
    bool inFence = false;
    for (QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QLatin1String("```")) || trimmed.startsWith(QLatin1String("~~~"))) {
            inFence = !inFence;
            continue;
        }
        if (inFence)
            continue;

        if (line.contains(QLatin1String("<img"), Qt::CaseInsensitive)) {
            QString out;
            qsizetype last = 0;
            auto it = imgRe.globalMatch(line);
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                out += line.mid(last, m.capturedStart() - last);
                QString src = m.captured(1);
                if (src.isEmpty())
                    src = m.captured(2);
                if (src.isEmpty())
                    src = m.captured(3);
                src.replace(QLatin1String("&amp;"), QLatin1String("&"));
                if (!src.isEmpty())
                    out += I18n::translate(QStringLiteral(" ![图片](<%1>) ")).arg(src);
                last = m.capturedEnd();
            }
            out += line.mid(last);
            line = out;
        }

        line.replace(brRe, QStringLiteral("\n"));
        line.remove(shellRe);
        line = imageSizeToTitle(line);
    }
    return lines.join(QLatin1Char('\n'));
}

// 编辑器认 7~9 级标题（见 MarkdownLines.h 的 LineH7~LineH9），但导出走的 md4c
// 严格按 CommonMark，只认 1~6：7 个 '#' 会被当成普通段落，导出结果里露出一串
// "####### 标题"。这里在交给 md4c 之前把 7~9 个 '#' 折成 6 个 —— 至少还是标题，
// 不会变成字面量。源文件不动，只影响导出。
QString clampDeepHeadings(const QString &md)
{
    // 绝大多数文档没有 7 个连续 '#'：快路径直接返回原串（隐式共享，零拷贝）。
    if (!md.contains(QLatin1String("#######")))
        return md;

    QString out = md;
    int pos = 0;
    while (pos < out.size()) {
        int nl = out.indexOf(QLatin1Char('\n'), pos);
        const int end = (nl < 0) ? int(out.size()) : nl;
        int i = pos;
        while (i < end && out.at(i) == QLatin1Char('#'))
            ++i;
        const int run = i - pos;
        if (run > 6 && i < end
            && (out.at(i) == QLatin1Char(' ') || out.at(i) == QLatin1Char('\t'))) {
            out.remove(pos, run - 6);
            nl = out.indexOf(QLatin1Char('\n'), pos);   // 行变短了，重取行尾
        }
        if (nl < 0)
            break;
        pos = nl + 1;
    }
    return out;
}

QString resolveSrc(const QString &src, const QUrl &base){
    QString s = src.trimmed();
    if (s.isEmpty())
        return s;
    // 纯锚点（#标题）不是文件路径，交给预览自己处理，不能拼到 base 上。
    if (s.startsWith(QLatin1Char('#')))
        return s;
    if (s.startsWith(QLatin1String("http://")) || s.startsWith(QLatin1String("https://"))
        || s.startsWith(QLatin1String("data:")) || s.startsWith(QLatin1String("qrc:"))
        || s.startsWith(QLatin1String("file:"))) {
        // 兜底：URL 里不该出现裸空格。导出工具留下的 " =700x" 若没被
        // imageSizeToTitle 拦住，这里再截一次，避免整张图 404。
        const qsizetype space = s.indexOf(QLatin1Char(' '));
        if (space > 0 && !s.startsWith(QLatin1String("data:")))
            s = s.left(space);
        return s;
    }
    // 协议相对地址（//cdn.example.com/a.png）在 Markdown 里很常见；
    // QUrl 会把它当成本地路径，必须显式补上 https。
    if (s.startsWith(QLatin1String("//")))
        return QStringLiteral("https:") + s;
#ifdef Q_OS_WIN
    // QUrl 会把盘符当成 scheme（C:/a.png -> scheme "c"），导致绝对路径
    // 既不会被 baseUrl 解析，还会被转成小写盘符。先按本地文件处理。
    const bool drivePath = s.size() >= 3 && s.at(0).isLetter()
            && s.at(1) == QLatin1Char(':')
            && (s.at(2) == QLatin1Char('/') || s.at(2) == QLatin1Char('\\'));
    const bool uncPath = s.startsWith(QLatin1String("\\\\"));
    if (drivePath || uncPath)
        return QUrl::fromLocalFile(QDir::fromNativeSeparators(s)).toString();
#endif
    s.replace(QLatin1Char('\\'), QLatin1Char('/'));
    QUrl u(s);
    if (u.isRelative() && base.isValid())
        u = base.resolved(u);
    return u.toString();
}

QString embedImage(const QString &src, const QUrl &base)
{
    QString s = src;
    if (s.startsWith(QLatin1String("file:"))) {
        s = QUrl(s).toLocalFile();
    } else if (QUrl(s).isRelative() && base.isValid() && base.isLocalFile()) {
        s = QDir(base.toLocalFile()).filePath(s);
    }
    QFileInfo fi(s);
    if (!fi.exists() || fi.size() > 16 * 1024 * 1024)
        return src;
    QImage img(s);
    if (img.isNull())
        return src;
    const QByteArray suffix = fi.suffix().toLower().toLatin1();
    const char *fmt = (suffix == "jpg" || suffix == "jpeg") ? "JPG"
                      : (suffix == "webp")                ? "WEBP"
                      : (suffix == "gif")                 ? "GIF"
                                                          : "PNG";
    const auto encode = [](const QImage &image, const char *format, QByteArray *out) {
        QBuffer buffer(out);
        buffer.open(QIODevice::WriteOnly);
        return image.save(&buffer, format);
    };
    QByteArray data;
    QByteArray actual(fmt);
    // GIF/WebP 的写入支持取决于随包的 imageformats 插件；插件缺失时退回 PNG，
    // 至少保证导出的 HTML 自包含，而不是留下指向本机的相对路径。
    if (!encode(img, fmt, &data)) {
        data.clear();
        actual = "PNG";
        if (!encode(img, "PNG", &data))
            return src;
    }
    return QStringLiteral("data:image/%1;base64,%2")
            .arg(QString::fromLatin1(actual).toLower(), QString::fromLatin1(data.toBase64()));
}

struct RenderState {
    const RenderTheme *theme = nullptr;
    QUrl base;
    bool embedImages = false;
    QString out;
    QString code;
    QString codeLang;
    bool inCode = false;
    int quoteDepth = 0;
    int footnoteDepth = 0;
    int imgDepth = 0;
    QString imgSrc;
    int imgWidth = 0;
    // 表格行号，用来给偶数行加斑马纹
    int tableRow = 0;
    QString imgAlt;
    bool listItemTask = false;
};

// 把引用层级编码进块格式（-qt-user-state 是 Qt 富文本认识的私有属性）。
// Qt 没有 blockquote 的边框和连续底色：它只会把背景刷到里面每个段落上，
// 段落之间的间距就成了白缝。预览层拿到这个层级后，自己把连续引用画成
// 一条通栏底带 + 左侧竖线；导出 HTML/PDF 仍走 inline 样式。
QString quoteMarker(const RenderState &st)
{
    if (st.quoteDepth <= 0)
        return {};
    return QStringLiteral("-qt-user-state:%1;").arg(st.quoteDepth);
}

QString paragraphStyle(const RenderState &st)
{
    const QString color = st.quoteDepth > 0 ? cssColor(st.theme->quoteText)
                                            : cssColor(st.theme->text);
    return QStringLiteral("margin-top:0; margin-bottom:20px; line-height:1.75; color:%1;%2")
            .arg(color, quoteMarker(st));
}

QString headingStyle(const RenderState &st, int level)
{
    // 掘金的比例：h1 只有正文 1.5 倍，往下每级约 1.1 倍。
    // 这里的 margin 是 Qt 侧的：相邻块的间距等于上块 bottom + 下块 top，
    // 掘金 CSS 里 35px 的上边距是折叠后的结果，所以标题 top 取 18 左右。
    static const double scale[7] = { 0, 1.5, 1.375, 1.25, 1.125, 1.0625, 1.0 };
    const int size = qMax(12, int(qRound(st.theme->bodySize * scale[qBound(1, level, 6)])));
    QString extra;
    if (level == 2)
        extra = QStringLiteral("border-bottom:1px solid %1; padding-bottom:10px;")
                        .arg(cssColor(st.theme->border));
    return QStringLiteral("font-size:%1px; font-weight:600; color:%2; "
                          "margin-top:%3px; margin-bottom:%4px; %5%6")
            .arg(size)
            .arg(cssColor(st.theme->text))
            .arg(level <= 2 ? 18 : 14)
            .arg(10)
            .arg(extra, quoteMarker(st));
}

HighlightPalette paletteFrom(const RenderTheme &t)
{
    HighlightPalette p;
    p.keyword = t.kw;
    p.string = t.string;
    p.comment = t.comment;
    p.number = t.number;
    p.type = t.type;
    p.literal = t.literal;
    p.preproc = t.preproc;
    p.plain = t.codeText;
    return p;
}

int enterBlock(MD_BLOCKTYPE type, void *detail, void *userdata)
{
    auto *st = static_cast<RenderState *>(userdata);
    const RenderTheme &t = *st->theme;
    switch (type) {
    case MD_BLOCK_DOC:
        break;
    case MD_BLOCK_QUOTE:
        ++st->quoteDepth;
        st->out += QStringLiteral("<blockquote style=\"margin-top:0; margin-bottom:20px; "
                                  "margin-left:0; border-left:4px solid %1; padding-left:18px; "
                                  "color:%2; background-color:%3;\">")
                           .arg(cssColor(t.quoteBar), cssColor(t.quoteText), cssColor(t.quoteBg));
        break;
    case MD_BLOCK_UL:
        st->out += QStringLiteral("<ul style=\"margin-top:0; margin-bottom:16px;%1\">")
                           .arg(quoteMarker(*st));
        break;
    case MD_BLOCK_OL: {
        unsigned start = 1;
        if (detail)
            start = static_cast<MD_BLOCK_OL_DETAIL *>(detail)->start;
        st->out += QStringLiteral("<ol start=\"%1\" style=\"margin-top:0; margin-bottom:16px;%2\">")
                           .arg(start)
                           .arg(quoteMarker(*st));
        break;
    }
    case MD_BLOCK_LI: {
        auto *li = static_cast<MD_BLOCK_LI_DETAIL *>(detail);
        st->listItemTask = li && li->is_task;
        st->out += QStringLiteral("<li style=\"margin-bottom:2px;%1\">").arg(quoteMarker(*st));
        if (st->listItemTask) {
            const bool checked = li->task_mark == QLatin1Char('x') || li->task_mark == QLatin1Char('X');
            st->out += QStringLiteral("<span style=\"color:%1; font-weight:600;\">%2</span> ")
                               .arg(cssColor(t.link), checked ? QStringLiteral("☑")
                                                              : QStringLiteral("☐"));
        }
        break;
    }
    case MD_BLOCK_HR:
        st->out += QStringLiteral("<hr style=\"border-top:1px solid %1; margin-top:16px; "
                                  "margin-bottom:16px;\">")
                           .arg(cssColor(t.border));
        break;
    case MD_BLOCK_H: {
        int level = 1;
        if (detail)
            level = int(static_cast<MD_BLOCK_H_DETAIL *>(detail)->level);
        level = qBound(1, level, 6);
        st->out += QStringLiteral("<h%1 style=\"%2\">").arg(level).arg(headingStyle(*st, level));
        break;
    }
    case MD_BLOCK_CODE: {
        st->inCode = true;
        st->code.clear();
        st->codeLang.clear();
        if (detail) {
            auto *cd = static_cast<MD_BLOCK_CODE_DETAIL *>(detail);
            st->codeLang = attrString(cd->lang);
            if (st->codeLang.isEmpty())
                st->codeLang = attrString(cd->info);
        }
        break;
    }
    case MD_BLOCK_HTML:
        break;
    case MD_BLOCK_P:
        // 脚注定义的正文段落由外层 <div> 承载，避免生成嵌套 <p>。
        if (st->footnoteDepth == 0)
            st->out += QStringLiteral("<p style=\"%1\">").arg(paragraphStyle(*st));
        break;
    case MD_BLOCK_TABLE:
        // Qt 富文本不认 td 的内联 border（只认 <table border>），
        // 所以表格线必须靠 border 属性带出来；style 里的 border-collapse
        // 是留给导出 HTML 的，QTextDocument 会忽略。
        // 字号按掘金压到正文的四分之三，表格才不会比正文还抢眼。
        st->tableRow = 0;
        st->out += QStringLiteral("<table width=\"100%\" border=\"1\" cellspacing=\"0\" "
                                  "cellpadding=\"8\" style=\"border-collapse:collapse; "
                                  "margin-top:6px; margin-bottom:20px; font-size:%1px;%2\">")
                           .arg(qMax(11, int(qRound(st->theme->bodySize * 0.78))))
                           .arg(quoteMarker(*st));
        break;
    case MD_BLOCK_THEAD:
    case MD_BLOCK_TBODY:
        break;
    case MD_BLOCK_TR:
        ++st->tableRow;
        // 掘金的斑马纹：偶数行浅底，靠行背景而不是单元格背景实现
        if (st->tableRow % 2 == 0)
            st->out += QStringLiteral("<tr bgcolor=\"%1\">")
                               .arg(cssColor(st->theme->tableRowAlt));
        else
            st->out += QStringLiteral("<tr>");
        break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD: {
        QString align;
        if (detail) {
            switch (static_cast<MD_BLOCK_TD_DETAIL *>(detail)->align) {
            case MD_ALIGN_LEFT:
                align = QStringLiteral("left");
                break;
            case MD_ALIGN_CENTER:
                align = QStringLiteral("center");
                break;
            case MD_ALIGN_RIGHT:
                align = QStringLiteral("right");
                break;
            default:
                // 没写冒号的分隔行（`|---|`）默认**居中**，和预览一致。
                // GFM 的默认是左对齐，但这边两边都是自己画的，统一成"居中"更像
                // 中文文档里的表格习惯；想强制左对齐就写 `:---`。
                align = QStringLiteral("center");
                break;
            }
        }
        // 表头必须输出 <th>：QTextDocument 只对 th 应用表头底色，
        // 用 <td> 冒充会让导出的 PDF/HTML 丢掉表头样式。
        const bool header = (type == MD_BLOCK_TH);
        const QString tag = header ? QStringLiteral("th") : QStringLiteral("td");
        const QString bg = header
                ? QStringLiteral(" bgcolor=\"%1\"").arg(cssColor(t.tableHeaderBg))
                : QString();
        st->out += QStringLiteral("<%1%2%3 style=\"border:1px solid %4; "
                                  "padding:8px 10px; %5\">")
                           .arg(tag,
                                align.isEmpty() ? QString()
                                                : QStringLiteral(" align=\"%1\"").arg(align),
                                bg,
                                cssColor(t.border),
                                header ? QStringLiteral("font-weight:600;") : QString());
        break;
    }
    case MD_BLOCK_FOOTNOTE_DEF_SECTION:
        st->out += QStringLiteral("<hr style=\"border-top:1px solid %1; margin-top:18px;\">")
                           .arg(cssColor(t.border));
        break;
    case MD_BLOCK_FOOTNOTE_DEF: {
        unsigned id = 0;
        if (detail)
            id = static_cast<MD_BLOCK_FOOTNOTE_DEF_DETAIL *>(detail)->id;
        st->out += QStringLiteral("<div style=\"font-size:85%; color:%1; margin-top:2px; "
                                  "margin-bottom:2px;\">[%2] ")
                           .arg(cssColor(t.muted))
                           .arg(id);
        ++st->footnoteDepth;
        break;
    }
    case MD_BLOCK_ADMONITION: {
        QString kind = QStringLiteral("note");
        if (detail)
            kind = attrString(static_cast<MD_BLOCK_ADMONITION_DETAIL *>(detail)->type);
        QString label = kind;
        if (kind == QLatin1String("note"))
            label = I18n::translate(QStringLiteral("注意"));
        else if (kind == QLatin1String("tip"))
            label = I18n::translate(QStringLiteral("提示"));
        else if (kind == QLatin1String("important"))
            label = I18n::translate(QStringLiteral("重要"));
        else if (kind == QLatin1String("warning"))
            label = I18n::translate(QStringLiteral("警告"));
        else if (kind == QLatin1String("caution"))
            label = I18n::translate(QStringLiteral("小心"));
        st->out += QStringLiteral("<blockquote style=\"margin-top:6px; margin-bottom:12px; "
                                  "margin-left:6px; border-left:3px solid %1; padding-left:10px;\">"
                                  "<p style=\"margin-top:0; margin-bottom:6px; font-weight:600; "
                                  "color:%2;\">%3</p>")
                           .arg(cssColor(t.link), cssColor(t.link), label.toHtmlEscaped());
        break;
    }
    case MD_BLOCK_BLANK:
        break;
    }
    return 0;
}

int leaveBlock(MD_BLOCKTYPE type, void *detail, void *userdata)
{
    auto *st = static_cast<RenderState *>(userdata);
    const RenderTheme &t = *st->theme;
    switch (type) {
    case MD_BLOCK_DOC:
        break;
    case MD_BLOCK_QUOTE:
        st->out += QStringLiteral("</blockquote>");
        --st->quoteDepth;
        break;
    case MD_BLOCK_UL:
        st->out += QStringLiteral("</ul>");
        break;
    case MD_BLOCK_OL:
        st->out += QStringLiteral("</ol>");
        break;
    case MD_BLOCK_LI:
        st->out += QStringLiteral("</li>");
        st->listItemTask = false;
        break;
    case MD_BLOCK_HR:
        break;
    case MD_BLOCK_H: {
        int level = 1;
        if (detail)
            level = int(static_cast<MD_BLOCK_H_DETAIL *>(detail)->level);
        level = qBound(1, level, 6);
        st->out += QStringLiteral("</h%1>").arg(level);
        break;
    }
    case MD_BLOCK_CODE: {
        st->inCode = false;
        const HighlightPalette pal = paletteFrom(t);
        const QString codeHtml = CodeHighlighter::toHtml(st->code, st->codeLang, pal);
        QString lang;
        if (!st->codeLang.isEmpty())
            lang = QStringLiteral("<p style=\"margin:0 0 6px 0; font-size:11px; color:%1;\">%2</p>")
                           .arg(cssColor(t.muted), st->codeLang.toHtmlEscaped());
        st->out += QStringLiteral("%1<pre style=\"margin-top:6px; margin-bottom:14px; "
                                  "background-color:%2; padding:10px; white-space:pre-wrap; "
                                  "font-family:%3; font-size:%4px; color:%5;%7\">%6</pre>")
                           .arg(lang, cssColor(t.codeBg),
                                cssFamily(t.monoFamily, QStringLiteral("Consolas")))
                           .arg(t.codeSize)
                           .arg(cssColor(t.codeText), codeHtml, quoteMarker(*st));
        st->code.clear();
        st->codeLang.clear();
        break;
    }
    case MD_BLOCK_HTML:
        break;
    case MD_BLOCK_P:
        if (st->footnoteDepth == 0)
            st->out += QStringLiteral("</p>");
        break;
    case MD_BLOCK_TABLE:
        st->out += QStringLiteral("</table>");
        break;
    case MD_BLOCK_THEAD:
    case MD_BLOCK_TBODY:
        break;
    case MD_BLOCK_TR:
        st->out += QStringLiteral("</tr>");
        break;
    case MD_BLOCK_TH:
        st->out += QStringLiteral("</th>");
        break;
    case MD_BLOCK_TD:
        st->out += QStringLiteral("</td>");
        break;
    case MD_BLOCK_FOOTNOTE_DEF_SECTION:
        break;
    case MD_BLOCK_FOOTNOTE_DEF:
        st->out += QStringLiteral("</div>");
        st->footnoteDepth = qMax(0, st->footnoteDepth - 1);
        break;
    case MD_BLOCK_ADMONITION:
        st->out += QStringLiteral("</blockquote>");
        break;
    case MD_BLOCK_BLANK:
        break;
    }
    return 0;
}

int enterSpan(MD_SPANTYPE type, void *detail, void *userdata)
{
    auto *st = static_cast<RenderState *>(userdata);
    const RenderTheme &t = *st->theme;
    // 图片替代文本内部的强调/代码/链接只收集纯文本，不输出 HTML，
    // 否则会出现 <i></i><img> 这类空标签。
    if (st->imgDepth > 0 && type != MD_SPAN_IMG)
        return 0;
    switch (type) {
    case MD_SPAN_EM:
        st->out += QStringLiteral("<i>");
        break;
    case MD_SPAN_STRONG:
        st->out += QStringLiteral("<b>");
        break;
    case MD_SPAN_A: {
        auto *a = static_cast<MD_SPAN_A_DETAIL *>(detail);
        // 相对链接必须按文档目录解析，否则预览里点 ./other.md 会被当成
        // 当前工作目录下的文件。绝对 URL 解析后保持不变。
        const QString href = resolveSrc(attrString(a->href), st->base);
        // 链接只带颜色：Qt 解析富文本时会给 <a> 补上下划线，这里不写 text-decoration，
        // 由 MarkdownPreviewItem 用默认样式表统一关掉，避免排版后再逐条改格式。
        st->out += QStringLiteral("<a href=\"%1\" style=\"color:%2;\">")
                           .arg(href.toHtmlEscaped(), cssColor(t.link));
        break;
    }
    case MD_SPAN_IMG: {
        auto *img = static_cast<MD_SPAN_IMG_DETAIL *>(detail);
        if (st->imgDepth == 0) {
            st->imgSrc = resolveSrc(attrString(img->src), st->base);
            st->imgAlt.clear();
            st->imgWidth = 0;
            // 尺寸提示在 imageSizeToTitle 里被挪进了 title：`"=700"`。
            static const QRegularExpression sizeRe(QStringLiteral("^=\\s*(\\d+)$"));
            const QRegularExpressionMatch m = sizeRe.match(attrString(img->title).trimmed());
            if (m.hasMatch())
                st->imgWidth = m.captured(1).toInt();
        }
        ++st->imgDepth;
        break;
    }
    case MD_SPAN_CODE:
        st->out += QStringLiteral("<code style=\"background-color:%1; color:%2; "
                                  "font-family:%3; font-size:90%; padding:1px 3px;\">")
                           .arg(cssColor(t.inlineCodeBg), cssColor(t.inlineCodeText),
                                cssFamily(t.monoFamily, QStringLiteral("Consolas")));
        break;
    case MD_SPAN_DEL:
        st->out += QStringLiteral("<s>");
        break;
    case MD_SPAN_INS:
        st->out += QStringLiteral("<u>");
        break;
    case MD_SPAN_U:
        st->out += QStringLiteral("<u>");
        break;
    case MD_SPAN_MARK:
        st->out += QStringLiteral("<span style=\"background-color:%1; color:%2;\">")
                           .arg(cssColor(t.tableHeaderBg), cssColor(t.text));
        break;
    case MD_SPAN_SUPERSCRIPT:
        st->out += QStringLiteral("<sup>");
        break;
    case MD_SPAN_SUBSCRIPT:
        st->out += QStringLiteral("<sub>");
        break;
    case MD_SPAN_SPOILER:
        st->out += QStringLiteral("<span style=\"background-color:%1; color:%1;\">")
                           .arg(cssColor(t.muted));
        break;
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY:
        st->out += QStringLiteral("<code style=\"color:%1; font-family:%2;\">")
                           .arg(cssColor(t.codeText),
                                cssFamily(t.monoFamily, QStringLiteral("Consolas")));
        break;
    case MD_SPAN_WIKILINK:
        st->out += QStringLiteral("<span style=\"color:%1;\">").arg(cssColor(t.link));
        break;
    case MD_SPAN_FOOTNOTE_REF: {
        unsigned id = 0;
        if (detail)
            id = static_cast<MD_SPAN_FOOTNOTE_REF_DETAIL *>(detail)->id;
        st->out += QStringLiteral("<sup style=\"color:%1; font-size:80%;\">[%2]</sup>")
                           .arg(cssColor(t.link))
                           .arg(id);
        break;
    }
    }
    return 0;
}

int leaveSpan(MD_SPANTYPE type, void *detail, void *userdata)
{
    auto *st = static_cast<RenderState *>(userdata);
    const RenderTheme &t = *st->theme;
    if (st->imgDepth > 0 && type != MD_SPAN_IMG)
        return 0;
    switch (type) {
    case MD_SPAN_EM:
        st->out += QStringLiteral("</i>");
        break;
    case MD_SPAN_STRONG:
        st->out += QStringLiteral("</b>");
        break;
    case MD_SPAN_A:
        st->out += QStringLiteral("</a>");
        break;
    case MD_SPAN_IMG: {
        --st->imgDepth;
        if (st->imgDepth == 0) {
            const QString alt = st->imgAlt.toHtmlEscaped();
            if (st->imgSrc.isEmpty()) {
                st->out += QStringLiteral("<span style=\"color:%1;\">%2</span>")
                                   .arg(cssColor(t.muted),
                                        alt.isEmpty() ? I18n::translate(QStringLiteral("[图片]")) : alt);
            } else {
                QString src = st->imgSrc;
                if (st->embedImages)
                    src = embedImage(src, st->base);
                QString size;
                if (st->imgWidth > 0)
                    size = QStringLiteral(" width=\"%1\"").arg(st->imgWidth);
                // 远程图片也输出 <img>，由预览组件异步下载后注入图片资源；
                // 导出 HTML 时浏览器会自行加载。
                st->out += QStringLiteral("<img src=\"%1\" alt=\"%2\"%3>")
                                   .arg(src.toHtmlEscaped(), alt, size);
            }
        }
        break;
    }
    case MD_SPAN_CODE:
        st->out += QStringLiteral("</code>");
        break;
    case MD_SPAN_DEL:
        st->out += QStringLiteral("</s>");
        break;
    case MD_SPAN_INS:
    case MD_SPAN_U:
        st->out += QStringLiteral("</u>");
        break;
    case MD_SPAN_MARK:
        st->out += QStringLiteral("</span>");
        break;
    case MD_SPAN_SUPERSCRIPT:
        st->out += QStringLiteral("</sup>");
        break;
    case MD_SPAN_SUBSCRIPT:
        st->out += QStringLiteral("</sub>");
        break;
    case MD_SPAN_SPOILER:
        st->out += QStringLiteral("</span>");
        break;
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY:
        st->out += QStringLiteral("</code>");
        break;
    case MD_SPAN_WIKILINK:
        st->out += QStringLiteral("</span>");
        break;
    case MD_SPAN_FOOTNOTE_REF:
        break;
    }
    return 0;
}

int onText(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *userdata)
{
    auto *st = static_cast<RenderState *>(userdata);
    const QString s = QString::fromUtf8(text, int(size));
    if (st->inCode) {
        if (type == MD_TEXT_CODE || type == MD_TEXT_NORMAL)
            st->code += s;
        return 0;
    }
    if (st->imgDepth > 0) {
        if (type == MD_TEXT_NORMAL) {
            st->imgAlt += s;
        } else if (type == MD_TEXT_ENTITY) {
            // 实体在 alt 中只保留解码后的字符，最终统一做一次 HTML 转义。
            st->imgAlt += QTextDocumentFragment::fromHtml(s).toPlainText();
        } else if (type == MD_TEXT_BR || type == MD_TEXT_SOFTBR) {
            st->imgAlt += QLatin1Char(' ');
        }
        return 0;
    }
    switch (type) {
    case MD_TEXT_NORMAL: {
        // md4c 禁了 HTML span，标签被当成普通文本；这里统一走 HtmlCompat：
        // 基本标签（<b>/<u>/<a>/<span>/<br> 等）还原成安全富文本，
        // 未支持的标签（<script> 等）仍然按普通文字转义，不会漏进导出结果。
        st->out += HtmlCompat::renderInline(s);
        break;
    }
    case MD_TEXT_NULLCHAR:
        st->out += QStringLiteral("&#xfffd;");
        break;
    case MD_TEXT_BR:
        st->out += QStringLiteral("<br>");
        break;
    case MD_TEXT_SOFTBR:
        st->out += QStringLiteral("\n");
        break;
    case MD_TEXT_ENTITY:
        st->out += s;
        break;
    case MD_TEXT_CODE:
        st->out += CodeHighlighter::escapeHtml(s);
        break;
    case MD_TEXT_HTML:
        break;
    case MD_TEXT_LATEXMATH:
        st->out += CodeHighlighter::escapeHtml(s);
        break;
    }
    return 0;
}

void onDebugLog(const char *msg, void *)
{
    if (qEnvironmentVariableIsSet("LITEMARK_MD_DEBUG"))
        qWarning("md4c: %s", msg);
}

QString renderBody(const QString &markdown, const RenderState &state)
{
    const QByteArray utf8 = expandHtmlImages(clampDeepHeadings(markdown)).toUtf8();
    MD_PARSER parser{};
    parser.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTMLBLOCKS | MD_FLAG_NOHTMLSPANS;
    parser.enter_block = &enterBlock;
    parser.leave_block = &leaveBlock;
    parser.enter_span = &enterSpan;
    parser.leave_span = &leaveSpan;
    parser.text = &onText;
    parser.debug_log = &onDebugLog;
    parser.syntax = nullptr;

    RenderState st = state;
    md_parse(utf8.constData(), MD_SIZE(utf8.size()), &parser, &st);

    return st.out;
}

QString bodyStyle(const RenderTheme &t)
{
    return QStringLiteral("margin:0; padding:0; color:%1; background-color:%2; "
                          "font-family:%3; font-size:%4px;")
            .arg(cssColor(t.text),
                 t.pageBg.isValid() ? cssColor(t.pageBg) : QStringLiteral("transparent"))
            .arg(cssFamily(t.bodyFamily, QStringLiteral("Segoe UI")))
            .arg(t.bodySize);
}

} // namespace

RenderTheme MarkdownRenderer::lightTheme()
{
    RenderTheme t;
    t.dark = false;
    t.text = QColor(QStringLiteral("#17161A"));
    t.muted = QColor(QStringLiteral("#6B6963"));
    t.link = QColor(QStringLiteral("#B4381F"));
    t.codeBg = QColor(QStringLiteral("#F1F0EC"));
    t.codeText = QColor(QStringLiteral("#24232A"));
    t.quoteText = QColor(QStringLiteral("#5C5A56"));
    t.border = QColor(QStringLiteral("#E3E1DB"));
    t.tableHeaderBg = QColor(QStringLiteral("#F1F0EC"));
    t.tableRowAlt = QColor(QStringLiteral("#FBFAF7"));
    t.pageBg = QColor(QStringLiteral("#FFFFFF"));
    // 行内代码沿用掘金的红底红字，和正文的暖白纸面不冲突
    t.inlineCodeBg = QColor(QStringLiteral("#FFF5F5"));
    t.inlineCodeText = QColor(QStringLiteral("#FF502C"));
    t.quoteBg = QColor(QStringLiteral("#F8F8F8"));
    t.quoteBar = QColor(QStringLiteral("#ADA79C"));
    t.selection = QColor(180, 56, 31, 60);

    t.kw = QColor(QStringLiteral("#B4381F"));
    t.string = QColor(QStringLiteral("#3E7D5A"));
    t.comment = QColor(QStringLiteral("#8A877F"));
    t.number = QColor(QStringLiteral("#A86A1F"));
    t.type = QColor(QStringLiteral("#3A5FA8"));
    t.literal = QColor(QStringLiteral("#8A5AA8"));
    t.preproc = QColor(QStringLiteral("#7A5A3A"));
    return t;
}

RenderTheme MarkdownRenderer::darkTheme()
{
    RenderTheme t;
    t.dark = true;
    t.text = QColor(QStringLiteral("#EDEBE6"));
    t.muted = QColor(QStringLiteral("#9A9891"));
    t.link = QColor(QStringLiteral("#E0674A"));
    t.codeBg = QColor(QStringLiteral("#1D1D22"));
    t.codeText = QColor(QStringLiteral("#D8D6D0"));
    t.quoteText = QColor(QStringLiteral("#A3A19B"));
    t.border = QColor(QStringLiteral("#2A2A31"));
    t.tableHeaderBg = QColor(QStringLiteral("#26262C"));
    t.tableRowAlt = QColor(QStringLiteral("#191920"));
    t.pageBg = QColor(QStringLiteral("#16161A"));
    t.inlineCodeBg = QColor(QStringLiteral("#3A2320"));
    t.inlineCodeText = QColor(QStringLiteral("#FF9A82"));
    t.quoteBg = QColor(QStringLiteral("#17171B"));
    t.quoteBar = QColor(QStringLiteral("#4B4B56"));
    t.selection = QColor(224, 103, 74, 80);

    t.kw = QColor(QStringLiteral("#E08A6E"));
    t.string = QColor(QStringLiteral("#8FBF7F"));
    t.comment = QColor(QStringLiteral("#6E7A68"));
    t.number = QColor(QStringLiteral("#D2A24A"));
    t.type = QColor(QStringLiteral("#6E8FCB"));
    t.literal = QColor(QStringLiteral("#C58BCB"));
    t.preproc = QColor(QStringLiteral("#B08A6A"));
    return t;
}

RenderTheme MarkdownRenderer::themeFromSettings(bool dark, bool followPaper)
{
    AppSettings *s = AppSettings::instance();

    // 纸面（预览背景色）偏暗时，正文配色整套走暗色：否则会出现深色字配深色底。
    const QString paper = followPaper ? s->pageBg() : QString();
    if (!paper.isEmpty() && s->pageBgDark())
        dark = true;

    RenderTheme t = dark ? darkTheme() : lightTheme();
    t.bodyFamily = s->previewFont();
    t.bodySize = s->previewFontPixelSize();
    t.monoFamily = s->editorFont();
    t.codeSize = qMax(10, s->editorFontPixelSize() - 1);
    t.link = s->accentColor(dark);
    t.selection = QColor(s->accentColor(dark));
    t.selection.setAlpha(dark ? 80 : 60);

    // 纸面色带进导出：HTML 导出的页面底色与预览一致。
    if (!paper.isEmpty()) {
        const QColor c(paper);
        if (c.isValid())
            t.pageBg = c;
    }
    return t;
}

QString MarkdownRenderer::toHtml(const QString &markdown, const RenderTheme &theme,
                                 const QUrl &baseUrl)
{
    RenderState st;
    st.theme = &theme;
    st.base = baseUrl;
    const QString body = renderBody(markdown, st);
    return QStringLiteral("<html><body style=\"%1\">%2</body></html>")
            .arg(bodyStyle(theme), body);
}

QString MarkdownRenderer::toStandaloneHtml(const QString &markdown, const RenderTheme &theme,
                                           const QUrl &baseUrl, bool embedImages,
                                           const QString &title)
{
    RenderState st;
    st.theme = &theme;
    st.base = baseUrl;
    st.embedImages = embedImages;
    const QString body = renderBody(markdown, st);
    const QString bg = theme.dark ? QStringLiteral("#0D0D0F") : QStringLiteral("#FFFFFF");
    return QStringLiteral(
                   "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\">"
                   "<meta name=\"generator\" content=\"LiteMark\">"
                   "<title>%4</title>"
                   "<style>body{margin:0;padding:36px 48px;background:%1;}"
                   // 导出的是普通网页：链接保留浏览器默认的下划线观感。
                   "a{word-break:break-all;text-decoration:underline;}"
                   "pre{white-space:pre-wrap;word-break:break-word;}"
                   "img{max-width:100%;height:auto;}"
                   "table{border-collapse:collapse;width:100%;}"
                   "blockquote{margin-left:0;}"
                   "@media print{body{padding:0;}}</style></head>"
                   "<body style=\"%2\">%3</body></html>")
            .arg(bg, bodyStyle(theme), body,
                 (title.isEmpty() ? QStringLiteral("Document") : title).toHtmlEscaped());
}

} // namespace LiteMark
