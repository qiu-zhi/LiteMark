import QtQuick 2.15
import LiteMark
// 自定义颜色圆点：未选中时显示彩虹渐变，选中时显示当前自定义颜色。
Rectangle {
    id: dot

    property bool on: false
    property color value: "transparent"
    signal picked()

    width: 22
    height: 22
    radius: 11
    border.width: on ? 2 : 1
    border.color: on ? Tokens.ink : Tokens.line2
    color: on ? value : "transparent"

    Rectangle {
        visible: !dot.on
        anchors.fill: parent
        anchors.margins: 1
        radius: 10
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: "#E4573D" }
            GradientStop { position: 0.25; color: "#E0B23C" }
            GradientStop { position: 0.5; color: "#5FAE6E" }
            GradientStop { position: 0.75; color: "#4C93C8" }
            GradientStop { position: 1.0; color: "#8468C0" }
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: dot.picked()
    }
}
