#include "EditorCanvasItem.h"

#include <QAbstractTextDocumentLayout>
#include <QFile>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QStyleHints>
#include <QPainter>
#include <QCoreApplication>
#include <QPointer>
#include <QPalette>
#include <QQuickWindow>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextLayout>
#include <QtMath>

namespace LiteMark {

namespace {
constexpr qreal kRowPadTop = 4;   // 行内文字上边距
constexpr qreal kRowPadBottom = 4;

// y 落在哪一个**视觉行**（软换行后的一行可能折成好几段）。
// 行与行之间的留白归上一行 —— 用户点"这一行下面那条缝"想选的就是这一行。
// 和预览的 hitPosInDoc 同口径：底部用"下一段的 y"当分界，不用
// naturalTextRect / height()（它们不含行间留白）。
int visualLineIndexAt(QTextLayout *lay, qreal dy)
{
    if (!lay || lay->lineCount() <= 0)
        return -1;
    int idx = 0;
    for (int i = 0; i < lay->lineCount(); ++i) {
        idx = i;
        const QTextLine ln = lay->lineAt(i);
        const qreal bottom = (i + 1 < lay->lineCount()) ? lay->lineAt(i + 1).y()
                                                        : ln.y() + ln.height();
        if (dy < bottom)
            break;
    }
    return idx;
}

// pos → 光标该画在哪一段视觉行的哪个 x。
//
// 软换行的接缝在文本上只有**一个**位置：`上一段行尾 == 下一段行首`。
// 所以它画在哪一段，取决于"用户点的是哪一段" —— preferredRow 就是这次命中
// 落进的那一段（见 m_hitVisual）。没有 preferredRow（键盘移动等）时默认画在
// **上一段末尾**：Qt 的 lineForTextPosition() 把这种位置认成下一段行首，
// cursorToX 给出 0 —— 光标凭空跳一整行下去（"点行尾、光标偏到下一行"）。
QTextLine visualLineForPos(QTextLayout *lay, int pos, qreal *xOut, int preferredRow = -1)
{
    if (!lay || lay->lineCount() <= 0)
        return QTextLine();
    int idx = 0;
    for (int i = 0; i < lay->lineCount(); ++i) {
        if (lay->lineAt(i).textStart() <= pos)
            idx = i;
        else
            break;
    }
    if (idx > 0) {
        const QTextLine cur = lay->lineAt(idx);
        const QTextLine prev = lay->lineAt(idx - 1);
        if (pos == cur.textStart() && prev.textStart() + prev.textLength() == pos)
            idx = (preferredRow == idx) ? idx : idx - 1;
    }
    const QTextLine ln = lay->lineAt(idx);
    if (xOut)
        *xOut = ln.cursorToX(pos);
    return ln;
}

// 预编辑串统一按单行画（换行替换成空格），组合串和光标都要用同一份文本。
QString preparsePreedit(const QString &text)
{
    QString pre = text;
    pre.replace(QLatin1Char('\n'), QLatin1Char(' '));
    pre.replace(QLatin1Char('\r'), QLatin1Char(' '));
    return pre;
}

void initComposingDocument(QTextDocument &doc, const QString &combined,
                           const QFont &font, qreal colWidth, qreal lineSpacing)
{
    doc.setDocumentMargin(0);
    doc.setDefaultFont(font);
    doc.setTextWidth(colWidth);
    doc.setPlainText(combined);
    if (!qFuzzyCompare(lineSpacing, 1.0)) {
        QTextBlockFormat bf;
        bf.setLineHeight(lineSpacing * 100.0, QTextBlockFormat::ProportionalHeight);
        QTextCursor cur(&doc);
        cur.select(QTextCursor::Document);
        cur.mergeBlockFormat(bf);
    }
}
}

EditorCanvasItem::EditorCanvasItem(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setFlag(ItemHasContents, true);
    m_ledger.setListAvg(qMax(12.0, m_pixelSize * 1.5));
    connect(&m_ledger, &HeightLedger::changed, this,
            &EditorCanvasItem::scheduleLedgerNotify, Qt::DirectConnection);
}

void EditorCanvasItem::scheduleLedgerNotify()
{
    bool expected = false;
    if (!m_ledgerNotifyQueued.compare_exchange_strong(expected, true))
        return;
    QPointer<EditorCanvasItem> self(this);
    QMetaObject::invokeMethod(QCoreApplication::instance(), [self] {
        if (!self)
            return;
        self->m_ledgerNotifyQueued.store(false, std::memory_order_relaxed);
        emit self->totalChanged();
        if (self->m_pinEnd)
            emit self->contentYChanged();
    }, Qt::QueuedConnection);
}

EditorCanvasItem::~EditorCanvasItem() = default;

void EditorCanvasItem::connectModel()
{
    if (!m_model)
        return;
    if (m_connLines) disconnect(m_connLines);
    if (m_connCount) disconnect(m_connCount);
    if (m_connText) disconnect(m_connText);
    if (m_connReset) disconnect(m_connReset);
    if (m_connData) disconnect(m_connData);
    // 局部作废：一次编辑只从 firstLine 起行号对不上，前缀的高度账仍然有效。
    // 只丢 firstLine 之后已测的行，不整表清零 —— 否则每次回车总高塌成 0、
    // contentY 被夹回 0，画面会跳到首行。
    m_connLines = connect(m_model, &MarkdownLineModel::linesChanged, this, [this](int firstLine) {
        clearLayoutCache();
        m_ledger.setCount(m_model->count(), firstLine);
        invalidate();
        emit countChanged();
        emit totalChanged();
    });
    m_connCount = connect(m_model, &MarkdownLineModel::countChanged, this, [this] {
        // 行数真的变了且没人做局部作废（setText / 撤销整段）时，才整表重建。
        if (m_ledger.count() == m_model->count())
            return;
        clearLayoutCache();
        m_ledger.setCount(m_model->count());
        invalidate();
        emit countChanged();
        emit totalChanged();
    });
    // 文本一变只清排版缓存，**不清高度表**：整表清空会让滚动位置和滑块跳一下。
    // 清掉后可见行重排时会重新 report，屏幕外的旧值继续用着（外推本来就有误差）。
    m_connText = connect(m_model, &MarkdownLineModel::textChanged, this, [this] {
        clearLayoutCache();
        invalidate();
    });
    // 折叠 / 展开只发 dataChanged（不发 textChanged、不发 linesChanged）——
    // 但行高会变：隐藏行从有高变成 0。layout 缓存里的旧高度不失效的话，
    // 画布会继续按"没折"的样子排版、按旧高度铺行，折叠看起来像没生效。
    //
    // **只认折叠相关的 role**：编辑 / 换行也会发 dataChanged（编辑走 linesChanged
    // 已作废高度账，行号平移只发 LineNumberRole 不改高度）。不加这层判断，
    // 每次按键都会再作废一遍高度表，白白多算。
    m_connData = connect(m_model, &QAbstractItemModel::dataChanged, this,
                         [this](const QModelIndex &topLeft, const QModelIndex &,
                                #if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                                const QList<int> &roles
#else
                                const QVector<int> &roles
#endif
                                ) {
        if (!roles.isEmpty()
            && !roles.contains(MarkdownLineModel::HiddenRole)
            && !roles.contains(MarkdownLineModel::CollapsedRole)
            && !roles.contains(MarkdownLineModel::FoldStartRole))
            return;
        clearLayoutCache();
        m_ledger.setCount(m_model->count(), qMax(0, topLeft.row()));
        invalidate();
        emit totalChanged();
    });
    // 整篇换内容（打开文件 / setText）：beginResetModel 已经让 QML 侧重建，
    // 高度账也必须整表作废 —— 新旧文档行数可能恰好相同，不能靠 countChanged 判。
    m_connReset = connect(m_model, &QAbstractItemModel::modelReset, this, [this] {
        clearLayoutCache();
        m_ledger.setCount(m_model->count());
        // 整篇换内容（重新加载 / 换文档）：滚动位置与预览侧同口径回到顶部，
        // 并通知 QML 刷新滑块锚点 —— 否则内容跳顶而滑块还停在旧位置。
        const bool wasPinned = m_pinEnd;
        const bool moved = wasPinned || m_contentY != 0.0;
        m_pinEnd = false;
        m_contentY = 0;
        invalidate();
        if (wasPinned)
            emit pinEndChanged();
        if (moved)
            emit contentYChanged();
        emit countChanged();
        emit totalChanged();
    });
}

void EditorCanvasItem::setModel(MarkdownLineModel *m)
{
    if (m_model == m)
        return;
    m_model = m;
    connectModel();
    clearLayoutCache();
    m_pinEnd = false;
    m_ledger.reset();
    m_ledger.setCount(m ? m->count() : 0);
    invalidate();
    emit modelChanged();
    emit countChanged();
    emit totalChanged();
}

void EditorCanvasItem::setColWidth(qreal v)
{
    if (qFuzzyCompare(m_colWidth, v) || v <= 0)
        return;
    m_colWidth = v;
    clearLayoutCache();
    // 宽度变了所有行高都变：高度表必须重来（先量可见区，滚动条随后收敛）
    m_ledger.reset();
    m_ledger.setCount(m_model ? m_model->count() : 0);
    invalidate();
    emit colWidthChanged();
    emit totalChanged();
}

qreal EditorCanvasItem::contentY() const
{
    // 钉底时对外报"末行贴底"的位置（= scrollMax），而不是成员里存的那个
    // 早已过期的像素值。QML 的滑块、夹取、到底判定读的都是这个。
    // 非钉底时**也要夹到活账上限**：总高是外推的，量到更多行后会缩，m_contentY
    // 可能停在旧上限之上；绘制走 viewYFor（已夹），QML 若读到未夹的原始值，
    // 首行 / 锚点 / 滑块就会和画面对不上（和 VirtualPaintItem::contentY 同口径）。
    const qreal mx = scrollMax();
    return m_pinEnd ? mx : qBound<qreal>(0, m_contentY, mx);
}

void EditorCanvasItem::setContentY(qreal v)
{
    // 钉底期间，任何"更小"的写入都意味着用户主动往上滚 —— 解除钉底。
    // 相等/更大的写入（落位途中同一帧的抖动值）不动意图位。
    if (m_pinEnd && v < scrollMax() - 2.0) {
        m_pinEnd = false;
        m_contentY = qBound<qreal>(0, v, scrollMax());
        invalidate();
        emit pinEndChanged();
        emit contentYChanged();
        return;
    }
    if (m_pinEnd)
        return;   // 钉底期间忽略同向写入，位置由末行定义
    const qreal cl = qBound<qreal>(0, v, scrollMax());
    // 写到活账上限就是"到底"：这是一个状态（末行贴底），不是像素值。
    // 总高随实测增长时不必再改像素 —— 位置由末行定义，永远不会过期。
    // 短文档（不足一屏）不钉，否则内容一长就会莫名跳到末尾。
    if (scrollMax() > 1 && cl >= scrollMax() - 1.0) {
        pinToEnd();
        return;
    }
    if (qFuzzyCompare(m_contentY, cl))
        return;
    m_contentY = cl;
    invalidate();
    emit contentYChanged();
}

void EditorCanvasItem::pinToEnd()
{
    if (!m_pinEnd) {
        m_pinEnd = true;
        emit pinEndChanged();
    }
    // 位置不再靠回写像素维持：绘制/命中都按"末行贴底"现算。这里只发一次通知，
    // 让 QML 的滑块立刻贴底（不依赖下一帧的 totalChanged）。
    invalidate();
    emit contentYChanged();
}

void EditorCanvasItem::releaseEnd()
{
    if (!m_pinEnd)
        return;
    m_pinEnd = false;
    m_contentY = scrollMax();
    invalidate();
    emit pinEndChanged();
    emit contentYChanged();
}

qreal EditorCanvasItem::viewYFor(qreal total) const
{
    if (m_pinEnd && total > m_viewportH + 1)
        return qMax<qreal>(0, total - m_viewportH);
    return qBound<qreal>(0, m_contentY, qMax<qreal>(0, total - m_viewportH));
}

void EditorCanvasItem::setViewportH(qreal v)
{
    if (qFuzzyCompare(m_viewportH, v))
        return;
    m_viewportH = v;
    invalidate();
    emit viewportHChanged();
    emit totalChanged();
}

void EditorCanvasItem::setPadTop(int v)
{
    if (m_padTop == v)
        return;
    m_padTop = v;
    m_ledger.setPadTop(v);
    invalidate();
    emit padsChanged();
    emit totalChanged();
}

void EditorCanvasItem::setPadBottom(int v)
{
    if (m_padBottom == v)
        return;
    m_padBottom = v;
    m_ledger.setPadBottom(v);
    invalidate();
    emit padsChanged();
    emit totalChanged();
}

void EditorCanvasItem::setGutter(int v)
{
    if (m_gutter == v)
        return;
    m_gutter = v;
    invalidate();
    emit gutterChanged();
}

void EditorCanvasItem::setSideMargin(int v)
{
    const int c = qMax(0, v);
    if (m_sideMargin == c)
        return;
    m_sideMargin = c;
    clearLayoutCache();
    m_ledger.reset();
    m_ledger.setCount(m_model ? m_model->count() : 0);
    invalidate();
    emit sideMarginChanged();
    emit totalChanged();
}

void EditorCanvasItem::setLineSpacing(qreal v)
{
    const qreal c = qBound(1.0, qRound(v * 100.0) / 100.0, 2.4);
    if (qFuzzyCompare(m_lineSpacing, c))
        return;
    m_lineSpacing = c;
    clearLayoutCache();
    m_ledger.reset();
    m_ledger.setCount(m_model ? m_model->count() : 0);
    m_ledger.setListAvg(qMax(12.0, m_pixelSize * 1.5 * m_lineSpacing));
    invalidate();
    emit lineSpacingChanged();
    emit totalChanged();
}

void EditorCanvasItem::setFamily(const QString &v)
{
    if (m_family == v)
        return;
    m_family = v;
    clearLayoutCache();
    invalidate();
    emit themeChanged();
    emit totalChanged();
}

void EditorCanvasItem::setPixelSize(int v)
{
    if (m_pixelSize == v || v <= 0)
        return;
    m_pixelSize = v;
    clearLayoutCache();
    m_ledger.reset();
    m_ledger.setCount(m_model ? m_model->count() : 0);
    m_ledger.setListAvg(qMax(12.0, v * 1.5 * m_lineSpacing));
    invalidate();
    emit themeChanged();
    emit totalChanged();
}

#define SET_COLOR(prop, member)                        \
    void EditorCanvasItem::set##prop(const QColor &v)  \
    {                                                  \
        if (member == v)                               \
            return;                                    \
        member = v;                                    \
        invalidate();                                  \
        emit themeChanged();                           \
    }
SET_COLOR(Ink, m_ink)
SET_COLOR(Muted, m_muted)
SET_COLOR(Surf2, m_surf2)
SET_COLOR(Surface, m_surface)
SET_COLOR(QuoteBg, m_quoteBg)
SET_COLOR(LineColor, m_lineColor)
SET_COLOR(Accent, m_accent)
SET_COLOR(CaretColor, m_caretColor)
#undef SET_COLOR

// 光标 / 选区这几组 setter 只有"成员名 + 信号名"不同，统一成一个宏收掉样板。
#define SET_INT(prop, member, sig)                 \
    void EditorCanvasItem::set##prop(int v)        \
    {                                              \
        if (member == v)                           \
            return;                                \
        member = v;                                \
        invalidate();                              \
        emit sig();                                \
    }
SET_INT(CaretLine, m_caretLine, caretChanged)
SET_INT(CaretOffset, m_caretOffset, caretChanged)
SET_INT(SelStartLine, m_selStartLine, selectionChanged)
SET_INT(SelStartOffset, m_selStartOffset, selectionChanged)
SET_INT(SelEndLine, m_selEndLine, selectionChanged)
SET_INT(SelEndOffset, m_selEndOffset, selectionChanged)
#undef SET_INT

void EditorCanvasItem::setCaretOn(bool v)
{
    if (m_caretOn == v)
        return;
    m_caretOn = v;
    invalidate();
    emit caretChanged();
}

void EditorCanvasItem::setHiddenLine(int v)
{
    if (m_hiddenLine == v)
        return;
    m_hiddenLine = v;
    invalidate();
    emit hiddenLineChanged();
}

void EditorCanvasItem::setComposingLine(int v)
{
    if (m_composingLine == v)
        return;
    m_composingLine = v;
    invalidate();
    emit composingChanged();
}

void EditorCanvasItem::setComposingOffset(int v)
{
    if (m_composingOffset == v)
        return;
    m_composingOffset = v;
    invalidate();
    emit composingChanged();
}

void EditorCanvasItem::setComposingText(const QString &v)
{
    if (m_composingText == v)
        return;
    m_composingText = v;
    invalidate();
    emit composingChanged();
}

void EditorCanvasItem::setFindStart(int v)
{
    if (m_findStart == v)
        return;
    m_findStart = v;
    invalidate();
    emit findChanged();
}

void EditorCanvasItem::setFindLength(int v)
{
    if (m_findLength == v)
        return;
    m_findLength = v;
    invalidate();
    emit findChanged();
}

int EditorCanvasItem::count() const
 {
    return m_model ? m_model->count() : 0;
}

int EditorCanvasItem::lastNonZeroRow() const
{
    if (!m_model)
        return -1;
    int i = m_model->count() - 1;
    for (int k = 0; k < 8 && i > 0; ++k) {
        if (layout(i).height > 0)
            return i;
        --i;
    }
    return i;
}

quint64 EditorCanvasItem::signature(int line) const
{
    const LineRecord rec = m_model->lineRecord(line);
    // hidden 也进签名：折叠 / 展开只改 hidden（不改文本、不改 kind），
    // 不把它算进去的话，缓存里那条"折之前量出的高度"会一直被复用，
    // 折叠看起来没生效。dataChanged 里已经清了缓存，这里是双保险。
    const bool hidden = m_model->lineHidden(line);
    quint64 sig = (quint64(qRound(m_colWidth)) << 32)
                  ^ (quint64(m_pixelSize) << 16)
                  ^ (quint64(rec.length) << 8)
                  ^ quint64(rec.kind)
                  ^ (hidden ? 1ULL << 63 : 0);
    // 页面排版变了，缓存里的行高也作废（setter 已经 clear，这里双保险）
    sig ^= quint64(qRound(m_lineSpacing * 100.0)) * 0x9E3779B97F4A7C15ULL;
    sig ^= quint64(m_sideMargin) * 0xBF58476D1CE4E5B9ULL;
    return sig;
}

void EditorCanvasItem::clearLayoutCache()
{
    QMutexLocker lk(&m_cacheMutex);
    m_cache.clear();
}

EditorCanvasItem::LineLayout EditorCanvasItem::layout(int line) const
{
    const quint64 sig = signature(line);
    {
        QMutexLocker lk(&m_cacheMutex);
        auto it = m_cache.constFind(line);
        if (it != m_cache.constEnd() && it->sig == sig)
            return it.value();
    }

    LineLayout ll;
    ll.sig = sig;
    // 编辑栏是**源码视图**：skip 只是"预览里没有视觉输出"的标记（空行、闭围栏、
    // setext 下划线、表格分隔行、链接定义），它们在源码里都是真实、可编辑的一行，
    // 必须占一行高、有自己的 QTextDocument —— 否则：
    //   · 按 ↓ 跨段落到空行时，画布没有 doc，drawCaret 直接 return，光标"消失一下"；
    //   · 空行高为 0，段落挤在一起，鼠标点在标题/正文交界处会落进看不见的空行；
    //   · 闭围栏 / 表格分隔行看不见，也就改不了。
    // 只有折叠（hidden）的行才真的收成 0 高（把 skip 也折掉是回归）。
    const bool hidden = m_model->lineHidden(line);
    if (hidden) {
        ll.height = 0;
    } else {
        QFont f(m_family);
        f.setPixelSize(qMax(1, m_pixelSize));
        auto doc = std::make_shared<QTextDocument>();
        doc->setDocumentMargin(0);
        doc->setDefaultFont(f);
        doc->setTextWidth(m_colWidth);
        // 走 lineText()（它自带模型锁）：渲染线程在这里读行文本，而 GUI 线程
        // 随时可能在 applyRaw 里整篇改 m_lines 的正文 —— 直接读 lines().lineText()
        // 就是在 QString 正被 realloc 的时候去读它的数据指针。
        doc->setPlainText(m_model->lineText(line));
        // 行距与预览共用同一项设置：单行一个 QTextDocument，按比例行高排版，
        // 行高 / 光标 / 选区 / 命中都从这份 doc 的 QTextLayout 现算，口径一致。
        // 1.0 时跳过，保持未改设置时的默认字体度量（老自检的像素断言依赖它）。
        if (!qFuzzyCompare(m_lineSpacing, 1.0)) {
            QTextBlockFormat bf;
            bf.setLineHeight(m_lineSpacing * 100.0, QTextBlockFormat::ProportionalHeight);
            QTextCursor cur(doc.get());
            cur.select(QTextCursor::Document);
            cur.mergeBlockFormat(bf);
        }
        const qreal h = qCeil(doc->documentLayout()->documentSize().height());
        ll.height = h + kRowPadTop + kRowPadBottom;
        ll.doc = doc;
    }
    m_ledger.report(line, ll.height);
    {
        QMutexLocker lk(&m_cacheMutex);
        // 两个线程可能同时排同一行（一个在渲染线程画、一个在 GUI 线程命中），
        // 先插进去的那份算数，后到的拿它、把自己排的那份丢掉。
        auto it = m_cache.constFind(line);
        if (it != m_cache.constEnd() && it->sig == sig)
            return it.value();
        m_cache.insert(line, ll);
    }
    return ll;
}

void EditorCanvasItem::invalidate()
{
    m_frameDirty.store(true, std::memory_order_release);
    update();
}

int EditorCanvasItem::paintedRowAt(qreal y) const
{
    QVector<QPair<int, qreal>> tops;
    {
        QMutexLocker lk(&m_rowMutex);
        tops = m_rowTops;
    }
    for (int k = 0; k < tops.size(); ++k) {
        const qreal top = tops[k].second;
        // 行底用"下一行的画出来的顶"，最后一行才回落到行高 —— 全是帧内数据，
        // 不碰高度表（layout() 会往账里报高度，把后面的行顶全挪动）。
        const qreal bottom = k + 1 < tops.size() ? tops[k + 1].second
                                                 : top + layout(tops[k].first).height;
        if (y >= top && y < bottom)
            return tops[k].first;
    }
    return -1;
}

int EditorCanvasItem::lineAtY(qreal y) const
{
    if (!m_model || m_model->count() <= 0)
        return 0;
    const int lastRow = lastNonZeroRow();
    if (endMode()) {
        // 钉底：行是从末行按实测高度往上贴底排的，rowAtY 在这里没有意义。
        // 和 rowTop / renderFrame 的 paintFromEnd 同一套算法现算，不读上一帧。
        // 从末行往上逐行找：y 还没到这行顶就继续往上（别 break —— 否则末行
        // 以上的 y 全会命中末行，钉底后上面所有行都点不中）。
        qreal sum = 0;
        int fallback = lastRow;
        for (int i = lastRow; i >= 0 && i >= lastRow - 400; --i) {
            const qreal h = layout(i).height;
            if (h <= 0)
                continue;
            const qreal top = m_viewportH - m_padBottom - sum - h;
            if (y >= top)
                return qBound(0, i, qMax(0, lastRow));
            fallback = i;
            sum += h;
        }
        return qBound(0, fallback, qMax(0, lastRow));
    }
    return qBound(0, int(qFloor(m_ledger.rowAtY(qBound<qreal>(0, viewY() + y, totalHeight())))),
                  qMax(0, lastRow));
}

bool EditorCanvasItem::endModeFor(qreal total) const
{
    // 贴底分支的进入条件：总高必须真的超过视口（短文档不能贴底，否则正文掉到底部），
    // 且处于钉底意图。**不再用"contentY 贴近 total - 视口高"来推导** ——
    // 那个判据在总高随实测变化时会自己翻转，导致每帧在两条排布分支间跳，
    // 画面上就是"内容弹一下"。
    return m_pinEnd && total > m_viewportH + 1;
}

bool EditorCanvasItem::endMode() const
{
    return endModeFor(m_ledger.total());
}

qreal EditorCanvasItem::rowTop(int line) const
{
    if (!m_model || m_model->count() <= 0 || line < 0 || line >= m_model->count())
        return -1;
    // **不读 m_rowTops**：那是上一帧画出来的位置，滚动 / 自动滚之后 contentY 已经
    // 变了，再拿旧行顶去命中就必然错行（实测拖进边缘带时 37.5% 的拍数命中行 ≠
    // 该 y 真正画出来的行）。这里和 renderFrame 用同一套排布现算：
    // 普通模式 = 高度表 - 当前视口 y；钉底 = 从末行按实测高度往上贴底。
    const qreal total = m_ledger.total();
    if (endMode()) {
        int lastRow = lastNonZeroRow();
        if (lastRow < 0)
            lastRow = m_model->count() - 1;
        qreal sum = 0;
        for (int i = lastRow; i >= line && i >= lastRow - 400; --i)
            sum += layout(i).height;
        return m_viewportH - m_padBottom - sum;
    }
    const qreal cy = viewYFor(total);
    return m_ledger.yOfRow(line) - cy;
}

int EditorCanvasItem::offsetInLine(int line, qreal x, qreal yInLine, bool nearest,
                                   int *visualLine) const
{
    if (visualLine)
        *visualLine = -1;
    if (!m_model || line < 0 || line >= m_model->count())
        return 0;
    const LineLayout &ll = layout(line);
    if (!ll.doc)
        return 0;
    QTextLayout *lay = ll.doc->begin().layout();
    if (!lay || lay->lineCount() <= 0)
        return 0;

    // **不再用 documentLayout()->hitTest()**：
    //  · 它按自然文本矩形找视觉行，留白里的点击会判给别的段（预览侧已踩过）；
    //  · 它内部是 xToCursor(CursorBetweenCharacters)，也就是"离哪边近算哪边"。
    //    空格只有 4~6px 宽，点在它的右半格会返回**空格之后**的位置 —— 屏幕上
    //    空格是空的，光标看起来就是"跳到下一个字前面"（用户报的"空格无法落地"）；
    //    中文一个字 16px，右半格又会落到下一个字。软换行最后一个字的右半格更狠：
    //    位置直接跨到下一段行首，光标一整行跳下去。
    // 所以点击（nearest=false）自己按视觉行取 xToCursor(CursorOnCharacter)：
    // 点哪个字就落在哪个字的左边缘，空格、宽字、折行接缝都不会再"越过"点击点。
    // 拖选的向右方向相反：必须"离哪边近算哪边"，否则指针压在第 N 个字上时选区
    // 还停在 N-1 的后面，一路拖都慢一格。向左拖由 dragHitAt() 改用
    // CursorOnCharacter：取指针所在字符的左边界，保证"光标左侧那个字"也被选进去。
    const int idx = visualLineIndexAt(lay, yInLine - kRowPadTop);
    if (idx < 0)
        return 0;
    if (visualLine)
        *visualLine = idx;
    const QTextLine ln = lay->lineAt(idx);
    // xToCursor 返回的是**整份 QTextLayout 的绝对位置**（= 这一段的 textStart +
    // 段内下标），和 cursorToX(pos) 的入参同一套坐标。**不要再加 textStart**，
    // 加了就翻倍 —— 折行行的后半段会整体偏到下一段甚至越界（点 p280 那种）。
    const int off = ln.xToCursor(qMax<qreal>(0, x),
                                 nearest ? QTextLine::CursorBetweenCharacters
                                         : QTextLine::CursorOnCharacter);
    return qMax(0, off);
}

int EditorCanvasItem::offsetAt(int line, qreal x, qreal yInLine, bool nearest) const
{
    return offsetInLine(line, x, yInLine, nearest, nullptr);
}

QVariantMap EditorCanvasItem::verticalMoveTarget(int line, int offset, int dir) const
{
    QVariantMap result;
    result.insert(QStringLiteral("line"), -1);
    result.insert(QStringLiteral("offset"), 0);
    if (!m_model || m_model->count() <= 0 || (dir != -1 && dir != 1))
        return result;
    const int n = m_model->count();
    if (line < 0 || line >= n)
        return result;
    auto makeResult = [](int l, int off) {
        QVariantMap m;
        m.insert(QStringLiteral("line"), l);
        m.insert(QStringLiteral("offset"), qMax(0, off));
        return m;
    };

    const LineLayout &ll = layout(line);
    QTextLayout *lay = ll.doc ? ll.doc->begin().layout() : nullptr;
    qreal curX = 0;
    int curVisual = 0;
    const int visualCount = lay ? lay->lineCount() : 0;
    if (lay && visualCount > 0) {
        const int pos = qBound(0, offset, qMax(0, ll.doc->characterCount() - 1));
        const QTextLine cur = visualLineForPos(lay, pos, &curX, textHintVisual(line, pos));
        curVisual = qMax(0, cur.lineNumber());
        const int targetVisual = curVisual + dir;
        if (targetVisual >= 0 && targetVisual < visualCount) {
            const QTextLine tl = lay->lineAt(targetVisual);
            const int off = tl.xToCursor(curX, QTextLine::CursorBetweenCharacters);
            // 落在软换行接缝时必须记住"光标画在哪一段"：上行行尾 == 下行行首是同一个
            // offset，没有 hint 会默认画回上一段末尾，按 ↓ 光标看起来根本没动。
            m_hitLine = line;
            m_hitOffset = off;
            m_hitVisual = targetVisual;
            return makeResult(line, off);
        }
    }

    // 已到本行（逻辑行）的第一 / 最后一段视觉行：跨到相邻的可见行。
    int target = line + dir;
    while (target >= 0 && target < n && layout(target).height <= 0)
        target += dir;
    if (target < 0 || target >= n)
        return result;
    const LineLayout &tll = layout(target);
    QTextLayout *tlay = tll.doc ? tll.doc->begin().layout() : nullptr;
    int off = 0;
    int targetVisual = 0;
    if (tlay && tlay->lineCount() > 0) {
        // 向上落到上一行最后一段视觉行，向下落到下一行第一段；尽量保持横坐标。
        targetVisual = dir < 0 ? tlay->lineCount() - 1 : 0;
        const QTextLine tl = tlay->lineAt(targetVisual);
        off = tl.xToCursor(curX, QTextLine::CursorBetweenCharacters);
    }
    m_hitLine = target;
    m_hitOffset = off;
    m_hitVisual = targetVisual;
    return makeResult(target, off);
}

EditorCanvasItem::Hit EditorCanvasItem::hitAtImpl(qreal x, qreal y, bool nearest) const
{
    Hit h;
    if (!m_model || m_model->count() <= 0)
        return h;
    // 行与行内 y 都现算（lineAtY / rowTop 走高度表 + 当前 contentY），
    // 不读上一帧的 m_rowTops —— 滚动与命中必须同源。
    int hitLine = lineAtY(y);
    const int lastRow = qMax(0, lastNonZeroRow());
    // 0 高的行（折叠隐藏）没有可点区域：往后 / 往前找最近的有高度的行。
    if (layout(hitLine).height <= 0) {
        for (int i = hitLine + 1; i <= lastRow; ++i) {
            if (layout(i).height > 0) { hitLine = i; break; }
        }
        if (layout(hitLine).height <= 0) {
            for (int i = hitLine - 1; i >= 0; --i) {
                if (layout(i).height > 0) { hitLine = i; break; }
            }
        }
    }
    h.line = hitLine;
    h.lineTop = rowTop(hitLine);
    h.offset = offsetInLine(hitLine, qMax<qreal>(0, x - m_gutter - m_sideMargin),
                            y - h.lineTop, nearest, &h.visualLine);
    // 记下"这一下点在哪一段视觉行"：接缝位置画哪一段由它决定（见 visualLineForPos）
    m_hitLine = h.line;
    m_hitOffset = h.offset;
    m_hitVisual = h.visualLine;
    return h;
}

QVariantMap EditorCanvasItem::hitMap(const Hit &h) const
{
    QVariantMap r;
    r.insert(QStringLiteral("line"), h.line);
    r.insert(QStringLiteral("visualLine"), h.visualLine);
    r.insert(QStringLiteral("pos"), h.offset);
    r.insert(QStringLiteral("offset"), h.offset);
    r.insert(QStringLiteral("lineTop"), h.lineTop);
    r.insert(QStringLiteral("abs"),
             (h.line >= 0 && m_model) ? m_model->lineStart(h.line) + h.offset : -1);
    return r;
}

QVariantMap EditorCanvasItem::hitAt(qreal x, qreal y, bool nearest) const
{
    return hitMap(hitAtImpl(x, y, nearest));
}

QVariantMap EditorCanvasItem::dragHitAt(qreal x, qreal y, int anchorLine,
                                        int anchorOffset) const
{
    Hit h = hitAtImpl(x, y, true);
    if (h.line >= 0 && m_model) {
        bool leftward = false;
        if (h.line < anchorLine) {
            leftward = true;
        } else if (h.line == anchorLine) {
            // 同一逻辑行还要分视觉行（软换行）：不能拿指针 y 跟视觉行顶比大小
            // （指针落在同一视觉行的下半部也会被误判成"下一段"），直接比视觉行号。
            int aVisual = -1;
            const LineLayout &ll = layout(anchorLine);
            if (ll.doc) {
                QTextLayout *lay = ll.doc->begin().layout();
                if (lay && lay->lineCount() > 0) {
                    const int pos = qBound(0, anchorOffset,
                                           qMax(0, ll.doc->characterCount() - 1));
                    const QTextLine aline = visualLineForPos(lay, pos, nullptr);
                    if (aline.isValid())
                        aVisual = aline.lineNumber();
                }
            }
            if (h.visualLine >= 0 && aVisual >= 0) {
                if (h.visualLine < aVisual) {
                    leftward = true;
                } else if (h.visualLine == aVisual) {
                    const qreal px = qMax<qreal>(0, x - m_gutter - m_sideMargin);
                    const qreal ax = offsetX(anchorLine, anchorOffset);
                    leftward = px < ax;
                }
            } else {
                const qreal px = qMax<qreal>(0, x - m_gutter - m_sideMargin);
                leftward = px < offsetX(anchorLine, anchorOffset);
            }
        }
        // 向右拖（或跨到下方行）：保持最近边界；向左拖（或跨到上方行）：
        // 取指针所在字符的左边界，让锚点与指针之间的每个字——包括指针
        // 正压着的那个——都进选区，光标停在选区左端，不出现"漏掉左侧字"。
        if (leftward) {
            h.offset = offsetInLine(h.line, qMax<qreal>(0, x - m_gutter - m_sideMargin),
                                    y - h.lineTop, false, &h.visualLine);
            m_hitLine = h.line;
            m_hitOffset = h.offset;
            m_hitVisual = h.visualLine;
        }
    }
    return hitMap(h);
}

QVariantMap EditorCanvasItem::posAt(qreal x, qreal y) const
{
    // 保留旧入口（自检 / 探针在用），语义与 hitAt 完全一致。
    return hitMap(hitAtImpl(x, y, false));
}

QVariantMap EditorCanvasItem::selectionInLine(int line, int offset, int clickCount) const
{
    QVariantMap r;
    if (!m_model || line < 0 || line >= m_model->count()) {
        r.insert(QStringLiteral("line"), -1);
        r.insert(QStringLiteral("offset"), 0);
        r.insert(QStringLiteral("anchorLine"), -1);
        r.insert(QStringLiteral("anchorOffset"), 0);
        r.insert(QStringLiteral("cursorLine"), -1);
        r.insert(QStringLiteral("cursorOffset"), 0);
        r.insert(QStringLiteral("abs"), -1);
        return r;
    }
    const int len = m_model->lineLength(line);
    offset = qBound(0, offset, len);

    int a = offset, b = offset;   // 点击 / 双击退化的落点
    if (clickCount >= 2) {
        const LineLayout &ll = layout(line);
        if (ll.doc) {
            const int docLimit = qMax(0, ll.doc->characterCount() - 1);
            const int pos = qBound(0, offset, docLimit);
            QTextCursor c(ll.doc->begin());
            c.setPosition(pos, QTextCursor::MoveAnchor);
            if (clickCount >= 3) {
                // 三击 = 选整行（这个模型里一行就是一个段落，软换行也算同一行）
                c.movePosition(QTextCursor::StartOfBlock, QTextCursor::MoveAnchor);
                c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            } else {
                // 双击 = 选词。WordUnderCursor 走 Qt 的 QTextBoundaryFinder
                // （中英文、标点、CJK 连读都由它判），和以前借 TextEdit 的口径一致，
                // 但不再依赖那个"只装一行"的 UI 控件。
                c.select(QTextCursor::WordUnderCursor);
                // 光标落在行尾 / 词后空白时 WordUnderCursor 可能返回空选区：
                // 退回前一个字符再取一次，避免双击 / 长按行尾没反应。
                if (c.selectionEnd() <= c.selectionStart() && pos > 0) {
                    c.setPosition(pos - 1, QTextCursor::MoveAnchor);
                    c.select(QTextCursor::WordUnderCursor);
                }
            }
            int sa = qMax(0, c.selectionStart());
            int sb = qMin(c.selectionEnd(), len);
            if (sb > sa) {
                a = sa;
                b = sb;
            }
        }
    }
    r.insert(QStringLiteral("line"), line);
    r.insert(QStringLiteral("offset"), offset);
    r.insert(QStringLiteral("anchorLine"), line);
    r.insert(QStringLiteral("anchorOffset"), a);
    r.insert(QStringLiteral("cursorLine"), line);
    r.insert(QStringLiteral("cursorOffset"), b);
    r.insert(QStringLiteral("abs"), m_model->lineStart(line) + b);
    return r;
}

QVariantMap EditorCanvasItem::selectionAt(qreal x, qreal y, int clickCount) const
{
    const Hit h = hitAtImpl(x, y, false);
    QVariantMap r = selectionInLine(h.line, h.offset, clickCount);
    if (h.line >= 0) {
        // 命中侧的额外信息（探针 / 诊断要比对"点在哪一段视觉行"）
        r.insert(QStringLiteral("visualLine"), h.visualLine);
        r.insert(QStringLiteral("lineTop"), h.lineTop);
    }
    return r;
}

int EditorCanvasItem::doubleClickInterval() const
{
    // 系统双击间隔（Windows 默认 500ms，可调）。QML 侧数连击用这个值。
    return QGuiApplication::styleHints()->mouseDoubleClickInterval();
}


qreal EditorCanvasItem::caretYInLine(int line, int offset) const
{
    if (!m_model || line < 0 || line >= m_model->count())
        return 0;
    const LineLayout &ll = layout(line);
    if (!ll.doc)
        return 0;
    QTextLayout *lay = ll.doc->begin().layout();
    if (!lay)
        return 0;
    const int pos = qBound(0, offset, qMax(0, ll.doc->characterCount() - 1));
    return visualLineForPos(lay, pos, nullptr, textHintVisual(line, pos)).y();
}

qreal EditorCanvasItem::offsetX(int line, int offset) const
{
    if (!m_model || line < 0 || line >= m_model->count())
        return 0;
    const LineLayout &ll = layout(line);
    if (!ll.doc)
        return 0;
    QTextLayout *lay = ll.doc->begin().layout();
    if (!lay)
        return 0;
    const int pos = qBound(0, offset, qMax(0, ll.doc->characterCount() - 1));
    qreal x = 0;
    visualLineForPos(lay, pos, &x, textHintVisual(line, pos));
    return x;
}

void EditorCanvasItem::drawGutterNumber(QPainter &p, int line, qreal y) const
{
    if (m_gutter <= 32 || !m_model)
        return;
    QFont f(m_family);
    f.setPixelSize(qMax(6, m_pixelSize - 3));
    p.setFont(f);
    p.setPen(m_muted);
    // 行号对齐**第一段视觉行的字面**，不是整行行框：行距拉大后 QTextLine 的
    // 高度包含行距留白，按 layout.height 居中会让行号沉到文字下方。
    QFont body(m_family);
    body.setPixelSize(qMax(1, m_pixelSize));
    const qreal boxH = QFontMetricsF(body).height();
    const QRectF box(0, y + kRowPadTop, m_gutter - 10, boxH);
    p.drawText(box, Qt::AlignRight | Qt::AlignVCenter, QString::number(line + 1));
}

// 可折叠块的首行 → 块末行；不可折叠返回 -1。
// 判据与 MarkdownLineModel::data(FoldStartRole) 一致（块首行、≥3 行、类型可折）。
QVariant EditorCanvasItem::foldEndLine(int line) const
{
    if (!m_model || line < 0 || line >= m_model->count())
        return -1;
    // FoldStartRole 只在可折叠块的首行给出块末行，其余为 -1；走 data() 自带模型锁。
    return m_model->data(m_model->index(line, 0), MarkdownLineModel::FoldStartRole);
}

bool EditorCanvasItem::lineCollapsed(int line) const
{
    if (!m_model)
        return false;
    return m_model->isCollapsed(line) && m_model->blockFirstLine(line) == line;
}

// 折叠箭头：只在可折叠块首行画，放在行号槽右缘
// （关掉行号时槽只剩 24px，箭头仍然要出现 —— 旧代理那时把箭头放在 x=4）
void EditorCanvasItem::drawFoldArrow(QPainter &p, int line, qreal y) const
{
    if (m_gutter < 20 || !m_model)
        return;
    if (foldEndLine(line).toInt() < 0)
        return;
    const bool collapsed = lineCollapsed(line);
    // 与行号同口径：箭头对齐第一段视觉行的字面中心（行距拉大后不能按整行行框居中）
    QFont body(m_family);
    body.setPixelSize(qMax(1, m_pixelSize));
    const qreal cy = y + kRowPadTop + QFontMetricsF(body).height() / 2;
    // 关行号时槽只有 24px，箭头贴到正文左侧；开行号时落在数字右边
    const qreal cx = m_gutter > 32 ? m_gutter - 20 : m_gutter - 12;
    const qreal r = 3.6;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(m_muted);
    QPolygonF tri;
    if (collapsed) {
        // 折起：向右的三角
        tri << QPointF(cx - r * 0.6, cy - r) << QPointF(cx - r * 0.6, cy + r)
            << QPointF(cx + r, cy);
    } else {
        // 展开：向下的三角
        tri << QPointF(cx - r, cy - r * 0.5) << QPointF(cx + r, cy - r * 0.5)
            << QPointF(cx, cy + r);
    }
    p.drawPolygon(tri);
    p.restore();
}

// 查找命中底纹：只画落在本行的那一段，比选区更实、还带描边
void EditorCanvasItem::drawFindMark(QPainter &p, int line, qreal y) const
{
    if (!m_model || m_findStart < 0 || m_findLength <= 0)
        return;
    const int lineBegin = m_model->lineStart(line);
    const int lineLen = m_model->lineLength(line);
    const int a = qMax(m_findStart, lineBegin);
    const int b = qMin(m_findStart + m_findLength, lineBegin + lineLen);
    if (a >= b)
        return;
    const LineLayout &ll = layout(line);
    if (!ll.doc)
        return;
    const QTextBlock block = ll.doc->begin();
    QTextLayout *lay = block.layout();
    if (!lay)
        return;
    const int s = a - lineBegin, e = b - lineBegin;
    QColor fill = m_accent;
    fill.setAlpha(52);
    QColor edge = m_accent;
    edge.setAlpha(166);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    for (int i = 0; i < lay->lineCount(); ++i) {
        const QTextLine &vline = lay->lineAt(i);
        const int ts = vline.textStart();
        const int te = ts + vline.textLength();
        const int x1i = qMax(s, ts);
        const int x2i = qMin(e, te);
        if (x2i <= x1i)
            continue;
        const qreal x1 = vline.cursorToX(x1i);
        const qreal x2 = vline.cursorToX(x2i);
        const QRectF box(x1 - 1, y + kRowPadTop + vline.y() - 1,
                         qMax<qreal>(2, x2 - x1) + 2, vline.height() + 2);
        p.setPen(QPen(edge, 1));
        p.setBrush(fill);
        p.drawRoundedRect(box, 3, 3);
    }
    p.restore();
}

void EditorCanvasItem::drawLine(QPainter &p, int line, qreal y, bool drawText) const
{
    const LineRecord rec = m_model->lineRecord(line);
    const LineLayout &ll = layout(line);
    if (ll.height <= 0)
        return;
    const qreal w = m_colWidth;

    // 代码块底色：非末行往下多铺 4px 填缝，避免一条条白缝
    const bool code = rec.kind == LineFenceBody || rec.kind == LineCodeIndented
                      || rec.kind == LineFenceOpen || rec.kind == LineFenceClose;
    if (code) {
        // 背景与编辑区左右边缘留白（贴边时看着像把整块面板染色）
        constexpr qreal kCodeInset = 8.0;
        const qreal bx = -m_gutter + kCodeInset;
        const qreal bw = qMax<qreal>(0.0, w + m_gutter - kCodeInset * 2.0);
        p.fillRect(QRectF(bx, y, bw,
                          ll.height + ((rec.flags & FlagBlockLast) ? 0 : 4)),
                   m_surf2);
    }
    // 引用行**不画底色、不画竖线**：左栏是源码视图，本来就照原样显示 `> xxx`，
    // 再叠一层预览样式反而让源码和所见不符（用户报"编辑区引用区域没有必要渲染样式"）。

    // 查找底纹压在底色之上、文字之下（画在文字之后会把字盖住）
    drawFindMark(p, line, y);

    if (!ll.doc || !drawText)
        return;
    QColor col = m_ink;
    QAbstractTextDocumentLayout::PaintContext ctx;
    ctx.palette.setColor(QPalette::Text, col);

    // 输入法组合中：把预编辑串直接插进这一行的画布排版里画，并加下划线。
    // 之前这里会隐藏整行、改由内联 TextEdit 画：TextEdit 的纵坐标和
    // QTextDocument 有几像素差，候选框一出现整行就往上跳，提交后又落回。
    // 现在整行始终由同一份 QTextDocument 画，纵向位置不会再变。
    const bool composing = line == m_composingLine && !m_composingText.isEmpty();
    QTextDocument compDoc;
    QTextDocument *paintDoc = ll.doc.get();
    if (composing) {
        const QString original = m_model ? m_model->lineText(line) : QString();
        const int off = qBound(0, m_composingOffset, original.size());
        const QString pre = preparsePreedit(m_composingText);
        const QString combined = original.left(off) + pre + original.mid(off);

        QFont f(m_family);
        f.setPixelSize(qMax(1, m_pixelSize));
        initComposingDocument(compDoc, combined, f, m_colWidth, m_lineSpacing);
        QTextCharFormat fmt;
        fmt.setUnderlineStyle(QTextCharFormat::SingleUnderline);
        fmt.setUnderlineColor(m_accent);
        QTextCursor cur(&compDoc);
        cur.setPosition(off);
        cur.setPosition(qMin(combined.size(), off + pre.size()), QTextCursor::KeepAnchor);
        cur.mergeCharFormat(fmt);
        paintDoc = &compDoc;
    }

    p.save();
    p.translate(0, y + kRowPadTop);
    if (composing) {
        // 组合串变长时不让临时排版撑高行距 / 压到下一行：仍按画布原行高裁剪。
        p.setClipRect(QRectF(0, 0, m_colWidth + 4,
                             qMax<qreal>(1, ll.height - kRowPadTop - kRowPadBottom + 2)));
    }
    paintDoc->documentLayout()->draw(&p, ctx);
    p.restore();
}

void EditorCanvasItem::drawSelection(QPainter &p, int line, qreal y) const
{
    if (m_selStartLine < 0 || m_selEndLine < 0)
        return;
    if (line < m_selStartLine || line > m_selEndLine)
        return;
    const LineLayout &ll = layout(line);
    if (!ll.doc)
        return;
    const int len = m_model->lineLength(line);
    int s = 0, e = len;
    if (!(m_selStartLine == m_selEndLine)) {
        // startLine 是选区起点、endLine 是活动端：
        // 起点行从起始偏移一直选到行尾，终点行从行首选到结束偏移。
        // 旧实现把两端写反，导致跨行拖选时第一行（只画 0..startOffset）
        // 看起来没被选中，但复制出来的内容是对的（用户 2026-12-03 反馈）。
        if (line == m_selStartLine)
            s = qBound(0, m_selStartOffset, len);
        else if (line == m_selEndLine)
            e = qBound(0, m_selEndOffset, len);
    } else {
        s = qBound(0, qMin(m_selStartOffset, m_selEndOffset), len);
        e = qBound(0, qMax(m_selStartOffset, m_selEndOffset), len);
    }
    if (e <= s && !(m_selStartLine == m_selEndLine && s == e && line == m_selStartLine))
        return;
    // 逐视觉行画框：一个段落可能折成多行
    const QTextBlock block = ll.doc->begin();
    QTextLayout *lay = block.layout();
    if (!lay)
        return;
    QColor sel = m_accent;
    sel.setAlpha(60);
    for (int i = 0; i < lay->lineCount(); ++i) {
        const QTextLine &vline = lay->lineAt(i);
        const int ts = vline.textStart();
        const int te = ts + vline.textLength();
        const int a = qMax(s, ts);
        const int b = qMin(e, te);
        if (b <= a)
            continue;
        const qreal x1 = vline.cursorToX(a);
        const qreal x2 = vline.cursorToX(b);
        p.fillRect(QRectF(x1, y + kRowPadTop + vline.y(), qMax<qreal>(1, x2 - x1),
                          vline.height()),
                   sel);
    }
}

void EditorCanvasItem::drawCaret(QPainter &p, int line, qreal y) const
{
    if (!m_caretOn || line != m_caretLine)
        return;
    const LineLayout &ll = layout(line);
    if (!ll.doc)
        return;
    QTextLayout *lay = ll.doc->begin().layout();
    if (!lay)
        return;
    // 输入法组合期间：正式文档里还没有预编辑串，光标却必须画在**预编辑串末尾**
    // （以前用正式文档按原 offset 画，光标落在组合串左侧，输入法上屏后才跳回末尾）。
    // 这里按和 drawLine 完全相同的组合文本 / 字体 / 宽度重新排一次，按
    // composingOffset + 预编辑串长度定位；组合串插在行中间或触发软换行也与文字对齐。
    if (line == m_composingLine && !m_composingText.isEmpty()) {
        const QString original = m_model ? m_model->lineText(line) : QString();
        const int off = qBound(0, m_composingOffset, original.size());
        const QString pre = preparsePreedit(m_composingText);
        const QString combined = original.left(off) + pre + original.mid(off);
        QTextDocument compDoc;
        QFont f(m_family);
        f.setPixelSize(qMax(1, m_pixelSize));
        initComposingDocument(compDoc, combined, f, m_colWidth, m_lineSpacing);
        // 先让 documentLayout 完成排版，block.layout() 里才真的有视觉行；
        // 没排版就取 lineAt().y() 会拿到无效 QTextLine（空指针解引用）。
        compDoc.documentLayout()->documentSize();
        QTextLayout *compLay = compDoc.begin().layout();
        if (!compLay || compLay->lineCount() <= 0)
            return;
        const int pos = qBound(0, off + pre.size(),
                               qMax(0, compDoc.characterCount() - 1));
        qreal x = 0;
        const QTextLine vline = visualLineForPos(compLay, pos, &x);
        if (!vline.isValid())
            return;
        const qreal cy = y + kRowPadTop + vline.y();
        const qreal h = qMax<qreal>(12, vline.height() > 0 ? vline.height() : m_pixelSize + 4);
        p.fillRect(QRectF(x, cy - 1, 1.6, h), m_caretColor);
        return;
    }
    // 光标必须画在 offset 所在的**视觉行**上，不能固定画在行顶。
    // 软换行的行会折成多段视觉行：用户在第二段（看起来就是"下一行"）点击后，
    // offset 落在第二段，但旧的实现固定画在 y + kRowPadTop（第一段），
    // 光标就跳回上一段 —— 这正是"点下一行、光标却出现在上一行"。
    // 把窗口拉宽后这一行不再折行，视觉行只剩一段，所以"放大后位置又是对的"。
    // 反过来，**折行接缝**（offset 正好两段共享）按用户点的那一段画：
    // 点上一段行尾就留在上一段（否则"偏到下一行"），点下一段开头就落在下一段
    // （否则"跳回上一行"）。没有点击提示时默认上一段行尾，见 visualLineForPos()。
    const int pos = qBound(0, m_caretOffset, qMax(0, ll.doc->characterCount() - 1));
    qreal x = 0;
    const QTextLine vline = visualLineForPos(lay, pos, &x, textHintVisual(line, pos));
    const qreal cy = y + kRowPadTop + vline.y();
    const qreal h = qMax<qreal>(12, vline.height() > 0 ? vline.height() : m_pixelSize + 4);
    p.fillRect(QRectF(x, cy - 1, 1.6, h), m_caretColor);
}

void EditorCanvasItem::paintRow(QPainter &p, int idx, qreal y, bool drawText,
                                QVector<QPair<int, qreal>> &rowTops, QString &dbgRows) const
{
    // 行底 / 文字 / 选区 / 光标都要先 translate 到正文起点，再画。
    // 正文起点 = 左页边距 + 行号槽；行号 / 折叠箭头跟着页边距一起内移。
    p.save();
    p.translate(m_gutter + m_sideMargin, 0);
    drawLine(p, idx, y, drawText);
    if (drawText)
        drawSelection(p, idx, y);
    drawCaret(p, idx, y);
    p.restore();
    // 行号 / 折叠箭头必须在行底色之后画：代码块底色从 -m_gutter 起铺，先画会被整个盖住。
    p.save();
    p.translate(m_sideMargin, 0);
    drawGutterNumber(p, idx, y);
    drawFoldArrow(p, idx, y);
    p.restore();
    rowTops.append(qMakePair(idx, y));
    if (dbgRows.size() < 200)
        dbgRows += QStringLiteral("%1:%2 ").arg(idx).arg(qRound(y));
}

// 帧缓冲复用（双缓冲）：尺寸/格式没变就沿用上一张，避免每帧 10 MB 级的新建 + 清零。
// 只在渲染线程（paint → renderFrame）里调用；轮换一张是为了让正在被 paint 读的
// 上一帧不会被写到一半。
std::shared_ptr<QImage> EditorCanvasItem::frameBuffer(int w, int h, qreal dpr) const
{
    m_bufIdx ^= 1;
    std::shared_ptr<QImage> &slot = m_buf[m_bufIdx];
    if (!slot || slot->width() != w || slot->height() != h
        || slot->format() != QImage::Format_ARGB32_Premultiplied) {
        slot = std::make_shared<QImage>(w, h, QImage::Format_ARGB32_Premultiplied);
    }
    slot->setDevicePixelRatio(dpr);
    return slot;
}

void EditorCanvasItem::renderFrame() const
{
    if (!m_model || m_colWidth <= 0 || m_viewportH <= 0)
        return;
    const qreal dpr = window() ? window()->devicePixelRatio() : 1.0;
    const int W = qMax(1, int(qCeil(width() * dpr)));
    const int H = qMax(1, int(qCeil(m_viewportH * dpr)));
    auto img = frameBuffer(W, H, dpr);
    // 必须用底色填满：透明填充时 QQuickPaintedItem 会把上一帧的像素留在纹理上，
    // 滚动 / 点击引起的小位移就会「旧文字没擦掉、和新位置叠在一起」。
    // 底色可以是半透明 / 全透明（背景层"透出"时）—— 复用缓冲也一样要整张填，
    // 填一遍就等于"上一帧擦干净"，不存在残留。
    img->fill(m_surface);
    const qreal totalBefore = m_ledger.total();
    // 视口顶端的位置。钉底时**按当前总高现算**（= 末行贴底），不回写 m_contentY ——
    // 总高是外推的，量到新行就会变；存下来的像素值下一秒就过期，夹一次、回写一次
    // 就是"拖到底内容自己弹一下 / 文末输入中文往上弹"的根源。
    qreal cy = viewYFor(totalBefore);
    {
        QPainter p(img.get());
        p.setRenderHint(QPainter::TextAntialiasing, true);
        // **不要再 p.scale(dpr, dpr)**：QImage 设了 devicePixelRatio 之后，QPainter
        // 自己就会把逻辑坐标按 dpr 放大（Qt 6 的行为）。再手动 scale 一次就是双重放大：
        // dpr=1 时看不出来（×1 = 不变），一到高 dpr（安卓 3.5、Windows 150%）整块画布
        // 就被放大 dpr 倍、右侧内容直接被裁掉 —— 用户 2026-12-10 在手机上看到的
        // "正文只能读左一半、右一半没了、字怎么调都太大"就是这个。
        const int n = m_model->count();
        if (n > 0) {
            int lastRow = lastNonZeroRow();
            if (lastRow < 0)
                lastRow = n - 1;

            int painted = 0;
            int first = 0;
            int lastPainted = lastRow;
            QString dbgRows;
            QVector<QPair<int, qreal>> rowTops;
            const bool endMode = endModeFor(totalBefore);

            // 贴底：不能靠"外推总高"算位置 —— 量一批行会把估值均值改掉、总高整体缩，
            // 按像素反推的行号会越算越远（1G 文档实测差 2000 万像素，整屏空白）。
            // 直接从未行往上量、按实测高度贴底排。
            auto paintFromEnd = [&] {
                QVector<int> rows;
                qreal sum = 0;
                for (int i = lastRow; i >= 0 && sum < m_viewportH && rows.size() < 90; --i) {
                    const qreal h = layout(i).height;
                    if (h > 0) {
                        rows.prepend(i);
                        sum += h;
                    }
                }
                qreal y = m_viewportH - m_padBottom - sum;
                painted = 0;
                for (int idx : rows) {
                    const qreal h = layout(idx).height;
                    if (y + h >= 0) {
                        paintRow(p, idx, y, idx != m_hiddenLine, rowTops, dbgRows);
                        ++painted;
                    }
                    y += h;
                }
                first = rows.isEmpty() ? lastRow : rows.first();
                lastPainted = rows.isEmpty() ? lastRow : rows.last();
                // cy 由调用方按"当前总高"算好（= 末行贴底），这里不再改它。
            };

            if (endMode) {
                paintFromEnd();
            } else {
                // 量视口附近这两批，让 rowAtY 落点准（外推值只在没量过的区域）
                first = qBound(0, int(qFloor(m_ledger.rowAtY(cy))), lastRow);
                for (int pass = 0; pass < 2; ++pass) {
                    for (int i = qMax(0, first - 40); i <= qMin(lastRow, first + 80); ++i)
                        layout(i);
                    first = qBound(0, int(qFloor(m_ledger.rowAtY(cy))), lastRow);
                }
                // 量完总高可能缩到 cy 之下 —— 但**文档本身不够一屏**时不能走贴底：
                // 那样会把正文压到视口底部、上面留一大片空白，看起来就像"整段文字
                // 掉下去了"。这里只看"够不够一屏"，不再拿 cy 和总高比（那个比法
                // 会随外推值变化自己翻转）。
                // 不够一屏 → 走普通分支（cy 必然为 0，从第 0 行往下画）；
                // 够一屏且已到底 → 走贴底分支。
                if (m_ledger.total() > m_viewportH + 1
                    && cy >= m_ledger.total() - m_viewportH - 1.0) {
                    paintFromEnd();
                } else {
                    for (int guard = 0; guard < 64 && first < lastRow; ++guard) {
                        const qreal h = layout(first).height;
                        if (h <= 0 || m_ledger.yOfRow(first) + h > cy)
                            break;
                        ++first;
                    }
                    for (int guard = 0; guard < 64 && first > 0; ++guard) {
                        if (m_ledger.yOfRow(first) <= cy)
                            break;
                        --first;
                    }
                    const qreal bottom = cy + m_viewportH;
                    painted = 0;
                    for (int i = first; i <= lastRow && painted < 120; ++i) {
                        const LineLayout &ll = layout(i);
                        const qreal y = m_ledger.yOfRow(i) - cy;
                        if (y > m_viewportH)
                            break;
                        if (y + ll.height < 0)
                            continue;
                        paintRow(p, i, y, i != m_hiddenLine, rowTops, dbgRows);
                        if (ll.height > 0)
                            ++painted;
                        lastPainted = i;
                        if (m_ledger.yOfRow(i) + ll.height >= bottom)
                            break;
                    }
                }
            }
            m_paintedLines.store(painted, std::memory_order_relaxed);
            {
                QMutexLocker lk(&m_rowMutex);
                m_rowTops = rowTops;
            }
            if (qEnvironmentVariableIsSet("LITEMARK_CANVAS_DUMP")) {
                QFile f(qEnvironmentVariable("LITEMARK_CANVAS_DUMP"));
                if (f.open(QIODevice::Append | QIODevice::WriteOnly)) {
                    int cacheSize = 0;
                    {
                        QMutexLocker lk(&m_cacheMutex);
                        cacheSize = m_cache.size();
                    }
                    const QString sig = QStringLiteral(
                            "frame cy=%1 raw=%2 total0=%3 total=%4 first=%5 lastRow=%6 "
                            "painted=%7 cache=%8 n=%9 W=%10 H=%11 end=%12 hidden=%13 caretL=%14 "
                            "iy=%15 ih=%16 sy=%17 row0=%18 rows=%19\n")
                                                .arg(cy).arg(m_contentY).arg(totalBefore)
                                                .arg(m_ledger.total()).arg(first).arg(lastRow)
                                                .arg(painted).arg(cacheSize).arg(n).arg(W)
                                                .arg(H).arg(endMode ? 1 : 0).arg(m_hiddenLine)
                                                .arg(m_caretLine).arg(y()).arg(height())
                                                .arg(mapToScene(QPointF(0, 0)).y())
                                                .arg(m_ledger.yOfRow(0)).arg(dbgRows);
                    f.write(sig.toUtf8());
                }
            }

            // 排版缓存只留视口附近：不设上限的话，一路滚下去会把每个碰过的行
            // 的 QTextDocument 都攒在内存里（1G 走一遍就是几百万个）。
            {
                QMutexLocker lk(&m_cacheMutex);
                if (m_cache.size() > 900) {
                    const int lo = first - 300, hi = lastPainted + 300;
                    for (auto it = m_cache.begin(); it != m_cache.end();) {
                        if (it.key() < lo || it.key() > hi)
                            it = m_cache.erase(it);
                        else
                            ++it;
                    }
                }
            }
        }
    }
    m_frame.store(img, std::memory_order_release);
    m_frameDirty.store(false, std::memory_order_release);
    // 排版缓存上限：与预览侧同一条规矩（见 VirtualPaintItem::renderFrame）。
    // 编辑器这一份更贵 —— 每行还带分段/命中信息。超过 1500 条就丢掉离视口
    // 600 行以外的；实测高度记在 m_ledger，不跟着丢，滚动条与总高不受影响。
    {
        QMutexLocker lk(&m_cacheMutex);
        if (m_cache.size() > 1500) {
            const int vf = int(m_ledger.rowAtY(qMax<qreal>(0, cy)));
            const int vl = int(m_ledger.rowAtY(cy + m_viewportH)) + 1;
            const int lo = vf - 600, hi = vl + 600;
            for (auto it = m_cache.begin(); it != m_cache.end(); ) {
                if (it.key() < lo || it.key() > hi)
                    it = m_cache.erase(it);
                else
                    ++it;
            }
        }
    }
    // **不再回写 contentY**。钉底位置是"末行贴底"，由当帧总高现算（viewYFor），
    // 总高涨一截画面就跟着走、且不经过任何夹取/回写，观感是连续的。
    // 早期这里是 setContentY(cy)：总高随实测增长时 cy 每帧变大，写回就是
    // "拖到底弹一下 / 文末输入中文往上弹"的直接来源。
    const qreal totalNow = m_ledger.total();
    if (totalNow > 0
        && (totalBefore <= 0 || qAbs(totalNow - totalBefore) > totalBefore * 0.01))
        const_cast<EditorCanvasItem *>(this)->update();
    // 总高是在绘制里量出来的：QML 的 scrollMax / totalH 绑定靠这个信号刷新。
    // 信号必须回 GUI 线程发（paint 不一定在 GUI 线程）。
    if (!qFuzzyCompare(totalNow, totalBefore)) {
        auto *self = const_cast<EditorCanvasItem *>(this);
        QMetaObject::invokeMethod(
                self, [self] { emit self->totalChanged(); }, Qt::QueuedConnection);
    }
}

void EditorCanvasItem::paint(QPainter *painter)
{
    if (qEnvironmentVariableIsSet("LITEMARK_CANVAS_DUMP")) {
        QFile f(qEnvironmentVariable("LITEMARK_CANVAS_DUMP"));
        if (f.open(QIODevice::Append | QIODevice::WriteOnly)) {
            auto t = [&](qreal v) { return qPrintable(QString::number(v, 'f', 1)); };
            f.write(QStringLiteral("paint cy=%1 raw=%2 vh=%3 total=%4 w=%5 h=%6 dirty=%7 "
                                  "frame=%8 painted=%9\n")
                            .arg(t(m_contentY), t(m_contentY), t(m_viewportH),
                                 t(m_ledger.total()), QString::number(width()),
                                 QString::number(height()), m_frameDirty.load() ? "1" : "0",
                                 m_frame.load() ? "1" : "0",
                                 QString::number(m_paintedLines.load()))
                            .toUtf8());
        }
    }
    if (m_frameDirty.load())
        renderFrame();
    auto frame = m_frame.load(std::memory_order_acquire);
    if (!frame || frame->isNull())
        return;
    painter->drawImage(QRectF(0, 0, frame->width() / (frame->devicePixelRatio() > 0
                                                        ? frame->devicePixelRatio() : 1.0),
                              frame->height() / (frame->devicePixelRatio() > 0
                                                 ? frame->devicePixelRatio() : 1.0)),
                       *frame,
                       QRectF(0, 0, frame->width(), frame->height()));
    ++m_frameNo;
    // paint 里不能直接发信号（会在场景图同步过程中改 QML 布局）；排到下一轮再通知。
    if (!m_frameNotifyPending) {
        m_frameNotifyPending = true;
        auto *self = const_cast<EditorCanvasItem *>(this);
        QMetaObject::invokeMethod(
                self,
                [self] {
                    self->m_frameNotifyPending = false;
                    emit self->frameNoChanged();
                    // paintedLines 在渲染线程写、QML 读；不发信号的话绑定
                    // `hasPainted: canvas.paintedLines > 0` 永远不会更新
                    // （--perf-load 就靠它判断"这一帧真的画出正文了"）。
                    emit self->paintedLinesChanged();
                },
                Qt::QueuedConnection);
    }
}

} // namespace LiteMark


