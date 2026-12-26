#include "MarkdownLines.h"
#include "HtmlCompat.h"

#include <QRegularExpression>

#include <QStringView>

namespace LiteMark {

// 文章目录占位：必须是完整的 @[TOC](自定义标题)（括号可空，标题不能换行）。
// 只写 @[TOC] 或缺右括号都不再触发目录渲染。
// 逐行调用，全部走 QStringView 比较：不给普通行做 QString 分配。
bool isTocLine(QStringView t)
{
    const QStringView s = t.trimmed();
    if (s.size() < 8 || s.at(s.size() - 1) != QLatin1Char(')'))
        return false;
    static const QChar kPrefix[] = { QLatin1Char('@'), QLatin1Char('['), QLatin1Char('T'),
                                     QLatin1Char('O'), QLatin1Char('C'), QLatin1Char(']'),
                                     QLatin1Char('(') };
    for (int i = 0; i < 7; ++i) {
        if (s.at(i) != kPrefix[i])
            return false;
    }
    return true;
}

QString tocLineTitle(QStringView t)
{
    const QStringView s = t.trimmed();
    if (!isTocLine(s))
        return {};
    QString inner = s.mid(7, s.size() - 8).toString().trimmed();
    if (inner.size() > kTocTitleMaxChars)
        inner = inner.left(kTocTitleMaxChars);
    return inner;
}

namespace {

// 整行只有一张图：![alt](src "title") / ![alt](src =300x200) / <img ...> / <p><img></p>
bool isImageLine(QStringView t)
{
    if (t.isEmpty())
        return false;

    // 普通段落不做 QString 分配：只有以 ! 或 < 开头的行才可能整行是图片。
    if (t.startsWith(QLatin1Char('!'))) {
        const QString s = t.trimmed().toString();
        static const QRegularExpression md(
                QStringLiteral("^!\\[[^\\]]*\\]\\([^)]*\\)\\s*$"));
        if (md.match(s).hasMatch())
            return true;
    }
    if (!t.startsWith(QLatin1Char('<')))
        return false;
    // 裸 HTML 图片：<img ...> / 多个 <img ...> 同一行 / <p align="center"><img ...></p>
    return HtmlCompat::isHtmlImageLine(t.trimmed().toString());
}

// 只包含裸 <img ...>（可多个）的行，不带 <p>/</p>/<div> 等外壳。
// 多行 HTML 图片组里第一行渲染成图，后面的裸 <img> 行并入同一排。
bool isBareHtmlImgLine(QStringView t)
{
    const QStringView s = t.trimmed();
    return s.startsWith(QLatin1String("<img"), Qt::CaseInsensitive) && isImageLine(s);
}

// 上一物理行是否也是裸 <img> 行。直接看全文，不依赖本次重扫区间从哪行开始
// （增量编辑只重扫当前块时，仍能判断这一行是图片组的续行）。
bool previousLineIsBareImage(const QString &text, int lineStart)
{
    if (lineStart <= 0 || lineStart > text.size())
        return false;
    int end = lineStart;
    if (end > 0 && text.at(end - 1) == QLatin1Char('\n'))
        --end;
    if (end > 0 && text.at(end - 1) == QLatin1Char('\r'))
        --end;
    if (end <= 0)
        return false;
    const int nl = text.lastIndexOf(QLatin1Char('\n'), end - 1);
    const int prevStart = nl < 0 ? 0 : nl + 1;
    const QStringView prev = QStringView(text).mid(prevStart, end - prevStart).trimmed();
    return isBareHtmlImgLine(prev);
}

// 单次增量重扫的上限：超过这个行数还没收口，就退化成"扫到文末"。// 2000 行约 5 万字，正常段落 / 列表都在这个量级内结束。
constexpr int kMaxRescanLines = 2000;

struct Span {
    int start = 0;
    int length = 0;   // 不含 \r\n
    int next = 0;     // 下一行的起点
};

// 从 cursor 起追加一行，返回下一行的起点（>= text.size() 表示到头）。
// 以 \n 结尾的文本会多出一个末尾空行，与编辑器 / QTextDocument 一致。
int appendLineAt(const QString &text, int cursor, QVector<Span> *out)
{
    const int n = text.size();
    const int nl = text.indexOf(QLatin1Char('\n'), cursor);
    if (nl < 0) {
        out->append({ cursor, n - cursor, n });
        return n;
    }
    int len = nl - cursor;
    if (len > 0 && text.at(nl - 1) == QLatin1Char('\r'))
        --len;
    out->append({ cursor, len, nl + 1 });
    if (nl + 1 >= n) {
        out->append({ n, 0, n });
        return n;
    }
    return nl + 1;
}

int leadingSpaces(QStringView v)
{
    int n = 0;
    while (n < v.size() && (v.at(n) == QLatin1Char(' ') || v.at(n) == QLatin1Char('\t')))
        ++n;
    return n;
}

bool allSameChar(QStringView v, QChar c)
{
    int count = 0;
    for (QChar ch : v) {
        if (ch == QLatin1Char(' '))
            continue;
        if (ch != c)
            return false;
        ++count;
    }
    return count >= 3;
}

// ``` 或 ~~~：返回围栏字符、长度、info 段（语言）的起点与长度
bool fenceOf(QStringView t, QChar *ch, int *runLen, int *infoStart, int *infoLen)
{
    if (t.size() < 3)
        return false;
    const QChar c = t.at(0);
    if (c != QLatin1Char('`') && c != QLatin1Char('~'))
        return false;
    int n = 0;
    while (n < t.size() && t.at(n) == c)
        ++n;
    if (n < 3)
        return false;
    int info = n;
    while (info < t.size() && t.at(info) == QLatin1Char(' '))
        ++info;
    *ch = c;
    *runLen = n;
    *infoStart = info;
    *infoLen = qMax(0, int(t.size()) - info);
    return true;
}

bool isTableDelim(QStringView t)
{
    if (t.isEmpty())
        return false;
    bool hasDash = false;
    for (QChar c : t) {
        if (c == QLatin1Char('-'))
            hasDash = true;
        // 空白一律当分隔符里的填充：半角空格、制表符、全角空格都算。
        // 分隔行里 `-` 的个数不设下限（GFM 是 1 个就够，用户 2026-12-08 也确认
        // "多少个杠没有明确限制，最少 3 个" —— 所以 1、2 个也照认）。
        else if (c != QLatin1Char('|') && c != QLatin1Char(':') && !c.isSpace())
            return false;
    }
    return hasDash;
}

int setextLevel(QStringView t)
{
    if (t.isEmpty())
        return 0;
    if (allSameChar(t, QLatin1Char('=')))
        return 1;
    if (allSameChar(t, QLatin1Char('-')))
        return 2;
    return 0;
}

bool isHr(QStringView t)
{
    return allSameChar(t, QLatin1Char('-')) || allSameChar(t, QLatin1Char('*'))
            || allSameChar(t, QLatin1Char('_'));
}

int atxLevel(QStringView t)
{
    // 最多认 9 级：`#######` 这类在长文里很常见，CommonMark 只到 6，
    // 多出来的在这里当降一级标题处理（见 MarkdownLines.h 的 LineH7~LineH9）。
    int n = 0;
    while (n < t.size() && n < 9 && t.at(n) == QLatin1Char('#'))
        ++n;
    if (n == 0)
        return 0;
    if (n < t.size() && t.at(n) != QLatin1Char(' ') && t.at(n) != QLatin1Char('\t'))
        return 0;
    return n;
}

// 前导空格后连续 '>'，返回层级；markerLen 是含尾部空格的标记长度
int quoteDepth(QStringView raw, int *markerLen)
{
    int i = leadingSpaces(raw);
    int depth = 0;
    while (i < raw.size() && raw.at(i) == QLatin1Char('>')) {
        ++depth;
        ++i;
        if (i < raw.size() && raw.at(i) == QLatin1Char(' '))
            ++i;
    }
    if (depth == 0)
        return 0;
    *markerLen = i;
    return depth;
}

// 列表标记：- / * / + 或 1. / 1)
bool listMarker(QStringView raw, int *markerLen, int *indent, bool *ordered)
{
    const int lead = leadingSpaces(raw);
    if (lead >= raw.size())
        return false;
    const int i = lead;
    const QChar c = raw.at(i);
    if (c == QLatin1Char('-') || c == QLatin1Char('*') || c == QLatin1Char('+')) {
        if (i + 1 >= raw.size() || raw.at(i + 1) != QLatin1Char(' '))
            return false;
        *indent = lead;
        *markerLen = i + 2;
        *ordered = false;
        return true;
    }
    if (c.isDigit()) {
        int j = i;
        while (j < raw.size() && raw.at(j).isDigit() && j - i < 9)
            ++j;
        if (j < raw.size() && (raw.at(j) == QLatin1Char('.') || raw.at(j) == QLatin1Char(')'))) {
            if (j + 1 < raw.size() && raw.at(j + 1) == QLatin1Char(' ')) {
                *indent = lead;
                *markerLen = j + 2;
                *ordered = true;
                return true;
            }
        }
    }
    return false;
}

// 任务项：标记之后紧跟 [ ] / [x]
bool taskMark(QStringView raw, int markerEnd, bool *done)
{
    const int i = markerEnd;
    if (i + 2 >= raw.size() || raw.at(i) != QLatin1Char('['))
        return false;
    const QChar c = raw.at(i + 1);
    if (raw.at(i + 2) != QLatin1Char(']'))
        return false;
    if (c == QLatin1Char(' ') || c == QLatin1Char('x') || c == QLatin1Char('X')) {
        *done = (c != QLatin1Char(' '));
        return true;
    }
    return false;
}

bool isLinkDef(QStringView t)
{
    if (t.size() < 4 || t.at(0) != QLatin1Char('['))
        return false;
    return t.indexOf(QStringLiteral("]:")) > 1;
}

bool looksLikeHtml(QStringView t)
{
    if (!t.startsWith(QLatin1Char('<')) || !t.contains(QLatin1Char('>')))
        return false;
    // 只有 <u>…</u> 这种行内标签的行不算 HTML 块：
    // 否则给行首几个字加下划线，整行会被当成原始 HTML，右侧就显示成字面量了。
    QStringView rest = t;
    while (rest.startsWith(QLatin1String("<u>"), Qt::CaseInsensitive)
           || rest.startsWith(QLatin1String("</u>"), Qt::CaseInsensitive))
        rest = rest.mid(3);
    return rest.startsWith(QLatin1Char('<'));
}

// 表格按"没被转义的 |"切列。
// \| 是转义竖线，属于单元格内容，不能当分隔符——否则
// `| a \| b | c |` 会被切成三列（多出一列）。
// 反斜杠只对 | 和 \ 自身有意义：\| 还原成 |，\\ 还原成 \，
// 其它字符（\n、\* …）保留反斜杠本身。
QStringList splitTableCells(QStringView text)
{
    QStringList cells;
    QString cur;
    bool escaped = false;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (escaped) {
            if (c != QLatin1Char('|') && c != QLatin1Char('\\'))
                cur += QLatin1Char('\\');
            cur += c;
            escaped = false;
            continue;
        }
        if (c == QLatin1Char('\\')) {
            escaped = true;
            continue;
        }
        if (c == QLatin1Char('|')) {
            cells.append(cur);
            cur.clear();
            continue;
        }
        cur += c;
    }
    if (escaped)
        cur += QLatin1Char('\\');
    cells.append(cur);

