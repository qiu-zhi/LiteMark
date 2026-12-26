import QtQuick 2.15
import QtQuick.Controls 2.15
import LiteMark
// 双视图：左右各一个虚拟行列表，共用同一份行模型；行号保证"同下标对齐"，
// 滚动联动按**小数行号**锚定（见 pushTo / syncAnchor），不按像素比例 ——
// 两份内容总高和高度分布都不同，比例在中段就错开。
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

    // 上一次推送出去的锚点（小数行号）。对侧落位后回报的锚点与它几乎相同，
    // 这时不能反向再推 —— 否则两边来回拉锯，表现就是抖、并且停在中途。
    // syncTimer 的静默期同样要够长（420ms）：虚拟列表落位是渐进的，
    // 闸门太短的话，它后半段的回报会被当成"用户滚了"，一推就拉锯。
    property real guardP: -1
    // 最近一次推过去的目标行号（端点混合后被动侧应该停的行）。回声判定用。
    property real guardEcho: -1
    // 刚被推过去的那一侧：它的回声一律忽略。
    // 只靠死区不够——滚到文档末尾时，行高较大的一侧到不了目标行，
    // 会回报一个差很多的行号，两边就会来回推。
    property var syncTarget: null
    // 被推的一侧在多长时间内不许反推。预览侧行高不定（大图、表格），
    // positionViewAtIndex 之后 ListView 还会再校正几帧，这期间回报的行号
    // 跟目标差好几行；syncTarget 闸门过期后预览就被拽回去，表现是"滚预览时一抖一抖"。
    // 给足 260ms 让它落稳。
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
        // **按小数行号同步，不按像素比例。**
        // 两侧是同一份行模型的两个投影，行号一一对应 —— 左栏视口顶端是
        // 第 210.3 行，右栏就滚到第 210.3 行贴顶。图片、表格把行撑高多少
        // 都不影响这个对应关系。
        //
        // 之前用 progress = contentY / scrollMax：两份内容总高不同、高度分布
        // 也不同，同一个比例落到的行在中段就错开，越往下差得越多 —— 用户看到的
        // "左右对不上"。别人的编辑器之所以对得齐，正是因为它同步的是
        // "同一行"，不是"同一个百分比"。
        const anchor = source.syncAnchor;

        // 被推过去的那一侧，落位后**应该**回报的行号。中段就等于 anchor；
        // 末端经过端点混合后和 anchor 不同（见 blendAnchor），回声判定要拿它比，
        // 否则被动侧一落位就被当成"用户滚了"，反过来把主动侧拽走。
        const targetAnchor = root.blendAnchor(source, target, anchor);

        syncTarget = target;
        guardP = anchor;
        guardEcho = targetAnchor;
        // 只延长不缩短：拖动期间 onScrollDragStarted 已经把对侧静音到很久以后，
        // 这里若直接赋值成 now+260 会把那道闸门提前打开，拖动中途被动侧的回声
        // 就会反过来推主动侧（表现是拖到一半被拽回去）。
        if (target === leftList)
            leftSuppressUntil = Math.max(leftSuppressUntil, Date.now() + 260);
        else
            rightSuppressUntil = Math.max(rightSuppressUntil, Date.now() + 260);
        // 两端走定位、中段走行号锚点。两端必须定位：contentY 写 0 会被 ListView
        // 拉回去，写 max 又会停在内容外露出空白。
        const tP = perfTrace ? Date.now() : 0;
        pushing = true;
        target.positionAtLine(targetAnchor);
        pushing = false;
        if (perfTrace)
            perfPushMs = Date.now() - tP;
        syncTimer.restart();
    }
    // 性能探针：上一次 pushTo 里对侧落位的耗时
    property bool perfTrace: false
    property real perfPushMs: 0

    // ---- 端点混合：让被动侧"和主动侧同时"到底 / 到顶，而不是最后一刻被拽到底 ----
    // 两侧是同一份行模型，但可视行数不同（右侧图片把行撑高、或右侧更宽折行少）：
    // 左侧到底时视口顶是第 N 行，右侧按行号贴到第 N 行时，离它自己的底还差
    // （左侧可视行数 − 右侧可视行数）行。旧行为是全程按行号贴，直到主动侧的
    // 锚点被钉成末行才让右侧 scrollToEnd —— 用户看到的就是"左边到底了，右边
    // 还没到底；再动一下，右边猛地窜到底"。
    //
    // 做法：主动侧进度 p 的最后一段（EDGE）里，把目标行号从"行号锚点"平滑地
    // 过渡到"按像素进度换算出来的行号"（progLine）。p = 1 时 progLine 正是被动侧
    // 自己的末尾位置，于是两侧同时到底；过渡用 smoothstep，没有任何一帧是跳的。
    // 中段（p < 1 − EDGE）完全不受影响，仍是同一行贴顶。
    // 顶部不需要混合：第 0 行贴顶对两侧都是顶，本来就是对齐的。
    readonly property real syncEdge: 0.2
    function blendAnchor(source, target, anchor) {
        const n = source.count;
        if (n <= 1 || target.count <= 1)
            return anchor;
        // 拖动期间直接用记账累计位置（鼠标位移的纯累加，单调），
        // 不读 progress 绑定：它依赖 firstLineF，而本函数就是在它的变化信号里被调到的。
        const p = source.dragging && source.dragLimit > 0
                ? Math.min(1, source.dragAccY / source.dragLimit)
                : source.progress;
        const edge = syncEdge;
        if (p < 1 - edge)
            return anchor;
        if (p >= 0.999 || anchor >= n - 1)
            return n - 1;
        const sm = target.scrollMax;
        // 对侧根本不能滚：它没有"末尾"可追，按行号交给 positionAtLine 夹住即可
        if (sm <= 0)
            return anchor;
        let w = (p - (1 - edge)) / edge;
        w = w * w * (3 - 2 * w);
        const progLine = target.rowAtAccountedY(p * sm);
        return anchor + (progLine - anchor) * w;
    }

    Timer {
        id: syncTimer
        interval: 420
        repeat: false
        onTriggered: root.syncTarget = null
    }

    // ---- 同步节流 ----
    // 被动侧每帧被写 contentY，ListView 就要 refill 一次，观感是持续抖动。
    // 所以滚轮/触控板这类高频滚动按 120ms 节流：跟得上手，又不至于抖。
    //
    // 拖滚动条期间**不节流**（这是需求：主动拖、另一侧连续跟随）。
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
            if (Math.abs(source.syncAnchor - guardEcho) < 1.0)
                return;
            // 被推的一侧比主动侧短：推到末段时它已被 ListView 夹在自己的底上，
            // 回报 count-1 而不是我们算的目标行。这也是回声，不能当成"用户滚了"
            // 去反推（表现是松手后主动侧被拽到底）。
            if (source.atBottom && guardEcho >= source.count - 1 - 120)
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
        // 死区按小数行号算。对侧刚被推到第 N 行，它落位后回报的锚点自然也
        // 接近 N，这时候再反推一次就是来回拉锯（抖、停在中途）。
        // 0.35 行：足够吞掉贴顶定位的取整误差，又不会挡住真实滚动
        // （滚轮一格通常是 3 行以上）。
        const a = source.syncAnchor;
        if (Math.abs(a - guardP) < 0.35)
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
