#include "MarkdownLineModel.h"
#include "HtmlCompat.h"
#include "TocListModel.h"

#include <QClipboard>
#include <QRegularExpression>
#include <QDateTime>
#include <QGuiApplication>
#include <QTextDocument>
#include <QAbstractTextDocumentLayout>
#include <QtMath>

namespace LiteMark {

namespace {

// 探针视图用的短标签：一眼看出这一行被判成了什么
const char *kindName(quint8 kind)
{
    switch (kind) {
    case LineBlank: return "blank";
    case LineParagraph: return "text";
    case LineH1: return "h1";
    case LineH2: return "h2";
    case LineH3: return "h3";
    case LineH4: return "h4";
    case LineH5: return "h5";
    case LineH6: return "h6";
    case LineH7: return "h7";
    case LineH8: return "h8";
    case LineH9: return "h9";
    case LineQuote: return "quote";
    case LineListItem: return "item";
    case LineListCont: return "cont";
    case LineFenceOpen: return "fence>";
    case LineFenceBody: return "code";
    case LineFenceClose: return "fence<";
    case LineCodeIndented: return "icode";
    case LineTableHead: return "thead";
    case LineTableDelim: return "tdelim";
    case LineTableRow: return "trow";
    case LineHr: return "hr";
    case LineLinkDef: return "linkdef";
    case LineHtml: return "html";
    case LineSetextUnderline: return "setext";
    case LineImage: return "image";
    case LineToc: return "toc";
    default: return "?";
    }
}

// 单元格文本的"显示宽度"：CJK 按两格算，去掉 Markdown 标记
int displayWidth(const QString &raw)
{
    QString s = raw;
    static const QRegularExpression link(QStringLiteral("\\[([^\\]]*)\\]\\([^)]*\\)"));
    s.replace(link, QStringLiteral("\\1"));
    s.remove(QLatin1Char('`'));
    s.remove(QLatin1Char('*'));
    s.remove(QLatin1Char('~'));
    s.remove(QLatin1Char('_'));
    int w = 0;
    for (const QChar ch : s) {
        const ushort u = ch.unicode();
        if (u < 0x20)
            continue;
        w += (u >= 0x2E80) ? 2 : 1;
    }
    return w;
}

// 命中规则的"全词"判定：命中前后不能紧挨着字母、数字或下划线。
// 与查找条里的正则 /[A-Za-z0-9_]/ 保持一致（只认 ASCII，
// 中文紧挨着不算词的一部分）。
bool isWordBoundary(const QString &text, int at, int len)
{
    auto isWordChar = [](QChar c) {
        const ushort u = c.unicode();
        return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')
                || (u >= '0' && u <= '9') || u == '_';
    };
    if (at > 0 && isWordChar(text.at(at - 1)))
        return false;
    const int end = at + len;
    if (end < text.size() && isWordChar(text.at(end)))
        return false;
    return true;
}

constexpr int kMaxUndo = 1000;
constexpr qint64 kTypingMergeMs = 600;

} // namespace

MarkdownLineModel::MarkdownLineModel(QObject *parent)
    : QAbstractListModel(parent)
{
    // 空文档也要有一行：count == 0 时没有任何行代理，新建的空白文件
    // 会"点不到、打不了字、粘不进去"。MarkdownLines 的 buildAll() 本来
    // 就把空正文当成一行，这里只是主动建一次，别等 setText 触发。
    m_lines.setText(QString());
    m_tocModel = new TocListModel(this, this);
}

QObject *MarkdownLineModel::tocModel() const
{
    return m_tocModel;
}

int MarkdownLineModel::count() const
{
    QMutexLocker lk(&m_mutex);
    return m_lines.lineCount();
}

int MarkdownLineModel::textSize() const
{
    QMutexLocker lk(&m_mutex);
    return int(m_lines.text().size());
}

QString MarkdownLineModel::text() const
{
    QMutexLocker lk(&m_mutex);
    return m_lines.text();
}

bool MarkdownLineModel::canUndo() const
{
    QMutexLocker lk(&m_mutex);
    return m_undoPos > 0;
}

bool MarkdownLineModel::canRedo() const
{
    QMutexLocker lk(&m_mutex);
    return m_undoPos < int(m_undo.size());
}

int MarkdownLineModel::foldMask() const
{
    QMutexLocker lk(&m_mutex);
    return m_foldMask;
}

QUrl MarkdownLineModel::baseUrl() const
{
    QMutexLocker lk(&m_mutex);
    return m_baseUrl;
}

int MarkdownLineModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    QMutexLocker lk(&m_mutex);
    return m_lines.lineCount();
}

QVariant MarkdownLineModel::data(const QModelIndex &index, int role) const
{
    QMutexLocker lk(&m_mutex);
    if (!index.isValid() || index.row() < 0 || index.row() >= m_lines.lineCount())
        return {};
    const int row = index.row();
    const LineRecord &r = m_lines.line(row);
    const BlockRecord &b = m_lines.block(int(r.block));
    const bool multiLineBlock = b.lineCount > 1;
    const bool collapsed = multiLineBlock && (b.flags & 0x01) != 0;

    switch (role) {
    case TextRole:
        return m_lines.lineText(row);
    case LineNumberRole:
        return row;
    case KindRole:
        return int(r.kind);
    case KindNameRole:
        return QString::fromLatin1(kindName(r.kind));
    case IndentRole:
        return int(r.indent);
    case BlockRole:
        return int(r.block);
    case SkipRole:
        return r.skip;
    case FirstOfBlockRole:
        return (r.flags & FlagBlockFirst) != 0;
    case LastOfBlockRole:
        return (r.flags & FlagBlockLast) != 0;
    case FoldStartRole:
        // 只有"块首行"才是折叠锚点，否则块内每一行都会画一个箭头。
        if (int(b.firstLine) != row || b.lineCount < kFoldMinBlockLines || !blockFoldable(b))
            return -1;
        return int(b.firstLine + b.lineCount) - 1;
    case CollapsedRole:
        return collapsed && int(b.firstLine) == row;
    case HiddenRole:
        return collapsed && int(b.firstLine) != row;
    case MarkerRole:
        return m_lines.marker(row);
    case LangRole:
        return m_lines.lang(row);
    case PlainRole:
        return m_lines.plainBody(row);
    case RichRole:
        return m_lines.richHtml(row);
    default:
        return {};
    }
}

QHash<int, QByteArray> MarkdownLineModel::roleNames() const
{
    return {
        { TextRole, "text" },
        { LineNumberRole, "lineNo" },
        { KindRole, "kind" },
        { KindNameRole, "kindName" },
        { IndentRole, "indent" },
        { BlockRole, "block" },
        { SkipRole, "skip" },
        { FirstOfBlockRole, "firstOfBlock" },
        { LastOfBlockRole, "lastOfBlock" },
        { FoldStartRole, "foldStart" },
        { CollapsedRole, "collapsed" },
        { HiddenRole, "hidden" },
        { MarkerRole, "marker" },
        { LangRole, "lang" },
        { PlainRole, "plain" },
        { RichRole, "rich" },
    };
}

void MarkdownLineModel::setText(const QString &text)
{
    // 计时：整篇重扫（行表 + 块表）是打开大文件时最贵的一步，
    // 性能测试（--perf-load）要单独看它花了多久。
    QElapsedTimer timer;
    timer.start();
    QMutexLocker lk(&m_mutex);
    beginResetModel();
    m_lines.setText(text);
    endResetModel();
    m_lastParseMs = timer.elapsed();
    m_lastSetTextMs = m_lastParseMs;
    m_lastSetTextAtMs = QDateTime::currentMSecsSinceEpoch();
    m_undo.clear();
    m_undoPos = 0;
    m_tableWeights.clear();
    emit countChanged();
    emit textChanged();
    emit undoStateChanged();
    emit lastParseMsChanged();
    emit lastSetTextMsChanged();
}

// ---------------------------------------------------------------------------
// 编辑：所有改动都过 applyRaw，只有 replaceRange 会记撤销
// ---------------------------------------------------------------------------

