#pragma once

#include <QColor>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QPair>
#include <QRectF>
#include <QQuickPaintedItem>
#include <QTextDocument>
#include <QVariantMap>
#include <QVector>
#include <qqmlintegration.h>

#include <atomic>
#include <memory>

#include "AtomicSharedPtr.h"
#include "HeightLedger.h"
#include "MarkdownLineModel.h"

namespace LiteMark {

class MermaidDiagram;

// 高度表驱动的自绘虚拟化视图（预览侧）。
//
// 架构（CodeMirror6 / KDE Peruse 同款）：**几何权威是 C++ 高度表，渲染是视口纯投影**。
// 不再让 ListView 的异步估算驱动几何 —— 那是重叠 / 空白 / 半行 / 停住闪烁的根因。
// 每行高度由同一个 QTextDocument 同步量出并记入 HeightLedger；contentY 是本组件
// 自己的属性，夹在 [0, totalH-视口高]，与 ListView 的估算无关，故不会塌缩 / 重基准化。
// paint() 只画 [contentY, contentY+视口高] 内的行，高度与像素同源，不可能重叠。
class VirtualPaintItem : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(LiteMark::MarkdownLineModel *model READ model WRITE setModel NOTIFY modelChanged)
    Q_PROPERTY(qreal colWidth READ colWidth WRITE setColWidth NOTIFY colWidthChanged)
    // 版心在组件内的水平偏移（居中留白用）。只影响绘制与命中，不影响排版高度。
    Q_PROPERTY(qreal colX READ colX WRITE setColX NOTIFY colXChanged)
    Q_PROPERTY(qreal contentY READ contentY WRITE setContentY NOTIFY contentYChanged)
    Q_PROPERTY(qreal viewportH READ viewportH WRITE setViewportH NOTIFY viewportHChanged)
    Q_PROPERTY(int padTop READ padTop WRITE setPadTop NOTIFY padsChanged)
    Q_PROPERTY(int padBottom READ padBottom WRITE setPadBottom NOTIFY padsChanged)

    // 主题 / 字体（由 QML 注入，避免在 C++ 重复一套主题逻辑）
    Q_PROPERTY(QString previewFamily READ previewFamily WRITE setPreviewFamily NOTIFY themeChanged)
    Q_PROPERTY(QString editorFamily READ editorFamily WRITE setEditorFamily NOTIFY themeChanged)
    Q_PROPERTY(int baseSize READ baseSize WRITE setBaseSize NOTIFY themeChanged)
    // 正文行距倍数（1.0~2.4，默认 1.7）。代码块按它的 0.73 倍算（≈1.25），
    // 保持"正文松、代码紧"的相对关系。墨水屏上用户嫌行间太大，就靠这个调。
    Q_PROPERTY(qreal lineSpacing READ lineSpacing WRITE setLineSpacing NOTIFY lineSpacingChanged)
    Q_PROPERTY(QColor ink READ ink WRITE setInk NOTIFY themeChanged)
    Q_PROPERTY(QColor ink2 READ ink2 WRITE setInk2 NOTIFY themeChanged)
    Q_PROPERTY(QColor ink3 READ ink3 WRITE setInk3 NOTIFY themeChanged)
    Q_PROPERTY(QColor head READ head WRITE setHead NOTIFY themeChanged)
    Q_PROPERTY(QColor surf2 READ surf2 WRITE setSurf2 NOTIFY themeChanged)
    Q_PROPERTY(QColor line READ line WRITE setLine NOTIFY themeChanged)
    Q_PROPERTY(QColor paper READ paper WRITE setPaper NOTIFY themeChanged)
    // 强调色：目录（@[TOC]）的条目用它，和正文区分开。
    Q_PROPERTY(QColor accent READ accent WRITE setAccent NOTIFY themeChanged)

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(qreal totalHeight READ totalHeight NOTIFY totalChanged)
    Q_PROPERTY(qreal scrollMax READ scrollMax NOTIFY totalChanged)
    Q_PROPERTY(bool frozen READ frozen WRITE setFrozen NOTIFY frozenChanged)
    Q_PROPERTY(bool pinEnd READ pinEnd NOTIFY pinEndChanged)
    // 是否显示图片。由 QML 注入（不在渲染线程里读 AppSettings 单例）。
    Q_PROPERTY(bool showImages READ showImages WRITE setShowImages NOTIFY showImagesChanged)
    // 是否把 mermaid 围栏渲染成图表（与图片开关独立）。默认开启。
    Q_PROPERTY(bool showMermaid READ showMermaid WRITE setShowMermaid NOTIFY showMermaidChanged)

public:
    explicit VirtualPaintItem(QQuickItem *parent = nullptr);
    ~VirtualPaintItem() override;

