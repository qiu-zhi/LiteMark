import QtQuick 2.15
import LiteMark
// 开关：设计稿 .sw（44×25，圆形滑块 19）
Item {
    id: sw

    property bool checked: false
    signal toggled(bool checked)

    implicitWidth: 44
    implicitHeight: 25

    Rectangle {
        id: track
        anchors.fill: parent
        radius: height / 2
        color: sw.checked ? Tokens.accent : Tokens.surface3
        border.width: 1
        border.color: sw.checked ? Tokens.accent : Tokens.line2

        Rectangle {
            id: knob
            width: 19
            height: width
            radius: width / 2
            y: (track.height - height) / 2
            x: sw.checked ? track.width - width - 2.5 : 2.5
            color: "#FFFFFF"
            border.width: 1
            border.color: Qt.rgba(0, 0, 0, 0.10)

            Behavior on x {
                enabled: Tokens.motion
                NumberAnimation { duration: 150; easing.type: Easing.OutCubic }
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        // 不直接改 checked：调用方通常把 checked 绑定到设置项，
        // 直接赋值会破坏绑定；由调用方在 onToggled 中写回状态。
        onClicked: sw.toggled(!sw.checked)
    }
}
