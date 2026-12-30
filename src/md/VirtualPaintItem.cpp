#include "VirtualPaintItem.h"

#include "MermaidDiagram.h"
#include "PreviewImageCache.h"
#include "TocListModel.h"
#include "app/I18n.h"

#include <QAbstractTextDocumentLayout>
#include <QClipboard>
#include <QDateTime>
#include <QFile>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QQuickWindow>
#include <QSet>
#include <QTextBlock>
#include <QCoreApplication>
#include <QThread>
#include <QPointer>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextFragment>
#include <QTextLayout>
#include <QTimer>
#include <QtMath>

namespace LiteMark {

namespace {
// 引用块：左侧竖线 3px，文字再往里让一段，别贴着竖线（用户报"引用边距没控制好"）。
constexpr qreal kQuoteRule = 3;
constexpr qreal kQuoteInset = 14;

// QTextDocument 默认把 <a> 画成纯蓝 #0000FF，在深色底上又深又刺眼；
// 这里统一改成和 Tokens blue 预设一致的柔和蓝：深底用雾蓝，浅底用沉蓝。
QColor previewLinkColor(const QColor &ink)
{
    return ink.lightnessF() < 0.5 ? QColor(0x3A, 0x5F, 0xA8)
                                  : QColor(0x6E, 0x8F, 0xCB);
}

void applyPreviewLinkStyle(QTextDocument *doc, const QColor &ink)
{
    doc->setDefaultStyleSheet(QStringLiteral("a { color: %1; }")
                                      .arg(previewLinkColor(ink).name()));
}
// 字号硬下限：只有它兜底，别再用 10/11 这种"绝对下限"—— 正文能调到 6px，
// 表格 / 代码被 10/11 托住就会比正文还大（用户报"表格、代码文字特别大，不受字号控制"）。
constexpr int kMinFontPx = 6;
// 一行多张图时的水平间距
constexpr qreal kImageGap = 6.0;
// 表格的格子内边距 / 最小行高见 VirtualPaintItem::cellPadX() / cellPadY() /
// tableMinRowH()：按正文字号推，不写死。
// 分隔线（---）：上下各留一段空白，用来分段（用户 2026-12-02："分隔线上下增加一些间距，
// 主要是为了显示分区，不要贴合太近"）。线画在整块高度的中间。
constexpr qreal kHrHeight = 26;
// 列表：每级缩进 22px；标记（项目符号 / 序号 / 复选框）占一格 20px，
// 标记与正文之间再留 8px。预览区以前**根本不画标记**，列表看起来就是几行裸文字
// （用户 2026-12-02 报"预览区的列表样式是否正确呢"）。
constexpr qreal kListIndentStep = 22;
constexpr qreal kListMarkerSlot = 20;
constexpr qreal kListMarkerGap = 8;

// 代码块正文的左右页边距：底色铺满整行，但代码文字不贴边
// （用户 2026-12-02："代码段中内容保持一定的页边距"）。
constexpr qreal kCodeInset = 14;

// 两个代码块之间隔着一个空行时，空行在预览里也留出这段高度。
// 空行平时是 skip（高 0，为了让左右两栏行号对得上），但连续两个代码块
// 中间那一行如果也压成 0，两块代码的底色就贴在一起（用户 2026-12-02 报
// "两个代码段挤在一块，看着特别别扭"）。只给这种夹在两段代码之间的空行
// 高度，别处的空行照旧 0 —— 不改变文档其余部分的排版。
constexpr qreal kCodeGapBlank = 16;

// 目录（@[TOC](标题)）：条目之间不留标记，层级只靠缩进表达；每一级的缩进量。
constexpr qreal kTocIndentStep = 18;
// 预览里的目录块最大高度（超过就固定高度 + 内部滚动），避免长目录撑爆整页。
constexpr qreal kTocMaxBoxH = 300;
constexpr qreal kTocPadX = 12;
constexpr qreal kTocScrollBarW = 6;
// 目录滚动条 handle 的最小高度：超大目录下按比例算只有几像素，太难拖动。
constexpr qreal kTocMinThumbH = 36;
// 目录内部滚动条命中区：绘制宽只有 6px，手指/鼠标左右各放宽一点。
constexpr qreal kTocBarHitPadL = 8;
constexpr qreal kTocBarHitPadR = 6;
constexpr qint64 kTocLoadHintMs = 900;

struct TocScrollMetrics {
    qreal contentH = 0;
    qreal maxScroll = 0;
    qreal scrollY = 0;
    qreal thumbH = 0;
    qreal thumbY = 0;
    bool hasBar = false;
};
TocScrollMetrics tocScrollMetrics(int loaded, qreal rowH, qreal entriesTop,
                                  qreal entriesH, qreal scrollY)
{
    TocScrollMetrics m;
    m.contentH = qMax(1, loaded) * rowH;
    m.maxScroll = qMax<qreal>(0, loaded * rowH - entriesH);
    m.scrollY = qBound<qreal>(0, scrollY, m.maxScroll);
    if (loaded > 0 && m.maxScroll > 0.5) {
        m.hasBar = true;
        const qreal minThumb = qMin<qreal>(kTocMinThumbH, entriesH);
        m.thumbH = qBound<qreal>(minThumb, entriesH * entriesH / qMax<qreal>(1.0, m.contentH),
                                 entriesH);
        const qreal trackH = qMax<qreal>(1, entriesH - m.thumbH);
        m.thumbY = entriesTop
                + (m.maxScroll > 0 ? m.scrollY / m.maxScroll : 0) * trackH;
    }
    return m;
}

// 引用块每行的上下内边距：块内各行一致（底色拼起来没有忽大忽小的缝），
// 块首 / 块尾再多给一点，整块更透气。layout / drawLine / linkAt 必须同口径。
inline qreal quotePadTop(quint8 flags)
{
    return (flags & FlagBlockFirst) ? 7 : 3;
}
inline qreal quotePadBottom(quint8 flags)
{
    return (flags & FlagBlockLast) ? 7 : 3;
}

// 列表标记：行首原文（"- " / "1. " / "3) "，任务项还带 "[x]"）。
// 只看第一个字符就能分出有序 / 无序。
struct ListMark {
    bool ordered = false;
    int num = 1;
};
ListMark parseListMark(const QString &raw)
{
    ListMark m;
    int i = 0;
    while (i < raw.size() && raw.at(i).isSpace())
        ++i;
    if (i < raw.size() && raw.at(i).isDigit()) {
        int j = i;
        while (j < raw.size() && raw.at(j).isDigit())
            ++j;
        m.ordered = true;
        m.num = qMax(1, raw.mid(i, j - i).toInt());
    }
    return m;
}

// 折叠箭头：可折叠块首行左侧画一个三角（展开 = 向下，折起 = 向右）。
// 预览区原来没有箭头，切到纯预览模式后代码块就没法折 / 展了（用户 2026-12-02）。
// 命中盒 18×18，画在版心左缘外的留白里 —— 不和代码正文的页边距抢地方。
constexpr qreal kFoldHit = 18;

// 给 PaintContext 塞一段选区：QTextDocument 自带的选区绘制，省得自己逐视觉行
// 算矩形（软换行、表格格内折行都能正确高亮）。
void addSelection(QAbstractTextDocumentLayout::PaintContext &ctx, QTextDocument *doc,
                  int from, int to, const QColor &col)
{
    if (!doc || from >= to)
        return;
    QAbstractTextDocumentLayout::Selection s;
    s.cursor = QTextCursor(doc);
    s.cursor.setPosition(from);
    s.cursor.setPosition(to, QTextCursor::KeepAnchor);
    QTextCharFormat f;
    f.setBackground(col);
    s.format = f;
    ctx.selections.append(s);
}

// ---- 纯预览就地编辑：富文本片段 → 行内 Markdown ----
// QTextDocument::toMarkdown 在部分 Qt 6 版本会把粗体 / 斜体丢掉，而且 Qt5 没有；
// 这里按 QTextCharFormat 自己拼，够覆盖预览支持的行内样式。
QString escapeInlineMarkdown(const QString &s)
{
    QString out;
    out.reserve(s.size() + 8);
    for (const QChar ch : s) {
        const ushort u = ch.unicode();
        if (u == '\\' || u == '*' || u == '_' || u == '`' || u == '[' || u == ']'
                || u == '~' || u == '<' || u == '>')
            out += QLatin1Char('\\');
        out += ch;
    }
    return out;
}

QString formatInlineMarkdown(const QString &raw, const QTextCharFormat &fmt, int baseWeight,
                             const QString &baseFamily)
{
    if (raw.isEmpty())
        return {};
    int a = 0, b = raw.size();
    while (a < b && raw.at(a).isSpace())
        ++a;
    while (b > a && raw.at(b - 1).isSpace())
        --b;
    if (a == b)
        return escapeInlineMarkdown(raw);
    const QString lead = raw.left(a);
    const QString core = raw.mid(a, b - a);
    const QString tail = raw.mid(b);

    // <code> 的 font-family:'monospace' 会被字体回退解析成实际等宽字体（如 Courier New），
    // 和正文默认字体不同；用 QFontInfo 的固定宽度判定识别行内代码。
    const QString fam = fmt.font().family();
    const bool monoFamily = QFontInfo(fmt.font()).fixedPitch()
                            && fam.compare(baseFamily, Qt::CaseInsensitive) != 0;
    const bool code = monoFamily || fmt.fontFixedPitch();
    if (code) {
        int ticks = 1;
        while (core.contains(QString(ticks, QLatin1Char('`'))))
            ++ticks;
        const QString fence(ticks, QLatin1Char('`'));
        QString inner = core;
        if (inner.startsWith(QLatin1Char(' ')) || inner.endsWith(QLatin1Char(' '))
                || inner.contains(QLatin1Char('`')))
            inner = QLatin1Char(' ') + inner + QLatin1Char(' ');
        return lead + fence + inner + fence + tail;
    }

    QString t = escapeInlineMarkdown(core);
    const bool link = !fmt.anchorHref().isEmpty();
    const bool bold = fmt.fontWeight() > baseWeight + 50
                      || (baseWeight < 600 && fmt.fontWeight() >= 600);
    const bool italic = fmt.fontItalic();
    const bool strike = fmt.fontStrikeOut();
    const bool underline = fmt.fontUnderline() && !link;
    if (italic)
        t = QLatin1Char('*') + t + QLatin1Char('*');
    if (bold)
        t = QStringLiteral("**") + t + QStringLiteral("**");
    if (strike)
        t = QStringLiteral("~~") + t + QStringLiteral("~~");
    if (underline)
        t = QStringLiteral("<u>") + t + QStringLiteral("</u>");
    if (link)
        t = QLatin1Char('[') + t + QStringLiteral("](") + fmt.anchorHref() + QLatin1Char(')');
    return lead + t + tail;
}

} // namespace

VirtualPaintItem::VirtualPaintItem(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setOpaquePainting(false);
    setAntialiasing(true);
    m_ledger.setPadTop(0);
    m_ledger.setPadBottom(0);
    // 未量到行的默认估值：不能让它是 0，否则首帧 rowAtY 把视口算到末行、
    // 一次性排版全文（10M 文档首帧卡死）。用正文行高作下限估计。
    m_ledger.setListAvg(qMax(16.0, m_baseSize * m_lineSpacing));
    connect(&m_ledger, &HeightLedger::changed, this,
            &VirtualPaintItem::scheduleLedgerNotify, Qt::DirectConnection);

    // 图片到位：尺寸确定了，行高要跟着改 —— 所有图片行重新量一遍。
    connect(PreviewImageCache::global(), &PreviewImageCache::imageReady, this, [this] {
        clearLayoutCache();
        invalidateFrame();
        if (!m_model)
            return;
        const int n = m_model->count();
        for (int i = 0; i < n; ++i) {
            if (m_model->lineRecord(i).kind == LineImage)
                layout(i);
        }
        // 图片真实高度会改动高度账（预置时的 200 占位高换成实测高）：
        // 重排完主动发一次总高通知，不等下一帧 renderFrame 比对。
        emit totalChanged();
    });
    // 动图换帧：只是画面变了，行高没变，重画即可（布局缓存不动）。
    connect(PreviewImageCache::global(), &PreviewImageCache::frameTick, this, [this] {
        invalidateFrame();
    });

    // 界面语言切换：预览里 C++ 直绘的文案（折叠提示、图片占位、目录空态）要重画，
    // 行富文本里也有内联 HTML 图片占位等文字，布局缓存一并清掉。
    connect(I18n::instance(), &I18n::languageChanged, this, [this] {
        clearLayoutCache();
        invalidateFrame();
        emit totalChanged();
    });
}

VirtualPaintItem::~VirtualPaintItem() = default;

void VirtualPaintItem::connectModel()
{
    if (m_connCount) disconnect(m_connCount);
    if (m_connText) disconnect(m_connText);
    if (m_connLines) disconnect(m_connLines);
    if (m_connReset) disconnect(m_connReset);
    if (m_connData) disconnect(m_connData);
    if (m_connTocIns) disconnect(m_connTocIns);
    if (m_connTocReset) disconnect(m_connTocReset);
    if (m_connTocGone) disconnect(m_connTocGone);
    if (!m_model) {
        m_tocModel = nullptr;
        tocDragRelease();
        {
            QMutexLocker lk(&m_tocMutex);
            m_tocEntries.clear();
            m_tocScroll.clear();
        }
        m_tocLoadHintUntil.store(0, std::memory_order_relaxed);
        return;
    }
    // 局部作废：编辑只让 firstLine 之后的行号对不上，前缀高度账仍然有效。
    // 整表清零会让总高瞬间塌成 0、scrollMax 塌陷、contentY 被夹回 0 ——
    // 用户报的"编辑点回车之后右侧预览跳到首行"。
    m_connLines = connect(m_model, &MarkdownLineModel::linesChanged, this, [this](int firstLine) {
        m_ledger.setCount(m_model->count(), firstLine);
        clearLayoutCache();
        invalidateFrame();
        emit countChanged();
        emit totalChanged();
    });
    m_connCount = connect(m_model, &MarkdownLineModel::countChanged, this, [this] {
        // 行数变了但没人做局部作废（setText / 整段撤销）时才整表重建。
        if (m_ledger.count() == m_model->count())
            return;
        m_ledger.setCount(m_model->count());
        clearLayoutCache();
        invalidateFrame();
        emit countChanged();
        emit totalChanged();
    });
    // 整篇换内容（打开文件 / setText）：beginResetModel 已让 QML 侧重建，
    // 高度账必须整表作废（新旧文档行数可能相同，不能靠 countChanged 判）。
    m_connReset = connect(m_model, &QAbstractItemModel::modelReset, this, [this] {
        m_ledger.setCount(m_model->count());
        clearLayoutCache();
        // 整篇换内容（重新加载 / 换文档）：滚动位置一并回到顶部。
        // 高度账刚清空时总高会瞬时塌成 0，首帧会从第 0 行画；若只让画布跳顶
        // 而 m_contentY / 滑块锚点还停在旧位置，就出现"内容在开头、滚动条没复位"。
        const bool wasPinned = m_pinEnd;
        const bool moved = wasPinned || m_contentY != 0.0;
        m_pinEnd = false;
        m_contentY = 0;
        invalidateFrame();
        if (wasPinned)
            emit pinEndChanged();
        if (moved)
            emit contentYChanged();
        emit countChanged();
        emit totalChanged();
        requestPreseed();
    });
    m_connText = connect(m_model, &MarkdownLineModel::textChanged, this, [this] {
        // 和编辑栏同一口径：文本一变只清排版缓存，**不清高度表**。
        // 整表清空会让总高/scrollMax 跳一下、滑块回弹；被改到的行下次 layout()
        // 会重新 report，屏幕外的旧值继续用（外推本来就有误差）。
        tocDragRelease();
        {
            QMutexLocker lk(&m_tocMutex);
            m_tocScroll.clear();
        }
        m_tocLoadHintUntil.store(0, std::memory_order_relaxed);
        clearLayoutCache();
        invalidateFrame();
    });
    // 折叠 / 展开只发 dataChanged：行高会变（隐藏行 → 0），缓存与高度账都要
    // 从受影响行起作废，否则折叠看起来没生效（和编辑栏同一处修复）。
    // **只认折叠相关 role**：编辑走 linesChanged，行号平移只发 LineNumberRole，
    // 都跟高度无关，别在这里重复作废。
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
        invalidateFrame();
        emit totalChanged();
    });
    m_ledger.setCount(m_model->count());
    syncTocModel();
    requestPreseed();
}

