import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import LiteMark
Item {
    id: root
    objectName: "folderTree"

    property var appWindow

    // 右键菜单的上下文
    property string ctxPath: ""
    property bool ctxIsDir: false

    // 在鼠标位置弹出，并保证整个菜单落在窗口内
    function showContext(path, isDir, sceneX, sceneY) {
        ctxPath = path;
        ctxIsDir = isDir;
        const win = root.Window.window;
        const maxX = (win ? win.width : 1200) - ctxMenu.width - 8;
        const maxY = (win ? win.height : 800) - 160;
        ctxMenu.x = Math.max(8, Math.min(sceneX, maxX));
        ctxMenu.y = Math.max(8, Math.min(sceneY, maxY));
        ctxMenu.open();
    }

    ListView {
        id: list
        anchors.fill: parent
        clip: true
        model: MarkdownTreeModel
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        onContentYChanged: AppController.setWorkspaceScrollTop(Math.max(0, Math.round(contentY)))

        delegate: Rectangle {
            id: row
            required property int index
            required property string name
            required property string path
            required property bool isDir
            required property bool expanded
            required property int depth
            required property string loadState
            required property string errorText
            required property bool hasChildren

            readonly property bool selected: root.appWindow
                                               && root.appWindow.currentDoc
                                               && root.appWindow.currentDoc.filePath === path

            width: list.width
            height: 30
            color: selected ? Tokens.accentSoft
                 : mouse.containsMouse ? Tokens.surface2 : "transparent"

            Row {
                anchors.left: parent.left
                anchors.leftMargin: 10 + depth * 14
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6

                Icon {
                    visible: row.isDir
                    name: row.expanded ? "chev-d" : "chev-r"
                    size: 13
                    anchors.verticalCenter: parent.verticalCenter
                    color: Tokens.ink3
                }
                Icon {
                    visible: !row.isDir
                    name: "note"
                    size: 14
                    anchors.verticalCenter: parent.verticalCenter
                    color: selected ? Tokens.accent : Tokens.ink3
                }
                Text {
                    text: row.name
                    anchors.verticalCenter: parent.verticalCenter
                    font.family: Tokens.uiFont
                    font.pixelSize: 13
                    font.weight: row.isDir ? 500 : 400
                    color: selected ? Tokens.accent : (row.isDir ? Tokens.ink2 : Tokens.ink)
                    elide: Text.ElideRight
                    width: Math.max(40, list.width - 90 - row.depth * 14)
                }
                Text {
                    visible: row.isDir && row.loadState === "loading"
                    text: Tr.t("加载中…")
                    anchors.verticalCenter: parent.verticalCenter
                    font.family: Tokens.uiFont
                    font.pixelSize: 11
                    color: Tokens.ink4
                }
                Text {
                    visible: row.isDir && row.loadState === "loaded" && !row.hasChildren
                    text: Tr.t("空")
                    anchors.verticalCenter: parent.verticalCenter
                    font.family: Tokens.uiFont
                    font.pixelSize: 11
                    color: Tokens.ink4
                }
                Text {
                    visible: row.isDir && row.loadState === "error"
                    text: "!"
                    anchors.verticalCenter: parent.verticalCenter
                    font.family: Tokens.uiFont
                    font.pixelSize: 12
                    font.weight: Font.Bold
                    color: Tokens.danger
                }
            }

            MouseArea {
                id: mouse
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                cursorShape: Qt.PointingHandCursor
                onClicked: (m) => {
                    if (m.button !== Qt.LeftButton)
                        return;
                    if (row.isDir) {
                        MarkdownTreeModel.toggle(row.index);
                    } else {
                        AppController.openFileFromTree(row.path);
                    }
                }
                onPressed: (m) => {
                    if (m.button !== Qt.RightButton)
                        return;
                    m.accepted = true;
                    const p = row.mapToItem(null, m.x, m.y);
                    root.showContext(row.path, row.isDir, p.x, p.y);
                }
            }
        }
    }

    Column {
        anchors.centerIn: parent
        width: parent.width - 40
        spacing: 8
        visible: MarkdownTreeModel.rootPath === ""

        Icon {
            anchors.horizontalCenter: parent.horizontalCenter
            name: "folder"
            size: 30
            color: Tokens.ink4
        }
        Text {
            width: parent.width
            text: Tr.t("尚未打开文件夹")
            horizontalAlignment: Text.AlignHCenter
            font.family: Tokens.uiFont
            font.pixelSize: 13
            color: Tokens.ink3
        }
        Text {
            width: parent.width
            text: Tr.t("菜单栏「文件夹」或把目录拖进窗口")
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            font.family: Tokens.uiFont
            font.pixelSize: 12
            color: Tokens.ink4
        }
    }

    // 工作区恢复：根层就绪后把滚动位置还原到上次保存的像素。
    Timer {
        id: restoreScrollTimer
        interval: 350
        repeat: false
        onTriggered: {
            const maxY = Math.max(0, list.contentHeight - list.height);
            const target = Math.min(AppController.workspaceScrollTop(), maxY);
            if (target > 0)
                list.contentY = target;
        }
    }
    Connections {
        target: MarkdownTreeModel
        function onRootPathChanged() { restoreScrollTimer.restart(); }
    }

    // 右键菜单：挂到窗口 overlay 上，x/y 直接用窗口坐标，
    // 免得换算成侧栏局部坐标后位置漂。
    MenuPopup {
        id: ctxMenu
        parent: Overlay.overlay
        width: 220
        items: [
            { text: Tr.t("打开"), icon: "note", enabled: !root.ctxIsDir,
              action: () => AppController.openFileFromTree(root.ctxPath) },
            { text: Tr.t("重新加载"), icon: "refresh", enabled: root.ctxIsDir,
              action: () => MarkdownTreeModel.reloadDirectory(root.ctxPath) },
            { text: Tr.t("在文件夹中显示"), icon: "folder",
              action: () => AppController.revealPath(root.ctxPath) }
        ]
    }
}