    MarkdownLineModel *model() const { return m_model; }
    void setModel(MarkdownLineModel *m);
    qreal colWidth() const { return m_colWidth; }
    void setColWidth(qreal v);
    qreal colX() const { return m_colX; }
    void setColX(qreal v);
    qreal contentY() const;
    void setContentY(qreal v);
    // 钉底：视口底 = 文档末行底。位置由"末行"定义，不存绝对像素 ——
    // 总高是外推的、随实测会变，存下来的像素值必然过期（每次夹取/回写就是
    // "拖到底内容自己弹一下 / 文末输入中文往上弹"的根源）。
    bool pinEnd() const { return m_pinEnd; }
    Q_INVOKABLE void pinToEnd();
    Q_INVOKABLE void releaseEnd();
    qreal viewportH() const { return m_viewportH; }
    void setViewportH(qreal v);
    int padTop() const { return m_padTop; }
    void setPadTop(int v);
    int padBottom() const { return m_padBottom; }
    void setPadBottom(int v);

    QString previewFamily() const { return m_previewFamily; }
    void setPreviewFamily(const QString &v);
    QString editorFamily() const { return m_editorFamily; }
    void setEditorFamily(const QString &v);
    int baseSize() const { return m_baseSize; }
    void setBaseSize(int v);
    qreal lineSpacing() const { return m_lineSpacing; }
    void setLineSpacing(qreal v);
    QColor ink() const { return m_ink; }
    void setInk(const QColor &v);
    QColor ink2() const { return m_ink2; }
    void setInk2(const QColor &v);
    QColor ink3() const { return m_ink3; }
    void setInk3(const QColor &v);
    QColor head() const { return m_head; }
    void setHead(const QColor &v);
    QColor surf2() const { return m_surf2; }
    void setSurf2(const QColor &v);
    QColor line() const { return m_line; }
    void setLine(const QColor &v);
    QColor paper() const { return m_paper; }
    void setPaper(const QColor &v);
    QColor accent() const { return m_accent; }
    void setAccent(const QColor &v);

    int count() const;
    qreal totalHeight() const { return m_ledger.total(); }
    qreal scrollMax() const { return qMax<qreal>(0, m_ledger.total() - m_viewportH); }
    bool frozen() const { return m_ledger.frozen(); }
    void setFrozen(bool v);
    bool showImages() const { return m_showImages; }
    void setShowImages(bool v);
    bool showMermaid() const { return m_showMermaid; }
    void setShowMermaid(bool v);
    // 重新排版所有 mermaid 围栏相关行（图片 / 图表显示开关切换时用）。
    void relayoutMermaidFences();
    // 视口顶端实际的像素位置：钉底时恒为 scrollMax（= 末行贴底），否则是 m_contentY。
    Q_INVOKABLE qreal viewY() const { return m_pinEnd ? scrollMax() : m_contentY; }