void MarkdownLineModel::applyRaw(int offset, int removedLen, const QString &inserted)
{
    QMutexLocker lk(&m_mutex);
    m_tableWeights.clear();
    const int size = int(m_lines.text().size());
    int removed = qBound(0, removedLen, size - qBound(0, offset, size));

    if (removed > 0) {
        int begun = 0;
        int first = 0;
        int oldLines = 0;
        int newLines = 0;
        m_lines.removeRange(
                offset, removed, nullptr,
                [this, &begun, &first, &oldLines, &newLines](int f, int o, int n) {
                    first = f;
                    oldLines = o;
                    newLines = n;
                    const int delta = n - o;
                    if (delta > 0) {
                        beginInsertRows({}, f + o, f + n - 1);
                        begun = 1;
                    } else if (delta < 0) {
                        beginRemoveRows({}, f + n, f + o - 1);
                        begun = -1;
                    }
                });
        if (begun == 1)
            endInsertRows();
        else if (begun == -1)
            endRemoveRows();
        const int last = qMax(first, first + qMax(oldLines, newLines) - 1);
        if (m_lines.lineCount() > 0) {
            emit dataChanged(index(qBound(0, first, m_lines.lineCount() - 1)),
                             index(qBound(0, last, m_lines.lineCount() - 1)));
        }
        if (begun != 0)
            notifyRenumbered(last + 1);
        emit linesChanged(first);
        emit countChanged();
    }

    if (!inserted.isEmpty()) {
        int begun = 0;
        int first = 0;
        int oldLines = 0;
        int newLines = 0;
        m_lines.insertText(
                offset, inserted, nullptr,
                [this, &begun, &first, &oldLines, &newLines](int f, int o, int n) {
                    first = f;
                    oldLines = o;
                    newLines = n;
                    const int delta = n - o;
                    if (delta > 0) {
                        beginInsertRows({}, f + o, f + n - 1);
                        begun = 1;
                    } else if (delta < 0) {
                        beginRemoveRows({}, f + n, f + o - 1);
                        begun = -1;
                    }
                });
        if (begun == 1)
            endInsertRows();
        else if (begun == -1)
            endRemoveRows();
        const int last = qMax(first, first + qMax(oldLines, newLines) - 1);
        if (m_lines.lineCount() > 0) {
            emit dataChanged(index(qBound(0, first, m_lines.lineCount() - 1)),
                             index(qBound(0, last, m_lines.lineCount() - 1)));
        }
        if (begun != 0)
            notifyRenumbered(last + 1);
        emit linesChanged(first);
        emit countChanged();
    }

    emit textChanged();
}

void MarkdownLineModel::notifyRenumbered(int afterRow)
{
    // 行数一变（插入 / 删除 / 合并），改动点之后所有行的 lineNo 都整体平移了。
    // 视图里已经建出来的代理是按 role 取 lineNo 的：不通知，它们就停在旧编号 ——
    // 中间回车后，新行代理和被挤下去的旧行代理都满足 focusLine === lineNo，
    // 两根光标（用户截图）；行高也记到了错的行号上，滚动条记账跟着错。
    // 只刷 LineNumberRole：其它角色跟着行内容走，行平移不会让它们变。
    const int lastRow = m_lines.lineCount() - 1;
    if (afterRow < 0 || afterRow > lastRow)
        return;
    emit dataChanged(index(afterRow), index(lastRow), {LineNumberRole});
}

void MarkdownLineModel::pushCommand(int offset, const QString &removed, const QString &inserted,
                                    bool typing)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    // 打字合并：同一位置连续插入、且间隔很短，合成一条
    if (typing && m_undoPos > 0 && m_undoPos == int(m_undo.size())) {
        EditCommand &last = m_undo[m_undoPos - 1];
        if (!last.bigInsert && last.removed.isEmpty() && removed.isEmpty()
            && last.offset + int(last.inserted.size()) == offset
            && now - last.stamp <= kTypingMergeMs) {
            last.inserted += inserted;
            last.stamp = now;
            return;
        }
    }

    // 在历史中间改动：丢掉可重做的分支
    if (m_undoPos < int(m_undo.size()))
        m_undo.resize(m_undoPos);

    EditCommand cmd;
    cmd.offset = offset;
    cmd.removed = removed;
    // 大插入不把正文留在撤销栈里：1GB 粘贴在栈里再存一份，等于正文之外永久
    // 多背 1GB（而且这份还会和正文共享过缓冲区，之后每次编辑都得先 detach）。
    // 撤销一次插入只需要"位置 + 长度"，文本本身用不上；代价是这一次不能重做，
    // 所以 undo() 会把这条命令整条摘掉。
    if (inserted.size() > kBigEditKeepText) {
        cmd.insertedLen = int(inserted.size());
        cmd.bigInsert = true;
    } else {
        cmd.inserted = inserted;
    }
    cmd.stamp = now;
    m_undo.append(cmd);
    m_undoPos = int(m_undo.size());
    trimUndo();
}

void MarkdownLineModel::trimUndo()
{
    if (int(m_undo.size()) <= kMaxUndo)
        return;
    const int drop = int(m_undo.size()) - kMaxUndo;
    m_undo.remove(0, drop);
    m_undoPos = qMax(0, m_undoPos - drop);
}

void MarkdownLineModel::replaceRange(int offset, int removedLen, const QString &inserted,
                                    bool typing)
{
    const int size = int(m_lines.text().size());
    if (offset < 0 || offset > size)
        return;
    const int removed = qBound(0, removedLen, size - offset);
    if (removed == 0 && inserted.isEmpty())
        return;

    const QString old = m_lines.text().mid(offset, removed);
    if (old == inserted)
        return;

    pushCommand(offset, old, inserted, typing);
    applyRaw(offset, removed, inserted);
    emit undoStateChanged();
}

void MarkdownLineModel::insertText(int offset, const QString &text)
{
    if (text.isEmpty())
        return;
    replaceRange(offset, 0, text, false);
}

void MarkdownLineModel::removeRange(int offset, int length)
{
    if (length <= 0)
        return;
    replaceRange(offset, length, QString(), false);
}

int MarkdownLineModel::undo()
{
    if (m_undoPos <= 0)
        return -1;
    const EditCommand cmd = m_undo.at(m_undoPos - 1);   // 拷贝：applyRaw 可能触发重排
    if (cmd.bigInsert) {
        // 栈里没留正文，靠长度删回去；删完这条命令就再也没法重做，直接摘掉。
        // 粘贴覆盖了选区时还要把被覆盖的那段放回去 —— 它的文本在 cmd.removed 里。
        applyRaw(cmd.offset, cmd.insertedLen, QString());
        if (!cmd.removed.isEmpty())
            applyRaw(cmd.offset, 0, cmd.removed);
        --m_undoPos;
        m_undo.remove(m_undoPos);
        emit undoStateChanged();
        return cmd.offset;
    }
    if (!cmd.inserted.isEmpty())
        applyRaw(cmd.offset, int(cmd.inserted.size()), QString());
    if (!cmd.removed.isEmpty())
        applyRaw(cmd.offset, 0, cmd.removed);
    --m_undoPos;
    emit undoStateChanged();
    return cmd.offset;
}

int MarkdownLineModel::redo()
{
    if (m_undoPos >= int(m_undo.size()))
        return -1;
    const EditCommand cmd = m_undo.at(m_undoPos);
    // 大插入的命令撤销时就被摘掉了，正常走不到这里；真出现就跳过，不要用空串重放。
    if (cmd.bigInsert) {
        ++m_undoPos;
        emit undoStateChanged();
        return -1;
    }
    if (!cmd.removed.isEmpty())
        applyRaw(cmd.offset, int(cmd.removed.size()), QString());
    if (!cmd.inserted.isEmpty())
        applyRaw(cmd.offset, 0, cmd.inserted);
    ++m_undoPos;
    emit undoStateChanged();
    return cmd.offset;
}

// ---------------------------------------------------------------------------
// 文本查询（QML 拿行号、偏移都走这里，不在 JS 里数换行）
// ---------------------------------------------------------------------------

QString MarkdownLineModel::lineText(int line) const
{
    // 渲染线程会从这里读（EditorCanvasItem::layout 排版）. 见 m_mutex 的注释。
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return {};
    return m_lines.lineText(line);
}

QString MarkdownLineModel::lineMarker(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return {};
    return m_lines.marker(line);
}

QString MarkdownLineModel::lineLang(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return {};
    return m_lines.lang(line);
}

QString MarkdownLineModel::linePlainBody(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return {};
    return m_lines.plainBody(line);
}

QString MarkdownLineModel::lineRichHtml(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return {};
    return m_lines.richHtml(line);
}

