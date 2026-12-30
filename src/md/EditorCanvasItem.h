#pragma once

#include <QColor>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QPair>
#include <QQuickPaintedItem>
#include <QTextDocument>
#include <QVariant>
#include <qqmlintegration.h>

#include <atomic>
#include <memory>

#include "AtomicSharedPtr.h"
#include "HeightLedger.h"
#include "MarkdownLineModel.h"

namespace LiteMark {

// 编辑栏的自绘画布（替代 ListView + 每行一个 TextEdit）。
//
// 设计：**只画视口内的行，绘制和量高是同一个 QTextDocument**，所以
// "量出来两行、只画一行"这种错位不可能发生；视口内的行从起始偏移开始
// 按实测高度连续往下排，行与行之间既不会重叠、也不会空出一截。
// 屏幕外的行用高度表的外推值，只影响滚动条滑块位置，不影响画面。
//
// 编辑：画布不自己实现输入法。QML 侧在光标所在行上浮一个**唯一**的
// TextEdit 负责输入（IME / 光标 / 按键都交给 Qt），其余行全是画出来的。
class EditorCanvasItem : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(LiteMark::MarkdownLineModel *model READ model WRITE setModel NOTIFY modelChanged)
    Q_PROPERTY(qreal colWidth READ colWidth WRITE setColWidth NOTIFY colWidthChanged)
    Q_PROPERTY(qreal contentY READ contentY WRITE setContentY NOTIFY contentYChanged)
    // 钉底：视口底 = 文档末行底。位置由"末行"定义，不存绝对像素 ——
    // 总高是外推的、随实测会变，存下来的像素值必然过期（每次夹取/回写就是
    // "拖到底内容自己弹一下、文末输入中文往上弹"的根源）。钉底期间 contentY
    // 的读数恒等于 scrollMax，但**不写回成员**，绘制走"从末行往上排"。
    Q_PROPERTY(bool pinEnd READ pinEnd NOTIFY pinEndChanged)
    Q_PROPERTY(qreal viewportH READ viewportH WRITE setViewportH NOTIFY viewportHChanged)
    Q_PROPERTY(int padTop READ padTop WRITE setPadTop NOTIFY padsChanged)
    Q_PROPERTY(int padBottom READ padBottom WRITE setPadBottom NOTIFY padsChanged)
    Q_PROPERTY(int gutter READ gutter WRITE setGutter NOTIFY gutterChanged)
    // 页面排版（编辑 / 预览共用一组设置）：左右页边距 + 行距
    Q_PROPERTY(int sideMargin READ sideMargin WRITE setSideMargin NOTIFY sideMarginChanged)
    Q_PROPERTY(qreal lineSpacing READ lineSpacing WRITE setLineSpacing NOTIFY lineSpacingChanged)

    Q_PROPERTY(QString family READ family WRITE setFamily NOTIFY themeChanged)
    Q_PROPERTY(int pixelSize READ pixelSize WRITE setPixelSize NOTIFY themeChanged)
    Q_PROPERTY(QColor ink READ ink WRITE setInk NOTIFY themeChanged)
    Q_PROPERTY(QColor muted READ muted WRITE setMuted NOTIFY themeChanged)
    Q_PROPERTY(QColor surf2 READ surf2 WRITE setSurf2 NOTIFY themeChanged)
    Q_PROPERTY(QColor surface READ surface WRITE setSurface NOTIFY themeChanged)
    Q_PROPERTY(QColor quoteBg READ quoteBg WRITE setQuoteBg NOTIFY themeChanged)
    Q_PROPERTY(QColor lineColor READ lineColor WRITE setLineColor NOTIFY themeChanged)
    Q_PROPERTY(QColor accent READ accent WRITE setAccent NOTIFY themeChanged)
    Q_PROPERTY(QColor caretColor READ caretColor WRITE setCaretColor NOTIFY themeChanged)