    // 表格两侧的竖线是可选的：切出来的首尾空单元格要丢掉。
    if (!cells.isEmpty() && cells.first().trimmed().isEmpty())
        cells.removeFirst();
    if (!cells.isEmpty() && cells.last().trimmed().isEmpty())
        cells.removeLast();
    for (QString &c : cells)
        c = c.trimmed();
    return cells;
}

bool kindContinuesBlock(quint8 k)
{
    // 这些行还可能把块往下续，增量重扫时要继续吞行
    return k == LineFenceOpen || k == LineFenceBody || k == LineListItem || k == LineListCont
            || k == LineTableHead || k == LineTableDelim || k == LineTableRow || k == LineQuote
            || k == LineCodeIndented;
}

struct RegionScan {
    QVector<LineRecord> lines;
    QVector<BlockRecord> blocks;   // firstLine 是全局行号
};

// 把若干行分类成 LineRecord，并把连续行聚成 BlockRecord。
// firstLineNo 是 spans[0] 在全文里的行号。
RegionScan classifyRegion(const QString &text, const QVector<Span> &spans, int firstLineNo)
{
    RegionScan out;
    out.lines.reserve(spans.size());

    int openFenceBlock = -1;
    QChar fenceCh;
    int fenceRun = 0;
    int tableBlock = -1;

    auto lastKind = [&]() -> quint8 {
        return out.lines.isEmpty() ? quint8(LineBlank) : out.lines.last().kind;
    };
    auto openBlock = [&](BlockKind kind) {
        BlockRecord b;
        b.firstLine = quint32(firstLineNo + out.lines.size());
        b.lineCount = 0;
        b.kind = quint8(kind);
        out.blocks.append(b);
        return int(out.blocks.size()) - 1;
    };
    auto touchBlock = [&](int blockIndex) {
        BlockRecord &b = out.blocks[blockIndex];
        const quint32 lineNo = quint32(firstLineNo + out.lines.size());
        if (b.lineCount == 0)
            b.firstLine = lineNo;
        b.lineCount = lineNo - b.firstLine + 1;
    };

    for (int i = 0; i < spans.size(); ++i) {
        const Span &sp = spans.at(i);
        const QStringView raw = QStringView(text).mid(sp.start, sp.length);
        const QStringView t = raw.trimmed();
        const quint8 prev = lastKind();

        LineRecord r;
        r.offset = quint32(sp.start);
        r.length = quint32(sp.length);
        int curBlock = -1;

        if (openFenceBlock >= 0) {
            QChar ch;
            int run = 0;
            int infoAt = 0;
            int infoLen = 0;
            const bool isFence = fenceOf(t, &ch, &run, &infoAt, &infoLen);
            (void)infoAt;
            if (isFence && ch == fenceCh && run >= fenceRun) {
                r.kind = LineFenceClose;
                r.markerLen = quint8(qMin(run, 255));
                openFenceBlock = -1;
            } else {
                r.kind = LineFenceBody;
            }
            curBlock = int(out.blocks.size()) - 1;
        } else if (t.isEmpty()) {
            r.kind = LineBlank;
            r.skip = true;
            curBlock = openBlock(BlockBlank);
        } else {
            QChar ch;
            int run = 0;
            int infoAt = 0;
            int infoLen = 0;
            int markerLen = 0;
            int level = 0;
            bool ordered = false;
            (void)ordered;

            const int atx = atxLevel(t);
            const int setext = setextLevel(t);
            const bool tableStarts = (i + 1 < spans.size()) && t.contains(QLatin1Char('|'))
                    && isTableDelim(QStringView(text).mid(spans.at(i + 1).start,
                                                          spans.at(i + 1).length).trimmed());

            if (fenceOf(t, &ch, &run, &infoAt, &infoLen)) {
                r.kind = LineFenceOpen;
                r.markerLen = quint8(qMin(run, 255));
                r.langLen = quint8(qBound(0, infoLen, 255));
                openFenceBlock = openBlock(BlockFence);
                curBlock = openFenceBlock;
                fenceCh = ch;
                fenceRun = run;
            } else if (atx > 0) {
                r.kind = quint8(LineH1 + atx - 1);
                r.markerLen = quint8(qMin(atx + 1, 255));
                curBlock = openBlock(BlockHeading);
            } else if (setext > 0 && prev == LineParagraph
                       && out.lines.last().block == quint32(out.blocks.size() - 1)) {
                // Setext 标题：把刚扫过的整段正文升级成标题，本行只做下划线
                for (int k = int(out.lines.size()) - 1; k >= 0; --k) {
                    if (out.lines[k].kind != LineParagraph)
                        break;
                    out.lines[k].kind = quint8(LineH1 + setext - 1);
                    out.lines[k].skip = false;
                }
                out.blocks.last().kind = quint8(BlockHeading);
                r.kind = LineSetextUnderline;
                r.skip = true;
                curBlock = int(out.blocks.size()) - 1;
            } else if (isHr(t)) {
                r.kind = LineHr;
                curBlock = openBlock(BlockHr);
            } else if (tableStarts) {
                r.kind = LineTableHead;
                r.flags |= FlagTableHeader;
                tableBlock = openBlock(BlockTable);
                curBlock = tableBlock;
            } else if (tableBlock >= 0 && prev == LineTableHead && isTableDelim(t)) {
                r.kind = LineTableDelim;
                r.skip = true;
                curBlock = tableBlock;
            } else if (tableBlock >= 0 && t.contains(QLatin1Char('|'))) {
                r.kind = LineTableRow;
                curBlock = tableBlock;
            } else if (isLinkDef(t)) {
                r.kind = LineLinkDef;
                r.skip = true;
                curBlock = openBlock(BlockLinkDef);
            } else if (isImageLine(t)) {
                // 单独成一个"非折叠"块：图片行自己占一行，不参与列表/表格折叠。
                // 同一 HTML 包装里的多行裸 <img>（README 的 45% 双列图）：
                // 第一行作为图片行渲染整排，后面的续行设 skip（0 高），
                // imageInfos 再把续行里的图片并进第一行的并排布局。
                r.kind = LineImage;
                if (isBareHtmlImgLine(t) && previousLineIsBareImage(text, sp.start))
                    r.skip = true;
                curBlock = openBlock(BlockHtml);
            } else if (t.startsWith(QLatin1Char('<'))
                       && HtmlCompat::isHtmlHrLine(t.toString())) {
                r.kind = LineHr;
                curBlock = openBlock(BlockHr);
            } else if (t.startsWith(QLatin1Char('<'))
                       && HtmlCompat::isContainerOnlyLine(t.toString())) {
                // 只有 <p align="center"> / </p> / <div> / <center> 这类外壳标签：
                // 预览里不显示标签本身，块对齐由 MarkdownLines::lineAlign 沿上下文判断。
                r.kind = LineHtml;
                r.skip = true;
                curBlock = (prev == LineHtml) ? int(out.blocks.size()) - 1
                                              : openBlock(BlockHtml);
            } else if (isTocLine(t)) {
                // CSDN 的文章目录占位：单独成块，右侧渲染成目录列表
                r.kind = LineToc;
                curBlock = openBlock(BlockParagraph);
            } else if (looksLikeHtml(t) && !HtmlCompat::hasSupportedTag(t.toString())) {
                // 不在支持列表里的原始 HTML（比如 <script>）仍按原样显示，不执行；
                // 支持的基本标签（<b>/<span>/<p>text</p> 等）落到普通段落走富文本。
                r.kind = LineHtml;
                curBlock = (prev == LineHtml) ? int(out.blocks.size()) - 1
                                              : openBlock(BlockHtml);
            } else if ((level = quoteDepth(raw, &markerLen)) > 0) {
                r.kind = LineQuote;
                r.indent = quint8(qMin(level, 255));
                r.markerLen = quint8(qMin(markerLen, 255));
                r.flags |= FlagInQuote;
                const bool same = prev == LineQuote
                        && out.lines.last().block == quint32(out.blocks.size() - 1);
                curBlock = same ? int(out.blocks.size()) - 1 : openBlock(BlockQuote);
            } else if (listMarker(raw, &markerLen, &level, &ordered) && !isHr(t)) {
                r.kind = LineListItem;
                r.indent = quint8(qMin(level / 2, 255));
                bool done = false;
                if (taskMark(raw, markerLen, &done)) {
                    r.flags |= FlagTask;
                    if (done)
                        r.flags |= FlagTaskDone;
                    markerLen += 4;
                }
                r.markerLen = quint8(qMin(markerLen, 255));
                const bool same = prev == LineListItem && out.lines.last().indent == r.indent
                        && out.lines.last().block == quint32(out.blocks.size() - 1);
                curBlock = same ? int(out.blocks.size()) - 1 : openBlock(BlockList);
            } else if (leadingSpaces(raw) >= 4
                       && (prev == LineBlank || prev == LineCodeIndented || out.lines.isEmpty())) {
                r.kind = LineCodeIndented;
                curBlock = (prev == LineCodeIndented) ? int(out.blocks.size()) - 1
                                                      : openBlock(BlockCodeIndented);
            } else if ((prev == LineListItem || prev == LineListCont)
                       && leadingSpaces(raw) >= 2) {
                r.kind = LineListCont;
                r.indent = out.lines.last().indent;
                curBlock = int(out.blocks.size()) - 1;
            } else {
                r.kind = LineParagraph;
                const bool same = prev == LineParagraph
                        && out.lines.last().block == quint32(out.blocks.size() - 1);
                curBlock = same ? int(out.blocks.size()) - 1 : openBlock(BlockParagraph);
            }
        }

        if (curBlock < 0)
            curBlock = out.blocks.isEmpty() ? openBlock(BlockParagraph)
                                            : int(out.blocks.size()) - 1;
        r.block = quint32(curBlock);
        touchBlock(curBlock);
        out.lines.append(r);

        if (tableBlock >= 0 && r.kind != LineTableHead && r.kind != LineTableDelim
            && r.kind != LineTableRow)
            tableBlock = -1;
    }

    // 块首 / 块末标记
    for (int i = 0; i < out.lines.size(); ++i) {
        LineRecord &r = out.lines[i];
        const BlockRecord &b = out.blocks.at(int(r.block));
        if (quint32(firstLineNo + i) == b.firstLine)
            r.flags |= FlagBlockFirst;
        if (quint32(firstLineNo + i) == b.firstLine + b.lineCount - 1)
            r.flags |= FlagBlockLast;
    }
    return out;
}

} // namespace