QStringList MarkdownLineModel::lineTableCellsHtml(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return {};
    return m_lines.tableCellsHtml(line);
}

LineRecord MarkdownLineModel::lineRecord(int line) const
{
    // 同上：给渲染线程用的**按值**副本，不要让它拿 m_lines 里那张表的引用
    // （applyRaw 的 removeRange 会让它的 QVector 重新分配）。
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return LineRecord{};
    return m_lines.line(line);
}

int MarkdownLineModel::lineStart(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return -1;
    return m_lines.lineStart(line);
}

int MarkdownLineModel::lineLength(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return 0;
    return int(m_lines.line(line).length);
}

int MarkdownLineModel::lineEnd(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return -1;
    return m_lines.lineStart(line) + int(m_lines.line(line).length);
}

int MarkdownLineModel::lineAtOffset(int offset) const
{
    QMutexLocker lk(&m_mutex);
    if (m_lines.lineCount() == 0)
        return 0;
    return m_lines.lineAtOffset(qBound(0, offset, int(m_lines.text().size())));
}

QString MarkdownLineModel::textRange(int offset, int length) const
{
    QMutexLocker lk(&m_mutex);
    const int size = int(m_lines.text().size());
    if (offset < 0 || length <= 0 || offset >= size)
        return {};
    return m_lines.text().mid(offset, qMin(length, size - offset));
}

QString MarkdownLineModel::eol() const
{
    QMutexLocker lk(&m_mutex);
    const QString &t = m_lines.text();
    const int nl = t.indexOf(QLatin1Char('\n'));
    if (nl > 0 && t.at(nl - 1) == QLatin1Char('\r'))
        return QStringLiteral("\r\n");
    return QStringLiteral("\n");
}

int MarkdownLineModel::mergeWithNext(int line)
{
    if (line < 0 || line >= m_lines.lineCount() - 1)
        return 0;
    const int from = lineStart(line) + lineLength(line);
    const int to = lineStart(line + 1);
    if (to <= from)
        return 0;
    replaceRange(from, to - from, QString(), false);
    return to - from;
}

void MarkdownLineModel::splitLine(int line, int offset)
{
    if (line < 0 || line >= m_lines.lineCount())
        return;
    const int at = lineStart(line) + qBound(0, offset, lineLength(line));
    replaceRange(at, 0, eol(), false);
}

void MarkdownLineModel::setClipboard(const QString &text)
{
    if (QClipboard *cb = QGuiApplication::clipboard())
        cb->setText(text, QClipboard::Clipboard);
}

QString MarkdownLineModel::clipboardText() const
{
    if (QClipboard *cb = QGuiApplication::clipboard())
        return cb->text(QClipboard::Clipboard);
    return {};
}

// ---------------------------------------------------------------------------
// 大文档的剪贴板快路径
// ---------------------------------------------------------------------------

int MarkdownLineModel::copyRangeToClipboard(int offset, int length)
{
    // 新内容进剪贴板，上一次"等确认"的那份缓存就没意义了，先放掉再复制。
    m_pendingPaste.clear();
    QString part;
    {
        QMutexLocker lk(&m_mutex);
        const QString &all = m_lines.text();
        const int size = int(all.size());
        if (offset < 0 || length <= 0 || offset >= size)
            return 0;
        const int want = qMin(length, size - offset);
        // 硬闸门：超大选区不写系统剪贴板。放在 mid 之前，别先复制出一份
        // 超大缓冲区再拒。返回 -1 让界面提示选区超限。
        if (want > kMaxCopyChars)
            return -1;
        // 整段选取（0 + 全文）时 mid() 返回共享引用，不复制数据。
        part = all.mid(offset, want);
    }
    // 这里**不做** part.detach()。试过：1GB 文档上复制从 1.5ms 变成 220ms、
    // 常驻内存多 1043MB，而"复制后第一次编辑"并没有变快（311ms vs 268ms）——
    // 那一笔开销来自 QString 是连续缓冲区、插入时整体扩容重拷，跟剪贴板是否
    // 共享引用无关。既然两头都不赚，就不为它多付一份内存。
    // 别持着锁去写剪贴板：Windows 侧这一步可能阻塞在别的进程上（OLE）。
    if (QClipboard *cb = QGuiApplication::clipboard())
        cb->setText(part, QClipboard::Clipboard);
    else
        return 0;
    return int(part.size());
}

// 把外部剪贴板文本归一化：CRLF / CR → 本文档的换行符，去掉 NUL。
// 一遍扫描 + 预留容量。绝大多数剪贴板内容是"已经是 LF、没有 NUL"的，
// 这时直接返回原串（隐式共享，零拷贝）—— 旧路径在 JS 里连做两次整串 replace，
// 1GB 粘贴因此多出两份完整中间串。
static QString normalizeForPaste(const QString &in, const QString &eol)
{
    bool hasCr = false;
    bool hasNul = false;
    for (int i = 0; i < in.size() && !(hasCr && hasNul); ++i) {
        const QChar c = in.at(i);
        if (c == QLatin1Char('\r'))
            hasCr = true;
        else if (c.unicode() == 0)
            hasNul = true;
    }
    // 全是 LF 且本文档也用 LF：原样返回。
    if (!hasCr && !hasNul && eol == QLatin1String("\n"))
        return in;

    QString out;
    out.reserve(in.size() + (eol.size() - 1) * 64);
    const int n = in.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = in.at(i);
        if (c.unicode() == 0)
            continue;                       // NUL 一律丢掉
        if (c == QLatin1Char('\r')) {
            if (i + 1 < n && in.at(i + 1) == QLatin1Char('\n'))
                ++i;                        // CRLF 整体处理
            out += eol;
        } else if (c == QLatin1Char('\n')) {
            out += eol;
        } else {
            out += c;
        }
    }
    return out;
}

QVariantMap MarkdownLineModel::pasteFromClipboard(int offset, int removedLen, bool force)
{
    QVariantMap r;
    r.insert(QStringLiteral("ok"), false);
    r.insert(QStringLiteral("blocked"), false);
    r.insert(QStringLiteral("chars"), 0);
    r.insert(QStringLiteral("offset"), offset);

    QString raw = m_pendingPaste;
    if (raw.isNull()) {
        if (QClipboard *cb = QGuiApplication::clipboard())
            raw = cb->text(QClipboard::Clipboard);
        if (raw.isNull())
            return r;
    }
    if (raw.isEmpty()) {
        m_pendingPaste.clear();
        return r;
    }

    // 大粘贴先问一句：1GB 粘回正文要三份内存（原串 + 中间串 + 新正文），
    // 而且这一次没有撤销可言（见 kBigEditKeepText）—— 闷头做完只会把整机拖住。
    if (!force && raw.size() > kLargePasteChars) {
        m_pendingPaste = raw;               // 缓存住，确认后不再读一次剪贴板
        r.insert(QStringLiteral("blocked"), true);
        r.insert(QStringLiteral("chars"), int(raw.size()));
        return r;
    }
    m_pendingPaste.clear();

    const QString text = normalizeForPaste(raw, eol());
    const int size = int(m_lines.text().size());
    const int at = qBound(0, offset, size);
    replaceRange(at, removedLen, text, false);

    r.insert(QStringLiteral("ok"), true);
    r.insert(QStringLiteral("chars"), int(raw.size()));
    r.insert(QStringLiteral("offset"), at + int(text.size()));
    return r;
}

void MarkdownLineModel::cancelPendingPaste()
{
    m_pendingPaste.clear();
}

QVariantList MarkdownLineModel::find(const QString &needle, bool caseSensitive, int limit) const
{
    QVariantList out;
    if (needle.isEmpty())
        return out;

    const QString &hay = m_lines.text();
    const auto flags = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    int from = 0;
    while (int(out.size()) < limit) {
        const int at = hay.indexOf(needle, from, flags);
        if (at < 0)
            break;
        QVariantMap m;
        m.insert(QStringLiteral("offset"), at);
        m.insert(QStringLiteral("length"), int(needle.size()));
        m.insert(QStringLiteral("line"), m_lines.lineAtOffset(at));
        out.append(m);
        from = at + qMax(1, int(needle.size()));
    }
    return out;
}