    // 行号 ⇄ 像素（记账坐标系，含 padTop）。小数行号支持。
    Q_INVOKABLE qreal yOfRow(qreal l) const { return m_ledger.yOfRow(l); }
    Q_INVOKABLE qreal rowAtY(qreal y) const { return m_ledger.rowAtY(y); }
    // 行高预置（打开文档 / 改版心 / 字体 / 显示开关后调用，合并到下一轮事件循环执行）：
    // 小文档整篇先量一遍行高，大文档只预置确定高度与重块行。否则整篇按统一估值，
    // 滚到哪量到哪、总高和行坐标边滚边变，拖滚动条时内容会一跳一跳。
    Q_INVOKABLE void requestPreseed();
    Q_INVOKABLE void snapshot() { m_ledger.snapshot(); }
    Q_INVOKABLE void reset() { m_ledger.reset(); clearLayoutCache(); invalidateFrame(); }
    Q_INVOKABLE qreal measuredAvg() const { return m_ledger.measuredAvg(); }
    Q_INVOKABLE int measuredCount() const { return m_ledger.measuredCount(); }
    Q_INVOKABLE qreal reportedH(int i) const { return m_ledger.reportedH(i); }
    Q_INVOKABLE qreal rowHeight(int i) const { return layout(i).height; }
    // 自检/调试用：某行图片的排版矩形（相对版心左上角），用于验证多图换行与 <p align> 对齐。
    Q_INVOKABLE QVariantList imageRects(int i) const;
    // 这一行在**当前 contentY 下**的组件内 y（与 renderFrame 同一套排布现算，
    // 不读上一帧）；没画到也不会返回 -1。
    Q_INVOKABLE qreal rowTop(int line) const;
    // 组件内 y 落在哪一行（同样无状态）。
    Q_INVOKABLE int lineAtY(qreal y) const;
    // 诊断用：上一帧**真正画出来**的行里，组件内 y 落在哪一行（没画到返回 -1）。
    Q_INVOKABLE int paintedRowAt(qreal y) const;
    // 行内视觉行 y 偏移（相对行顶，不含 linePadTop）。软换行的行会折成几段。
    Q_INVOKABLE qreal caretYInLine(int line, int pos) const;
    // 最后一个有高度的行（末尾贴底用）
    Q_INVOKABLE int lastNonZeroRow() const;

    // 预览内 @[TOC] 目录块滚动（鼠标滚轮落在目录块上时由 SelfDrawnView 调用）。
    // 返回 true 表示滚轮已被目录块消费，不再滚动整页预览。
    Q_INVOKABLE bool scrollTocAt(qreal x, qreal y, qreal dy);
    // 预览 @[TOC] 目录块触摸/拖动交互（坐标为本组件内坐标，含 colX 偏移）：
    // 0 = 不在目录块，1 = 目录条目区，2 = 目录内部滚动条。
    Q_INVOKABLE int tocHitAt(qreal x, qreal y) const;
    Q_INVOKABLE bool tocContentPress(qreal x, qreal y);
    Q_INVOKABLE bool tocScrollBarPress(qreal x, qreal y, bool jumpOnTrack);
    Q_INVOKABLE bool tocDragMove(qreal x, qreal y);
    Q_INVOKABLE void tocDragRelease();

    // 命中链接（预览点击 / hover 手形用）。坐标是**本组件内**的坐标
    // （已含滚动位移，调用方直接传 mouse.x/mouse.y）。返回空串表示没命中。
    Q_INVOKABLE QString linkAt(qreal x, qreal y) const;

    // ---- 折叠箭头（预览区也能折 / 展代码块） ----
    // 鼠标落在某个折叠箭头上时返回 { line, x, y, w, h }（组件坐标）；否则空 map。
    // QML 用它做手形光标、点击命中与悬停高亮。
    Q_INVOKABLE QVariantMap foldBoxAt(qreal x, qreal y) const;
    Q_INVOKABLE void toggleFoldAt(int line);