bool MarkdownLines::kindIsSkip(quint8 kind)
{
    return kind == LineBlank || kind == LineTableDelim || kind == LineLinkDef
            || kind == LineSetextUnderline;
}

// ---------------------------------------------------------------------------
// 全量构建
// ---------------------------------------------------------------------------

void MarkdownLines::setText(const QString &text)
{
    m_text = text;
    buildAll();
}

void MarkdownLines::buildAll()
{
    m_lines.clear();
    m_blocks.clear();

    QVector<Span> spans;
    const int n = m_text.size();
    if (n == 0) {
        spans.append({ 0, 0, 0 });   // 空文档也算一行
    } else {
        spans.reserve(n / 32 + 8);
        int cursor = 0;
        while (true) {
            cursor = appendLineAt(m_text, cursor, &spans);
            if (cursor >= n)
                break;
        }
    }

    RegionScan scan = classifyRegion(m_text, spans, 0);
    m_lines = std::move(scan.lines);
    m_blocks = std::move(scan.blocks);

    // 目录统计跟着这一次扫描一起出：打开文件时就备好，之后目录根节点 /
    // 预览目录块都是 O(1) 查询，不再各自扫一遍全文。
    m_headingCount = 0;
    m_tocCount = 0;
    m_firstTocLine = -1;
    for (int i = 0; i < m_lines.size(); ++i) {
        const quint8 k = m_lines.at(i).kind;
        if (k >= LineH1 && k <= LineH9)
            ++m_headingCount;
        else if (k == LineToc) {
            ++m_tocCount;
            if (m_firstTocLine < 0)
                m_firstTocLine = i;
        }
    }
}