// 预览目录块与侧栏目录列表共用同一个延迟加载模型：这里只保留一份只读快照，
// 供渲染线程加锁读取（渲染线程不能直接访问 GUI 线程的 QAbstractItemModel）。
void VirtualPaintItem::syncTocModel()
{
    m_tocModel = m_model ? qobject_cast<TocListModel *>(m_model->tocModel()) : nullptr;
    tocDragRelease();
    {
        QMutexLocker lk(&m_tocMutex);
        m_tocEntries.clear();
        m_tocScroll.clear();
        if (m_tocModel) {
            const int n = m_tocModel->count();
            m_tocEntries.reserve(n);
            for (int i = 0; i < n; ++i) {
                const TocListModel::Entry &e = m_tocModel->entryAt(i);
                m_tocEntries.append({ e.level, e.line, e.title });
            }
        }
    }
    m_tocLoadQueued.store(false);
    m_tocLoadHintUntil.store(0, std::memory_order_relaxed);
    if (m_tocModel) {
        m_connTocIns = connect(m_tocModel, &QAbstractItemModel::rowsInserted, this,
                               [this](const QModelIndex &parent, int first, int last) {
            if (parent.isValid())
                return;
            onTocRowsInserted(first, last);
        });
        m_connTocReset = connect(m_tocModel, &QAbstractItemModel::modelReset, this, [this] {
            QVector<TocSnapEntry> fresh;
            if (m_tocModel) {
                const int n = m_tocModel->count();
                fresh.reserve(n);
                for (int i = 0; i < n; ++i) {
                    const TocListModel::Entry &e = m_tocModel->entryAt(i);
                    fresh.append({ e.level, e.line, e.title });
                }
            }
            tocDragRelease();
            {
                QMutexLocker lk(&m_tocMutex);
                m_tocEntries = std::move(fresh);
                m_tocScroll.clear();
            }
            m_tocLoadQueued.store(false);
            m_tocLoadHintUntil.store(0, std::memory_order_relaxed);
            clearLayoutCache();
            invalidateFrame();
        });
        m_connTocGone = connect(m_tocModel, &QObject::destroyed, this, [this] {
            m_tocModel = nullptr;
            {
                QMutexLocker lk(&m_tocMutex);
                m_tocEntries.clear();
                m_tocScroll.clear();
            }
            m_tocLoadHintUntil.store(0, std::memory_order_relaxed);
            invalidateFrame();
        });
    }
    invalidateFrame();
}

void VirtualPaintItem::onTocRowsInserted(int first, int last)
{
    if (!m_tocModel)
        return;
    QVector<TocSnapEntry> add;
    add.reserve(last - first + 1);
    for (int i = first; i <= last && i < m_tocModel->count(); ++i) {
        const TocListModel::Entry &e = m_tocModel->entryAt(i);
        add.append({ e.level, e.line, e.title });
    }
    {
        QMutexLocker lk(&m_tocMutex);
        if (first == m_tocEntries.size())
            m_tocEntries += add;
        else {
            // 游标/分页边界异常时整份重建，保证行号与快照严格对齐
            m_tocEntries.clear();
            for (int i = 0; i < m_tocModel->count(); ++i) {
                const TocListModel::Entry &e = m_tocModel->entryAt(i);
                m_tocEntries.append({ e.level, e.line, e.title });
            }
        }
    }
    m_tocLoadQueued.store(false);
    invalidateFrame();
}

void VirtualPaintItem::requestTocPage(bool first) const
{
    if (!m_tocModel)
        return;
    if (m_tocLoadQueued.exchange(true))
        return;
    m_tocLoadHintUntil.store(QDateTime::currentMSecsSinceEpoch() + kTocLoadHintMs,
                             std::memory_order_relaxed);
    auto run = [this, first]() {
        // 到达提示时长后强制重绘一次，把"正在加载更多…"小标签擦掉。
        QTimer::singleShot(int(kTocLoadHintMs) + 60, this,
                           [self = const_cast<VirtualPaintItem *>(this)] { self->invalidateFrame(); });
        if (!m_tocModel) {
            m_tocLoadQueued.store(false);
            return;
        }
        if (first)
            m_tocModel->ensureFirstPage();
        else if (m_tocModel->hasMore())
            m_tocModel->loadMore(200);
        m_tocLoadQueued.store(false);
    };
    if (first) {
        // 首屏目录让位给"打开 + 首帧渲染"：文档先画出来，隔一小段空档再把
        // 目录第一页填进模型（TocListModel 内部按 8ms 预算分片，不会长卡）。
        QTimer::singleShot(220, this, run);
    } else {
        QMetaObject::invokeMethod(const_cast<VirtualPaintItem *>(this), run,
                                  Qt::QueuedConnection);
    }
}

qreal VirtualPaintItem::tocRowHeight() const
{
    return qMax<qreal>(22.0, m_baseSize * 1.55);
}

qreal VirtualPaintItem::tocTitleHeight(const QString &title) const
{
    return title.isEmpty() ? 0.0 : qCeil(m_baseSize * 1.75);
}

qreal VirtualPaintItem::tocPadY() const
{
    return qMax<qreal>(6.0, m_baseSize * 0.45);
}

void VirtualPaintItem::setModel(MarkdownLineModel *m)
{
    if (m_model == m) return;
    m_model = m;
    connectModel();
    clearLayoutCache();
    m_ledger.reset();
    invalidateFrame();
    emit modelChanged();
    emit countChanged();
    emit totalChanged();
}

void VirtualPaintItem::setColWidth(qreal v)
{
    if (qFuzzyCompare(m_colWidth, v) || v <= 0) return;
    m_colWidth = v;
    clearLayoutCache();
    m_ledger.reset();
    requestPreseed();
    invalidateFrame();
    emit colWidthChanged();
    emit totalChanged();
}
void VirtualPaintItem::setColX(qreal v)
{
    // 版心水平偏移只影响绘制位置，不影响排版高度，所以不清缓存、不重置总高。
    if (qFuzzyCompare(m_colX, v)) return;
    m_colX = v;
    invalidateFrame();
    emit colXChanged();
}
qreal VirtualPaintItem::contentY() const
{
    // 钉底时对外报"末行贴底"的位置（= scrollMax）；否则报夹到活账上限的 m_contentY。
    // **必须夹取**：总高是外推的，量到更多行后会缩，m_contentY 可能停在旧上限之上；
    // 绘制走同样的夹取，命中/滑块读未夹的原始值就会整体错开。
    const qreal mx = scrollMax();
    return m_pinEnd ? mx : qBound<qreal>(0, m_contentY, mx);
}

void VirtualPaintItem::setContentY(qreal v)
{
    // 钉底期间，任何"更小"的写入都意味着用户主动往上滚 —— 解除钉底。
    if (m_pinEnd && v < scrollMax() - 2.0) {
        m_pinEnd = false;
        m_contentY = qBound<qreal>(0, v, scrollMax());
        invalidateFrame();
        emit pinEndChanged();
        emit contentYChanged();
        return;
    }
    if (m_pinEnd)
        return;   // 钉底期间忽略同向写入，位置由末行定义
    const qreal cl = qBound<qreal>(0, v, scrollMax());
    // 写到活账上限就是"到底"：这不是一个像素值，而是一个状态（末行贴底）。
    // 短文档（不足一屏）不算，否则内容一长就会莫名其妙跳到末尾。
    if (scrollMax() > 1 && cl >= scrollMax() - 1.0) {
        pinToEnd();
        return;
    }
    if (qFuzzyCompare(m_contentY, cl)) return;
    m_contentY = cl;
    invalidateFrame();
    emit contentYChanged();
}

void VirtualPaintItem::pinToEnd()
{
    if (!m_pinEnd) {
        m_pinEnd = true;
        emit pinEndChanged();
    }
    invalidateFrame();
    emit contentYChanged();
}

void VirtualPaintItem::releaseEnd()
{
    if (!m_pinEnd)
        return;
    m_pinEnd = false;
    m_contentY = scrollMax();
    invalidateFrame();
    emit pinEndChanged();
    emit contentYChanged();
}
void VirtualPaintItem::setViewportH(qreal v)
{
    if (qFuzzyCompare(m_viewportH, v)) return;
    m_viewportH = v;
    invalidateFrame();
    emit viewportHChanged();
    emit totalChanged();
}
void VirtualPaintItem::setPadTop(int v)
{
    if (m_padTop == v) return;
    m_padTop = v; m_ledger.setPadTop(v);
    invalidateFrame(); emit padsChanged(); emit totalChanged();
}
void VirtualPaintItem::setPadBottom(int v)
{
    if (m_padBottom == v) return;
    m_padBottom = v; m_ledger.setPadBottom(v);
    invalidateFrame(); emit padsChanged(); emit totalChanged();
}

#define SET_THEME(prop, member, signal) \
    void VirtualPaintItem::set##prop(const decltype(member) &v) { \
        if (member == v) return; member = v; clearLayoutCache(); invalidateFrame(); \
        emit themeChanged(); emit totalChanged(); }
void VirtualPaintItem::setPreviewFamily(const QString &v)
{
    if (m_previewFamily == v) return;
    m_previewFamily = v;
    clearLayoutCache();
    requestPreseed();
    invalidateFrame();
    emit themeChanged();
    emit totalChanged();
}
SET_THEME(EditorFamily, m_editorFamily, themeChanged)
SET_THEME(Ink, m_ink, themeChanged)
SET_THEME(Ink2, m_ink2, themeChanged)
SET_THEME(Ink3, m_ink3, themeChanged)
SET_THEME(Head, m_head, themeChanged)
SET_THEME(Surf2, m_surf2, themeChanged)
SET_THEME(Line, m_line, themeChanged)
SET_THEME(Paper, m_paper, themeChanged)
SET_THEME(Accent, m_accent, themeChanged)
#undef SET_THEME
void VirtualPaintItem::setBaseSize(int v)
{
    if (m_baseSize == v || v <= 0) return;
    m_baseSize = v; clearLayoutCache(); invalidateFrame();
    m_ledger.setListAvg(qMax(16.0, m_baseSize * m_lineSpacing));
    requestPreseed();
    emit themeChanged(); emit totalChanged();
}
void VirtualPaintItem::setLineSpacing(qreal v)
{
    const qreal c = qBound(1.0, qRound(v * 100.0) / 100.0, 2.4);
    if (qFuzzyCompare(m_lineSpacing, c)) return;
    m_lineSpacing = c; clearLayoutCache(); invalidateFrame();
    m_ledger.setListAvg(qMax(16.0, m_baseSize * m_lineSpacing));
    m_ledger.reset();
    m_ledger.setCount(m_model ? m_model->count() : 0);
    requestPreseed();
    emit lineSpacingChanged(); emit totalChanged();
}
void VirtualPaintItem::setFrozen(bool v)
{
    if (m_ledger.frozen() == v) return;
    m_ledger.setFrozen(v);
    emit frozenChanged();
}

void VirtualPaintItem::requestPreseed()
{
    if (m_preseedQueued || !m_model)
        return;
    m_preseedQueued = true;
    QMetaObject::invokeMethod(this, [this] {
        m_preseedQueued = false;
        preseedHeights();
    }, Qt::QueuedConnection);
}

void VirtualPaintItem::preseedHeights()
{
    if (!m_model || m_colWidth <= 0 || !isVisible() || width() <= 0)
        return;
    const int n = m_model->count();
    if (n <= 0)
        return;
    // 小文档（多数 README / 笔记）整篇先排一遍：两百多行实测几毫秒。
    // 整条高度账一开始就是实测值，滚动时行坐标、总高不再随"滚到哪量到哪"变化，
    // Mermaid 图块虚高、空行 / 隐藏行为 0 这些大起大落都提前消化掉。
    // 再大的文档不逐行建 QTextDocument（会拖慢打开），只预置确定高度与重块行。
    static constexpr int kFullPreseedRows = 2000;
    static constexpr int kScanPreseedRows = 60000;
    if (n <= kFullPreseedRows) {
        for (int i = 0; i < n; ++i)
            layout(i);
    } else if (n <= kScanPreseedRows) {
        for (int i = 0; i < n; ++i) {
            const LineRecord rec = m_model->lineRecord(i);
            if (m_model->lineHidden(i)) {
                m_ledger.report(i, 0);
                continue;
            }
            if (rec.skip) {
                m_ledger.report(i, blankSeparatesCode(i) ? kCodeGapBlank : 0);
                continue;
            }
            if (rec.kind == LineFenceOpen && mermaidFenceActive(i)) {
                layout(i);
                continue;
            }
            if ((rec.kind == LineFenceBody || rec.kind == LineFenceClose)
                    && mermaidLineHidden(i)) {
                m_ledger.report(i, 0);
                continue;
            }
            if (rec.kind == LineImage) {
                layout(i);
                continue;
            }
            const qreal fixed = heightForKind(i);
            if (fixed >= 0)
                m_ledger.report(i, fixed);
        }
    } else {
        return;
    }
    invalidateFrame();
    emit totalChanged();
}

void VirtualPaintItem::relayoutMermaidFences()
{
    if (!m_model)
        return;
    const int n = m_model->count();
    auto isMermaidFence = [this](int line) {
        const LineRecord r = m_model->lineRecord(line);
        if (r.kind != LineFenceOpen)
            return false;
        return m_model->lineLang(line).trimmed().compare(QLatin1String("mermaid"),
                                                         Qt::CaseInsensitive) == 0;
    };
    for (int i = 0; i < n; ++i) {
        const LineRecord rec = m_model->lineRecord(i);
        bool mermaidLine = isMermaidFence(i);
        if (!mermaidLine && (rec.kind == LineFenceBody || rec.kind == LineFenceClose)) {
            const int first = m_model->blockFirstLine(i);
            mermaidLine = first < i && isMermaidFence(first);
        }
        if (rec.kind == LineImage || mermaidLine)
            layout(i);
    }
}

void VirtualPaintItem::setShowImages(bool v)
{
    if (m_showImages == v) return;
    m_showImages = v;
    clearLayoutCache();
    relayoutMermaidFences();
    requestPreseed();
    invalidateFrame();
    emit showImagesChanged();
    emit totalChanged();
}

void VirtualPaintItem::setShowMermaid(bool v)
{
    if (m_showMermaid == v) return;
    m_showMermaid = v;
    clearLayoutCache();
    relayoutMermaidFences();
    requestPreseed();
    invalidateFrame();
    emit showMermaidChanged();
    emit totalChanged();
}

int VirtualPaintItem::count() const { return m_model ? m_model->count() : 0; }

int VirtualPaintItem::lastNonZeroRow() const
{
    if (!m_model) return -1;
    int i = m_model->count() - 1;
    for (int k = 0; k < 8 && i > 0; ++k) {
        if (layout(i).height > 0) return i;
        --i;
    }
    return i;
}

quint64 VirtualPaintItem::signature(int line) const
{
    // 宽度 + 字号 + 内容长度 + 行类型 + 隐藏态 的粗签名；内容变化由 textChanged 清缓存兜底。
    // hidden 必须算进来：折叠只改 hidden，不算的话缓存会继续用"折之前"的高度。
    const LineRecord rec = m_model->lineRecord(line);
    const bool hidden = m_model->lineHidden(line);
    return (quint64(qRound(m_colWidth)) << 32) ^ (quint64(m_baseSize) << 16)
           ^ (quint64(rec.length) << 8) ^ quint64(rec.kind) ^ (hidden ? 1ULL << 63 : 0)
           ^ (quint64(rec.flags & 0xF) << 40) ^ (quint64(m_lineSpacing * 100) << 44)
           ^ (quint64(m_showImages ? 1 : 0) << 62);
}

