#pragma once

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QHash>
#include <QMutexLocker>
#include <QRecursiveMutex>
#include <QUrl>
#include <QVariantList>
#include <QtGlobal>
#include <qqmlintegration.h>

#include "MarkdownLines.h"

namespace LiteMark {

class TocListModel;

// 行模型的 QML 外壳。数据全在 MarkdownLines 里，这里只做角色映射与信号。
// 左右两个视图共用同一个实例（行号即下标）。
//
// 编辑语义（写文本、撤销栈、剪贴板、查找、折叠）也放在这一层：
// QML 只描述"改哪、改成什么"，不自己拼字符串、不自己维护历史。
class MarkdownLineModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int textSize READ textSize NOTIFY countChanged)
    Q_PROPERTY(QString text READ text NOTIFY textChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY undoStateChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY undoStateChanged)
    // 大选区复制上限：QML 界面用同一份值做提示与拦截，避免两边各写一遍。
    Q_PROPERTY(int maxCopyChars READ maxCopyChars CONSTANT)
    // 可折叠的块类型位掩码：1 代码（目前唯一可折叠的类型）
    Q_PROPERTY(int foldMask READ foldMask WRITE setFoldMask NOTIFY foldMaskChanged)
    // 文档所在目录：图片行用它把相对路径解析成绝对 URL
    Q_PROPERTY(QUrl baseUrl READ baseUrl WRITE setBaseUrl NOTIFY baseUrlChanged)
    // 最近一次 setText 的耗时：整篇重扫（行表 + 块表）花了多少毫秒。
    // 大文件打开慢的时候，就靠它把"读盘"和"解析"分开看。
    Q_PROPERTY(qint64 lastParseMs READ lastParseMs NOTIFY lastParseMsChanged)
    Q_PROPERTY(qint64 lastSetTextMs READ lastSetTextMs NOTIFY lastSetTextMsChanged)
    // setText 结束的时刻（epoch 毫秒）
    Q_PROPERTY(qint64 lastSetTextAtMs READ lastSetTextAtMs NOTIFY lastSetTextMsChanged)
    // 文章目录懒加载模型（打开文档时不扫描；切到目录页才按页读取）
    Q_PROPERTY(QObject *tocModel READ tocModel CONSTANT)