int MarkdownLineModel::replaceAll(const QString &needle, const QString &replacement,
                                  bool caseSensitive, bool wholeWord)
{
    if (needle.isEmpty())
        return 0;
    const QString hay = m_lines.text();
    const auto flags = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;

    QVector<int> hits;
    int from = 0;
    while (hits.size() < 20000) {
        const int at = hay.indexOf(needle, from, flags);
        if (at < 0)
            break;
        if (!wholeWord || isWordBoundary(hay, at, needle.size()))
            hits.append(at);
        from = at + qMax(1, int(needle.size()));
    }
    if (hits.isEmpty())
        return 0;

    // 把整段替换拼成一次 replaceRange：
    // 一来只记一条撤销记录（Ctrl+Z 一次回到替换前），
    // 二来不用逐个 replaceRange —— 那样撤销要按 N 次。
    //
    // 只拼 [first, last) 这一段：replaceRange 会把它整体替换掉，
    // 拼上整篇再传进去等于把前缀又插了一遍（文档会重复一截）。
    const int first = hits.first();
    const int last = hits.last() + needle.size();
    QString rebuilt;
    rebuilt.reserve(last - first);
    int cursor = first;
    for (int at : hits) {
        rebuilt += hay.mid(cursor, at - cursor);
        rebuilt += replacement;
        cursor = at + needle.size();
    }
    // 循环结束时 cursor == last，尾部由 replaceRange 自己保留

    replaceRange(first, last - first, rebuilt, false);
    return hits.size();
}

// ---------------------------------------------------------------------------
// 折叠
// ---------------------------------------------------------------------------
bool MarkdownLineModel::blockFoldable(const BlockRecord &b) const
{
    // 只有代码块可折叠（用户 2026-12-02 明确："折叠功能仅仅作用于代码这一块就行"）。
    // 表格 / 列表 / 引用 / 段落都不折叠 —— 表格和列表折起来反而看不出结构。
    if (b.kind != BlockFence)
        return false;
    return (m_foldMask & 1) != 0;
}

void MarkdownLineModel::setBaseUrl(const QUrl &u)
{
    QMutexLocker lk(&m_mutex);
    if (m_baseUrl == u)
        return;
    m_baseUrl = u;
    emit baseUrlChanged();
}

QUrl MarkdownLineModel::resolveUrl(const QString &src) const
{
    QMutexLocker lk(&m_mutex);
    if (src.isEmpty())
        return {};
    // Windows 绝对路径（D:\pics\a.png）：QUrl 会把 "D:" 当成 scheme，原样返回就废了
    if (src.size() > 2 && src.at(1) == QLatin1Char(':') && src.at(2) == QLatin1Char('/'))
        return QUrl::fromLocalFile(src);
    const QUrl u(src, QUrl::TolerantMode);
    if (!u.isRelative())
        return u;
    return m_baseUrl.resolved(u);
}

void MarkdownLineModel::setFoldMask(int mask)
{
    QMutexLocker lk(&m_mutex);
    if (m_foldMask == mask)
        return;
    m_foldMask = mask;

    // 关掉某类折叠时，已经折起来的同类块要展开，否则会留下一段看不见的内容
    for (int i = 0; i < m_lines.blockCount(); ++i) {
        const BlockRecord &b = m_lines.block(i);
        if ((b.flags & 0x01) && !blockFoldable(b))
            m_lines.blockMutable(i).flags &= quint8(~0x01);
    }

    if (m_lines.lineCount() > 0)
        emit dataChanged(index(0), index(m_lines.lineCount() - 1),
                         { FoldStartRole, CollapsedRole, HiddenRole });
    emit foldMaskChanged();
}

bool MarkdownLineModel::isFoldableLine(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return false;
    const BlockRecord &b = m_lines.block(int(m_lines.line(line).block));
    return int(b.firstLine) == line && b.lineCount >= kFoldMinBlockLines && blockFoldable(b);
}

bool MarkdownLineModel::setCollapsed(int firstLine, bool collapsed)
{
    QMutexLocker lk(&m_mutex);
    if (firstLine < 0 || firstLine >= m_lines.lineCount())
        return false;
    const int blockIndex = int(m_lines.line(firstLine).block);
    if (blockIndex < 0 || blockIndex >= m_lines.blockCount())
        return false;

    BlockRecord &b = m_lines.blockMutable(blockIndex);
    if (b.lineCount < kFoldMinBlockLines || int(b.firstLine) != firstLine || !blockFoldable(b))
        return false;

    const bool now = (b.flags & 0x01) != 0;
    if (now == collapsed)
        return true;

    b.flags = quint8(collapsed ? (b.flags | 0x01) : (b.flags & ~0x01));
    emit dataChanged(index(firstLine), index(firstLine + int(b.lineCount) - 1),
                     { CollapsedRole, HiddenRole, FoldStartRole });
    return true;
}

int MarkdownLineModel::setAllCollapsed(bool collapsed)
{
    QMutexLocker lk(&m_mutex);
    int changed = 0;
    int firstTouched = -1;
    int lastTouched = -1;
    const int blocks = m_lines.blockCount();
    for (int i = 0; i < blocks; ++i) {
        BlockRecord &b = m_lines.blockMutable(i);
        // 与 setCollapsed 的判定保持一致：正文不足 3 行的块折起来藏不掉内容
        if (b.lineCount < kFoldMinBlockLines || !blockFoldable(b))
            continue;
        const bool now = (b.flags & 0x01) != 0;
        if (now == collapsed)
            continue;
        b.flags = quint8(collapsed ? (b.flags | 0x01) : (b.flags & ~0x01));
        if (firstTouched < 0)
            firstTouched = int(b.firstLine);
        lastTouched = int(b.firstLine + b.lineCount) - 1;
        ++changed;
    }
    // 一次改动只发一次信号：块多的时候逐块发会把整篇重绘上百遍。
    if (changed > 0 && firstTouched >= 0)
        emit dataChanged(index(firstTouched), index(lastTouched),
                         { CollapsedRole, HiddenRole, FoldStartRole });
    return changed;
}

bool MarkdownLineModel::isCollapsed(int firstLine) const
{
    QMutexLocker lk(&m_mutex);
    if (firstLine < 0 || firstLine >= m_lines.lineCount())
        return false;
    const int blockIndex = int(m_lines.line(firstLine).block);
    if (blockIndex < 0 || blockIndex >= m_lines.blockCount())
        return false;
    return (m_lines.block(blockIndex).flags & 0x01) != 0;
}

bool MarkdownLineModel::lineHidden(int line) const
{
    // 渲染线程排版时每行都要问一次，见 m_mutex 注释。
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return false;
    const int blockIndex = int(m_lines.line(line).block);
    if (blockIndex < 0 || blockIndex >= m_lines.blockCount())
        return false;
    const BlockRecord &b = m_lines.block(blockIndex);
    if (b.lineCount < 2 || (b.flags & 0x01) == 0)
        return false;
    // 折起来后**保留前 kFoldPreviewLines 行正文**（用户 2026-12-02："超过 3 行
    // 折起来之后默认显示 3 行就行了"）。开围栏那行（块首）本来就一直显示，
    // 所以这里从块首往后数：块首之后的前 kFoldPreviewLines 行可见，其余隐藏。
    // 块首 = 开围栏，之后第 1..N 行是正文；末尾的闭围栏也一并隐藏。
    const int keep = kFoldPreviewLines;
    const int idx = line - int(b.firstLine);
    if (idx <= keep)
        return false;
    return true;
}

int MarkdownLineModel::blockFirstLine(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return line;
    const int blockIndex = int(m_lines.line(line).block);
    if (blockIndex < 0 || blockIndex >= m_lines.blockCount())
        return line;
    return int(m_lines.block(blockIndex).firstLine);
}

