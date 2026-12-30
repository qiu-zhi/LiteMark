import QtQuick 2.15
import LiteMark
// 编辑栏的自绘容器：**没有 ListView，也没有每行一个 TextEdit**。
//
// 整栏是一块 C++ 画布（EditorCanvasItem）：只画视口内的行，绘制和量高用
// 同一个 QTextDocument，视口内从起始偏移按实测高度连续排布 —— 行与行之间
// 不可能重叠、也不可能空出无名的一截。
//
// 编辑：光标所在的那一行上浮**唯一一个** TextEdit 负责输入（输入法、光标、
// 按键都交给 Qt），其余行全是画出来的。光标一移，这个 TextEdit 跟着挪。
//
// 对外 API 与右栏 SelfDrawnView 对齐（DualLineView 用同一套接口驱动两栏）。
Item {
    id: root

    property var modelRef: null
    property var editorState: null
    // 右键菜单（EditorContextMenu 实例）：由 DualLineView 注入，每个编辑面板一份
    property var contextMenu: null
    property int padTop: 0
    property int padBottom: 0
    property bool isLeft: true
    property bool fastScroll: false
    property color bgColor: "transparent"
    // 移动端「编辑态」闸门（2026-12-18 用户要求）：
    // 手机 / 平板上打开文档默认是"只读浏览"——点正文只落光标、可以拖选，
    // 但不拿键盘焦点、不弹输入法；只有点了悬浮的「编辑」按钮才进入编辑态。
    // 桌面恒 true，行为完全不变。
    property bool editMode: true
    readonly property bool mobileGated: Tokens.mobile && !editMode
    // 双击 / 三击自己判：Qt 6 的 MouseButtonDblClick 属于"更新类"指针事件，
    // 只在按下的那一刻还有 grabber 时才派发；真实双击的第二下按下时，上一次
    // 按下的 grabber 已经在 release 里放掉了，MouseArea 的 onDoubleClicked
    // 因此拿不到（最小 Qt 实验实测：press→release→dblclick→release 一次都
    // 不触发，只有 press→dblclick→release 才触发）。所以这里按"两次点击的
    // 时间间隔 + 位移"自己数连击，间隔取系统 styleHints，语义和别家软件一致。
    property real lastClickMs: -1e9
    property real lastClickX: 0
    property real lastClickY: 0
    property int clickStreak: 0
    // 按下到松开之间指针走远了就是拖选，不算连击
    property bool pressMovedFar: false
    property real pressX: 0
    property real pressY: 0
    // ---- 触摸手势（Android / iOS）----
    // 单指拖动 = 滚动，长按 = 选词，轻点 = 落光标。
    // MouseArea 收到的是 Qt 由触摸合成的鼠标事件，靠 device.type 区分手指和真鼠标。
    property bool touchTracking: false
    property bool touchScrolling: false
    property bool touchLongPressed: false
    property bool touchFoldZone: false
    // 按下点必须同时记住 x 和 y：只记 y 的时候（touchStartX 从未声明）松手那一步
    // 拿到的横坐标是 undefined → 命中里 x 变 NaN → 横向永远算不出列号，
    // 表现就是"点哪一行都行，但光标只能落在行首，手指往行中间点也没用"。
    property real touchStartX: 0
    property real touchStartY: 0
    property real touchLastY: 0
    property real touchStartContentY: 0
    // 长按选中的词（固定范围）：手指继续拖动时从词的左端或右端按方向扩选，
    // 往左拖也不会把按住的词漏掉 —— 这是手机端选词的常规手感。
    property bool touchLPActive: false
    property int touchLPStartLine: 0
    property int touchLPStartOffset: 0
    property int touchLPEndLine: 0
    property int touchLPEndOffset: 0
    property real flickV: 0
    // 这一拍已经被 onDoubleClicked 处理过了（Qt 真派发了 DblClick 的那种平台）。
    // 它后面还会跟一个 release —— 那里必须**跳过**连击计数，否则"双击"会给
    // 连击再加 1（2→3），一句话没说的就被升格成"选整行"。
    property bool dblHandled: false
    signal lineScrolled()
    signal scrollDragStarted()
    signal scrollDragEnded()

    readonly property int count: canvas.count
    readonly property real contentY: canvas.contentY
    readonly property real viewportH: height
    readonly property bool hasPainted: canvas.paintedLines > 0
    readonly property int paintedLines: canvas.paintedLines
    readonly property real scrollMax: canvas.scrollMax
    readonly property bool scrollable: canvas.scrollMax > 0
    readonly property int firstLine: canvas.rowAtY(canvas.contentY)
    // 不可滚动（内容不足一屏 / 高度表还没建好）一律按"在顶部"处理，
    // 不能算"到底"：启动时高度表还是 0，若 atBottom 为真会把锚点设成末行，
    // 联动把预览直接推到文末（首次打开预览停在底部）。
    readonly property bool pinEndActive: canvas.pinEnd
    readonly property bool atTop: !pinEndActive && (scrollMax <= 0.5 || canvas.contentY <= 0.5)
    readonly property bool atBottom: pinEndActive || (scrollMax > 0.5 && canvas.contentY >= scrollMax - 0.5)
    // 视口内大致能放下几行（联动自检 / 光标可见性判定用）：按实测均值估。
    readonly property real visibleLines: Math.max(1, (height - padTop - padBottom)
                                                  / Math.max(1, canvas.measuredAvg()))

    // 行号槽宽度（用户关了行号也留着窄带，正文左边缘不跳）
    // 移动端收窄：平板上 56px 的行号槽 + 版心留白会让人以为"左边有一大块空白"，
    // 而且正文可用宽度跟着少一截。桌面的 56/24 不动。
    readonly property int gutter: AppSettings.editorLineNumbers
                                  ? (Tokens.mobile ? 38 : 56)
                                  : (Tokens.mobile ? 12 : 24)

    // 页面排版「左右页边距」：0 = 自动。预览区自动值按面板宽度浮动 44~96；
    // 编辑区自带行号槽作为左内边距，自动时不再额外缩进；手动设固定值时整块内容
    // （含行号槽）左右对称内移。窄面板时自动收小，保证正文至少还有 60px。
    readonly property int requestedPageMargin: AppSettings.previewSideMargin > 0
                                               ? AppSettings.previewSideMargin : 0
    readonly property int pageSideMargin: {
        const pad = Tokens.mobile ? 8 : 16;
        const avail = Math.max(0, width - 10);   // canvas 右侧让出 10px
        const cap = Math.max(0, Math.floor((avail - gutter - pad - 60) / 2));
        return Math.min(requestedPageMargin, cap);
    }
    readonly property int textLeft: pageSideMargin + gutter

    // 编辑区调色板：三段式的"文字层"，极性只看 Tokens.effectiveDark（遮罩）。
    // 底色 / 遮罩 / 贴图背景在 Tokens 里已经统一折算好，这里不再各看 pageBgDark。
    readonly property bool dark: Tokens.effectiveDark
    readonly property color eInk: Tokens.editorInk
    readonly property color eMuted: Tokens.editorMuted
    readonly property color eSurf2: Tokens.surface2
    readonly property color eSurf: Tokens.paper
    readonly property color eQuote: Tokens.surface
    readonly property color eLine: Tokens.guide

    Rectangle { anchors.fill: parent; color: root.bgColor }
    // 正文区加压：与右栏同口径，只在"纸面透出底图"时出现，垫在画布下面。
    Rectangle {
        anchors.fill: parent
        visible: Tokens.through && AppSettings.bgContentOpacity > 0
        color: Tokens.contentVeil
    }

    EditorCanvasItem {
        id: canvas
        objectName: "canvas"
        anchors.fill: parent
        anchors.rightMargin: 10
        model: root.modelRef
        colWidth: Math.max(60, width - root.gutter - (Tokens.mobile ? 8 : 16)
                                  - 2 * root.pageSideMargin)
        viewportH: height
        padTop: root.padTop
        padBottom: root.padBottom
        gutter: root.gutter
        sideMargin: root.pageSideMargin
        lineSpacing: AppSettings.previewLineSpacing / 100.0
        family: AppSettings.editorFont
        pixelSize: AppSettings.editorFontPixelSize
        ink: root.eInk
        muted: root.eMuted
        surf2: root.eSurf2
        surface: root.eSurf
        quoteBg: root.eQuote
        lineColor: root.eLine
        accent: Tokens.accent
        caretColor: root.eInk
    }

    // ---- 光标 / 选区：从 EditorState 单向喂给画布 ----
    readonly property var st: root.editorState
    Binding { target: canvas; property: "caretLine"; value: root.st ? root.st.cursorLine : 0 }
    Binding { target: canvas; property: "caretOffset"; value: root.st ? root.st.cursorOffset : 0 }
    Binding { target: canvas; property: "selStartLine"
              value: root.st && root.st.hasSelection ? root.st.startLine : -1 }
    Binding { target: canvas; property: "selStartOffset"
              value: root.st && root.st.hasSelection ? root.st.startOffset : -1 }
    Binding { target: canvas; property: "selEndLine"
              value: root.st && root.st.hasSelection ? root.st.endLine : -1 }
    Binding { target: canvas; property: "selEndOffset"
              value: root.st && root.st.hasSelection ? root.st.endOffset : -1 }
    // 光标闪烁：旧代理有 530ms 的 caretBlink，新画布只有"有没有焦点"，
    // 于是光标一直亮着不闪（用户："光标不会闪烁"）。这里补一个相位。
    property bool caretPhase: true
    Timer {
        id: caretBlink
        objectName: "caretBlink"
        interval: 530
        repeat: true
        // 墨水屏不闪：光标常亮（闪烁会不断触发局刷 / 全刷）。
        running: root.inlineOpen && root.st && !Tokens.eink
                 && root.st.editorHasFocus && !root.st.selecting && !root.dragging
        // 刚开始闪 / 换行后立刻亮起，别出现"敲了字光标却黑着"的空档
        onRunningChanged: if (running) root.caretPhase = true
        onTriggered: root.caretPhase = !root.caretPhase
    }
    function kickCaret() {
        root.caretPhase = true;
        if (caretBlink.running)
            caretBlink.restart();
    }
    Binding { target: canvas; property: "caretOn"
              value: root.st ? (root.st.editorHasFocus && !root.st.selecting
                                && !root.dragging
                                && (Tokens.eink || root.caretPhase)) : false }
    // 输入法预编辑串（拼音等）交给画布直接画在当前行里：组合期间整行仍由
    // 同一份 QTextDocument 排版，不会因为切到内联 TextEdit 绘制而上下跳。
    // 桌面用内联 TextEdit 的 cursorPosition，安卓空壳固定在 0、用真实光标偏移。
    Binding { target: canvas; property: "composingLine"
              value: (root.inlineOpen && editor.inputMethodComposing
                      && editor.preeditText.length > 0) ? root.inlineLine : -1 }
    // 桌面用真实光标偏移（组合期间 onCursorPositionChanged 不回写，st 仍停在
    // 插入点；若选区已在第一个预编辑字符到来时删掉，也正好是选区起点）。
    Binding { target: canvas; property: "composingOffset"
              value: root.st
                     ? Math.max(0, Math.min(root.st.cursorOffset,
                                            root.modelRef && root.inlineLine >= 0
                                            && root.inlineLine < root.modelRef.count
                                            ? root.modelRef.lineLength(root.inlineLine) : 0))
                     : 0 }
    Binding { target: canvas; property: "composingText"
              value: (root.inlineOpen && editor.inputMethodComposing)
                     ? editor.preeditText : "" }
    // 查找命中底纹（绝对字符偏移）：底纹画在画布里，和内联编辑器互不干扰
    Binding { target: canvas; property: "findStart"
              value: root.st ? root.st.findStart : -1 }
    Binding { target: canvas; property: "findLength"
              value: root.st ? root.st.findLength : 0 }
    // 高度表量到新行会让行顶位置变，内联编辑器要跟着重算 y（它读这个 tick）
    property int layoutTick: 0
    Connections {
        target: canvas
        function onTotalChanged() { root.layoutTick++ }
        function onFrameNoChanged() { root.layoutTick++ }
    }
    function inlineY(l) {
        root.layoutTick;
        canvas.contentY;
        // 用画布"这一帧真正画在哪"的 y，而不是 yOfRow - contentY：
        // 贴底分支（末尾 / 短文档）两者会差几百像素，内联编辑器和画布上的同一行
        // 就会错位，看起来就是"点哪行哪行下沉、和下一行叠在一起"。
        return canvas.rowTop(l) + 4;
    }
    function inlineH(l) {
        root.layoutTick;
        return Math.max(20, canvas.rowHeight(l));
    }
    // 安卓"输入法空壳"贴在光标处：画布把正文整体 translate 到 m_gutter 再画，
    // inlineY 已经含了 kRowPadTop（=4），所以两者相加就是画布上光标那一格的位置。
    // 空心 TextEdit 的预编辑串（拼音 / 候选）就画在这里，而不是行首。
    function sinkX() {
        root.layoutTick;
        if (!root.inlineOpen || !root.st) return root.textLeft;
        return root.textLeft + Math.max(0, canvas.caretX(root.inlineLine, root.st.cursorOffset));
    }
    function sinkWidth() {
        root.layoutTick;
        if (!root.inlineOpen || !root.st)
            return Math.max(60, canvas.width - root.textLeft - 8);
        const localX = root.textLeft
                + Math.max(0, canvas.caretX(root.inlineLine, root.st.cursorOffset));
        return Math.max(60, canvas.width - localX - 8);
    }
    function sinkY() {
        root.layoutTick;
        if (!root.inlineOpen || !root.st) return 0;
        return root.inlineY(root.inlineLine)
                + Math.max(0, canvas.caretYInLine(root.inlineLine, root.st.cursorOffset));
    }

    // ---- 总高（迟滞快照，滑块长度稳定） ----
    property real latchedTotal: 0
    property double lastMoveMs: 0
    Timer {
        interval: 250; repeat: true; running: true
        onTriggered: {
            const t = canvas.totalHeight;
            if (t <= 0) return;
            if (canvas.measuredCount() >= root.count) { root.latchedTotal = t; return; }
            if (root.latchedTotal <= 0) { root.latchedTotal = t; return; }
            if (root.dragging) return;
            if (Date.now() - root.lastMoveMs < 250) return;
            if (Math.abs(t - root.latchedTotal) / root.latchedTotal > 0.08)
                root.latchedTotal = t;
        }
    }
    readonly property real totalH: latchedTotal > 0 ? latchedTotal : canvas.totalHeight

    // ---- 视口锚点（联动用） ----
    property real firstLineF: 0
    property real syncAnchor: 0
    property real viewTopAccounted: 0
    property double anchorFreezeUntil: 0
    function refreshFirstLine() {
        const n = root.count;
        if (n <= 0) { root.firstLineF = 0; return; }
        const v = Math.max(0, Math.min(n - 1, canvas.rowAtY(canvas.contentY)));
        if (Math.abs(v - root.firstLineF) > 0.0005) root.firstLineF = v;
    }
    function refreshViewTop() { viewTopAccounted = canvas.yOfRow(firstLineF); }
    function refreshAnchor() {
        let a;
        if (root.count <= 0) a = 0;
        else if (dragging ? dragAccY <= 0.5 : root.atTop) a = 0;
        else if (dragging ? dragAtEnd : root.atBottom)
            a = root.count - 1;
        else a = firstLineF;
        if (Math.abs(a - syncAnchor) > 0.0005) syncAnchor = a;
    }
    onFirstLineFChanged: { refreshViewTop(); refreshAnchor(); root.lineScrolled(); }

    Connections {
        target: canvas
        function onContentYChanged() {
            root.lastMoveMs = Date.now();
            root.refreshFirstLine();
            root.refreshAnchor();
        }
        function onPinEndChanged() {
            root.refreshFirstLine();
            root.refreshAnchor();
        }
        function onTotalChanged() {
            root.refreshFirstLine();
            root.refreshAnchor();
        }
    }
    // 整篇换内容（重新加载 / 换文档）：迟滞总高与锚点缓存一起清掉。
    Connections {
        target: root.modelRef
        ignoreUnknownSignals: true
        function onModelReset() {
            root.latchedTotal = 0;
            root.firstLineF = 0;
            root.viewTopAccounted = 0;
            root.syncAnchor = 0;
            root.refreshFirstLine();
            root.refreshAnchor();
            // 内联 TextEdit 里还装着旧正文那一行的旧文本：不重新对齐的话，
            // 重新加载后第一次按键会拿"旧行文本"去回写新正文的同一行，
            // 刚刷出来的新内容会被旧行整行盖掉（用户报：点重新加载后一打字
            // 内容又变回去了）。按当前光标所在行重新装字，不抢焦点。
            if (root.inlineOpen && root.st && root.modelRef && root.modelRef.count > 0) {
                const l = Math.max(0, Math.min(root.st.cursorLine, root.modelRef.count - 1));
                root.openInlineEditor(l, root.st.cursorOffset, false);
            }
        }
    }

    // ---- 定位 ----
    function setScrollY(y) {
        // 夹取用画布的**活账**上限（直接读 C++ getter，不经绑定缓存），
        // 不用 latchedTotal（迟滞值）—— 否则拖到底会差一截。
        canvas.contentY = Math.max(0, Math.min(Math.max(0, canvas.scrollMax), y));
        if (root.dragging) {
            if (canvas.pinEnd) { dragP = 1; dragAtEnd = true; }
            else {
                const mx = Math.max(0, canvas.scrollMax);
                dragP = mx > 0.5 ? Math.max(0, Math.min(1, canvas.contentY / mx)) : 0;
                dragAtEnd = false;
            }
            dragAccY = canvas.contentY;
        }
    }
    // 按滚动进度百分比落位（联动同步用）：两端贴死 0 / 钉底，中段按活账上限比例。
    function positionAtProgress(p) {
        if (root.count <= 0)
            return;
        anchorFreezeUntil = Date.now() + 300;
        const clamped = Math.max(0, Math.min(1, p));
        if (clamped <= 0.0005) { scrollToStart(); return; }
        if (clamped >= 0.9995) { scrollToEnd(); return; }
        const mx = Math.max(0, canvas.scrollMax);
        if (mx <= 0.5) { canvas.releaseEnd(); return; }
        if (canvas.pinEnd)
            canvas.releaseEnd();
        setScrollY(clamped * mx);
        root.refreshFirstLine();
        root.refreshAnchor();
        root.lineScrolled();
    }
    function scrollToStart() { setScrollY(0); }
    // 物理翻页键 / 音量键（移动端）：整屏滚一屏，不碰光标 ——
    // 手指翻页只是想往下读，不该顺手把键盘弹出来。
    function pageBy(dir) {
        const page = Math.max(24, canvas.viewportH - 24);
        setScrollY(canvas.contentY + (dir < 0 ? -page : page));
    }
    function scrollToEnd() {
        // 钉底：视口底 = 末行底。位置由"末行"定义，不写绝对像素 ——
        // 总高是外推的、随实测会变，写死像素必然过期，量到真高就得再纠一次，
        // 那就是"拖到底内容自己弹一下 / 文末输入中文往上弹"。
        canvas.pinToEnd();
    }
    function scrollToLine(line) {
        if (root.count <= 0) return;
        if (line <= 0) { scrollToStart(); return; }
        if (line >= root.count - 1) { scrollToEnd(); return; }
        setScrollY(canvas.yOfRow(line));
    }
    function positionAtLine(l) {
        if (root.count <= 0) return;
        anchorFreezeUntil = Date.now() + 300;
        if (l <= 0.5) { scrollToStart(); return; }
        if (l >= root.count - 1) { scrollToEnd(); return; }
        setScrollY(canvas.yOfRow(l));
    }
    function offsetContentY(dy) { setScrollY(canvas.yOfRow(firstLineF) + dy); }
    function rowAtAccountedY(y) { return canvas.rowAtY(y); }
    function accountedYOfRow(l) { return canvas.yOfRow(l); }
    function positionAtAccounted(y) { setScrollY(y); }
    function buildPrefix() { canvas.snapshot(); }
    function focusLine(line) {
        if (line >= 0 && line < root.count) {
            root.openInlineEditor(line, root.st ? root.st.cursorOffset : 0);
            root.ensureCaretVisible(line);
        } else {
            scrollToLine(line);
        }
    }
    // 桩：行代理已不存在（整栏一块画布），探针容忍 null。留着只为探针接口不用改。
    function delegateAt(line) { return null; }

    // ---- 滚轮 ----
    WheelHandler {
        target: null
        onWheel: (w) => {
            const dy = w.angleDelta.y !== 0 ? -w.angleDelta.y : -w.pixelDelta.y;
            root.setScrollY(canvas.contentY + dy);
            root.closeInlineEditor();
        }
    }

    // ---- 鼠标：点选 / 拖选 / 行号槽选行 / 折叠箭头 / 右键菜单 ----
    // z 必须高于内联 TextEdit（下面 z: 10）：输入面平时是不可见的，
    // 若它压在 MouseArea 之上，落在"光标那一行"上的点击 / 拖动会被它吞掉，
    // 它再按自己那份 QTextDocument（与画布字形有 ~1px 差异、且只装一行）
    // 反算行号 —— 软换行的行就会"点下一行却落进上一行"，拖选也起不来。
    // 提到最上层后所有鼠标输入都走画布命中（和画出来的同一份 doc），
    // 键盘 / 输入法仍由 TextEdit 负责（它照样能拿到焦点）。
    // 拖选活动端命中：把锚点交给画布，由它按指针相对锚点的左右方向取落点。
    // 向左拖取指针所在字的左边界（字跟着指针进选区），向右拖取最近边界。
    function dragHit(x, y) {
        if (!root.st)
            return { line: -1, pos: 0 };
        return canvas.dragHitAt(x, y, root.st.anchorLine, root.st.anchorOffset);
    }

    // 鼠标按下 / 触摸轻点的共用落点逻辑。
    // 触摸时不能按下就执行：手指按下若立刻 openInlineEditor，滚动文档会先弹键盘。
    // 触摸路径（onReleased）不传事件对象，直接给坐标走 pressAtXY —— 见那里的注释。
    function pressAt(m) {
        root.pressAtXY(m.x, m.y, m.button === Qt.RightButton,
                       (m.modifiers & Qt.ShiftModifier) !== 0);
    }

    function pressAtXY(x, y, rightButton, shift) {
        // 兜底：命中吃 NaN 时 xToCursor 会给出莫名其妙的列号（实测是行首 / 越界值）。
        // 触摸路径真的漏过 x（touchStartX 未声明），所以入口处必须挡一道。
        if (!isFinite(x)) x = root.textLeft;
        if (!isFinite(y)) return;
        const line = canvas.lineAtY(y);
        // 折叠箭头：点它只折叠/展开，不动光标
        if (x >= root.textLeft - 26 && x <= root.textLeft - 2 && root.canFold(line)) {
            // 记下"这一下是折叠加点击"，松手时别再走"重开内联编辑器 +
            // ensureCaretVisible" —— 光标若还停在别处（尤其第 0 行），
            // ensureCaretVisible 会把视图滚回光标那里，表现就是"点折叠跳回第一行"。
            root.foldClick = true;
            root.toggleFold(line);
            return;
        }
        root.foldClick = false;
        if (rightButton) {
            root.openContextMenu(x, y);
            return;
        }
        // 行号槽：点行号选整行
        if (x < root.textLeft) {
            if (root.st) {
                root.st.selectRange(line, 0, line, canvas.rowHeight(line) > 0
                                    ? root.modelRef.lineLength(line) : 0);
                root.st.editorHasFocus = true;
            }
            root.openInlineEditor(line, 0, !root.mobileGated);
            root.showSoftInput();
            return;
        }
        const p = canvas.hitAt(x, y, false);
        if (p.line < 0) return;
        const hitLine = p.line;
        const off = p.pos;
        if (root.st) {
            root.st.focusLine = hitLine;
            root.st.selecting = false;
            if (shift && root.st.hasSelection) {
                // Shift+点击：从已有选区的固定端扩到落点，不重置锚点
                root.st.extendTo(hitLine, off);
            } else {
                // 普通按下：把锚点（anchor）落在点击处；随后鼠标移动就从这个锚点
                // 一路拖到指针位置（见 onPositionChanged），松手即得到一段选区。
                root.st.resetSelection(hitLine, off);
            }
            root.st.editorHasFocus = true;
        }
        root.openInlineEditor(hitLine, off, !root.mobileGated);
        // 落点后"把光标带回可见区"：
        // 移动端传 soft=true —— 手指点的地方本来就是看得见的，再来一次自动滚动只会在
        // 墨水屏上造成"屏幕还停在旧的一帧、视图其实已经挪了几十像素"，下一次点按的
        // 命中就会整体偏掉，看起来就是"光标落点乱跳"。只有整行完全看不见（被键盘顶出去）
        // 时才滚。桌面保持原来的行为。
        root.ensureCaretVisible(hitLine, Tokens.mobile);
        root.showSoftInput();
    }

    // 惯性滚动：松手后速度按 0.92 衰减，到边缘自动停。
    Timer {
        id: flickTimer
        interval: 16
        repeat: true
        running: false
        onTriggered: {
            if (Math.abs(root.flickV) < 8) {
                root.flickV = 0;
                stop();
                return;
            }
            const before = root.contentY;
            root.setScrollY(before + root.flickV);
            if (Math.abs(root.contentY - before) < 0.5) {
                root.flickV = 0;
                stop();
                return;
            }
            root.flickV *= 0.92;
        }
    }

    MouseArea {
        id: mouse
        z: 20
        anchors.fill: parent
        anchors.rightMargin: 12
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: root.hoverFold ? Qt.PointingHandCursor : Qt.IBeamCursor
        hoverEnabled: true
        property int hoverLine: -1
        // 落在折叠箭头命中区（行号槽右缘那一小方块）上
        readonly property bool onFoldZone: hoverLine >= 0 && mouse.x >= root.textLeft - 26
                                            && mouse.x <= root.textLeft - 2
                                            && root.canFold(hoverLine)
        onPositionChanged: (m) => {
            // ---- 触摸：拖动 = 滚动；长按后拖动 = 扩选 ----
            if (root.touchTracking) {
                const dy = m.y - root.touchLastY;
                if (!root.touchScrolling && !root.touchLongPressed
                        && Math.abs(m.y - root.touchStartY) > 10) {
                    root.touchScrolling = true;
                    root.flickV = -dy;
                    if (root.st)
                        root.st.selecting = false;
                    root.closeInlineEditor();
                }
                if (root.touchScrolling) {
                    root.setScrollY(root.contentY - dy);
                    root.touchLastY = m.y;
                    root.flickV = root.flickV * 0.6 + (-dy) * 0.4;
                    return;
                }
                if (root.touchLongPressed && root.st) {
                    root.st.selecting = true;
                    if (root.touchLPActive) {
                        // 长按已经定住一个词：指针在词内保持整词；往词左扩时以词尾
                        // 为锚、往词右扩时以词头为锚，按住的词始终留在选区里。
                        const sL = root.touchLPStartLine;
                        const sO = root.touchLPStartOffset;
                        const eL = root.touchLPEndLine;
                        const eO = root.touchLPEndOffset;
                        const probe = canvas.hitAt(m.x, m.y, false);
                        if (probe.line >= 0) {
                            const before = probe.line < sL
                                    || (probe.line === sL && probe.pos < sO);
                            const after = probe.line > eL
                                    || (probe.line === eL && probe.pos > eO);
                            if (before) {
                                const p = canvas.dragHitAt(m.x, m.y, eL, eO);
                                if (p.line >= 0)
                                    root.st.selectRange(eL, eO, p.line, p.pos);
                            } else if (after) {
                                const p = canvas.dragHitAt(m.x, m.y, sL, sO);
                                if (p.line >= 0)
                                    root.st.selectRange(sL, sO, p.line, p.pos);
                            } else {
                                root.st.selectRange(sL, sO, eL, eO);
                            }
                        }
                    } else {
                        const p = root.dragHit(m.x, m.y);
                        if (p.line >= 0)
                            root.st.extendTo(p.line, p.pos);
                    }
                    root.touchLastY = m.y;
                    return;
                }
                root.touchLastY = m.y;
                return;
            }
            if (m.buttons & Qt.LeftButton) {
                if (!root.st) return;
                // 走远了就是拖选：这一下不算连击（否则"按下挪两像素再松开"会被当成双击）。
                if (Math.abs(m.x - root.pressX) > 4 || Math.abs(m.y - root.pressY) > 4)
                    root.pressMovedFar = true;
                root.dragX = m.x;
                root.dragY = m.y;
                // 行与行内 y 必须同源（画布的 hitAt 一次算完）：以前 lineAtY 走高度表、
                // rowTop 走上一帧画出来的位置，滚动 / 自动滚的间隙里两者错开，
                // yInLine 落到别的视觉行上 —— 拖选会"越拖越快"、一次跳好几行。
                // 末端按拖动方向取落点（见 dragHit）：向右拖离哪边近算哪边、跟手；
                // 向左拖取指针所在字的左边界，不把指针下面那个字漏在光标左侧。
                const p = root.dragHit(m.x, m.y);
                if (p.line < 0) return;
                // 按下时锚点已定（onPressed 的 resetSelection），这里只把活动端
                // （cursor）拖到指针处 —— 这就是"从光标起点一路拖到哪选到哪"。
                root.st.selecting = true;
                root.st.extendTo(p.line, p.pos);
                root.closeInlineEditor();
                // 拖到视口边缘 → 自动滚动（由 dragAutoTimer 推动）。
                // 触发带要窄：行从 padTop(10) 开始排，带太宽会把"第一行正文"包进去。
                const margin = 14;
                if (m.y < margin) root.setDragScrollDir(-1);
                else if (m.y > root.height - margin) root.setDragScrollDir(1);
                else root.setDragScrollDir(0);
                return;
            }
            // 悬停：让光标变成手形提示"这里能点折叠"
            mouse.hoverLine = canvas.lineAtY(m.y);
        }
        onExited: mouse.hoverLine = -1
        onPressed: (m) => {
            root.pressMovedFar = false;
            root.dblHandled = false;
            root.pressX = m.x;
            root.pressY = m.y;
            flickTimer.stop();
            root.flickV = 0;
            // 手指按下先只记账：拖动要能变成滚动，不能一按就开键盘。
            // 移动端一律按触摸处理：Android 上合成出来的指针事件，device.type
            // 有可能报成 Mouse（电磁笔面板 / 个别 ROM 就是这样），只按类型判会让
            // "拖动 = 滚动"整条路径失效 —— 表现就是手指一拖变成选字、页面滑不动。
            const touch = Tokens.mobile
                          || (m.device && m.device.type !== PointerDevice.Mouse);
            if (touch) {
                root.touchTracking = true;
                root.touchScrolling = false;
                root.touchLongPressed = false;
                root.touchLPActive = false;
                root.touchStartX = m.x;
                root.touchStartY = m.y;
                root.touchLastY = m.y;
                root.touchStartContentY = canvas.contentY;
                const line = canvas.lineAtY(m.y);
                root.touchFoldZone = m.x >= root.textLeft - 26 && m.x <= root.textLeft - 2
                                      && root.canFold(line);
                return;
            }
            root.pressAt(m);
        }
        onPressAndHold: (m) => {
            if (!root.touchTracking)
                return;
            // 长按 = 选词；先不打开内联编辑器（避免弹键盘），拖动即可扩选。
            // 注意：信号参数默认名也叫 mouse，不显式写 (m) 的话这里的 mouse 是
            // 事件对象而不是 MouseArea 的 id，mouse.mouseX 会变成 undefined ——
            // 命中坐标被当成 (0, 0)，长按就变成选中"文档开头到按点"。
            root.touchLongPressed = true;
            root.touchScrolling = false;
            root.touchLPActive = false;
            const px = root.touchStartX;
            const py = root.touchStartY
                       + (root.touchStartContentY - canvas.contentY);
            const line = canvas.lineAtY(py);
            // 行号槽长按 = 选整行；正文长按 = 选词。
            const s = px < root.textLeft
                    ? canvas.selectionInLine(line, 0, 3)
                    : canvas.selectionAt(px, py, 2);
            if (s && s.line >= 0 && root.st) {
                root.st.selectRange(s.anchorLine, s.anchorOffset,
                                    s.cursorLine, s.cursorOffset);
                root.st.focusLine = s.cursorLine;
                root.st.editorHasFocus = true;
                root.st.selecting = true;
                root.touchLPActive = (s.anchorLine !== s.cursorLine)
                        || (s.anchorOffset !== s.cursorOffset);
                root.touchLPStartLine = s.anchorLine;
                root.touchLPStartOffset = s.anchorOffset;
                root.touchLPEndLine = s.cursorLine;
                root.touchLPEndOffset = s.cursorOffset;
            }
        }
        onReleased: (m) => {
            root.setDragScrollDir(0);
            // ---- 触摸：滚动 / 长按 / 轻点三种收尾 ----
            if (root.touchTracking) {
                root.touchTracking = false;
                const wasScrolling = root.touchScrolling;
                root.touchScrolling = false;
                if (wasScrolling) {
                    // 墨水屏没有惯性滚动：松手后继续逐帧重绘就是拖影。
                    if (!Tokens.eink && Math.abs(root.flickV) > 6)
                        flickTimer.restart();
                    return;
                }
                if (root.touchLongPressed) {
                    root.touchLongPressed = false;
                    root.touchLPActive = false;
                    if (root.st)
                        root.st.selecting = false;
                    return;
                }
                // 落光标一律用**按下点**，不用松手点的坐标。
                // Android 把触摸合成成鼠标事件，release 那一拍的坐标并不保证等于
                // 手指抬起的位置（输入法刚抢过事件、手势被系统重采样过都会漂），
                // 用 release 坐标就会出现"点这一行、光标落到别的行/别的字上，而且
                // 毫无规律"。按下点在 onPressed 里存着，且没滚动时它就是用户指的地方。
                // 视口如果在按下之后被程序性滚动过（ensureCaretVisible 等），
                // 把按下点按内容位移补偿回来：文档坐标 Y = 视口 y + contentY 不变。
                const tapX = root.touchStartX;
                const tapY = root.touchStartY
                             + (root.touchStartContentY - canvas.contentY);
                // 折叠箭头在触摸时也延后到松手：按下折叠会让扩选手势没机会开始。
                if (root.touchFoldZone) {
                    root.touchFoldZone = false;
                    const line = canvas.lineAtY(tapY);
                    if (root.canFold(line)) {
                        root.toggleFold(line);
                        return;
                    }
                }
                root.pressAtXY(tapX, tapY, false);
                // 轻点也要数连击：双击选词 / 三击选行。
                if (tapX >= root.textLeft) {
                    const now = Date.now();
                    const dblMs = canvas.doubleClickInterval();
                    if (now - root.lastClickMs <= dblMs
                            && Math.abs(tapX - root.lastClickX) <= 6
                            && Math.abs(tapY - root.lastClickY) <= 6) {
                        root.clickStreak += 1;
                    } else {
                        root.clickStreak = 1;
                    }
                    root.lastClickMs = now;
                    root.lastClickX = tapX;
                    root.lastClickY = tapY;
                    if (root.clickStreak === 2) {
                        root.applyClickSelection(tapX, tapY, 2);
                        return;
                    }
                    if (root.clickStreak >= 3) {
                        root.clickStreak = 0;
                        root.applyClickSelection(tapX, tapY, 3);
                        return;
                    }
                }
                return;
            }
            // 折叠箭头那一下：onPressed 里已经折好，松手不要再动光标 / 滚动
            // （光标可能停在远处，ensureCaretVisible 会把视图拽回去）。
            if (root.foldClick) {
                root.foldClick = false;
                return;
            }
            // 右键松手：菜单已在 onPressed 弹出，这里不能再动光标 / 重开编辑器
            if (m.button !== Qt.LeftButton) return;
            if (!root.st) return;
            root.st.selecting = false;
            // 双击 / 三击（自己数连击，理由见 root 的属性注释）：行号槽点击
            // 和拖选不算；判到了就把选区交给 C++ 的词 / 行边界，然后走人
            // —— applySelection 里已经做了 openInlineEditor + 光标可见性。
            if (root.dblHandled) {
                // 这一拍已经由 onDoubleClicked 选好词了：只补记账（让第三下能
                // 接成"选整行"），绝不再数一次 —— 数了就是双击变整行。
                root.dblHandled = false;
                root.clickStreak = 2;
                root.lastClickMs = Date.now();
                root.lastClickX = m.x;
                root.lastClickY = m.y;
            } else if (!root.pressMovedFar && m.x >= root.textLeft) {
                const now = Date.now();
                const dblMs = canvas.doubleClickInterval();
                if (now - root.lastClickMs <= dblMs
                        && Math.abs(m.x - root.lastClickX) <= 6
                        && Math.abs(m.y - root.lastClickY) <= 6) {
                    root.clickStreak += 1;
                } else {
                    root.clickStreak = 1;
                }
                root.lastClickMs = now;
                root.lastClickX = m.x;
                root.lastClickY = m.y;
                if (root.clickStreak === 2) {
                    root.applyClickSelection(m.x, m.y, 2);
                    return;
                }
                if (root.clickStreak >= 3) {
                    root.clickStreak = 0;
                    root.applyClickSelection(m.x, m.y, 3);
                    return;
                }
            }
            // 拖选过程中 closeInlineEditor() 已把内联编辑器关掉，这里不能再因
            // inlineOpen=false 就提前返回（否则松手后编辑器不回来、键盘用不了）。
            // 落回活动端（光标端），键盘接着可用；有选区时 openInlineEditor 不会挪插入点。
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
            if (root.st.hasSelection)
                root.st.editorHasFocus = true;
            root.ensureCaretVisible(root.st.cursorLine);
        }
        // 双击选词 / 三击选行：边界全由 C++ 判（selectionAt → WordUnderCursor
        // → QTextBoundaryFinder）。QML 只把"点中了谁"交给 EditorState，
        // 不再把内联 TextEdit 挪过去 selectWord() 再读回来。
        onDoubleClicked: (m) => {
            if (m.button !== Qt.LeftButton) return;
            root.applyClickSelection(m.x, m.y, 2);
            // 让"第三下"接得上：双击已经算一次连击了；同时告诉紧随其后的
            // release "这一拍别重复计数"（否则 2 → 3，双击变成选整行）。
            root.clickStreak = 2;
            root.dblHandled = true;
        }
        // 三击不再看 onClicked 的 mouse.clickCount —— Qt 6 的 QQuickMouseEvent
        // 根本没有这个属性（`undefined >= 3` 永远是假，这条分支从来没生效过）。
        // 三击统一由上面 onReleased 里的 clickStreak 数出来。
    }

    // 滚轮把内容滚走了、指针没动：拖选的末端要按同一个视口 y 重新命中，
    // 否则"按住拖 + 滚轮"时选区停在原地，鼠标一动就猛窜一截。
    Connections {
        target: canvas
        function onContentYChanged() {
            if (!root.st || !root.st.selecting || !mouse.pressed) return;
            const p = root.dragHit(root.dragX, root.dragY);
            if (p.line >= 0)
                root.st.extendTo(p.line, p.pos);
        }
    }

    // 折叠箭头命中判定（与画布 drawFoldArrow 的落点一致）
    property bool hoverFold: mouse.containsMouse && mouse.hoverLine >= 0
                             && mouse.onFoldZone
    // 这一下按下是"点折叠箭头"：松手时跳过重开内联编辑器 / ensureCaretVisible。
    property bool foldClick: false
    // 拖选到视口边缘时的自动滚动方向（-1 上 / 0 停 / 1 下）与当前指针位置
    property int dragScrollDir: 0
    // 自动滚要先"按住一会儿"才启动：单击 / 刚按下时的 1px 抖动不该把内容拽走，
    // 否则"点在上一行的空白处"内容一滚、光标就落到下一行去了（用户 2026-12-05 报）。
    property int dragEdgeHold: 0
    property real dragX: 0
    property real dragY: 0
    function setDragScrollDir(d) {
        if (d !== dragScrollDir) {
            dragScrollDir = d;
            dragEdgeHold = 0;
        }
    }
    Timer {
        id: dragAutoTimer
        interval: 40
        repeat: true
        running: root.dragScrollDir !== 0 && mouse.pressed
        onTriggered: {
            if (!root.st) return;
            if (root.dragEdgeHold < 4) {
                root.dragEdgeHold++;
                return;
            }
            root.setScrollY(canvas.contentY + root.dragScrollDir * 18);
            // 指针位置没动、内容却滚了：用同一个视口 y 重新命中行，扩选区。
            // 走 posAt（行与行内 y 同源），否则刚滚完这一帧还没重画，
            // 行顶还是滚动前的位置，命中会落到别的视觉行上。
            const p = root.dragHit(root.dragX, root.dragY);
            if (p.line < 0) return;
            root.st.extendTo(p.line, p.pos);
        }
    }
    function canFold(line) {
        return line >= 0 && line < root.count && canvas.foldEndLine(line) >= 0;
    }
    // 上一 / 下一可见行（跳过折叠隐藏的行），方向键与 Home/End 跨行用
    function prevVisible(from) {
        let i = from - 1;
        while (i > 0 && root.st && root.st.isHidden(i)) --i;
        return Math.max(0, i);
    }
    function nextVisible(from) {
        let i = from + 1;
        const last = root.count - 1;
        while (i < last && root.st && root.st.isHidden(i)) ++i;
        return Math.min(last, i);
    }
    function toggleFold(line) {
        if (!root.modelRef || !canFold(line)) return;
        const first = root.modelRef.blockFirstLine(line);
        root.modelRef.setCollapsed(first, !root.modelRef.isCollapsed(first));
        root.closeInlineEditor();
        if (root.st && root.st.isHidden(root.st.cursorLine))
            root.st.moveTo(first, 0);
    }
    // 一次点击的完整选区语义：词 / 行边界由画布（C++）判，这里只负责落到
    // EditorState 并让内联编辑器跟上。clickCount：1 落点 / 2 选词 / 3 选整行。
    function applySelection(s) {
        if (!root.st || !s || s.line < 0) return;
        root.st.selectRange(s.anchorLine, s.anchorOffset, s.cursorLine, s.cursorOffset);
        root.st.editorHasFocus = true;
        root.openInlineEditor(s.cursorLine, s.cursorOffset, !root.mobileGated);
        root.ensureCaretVisible(s.cursorLine);
        root.showSoftInput();
    }
    function applyClickSelection(x, y, count) {
        root.applySelection(canvas.selectionAt(x, y, count));
    }
    // 自检入口：点行号槽选整行（按行号而不是坐标，探针/测试在用）
    function selectLineAt(line) {
        if (!root.st || !root.modelRef || line < 0 || line >= root.count) return;
        root.applySelection(canvas.selectionInLine(line, 0, 3));
    }
    // 自检入口：按 (行, 列) 选词（双击的语义，只是不用坐标寻址）
    function selectWordAt(line, off) {
        if (!root.st || !root.modelRef || line < 0 || line >= root.count) return;
        root.applySelection(canvas.selectionInLine(line, off, 2));
    }
    // 自检入口：在视图坐标 (x, y) 打开右键菜单
    function openContextMenuAt(x, y) { root.openContextMenu(x, y); }
    function openContextMenu(x, y) {
        if (!root.contextMenu || !root.st || !root.modelRef) return;
        // hitAt 直接给绝对偏移（行首 + 行内），不再在这里自己加一遍 lineStart
        const p = canvas.hitAt(x, y, false);
        if (p.line < 0) return;
        const line = p.line;
        const off = p.pos;
        const abs = p.abs;
        // 右键点在自己的选区里 → 保留选区；点在别处 → 落光标
        if (!(root.st.hasSelection && abs >= root.st.selBegin() && abs <= root.st.selEnd()))
            root.st.moveTo(line, off);
        const at = root.mapToItem(null, x, y);
        root.contextMenu.openAt(at.x, at.y, root.st.context());
    }

    // soft = true：只有整行完全在视口外才滚。点按落光标用它 —— 点的地方一定看得见，
    // 再滚一次等于把"用户看到的位置"和"命中用的位置"拆开（墨水屏刷新慢时尤其明显）。
    function ensureCaretVisible(line, soft) {
        if (line < 0) return;
        // 首帧前视口高度还是 0：此时按 bottom > 0 去"露出光标"会把首行直接滚出视口
        // （启动后编辑栏无端停在 53px 处）。等视口有真实高度再处理。
        if (canvas.viewportH <= 0.5) return;
        // 软换行的行可能有好几百像素高：只保证**光标所在视觉行**在视口里，
        // 不能按整行外框判断。以前外框顶被贴底视图裁掉一点，PageDown 刚钉底
        // 就被这里当成"看不见"往上滚，一页页按到底就反复回弹（钉底又被解除）。
        const yTop = canvas.rowTop(line);
        let top = yTop;
        let bottom = yTop + Math.max(20, canvas.rowHeight(line));
        if (root.st && line === root.st.cursorLine) {
            const cy = yTop + 4 + Math.max(0, canvas.caretYInLine(line, root.st.cursorOffset));
            const ch = Math.max(12, AppSettings.editorFontPixelSize * 1.5);
            top = cy;
            bottom = cy + ch;
        }
        if (soft) {
            if (bottom < 0)
                setScrollY(canvas.contentY + top - 8);
            else if (top > canvas.viewportH)
                setScrollY(canvas.contentY + (bottom - canvas.viewportH) + 8);
            return;
        }
        if (top < 0)
            setScrollY(canvas.contentY + top - 8);
        else if (bottom > canvas.viewportH)
            setScrollY(canvas.contentY + (bottom - canvas.viewportH) + 8);
    }

    // ---- 唯一的内联编辑器（只存在一个） ----
    property bool inlineOpen: false
    property int inlineLine: -1
    // **安卓走"输入法空壳"**：平台输入法（QAndroidInputContext）自己缓存了一份
    // "当前文本 + 光标偏移"，我们换行换文本时它不会重新取，下一次 setComposingText
    // 还按旧长度替换 —— 实测点第 5 行中间敲 ZZ，第 5 行开头 20 个字（正好等于上一
    // 行文本长度）被顶掉，用户看到的就是"光标只能停在行首、点不进行里"。
    // reset() / update(ImQueryAll) / 重开输入连接都试过，都不可靠。
    // 现在这个 TextEdit 在安卓上**文本永远是空字符串、光标永远在 0**，于是它内部
    // 所有越界偏移都被夹到 0；落字位置由我们自己按 EditorState 决定 —— 提交上来的
    // 文字（editor.text）直接 insertText 到真实光标处，再把空壳清空。
    // 桌面不受影响：仍然整行回写（那条路一直是对的）。
    readonly property bool imeSink: Tokens.mobile
    property bool sinkClearing: false
    // 桌面端输入面同步保护：程序改 editor.text / cursorPosition 时别被
    // onTextChanged 当成用户输入再回写一遍；同时记下输入前的行文本和本地
    // 插入点，输入法提交（尤其有选区时）靠它从 editor.text 反推出提交串。
    property bool syncingEditor: false
    property string editorBaseText: ""
    property int editorBaseCursor: 0
    // 桌面端选中文字后开始输入法预编辑：第一个预编辑字符到来时先把选区从
    // 文档里删掉（光标落到选区起点），画布上的预编辑串就会立刻出现在原选区
    // 位置、选区高亮也随之消失；提交时再把上屏文字插到该处。内联 TextEdit
    // 自己的文本不能动（改它会被 QQuickTextEdit 当成取消组合），它的提交串
    // 仍按 editorBaseText/editorBaseCursor 反推。
    property bool selectionComposing: false
    function beginCompositionReplace() {
        if (root.imeSink || root.selectionComposing || !root.inlineOpen
            || !root.st || !root.modelRef)
            return;
        if (!root.st.hasSelection || editor.preeditText.length === 0)
            return;
        root.selectionComposing = true;
        root.st.backspace();
        root.inlineLine = root.st.cursorLine;
        root.kickCaret();
    }
    function finishSelectionComposing() {
        if (!root.selectionComposing || editor.inputMethodComposing)
            return;
        // 提交事件若改了本地文本，由 onTextChanged 负责收尾。
        if (editor.text !== root.editorBaseText)
            return;
        // 取消预编辑（Esc 等）没走 onTextChanged：模型里选区已经删掉了，
        // 内联 TextEdit 还停在旧行，必须重新对齐，否则下一次输入会把旧行回写回去。
        root.selectionComposing = false;
        if (root.st)
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
    }
    function takeEditorInsert(nowText) {
        const old = root.editorBaseText;
        const at = Math.max(0, Math.min(root.editorBaseCursor, old.length));
        const head = old.slice(0, at);
        const tail = old.slice(at);
        if (nowText.length >= head.length + tail.length
            && nowText.startsWith(head) && nowText.endsWith(tail)) {
            return nowText.slice(at, nowText.length - tail.length);
        }
        // 兜底：按最长公共前后缀求差异，防止某些输入法一次事件里顺带删字。
        let p = 0;
        const maxP = Math.min(old.length, nowText.length);
        while (p < maxP && old.charCodeAt(p) === nowText.charCodeAt(p)) ++p;
        let s = 0;
        const maxS = Math.min(old.length - p, nowText.length - p);
        while (s < maxS
               && old.charCodeAt(old.length - 1 - s)
                  === nowText.charCodeAt(nowText.length - 1 - s)) ++s;
        return nowText.slice(p, nowText.length - s);
    }
    function openInlineEditor(line, off, activate) {
        if (line < 0 || line >= root.count) return;
        if (activate === undefined)
            activate = true;
        const text = root.modelRef ? root.modelRef.lineText(line) : "";
        const want = Math.max(0, Math.min(off, text.length));
        root.inlineLine = line;
        root.inlineOpen = true;
        if (!root.imeSink) {
            root.syncingEditor = true;
            editor.text = text;
            editor.cursorPosition = want;
            root.editorBaseText = editor.text;
            root.editorBaseCursor = editor.cursorPosition;
            root.syncingEditor = false;
        } else if (editor.text.length > 0) {
            root.clearSink();
        }
        // 光标状态也要跟着落到这一行：否则画布仍在原来那行画光标，
        // 而这一行的文字由内联编辑器画 —— 看起来就像"点哪行，光标没动、那行浮起来"。
        if (root.st) {
            root.st.focusLine = line;
            if (!root.st.hasSelection) {
                // 没有选区时把插入点也搬过去（focusLine 只管焦点，不管光标）
                root.st.anchorLine = line;
                root.st.anchorOffset = want;
                root.st.cursorLine = line;
                root.st.cursorOffset = want;
            }
        }
        // 安卓只读态：只摆位置，不拿焦点 —— TextEdit 一旦 activeFocus，
        // 之后随便点个按钮 / 关个弹窗，系统都会把输入法重新顶出来。
        if (activate)
            editor.forceActiveFocus();
        root.kickCaret();
    }
    // 把空壳的内容清掉（不要触发 onTextChanged 的落字逻辑）
    function clearSink() {
        root.sinkClearing = true;
        root.syncingEditor = true;
        editor.text = "";
        editor.cursorPosition = 0;
        root.editorBaseText = "";
        root.editorBaseCursor = 0;
        root.syncingEditor = false;
        root.sinkClearing = false;
    }
    function closeInlineEditor() {
        root.inlineOpen = false;
    }
    // 安卓：用户手指轻点正文 / 行号槽时，显式再请求一次软键盘弹出。
    // 系统返回键收起输入法后，内联 TextEdit 仍然是 activeFocus 状态，上面的
    // forceActiveFocus() 不会产生新的 focusIn（因而不会触发 inputMethod()->show()），
    // 表现就是"键盘收起后再点正文，键盘再也不弹；切去预览再回来才会弹"。
    // 桌面 imeSink=false，直接跳过。
    function showSoftInput(force) {
        if (!root.imeSink || !root.inlineOpen) return;
        // 只读态下不许任何路径把键盘顶出来；只有「编辑」按钮传 force=true。
        if (root.mobileGated && force !== true) return;
        Qt.inputMethod.show();
        AppController.showSoftKeyboard();
    }
    // 进入 / 退出移动端编辑态（由 DualLineView 的 mobileEditMode 驱动）。
    // 进入：光标留在原处，拿焦点并弹键盘；退出：放掉焦点、收起键盘，
    // 光标本身仍由画布画着，用户还能接着拖选 / 滚动。
    function enterEditMode() {
        const l = Math.max(0, root.st ? root.st.focusLine : 0);
        root.openInlineEditor(l, root.st ? root.st.cursorOffset : 0);
        root.kickCaret();
        root.showSoftInput(true);
    }
    function leaveEditMode() {
        root.blurEditor();
        root.closeInlineEditor();
    }
    // 清掉内联 TextEdit 的焦点并收起软键盘。打开设置抽屉 / 浮层时调用：
    // 不拿走焦点的话，Popup 关闭时把焦点还给 TextEdit，其 focusIn 会触发
    // inputMethod()->show()，设置一弹键盘也跟着弹（安卓反馈 2026-12-16）。
    function blurEditor() {
        if (editor.activeFocus)
            editor.focus = false;
        Qt.inputMethod.hide();
    }

    // ---- 按键分发：Ctrl 组合 / 编辑键 / 移动键，各自返回"是否已处理" ----
    // 可打印字符（含空格）的判据：不含控制字符。带控制字符的组合（Tab / Enter 等）
    // 已经在 handleEditKey 里处理掉了，走到这里还带控制符就别当文字插。
    function typeable(t) {
        for (let i = 0; i < t.length; ++i) {
            const c = t.charCodeAt(i);
            if (c < 0x20 || c === 0x7f)
                return false;
        }
        return true;
    }
    // 全选 / 复制 / 剪切 / 粘贴 / 撤销必须交给 EditorState（跨行选区与 C++ 撤销栈都在那边），
    // 不截下来 TextEdit 会按自己那一行的局部文本处理。
    function handleCtrlKey(e) {
        if (!(e.modifiers & Qt.ControlModifier)) return false;
        if (e.key === Qt.Key_A) root.st.selectAll();
        else if (e.key === Qt.Key_C) root.st.copy();
        else if (e.key === Qt.Key_X) {
            root.st.cut();
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
        } else if (e.key === Qt.Key_V) {
            root.st.paste();
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
        } else if (e.key === Qt.Key_Z) {
            if (e.modifiers & Qt.ShiftModifier) root.st.redo();
            else root.st.undo();
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
            root.ensureCaretVisible(root.st.cursorLine);
        } else if (e.key === Qt.Key_Y) {
            root.st.redo();
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
            root.ensureCaretVisible(root.st.cursorLine);
        } else {
            return false;
        }
        return true;
    }

    function handleEditKey(e) {
        if (e.key === Qt.Key_Return || e.key === Qt.Key_Enter) {
            root.st.insertText("\n");
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
            root.ensureCaretVisible(root.st.cursorLine);
            return true;
        }
        if (e.key === Qt.Key_Backspace) {
            // 有选区（含跨行选区）时无条件走 EditorState：内联 TextEdit 只装得下光标那一行，
            // 它自己的退格只会删这一行的局部字符，跨行选区永远删不掉。
            if (!(root.st.hasSelection || editor.cursorPosition === 0)) return false;
            root.st.backspace();
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
            root.ensureCaretVisible(root.st.cursorLine);
            return true;
        }
        if (e.key === Qt.Key_Delete) {
            if (!(root.st.hasSelection || editor.cursorPosition >= editor.text.length)) return false;
            root.st.del();
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
            return true;
        }
        if (e.key === Qt.Key_Tab) {
            root.st.tab();
            root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
            return true;
        }
        if (e.key === Qt.Key_Escape) {
            if (!root.st.hasSelection) return false;
            root.st.clearSelection();
            return true;
        }
        return false;
    }

    function handleMoveKey(e) {
        const shift = (e.modifiers & Qt.ShiftModifier) !== 0;
        if (e.key === Qt.Key_Up || e.key === Qt.Key_Down) {
            const d = e.key === Qt.Key_Up ? -1 : 1;
            const l = root.st.cursorLine + d;
            if (l >= 0 && l < root.count) {
                const x = canvas.caretX(root.st.cursorLine, root.st.cursorOffset);
                // 上下移动是按"同一像素列"找落点，用 nearest（离哪边近算哪边），
                // 和点击用的"落在字符左边缘"区分开：长行短行来回按 ↑↓ 才不会越走越偏。
                const off = canvas.offsetAt(l, x, 2, true);
                root.st.moveOrExtend(l, off, shift);
                root.openInlineEditor(l, off);
                root.ensureCaretVisible(l);
            }
            return true;
        }
        if (e.key === Qt.Key_PageUp || e.key === Qt.Key_PageDown) {
            // 翻页：视口先滚一页，光标留在**同一个屏幕高度**的那一行。
            // 只"光标跳 N 行、视图跟着走一行"翻不到新内容；反过来只滚视图不动光标，
            // 再按一下又会被 ensureCaretVisible 拽回来。
            const line = root.st.cursorLine;
            const off = root.st.cursorOffset;
            const sameY = Math.max(0, Math.min(canvas.viewportH - 1,
                canvas.rowTop(line) + Math.max(0, canvas.caretYInLine(line, off))));
            const x = canvas.caretX(line, off);
            const before = canvas.contentY;
            const page = Math.max(24, canvas.viewportH - 24);
            root.setScrollY(before + (e.key === Qt.Key_PageUp ? -page : page));
            let l = canvas.lineAtY(sameY);
            // 已经到文档头 / 尾（包括这一次刚刚滚到钉底）：滚动被夹死，光标直接落到
            // 本页第一行 / 最后一行（和记事本一样，PageDown 在文末把光标送到末行）。
            // 只看 contentY 差值不够：钉底可能有残差，必须认 canvas.pinEnd，否则
            // lineAtY(sameY) 落进贴底视图最上面那条被裁掉的行，ensureCaretVisible
            // 会把刚钉好的底又解开，表现就是"按到底回弹一下"。
            if (Math.abs(canvas.contentY - before) < 0.5
                    || (e.key === Qt.Key_PageDown && canvas.pinEnd))
                l = e.key === Qt.Key_PageUp ? 0 : canvas.lineAtY(Math.max(0, canvas.viewportH - 1));
            if (l >= 0 && l < root.count) {
                const to = canvas.offsetAt(l, x, 2, true);
                root.st.moveOrExtend(l, to, shift);
                root.openInlineEditor(l, to);
                root.ensureCaretVisible(l);
            }
            return true;
        }
        if (e.key === Qt.Key_Home) {
            root.st.moveOrExtend(root.st.cursorLine, 0, shift);
            root.openInlineEditor(root.st.cursorLine, 0);
            return true;
        }
        if (e.key === Qt.Key_End) {
            const len = editor.text.length;
            root.st.moveOrExtend(root.st.cursorLine, len, shift);
            root.openInlineEditor(root.st.cursorLine, len);
            return true;
        }
        if (e.key === Qt.Key_Left) {
            // 行内左移；行首再往左跳到上一可见行行尾。有选区且没按 Shift → 收拢到选区头。
            const line = root.st.cursorLine;
            const off = editor.cursorPosition;
            let tl = line, to = off;
            if (!shift && root.st.hasSelection) {
                tl = root.st.startLine;
                to = root.st.startOffset;
            } else if (off > 0) {
                to = off - 1;
            } else if (line > 0) {
                tl = root.prevVisible(line);
                to = root.modelRef.lineLength(tl);
            }
            root.st.moveOrExtend(tl, to, shift);
            root.openInlineEditor(tl, to);
            root.ensureCaretVisible(tl);
            return true;
        }
        if (e.key === Qt.Key_Right) {
            const line = root.st.cursorLine;
            const off = editor.cursorPosition;
            let tl = line, to = off;
            if (!shift && root.st.hasSelection) {
                tl = root.st.endLine;
                to = root.st.endOffset;
            } else if (off < editor.text.length) {
                to = off + 1;
            } else if (line < root.count - 1) {
                tl = root.nextVisible(line);
                to = 0;
            }
            root.st.moveOrExtend(tl, to, shift);
            root.openInlineEditor(tl, to);
            root.ensureCaretVisible(tl);
            return true;
        }
        return false;
    }

    TextEdit {
        id: editor
        objectName: "inlineEditor"
        visible: root.inlineOpen
        // 安卓（imeSink）：空壳贴住光标，输入法的预编辑串才会画在光标处（而不是行首）
        x: root.imeSink ? root.sinkX() : root.textLeft
        width: root.imeSink
               ? root.sinkWidth()
               : Math.max(40, canvas.colWidth)
        y: root.imeSink ? root.sinkY() : (root.inlineOpen ? root.inlineY(root.inlineLine) : 0)
        height: root.imeSink
                ? Math.max(24, AppSettings.editorFontPixelSize * 2)
                : (root.inlineOpen ? root.inlineH(root.inlineLine) : 0)
        textFormat: TextEdit.PlainText
        wrapMode: TextEdit.Wrap
        selectByMouse: false
        font.family: AppSettings.editorFont
        font.pixelSize: AppSettings.editorFontPixelSize
        // 文字始终由画布画（包括输入法组合串，见上面的 composing* 绑定）：
        // 这个 TextEdit 只做输入面，平时把字设成全透明，免得和画布叠出重影，
        // 也避免 QQuickTextEdit 与 QTextDocument 的纵向栅格差造成整行跳动。
        color: "transparent"
        selectionColor: "transparent"
        selectedTextColor: "transparent"
        cursorDelegate: Item { width: 0; height: 0 }
        cursorVisible: false
        clip: true
        onTextChanged: {
            if (root.syncingEditor) return;
            // 安卓空壳：输入法提交上来的这段字，落到 EditorState 的真实光标处，
            // 然后把自己清空（清空这一拍要挡住，否则递归落字）。
            if (root.imeSink) {
                if (root.sinkClearing) return;
                const add = editor.text;
                if (add.length === 0 || !root.modelRef || !root.st) return;
                root.clearSink();
                if (add === "\n" || add === "\r")
                    root.st.newline();
                else
                    root.st.insertText(add.replace(/\r\n?/g, "\n"));
                root.inlineLine = root.st.cursorLine;
                root.kickCaret();
                root.ensureCaretVisible(root.st.cursorLine, Tokens.mobile);
                return;
            }
            if (!root.inlineOpen || !root.modelRef) return;
            // 预编辑开始时就已删掉了选区：提交串插到当前光标（原选区起点）。
            if (root.selectionComposing) {
                if (root.st && editor.text !== root.editorBaseText) {
                    const add = root.takeEditorInsert(editor.text).replace(/\r\n?/g, "\n");
                    root.selectionComposing = false;
                    if (add.length > 0)
                        root.st.insertText(add);
                    root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
                    root.ensureCaretVisible(root.st.cursorLine);
                    root.kickCaret();
                }
                return;
            }
            const line = root.inlineLine;
            if (line < 0 || line >= root.modelRef.count) return;
            const old = root.modelRef.lineText(line);
            if (old === editor.text) return;
            // **有选区时，任何绕过 Keys.onPressed 的输入（直接上屏 / 表情面板 /
            // 未走预编辑的输入法提交）都必须走 EditorState.insertText 替换选区**。
            // 内联 TextEdit 只装得下光标那一行，它把提交串插在自己本地插入点
            // （选区末端）后由这里整行回写，会变成"选区没删、字插在末尾"。
            if (root.st && root.st.hasSelection) {
                const add = root.takeEditorInsert(editor.text).replace(/\r\n?/g, "\n");
                if (add.length > 0)
                    root.st.insertText(add);
                root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
                root.ensureCaretVisible(root.st.cursorLine);
                root.kickCaret();
                return;
            }
            const start = root.modelRef.lineStart(line);
            root.modelRef.replaceRange(start, old.length, editor.text, true);
            if (root.st) {
                const pos = Math.min(editor.cursorPosition, editor.text.length);
                root.st.cursorLine = line;
                root.st.cursorOffset = pos;
                // 键入即收拢选区：anchor 必须跟到光标。否则每打一个字，刚打的那个字
                // 都落在 [anchor, cursor) 区间里，被画成"选中"高亮 —— 用户报的"边写边选中"。
                root.st.anchorLine = line;
                root.st.anchorOffset = pos;
            }
            root.editorBaseText = editor.text;
            root.editorBaseCursor = editor.cursorPosition;
        }
        Keys.onPressed: (e) => {
            if (!root.st) return;
            if (root.handleCtrlKey(e)
                || root.handleEditKey(e)
                || root.handleMoveKey(e)) {
                e.accepted = true;
                return;
            }
            // **有选区时，可打印字符必须走 EditorState（替换选区）**。
            // 内联 TextEdit 只装得下光标那一行，它自己插入只会让 onTextChanged
            // 把整行原文回写一遍 —— 结果是选区还在原地、字插在选区末尾
            // （用户报的"选中一段再打空格，空格没落到该落的地方"）。
            if (root.st.hasSelection && !root.st.composing && !editor.inputMethodComposing
                && e.text.length >= 1 && root.typeable(e.text)) {
                root.st.insertText(e.text);
                root.openInlineEditor(root.st.cursorLine, root.st.cursorOffset);
                root.ensureCaretVisible(root.st.cursorLine);
                e.accepted = true;
            }
        }
        onCursorPositionChanged: {
            // 光标一动就重新亮起并重新计时，别让闪烁相位停在"灭"上
            root.kickCaret();
            if (root.syncingEditor) return;
            // 安卓空壳的光标永远在 0，真实插入点在 EditorState，不能回写。
            if (root.imeSink) return;
            if (!root.st || !root.inlineOpen) return;
            // 输入法组合期间本地光标停在预编辑起点，不是真实插入点，别动 EditorState。
            if (editor.inputMethodComposing) return;
            // 选区替换的提交途中本地光标会先跳到提交串末尾，也不能拿它挪真实插入点。
            if (root.selectionComposing) return;
            // 选区由 EditorState 管：本地光标只是跟着活动端走，不能拿它覆盖选区端点
            // （输入法提交时本地光标会先跳到提交串末尾，覆盖了就会删错范围）。
            if (root.st.hasSelection) return;
            root.st.cursorOffset = Math.min(cursorPosition, text.length);
            root.editorBaseCursor = root.st.cursorOffset;
            if (!root.st.selecting) {
                root.st.cursorLine = root.inlineLine;
                root.st.anchorLine = root.inlineLine;
                root.st.anchorOffset = root.st.cursorOffset;
            }
        }
        onPreeditTextChanged: root.beginCompositionReplace()
        onInputMethodComposingChanged: {
            if (inputMethodComposing)
                root.beginCompositionReplace();
            else if (root.selectionComposing)
                Qt.callLater(root.finishSelectionComposing);
        }
        onActiveFocusChanged: if (root.st) root.st.editorHasFocus = activeFocus
    }

    Component.onCompleted: {
        // 打开文档时编辑器就应该是可输入的：把唯一的内联 TextEdit 落在焦点行。
        // 安卓例外：默认只读，不拿焦点（否则之后点任何按钮都可能把输入法顶出来），
        // 等用户点悬浮「编辑」再进编辑态。
        if (root.count > 0) {
            const l = Math.max(0, root.st ? root.st.focusLine : 0);
            root.openInlineEditor(l, root.st ? root.st.cursorOffset : 0, !Tokens.mobile);
        }
    }

    // ---- 滚动条拖动（纯增量，contentY 即记账坐标） ----
    property bool dragging: false
    property real dragLastY: 0
    property real dragThumbH: 0
    property real dragK: 1
    property real dragLimit: 0
    property real dragAccY: 0
    onDraggingChanged: if (!root.dragging) root.refreshAnchor()

    // 与 SelfDrawnView 完全一致的拖动模型：指针比例即滑块比例，拖到底当场钉底，
    // 离开底立即释放并按活账上限精确落位，松手不做任何吸附/补偿跳转。
    property real dragP: 0
    property real dragGrabOff: -1
    property bool dragAtEnd: false

    function applyDragPixel(y) {
        const liveH = thumbH;
        const span = Math.max(1, track.height - liveH);
        const grab = dragGrabOff >= 0 ? Math.min(liveH, Math.max(0, dragGrabOff)) : liveH / 2;
        const p = Math.max(0, Math.min(1, (y - grab) / span));
        dragP = p;
        dragLimit = Math.max(1, canvas.scrollMax);
        dragAtEnd = p >= 0.9995;
        if (dragAtEnd) {
            if (!canvas.pinEnd)
                canvas.pinToEnd();
            else
                canvas.contentY = canvas.scrollMax;
            dragAccY = canvas.scrollMax;
        } else {
            const mx = Math.max(0, canvas.scrollMax);
            dragAccY = p * mx;
            if (canvas.pinEnd)
                canvas.releaseEnd();
            canvas.contentY = Math.min(mx, dragAccY);
        }
    }

    function beginScrollDrag(y) {
        const liveY = thumbY, liveH = thumbH;
        dragGrabOff = (y >= liveY - 4 && y <= liveY + liveH + 4) ? (y - liveY) : -1;
        dragP = liveY / Math.max(1, track.height - liveH);
        dragAtEnd = false;
        dragging = true;
        root.scrollDragStarted();
        root.closeInlineEditor();
        dragThumbH = liveH;
        dragLimit = Math.max(1, canvas.scrollMax);
        dragK = dragLimit / Math.max(1, track.height - liveH);
        dragAccY = canvas.contentY;
        dragLastY = y;
        applyDragPixel(y);
    }
    function dragScrollTo(y) {
        if (!dragging) return;
        dragLastY = y;
        applyDragPixel(y);
        root.refreshFirstLine();
        root.refreshAnchor();
        root.lineScrolled();
    }
    function dragToPixel(p) {
        if (!dragging) return;
        const span = Math.max(1, track.height - thumbH);
        const grab = dragGrabOff >= 0 ? dragGrabOff : thumbH / 2;
        applyDragPixel(Math.max(0, Math.min(1, p)) * span + grab);
        root.refreshFirstLine();
        root.refreshAnchor();
        root.lineScrolled();
    }
    function endScrollDrag() {
        if (!dragging) return;
        dragging = false;
        if (!canvas.pinEnd)
            canvas.contentY = Math.min(Math.max(0, canvas.scrollMax), canvas.contentY);
        root.refreshFirstLine();
        root.refreshAnchor();
        root.scrollDragEnded();
    }

    readonly property real progress: {
        if (dragging) return dragP;
        if (root.atBottom && count > 0) return 1;
        if (root.atTop || scrollMax <= 0) return 0;
        return Math.max(0, Math.min(1, canvas.contentY / Math.max(1, canvas.scrollMax)));
    }
    readonly property real thumbH: {
        if (dragging && dragThumbH > 0) return dragThumbH;
        const t = scrollMax + canvas.viewportH;
        if (t <= 0) return track.height;
        return Math.max(28, Math.min(track.height, track.height * canvas.viewportH / t));
    }
    readonly property real thumbY: (track.height - thumbH) * root.progress

    // ---- 让边：和 SelfDrawnView 同一套滚动条几何 ----
    // 单栏编辑（viewMode=0）时这块画布贴着窗口右边，10px 滚动条贴在 parent.right 上
    // 会和窗口右侧 5px 拉伸热区（resizeEdges，z:100）重叠，拖滑块很容易变成拉窗口。
    // DualLineView 在桌面端打开 edgeClear：右侧留 16px、宽度 12、滑块 8、热区左扩 6。
    property bool edgeClear: false
    readonly property real barWidth: edgeClear ? 12 : 10
    readonly property real barThumbW: edgeClear ? 8 : 6
    readonly property real barRightMargin: edgeClear ? 16 : 0
    readonly property real barTopMargin: edgeClear ? 8 : 0
    readonly property real barBottomMargin: edgeClear ? 8 : 0
    readonly property real barHitPad: edgeClear ? 6 : 4

    Rectangle {
        id: track
        objectName: "scrollTrack"
        z: 30   // 高于 MouseArea(z:20)，否则滚动条被它盖住点不到
        width: root.barWidth; radius: 4
        anchors.right: parent.right; anchors.rightMargin: root.barRightMargin
        anchors.top: parent.top; anchors.topMargin: root.barTopMargin
        anchors.bottom: parent.bottom; anchors.bottomMargin: root.barBottomMargin
        color: "transparent"
        visible: root.scrollable
        Rectangle {
            id: thumb
            width: root.barThumbW; x: (track.width - width) / 2
            height: root.thumbH; y: root.thumbY; radius: width / 2
            color: root.dragging ? Tokens.ink4 : Tokens.line2
        }
        MouseArea {
            objectName: "scrollDragArea"
            anchors.fill: parent; anchors.leftMargin: -root.barHitPad
            hoverEnabled: true; cursorShape: Qt.ArrowCursor
            onPressed: (m) => root.beginScrollDrag(m.y)
            onPositionChanged: (m) => { if (pressed) root.dragScrollTo(m.y); }
            onReleased: root.endScrollDrag()
            onCanceled: root.endScrollDrag()
            onEntered: if (!pressed) root.endScrollDrag()
            onExited: if (!pressed) root.endScrollDrag()
        }
    }
    readonly property real trackHeight: track.height

    // ---- 自检出入口（供 main.cpp 里的探针直调） ----
    readonly property real scrollPos: canvas.contentY
    readonly property real contentH: canvas.totalHeight
    readonly property real contentItemH: canvas.totalHeight
    readonly property real viewH: canvas.viewportH
    readonly property real maxContentY: root.scrollMax
    readonly property bool atBegin: root.atTop
    readonly property bool atEnd: root.atBottom
    readonly property int measuredCount: canvas.measuredCount()
    readonly property real measuredSum: canvas.totalHeight
    function reportedH(i) { return canvas.rowHeight(i); }
    function itemY(i) { return canvas.yOfRow(i); }
    function itemH(i) { return canvas.rowHeight(i); }
    function indexAtViewY(dy) { return Math.floor(canvas.rowAtY(canvas.contentY + dy)); }
    function contentHeight() { return canvas.totalHeight; }
    function scrollY() { return canvas.contentY; }
    function tag() { return "L"; }
    function probe0() { return "canvas"; }
}


