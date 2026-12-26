import QtQuick 2.15
import QtQuick.Controls 2.15
import LiteMark
SideSheet {
    id: sheet
    objectName: "settingsSheet"

    title: "设置"
    icon: "gear"
    sheetWidth: 388
    dim: true

    // 「版本信息」按钮交给主窗口打开关于对话框：抽屉自己做会跟遮罩抢层级
    signal aboutRequested()
    signal updateRequested()
    signal toastRequested(string text)

    function openFontPicker() {
        fontPicker.openFor(AppSettings.textFontFamily);
    }

    // 打开取色器前的颜色：拖动是实时预览，取消时按这个值还原。
    property string bgOriginal: ""
    property string accentOriginal: ""
    function openColorPicker() {
        bgOriginal = AppSettings.pageBg;
        bgPicker.openWith(AppSettings.pageBg !== ""
                          ? AppSettings.pageBg
                          : (Tokens.effectiveDark ? "#131316" : "#F4EEE1"));
    }
    function openAccentPicker() {
        accentOriginal = AppSettings.accent;
        const p = Tokens.accentPresets[AppSettings.accent];
        accentPicker.openWith(p ? (Tokens.effectiveDark ? p.d : p.l)
                                : AppSettings.accent);
    }

    readonly property var accentOptions: [
        "mint", "crimson", "blue", "plum", "slate"
    ]
    function isPresetAccent() {
        return accentOptions.indexOf(AppSettings.accent) >= 0;
    }
    function selectAccent(name) {
        AppSettings.accent = name;
    }
    function openAbout() {
        sheet.aboutRequested();
    }

    // 背景图库的点击 / 删除 / 文件选择处理集中成函数，自检可直接驱动同一段逻辑。
    // 外部图片会先复制到 exe 同级 backgrounds 目录，之后只引用托管副本。
    function managedBgUrl(url) {
        const raw = url.toString();
        const managed = AppSettings.importBackground(raw);
        return managed !== "" ? managed : raw;
    }
    function selectBgHistory(url) {
        const s = sheet.managedBgUrl(url);
        if (s !== url.toString()) {
            AppSettings.removeBgHistory(url.toString());
            AppSettings.addBgHistory(s);
        }
        AppSettings.bgKind = "image";
        AppSettings.bgSource = s;
        AppSettings.bgImageSource = s;
        AppSettings.addBgHistory(s);
    }
    function removeBgHistory(url) {
        AppSettings.removeBgHistory(url);
    }
    function applyBgSource(url) {
        const s = sheet.managedBgUrl(url);
        AppSettings.bgImageSource = s;
        AppSettings.addBgHistory(s);
        AppSettings.bgSource = s;
        if (AppSettings.bgKind !== "image" && AppSettings.bgKind !== "gif")
            AppSettings.bgKind = "image";
    }
    function importFontFile(url) {
        const family = AppSettings.importFont(url);
        if (family !== "")
            AppSettings.textFontFamily = family;
        return family;
    }

    // 应用内更新：检查仓库最新 Release；有新版本交给主窗口弹窗展示，
    // 设置页这里不再堆状态文字。
    function checkUpdate() {
        UpdateChecker.checkForUpdates();
    }
    Connections {
        target: UpdateChecker
        function onReleaseChanged() {
            if (UpdateChecker.hasUpdate)
                sheet.updateRequested();
        }
        function onStatusChanged() {
            const m = UpdateChecker.statusMessage;
            if (UpdateChecker.hasUpdate || UpdateChecker.downloading || UpdateChecker.checking)
                return;
            if (m.indexOf("已是最新") >= 0 || m.indexOf("检查更新失败") >= 0)
                sheet.toastRequested(m);
        }
    }

    // 主页面预设：无 + 5 个固定底色 + 自定义。
    readonly property var bgPresets: [
        { k: "auto",     n: "无",   c: "" },
        { k: "white",    n: "素白", c: "#FFFFFF" },
        { k: "cream",    n: "宣纸", c: "#F4EEE1" },
        { k: "celadon",  n: "青瓷", c: "#DDE8E0" },
        { k: "graphite", n: "石墨", c: "#141416" }
    ]

    function isCustomBg() {
        if (AppSettings.pageBg === "")
            return false;
        for (let i = 0; i < bgPresets.length; ++i) {
            if (bgPresets[i].c.toUpperCase() === AppSettings.pageBg.toUpperCase())
                return false;
        }
        return true;
    }

    // 背景图片选择。图片与动图共用 AnimatedImage，筛选器一起给。
    function pickBgSource() {
        bgSourceDialog.open();
    }

    // 底色色点：**整个主页面**共用这一份（用户 2026-12-02 定的：背景色不分区，
    // 直接针对整个主页面）。以前编辑区 / 预览区各一排，改一处跟一处，很容易改漏。
    component BgSwatches: Row {
        id: sw

        property string value: ""
        property color autoFill: Tokens.bg
        property bool custom: false

        signal picked(string c)
        signal customPick()

        spacing: 6

        Repeater {
            model: sheet.bgPresets
            delegate: Rectangle {
                id: presDot
                required property var modelData

                readonly property bool on: sw.value.toUpperCase() === modelData.c.toUpperCase()

                width: 22
                height: 22
                radius: 11
                color: modelData.c === "" ? sw.autoFill : modelData.c
                border.width: presDot.on ? 2 : 1
                border.color: presDot.on ? Tokens.ink : Tokens.line2

                Rectangle {
                    visible: presDot.modelData.c === ""
                    anchors.centerIn: parent
                    width: 24
                    height: 1
                    color: Tokens.ink3
                    rotation: -45
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: sw.picked(presDot.modelData.c)
                }
            }
        }

        // 自定义：彩虹点，选中后显示当前自定义色
        RainbowDot {
            on: sw.custom
            value: sw.value
            onPicked: sw.customPick()
        }
    }

    // 自绘颜色选择器（替代平台原生的 ColorDialog）
    ColorPicker {
        id: bgPicker
        objectName: "bgPicker"
        onPreviewed: (c) => AppSettings.pageBg = c.toString().toUpperCase()
        onPicked: (c) => AppSettings.pageBg = c.toString().toUpperCase()
        onCleared: AppSettings.pageBg = ""
        onCancelled: AppSettings.pageBg = sheet.bgOriginal
    }

    ColorPicker {
        id: accentPicker
        objectName: "accentPicker"
        heading: "强调色"
        showFollowTheme: false
        onPreviewed: (c) => AppSettings.accent = c.toString().toUpperCase()
        onPicked: (c) => AppSettings.accent = c.toString().toUpperCase()
        onCancelled: AppSettings.accent = sheet.accentOriginal
    }

    Flickable {
        id: settingsScroll
        objectName: "settingsScroll"
        // 桌面端抽屉贴着窗口右边，右侧 5px 是窗口拉伸热区（resizeEdges，z:100）。
        // 滚动条原来贴在 Flickable 最右缘，点滑块很容易变成拉窗口（用户 2026-12-15 报）。
        // 左右各让 14px：内容仍然居中，滚动条整体落在距窗口右缘 14px 的通道里，
        // 平板 / 手机没有拉伸热区，保持原样贴边。
        anchors.fill: parent
        anchors.leftMargin: Tokens.mobile ? 0 : 14
        anchors.rightMargin: Tokens.mobile ? 0 : 14
        clip: true
        contentWidth: width
        contentHeight: content.implicitHeight + 32
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Column {
            id: content
            width: parent.width
            spacing: 14
            topPadding: 14
            bottomPadding: 20

            Panel {
                width: parent.width - 28
                x: 14
                title: "外观"
                icon: "sun"

                // Android：按真实路径浏览共享存储需要"所有文件访问权限"。
                // 没授权时打开文件夹只能看到应用自己的目录，给一个直达入口。
                RowItem {
                    first: true
                    visible: AppController.mobile
                    title: "文件访问权限"

                    Btn {
                        text: AppController.hasStorageAccess() ? "重新授权" : "去授权"
                        size: "sm"
                        variant: "ghost"
                        onClicked: AppController.requestStorageAccess()
                    }
                }

                RowItem {
                    first: !AppController.mobile
                    title: "强调色"

                    Row {
                        spacing: 6

                        Repeater {
                            model: sheet.accentOptions
                            delegate: Rectangle {
                                required property string modelData
                                readonly property var pair: Tokens.accentPresets[modelData]
                                width: 22
                                height: 22
                                radius: 11
                                color: Tokens.effectiveDark ? pair.d : pair.l
                                border.width: AppSettings.accent === modelData ? 2 : 1
                                border.color: AppSettings.accent === modelData ? Tokens.ink : Tokens.line2

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: sheet.selectAccent(modelData)
                                }
                            }
                        }

                        // 自定义：彩虹点，选中后显示当前自定义色
                        RainbowDot {
                            on: !sheet.isPresetAccent()
                            value: AppSettings.accent
                            onPicked: sheet.openAccentPicker()
                        }
                    }
                }

                // 主页面底色是主题配色的一部分，和强调色放在同一个「外观」组里。
                RowItem {
                    visible: AppSettings.bgKind === "color"
                    title: "主页面"

                    BgSwatches {
                        objectName: "bgSwatches"
                        value: AppSettings.pageBg
                        autoFill: Tokens.bg
                        custom: sheet.isCustomBg()
                        onPicked: (c) => AppSettings.pageBg = c
                        onCustomPick: sheet.openColorPicker()
                    }
                }

                // ---- 背景：类型 / 图片 / 粒子 / 遮罩，全部并入「外观」 ----
                RowItem {
                    title: "类型"

                    Seg {
                        // 墨水屏只保留纯色 / 静态图片，粒子选项直接不出现。
                        items: AppSettings.einkMode ? ["纯色", "图片"]
                                                    : ["纯色", "图片", "粒子"]
                        currentIndex: {
                            const k = AppSettings.bgKind;
                            if (k === "image" || k === "gif") return 1;
                            if (k === "particles") return 2;
                            return 0;
                        }
                        onActivated: (i) => {
                            if (i === 0) {
                                // 纯色：沿用老的主页面底色，没配过就给一个中性色
                                AppSettings.bgKind = "color";
                                if (AppSettings.pageBg === "")
                                    AppSettings.pageBg = "#DDE8E0";
                            } else if (i === 1) {
                                // 有记忆就直接复用最近图片，绝不再强制弹文件选择。
                                // 走 selectBgHistory 保证旧的外部路径也先复制进托管目录。
                                if (AppSettings.bgImageSource !== "") {
                                    sheet.selectBgHistory(AppSettings.bgImageSource);
                                } else if (AppSettings.bgHistory.length > 0) {
                                    sheet.selectBgHistory(AppSettings.bgHistory[0]);
                                } else {
                                    AppSettings.bgKind = "image";
                                    sheet.pickBgSource();
                                }
                            } else if (!AppSettings.einkMode) {
                                AppSettings.bgKind = "particles";
                            }
                        }
                    }
                }

                // 粒子风格：4 个互斥效果，2 列 × 2 行，整体靠右。
                RowItem {
                    visible: AppSettings.bgKind === "particles"
                    title: "粒子效果"

                    Grid {
                        columns: 2
                        spacing: 6

                        Repeater {
                            model: [
                                { key: "constellation", label: "星座连线" },
                                { key: "meteorDust", label: "流星尘场" },
                                { key: "starfield", label: "星空流星" },
                                { key: "seasonRain", label: "雨滴飘落" }
                            ]

                            delegate: Chip {
                                required property var modelData
                                text: modelData.label
                                on: AppSettings.bgParticle === modelData.key
                                onClicked: AppSettings.bgParticle = modelData.key
                            }
                        }
                    }
                }

                // 图片：标题行只保留一个显眼的添加入口，具体选图/切换交给下面的
                // 背景图库（横向胶片带 + 固定「添加」格）。
                RowItem {
                    visible: AppSettings.bgKind === "image" || AppSettings.bgKind === "gif"
                    title: "背景图"

                    Btn {
                        text: "添加图片"
                        size: "sm"
                        variant: "tint"
                        icon: "plus"
                        onClicked: sheet.pickBgSource()
                    }
                }

                // 背景图库：横向滚动（胶片带）。
                // 设置抽屉本身是纵向长列表，背景图历史再用纵向列表会把下面的遮罩 /
                // 文字设置推得很远；横向只占固定一行高度，最近 10 张滑动查看。
                // 左侧「添加」格是常驻入口，空历史时也能一眼看到怎么加图。
                Item {
                    id: bgGallery
                    objectName: "bgGallery"
                    readonly property bool imageKind: AppSettings.bgKind === "image"
                                                      || AppSettings.bgKind === "gif"
                    width: parent.width
                    height: imageKind ? 88 : 0
                    visible: imageKind

                    Row {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        anchors.topMargin: 8
                        spacing: 8

                        Rectangle {
                            id: bgAddTile
                            width: 82
                            height: 58
                            radius: Tokens.rM
                            color: bgAddMouse.containsMouse ? Tokens.accentSoft : Tokens.surface2
                            border.width: 1
                            border.color: bgAddMouse.containsMouse ? Tokens.accentLine : Tokens.line2

                            Column {
                                anchors.centerIn: parent
                                spacing: 2

                                Icon {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    name: "plus"
                                    size: 16
                                    color: Tokens.accent
                                }
                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: "添加"
                                    font.family: Tokens.uiFont
                                    font.pixelSize: 10
                                    color: Tokens.ink3
                                }
                            }

                            MouseArea {
                                id: bgAddMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: sheet.pickBgSource()
                            }
                        }

                        Item {
                            width: parent.width - bgAddTile.width - parent.spacing
                            height: 58

                            ListView {
                                id: bgHistoryList
                                objectName: "bgHistoryList"
                                anchors.fill: parent
                                orientation: ListView.Horizontal
                                spacing: 8
                                clip: true
                                model: AppSettings.bgHistory
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.horizontal: ScrollBar {
                                    policy: ScrollBar.AsNeeded
                                    height: 4
                                }

                                delegate: Rectangle {
                                    required property string modelData
                                    readonly property bool current: AppSettings.bgSource === modelData

                                    width: 82
                                    height: 58
                                    radius: Tokens.rM
                                    color: Tokens.surface2
                                    border.width: current ? 2 : 1
                                    border.color: current ? Tokens.accent : Tokens.line

                                    Image {
                                        anchors.fill: parent
                                        anchors.margins: 2
                                        source: modelData
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                        cache: false
                                    }

                                    Rectangle {
                                        visible: parent.current
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        anchors.margins: 3
                                        width: 15
                                        height: 15
                                        radius: 7.5
                                        color: Tokens.accent

                                        Icon {
                                            anchors.centerIn: parent
                                            name: "check"
                                            size: 9
                                            color: Tokens.accentInk
                                        }
                                    }

                                    MouseArea {
                                        id: thumbMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: sheet.selectBgHistory(modelData)
                                    }

                                    Rectangle {
                                        id: deleteBadge
                                        visible: true
                                        opacity: deleteMouse.containsMouse ? 1.0 : 0.82
                                        anchors.top: parent.top
                                        anchors.right: parent.right
                                        anchors.margins: 3
                                        width: 16
                                        height: 16
                                        radius: 8
                                        color: Qt.rgba(0.05, 0.05, 0.06, 0.78)
                                        border.width: 1
                                        border.color: Tokens.line2

                                        Icon {
                                            anchors.centerIn: parent
                                            name: "x"
                                            size: 9
                                            color: "#FFFFFF"
                                        }

                                        MouseArea {
                                            id: deleteMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: sheet.removeBgHistory(modelData)
                                        }
                                    }
                                }
                            }

                            Text {
                                visible: AppSettings.bgHistory.length === 0
                                anchors.centerIn: parent
                                width: parent.width - 12
                                text: "还没有背景图"
                                horizontalAlignment: Text.AlignHCenter
                                font.family: Tokens.uiFont
                                font.pixelSize: 11
                                color: Tokens.ink3
                            }
                        }
                    }
                }


                // 遮罩：贴图背景的文字极性来源。默认深色遮罩（浅色文字）。
                RowItem {
                    visible: AppSettings.bgKind !== "" && AppSettings.bgKind !== "color"
                             && AppSettings.bgKind !== "particles"
                    title: "遮罩"

                    Seg {
                        items: ["深色", "浅色"]
                        currentIndex: AppSettings.bgMask === "light" ? 1 : 0
                        onActivated: (i) => AppSettings.bgMask = i === 1 ? "light" : "dark"
                    }
                }

                SliderRow {
                    visible: AppSettings.bgKind !== "" && AppSettings.bgKind !== "color"
                             && AppSettings.bgKind !== "particles"
                    title: "遮罩浓度"
                    value: AppSettings.bgMaskOpacity + "%"
                    from: 0
                    to: 100
                    step: 2
                    current: AppSettings.bgMaskOpacity
                    onMoved: (v) => AppSettings.bgMaskOpacity = Math.round(v)
                }

                SliderRow {
                    visible: AppSettings.bgKind !== "" && AppSettings.bgKind !== "color"
                             && AppSettings.bgKind !== "particles"
                    title: "正文区加压"
                    value: AppSettings.bgContentOpacity + "%"
                    from: 0
                    to: 60
                    step: 2
                    current: AppSettings.bgContentOpacity
                    onMoved: (v) => AppSettings.bgContentOpacity = Math.round(v)
                }

                // 整个界面的背景透明度：100% = 不透明（默认），越低桌面透得越多。
                // 工具栏 / 侧栏 / 面板 / 编辑与预览纸面一起变淡，文字颜色不动。
                // 和上面的遮罩项放在一起 —— 都属于"背景透出多少"。
                // 下限 20：再低正文就糊在桌面壁纸上了。
                SliderRow {
                    // 墨水屏 / 移动端没有"窗口透出桌面"这回事。
                    visible: !AppSettings.einkMode && !Tokens.mobile
                    title: "背景透明度"
                    value: AppSettings.bgOpacity + "%"
                    from: 20
                    to: 100
                    step: 2
                    current: AppSettings.bgOpacity
                    onMoved: (v) => AppSettings.bgOpacity = Math.round(v)
                }
            }

            // 墨水屏专项：放在「外观」组下方，模式开关 + 虚拟翻页按钮集中在一组。
            Panel {
                width: parent.width - 28
                x: 14
                title: "墨水屏"
                icon: "monitor"

                RowItem {
                    first: true
                    title: "墨水屏模式"

                    Toggle {
                        checked: AppSettings.einkMode
                        onToggled: (v) => AppSettings.einkMode = v
                    }
                }

                // 虚拟翻页按钮：打开后在编辑 / 分栏 / 预览模式都会显示，不再只限纯预览。
                // 墨水屏上滚动翻页整屏重刷太卡，点按直接按屏翻（与物理翻页键同一路径）。
                RowItem {
                    title: "虚拟翻页按钮"

                    Toggle {
                        checked: AppSettings.virtualPageButtons
                        onToggled: (v) => AppSettings.virtualPageButtons = v
                    }
                }
            }

            Panel {
                width: parent.width - 28
                x: 14
                title: "字体"
                icon: "type"

                RowItem {
                    first: true
                    title: "正文字体"

                    Btn {
                        // 族名可能很长，截一下别把行撑爆；完整名在字体选择器里能看到
                        readonly property string label:
                            AppSettings.textFontFamily === "" ? "系统默认"
                                                              : AppSettings.textFontFamily
                        text: label.length > 18 ? label.slice(0, 17) + "…" : label
                        size: "sm"
                        variant: "sec"
                        icon: "chev-d"
                        onClicked: fontPicker.openFor(AppSettings.textFontFamily)
                    }
                    Btn {
                        text: "导入"
                        size: "sm"
                        variant: "ghost"
                        onClicked: fontImport.open()
                    }
                }

                // 字号仍分编辑 / 预览两处：同一套字体，两边合适的字号并不一样；
                // 两处滑杆的范围保持一致：6~40 px（与 AppSettings 的钳制范围一致）。
                SliderRow {
                    title: "编辑器字号"
                    value: AppSettings.editorFontPixelSize + " px"
                    // 下限放到 6：墨水屏设备的逻辑密度常常偏高（10.65" 只有 600~800dp 宽），
                    // 10px 在那边相当于小标题大小，"调到最小还是很大"（用户 2026-12-10 报）。
                    from: 6
                    to: 40
                    step: 1
                    current: AppSettings.editorFontPixelSize
                    onMoved: (v) => AppSettings.editorFontPixelSize = Math.round(v)
                }

                SliderRow {
                    title: "预览字号"
                    value: AppSettings.previewFontPixelSize + " px"
                    from: 6
                    to: 40
                    step: 1
                    current: AppSettings.previewFontPixelSize
                    onMoved: (v) => AppSettings.previewFontPixelSize = Math.round(v)
                }
            }

            Panel {
                width: parent.width - 28
                x: 14
                title: "页面排版"
                icon: "layout"

                // 编辑区与预览区共用同一组排版参数：行距、左右页边距、上下留白。
                // （属性名仍是历史遗留的 preview*，但实际两边都生效。）
                SliderRow {
                    first: true
                    title: "行距"
                    value: (AppSettings.previewLineSpacing / 100).toFixed(2) + " 倍"
                    from: 100
                    to: 240
                    step: 5
                    current: AppSettings.previewLineSpacing
                    onMoved: (v) => AppSettings.previewLineSpacing = Math.round(v)
                }

                SliderRow {
                    title: "左右页边距"
                    // 0 = 自动（编辑 / 预览各自按面板宽度计算；固定值两边同时生效）
                    value: AppSettings.previewSideMargin > 0
                           ? AppSettings.previewSideMargin + " px" : "自动"
                    from: 0
                    to: 160
                    step: 2
                    current: AppSettings.previewSideMargin
                    onMoved: (v) => AppSettings.previewSideMargin = Math.round(v)
                }

                SliderRow {
                    title: "顶部留白"
                    value: AppSettings.pagePadTop + " px"
                    from: 0
                    to: 120
                    step: 2
                    current: AppSettings.pagePadTop
                    onMoved: (v) => AppSettings.pagePadTop = Math.round(v)
                }

                SliderRow {
                    title: "底部留白"
                    value: AppSettings.pagePadBottom + " px"
                    from: 0
                    to: 200
                    step: 4
                    current: AppSettings.pagePadBottom
                    onMoved: (v) => AppSettings.pagePadBottom = Math.round(v)
                }
            }

            Panel {
                width: parent.width - 28
                x: 14
                title: "编辑器"
                icon: "pen"

                // "自动换行"没有开关了：新版编辑器按行虚拟化，一行必须折在自己的
                // 代理里，关掉换行就得给整个列表做横向滚动，收益不抵复杂度。
                // AppSettings.editorWrap 保留，等以后真做横向滚动再接回来。

                RowItem {
                    first: true

                    title: "显示行号"

                    Toggle {
                        checked: AppSettings.editorLineNumbers
                        onToggled: (v) => AppSettings.editorLineNumbers = v
                    }
                }

                RowItem {
                    title: "双栏滚动联动"

                    Toggle {
                        checked: AppSettings.syncScroll
                        onToggled: (v) => AppSettings.syncScroll = v
                    }
                }

                RowItem {
                    title: "自动保存"

                    // 四个选项平铺太占宽度（窄屏会把标题挤成"自动…"），改成紧凑下拉。
                    Select {
                        items: ["关闭", "2 秒", "5 秒", "10 秒"]
                        currentIndex: {
                            const v = AppSettings.autoSaveSeconds;
                            return v === 2 ? 1 : v === 5 ? 2 : v === 10 ? 3 : 0;
                        }
                        onActivated: (i) => AppSettings.autoSaveSeconds = [0, 2, 5, 10][i]
                    }
                }
            }

            Panel {
                width: parent.width - 28
                x: 14
                title: "预览"
                icon: "eye"

                RowItem {
                    first: true
                    title: "正文宽度"

                    Seg {
                        items: ["自适应", "固定"]
                        currentIndex: AppSettings.previewMaxWidth > 0 ? 1 : 0
                        onActivated: (i) => {
                            if (i === 0)
                                AppSettings.previewMaxWidth = 0;
                            else if (AppSettings.previewMaxWidth === 0)
                                AppSettings.previewMaxWidth = 960;
                        }
                    }
                }

                SliderRow {
                    title: "最大宽度"
                    value: AppSettings.previewMaxWidth > 0
                           ? AppSettings.previewMaxWidth + " px" : "跟随面板"
                    from: 600
                    to: 1600
                    step: 20
                    current: AppSettings.previewMaxWidth > 0 ? AppSettings.previewMaxWidth : 960
                    enabled: AppSettings.previewMaxWidth > 0
                    opacity: enabled ? 1 : 0.45
                    onMoved: (v) => AppSettings.previewMaxWidth = Math.round(v)
                }

                RowItem {
                    title: "显示图片"

                    Toggle {
                        checked: AppSettings.previewShowImages
                        onToggled: (v) => AppSettings.previewShowImages = v
                    }
                }

                RowItem {
                    title: "显示 Mermaid 图"

                    Toggle {
                        checked: AppSettings.previewShowMermaid
                        onToggled: (v) => AppSettings.previewShowMermaid = v
                    }
                }

                // 「精简模式」的唯一入口（2026-12-12 用户定）：以前是工具栏上一个独立按钮，
                // 现在并进预览设置 —— 进了预览就自动收掉工具栏 / 标签条 / 状态条，
                // 只留正文；退出预览（或点右上角 ×）就恢复。
                RowItem {
                    title: "预览即精简模式"
                    // 手机上"预览"本来就等于精简（顶栏只有一个书本图标），
                    // 摆一个不起作用的开关只会让人困惑 —— 只给桌面 / 平板用。
                    visible: !Tokens.mobile

                    Toggle {
                        checked: AppSettings.previewMinimal
                        onToggled: (v) => AppSettings.previewMinimal = v
                    }
                }
            }

            Panel {
                width: parent.width - 28
                x: 14
                title: "行为"
                icon: "sliders"

                RowItem {
                    first: true
                    title: "启动时恢复上次工作区"

                    Toggle {
                        checked: AppSettings.workspaceRestoreLast
                        onToggled: (v) => AppSettings.workspaceRestoreLast = v
                    }
                }

                SliderRow {
                    title: "最近文件上限"
                    value: AppSettings.recentLimit + " 条"
                    from: 10
                    to: 100
                    step: 5
                    current: AppSettings.recentLimit
                    onMoved: (v) => AppSettings.recentLimit = Math.round(v)
                }
            }

            Panel {
                width: parent.width - 28
                x: 14
                title: "版本信息"
                icon: "info"

                RowItem {
                    first: true
                    title: "版本"

                    // 版本号本身就是「关于」的入口：点一下弹出详细关于对话框。
                    // 不再单列构建 / 运行环境 / 数据目录 —— 那些信息在关于里都有。
                    Text {
                        id: versionText

                        text: AppInfo.version
                        anchors.verticalCenter: parent.verticalCenter
                        font.family: Tokens.uiFont
                        font.pixelSize: 13
                        color: versionHover.containsMouse ? Tokens.accent : Tokens.ink2

                        MouseArea {
                            id: versionHover
                            anchors.fill: parent
                            anchors.margins: -4
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: sheet.openAbout()
                        }
                    }
                    Btn {
                        text: UpdateChecker.checking ? "检查中…" : "检查更新"
                        size: "sm"
                        variant: "sec"
                        enabled: !UpdateChecker.checking && !UpdateChecker.downloading
                        onClicked: sheet.checkUpdate()
                    }
                }

                RowItem {
                    title: "允许明文 HTTP 更新源"

                    Toggle {
                        checked: UpdateChecker.allowInsecureHttp
                        onToggled: (v) => UpdateChecker.allowInsecureHttp = v
                    }
                }

                Item {
                    width: parent.width
                    height: updInfoCol.implicitHeight + 22

                    Column {
                        id: updInfoCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        anchors.top: parent.top
                        spacing: 8

                        Text {
                            width: parent.width
                            text: "更新源：" + UpdateChecker.repositoryUrl
                            font.family: Tokens.uiFont
                            font.pixelSize: 11
                            color: Tokens.ink3
                            elide: Text.ElideMiddle
                        }

                        Field {
                            id: tokenField
                            width: parent.width
                            icon: ""
                            placeholder: "私有仓库访问令牌（可选，保存在 settings.ini）"
                            text: UpdateChecker.token
                            onEdited: (t) => {
                                if (UpdateChecker.token !== t)
                                    tokenSaveTimer.restart();
                            }
                            onAccepted: {
                                tokenSaveTimer.stop();
                                if (UpdateChecker.token !== text)
                                    UpdateChecker.token = text;
                            }

                            Timer {
                                id: tokenSaveTimer
                                interval: 600
                                repeat: false
                                onTriggered: {
                                    if (UpdateChecker.token !== tokenField.text)
                                        UpdateChecker.token = tokenField.text;
                                }
                            }
                        }

                        Text {
                            width: parent.width
                            text: "安全说明：token 仅走 HTTPS（本机回环或开启上方开关除外）且只发往同域 API；安装包强制 SHA-256 校验，发版时请提供 GitHub digest 或附带 SHA256SUMS.txt。"
                            font.family: Tokens.uiFont
                            font.pixelSize: 10
                            color: Tokens.ink3
                            wrapMode: Text.WordWrap
                            lineHeight: 1.35
                        }
                    }
                }
            }
        }
    }

    // 字体选择 / 导入：挂在抽屉上，弹出层盖在遮罩之上
    FontPicker {
        id: fontPicker
        objectName: "fontPicker"
        current: AppSettings.textFontFamily
        onPicked: (family) => AppSettings.textFontFamily = family
    }

    AppFileDialog {
        id: fontImport
        objectName: "fontImportDialog"
        title: "导入字体文件"
        fileMode: AppFileDialog.OpenFile
        nameFilters: ["字体文件 (*.ttf *.otf *.ttc)", "所有文件 (*)"]
        onAccepted: sheet.importFontFile(selectedFile)
    }

    // 背景图片选择：图片与动图共用 AnimatedImage，选中后复制到 exe 同级 backgrounds 并保存 file:// URL。
    AppFileDialog {
        id: bgSourceDialog
        objectName: "bgSourceDialog"
        title: "选择背景图片"
        fileMode: AppFileDialog.OpenFile
        nameFilters: ["图片 (*.png *.jpg *.jpeg *.webp *.gif *.bmp)", "所有文件 (*)"]
        onAccepted: sheet.applyBgSource(selectedFile)
    }
}
