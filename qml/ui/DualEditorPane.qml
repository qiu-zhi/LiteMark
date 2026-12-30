import QtQuick 2.15
import LiteMark
// 主界面的编辑面板：左侧可编辑源码 + 右侧按行渲染，共用一份行模型。
//
// 对外接口（Main.qml 只认这几个）：
//   doc / viewMode / cursorLine / cursorColumn / state / findTarget
//   focusEditor / insertText / wrapSelection / insertClipboardImage / chooseImage
//   toggleFind / undo / redo / scrollToRatio
Item {
    id: pane

    property var doc: null
    // 与主窗口的"编辑 / 分栏 / 预览"三态对应
    property int viewMode: AppSettings.viewMode
    property var findBarItem: null
    signal message(string text)
    // 移动端点右下角「完成」时请求主窗口保存（复用 saveCurrent：未命名走另存为，
    // 失败弹提示，不在这里直接碰文件）。
    signal saveRequested()
    // 磁盘上的文件被外部程序改过了（Document 去抖后只发一次）。主窗口弹确认框，
    // 用户确认了才 doc.reload()。绝不自动重载 —— 会覆盖用户未保存的修改。
    signal externallyChanged()

    // 正在把 doc 的文本灌进模型（或反向写回）：两个方向都要避开回环
    property bool syncing: false
    // 已经同步到模型的是哪个文档的哪一版（doc 对象 + doc.textRevision）。
    // 用来代替 `lineModel.text === doc.text` 这种全文比较 —— 500MB 的文档
    // 比一次要 400ms，打开文件时前后会比两次，光这一项就占掉近 1 秒。
    // 版本号在每次正文真的变化时 +1，比它便宜也准确。
    // 同时记住文档对象：换了文档但版本号碰巧相同（都是 0）时不能误判为已同步。
    property var syncedDoc: null
    property real syncedRevision: -1
    // 查找条打开时才维护一份 JS 字符串，关闭时不做全文拷贝
    readonly property bool findActive: findBarItem ? findBarItem.visible : false

    readonly property int cursorLine: dual.state.cursorLine + 1
    readonly property int cursorColumn: dual.state.cursorOffset + 1
    // 跨行状态（光标 / 选区 / 撤销入口）。自检脚本要直接驱动它，
    // 主界面自己不走这条路。
    readonly property alias state: dual.state
    readonly property var findTarget: findAdapter
    // 右键菜单（自检脚本要直接问它"菜单里都有哪些项"）
    readonly property alias contextMenu: ctxMenu
    // 移动端是否处于「编辑态」（只有这个状态下才会弹输入法）。
    readonly property bool mobileEditing: dual ? dual.mobileEditMode : false
    function exitMobileEditing() {
        if (dual)
            dual.setMobileEditMode(false);
    }
    function enterMobileEditing() {
        if (dual)
            dual.setMobileEditMode(true);
    }
    // 右下角对勾「完成」：退出编辑并保存（未改动的文档不重复写盘）。
    function finishMobileEditing() {
        if (!dual || !dual.mobileEditMode)
            return;
        dual.setMobileEditMode(false);
        if (pane.doc && pane.doc.modified)
            pane.saveRequested();
    }
    // 虚拟翻页键打开时，右下角是两个 48px 圆键（间距 12）。
    // 悬浮按钮列（编辑/完成 + 格式）要让开它们，否则叠在同一角（2026-12-18 安卓反馈）。
    readonly property int pageBtnStack: AppSettings.virtualPageButtons ? (48 * 2 + 12) : 0

    MarkdownLineModel { id: lineModel }
    // 目录侧边栏读取当前文档的行模型（标题列表）
    property alias linesModel: lineModel
    signal jumpToLineRequested(int line)

    // 右键菜单：每个编辑面板一份（多标签互不干扰）
    EditorContextMenu {
        id: ctxMenu
        editorState: dual.state
        doc: lineModel
        pane: pane
    }

    // 面板底的实色面。阅读模式 / 背景透明度 < 100 时不要它：
    // 这一层实色会和下面那层半透明底叠起来（0.55 叠 0.55 = 0.8），
    // 滑杆调下去就"看不出效果"了。
    Rectangle {
        anchors.fill: parent
        visible: !Tokens.glassSheet
        color: Tokens.surface
    }

    // 大粘贴确认。1GB 粘回正文要三份内存（原串 + 中间串 + 新正文），
    // 而且这一次没有撤销可言 —— 闷头做完只会把整机拖住，所以先问一句。
    // 文本已经在模型里缓存好了（cancelPendingPaste 会丢掉），确认后不再读剪贴板。
    AppDialog {
        id: largePasteDialog
        objectName: "largePasteDialog"
        title: Tr.t("粘贴大段内容")
        message: ""
        preferredWidth: 420
        buttons: [
            { text: Tr.t("取消"), variant: "ghost" },
            { text: Tr.t("仍然粘贴"), variant: "pri" }
        ]
        onActionTriggered: (index) => {
            largePasteDialog.close();
            if (index === 1)
                pane.state.pasteConfirmed();
            else
                pane.state.cancelPendingPaste();
            // 对话框关闭后内联 TextEdit 还是对话框弹出前那一行、装着旧文本；
            // 确认后光标已经挪到粘贴末尾，不重开的话它仍停在旧行 —— 接着打一个字，
            // onTextChanged 会把旧行的旧文本整行回写，把刚粘进去的大段内容冲掉。
            pane.focusEditor();
        }
    }

    Connections {
        target: dual.state
        function onLargePastePending(chars) {
            const mb = Math.round(chars * 2 / 1048576);
            largePasteDialog.message = Tr.f(
                "剪贴板里有 %1（约 %2 MB）的文本。粘贴后正文要再涨约 %2 MB 内存，而且这一次不能重做。确定粘贴吗？",
                charsetSizeText(chars), mb);
            largePasteDialog.open();
        }
        function onCopyBlocked(chars) {
            const mb = chars * 2 / 1048576;
            const lim = pane.state.kMaxCopyChars * 2 / 1048576;
            const mbText = mb >= 10 ? Math.round(mb) : mb.toFixed(1);
            const limText = lim >= 10 ? Math.round(lim) : lim.toFixed(1);
            pane.message(Tr.f("选区约 %1 MB，超过复制上限 %2 MB，未复制到剪贴板", mbText, limText));
        }
    }

    // 字符数 → 人话（万 / 亿）
    function charsetSizeText(chars) {
        if (chars >= 100000000)
            return Tr.f("%1 亿字符", (chars / 100000000).toFixed(1));
        if (chars >= 10000)
            return Tr.f("%1 万字符", Math.round(chars / 10000));
        return Tr.f("%1 字符", chars);
    }

    DualLineView {
        id: dual
        anchors.fill: parent
        doc: lineModel
        showLeft: pane.viewMode !== 2
        showRight: pane.viewMode !== 0
        contextMenu: ctxMenu
        onJumpToLineRequested: (line) => pane.jumpToLineRequested(line)
        onPreviewCopied: pane.message(Tr.t("已复制到剪贴板"))
    }

    // 安卓悬浮按钮：与右下角虚拟翻页键同一套外观（48px 圆键、surfaceSolid 底、
// 1px line2 边框、22px ink 图标），图标按钮不带文字。
    // 位置规则（2026-12-18 用户要求）：「编辑/完成」与「格式」上下排成一列，
    // 在没有虚拟翻页键时占据虚拟键的位置（右下角 18/18）；虚拟键出现后整列上移，
    // 不重叠。
    component MobileRoundBtn: Rectangle {
        id: mbtn
        property string iconName: ""
        signal clicked()
        width: 48
        height: 48
        radius: width / 2
        z: 50
        color: mma.pressed ? Tokens.surface3 : Tokens.surfaceSolid
        border.width: 1
        border.color: Tokens.line2

        Icon {
            anchors.centerIn: parent
            name: mbtn.iconName
            size: 22
            color: Tokens.ink
        }

        MouseArea {
            id: mma
            anchors.fill: parent
            onClicked: mbtn.clicked()
        }
    }

    // 右下角一列：上「完成」下「格式」。只读浏览时只显示「编辑」（同位置，底部对齐）。
    Column {
        id: mobileFloatColumn
        objectName: "mobileFloatColumn"
        visible: Tokens.mobile && pane.viewMode !== 2 && pane.doc !== null
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        // 和 Main.qml 虚拟翻页键列同口径：右边 18；底部 18，翻页键列（48×2+12）
        // 显示时再让出 12px 间距。父级已避开了安全区，这里不用再叠 safeXxx。
        anchors.rightMargin: 18
        anchors.bottomMargin: 18 + (pane.pageBtnStack > 0 ? pane.pageBtnStack + 12 : 0)
        spacing: 12
        z: 50

        MobileRoundBtn {
            id: mobileEditBtn
            objectName: "mobileEditBtn"
            iconName: pane.mobileEditing ? "check" : "pen"
            onClicked: {
                if (dual.mobileEditMode)
                    pane.finishMobileEditing();
                else
                    dual.setMobileEditMode(true);
            }
        }
        MobileRoundBtn {
            id: mobileFormatBtn
            objectName: "mobileFormatBtn"
            // 只在编辑态出现：只读浏览时不该有一排格式命令可点（点了也没法落字）。
            visible: pane.mobileEditing
            iconName: "type"
            onClicked: pane.openMobileFormatMenu()
        }
    }

    function openMobileFormatMenu() {
        if (!ctxMenu || !dual || !dual.state)
            return;
        // 弹窗坐标用窗口坐标：菜单会自己按窗口尺寸夹回可视范围，避免掉出屏幕。
        const at = mobileFormatBtn.mapToItem(null, mobileFormatBtn.width, 0);
        ctxMenu.openAt(at.x, at.y, dual.state.context());
    }

    // -----------------------------------------------------------------------
    // doc ↔ 模型
    // -----------------------------------------------------------------------

    function loadFromDoc() {
        // 图片行的相对路径按文档所在目录解析
        lineModel.baseUrl = doc ? doc.baseUrl : "";
        if (!doc) {
            if (lineModel.textSize > 0) {
                syncing = true;
                lineModel.setText("");
                syncing = false;
            }
            syncedDoc = null;
            syncedRevision = -1;
            return;
        }
        // 已经是这一版就跳过。原来这里比的是两份全文（lineModel.text === doc.text），
        // 大文档一次 400ms；改成比 (文档对象, 版本号)。
        // count > 0 也要一起判：正文都为空时版本号可能没变，但模型若还没有行，
        // 编辑器里就没有任何行代理，新建的空白文件会点不到、也打不了字。
        if (syncedDoc === doc && syncedRevision === doc.textRevision && lineModel.count > 0)
            return;
        syncing = true;
        lineModel.setText(doc.text);
        syncedDoc = doc;
        syncedRevision = doc.textRevision;
        syncing = false;
        dual.state.clearFindMark();
        dual.state.resetSelection(0, 0);
        dual.state.focusLine = 0;
    }

    Connections {
        target: pane.doc
        ignoreUnknownSignals: true
        function onTextChanged() {
            if (!pane.syncing)
                pane.loadFromDoc();
        }
        function onFilePathChanged() {
            if (!pane.syncing)
                pane.loadFromDoc();
        }
        // 外部改动只往上报，重载与否由主窗口问过用户再决定。
        function onExternallyChanged() { pane.externallyChanged(); }
    }

    Connections {
        target: lineModel
        ignoreUnknownSignals: true
        function onTextChanged() {
            if (pane.syncing || !pane.doc)
                return;
            pane.syncing = true;
            pane.doc.text = lineModel.text;
            // 模型刚刚把正文写回文档，这一版已经同步过了 —— 不记下来，
            // 下一次 loadFromDoc（切标签、改路径）会把整篇重新解析一遍。
            pane.syncedDoc = pane.doc;
            pane.syncedRevision = pane.doc.textRevision;
            pane.syncing = false;
            // 正文改过之后旧的命中偏移就失效了，先撤掉标记；
            // 查找条会在下一次 step() 时按新文本重新定位。
            dual.state.clearFindMark();
            if (pane.findActive)
                pane.refreshFindText();
        }
    }

    Component.onCompleted: {
        // 代码块折叠入口已移除：模型里保留折叠能力，但不再暴露给界面。
        lineModel.foldMask = 0;
        loadFromDoc();
    }

    onDocChanged: {
        loadFromDoc();
        // 换文档 = 收回编辑态：新文档打开先给浏览，别直接顶着键盘。
        if (Tokens.mobile)
            dual.resetMobileEditMode();
    }
    onViewModeChanged: {
        if (Tokens.mobile && viewMode === 2)
            dual.setMobileEditMode(false);
    }

    // -----------------------------------------------------------------------
    // 对外动作（主窗口菜单/工具栏/快捷键调用）
    // -----------------------------------------------------------------------

    function focusEditor() {
        dual.focusEditor();
    }

    // 把焦点从正文编辑器拿走并收起输入法（打开设置等浮层时用）。
    function blurEditor() {
        dual.blurEditor();
    }

    // 物理翻页键 / 音量键：翻当前可见那一栏（见 DualLineView.pageBy）
    function pageBy(dir) {
        dual.pageBy(dir);
    }

    // 自检用：把光标放到指定行/列并聚焦（模拟用户点过去）
    function placeCursor(line, offset) {
        dual.state.moveTo(line, offset);
        dual.focusEditor();
    }

    function undo() {
        dual.state.undo();
    }

    function redo() {
        dual.state.redo();
    }

    // 按行号比例滚动（自检脚本用）
    function scrollToRatio(r) {
        if (lineModel.count <= 0)
            return;
        const ratio = Math.max(0, Math.min(1, r));
        dual.scrollLeftTo(Math.round(ratio * (lineModel.count - 1)));
    }

    // 目录跳转：把编辑光标放到目标标题行首，并让两栏一起滚到该行。
    function jumpToLine(line) {
        if (line < 0 || line >= lineModel.count)
            return;
        if (pane.viewMode !== 2)
            dual.state.moveTo(line, 0);
        dual.scrollBothTo(line, 0);
    }

    function insertText(text) {
        dual.state.insertText(text);
        dual.focusEditor();
    }

    function wrapSelection(prefix, suffix) {
        dual.state.wrapSelection(prefix, suffix);
        dual.focusEditor();
    }

    // 行级前缀（ul / ol / quote）：菜单和快捷键共用
    function applyLinePrefix(kind) {
        dual.state.toggleLinePrefix(kind);
        dual.focusEditor();
    }

    function insertLink() {
        dual.state.insertLink();
        dual.focusEditor();
    }

    function insertCodeBlock() {
        dual.state.insertCodeBlock();
        dual.focusEditor();
    }

    function toggleFind() {
        if (!findBarItem)
            return;
        if (findBarItem.visible) {
            findBarItem.closeBar();
            return;
        }
        refreshFindText();
        findBarItem.openBar();
    }

    // 一键折叠 / 展开：C++ 里一次改完所有可折叠块，只发一次 dataChanged。
    // 返回改动块数，主窗口用 toast 说明"动了多少"（0 也是有意义的信息）。
    function setAllFolded(collapsed) {
        const n = lineModel.setAllCollapsed(collapsed);
        if (collapsed && dual.state.isHidden(dual.state.cursorLine))
            dual.state.moveTo(lineModel.blockFirstLine(dual.state.cursorLine), 0);
        message(collapsed
                ? (n > 0 ? Tr.f("已折叠 %1 个区块", n) : Tr.t("没有可折叠的区块"))
                : (n > 0 ? Tr.f("已展开 %1 个区块", n) : Tr.t("没有已折叠的区块")));
        dual.focusEditor();
    }

    function insertClipboardImage() {
        if (!doc)
            return false;
        if (doc.untitled) {
            message(Tr.t("请先保存文档，再粘贴图片"));
            return false;
        }
        const rel = ClipboardImage.saveClipboardImage(doc.filePath);
        if (rel.length === 0) {
            message(Tr.t("剪贴板里没有可用图片"));
            return false;
        }
        insertText(Tr.f("![图片](%1)", rel));
        message(Tr.f("图片已保存到 %1", rel));
        return true;
    }

    function chooseImage() {
        if (!doc)
            return;
        if (doc.untitled) {
            message(Tr.t("请先保存文档，再插入图片"));
            return;
        }
        imageDialog.open();
    }

    // 插入图片文件（文件对话框选中后 / 自检直接驱动同一段逻辑）。返回相对路径。
    function insertImageFile(fileUrl) {
        if (!doc)
            return "";
        const rel = ClipboardImage.importImage(fileUrl, doc.filePath);
        if (rel.length === 0) {
            message(Tr.t("图片导入失败"));
            return "";
        }
        insertText(Tr.f("![图片](%1)", rel));
        return rel;
    }

    // -----------------------------------------------------------------------
    // 查找条适配：FindBar 原本操作 TextEdit（.text / .select / .remove / .insert），
    // 这里用同样的一组方法把它接到行模型上，FindBar 的界面与逻辑不用改。
    // -----------------------------------------------------------------------
    QtObject {
        id: findAdapter

        property bool suppress: false
        property string text: ""

        readonly property int selectionStart: dual.state.selBegin()
        readonly property int selectionEnd: dual.state.selEnd()
        readonly property int cursorPosition: dual.state.selBegin()
        // 选区文本按需取，不要写成 property 绑定：绑定会在**每次选区变化**时
        // 求值，等于把整段选区深拷贝一份常驻内存。1GB 文档全选一次实测
        // +1GB / 240ms（clip-test），而这份文本只有点「替换」时才用得上。
        function getSelectedText() {
            return dual.state.selectedText();
        }

        onTextChanged: {
            if (suppress)
                return;
            if (lineModel.text === text)
                return;
            // FindBar 的"全部替换"是直接给 text 赋值：当作整篇替换落进模型
            lineModel.setText(text);
        }

        function select(a, b) {
            const la = lineModel.lineAtOffset(a);
            const lb = lineModel.lineAtOffset(b);
            dual.state.selectRange(la, a - lineModel.lineStart(la), lb, b - lineModel.lineStart(lb));
            // 左侧编辑栏的查找底色：按字符画（源码坐标）。
            dual.state.setFindMark(a, b - a);
            // 查找条浮在顶部，目标行要被它让开一段，否则"跳过去了却看不见"
            const inset = findBarItem ? findBarItem.height + 18 : 0;
            dual.scrollBothTo(la, inset);
        }

        // 预览侧的查找高亮：预览画的是**渲染后的文字**（Markdown 标记已被去掉），
        // 源码偏移搬过去会错位，所以把词本身交给 paint，让它在自己渲染的文本里搜
        // （VirtualPaintItem::setFindMark）。这里只算"当前这一处是该行第几个命中"。
        // 用 lineText(la) 而不是全文 text：1GB 文档读一次全文就是几十上百 MB 拷贝。
        function setFindHighlight(a, len, needle, caseSensitive, wholeWord) {
            if (!needle || needle.length === 0) {
                dual.clearFindHighlight();
                return;
            }
            const la = lineModel.lineAtOffset(a);
            const ls = lineModel.lineStart(la);
            const before = lineModel.lineText(la).substring(0, Math.max(0, a - ls));
            const hay = caseSensitive ? before : before.toLowerCase();
            const nd = caseSensitive ? needle : needle.toLowerCase();
            let nth = 0, from = 0;
            while (nd.length > 0) {
                const k = hay.indexOf(nd, from);
                if (k < 0)
                    break;
                ++nth;
                from = k + nd.length;
            }
            dual.setFindHighlight(needle, caseSensitive, wholeWord, la, nth);
        }

        function clearFind() {
            dual.state.clearFindMark();
            dual.clearFindHighlight();
        }

        function remove(a, b) {
            lineModel.replaceRange(a, b - a, "", false);
        }

        function insert(pos, value) {
            lineModel.replaceRange(pos, 0, value, false);
        }

        // 一步替换：删一段、插一段合成一条撤销记录。
        // 拆成 remove + insert 会留下两条，Ctrl+Z 一次撤不干净。
        function replace(a, b, value) {
            lineModel.replaceRange(a, b - a, value, false);
        }

        // 全部替换：整段替换记成一条撤销记录（setText 会清空撤销栈）。
        function replaceAll(needle, value, caseSensitive, wholeWord) {
            return lineModel.replaceAll(needle, value, caseSensitive, wholeWord);
        }

        // FindBar 只在 scroller 非空时才用这个函数；我们传 scroller: null，
        // 滚动由 select() 里的 scrollLeftTo 负责。
        function positionToRectangle(pos) {
            return { x: 0, y: 0, width: 0, height: 0 };
        }

        function forceActiveFocus() {
            pane.focusEditor();
        }
    }

    function refreshFindText() {
        findAdapter.suppress = true;
        findAdapter.text = lineModel.text;
        findAdapter.suppress = false;
    }

    // -----------------------------------------------------------------------
    // 自动保存：文档变脏后按设置的间隔落盘（未命名文档不自动保存）
    // -----------------------------------------------------------------------
    Connections {
        target: pane.doc
        ignoreUnknownSignals: true
        function onTextChanged() {
            if (AppSettings.autoSaveSeconds > 0)
                autoSaveTimer.restart();
        }
        // 外部改动还等着用户确认（重新加载 / 保留当前内容）时绝不能自动保存：
        // 内存里还是旧正文，一落盘就把别的程序刚写进去的内容盖掉 —— 用户再点
        // 「重新加载」读回来的就是自己刚写回去的旧内容，看起来就是"点了没刷新"
        //（用户 2026-12-29 反馈：AI 外部改文档，点重新加载内容没变，关掉重开才变）。
        // 确认处理完（重新加载 → modified 变 false；保留当前内容 → 放掉待确认标记）
        // 后，未保存的修改再按正常节奏恢复自动保存。
        function onExternalChangePendingChanged() {
            if (!pane.doc || pane.doc.externalChangePending)
                return;
            if (AppSettings.autoSaveSeconds > 0 && pane.doc.modified && !pane.doc.untitled)
                autoSaveTimer.restart();
        }
    }

    Timer {
        id: autoSaveTimer
        repeat: false
        interval: Math.max(1000, AppSettings.autoSaveSeconds * 1000)
        onTriggered: {
            if (pane.doc && pane.doc.modified && !pane.doc.untitled
                    && !pane.doc.externalChangePending)
                pane.doc.save();
        }
    }

    AppFileDialog {
        id: imageDialog
        objectName: "imageDialog"
        title: Tr.t("插入图片")
        fileMode: AppFileDialog.OpenFile
        nameFilters: [Tr.t("图片 (*.png *.jpg *.jpeg *.gif *.webp *.bmp *.svg)"), Tr.t("所有文件 (*)")]
        onAccepted: pane.insertImageFile(selectedFile)
    }
}