    // 光标 / 选区（行内字符下标；由 QML 的 EditorState 驱动）
    Q_PROPERTY(int caretLine READ caretLine WRITE setCaretLine NOTIFY caretChanged)
    Q_PROPERTY(int caretOffset READ caretOffset WRITE setCaretOffset NOTIFY caretChanged)
    Q_PROPERTY(int selStartLine READ selStartLine WRITE setSelStartLine NOTIFY selectionChanged)
    Q_PROPERTY(int selStartOffset READ selStartOffset WRITE setSelStartOffset NOTIFY selectionChanged)
    Q_PROPERTY(int selEndLine READ selEndLine WRITE setSelEndLine NOTIFY selectionChanged)
    Q_PROPERTY(int selEndOffset READ selEndOffset WRITE setSelEndOffset NOTIFY selectionChanged)
    Q_PROPERTY(bool caretOn READ caretOn WRITE setCaretOn NOTIFY caretChanged)
    // 查找命中（绝对字符偏移）：底纹单独一层，比选区更实、还带描边。
    Q_PROPERTY(int findStart READ findStart WRITE setFindStart NOTIFY findChanged)
    Q_PROPERTY(int findLength READ findLength WRITE setFindLength NOTIFY findChanged)

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(qreal totalHeight READ totalHeight NOTIFY totalChanged)
    Q_PROPERTY(qreal scrollMax READ scrollMax NOTIFY totalChanged)
    // 正在由那个唯一 TextEdit 编辑的行：画布只画底色不画文字，免得同一行画两遍
    Q_PROPERTY(int hiddenLine READ hiddenLine WRITE setHiddenLine NOTIFY hiddenLineChanged)
    // 输入法预编辑串：由画布直接画进当前行，不再让内联 TextEdit 接管整行绘制。
    // QQuickTextEdit 的字形相对 QTextDocument 有 2px 左右的纵向差，组合时整行会
    // "往上一跳、提交又落回来"；统一在画布这一份排版上画，位置就完全不动。
    Q_PROPERTY(int composingLine READ composingLine WRITE setComposingLine NOTIFY composingChanged)
    Q_PROPERTY(int composingOffset READ composingOffset WRITE setComposingOffset NOTIFY composingChanged)
    Q_PROPERTY(QString composingText READ composingText WRITE setComposingText NOTIFY composingChanged)
    // 最近一帧真正画出来的行数（只为自检确认"画布确实出过内容"，不参与布局）
    Q_PROPERTY(int paintedLines READ paintedLines NOTIFY paintedLinesChanged)
    // 每一帧自增。内联 TextEdit 的 y 绑定读它：画布贴底/重新量高会改变行的屏幕位置，
    // 只靠 totalChanged 刷新不够（帧不动位置也会动）。
    Q_PROPERTY(int frameNo READ frameNo NOTIFY frameNoChanged)

public:
    explicit EditorCanvasItem(QQuickItem *parent = nullptr);
    ~EditorCanvasItem() override;

    MarkdownLineModel *model() const { return m_model; }
    void setModel(MarkdownLineModel *m);
    qreal colWidth() const { return m_colWidth; }
    void setColWidth(qreal v);
    qreal contentY() const;
    void setContentY(qreal v);
    bool pinEnd() const { return m_pinEnd; }
    // 钉到末尾 / 解除钉底（用户向上滚时由 setContentY 自动解除）
    Q_INVOKABLE void pinToEnd();
    Q_INVOKABLE void releaseEnd();
    qreal viewportH() const { return m_viewportH; }
    void setViewportH(qreal v);
    int padTop() const { return m_padTop; }
    void setPadTop(int v);
    int padBottom() const { return m_padBottom; }
    void setPadBottom(int v);
    int gutter() const { return m_gutter; }
    void setGutter(int v);
    int sideMargin() const { return m_sideMargin; }
    void setSideMargin(int v);
    qreal lineSpacing() const { return m_lineSpacing; }
    void setLineSpacing(qreal v);

