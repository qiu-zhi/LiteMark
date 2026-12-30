import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
Item {
    id: root

    property var appWindow

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        SectionLabel {
            Layout.fillWidth: true
            text: Tr.t("最近工作区")
            titleColor: Tokens.accent
            visible: WorkspaceStore.recentWorkspaces.length > 0
        }

        ListView {
            id: workspaceList
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(3, WorkspaceStore.recentWorkspaces.length) * 38
            visible: WorkspaceStore.recentWorkspaces.length > 0
            clip: true
            interactive: false
            model: WorkspaceStore.recentWorkspaces

            delegate: Rectangle {
                required property var modelData

                width: workspaceList.width
                height: 38
                radius: Tokens.rM
                color: wsMouse.containsMouse ? Tokens.surface2 : "transparent"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 8
                    spacing: 8

                    Icon {
                        name: "folder"
                        size: 14
                        color: modelData.available ? Tokens.ink3 : Tokens.danger
                    }
                    Text {
                        Layout.fillWidth: true
                        text: modelData.displayName !== "" ? modelData.displayName
                                                          : modelData.root
                        font.family: Tokens.uiFont
                        font.pixelSize: 12
                        color: modelData.available ? Tokens.ink2 : Tokens.ink4
                        elide: Text.ElideMiddle
                    }
                    Text {
                        visible: !modelData.available
                        text: Tr.t("不可用")
                        font.family: Tokens.uiFont
                        font.pixelSize: 10
                        color: Tokens.danger
                    }
                    // 给右上角删除按钮留出位置，避免长路径文字压到按钮上
                    Item { Layout.preferredWidth: 24 }
                }

                IconBtn {
                    id: wsRemoveBtn
                    anchors.right: parent.right
                    anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    icon: "x"
                    iconSize: 12
                    // 安卓没有 hover，移动端常显；桌面端悬停时出现
                    visible: wsMouse.containsMouse || wsRemoveBtn.hovered || Tokens.mobile
                    onClicked: WorkspaceStore.removeRecent(modelData.root)
                }

                MouseArea {
                    id: wsMouse
                    anchors.fill: parent
                    z: -1
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (modelData.available && root.appWindow)
                            root.appWindow.openWorkspacePath(modelData.root);
                    }
                }
            }
        }

        SectionLabel {
            Layout.fillWidth: true
            text: Tr.t("最近文件")
            titleColor: Tokens.accent
            visible: RecentFilesModel.count > 0
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: RecentFilesModel
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            delegate: Rectangle {
                id: row
                required property int index
                required property string path
                required property string title
                required property string folder
                required property bool exists

                readonly property bool current: root.appWindow && root.appWindow.currentDoc
                                                && root.appWindow.currentDoc.filePath === row.path

                width: list.width
                height: 54
                color: current ? Tokens.accentSoft
                               : (mouse.containsMouse ? Tokens.surface2 : "transparent")
                opacity: exists ? 1.0 : 0.55

                ColumnLayout {
                    anchors.left: parent.left
                    anchors.leftMargin: 12
                    anchors.right: removeBtn.left
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2

                    Text {
                        Layout.fillWidth: true
                        text: row.title
                        font.family: Tokens.uiFont
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        color: row.current ? Tokens.accent : Tokens.ink
                        elide: Text.ElideMiddle
                    }
                    Text {
                        Layout.fillWidth: true
                        text: row.exists ? row.folder : Tr.t("文件已不存在")
                        font.family: Tokens.uiFont
                        font.pixelSize: 11
                        color: row.exists ? Tokens.ink4 : Tokens.danger
                        elide: Text.ElideMiddle
                    }
                }

                IconBtn {
                    id: removeBtn
                    anchors.right: parent.right
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    icon: "x"
                    iconSize: 12
                    visible: mouse.containsMouse || removeBtn.hovered
                    onClicked: RecentFilesModel.removeAt(row.index)
                }

                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    z: -1
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (row.exists && root.appWindow)
                            root.appWindow.openPath(row.path);
                        else
                            RecentFilesModel.removeAt(row.index);
                    }
                }
            }
        }

        Column {
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 90 : 0
            visible: RecentFilesModel.count === 0 && WorkspaceStore.recentWorkspaces.length === 0
            spacing: 8
            topPadding: 20

            Icon {
                anchors.horizontalCenter: parent.horizontalCenter
                name: "clock"
                size: 30
                color: Tokens.ink4
            }
            Text {
                width: parent.width
                text: Tr.t("还没有打开过文件")
                horizontalAlignment: Text.AlignHCenter
                font.family: Tokens.uiFont
                font.pixelSize: 13
                color: Tokens.ink3
            }
        }
    }
}
