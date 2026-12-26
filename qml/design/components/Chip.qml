import QtQuick 2.15
import LiteMark
// 筛选胶囊：设计稿 .chip（30 高；选中反色为 ink）
Rectangle {
    id: chip

    property string text: ""
    property bool on: false
    signal clicked()

    readonly property bool hovered: ma.containsMouse

    implicitWidth: label.implicitWidth + 26
    implicitHeight: Tokens.chipH
    radius: 8
    color: chip.on ? Tokens.ink
         : (chip.hovered ? Tokens.surface2 : Tokens.surface)
    border.width: 1
    border.color: chip.on ? Tokens.ink : Tokens.line2

    Text {
        id: label
        anchors.centerIn: parent
        text: chip.text
        font.family: Tokens.uiFont
        font.pixelSize: 12
        font.weight: chip.on ? 600 : 500
        color: chip.on ? Tokens.bg : Tokens.ink2
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: chip.clicked()
    }
}