    QString family() const { return m_family; }
    void setFamily(const QString &v);
    int pixelSize() const { return m_pixelSize; }
    void setPixelSize(int v);
    QColor ink() const { return m_ink; }
    void setInk(const QColor &v);
    QColor muted() const { return m_muted; }
    void setMuted(const QColor &v);
    QColor surf2() const { return m_surf2; }
    void setSurf2(const QColor &v);
    QColor surface() const { return m_surface; }
    void setSurface(const QColor &v);
    QColor quoteBg() const { return m_quoteBg; }
    void setQuoteBg(const QColor &v);
    QColor lineColor() const { return m_lineColor; }
    void setLineColor(const QColor &v);
    QColor accent() const { return m_accent; }
    void setAccent(const QColor &v);
    QColor caretColor() const { return m_caretColor; }
    void setCaretColor(const QColor &v);

    int caretLine() const { return m_caretLine; }
    void setCaretLine(int v);
    int caretOffset() const { return m_caretOffset; }
    void setCaretOffset(int v);
    int selStartLine() const { return m_selStartLine; }
    void setSelStartLine(int v);
    int selStartOffset() const { return m_selStartOffset; }
    void setSelStartOffset(int v);
    int selEndLine() const { return m_selEndLine; }
    void setSelEndLine(int v);
    int selEndOffset() const { return m_selEndOffset; }
    void setSelEndOffset(int v);
    bool caretOn() const { return m_caretOn; }
    void setCaretOn(bool v);
    int findStart() const { return m_findStart; }
    void setFindStart(int v);
    int findLength() const { return m_findLength; }
    void setFindLength(int v);
    int hiddenLine() const { return m_hiddenLine; }
    void setHiddenLine(int v);
    int composingLine() const { return m_composingLine; }
    void setComposingLine(int v);
    int composingOffset() const { return m_composingOffset; }
    void setComposingOffset(int v);
    QString composingText() const { return m_composingText; }
    void setComposingText(const QString &v);

    int count() const;
    qreal totalHeight() const { return m_ledger.total(); }
    qreal scrollMax() const { return qMax<qreal>(0, m_ledger.total() - m_viewportH); }
    // 钉底时"视口顶端"应该是的像素位置 = scrollMax；否则是夹到活账上限的 m_contentY。
    // **必须夹取**：总高是外推的，量到更多行后会缩，m_contentY 可能停在旧上限之上；
    // 绘制走 viewYFor（已夹），命中/滑块若用未夹的原始值就会整体错开（实测差 1~2 行）。
    Q_INVOKABLE qreal viewY() const { return viewYFor(m_ledger.total()); }
    int paintedLines() const { return m_paintedLines.load(std::memory_order_relaxed); }
    int frameNo() const { return m_frameNo; }

    Q_INVOKABLE qreal yOfRow(qreal l) const { return m_ledger.yOfRow(l); }
    Q_INVOKABLE qreal rowAtY(qreal y) const { return m_ledger.rowAtY(y); }
    // 某一行在**当前这一帧**画布上的 y（已经扣掉滚动、也覆盖贴底分支）。
    // 内联 TextEdit / 鼠标落点必须用它，不能用 yOfRow - contentY：贴底时两者会差一截，
    // 编辑器就会落在画布另一行的位置上（"点哪行哪行下沉、和下一行叠在一起"）。
    Q_INVOKABLE qreal rowTop(int line) const;
    // 诊断用：上一帧**真正画出来**的行里，组件内 y 落在哪一行（没画到返回 -1）。
    // 与 rowTop / lineAtY（现算、无状态）相对 —— 探针拿它当"屏幕真相"。
    Q_INVOKABLE int paintedRowAt(qreal y) const;
    Q_INVOKABLE bool endMode() const;
    Q_INVOKABLE void snapshot() { m_ledger.snapshot(); }
    Q_INVOKABLE void reset() { m_ledger.reset(); clearLayoutCache(); m_pinEnd = false; invalidate(); }
    Q_INVOKABLE qreal measuredAvg() const { return m_ledger.measuredAvg(); }
    Q_INVOKABLE int measuredCount() const { return m_ledger.measuredCount(); }
    Q_INVOKABLE qreal rowHeight(int i) const { return layout(i).height; }
    Q_INVOKABLE int lastNonZeroRow() const;