    // ---- 文字选择（预览里能选中、能复制） ----
    // 鼠标 (x, y) 落在哪一行的第几个字符（行内富文本文档的字符位置）；
    // 不在任何行返回 { line:-1, pos:0 }。
    Q_INVOKABLE QVariantMap posAt(qreal x, qreal y) const;
    // ---- 纯预览就地编辑：只暴露可编辑行的富文本 / 几何，文字仍由 QML TextEdit 输入 ----
    Q_INVOKABLE QVariantMap lineEditInfo(int line) const;
    // 把 TextEdit.getFormattedText() 的 HTML 片段转回行内 Markdown（不依赖 Qt 的 toMarkdown，Qt5 也可用）。
    Q_INVOKABLE QString richHtmlToMarkdown(const QString &html, int baseWeight) const;
    Q_PROPERTY(int editingLine READ editingLine WRITE setEditingLine NOTIFY editingLineChanged)
    int editingLine() const { return m_editingLine; }
    void setEditingLine(int line);
    // 双击 / 长按选词（预览里的双击、三击以前是空动作）。
    Q_INVOKABLE void selectWordAt(int line, int pos);
    Q_INVOKABLE void selectLineAt(int line);
    // 选区按 (行, 行内字符位置) 存 —— 预览复制的是**渲染出来的文字**（不含
    // Markdown 标记），所以坐标必须落在富文本文档里，而不是源码偏移上。
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    // 当前选区的两个端点（供触摸长按记住词的固定两端；行内选区按端点排序）。
    Q_PROPERTY(int selLine0 READ selLine0 NOTIFY selectionChanged)
    Q_PROPERTY(int selPos0 READ selPos0 NOTIFY selectionChanged)
    Q_PROPERTY(int selLine1 READ selLine1 NOTIFY selectionChanged)
    Q_PROPERTY(int selPos1 READ selPos1 NOTIFY selectionChanged)
    int selLine0() const { return m_selLine0; }
    int selPos0() const { return m_selPos0; }
    int selLine1() const { return m_selLine1; }
    int selPos1() const { return m_selPos1; }
    Q_INVOKABLE void setSelection(int line0, int pos0, int line1, int pos1);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE QString selectedText() const;
    // 选区字符数上界：不拼整段文本，供复制硬闸门在 copySelection 之前判断。
    Q_INVOKABLE int selectionCharCount() const;
    Q_INVOKABLE bool copySelection();
    Q_INVOKABLE void selectAllText();
    bool hasSelection() const
    {
        return m_selLine0 >= 0 && (m_selLine0 != m_selLine1 || m_selPos0 != m_selPos1);
    }

    // ---- 查找高亮（预览侧） ----
    // 预览画的是**渲染后的文字**（Markdown 标记已经被去掉），源码偏移搬过来会错位，
    // 所以这里按"要找的词"直接在每行的渲染文本里搜：命中全画淡底，当前那一处
    // （行号 + 该行里第几个命中）加浓。行号 / 序号由 FindBar 从源码数出来传进来。
    Q_PROPERTY(int findCurrentLine READ findCurrentLine NOTIFY findMarkChanged)
    Q_PROPERTY(int findCurrentNth READ findCurrentNth NOTIFY findMarkChanged)
    Q_INVOKABLE void setFindMark(const QString &needle, bool caseSensitive, bool wholeWord,
                                 int line, int nth);
    Q_INVOKABLE void clearFindMark();
    int findCurrentLine() const { return m_findLine; }
    int findCurrentNth() const { return m_findNth; }