public:
    // 折叠后保留显示的正文行数（用户 2026-12-02："超过 3 行折起来之后默认显示
    // 3 行就行了"）。开围栏那行一直显示，所以实际可见 = 开围栏 + 这 3 行。
    static constexpr int kFoldPreviewLines = 3;
    // 可折叠的最小块行数：开围栏 + 3 行正文 + 闭围栏。正文不超过 3 行的代码块
    // 折起来也藏不掉东西，不画箭头（用户："代码超过 3 行的才有折叠功能"）。
    static constexpr int kFoldMinBlockLines = kFoldPreviewLines + 3;

    enum Role {
        TextRole = Qt::UserRole + 1,
        LineNumberRole,     // 0 基行号
        KindRole,           // LineKind 数值
        KindNameRole,       // 探针用的短标签
        IndentRole,
        BlockRole,
        SkipRole,
        FirstOfBlockRole,
        LastOfBlockRole,
        FoldStartRole,      // 可折叠块的结束行；不可折叠为 -1
        CollapsedRole,      // 本行是折叠块的首行且已折叠
        HiddenRole,         // 本行被折叠区间盖住（行高 0）
        MarkerRole,         // 行首标记（> / - / 1. / - [x] / ```）
        LangRole,           // 代码语言（FenceOpen）
        PlainRole,          // 去掉块标记的纯文本
        RichRole            // 行内片段渲染后的 HTML（右侧只读视图直接用）
    };

    explicit MarkdownLineModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const;
    int textSize() const;
    QString text() const;
    bool canUndo() const;
    bool canRedo() const;
    int maxCopyChars() const { return kMaxCopyChars; }
    int foldMask() const;
    void setFoldMask(int mask);
    QUrl baseUrl() const;
    void setBaseUrl(const QUrl &u);
    Q_INVOKABLE QUrl resolveUrl(const QString &src) const;
    // 仅限 GUI 线程 / 模型自身使用；渲染线程要读行内容请走带锁的 lineText /
    // lineRecord / lineMarker / lineLang / linePlainBody / lineRichHtml 等。
    const MarkdownLines &lines() const { return m_lines; }

    Q_INVOKABLE void setText(const QString &text);
    Q_INVOKABLE void insertText(int offset, const QString &text);
    Q_INVOKABLE void removeRange(int offset, int length);

    // 唯一写入口：删 removedLen 个字符、插 inserted。
    // typing=true 时，同位置连续的输入会并成一条撤销记录。
    Q_INVOKABLE void replaceRange(int offset, int removedLen, const QString &inserted,
                                  bool typing = false);

    Q_INVOKABLE int undo();
    Q_INVOKABLE int redo();

    Q_INVOKABLE QString lineText(int line) const;
    // 以下都是给渲染线程用的带锁按值读取入口，避免直接拿 m_lines 里的引用。
    Q_INVOKABLE QString lineMarker(int line) const;
    Q_INVOKABLE QString lineLang(int line) const;
    Q_INVOKABLE QString linePlainBody(int line) const;
    Q_INVOKABLE QString lineRichHtml(int line) const;
    Q_INVOKABLE QStringList lineTableCellsHtml(int line) const;
    // 行元数据的**按值**副本（带锁）。渲染线程排版要读 length/kind 走这里，
    // 不要直接拿 m_lines 里的引用 —— 那张表会随编辑重新分配。
    LineRecord lineRecord(int line) const;
    Q_INVOKABLE int lineStart(int line) const;
    Q_INVOKABLE int lineLength(int line) const;
    Q_INVOKABLE int lineAtOffset(int offset) const;
    Q_INVOKABLE int lineEnd(int line) const;      // 行尾偏移（不含换行符）
    Q_INVOKABLE QString textRange(int offset, int length) const;

    // 拆行 / 合并行：换行符风格（LF / CRLF）只有这里说了算，
    // QML 直接删 1 个字符会在 CRLF 文档里留下孤立的 \r。
    Q_INVOKABLE QString eol() const;
    Q_INVOKABLE int mergeWithNext(int line);
    Q_INVOKABLE void splitLine(int line, int offset);

    Q_INVOKABLE void setClipboard(const QString &text);
    Q_INVOKABLE QString clipboardText() const;

    // ---- 大文档的剪贴板快路径 ----
    //
    // 为什么不让 QML 自己搬文本：QString → JS 字符串 → QString 这一圈，对 1GB 文本
    // 就是两三次整串拷贝，而剪贴板本身只需要一次。更要命的是 JS 侧的换行归一化
    // （normalize + replace）会先生成两份完整中间串 —— 1GB 粘贴因此多背 2GB。
    //
    // 复制：整段选取（offset=0、length=全文）时 QString::mid 返回**共享引用**，
    // 零拷贝；局部选区只付一次 mid。
    // 返回实际写入的字符数（0 = 没写）；-1 = 选区超过 kMaxCopyChars，
    // 拒绝写入系统剪贴板（界面据此提示）。
    Q_INVOKABLE int copyRangeToClipboard(int offset, int length);

    // 粘贴：读剪贴板 → 一遍扫描归一化（CRLF / CR → 本文档换行符、去掉 NUL）→ 插入。
    // 已经是 LF 且没有 NUL 的内容不做任何拷贝（直接共享原串）。
    //
    // force=false 且字符数超过 kLargePasteChars 时**不写正文**，返回
    // { blocked:true, chars:N }，让界面先问一句；确认后带 force=true 再调一次。
    // 待确认的那份文本缓存在模型里，确认时直接用，不重复读剪贴板。
    // 返回 { ok, blocked, chars, offset }（offset = 粘贴后的光标偏移）。
    Q_INVOKABLE QVariantMap pasteFromClipboard(int offset, int removedLen, bool force = false);
    // 用户放弃那次大粘贴：把缓存的文本丢掉，别白占内存。
    Q_INVOKABLE void cancelPendingPaste();

    // 超过这个字符数（UTF-16 约 2 字节/字符 → 128MB）的粘贴要先确认。
    static constexpr int kLargePasteChars = 64 * 1024 * 1024;
#ifdef Q_OS_ANDROID
    // Android 的剪贴板是 ClipboardManager/ClipData，数据走 Binder 事务
    //（单次约 1 MB 上限），超了调用会直接失败。上限按 UTF-16 约 512 KB 封顶。
    static constexpr int kMaxCopyChars = 256 * 1024;
#else
    // 复制硬上限：超过这个字符数（UTF-16 约 128 MB）的选区禁止写入系统剪贴板。
    // 系统剪贴板会长期持有整份文本，不把超大选区写进去。
    static constexpr int kMaxCopyChars = 64 * 1024 * 1024;