// ---------------------------------------------------------------------------
// 查询
// ---------------------------------------------------------------------------

QString MarkdownLines::lineText(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    const LineRecord &r = m_lines.at(i);
    return m_text.mid(int(r.offset), int(r.length));
}

QStringList MarkdownLines::tableCells(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    const quint8 kind = m_lines.at(i).kind;
    if (kind != LineTableHead && kind != LineTableRow && kind != LineTableDelim)
        return {};
    // 用 plainBody：引用里的表格会带 ">" 前缀，切列前要先去掉块标记。
    return splitTableCells(QStringView(plainBody(i)));
}

int MarkdownLines::lineAtOffset(int offset) const
{
    if (m_lines.isEmpty())
        return 0;
    if (offset <= 0)
        return 0;
    if (offset >= m_text.size())
        return int(m_lines.size()) - 1;
    int lo = 0;
    int hi = int(m_lines.size()) - 1;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (int(m_lines.at(mid).offset) <= offset)
            lo = mid;
        else
            hi = mid - 1;
    }
    return lo;
}

QString MarkdownLines::marker(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    const LineRecord &r = m_lines.at(i);
    if (r.markerLen == 0)
        return {};
    return m_text.mid(int(r.offset), int(r.markerLen));
}

QString MarkdownLines::lang(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    const LineRecord &r = m_lines.at(i);
    if (r.kind != LineFenceOpen || r.langLen == 0)
        return {};
    return m_text.mid(int(r.offset) + int(r.markerLen), int(r.langLen)).trimmed();
}

// 行内片段扫描：偏移相对**整行原文**（含行首标记）。
// 抽成自由函数是为了让 inlineSpans()（扣掉块标记，给渲染用）和
// inlineSpansRaw()（不扣标记，给"改原文"用）共用同一份扫描逻辑 ——
// 两边的定界符规则必须完全一致，否则"菜单说这段是加粗、实际却包不上"。
static QVector<InlineSpan> scanInlineSpans(const QString &line)
{
    QVector<InlineSpan> out;
    if (line.isEmpty())
        return out;

    const int n = line.size();
    int k = 0;
    while (k < n) {
        const QChar c = line.at(k);

        if (c == QLatin1Char('`')) {
            const int close = line.indexOf(QLatin1Char('`'), k + 1);
            if (close > k + 1) {
                out.append({ k, close - k + 1, SpanCode, {} });
                k = close + 1;
                continue;
            }
        } else if (c == QLatin1Char('*') && k + 1 < n && line.at(k + 1) == QLatin1Char('*')) {
            const int close = line.indexOf(QStringLiteral("**"), k + 2);
            if (close > k + 2) {
                out.append({ k, close - k + 2, SpanBold, {} });
                k = close + 2;
                continue;
            }
        } else if (c == QLatin1Char('~') && k + 1 < n && line.at(k + 1) == QLatin1Char('~')) {
            const int close = line.indexOf(QStringLiteral("~~"), k + 2);
            if (close > k + 2) {
                out.append({ k, close - k + 2, SpanDel, {} });
                k = close + 2;
                continue;
            }
        } else if (c == QLatin1Char('*')) {
            const int close = line.indexOf(QLatin1Char('*'), k + 1);
            if (close > k + 1) {
                out.append({ k, close - k + 1, SpanItalic, {} });
                k = close + 1;
                continue;
            }
        } else if (c == QLatin1Char('<')) {
            // 下划线：<u>…</u>（Markdown 没有下划线语法，借行内 HTML）
            if (line.mid(k, 3).compare(QLatin1String("<u>"), Qt::CaseInsensitive) == 0) {
                const int close = line.indexOf(QLatin1String("</u>"), k + 3, Qt::CaseInsensitive);
                if (close > k + 2) {
                    out.append({ k, close + 4 - k, SpanUnderline, {} });
                    k = close + 4;
                    continue;
                }
            }
        } else if (c == QLatin1Char('[')) {
            const int rb = line.indexOf(QLatin1Char(']'), k + 1);
            if (rb > k + 1 && rb + 1 < n && line.at(rb + 1) == QLatin1Char('(')) {
                const int rp = line.indexOf(QLatin1Char(')'), rb + 2);
                if (rp > rb + 2) {
                    out.append({ k, rp - k + 1, SpanLink, line.mid(rb + 2, rp - rb - 2) });
                    k = rp + 1;
                    continue;
                }
            }
        }
        ++k;
    }
    return out;
}