qreal VirtualPaintItem::linePadTop(const LineRecord &rec) const
{
    if (rec.kind == LineQuote)
        return quotePadTop(rec.flags);
    return (rec.flags & FlagBlockFirst) ? 8 : 2;
}

qreal VirtualPaintItem::heightForKind(int line) const{
    const LineRecord rec = m_model->lineRecord(line);
    switch (rec.kind) {
    case LineTableDelim: return 0;
    case LineHr: return kHrHeight;
    case LineFenceOpen: return 22;
    case LineFenceClose: return 8;
    case LineImage: return 200;
    default: return -1;   // 需要排版
    }
}

bool VirtualPaintItem::mermaidFenceActive(int openLine) const
{
    if (!m_model || !m_showMermaid)
        return false;
    if (openLine < 0 || openLine >= m_model->count())
        return false;
    const LineRecord rec = m_model->lineRecord(openLine);
    if (rec.kind != LineFenceOpen)
        return false;
    if (m_model->lineLang(openLine).trimmed().compare(QLatin1String("mermaid"), Qt::CaseInsensitive) != 0)
        return false;
    if (m_model->isCollapsed(openLine))
        return false;
    return true;
}

std::shared_ptr<const MermaidDiagram> VirtualPaintItem::mermaidDiagramFor(int openLine) const
{
    if (!mermaidFenceActive(openLine))
        return nullptr;
    {
        QMutexLocker lk(&m_cacheMutex);
        const auto cached = m_mermaidLineCache.constFind(openLine);
        if (cached != m_mermaidLineCache.constEnd())
            return cached.value();
    }
    const int n = m_model->count();
    QStringList src;
    for (int i = openLine + 1; i < n; ++i) {
        const LineRecord r = m_model->lineRecord(i);
        if (r.kind != LineFenceBody)
            break;
        src.append(m_model->lineText(i));
    }
    if (src.isEmpty()) {
        QMutexLocker lk(&m_cacheMutex);
        m_mermaidLineCache.insert(openLine, nullptr);
        return nullptr;
    }
    const QString source = src.join(QLatin1Char('\n'));
    const QString key = source + QChar(0x1f) + m_previewFamily + QChar(0x1f)
                        + QString::number(m_baseSize) + QChar(0x1f)
                        + QString::number(qRound(m_colWidth));
    {
        QMutexLocker lk(&m_cacheMutex);
        auto it = m_mermaidCache.constFind(key);
        if (it != m_mermaidCache.constEnd()) {
            m_mermaidLineCache.insert(openLine, it.value());
            return it.value();
        }
    }
    QString err;
    const int px = qMax(kMinFontPx, m_baseSize - 1);
    auto dg = MermaidDiagram::build(source, m_previewFamily, px,
                                    m_colWidth > 0 ? m_colWidth : 0, &err);
    {
        QMutexLocker lk(&m_cacheMutex);
        if (m_mermaidCache.size() >= 128)
            m_mermaidCache.clear();
        m_mermaidCache.insert(key, dg);
        m_mermaidLineCache.insert(openLine, dg);
    }
    return dg;
}

bool VirtualPaintItem::mermaidLineHidden(int line) const
{
    if (!m_model)
        return false;
    const LineRecord rec = m_model->lineRecord(line);
    if (rec.kind != LineFenceBody && rec.kind != LineFenceClose)
        return false;
    const int first = m_model->blockFirstLine(line);
    if (first >= line)
        return false;
    return mermaidDiagramFor(first) != nullptr;
}

bool VirtualPaintItem::blankSeparatesCode(int line) const
{
    // 判据：这一行是空行，它**前一行**是一个代码块的结束（闭围栏），
    // 后一行是另一个代码块的开始（开围栏）。只有这种"两段代码中间一个回车"
    // 才给高度 —— 其余空行照旧 0，行号对齐不受影响。
    if (!m_model)
        return false;
    const int n = m_model->count();
    if (line <= 0 || line + 1 >= n)
        return false;
    if (m_model->lineRecord(line).kind != LineBlank)
        return false;
    return m_model->lineRecord(line - 1).kind == LineFenceClose
            && m_model->lineRecord(line + 1).kind == LineFenceOpen;
}

VirtualPaintItem::LineLayout VirtualPaintItem::layout(int line) const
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
    const LineRecord rec = m_model->lineRecord(line);
    const bool hidden = m_model->lineHidden(line);
    if (hidden) {
        ll.height = 0;
    } else if (rec.skip) {
        // 空行平时 0 高（左右两栏行号要对得上），但夹在两个代码块中间的那一行
        // 要留一道缝，否则两段代码的底色贴在一起。
        ll.height = blankSeparatesCode(line) ? kCodeGapBlank : 0;
    } else if (rec.kind == LineFenceOpen && mermaidFenceActive(line)) {
        // mermaid 围栏首行：预览侧整块画成图表（其余行高度 0，行号仍对齐）。
        // 解析失败则退回普通代码块显示。
        auto dg = mermaidDiagramFor(line);
        if (dg) {
            ll.diagram = dg;
            ll.height = qCeil(dg->size().height()) + 16;
        } else {
            ll.height = heightForKind(line);
        }
    } else if ((rec.kind == LineFenceBody || rec.kind == LineFenceClose) && mermaidLineHidden(line)) {
        ll.height = 0;
    } else if (rec.kind == LineImage) {
        // 图片行：按图片的真实尺寸算行高（超宽就等比缩到版心以内）。
        // CSDN 的尺寸后缀（=700x / =700x700）和 HTML 的 width="49%" 在这里生效；
        // 同一行里的多个 <img> 按顺序并排摆放，并按 <p align="center"> 居中。
        const bool showImages = m_showImages;
        if (!showImages) {
            // 「显示图片」关掉：图片行按原始 Markdown 语句显示
            QFont f(m_previewFamily);
            f.setPixelSize(m_baseSize);
            auto doc = std::make_shared<QTextDocument>();
            doc->setDocumentMargin(0);
            doc->setDefaultFont(f);
            doc->setTextWidth(qMax(1.0, m_colWidth));
            doc->setPlainText(m_model->lineText(line));
            ll.doc = doc;
            ll.height = qCeil(doc->documentLayout()->documentSize().height())
                        + ((rec.flags & FlagBlockFirst) ? 8 : 2) + 2;
        } else {
            struct PendingImage {
                QUrl url;
                QString alt;
                int hintW = 0;
                int hintH = 0;
                double wPct = 0.0;
                double hPct = 0.0;
                QSize nat;
            };
            QVector<PendingImage> pending;
            const QVariantList infos = m_model->imageInfos(line);
            pending.reserve(infos.size());
            for (const QVariant &v : infos) {
                const QVariantMap info = v.toMap();
                PendingImage p;
                p.url = QUrl(info.value(QStringLiteral("url")).toString());
                if (p.url.isEmpty())
                    continue;
                p.alt = info.value(QStringLiteral("alt")).toString();
                p.hintW = info.value(QStringLiteral("width")).toInt();
                p.hintH = info.value(QStringLiteral("height")).toInt();
                p.wPct = info.value(QStringLiteral("widthPercent")).toDouble();
                p.hPct = info.value(QStringLiteral("heightPercent")).toDouble();
                // 排版只读原图尺寸（不触发下载，也不能用缩小解码后的 image.size()，
                // 不然行高和比例会越排越小）。imageReady 会把全文图片行重排一遍，
                // 如果这里顺手 frame() 排队加载，所有远程图都会被拉下来，
                // 超过缓存上限后反复"淘汰 → 重下 → 再淘汰"，画面一直闪。
                p.nat = PreviewImageCache::global()->naturalSize(p.url);
                pending.append(p);
            }

            if (pending.isEmpty()) {
                // 地址解析不出来：至少按原行文字显示，别变成空白
                QFont f(m_previewFamily);
                f.setPixelSize(m_baseSize);
                auto doc = std::make_shared<QTextDocument>();
                doc->setDocumentMargin(0);
                doc->setDefaultFont(f);
                doc->setTextWidth(qMax(1.0, m_colWidth));
                doc->setPlainText(m_model->lineText(line));
                ll.doc = doc;
                ll.height = qCeil(doc->documentLayout()->documentSize().height())
                            + ((rec.flags & FlagBlockFirst) ? 8 : 2) + 2;
            } else {
                const int n = pending.size();
                QVector<qreal> widths(n, 1.0), heights(n, 1.0);
                for (int i = 0; i < n; ++i) {
                    const PendingImage &p = pending.at(i);
                    const bool hasNat = p.nat.isValid() && !p.nat.isEmpty();
                    qreal w = 0;
                    if (p.wPct > 0) {
                        w = m_colWidth * qBound(1.0, p.wPct, 100.0) / 100.0;
                    } else if (p.hintW > 0) {
                        w = qMin<qreal>(p.hintW, m_colWidth);
                    } else if (hasNat) {
                        w = qMin<qreal>(p.nat.width(), m_colWidth);
                    } else {
                        // 都没给尺寸：同一组的 n 张按等分版心排（扣掉图间距），单张保守给 320。
                        w = n == 1 ? qMin<qreal>(m_colWidth, 320.0)
                                   : qMax<qreal>(1.0, (m_colWidth - kImageGap * (n - 1)) / n);
                    }
                    if (w <= 0)
                        w = 1;
                    qreal h = 0;
                    if (p.hPct > 0 && hasNat) {
                        h = w * p.hPct / 100.0;
                    } else if (p.hintH > 0) {
                        h = p.hintH;
                    } else if (hasNat && p.nat.width() > 0) {
                        h = w * p.nat.height() / p.nat.width();
                    } else if (p.wPct > 0) {
                        h = w * 9.0 / 16.0;
                    } else {
                        h = 200;
                    }
                    widths[i] = w;
                    heights[i] = qMax<qreal>(1, h);
                }
                // 流式排布：按顺序往当前行里放，当前行宽 + 间距 + 这张 > 版心宽就换行，
                // 不再把整组压扁塞进同一行（用户报：两张 width=60% 放不进一行却并排挤着）。
                // 例：三张 width="60%" 各自独占一行；两张 width="49%" 仍然并排。
                // 只有单张图本身就比版心宽时才把它等比缩到版心内。
                struct ImageRow {
                    QVector<int> idx;
                    qreal width = 0;
                    qreal height = 0;
                };
                QVector<ImageRow> rows;
                {
                    ImageRow cur;
                    for (int i = 0; i < n; ++i) {
                        qreal w = widths.at(i);
                        qreal h = heights.at(i);
                        if (w > m_colWidth) {
                            const qreal k = m_colWidth / w;
                            w = m_colWidth;
                            h = qMax<qreal>(1, h * k);
                            widths[i] = w;
                            heights[i] = h;
                        }
                        const qreal addW = cur.idx.isEmpty() ? w : (kImageGap + w);
                        if (!cur.idx.isEmpty() && cur.width + addW > m_colWidth + 0.5) {
                            rows.append(cur);
                            cur = ImageRow();
                        }
                        cur.width += cur.idx.isEmpty() ? w : (kImageGap + w);
                        cur.height = qMax(cur.height, h);
                        cur.idx.append(i);
                    }
                    if (!cur.idx.isEmpty())
                        rows.append(cur);
                }
                ll.imageAlign = m_model->lineAlign(line);
                ll.images.resize(n);
                // 每行独立按 <p align> 对齐（换行后对齐方式不变），行与行之间留 kImageGap。
                qreal yOff = 6.0;
                for (int r = 0; r < rows.size(); ++r) {
                    const ImageRow &row = rows.at(r);
                    qreal x = 0;
                    if (ll.imageAlign == 1)
                        x = qMax<qreal>(0, (m_colWidth - row.width) / 2.0);
                    else if (ll.imageAlign == 2)
                        x = qMax<qreal>(0, m_colWidth - row.width);
                    ll.imgTotalW = qMax(ll.imgTotalW, row.width);
                    for (int k = 0; k < row.idx.size(); ++k) {
                        const int i = row.idx.at(k);
                        LineLayout::ImagePart part;
                        part.url = pending.at(i).url;
                        part.width = widths.at(i);
                        part.height = heights.at(i);
                        part.alt = pending.at(i).alt;
                        part.x = x;
                        part.y = yOff + qMax<qreal>(0, (row.height - part.height) / 2.0);
                        ll.images[i] = part;
                        x += part.width + (k + 1 < row.idx.size() ? kImageGap : 0.0);
                    }
                    yOff += row.height + (r + 1 < rows.size() ? kImageGap : 0.0);
                }
                ll.height = yOff + 6.0;
            }
        }
    } else if (rec.kind == LineToc) {
        // 完整的 @[TOC](自定义标题)：预览里画成限高可滚动目录块，
        // 数据与侧栏目录列表共用同一个懒加载 TocListModel。
        // 括号里是空白就不画标题（不再默认补「目录」）。
        const QString title = m_model->tocTitle(line);
        const int total = m_model->tocHeadingCount();
        const qreal rowH = tocRowHeight();
        const qreal titleH = tocTitleHeight(title);
        const qreal padY = tocPadY();
        const int totalRows = qMax(1, total);       // 空目录也留一行提示
        const qreal maxEntriesH = qMax<qreal>(rowH, kTocMaxBoxH - padY * 2 - titleH);
        const int maxRows = qMax(1, int(qFloor(maxEntriesH / rowH)));
        const int viewRows = qMin(totalRows, maxRows);
        const qreal boxH = padY * 2 + titleH + viewRows * rowH;
        ll.height = boxH + ((rec.flags & FlagBlockFirst) ? 8 : 2) + 2;
        if (total > 0)
            requestTocPage(true);
    } else if (rec.kind == LineTableHead || rec.kind == LineTableRow) {
        // 表格行：逐格建富文本文档并缓存（绘制与链接命中共用）。
        // **行高按最高那格自适应**：原来固定 28px，格子里的文字一折行就被裁掉
        // （用户报"表格内部文字换行显示不全、行高没适应"）。每格宽由 tableWeights
        // 估算，文档按"格宽 − 左右内边距"折行，取各格文档高度最大者 + 上下内边距。
        const QStringList cellsHtml = m_model->lineTableCellsHtml(line);
        const QVariantList weights = m_model->tableWeights(line);
        const QVariantList aligns = m_model->tableAligns(line);
        const int nCell = cellsHtml.size();
        QFont f(m_previewFamily);
        f.setPixelSize(qMax(kMinFontPx, qRound(m_baseSize * 0.86)));
        f.setWeight(rec.kind == LineTableHead ? QFont::DemiBold : QFont::Normal);
        qreal maxDocH = 0;
        for (int c = 0; c < nCell; ++c) {
            const qreal cw = (c < weights.size() ? weights[c].toDouble()
                                                 : (nCell > 0 ? 1.0 / nCell : 1.0))
                    * m_colWidth;
            auto doc = std::make_shared<QTextDocument>();
            doc->setDocumentMargin(0);
            doc->setDefaultFont(f);
            applyPreviewLinkStyle(doc.get(), m_ink);
            doc->setHtml(cellsHtml[c]);
            doc->setTextWidth(qMax(1.0, cw - cellPadX() * 2));
            // 列对齐来自分隔行（`|:--|:-:|--:|`）：0=左 1=中 2=右。
            // 整格一个段落，直接把块格式对齐设上即可。
            if (c < aligns.size()) {
                const int a = aligns[c].toInt();
                const Qt::Alignment al = a == 1 ? Qt::AlignHCenter
                                       : a == 2 ? Qt::AlignRight : Qt::AlignLeft;
                QTextCursor cur(doc.get());
                cur.select(QTextCursor::Document);
                QTextBlockFormat bf;
                bf.setAlignment(al | Qt::AlignVCenter);
                cur.mergeBlockFormat(bf);
            }
            maxDocH = qMax(maxDocH, doc->documentLayout()->documentSize().height());
            ll.cellDocs.append(doc);
            ll.cellWidths.append(cw);
        }
        ll.height = qMax(tableMinRowH(), qCeil(maxDocH) + cellPadY() * 2);
    } else {
        const qreal fixed = heightForKind(line);
        if (fixed >= 0) {
            ll.height = fixed;
        } else {
            const bool code = rec.kind == LineFenceBody || rec.kind == LineCodeIndented
                              || rec.kind == LineHtml;
            const bool heading = rec.kind >= LineH1 && rec.kind <= LineH9;
            QFont f(code ? m_editorFamily : m_previewFamily);
            int px = m_baseSize;
            // 1~6 级沿用原来的比例；7~9 级继续递减但不再放大（到正文大小及以下），
            // 仍然加粗 —— 这几级是长文里的"小分节"，比正文还大就没法用了。
            static const double headingScale[9] = {
                1.5, 1.35, 1.22, 1.1, 1.1, 1.1, 1.0, 0.97, 0.94
            };
            if (heading) {
                const int lvl = qBound(1, int(rec.kind) - int(LineH1) + 1, 9);
                px = qMax(kMinFontPx, int(qRound(m_baseSize * headingScale[lvl - 1])));
            } else if (code) {
                // 代码正文比正文略小。原来 `qMax(11, base-1)`：正文调到 8 时它还是 11，
                // 屏幕上代码反倒比正文大一圈（用户报"代码里的文字特别大、不受字号控制"）。
                px = qMax(kMinFontPx, int(qRound(m_baseSize * 0.94)));
            }
            f.setPixelSize(px);
            f.setWeight(heading ? QFont::DemiBold : QFont::Normal);

            // 引用块：正文右侧让出竖线 + 内边距，否则文字贴着竖线（用户报"引用边距
            // 没控制好"）。版心宽度同步收窄，折行位置才和绘制一致。
            const bool quote = rec.kind == LineQuote;
            qreal inset = quote ? kQuoteRule + kQuoteInset : 0;
            // 代码块正文：底色仍然铺满整行，文字左右各让 kCodeInset
            // （用户 2026-12-02："代码段中内容保持一定的页边距"）。
            const bool codeBody = rec.kind == LineFenceBody || rec.kind == LineCodeIndented;
            if (codeBody) {
                inset = kCodeInset;
                ll.textX = inset;
            }

            // 列表行：缩进 + 标记槽。正文从标记右边开始，折行也按这个宽度算，
            // 绘制时用同一份 ll.textX 对齐（见 drawLine / linkAt）。
            if (rec.kind == LineListItem || rec.kind == LineListCont) {
                const qreal indent = rec.indent * kListIndentStep;
                ll.markerX = indent;
                if (rec.kind == LineListItem) {
                    const ListMark mk = parseListMark(m_model->lineMarker(line));
                    ll.task = (rec.flags & FlagTask) != 0;
                    ll.taskDone = (rec.flags & FlagTaskDone) != 0;
                    if (mk.ordered) {
                        ll.markerText = QString::number(listOrdinal(line)) + QLatin1Char('.');
                    } else {
                        ll.markerText = QStringLiteral("•");
                    }
                    const QFontMetricsF fm(f);
                    ll.markerW = qMax<qreal>(kListMarkerSlot,
                                             fm.horizontalAdvance(ll.markerText) + kListMarkerGap);
                } else {
                    // 续行：跟在上一个列表项的正文左边（用标准槽宽即可）
                    ll.markerW = kListMarkerSlot;
                }
                inset = indent + ll.markerW;
                ll.textX = inset;
            } else if (quote) {
                ll.textX = inset;
            }

            auto doc = std::make_shared<QTextDocument>();
            doc->setDocumentMargin(0);
            doc->setDefaultFont(f);
            doc->setTextWidth(qMax(1.0, m_colWidth - inset));
            if (code) doc->setPlainText(m_model->linePlainBody(line));
            else {
                applyPreviewLinkStyle(doc.get(), m_ink);
                doc->setHtml(m_model->lineRichHtml(line));
            }
            QTextBlockFormat bf;
            bf.setLineHeight((code ? codeLineSpacing() : m_lineSpacing) * 100.0,
                             QTextBlockFormat::ProportionalHeight);
            // 裸 HTML 的 <p align="center"> / <center> 块对齐（普通正文才应用）。
            if (!code) {
                const int align = m_model->lineAlign(line);
                if (align == 1)
                    bf.setAlignment(Qt::AlignHCenter);
                else if (align == 2)
                    bf.setAlignment(Qt::AlignRight);
            }
            QTextCursor cur(doc.get());
            cur.select(QTextCursor::Document);
            cur.mergeBlockFormat(bf);
            const qreal h = qCeil(doc->documentLayout()->documentSize().height());
            // 引用块每行都留同样的上下内边距（原来只有块首行 8、其余 2，
            // 逐行底色拼起来就有忽大忽小的缝）；首尾行再各多给一点，块内更透气。
            // 其余行保持原口径：块首 8、其余 2，底部固定 2。
            const qreal padT = quote ? quotePadTop(rec.flags)
                                     : ((rec.flags & FlagBlockFirst) ? 8 : 2);
            const qreal padB = quote ? quotePadBottom(rec.flags) : 2;
            ll.height = h + padT + padB;
            // 引用块的行高是字号的 1.7 倍，Qt 把多出来的那段行距整整齐齐甩在
            // **最后一个行框下面**：单行引用看起来就是"上面贴着字、下面空一大截"
            // （用户 2026-12-08 报"下边多留了一段高度，最好是垂直居中"）。
            // 这里把这段余量对半分，绘制和命中都按 textDy 往下让，
            // 文字在底色带里就是垂直居中的，行高不变（滚动记账不受影响）。
            if (quote) {
                const QTextBlock lastBlk = doc->lastBlock();
                const QTextLayout *lay = lastBlk.isValid() ? lastBlk.layout() : nullptr;
                if (lay && lay->lineCount() > 0) {
                    const QTextLine tl = lay->lineAt(lay->lineCount() - 1);
                    const qreal docH = doc->documentLayout()->documentSize().height();
                    const qreal slack = docH - (tl.y() + tl.height());
                    if (slack > 0)
                        ll.textDy = slack / 2.0;
                }
            }
            ll.doc = doc;
        }
    }
    {
        QMutexLocker lk(&m_cacheMutex);
        // 两个线程可能同时排同一行（渲染线程画图 / GUI 线程命中），先插的算数。
        // 命中已有同签名缓存时，账本必须报**缓存里那一份**的高度，
        // 否则账本存新高度、画面用旧高度，两边越差越远。
        auto it = m_cache.constFind(line);
        if (it != m_cache.constEnd() && it->sig == sig) {
            m_ledger.report(line, it->height);
            return it.value();
        }
        m_cache.insert(line, ll);
    }
    m_ledger.report(line, ll.height);
    return ll;
}