QVariantList MarkdownLineModel::tableWeights(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return {};
    const int bi = int(m_lines.line(line).block);
    if (bi < 0 || bi >= m_lines.blockCount())
        return {};
    const BlockRecord &b = m_lines.block(bi);
    if (b.kind != BlockTable || b.lineCount < 2)
        return {};

    auto cached = m_tableWeights.constFind(bi);
    if (cached != m_tableWeights.constEnd()) {
        QVariantList out;
        for (double w : cached.value())
            out.append(w);
        return out;
    }

    QVector<int> widths;
    for (int i = 0; i < int(b.lineCount); ++i) {
        const int ln = int(b.firstLine) + i;
        if (m_lines.line(ln).kind == LineTableDelim)
            continue;
        // 与渲染层共用同一套切列规则：转义的 \| 不算列分隔符
        const QStringList cells = m_lines.tableCells(ln);
        for (int c = 0; c < cells.size(); ++c) {
            if (c >= widths.size())
                widths.resize(c + 1);
            widths[c] = qMax(widths.at(c), displayWidth(cells.at(c)));
        }
    }
    if (widths.isEmpty())
        return {};

    // 按内容宽度分配列宽，但**每列至少占 12%**：
    // 纯按比例分时，一个长单元格会把其它列挤到只剩几个像素 ——
    // 表头"名称"被压成竖着的两个字（用户报的表格显示问题）。
    const int nCol = widths.size();
    QVector<double> raw;
    raw.reserve(nCol);
    for (int w : std::as_const(widths))
        raw.append(double(qBound(1, w, 44)));

    const double minShare = qMin(0.15, 1.0 / nCol);
    const double maxShare = qMax(minShare, qMin(0.6, 1.0 - (nCol - 1) * minShare));
    QVector<double> share(nCol, 0.0);
    QVector<bool> locked(nCol, false);
    for (int it = 0; it < 12; ++it) {
        double freeW = 0, used = 0;
        for (int i = 0; i < nCol; ++i) {
            if (locked[i]) { used += share[i]; continue; }
            freeW += raw[i];
        }
        if (freeW <= 0)
            break;
        const double remain = 1.0 - used;
        bool changed = false;
        for (int i = 0; i < nCol; ++i) {
            if (locked[i])
                continue;
            double v = (raw[i] / freeW) * remain;
            if (v < minShare) { v = minShare; locked[i] = true; changed = true; }
            else if (v > maxShare) { v = maxShare; locked[i] = true; changed = true; }
            share[i] = v;
        }
        if (!changed)
            break;
    }
    // 存归一化后的值：缓存命中时直接返回，不能再返回原始宽度
    QVector<double> weights = share;
    double tot = 0;
    for (double v : weights)
        tot += v;
    if (tot > 0) {
        for (double &v : weights)
            v /= tot;
    }
    // 缓存按块存，只为"同一张表每行都问一次"省重算。它是**随滚动无界增长**的：
    // 大文件里一路拖下去会路过成千上万张表，每张都留一份列宽不划算
    // （28 万行的文档拖一遍就能攒出几 MB）。超过上限整份清掉重来 ——
    // 命不中就重算一张表，代价是一次字符串切分，比一直占着内存划算。
    if (m_tableWeights.size() > 2048)
        m_tableWeights.clear();
    m_tableWeights.insert(bi, weights);

    QVariantList out;
    for (double v : std::as_const(weights))
        out.append(v);
    return out;
}

QStringList MarkdownLineModel::tableCells(int line) const
{
    QMutexLocker lk(&m_mutex);
    return m_lines.tableCells(line);
}

QVariantList MarkdownLineModel::tableAligns(int line) const
{
    QMutexLocker lk(&m_mutex);
    QVariantList out;
    const QVector<int> a = m_lines.tableAligns(line);
    out.reserve(a.size());
    for (int v : a)
        out.append(v);
    return out;
}

QVariantList MarkdownLineModel::inlineSpans(int line) const
{
    QMutexLocker lk(&m_mutex);
    QVariantList out;
    const QVector<InlineSpan> spans = m_lines.inlineSpans(line);
    out.reserve(spans.size());
    for (const InlineSpan &s : spans) {
        QVariantMap m;
        m.insert(QStringLiteral("start"), s.start);
        m.insert(QStringLiteral("length"), s.length);
        m.insert(QStringLiteral("style"), int(s.style));
        if (!s.target.isEmpty())
            m.insert(QStringLiteral("target"), s.target);
        out.append(m);
    }
    return out;
}

// ---------------------------------------------------------------------------
// 右键菜单的上下文
// ---------------------------------------------------------------------------
namespace {

// 行内定界符的宽度（开 / 闭）：
// ** 粗体 2/2，* 斜体 1/1，` 行内代码 1/1，~~ 删除线 2/2，
// <u> 下划线 3/4 —— 开标签 "<u>" 三个字符、闭标签 "</u>" 四个，**不对称**，
// 用一个宽度会把内容切错（实测把 "</u>" 的第一个字符切进了正文里）。
int spanPreWidth(quint8 style)
{
    if (style & SpanUnderline)
        return 3;
    if (style & (SpanBold | SpanDel))
        return 2;
    return 1;
}

int spanPostWidth(quint8 style)
{
    if (style & SpanUnderline)
        return 4;
    if (style & (SpanBold | SpanDel))
        return 2;
    return 1;
}

// 选区（hasSel=false 时是一个点）是否落在片段内部
bool selectionHits(int selA, int selB, bool hasSel, int innerStart, int innerEnd)
{
    if (innerEnd <= innerStart)
        return false;
    if (!hasSel)
        return selA >= innerStart && selA < innerEnd;
    return selA < innerEnd && selB > innerStart;
}

// 图片行里的图片地址：![alt](src "title") 或 <img src="…">
QString imageSrcOf(const QString &line)
{
    static const QRegularExpression md(QStringLiteral("^!\\[[^\\]]*\\]\\(\\s*([^)\\s]+)"));
    const auto mm = md.match(line);
    if (mm.hasMatch())
        return mm.captured(1);
    static const QRegularExpression htm(
            QStringLiteral("<img[^>]*\\bsrc\\s*=\\s*[\"']([^\"']+)[\"']"));
    const auto hm = htm.match(line);
    if (hm.hasMatch())
        return hm.captured(1);
    return {};
}

// ---------------------------------------------------------------------------
// 图片行解析（含 CSDN 的尺寸后缀）
//
//   ![alt](https://x/a.gif =700x)      → 长边最大 700，另一边按比例
//   ![alt](https://x/a.gif =700x700)   → 正好 700 × 700
//   <img src="https://x/a.png" width="300">
// ---------------------------------------------------------------------------
struct ImageSpec {
    QString url;
    QString alt;
    int width = 0;
    int height = 0;
    double widthPercent = 0.0;
    double heightPercent = 0.0;
};

void parseSizeHint(const QString &s, ImageSpec &spec)
{
    const QString v = s.trimmed();
    if (v.endsWith(QLatin1Char('%'))) {
        bool ok = false;
        const double p = v.left(v.size() - 1).toDouble(&ok);
        if (ok && p > 0)
            spec.widthPercent = p;
        return;
    }
    const int x = v.indexOf(QLatin1Char('x'), 0, Qt::CaseInsensitive);
    if (x < 0) {
        spec.width = qMax(0, v.toInt());
        return;
    }
    spec.width = qMax(0, v.left(x).toInt());
    const QString tail = v.mid(x + 1);
    spec.height = tail.isEmpty() ? 0 : qMax(0, tail.toInt());
}

ImageSpec parseMarkdownImageSpec(const QString &line)
{
    ImageSpec spec;
    const QString s = line.trimmed();
    if (!s.startsWith(QLatin1String("![")))
        return spec;
    const int close = s.indexOf(QLatin1String("]("));
    if (close < 0)
        return spec;
    QString rest = s.mid(close + 2);
    const int end = rest.lastIndexOf(QLatin1Char(')'));
    if (end >= 0)
        rest = rest.left(end);
    rest = rest.trimmed();
    // 尺寸提示：地址后面用空格隔开的 =700x / =700x700 / =49%
    QString sizePart;
    const int sp = rest.indexOf(QRegularExpression(QStringLiteral("\\s")));
    if (sp >= 0) {
        sizePart = rest.mid(sp).trimmed();
        rest = rest.left(sp).trimmed();
    }
    // 去掉可能的 "title"
    const int q = rest.indexOf(QLatin1Char('"'));
    if (q >= 0)
        rest = rest.left(q).trimmed();
    spec.url = rest;
    if (sizePart.startsWith(QLatin1Char('=')))
        parseSizeHint(sizePart.mid(1), spec);
    return spec;
}

QVector<ImageSpec> parseImageSpecs(const QString &line)
{
    QVector<ImageSpec> out;
    const QString s = line.trimmed();
    if (s.startsWith(QLatin1String("!["))) {
        out.append(parseMarkdownImageSpec(s));
        return out;
    }
    const QVector<HtmlCompat::ImageSpec> html = HtmlCompat::parseImages(s);
    out.reserve(html.size());
    for (const HtmlCompat::ImageSpec &h : html) {
        ImageSpec spec;
        spec.url = h.src;
        spec.alt = h.alt;
        spec.width = h.width;
        spec.height = h.height;
        spec.widthPercent = h.widthPercent;
        spec.heightPercent = h.heightPercent;
        out.append(spec);
    }
    return out;
}

ImageSpec parseImageSpec(const QString &line)
{
    const QVector<ImageSpec> specs = parseImageSpecs(line);
    return specs.isEmpty() ? ImageSpec() : specs.first();
}

// 图片行的全部图片：本行 + 紧随的裸 <img> 续行（多行 HTML 图片组）。
// 续行在行模型里是 skip=true 的 LineImage，预览高度为 0，由本行并排绘制。
QVector<ImageSpec> parseImageLineSpecs(const MarkdownLines &lines, int line)
{
    QVector<ImageSpec> out;
    if (line < 0 || line >= lines.lineCount())
        return out;
    const LineRecord &r = lines.line(line);
    if (r.kind != LineImage || r.skip)
        return out;
    out = parseImageSpecs(lines.lineText(line));
    for (int j = line + 1; j < lines.lineCount(); ++j) {
        const LineRecord &rj = lines.line(j);
        if (rj.kind != LineImage || !rj.skip)
            break;
        out += parseImageSpecs(lines.lineText(j));
    }
    return out;
}

// 这一行是不是在代码里（围栏块 / 缩进代码块）。
// 代码段里写 "> " 只是代码文本，不会变成引用 —— 行级格式在代码里一律不生效，
// 与其写个看着像标记、实际没用的前缀，不如什么都不做。
bool lineInCode(const MarkdownLines &lines, int i)
{
    if (i < 0 || i >= lines.lineCount())
        return false;
    const LineRecord &r = lines.line(i);
    if (r.kind == LineFenceOpen || r.kind == LineFenceBody || r.kind == LineFenceClose
        || r.kind == LineCodeIndented)
        return true;
    const BlockRecord &b = lines.block(r.block);
    return b.kind == BlockFence || b.kind == BlockCodeIndented;
}

} // namespace