    void paint(QPainter *painter) override;

signals:
    void selectionChanged();
    void findMarkChanged();
    void modelChanged();
    void colWidthChanged();
    void colXChanged();
    void contentYChanged();
    void viewportHChanged();
    void padsChanged();
    void themeChanged();
    void lineSpacingChanged();
    void countChanged();
    void totalChanged();
    void frozenChanged();
    void pinEndChanged();
    void showImagesChanged();
    void showMermaidChanged();
    void editingLineChanged();

private:
    struct LineLayout {
        qreal height = 0;
        std::shared_ptr<QTextDocument> doc;   // 富文本/代码（单源）
        quint64 sig = 0;                      // 宽度+字体+内容 签名
        // 表格行：逐格富文本文档 + 该格像素宽（列宽由 tableWeights 估算）。
        // 缓存在这里而不是每次绘制现建，既省重排，也让 linkAt 能对格子里的链接命中。
        QVector<std::shared_ptr<QTextDocument>> cellDocs;
        QVector<qreal> cellWidths;
        // 列表行：正文左偏移（缩进 + 标记槽）、标记画在哪、标记文字 / 复选框状态。
        qreal textX = 0;
        // 正文往下让的距离：引用块把 1.7 倍行高甩在末行下面的那段余量对半分，
        // 文字才在底色带里垂直居中（绘制 / 命中同口径）。
        qreal textDy = 0;
        qreal markerX = 0;
        qreal markerW = 0;
        QString markerText;
        bool task = false;
        bool taskDone = false;
        // 图片行：一行可能有多张图（如 HTML 里并排两个 <img width="49%">）。
        // 图片本身不缓存 —— 动图每帧都变，绘制时现取当前帧。
        struct ImagePart {
            QUrl url;
            qreal width = 0;
            qreal height = 0;
            // 相对图片块左上角的排版位置（多行按宽度流式换行后每张图各自坐标）。
            qreal x = 0;
            qreal y = 0;
            QString alt;
        };
        QVector<ImagePart> images;
        qreal imgTotalW = 0;
        int imageAlign = 0;     // 0=左 1=中 2=右（每行都按它对齐）
        // mermaid 围栏首行：原生解析 + 绘制的图表（为空表示按普通代码块处理）
        std::shared_ptr<const MermaidDiagram> diagram;
    };
    // 按值返回：调用方拿到的是自己的 shared_ptr 副本，不会在另一个线程清缓存时
    // 拿着悬空引用。和 EditorCanvasItem 同一套加锁双检模式。
    LineLayout layout(int line) const;
    void clearLayoutCache() const;
    void preseedHeights();
    quint64 signature(int line) const;
    void invalidateFrame();
    void renderFrame() const;
    void drawLine(QPainter &p, int line, qreal y) const;
    // 预览选区的文字口径：这一行渲染出来的文字（表格行 = 各格用 \t 连起来，
    // 普通行 = 富文本文档的纯文本）。选中 / 复制 / 高亮三处共用。
    QString lineSelectText(int line) const;
    // 选区落在这一行的区间（行内合成坐标）；没交集返回 false。
    bool selectionRangeInLine(int line, int *a, int *b) const;
    // 查找命中落在这一行的所有区间（行内合成坐标，按出现顺序）。
    // 表格行按"各格用 \t 连起来"的合成坐标给，和选区同一套口径。
    void findRangesInLine(int line, QVector<QPair<int, int>> *out) const;
    // 表格行各格在合成坐标里的起点（长度 = 格数 + 1，末项是总长）。
    QVector<int> cellStarts(const LineLayout &ll) const;
    // 折叠箭头画在哪（组件坐标，不含 colX）。不可折叠返回空 QRectF。
    QRectF foldArrowRect(int line, qreal y) const;
    qreal linePadTop(const LineRecord &rec) const;
    // 表格格子的内边距 / 最小行高：全部按正文字号推出来，不写死。
    // 原来 padX/padY 固定 7、最小行高固定 24 —— 正文字号调到 10 附近时，
    // 表格每行比正文行还高一大截、"表格显示不了几个字"（用户 2026-12-10 报）。
    qreal cellPadX() const { return qBound(4.0, m_baseSize * 0.5, 10.0); }
    qreal cellPadY() const { return qBound(3.0, m_baseSize * 0.35, 7.0); }
    qreal tableMinRowH() const { return qMax(14.0, m_baseSize * 1.35); }
    // 代码块行距：跟着正文走但更紧（1.7 → 1.24），上下都有夹，免得极端值把代码压扁。
    qreal codeLineSpacing() const { return qBound(1.05, m_lineSpacing * 0.73, 1.75); }
    // 钉底排布（末行贴视口底）：与 renderFrame 的 wasAtEnd 同一判据。
    bool endMode() const { return m_pinEnd && m_ledger.total() > m_viewportH + 1; }
    qreal heightForKind(int line) const;   // 表格/分隔线/围栏等固定高
    // 这一行空行是不是夹在两个代码块中间（是则预览里给它留一道缝，
    // 否则两段代码的底色会贴在一起）。
    bool blankSeparatesCode(int line) const;
    // ---- mermaid 围栏（原生解析 + 绘制） ----
    // 该行是可用 mermaid 图表的开围栏行（```mermaid、未折叠、显示图片开启）。
    bool mermaidFenceActive(int openLine) const;
    // 取开围栏行对应图表的解析/排版结果；失败或不可用返回空。
    std::shared_ptr<const MermaidDiagram> mermaidDiagramFor(int openLine) const;
    // 该行是 mermaid 图块里的正文/闭围栏行：预览侧不占高度（行号仍对齐）。
    bool mermaidLineHidden(int line) const;
    // 有序列表项的序号：同一串有序兄弟里它是第几个（作者写 1. 2. 3. 就按 1 2 3 画）。
    int listOrdinal(int line) const;
    // ---- 预览 @[TOC] 目录块：与侧栏共用 TocListModel（懒加载快照） ----
    struct TocSnapEntry {
        int level = 1;
        int line = 0;
        QString title;
    };
    struct TocGeom {
        QString title;
        int total = 0;
        int loaded = 0;
        int viewRows = 0;
        qreal rowH = 24;
        qreal titleH = 0;
        qreal padX = 12;
        qreal padY = 8;
        qreal boxTop = 0;
        qreal boxH = 0;
        qreal entriesTop = 0;
        qreal entriesH = 0;
        qreal scrollY = 0;
        qreal maxScroll = 0;
        bool scrollable = false;
    };
    qreal tocRowHeight() const;
    qreal tocTitleHeight(const QString &title) const;
    qreal tocPadY() const;
    TocGeom tocGeom(int line, qreal lineTop, const LineLayout &ll,
                    const LineRecord &rec) const;
    bool tocBlockAt(qreal x, qreal y, int *line, TocGeom *g, qreal *localX) const;
    void drawTocBlock(QPainter &p, int line, qreal y, const LineLayout &ll,
                      const LineRecord &rec) const;
    void syncTocModel();
    void onTocRowsInserted(int first, int last);
    void requestTocPage(bool first) const;
    void connectModel();