void VirtualPaintItem::scheduleLedgerNotify()
{
    // HeightLedger::report 在持锁期间 emit changed()，绝不能在本槽里碰账本或直发
    // totalChanged（QML 绑定会回头读 scrollMax() 抢同一把递归锁，跨线程还会死锁）。
    // 只置原子标志 + 队列投递到 GUI 线程合并。
    bool expected = false;
    if (!m_ledgerNotifyQueued.compare_exchange_strong(expected, true))
        return;
    QPointer<VirtualPaintItem> self(this);
    QMetaObject::invokeMethod(QCoreApplication::instance(), [self] {
        if (!self)
            return;
        self->m_ledgerNotifyQueued.store(false, std::memory_order_relaxed);
        emit self->totalChanged();
        if (self->m_pinEnd)
            emit self->contentYChanged();
    }, Qt::QueuedConnection);
}

void VirtualPaintItem::clearLayoutCache() const
{
    QMutexLocker lk(&m_cacheMutex);
    m_cache.clear();
    m_mermaidCache.clear();
    m_mermaidLineCache.clear();
}

void VirtualPaintItem::invalidateFrame()
{
    m_frameDirty.store(true, std::memory_order_release);
    update();
}

int VirtualPaintItem::listOrdinal(int line) const
{
    const LineRecord rec = m_model->lineRecord(line);
    const ListMark me = parseListMark(m_model->lineMarker(line));
    if (!me.ordered)
        return 1;
    // 往前找同一串有序兄弟：序号 = 第一条的序号 + 到本行为止的条数。
    // 作者写 1. 1. 1. 也能画出 1. 2. 3.（Markdown 渲染器的常规行为）。
    int base = me.num;
    int count = 0;
    for (int i = line - 1; i >= 0 && i > line - 200; --i) {
        const LineRecord r = m_model->lineRecord(i);
        if (r.kind == LineBlank)
            break;                              // 空行 = 另一串列表
        if (r.kind != LineListItem && r.kind != LineListCont)
            break;
        if (r.kind == LineListCont || r.indent != rec.indent)
            continue;                           // 续行 / 别的层级：不影响本串
        const ListMark pm = parseListMark(m_model->lineMarker(i));
        if (!pm.ordered)
            break;                              // 无序兄弟 = 另一串列表
        ++count;
        base = pm.num;
    }
    return base + count;
}

VirtualPaintItem::TocGeom VirtualPaintItem::tocGeom(int line, qreal lineTop,
                                                     const LineLayout &ll,
                                                     const LineRecord &rec) const
{
    TocGeom g;
    g.rowH = tocRowHeight();
    g.title = m_model ? m_model->tocTitle(line) : QString();
    g.total = m_model ? m_model->tocHeadingCount() : 0;
    g.titleH = tocTitleHeight(g.title);
    g.padX = kTocPadX;
    g.padY = tocPadY();
    {
        QMutexLocker lk(&m_tocMutex);
        g.loaded = m_tocEntries.size();
        g.scrollY = m_tocScroll.value(line, 0);
    }
    const int totalRows = qMax(1, g.total);
    const qreal maxEntriesH = qMax<qreal>(g.rowH, kTocMaxBoxH - g.padY * 2 - g.titleH);
    const int maxRows = qMax(1, int(qFloor(maxEntriesH / g.rowH)));
    g.viewRows = qMin(totalRows, maxRows);
    g.entriesH = g.viewRows * g.rowH;
    g.boxH = g.padY * 2 + g.titleH + g.entriesH;
    // 与 layout() 同口径：块首上下留白由调用方 y / ll.height 决定。
    g.boxTop = lineTop + (((rec.flags & FlagBlockFirst) ? 8 : 2));
    g.entriesTop = g.boxTop + g.padY + g.titleH;
    const qreal contentH = qMax(1, g.loaded) * g.rowH;
    g.maxScroll = qMax<qreal>(0, contentH - g.entriesH);
    g.scrollY = qBound<qreal>(0, g.scrollY, g.maxScroll);
    g.scrollable = contentH > g.entriesH + 0.5;
    Q_UNUSED(ll);
    return g;
}

void VirtualPaintItem::drawTocBlock(QPainter &p, int line, qreal y,
                                    const LineLayout &ll, const LineRecord &rec) const
{
    const qreal w = m_colWidth;
    if (w <= 1)
        return;
    TocGeom g = tocGeom(line, y, ll, rec);
    // 卡片底：和页面底色区分开，带一点强调色倾向；圆角 + 细边。
    QColor card = m_surf2;
    if (m_paper.lightness() < 128)
        card = m_surf2.lighter(112);
    QColor border = m_line;
    border.setAlpha(170);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF boxRect(0.5, g.boxTop + 0.5, qMax<qreal>(1, w - 1), qMax<qreal>(1, g.boxH - 1));
    p.setPen(QPen(border, 1));
    p.setBrush(card);
    p.drawRoundedRect(boxRect, 7, 7);

    const int fontPx = qMax(kMinFontPx, m_baseSize);
    QFont titleFont(m_previewFamily);
    titleFont.setPixelSize(fontPx + 1);
    titleFont.setBold(true);
    QFont bodyFont(m_previewFamily);
    bodyFont.setPixelSize(fontPx);

    // 标题：括号为空时 title 为空串，连高度都是 0，不会画出「目录」二字。
    if (!g.title.isEmpty()) {
        p.setFont(titleFont);
        p.setPen(m_accent);
        const QFontMetricsF tfm(titleFont);
        const qreal tx = g.padX;
        const qreal avail = qMax<qreal>(20, w - g.padX * 2);
        const QString t = tfm.elidedText(g.title, Qt::ElideRight, avail);
        p.drawText(QPointF(tx, g.boxTop + g.padY + (g.titleH + tfm.ascent() - tfm.descent()) / 2.0),
                   t);
    }

    const QFontMetricsF fm(bodyFont);
    p.setFont(bodyFont);
    const qreal scrollX = w - g.padX + 2;
    bool needMore = false;
    bool requestFirst = false;

    p.save();
    const qreal clipX = g.padX - 2;
    const qreal clipW = qMax<qreal>(10, w - g.padX - 2 - clipX);
    p.setClipRect(QRectF(clipX, g.entriesTop, clipW, g.entriesH));

    int loaded = 0;
    qreal scrollY = 0;
    qreal maxScroll = 0;
    {
        QMutexLocker lk(&m_tocMutex);
        loaded = m_tocEntries.size();
        const qreal contentH = loaded * g.rowH;
        maxScroll = qMax<qreal>(0, contentH - g.entriesH);
        scrollY = qBound<qreal>(0, m_tocScroll.value(line, 0), maxScroll);
        if (g.total <= 0) {
            p.setPen(m_ink3);
            p.drawText(QRectF(g.padX, g.entriesTop, qMax<qreal>(20, w - g.padX * 2), g.entriesH),
                       Qt::AlignLeft | Qt::AlignVCenter, I18n::translate(QStringLiteral("暂无标题目录")));
        } else if (loaded <= 0) {
            p.setPen(m_ink3);
            p.drawText(QRectF(g.padX, g.entriesTop, qMax<qreal>(20, w - g.padX * 2), g.entriesH),
                       Qt::AlignLeft | Qt::AlignVCenter, I18n::translate(QStringLiteral("正在加载目录…")));
            requestFirst = true;
        } else {
            const qreal scrollbarReserve = (loaded * g.rowH > g.entriesH + 0.5)
                    ? (kTocScrollBarW + 4) : 0;
            const int firstIdx = qMax(0, int(qFloor(scrollY / g.rowH)));
            const int lastIdx = qMin(loaded - 1,
                                     int(qFloor((scrollY + g.entriesH) / g.rowH)));
            p.setPen(m_accent);
            for (int i = firstIdx; i <= lastIdx; ++i) {
                const TocSnapEntry &e = m_tocEntries.at(i);
                const qreal ry = g.entriesTop + i * g.rowH - scrollY;
                const qreal indent = qMax(0, e.level - 1) * kTocIndentStep;
                const qreal tx = g.padX + indent;
                const qreal avail = qMax<qreal>(16, w - g.padX - scrollbarReserve - tx);
                const QString title = fm.elidedText(e.title, Qt::ElideRight, avail);
                const qreal baseline = ry + (g.rowH + fm.ascent() - fm.descent()) / 2.0;
                p.drawText(QPointF(tx, baseline), title);
            }
            if (loaded < g.total && scrollY + g.entriesH >= loaded * g.rowH - g.rowH * 2)
                needMore = true;
        }
    }
    p.restore();

    // 滚动条：只在目录内容超过可视区时出现。
    const TocScrollMetrics sm = tocScrollMetrics(loaded, g.rowH, g.entriesTop,
                                                 g.entriesH, scrollY);
    if (sm.hasBar) {
        QColor track = m_line;
        track.setAlpha(90);
        QColor thumb = m_accent;
        thumb.setAlpha(150);
        p.setPen(Qt::NoPen);
        p.setBrush(track);
        p.drawRoundedRect(QRectF(scrollX, g.entriesTop, kTocScrollBarW, g.entriesH),
                          kTocScrollBarW / 2, kTocScrollBarW / 2);
        p.setBrush(thumb);
        p.drawRoundedRect(QRectF(scrollX, sm.thumbY, kTocScrollBarW, sm.thumbH),
                          kTocScrollBarW / 2, kTocScrollBarW / 2);
    }

    // 懒加载提示：到达当前已加载目录底部、或刚补完一页后的短暂时间里，
    // 在目录块右下角浮一个小胶囊，解释滚动条位置为什么变了（不占条目高度）。
    if (loaded > 0 && loaded < g.total && g.entriesH > 4) {
        const qint64 hintUntil = m_tocLoadHintUntil.load(std::memory_order_relaxed);
        const bool showHint = needMore
                || (hintUntil > 0 && QDateTime::currentMSecsSinceEpoch() < hintUntil);
        if (showHint) {
            QFont hintFont(m_previewFamily);
            const int hintPx = qBound(9, fontPx - 4, 12);
            hintFont.setPixelSize(hintPx);
            const QFontMetricsF hfm(hintFont);
            QString hint = I18n::translate(QStringLiteral("正在加载更多…"));
            const qreal maxChipW = qMax<qreal>(36, w - g.padX * 2 - kTocScrollBarW - 8);
            if (hfm.horizontalAdvance(hint) + 16 > maxChipW)
                hint = hfm.elidedText(hint, Qt::ElideRight, qMax<qreal>(10, maxChipW - 16));
            const qreal hw = qMin(maxChipW, hfm.horizontalAdvance(hint) + 16);
            const qreal hh = qBound<qreal>(16, hintPx + 7, qMax<qreal>(16, g.rowH - 2));
            const qreal cx = qMax<qreal>(g.padX,
                                         w - g.padX - kTocScrollBarW - 6 - hw);
            const qreal cy = qMax<qreal>(g.entriesTop,
                                         g.entriesTop + g.entriesH - hh - 3);
            QColor chipBg = m_surf2;
            if (m_paper.lightness() < 128)
                chipBg = chipBg.lighter(118);
            chipBg.setAlpha(238);
            QColor chipBorder = m_line;
            chipBorder.setAlpha(160);
            p.setPen(QPen(chipBorder, 1));
            p.setBrush(chipBg);
            p.drawRoundedRect(QRectF(cx + 0.5, cy + 0.5, qMax<qreal>(1, hw - 1), hh - 1),
                              hh / 2, hh / 2);
            p.setFont(hintFont);
            p.setPen(m_ink3);
            p.drawText(QRectF(cx, cy, hw, hh), Qt::AlignCenter, hint);
        }
    }
    p.restore();
    if (requestFirst)
        requestTocPage(true);
    else if (needMore)
        requestTocPage(false);
}

