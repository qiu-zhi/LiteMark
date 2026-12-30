import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
Rectangle {
    id: panel

    // 自检要按名字找这个面板（侧栏宽度 / 显隐）
    objectName: "sidePanel"

    property var appWindow
    property int mode: 0          // 0 工作区目录 / 1 最近打开 / 2 文章目录
    // 目录使用的懒加载模型（C++ TocListModel）
    property var tocModel: linesModel ? linesModel.tocModel : null
    property int tocActiveLine: -1
    // 懒加载每页只有 200 条：滚到底时补一页，给一个不占布局的轻提示，
    // 让滚动条位置跳变看起来是"还在加载"，而不是滚不到底。
    property bool tocLoadingHint: false
    Timer {
        id: tocLoadingHintTimer
        interval: 650
        repeat: false
        onTriggered: panel.tocLoadingHint = false
    }
    readonly property bool workspaceMode: AppController.folderMode
    readonly property var linesModel: appWindow && appWindow.currentEditor
                                      ? appWindow.currentEditor.linesModel : null
    // 只有真正切到“目录”分页才加载第一页；打开大文档时完全不扫描标题。
    function ensureTocLoaded() {
        if (tocModel && tocModel.count === 0 && tocModel.hasMore)
            tocModel.ensureFirstPage();
    }
    function loadMoreToc() {
        if (tocModel && tocModel.hasMore) {
            tocLoadingHint = true;
            tocModel.loadMore(200);
            tocLoadingHintTimer.restart();
        }
    }
    onLinesModelChanged: {
        tocActiveLine = -1;
        tocLoadingHint = false;
        tocLoadingHintTimer.stop();
    }
    onTocModelChanged: {
        tocLoadingHint = false;
        tocLoadingHintTimer.stop();
        if (mode === 2)
            ensureTocLoaded();
    }
    onModeChanged: {
        if (mode === 2)
            ensureTocLoaded();
    }
    // 分级加载提示：<150ms 不显示；>1s 追加路径 / 数量 / 取消按钮。
    property bool showTreeLoading: false
    property bool showTreeDetail: false

    color: Tokens.surface
    border.width: 0

    Rectangle {
        anchors.right: parent.right
        width: 1
        height: parent.height
        color: Tokens.line
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- 标题 ----
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 46

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 8
                spacing: 6

                Seg {
                    id: sideTabs
                    // 单文件模式：最近打开 / 目录；工作区模式：工作区 / 最近打开 / 目录。
                    // 内边距压紧（cellPadding:16），窄侧栏下也保证标签 + 关闭按钮不溢出；
                    // 最小宽度由主窗口 SplitView / AppSettings 同步限制在 210。
                    height: 28
                    cellPadding: 16
                    minCellWidth: panel.workspaceMode
                                  ? (panel.width < 238 ? 34 : 44)
                                  : (panel.width < 196 ? 40 : 50)
                    items: panel.workspaceMode
                           ? (panel.width < 238 ? [Tr.t("文件"), Tr.t("最近"), Tr.t("目录")]
                                                : [Tr.t("工作区"), Tr.t("最近打开"), Tr.t("目录")])
                           : (panel.width < 196 ? [Tr.t("最近"), Tr.t("目录")] : [Tr.t("最近打开"), Tr.t("目录")])
                    currentIndex: panel.workspaceMode
                                  ? panel.mode
                                  : (panel.mode === 2 ? 1 : 0)
                    // 写回主窗口，保证打开文件夹时能自动切回“目录”。
                    onActivated: (i) => {
                        if (!panel.appWindow)
                            return;
                        panel.appWindow.sideMode = panel.workspaceMode
                                ? i : (i === 0 ? 1 : 2);
                    }
                }

                Item { Layout.fillWidth: true }

                IconBtn {
                    icon: "x"
                    Layout.minimumWidth: 34
                    Layout.preferredWidth: 34
                    onClicked: AppSettings.sidebarVisible = false
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Tokens.line
        }

        // ---- 当前根目录 ----
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: panel.mode === 0 && MarkdownTreeModel.rootPath !== "" ? 30 : 0
            visible: Layout.preferredHeight > 0

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 10
                spacing: 6

                Icon {
                    name: "folder"
                    size: 14
                    color: Tokens.ink3
                }
                Text {
                    Layout.fillWidth: true
                    text: MarkdownTreeModel.rootName
                    font.family: Tokens.uiFont
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    color: Tokens.ink2
                    elide: Text.ElideMiddle
                }
                // 工作区刷新按钮：只在本行（根目录存在时）出现，从头部下沉到右侧。
                IconBtn {
                    icon: "refresh"
                    iconSize: 14
                    Layout.preferredWidth: 26
                    Layout.preferredHeight: 26
                    Layout.alignment: Qt.AlignVCenter
                    visible: panel.workspaceMode && panel.mode === 0
                    onClicked: MarkdownTreeModel.refresh()
                }
            }
        }

        // ---- 工作区文件搜索（只搜 Markdown 文件名 / 相对路径）----
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 46 : 0
            visible: AppController.folderMode && panel.mode === 0
                     && MarkdownTreeModel.rootPath !== ""

            Field {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                anchors.topMargin: 4
                anchors.bottomMargin: 6
                placeholder: Tr.t("搜索 Markdown 文件")
                icon: "search"
                text: WorkspaceSearchModel.query
                onEdited: (text) => WorkspaceSearchModel.query = text
            }
        }

        // ---- 目录加载状态（非模态，不遮挡编辑区）----
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 54 : 0
            visible: panel.mode === 0 && panel.showTreeLoading
            color: Tokens.surface2

            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 2
                color: Tokens.accent
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 8
                anchors.topMargin: 5
                spacing: 2

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Text {
                        Layout.fillWidth: true
                        text: panel.showTreeDetail
                              ? Tr.f("正在读取目录… %1 项", MarkdownTreeModel.scannedCount)
                              : Tr.t("正在读取目录…")
                        font.family: Tokens.uiFont
                        font.pixelSize: 11
                        color: Tokens.ink3
                        elide: Text.ElideRight
                    }
                    Btn {
                        visible: panel.showTreeDetail
                        text: Tr.t("取消")
                        size: "sm"
                        variant: "ghost"
                        onClicked: AppController.cancelWorkspaceLoad()
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: panel.showTreeDetail
                    text: MarkdownTreeModel.currentScanPath
                    font.family: Tokens.uiFont
                    font.pixelSize: 10
                    color: Tokens.ink4
                    elide: Text.ElideMiddle
                }
            }
        }

        // ---- 错误汇总 / 未完整扫描提示 ----
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 28 : 0
            visible: panel.mode === 0
                     && (MarkdownTreeModel.incomplete || MarkdownTreeModel.errorCount > 0)
            color: Tokens.surface2
            Text {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                verticalAlignment: Text.AlignVCenter
                text: MarkdownTreeModel.errorCount > 0
                      ? Tr.f("未完整扫描：%1 个目录无法读取", MarkdownTreeModel.errorCount)
                      : Tr.f("目录过大，已显示前 %1 项（未完整扫描）", MarkdownTreeModel.count)
                font.family: Tokens.uiFont
                font.pixelSize: 11
                color: Tokens.danger
                elide: Text.ElideRight
            }
        }

        // ---- 列表 ----
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: panel.mode === 2
                          ? 3
                          : panel.mode === 1
                            ? 1
                            : (WorkspaceSearchModel.query.trim().length > 0 ? 2 : 0)

            FolderTree {
                appWindow: panel.appWindow
            }

            RecentList {
                appWindow: panel.appWindow
            }

            Item {
                id: searchResults

                ListView {
                    id: searchList
                    anchors.fill: parent
                    clip: true
                    model: WorkspaceSearchModel
                    boundsBehavior: Flickable.StopAtBounds

                    delegate: Rectangle {
                        required property string name
                        required property string path
                        required property string relativePath

                        width: searchList.width
                        height: 46
                        color: searchMouse.containsMouse ? Tokens.surface2 : "transparent"

                        Row {
                            anchors.left: parent.left
                            anchors.leftMargin: 12
                            anchors.right: parent.right
                            anchors.rightMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 8

                            Icon {
                                name: "note"
                                size: 14
                                color: Tokens.ink3
                            }

                            Column {
                                width: parent.width - 30
                                spacing: 2

                                Text {
                                    width: parent.width
                                    text: name
                                    font.family: Tokens.uiFont
                                    font.pixelSize: 13
                                    color: Tokens.ink
                                    elide: Text.ElideMiddle
                                }
                                Text {
                                    width: parent.width
                                    text: relativePath
                                    font.family: Tokens.uiFont
                                    font.pixelSize: 10
                                    color: Tokens.ink4
                                    elide: Text.ElideMiddle
                                }
                            }
                        }

                        MouseArea {
                            id: searchMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: AppController.openFileFromTree(path)
                        }
                    }
                }

                Text {
                    visible: WorkspaceSearchModel.query.trim().length > 0
                             && !WorkspaceSearchModel.searching
                             && WorkspaceSearchModel.count === 0
                    anchors.centerIn: parent
                    width: parent.width - 32
                    text: Tr.t("没有找到 Markdown 文件")
                    horizontalAlignment: Text.AlignHCenter
                    font.family: Tokens.uiFont
                    font.pixelSize: 12
                    color: Tokens.ink3
                }
            }

            // ---- 文章目录（mode = 2）：标题列表 ----
            Item {
                id: tocPage
                objectName: "tocPanel"

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 38
                        Layout.leftMargin: 12
                        Layout.rightMargin: 8
                        spacing: 8

                        Text {
                            visible: panel.tocModel && panel.tocModel.count > 0
                            text: Tr.f("%1 条", (panel.tocModel ? panel.tocModel.count : 0)
                                  + (panel.tocModel && panel.tocModel.hasMore ? "+" : ""))
                            font.family: Tokens.uiFont
                            font.pixelSize: 11
                            color: Tokens.ink3
                        }
                        Item { Layout.fillWidth: true }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: Tokens.line
                    }

                    Item {
                        id: tocBody
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ListView {
                            id: tocListView
                            objectName: "tocListView"
                            anchors.fill: parent
                            anchors.topMargin: 6
                            anchors.bottomMargin: 8
                            clip: true
                            model: panel.tocModel
                            boundsBehavior: Flickable.StopAtBounds
                            onContentYChanged: {
                                if (visible && contentHeight > height
                                        && panel.tocModel && panel.tocModel.hasMore
                                        && contentY + height >= contentHeight - 300)
                                    panel.loadMoreToc();
                            }

                            delegate: Rectangle {
                                id: tocRow
                                required property int index
                                required property int level
                                required property int line
                                required property string title
                                readonly property int lvl: level > 0 ? level : 1
                                readonly property int targetLine: line
                                readonly property bool active: panel.tocActiveLine === targetLine

                                width: tocListView.width
                                height: 30
                                color: tocMouse.containsMouse ? Tokens.surface2
                                     : (active ? Tokens.surface2 : "transparent")

                                Rectangle {
                                    visible: tocRow.active
                                    anchors.left: parent.left
                                    anchors.leftMargin: 8
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 3
                                    height: 16
                                    radius: 1.5
                                    color: Tokens.accent
                                }

                                Text {
                                    anchors.left: parent.left
                                    anchors.leftMargin: 20 + (tocRow.lvl - 1) * 16
                                    anchors.right: parent.right
                                    anchors.rightMargin: 10
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: tocRow.title
                                    color: tocRow.lvl === 1 ? Tokens.ink : Tokens.ink2
                                    font.family: Tokens.uiFont
                                    font.pixelSize: 13
                                    font.weight: tocRow.lvl === 1 ? 600 : 400
                                    elide: Text.ElideRight
                                }

                                MouseArea {
                                    id: tocMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        panel.tocActiveLine = tocRow.targetLine;
                                        if (panel.appWindow)
                                            panel.appWindow.jumpToTocLine(tocRow.targetLine);
                                    }
                                }
                            }
                        }

                        Text {
                            anchors.centerIn: parent
                            width: parent.width - 32
                            horizontalAlignment: Text.AlignHCenter
                            visible: !panel.tocModel || panel.tocModel.count === 0
                            text: !panel.linesModel ? Tr.t("打开文档后显示目录")
                                  : (panel.tocModel && panel.tocModel.hasMore
                                     ? Tr.t("正在加载目录…") : Tr.t("当前文档没有标题"))
                            color: Tokens.ink3
                            font.family: Tokens.uiFont
                            font.pixelSize: 13
                            wrapMode: Text.Wrap
                        }

                        // 目录列表滚动条：默认 ScrollBar 的 handle 在超大目录下会缩成
                        // 几像素高，几乎抓不住；这里自己画，保证最小 36px，命中区放宽到 12px。
                        Rectangle {
                            id: tocScrollBar
                            objectName: "tocListScrollBar"
                            visible: tocListView.height > 0
                                     && tocListView.contentHeight > tocListView.height + 0.5
                            anchors.right: parent.right
                            anchors.rightMargin: 2
                            anchors.top: parent.top
                            anchors.topMargin: 6
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 8
                            width: 12
                            color: "transparent"
                            z: 8

                            readonly property real trackH: height
                            readonly property real ratio: tocListView.contentHeight > 0
                                    ? tocListView.height / tocListView.contentHeight : 1
                            readonly property real handleH: Math.min(trackH,
                                    Math.max(36, trackH * ratio))
                            readonly property real maxContentY: Math.max(0,
                                    tocListView.contentHeight - tocListView.height)
                            readonly property real handleY: maxContentY > 0 && trackH > handleH
                                    ? (tocListView.contentY / maxContentY) * (trackH - handleH)
                                    : 0

                            Rectangle {
                                id: tocScrollHandle
                                objectName: "tocListScrollHandle"
                                width: 6
                                height: tocScrollBar.handleH
                                radius: 3
                                anchors.right: parent.right
                                anchors.rightMargin: 2
                                y: Math.max(0, Math.min(tocScrollBar.trackH - height,
                                                       tocScrollBar.handleY))
                                color: tocScrollMouse.pressed ? Tokens.accent : Tokens.ink3
                                opacity: tocScrollMouse.pressed || tocScrollMouse.containsMouse ? 0.9
                                         : (tocListView.moving || tocListView.flicking ? 0.75 : 0.5)
                                Behavior on opacity { NumberAnimation { duration: 140 } }
                            }

                            MouseArea {
                                id: tocScrollMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.SizeVerCursor
                                property real pressContentY: 0
                                property real pressY: 0
                                onPressed: (mouse) => {
                                    tocScrollMouse.pressContentY = tocListView.contentY;
                                    tocScrollMouse.pressY = mouse.y;
                                }
                                onPositionChanged: (mouse) => {
                                    if (!pressed)
                                        return;
                                    const travel = tocScrollBar.trackH - tocScrollBar.handleH;
                                    if (travel <= 0)
                                        return;
                                    const dy = mouse.y - tocScrollMouse.pressY;
                                    tocListView.contentY = Math.max(0, Math.min(
                                            tocScrollBar.maxContentY,
                                            tocScrollMouse.pressContentY
                                            + dy / travel * tocScrollBar.maxContentY));
                                }
                            }
                        }

                        // 懒加载提示：悬浮在底部，不占列表布局高度。
                        Rectangle {
                            id: tocLoadChip
                            objectName: "tocLoadChip"
                            property int dotPhase: 0
                            visible: panel.tocLoadingHint && panel.tocModel
                                     && panel.tocModel.hasMore && panel.tocModel.count > 0
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 10
                            width: tocLoadChipRow.implicitWidth + 20
                            height: 22
                            radius: 11
                            color: Tokens.surface2
                            border.width: 1
                            border.color: Tokens.line
                            z: 10

                            Timer {
                                interval: 260
                                repeat: true
                                running: tocLoadChip.visible
                                onTriggered: tocLoadChip.dotPhase = (tocLoadChip.dotPhase + 1) % 3
                            }

                            RowLayout {
                                id: tocLoadChipRow
                                anchors.centerIn: parent
                                spacing: 5
                                Text {
                                    text: Tr.t("正在加载更多")
                                    color: Tokens.ink3
                                    font.family: Tokens.uiFont
                                    font.pixelSize: 11
                                }
                                Row {
                                    Layout.alignment: Qt.AlignVCenter
                                    spacing: 2
                                    Repeater {
                                        model: 3
                                        Rectangle {
                                            required property int index
                                            width: 3
                                            height: 3
                                            radius: 1.5
                                            color: Tokens.ink3
                                            opacity: tocLoadChip.dotPhase === index ? 0.95 : 0.3
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // ---- 底部清空按钮：只在“最近打开”分页出现，目录页不显示 ----
        Rectangle {
            visible: panel.mode === 1 && RecentFilesModel.count > 0
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 46 : 0
            color: Tokens.surface

            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: Tokens.line
            }
            Btn {
                anchors.centerIn: parent
                width: Math.max(72, Math.min(parent.width - 24, 200))
                text: Tr.t("清空")
                size: "sm"
                variant: "ghost"
                onClicked: {
                    if (panel.appWindow)
                        panel.appWindow.confirmClearRecent();
                }
            }
        }

    }

    Component.onCompleted: {
        WorkspaceSearchModel.rootPath = MarkdownTreeModel.rootPath;
        if (mode === 2)
            ensureTocLoaded();
    }

    Timer {
        id: treeLoadingDelay
        interval: 150
        onTriggered: panel.showTreeLoading = true
    }
    Timer {
        id: treeDetailDelay
        interval: 1000
        onTriggered: panel.showTreeDetail = true
    }
    Connections {
        target: MarkdownTreeModel
        function onRootPathChanged() {
            WorkspaceSearchModel.rootPath = MarkdownTreeModel.rootPath
            if (MarkdownTreeModel.rootPath === "")
                WorkspaceSearchModel.query = "";
        }
        function onLoadingChanged() {
            if (MarkdownTreeModel.loading) {
                panel.showTreeLoading = false;
                panel.showTreeDetail = false;
                treeLoadingDelay.restart();
                treeDetailDelay.restart();
            } else {
                treeLoadingDelay.stop();
                treeDetailDelay.stop();
                panel.showTreeLoading = false;
                panel.showTreeDetail = false;
            }
        }
    }
}