    // 视口命中：给定画布坐标，返回行号与行内字符下标
    Q_INVOKABLE int lineAtY(qreal y) const;
    // nearest=false（点击）：落在字符**左边缘**，点哪个字就落在哪个字前面 ——
    //   空格只有 4~6px，用"离哪边近算哪边"会把右半格判到空格之后，屏幕上空格是
    //   空的，光标看起来就"跳到下一个字前面"。
    // nearest=true（拖选）：离哪边近算哪边，选区的末端必须跟着指针，不能慢一格。
    Q_INVOKABLE int offsetAt(int line, qreal x, qreal yInLine, bool nearest) const;
    // 上下键按**视觉行**移动（软换行的一段也算一行）：返回 {line, offset}。
    // dir=-1 上、+1 下；已经到文档首/尾时 line=-1 表示不动。
    Q_INVOKABLE QVariantMap verticalMoveTarget(int line, int offset, int dir) const;
    // 一次搞定"哪一行 + 哪一段视觉行 + 行内第几个字符"，三者用**同一个几何来源**。
    // 分开调 lineAtY（高度表）+ rowTop（上一帧画出来的位置）在滚动 / 自动滚的
    // 间隙里会错开，yInLine 落到别的视觉行上，拖选就跟着乱跳。
    // 返回 {line, visualLine, pos, abs, lineTop}；line=-1 表示没命中。
    Q_INVOKABLE QVariantMap posAt(qreal x, qreal y) const;
    Q_INVOKABLE QVariantMap hitAt(qreal x, qreal y, bool nearest) const;
    // 拖选命中（活动端）：按锚点 (anchorLine, anchorOffset) 相对指针的位置分方向取落点。
    //  · 指针在锚点右边（向右拖）：离哪边近算哪边（BetweenCharacters），跟手、不慢一格；
    //  · 指针在锚点左边（向左拖）：取指针所在字符的左边界（CursorOnCharacter）。
    //    否则指针压在某个字右半格时端点会落到该字后面，选区从下一个字开始画，
    //    光标左侧那个字看起来被漏掉（2026-12-21 用户反馈）。
    Q_INVOKABLE QVariantMap dragHitAt(qreal x, qreal y, int anchorLine, int anchorOffset) const;
    // 一次点击的完整选区语义：clickCount 1 = 落点，2 = 选词，3 = 选整行。
    // 词 / 行边界交给文本引擎（QTextCursor::WordUnderCursor → QTextBoundaryFinder），
    // 不再让 QML 把内联 TextEdit 挪过去 selectWord() 再读回来 —— 那等于把"判词"
    // 藏在只装一行的 UI 控件里，落点、边界、选区三个口径永远对不齐。
    // 返回 {line, offset, anchorLine, anchorOffset, cursorLine, cursorOffset, abs}。
    // 词边界为空（点在行尾空白）时退回落点，不产生空选区。
    Q_INVOKABLE QVariantMap selectionInLine(int line, int offset, int clickCount) const;
    // = hitAt(x,y) + selectionInLine：鼠标点击走这一个入口
    Q_INVOKABLE QVariantMap selectionAt(qreal x, qreal y, int clickCount) const;
    // 光标在行内的 x 位置（像素，相对正文起点）；就是 offsetX 的别名
    Q_INVOKABLE qreal caretX(int line, int offset) const { return offsetX(line, offset); }
    // 光标在该行内的**视觉行** y 偏移（相对行顶，未含 kRowPadTop）。软换行的行会折成
    // 多段，offset 落在第几段，这个值就是那一段的 y。自检用它验证光标画在正确视觉行上
    // （点折行的下一段后光标不能跳回上一段）。
    Q_INVOKABLE qreal caretYInLine(int line, int offset) const;
    // 行内某段文本的水平范围（选区画框用）
    Q_INVOKABLE qreal offsetX(int line, int offset) const;

