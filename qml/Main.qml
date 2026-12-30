import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
import "ui"

ApplicationWindow {
    id: app

    visible: true
    // 移动端窗口尺寸必须和屏幕的**逻辑**尺寸（dp）一致。不能拿 QML 的
    // Screen.width / devicePixelRatio 自己换算：Android 上启动时 Screen.width 可能报
    // 物理像素（1256×2760 @ dpr 3.5），旋转 / 强制横屏后 Qt 的 handleScreenGeometryChange
    // 又按 density 除了一次，Screen.width 变成逻辑值（789×359）；再除一次 dpr 就只剩
    // 四分之一屏，窗口缩到左上角、输入法跑到右侧（2026-12-16 用户报）。现在统一由
    // C++ 给逻辑尺寸：Android 走 Java DisplayMetrics ÷ density，桌面取 QScreen 逻辑几何。
    readonly property real screenW: AppController.logicalScreenW > 0 ? AppController.logicalScreenW
                                                                   : (app.screen ? app.screen.width : 0)
    readonly property real screenH: AppController.logicalScreenH > 0 ? AppController.logicalScreenH
                                                                   : (app.screen ? app.screen.height : 0)
    width: mobile ? (screenW > 0 ? Math.round(screenW) : 360) : 1280
    height: mobile ? (screenH > 0 ? Math.round(screenH) : 720) : 820
    // 手机竖屏也要能开：桌面维持原来的最小尺寸，移动端放宽到 300×240。
    readonly property bool mobile: Tokens.mobile
    readonly property bool narrow: mobile && width < 760
    minimumWidth: mobile ? 300 : 880
    minimumHeight: mobile ? 240 : 560
    // 整个主页面的底色：Tokens.bg 已经把"配了页面底色"这件事吃进去了
    // （用户 2026-12-02 定的：背景色不分编辑区 / 预览区，直接管整个主页面）。
    // 阅读模式例外：窗口本身透明，卡片底色由下面的 readingCard 那层画，
    // 桌面才会从半透明的卡片里透上来。贴图类背景同理 —— 底图由 BackgroundLayer
    // 自己铺满并带透明度，窗口再叠一层底就成了两层（0.55 叠 0.55 = 0.8）。
    // 墨水屏 / 移动端一律不透明：没有"桌面从窗口背后透出来"这回事，
    // 半透明在墨水屏上会留残影、在 Android 上会把启动器透进正文。
    // 背景透明度 < 100（glassSheet）时窗口本身必须透明，底下的纯色 / 默认底交给
    // BackgroundLayer 用 QML 图层画 —— Qt5 的 glClearColor 不预乘 alpha，直接给
    // 根窗口设半透明色会被 DWM 合成成发白的颜色。
    color: (!Tokens.eink && !Tokens.mobile
            && (AppSettings.readingMode || Tokens.imgBg || Tokens.glassSheet))
           ? "transparent" : Tokens.bg
    // 自绘标题栏：去掉系统标题栏，最小化 / 最大化 / 边框拉伸自己实现
    // （用户 2026-12-02 提的：主页面标题栏改为自定义的）。
    flags: Qt.Window | Qt.FramelessWindowHint
    title: app.currentDoc
           ? (app.currentDoc.title + (app.currentDoc.modified ? " •" : "") + " — LiteMark")
           : "LiteMark"

    property var currentDoc: Documents.currentDocument
    // 编辑面板是手动按文档创建/销毁的（见 syncPanes），索引与 Documents 一一对应。
    // 读一次 count 让绑定跟着标签数变化重新求值。
    readonly property var currentEditor: {
        Documents.count;
        Documents.currentIndex;
        return (Documents.currentIndex >= 0
                && Documents.currentIndex < editorStack.panes.length)
                ? editorStack.panes[Documents.currentIndex]
                : null;
    }
    readonly property int viewMode: AppSettings.viewMode
    // 0 = 工作区目录树，1 = 最近打开，2 = 文章目录（TOC）。分段控件会直接赋值切换，所以这里刻意不用
    // 绑定（绑定会被第一次赋值永久破坏）；初值和后续切换分别由
    // Component.onCompleted / onFolderModeChanged 负责。
    property int sideMode: 1
    property bool forceQuit: false
    // 应用内更新触发关闭时置 true：走完未保存确认、窗口真正放行关闭时再拉起安装器。
    property bool closeForUpdate: false
    // 顶部「更新」提示是否已被用户点 × 关掉：只影响本次会话的提示条，下次启动重新检测会再出现
    property bool updateBannerDismissed: false

    // 物理翻页键（音量键 / 侧键）只在正文编辑器可用且无弹窗、未弹输入法时拦截；
    // 其余情况把按键还给系统和当前控件（调节音量、文本翻页）。
    Binding {
        target: AppController
        property: "pageKeyInterceptEnabled"
        value: app.mobile && !!app.currentEditor
               && !settingsSheet.open && !aboutDialog.opened && !updateDialog.opened
               && !unsavedDialog.opened && !Qt.inputMethod.visible
    }

    // ---- 安全区（状态栏 / 导航条 / 刘海）----
    // Qt 6.9 起 QWindow::safeAreaMargins() 能拿到系统 UI 占用的边距；
    // 背景层画满整窗，内容层按这四条边让开。
    property int safeLeft: 0
    property int safeTop: 0
    property int safeRight: 0
    property int safeBottom: 0
    function refreshSafeArea() {
        if (!mobile)
            return;
        const m = AppController.safeArea(app);
        // 夹取：设备报上来的安全区偶尔是"物理屏尺寸"或整块状态栏高度（掌阅这类
        // 定制系统上见过），原样让开会让正文整体右移、右侧被挤出屏幕
        // （用户报"左侧有很大页边距，导致右侧显示不全"）。单边最多让 12%。
        const maxW = Math.max(0, Math.round(width * 0.12));
        const maxH = Math.max(0, Math.round(height * 0.12));
        const cl = v => Math.max(0, Math.min(v || 0, maxW));
        const ct = v => Math.max(0, Math.min(v || 0, maxH));
        app.safeLeft = cl(m.left);
        app.safeTop = ct(m.top);
        app.safeRight = cl(m.right);
        app.safeBottom = ct(m.bottom);
        console.log("safe-area: raw=", m.left, m.top, m.right, m.bottom,
                    "applied=", app.safeLeft, app.safeTop, app.safeRight, app.safeBottom,
                    "win=", Math.round(width), Math.round(height));
    }
    // 尺寸变化时一并重算安全区（见文件末尾的 onWidthChanged / onHeightChanged，
    // QML 不允许同一属性出现两个处理器）。

    // 手机默认收起侧栏：AppSettings.sidebarVisible 默认 true 是桌面习惯，
    // 手机上如果原样带进来，一启动就是抽屉盖住正文。只在第一次进入窄屏时做，
    // 之后用户手动打开 / 关闭都尊重当前值。
    property bool narrowDefaultsApplied: false
    function applyNarrowDefaults() {
        // 直接看 mobile / width，不读 narrow 绑定：在 widthChanged 的同一个
        // 信号周期里，依赖 width 的 readonly 绑定可能还是旧值。
        if (narrowDefaultsApplied || !mobile || width >= 760)
            return;
        narrowDefaultsApplied = true;
        AppSettings.sidebarVisible = false;
    }
    // 手机上点了目录树里的文件就收起抽屉，不然选完还挡在正文前面。
    Connections {
        target: Documents
        function onCurrentIndexChanged() {
            if (app.narrow && AppSettings.sidebarVisible)
                AppSettings.sidebarVisible = false;
        }
    }

    // ---- Android 返回键：先关浮层，再两次确认退出 ----
    property bool backArmed: false
    Timer {
        id: backTimer
        interval: 2000
        repeat: false
        onTriggered: app.backArmed = false
    }
    function handleBack() {
        if (toolBar.openMenu !== "") {
            toolBar.closeMenus();
            return true;
        }
        if (settingsSheet.open) {
            settingsSheet.open = false;
            return true;
        }
        if (findBar.visible) {
            findBar.closeBar();
            return true;
        }
        if (app.reading) {
            app.exitReading();
            return true;
        }
        if (app.narrow && AppSettings.sidebarVisible) {
            AppSettings.sidebarVisible = false;
            return true;
        }
        // 编辑态优先：返回键先收起键盘 / 退出编辑，再轮到退出应用。
        if (app.currentEditor && app.currentEditor.mobileEditing) {
            app.currentEditor.exitMobileEditing();
            return true;
        }
        if (FileTaskRunner.running)
            return true;   // 任务跑着时不退，免得取消都没机会点
        if (app.backArmed) {
            app.backArmed = false;
            app.requestCloseWindow();
            return true;
        }
        app.backArmed = true;
        backTimer.restart();
        app.toast(app.currentDoc && app.currentDoc.modified
                  ? Tr.t("有未保存修改，再按一次返回退出")
                  : Tr.t("再按一次返回退出"));
        return true;
    }
    // Android 返回键。ApplicationWindow 不是 Item，挂不了 Keys；用 Shortcut 接
    // StandardKey.Back（只在移动端启用，桌面没有这个键，也不会误吃 Backspace）。
    Shortcut {
        // 只绑 Qt::Key_Back 本身。StandardKey.Back 在部分平台同时映射多个键，
        // 用单数 sequence 会警告"只绑了其中一个"。
        sequences: [Qt.Key_Back]
        context: Qt.WindowShortcut
        enabled: app.mobile
        onActivated: app.handleBack()
    }
    // 冒烟 / 自检跑在无头平台上（屏幕只有 800×800），窗口尺寸会被夹成 752 之类。
    // 这种被夹过的几何、以及平台强加的"最大化"，都不能写回用户设置。
    readonly property bool smokeRun: Qt.application.arguments.indexOf("--smoke") >= 0

    // 未保存提示的上下文
    property var pendingDoc: null
    property var pendingSaveDoc: null
    property string pendingKind: ""
    property int pendingIndex: -1
    // 批量关闭的待办（Document 对象）。逐个问"要不要保存"，
    // 存 Document 而不是下标：关掉一个后面的下标就全变了。
    property var closeQueue: []

    property string toastText: ""

    // ---------------- 阅读模式 ----------------
    // 只依附于「独立预览」：窗口钉在最上层，工具栏 / 标签栏 / 侧栏 / 状态条全收起，
    // 只剩预览正文和右上角一个退出按钮，背景半透明（透明度在设置里调）。
    // **不搬窗口、不改尺寸**：就在原地换个样子，用户缩放过的尺寸也照旧归几何设置管。
    // 状态本体在 AppSettings 里（Tokens 要读它决定纸面是否透明），这里只加派生量。
    readonly property bool reading: AppSettings.readingMode
    // 设置抽屉是否打开：工具栏 afterMenuClosed 据此不再把焦点还给编辑器。
    readonly property bool settingsOpen: settingsSheet.open
    // 卡片底色不透明度（0~1）：和"整个界面的背景透明度"同一个值
    readonly property real readingAlpha: Tokens.readingA
    // 界面是否处于半透明状态。窗口要从"不透明合成"切到"带 alpha 合成"必须重建一次
    // 原生交换链，而重建只在**尺寸真的变过一帧**时才发生（见 refreshWindowSurface），
    // 所以只在"透明 ↔ 不透明"翻转的那一刻做一次 1px 微动，拖滑杆时不跟着抖。
    readonly property bool glass: Tokens.glassSheet
    // 窗口几何恢复完成前不响应透明切换：启动时 glass 绑定初值就会触发
    // onGlassChanged，若赶在 restoreWindowGeometry() 前微动宽度，会把默认
    // 1280 记成 _surfaceRestoreWidth，60ms 后把用户保存的窗口宽度改回 1280
    //（背景透明度 < 100 / 粒子等半透明外观下，窄窗口下次打开会突然变宽）。
    property bool windowGeometryRestored: false
    onGlassChanged: if (!Tokens.mobile && app.windowGeometryRestored) app.refreshWindowSurface()
    // 退出时要还原的视图模式（阅读只依附预览，退出回到进来之前的编辑 / 分栏 / 预览）
    property int readingPrevViewMode: 1

    // 启动遮罩：组件树构建完成（booted）且文档装载完成（AppController.busy 落下）才撤。
    // 原来的做法是"数 90ms 就撤"，骨架已画、正文还没装载，遮罩一淡出就露半成品。
    // 行视图是同步装载的，所以这里只需要等这两件事，不再有"预览还在排版"的状态。
    property bool appReady: false
    property bool booted: false

    // ---------------- 文件操作 ----------------

    function openPath(path) {
        if (!path || path.length === 0)
            return;
        // Android 的"打开方式"给的是 content://（或某些文件管理器的 file://），
        // 交给 openUrl：content:// 先导入应用内文档库，file:// 转成真实路径。
        if (path.indexOf("content://") === 0 || path.indexOf("file://") === 0) {
            AppController.openUrl(path);
            return;
        }
        AppController.openPath(path);
    }

    function openFileDialog() {
        openFileDialog.open();
    }

    function openFolderDialog() {
        openFolderDialog.open();
    }

    // 自检用：按路径直接打开文件夹（跳过对话框）
    function openFolderPath(path) {
        AppController.openFolder(path);
    }

    // 最近工作区入口：打开目录并按快照恢复展开状态 / 当前文件 / 滚动位置。
    function openWorkspacePath(path) {
        AppController.openWorkspace(path);
    }

    // 打开文件夹前的盘符根风险提示：默认推荐选择具体文件夹，
    // 也可以只浏览根层（懒加载）或继续后台扫描。
    property string rootDrivePath: ""
    function openFolderWithGuard(url) {
        const path = AppController.urlToLocalFile(url);
        if (path === "")
            return;
        if (AppController.isRootDrive(path)) {
            app.rootDrivePath = path;
            rootDriveDialog.open();
        } else {
            AppController.openFolder(path);
        }
    }

    function newDocument() {
        Documents.newDocument();
        Qt.callLater(function () {
            if (app.currentEditor)
                app.currentEditor.focusEditor();
        });
    }

    function saveCurrent() {
        if (!app.currentDoc || FileTaskRunner.running)
            return;
        if (app.currentDoc.untitled) {
            app.saveAsDialog();
            return;
        }
        if (!app.currentDoc.save())
            app.toast(Tr.t("保存失败"));
    }

    function saveAsDialog() {
        if (!app.currentDoc || FileTaskRunner.running)
            return;
        app.pendingSaveDoc = null;
        saveFileDialog.open();
    }

    function revealCurrent() {
        if (app.currentDoc && !app.currentDoc.untitled)
            AppController.revealPath(app.currentDoc.filePath);
    }

    function exportPdf() {
        if (!app.currentDoc || FileTaskRunner.running)
            return;
        if (app.currentDoc.untitled) {
            app.toast(Tr.t("请先保存文档"));
            return;
        }
        pdfDialog.open();
    }

    function exportDocx() {
        if (!app.currentDoc || FileTaskRunner.running)
            return;
        if (app.currentDoc.untitled) {
            app.toast(Tr.t("请先保存文档"));
            return;
        }
        docxDialog.open();
    }

    function toggleFind() {
        if (app.currentEditor)
            app.currentEditor.toggleFind();
    }

    function pasteImage() {
        if (app.currentEditor)
            app.currentEditor.insertClipboardImage();
    }

    function insertImage() {
        if (app.currentEditor)
            app.currentEditor.chooseImage();
    }

    function openSettings() {
        settingsSheet.open = true;
        // 打开设置时把焦点从正文编辑器拿走并收起输入法：否则菜单 Popup 关闭时把焦点
        // 还给内联 TextEdit，TextEdit 的 focusIn 会调 inputMethod()->show()，
        // 设置一弹出来键盘也跟着弹出来（2026-12-16 安卓反馈）。
        if (app.currentEditor) {
            app.currentEditor.exitMobileEditing();
            app.currentEditor.blurEditor();
        }
        AppController.hideSoftKeyboard();
        Qt.callLater(function () {
            if (app.currentEditor)
                app.currentEditor.blurEditor();
            AppController.hideSoftKeyboard();
        });
    }

    function showAbout() {
        aboutDialog.open();
    }

    // 自检入口：设置抽屉 + 字体选择器 / 颜色选择器一次打开
    function openFontPicker() {
        settingsSheet.open = true;
        settingsSheet.openFontPicker();
    }

    function openColorPicker() {
        settingsSheet.open = true;
        settingsSheet.openColorPicker();
    }

    function toggleBold() {
        if (app.currentEditor)
            app.currentEditor.wrapSelection("**", "**");
    }

    function toggleItalic() {
        if (app.currentEditor)
            app.currentEditor.wrapSelection("*", "*");
    }

    function toggleStrike() {
        if (app.currentEditor)
            app.currentEditor.wrapSelection("~~", "~~");
    }

    function toggleInlineCode() {
        if (app.currentEditor)
            app.currentEditor.wrapSelection("`", "`");
    }

    // 下划线：Markdown 没有这个语法，借行内 HTML 的 <u>…</u>。
    // 走 EditorState.toggleStyle —— 已经下过线的会拆掉。
    function toggleUnderline() {
        if (app.currentEditor)
            app.currentEditor.state.toggleStyle("underline");
    }

    function insertLink() {
        if (app.currentEditor)
            app.currentEditor.insertLink();
    }

    function insertCodeBlock() {
        if (app.currentEditor)
            app.currentEditor.insertCodeBlock();
    }

    function applyLinePrefix(kind) {
        if (app.currentEditor)
            app.currentEditor.applyLinePrefix(kind);
    }

    // ---------------- 编辑菜单动作 ----------------
    // 全部转发给当前面板的 EditorState：撤销栈和选区都只有它一份，
    // QML 这边不另存历史。动作结束后把焦点还给编辑器，菜单关掉就能继续打字。
    function undoEdit() {
        if (!app.currentEditor)
            return;
        app.currentEditor.undo();
        app.currentEditor.focusEditor();
    }

    function redoEdit() {
        if (!app.currentEditor)
            return;
        app.currentEditor.redo();
        app.currentEditor.focusEditor();
    }

    function cutEdit() {
        if (!app.currentEditor)
            return;
        app.currentEditor.state.cut();
        app.currentEditor.focusEditor();
    }

    function copyEdit() {
        if (!app.currentEditor)
            return;
        app.currentEditor.state.copy();
        app.currentEditor.focusEditor();
    }

    function pasteEdit() {
        if (!app.currentEditor)
            return;
        app.currentEditor.state.paste();
        app.currentEditor.focusEditor();
    }

    function selectAllEdit() {
        if (!app.currentEditor)
            return;
        app.currentEditor.state.selectAll();
        app.currentEditor.focusEditor();
    }


    function nextTab(direction) {
        if (Documents.count <= 1)
            return;
        let i = Documents.currentIndex + direction;
        if (i < 0)
            i = Documents.count - 1;
        if (i >= Documents.count)
            i = 0;
        Documents.currentIndex = i;
    }


    function handleLink(url) {
        if (!url)
            return;
        // QML 的 url 对象没有 isLocalFile()/toLocalFile()，交给 C++ 判断。
        AppController.openLink(url);
    }

    function toast(text) {
        toastText = text;
        toastTimer.restart();
    }

    // 标记界面骨架就绪：组件树建好就可以撤启动遮罩，
    // 文档装载进度由 BusyOverlay（AppController.busy）单独显示。
    function markReady() {
        app.booted = true;
        app.appReady = true;
    }

    // 供无界面自检使用：把当前编辑面板滚到指定比例（按行号换算）。
    function scrollPreviewTo(ratio) {
        if (app.currentEditor)
            app.currentEditor.scrollToRatio(ratio);
    }

    // ---------------- 关闭 / 未保存 ----------------

    function closeTab(index) {
        const doc = Documents.documentAt(index);
        if (!doc)
            return;
        if (!doc.modified) {
            Documents.closeAt(index);
            return;
        }
        pendingDoc = doc;
        pendingKind = "tab";
        pendingIndex = index;
        unsavedDialog.open();
    }

    function requestCloseWindow() {
        for (let i = 0; i < Documents.count; ++i) {
            const doc = Documents.documentAt(i);
            if (doc && doc.modified) {
                pendingDoc = doc;
                pendingKind = "window";
                pendingIndex = i;
                unsavedDialog.open();
                return;
            }
        }
        forceQuit = true;
        saveGeometryNow();
        app.close();
    }

    function continuePending() {
        const kind = pendingKind;
        const index = pendingIndex;
        const doc = pendingDoc;
        pendingDoc = null;
        pendingKind = "";
        pendingIndex = -1;
        unsavedDialog.close();
        if (kind === "tab") {
            Documents.closeAt(index);
        } else if (kind === "window") {
            Qt.callLater(app.requestCloseWindow);
        } else if (kind === "batch") {
            // 这一个已经确认（保存或放弃），出队、关掉，再问下一个
            if (app.closeQueue.length > 0 && app.closeQueue[0] === doc)
                app.closeQueue.shift();
            const i = app.indexOfDocument(doc);
            if (i >= 0)
                Documents.closeAt(i);
            Qt.callLater(app.processCloseQueue);
        }
    }

    function resolveUnsaved(index) {
        const doc = pendingDoc;
        if (!doc)
            return;
        if (index === 0) {          // 保存
            if (doc.untitled) {
                pendingSaveDoc = doc;
                unsavedDialog.close();
                saveFileDialog.open();
            } else if (doc.save()) {
                continuePending();
            } else {
                app.toast(Tr.t("保存失败"));
            }
        } else if (index === 1) {   // 不保存
            doc.setModified(false);
            continuePending();
        } else {                    // 取消
            pendingDoc = null;
            pendingKind = "";
            pendingIndex = -1;
            app.closeQueue = [];
            app.closeForUpdate = false;
            unsavedDialog.close();
        }
    }

    function confirmClearRecent() {
        clearRecentDialog.open();
    }

    function saveGeometryNow() {
        // 移动端不存几何：下次启动由系统决定，存了也用不上。
        if (app.smokeRun || mobile)
            return;
        // 最大化 / 全屏 / 最小化时，窗口的 x/y/w/h 都不是用户设定的普通几何：
        // 最大化是整屏尺寸，最小化是 -32000 之类的占位值。照原样存下去，
        // 下次启动就会一开窗铺满屏幕，且还原按钮没有可还原的目标。
        // 自绘标题栏的最大化是自己改 x/y/w/h 的（visibility 始终是 Windowed），
        // 所以这里要看 maximized 标志，不是看 visibility。
        if (app.maximized || app.visibility === Window.Maximized) {
            // 最大化时 x/y/w/h 是整屏尺寸，不能当普通尺寸存。这里改存最大化
            // 之前的常规几何：用户最大化后直接关窗，下次仍按常规窗口尺寸打开。
            if (app.restoreW >= app.minimumWidth && app.restoreH >= app.minimumHeight
                    && app.restoreW < 20000 && app.restoreH < 20000) {
                AppSettings.saveWindowGeometry(Math.round(app.restoreX), Math.round(app.restoreY),
                                               Math.round(app.restoreW), Math.round(app.restoreH));
            }
            return;
        }
        if (app.visibility !== Window.Windowed)
            return;
        AppSettings.saveWindowGeometry(app.x, app.y, app.width, app.height);
    }

    // ---------------- 自绘标题栏：最小化 / 最大化 / 拖动 / 缩放 ----------------
    // 无边框窗口没有系统给的缩放边框和标题栏，这几件事全部自己实现。
    // 缩放热区铺在窗口四条边 + 四个角上（见文件末尾的 ResizeEdges）。

    property bool maximized: false
    // 最大化前的普通几何：还原时用
    property real restoreX: 0
    property real restoreY: 0
    property real restoreW: 1280
    property real restoreH: 820
    // 拖动 / 缩放的抓取点（全局坐标）
    property real grabX: 0
    property real grabY: 0
    property real grabW: 0
    property real grabH: 0
    property real grabWX: 0
    property real grabWY: 0
    // 正在缩放的边：0 = 不在缩放，1 左 2 右 3 上 4 下 5 左上 6 右上 7 左下 8 右下
    property int resizeEdge: 0

    function workArea() {
        const g = AppController.workArea(app.screen ? app.screen.name : "");
        return (g && g.width > 0) ? g : { x: 0, y: 0, width: 1280, height: 820 };
    }

    function toggleMaximize() {
        if (app.maximized) {
            app.x = app.restoreX;
            app.y = app.restoreY;
            app.width = app.restoreW;
            app.height = app.restoreH;
            app.maximized = false;
        } else {
            app.restoreX = app.x;
            app.restoreY = app.y;
            app.restoreW = app.width;
            app.restoreH = app.height;
            const g = app.workArea();
            app.x = g.x;
            app.y = g.y;
            app.width = g.width;
            app.height = g.height;
            app.maximized = true;
        }
        app.saveGeometryNow();
    }

    // 从最大化状态往外拖：先还原成普通大小，鼠标按原来的相对位置落在标题栏上
    function beginWindowDrag(gx, gy) {
        if (app.maximized) {
            const ratio = app.width > 0 ? (gx - app.x) / app.width : 0.5;
            app.x = app.restoreX;
            app.y = app.restoreY;
            app.width = app.restoreW;
            app.height = app.restoreH;
            app.maximized = false;
            // 还原后让鼠标仍停在标题栏的同一相对位置
            app.x = Math.round(gx - ratio * app.width);
            app.y = Math.round(gy - 18);
        }
        app.grabX = gx;
        app.grabY = gy;
    }

    function moveWindowDrag(gx, gy) {
        app.x = Math.round(app.x + (gx - app.grabX));
        app.y = Math.round(app.y + (gy - app.grabY));
        app.grabX = gx;
        app.grabY = gy;
    }

    // 最大化状态下按住边框拖：窗口先还原成普通大小，并把被抓的那条边 / 角
    // 对准指针（另一方向按指针在窗口中的相对位置对齐），再继续走缩放。
    // 精简模式里没有工具栏的还原按钮，如果这里直接 return（原来的 `if (maximized)`），
    // 用户就只能靠拖顶部拖动带还原，边框看起来"不可缩放"（用户 2026-12-15 报）。
    function restoreForResize(edge, gx, gy) {
        if (!app.maximized)
            return;
        const rx = app.width > 0 ? (gx - app.x) / app.width : 0.5;
        const ry = app.height > 0 ? (gy - app.y) / app.height : 0.5;
        app.x = app.restoreX;
        app.y = app.restoreY;
        app.width = app.restoreW;
        app.height = app.restoreH;
        app.maximized = false;
        const left = (edge === 1 || edge === 5 || edge === 7);
        const right = (edge === 2 || edge === 6 || edge === 8);
        const top = (edge === 3 || edge === 5 || edge === 6);
        const bottom = (edge === 4 || edge === 7 || edge === 8);
        if (left) app.x = Math.round(gx);
        else if (right) app.x = Math.round(gx - app.width);
        else app.x = Math.round(gx - rx * app.width);
        if (top) app.y = Math.round(gy);
        else if (bottom) app.y = Math.round(gy - app.height);
        else app.y = Math.round(gy - ry * app.height);
    }

    function beginResize(edge, gx, gy) {
        if (app.maximized)
            return;
        app.resizeEdge = edge;
        app.grabX = gx;
        app.grabY = gy;
        app.grabW = app.width;
        app.grabH = app.height;
        app.grabWX = app.x;
        app.grabWY = app.y;
    }

    function updateResize(gx, gy) {
        if (app.resizeEdge === 0)
            return;
        const dx = gx - app.grabX;
        const dy = gy - app.grabY;
        let nx = app.grabWX, ny = app.grabWY, nw = app.grabW, nh = app.grabH;
        const e = app.resizeEdge;
        if (e === 1) { nx = app.grabWX + dx; nw = app.grabW - dx; }          // 左
        else if (e === 2) { nw = app.grabW + dx; }                            // 右
        else if (e === 3) { ny = app.grabWY + dy; nh = app.grabH - dy; }       // 上
        else if (e === 4) { nh = app.grabH + dy; }                            // 下
        else if (e === 5) { nx = app.grabWX + dx; ny = app.grabWY + dy;        // 左上
                             nw = app.grabW - dx; nh = app.grabH - dy; }
        else if (e === 6) { ny = app.grabWY + dy; nh = app.grabH - dy;          // 右上
                             nw = app.grabW + dx; }
        else if (e === 7) { nx = app.grabWX + dx; nw = app.grabW - dx;          // 左下
                             nh = app.grabH + dy; }
        else if (e === 8) { nw = app.grabW + dx; nh = app.grabH + dy; }         // 右下
        // 最小尺寸：拖左 / 上边时尺寸到头了，窗口的左 / 上边要跟着挪，
        // 否则会出现"拖到最小宽度还继续往左、窗口跟手跑掉"。
        if (nw < app.minimumWidth) {
            nw = app.minimumWidth;
            if (e === 1 || e === 5 || e === 7)
                nx = app.grabWX + app.grabW - nw;
        }
        if (nh < app.minimumHeight) {
            nh = app.minimumHeight;
            if (e === 3 || e === 5 || e === 6)
                ny = app.grabWY + app.grabH - nh;
        }
        app.x = Math.round(nx);
        app.y = Math.round(ny);
        app.width = Math.round(nw);
        app.height = Math.round(nh);
    }

    function endResize() {
        app.resizeEdge = 0;
        app.saveGeometryNow();
    }

    // ---------------- 精简模式：进 / 出 ----------------
    // 2026-12-12 用户定："阅读模式"改名「精简模式」，并且不再是独立模式 ——
    // 它由设置「预览即精简模式」驱动：进预览就自动进来，退预览就自动出去。
    // 工具栏上那个独立按钮已去掉（少一个按钮、少一种模式概念）。
    // 只换外观，不碰几何：窗口留在原地、保持当前大小（用户自己缩放过的尺寸照旧算数，
    // 退出后也不还回去 —— 本来就没动过）。上下页边距由预览那边按 reading 加大。
    // ---------------- 目录（左侧侧栏的“目录”分页） ----------------
    function jumpToTocLine(line) {
        if (app.currentEditor && app.currentEditor.jumpToLine)
            app.currentEditor.jumpToLine(line);
        // 手机窄屏的目录抽屉铺满整屏：跳转后自动收起，才能看到正文切到对应章节；
        // 桌面 / 宽屏侧栏是并排停靠的，不铺满，保持展开。
        if (app.narrow && AppSettings.sidebarVisible)
            AppSettings.sidebarVisible = false;
    }

    function enterReading() {
        // 墨水屏桌面端不许进（半透明卡片会整屏刷新），但移动端只是"收掉工具栏"，
        // 卡片本来就不透明（Tokens.mobile 强制 bgA=1），所以照常允许。
        if (app.reading || (AppSettings.einkMode && !mobile))
            return;
        if (!app.currentDoc) {
            app.toast(Tr.t("先打开一篇文档，再进入精简模式"));
            return;
        }
        if (AppController.busy)
            return;

        // 记下"退出时回哪一档"。已经在预览里的（比如刚在设置里打开「预览即精简」，
        // 或按了快捷键），退出**不能**再回预览 —— 那就等于没退出（设置里预览=精简，
        // 一回去又得进来），所以这种情况直接落回编辑。
        app.readingPrevViewMode = AppSettings.viewMode === 2 ? 0 : AppSettings.viewMode;
        if (findBar.visible)
            findBar.closeBar();
        // 设置抽屉是整页浮层，留着它卡片就被盖住了
        settingsSheet.open = false;
        // **先立 reading 旗标，再切 viewMode**：反过来会踩到 onViewModeChanged ——
        // 那一刻 reading 还是 false，闸门挡不住，会递归进一次 enterReading，
        // 把 readingPrevViewMode 改成 2（退出时就回不到原模式了）。
        AppSettings.readingMode = true;
        AppSettings.viewMode = 2;

        // 钉在最上层。失败（非 Windows / 无句柄）就只是不置顶，其余照常。
        AppController.setWindowTopMost(app, true);
        Qt.callLater(function () {
            if (app.currentEditor)
                app.currentEditor.focusEditor();
        });
    }

    function exitReading() {
        if (!app.reading)
            return;
        AppSettings.readingMode = false;
        AppController.setWindowTopMost(app, false);
        // 手机上精简只有"预览"一档，退出就该回到**编辑**（用户 2026-12-10 定：
        // "退出预览就是编辑"）。桌面上回到进精简之前那一档（分栏 / 编辑）。
        AppSettings.viewMode = app.mobile ? 0 : app.readingPrevViewMode;
        Qt.callLater(function () {
            if (app.currentEditor)
                app.currentEditor.focusEditor();
        });
    }

    function toggleReading() {
        if (app.reading)
            app.exitReading();
        else
            app.enterReading();
    }

    // 墨水屏开关会在 C++ 里直接清掉 readingMode（不允许半透明卡片）。
    // 那条路径没走 exitReading()，视图模式和置顶要在这里补回来；
    // 正常退出也走这里，但两步都是幂等的，不会重复。
    Connections {
        target: AppSettings
        function onReadingModeChanged() {
            if (AppSettings.readingMode)
                return;
            AppController.setWindowTopMost(app, false);
            if (AppSettings.viewMode !== app.readingPrevViewMode)
                AppSettings.viewMode = app.readingPrevViewMode;
        }

        // 「预览即精简模式」的接线（2026-12-12）：viewMode 一进 2（预览）就收掉
        // 工具栏 / 标签条 / 状态条，一离开就恢复。放在同一个 Connections 里 ——
        // 同一 target 开两个 Connections 各写一遍 handler，Qt 只会用到其中一个。
        // 递归是安全的：enterReading() 自己写 viewMode=2，但入口有 `app.reading` 闸门；
        // exitReading() 写回旧模式，`!app.reading` 同样挡住第二次。
        function onViewModeChanged() {
            if (!AppSettings.previewMinimal)
                return;
            if (AppSettings.viewMode === 2)
                app.enterReading();
            else if (app.reading)
                app.exitReading();
        }
        // 开关本身即时生效：已经停在预览上，打开开关马上进精简；
        // 关掉开关时正在精简里，就退出来（回到纯预览，工具栏回来）。
        function onPreviewMinimalChanged() {
            if (AppSettings.previewMinimal) {
                if (AppSettings.viewMode === 2)
                    app.enterReading();
            } else if (app.reading) {
                app.exitReading();
            }
        }
    }

    // 让原生窗口按新透明度重建一次交换链。
    //
    // 踩过的坑：只在 QML 里把 color 改成 "transparent" **不会**让 Windows 上的窗口
    // 真的变成半透明 —— 换色不重建交换链，窗口继续按不透明合成，桌面永远透不上来，
    // 表现就是"阅读模式的透明度设置没有用"（grabWindow 拿到的还是 RGB 而不是 RGBA）。
    // 实测只有**尺寸真的变过一帧**才会重建，所以这里把宽度顶 1px、等一帧再改回来：
    // 60ms 里那 1px 肉眼看不出来，最终几何还是原来的值。
    property real _surfaceRestoreWidth: 0
    property real _surfaceWiggleWidth: 0
    function refreshWindowSurface() {
        // Android 窗口本来就是不透明合成，微动没有意义还会触发一次重排。
        if (Tokens.mobile || !app.windowGeometryRestored)
            return;
        // 一次微动还没收回就别叠加：第二次读到的 w 已经是 +1 的那个值，
        // 目标宽度会记错，最终尺寸永远多 1px。
        if (surfaceRestoreTimer.running)
            return;
        const w = app.width;
        app._surfaceRestoreWidth = w;
        app._surfaceWiggleWidth = w + 1;
        app.width = w + 1;
        surfaceRestoreTimer.restart();
    }

    Timer {
        id: surfaceRestoreTimer
        interval: 60
        repeat: false
        onTriggered: {
            // 只收回自己顶出去的那 1px：期间被用户/系统改过宽度（或刚完成几何
            // 恢复）就不要覆盖，避免拿旧值把窗口拉回默认宽度。
            if (Math.abs(app.width - app._surfaceWiggleWidth) <= 0.5)
                app.width = app._surfaceRestoreWidth;
        }
    }

    // 保存的坐标是否还能用：负坐标是合法的（副屏在主屏左侧），
    // 只要不是"未保存"的哨兵值、也没离谱到屏幕外就行。
    function savedPositionUsable() {
        const x = AppSettings.windowX;
        const y = AppSettings.windowY;
        return x > -20000 && x < 20000 && y > -20000 && y < 20000;
    }

    function restoreWindowGeometry() {
        // Android 的窗口尺寸 / 位置由系统窗口管理器（含分屏、旋转）决定，
        // 拿桌面上存的几何去覆盖只会和系统打架，也不该恢复"最大化"。
        if (mobile)
            return;
        surfaceRestoreTimer.stop();
        // Screen.width/height 是屏幕尺寸（矩形，含任务栏占用的部分），不是工作区。
        // 另外它没有 availableGeometry 属性：曾把这里写成 availableGeometry，
        // 拿到 undefined 后整段 onCompleted 抛错，加载遮罩永远撤不掉。
        const scr = app.screen;
        const availW = scr && scr.width > 0 ? scr.width : 1280;
        const availH = scr && scr.height > 0 ? scr.height : 820;

        let w = Math.max(app.minimumWidth, Math.min(AppSettings.windowWidth, availW));
        let h = Math.max(app.minimumHeight, Math.min(AppSettings.windowHeight, availH));

        // 0.2 及更早的版本把最大化时的整屏几何当成普通几何写进了配置
        // （宽度等于整屏、高度接近整屏）。这种脏数据既不能直接用来开窗，
        // 也不能当作最大化后的还原目标，否则窗口永远"缩不回去"。
        // 只看宽度就够了：下面会把普通窗口宽度压在可用区的 94% 以内，
        // 所以宽度贴到整屏的只可能是最大化残留。
        const legacyMaximized = AppSettings.windowWidth >= availW - 16;
        if (legacyMaximized) {
            w = Math.min(w, 1280);
            h = Math.min(h, 820);
        }

        // 普通窗口不贴满可用区，留一圈边框给用户抓着调整尺寸。
        w = Math.min(w, Math.round(availW * 0.94));
        h = Math.min(h, Math.round(availH * 0.94));
        app.width = w;
        app.height = h;

        if (!legacyMaximized && savedPositionUsable()) {
            app.x = AppSettings.windowX;
            app.y = AppSettings.windowY;
        } else {
            // 主屏居中。不写坐标而交给系统时会沿用上次的级联偏移，位置会漂。
            app.x = Math.round((availW - w) / 2);
            app.y = Math.round((availH - h) / 2);
        }

        if (legacyMaximized && !app.smokeRun)
            AppSettings.saveWindowGeometry(Math.round(app.x), Math.round(app.y),
                                           Math.round(app.width), Math.round(app.height));
        // 桌面端启动一律用常规窗口尺寸（默认 1280×820，或上次记住的尺寸），
        // 不再按旧的 windowMaximized 标志自动铺满屏幕；最大化/还原由用户双击
        // 标题栏或点按钮触发。
    }

    // ---------------- 编辑面板（增量创建） ----------------

    Component {
        id: paneComponent
        DualEditorPane {
            findBarItem: findBar
            onMessage: (text) => app.toast(text)
            onSaveRequested: app.saveCurrent()
            onExternallyChanged: app.onExternalChange(doc)
            onJumpToLineRequested: (line) => app.jumpToTocLine(line)
        }
    }

    // 外部改动提示：某个打开的文件在磁盘上被别的程序改过了。
    // 只弹一次确认，用户点「重新加载」才真的读盘；点「保留」就什么都不动
    // （之后再改还会再弹 —— 别把用户的选择当成"以后都别问了"）。
    property var externalDoc: null
    // 同一时间只弹一个确认框；弹框期间别的文档也被外部改了就先排这儿，
    // 当前这个处理完（重新加载 / 保留）再依次弹，不能像以前那样直接丢掉
    //（丢了以后那份文档的待确认标记一直卡着，后面再怎么改都不会再提示）。
    property var externalQueue: []
    function onExternalChange(doc) {
        if (!doc)
            return;
        if (externalDialog.visible) {
            if (externalQueue.indexOf(doc) < 0)
                externalQueue.push(doc);
            return;
        }
        app.externalDoc = doc;
        externalDialog.open();
    }
    function showNextExternalChange() {
        while (externalQueue.length > 0) {
            const next = externalQueue.shift();
            if (next && app.indexOfDocument(next) >= 0) {
                app.externalDoc = next;
                externalDialog.open();
                return;
            }
        }
    }
    function dropClosedExternalDocs() {
        app.externalQueue = app.externalQueue.filter(
                    (d) => app.indexOfDocument(d) >= 0);
        if (app.externalDoc && app.indexOfDocument(app.externalDoc) < 0) {
            app.externalDoc = null;
            if (externalDialog.visible)
                externalDialog.close();
            app.showNextExternalChange();
        }
    }

    function indexOfDocument(doc) {
        if (!doc)
            return -1;
        for (let i = 0; i < Documents.count; ++i) {
            if (Documents.documentAt(i) === doc)
                return i;
        }
        return -1;
    }

    // 文档 ⇄ 面板对齐。只给新文档建面板、只销毁已关闭文档的面板：
    // Repeater 那种"模型一变全部重建"会把已有标签的光标/滚动位置一起清掉，
    // 界面上还会闪一下。
    // 自检用：当前实际存在的编辑面板数 / 指定位置的面板
    function paneCount() {
        return editorStack.panes.length;
    }

    function paneAt(i) {
        return (i >= 0 && i < editorStack.panes.length) ? editorStack.panes[i] : null;
    }

    function syncPanes() {
        const panes = editorStack.panes;
        for (let i = panes.length - 1; i >= 0; --i) {
            if (app.indexOfDocument(panes[i].doc) < 0) {
                const p = panes[i];
                panes.splice(i, 1);
                // 先脱离布局再销毁：destroy() 是延迟执行的，
                // 只调 destroy 会让 StackLayout 的索引短暂对不上。
                p.parent = null;
                p.destroy();
            }
        }
        for (let i = 0; i < Documents.count; ++i) {
            if (i < panes.length && panes[i].doc === Documents.documentAt(i))
                continue;
            if (i !== panes.length) {
                // 中间插入（当前模型不会这么做）：从这一位起重建，保证顺序
                for (let j = panes.length - 1; j >= i; --j) {
                    const p = panes[j];
                    panes.splice(j, 1);
                    p.parent = null;
                    p.destroy();
                }
            }
            for (let k = i; k < Documents.count; ++k)
                panes.push(paneComponent.createObject(editorStack,
                                                      { doc: Documents.documentAt(k) }));
            break;
        }
    }

    // ---------------- 批量关闭标签 ----------------

    function closeTabsByIndexes(indexes) {
        const docs = [];
        for (let i = 0; i < indexes.length; ++i) {
            const d = Documents.documentAt(indexes[i]);
            if (d)
                docs.push(d);
        }
        app.closeQueue = docs;
        app.processCloseQueue();
    }

    function closeOtherTabs(index) {
        const list = [];
        for (let i = 0; i < Documents.count; ++i) {
            if (i !== index)
                list.push(i);
        }
        app.closeTabsByIndexes(list);
    }

    function closeTabsLeft(index) {
        const list = [];
        for (let i = 0; i < index; ++i)
            list.push(i);
        app.closeTabsByIndexes(list);
    }

    function closeTabsRight(index) {
        const list = [];
        for (let i = index + 1; i < Documents.count; ++i)
            list.push(i);
        app.closeTabsByIndexes(list);
    }

    function closeAllTabs() {
        const list = [];
        for (let i = 0; i < Documents.count; ++i)
            list.push(i);
        app.closeTabsByIndexes(list);
    }

    function processCloseQueue() {
        if (app.closeQueue.length === 0)
            return;
        const doc = app.closeQueue[0];
        const idx = app.indexOfDocument(doc);
        if (idx < 0) {
            app.closeQueue.shift();
            Qt.callLater(app.processCloseQueue);
            return;
        }
        if (doc.modified) {
            app.pendingDoc = doc;
            app.pendingKind = "batch";
            app.pendingIndex = idx;
            unsavedDialog.open();
            return;
        }
        Documents.closeAt(idx);
        app.closeQueue.shift();
        Qt.callLater(app.processCloseQueue);
    }

    // ---------------- 窗口骨架 ----------------

    // 窗口骨架：标题栏 / 工具条 / 正文 / 状态条，全部自己摆。
    // 不用 ApplicationWindow 的 header / footer —— 无边框窗口要在四边铺
    // "拖边框"的热区，header/footer 机制会把内容区缩进去，热区就盖不到整条边。
    //
    // 背景层（三段式的最底层）垫在骨架下面：纯色 / 图片 / 动图 / 粒子 + 遮罩。
    // 它不接鼠标，骨架里各控件若用了半透明的 surface 就会透出它。

    // 阅读模式的卡片底色（readingCard）：整块半透明，桌面从它里面透上来。
    // 贴图类背景（图片 / 动图 / 粒子）交给 BackgroundLayer 按同一个透明度变淡，
    // 这里只负责"纯色 / 无背景"那一路 —— 两种情况都只叠**一层**半透明底，
    // 两层压在一起的话，实际不透明度会比设置值高一大截（88% 会变成 98%+）。
    Rectangle {
        id: readingCard
        anchors.fill: parent
        z: -2
        visible: app.reading
        // 贴图类背景由 BackgroundLayer 自己铺满整块，这里不再垫一层底色
        color: Tokens.imgBg
               ? "transparent"
               : Qt.rgba(Tokens.readingBase.r, Tokens.readingBase.g, Tokens.readingBase.b,
                         app.readingAlpha)
    }

    BackgroundLayer {
        anchors.fill: parent
        z: -1
        // 阅读模式：只留贴图类底图（纯色 / 无背景由 readingCard 那层给），
        // 透明度（Tokens.bgA）由 BackgroundLayer 自己按同一个值处理。
        visible: app.reading ? Tokens.imgBg
                             : (AppSettings.bgKind !== ""
                                || (!Tokens.imgBg && Tokens.glassSheet))
    }

    ColumnLayout {
        anchors.fill: parent
        // 背景层仍然画满整窗；内容让开状态栏 / 导航条 / 刘海。
        anchors.leftMargin: app.safeLeft
        anchors.rightMargin: app.safeRight
        anchors.topMargin: app.safeTop
        anchors.bottomMargin: app.safeBottom
        spacing: 0

        // ---- 物理翻页键（音量键 / 墨水屏阅读器的侧键）----
        // 真正生效的是 C++ 侧 qApp 上的 eventFilter（不依赖焦点）：Qt 把音量键、
        // 翻页键归一成 Key_VolumeUp/VolumeDown、Key_PageUp/PageDown 后发
        // pageKeyRequested。这里的 Keys 只作桌面调试兜底。
        Keys.onPressed: (e) => {
            if (e.key !== Qt.Key_VolumeUp && e.key !== Qt.Key_VolumeDown
                    && e.key !== Qt.Key_PageUp && e.key !== Qt.Key_PageDown)
                return;
            if (!app.currentEditor)
                return;
            const next = (e.key === Qt.Key_VolumeDown || e.key === Qt.Key_PageDown);
            app.currentEditor.pageBy(next ? 1 : -1);
            e.accepted = true;
        }

    Connections {
        target: AppController
        function onPageKeyRequested(dir) {
            if (!app.currentEditor)
                return;
            // 全屏弹层（设置 / 关于）打开时不翻页：那时用户的意图是操作面板。
            // aboutDialog 是 Popup：`open` 是方法（永远 truthy），布尔状态是 `opened`。
            if (settingsSheet.open || aboutDialog.opened)
                return;
            app.currentEditor.pageBy(dir);
        }
        // 旋转 / 强制横屏：逻辑屏幕尺寸变了，窗口宽高绑定会自动跟着变；
        // 这里把位置钉回 (0,0) 并重算安全区（状态栏 / 手势条方向也换了）。
        function onScreenSizeChanged() {
            if (!app.mobile)
                return;
            app.x = 0;
            app.y = 0;
            Qt.callLater(function () {
                app.refreshSafeArea();
                app.applyNarrowDefaults();
            });
        }
    }

    AppToolbar {
        id: toolBar
        Layout.fillWidth: true
        Layout.preferredHeight: app.reading ? 0 : 44
        mobile: app.mobile
        narrow: app.narrow
        appReading: app.reading
        // 阅读模式收起工具栏：卡片里只需要正文和退出按钮
        visible: !app.reading
        // 启动遮罩期间隐藏，避免工具栏先于遮罩露出。
        opacity: app.appReady ? 1 : 0
        appWindow: app
        onNewFile: app.newDocument()
        onOpenFile: app.openFileDialog()
        onOpenFolder: app.openFolderDialog()
        onSaveFile: app.saveCurrent()
        onSaveAsFile: app.saveAsDialog()
        onExportPdf: app.exportPdf()
        onExportDocx: app.exportDocx()
        onRevealCurrent: app.revealCurrent()
        onCloseTab: app.closeTab(Documents.currentIndex)
        onQuitApp: app.requestCloseWindow()
        onAboutApp: app.showAbout()
        onOpenUserGuide: AppController.openUserGuide()

        onUndoEdit: app.undoEdit()
        onRedoEdit: app.redoEdit()
        onCutEdit: app.cutEdit()
        onCopyEdit: app.copyEdit()
        onPasteEdit: app.pasteEdit()
        onSelectAllEdit: app.selectAllEdit()
        onToggleFind: app.toggleFind()
        onInsertImage: app.insertImage()
        onPasteImage: app.pasteImage()
        onToggleBold: app.toggleBold()
        onToggleItalic: app.toggleItalic()
        onToggleStrike: app.toggleStrike()
        onToggleInlineCode: app.toggleInlineCode()
        onToggleUnderline: app.toggleUnderline()
        onInsertLink: app.insertLink()
        onInsertCodeBlock: app.insertCodeBlock()
        onLinePrefix: (kind) => app.applyLinePrefix(kind)


        onOpenSettings: app.openSettings()
        onUpdatePillClicked: {
            if (UpdateChecker.readyToInstall) {
                // 已下载完成：弹确认框，用户确认后才退出并启动安装器
                updateDialog.openConfirm();
            } else {
                // 未下载 / 下载中：弹版本介绍窗（下载中打开则展示进度与取消入口）
                updateDialog.openIntro();
            }
        }
        onCheckUpdateRequested: app.manualCheckForUpdate()
        onEnterReading: app.enterReading()
        onExitReading: app.exitReading()
        onModeChanged: (mode) => AppSettings.viewMode = mode
        onMinimize: app.showMinimized()
        onToggleMaximize: app.toggleMaximize()
        onClose: app.requestCloseWindow()
    }

    // 侧栏 + 正文：SplitView 可拖动分隔条。
    // 宽度上下限与默认值都在 AppSettings.sidebarWidth（C++ 里夹住 210~640，默认 248）；
    // 下限 210 保证头部「工作区/最近打开/目录」分段控件 + 关闭按钮不溢出。
    // 拖动松手后防抖写回设置，重启保持。隐藏侧栏时 SplitView 会自动跳过不可见的
    // 子项，分隔条也跟着消失，不用再手动管。
    SplitView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        orientation: Qt.Horizontal

        handle: Item {
            implicitWidth: 6
            implicitHeight: 1
            // 只有用户真的拖动过才写回设置：窗口 resize 也会改宽度，那不该改设置
            SplitHandle.onPressedChanged: {
                if (!SplitHandle.pressed)
                    sidebarWidthTimer.restart();
            }

            Rectangle {
                anchors.centerIn: parent
                width: SplitHandle.pressed ? 2 : (SplitHandle.hovered ? 2 : 1)
                height: parent.height
                color: SplitHandle.pressed || SplitHandle.hovered
                       ? Tokens.accent : Tokens.line
            }
        }

        SidePanel {
            id: sidePanel
            SplitView.minimumWidth: 210
            SplitView.maximumWidth: 640
            SplitView.preferredWidth: AppSettings.sidebarWidth
            // 阅读模式里侧栏不参与布局（SplitView 会跳过不可见的子项，分隔条也跟着消失）；
            // 手机窄屏改用下面的抽屉，不占正文宽度。
            visible: AppSettings.sidebarVisible && !app.reading && !app.narrow
            appWindow: app
            mode: app.sideMode
        }

        Item {
            SplitView.fillWidth: true
            // 手机上侧栏总是抽屉，正文区要允许窄到手机宽度（不能卡 420）。
            SplitView.minimumWidth: app.mobile ? 0 : 420

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                TabStrip {
                    id: tabStripItem
                    Layout.fillWidth: true
                    appWindow: app
                    mobile: app.mobile
                    narrow: app.narrow
                    // 阅读模式 = 只留正文：标签条也收起来（移动端尤其占地方）。
                    // visible 必须把"有没有文档"也算进去：TabStrip 自己文件里
                    // 声明过 visible:  Documents.count > 0，实例这边再写一条会把它
                    // 覆盖掉 —— 没有文档时 height 是 0，但子项不裁剪，视图切换的
                    // "编 / 栏 / 阅" 胶囊会直接画在工具栏上（真机截图就是这个）。
                    // 安卓（2026-12-11 用户定）：编辑态不要标签条 —— 当前文件名在侧栏
                    // 的抽屉里就能看到，窄屏上这一条 44dp 纯属占地方。
                    // 2026-12-16：安卓平台整体不要标签条（横屏也收掉，用户明确不需要这个组件）。
                    // 桌面照旧。
                    visible: !app.reading && Documents.count > 0 && !app.narrow && !app.mobile
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    WelcomePane {
                        id: welcomePane
                        anchors.fill: parent
                        visible: Documents.count === 0
                        appWindow: app
                    }

                    StackLayout {
                        id: editorStack
                        anchors.fill: parent
                        visible: Documents.count > 0
                        currentIndex: Documents.currentIndex

                        // 面板不用 Repeater：Repeater 在模型变化时会销毁并重建**全部**
                        // delegate —— 每打开一个文件，所有标签的编辑面板都会重来一遍，
                        // 界面闪一下、已有标签的光标和滚动位置也全丢。
                        // 这里按文档手动增删：只给新文档建面板，关掉的才销毁。
                        property var panes: []
                    }

                    // 双指缩放字号（2026-12-10 用户要求）。
                    // 用 PinchHandler 而不是 MultiPointTouchArea：后者只要有手指落下
                    // 就先接管，单指点按落光标会被它吃掉（实测"点了没反应、
                    // 光标永远停在行首"）。PinchHandler 只有**两根手指**才激活，
                    // 单指上下滑 / 单指点按完全不受影响 —— 这就是"两指操作不能和
                    // 上下滑动冲突"的实现方式。
                    // 它自己不改字号（target 为 null），只报 scale；这里按手势起点
                    // 记录的字号 × scale 换算，保证一次手势内线性、不累积漂移。
                    PinchHandler {
                        id: pinchFont
                        target: null
                        minimumScale: 0.2
                        maximumScale: 5

                        property real baseEditor: 0
                        property real basePreview: 0

                        onActiveChanged: {
                            if (active) {
                                pinchFont.baseEditor = AppSettings.editorFontPixelSize;
                                pinchFont.basePreview = AppSettings.previewFontPixelSize;
                                pinchTimer.restart();
                            } else {
                                pinchTimer.stop();
                            }
                        }
                    }

                    Timer {
                        id: pinchTimer
                        interval: 40
                        repeat: true
                        onTriggered: {
                            if (!pinchFont.active)
                                return;
                            const k = pinchFont.scale;
                            const e = Math.round(Math.max(6, Math.min(40,
                                          pinchFont.baseEditor * k)));
                            if (e !== AppSettings.editorFontPixelSize)
                                AppSettings.editorFontPixelSize = e;
                            const p = Math.round(Math.max(6, Math.min(40,
                                          pinchFont.basePreview * k)));
                            if (p !== AppSettings.previewFontPixelSize)
                                AppSettings.previewFontPixelSize = p;
                        }
                    }

                    // 查找条挂在内容区而不是编辑区：分栏时编辑区可能只有
                    // 两百多像素宽，两行输入加按钮放不下会被裁掉。
                    FindBar {
                        id: findBar
                        z: 20
                        anchors.top: parent.top
                        anchors.right: parent.right
                        // 精简模式要让开右上角那一块：顶部 36px 是窗口拖动带
                        // （点输入框上沿会变成移窗口），右上角还并排放着「退出」按钮
                        // 和内缩后的滚动条。所以极简里整条下移到拖动带 / 退出按钮的
                        // 下方，右侧让出滚动条那一列。
                        anchors.topMargin: app.reading ? 42 : 14
                        anchors.rightMargin: app.reading ? 38 : 22
                        width: Math.max(240, Math.min(620,
                                    parent.width - (app.reading ? 82 : 44)))
                        // 纯预览（没有编辑栏）不给「替换为」那一行：那里改完也写不回
                        // 文档，摆着只是让人以为能用（2026-12-13 用户定）。
                        showReplace: AppSettings.viewMode !== 2
                        target: app.currentEditor ? app.currentEditor.findTarget : null
                        // 新编辑器的滚动由 select() 里的 scrollLeftTo 负责
                        scroller: null
                        visible: false
                    }
                }
            }
        }
    }

    StatusBar {
        id: statusBar
        Layout.fillWidth: true
        // 安卓上底部不要状态条：屏幕本来就小，这行信息（UTF-8 / 行列 / 字数）
        // 属于桌面习惯（用户 2026-12-10 定"不需要底部了，背景就一个色"）。
        Layout.preferredHeight: (app.reading || app.mobile) ? 0 : 26
        visible: !app.reading && !app.mobile
        opacity: app.appReady ? 1 : 0
        doc: app.currentDoc
        editor: app.currentEditor
    }

    }   // ColumnLayout（窗口骨架）

    // ---------------- 手机窄屏：侧栏改为覆盖式抽屉（不挤压正文），点空白处关闭。
    // 这里必须放在 ColumnLayout **外面**：布局会接管直接子项的 anchors。
    Item {
        id: sidebarDrawer
        anchors.fill: parent
        z: 60
        visible: app.narrow && AppSettings.sidebarVisible && !app.reading
                 && !settingsSheet.open

        Rectangle {
            anchors.fill: parent
            color: Qt.rgba(0, 0, 0, 0.32)
            MouseArea {
                anchors.fill: parent
                onClicked: AppSettings.sidebarVisible = false
            }
        }
        Rectangle {
            x: app.safeLeft
            // 抽屉自己铺满整列，安全区由内部留白让开（不然状态栏 / 导航条那两段
            // 会露出遮罩灰，抽屉像断成两截）。
            y: 0
            // 手机：抽屉直接铺满（整个宽度都给它）；平板才留"展开一部分"的形态
            width: app.narrow ? Math.max(0, app.width - app.safeLeft - app.safeRight)
                              : Math.min(320, app.width * 0.84)
            height: app.height
            color: Tokens.surface
            SidePanel {
                anchors.fill: parent
                // 状态栏 / 导航条让开：面板底色铺满整列，内容才缩进
                anchors.topMargin: app.safeTop
                anchors.bottomMargin: app.safeBottom
                appWindow: app
                mode: app.sideMode
            }
        }
    }

    // 拖动侧栏分隔条后记住宽度（防抖，避免拖动过程中反复写设置）
    Timer {
        id: sidebarWidthTimer
        interval: 400
        repeat: false
        onTriggered: {
            if (!AppSettings.sidebarVisible)
                return;
            const w = Math.round(sidePanel.width);
            if (w >= 210 && w <= 640)
                AppSettings.sidebarWidth = w;
        }
    }

    DropArea {
        anchors.fill: parent
        onDropped: (drop) => {
            if (!drop.hasUrls)
                return;
            for (let i = 0; i < drop.urls.length; ++i)
                AppController.openUrl(drop.urls[i]);
        }
    }

    // ---------------- 浮层 ----------------

    // 启动遮罩放在最外层并给最高 z：首帧之前盖住尚未就绪的界面，
    // 组件树完成后淡出。ready 时也一并让出鼠标/滚轮事件。
    LoadingOverlay {
        id: loadingOverlay
        ready: app.appReady
        // 大文件在 GUI 线程里排版要几秒，转圈本身也会被堵住，至少把原因写清楚。
        message: app.currentDoc && app.currentDoc.large
                 ? Tr.f("正在排版大文件（约 %1 字符）…", app.currentDoc.charCount)
                 : Tr.t("正在准备界面…")
    }

    // 打开文件 / 扫描目录：AppController 先把遮罩亮出来，再去干同步的读文件与排版，
    // 否则用户看到的是"点下去整个界面就没反应了"。
    BusyOverlay {
        id: busyOverlay
        active: AppController.busy
        message: AppController.busyMessage
    }

    SettingsSheet {
        id: settingsSheet
        anchors.fill: parent
        open: false
        safeTop: app.safeTop
        safeBottom: app.safeBottom
        onAboutRequested: aboutDialog.open()
        onToastRequested: (text) => app.toast(text)
    }

    AboutDialog {
        id: aboutDialog
        objectName: "aboutDialog"
    }

    UpdateDialog {
        id: updateDialog
    }

    // 后台下载中断（弹窗未打开时）的轻量确认：只提示一次；「稍后」仅关提示并保留断点，绝不反复弹
    AppDialog {
        id: switchMirrorDialog
        objectName: "switchMirrorDialog"
        title: Tr.t("GitHub 下载较慢")
        message: Tr.t("当前官方下载源连接中断或长时间无响应。要切换到备用下载源下载吗？")
        buttons: [
            { text: Tr.t("稍后"), variant: "ghost" },
            { text: Tr.t("重试官方源"), variant: "sec" },
            { text: Tr.t("切换备用源"), variant: "pri" }
        ]
        onActionTriggered: (index) => {
            switchMirrorDialog.close();
            if (index === 1)
                UpdateChecker.retryFromPrimary();
            else if (index === 2)
                UpdateChecker.downloadFromMirror(false);
            // index 0（稍后）：只关提示框，不清断点、不弹任何其他窗口；用户可再点顶栏胶囊处理
        }
    }

    property bool mirrorPromptShownThisInterrupt: false
    Connections {
        target: UpdateChecker
        function onDownloadChanged() {
            if (!UpdateChecker.downloadInterrupted) {
                app.mirrorPromptShownThisInterrupt = false;
                return;
            }
            if (!app.mirrorPromptShownThisInterrupt && !updateDialog.opened
                    && !app.closeForUpdate) {
                app.mirrorPromptShownThisInterrupt = true;
                switchMirrorDialog.open();
            }
        }
    }

    // 用户主动手动检查更新（如安卓「更多」菜单「检查更新」）：
    // 只有手动触发的检查才在“已是最新 / 检查失败”时给 toast 提示、有新版本时弹介绍窗；
    // 启动后的后台自动检查一律不弹窗，只由顶栏胶囊提示。
    property bool manualUpdateCheckPending: false
    property bool manualUpdateCheckOpenedDialog: false
    function manualCheckForUpdate() {
        if (UpdateChecker.downloading) {
            updateDialog.openIntro();
            return;
        }
        if (UpdateChecker.readyToInstall) {
            updateDialog.openConfirm();
            return;
        }
        if (UpdateChecker.checking)
            return;
        manualUpdateCheckPending = true;
        manualUpdateCheckOpenedDialog = false;
        UpdateChecker.checkForUpdates();
    }

    Connections {
        target: UpdateChecker
        function onReleaseChanged() {
            if (!app.manualUpdateCheckPending)
                return;
            if (!UpdateChecker.checking && UpdateChecker.hasUpdate && !app.manualUpdateCheckOpenedDialog) {
                app.manualUpdateCheckPending = false;
                app.manualUpdateCheckOpenedDialog = true;
                if (!UpdateChecker.readyToInstall)
                    updateDialog.openIntro();
            }
        }
        function onStatusChanged() {
            if (!app.manualUpdateCheckPending)
                return;
            const m = UpdateChecker.statusMessage;
            if (UpdateChecker.checking)
                return;
            const lower = m.toLowerCase();
            if (lower.indexOf(Tr.t("已是最新").toLowerCase()) >= 0
                    || lower.indexOf(Tr.t("检查更新失败").toLowerCase()) >= 0) {
                app.manualUpdateCheckPending = false;
                app.toast(m);
            }
        }
    }

    // 启动后延迟自动检查更新：不弹任何窗口，查到新版本由顶栏「更新」胶囊提示。
    // 自检进程默认不启用（见 UpdateChecker.autoCheckEnabled），用户点「稍后」或关掉提示也不会重复弹窗。
    Timer {
        id: startupUpdateCheckTimer
        interval: 8000
        running: app.appReady && UpdateChecker.autoCheckEnabled
        repeat: false
        onTriggered: {
            if (!UpdateChecker.downloading && !UpdateChecker.readyToInstall)
                UpdateChecker.checkForUpdates();
        }
    }

    Connections {
        target: UpdateChecker
        function onRequestCloseForInstall() {
            // 若未保存确认弹窗已经打开，不重复触发；closeForUpdate 标志保持到 onClosing。
            app.closeForUpdate = true;
            app.requestCloseWindow();
        }
    }

    AppDialog {
        id: unsavedDialog
        title: Tr.t("未保存的修改")
        message: app.pendingDoc
                 ? Tr.f("「%1」有尚未保存的内容，是否保存？", app.pendingDoc.title)
                 : ""
        buttons: [
            { text: Tr.t("保存"), variant: "pri" },
            { text: Tr.t("不保存"), variant: "sec" },
            { text: Tr.t("取消"), variant: "ghost" }
        ]
        onActionTriggered: (index) => app.resolveUnsaved(index)
    }

    AppDialog {
        id: rootDriveDialog
        title: Tr.t("打开磁盘根目录")
        message: Tr.f("「%1」可能包含大量文件。建议选择具体文件夹；也可以仅浏览此层（逐层展开），或继续后台扫描。", app.rootDrivePath)
        buttons: [
            { text: Tr.t("选择文件夹"), variant: "pri" },
            { text: Tr.t("仅浏览此层"), variant: "sec" },
            { text: Tr.t("继续扫描"), variant: "ghost" }
        ]
        onActionTriggered: (index) => {
            rootDriveDialog.close();
            if (index === 0)
                openFolderDialog.open();
            else if (index === 1 || index === 2)
                AppController.openFolder(app.rootDrivePath);
        }
    }

    AppDialog {
        id: clearRecentDialog
        title: Tr.t("清空历史")
        message: Tr.t("将移除全部最近打开记录（不会删除文件）。")
        buttons: [
            { text: Tr.t("清空"), variant: "pri" },
            { text: Tr.t("取消"), variant: "sec" }
        ]
        onActionTriggered: (index) => {
            clearRecentDialog.close();
            if (index === 0)
                RecentFilesModel.clear();
        }
    }

    AppDialog {
        id: externalDialog
        objectName: "externalDialog"
        title: Tr.t("文件已在磁盘上更改")
        message: app.externalDoc
                 ? Tr.f("「%1」已在磁盘上被其他程序修改。重新加载会用磁盘上的内容替换当前编辑内容。", app.externalDoc.title)
                 : ""
        buttons: [
            { text: Tr.t("重新加载"), variant: "pri" },
            { text: Tr.t("保留当前内容"), variant: "sec" }
        ]
        onActionTriggered: (index) => {
            externalDialog.close();
            const doc = app.externalDoc;
            app.externalDoc = null;
            // 弹框期间文档可能已经被关掉了：死对象不能再碰（indexOfDocument 不做属性访问，安全）。
            if (doc && app.indexOfDocument(doc) >= 0) {
                if (index === 0) {
                    // 重新加载失败时 reload() 会发 saveFailed（当前文档由下面的
                    // onSaveFailed 弹出来）；非当前文档没人接，这里补一句提示。
                    const wasCurrent = doc === app.currentDoc;
                    if (!doc.reload() && !wasCurrent)
                        app.toast(Tr.t("重新加载失败：文件可能正被其他程序占用，请稍后再试"));
                } else {
                    // 「保留当前内容」：放掉待确认标记（清掉它之后外部再改还会再弹）
                    doc.dismissExternalChange();
                }
            }
            Qt.callLater(app.showNextExternalChange);
        }
    }

    Rectangle {
        id: toastBar
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 44
        width: Math.min(parent.width - 80, toastLabel.implicitWidth + 32)
        height: 36
        radius: 18
        color: Tokens.ink
        opacity: app.toastText === "" ? 0 : 0.94
        visible: opacity > 0.01
        z: 90

        Text {
            id: toastLabel
            anchors.centerIn: parent
            text: app.toastText
            width: Math.min(implicitWidth, toastBar.width - 24)
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            font.family: Tokens.uiFont
            font.pixelSize: 12
            color: Tokens.bg
        }
    }

    Timer {
        id: toastTimer
        interval: 2800
        onTriggered: app.toastText = ""
    }

    // 撤遮罩的定时器：留出足够时间让子组件和 C++ 模型完成首帧填充。
    // onCompleted 里启动，兜底定时器保证极端情况下也不会永久卡住。
    Timer {
        id: readyTimer
        interval: 90
        repeat: false
        onTriggered: {
            app.markReady();
            // 首帧与启动遮罩都就绪后再恢复工作区，避免重活挡住首屏。
            if (!app.smokeRun)
                AppController.restoreLastWorkspace();
        }
    }

    // 兜底：极端情况下 readyTimer 没走到，不能让遮罩一直挡着。
    Timer {
        id: readyGuard
        interval: 3000
        repeat: false
        running: !app.appReady
        onTriggered: {
            app.booted = true;
            app.appReady = true;
        }
    }

    Timer {
        id: geometryTimer
        interval: 700
        onTriggered: app.saveGeometryNow()
    }

    // ---------------- 文件对话框 ----------------

    AppFileDialog {
        id: openFileDialog
        title: Tr.t("打开 Markdown 文件")
        fileMode: AppFileDialog.OpenFile
        nameFilters: ["Markdown (*.md *.markdown *.mdown *.mkd *.mdwn)", Tr.t("所有文件 (*)")]
        onAccepted: AppController.openUrl(selectedFile)
    }

    AppFolderDialog {
        id: openFolderDialog
        title: Tr.t("打开文件夹")
        onAccepted: app.openFolderWithGuard(selectedFolder)
    }

    AppFileDialog {
        id: saveFileDialog
        title: Tr.t("保存 Markdown 文件")
        fileMode: AppFileDialog.SaveFile
        defaultSuffix: "md"
        nameFilters: ["Markdown (*.md)", Tr.t("所有文件 (*)")]
        onAccepted: {
            // 另存在工作线程里做，完成后由 FileTaskRunner.saveAsFinished 回来收尾
            //（pendingSaveDoc 要留到那一刻才清，失败 / 取消时还能续问）。
            if (app.pendingSaveDoc) {
                app.pendingSaveDoc.saveAsAsync(selectedFile);
            } else if (app.currentDoc) {
                app.currentDoc.saveAsAsync(selectedFile);
            }
        }
    }

    AppFileDialog {
        id: pdfDialog
        title: Tr.t("导出 PDF")
        fileMode: AppFileDialog.SaveFile
        defaultSuffix: "pdf"
        nameFilters: ["PDF (*.pdf)"]
        onAccepted: {
            if (app.currentDoc)
                app.currentDoc.exportPdfAsync(selectedFile);
        }
    }

    AppFileDialog {
        id: docxDialog
        title: Tr.t("导出 Word 文档")
        fileMode: AppFileDialog.SaveFile
        defaultSuffix: "docx"
        nameFilters: [Tr.t("Word 文档 (*.docx)")]
        onAccepted: {
            if (app.currentDoc)
                app.currentDoc.exportDocxAsync(selectedFile);
        }
    }

    // 另存为 / 导出的进度弹窗：任务跑在工作线程上，界面照常绘制、可取消。
    TaskProgressDialog {
        id: taskProgressDialog
        title: FileTaskRunner.title
        detail: FileTaskRunner.detail
        stage: FileTaskRunner.stage
        progress: FileTaskRunner.progress
        canceling: FileTaskRunner.canceling
        onCancelClicked: FileTaskRunner.cancel()
    }

    Connections {
        target: FileTaskRunner
        // 不用 visible 绑定：Popup 内部会写 visible，绑定会被打断。
        function onRunningChanged() {
            if (FileTaskRunner.running)
                taskProgressDialog.open();
            else
                taskProgressDialog.close();
        }
        function onSaveAsFinished(ok, canceled, doc, path, startRevision, error) {
            const wasPending = app.pendingSaveDoc !== null && app.pendingSaveDoc === doc;
            if (wasPending)
                app.pendingSaveDoc = null;
            if (ok) {
                if (wasPending)
                    app.continuePending();
            } else if (canceled) {
                // 取消不算失败：回到"未保存"三选一，让用户自己决定下一步。
                if (wasPending && app.pendingDoc)
                    unsavedDialog.open();
            } else {
                app.toast(error !== "" ? Tr.f("保存失败：%1", error) : Tr.t("保存失败"));
                if (wasPending && app.pendingDoc)
                    unsavedDialog.open();
            }
        }
        function onExportFinished(kind, ok, canceled, path, error) {
            const isPdf = kind === 1;
            const name = isPdf ? "PDF" : Tr.t("Word 文档");
            if (ok) {
                app.toast(Tr.f("已导出 %1", name));
            } else if (!canceled) {
                app.toast(error !== "" ? Tr.f("导出 %1 失败：%2", name, error)
                                        : Tr.f("导出 %1 失败", name));
            }
        }
    }

    // ---------------- 快捷键 ----------------

    Shortcut {
        sequence: "Ctrl+N"
        context: Qt.ApplicationShortcut
        onActivated: app.newDocument()
    }
    Shortcut {
        sequence: "Ctrl+O"
        context: Qt.ApplicationShortcut
        onActivated: app.openFileDialog()
    }
    Shortcut {
        sequence: "Ctrl+Shift+O"
        context: Qt.ApplicationShortcut
        onActivated: app.openFolderDialog()
    }
    Shortcut {
        sequence: "Ctrl+S"
        context: Qt.ApplicationShortcut
        onActivated: app.saveCurrent()
    }
    Shortcut {
        sequence: "Ctrl+Shift+S"
        context: Qt.ApplicationShortcut
        onActivated: app.saveAsDialog()
    }
    Shortcut {
        sequence: "Ctrl+W"
        context: Qt.ApplicationShortcut
        onActivated: app.closeTab(Documents.currentIndex)
    }
    Shortcut {
        sequence: "Ctrl+F"
        context: Qt.ApplicationShortcut
        onActivated: app.toggleFind()
    }
    Shortcut {
        sequence: "Ctrl+H"
        context: Qt.ApplicationShortcut
        // macOS 上 Ctrl+H 会被映射为 Command+H（系统隐藏应用），不占用。
        enabled: Qt.platform.os !== "osx"
        onActivated: app.toggleFind()
    }
    // macOS 习惯：Cmd+, 打开设置（Qt 在 macOS 把 Ctrl 映射为 Command）。
    Shortcut {
        sequence: "Ctrl+,"
        context: Qt.ApplicationShortcut
        enabled: Qt.platform.os === "osx"
        onActivated: app.openSettings()
    }
    Shortcut {
        sequence: "Ctrl+Shift+V"
        context: Qt.ApplicationShortcut
        onActivated: app.pasteImage()
    }
    Shortcut {
        sequence: "Ctrl+Shift+I"
        context: Qt.ApplicationShortcut
        onActivated: app.insertImage()
    }

    // 调试：滚动条 HUD（会话级开关，不落盘）
    Shortcut {
        sequence: "Ctrl+Shift+F12"
        context: Qt.ApplicationShortcut
        onActivated: AppSettings.scrollHud = !AppSettings.scrollHud
    }
    Shortcut {
        sequence: "Ctrl+Q"
        context: Qt.ApplicationShortcut
        onActivated: app.requestCloseWindow()
    }
    Shortcut {
        sequence: "Ctrl+Shift+X"
        context: Qt.ApplicationShortcut
        onActivated: app.toggleStrike()
    }
    Shortcut {
        sequence: "Ctrl+`"
        context: Qt.ApplicationShortcut
        onActivated: app.toggleInlineCode()
    }
    Shortcut {
        sequence: "Ctrl+K"
        context: Qt.ApplicationShortcut
        onActivated: app.insertLink()
    }
    Shortcut {
        sequence: "Ctrl+Shift+K"
        context: Qt.ApplicationShortcut
        onActivated: app.insertCodeBlock()
    }
    Shortcut {
        sequence: "Ctrl+Shift+U"
        context: Qt.ApplicationShortcut
        onActivated: app.applyLinePrefix("ul")
    }
    Shortcut {
        sequence: "Ctrl+Shift+N"
        context: Qt.ApplicationShortcut
        onActivated: app.applyLinePrefix("ol")
    }
    Shortcut {
        sequence: "Ctrl+Shift+Q"
        context: Qt.ApplicationShortcut
        onActivated: app.applyLinePrefix("quote")
    }
    Shortcut {
        sequence: "Ctrl+B"
        context: Qt.ApplicationShortcut
        onActivated: app.toggleBold()
    }
    Shortcut {
        sequence: "Ctrl+I"
        context: Qt.ApplicationShortcut
        onActivated: app.toggleItalic()
    }
    Shortcut {
        sequence: "Ctrl+U"
        context: Qt.ApplicationShortcut
        onActivated: app.toggleUnderline()
    }
    Shortcut {
        sequence: "Ctrl+Tab"
        context: Qt.ApplicationShortcut
        onActivated: app.nextTab(1)
    }
    Shortcut {
        sequence: "Ctrl+Shift+Tab"
        context: Qt.ApplicationShortcut
        onActivated: app.nextTab(-1)
    }
    // 阅读模式里 Esc 直接退出（只在阅读模式下生效，不影响查找条 / 对话框）
    Shortcut {
        sequence: "Esc"
        context: Qt.ApplicationShortcut
        enabled: app.reading
        onActivated: app.exitReading()
    }
    // 阅读模式的开关本身也给个快捷键，切来切去不用回工具栏找按钮。
    // 没有文档时一并失效：阅读模式只对打开的文章成立。
    Shortcut {
        sequence: "Ctrl+Shift+R"
        context: Qt.ApplicationShortcut
        // 桌面墨水屏没有阅读模式（半透明卡片会触发全屏刷新）；移动端只是精简 UI，照常可用。
        enabled: Documents.count > 0 && (!AppSettings.einkMode || mobile)
        onActivated: app.toggleReading()
    }

    // ---------------- 关联 ----------------

    Connections {
        target: AppController
        function onErrorOccurred(message) { app.toast(message); }
        function onFolderModeChanged() {
            app.sideMode = AppController.folderMode ? 0 : 1;
            if (AppController.folderMode)
                AppSettings.sidebarVisible = true;
        }
    }

    Connections {
        target: Documents
        // 文档增删后对齐面板（只增量建/删，不整体重建）
        function onCountChanged() {
            app.syncPanes();
            app.dropClosedExternalDocs();
            // 阅读模式里把最后一个标签关掉了（Ctrl+W / 菜单都关了）：
            // 卡片没有正文可读，直接退回普通窗口。
            if (Documents.count === 0 && app.reading)
                app.exitReading();
        }
        function onCurrentIndexChanged() {
            Qt.callLater(function () {
                if (app.currentEditor)
                    app.currentEditor.focusEditor();
            });
        }
    }

    Connections {
        target: app.currentDoc ? app.currentDoc : null
        ignoreUnknownSignals: true
        function onSaveFailed(message) {
            // reload() 失败的信息本身已经是完整的一句话（"重新加载失败：…"），
            // 别再套一层"保存失败："。
            app.toast(message.indexOf(Tr.t("重新加载")) === 0 ? message : Tr.f("保存失败：%1", message));
        }
    }

    // 编辑器切换（切标签 / 打开新文档）时，查找条要重新指向新的 TextArea。
    onCurrentEditorChanged: {
        if (findBar.visible)
            findBar.closeBar();
    }

    // ---- 虚拟翻页按钮（当前文档右下角两个悬浮键）----
    // 设置项「虚拟翻页按钮」打开时，只要打开了文档就显示上翻页 / 下翻页两个按钮，
    // 不再区分编辑 / 分栏 / 纯预览模式。墨水屏上滚动翻页每滚一点都要整屏重刷、很卡；
    // 点一下直接按屏翻（和物理翻页键 / 音量键走同一个 pageBy：分栏翻预览、编辑栏翻编辑）。
    // 样式：实色底 + 1px 边框，无动画 / 无半透明（墨水屏不残影）。
    // z: 30 —— 在正文之上、设置抽屉（40）和阅读层（60）之下；抽屉打开时不会浮在遮罩上。
    Item {
        id: virtualPageLayer
        objectName: "virtualPageLayer"
        anchors.fill: parent
        z: 30
        visible: AppSettings.virtualPageButtons && app.currentDoc !== null

        component PageBtn: Rectangle {
            id: pbtn
            property string icon: "chev-d"
            signal clicked()
            width: 48
            height: 48
            radius: width / 2
            color: ma.pressed ? Tokens.surface3 : Tokens.surfaceSolid
            border.width: 1
            border.color: Tokens.line2

            Icon {
                anchors.centerIn: parent
                name: pbtn.icon
                size: 22
                color: Tokens.ink
            }

            MouseArea {
                id: ma
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: pbtn.clicked()
            }
        }

        Column {
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            // 让开滚动条：桌面精简 / 预览模式滚动条内缩 16 + 宽 12（热区再左扩 6），
            // 移动端滚动条贴边宽 10。安全区（手势条 / 刘海）再叠上去。
            anchors.rightMargin: app.safeRight + (app.mobile ? 18 : 40)
            // 桌面底部有 26px 状态条，按钮要整体让开它（再留 18px 呼吸），
            // 否则两个圆键会压在状态栏文字上。
            anchors.bottomMargin: app.safeBottom + 18
                                + ((!app.reading && !app.mobile) ? 26 : 0)
            spacing: 12

            PageBtn {
                objectName: "virtualPrevBtn"
                icon: "chev-u"
                onClicked: if (app.currentEditor) app.currentEditor.pageBy(-1)
            }
            PageBtn {
                objectName: "virtualNextBtn"
                icon: "chev-d"
                onClicked: if (app.currentEditor) app.currentEditor.pageBy(1)
            }
        }
    }

    // ---- 阅读模式的浮层 ----
    // 只有两样东西：顶部一条拖动带（整个窗口可以拖着走）+ 右上角的退出按钮。
    // 其余界面（工具栏 / 标签栏 / 侧栏 / 状态条）在上面已经按 reading 收起来了。
    Item {
        id: readingLayer
        anchors.fill: parent
        z: 60
        visible: app.reading

        // 拖动带：高 36，够抓住，又不至于把正文第一行压掉太多。
        // 和标题栏一样"先试系统移动，平台不支持再退回手动增量"。
        // 右侧让出 38：滚动条在精简模式下内缩成一条独立的小条（SelfDrawnView.edgeClear，
        // 右边 16、宽 12、热区再外扩 6 → 热区左缘在距右 34），拖动带盖到那里就会把
        // "拖滑块"变成"移窗口"。让出来的这一列本来就只有退出按钮和滚动条，不耽误抓窗口。
        MouseArea {
            id: readDrag
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.rightMargin: 38
            anchors.top: parent.top
            height: app.mobile ? 0 : 36
            acceptedButtons: Qt.LeftButton
            cursorShape: Qt.SizeAllCursor

            property bool pending: false
            property bool manual: false
            property real pressGX: 0
            property real pressGY: 0

            onPressed: (m) => {
                const g = readDrag.mapToGlobal(m.x, m.y);
                readDrag.pressGX = g.x;
                readDrag.pressGY = g.y;
                readDrag.pending = true;
                readDrag.manual = false;
            }
            onPositionChanged: (m) => {
                const g = readDrag.mapToGlobal(m.x, m.y);
                if (readDrag.pending) {
                    if (Math.abs(g.x - readDrag.pressGX) < 3
                            && Math.abs(g.y - readDrag.pressGY) < 3)
                        return;
                    readDrag.pending = false;
                    if (AppController.startWindowMove(app))
                        return;   // 系统接管
                    app.beginWindowDrag(readDrag.pressGX, readDrag.pressGY);
                    readDrag.manual = true;
                }
                if (readDrag.manual)
                    app.moveWindowDrag(g.x, g.y);
            }
            onReleased: {
                readDrag.pending = false;
                readDrag.manual = false;
            }
            onCanceled: {
                readDrag.pending = false;
                readDrag.manual = false;
            }
        }

        // 退出精简模式：写「退出」，不再用一个 ×。
        // 右上角本来就挤着查找条自己的 ×，两个叉挨着看（2026-12-13 用户报），
        // 中文小按钮也更明确：这一步是退出极简预览，不是关窗口。
        Btn {
            objectName: "readingExitBtn"
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.topMargin: 3
            anchors.rightMargin: 38
            text: Tr.t("退出")
            size: "sm"
            // 强调色底 + 强调色边框：在纯色底、自定义背景图或浅色底上都能一眼看清
            variant: "tint"
            onClicked: app.exitReading()
        }
    }

    // ---- 无边框窗口的缩放热区 ----
    // 铺在窗口四条边 + 四个角上（Windows 的做法）。按下时记下抓取点，
    // 移动时按增量改 x/y/w/h —— 纯增量，不做"松手后再校正"，
    // 用户看到的每一帧都是手指底下的样子。
    Item {
        id: resizeEdges
        anchors.fill: parent
        z: 100
        // 移动端没有"拉边框改窗口大小"这回事：窗口由系统窗口管理器给（全屏 / 分屏），
        // 四条边上的透明热区只会把靠近边缘的点击 / 滑动抢走（用户 2026-12-10 报）。
        visible: !app.mobile

        // 优先交给系统缩放（`startSystemResize`）：无边框窗口自己改 x/y/w/h 会滞后、
        // 抖动，也没有系统的贴边 / 多屏 DPI 行为（用户 2026-12-02 报"边缘拉伸有问题"）。
        // 系统不支持时（离屏 / 某些平台）退回纯增量手动缩放。
        component Edge: MouseArea {
            property int edge: 0
            property string cursor: "arrow"
            property bool manual: false
            // 对角线只分两种朝向：nw / se 是「\」（SizeFDiag），ne / sw 是「/」（SizeBDiag）。
            // 之前只给 nw 写了 FDiag，se 落到最后的兜底分支拿成了 BDiag ——
            // 右下角的箭头方向是反的（和左上角对不上）。
            cursorShape: cursor === "arrow" ? Qt.ArrowCursor
                         : cursor === "h" ? Qt.SizeHorCursor
                         : cursor === "v" ? Qt.SizeVerCursor
                         : (cursor === "nw" || cursor === "se") ? Qt.SizeFDiagCursor
                         : Qt.SizeBDiagCursor
            // edge 1..8 → Qt::Edges 位（Top=1 Left=2 Right=4 Bottom=8）
            readonly property int sysEdges: edge === 1 ? 2
                                          : edge === 2 ? 4
                                          : edge === 3 ? 1
                                          : edge === 4 ? 8
                                          : edge === 5 ? 3
                                          : edge === 6 ? 5
                                          : edge === 7 ? 10
                                          : 12
            onPressed: (m) => {
                manual = false;
                const g = mapToGlobal(m.x, m.y);
                // 最大化时边框也能拖：先还原到普通大小并对准指针，再开始缩放。
                // 精简模式没有工具栏还原按钮，不能让边框变成死区。
                if (app.maximized)
                    app.restoreForResize(edge, g.x, g.y);
                if (AppController.startWindowResize(app, sysEdges))
                    return;   // 系统接管
                app.beginResize(edge, g.x, g.y);
                manual = true;
            }
            onPositionChanged: (m) => {
                if (!manual || !pressed)
                    return;
                const g = mapToGlobal(m.x, m.y);
                app.updateResize(g.x, g.y);
            }
            onReleased: {
                if (manual)
                    app.endResize();
                manual = false;
            }
            onCanceled: {
                if (manual)
                    app.endResize();
                manual = false;
            }
        }

        Edge {
            edge: 1
            cursor: "h"
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 5
        }
        Edge {
            edge: 2
            cursor: "h"
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 5
        }
        Edge {
            edge: 3
            cursor: "v"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 5
        }
        Edge {
            edge: 4
            cursor: "v"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 5
        }
        Edge {
            edge: 5
            cursor: "nw"
            anchors.left: parent.left
            anchors.top: parent.top
            width: 12
            height: 12
        }
        Edge {
            edge: 6
            cursor: "ne"
            anchors.right: parent.right
            anchors.top: parent.top
            width: 12
            height: 12
        }
        Edge {
            edge: 7
            cursor: "sw"
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            width: 12
            height: 12
        }
        Edge {
            edge: 8
            cursor: "se"
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            width: 12
            height: 12
        }
    }

    onWidthChanged: {
        app.refreshSafeArea();
        app.applyNarrowDefaults();
        geometryTimer.restart();
    }
    onHeightChanged: {
        app.refreshSafeArea();
        geometryTimer.restart();
    }
    onXChanged: geometryTimer.restart()
    onYChanged: geometryTimer.restart()

    onClosing: (close) => {
        if (!app.forceQuit) {
            for (let i = 0; i < Documents.count; ++i) {
                const doc = Documents.documentAt(i);
                if (doc && doc.modified) {
                    close.accepted = false;
                    app.requestCloseWindow();
                    return;
                }
            }
        }
        app.saveGeometryNow();
        // 走到这里说明所有未保存文档都已确认完（保存或用户明确放弃）。
        if (app.closeForUpdate) {
            app.closeForUpdate = false;
            if (!UpdateChecker.launchInstallerNow()) {
                app.forceQuit = false;
                close.accepted = false;
                app.toast(UpdateChecker.statusMessage !== "" ? UpdateChecker.statusMessage
                                                             : Tr.t("无法启动安装程序"));
            }
        }
    }

    Component.onCompleted: {
        // 真机诊断：屏幕几何 / dpr / 窗口实际尺寸都打一行，装到设备上直接 adb logcat 看。
        console.log("geometry: screen=", app.screen ? app.screen.width : -1,
                    app.screen ? app.screen.height : -1,
                    "dpr=", app.screen ? app.screen.devicePixelRatio : -1,
                    "logical=", AppController.logicalScreenW, AppController.logicalScreenH,
                    "win=", app.width, app.height,
                    "mobile=", app.mobile);
        AppController.refreshLogicalScreenSize();
        // 移动端窗口位置交给系统布局，但初始就在 (0,0)，别沿用桌面上存的坐标。
        if (app.mobile) {
            app.x = 0;
            app.y = 0;
        }
        app.restoreWindowGeometry();
        app.windowGeometryRestored = true;
        // 首帧的宽度可能已经是手机宽度（onWidthChanged 不会再触发一次），
        // 安全区和"手机默认收起侧栏"在这里补跑一遍。
        Qt.callLater(function () {
            app.refreshSafeArea();
            app.applyNarrowDefaults();
            // 手机窄屏默认就是**编辑**（用户 2026-12-10 定：不要"编/览"两档，
            // 极简预览是顶栏书本图标临时进去的）。历史设置里可能存着 2（预览）
            // 或 1（分栏），窄屏上这两个都没有意义 —— 启动时一律落回编辑。
            if (app.mobile && app.width < 760 && AppSettings.viewMode !== 0)
                AppSettings.viewMode = 0;
        });
        // 物理翻页键：C++ 侧 qApp 过滤器，只有移动端需要（桌面有 PageUp/Down 原生滚动）
        if (app.mobile)
            AppController.installPageKeyFilter();
        app.sideMode = AppController.folderMode ? 0 : 1;
        app.syncPanes();
        // 等窗口至少渲染一帧后再撤遮罩（callLater 排在首帧之后），
        // 避免遮罩消失与界面绘制之间出现白屏空档。
        Qt.callLater(function () { readyTimer.start(); });
    }
}
