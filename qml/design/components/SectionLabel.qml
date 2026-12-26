import QtQuick 2.15
import LiteMark
// 小节标题（设计稿里的小号分组标题）
Item {
    id: root
    property string text: ""
    property string hint: ""
    // 分组标题颜色（默认次要墨色；「最近打开」页用强调色突出分组）
    property color titleColor: Tokens.ink3
    // 右侧提示可点（例如「3 张 · 管理」直接打开资源目录）
    property bool hintInteractive: false
    signal hintClicked()

    width: parent ? parent.width : 0
    height: 30

    Text {
        anchors.left: parent.left
        anchors.leftMargin: 18
        anchors.verticalCenter: parent.verticalCenter
        text: root.text
        color: root.titleColor
        font.family: Tokens.uiFont
        font.pixelSize: 11
        font.weight: Font.Bold
        font.letterSpacing: 1.1
    }
    Text {
        id: hintText
        anchors.right: parent.right
        anchors.rightMargin: 18
        anchors.verticalCenter: parent.verticalCenter
        text: root.hint
        color: root.hintInteractive
               ? (hintHover.containsMouse ? Tokens.accent : Tokens.ink3)
               : Tokens.ink4
        font.family: Tokens.uiFont
        font.pixelSize: 11
    }
    MouseArea {
        id: hintHover
        anchors.right: parent.right
        anchors.rightMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        width: hintText.implicitWidth + 8
        height: 24
        enabled: root.hintInteractive
        visible: root.hintInteractive
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.hintClicked()
    }
}