bool VirtualPaintItem::scrollTocAt(qreal x, qreal y, qreal dy)
{
    if (!m_model)
        return false;
    const int line = lineAtY(y);
    if (line < 0 || line >= m_model->count())
        return false;
    const LineRecord rec = m_model->lineRecord(line);
    if (rec.kind != LineToc)
        return false;
    const qreal localX = x - m_colX;
    if (localX < 0 || localX > m_colWidth)
        return false;
    const qreal lineTop = rowTop(line);
    const LineLayout ll = layout(line);
    if (lineTop < 0 || ll.height <= 0)
        return false;
    TocGeom g = tocGeom(line, lineTop, ll, rec);
    if (y < g.boxTop || y > g.boxTop + g.boxH)
        return false;

    bool first = false;
    bool more = false;
    bool consumed = true;
    {
        QMutexLocker lk(&m_tocMutex);
        const int loaded = m_tocEntries.size();
        if (loaded <= 0) {
            first = true;
        } else {
            const qreal contentH = loaded * g.rowH;
            const qreal maxScroll = qMax<qreal>(0, contentH - g.entriesH);
            const qreal before = qBound<qreal>(0, m_tocScroll.value(line, 0), maxScroll);
            qreal cur = qBound<qreal>(0, before + dy, maxScroll);
            m_tocScroll.insert(line, cur);
            if (loaded < g.total && cur + g.entriesH >= contentH - g.rowH * 2) {
                more = true;
            } else if (qAbs(cur - before) < 0.5 && loaded >= g.total) {
                // 目录已经滚到当前页的顶/底且没有下一页：放行给整页预览滚动。
                consumed = false;
            }
        }
    }
    if (consumed)
        invalidateFrame();
    if (first)
        requestTocPage(true);
    else if (more)
        requestTocPage(false);
    return consumed;
}

bool VirtualPaintItem::tocBlockAt(qreal x, qreal y, int *lineOut, TocGeom *gOut,
                                  qreal *localXOut) const
{
    if (!m_model)
        return false;
    const int line = lineAtY(y);
    if (line < 0 || line >= m_model->count())
        return false;
    const LineRecord rec = m_model->lineRecord(line);
    if (rec.kind != LineToc)
        return false;
    const qreal localX = x - m_colX;
    if (localX < 0 || localX > m_colWidth)
        return false;
    const qreal lineTop = rowTop(line);
    const LineLayout ll = layout(line);
    if (lineTop < 0 || ll.height <= 0)
        return false;
    const TocGeom g = tocGeom(line, lineTop, ll, rec);
    if (y < g.boxTop || y > g.boxTop + g.boxH)
        return false;
    if (lineOut)
        *lineOut = line;
    if (gOut)
        *gOut = g;
    if (localXOut)
        *localXOut = localX;
    return true;
}

int VirtualPaintItem::tocHitAt(qreal x, qreal y) const
{
    int line = -1;
    TocGeom g;
    qreal localX = 0;
    if (!tocBlockAt(x, y, &line, &g, &localX))
        return 0;
    if (y >= g.entriesTop && y <= g.entriesTop + g.entriesH) {
        QMutexLocker lk(&m_tocMutex);
        const int loaded = m_tocEntries.size();
        const TocScrollMetrics sm = tocScrollMetrics(loaded, g.rowH, g.entriesTop,
                                                     g.entriesH, m_tocScroll.value(line, 0));
        if (sm.hasBar) {
            const qreal barX = m_colWidth - g.padX + 2;
            if (localX >= barX - kTocBarHitPadL
                    && localX <= qMin<qreal>(m_colWidth,
                                             barX + kTocScrollBarW + kTocBarHitPadR))
                return 2;
        }
    }
    return 1;
}

bool VirtualPaintItem::tocContentPress(qreal x, qreal y)
{
    int line = -1;
    TocGeom g;
    qreal localX = 0;
    if (!tocBlockAt(x, y, &line, &g, &localX))
        return false;
    m_tocDragMode = 1;
    m_tocDragLine = line;
    m_tocDragStartY = y;
    m_tocDragGrabOffset = 0;
    QMutexLocker lk(&m_tocMutex);
    const int loaded = m_tocEntries.size();
    const TocScrollMetrics sm = tocScrollMetrics(loaded, g.rowH, g.entriesTop, g.entriesH, 0);
    m_tocDragStartScroll = qBound<qreal>(0, m_tocScroll.value(line, 0), sm.maxScroll);
    return true;
}

bool VirtualPaintItem::tocScrollBarPress(qreal x, qreal y, bool jumpOnTrack)
{
    int line = -1;
    TocGeom g;
    qreal localX = 0;
    if (!tocBlockAt(x, y, &line, &g, &localX))
        return false;
    if (y < g.entriesTop || y > g.entriesTop + g.entriesH)
        return false;
    const qreal barX = m_colWidth - g.padX + 2;
    if (localX < barX - kTocBarHitPadL
            || localX > qMin<qreal>(m_colWidth, barX + kTocScrollBarW + kTocBarHitPadR))
        return false;
    TocScrollMetrics sm;
    {
        QMutexLocker lk(&m_tocMutex);
        const int loaded = m_tocEntries.size();
        sm = tocScrollMetrics(loaded, g.rowH, g.entriesTop, g.entriesH,
                              m_tocScroll.value(line, 0));
    }
    if (!sm.hasBar)
        return false;
    m_tocDragMode = 2;
    m_tocDragLine = line;
    m_tocDragStartY = y;
    const bool onThumb = y >= sm.thumbY && y <= sm.thumbY + sm.thumbH;
    m_tocDragGrabOffset = onThumb ? (y - sm.thumbY) : (sm.thumbH / 2.0);
    if (!onThumb && jumpOnTrack)
        tocDragMove(x, y);
    return true;
}

bool VirtualPaintItem::tocDragMove(qreal x, qreal y)
{
    Q_UNUSED(x);
    if (m_tocDragMode == 0 || m_tocDragLine < 0 || !m_model)
        return false;
    const int line = m_tocDragLine;
    if (line >= m_model->count()) {
        tocDragRelease();
        return false;
    }
    const LineRecord rec = m_model->lineRecord(line);
    if (rec.kind != LineToc) {
        tocDragRelease();
        return false;
    }
    const qreal lineTop = rowTop(line);
    const LineLayout ll = layout(line);
    if (lineTop < 0 || ll.height <= 0)
        return false;
    const TocGeom g = tocGeom(line, lineTop, ll, rec);

    bool first = false;
    bool more = false;
    bool changed = false;
    {
        QMutexLocker lk(&m_tocMutex);
        const int loaded = m_tocEntries.size();
        if (loaded <= 0) {
            first = true;
        } else {
            const TocScrollMetrics sm = tocScrollMetrics(loaded, g.rowH, g.entriesTop,
                                                         g.entriesH, 0);
            const qreal before = qBound<qreal>(0, m_tocScroll.value(line, 0), sm.maxScroll);
            qreal want = before;
            if (m_tocDragMode == 1) {
                // 手指/鼠标向下拖（y 增大）= 内容向前翻，scrollY 减小。
                want = m_tocDragStartScroll - (y - m_tocDragStartY);
            } else {
                const qreal usable = qMax<qreal>(1, g.entriesH - sm.thumbH);
                const qreal ny = qBound<qreal>(0, y - m_tocDragGrabOffset - g.entriesTop,
                                               usable);
                want = (ny / usable) * sm.maxScroll;
            }
            const qreal cur = qBound<qreal>(0, want, sm.maxScroll);
            if (qAbs(cur - before) > 0.01) {
                m_tocScroll.insert(line, cur);
                changed = true;
            }
            if (loaded < g.total && cur + g.entriesH >= sm.contentH - g.rowH * 2)
                more = true;
        }
    }
    if (changed)
        invalidateFrame();
    if (first)
        requestTocPage(true);
    else if (more)
        requestTocPage(false);
    return true;
}

void VirtualPaintItem::tocDragRelease()
{
    m_tocDragMode = 0;
    m_tocDragLine = -1;
    m_tocDragStartY = 0;
    m_tocDragStartScroll = 0;
    m_tocDragGrabOffset = 0;
}

