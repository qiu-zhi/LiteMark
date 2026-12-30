import QtQuick 2.15
import QtQuick.Controls 2.15
import LiteMark
// 双视图：左右各一个虚拟行列表，共用同一份行模型。
// 滚动联动按**进度百分比**（progress = contentY / scrollMax）对应：不追求逐行对齐
// （预览图片/流程图高度大，行号对得齐进度反而对不齐），而是保证两边滑块进度一致。
// 左侧可编辑（EditableCanvasView 共用一个编辑控件，由 EditorState 管跨行光标/选区），
// 右侧只读渲染（SelfDrawnView）。
//
// 每个实例持有一份 EditorState：多标签时各自的光标/选区/焦点互不干扰。
Item {
    id: root

    // 行模型：由外层注入（探针用上下文属性，主界面用每个文档自己的模型）
    property var doc: (typeof lineModel !== "undefined") ? lineModel : null

    // 显示哪一侧：主界面的"编辑 / 分栏 / 预览"三种模式靠这两个开关实现
    property bool showLeft: true
    property bool showRight: true

    // 移动端编辑态：默认 false（打开文档只读，点正文不动键盘）。
    // 由悬浮「编辑 / 完成」按钮切换；桌面恒为 true，全部老行为不变。
    property bool mobileEditMode: !Tokens.mobile

    // 右键菜单（由编辑面板注入）。只有左栏（源码）用它：
    // 选区、加粗这些语义都在源码里，右栏是渲染结果。
    property var contextMenu: null

    // 分栏比例（0.2~0.8），默认取设置里的值
    property real splitRatio: AppSettings.splitRatio

    // 上一次推送出去的源进度（0..1）与期望目标进度。对侧回报接近这两个值时视为回声不反推，
    // 避免两边来回拉锯。
    property real guardP: -1
    property real guardEcho: -1
    // 刚被推过去的那一侧：落位期间的回报按 guardEcho 判定是否回声。
    property var syncTarget: null
    // 拖动期间被动侧不许反推的时间窗：防止拖动途中被迟到的回报拽回去（毫秒时间戳）。
    property double leftSuppressUntil: 0
    property double rightSuppressUntil: 0
    // 程序性跳转（查找、Ctrl+Home、打开文件定位）之后的宽限窗口。
    // 这类跳转走整数行贴顶，对侧落位后回报的进度可能差一点点（skip 行高度为 0、
    // 首行被 topMargin 顶掉），死区判不出来就会把它当成用户滚动再回推一次。
    property double programmaticUntil: 0
    signal jumpToLineRequested(int line)
    signal previewCopied()

    readonly property alias state: editorState

    EditorState {
        id: editorState
        doc: root.doc
    }

    // 推送重入保护：pushTo 里对侧落位会**同步**触发它自己的 lineScrolled，
    // 回声判定只要有一点偏差就会在同一调用栈里互相推（拖到文档末尾时实测过
    // 互相推不完、界面卡死）。落位期间不再接受新的推送 —— 下一步用户动作会再推。
    property bool pushing: false

    function pushTo(source, target) {
        if (pushing)
            return;
        // 联动开关关掉时两侧完全独立：主动侧怎么滚，对侧都不动。
        if (!AppSettings.syncScroll)
            return;
        // 只有一侧显示（纯预览 / 纯编辑）时根本没有"对侧"可同步。
        // 而且被隐藏的那一侧没有可信的几何：高度会掉到 0，scrollMax 随之归零，
        // 于是 atBottom 恒为真、progress 恒为 1 —— 一推就把正在看的那一侧
        // 判成"在对侧末尾"，直接 scrollToEnd 钉到文档底（阅读模式里
        // "滚轮稍微动一下就到文末"的根因）。这里直接不推。
        if (!root.showLeft || !root.showRight)
            return;
        // 按进度百分比同步：源侧进度 p 是多少，目标侧就滚到自己的 p * 活账上限。
        // 图片/流程图/字号把某一侧的行撑高，只会改它每一像素对应的百分比，
        // 推完两边进度条读数仍然一致；到顶 p=0、到底 p=1 两端天然对齐。
        const p = source.progress;
        // 被动侧落位后**应该**回报的进度（echo 判定用它，避免把被动侧的回声反推回去）。
        const targetP = (p <= 0.0005 || p >= 0.9995) ? p
                        : (target.scrollMax > 0.5 ? p : 0);

        syncTarget = target;
        guardP = p;
        guardEcho = targetP;
        // 只延长不缩短：拖动期间 onScrollDragStarted 已经把对侧静音到很久以后，
        // 这里若直接赋值成 now+260 会把那道闸门提前打开，拖动中途被动侧的回声
        // 就会反过来推主动侧（表现是拖到一半被拽回去）。
        if (target === leftList)
            leftSuppressUntil = Math.max(leftSuppressUntil, Date.now() + 260);
        else
            rightSuppressUntil = Math.max(rightSuppressUntil, Date.now() + 260);
        // 两端 p=0 / p=1 贴死到顶/钉底，中段按比例落位。
        const tP = perfTrace ? Date.now() : 0;
        pushing = true;
        target.positionAtProgress(p);
        pushing = false;
        if (perfTrace)
            perfPushMs = Date.now() - tP;
        syncTimer.restart();
    }
    // 性能探针：上一次 pushTo 里对侧落位的耗时
    property bool perfTrace: false
    property real perfPushMs: 0

    Timer {
        id: syncTimer
        interval: 420
        repeat: false
        onTriggered: root.syncTarget = null
    }

    // ---- 同步节流 ----
    // 滚轮/触控板这类高频滚动按 120ms 节流：跟得上手，又不至于每帧重排抖动。
    // 拖滚动条期间**不节流**：被动侧回声已被整段静音，即时跟随最连贯。
    // 早期版本在拖动时直接不推、松手才补一次，表现是"拖的时候另一侧纹丝不动，
    // 一松手猛跳一屏"；后来又改成照常 120ms 节流，仍然是一秒八跳，
    // 和主动侧的连续位移对不上（实测进度差 0.11）。
    // 现在拖动期间每次位移都推，靠 scrollDragStarted 把被动侧的回声整段静音
    // （见下面的 Connections），所以不会来回拉锯。
    property var pendingSource: null

    Timer {
        id: pushThrottle
        interval: 120
        repeat: false
        onTriggered: root.flushPush()
    }

    function flushPush() {
        const s = pendingSource;
        pendingSource = null;
        if (!s)
            return;
        pushTo(s, s === leftList ? rightList : leftList);
    }

    function queuePush(source) {
        // 拖动期间不节流：被动侧的回声已被整段静音（见 scrollDragStarted），
        // 立刻推不会拉锯；反而是攒到定时器再推会让被动侧"一格一格跳"，
        // 和主动侧的连续位移对不上（实测进度差能到 0.11，就是节流窗口里攒的）。
        if (source.dragging) {
            pendingSource = null;
            if (pushThrottle.running)
                pushThrottle.stop();
            pushTo(source, source === leftList ? rightList : leftList);
            return;
        }
        pendingSource = source;
        if (!pushThrottle.running)
            pushThrottle.start();
    }

    function scrollLeftTo(line) { leftList.scrollToLine(line); }
    function scrollRightTo(line) { rightList.scrollToLine(line); }
    // 查找高亮：只有右侧（只读渲染）需要——左侧编辑栏自己按字符画 findMark。
    function setFindHighlight(needle, caseSensitive, wholeWord, line, nth) {
        rightList.setFindHighlight(needle, caseSensitive, wholeWord, line, nth);
    }
    function clearFindHighlight() {
        rightList.clearFindHighlight();
    }
    // 物理翻页键 / 音量键：按当前可见的那一栏翻一屏。
    // 分栏时翻预览，编辑栏靠行号锚点联动跟过去（反过来也一样）。
    function pageBy(dir) {
        if (dir !== -1 && dir !== 1)
            return;
        if (root.showRight) {
            rightList.stepPage(dir);
            return;
        }
        if (root.showLeft)
            leftList.pageBy(dir);
    }
    // 两侧一起滚：查找跳转时编辑栏可能被隐藏（纯预览模式），
    // 只滚左侧会出现"预览停在原地"的情况。落位期靠 programmaticUntil 静音。
    // topInset > 0 时再把两栏往上带一段：查找条浮在顶部，目标行贴到最上面
    // 会被它盖住，看起来像"跳过去什么也没有"。
    function scrollBothTo(line, topInset) {
        guardP = -1;
        guardEcho = -1;
        programmaticUntil = Date.now() + 400;
        leftList.scrollToLine(line);
        rightList.scrollToLine(line);
        if (topInset && topInset > 0) {
            leftList.offsetContentY(-topInset);
            rightList.offsetContentY(-topInset);
        }
    }
    function leftFirstLine() { return leftList.firstLine; }
    function rightFirstLine() { return rightList.firstLine; }
    function leftDelegateAt(line) { return leftList.delegateAt(line); }

    // 最近一次文本改动的时间（毫秒）。内容变短时列表的 contentY 会被夹紧，
    // 那次"滚动"不是用户滚的，不能反过来把另一侧拽走。
    property double lastEditMs: 0

    Connections {
        target: root.doc
        ignoreUnknownSignals: true
        function onTextChanged() { root.lastEditMs = Date.now(); }
        // 整篇换内容（外部重载 / 换文档）时两栏都复位到顶部，别把这次
        // 程序性复位当成用户滚动再互推一次。
        function onModelReset() {
            root.cancelPendingPush();
            root.syncTarget = null;
            root.guardP = -1;
            root.guardEcho = -1;
            root.programmaticUntil = Date.now() + 500;
            root.lastEditMs = Date.now();
        }
    }

    // 拖动某一侧的滚动条期间，整体屏蔽另一侧的回声：拖动是连续动作，
    // 只靠 260ms 时间窗会在长时间拖动里出现"刚过期就被拽回去"的缝隙。
    Connections {
        target: rightList
        function onScrollDragStarted() {
            leftSuppressUntil = Date.now() + 3600000;
            root.cancelPendingPush();
        }
        function onScrollDragEnded() {
            leftSuppressUntil = 0;
            root.cancelPendingPush();
        }
    }

    Connections {
        target: leftList
        function onScrollDragStarted() {
            rightSuppressUntil = Date.now() + 3600000;
            root.cancelPendingPush();
        }
        function onScrollDragEnded() {
            rightSuppressUntil = 0;
            root.cancelPendingPush();
        }
    }

    // 丢掉节流窗口里攒着的那次推送。刚用滚轮滚过 B 栏、立刻去拖 A 栏滑块时，
    // 那次以 B 为源的推送会在拖动开始后 120ms 内触发，把 A 栏拽到 B 的位置 ——
    // 滑块在手里、内容却自己跳。松手时同理：拖动期间每次位移都已即时推过，
    // 没有需要补的，留着只会在松手后再动一下。
    function cancelPendingPush() {
        pendingSource = null;
        if (pushThrottle.running)
            pushThrottle.stop();
    }

    function onScrolled(source) {
        // 联动关掉时不做任何互推（查找跳转走 scrollBothTo，不受影响）
        if (!AppSettings.syncScroll)
            return;
        // 回声判定：**纯位置判断**。
        // 早期这里是 `if (source === syncTarget) return;`，syncTarget 要等 420ms
        // 才清，这期间另一侧的任何滚动都被当成回声吞掉（实测 edge-test 里
        // 左侧跳到底、右侧纹丝不动）。改成时间窗（260ms）同样会吞掉真实动作。
        //
        // 正确判据：这一侧报回来的锚点，是不是"我们刚把它推到的地方"。
        // 是 → 回声，丢弃；不是 → 它真的动了，清掉标记照常推。
        if (source === syncTarget) {
            if (Math.abs(source.progress - guardEcho) < 0.025)
                return;
            // 被推到顶 / 底的回声（内容不足一屏时它只能停在 0）
            if ((guardEcho <= 0.001 && source.atTop) || (guardEcho >= 0.999 && source.atBottom))
                return;
            syncTarget = null;
        }
        // 拖动期间被动侧会连续报回"落位途中"的锚点（落后一两帧），位置判定
        // 兜不住，这时才用时间窗整段静音。**只在拖动期间生效** —— 平时用它
        // 会把程序性跳转（查找 / 光标跟随）整段吞掉。
        if (leftList.dragging || rightList.dragging) {
            if (source === leftList && Date.now() < leftSuppressUntil)
                return;
            if (source === rightList && Date.now() < rightSuppressUntil)
                return;
        }
        if (source === rightList) {
            // 预览侧不能反过来驱动编辑侧的情况：
            //  1) 预览内容不足一屏：它根本没有位置可言（firstLine 恒为 0）；
            //  2) 刚改过文本：删除会让内容变短、contentY 被夹紧，
            //     预览字号小时尤其明显 —— 一次连续删除就能把编辑栏拽回顶部。
            // 编辑操作以编辑栏为准，其余时候仍然双向联动。
            if (!rightList.scrollable)
                return;
            if (Date.now() - lastEditMs < 400)
                return;
        }
        // 程序性跳转的落位期：两侧各自报什么都不推，只把锚点记成对面实际停住的位置。
        // 这类跳转走整数行贴顶，落位后可能差一行（skip 行高度 0），再加上查找条的
        // topInset 会让两栏一起上移两三行 —— 用死区去卡这些差异只会误判成"用户滚了"。
        if (Date.now() < programmaticUntil)
            return;
        // 死区按进度百分比算：刚推过去 1.5% 以内的回报视为回声/像素取整误差，
        // 再小的死区会在"落位后首行取整"上反复互推；真实滚轮一格通常远大于它。
        const p = source.progress;
        if (Math.abs(p - guardP) < 0.015)
            return;
        queuePush(source);
    }

    // 把键盘焦点交回编辑器（切标签、Ctrl+E、关闭浮层时用）
    function focusEditor() {
        // 移动端只读态：不主动拿焦点，否则关个菜单 / 弹窗就把输入法顶上来了。
        if (Tokens.mobile && !root.mobileEditMode)
            return;
        if (!showLeft) {
            rightList.forceActiveFocus();
            return;
        }
        // focusLine 还是 -1（面板刚建好、状态未初始化）时按第 0 行处理，
        // 否则 focusLine(-1) 找不到代理，新建的空白文件会一直没有键盘焦点，
        // 表现就是"打不了字、粘不进去"。
        leftList.focusLine(Math.max(0, editorState.focusLine));
    }

    // 清掉编辑器的键盘焦点并收起软键盘（打开设置抽屉 / 浮层时用，避免弹输入法）。
    function blurEditor() {
        leftList.blurEditor();
    }

    // 移动端悬浮「编辑 / 完成」按钮：进入 / 退出编辑态。
    // 进入前要求编辑栏可见（纯预览模式没有可编辑的东西）。
    function setMobileEditMode(on) {
        if (!Tokens.mobile)
            return;
        on = !!on;
        if (on === root.mobileEditMode)
            return;
        // 进入要求编辑栏可见；退出任何时候都要放行（切纯预览时 showLeft 已经是 false，
        // 若也拦下来，键盘和焦点就收不回去了）。
        if (on && !showLeft)
            return;
        root.mobileEditMode = on;
        if (on)
            leftList.enterEditMode();
        else
            leftList.leaveEditMode();
    }

    // 打开文档 / 切到纯预览时收回编辑态：换文档后光标已是新位置，
    // 不该继续拿着键盘。
    function resetMobileEditMode() {
        root.mobileEditMode = false;
        leftList.leaveEditMode();
    }

    // 切模式后把键盘焦点交给"正在显示的那一栏"：进纯预览（阅读模式）时
    // 方向键 / 翻页键要立刻能用，不用先点一下正文；切回编辑 / 分栏时
    // 焦点自动回到内联编辑器，接着就能打字。
    onShowLeftChanged: {
        if (!showLeft && Tokens.mobile && root.mobileEditMode)
            root.setMobileEditMode(false);
        Qt.callLater(root.focusEditor);
    }
    onShowRightChanged: Qt.callLater(root.focusEditor)

    function scrollToLine(line) {
        leftList.scrollToLine(line);
    }

    Component.onCompleted: {
        if (doc && doc.count > 0) {
            editorState.resetSelection(0, 0);
            editorState.focusLine = 0;
        }
    }

    // ---- 编辑器快捷键 ----
    // 用 Shortcut 而不是 Keys：快捷键在事件送达焦点控件之前就被截走，
    // 不会出现"TextEdit 自己撤销一次、全局栈又撤销一次"的双份行为。
    Shortcut {
        sequences: ["Ctrl+Z"]
        enabled: editorState.editorHasFocus
        onActivated: editorState.undo()
    }
    Shortcut {
        sequences: ["Ctrl+Shift+Z", "Ctrl+Y"]
        enabled: editorState.editorHasFocus
        onActivated: editorState.redo()
    }
    Shortcut {
        sequence: "Ctrl+C"
        enabled: editorState.editorHasFocus
        onActivated: editorState.copy()
    }
    Shortcut {
        sequence: "Ctrl+X"
        enabled: editorState.editorHasFocus
        onActivated: editorState.cut()
    }
    Shortcut {
        sequence: "Ctrl+V"
        enabled: editorState.editorHasFocus
        onActivated: editorState.paste()
    }
    Shortcut {
        sequence: "Ctrl+A"
        enabled: editorState.editorHasFocus
        onActivated: editorState.selectAll()
    }

    SplitView {
        anchors.fill: parent
        orientation: Qt.Horizontal

        handle: Item {
            implicitWidth: 7
            implicitHeight: 1
            visible: root.showLeft && root.showRight

            // 只在用户真的拖动过分隔条之后才记比例：
            // 窗口 resize 也会改两栏宽度，那不该改设置。
            SplitHandle.onPressedChanged: {
                if (!SplitHandle.pressed)
                    ratioTimer.restart();
            }

            Rectangle {
                anchors.centerIn: parent
                width: SplitHandle.pressed ? 2 : (SplitHandle.hovered ? 2 : 1)
                height: parent.height
                color: SplitHandle.pressed || SplitHandle.hovered
                       ? Tokens.accent : Tokens.line
            }

            Column {
                anchors.centerIn: parent
                spacing: 3
                visible: SplitHandle.hovered || SplitHandle.pressed

                Repeater {
                    model: 3
                    Rectangle {
                        width: 3
                        height: 3
                        radius: 1.5
                        color: Tokens.accent
                    }
                }
            }
        }

        EditableCanvasView {
            id: leftList
            objectName: "leftList"
            visible: root.showLeft
            SplitView.fillWidth: !root.showRight
            SplitView.minimumWidth: root.showRight ? 220 : 0
            SplitView.preferredWidth: root.showRight
                                       ? Math.max(220, root.width * root.splitRatio)
                                       : 1000000
            modelRef: root.doc
            editorState: editorState
            contextMenu: root.contextMenu
            editMode: root.mobileEditMode
            isLeft: true
            fastScroll: leftList.dragging || rightList.dragging
            // 纸面：透出底图时画布帧自己是半透明的，容器不能再垫一层遮罩，
            // 否则两层叠起来把底图盖死。
            bgColor: Tokens.through ? "transparent" : Tokens.paper
            // 单栏编辑时左栏贴窗口右边，滚动条同样要让开右侧 5px 拉伸热区。
            // 分栏时左栏右边是分隔条（不是窗口边），保持贴边，别在分隔条旁空一截。
            edgeClear: !Tokens.mobile && !root.showRight
            padTop: AppSettings.pagePadTop
            padBottom: AppSettings.pagePadBottom
            onLineScrolled: root.onScrolled(leftList)
        }

        SelfDrawnView {
            id: rightList
            objectName: "rightList"
            visible: root.showRight
            SplitView.fillWidth: true
            SplitView.minimumWidth: 240
            fastScroll: leftList.dragging || rightList.dragging
            modelRef: root.doc
            editorState: editorState
            inlineEditEnabled: AppSettings.previewAllowEdit && !root.showLeft
            bgColor: Tokens.through ? "transparent" : Tokens.paper
            // 右栏永远是窗口最右侧（分栏 / 纯预览 / 阅读）：滚动条贴边会被右侧
            // 5px 拉伸热区吃掉（点滑块变成拉窗口），桌面端一律让出 16px 通道。
            // 移动端没有边缘热区，照旧贴边。
            edgeClear: !Tokens.mobile
            // 上下留白由设置决定（所有模式一份值）。原来极简/阅读模式单独加到
            // 64 / 72，平板上顶部一大块空白、一屏放不下几行字（用户 2026-12-10 报）。
            padTop: AppSettings.pagePadTop
            padBottom: AppSettings.pagePadBottom
            onLineScrolled: root.onScrolled(rightList)
            onJumpToLineRequested: (line) => root.jumpToLineRequested(line)
            onPreviewCopied: root.previewCopied()
        }
    }

    // 拖动分隔条后记住比例（防抖，避免拖动过程中反复写设置）
    Timer {
        id: ratioTimer
        interval: 400
        repeat: false
        onTriggered: {
            if (!root.showLeft || !root.showRight)
                return;
            const total = leftList.width + rightList.width;
            if (total > 0)
                AppSettings.splitRatio = Math.max(0.2, Math.min(0.8, leftList.width / total));
        }
    }

}