QVector<InlineSpan> MarkdownLines::inlineSpans(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    // 片段最终是给"去掉块标记后的正文"用的：把行首标记（> / - / # / ```）的长度扣掉，
    // 落在标记里的片段直接丢掉，否则调用方拼富文本时整体会错位。
    const int skip = int(m_lines.at(i).markerLen);

    const QVector<InlineSpan> raw = scanInlineSpans(lineText(i));
    if (skip <= 0)
        return raw;

    QVector<InlineSpan> shifted;
    shifted.reserve(raw.size());
    for (InlineSpan s : raw) {
        if (s.start < skip)
            continue;
        s.start -= skip;
        shifted.append(s);
    }
    return shifted;
}

QVector<InlineSpan> MarkdownLines::inlineSpansRaw(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    return scanInlineSpans(lineText(i));
}

QString MarkdownLines::plainBody(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    const LineRecord &r = m_lines.at(i);
    return lineText(i).mid(int(r.markerLen));
}

static QString renderMarkdownInline(const QString &text);

// 把"已经去掉块标记的正文" + 它的行内片段拼成富文本 HTML。
// richHtml()（整行）和 tableCellsHtml()（单元格）共用这一段，保证两处的
// 定界符处理完全一致 —— 表格里 `**x**` / `[a](b)` / `` `c` `` 都能正常出样式。
static QString inlineHtmlImpl(const QString &body, const QVector<InlineSpan> &spans)
{
    if (body.isEmpty())
        return {};
    if (spans.isEmpty())
        return HtmlCompat::renderInline(body);

    QString out;
    int pos = 0;
    for (const InlineSpan &s : spans) {
        if (s.start < pos || s.start >= body.size())
            continue;
        out += HtmlCompat::renderInline(body.mid(pos, s.start - pos));

        QString inner;
        if (s.style & SpanCode)
            inner = body.mid(s.start + 1, qMax(0, s.length - 2));
        else if (s.style & SpanLink) {
            const int rb = int(body.indexOf(QLatin1Char(']'), s.start));
            inner = rb > s.start ? body.mid(s.start + 1, rb - s.start - 1)
                                 : body.mid(s.start, s.length);
        } else if (s.style & (SpanBold | SpanDel))
            inner = body.mid(s.start + 2, qMax(0, s.length - 4));
        else if (s.style & SpanItalic)
            inner = body.mid(s.start + 1, qMax(0, s.length - 2));
        else if (s.style & SpanUnderline)
            inner = body.mid(s.start + 3, qMax(0, s.length - 7));
        else
            inner = body.mid(s.start, s.length);

        const QString esc = inner.toHtmlEscaped();
        // 代码片段内不解析任何标记；其余片段递归解析嵌套格式：
        // 常见写法 `**先装 [KB…](url)（说明）**` 里链接套在加粗内，
        // 之前只扫顶层片段，内层 Markdown 链接会原样显示成字面量。
        const QString richInner = (s.style & SpanCode) ? esc
                                                       : renderMarkdownInline(inner);
        if (s.style & SpanCode)
            out += QStringLiteral("<code>") + esc + QStringLiteral("</code>");
        else if (s.style & SpanUnderline)
            out += QStringLiteral("<u>") + richInner + QStringLiteral("</u>");
        else if (s.style & SpanLink)
            out += QStringLiteral("<a href=\"%1\">%2</a>")
                           .arg(s.target.toHtmlEscaped(), richInner);
        else {
            QString t = richInner;
            if (s.style & SpanBold)
                t = QStringLiteral("<b>") + t + QStringLiteral("</b>");
            if (s.style & SpanItalic)
                t = QStringLiteral("<i>") + t + QStringLiteral("</i>");
            if (s.style & SpanDel)
                t = QStringLiteral("<s>") + t + QStringLiteral("</s>");
            out += t;
        }
        pos = s.start + s.length;
    }
    out += HtmlCompat::renderInline(body.mid(pos));
    return out;
}

static QString renderMarkdownInline(const QString &text)
{
    if (text.isEmpty())
        return {};
    const QVector<InlineSpan> spans = scanInlineSpans(text);
    if (spans.isEmpty())
        return HtmlCompat::renderInline(text);
    return inlineHtmlImpl(text, spans);
}

static QString inlineHtml(const QString &body, const QVector<InlineSpan> &spans)
{
    return inlineHtmlImpl(body, spans);
}

QString MarkdownLines::richHtml(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    return inlineHtml(plainBody(i), inlineSpans(i));
}

