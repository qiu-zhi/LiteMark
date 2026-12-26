#pragma once

#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVector>

#include <functional>

namespace LiteMark {

// 文章目录占位语法：必须是完整的 @[TOC](...)，括号里的文字是自定义标题（可为空）。
// 括号内标题最多保留 kTocTitleMaxChars 个字符。
constexpr int kTocTitleMaxChars = 32;
bool isTocLine(QStringView t);
// 仅在 isTocLine(t) 为真时有意义；括号为空返回空串（不再默认补「目录」）。
QString tocLineTitle(QStringView t);

// 一行的语义分类。只描述"这是什么行"，不含任何样式。
enum LineKind : quint8 {
    LineBlank = 0,
    LineParagraph,
    LineH1,
    LineH2,
    LineH3,
    LineH4,
    LineH5,
    LineH6,
    // 七到九级标题：CommonMark 只认 1~6，但实际写长文时 `#######` 很常见
    // （用户 2026-12-08 报"到了 7 级就渲染失败"，要求支持到 9 级）。
    // 这几级只在本编辑器里成立，字号逐级递减、仍然加粗。
    LineH7,
    LineH8,
    LineH9,
    LineQuote,          // 引用里的普通行（含 > 前缀）
    LineListItem,       // 列表项首行（带标记）
    LineListCont,       // 列表项续行（只有缩进）
    LineFenceOpen,      // ```cpp —— 右侧渲染成语言角标
    LineFenceBody,
    LineFenceClose,     // ``` —— 右侧是折叠区的结尾标记行
    LineCodeIndented,   // 四空格缩进代码
    LineTableHead,
    LineTableDelim,     // | --- | —— 不显示
    LineTableRow,
    LineHr,
    LineLinkDef,        // [a]: url / [^1]: ...
    LineHtml,           // 原始 HTML（按正文显示，不隐藏）
    LineSetextUnderline,// ==== / ---- —— 并入上一行标题，不显示
    LineImage,          // 整行只有一张图（Markdown 或裸 <img>），右侧渲染图片
    LineToc,            // @[TOC](xxx) —— CSDN 的文章目录占位，右侧渲染成目录
    LineKindCount
};

enum LineFlag : quint8 {
    FlagBlockFirst = 0x01,
    FlagBlockLast = 0x02,
    FlagTask = 0x04,
    FlagTaskDone = 0x08,
    FlagInQuote = 0x10,
    FlagTableHeader = 0x20
};

enum BlockKind : quint8 {
    BlockParagraph = 0,
    BlockHeading,
    BlockQuote,
    BlockList,
    BlockFence,
    BlockTable,
    BlockHr,
    BlockHtml,
    BlockLinkDef,
    BlockBlank,
    BlockCodeIndented
};

// 行记录：约 20 字节/行。刻意不存 QString —— 标记与语言串都是"行内的一段"，
// 存长度就够，文本只在 MarkdownLines 的正文里存一份。
struct LineRecord {
    quint32 offset = 0;    // 行首在全文的偏移（不含换行符）
    quint32 length = 0;    // 行长度（不含换行符）
    quint32 block = 0;     // 所属块序号
    quint8 kind = LineBlank;
    quint8 indent = 0;     // 引用/列表层级
    quint8 flags = 0;
    quint8 markerLen = 0;  // 行首标记长度（> / - / 1. / - [x] / ```）
    quint8 langLen = 0;    // 代码语言串长度（FenceOpen）
    bool skip = false;     // 右侧无视觉输出 → 恒 0 高
};

// 块表：折叠区间与块级上下文都从这里推。
struct BlockRecord {
    quint32 firstLine = 0;   // = 折叠区间的 foldStart
    quint32 lineCount = 0;   // foldEnd = firstLine + lineCount - 1
    quint8 kind = BlockParagraph;
    quint8 flags = 0;        // bit0 = collapsed（视图状态，P1 用）
};

// 行内片段：给左侧上色、给右侧拼富文本。**按需生成，不常驻模型**。
enum InlineStyle : quint8 {
    SpanBold = 0x01,
    SpanItalic = 0x02,
    SpanCode = 0x04,
    SpanDel = 0x08,
    SpanLink = 0x10,
    // Markdown 本身没有下划线语法，借用行内 HTML 的 <u>…</u>（GitHub 也这么干）。
    // 定界符是 3 个字符（<u> / </u>），不是 2 个。
    SpanUnderline = 0x20
};

struct InlineSpan {
    int start = 0;      // 相对行首
    int length = 0;
    quint8 style = 0;
    QString target;     // 链接地址（其余样式为空）
};

// Markdown 的行/块模型（纯数据，无 Qt GUI 依赖）。P0 的交付物：
//   - 一次全量扫描得到行表 + 块表
//   - 增量编辑（插入 / 删除）只重扫受影响的区间
//   - 行内片段按需生成
class MarkdownLines
{
public:
    // 一次增量编辑的结果，供模型层发正确的信号
    struct EditResult {
        bool ok = false;
        int firstLine = 0;   // 受影响的第一行
        int oldLines = 0;    // 这段区间原来的行数
        int newLines = 0;    // 现在这段区间有多少行
    };