#endif
    // 插入 / 删除超过这个字符数就不在撤销栈里留正文（4M 字符 ≈ 8MB）。
    // 自检要用它判断测试块够不够大，所以放开到 public。
    static constexpr int kBigEditKeepText = 4 * 1024 * 1024;

    // 命中：{ offset, length, line }
    Q_INVOKABLE QVariantList find(const QString &needle, bool caseSensitive = false,
                                  int limit = 20000) const;

    // 全部替换：命中规则与查找条一致（区分大小写 / 全词）。
    // 整段替换记成**一条**撤销记录（Ctrl+Z 一次回到替换前），
    // 不能走 setText —— 那会清空整个撤销栈。
    Q_INVOKABLE int replaceAll(const QString &needle, const QString &replacement,
                               bool caseSensitive = false, bool wholeWord = false);

    // 折叠：首行必须是块的起始行
    // 该行是否是"可折叠块的首行"（块首、≥3 行、类型在 foldMask 里）——画箭头用
    Q_INVOKABLE bool isFoldableLine(int line) const;
    Q_INVOKABLE bool setCollapsed(int firstLine, bool collapsed);
    Q_INVOKABLE bool isCollapsed(int firstLine) const;
    // 一键折叠 / 展开：把所有可折叠块（受 foldMask 限制）一次处理完，返回改动块数。
    // 逐块 setCollapsed 会让每块都发一次 dataChanged，几百个代码块就是几百次重绘。
    Q_INVOKABLE int setAllCollapsed(bool collapsed);
    // 该行是否被折叠盖住 / 该行所属块的首行（QML 不用自己回扫）
    Q_INVOKABLE bool lineHidden(int line) const;
    Q_INVOKABLE int blockFirstLine(int line) const;

    // 表格列宽权重（按内容宽度估算，和为 1）；非表格行返回空
    Q_INVOKABLE QVariantList tableWeights(int line) const;
    // 表格单元格（已按转义规则切列、去掉首尾空列）；非表格行返回空表
    Q_INVOKABLE QStringList tableCells(int line) const;
    // 表格列对齐：每列 0=左 1=中 2=右（来自分隔行 `:--` / `:-:` / `--:`）；非表格返回空
    Q_INVOKABLE QVariantList tableAligns(int line) const;
    // 图片行：原始地址 + CSDN 的尺寸提示（=700x / =700x700）。
    // 返回 { src, url(已解析), width, height, widthPercent, heightPercent }；
    // width/height 为 0 表示没写。
    Q_INVOKABLE QVariantMap imageInfo(int line) const;
    // 同一行可能放了多张 <img>（如并排两张 width="49%" 的图），逐张返回。
    Q_INVOKABLE QVariantList imageInfos(int line) const;
    // 裸 HTML 块对齐（<p align="center"> 等）：0=左 1=中 2=右。
    Q_INVOKABLE int lineAlign(int line) const;
    // 文章目录：文档里所有标题（@[TOC] 占位用）。
    // 返回 [{ level, title, line }]，level 是 1~6。
    Q_INVOKABLE QVariantList tocEntries() const;
    // 预览区用：最多返回 maxCount 个标题，truncated 返回是否被截断。
    // 防止超大文档的 @[TOC] 一次性构造几万段的 QTextDocument 卡死首屏。
    QVariantList tocEntriesLimited(int maxCount, bool *truncated = nullptr) const;
    // 文档标题总数（只扫行类型，不拷贝标题文本；按文本版本缓存，供预览目录块算高度）。
    int tocHeadingCount() const;
    // 文档里是否已经存在完整的 @[TOC](...) 目录占位（只允许插入一份目录）。
    Q_INVOKABLE bool hasTocLine() const;
    // 懒加载分页扫描：从 startLine 开始，最多收集 maxEntries 个标题。
    // 返回 { entries:[{level,title,line}], next:下一行, hasMore:是否还有剩余行 }。
    Q_INVOKABLE QVariantMap tocScanPage(int startLine, int maxEntries) const;
    QObject *tocModel() const;
    // @[TOC](自定义标题) 括号里的文字；括号为空返回空串（预览不再显示默认「目录」）。
    Q_INVOKABLE QString tocTitle(int line) const;
    // 文档里第一个 @[TOC](...) 的标题；hasToc 返回是否真的存在目录行。
    // 存在且括号为空时返回空串（调用方据此不显示「目录」二字），没有目录行时由调用方决定默认文案。
    QString documentTocTitle(bool *hasToc = nullptr) const;

    Q_INVOKABLE QVariantList inlineSpans(int line) const;

    // 同步量高：第 line 行纯文本在 width 版心、pixelSize/family 字体下的折行高度。
    // 供左栏代理在创建当帧就拿到正确行高（不依赖 TextEdit 的异步排版），
    // 消除"先按旧高度摆位、排版好了再长高"的重叠。与 TextEdit 同为 QTextDocument 纯文本排版。
    Q_INVOKABLE int plainHeight(int line, qreal width, int pixelSize,
                                const QString &family) const;
    // 按给定文本量高（代理用它自己手上的文本，避免行号滞后时量错行）
    Q_INVOKABLE int plainHeightForText(const QString &text, qreal width, int pixelSize,
                                       const QString &family) const;

    // ---------------------------------------------------------------------
    // 右键菜单的"上下文"
    // ---------------------------------------------------------------------
    // 光标/选区处是什么内容：行的类型（标题 / 列表 / 引用 / 表格 / 代码 / 图片）、
    // 选中的那段是不是已经加粗/斜体/删除线/行内代码、在不在链接里、链接地址是什么、
    // 图片行的图片地址是什么。菜单项按这些字段来拼。
    Q_INVOKABLE QVariantMap contextAt(int offset, int length) const;
    // 行内样式开关：算出"该改成什么"，**不直接改文档**（由 QML 走 replaceRange）。
    // style: bold / italic / strike / code。
    // 返回 { changed, mode(unwrap|wrap), offset, removed, inserted, selStart, selEnd }。
    Q_INVOKABLE QVariantMap styleToggle(int offset, int length, const QString &style) const;
    // 行级格式：ul / ol / task / quote / h1..h6 / p（p = 转为正文段落）。
    // 整段只替换一次 —— 逐行改会留下 N 条撤销记录。
    // 返回 { changed, offset, removed, inserted }。
    Q_INVOKABLE QVariantMap lineFormat(int firstLine, int lastLine, const QString &kind) const;
    // 自检：行表与正文是否自洽，返回空串表示正常
    Q_INVOKABLE QString checkConsistency() const;