QVariantMap MarkdownLineModel::imageInfo(int line) const
{
    QMutexLocker lk(&m_mutex);
    QVariantMap m;
    m.insert(QStringLiteral("src"), QString());
    m.insert(QStringLiteral("url"), QString());
    m.insert(QStringLiteral("width"), 0);
    m.insert(QStringLiteral("height"), 0);
    m.insert(QStringLiteral("widthPercent"), 0.0);
    m.insert(QStringLiteral("heightPercent"), 0.0);
    m.insert(QStringLiteral("alt"), QString());
    if (line < 0 || line >= m_lines.lineCount())
        return m;
    const LineRecord &r = m_lines.line(line);
    if (r.kind != LineImage || r.skip)
        return m;
    const QVector<ImageSpec> specs = parseImageLineSpecs(m_lines, line);
    const ImageSpec spec = specs.isEmpty() ? ImageSpec() : specs.first();
    m.insert(QStringLiteral("src"), spec.url);
    m.insert(QStringLiteral("url"), resolveUrl(spec.url).toString());
    m.insert(QStringLiteral("width"), spec.width);
    m.insert(QStringLiteral("height"), spec.height);
    m.insert(QStringLiteral("widthPercent"), spec.widthPercent);
    m.insert(QStringLiteral("heightPercent"), spec.heightPercent);
    m.insert(QStringLiteral("alt"), spec.alt);
    return m;
}

QVariantList MarkdownLineModel::imageInfos(int line) const
{
    QMutexLocker lk(&m_mutex);
    QVariantList out;
    if (line < 0 || line >= m_lines.lineCount())
        return out;
    const LineRecord &r = m_lines.line(line);
    if (r.kind != LineImage || r.skip)
        return out;
    const QVector<ImageSpec> specs = parseImageLineSpecs(m_lines, line);
    out.reserve(specs.size());
    for (const ImageSpec &spec : specs) {
        QVariantMap m;
        m.insert(QStringLiteral("src"), spec.url);
        m.insert(QStringLiteral("url"), resolveUrl(spec.url).toString());
        m.insert(QStringLiteral("width"), spec.width);
        m.insert(QStringLiteral("height"), spec.height);
        m.insert(QStringLiteral("widthPercent"), spec.widthPercent);
        m.insert(QStringLiteral("heightPercent"), spec.heightPercent);
        m.insert(QStringLiteral("alt"), spec.alt);
        out.append(m);
    }
    return out;
}

int MarkdownLineModel::lineAlign(int line) const
{
    QMutexLocker lk(&m_mutex);
    return m_lines.lineAlign(line);
}

QVariantList MarkdownLineModel::tocEntries() const
{
    return tocEntriesLimited(-1);
}

QVariantList MarkdownLineModel::tocEntriesLimited(int maxCount, bool *truncated) const
{
    if (truncated)
        *truncated = false;
    QMutexLocker lk(&m_mutex);
    QVariantList out;
    for (int i = 0; i < m_lines.lineCount(); ++i) {
        const LineRecord &r = m_lines.line(i);
        if (r.kind < LineH1 || r.kind > LineH9)
            continue;
        if (maxCount >= 0 && out.size() >= maxCount) {
            if (truncated)
                *truncated = true;
            break;
        }
        QVariantMap e;
        e.insert(QStringLiteral("level"), int(r.kind) - int(LineH1) + 1);
        e.insert(QStringLiteral("title"), m_lines.plainBody(i).trimmed());
        e.insert(QStringLiteral("line"), i);
        out.append(e);
    }
    return out;
}

QVariantMap MarkdownLineModel::tocScanPage(int startLine, int maxEntries) const
{
    QMutexLocker lk(&m_mutex);
    QVariantList out;
    const int n = m_lines.lineCount();
    int i = qBound(0, startLine, n);
    maxEntries = qBound(1, maxEntries, 5000);
    // 一页最多扫这么久就交还事件循环：大文件里标题稀疏时，找 200 条标题
    // 可能要翻几十万行，不能让一次调用把 UI 卡住（剩下的下次滚动再补）。
    QElapsedTimer budget;
    budget.start();
    constexpr qint64 kPageBudgetMs = 8;
    for (; i < n && out.size() < maxEntries; ++i) {
        const LineRecord &r = m_lines.line(i);
        if (r.kind < LineH1 || r.kind > LineH9)
            continue;
        QVariantMap e;
        e.insert(QStringLiteral("level"), int(r.kind) - int(LineH1) + 1);
        e.insert(QStringLiteral("title"), m_lines.plainBody(i).trimmed());
        e.insert(QStringLiteral("line"), i);
        out.append(e);
        if ((out.size() & 7) == 0 && budget.elapsed() >= kPageBudgetMs)
            break;
    }
    // i 已经指向下一次该从哪行继续；时间预算用完时 hasMore 仍为真。
    QVariantMap res;
    res.insert(QStringLiteral("entries"), out);
    res.insert(QStringLiteral("next"), i);
    res.insert(QStringLiteral("hasMore"), i < n);
    return res;
}

int MarkdownLineModel::tocHeadingCount() const
{
    QMutexLocker lk(&m_mutex);
    return m_lines.headingCount();
}

bool MarkdownLineModel::hasTocLine() const
{
    QMutexLocker lk(&m_mutex);
    return m_lines.hasTocLine();
}

QString MarkdownLineModel::tocTitle(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount())
        return {};
    return tocLineTitle(m_lines.lineText(line));
}

QString MarkdownLineModel::documentTocTitle(bool *hasToc) const
{
    if (hasToc)
        *hasToc = false;
    QMutexLocker lk(&m_mutex);
    const int first = m_lines.firstTocLine();
    if (first < 0)
        return {};
    if (hasToc)
        *hasToc = true;
    return tocLineTitle(m_lines.lineText(first));
}