    void setText(const QString &text);
    const QString &text() const { return m_text; }

    int lineCount() const { return int(m_lines.size()); }
    int blockCount() const { return int(m_blocks.size()); }
    const LineRecord &line(int i) const { return m_lines.at(i); }
    const BlockRecord &block(int i) const { return m_blocks.at(i); }
    // 折叠状态是视图状态，但存在块表里（行号与块一一对应，放一起才不会各存一份）
    BlockRecord &blockMutable(int i) { return m_blocks[i]; }

    QString lineText(int i) const;
    int lineStart(int i) const { return int(m_lines.at(i).offset); }
    // 表格单元格：按"没被转义的 |"切分，\| 还原成竖线。
    // 非表格行返回空表。
    QStringList tableCells(int i) const;
    // 表格单元格的行内富文本（代码 / 链接 / 加粗等）。逐格独立扫描片段，
    // 偏移天然相对单元格自身，不会和整行的 | 分隔符错位。
    QStringList tableCellsHtml(int i) const;
    // 表格列对齐（来自分隔行 `|:--|:-:|--:|`）：每列 0=左 1=中 2=右。
    // 整块共用一份（按块首行查），非表格行返回空表。
    QVector<int> tableAligns(int i) const;
    // 偏移 → 行号，二分，O(log n)
    int lineAtOffset(int offset) const;
    QString marker(int i) const;
    QString lang(int i) const;
    QVector<InlineSpan> inlineSpans(int i) const;
    // 行内片段（相对**整行原文**，含行首标记）。
    // inlineSpans() 扣掉了块标记，偏移对不上原文 —— 改原文（去掉加粗标记之类）
    // 必须用这一份，否则会算错位置。
    QVector<InlineSpan> inlineSpansRaw(int i) const;
    // 去掉块标记后的纯文本（给表格单元格、fallback 用）
    QString plainBody(int i) const;
    // 行内片段 → 富文本 HTML（P1 的右侧只读渲染直接用这个，避免在 QML 里做字符串处理）
    QString richHtml(int i) const;
    // 裸 HTML 的 <p align="center"> / <center> / <div align="right"> 等块对齐：
    // 返回 0=左 1=中 2=右。当前行不在 HTML 对齐块里统一返回 0。
    int lineAlign(int i) const;

    // notify 在"已算出会影响哪些行、但还没改数据"的时候回调，
    // 模型层据此发 beginInsertRows / beginRemoveRows（Qt 要求先发信号再改数据）。
    using EditNotifier = std::function<void(int firstLine, int oldLines, int newLines)>;

    bool insertText(int offset, const QString &text, EditResult *result = nullptr,
                    const EditNotifier &notify = {});
    bool removeRange(int offset, int length, EditResult *result = nullptr,
                     const EditNotifier &notify = {});

    // 目录统计：随行表一起维护，O(1) 查询。
    // 打开大文件时不必再为"目录根节点 / 预览目录块"多扫一遍全文。
    int headingCount() const { return m_headingCount; }
    bool hasTocLine() const { return m_tocCount > 0; }
    // 第一条 @[TOC](…) 的行号；没有返回 -1。
    int firstTocLine() const { return m_firstTocLine; }

    // 自检：行表与正文是否自洽（偏移连续、行数对得上、块区间合法）
    bool checkConsistency(QString *why = nullptr) const;
    // 调试用：把行表与块表打印成文本
    QString debugDump() const;

    static bool kindIsSkip(quint8 kind);

private:
    void buildAll();
    // 编辑的核心：先从 fromLine 扫到"编辑点之后的下一个空行"，
    // 再用扫到的行数反推旧表里要替换掉多少行（两边必须由同一个偏移推导）。
    int applyEdit(int fromLine, int minEndOffset, int charDelta, EditResult *result,
                  const EditNotifier &notify);

    QString m_text;
    QVector<LineRecord> m_lines;
    QVector<BlockRecord> m_blocks;
    // 与行表同步维护的目录统计（见 headingCount / firstTocLine）
    int m_headingCount = 0;
    int m_tocCount = 0;
    int m_firstTocLine = -1;
};

} // namespace LiteMark