void VirtualPaintItem::drawLine(QPainter &p, int line, qreal y) const
{
    const LineRecord rec = m_model->lineRecord(line);
    const LineLayout ll = layout(line);
    if (ll.height <= 0) return;
    const qreal w = m_colWidth;

    // 版心居中：整行内容（含底色 / 边框）都从 colX 起、宽 colWidth，
    // 两侧留白落在组件背景上。这样固定宽度时不会贴着左边缘、也不会被拉满。
    p.save();
    p.translate(m_colX, 0);

    if (rec.kind == LineToc) {
        drawTocBlock(p, line, y, ll, rec);
        p.restore();
        return;
    }

    // 折叠箭头：画在版心左缘的留白里（x < 0），不和正文抢地方。
    // 纯预览模式原来没有箭头，代码块折不起来也展不开（用户 2026-12-02）。
    if (m_model->isFoldableLine(line)) {
        const bool collapsed = m_model->isCollapsed(line);
        const qreal cy = y + ll.height / 2;
        const qreal cx = -kFoldHit + 7;
        const qreal r = 3.6;
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(m_ink3);
        QPolygonF tri;
        if (collapsed) {
            tri << QPointF(cx - r * 0.6, cy - r) << QPointF(cx - r * 0.6, cy + r)
                << QPointF(cx + r, cy);
        } else {
            tri << QPointF(cx - r, cy - r * 0.5) << QPointF(cx + r, cy - r * 0.5)
                << QPointF(cx, cy + r);
        }
        p.drawPolygon(tri);
        p.restore();
    }

    if (ll.diagram) {
        // mermaid 图表：整行画成一张卡片，图表居中绘制（矢量，跟随主题配色）。
        QColor card = m_surf2;
        if (m_paper.alpha() > 0) {
            card = QColor::fromRgbF(
                m_paper.redF() * 0.35 + card.redF() * 0.65,
                m_paper.greenF() * 0.35 + card.greenF() * 0.65,
                m_paper.blueF() * 0.35 + card.blueF() * 0.65);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(card);
        p.drawRoundedRect(QRectF(0, y + 4, w, ll.height - 8), 6, 6);

        MermaidTheme mt;
        mt.text = m_ink;
        mt.muted = m_ink3;
        mt.edge = m_ink3;
        mt.nodeFill = m_paper;
        mt.nodeBorder = m_ink3;
        mt.background = card;
        mt.accent = m_accent;
        const QSizeF ds = ll.diagram->size();
        const qreal dx = qMax<qreal>(0, (w - ds.width()) / 2.0);
        ll.diagram->paint(&p, QPointF(dx, y + 8), mt);
        p.restore();
        return;
    }

    const bool code = rec.kind == LineFenceBody || rec.kind == LineCodeIndented
                      || rec.kind == LineFenceOpen || rec.kind == LineFenceClose;
    if (code) {
        // 连续代码底：非末行多铺 4px 填缝（与旧右栏同口径）。
        // 纸面半透明（背景层"透出"）时不能拿它混色 —— 透明色的 rgb 是 0，
        // 混出来会变成一块灰。此时直接用 surf2（它自己已经是半透明遮罩）。
        QColor bg = m_surf2;
        if (m_paper.alpha() > 0) {
            bg = QColor::fromRgbF(
                m_paper.redF() * 0.35 + bg.redF() * 0.65,
                m_paper.greenF() * 0.35 + bg.greenF() * 0.65,
                m_paper.blueF() * 0.35 + bg.blueF() * 0.65);
        }
        p.fillRect(QRectF(0, y, w, ll.height + ((rec.flags & FlagBlockLast) ? 0 : 4)), bg);
        // 折起的代码块：在保留的最后一行右侧画「… 已折叠」，让人一眼看出后面还有内容。
        if (rec.kind == LineFenceBody) {
            const int first = m_model->blockFirstLine(line);
            if (m_model->isFoldableLine(first) && m_model->isCollapsed(first)) {
                const int keepLast = first + MarkdownLineModel::kFoldPreviewLines;
                if (line == keepLast) {
                    QFont f(m_editorFamily);
                    f.setPixelSize(qMax(kMinFontPx, m_baseSize - 2));
                    p.save();
                    p.setFont(f);
                    p.setPen(m_ink3);
                    p.drawText(QRectF(kCodeInset, y, w - kCodeInset * 2, ll.height),
                               Qt::AlignRight | Qt::AlignVCenter,
                               I18n::translate(QStringLiteral("… 已折叠")));
                    p.restore();
                }
            }
        }
    }
    if (rec.kind == LineQuote) {
        // 引用块：底色 + 左侧竖线。竖线 3px，文字从竖线右边再让 kQuoteInset。
        // 连续几行的底色严丝合缝（行高已含统一上下内边距，不再靠块首 8/其余 2 拼）。
        p.fillRect(QRectF(0, y, w, ll.height), QColor(m_surf2));
        p.fillRect(QRectF(0, y, kQuoteRule, ll.height), m_line);
    }

    switch (rec.kind) {
    case LineHr:
        // 线画在分隔块的高度中央：上下各留 kHrHeight/2 的空白，读起来是"分段"。
        p.fillRect(QRectF(0, y + (kHrHeight - 1) / 2.0, w, 1), m_line);
        p.restore();
        return;
    case LineFenceOpen: {
        p.fillRect(QRectF(0, y, w, 1), m_line);
        QFont f(m_editorFamily); f.setPixelSize(qMax(kMinFontPx, m_baseSize - 4));
        p.setFont(f); p.setPen(m_ink3);
        p.drawText(QRectF(8, y + 4, w - 16, 16), Qt::AlignVCenter, m_model->lineLang(line));
        p.restore();
        return;
    }
    case LineFenceClose:
        p.fillRect(QRectF(0, y + 7, w, 1), m_line);
        p.restore();
        return;
    case LineTableHead: case LineTableRow: {
        // 逐格富文本：每格一个独立 QTextDocument（在 layout() 里建好缓存），
        // 代码 / 链接 / 加粗等行内样式都在。原先直接 drawText(纯文本) 会把
        // `code`、[链接](…) 原样画出来。
        // 行高已在 layout() 里按最高那格自适应，这里**不再裁切**：格子内容最多
        // 占满整行（内容高 + 上下内边距 = 行高），裁掉反而会切掉折行的最后一行。
        // 选区 / 查找高亮都是"各格用 \t 连起来"的合成坐标，逐格夹一次再画。
        const QVector<int> starts = cellStarts(ll);
        QVector<QPair<int, int>> finds;
        findRangesInLine(line, &finds);
        qreal x = 0;
        for (int c = 0; c < ll.cellDocs.size(); ++c) {
            const qreal cw = c < ll.cellWidths.size() ? ll.cellWidths[c] : 0;
            p.setPen(m_line);
            p.drawRect(QRectF(x, y, cw, ll.height));
            if (rec.kind == LineTableHead)
                p.fillRect(QRectF(x + 1, y + 1, cw - 2, ll.height - 2), m_surf2);

            const auto &doc = ll.cellDocs[c];
            if (doc) {
                const qreal dh = doc->documentLayout()->documentSize().height();
                p.save();
                p.translate(x + cellPadX(), y + qMax(cellPadY(), (ll.height - dh) / 2.0));
                QAbstractTextDocumentLayout::PaintContext ctx;
                ctx.palette.setColor(QPalette::Text, m_ink);
                // 表格格内的选区：合成坐标里这一格占 [starts[c], starts[c+1])，
                // 换成格内文档位置（减掉起点，再扣掉 \t 分隔符占的那一位）。
                {
                    int a = 0, b = 0;
                    if (selectionRangeInLine(line, &a, &b)) {
                        if (c + 1 < starts.size() && c < ll.cellDocs.size()) {
                            const int cellLen = ll.cellDocs[c]
                                    ? ll.cellDocs[c]->toPlainText().size() : 0;
                            const int base = starts[c];
                            const int ca = qBound(base, a, base + cellLen);
                            const int cb = qBound(base, b, base + cellLen);
                            QColor sel = m_accent;
                            sel.setAlpha(64);
                            addSelection(ctx, doc.get(), ca - base, cb - base, sel);
                        }
                    }
                }
                // 表格里的查找命中：同一套合成坐标，逐格夹完再画
                if (!finds.isEmpty() && c + 1 < starts.size()) {
                    const int cellLen = doc->toPlainText().size();
                    const int base = starts[c];
                    for (int k = 0; k < finds.size(); ++k) {
                        const int ca = qBound(base, finds.at(k).first, base + cellLen);
                        const int cb = qBound(base, finds.at(k).second, base + cellLen);
                        if (cb <= ca)
                            continue;
                        QColor fc = m_accent;
                        fc.setAlpha((line == m_findLine && k == m_findNth) ? 120 : 46);
                        addSelection(ctx, doc.get(), ca - base, cb - base, fc);
                    }
                }
                doc->documentLayout()->draw(&p, ctx);
                p.restore();
            }
            x += cw;
        }
        p.restore();
        return;
    }
    case LineImage: {
        if (m_showImages && !ll.images.isEmpty()) {
            const qreal dpr = p.device() ? p.device()->devicePixelRatioF() : 1.0;
            for (const LineLayout::ImagePart &part : ll.images) {
                // 现取当前帧：GIF 是动图，每帧都不一样；按显示尺寸（设备像素）缩小解码，
                // 5000 多像素的原图不再整张解成 64MB 塞进缓存。
                const QImage img = PreviewImageCache::global()->frame(
                        part.url,
                        QSize(qCeil(part.width * dpr), qCeil(part.height * dpr)));
                // part.x / part.y 是布局阶段按行排好、并按 <p align> 对齐后的位置
                // （多行换行时每张图各自一份，对齐方式每行一致）。
                const QRectF dst(part.x, y + part.y, part.width, part.height);
                if (!img.isNull()) {
                    p.drawImage(dst, img);
                } else {
                    // 没加载出来（还在下载 / 地址失效）：占位块
                    p.fillRect(dst, m_surf2);
                    p.setPen(m_ink3);
                    p.drawText(dst, Qt::AlignCenter,
                               part.alt.isEmpty() ? I18n::translate(QStringLiteral("图片")) : part.alt);
                }
            }
            p.restore();
            return;
        }
        if (ll.doc)
            break;      // 「显示图片」关闭：按原始文本走通用富文本绘制
        p.fillRect(QRectF(0, y, qMin(w, 320.0), ll.height), m_surf2);
        p.setPen(m_ink3);
        p.drawText(QRectF(0, y, qMin(w, 320.0), ll.height), Qt::AlignCenter, I18n::translate(QStringLiteral("图片")));
        p.restore();
        return;
    }
    default: break;
    }

    if (ll.doc) {
        const bool quote = rec.kind == LineQuote;
        // 与 layout() 同口径：普通行块首 2；引用块上下内边距统一，且文字从竖线右侧让开。
        const qreal padT = quote ? quotePadTop(rec.flags)
                                 : ((rec.flags & FlagBlockFirst) ? 8 : 2);
        if (line != m_editingLine) {
        const bool codeBody = rec.kind == LineFenceBody || rec.kind == LineCodeIndented
                              || rec.kind == LineHtml;
        const bool heading = rec.kind >= LineH1 && rec.kind <= LineH9;
        QColor col = codeBody ? m_ink : rec.kind == LineHtml ? m_ink3
                     : rec.kind == LineToc ? m_accent
                     : quote ? m_ink2 : heading ? m_head : m_ink;
        // 任务项已完成：正文淡一档，和"未完成"一眼能分出来。
        if (ll.taskDone)
            col = m_ink3;
        // ll.textX：引用 = 竖线 + 内边距；列表 = 缩进 + 标记槽；代码 = 页边距。
        // ll.textDy：引用块把行距余量对半下移，文字在底色带里垂直居中。
        const qreal padL = ll.textX;
        p.save();
        p.translate(padL, y + padT + ll.textDy);
        QAbstractTextDocumentLayout::PaintContext ctx;
        ctx.palette.setColor(QPalette::Text, col);
        // 目录条目是锚点：不给 Link 颜色会落回默认蓝色
        if (rec.kind == LineToc)
            ctx.palette.setColor(QPalette::Link, col);
        // 预览里的文字选区：直接把选区交给 QTextDocument 画（软换行也正确）。
        {
            int a = 0, b = 0;
            if (selectionRangeInLine(line, &a, &b)) {
                QColor sel = m_accent;
                sel.setAlpha(64);
                addSelection(ctx, ll.doc.get(), a, b, sel);
            }
        }
        // 查找命中（预览侧唯一的可视反馈：纯预览 / 精简模式里没有编辑栏，
        // 左侧那套 findMark 画在隐藏的编辑器上，用户什么也看不到）。
        // 命中全部淡底，当前那一处加浓。
        {
            QVector<QPair<int, int>> finds;
            findRangesInLine(line, &finds);
            for (int k = 0; k < finds.size(); ++k) {
                QColor fc = m_accent;
                fc.setAlpha((line == m_findLine && k == m_findNth) ? 120 : 46);
                addSelection(ctx, ll.doc.get(), finds.at(k).first, finds.at(k).second, fc);
            }
        }
        ll.doc->documentLayout()->draw(&p, ctx);
        p.restore();
        }

        // 列表标记：圆点 / 序号 / 复选框。基线跟正文第一行对齐。
        if (rec.kind == LineListItem) {
            QFont mf(m_previewFamily);
            mf.setPixelSize(m_baseSize);
            const QFontMetricsF fm(mf);
            qreal baseline = fm.ascent();
            if (ll.doc) {
                const QTextBlock blk = ll.doc->firstBlock();
                const QTextLayout *lay = blk.isValid() ? blk.layout() : nullptr;
                if (lay && lay->lineCount() > 0) {
                    const QTextLine tl = lay->lineAt(0);
                    baseline = tl.y() + tl.ascent();
                }
            }
            const qreal by = y + padT + baseline;
            p.save();
            p.setPen(m_ink2);
            p.setFont(mf);
            if (ll.task) {
                // 复选框：13×13 的方框，完成时打勾。
                // 垂直居中按**字形**算：方框中心对齐 baseline - capHeight/2。
                // 原来用 `baseline - ascent - (bs - capHeight)/2`，比字形中心高出
                // 约 0.3 个字高（用户报"任务列表的勾选框偏上"）。
                const qreal bs = 13;
                const qreal bx = ll.markerX + 4;
                const qreal byTop = by - (fm.capHeight() + bs) / 2.0;
                p.setBrush(Qt::NoBrush);
                p.drawRect(QRectF(bx, byTop, bs, bs));
                if (ll.taskDone) {
                    QPen pen(m_ink2);
                    pen.setWidthF(1.6);
                    pen.setCapStyle(Qt::RoundCap);
                    p.setPen(pen);
                    QPainterPath path;
                    path.moveTo(bx + 2.8, byTop + bs * 0.52);
                    path.lineTo(bx + bs * 0.42, byTop + bs - 3.0);
                    path.lineTo(bx + bs - 2.4, byTop + 2.8);
                    p.drawPath(path);
                }
            } else if (ll.markerText == QStringLiteral("•")) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_ink2);
                p.drawEllipse(QPointF(ll.markerX + 7, by - fm.capHeight() / 2.0), 3.0, 3.0);
            } else {
                // 序号右对齐在标记槽里（1. 2. 3. 的小数点成一条竖线）
                const qreal slotRight = ll.markerX + kListMarkerSlot - kListMarkerGap;
                const qreal tw = fm.horizontalAdvance(ll.markerText);
                p.drawText(QPointF(slotRight - tw, by), ll.markerText);
            }
            p.restore();
        }
    }
    p.restore();
}

// ---------------------------------------------------------------------------
// 预览里的文字选择 / 复制
//
// 预览是富文本投影，不能拿源码偏移来选 —— 用户看到的是渲染后的文字
// （加粗标记、链接地址都不显示）。所以选区按 (行, 富文本字符位置) 存，
// 表格行则把各格用 \t 拼成一条"合成文字"，坐标落在这条串上。
// ---------------------------------------------------------------------------

QString VirtualPaintItem::lineSelectText(int line) const
{
    if (!m_model || line < 0 || line >= m_model->count())
        return {};
    const LineRecord rec = m_model->lineRecord(line);
    const LineLayout ll = layout(line);
    if (rec.kind == LineTableHead || rec.kind == LineTableRow) {
        QStringList cells;
        for (const auto &d : ll.cellDocs)
            cells.append(d ? d->toPlainText() : QString());
        return cells.join(QLatin1Char('\t'));
    }
    return ll.doc ? ll.doc->toPlainText() : QString();
}

QVector<int> VirtualPaintItem::cellStarts(const LineLayout &ll) const
{
    QVector<int> out;
    out.reserve(ll.cellDocs.size() + 1);
    int at = 0;
    for (const auto &d : ll.cellDocs) {
        out.append(at);
        at += (d ? d->toPlainText().size() : 0) + 1;   // +1 = \t 分隔符
    }
    out.append(at);
    return out;
}