QVariantMap MarkdownLineModel::contextAt(int offset, int length) const{
    QMutexLocker lk(&m_mutex);
    QVariantMap m;
    m.insert(QStringLiteral("hasSelection"), false);
    m.insert(QStringLiteral("kind"), QStringLiteral("blank"));
    m.insert(QStringLiteral("kindValue"), int(LineBlank));
    m.insert(QStringLiteral("line"), 0);
    m.insert(QStringLiteral("headingLevel"), 0);
    m.insert(QStringLiteral("inQuote"), false);
    m.insert(QStringLiteral("inList"), false);
    m.insert(QStringLiteral("listOrdered"), false);
    m.insert(QStringLiteral("isTask"), false);
    m.insert(QStringLiteral("inTable"), false);
    m.insert(QStringLiteral("inCode"), false);
    m.insert(QStringLiteral("isImage"), false);
    m.insert(QStringLiteral("imageSrc"), QString());
    m.insert(QStringLiteral("bold"), false);
    m.insert(QStringLiteral("italic"), false);
    m.insert(QStringLiteral("inlineCode"), false);
    m.insert(QStringLiteral("del"), false);
    m.insert(QStringLiteral("underline"), false);
    m.insert(QStringLiteral("link"), false);
    m.insert(QStringLiteral("linkTarget"), QString());
    m.insert(QStringLiteral("linkText"), QString());
    m.insert(QStringLiteral("linkStart"), -1);
    m.insert(QStringLiteral("linkEnd"), -1);
    m.insert(QStringLiteral("linkUrlStart"), -1);
    m.insert(QStringLiteral("linkUrlEnd"), -1);
    m.insert(QStringLiteral("wholeLine"), false);
    m.insert(QStringLiteral("selectedText"), QString());
    // 选区跨了几行、是不是全在代码里 —— 右键菜单按这个分化
    m.insert(QStringLiteral("selLines"), 1);
    m.insert(QStringLiteral("multiLine"), false);
    m.insert(QStringLiteral("selAnyCode"), false);
    m.insert(QStringLiteral("selAllCode"), false);

    const QString &all = m_lines.text();
    const int size = int(all.size());
    if (size <= 0 || m_lines.lineCount() <= 0)
        return m;

    const int a = qBound(0, offset, size);
    const int b = qBound(a, a + qMax(0, length), size);
    const bool hasSel = b > a;
    m.insert(QStringLiteral("hasSelection"), hasSel);
    if (hasSel)
        m.insert(QStringLiteral("selectedText"), all.mid(a, b - a));

    const int line = m_lines.lineAtOffset(qMin(a, size - 1));
    const LineRecord &r = m_lines.line(line);
    const QString lt = m_lines.lineText(line);
    const int lineBegin = int(r.offset);
    const int lineEnd = lineBegin + int(r.length);

    m.insert(QStringLiteral("line"), line);
    m.insert(QStringLiteral("kindValue"), int(r.kind));
    m.insert(QStringLiteral("kind"), QString::fromLatin1(kindName(r.kind)));
    if (r.kind >= LineH1 && r.kind <= LineH9)
        m.insert(QStringLiteral("headingLevel"), int(r.kind) - int(LineH1) + 1);
    m.insert(QStringLiteral("inQuote"), r.kind == LineQuote || (r.flags & FlagInQuote) != 0);
    const bool inList = r.kind == LineListItem || r.kind == LineListCont;
    m.insert(QStringLiteral("inList"), inList);
    m.insert(QStringLiteral("isTask"), (r.flags & FlagTask) != 0);
    m.insert(QStringLiteral("inTable"), r.kind == LineTableHead || r.kind == LineTableRow
                                    || r.kind == LineTableDelim);
    m.insert(QStringLiteral("inCode"), r.kind == LineFenceBody || r.kind == LineFenceClose
                                   || r.kind == LineCodeIndented);
    const bool isImage = r.kind == LineImage;
    m.insert(QStringLiteral("isImage"), isImage);

    if (inList) {
        const QString mk = m_lines.marker(line);
        m.insert(QStringLiteral("listOrdered"), !mk.isEmpty() && mk.at(0).isDigit());
    }
    // 选中的正好是这一整行
    m.insert(QStringLiteral("wholeLine"), hasSel && a == lineBegin && b == lineEnd);
    if (isImage)
        m.insert(QStringLiteral("imageSrc"), imageSrcOf(lt));

    // ---- 选区跨了几行 / 有没有落在代码里 ----
    // 菜单按这两个维度分化：跨行选区不给行内样式与标题，代码里不给行级格式。
    const int lastSelLine = m_lines.lineAtOffset(qMin(qMax(a, b - 1), size - 1));
    const int selLines = qMax(1, lastSelLine - line + 1);
    m.insert(QStringLiteral("selLines"), selLines);
    m.insert(QStringLiteral("multiLine"), selLines > 1);
    bool anyCode = false;
    bool allCode = true;
    for (int i = line; i <= lastSelLine; ++i) {
        const bool c = lineInCode(m_lines, i);
        anyCode = anyCode || c;
        allCode = allCode && c;
    }
    m.insert(QStringLiteral("selAnyCode"), anyCode);
    m.insert(QStringLiteral("selAllCode"), allCode);

    // ---- 行内样式 / 链接 ----
    // 用 raw 片段（相对整行原文）：inlineSpans() 扣掉了块标记，偏移对不上原文。
    const int selA = qMax(a, lineBegin);
    const int selB = qMin(b, lineEnd);
    for (const InlineSpan &sp : m_lines.inlineSpansRaw(line)) {
        const int sStart = lineBegin + sp.start;
        const int sEnd = sStart + sp.length;
        const int wPre = spanPreWidth(sp.style);
        const int wPost = spanPostWidth(sp.style);
        if (sp.style & SpanBold) {
            if (selectionHits(selA, selB, hasSel, sStart + wPre, sEnd - wPost))
                m.insert(QStringLiteral("bold"), true);
        }
        if (sp.style & SpanItalic) {
            if (selectionHits(selA, selB, hasSel, sStart + wPre, sEnd - wPost))
                m.insert(QStringLiteral("italic"), true);
        }
        if (sp.style & SpanCode) {
            if (selectionHits(selA, selB, hasSel, sStart + wPre, sEnd - wPost))
                m.insert(QStringLiteral("inlineCode"), true);
        }
        if (sp.style & SpanDel) {
            if (selectionHits(selA, selB, hasSel, sStart + wPre, sEnd - wPost))
                m.insert(QStringLiteral("del"), true);
        }
        if (sp.style & SpanUnderline) {
            if (selectionHits(selA, selB, hasSel, sStart + wPre, sEnd - wPost))
                m.insert(QStringLiteral("underline"), true);
        }
        if (sp.style & SpanLink) {
            const int rb = lt.indexOf(QLatin1Char(']'), sp.start);
            if (rb <= sp.start)
                continue;
            const int tStart = sStart + 1;          // "[" 之后
            const int tEnd = lineBegin + rb;         // "]" 之前
            if (!selectionHits(selA, selB, hasSel, tStart, tEnd))
                continue;
            m.insert(QStringLiteral("link"), true);
            m.insert(QStringLiteral("linkTarget"), sp.target);
            m.insert(QStringLiteral("linkText"), lt.mid(sp.start + 1, rb - sp.start - 1));
            m.insert(QStringLiteral("linkStart"), sStart);
            m.insert(QStringLiteral("linkEnd"), sEnd);
            m.insert(QStringLiteral("linkUrlStart"), lineBegin + rb + 2);  // "](" 之后
            m.insert(QStringLiteral("linkUrlEnd"), sEnd - 1);             // ")" 之前
        }
    }
    return m;
}

