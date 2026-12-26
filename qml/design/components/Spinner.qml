import QtQuick 2.15
import LiteMark
// 统一的旋转进度环：可选底环 + 一段强调色圆弧。
// 启动遮罩、预览首帧、打开文件三处共用，避免各画一份 Canvas。
Item {
    id: sp

    property int size: 20
    property color ringColor: Tokens.accent
    // 20px 的小环不画底环，只留一段弧，和设计稿的细进度条一致
    property bool showTrack: size >= 24
    property real strokeWidth: size >= 24 ? 3 : 2
    property bool running: true

    width: size
    height: size
    implicitWidth: size
    implicitHeight: size

    Rectangle {
        visible: sp.showTrack
        anchors.fill: parent
        radius: width / 2
        color: "transparent"
        border.width: sp.strokeWidth
        border.color: Tokens.line
    }

    Canvas {
        id: arc
        anchors.fill: parent
        antialiasing: true
        rotation: 0

        onPaint: {
            const ctx = getContext("2d");
            ctx.reset();
            ctx.strokeStyle = sp.ringColor;
            ctx.lineWidth = sp.strokeWidth;
            ctx.lineCap = "round";
            ctx.beginPath();
            ctx.arc(width / 2, height / 2, width / 2 - sp.strokeWidth,
                    -Math.PI / 2, -Math.PI / 2 + Math.PI * 0.62);
            ctx.stroke();
        }

        Component.onCompleted: requestPaint()
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()

        NumberAnimation on rotation {
            from: 0
            to: 360
            duration: 880
            loops: Animation.Infinite
            // 墨水屏不转：静态圆弧仍然表示"忙"，但不触发整屏刷新。
            running: sp.running && !Tokens.eink
        }
    }
}