// 查找高亮：按词搜"这一行渲染出来的文字"。
//
// 为什么不收源码偏移：预览里的富文本文档是渲染结果，`**粗体**` 只剩"粗体"，
// 源码偏移搬过来会整体左移。按词搜渲染文本，位置天然正确（标记被去掉不影响命中）。
// 代价是同一行里"第几个"要一句句数 —— 行很短，逐帧搜也在噪音里。
void VirtualPaintItem::findRangesInLine(int line, QVector<QPair<int, int>> *out) const
{
    if (!out || m_findNeedle.isEmpty())
        return;
    const QString hay = lineSelectText(line);
    if (hay.isEmpty() || hay.size() < m_findNeedle.size())
        return;
    const Qt::CaseSensitivity cs = m_findCase ? Qt::CaseSensitive : Qt::CaseInsensitive;
    int at = hay.indexOf(m_findNeedle, 0, cs);
    while (at >= 0) {
        bool ok = true;
        if (m_findWord) {
            // 和 FindBar 的 wordBoundary 同口径：两边都不是 [A-Za-z0-9_]
            const auto isWord = [](QChar c) {
                return (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
                        || (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
                        || (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
                        || c == QLatin1Char('_');
            };
            const int end = at + m_findNeedle.size();
            ok = (at == 0 || !isWord(hay.at(at - 1)))
                    && (end >= hay.size() || !isWord(hay.at(end)));
        }
        if (ok)
            out->append(qMakePair(at, at + m_findNeedle.size()));
        at = hay.indexOf(m_findNeedle, at + 1, cs);
    }
}

void VirtualPaintItem::setFindMark(const QString &needle, bool caseSensitive, bool wholeWord,
                                   int line, int nth)
{
    if (m_findNeedle == needle && m_findCase == caseSensitive && m_findWord == wholeWord
            && m_findLine == line && m_findNth == nth)
        return;
    m_findNeedle = needle;
    m_findCase = caseSensitive;
    m_findWord = wholeWord;
    m_findLine = line;
    m_findNth = nth;
    invalidateFrame();
    emit findMarkChanged();
}

void VirtualPaintItem::clearFindMark()
{
    if (m_findNeedle.isEmpty() && m_findLine < 0)
        return;
    m_findNeedle.clear();
    m_findLine = -1;
    m_findNth = -1;
    invalidateFrame();
    emit findMarkChanged();
}

bool VirtualPaintItem::selectionRangeInLine(int line, int *a, int *b) const
{
    if (!hasSelection())
        return false;
    // 端点按文档顺序排好（谁在前由行号决定）
    int l0 = m_selLine0, p0 = m_selPos0, l1 = m_selLine1, p1 = m_selPos1;
    if (l0 > l1 || (l0 == l1 && p0 > p1)) {
        qSwap(l0, l1);
        qSwap(p0, p1);
    }
    if (line < l0 || line > l1)
        return false;
    const int len = lineSelectText(line).size();
    const int from = (line == l0) ? qBound(0, p0, len) : 0;
    const int to = (line == l1) ? qBound(0, p1, len) : len;
    if (to <= from)
        return false;
    *a = from;
    *b = to;
    return true;
}

void VirtualPaintItem::setSelection(int line0, int pos0, int line1, int pos1)
{
    if (m_selLine0 == line0 && m_selPos0 == pos0
            && m_selLine1 == line1 && m_selPos1 == pos1)
        return;
    m_selLine0 = line0;
    m_selPos0 = pos0;
    m_selLine1 = line1;
    m_selPos1 = pos1;
    invalidateFrame();
    emit selectionChanged();
}

void VirtualPaintItem::clearSelection()
{
    if (!hasSelection() && m_selLine0 < 0)
        return;
    m_selLine0 = m_selLine1 = -1;
    m_selPos0 = m_selPos1 = 0;
    invalidateFrame();
    emit selectionChanged();
}

void VirtualPaintItem::selectAllText()
{
    if (!m_model || m_model->count() <= 0)
        return;
    int last = m_model->count() - 1;
    setSelection(0, 0, last, lineSelectText(last).size());
}

QString VirtualPaintItem::selectedText() const
{
    if (!hasSelection())
        return {};
    int l0 = m_selLine0, p0 = m_selPos0, l1 = m_selLine1, p1 = m_selPos1;
    if (l0 > l1 || (l0 == l1 && p0 > p1)) {
        qSwap(l0, l1);
        qSwap(p0, p1);
    }
    QString out;
    for (int l = l0; l <= l1; ++l) {
        const QString t = lineSelectText(l);
        const int from = (l == l0) ? qBound(0, p0, t.size()) : 0;
        const int to = (l == l1) ? qBound(0, p1, t.size()) : t.size();
        if (l > l0)
            out += QLatin1Char('\n');
        out += t.mid(from, to - from);
    }
    return out;
}

int VirtualPaintItem::selectionCharCount() const
{
    if (!hasSelection() || !m_model)
        return 0;
    int l0 = m_selLine0, p0 = m_selPos0, l1 = m_selLine1, p1 = m_selPos1;
    if (l0 > l1 || (l0 == l1 && p0 > p1)) {
        qSwap(l0, l1);
        qSwap(p0, p1);
    }
    if (l0 < 0 || l1 >= m_model->count())
        return 0;
    if (l0 == l1)
        return qMax(0, p1 - p0);
    // 多行选区：用源码覆盖范围作上界（渲染后的文字不会比源码长，原因包括
    // Markdown 标记被剥掉、表格竖线被去掉），避免为了判上限先把整段渲染文本
    // 拼出来 —— 1 GB 文档全选时不能说先分配一份整篇字符串再拒绝。
    const int start = m_model->lineStart(l0);
    const int end = m_model->lineStart(l1) + m_model->lineLength(l1);
    return end > start ? (end - start) : 0;
}

bool VirtualPaintItem::copySelection()
{
    if (!hasSelection() || !m_model)
        return false;
    // 硬闸门：和编辑栏（MarkdownLineModel::copyRangeToClipboard）同一上限。
    if (selectionCharCount() > MarkdownLineModel::kMaxCopyChars)
        return false;
    const QString t = selectedText();
    if (t.isEmpty())
        return false;
    if (QClipboard *cb = QGuiApplication::clipboard())
        cb->setText(t);
    return true;
}

// 双击选词：按"同一类字符"向两边扩。不用 QTextBoundaryFinder —— 它对中文是
// 一个字一个词，双击中文几乎选不出东西。
void VirtualPaintItem::selectWordAt(int line, int pos)
{
    if (!m_model || line < 0 || line >= m_model->count())
        return;
    const QString text = lineSelectText(line);
    if (text.isEmpty()) {
        setSelection(line, 0, line, 0);
        return;
    }
    const int p = qBound(0, pos, text.size() - 1);
    auto cls = [](QChar c) {
        if (c.isSpace())
            return 0;
        if (c.isLetterOrNumber() || c == QLatin1Char('_'))
            return c.unicode() > 0x2E80 ? 2 : 1;   // 中文单字一类，英文数字一类
        return 3;
    };
    const int k = cls(text.at(p));
    int a = p;
    while (a > 0 && cls(text.at(a - 1)) == k)
        --a;
    int b = p + 1;
    while (b < text.size() && cls(text.at(b)) == k)
        ++b;
    setSelection(line, a, line, b);
}

void VirtualPaintItem::selectLineAt(int line)
{
    if (!m_model || line < 0 || line >= m_model->count())
        return;
    setSelection(line, 0, line, lineSelectText(line).size());
}

QVariantList VirtualPaintItem::imageRects(int i) const
{
    QVariantList out;
    const LineLayout ll = layout(i);
    for (const LineLayout::ImagePart &part : ll.images) {
        QVariantMap m;
        m.insert(QStringLiteral("x"), part.x);
        m.insert(QStringLiteral("y"), part.y);
        m.insert(QStringLiteral("w"), part.width);
        m.insert(QStringLiteral("h"), part.height);
        out.append(m);
    }
    return out;
}

qreal VirtualPaintItem::rowTop(int line) const
{
    if (!m_model || m_model->count() <= 0 || line < 0 || line >= m_model->count())
        return -1;
    // 与 renderFrame 同一套排布现算，不读上一帧的 m_lineTops（见 posAt 的说明）。
    if (endMode()) {
        int lastRow = lastNonZeroRow();
        if (lastRow < 0)
            lastRow = m_model->count() - 1;
        qreal sum = 0;
        for (int i = lastRow; i >= line && i >= lastRow - 400; --i)
            sum += layout(i).height;
        return m_viewportH - m_padBottom - sum;
    }
    return m_ledger.yOfRow(line) - viewY();
}

int VirtualPaintItem::paintedRowAt(qreal y) const
{
    QVector<QPair<int, qreal>> tops;
    {
        QMutexLocker lk(&m_lineMutex);
        tops = m_lineTops;
    }
    for (int k = 0; k < tops.size(); ++k) {
        const qreal top = tops[k].second;
        const qreal bottom = k + 1 < tops.size() ? tops[k + 1].second
                                                 : top + layout(tops[k].first).height;
        if (y >= top && y < bottom)
            return tops[k].first;
    }
    return -1;
}

int VirtualPaintItem::lineAtY(qreal y) const
{
    if (!m_model || m_model->count() <= 0)
        return 0;
    const int lastRow = qMax(0, lastNonZeroRow());
    if (endMode()) {
        // 钉底时行是从末行按实测高度往上贴底排的，rowAtY 的记账坐标在这里没有意义。
        // 从末行往上逐行找：**y 还没到这行顶就继续往上**（原来这里 break 了，于是
        // 末行以上的任何 y 都落回末行 —— 预览拖到底后，上面所有行都选不中，
        // 点上半屏的表格也只会命中最后一行）。
        qreal sum = 0;
        int fallback = lastRow;
        for (int i = lastRow; i >= 0 && i >= lastRow - 400; --i) {
            const qreal h = layout(i).height;
            if (h <= 0)
                continue;
            const qreal top = m_viewportH - m_padBottom - sum - h;
            if (y >= top)
                return qBound(0, i, lastRow);
            fallback = i;
            sum += h;
        }
        return qBound(0, fallback, lastRow);
    }
    return qBound(0, int(qFloor(m_ledger.rowAtY(qBound<qreal>(0, viewY() + y, m_ledger.total())))),
                  lastRow);
}

qreal VirtualPaintItem::caretYInLine(int line, int pos) const
{
    if (!m_model || line < 0 || line >= m_model->count())
        return 0;
    const LineLayout ll = layout(line);
    if (!ll.doc)
        return 0;
    QTextLayout *lay = ll.doc->begin().layout();
    if (!lay)
        return 0;
    const int p = qBound(0, pos, qMax(0, ll.doc->characterCount() - 1));
    return lay->lineForTextPosition(p).y();
}

// 行内命中：自己按 QTextLayout 的**整行高度**找视觉行，再 xToCursor。
// 不能用 documentLayout()->hitTest()：它按 QTextLine::naturalTextRect() 找行，
// 而正文块设了 1.7 倍行距（代码 1.25），naturalTextRect 不含行间留白 ——
// 落在留白里的点击会被判给**下一视觉行**（实测 dy=32 命中 p60，其视觉行 y=39），
// 用户看到的就是"点上一行的空白处，选区/光标跑到下一行"。
static int hitPosInDoc(const QTextDocument *doc, qreal dx, qreal dy)
{
    if (!doc)
        return 0;
    // 行文档都是单块（一个段落 / 一行代码 / 一个表格格）。多块时下面的"首块 layout"
    // 就不成立了，宁可退回 hitTest 也不要静默算错。
    if (doc->blockCount() > 1)
        return qMax(0, doc->documentLayout()->hitTest(QPointF(qMax(0.0, dx), qMax(0.0, dy)),
                                                      Qt::FuzzyHit));
    QTextLayout *lay = doc->begin().layout();
    if (!lay || lay->lineCount() <= 0)
        return 0;
    const int n = lay->lineCount();
    int idx = 0;
    for (int i = 0; i < n; ++i) {
        idx = i;
        // 行底取**下一行的 y**，不用本行的 height()：正文设了 1.7 倍行距，
        // 行与行之间有一截留白（实测行高 24、下一行 y=39，中间 15px 谁都不属于）。
        // 留白归上一行 —— 用户点"上一行下面那块空白"就是想选上一行。
        const qreal top = lay->lineAt(i).y();
        const qreal bottom = (i + 1 < n) ? lay->lineAt(i + 1).y()
                                         : top + lay->lineAt(i).height();
        if (dy < bottom)
            break;
    }
    const QTextLine ln = lay->lineAt(idx);
    // 和编辑栏同一口径：CursorOnCharacter —— 点哪个字就取哪个字的左边缘。
    // CursorBetweenCharacters 会把空格 / 宽字的右半格算到下一个字，屏幕上看起来
    // 就是"点在空格上，光标却跳到下一个字前面"（用户报的"空格无法落地"）。
    return qMax(0, ln.xToCursor(qMax(0.0, dx), QTextLine::CursorOnCharacter));
}

void VirtualPaintItem::setEditingLine(int line)
{
    if (m_editingLine == line)
        return;
    m_editingLine = line;
    invalidateFrame();
    emit editingLineChanged();
}

QVariantMap VirtualPaintItem::lineEditInfo(int line) const
{
    QVariantMap info;
    info.insert(QStringLiteral("editable"), false);
    if (!m_model || line < 0 || line >= m_model->count())
        return info;
    const LineRecord rec = m_model->lineRecord(line);
    bool editable = false;
    bool plain = false;
    switch (rec.kind) {
    case LineParagraph:
    case LineH1: case LineH2: case LineH3:
    case LineH4: case LineH5: case LineH6:
    case LineH7: case LineH8: case LineH9:
    case LineQuote:
    case LineListItem:
    case LineListCont:
        editable = true;
        break;
    case LineFenceBody:
    case LineCodeIndented:
    case LineHtml:
        editable = true;
        plain = true;
        break;
    default:
        break;
    }
    if (!editable)
        return info;
    const LineLayout ll = layout(line);
    if (!ll.doc)
        return info;
    const bool codeBody = rec.kind == LineFenceBody || rec.kind == LineCodeIndented
                          || rec.kind == LineHtml;
    const bool heading = rec.kind >= LineH1 && rec.kind <= LineH9;
    QColor col = codeBody ? m_ink
                : rec.kind == LineQuote ? m_ink2
                : heading ? m_head : m_ink;
    if (ll.taskDone)
        col = m_ink3;
    const qreal padT = linePadTop(rec);
    const qreal docW = ll.doc->textWidth() > 0 ? ll.doc->textWidth()
                                                : qMax<qreal>(1.0, m_colWidth - ll.textX);
    const qreal docH = ll.doc->documentLayout()->documentSize().height();
    info.insert(QStringLiteral("editable"), true);
    info.insert(QStringLiteral("plain"), plain);
    info.insert(QStringLiteral("html"), ll.doc->toHtml());
    info.insert(QStringLiteral("baseWeight"), int(ll.doc->defaultFont().weight()));
    info.insert(QStringLiteral("color"), col.name(QColor::HexArgb));
    info.insert(QStringLiteral("x"), m_colX + ll.textX);
    info.insert(QStringLiteral("y"), rowTop(line) + padT + ll.textDy);
    info.insert(QStringLiteral("w"), qMax<qreal>(40.0, docW));
    info.insert(QStringLiteral("h"), qMax<qreal>(16.0, docH));
    return info;
}

QString VirtualPaintItem::richHtmlToMarkdown(const QString &html, int baseWeight) const
{
    QTextDocument doc;
    doc.setHtml(html);
    const QString baseFamily = doc.defaultFont().family();
    QStringList blocks;
    for (QTextBlock blk = doc.begin(); blk.isValid(); blk = blk.next()) {
        QString line;
        for (QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (!frag.isValid())
                continue;
            line += formatInlineMarkdown(frag.text(), frag.charFormat(), baseWeight, baseFamily);
        }
        blocks.append(line);
    }
    while (blocks.size() > 1 && blocks.last().isEmpty())
        blocks.removeLast();
    return blocks.join(QLatin1Char(' '));
}

QVariantMap VirtualPaintItem::posAt(qreal x, qreal y) const
{
    QVariantMap miss;
    miss.insert(QStringLiteral("line"), -1);
    miss.insert(QStringLiteral("pos"), 0);
    if (!m_model || m_model->count() <= 0)
        return miss;
    // 行与行内 y 都现算（rowTop 走高度表 + 当前 contentY），**不读上一帧的
    // m_lineTops** —— 滚动 / 自动滚之后 contentY 已经变了，再拿旧行顶命中必然错行。
    int hitLine = lineAtY(y);
    const int lastRow = qMax(0, lastNonZeroRow());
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
    const qreal lineTop = rowTop(hitLine);
    const LineRecord rec = m_model->lineRecord(hitLine);
    const LineLayout ll = layout(hitLine);
    // 版心左侧的留白（colX 之前）**不是死区**：按下 / 拖到那里就是"从这一行的行首算起"。
    // 原来直接 return miss，于是"想选中第一个字就往字左边点"永远点不出选区。
    const qreal localX = qMax<qreal>(0, x - m_colX);
    const qreal padT = linePadTop(rec);

    // 表格行：先找落在哪一格，再在格内文档里 hitTest，最后换算成合成坐标。
    if (rec.kind == LineTableHead || rec.kind == LineTableRow) {
        const QVector<int> starts = cellStarts(ll);
        qreal cx = 0;
        int cell = -1;
        for (int c = 0; c < ll.cellDocs.size(); ++c) {
            const qreal cw = c < ll.cellWidths.size() ? ll.cellWidths[c] : 0;
            if (localX >= cx && localX < cx + cw) {
                cell = c;
                break;
            }
            cx += cw;
        }
        // 落在最后一格右边：夹到最后一格，否则"拖过表格右边"选区就断了
        if (cell < 0 && !ll.cellDocs.isEmpty()) {
            cell = ll.cellDocs.size() - 1;
            qreal total = 0;
            for (int c = 0; c < ll.cellWidths.size(); ++c)
                total += ll.cellWidths.at(c);
            cx = qMax<qreal>(0, total - (ll.cellWidths.size() > cell ? ll.cellWidths.at(cell) : 0));
        }
        if (cell < 0)
            return miss;
        const auto &doc = ll.cellDocs[cell];
        if (!doc)
            return miss;
        const qreal dh = doc->documentLayout()->documentSize().height();
        const qreal dy = y - (lineTop + qMax(cellPadY(), (ll.height - dh) / 2.0));
        const qreal dx = localX - (cx + cellPadX());
        const int local = hitPosInDoc(doc.get(), dx, dy);
        QVariantMap r;
        r.insert(QStringLiteral("line"), hitLine);
        r.insert(QStringLiteral("pos"), starts.value(cell) + qMax(0, local));
        return r;
    }

    // 没有富文本文档的行（分隔线 / 围栏开合 / 图片）：没有文字可选，
    // 但**必须让选区跨过去**，否则拖过一行分隔线选区就断成两截。
    if (!ll.doc) {
        QVariantMap r;
        r.insert(QStringLiteral("line"), hitLine);
        r.insert(QStringLiteral("pos"), 0);
        return r;
    }
    const qreal dy = y - (lineTop + padT + ll.textDy);
    const qreal dx = localX - ll.textX;
    const int pos = hitPosInDoc(ll.doc.get(), dx, dy);
    QVariantMap r;
    r.insert(QStringLiteral("line"), hitLine);
    r.insert(QStringLiteral("pos"), qMax(0, pos));
    return r;
}

// ---------------------------------------------------------------------------
// 折叠箭头命中
// ---------------------------------------------------------------------------

QRectF VirtualPaintItem::foldArrowRect(int line, qreal y) const
{
    if (!m_model || line < 0 || line >= m_model->count())
        return {};
    if (!m_model->isFoldableLine(line))
        return {};
    // 画在版心左缘外：x ∈ [colX - kFoldHit, colX)，行高范围内居中一段。
    const qreal h = layout(line).height;
    return QRectF(m_colX - kFoldHit, y, kFoldHit, h);
}

QVariantMap VirtualPaintItem::foldBoxAt(qreal x, qreal y) const
{
    QVariantMap miss;
    if (!m_model)
        return miss;
    QVector<QPair<int, qreal>> tops;
    {
        QMutexLocker lk(&m_lineMutex);
        tops = m_lineTops;
    }
    for (const auto &pr : tops) {
        const qreal h = layout(pr.first).height;
        if (y < pr.second || y >= pr.second + h)
            continue;
        const QRectF box = foldArrowRect(pr.first, pr.second);
        if (box.isNull() || x < box.left() || x > box.right())
            return miss;
        QVariantMap r;
        r.insert(QStringLiteral("line"), pr.first);
        r.insert(QStringLiteral("x"), box.left());
        r.insert(QStringLiteral("y"), box.top());
        r.insert(QStringLiteral("w"), box.width());
        r.insert(QStringLiteral("h"), box.height());
        return r;
    }
    return miss;
}

void VirtualPaintItem::toggleFoldAt(int line)
{
    if (!m_model)
        return;
    const int first = m_model->blockFirstLine(line);
    if (!m_model->isFoldableLine(first))
        return;
    m_model->setCollapsed(first, !m_model->isCollapsed(first));
}

// 帧缓冲复用（双缓冲）：尺寸/格式没变就沿用，别每帧新建一张整屏 QImage。
// 只在渲染线程里调用（paint → renderFrame）。
std::shared_ptr<QImage> VirtualPaintItem::frameBuffer(int w, int h, qreal dpr) const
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

void VirtualPaintItem::renderFrame() const
{
    if (!m_model || m_colWidth <= 0 || m_viewportH <= 0) {
        if (!m_model)
            PreviewImageCache::global()->setVisibleKeys({});
        return;
    }
    const qreal dpr = window() ? window()->devicePixelRatio() : 1.0;
    const int W = qMax(1, int(qCeil(width() * dpr)));
    const int H = qMax(1, int(qCeil(m_viewportH * dpr)));
    auto img = frameBuffer(W, H, dpr);
    img->fill(m_paper);
    const qreal totalBefore = m_ledger.total();
    // 贴底绘制只由 m_pinEnd 决定：钉底时按实测高度从末行往上排，末行底边贴视口底。
    // **不再**用"contentY 靠近外推上限"反推到底 —— 外推总高在长文档上和真值差很多，
    // 那个判据会随量高变化自己翻来覆去，就是"拖到底弹一下"的根源。
    // endMode 只决定**怎么画**；钉底状态本身是标志位，不存像素。
    // 不足一屏的短文档即使钉了底也照常从顶部画（内容本来就顶不满，不需要贴底）。
    const bool wasAtEnd = m_pinEnd && totalBefore > m_viewportH + 1;
    QVector<QPair<int, qreal>> lineTops;
    // 本帧真正画出来的图片：告诉缓存别把它们淘汰，不然视口里几张超预算的大图
    // 会互相把对方挤掉再重下，一直闪。
    QSet<QString> visibleImages;
    auto markVisibleImages = [this, &visibleImages](int line) {
        if (!m_showImages)
            return;
        const LineLayout ll = layout(line);
        for (const auto &part : ll.images)
            visibleImages.insert(part.url.toString());
    };
    {
        QPainter p(img.get());
        p.setRenderHint(QPainter::TextAntialiasing, true);
        // **不要再 p.scale(dpr, dpr)**：QImage 设了 devicePixelRatio，QPainter 会自动
        // 按 dpr 放大逻辑坐标（Qt 6）。手动再乘一次 = 双重放大：dpr=1 毫无影响，
        // 高 dpr 下（安卓 3.5 / Windows 150%）整页被放大 dpr 倍、右侧全被裁掉，
        // 正文"只能读左一半"、字号怎么调都偏大、版心宽度和行距全对不上。
        // 桌面用 QT_SCALE_FACTOR=2 + --smoke 可稳定复现（out-smoke\dpr2*.png）。
        const int n = m_model->count();
        if (n > 0) {
            // 两阶段：高度表冷的时候（首次绘制 / 换宽度后）rowAtY 全部落在 0，
            // 直接按它定位会把所有行叠在顶部（看起来就是空白或糊成一片）。
            // 先把可见区量一遍，再按量好的高度重新求区间和 y。
            //
            // 另外 contentY 可能越界：总高是按"已量均值"外推的，量进新行后均值变了，
            // rowAtY 会算出行号 > 末行 —— 不夹住的话首行落在末行之后，视口一条都画不出，
            // 快速拖到底时就表现为"预览整片空白"。
            int lastRow = lastNonZeroRow();
            if (lastRow < 0) lastRow = n - 1;
            // 用 contentY() 而不是 m_contentY：钉底时读数恒为 scrollMax()（短文档为 0），
            // 与对外暴露的位置一致。这里只夹到活账上限，绝不反过来改写成员。
            const qreal cy = qBound<qreal>(0, contentY(),
                                           qMax<qreal>(0, totalBefore - m_viewportH));
            const bool endMode = wasAtEnd;
            if (endMode) {
                // 贴底按实测高度从末行往上排：外推总高在 1G 上会和真值差几千万像素，
                // 按像素反推行号会把整屏画到视口外（表现为底部一片空白）。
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
                for (int idx : rows) {
                    const qreal h = layout(idx).height;
                    if (y + h >= 0) {
                        lineTops.append(qMakePair(idx, y));
                        markVisibleImages(idx);
                        drawLine(p, idx, y);
                    }
                    y += h;
                }
            } else {
            int first = qBound(0, int(qFloor(m_ledger.rowAtY(cy))), lastRow);
            int last = qBound(first, int(qCeil(m_ledger.rowAtY(cy + m_viewportH))),
                              lastRow);
            // 高度表冷的时候 rowAtY 会给出离谱的区间（曾经一路算到 2800 万行，
            // 一个 for 就把界面锁死）。这里先夹到可见区最多 80 行，再按实测量补。
            if (last - first > 80)
                last = qMin(lastRow, first + 80);
            for (int i = first; i <= last; ++i)
                layout(i);

            // 量完之后（实测高度可能更大）向下补几行，铺满视口
            for (int guard = 0; guard < 64 && last < lastRow; ++guard) {
                layout(last + 1);
                if (m_ledger.yOfRow(last) + layout(last).height >= cy + m_viewportH)
                    break;
                ++last;
            }
            // 向上补：顶端行以上的行若实际更高，往下吃掉 top（首行贴住视口顶）
            for (int guard = 0; guard < 64 && first > 0; ++guard) {
                if (m_ledger.yOfRow(first) <= cy) break;
                --first;
                layout(first);
            }
            if (first > last) {
                first = qMax(0, lastRow - 1);
                last = lastRow;
                layout(first);
                layout(last);
            }

            if (qEnvironmentVariableIsSet("LITEMARK_PAINT_DUMP")) {
                // GUI 子系统没有有效 stderr，直接追加写文件
                QFile f(qEnvironmentVariable("LITEMARK_PAINT_DUMP"));
                if (f.open(QIODevice::Append | QIODevice::WriteOnly)) {
                    f.write(QStringLiteral("paint: n=%1 total=%2 cy=%3 vh=%4 avg=%5 mc=%6 "
                                           "first=%7 last=%8 w=%9\n")
                                    .arg(n)
                                    .arg(m_ledger.total(), 0, 'f', 0)
                                    .arg(m_contentY, 0, 'f', 0)
                                    .arg(m_viewportH, 0, 'f', 0)
                                    .arg(m_ledger.measuredAvg(), 0, 'f', 1)
                                    .arg(m_ledger.measuredCount())
                                    .arg(first)
                                    .arg(last)
                                    .arg(m_colWidth, 0, 'f', 0)
                                    .toUtf8());
                }
            }
            for (int i = first; i <= last; ++i) {
                const qreal y = m_ledger.yOfRow(i) - cy;
                if (y > m_viewportH || y + layout(i).height < 0) continue;
                lineTops.append(qMakePair(i, y));
                markVisibleImages(i);
                drawLine(p, i, y);
            }
            }
        }
    }
    PreviewImageCache::global()->setVisibleKeys(visibleImages);
    {
        QMutexLocker lk(&m_lineMutex);
        m_lineTops = std::move(lineTops);
    }
    m_frame.store(img, std::memory_order_release);
    m_frameDirty.store(false, std::memory_order_release);
    // 排版缓存要有上限：每行一份 QTextDocument，从头滚到尾就是"每一行都留一份"，
    // 长文档（几万行）能吃掉几百 MB —— 手机上表现为越读越卡、最后被系统杀。
    // 超过 1500 条就把离视口 600 行以外的扔掉：再滚回来重新排一次即可，
    // 实测高度在 m_ledger 里，不会丢，所以滚动条/总高不受影响。
    {
        QMutexLocker lk(&m_cacheMutex);
        if (m_cache.size() > 1500) {
            const qreal cy0 = qMax<qreal>(0, contentY());
            const int vf = int(m_ledger.rowAtY(cy0));
            const int vl = int(m_ledger.rowAtY(cy0 + m_viewportH)) + 1;
            const int lo = vf - 600, hi = vl + 600;
            for (auto it = m_cache.begin(); it != m_cache.end(); ) {
                if (it.key() < lo || it.key() > hi)
                    it = m_cache.erase(it);
                else
                    ++it;
            }
        }
    }
    const qreal totalNow = m_ledger.total();
    // **不再在帧末把 contentY 跟到新上限**：钉底时 contentY() 的读数恒为 scrollMax()，
    // 位置由末行定义，不需要把像素写回来。之前每帧跟一次新上限，就是"拖到底 / 文末
    // 输入时内容自己弹一下"的程序干预。总高涨了照样要重绘，交给下面的 update()。
    // 这一帧把新行量进来了，总高/平均高变了：再要一帧，让区间与 y 用上实测值。
    // 只在真的变了 1% 以上才补，避免每帧自激（大文件上一帧自激就是一串空转）。
    if (totalNow > 0 && (totalBefore <= 0
                         || qAbs(totalNow - totalBefore) > totalBefore * 0.01))
        const_cast<VirtualPaintItem *>(this)->update();
    // **总高是在绘制里量出来的**：QML 的 totalH / scrollMax 绑定靠 totalChanged 刷新。
    // 之前这里只 update() 不 emit，于是 paint.totalHeight 一直停在旧值 —— 右侧已经
    // 量到真高，QML 绑定还拿着旧数，滑块位置 / 联动比例 / atBottom 全对不上。
    // 编辑栏（EditorCanvasItem）一直有这一步，预览侧漏了。信号回 GUI 线程发。
    if (!qFuzzyCompare(totalNow, totalBefore)) {
        auto *self = const_cast<VirtualPaintItem *>(this);
        QMetaObject::invokeMethod(
                self, [self] { emit self->totalChanged(); }, Qt::QueuedConnection);
    }
}

QString VirtualPaintItem::linkAt(qreal x, qreal y) const
{
    if (!m_model)
        return {};
    QVector<QPair<int, qreal>> tops;
    {
        QMutexLocker lk(&m_lineMutex);
        tops = m_lineTops;
    }
    // 落在哪一行：按本帧实际画出来的屏幕 y 线性找（可见行数很少）。
    int hitLine = -1;
    qreal lineTop = 0;
    for (const auto &pr : tops) {
        const qreal h = layout(pr.first).height;
        if (y >= pr.second && y < pr.second + h) {
            hitLine = pr.first;
            lineTop = pr.second;
            break;
        }
    }
    if (hitLine < 0)
        return {};
    const LineRecord rec = m_model->lineRecord(hitLine);
    const LineLayout ll = layout(hitLine);

    // 版心偏移：鼠标坐标先减掉 colX，再落到内容坐标系里命中。
    const qreal localX = x - m_colX;
    if (localX < 0)
        return {};

    if (rec.kind == LineToc) {
        const TocGeom g = tocGeom(hitLine, lineTop, ll, rec);
        if (y < g.entriesTop || y >= g.entriesTop + g.entriesH)
            return {};
        if (localX >= m_colWidth - g.padX + 2 - kTocBarHitPadL)      // 最右侧留给滚动条，不触发跳转
            return {};
        QMutexLocker lk(&m_tocMutex);
        const int loaded = m_tocEntries.size();
        if (loaded <= 0)
            return {};
        const qreal maxScroll = qMax<qreal>(0, loaded * g.rowH - g.entriesH);
        const qreal scrollY = qBound<qreal>(0, m_tocScroll.value(hitLine, 0), maxScroll);
        const int idx = int(qFloor((y - g.entriesTop + scrollY) / g.rowH));
        if (idx < 0 || idx >= loaded)
            return {};
        const int targetLine = m_tocEntries.at(idx).line;
        return QStringLiteral("litemark-line:%1").arg(targetLine);
    }

    if (rec.kind == LineTableHead || rec.kind == LineTableRow) {
        qreal cx = 0;
        for (int c = 0; c < ll.cellDocs.size(); ++c) {
            const qreal cw = c < ll.cellWidths.size() ? ll.cellWidths[c] : 0;
            if (localX >= cx && localX < cx + cw) {
                const auto &doc = ll.cellDocs[c];
                if (!doc)
                    return {};
                const qreal dh = doc->documentLayout()->documentSize().height();
                // 与 drawLine 同口径：竖直居中，但至少留出上内边距
                const qreal dy = y - (lineTop + qMax(cellPadY(), (ll.height - dh) / 2.0));
                const qreal dx = localX - (cx + cellPadX());
                if (dx < 0 || dy < 0)
                    return {};
                return doc->documentLayout()->anchorAt(QPointF(dx, dy));
            }
            cx += cw;
        }
        return {};
    }

    if (!ll.doc)
        return {};
    // 正文行的富文本文档从行顶往下 padT 处开始画（与 drawLine 同口径），
    // 引用块再叠一层 textDy（行距余量对半分，文字垂直居中）。
    const bool quote = rec.kind == LineQuote;
    const qreal padT = quote ? quotePadTop(rec.flags)
                             : ((rec.flags & FlagBlockFirst) ? 8 : 2);
    const qreal padL = ll.textX;
    const qreal dy = y - (lineTop + padT + ll.textDy);
    const qreal dx = localX - padL;
    if (dy < 0 || dx < 0)
        return {};
    return ll.doc->documentLayout()->anchorAt(QPointF(dx, dy));
}

void VirtualPaintItem::paint(QPainter *painter)
{
    if (m_frameDirty.load(std::memory_order_acquire)) renderFrame();
    auto frame = m_frame.load(std::memory_order_acquire);
    if (!frame || frame->isNull()) return;
    // 目标矩形必须用**帧自己的**逻辑尺寸（= 设备像素 / dpr），不能用 width()：
    // 分栏时 SplitView 给出的宽度是小数，帧宽是 ceil(width*dpr)，拿 width() 当目标
    // 就是一次 0.999× 的重采样 —— 整屏文字和表格线都被轻微模糊掉
    // （用户 2026-12-02 报"分栏里表格文字发虚、纯预览又清晰了"）。
    // 按帧尺寸 1:1 贴上去才是像素精确的，右侧最多多出不足 1 个设备像素被裁掉。
    const qreal fdpr = frame->devicePixelRatio() > 0 ? frame->devicePixelRatio() : 1.0;
    painter->drawImage(QRectF(0, 0, frame->width() / fdpr, frame->height() / fdpr), *frame,
                       QRectF(0, 0, frame->width(), frame->height()));
}

} // namespace LiteMark