    MarkdownLineModel *m_model = nullptr;
    class TocListModel *m_tocModel = nullptr;
    mutable QMutex m_tocMutex;
    QVector<TocSnapEntry> m_tocEntries;
    QHash<int, qreal> m_tocScroll;
    // 目录块内部拖动状态（仅 GUI 线程）：1=条目区拖动，2=内部滚动条拖动。
    int m_tocDragMode = 0;
    int m_tocDragLine = -1;
    qreal m_tocDragStartY = 0;
    qreal m_tocDragStartScroll = 0;
    qreal m_tocDragGrabOffset = 0;
    mutable std::atomic<bool> m_tocLoadQueued{ false };
    // 懒加载提示：触发加载后短时间内在目录块底部画"正在加载更多…"，
    // 提示滚动条位置变化是因为还有下一页，而不是滚不到底。
    mutable std::atomic<qint64> m_tocLoadHintUntil{ 0 };
    QMetaObject::Connection m_connTocIns, m_connTocReset, m_connTocGone;
    qreal m_colWidth = 0;
    qreal m_colX = 0;
    qreal m_contentY = 0;
    qreal m_viewportH = 0;
    int m_padTop = 0;
    int m_padBottom = 0;

    QString m_previewFamily;
    QString m_editorFamily;
    int m_baseSize = 16;
    qreal m_lineSpacing = 1.7;
    QColor m_ink{ 0x1f, 0x23, 0x28 };
    QColor m_ink2{ 0x57, 0x60, 0x6a };
    QColor m_ink3{ 0x8b, 0x94, 0x9e };
    QColor m_head{ 0x11, 0x14, 0x18 };
    QColor m_surf2{ 0xf9, 0xf7, 0xf2 };
    QColor m_line{ 0xd9, 0xd5, 0xcc };
    QColor m_paper{ 0xff, 0xff, 0xff };
    QColor m_accent{ 0x8b, 0x5c, 0x8a };

