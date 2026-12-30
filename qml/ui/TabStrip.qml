import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import LiteMark
Item {
    id: strip
    objectName: "tabStrip"

    // 高度归零时必须真的不画：子项默认不裁剪，视图切换的胶囊会溢到工具栏上。
    clip: true

    property var appWindow
    // 手机窄屏：标签更窄、视图切换用单字，给标签列表让出宽度。
    property bool mobile: false
    property bool narrow: false
    readonly property int stripHeight: mobile ? 44 : 38
    // 右键菜单作用于哪个标签
    property int ctxIndex: -1

    function openTabMenu(index, sceneX, sceneY) {
        ctxIndex = index;
        const win = strip.Window.window;
        const maxX = (win ? win.width : 1200) - tabMenu.width - 8;
        const maxY = (win ? win.height : 800) - 220;
        tabMenu.x = Math.max(8, Math.min(sceneX, maxX));
        tabMenu.y = Math.max(8, Math.min(sceneY, maxY));
        tabMenu.open();
    }
    height: (Documents.count > 0 && !AppSettings.readingMode && !strip.mobile) ? stripHeight : 0
    // 阅读模式下整条标签栏收起：卡片里只有正文 + 退出按钮。
    // 移动端整体不要标签条（2026-12-16 用户定：安卓横屏也不要这个组件）。
    // height 也一并归零 —— ColumnLayout 对不可见的子项处理得比较含糊，写死更保险。
    visible: Documents.count > 0 && !AppSettings.readingMode && !strip.mobile

    Rectangle {
        anchors.fill: parent
        // 安卓：和正文同一个底色，整屏就一块色（顶栏也是），不要一条条横带
        color: strip.mobile ? Tokens.bg : Tokens.surface
    }
    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: Tokens.line
        visible: !strip.mobile
    }

    Seg {
        id: viewModeSeg
        // 安卓：视图切换挪到顶栏（窄屏只有编辑 / 预览两档），这里留出整行给标签
        visible: !strip.mobile
        // TabBar 高 38，三选一控件压到 28，避免把标签栏撑高。
        height: 28
        anchors.right: parent.right
        anchors.rightMargin: strip.narrow ? 8 : 10
        anchors.verticalCenter: parent.verticalCenter
        items: strip.narrow ? [Tr.t("编"), Tr.t("栏"), Tr.t("阅")] : [Tr.t("编辑"), Tr.t("分栏"), Tr.t("预览")]
        minCellWidth: strip.narrow ? 34 : 52
        currentIndex: AppSettings.viewMode
        onActivated: (i) => {
            AppSettings.viewMode = i;
            // 「预览即精简」：值没变（比如启动就停在预览档）时也会有信号缺失，
            // 这里补一次进入 —— 否则点「预览」看着没反应，只能先切别的档再切回来。
            if (i === 2 && AppSettings.previewMinimal && strip.appWindow
                    && !strip.appWindow.reading)
                strip.appWindow.enterReading();
        }
    }

    ListView {
        id: list
        anchors.fill: parent
        anchors.rightMargin: viewModeSeg.visible ? viewModeSeg.width + (strip.narrow ? 10 : 18)
                                                 : 6
        orientation: ListView.Horizontal
        spacing: 1
        clip: true
        model: Documents
        boundsBehavior: Flickable.StopAtBounds

        delegate: Rectangle {
            id: tab
            required property int index
            required property string title
            required property bool modified

            readonly property bool current: index === Documents.currentIndex

            width: strip.narrow
                   ? Math.min(150, Math.max(92, label.implicitWidth + 46))
                   : Math.min(220, Math.max(132, label.implicitWidth + 54))
            height: list.height
            color: current ? "transparent"
                           : (tabMouse.containsMouse ? Tokens.surface2 : "transparent")

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 2
                radius: 1
                color: tab.current ? Tokens.accent : "transparent"
            }

            Text {
                id: label
                anchors.left: parent.left
                anchors.leftMargin: 12
                anchors.right: closeArea.left
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                text: tab.title
                color: tab.current ? Tokens.ink : Tokens.ink2
                font.family: Tokens.uiFont
                font.pixelSize: 13
                font.weight: tab.current ? 600 : 400
                elide: Text.ElideRight
            }

            Rectangle {
                id: closeArea
                width: strip.mobile ? 26 : 22
                height: strip.mobile ? 26 : 22
                radius: 6
                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                color: closeMouse.containsMouse ? Tokens.surface3 : "transparent"

                // 未保存：关闭按钮变成小圆点；悬停时临时露出「×」提示可关闭，
                // 保存后（modified=false）恢复常驻「×」。
                Rectangle {
                    id: dirtyDot
                    visible: tab.modified && !closeMouse.containsMouse
                    anchors.centerIn: parent
                    width: 7
                    height: 7
                    radius: 3.5
                    color: Tokens.warn
                }

                Icon {
                    visible: !tab.modified || closeMouse.containsMouse
                    anchors.centerIn: parent
                    name: "x"
                    size: 12
                    color: closeMouse.containsMouse ? Tokens.ink : Tokens.ink3
                }

                MouseArea {
                    id: closeMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (strip.appWindow)
                            strip.appWindow.closeTab(tab.index);
                    }
                }
            }

            // 文件名被省略时，悬停显示完整标题
            ToolTip.visible: tabMouse.containsMouse && label.truncated
            ToolTip.text: tab.title
            ToolTip.delay: 700

            MouseArea {
                id: tabMouse
                anchors.fill: parent
                z: -1
                hoverEnabled: true
                acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
                onClicked: (mouse) => {
                    if (mouse.button === Qt.MiddleButton) {
                        if (strip.appWindow)
                            strip.appWindow.closeTab(tab.index);
                    } else if (mouse.button === Qt.LeftButton) {
                        Documents.currentIndex = tab.index;
                    }
                }
                onPressed: (mouse) => {
                    if (mouse.button !== Qt.RightButton)
                        return;
                    mouse.accepted = true;
                    const p = tab.mapToItem(null, mouse.x, mouse.y);
                    strip.openTabMenu(tab.index, p.x, p.y);
                }
            }
        }

        onCountChanged: {
            if (Documents.currentIndex >= 0)
                positionViewAtIndex(Documents.currentIndex, ListView.Contain);
        }
    }

    Connections {
        target: Documents
        function onCurrentIndexChanged() {
            if (Documents.currentIndex >= 0)
                list.positionViewAtIndex(Documents.currentIndex, ListView.Contain);
        }
    }

    // 标签右键菜单：批量关闭时未保存的会逐个提示
    MenuPopup {
        id: tabMenu
        parent: Overlay.overlay
        width: 210
        items: [
            { text: Tr.t("关闭"), icon: "x",
              action: () => strip.appWindow.closeTab(strip.ctxIndex) },
            { separator: true },
            { text: Tr.t("关闭其他"), enabled: Documents.count > 1,
              action: () => strip.appWindow.closeOtherTabs(strip.ctxIndex) },
            { text: Tr.t("关闭左侧所有"), enabled: strip.ctxIndex > 0,
              action: () => strip.appWindow.closeTabsLeft(strip.ctxIndex) },
            { text: Tr.t("关闭右侧所有"),
              enabled: strip.ctxIndex >= 0 && strip.ctxIndex < Documents.count - 1,
              action: () => strip.appWindow.closeTabsRight(strip.ctxIndex) },
            { separator: true },
            { text: Tr.t("关闭全部"), enabled: Documents.count > 0,
              action: () => strip.appWindow.closeAllTabs() }
        ]
    }
}
