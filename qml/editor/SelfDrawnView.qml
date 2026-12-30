import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import LiteMark
// 高度表驱动的自绘虚拟化容器（预览侧）。
//
// 与左栏 EditableCanvasView 同构：**没有 ListView**。几何权威是 C++ 高度表
// （VirtualPaintItem 内的 HeightLedger），contentY 就是记账坐标本身，夹在
// [0, totalH-视口高]。不存在 ListView 的异步估算 / 重基准化 / 塌缩，因此
// 不会重叠、不会拖出空白、末尾能精确贴底（scrollwalk truthGap=0）。
// 渲染只画视口内的行，高度与像素同源（单源）。
//
// 对外 API 与左栏 EditableCanvasView 对齐，DualLineView 用它做右栏。
Item {
    id: root

    property var modelRef: null
    property var editorState: null
    property var contextMenu: null
    property int padTop: 0
    property int padBottom: 0
    property bool isLeft: false
    // 设置「允许编辑」打开且当前是纯预览：单击正文就地打开富文本编辑层，
    // 输入实时回写源码行；分栏模式下左栏本来就能编辑，这里保持 false。
    property bool inlineEditEnabled: false
    property int previewEditLine: -1
    property string previewEditPrefix: ""
    property bool previewEditPlain: false
    property int previewEditBaseWeight: 400
    property color previewEditColor: "#1f2328"
    property real previewEditX: 0
    property real previewEditY: 0
    property real previewEditW: 100
    property real previewEditH: 24
    property bool previewEditSyncing: false
    readonly property bool previewEditOpen: previewEditLine >= 0
    property bool fastScroll: false
    property color bgColor: "transparent"
    signal lineScrolled()
    signal scrollDragStarted()
    signal scrollDragEnded()
    // 预览区内的文档跳转（@[TOC] 条目点击）
    signal jumpToLineRequested(int line)
    // 移动端预览选区点了「复制」：面板层给一个轻提示。
    signal previewCopied()

    readonly property int count: paint.count
    readonly property bool hasSelection: paint.hasSelection

    // 文档 / 版心 / 字体就绪后先把行高账预置一遍（打开小文档时整篇量完），
    // 避免滚动过程中边量边改总高导致内容与滚动条抖动。
    onVisibleChanged: if (visible) paint.requestPreseed()
    Component.onCompleted: if (visible) paint.requestPreseed()
    onInlineEditEnabledChanged: if (!inlineEditEnabled) finishPreviewEdit()
    onModelRefChanged: if (previewEditOpen) finishPreviewEdit()
    onWidthChanged: if (previewEditOpen) finishPreviewEdit()

    // ---- 纯预览就地编辑 ----
    function flushPreviewEdit() {
        if (previewEditSyncing || previewEditLine < 0 || !modelRef)
            return;
        const line = previewEditLine;
        if (line >= modelRef.count)
            return;
        const old = modelRef.lineText(line);
        const len = editText.length;
        let body = "";
        if (previewEditPlain) {
            body = editText.getText(0, len).replace(/\r\n?/g, " ").replace(/\n/g, " ");
        } else {
            const html = editText.getFormattedText(0, len);
            body = paint.richHtmlToMarkdown(html, previewEditBaseWeight)
                   .replace(/\r\n?/g, " ").replace(/\n/g, " ");
        }
        const next = previewEditPrefix + body;
        if (next === old)
            return;
        modelRef.replaceRange(modelRef.lineStart(line), old.length, next, true);
        if (previewEditOpen) {
            const info = paint.lineEditInfo(line);
            if (info && info.editable) {
                previewEditY = info.y;
                previewEditW = info.w;
                previewEditH = info.h;
                previewEditColor = info.color;
            }
        }
    }
    function finishPreviewEdit() {
        if (previewEditLine < 0)
            return;
        flushPreviewEdit();
        previewEditSyncing = true;
        previewEditLine = -1;
        previewEditPrefix = "";
        paint.editingLine = -1;
        editText.text = "";
        previewEditSyncing = false;
    }
    function startPreviewEdit(line, pos) {
        if (!inlineEditEnabled || !modelRef)
            return false;
        if (previewEditOpen)
            finishPreviewEdit();
        const info = paint.lineEditInfo(line);
        if (!info || !info.editable)
            return false;
        const full = modelRef.lineText(line);
        const body = modelRef.linePlainBody(line);
        const prefixLen = Math.max(0, full.length - body.length);
        previewEditSyncing = true;
        previewEditLine = line;
        previewEditPrefix = full.slice(0, prefixLen);
        previewEditPlain = info.plain === true;
        previewEditBaseWeight = info.baseWeight || 400;
        previewEditColor = info.color || root.pInk;
        previewEditX = info.x;
        previewEditY = info.y;
        previewEditW = info.w;
        previewEditH = info.h;
        paint.editingLine = line;
        editText.text = info.html || "";
        previewEditSyncing = false;
        editText.cursorPosition = Math.max(0, Math.min(pos || 0, editText.length));
        editText.forceActiveFocus();
        return true;
    }

    // ---- 主题 / 字体注入 ----
    // 三段式的"文字层"：极性只看 Tokens.effectiveDark（遮罩），不再各看各的
    // pageBgDark —— 那正是"配了底色、切主题没反应"的来源。
    // 纸面走 Tokens.paper：贴图背景且开了"透出"时它是半透明遮罩，
    // C++ 用它填帧，底图就从下面透上来。
    readonly property bool dark: Tokens.effectiveDark
    property color pInk: Tokens.colorBg ? Tokens.ink
                                        : (dark ? "#D8D5CF" : "#1f2328")
    property color pInk2: Tokens.colorBg ? Tokens.ink2
                                         : (dark ? "#9A968E" : "#57606a")
    property color pInk3: Tokens.colorBg ? Tokens.ink3
                                         : (dark ? "#8B8880" : "#8b949e")
    property color pHead: Tokens.colorBg ? Tokens.ink
                                         : (dark ? "#F2EFE9" : "#111418")
    property color pSurf2: Tokens.surface2
    property color pLine: Tokens.line
    property color paperColor: Tokens.paper

    Rectangle { anchors.fill: parent; color: root.bgColor }
    // 正文区加压（bgContentOpacity）：只在"纸面透出底图"时存在。
    // 单独一层而不是并进纸面色 —— 纸面是全透明的，加压层盖在画布帧之上，
    // 底图依旧透出来，只是正文这一块更实一档。
    Rectangle {
        anchors.fill: parent
        visible: Tokens.through && AppSettings.bgContentOpacity > 0
        color: Tokens.contentVeil
    }

    // ---- 版心：固定宽度居中 / 自适应时两侧留白 ----
    // 右侧原本 colWidth 直接等于面板宽度，正文会被拉成一整条长线贴到边缘。
    // 现在按 AppSettings.previewMaxWidth 收版心：
    //   0 = 自适应（跟随面板，但左右各留 sideMargin，不贴边）
    //   >0 = 固定宽度（夹在 600~1600，超出面板时按面板减留白）
    // 版心在面板里水平居中；colX 只影响绘制位置，不影响行高记账。
    // 留白随面板宽度微调：窄栏（分栏）保底 44，宽栏（纯预览）按 6% 增长、上限 96。
    // 原来是死值 28，正文几乎贴边（用户反馈"太挤了"）。
    readonly property real availW: Math.max(0, paint.width)
    readonly property real sideMargin: AppSettings.previewSideMargin > 0
                                        ? AppSettings.previewSideMargin
                                        : Math.max(44, Math.min(96, availW * 0.06))
    readonly property real contentW: {
        const m = AppSettings.previewMaxWidth;
        if (m > 0)
            return Math.max(120, Math.min(availW - sideMargin * 2,
                                           Math.max(600, Math.min(1600, m))));
        return Math.max(120, availW - sideMargin * 2);
    }
    readonly property real contentX: Math.max(0, (availW - contentW) / 2)

    VirtualPaintItem {
        id: paint
        objectName: "paintItem"
        anchors.fill: parent
        // 右边不再额外让 10px：版心已经由 sideMargin 居中，这里再让一次会让
        // 整块内容相对面板偏左（平板上看就是"左边距大、右边被挤"）。
        anchors.rightMargin: 0
        model: root.modelRef
        colWidth: root.contentW
        colX: root.contentX
        viewportH: height
        padTop: root.padTop
        padBottom: root.padBottom
        previewFamily: AppSettings.previewFont
        editorFamily: AppSettings.editorFont
        baseSize: AppSettings.previewFontPixelSize
        lineSpacing: AppSettings.previewLineSpacing / 100.0
        showImages: AppSettings.previewShowImages
        showMermaid: AppSettings.previewShowMermaid
        ink: root.pInk
        ink2: root.pInk2
        ink3: root.pInk3
        head: root.pHead
        surf2: root.pSurf2
        line: root.pLine
        paper: root.paperColor
        accent: Tokens.accent

        // 链接命中：鼠标在链接上时手形，点击交给 AppController.openLink。
        // 坐标用 paint 自身坐标系，和 C++ 的 linkAt / 绘制同源。
        // 折叠箭头：点一下就折 / 展（纯预览模式也能操作代码块，用户 2026-12-02）。
        // 文字选择：按下拖选、松手保留选区；Ctrl+C 复制（见下方 Shortcut）。
        MouseArea {
            id: mouse
            anchors.fill: parent
            // ---- 触摸手势：单指拖动 = 滚动，长按 = 选词，轻点 = 链接 / 折叠 ----
            property bool touchTracking: false
            property bool touchScrolling: false
            property bool touchLongPressed: false
            property bool suppressClick: false
            // 触摸落点：0=普通正文，1=预览目录条目区，2=预览目录内部滚动条
            property int touchTocMode: 0
            // 桌面鼠标按住目录内部滚动条 / 条目区拖动
            property bool tocBarDragging: false
            property bool tocContentDragging: false
            property bool tocMoved: false
            property real tocPressY: 0
            property real touchStartX: 0
            property real touchStartY: 0
            property real touchLastY: 0
            // 长按选中的词（固定范围）：拖动时从词的左/右端按方向扩选。
            property bool lpValid: false
            property int lpStartLine: -1
            property int lpStartPos: 0
            property int lpEndLine: -1
            property int lpEndPos: 0
            property real flickV: 0
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            property string hoverHref: ""
            property bool overFold: false
            property bool selecting: false
            property bool draggedSel: false
            property int selLine0: -1
            property int selPos0: 0
            // 拖选时记住指针位置：内容滚了（滚轮 / 边缘自动滚）要按**同一个视口 y**
            // 重新命中，否则选区会停在上一个位置，等鼠标再动一下才猛跳一大段。
            property real lastX: 0
            property real lastY: 0
            property int autoDir: 0
            // 自动滚要先"按住一会儿"才启动：单击 / 刚按下时的 1px 抖动不该把内容拽走。
            property int edgeHold: 0
            // 这一下按在折叠箭头上：松手时没拖动才折叠（拖动照样从行首开始选）
            property bool foldPress: false
            cursorShape: (overFold || hoverHref !== "") ? Qt.PointingHandCursor : Qt.IBeamCursor
            function refreshHover(m) {
                const fb = paint.foldBoxAt(m.x, m.y);
                overFold = fb.line !== undefined;
                hoverHref = overFold ? "" : paint.linkAt(m.x, m.y);
            }
            function extendTo(x, y) {
                const p = paint.posAt(x, y);
                if (p.line < 0)
                    return;
                paint.setSelection(selLine0, selPos0, p.line, p.pos);
                draggedSel = paint.hasSelection;
            }
            // 触发带要窄：行从 padTop(10) 开始排，带太宽就会把"第一行正文"包进去，
            // 于是想选第一行、按下去就开始往上滚（用户报的"第一行很难选中"）。
            function edgeDir(y) {
                const margin = 14;
                if (y < margin) return -1;
                if (y > height - margin) return 1;
                return 0;
            }
            function setAutoDir(d) {
                if (d !== autoDir) {
                    autoDir = d;
                    edgeHold = 0;
                }
            }
            onPositionChanged: (m) => {
                lastX = m.x;
                lastY = m.y;
                if (mouse.tocBarDragging) {
                    paint.tocDragMove(m.x, m.y);
                    return;
                }
                if (mouse.tocContentDragging) {
                    if (!mouse.tocMoved && Math.abs(m.y - mouse.tocPressY) > 2)
                        mouse.tocMoved = true;
                    if (mouse.tocMoved)
                        paint.tocDragMove(m.x, m.y);
                    return;
                }
                if (mouse.touchTracking) {
                    const dy = m.y - mouse.touchLastY;
                    if (!mouse.touchScrolling && !mouse.touchLongPressed
                            && Math.abs(m.y - mouse.touchStartY) > 10) {
                        mouse.touchScrolling = true;
                        mouse.flickV = -dy;
                    }
                    if (mouse.touchScrolling) {
                        if (mouse.touchTocMode !== 0) {
                            // 目录块内拖动：只滚目录自己，不带动整页预览。
                            paint.tocDragMove(m.x, m.y);
                        } else {
                            root.setScrollY(paint.contentY - dy);
                        }
                        mouse.touchLastY = m.y;
                        if (mouse.touchTocMode === 0)
                            mouse.flickV = mouse.flickV * 0.6 + (-dy) * 0.4;
                        return;
                    }
                    if (mouse.touchLongPressed) {
                        if (mouse.lpValid) {
                            const p = paint.posAt(m.x, m.y);
                            if (p.line >= 0) {
                                const before = p.line < mouse.lpStartLine
                                        || (p.line === mouse.lpStartLine
                                            && p.pos < mouse.lpStartPos);
                                const after = p.line > mouse.lpEndLine
                                        || (p.line === mouse.lpEndLine
                                            && p.pos > mouse.lpEndPos);
                                if (before)
                                    paint.setSelection(p.line, p.pos,
                                                       mouse.lpEndLine, mouse.lpEndPos);
                                else if (after)
                                    paint.setSelection(mouse.lpStartLine, mouse.lpStartPos,
                                                       p.line, p.pos);
                                else
                                    paint.setSelection(mouse.lpStartLine, mouse.lpStartPos,
                                                       mouse.lpEndLine, mouse.lpEndPos);
                                mouse.draggedSel = paint.hasSelection;
                            }
                        } else {
                            extendTo(m.x, m.y);
                        }
                        return;
                    }
                    mouse.touchLastY = m.y;
                    return;
                }
                if (selecting) {
                    extendTo(m.x, m.y);
                    setAutoDir(edgeDir(m.y));
                    return;
                }
                refreshHover(m);
            }
            onExited: { hoverHref = ""; overFold = false; }
            onPressed: (m) => {
                flickTimer.stop();
                mouse.flickV = 0;
                mouse.suppressClick = false;
                mouse.touchTocMode = 0;
                mouse.tocContentDragging = false;
                mouse.tocMoved = false;
                // 手指按下先只记账：拖动是滚动，不能一按就开始选字 / 打开链接。
                // 移动端一律按触摸处理：Android 合成事件的 device.type 可能是 Mouse
                // （电磁笔面板 / 个别 ROM），只按类型判会让滑动手势整条失效。
                const touch = Tokens.mobile
                              || (m.device && m.device.type !== PointerDevice.Mouse);
                if (touch) {
                    mouse.touchTracking = true;
                    mouse.touchScrolling = false;
                    mouse.touchLongPressed = false;
                    mouse.lpValid = false;
                    mouse.touchStartX = m.x;
                    mouse.touchStartY = m.y;
                    mouse.touchLastY = m.y;
                    // 上一次双击 / 长按留下的 draggedSel 不能跨手势：否则轻点链接
                    // 永远被"拖选过"挡住。折叠箭头则要在按下时记住，松手后 onClicked 用。
                    draggedSel = false;
                    foldPress = paint.foldBoxAt(m.x, m.y).line !== undefined;
                    // 按下落在预览目录块：记下条目区 / 内部滚动条，拖动时走目录滚动。
                    mouse.touchTocMode = paint.tocHitAt(m.x, m.y);
                    if (mouse.touchTocMode === 1)
                        paint.tocContentPress(m.x, m.y);
                    else if (mouse.touchTocMode === 2)
                        paint.tocScrollBarPress(m.x, m.y, false);
                    return;
                }
                // 键盘导航跟着鼠标走：点一下预览，方向键 / 翻页键就归这一栏
                // （点左栏正文时焦点会被 openInlineEditor 收回去）。
                root.forceActiveFocus();
                draggedSel = false;
                setAutoDir(0);
                lastX = m.x;
                lastY = m.y;
                if (m.button === Qt.RightButton) {
                    // 右键：预览的复制菜单（有选区才有"复制"）
                    // 菜单挂在 Overlay（窗口坐标）上，必须先把鼠标点换算成窗口坐标 ——
                    // 直接传 m.x/m.y（paint 局部坐标）会落到"偏左上"：
                    // 左边少掉了分栏偏移、上边少掉了标题栏那一截（用户 2026-12-08 报）。
                    const at = mouse.mapToItem(null, m.x, m.y);
                    ctxMenu.openAt(at.x, at.y);
                    return;
                }
                // 预览目录块：点在内部滚动条上开始拖动；点在条目区不进入选字。
                const tocHit = paint.tocHitAt(m.x, m.y);
                if (tocHit === 2) {
                    paint.clearSelection();
                    mouse.foldPress = false;
                    if (paint.tocScrollBarPress(m.x, m.y, true))
                        mouse.tocBarDragging = true;
                    return;
                }
                if (tocHit === 1) {
                    paint.clearSelection();
                    mouse.foldPress = false;
                    mouse.tocContentDragging = paint.tocContentPress(m.x, m.y);
                    mouse.tocPressY = m.y;
                    mouse.tocMoved = false;
                    return;
                }
                const fb = paint.foldBoxAt(m.x, m.y);
                // 箭头区以前是"按下就折叠、选不了字"—— 那 18px 正好在第一个字左边，
                // 于是可折叠行（代码块）的第一个字特别难点中。改成先当选择起点，
                // 松手时没拖动才折叠（见 onClicked）。
                foldPress = fb.line !== undefined;
                const p = paint.posAt(m.x, m.y);
                if (p.line < 0)
                    return;
                // 预览开始选字 = 焦点离开编辑器：否则左栏的 Ctrl+C 会先吃掉这次复制
                // （它按 editorHasFocus 判启用）。
                if (root.editorState)
                    root.editorState.editorHasFocus = false;
                if ((m.modifiers & Qt.ShiftModifier) && selLine0 >= 0) {
                    // Shift+点击：从已有选区的固定端扩到落点，不重置锚点
                    selecting = true;
                    extendTo(m.x, m.y);
                    return;
                }
                // 链接不再"按下就放弃选字"：拖动照样能选，只有原地单击才打开链接
                // （见 onClicked 的 draggedSel 判定）。
                selLine0 = p.line;
                selPos0 = p.pos;
                selecting = true;
                paint.clearSelection();
            }
            onReleased: (m) => {
                setAutoDir(0);
                if (mouse.tocBarDragging) {
                    mouse.tocBarDragging = false;
                    paint.tocDragRelease();
                    mouse.suppressClick = true;
                    return;
                }
                if (mouse.tocContentDragging) {
                    mouse.tocContentDragging = false;
                    paint.tocDragRelease();
                    if (mouse.tocMoved) {
                        mouse.tocMoved = false;
                        mouse.suppressClick = true;
                        return;
                    }
                    mouse.tocMoved = false;
                    // 没拖动：继续走点击路径，交给 onClicked 打开目录条目链接。
                }
                if (mouse.touchTracking) {
                    mouse.touchTracking = false;
                    const wasScrolling = mouse.touchScrolling;
                    const tocMode = mouse.touchTocMode;
                    mouse.touchScrolling = false;
                    mouse.touchTocMode = 0;
                    if (tocMode !== 0)
                        paint.tocDragRelease();
                    if (wasScrolling) {
                        mouse.suppressClick = true;
                        // 墨水屏没有惯性滚动：松手后继续逐帧重绘就是拖影。
                        // 目录内部滚动也不做惯性，避免拖完目录内容继续滑。
                        if (tocMode === 0 && !Tokens.eink && Math.abs(mouse.flickV) > 6)
                            flickTimer.restart();
                        return;
                    }
                    if (mouse.touchLongPressed) {
                        mouse.touchLongPressed = false;
                        mouse.lpValid = false;
                        mouse.suppressClick = true;
                        return;
                    }
                    // 轻点在目录内部滚动条区域：不触发条目跳转。
                    if (tocMode === 2) {
                        mouse.suppressClick = true;
                        return;
                    }
                    return;   // 轻点：交给 onClicked（链接 / 折叠 / 三击）
                }
                if (selecting) {
                    selecting = false;
                    if (!paint.hasSelection)
                        paint.clearSelection();
                }
            }
            onPressAndHold: (m) => {
                // 注意：信号参数默认名 mouse 会遮蔽 MouseArea 的 id，
                // 必须用显式 (m) 参数，否则 mouse.touchTracking / mouse.mouseX
                // 全是 undefined，触摸长按整条路径直接失效。
                if (!mouse.touchTracking || mouse.touchTocMode !== 0)
                    return;
                // 长按 = 选词（不弹键盘；预览本身也没有输入面）。
                mouse.touchLongPressed = true;
                mouse.touchScrolling = false;
                mouse.lpValid = false;
                const p = paint.posAt(mouse.touchStartX, mouse.touchStartY);
                if (p.line >= 0) {
                    paint.selectWordAt(p.line, p.pos);
                    if (paint.hasSelection) {
                        mouse.lpStartLine = paint.selLine0;
                        mouse.lpStartPos = paint.selPos0;
                        mouse.lpEndLine = paint.selLine1;
                        mouse.lpEndPos = paint.selPos1;
                        mouse.lpValid = true;
                    }
                    mouse.draggedSel = paint.hasSelection;
                }
            }
            onCanceled: {
                selecting = false;
                setAutoDir(0);
                mouse.touchTracking = false;
                mouse.touchScrolling = false;
                mouse.touchLongPressed = false;
                mouse.lpValid = false;
                if (mouse.touchTocMode !== 0 || mouse.tocBarDragging || mouse.tocContentDragging)
                    paint.tocDragRelease();
                mouse.touchTocMode = 0;
                mouse.tocBarDragging = false;
                mouse.tocContentDragging = false;
                mouse.tocMoved = false;
            }
            onClicked: (m) => {
                if (mouse.suppressClick) {
                    mouse.suppressClick = false;
                    return;
                }
                if (m.button !== Qt.LeftButton)
                    return;
                if (root.previewEditOpen)
                    root.finishPreviewEdit();
                // 三击选整行（Qt 的 MouseArea 没有 tripleClicked 信号，按 clickCount 判）
                if (m.clickCount >= 3) {
                    const p = paint.posAt(m.x, m.y);
                    if (p.line >= 0) {
                        paint.selectLineAt(p.line);
                        draggedSel = true;
                    }
                    return;
                }
                // 已有选区时轻点一下 → 先收起选区，不触发链接 / 折叠；
                // 再点一下才走普通的链接 / 折叠（常规手机阅读器手感）。
                if (paint.hasSelection) {
                    paint.clearSelection();
                    draggedSel = false;
                    foldPress = false;
                    return;
                }
                // 拖选过就不要把这一下当成点链接 / 点折叠
                if (draggedSel) {
                    draggedSel = false;
                    foldPress = false;
                    return;
                }
                if (foldPress) {
                    foldPress = false;
                    const fb = paint.foldBoxAt(m.x, m.y);
                    if (fb.line !== undefined)
                        paint.toggleFoldAt(fb.line);
                    return;
                }
                const href = paint.linkAt(m.x, m.y);
                if (href !== "") {
                    root.openLink(href);
                    return;
                }
                if (root.inlineEditEnabled) {
                    const p = paint.posAt(m.x, m.y);
                    if (p.line >= 0)
                        root.startPreviewEdit(p.line, p.pos);
                }
            }
            onDoubleClicked: (m) => {
                if (m.button !== Qt.LeftButton)
                    return;
                const p = paint.posAt(m.x, m.y);
                if (p.line < 0)
                    return;
                paint.selectWordAt(p.line, p.pos);
                draggedSel = true;
            }

            // 触摸松手后的惯性：速度按 0.92 衰减，碰边即停。
            Timer {
                id: flickTimer
                interval: 16
                repeat: true
                running: false
                onTriggered: {
                    if (Math.abs(mouse.flickV) < 8) {
                        mouse.flickV = 0;
                        stop();
                        return;
                    }
                    const before = paint.contentY;
                    root.setScrollY(before + mouse.flickV);
                    if (Math.abs(paint.contentY - before) < 0.5) {
                        mouse.flickV = 0;
                        stop();
                        return;
                    }
                    mouse.flickV *= 0.92;
                }
            }

            // 拖到视口边缘自动滚：和编辑栏同一个手感（40ms 一步）。
            // **先按住 4 拍（160ms）再滚** —— 否则在边缘点一下（带 1px 抖动）内容就被
            // 拽走，选区 / 光标直接跳到下一行。
            Timer {
                interval: 40
                repeat: true
                running: mouse.autoDir !== 0 && mouse.selecting
                onTriggered: {
                    if (mouse.edgeHold < 4) {
                        mouse.edgeHold++;
                        return;
                    }
                    root.setScrollY(paint.contentY + mouse.autoDir * 18);
                    mouse.extendTo(mouse.lastX, mouse.lastY);
                }
            }
        }

        // 滚轮把内容滚走了、指针没动：选区末端要跟着同一个视口位置重新命中，
        // 否则"按住拖 + 滚轮往下"时选区会停在原地，等鼠标一动就猛窜一截。
        Connections {
            target: paint
            function onContentYChanged() {
                if (root.previewEditOpen)
                    root.finishPreviewEdit();
                if (mouse.selecting)
                    mouse.extendTo(mouse.lastX, mouse.lastY);
            }
        }
    }

    // ---- 纯预览就地编辑：一个富文本 TextEdit 浮在正在编辑的行上 ----
    // 行背景 / 列表标记仍由画布绘制；画布跳过该行正文（paint.editingLine），
    // 这里用同一份富文本文档承接输入，输入后即时转回源码并重排整篇。
    TextEdit {
        id: editText
        objectName: "previewInlineEditor"
        visible: root.previewEditOpen
        z: 20
        x: root.previewEditX
        y: root.previewEditY
        width: root.previewEditW
        height: Math.max(root.previewEditH, contentHeight + 2)
        textFormat: TextEdit.RichText
        wrapMode: TextEdit.Wrap
        selectByMouse: true
        selectByKeyboard: true
        persistentSelection: false
        activeFocusOnPress: true
        color: root.previewEditColor
        selectionColor: Tokens.accent
        selectedTextColor: "#ffffff"
        leftPadding: 0
        rightPadding: 0
        topPadding: 0
        bottomPadding: 0
        clip: false
        cursorVisible: true
        onTextChanged: {
            if (!root.previewEditSyncing)
                root.flushPreviewEdit();
        }
        onActiveFocusChanged: {
            if (!activeFocus && root.previewEditOpen && !root.previewEditSyncing)
                root.finishPreviewEdit();
        }
        Keys.onPressed: (e) => {
            if (e.key === Qt.Key_Escape || e.key === Qt.Key_Return || e.key === Qt.Key_Enter) {
                root.finishPreviewEdit();
                e.accepted = true;
            }
        }
    }

    // ---- 预览右键菜单：复制 / 全选（预览里的文字以前完全选不中、复制不了） ----
    MenuPopup {
        id: ctxMenu
        objectName: "previewCtxMenu"
        parent: Overlay.overlay
        itemWidth: 180

        function openAt(x, y) {
            const win = root.Window.window;
            items = [
                { text: Tr.t("复制"), shortcut: "Ctrl+C", enabled: paint.hasSelection,
                  action: () => root.copyPreviewSelection() },
                { text: Tr.t("全选"), shortcut: "Ctrl+A",
                  action: () => paint.selectAllText() }
            ];
            open();
            // 位置必须在 open() 之后设，否则会被 Popup 自己的摆位冲掉。
            let px = x, py = y;
            if (win) {
                px = Math.max(8, Math.min(px, win.width - width - 8));
                py = Math.max(8, Math.min(py, win.height - height - 8));
            }
            this.x = px;
            this.y = py;
        }
    }

    // ---- 预览里的键盘：Ctrl+C 复制选中的渲染文字，Ctrl+A 全选，Esc 取消选区 ----
    // 只有"预览持有选区、且编辑器没有焦点"时才接管，避免和左栏的 Ctrl+C 抢。
    readonly property bool previewFocused: paint.hasSelection
                                           && !(editorState && editorState.editorHasFocus)
    // 预览选区复制：与编辑栏共用复制硬上限；超过时走 copyBlocked，由面板弹提示。
    // 返回是否真的复制成功（移动端「复制」胶囊据此决定是否收起选区）。
    function copyPreviewSelection() {
        if (!paint.hasSelection)
            return false;
        const n = paint.selectionCharCount();
        if (editorState && n > editorState.kMaxCopyChars) {
            editorState.copyBlocked(n);
            return false;
        }
        return paint.copySelection();
    }

    // ---- 移动端预览选区：选区存在时底部浮出「复制」胶囊 ----
    // 手机上没有右键菜单，选中了文字却没法带走；这里补一个最小的复制入口。
    Rectangle {
        id: copyPill
        objectName: "previewCopyPill"
        visible: Tokens.mobile && paint.hasSelection
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 24
        width: 92
        height: 42
        radius: height / 2
        z: 40
        color: Tokens.accent

        Text {
            anchors.centerIn: parent
            text: Tr.t("复制")
            color: "#ffffff"
            font.pixelSize: 15
            font.bold: true
        }
        MouseArea {
            anchors.fill: parent
            onClicked: {
                if (root.copyPreviewSelection()) {
                    paint.clearSelection();
                    root.previewCopied();
                }
            }
        }
    }
    Shortcut {
        sequence: "Ctrl+C"
        enabled: root.previewFocused
        onActivated: root.copyPreviewSelection()
    }
    Shortcut {
        sequence: "Ctrl+A"
        enabled: root.previewFocused
        onActivated: paint.selectAllText()
    }
    Shortcut {
        sequence: "Esc"
        enabled: paint.hasSelection
        onActivated: paint.clearSelection()
    }

    // ---- 阅读页的键盘导航：↑↓ 按行滚、PageUp/PageDown 按页滚、Home/End 到首尾 ----
    // 键盘焦点由「点预览」或切到纯预览模式时由 DualLineView.focusEditor() 交过来。
    // 滚动全走 setScrollY / scrollToLine（记账坐标），不做任何补正。
    Keys.onPressed: (e) => {
        if (root.count <= 0)
            return;
        if (e.key === Qt.Key_Up) root.stepLine(-1);
        else if (e.key === Qt.Key_Down) root.stepLine(1);
        else if (e.key === Qt.Key_PageUp) root.stepPage(-1);
        else if (e.key === Qt.Key_PageDown) root.stepPage(1);
        else if (e.key === Qt.Key_Home) root.scrollToStart();
        else if (e.key === Qt.Key_End) root.scrollToEnd();
        else return;
        e.accepted = true;
    }
    function stepLine(dir) {
        if (root.count <= 0) return;
        if (dir > 0) {
            if (root.atBottom) return;
            root.scrollToLine(Math.min(root.count - 1, root.firstLine + 1));
            return;
        }
        if (root.atTop) return;
        // 停在半行上时，↑ 先把当前行顶对齐；再按才退到上一行。
        const top = paint.yOfRow(root.firstLine);
        if (paint.contentY > top + 1) root.setScrollY(top);
        else root.scrollToLine(root.firstLine - 1);
    }
    function stepPage(dir) {
        if (root.count <= 0) return;
        if ((dir > 0 && root.atBottom) || (dir < 0 && root.atTop)) return;
        const page = Math.max(24, paint.viewportH - 24);
        const l = paint.rowAtY(Math.max(0, paint.contentY + dir * page));
        root.scrollToLine(l);
    }

    // ---- 总高 / 分母（迟滞快照，滑块长度稳定） ----
    property real latchedTotal: 0
    property double lastMoveMs: 0
    Timer {
        interval: 250; repeat: true; running: true
        onTriggered: {
            const t = paint.totalHeight;
            if (t <= 0) return;
            if (paint.measuredCount() >= root.count) { root.latchedTotal = t; return; }
            if (root.latchedTotal <= 0) { root.latchedTotal = t; return; }
            if (root.dragging) return;
            if (Date.now() - root.lastMoveMs < 250) return;
            if (Math.abs(t - root.latchedTotal) / root.latchedTotal > 0.08)
                root.latchedTotal = t;
        }
    }
    readonly property real totalH: latchedTotal > 0 ? latchedTotal : paint.totalHeight
    // 定位 / 夹取 / 到底判定一律用**活账**（paint.scrollMax）：C++ setContentY 就是按它
    // 夹的。左栏一直是 canvas.scrollMax（活账），右栏早期用的是迟滞 totalH —— 迟滞只在
    // 变化 >8% 时更新，实测迟滞值比真账大 3% 就一直卡着不降：contentY 被 C++ 夹到真底，
    // 而 atBottom 拿更大的迟滞值去比，永远判"没到底"，滑块也差一截（"主动侧拖到底、
    // 被动侧还差几行"的根因）。迟滞值只留给滑块**长度**（thumbH），免得长度抖动。
    // 活账总高是外推的，会随实测增长；scrollToEnd 走 pinToEnd 持续贴底（见下）。
    readonly property real scrollMax: Math.max(0, paint.scrollMax)
    // 滑块长度 / 进度用**迟滞**总高（displayMax）：活账总高随"量到更多行"外推值变化，
    // 直接喂给滑块会让长度忽大忽小（CLAUDE.md「总高快照只在真的静止时更新」）。
    // 定位 / 夹取 / 到底判定仍用活账 scrollMax —— 那是 C++ setContentY 真正夹取的界限。
    readonly property real displayMax: Math.max(0, totalH - paint.viewportH)
    readonly property bool scrollable: scrollMax > 0.5

    // ---- 视口首行 / 锚点（普通属性 + 显式刷新，避免绑定环） ----
    property real firstLineF: 0
    readonly property int firstLine: Math.floor(firstLineF)
    property real syncAnchor: 0
    property real viewTopAccounted: 0
    // 被联动/程序性推到某处后的落定窗口：期间锚点换算走冻结快照，
    // 避免"边落位边量新行"导致锚点漂移、回声判定失效、两侧来回推（死循环）。
    property double anchorFreezeUntil: 0
    function refreshFirstLine() {
        const n = root.count;
        if (n <= 0) { firstLineF = 0; return; }
        paint.frozen = Date.now() <= anchorFreezeUntil;
        const v = Math.max(0, Math.min(n - 1, paint.rowAtY(paint.contentY)));
        paint.frozen = false;
        if (Math.abs(v - firstLineF) > 0.0005) firstLineF = v;
    }
    function refreshViewTop() { viewTopAccounted = paint.yOfRow(firstLineF); }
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

    // 不可滚动时按"在顶部"处理（滑块在顶、进度 0），不能判成到底：
    // 高度表冷启动时总高为 0，判成到底会让滑块初始贴在底部。
    readonly property bool pinEndActive: paint.pinEnd
    readonly property bool atTop: !pinEndActive && (scrollMax <= 0.5 || paint.contentY <= 0.5)
    readonly property bool atBottom: pinEndActive || (scrollMax > 0.5 && root.count > 0
                                    && paint.contentY >= scrollMax - 0.5)
    onAtBottomChanged: refreshAnchor()

    // contentY 变化 → 刷新首行 / 锚点 / 记录移动时间
    Connections {
        target: paint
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
            // 高度账变了（图片加载、字号、外推修正）：即便 contentY 数值没变，
            // 相对进度 / atBottom 也变了，首行和锚点必须跟着刷新。
            root.refreshFirstLine();
            root.refreshAnchor();
        }
    }
    // 整篇换内容（重新加载 / 换文档）：迟滞总高与锚点缓存一起清掉，
    // 让滑块长度 / 位置按新文档重新计算（滚动位置本身由 C++ 复位为 0）。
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
        }
    }

    // 打开链接：相对地址（同目录的 .md、图片等）要先按文档基准地址解析，
    // 否则会被当成相对当前工作目录的路径，打不开。纯锚点 #foo 不解析。
    function openLink(href) {
        if (href === "")
            return;
        // 预览里的目录条目（@[TOC]）→ 跳到对应标题行
        if (href.indexOf("litemark-line:") === 0) {
            const line = parseInt(href.substring("litemark-line:".length), 10);
            if (!isNaN(line))
                root.jumpToLineRequested(line);
            return;
        }
        let url = href;
        if (root.modelRef && /^#/.test(href) === false && !/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(href)) {
            const resolved = root.modelRef.resolveUrl(href);
            if (resolved)
                url = resolved;
        }
        AppController.openLink(url);
    }

    // ---- 定位（contentY 即记账坐标，直接写，精确） ----
    function setScrollY(y) {
        // 夹取交给 C++ setContentY 的活账 scrollMax()；QML 这里直接读 paint.scrollMax
        // 活值，不经过 root.scrollMax 绑定缓存。写小于 scrollMax-2 的值会自动解除钉底。
        const mx = Math.max(0, paint.scrollMax);
        paint.contentY = Math.max(0, Math.min(mx, y));
        if (root.dragging)
            reanchorDrag();
    }
    // 按滚动进度百分比落位（联动同步用）：两端贴死 0 / 钉底，中段按活账上限比例。
    function positionAtProgress(p) {
        if (root.count <= 0)
            return;
        anchorFreezeUntil = Date.now() + 300;
        const clamped = Math.max(0, Math.min(1, p));
        if (clamped <= 0.0005) { scrollToStart(); return; }
        if (clamped >= 0.9995) { scrollToEnd(); return; }
        const mx = Math.max(0, paint.scrollMax);
        if (mx <= 0.5) { paint.releaseEnd(); return; }
        if (paint.pinEnd)
            paint.releaseEnd();
        setScrollY(clamped * mx);
        root.refreshFirstLine();
        root.refreshAnchor();
        root.lineScrolled();
    }
    function scrollToStart() { setScrollY(0); }
    function scrollToEnd() {
        // 走 pinToEnd：contentY 贴到活账上限，并在总高随实测增长时持续贴底
        // （scrollToEnd 落位时总高还是外推的，量到真高后要跟上）。
        paint.pinToEnd();
        reanchorDrag();
    }
    function scrollToLine(line) {
        if (root.count <= 0) return;
        if (line <= 0) { scrollToStart(); return; }
        if (line >= root.count - 1) { scrollToEnd(); return; }
        setScrollY(paint.yOfRow(line));
    }
    function positionAtLine(l) {
        if (root.count <= 0) return;
        anchorFreezeUntil = Date.now() + 300;
        if (l <= 0.5) { scrollToStart(); return; }
        if (l >= root.count - 1) { scrollToEnd(); return; }
        setScrollY(paint.yOfRow(l));
    }
    function offsetContentY(dy) {
        setScrollY(paint.yOfRow(firstLineF) + dy);
    }
    function rowAtAccountedY(y) {
        paint.frozen = snapValid && (dragging || Date.now() <= syncPrefixUntil);
        const r = paint.rowAtY(y);
        paint.frozen = false;
        return r;
    }
    function accountedYOfRow(l) { return paint.yOfRow(l); }
    function positionAtAccounted(y) { setScrollY(y); }
    function buildPrefix() { paint.snapshot(); snapValid = true; }
    function focusLine(line) { scrollToLine(line); }

    // ---- 查找高亮（预览侧） ----
    // 纯预览 / 精简模式里没有编辑栏，左侧那套 findMark 画在被隐藏的编辑器上，
    // 用户看不到任何反馈（2026-12-13 报"查到了应该标记出来"）。
    // 这里把「要找的词 + 当前是第几个」交给 paint，由它在渲染文本里搜出来画底色：
    // 全部命中淡底，当前那一处加浓。行号 / 行内序号由 findAdapter 从源码数好传进来。
    function setFindHighlight(needle, caseSensitive, wholeWord, line, nth) {
        paint.setFindMark(needle ? needle : "", caseSensitive === true, wholeWord === true,
                          line === undefined ? -1 : line, nth === undefined ? -1 : nth);
    }
    function clearFindHighlight() {
        paint.clearFindMark();
    }
    // 桩：行代理已不存在（整栏一块画布），探针容忍 null。留着只为探针接口不用改。
    function delegateAt(line) { return null; }
    function reanchorDrag() {
        dragAccY = paint.contentY;
        // 拖动途中外部 setScrollY（如松手事件丢失后的兜底归位）也要让滑块跟上。
        if (root.dragging && Math.abs(dragP - (paint.scrollMax > 0 ? paint.contentY / paint.scrollMax : 0)) > 0.0005) {
            const mx = Math.max(0, paint.scrollMax);
            if (!paint.pinEnd) {
                dragP = mx > 0.5 ? Math.max(0, Math.min(1, paint.contentY / mx)) : 0;
                dragAtEnd = false;
            } else {
                dragP = 1;
                dragAtEnd = true;
            }
        }
        snapValid = false;
    }

    // ---- 滚轮 / 触控板 ----
    WheelHandler {
        target: null
        onWheel: (w) => {
            const dy = w.angleDelta.y !== 0 ? -w.angleDelta.y : -w.pixelDelta.y;
            // 滚轮落在预览的 @[TOC] 目录块上：优先滚目录内部，不带动整页。
            if (paint.scrollTocAt(mouse.lastX, mouse.lastY, dy))
                return;
            root.setScrollY(paint.contentY + dy);
        }
    }

    // ---- 滚动条拖动（纯增量，contentY 即记账坐标） ----
    property bool dragging: false
    onDraggingChanged: if (!root.dragging) root.refreshAnchor()
    property real dragLastY: 0
    property real dragThumbH: 0
    property real dragK: 1
    property real dragLimit: 0
    property real dragAccY: 0
    // 滑块在轨道里的比例位置（0..1）与按下点在滑块上的偏移。
    // 拖动全程滑块位置 = 指针推出来的 dragP，松手不做任何吸附跳转：
    // 指针到 1 时内容已经钉底（总高随图片/实测再涨也贴着真底），
    // 指针离开 1 立即按当前活账上限落回精确像素 —— 手感 = 画面 = 进度。
    property real dragP: 0
    property real dragGrabOff: -1
    property bool dragAtEnd: false
    property bool snapValid: false
    property double syncPrefixUntil: 0

    function applyDragPixel(y) {
        const liveH = thumbH;
        const span = Math.max(1, track.height - liveH);
        const grab = dragGrabOff >= 0 ? Math.min(liveH, Math.max(0, dragGrabOff)) : liveH / 2;
        const p = Math.max(0, Math.min(1, (y - grab) / span));
        dragP = p;
        dragLimit = Math.max(1, paint.scrollMax);
        dragAtEnd = p >= 0.9995;
        if (dragAtEnd) {
            // 到端点：钉底是状态位，末行贴底；总高后续增长也不会露出"假到底"。
            if (!paint.pinEnd)
                paint.pinToEnd();
            else
                paint.contentY = paint.scrollMax;
            dragAccY = paint.scrollMax;
        } else {
            const mx = Math.max(0, paint.scrollMax);
            dragAccY = p * mx;
            if (paint.pinEnd)
                paint.releaseEnd();
            paint.contentY = Math.min(mx, dragAccY);
        }
    }

    function beginScrollDrag(y) {
        const liveY = thumbY, liveH = thumbH;
        dragGrabOff = (y >= liveY - 4 && y <= liveY + liveH + 4) ? (y - liveY) : -1;
        dragP = liveY / Math.max(1, track.height - liveH);
        dragAtEnd = false;
        dragging = true;
        root.scrollDragStarted();
        dragThumbH = liveH;
        dragLimit = Math.max(1, paint.scrollMax);
        dragK = dragLimit / Math.max(1, track.height - liveH);
        dragAccY = paint.contentY;
        buildPrefix();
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
        // 不吸附、不补偿跳转：拖到底时早已钉底，停在哪儿就是哪儿。
        if (!paint.pinEnd)
            paint.contentY = Math.min(Math.max(0, paint.scrollMax), paint.contentY);
        root.refreshFirstLine();
        root.refreshAnchor();
        root.scrollDragEnded();
    }
    Connections {
        target: root.Window.window
        ignoreUnknownSignals: true
        function onActiveChanged() {
            if (!root.Window.window || !root.Window.window.active) root.endScrollDrag();
        }
    }

    // ---- 进度 / 滑块 ----
    // 长度与中段进度用迟滞 displayMax（稳定、不抖）；端点由 atTop / atBottom（活账）
    // 直接吸附，保证"拖到底时滑块真贴底"。
    readonly property real progress: {
        if (dragging) return dragP;
        if (root.atBottom && count > 0) return 1;
        if (root.atTop || scrollMax <= 0) return 0;
        // 与 thumbY / C++ contentY 同一对活账坐标，杜绝"分子活账、分母迟滞"造成的错位。
        return Math.max(0, Math.min(1, paint.contentY / Math.max(1, paint.scrollMax)));
    }
    readonly property real thumbH: {
        if (dragging && dragThumbH > 0) return dragThumbH;
        const t = displayMax + paint.viewportH;
        if (t <= 0) return track.height;
        return Math.max(28, Math.min(track.height, track.height * paint.viewportH / t));
    }
    readonly property real thumbY: (track.height - thumbH) * root.progress

    // ---- 让边：无边框窗口右侧有 5px 拉伸热区，滚动条不能贴窗口边 ----
    // 精简模式顶部还有 36px 拖动带（readDrag）。滚动条贴边放时滑块右半边正好落在
    // 拉伸区里：想拖滑块，往右偏一点就变成"拉窗口"（用户 2026-12-15 再报"和右边
    // 边距太近，很容易变成拖拽模式"）。现在所有桌面模式都打开 edgeClear，右侧留出
    // 16px 通道，宽度 12、滑块 8、热区左扩 6 —— 滑块中心距窗口右缘 22px、整条
    // 滚动条热区距右缘 16px，和 5px 拉伸热区彻底分开。移动端没有拉伸热区，仍贴边。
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
            id: dragArea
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
    readonly property real scrollPos: paint.contentY
    readonly property real contentH: paint.totalHeight
    readonly property real contentItemH: paint.totalHeight
    readonly property real viewH: paint.viewportH
    readonly property real maxContentY: root.scrollMax
    readonly property bool atBegin: root.atTop
    readonly property bool atEnd: root.atBottom
    readonly property int measuredCount: paint.measuredCount()
    readonly property real measuredSum: paint.totalHeight
    function reportedH(i) { return paint.reportedH(i); }
    function itemY(i) { return paint.yOfRow(i); }
    function itemH(i) { return paint.rowHeight(i); }
    function indexAtViewY(dy) { return Math.floor(paint.rowAtY(paint.contentY + dy)); }
    function contentHeight() { return paint.totalHeight; }
    function scrollY() { return paint.contentY; }
    function tag() { return root.isLeft ? "L" : "R"; }
    function probe0() { return "selfdrawn"; }
}