QVariantMap MarkdownLineModel::styleToggle(int offset, int length, const QString &style) const
{
    QMutexLocker lk(&m_mutex);
    QVariantMap m;
    m.insert(QStringLiteral("changed"), false);
    m.insert(QStringLiteral("mode"), QString());
    m.insert(QStringLiteral("offset"), offset);
    m.insert(QStringLiteral("removed"), 0);
    m.insert(QStringLiteral("inserted"), QString());
    m.insert(QStringLiteral("selStart"), offset);
    m.insert(QStringLiteral("selEnd"), offset + length);

    quint8 bit = 0;
    QString pre, post;
    if (style == QLatin1String("bold")) {
        bit = SpanBold;
        pre = post = QStringLiteral("**");
    } else if (style == QLatin1String("italic")) {
        bit = SpanItalic;
        pre = post = QStringLiteral("*");
    } else if (style == QLatin1String("strike")) {
        bit = SpanDel;
        pre = post = QStringLiteral("~~");
    } else if (style == QLatin1String("code")) {
        bit = SpanCode;
        pre = post = QStringLiteral("`");
    } else if (style == QLatin1String("underline")) {
        // Markdown 没有下划线语法，借行内 HTML 的 <u>…</u>
        bit = SpanUnderline;
        pre = QStringLiteral("<u>");
        post = QStringLiteral("</u>");
    } else {
        return m;
    }

    const QString &all = m_lines.text();
    const int size = int(all.size());
    if (size <= 0 || m_lines.lineCount() <= 0)
        return m;

    const int a = qBound(0, offset, size);
    const int b = qBound(a, a + qMax(0, length), size);
    const bool hasSel = b > a;

    const int line = m_lines.lineAtOffset(qMin(a, size - 1));
    const LineRecord &r = m_lines.line(line);
    const int lineBegin = int(r.offset);
    const int lineEnd = lineBegin + int(r.length);
    const int selA = qMax(a, lineBegin);
    const int selB = qMin(b, lineEnd);

    for (const InlineSpan &sp : m_lines.inlineSpansRaw(line)) {
        if (!(sp.style & bit))
            continue;
        const int sStart = lineBegin + sp.start;
        const int sEnd = sStart + sp.length;
        const int innerStart = sStart + spanPreWidth(sp.style);
        const int innerEnd = sEnd - spanPostWidth(sp.style);
        if (!selectionHits(selA, selB, hasSel, innerStart, innerEnd))
            continue;
        // 已经套着定界符 → 拆掉（整段换成内部文本，只记一条撤销记录）。
        // 拆的是**整个片段**，不只是选中的那几个字：只拆一半的话剩下的半截
        // 定界符会变成孤儿（"**粗体**" 拆出 "粗体*"）。
        const QString inner = all.mid(innerStart, innerEnd - innerStart);
        m.insert(QStringLiteral("changed"), true);
        m.insert(QStringLiteral("mode"), QStringLiteral("unwrap"));
        m.insert(QStringLiteral("offset"), sStart);
        m.insert(QStringLiteral("removed"), sEnd - sStart);
        m.insert(QStringLiteral("inserted"), inner);
        m.insert(QStringLiteral("selStart"), qMax(selA, innerStart));
        m.insert(QStringLiteral("selEnd"), qMin(selB, innerEnd));
        return m;
    }

    // 没套着 → 包一层
    const QString inner = all.mid(a, b - a);
    m.insert(QStringLiteral("changed"), true);
    m.insert(QStringLiteral("mode"), QStringLiteral("wrap"));
    m.insert(QStringLiteral("offset"), a);
    m.insert(QStringLiteral("removed"), b - a);
    m.insert(QStringLiteral("inserted"), pre + inner + post);
    m.insert(QStringLiteral("selStart"), a + pre.length());
    m.insert(QStringLiteral("selEnd"), b + pre.length());
    return m;
}

QVariantMap MarkdownLineModel::lineFormat(int firstLine, int lastLine, const QString &kind) const
{
    QMutexLocker lk(&m_mutex);
    QVariantMap m;
    m.insert(QStringLiteral("changed"), false);
    m.insert(QStringLiteral("offset"), 0);
    m.insert(QStringLiteral("removed"), 0);
    m.insert(QStringLiteral("inserted"), QString());

    const int count = m_lines.lineCount();
    if (count <= 0)
        return m;
    const int first = qBound(0, firstLine, count - 1);
    const int last = qBound(first, lastLine, count - 1);

    // 代码段里不支持行级格式：围栏里的 "> " 只是代码文本，不会变成引用。
    // 菜单那边也会把这一组藏掉，这里再挡一道 —— 工具栏 / 快捷键也能调到。
    for (int i = first; i <= last; ++i) {
        if (lineInCode(m_lines, i))
            return m;
    }

    static const QRegularExpression ulRe(QStringLiteral("^(\\s*)[-*+]\\s+"));
    static const QRegularExpression olRe(QStringLiteral("^(\\s*)\\d+\\.\\s+"));
    static const QRegularExpression quoteRe(QStringLiteral("^(\\s*)>\\s?"));
    static const QRegularExpression taskRe(QStringLiteral("^(\\s*)[-*+]\\s+\\[([ xX])\\]\\s+"));
    static const QRegularExpression headRe(QStringLiteral("^(\\s*)#{1,9}\\s+"));
    static const QRegularExpression leadRe(QStringLiteral("^(\\s*)"));

    QStringList out;

    if (kind == QLatin1String("p")
        || (kind.size() == 2 && kind.at(0) == QLatin1Char('h') && kind.at(1).isDigit())) {
        // 标题级别：h1..h6，或 p（去掉标题标记，变成正文段落）
        int level = 0;
        if (kind != QLatin1String("p"))
            level = qBound(1, kind.mid(1).toInt(), 9);
        for (int i = first; i <= last; ++i) {
            QString t = m_lines.lineText(i);
            if (t.trimmed().isEmpty()) {
                out << t;      // 空行不动：标题里塞空行没有意义
                continue;
            }
            // 去掉原来的标题标记，再按目标级别重新加
            QString body = t;
            if (headRe.match(body).hasMatch())
                body.replace(headRe, "\\1");
            if (level > 0)
                out << body.replace(leadRe, "\\1" + QString(level, QLatin1Char('#')) + " ");
            else
                out << body;
        }
    } else {
        // 列表 / 引用：整段都已经有就一起去掉，缺的就补上（和工具栏的 B/I 一样）
        QRegularExpression re;
        if (kind == QLatin1String("ul"))
            re = ulRe;
        else if (kind == QLatin1String("ol"))
            re = olRe;
        else if (kind == QLatin1String("task"))
            re = taskRe;
        else if (kind == QLatin1String("quote"))
            re = quoteRe;
        else
            return m;   // 不认识的类型：什么都不做

        QStringList texts;
        for (int i = first; i <= last; ++i)
            texts << m_lines.lineText(i);

        bool all = true;
        for (const QString &t : texts) {
            if (!re.match(t).hasMatch()) {
                all = false;
                break;
            }
        }

        for (int i = 0; i < texts.size(); ++i) {
            QString t = texts.at(i);
            if (all) {
                t.replace(re, "\\1");
            } else if (!re.match(t).hasMatch()) {
                if (kind == QLatin1String("ul"))
                    t.replace(leadRe, "\\1- ");
                else if (kind == QLatin1String("ol"))
                    t.replace(leadRe, "\\1" + QString::number(i + 1) + ". ");
                else if (kind == QLatin1String("quote"))
                    t.replace(leadRe, "\\1> ");
                else if (kind == QLatin1String("task")) {
                    // 已经是列表项就补一个复选框，否则整行加 "- [ ] "
                    if (ulRe.match(t).hasMatch())
                        t.replace(ulRe, "\\1- [ ] ");
                    else
                        t.replace(leadRe, "\\1- [ ] ");
                }
            }
            out << t;
        }
    }

    const int a = lineStart(first);
    const int b = lineStart(last) + lineLength(last);
    if (a < 0 || b < a)
        return m;
    const QString replaced = out.join(eol());
    const QString current = m_lines.text().mid(a, b - a);
    if (replaced == current)
        return m;   // 没变化就不动文档
    m.insert(QStringLiteral("changed"), true);
    m.insert(QStringLiteral("offset"), a);
    m.insert(QStringLiteral("removed"), b - a);
    m.insert(QStringLiteral("inserted"), replaced);
    return m;
}

QString MarkdownLineModel::checkConsistency() const
{
    QMutexLocker lk(&m_mutex);
    QString why;
    if (!m_lines.checkConsistency(&why))
        return why;
    return {};
}

int MarkdownLineModel::plainHeight(int line, qreal width, int pixelSize,
                                   const QString &family) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_lines.lineCount() || width <= 0)
        return 0;
    return plainHeightForText(m_lines.lineText(line), width, pixelSize, family);
}

// 按代理**自己手上的那行文本**量高。代理的行号（lineNo 角色）在行数变化后会滞后
// 一两帧（见 AGENTS.md「行数一变必须通知 lineNo」），拿滞后行号去问模型会量到别的行，
// 空行也能量出 88px —— 大文件快速拖动时就是"行高一阵一阵不对"。
int MarkdownLineModel::plainHeightForText(const QString &text, qreal width, int pixelSize,
                                          const QString &family) const
{
    if (width <= 0)
        return 0;
    QTextDocument doc;
    doc.setDocumentMargin(0);
    QFont f(family);
    f.setPixelSize(qMax(1, pixelSize));
    doc.setDefaultFont(f);
    doc.setPlainText(text);
    doc.setTextWidth(width);
    return int(qCeil(doc.documentLayout()->documentSize().height()));
}

} // namespace LiteMark