int MarkdownLines::lineAlign(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return 0;

    static const QRegularExpression tagRe(
            QStringLiteral("<\\s*(/?)\\s*(p|div|center|section|article|header|footer|main|aside|figure|figcaption)\\b([^>]*)>"),
            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression alignAttrRe(
            QStringLiteral("\\balign\\s*=\\s*[\"']?\\s*(left|center|right)\\b"),
            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression styleAlignRe(
            QStringLiteral("text-align\\s*:\\s*(left|center|right)\\b"),
            QRegularExpression::CaseInsensitiveOption);

    auto alignValue = [](const QString &v, int fallback) {
        const QString s = v.trimmed().toLower();
        if (s == QLatin1String("center")) return 1;
        if (s == QLatin1String("right")) return 2;
        if (s == QLatin1String("left")) return 0;
        return fallback;
    };
    auto alignOfTag = [&](const QRegularExpressionMatch &m) {
        const QString name = m.captured(2).toLower();
        if (name == QLatin1String("center"))
            return 1;
        const QString attrs = m.captured(3);
        const QRegularExpressionMatch am = alignAttrRe.match(attrs);
        if (am.hasMatch())
            return alignValue(am.captured(1), 0);
        const QRegularExpressionMatch sm = styleAlignRe.match(attrs);
        if (sm.hasMatch())
            return alignValue(sm.captured(1), 0);
        return -1;   // 标签没写对齐
    };

    // 从当前行往上找最近的一个块容器标签；空行是天然边界。
    // 这样 <p align="center"> 单独占一行、图片在下面几行的写法也能拿到居中对齐。
    for (int k = i; k >= 0 && k >= i - 200; --k) {
        const QString line = lineText(k).trimmed();
        if (line.isEmpty()) {
            if (k != i)
                break;
            continue;
        }
        QVector<QRegularExpressionMatch> matches;
        auto it = tagRe.globalMatch(line);
        while (it.hasNext())
            matches.append(it.next());
        if (matches.isEmpty())
            continue;

        if (k == i) {
            // 当前行本身包含完整外壳（<p align=center><img></p>）：以开标签为准。
            for (const auto &m : matches) {
                if (m.captured(1) == QLatin1String("/"))
                    continue;
                const int a = alignOfTag(m);
                return a >= 0 ? a : 0;
            }
            return 0;
        }

        // 上面的行：取这一行最后一个容器标签（离当前行最近的那个）。
        const auto &m = matches.last();
        const bool closing = (m.captured(1) == QLatin1String("/"));
        if (closing)
            return 0;
        const int a = alignOfTag(m);
        return a >= 0 ? a : 0;
    }
    return 0;
}

QStringList MarkdownLines::tableCellsHtml(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    const quint8 kind = m_lines.at(i).kind;
    if (kind != LineTableHead && kind != LineTableRow && kind != LineTableDelim)
        return {};
    // 切列仍走 tableCells（转义的 \| 处理只有一处），再逐格独立扫描行内片段。
    // 关键：片段偏移相对单元格自身，不能拿整行偏移套到单元格上 ——
    // 单元格里可能还有 `\|`，切分后长度已经变了。
    const QStringList cells = tableCells(i);
    QStringList out;
    out.reserve(cells.size());
    for (const QString &c : cells)
        out.append(inlineHtml(c, scanInlineSpans(c)));
    return out;
}

QVector<int> MarkdownLines::tableAligns(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return {};
    const quint8 kind = m_lines.at(i).kind;
    if (kind != LineTableHead && kind != LineTableRow && kind != LineTableDelim)
        return {};
    // 对齐只写在分隔行（`|---|:--:|--:|`）里，块内各行共用。
    const BlockRecord &b = m_blocks.at(int(m_lines.at(i).block));
    // 分隔行 = 块内第 2 行（表头之后）
    const int delimLine = int(b.firstLine) + 1;
    if (delimLine < 0 || delimLine >= m_lines.size()
            || m_lines.at(delimLine).kind != LineTableDelim)
        return {};
    const QStringList cells = tableCells(delimLine);
    QVector<int> out;
    out.reserve(cells.size());
    for (const QString &raw : cells) {
        const QString c = raw.trimmed();
        const bool left = c.startsWith(QLatin1Char(':'));
        const bool right = c.endsWith(QLatin1Char(':'));
        // 0 = 左，1 = 中，2 = 右。
        // 没写冒号的 `---` 默认**居中**（用户 2026-12-08 定的：中文文档里的表格
        // 居中更常见）；`:---` 才是显式左对齐，`---:` 右对齐，`:---:` 居中。
        out.append(left && right ? 1 : left ? 0 : right ? 2 : 1);
    }
    return out;
}

// ---------------------------------------------------------------------------
// 增量编辑
// ---------------------------------------------------------------------------

namespace {

struct Region {
    QVector<Span> spans;
    bool atEof = false;
};

// 从 startOffset 扫到"编辑点之后的第一个空行"（空行是块的天然边界）。
// minEndOffset 用来保证至少覆盖到编辑点，不会提前收口。
Region collectRegion(const QString &text, int startOffset, int minEndOffset)
{
    Region r;
    const int n = text.size();
    int cursor = startOffset;
    while (true) {
        cursor = appendLineAt(text, cursor, &r.spans);
        if (cursor >= n) {
            r.atEof = true;
            break;
        }
        const Span &last = r.spans.last();
        if (last.start >= minEndOffset && last.length == 0)
            break;
    }
    return r;
}

// 末尾还落在"会续写的结构"里（围栏 / 表格 / 列表 / 引用）时，继续吞到下一个空行
void extendRegion(const QString &text, Region *r)
{
    if (r->atEof || r->spans.isEmpty())
        return;
    int cursor = r->spans.last().next;
    const int n = text.size();
    while (true) {
        cursor = appendLineAt(text, cursor, &r->spans);
        if (cursor >= n) {
            r->atEof = true;
            break;
        }
        if (r->spans.last().length == 0)
            break;
    }
}

} // namespace

bool MarkdownLines::insertText(int offset, const QString &text, EditResult *result,
                               const EditNotifier &notify)
{
    if (text.isEmpty() || offset < 0 || offset > m_text.size() || m_lines.isEmpty())
        return false;

    const int line = lineAtOffset(offset);
    const quint32 block = m_lines.at(line).block;
    const int fromLine = block < quint32(m_blocks.size()) ? int(m_blocks.at(int(block)).firstLine)
                                                          : line;

    m_text.insert(offset, text);
    return applyEdit(fromLine, offset + int(text.size()), int(text.size()), result, notify) > 0;
}

bool MarkdownLines::removeRange(int offset, int length, EditResult *result,
                                const EditNotifier &notify)
{
    if (length <= 0 || offset < 0 || offset + length > m_text.size() || m_lines.isEmpty())
        return false;

    const int line = lineAtOffset(offset);
    const quint32 block = m_lines.at(line).block;
    const int fromLine = block < quint32(m_blocks.size()) ? int(m_blocks.at(int(block)).firstLine)
                                                          : line;

    m_text.remove(offset, length);
    return applyEdit(fromLine, offset, -length, result, notify) > 0;
}

int MarkdownLines::applyEdit(int fromLine, int minEndOffset, int charDelta, EditResult *result,
                             const EditNotifier &notify)
{
    // 表格的上下文必须一起重扫：分隔行要知道"上一行是表头"，表头要知道"下一行是分隔行"。
    // 逐行敲出来的表格里，分隔行是从一个**空白块**里开始输入的，区间只从那一行起扫 ——
    // 于是表头永远停在"段落"、分隔行永远认不出自己，整张表一直按正文渲染
    // （用户 2026-12-08 报"格式是对的，右边没渲染出来"）。
    // 往前追的时候**只落到块首行**：区间起点必须和旧块边界对齐，否则块表会被拆坏。
    for (int guard = 0; guard < 8 && fromLine > 0; ++guard) {
        const LineRecord prev = m_lines.at(fromLine - 1);
        const quint32 prevBlock = prev.block;
        if (prevBlock >= quint32(m_blocks.size()))
            break;
        const BlockRecord &pb = m_blocks.at(int(prevBlock));
        bool reachable = (pb.kind == BlockTable);
        if (!reachable) {
            const QStringView prevText = QStringView(m_text).mid(int(prev.offset), int(prev.length));
            reachable = prev.kind == LineParagraph && prevText.contains(QLatin1Char('|'));
        }
        if (!reachable)
            break;
        const int cand = int(pb.firstLine);
        if (cand >= fromLine)
            break;
        fromLine = cand;
    }

    const int scanStart = lineStart(fromLine);
    const int lineTotal = int(m_lines.size());

    Region region;
    RegionScan scan;
    int oldEndLine = fromLine + 1;
    int minEnd = minEndOffset;

    // 两步收敛：
    //   1) 从 fromLine 扫到"编辑点之后的第一个空行"；
    //   2) 区间结束行必须落在旧表的块边界上——否则会拆掉一个块却只删掉它的一部分行。
    //      没对齐就把扫描下限推到那个块的末尾重扫，最多 8 轮。
    for (int attempt = 0; attempt < 8; ++attempt) {
        region = collectRegion(m_text, scanStart, minEnd);
        scan = classifyRegion(m_text, region.spans, fromLine);
        for (int k = 0; k < 4 && !region.atEof && !scan.lines.isEmpty(); ++k) {
            if (!kindContinuesBlock(scan.lines.last().kind))
                break;
            extendRegion(m_text, &region);
            scan = classifyRegion(m_text, region.spans, fromLine);
        }
        if (scan.lines.isEmpty())
            return 0;

        // 区间的最后一行在新旧文本里起点相差 charDelta
        const int oldLastStart = region.spans.last().start - charDelta;
        int lo = fromLine;
        int hi = lineTotal;
        while (lo < hi) {
            const int mid = (lo + hi) / 2;
            if (int(m_lines.at(mid).offset) <= oldLastStart)
                lo = mid + 1;
            else
                hi = mid;
        }
        // lo 可能等于 fromLine：空文档插入、或整段内容都是新增的（oldLastStart < 0）。
        // 这时必须至少替换掉"编辑点所在的那一行"，否则旧块留着、新块再插一个，
        // 块表里会出现两个 firstLine 相同的块。
        oldEndLine = qMax(fromLine + 1, lo);

        // 区间之后的行如果"起点落进新区间内部、或落在一个不是行首的位置"，说明它已经被并掉了，
        // 必须一起替换。两个典型：
        //   "a\nb" 删掉中间的换行 → "ab"：第二行新起点 1 落在第一行中间；
        //   "a\n"  删掉结尾的换行 → "a" ：原结尾空行新起点 1，前面不是换行，不再是行首。
        // 只比"起点 <= 区间结束"会多吞一行（"xa\n\nb\n" 里的 "b"），所以还要看它是不是真行首。
        const int newEndOffset = region.atEof ? int(m_text.size()) : region.spans.last().next;
        const auto isLineStart = [this](int off) {
            if (off == 0)
                return true;
            if (off <= 0 || off > int(m_text.size()))
                return false;
            return m_text.at(off - 1) == QLatin1Char('\n');
        };
        while (oldEndLine < lineTotal) {
            const int newOff = int(m_lines.at(oldEndLine).offset) + charDelta;
            if (newOff < newEndOffset || (newOff == newEndOffset && !isLineStart(newOff))) {
                ++oldEndLine;
                continue;
            }
            break;
        }

        const quint32 block = m_lines.at(oldEndLine - 1).block;
        if (block >= quint32(m_blocks.size()))
            break;
        const BlockRecord &b = m_blocks.at(int(block));
        const int blockEnd = int(b.firstLine + b.lineCount);
        if (blockEnd <= oldEndLine)
            break;   // 已经对齐到块边界

        // 区间切在了块中间：把扫描下限推到该块末尾再来一轮
        minEnd = blockEnd < lineTotal ? lineStart(blockEnd) + charDelta : m_text.size();
        if (region.atEof && minEnd > m_text.size())
            break;
    }

    const int newCount = int(scan.lines.size());
    if (newCount == 0)
        return 0;
    const int oldCount = qMax(1, oldEndLine - fromLine);

    if (notify)
        notify(fromLine, oldCount, newCount);

    const int lineDelta = newCount - oldCount;

    // 1) 块表：删掉与被替换区间相交的块，插入新块（firstLine 已是全局行号）
    int firstBlock = 0;
    while (firstBlock < m_blocks.size()
           && int(m_blocks.at(firstBlock).firstLine + m_blocks.at(firstBlock).lineCount)
                   <= fromLine)
        ++firstBlock;
    int lastBlock = firstBlock;
    while (lastBlock < m_blocks.size() && int(m_blocks.at(lastBlock).firstLine) < oldEndLine)
        ++lastBlock;
    const int oldBlockCount = lastBlock - firstBlock;
    const int newBlockCount = int(scan.blocks.size());

    m_blocks.remove(firstBlock, oldBlockCount);
    if (newBlockCount > 0) {
        m_blocks.insert(firstBlock, newBlockCount, BlockRecord{});
        for (int i = 0; i < newBlockCount; ++i)
            m_blocks[firstBlock + i] = scan.blocks.at(i);
    }

    // 2) 行表：替换区间
    // 目录统计先扣掉被替换掉的旧行，插完新行再加回来（见下面的增量更新）。
    const int oldFirstToc = m_firstTocLine;
    for (int i = fromLine; i < fromLine + oldCount && i < m_lines.size(); ++i) {
        const quint8 k = m_lines.at(i).kind;
        if (k >= LineH1 && k <= LineH9)
            --m_headingCount;
        else if (k == LineToc)
            --m_tocCount;
    }
    m_lines.remove(fromLine, oldCount);
    m_lines.insert(fromLine, newCount, LineRecord{});
    for (int i = 0; i < newCount; ++i) {
        LineRecord r = scan.lines.at(i);
        r.block = quint32(int(r.block) + firstBlock);
        m_lines[fromLine + i] = r;
    }

    // 2.1) 目录统计增量更新：标题数与第一条 @[TOC] 行号都按替换区间修正，
    // 不再让"编辑一次就整篇重扫"。只有真的把唯一那条目录行删掉时才回退到全表找。
    int newFirstToc = -1;
    for (int i = 0; i < newCount; ++i) {
        const quint8 k = m_lines.at(fromLine + i).kind;
        if (k >= LineH1 && k <= LineH9) {
            ++m_headingCount;
        } else if (k == LineToc) {
            ++m_tocCount;
            if (newFirstToc < 0)
                newFirstToc = fromLine + i;
        }
    }
    if (m_headingCount < 0)
        m_headingCount = 0;
    if (m_tocCount <= 0) {
        m_tocCount = 0;
        m_firstTocLine = -1;
    } else if (oldFirstToc >= 0 && oldFirstToc < fromLine) {
        m_firstTocLine = oldFirstToc;          // 改动在它之后，行号不受影响
    } else if (newFirstToc >= 0) {
        m_firstTocLine = newFirstToc;
    } else if (oldFirstToc >= fromLine + oldCount) {
        m_firstTocLine = oldFirstToc + lineDelta;
    } else {
        m_firstTocLine = -1;
        for (int i = 0; i < m_lines.size(); ++i) {
            if (m_lines.at(i).kind == LineToc) {
                m_firstTocLine = i;
                break;
            }
        }
    }

    // 3) 后续行：偏移平移 charDelta，块号平移 blockDelta
    const int blockDelta = newBlockCount - oldBlockCount;
    for (int i = fromLine + newCount; i < m_lines.size(); ++i) {
        m_lines[i].offset = quint32(int(m_lines[i].offset) + charDelta);
        if (blockDelta != 0)
            m_lines[i].block = quint32(int(m_lines[i].block) + blockDelta);
    }
    for (int i = firstBlock + newBlockCount; i < m_blocks.size(); ++i)
        m_blocks[i].firstLine = quint32(int(m_blocks[i].firstLine) + lineDelta);

    if (result)
        *result = { true, fromLine, oldCount, newCount };
    return newCount;
}

// ---------------------------------------------------------------------------
// 自检
// ---------------------------------------------------------------------------

bool MarkdownLines::checkConsistency(QString *why) const
{
    auto fail = [&](const QString &msg) {
        if (why)
            *why = msg;
        return false;
    };
    if (m_lines.isEmpty())
        return m_text.isEmpty() ? true : fail(QStringLiteral("有正文但没有行记录"));

    // 目录统计必须与行表一致（增量编辑最容易在这里留暗账）
    int headings = 0;
    int tocFirst = -1;
    int tocCount = 0;
    for (int i = 0; i < m_lines.size(); ++i) {
        const quint8 k = m_lines.at(i).kind;
        if (k >= LineH1 && k <= LineH9)
            ++headings;
        else if (k == LineToc) {
            ++tocCount;
            if (tocFirst < 0)
                tocFirst = i;
        }
    }
    if (headings != m_headingCount)
        return fail(QStringLiteral("标题计数与行表不一致（%1 vs %2）")
                            .arg(headings).arg(m_headingCount));
    if (tocCount != m_tocCount || tocFirst != m_firstTocLine)
        return fail(QStringLiteral("目录统计与行表不一致（%1/%2 vs %3/%4）")
                            .arg(tocCount).arg(tocFirst).arg(m_tocCount).arg(m_firstTocLine));

    for (int i = 0; i < m_lines.size(); ++i) {
        const LineRecord &r = m_lines.at(i);
        if (int(r.offset) + int(r.length) > m_text.size())
            return fail(QStringLiteral("第 %1 行越界").arg(i));
        if (i + 1 < m_lines.size()) {
            const LineRecord &next = m_lines.at(i + 1);
            // 行尾是 \n 还是 \r\n 都合法：只要求中间恰好隔一个或两个字符，且确实是换行
            const int gap = int(next.offset) - (int(r.offset) + int(r.length));
            const int at = int(r.offset) + int(r.length);
            const bool ok = (gap == 1 && at < m_text.size()
                             && m_text.at(at) == QLatin1Char('\n'))
                    || (gap == 2 && at + 1 < m_text.size()
                        && m_text.at(at) == QLatin1Char('\r')
                        && m_text.at(at + 1) == QLatin1Char('\n'));
            if (!ok)
                return fail(QStringLiteral("第 %1 行行尾不合法（间隔 %2）").arg(i).arg(gap));
        }
        if (int(r.block) >= m_blocks.size())
            return fail(QStringLiteral("第 %1 行块号越界").arg(i));
        const BlockRecord &b = m_blocks.at(int(r.block));
        if (quint32(i) < b.firstLine || quint32(i) >= b.firstLine + b.lineCount)
            return fail(QStringLiteral("第 %1 行不在自己的块区间内").arg(i));
        if (r.skip != kindIsSkip(r.kind))
            return fail(QStringLiteral("第 %1 行 skip 标记与类型不符").arg(i));
    }

    for (int bi = 0; bi < m_blocks.size(); ++bi) {
        const BlockRecord &b = m_blocks.at(bi);
        if (b.lineCount == 0)
            return fail(QStringLiteral("第 %1 个块没有行").arg(bi));
        if (int(b.firstLine + b.lineCount) > m_lines.size())
            return fail(QStringLiteral("第 %1 个块越界").arg(bi));
        if (bi + 1 < m_blocks.size()
            && m_blocks.at(bi + 1).firstLine != b.firstLine + b.lineCount)
            return fail(QStringLiteral("块 %1 与 %2 之间有空隙").arg(bi).arg(bi + 1));
    }
    return true;
}

QString MarkdownLines::debugDump() const
{
    QString out;
    out += QStringLiteral("=== lines (%1)\n").arg(m_lines.size());
    for (int i = 0; i < m_lines.size(); ++i) {
        const LineRecord &r = m_lines.at(i);
        out += QStringLiteral("#%1 off=%2 len=%3 kind=%4 blk=%5 skip=%6  [%7]\n")
                       .arg(i).arg(r.offset).arg(r.length).arg(r.kind).arg(r.block)
                       .arg(r.skip ? 1 : 0).arg(lineText(i).left(24));
    }
    out += QStringLiteral("=== blocks (%1)\n").arg(m_blocks.size());
    for (int i = 0; i < m_blocks.size(); ++i) {
        const BlockRecord &b = m_blocks.at(i);
        out += QStringLiteral("b%1 first=%2 count=%3 kind=%4\n")
                       .arg(i).arg(b.firstLine).arg(b.lineCount).arg(b.kind);
    }
    return out;
}

} // namespace LiteMark