    mutable HeightLedger m_ledger;
    mutable QMutex m_cacheMutex;
    mutable QHash<int, LineLayout> m_cache;
    // mermaid 图表缓存：key = 源码 + 字体 + 字号 + 版心宽
    mutable QHash<QString, std::shared_ptr<const MermaidDiagram>> m_mermaidCache;
    // 开围栏行号 → 图表结果：layout() 对块内每个隐藏行都会查询一次，
    // 没有这层缓存时每行都要重拼整段源码再算哈希（大图块 O(n²)）。
    mutable QHash<int, std::shared_ptr<const MermaidDiagram>> m_mermaidLineCache;
    mutable std::atomic<bool> m_frameDirty{ true };
    mutable AtomicSharedPtr<const QImage> m_frame;
    // 帧缓冲复用（理由见 EditorCanvasItem::frameBuffer）：预览侧一帧要画整屏富文本，
    // 再叠上每帧新建一张 11 MB 的 QImage，滚动就变成"分配 + 清零 + 上传"三份开销。
    std::shared_ptr<QImage> frameBuffer(int w, int h, qreal dpr) const;
    mutable std::shared_ptr<QImage> m_buf[2];
    mutable int m_bufIdx = 0;
    // 本帧每行画在组件里的屏幕 y（未扣 contentY，直接是 renderFrame 里的 y）。
    // linkAt 拿它把鼠标坐标换算回"行内坐标"，再交给 QTextDocument 的 anchorAt 命中。
    // paint() 在渲染线程写、GUI 线程的命中测试读，所以 m_lineTops 必须加锁。
    mutable QVector<QPair<int, qreal>> m_lineTops;
    mutable QMutex m_lineMutex;
    // 预览里的文字选区：按 (行, 行内字符位置) 存，端点用"文档位置"比较
    int m_selLine0 = -1, m_selPos0 = 0;
    int m_selLine1 = -1, m_selPos1 = 0;
    QMetaObject::Connection m_connCount, m_connText, m_connLines, m_connReset, m_connData;
    // 查找高亮：按词搜渲染文本；当前那一处 = (行号, 该行里第几个命中)
    QString m_findNeedle;
    bool m_findCase = false;
    // 纯预览正在编辑的行：绘制时跳过该行正文（由 QML 的 TextEdit 叠在上面），其余背景保留。
    int m_editingLine = -1;
    bool m_findWord = false;
    int m_findLine = -1;
    int m_findNth = -1;
    // 钉底意图：scrollToEnd / 联动推到末行时置真；总高随实测增长时把 contentY
    // 跟到新上限；用户向上滚（setContentY 收到更小的值）时清掉。
    bool m_pinEnd = false;
    // 高度账本变化通知合并（report 可能来自渲染线程，且持锁发 changed）：
    // 排队到 GUI 线程合并成一次 totalChanged，不能直发。
    std::atomic<bool> m_ledgerNotifyQueued{ false };
    void scheduleLedgerNotify();
    bool m_preseedQueued = false;
    bool m_showImages = true;
    bool m_showMermaid = true;
};

} // namespace LiteMark