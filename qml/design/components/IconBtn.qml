import QtQuick 2.15
import LiteMark
// 图标按钮：设计稿 .ibtn（34×34，可选描边/选中态）
Rectangle {
    id: b

    property string icon: ""
    property bool on: false
    property real iconSize: 18
    signal clicked()

    readonly property bool hovered: ma.containsMouse

    implicitWidth: 34
    implicitHeight: 34
    radius: 11
    color: b.on ? Tokens.accentSoft
                : b.hovered ? Tokens.surface2
                : "transparent"
    border.width: b.on ? 1 : 0
    border.color: b.on ? Tokens.accentLine : Tokens.line2

    Icon {
        anchors.centerIn: parent
        name: b.icon
        size: b.iconSize
        color: b.on ? Tokens.accent : (b.hovered ? Tokens.ink : Tokens.ink2)
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: b.clicked()
    }
}