    // 折叠：该行是不是可折叠块的首行（是则返回块末行，否则 -1）；该块是否已折起
    Q_INVOKABLE QVariant foldEndLine(int line) const;
    Q_INVOKABLE bool lineCollapsed(int line) const;
    // 行号槽宽度（点击行号选行 / 折叠箭头的命中区都用它）
    // 系统双击间隔（毫秒）。QML 侧自己数连击要用它，别在 QML 里写死 400 ——
    // 用户在系统设置里调过双击速度时，硬编码就会"双击变两个单击"。
    Q_INVOKABLE int doubleClickInterval() const;

    void paint(QPainter *painter) override;

signals:
    void modelChanged();
    void colWidthChanged();
    void contentYChanged();
    void viewportHChanged();
    void padsChanged();
    void gutterChanged();
    void sideMarginChanged();
    void lineSpacingChanged();
    void themeChanged();
    void caretChanged();
    void selectionChanged();
    void findChanged();
    void countChanged();
    void totalChanged();
    void pinEndChanged();
    void paintedLinesChanged();
    void frameNoChanged();
    void hiddenLineChanged();
    void composingChanged();

private:
    struct LineLayout {
        qreal height = 0;
        std::shared_ptr<QTextDocument> doc;
        quint64 sig = 0;
    };
    // 命中的内部结果：行 + 视觉行 + 行内下标（QML 那边的 QVariantMap 由它组装）
    struct Hit {
        int line = -1;
        int visualLine = -1;
        int offset = 0;
        qreal lineTop = 0;
    };
    Hit hitAtImpl(qreal x, qreal y, bool nearest) const;
    int offsetInLine(int line, qreal x, qreal yInLine, bool nearest, int *visualLine) const;
    QVariantMap hitMap(const Hit &h) const;
    // 这个 (行, 下标) 是不是"最近一次点击"的落点：是则返回它点中的视觉行，
    // 否则 -1（走默认：软换行接缝画在上一段行尾）
    int textHintVisual(int line, int pos) const
    {
        return (line == m_hitLine && pos == m_hitOffset) ? m_hitVisual : -1;
    }
    // **按值返回**：缓存要能被另一个线程（渲染线程）插入 / 清理，返回引用会悬空。
    // 值里只有一个 shared_ptr<QTextDocument>，拷贝是加一次引用计数。
    LineLayout layout(int line) const;
    // 排版缓存的清空 / 裁剪统一走这里（m_cacheMutex 保护）。GUI 线程随时可能清
    // 缓存（输入、折叠、换主题），渲染线程正在遍历缓存 —— 必须加锁。
    void clearLayoutCache();
    quint64 signature(int line) const;
    void invalidate();
    void renderFrame() const;
    // 贴底排布：给定总高快照判断是否走"从未行往上贴底"分支（renderFrame 与 endMode() 共用）
    bool endModeFor(qreal total) const;
    // 视口顶端的像素位置（钉底时恒为 scrollMax，否则是 m_contentY 夹取后的值）
    qreal viewYFor(qreal total) const;
    // 单行绘制（含行号 / 折叠箭头），两条排布分支共用
    void paintRow(QPainter &p, int idx, qreal y, bool drawText,
                  QVector<QPair<int, qreal>> &rowTops, QString &dbgRows) const;
    void drawLine(QPainter &p, int line, qreal y, bool drawText) const;
    void drawGutterNumber(QPainter &p, int line, qreal y) const;
    void drawSelection(QPainter &p, int line, qreal y) const;
    void drawCaret(QPainter &p, int line, qreal y) const;
    void drawFindMark(QPainter &p, int line, qreal y) const;
    void drawFoldArrow(QPainter &p, int line, qreal y) const;
    void connectModel();

