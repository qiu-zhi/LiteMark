import QtQuick 2.15
import LiteMark
// 编辑器的**唯一一份**跨行状态（每个编辑面板一份，多标签互不干扰）。
// 每行的 TextEdit 只是它的投影：
//   - 选区端点（anchor / cursor）在这里，代理按行号算出自己那段
//   - 所有改动都通过 doc.replaceRange() 落到 C++ 模型，撤销栈也在 C++
//   - QML 只描述"改哪里、改成什么"，不拼文本、不存历史
QtObject {
    id: root

    // 当前文档的行模型（DualLineView 装载时赋值）
    property var doc: null

    // ---- 选区：anchor 是起点，cursor 是活动端 ----
    property int anchorLine: 0
    property int anchorOffset: 0
    property int cursorLine: 0
    property int cursorOffset: 0

    // 持有键盘焦点的行；-1 表示编辑器没有焦点
    property int focusLine: -1

    // ---- 交互态 ----
    property bool selecting: false      // 正在拖选
    property bool dragging: false
    property real dragX: 0              // 窗口坐标，自动滚动后要重新映射
    property real dragY: 0
    property int dragTick: 0            // 自动滚动每走一步 +1，让拖动方重算目标行
    property int autoScrollDir: 0       // -1 上 / 0 停 / 1 下
    property bool composing: false      // 输入法组合中：不回写模型
    property bool applying: false       // 正在把模型改动回灌代理：抑制二次编辑
    property int selectionVersion: 0    // 程序性改动选区后 +1
    property bool editorHasFocus: false

    // 拖选范围（0 表示没在拖）
    property int dragStartLine: -1
    property int dragStartOffset: 0

    // ---- 大选区 / 大粘贴 ----
    // 复制上限从 C++ 模型取（Android 受 Binder 限制，比桌面低得多；别在 QML 里写死）。
    readonly property int kMaxCopyChars: doc ? doc.maxCopyChars : 64 * 1024 * 1024
    // 不为 0 表示有一个大粘贴在等用户确认（模型那边已经把文本缓存住了）
    property int pendingPasteChars: 0
    // 复制/剪切被上限拦下（C++ copyRangeToClipboard 返回 -1）：界面提示，未写剪贴板
    signal copyBlocked(int chars)
    // 粘贴超过阈值、需要用户确认：界面弹确认框，确认走 pasteConfirmed()
    signal largePastePending(int chars)

    // ---- 查找定位 ----
    // 当前命中的绝对偏移与长度（-1 / 0 = 没有命中）。它和选区是两回事：
    // 选区表示"用户选中的内容"，这里表示"查找条正在指的那一处"，
    // 左右两栏都要画出来 —— 右侧是只读渲染，拿不到字符坐标，按行画底色。
    property int findStart: -1
    property int findLength: 0

    function setFindMark(start, len) {
        if (findStart === start && findLength === len)
            return;
        findStart = start;
        findLength = len;
    }

    function clearFindMark() {
        if (findStart < 0 && findLength === 0)
            return;
        findStart = -1;
        findLength = 0;
    }

    // 某一行与当前命中重叠的部分（行内区间），null = 不重叠
    function findRangeInLine(line, len) {
        if (findStart < 0 || findLength <= 0 || !doc)
            return null;
        const begin = doc.lineStart(line);
        const a = Math.max(findStart, begin);
        const b = Math.min(findStart + findLength, begin + len);
        if (a >= b)
            return null;
        return [a - begin, b - begin];
    }

    // ---------------------------------------------------------------------
    // 基础换算
    // ---------------------------------------------------------------------
    readonly property int lineCount: doc ? doc.count : 0

    function clampLine(line) {
        if (!doc || doc.count <= 0)
            return 0;
        return Math.max(0, Math.min(line, doc.count - 1));
    }

    function clampOffset(line, off) {
        if (!doc || doc.count <= 0)
            return 0;
        return Math.max(0, Math.min(off, doc.lineLength(line)));
    }

    readonly property bool hasSelection: anchorLine !== cursorLine || anchorOffset !== cursorOffset
    // 选中字符数（自检脚本要读，C++ 那边调不了 QML 函数）
    readonly property int selectionLength: hasSelection ? (selEnd() - selBegin()) : 0
    readonly property bool anchorFirst: anchorLine < cursorLine
            || (anchorLine === cursorLine && anchorOffset <= cursorOffset)
    readonly property int startLine: anchorFirst ? anchorLine : cursorLine
    readonly property int startOffset: anchorFirst ? anchorOffset : cursorOffset
    readonly property int endLine: anchorFirst ? cursorLine : anchorLine
    readonly property int endOffset: anchorFirst ? cursorOffset : anchorOffset

    // 某一行在选区里的区间：null = 不在选区内
    function rangeInLine(line, len) {
        if (!hasSelection)
            return null;
        if (line < startLine || line > endLine)
            return null;
        const from = (line === startLine) ? Math.min(startOffset, len) : 0;
        const to = (line === endLine) ? Math.min(endOffset, len) : len;
        if (from === to)
            return null;
        return [Math.min(from, to), Math.max(from, to)];
    }

    function selBegin() {
        return doc ? doc.lineStart(startLine) + startOffset : 0;
    }

    function selEnd() {
        return doc ? doc.lineStart(endLine) + endOffset : 0;
    }

    // ---------------------------------------------------------------------
    // 移动 / 选择
    // ---------------------------------------------------------------------
    function resetSelection(line, off) {
        anchorLine = line;
        anchorOffset = off;
        cursorLine = line;
        cursorOffset = off;
        selectionVersion++;
    }

    function moveTo(line, off) {
        const l = clampLine(line);
        const o = clampOffset(l, off);
        focusLine = l;
        resetSelection(l, o);
    }

    // 从"当前不动的一端"扩到 (line, off)
    function extendTo(line, off) {
        const l = clampLine(line);
        cursorLine = l;
        cursorOffset = clampOffset(l, off);
        focusLine = l;
        selectionVersion++;
    }

    // 方向键共用：按住 Shift 扩选，否则移动
    function moveOrExtend(line, off, extend) {
        if (extend)
            extendTo(line, off);
        else
            moveTo(line, off);
    }

    function selectRange(l1, o1, l2, o2) {
        anchorLine = clampLine(l1);
        anchorOffset = clampOffset(anchorLine, o1);
        cursorLine = clampLine(l2);
        cursorOffset = clampOffset(cursorLine, o2);
        focusLine = cursorLine;
        selectionVersion++;
    }

    function selectAll() {
        if (!doc || doc.count <= 0)
            return;
        selectRange(0, 0, doc.count - 1, doc.lineLength(doc.count - 1));
    }

    function clearSelection() {
        if (!hasSelection)
            return;
        resetSelection(cursorLine, cursorOffset);
    }

    // 选区文本（跨行时补回换行符）
    function selectedText() {
        if (!doc || !hasSelection)
            return "";
        return doc.textRange(selBegin(), selEnd() - selBegin());
    }

    // ---------------------------------------------------------------------
    // 编辑动作：复制 / 剪切 / 粘贴 / 撤销 / 重做
    // ---------------------------------------------------------------------
    function copy() {
        if (!doc || !hasSelection)
            return false;
        const begin = selBegin();
        const end = selEnd();
        if (end - begin <= 0)
            return false;
        const len = end - begin;
        // 走 C++ 快路径：整段文本不进 JS。1GB 文本过一趟 QML 就是一次整串拷贝，
        // 而剪贴板只需要一份；整段选取时 QString::mid 返回共享引用，零拷贝。
        // 返回 -1 = 超过 kMaxCopyChars 硬上限，C++ 没有写剪贴板。
        const n = doc.copyRangeToClipboard(begin, len);
        if (n < 0) {
            copyBlocked(len);
            return false;
        }
        if (n <= 0)
            return false;
        return true;
    }

    function cut() {
        if (!doc || !hasSelection)
            return false;
        const begin = selBegin();
        const len = selEnd() - begin;
        const atLine = startLine;
        const atOff = startOffset;
        if (len <= 0)
            return false;
        // 被复制上限拦下时不能删正文（剪贴板里没有内容，删了就丢了）。
        const n = doc.copyRangeToClipboard(begin, len);
        if (n < 0) {
            copyBlocked(len);
            return false;
        }
        if (n <= 0)
            return false;
        doc.replaceRange(begin, len, "", false);
        moveTo(atLine, atOff);
        return true;
    }

    // 对外保持无参（自检脚本走 QMetaObject::invokeMethod 调它，带默认参数的 JS
    // 函数在这种调用下匹配不上）。确认过的大粘贴走 pasteConfirmed()。
    function paste() {
        return doPaste(false);
    }

    // 用户在确认框里点了"仍然粘贴"
    function pasteConfirmed() {
        return doPaste(true);
    }

    function doPaste(force) {
        if (!doc)
            return false;
        const begin = selBegin();
        const len = selEnd() - begin;
        // 归一化（CRLF/CR → 本文档换行符、去 NUL）在 C++ 里一遍扫描完成，
        // 不再在 JS 里做两次整串 replace。
        const r = doc.pasteFromClipboard(begin, len, force === true);
        if (r.blocked) {
            pendingPasteChars = r.chars;
            largePastePending(r.chars);
            return false;
        }
        pendingPasteChars = 0;
        if (!r.ok)
            return false;
        const after = r.offset;
        const line = doc.lineAtOffset(after);
        moveTo(line, after - doc.lineStart(line));
        return true;
    }

    function cancelPendingPaste() {
        pendingPasteChars = 0;
        if (doc)
            doc.cancelPendingPaste();
    }

    // 外部文本的归一化（CRLF / CR → 本文档换行符、去掉 NUL）已经落到 C++ 的
    // pasteFromClipboard() 里：JS 侧那两次整串 replace 在 1GB 粘贴上要多背两份
    // 完整中间串，所以这一层不再做任何字符串处理。

    function undo() {
        if (!doc)
            return false;
        const off = doc.undo();
        if (off < 0)
            return false;
        const line = doc.lineAtOffset(off);
        moveTo(line, off - doc.lineStart(line));
        return true;
    }

    function redo() {
        if (!doc)
            return false;
        const off = doc.redo();
        if (off < 0)
            return false;
        const line = doc.lineAtOffset(off);
        moveTo(line, off - doc.lineStart(line));
        return true;
    }

    // 键入：在光标处插入（有选区则替换）
    function insertText(text) {
        if (!doc || text.length === 0)
            return;
        const begin = selBegin();
        const len = selEnd() - begin;
        doc.replaceRange(begin, len, text, true);
        const after = begin + text.length;
        const line = doc.lineAtOffset(after);
        moveTo(line, after - doc.lineStart(line));
    }

    // 退格：有选区删选区；否则删前一个字符（行首则并到上一行）
    function backspace() {
        if (!doc)
            return;
        if (hasSelection) {
            const begin = selBegin();
            const len = selEnd() - begin;
            const l = startLine;
            const o = startOffset;
            doc.replaceRange(begin, len, "", false);
            moveTo(l, o);
            return;
        }
        const line = cursorLine;
        const off = cursorOffset;
        if (off > 0) {
            doc.replaceRange(doc.lineStart(line) + off - 1, 1, "", false);
            moveTo(line, off - 1);
            return;
        }
        if (line === 0)
            return;
        const prev = line - 1;
        if (isHidden(prev)) {
            // 上一行被折叠：展开它，而不是把光标塞进看不见的地方
            doc.setCollapsed(firstLineOf(prev), false);
        }
        const prevLen = doc.lineLength(prev);
        doc.mergeWithNext(prev);
        moveTo(prev, prevLen);
    }

    // 删除：有选区删选区；否则删后一个字符（行尾则把下一行并上来）
    function del() {
        if (!doc)
            return;
        if (hasSelection) {
            const begin = selBegin();
            const len = selEnd() - begin;
            const l = startLine;
            const o = startOffset;
            doc.replaceRange(begin, len, "", false);
            moveTo(l, o);
            return;
        }
        const line = cursorLine;
        const off = cursorOffset;
        if (off < doc.lineLength(line)) {
            doc.replaceRange(doc.lineStart(line) + off, 1, "", false);
            moveTo(line, off);
            return;
        }
        if (line >= doc.count - 1)
            return;
        doc.mergeWithNext(line);
        moveTo(line, off);
    }

    // 回车：在光标处拆行（有选区先删）。换行符用文档现有风格，由 C++ 决定。
    function newline() {
        if (!doc)
            return;
        if (hasSelection) {
            const begin = selBegin();
            const len = selEnd() - begin;
            doc.replaceRange(begin, len, doc.eol(), false);
            const after = begin + doc.eol().length;
            const line = doc.lineAtOffset(after);
            moveTo(line, after - doc.lineStart(line));
            return;
        }
        const atOffset = doc.lineStart(cursorLine) + cursorOffset;
        doc.splitLine(cursorLine, cursorOffset);
        const after = atOffset + doc.eol().length;
        const line = doc.lineAtOffset(after);
        moveTo(line, after - doc.lineStart(line));
    }

    // Tab：插入两个空格
    function tab() {
        insertText("  ");
    }

    // 用前缀/后缀包住选区（工具栏的 B / I 按钮）
    function wrapSelection(prefix, suffix) {
        if (!doc)
            return;
        if (hasSelection) {
            const a = selBegin();
            const b = selEnd();
            const inner = doc.textRange(a, b - a);
            const l = startLine;
            const o = startOffset;
            doc.replaceRange(a, b - a, prefix + inner + suffix, false);
            const innerStart = a + prefix.length;
            const innerEnd = innerStart + inner.length;
            const endLine = doc.lineAtOffset(innerEnd);
            selectRange(l, o + prefix.length, endLine, innerEnd - doc.lineStart(endLine));
            return;
        }
        const at = doc.lineStart(cursorLine) + cursorOffset;
        doc.replaceRange(at, 0, prefix + suffix, false);
        const after = at + prefix.length;
        const line = doc.lineAtOffset(after);
        moveTo(line, after - doc.lineStart(line));
    }

    // 行级格式：ul（无序）/ ol（有序）/ quote（引用）/ task（任务）/ h1..h6 / p。
    // 整段只调一次 replaceRange —— 逐行改会留下 N 条撤销记录，Ctrl+Z 要按 N 次。
    // 整段都已经有前缀时再点一次 = 去掉前缀。
    // 判定与拼串都在 C++（doc.lineFormat）：QML 拼字符串迟早会和模型里的
    // 行标记规则对不上（列表 / 引用 / 任务 / 标题四种前缀各不相同）。
    function formatLines(kind) {
        if (!doc)
            return false;
        const first = startLine;
        const last = endLine;
        const r = doc.lineFormat(first, last, kind);
        if (!r || !r.changed)
            return false;
        doc.replaceRange(r.offset, r.removed, r.inserted, false);
        // 行数不变，整段重新选中，方便接着再点一次或继续输入
        const l = Math.min(last, doc.count - 1);
        selectRange(first, 0, l, doc.lineLength(l));
        return true;
    }

    // 兼容旧名（工具栏 / 主菜单用）
    function toggleLinePrefix(kind) {
        formatLines(kind);
    }

    // 链接：有选区就把选区当文字，否则留空；两种情况都选中 url 占位，
    // 直接打字就能填地址。
    function insertLink() {
        if (!doc)
            return;
        const a = selBegin();
        const b = selEnd();
        const label = hasSelection ? doc.textRange(a, b - a) : "";
        const insert = "[" + label + "](url)";
        doc.replaceRange(a, b - a, insert, false);
        const urlStart = a + insert.length - 4;   // "](" 之后
        const urlEnd = urlStart + 3;
        const l1 = doc.lineAtOffset(urlStart);
        const l2 = doc.lineAtOffset(urlEnd);
        selectRange(l1, urlStart - doc.lineStart(l1), l2, urlEnd - doc.lineStart(l2));
    }

    // 代码块：有选区就包住，没有就插一对围栏、光标停在中间。
    function insertCodeBlock() {
        if (!doc)
            return;
        const fence = "```" + doc.eol();
        if (hasSelection) {
            const a = selBegin();
            const b = selEnd();
            const inner = doc.textRange(a, b - a);
            const insert = fence + inner + doc.eol() + "```";
            doc.replaceRange(a, b - a, insert, false);
            const after = a + insert.length;
            const line = doc.lineAtOffset(after);
            moveTo(line, after - doc.lineStart(line));
            return;
        }
        const at = doc.lineStart(cursorLine) + cursorOffset;
        const insert = fence + doc.eol() + "```";
        doc.replaceRange(at, 0, insert, false);
        // 光标落在两行围栏之间的空行
        const mid = at + fence.length;
        const line = doc.lineAtOffset(mid);
        moveTo(line, mid - doc.lineStart(line));
    }

    // 插入文章目录：写入完整的 @[TOC](目录)，括号里是用户可改的自定义标题。
    // 文档里已经有目录占位时拒绝再次插入，保证只存在一份。
    function insertToc() {
        if (!doc)
            return false;
        if (doc.hasTocLine && doc.hasTocLine())
            return false;
        const nl = doc.eol();
        const a = selBegin();
        const b = selEnd();
        const line = doc.lineAtOffset(a);
        const lineStart = doc.lineStart(line);
        const lineEnd = lineStart + doc.lineLength(line);
        const atLineStart = (a === lineStart);
        const atLineEnd = (a === lineEnd);
        // 保证 @[TOC](目录) 独占一行：光标在行中时前后换行，行首/行尾按需补另一侧。
        const prefix = atLineStart ? "" : nl;
        const suffix = atLineEnd ? "" : nl;
        const toc = Tr.t("@[TOC](目录)");
        const insert = prefix + toc + suffix;
        doc.replaceRange(a, b - a, insert, false);
        const tocStart = a + prefix.length;
        const tocEnd = tocStart + toc.length;
        selectAbsolute(tocStart, tocEnd);
        return true;
    }

    // 插入表格：GFM 语法（表头 + 分隔行 + 数据行）。
    // 插完把第一格里的"列 1"选中，直接打字就能覆盖，不用先删占位文字。
    // 表格前面必须隔一行空行，否则 GFM 会把它吸进上一段正文里、排成普通文本。
    function insertTable(cols, rows) {
        if (!doc)
            return false;
        const n = Math.max(1, Math.min(8, cols || 3));
        const bodyRows = Math.max(1, Math.min(20, rows || 2));   // 不含表头与分隔行
        const nl = doc.eol();

        let head = "|";
        let delim = "|";
        for (let c = 1; c <= n; ++c) {
            head += Tr.f(" 列 %1 |", c);
            delim += " --- |";
        }
        let table = head + nl + delim;
        for (let r = 0; r < bodyRows; ++r)
            table += nl + "|" + "  |".repeat(n);
        table += nl;

        // 光标不在行首 → 先另起一行；上一行有字 → 再空一行（表格不能紧贴正文）。
        let prefix = "";
        const lineStartAt = doc.lineStart(cursorLine);
        const atLineStart = (selBegin() === lineStartAt);
        if (!atLineStart || (cursorLine > 0 && doc.lineLength(cursorLine - 1) > 0))
            prefix = nl;

        const a = selBegin();
        const b = selEnd();
        doc.replaceRange(a, b - a, prefix + table, false);

        // 选中第一个表头格里的文字（"列 1" 是 3 个字符）
        const cellStart = a + prefix.length + 2;   // 跳过 "| "
        const cellEnd = cellStart + 3;
        const l1 = doc.lineAtOffset(cellStart);
        const l2 = doc.lineAtOffset(cellEnd);
        selectRange(l1, cellStart - doc.lineStart(l1), l2, cellEnd - doc.lineStart(l2));
        return true;
    }

    // ---------------------------------------------------------------------
    // 右键菜单用的上下文
    // ---------------------------------------------------------------------
    // "光标/选区处是什么"：行的类型、选中的那段是不是已经加粗 / 在链接里、
    // 图片行的地址……全由 C++ 判定（doc.contextAt），菜单只按字段拼菜单项。
    function context() {
        if (!doc)
            return ({});
        return doc.contextAt(selBegin(), selEnd() - selBegin());
    }

    // 行内样式开关（加粗 / 斜体 / 删除线 / 行内代码）。
    // C++ 只算出"该改成什么"，真正的写入还是走 replaceRange（一条撤销记录）。
    function toggleStyle(style) {
        if (!doc)
            return false;
        const a = selBegin();
        const b = selEnd();
        const t = doc.styleToggle(a, b - a, style);
        if (!t || !t.changed)
            return false;
        doc.replaceRange(t.offset, t.removed, t.inserted, false);
        selectAbsolute(t.selStart, t.selEnd);
        return true;
    }

    // 绝对偏移 → 选区（程序性改动选区后，代理那边要重画投影）
    function selectAbsolute(a, b) {
        if (!doc)
            return;
        const l1 = doc.lineAtOffset(a);
        const l2 = doc.lineAtOffset(b);
        selectRange(l1, a - doc.lineStart(l1), l2, b - doc.lineStart(l2));
    }

    // ---------------------------------------------------------------------
    // 折叠辅助
    // ---------------------------------------------------------------------
    function isHidden(line) {
        return doc ? doc.lineHidden(line) : false;
    }

    function firstLineOf(line) {
        return doc ? doc.blockFirstLine(line) : line;
    }

    function toggleFold(line) {
        if (!doc)
            return;
        const first = doc.blockFirstLine(line);
        if (doc.isCollapsed(first))
            doc.setCollapsed(first, false);
        else
            doc.setCollapsed(first, true);
        // 折叠后光标可能落到 0 高行里，把它挪到折叠块首行
        if (isHidden(cursorLine))
            moveTo(first, 0);
    }
}
