import QtQuick 2.15
import LiteMark
// 打开文件 / 扫描目录时的窗口级遮罩。
// 这些活是同步做的：遮罩画出来之后主线程就会被占住，动画会冻，
// 但至少能明确告诉用户"在干活"，并挡住这期间的误操作。
Rectangle {
    id: overlay

    property bool active: false
    property string message: ""

    anchors.fill: parent
    z: 88
    visible: active
    enabled: active
    color: Qt.rgba(Tokens.bg.r, Tokens.bg.g, Tokens.bg.b, 0.92)

    MouseArea {
        anchors.fill: parent
        preventStealing: true
        onWheel: (wheel) => wheel.accepted = true
    }

    Column {
        anchors.centerIn: parent
        spacing: 14

        Spinner {
            anchors.horizontalCenter: parent.horizontalCenter
            size: 24
            running: overlay.active
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: overlay.message
            font.family: Tokens.uiFont
            font.pixelSize: 12
            color: Tokens.ink3
        }
    }
}