    MarkdownLineModel *m_model = nullptr;
    qreal m_colWidth = 0;
    qreal m_contentY = 0;
    bool m_pinEnd = false;
    // 高度账本变化通知合并（report 可能来自渲染线程，且持锁发 changed）：
    // 排队到 GUI 线程合并成一次 totalChanged，不能直发。
    std::atomic<bool> m_ledgerNotifyQueued{ false };
    void scheduleLedgerNotify();
    qreal m_viewportH = 0;
    int m_padTop = 0;
    int m_padBottom = 0;
    int m_gutter = 24;
    int m_sideMargin = 0;
    qreal m_lineSpacing = 1.0;

    QString m_family;
    int m_pixelSize = 17;
    QColor m_ink{ 0xd8, 0xd5, 0xcf };
    QColor m_muted{ 0x8b, 0x88, 0x80 };
    QColor m_surf2{ 0x26, 0x26, 0x2c };
    QColor m_surface{ 0xff, 0xff, 0xff };
    QColor m_quoteBg{ 0xf9, 0xf7, 0xf2 };
    QColor m_lineColor{ 0xd9, 0xd5, 0xcc };
    QColor m_accent{ 0x8b, 0x5c, 0x8a };
    QColor m_caretColor{ 0x1f, 0x23, 0x28 };

    int m_caretLine = 0;
    int m_caretOffset = 0;
    int m_selStartLine = -1;
    int m_selStartOffset = -1;
    int m_selEndLine = -1;
    int m_selEndOffset = -1;
    bool m_caretOn = true;
    int m_hiddenLine = -1;
    int m_composingLine = -1;
    int m_composingOffset = 0;
    QString m_composingText;
    int m_findStart = -1;
    int m_findLength = 0;

    mutable HeightLedger m_ledger;
    mutable QHash<int, LineLayout> m_cache;
    // 帧缓冲复用：每帧新建一张 W×H(设备像素) 的 QImage，在 1256×2200 这种手机上就是
    // 11 MB/帧 —— 滚动时每秒几百 MB 的分配 + 清零，GC/内存压力直接表现为掉帧。
    // 双缓冲轮换：上一帧可能还在被 paint() 读（渲染线程），换一张写就不会踩到它。
    std::shared_ptr<QImage> frameBuffer(int w, int h, qreal dpr) const;
    // m_cache 的锁：GUI 线程（命中 / 打开行）与渲染线程（paint → renderFrame）
    // 都会 find / insert / erase 同一张表。Qt 的容器不是线程安全的，无锁并发
    // 不是"偶尔算错"而是**可能把桶链写坏**（崩溃 / 静默丢行）。
    mutable QMutex m_cacheMutex;
    // 软换行接缝的"光标站哪一段"（PositionAffinity）：
    // 文本上同一个位置既是上一段行尾、也是下一段行首，画在哪一段取决于用户点的是
    // 哪一段。这里记**最近一次命中**，只有 caret/cursor 正好等于这个位置时才生效；
    // 键盘移动、程序性跳转走默认（接缝归上一段行尾）。
    mutable int m_hitLine = -1;
    mutable int m_hitOffset = -1;
    mutable int m_hitVisual = -1;
    // 上一帧真正画出来的行 → 屏幕 y。lineAtY / rowTop / 内联编辑器都读它。
    mutable QVector<QPair<int, qreal>> m_rowTops;
    mutable QMutex m_rowMutex;
    // GUI 线程写（invalidate）、渲染线程写（renderFrame 收尾）都会碰它，
    // 普通的 bool 是数据竞争；用 atomic 做"脏标记"，读写都不需要额外锁。
    mutable std::atomic<bool> m_frameDirty{ true };
    mutable AtomicSharedPtr<const QImage> m_frame;
    mutable std::shared_ptr<QImage> m_buf[2];
    mutable int m_bufIdx = 0;
    mutable std::atomic<int> m_paintedLines{ 0 };
    int m_frameNo = 0;
    bool m_frameNotifyPending = false;
    QMetaObject::Connection m_connCount, m_connText, m_connLines, m_connReset, m_connData;
};

} // namespace LiteMark