signals:
    void countChanged();
    // 一次编辑从第 firstLine 行起影响了行表（插入 / 删除 / 改行）。
    // 视图拿它做**局部**作废：firstLine 之前的高度账仍然有效，不该整表清零 ——
    // 整表清零会让总高瞬间塌成 0、contentY 被夹回 0，右侧预览就"跳回首行"。
    // 约定：行数真的变了时，本信号先于 countChanged 发出。
    void linesChanged(int firstLine);
    void foldMaskChanged();
    void baseUrlChanged();
    void textChanged();
    void undoStateChanged();
    void lastParseMsChanged();
    void lastSetTextMsChanged();

public:
    qint64 lastParseMs() const { return m_lastParseMs; }
    qint64 lastSetTextMs() const { return m_lastSetTextMs; }
    qint64 lastSetTextAtMs() const { return m_lastSetTextAtMs; }

private:
    void applyRaw(int offset, int removedLen, const QString &inserted);
    // 行数变化后通知 afterRow..末行：它们的 lineNo 平移了（见 .cpp 里的注释）
    void notifyRenumbered(int afterRow);
    void pushCommand(int offset, const QString &removed, const QString &inserted, bool typing);
    void trimUndo();

    struct EditCommand {
        int offset = 0;
        QString removed;
        QString inserted;
        // 大插入不在栈里存正文：撤销一次插入只要"位置 + 长度"，文本本身用不上。
        // 1GB 粘贴在栈里再留一份，等于正文之外永久多背 1GB。代价是这一次**不能重做**，
        // 撤销时把整条命令摘掉（见 undo()）。
        int insertedLen = 0;
        bool bigInsert = false;
        qint64 stamp = 0;
    };

    bool blockFoldable(const BlockRecord &b) const;

    MarkdownLines m_lines;
    TocListModel *m_tocModel = nullptr;
    // 正文的锁。渲染线程（EditorCanvasItem::layout）要在排版时读行文本，
    // 而 GUI 线程随时可能在 applyRaw 里整篇 removeRange / insertText（那是
    // QString 的原地改写，可能 realloc）。没有这把锁，渲染线程就是在
    // "数据指针正被换掉"的瞬间去读它 —— 偶发错字 / 崩溃，探针永远复现不出来。
    //
    // **递归**锁：applyRaw 里会 emit linesChanged / dataChanged，槽可能回调
    // lineText()；replaceRange / undo / redo 也都是嵌套调用 applyRaw。
    mutable QRecursiveMutex m_mutex;
    int m_foldMask = 1;   // 只有代码块可折叠
    QUrl m_baseUrl;
    // 上一次 setText 的计时（毫秒）：解析 = 整篇重扫，setText = 整个调用
    qint64 m_lastParseMs = 0;
    qint64 m_lastSetTextMs = 0;
    qint64 m_lastSetTextAtMs = 0;
    // 表格列宽按块缓存：同一张表的每一行都会问一次，重算很浪费
    mutable QHash<int, QVector<double>> m_tableWeights;
    QVector<EditCommand> m_undo;
    int m_undoPos = 0;      // 已应用的命令数；m_undoPos 之后是"可重做"
    // 等用户确认的那次大粘贴（见 pasteFromClipboard）：读一次缓存住，
    // 确认后直接用，不再读第二次剪贴板。
    QString m_pendingPaste;
};

} // namespace LiteMark
