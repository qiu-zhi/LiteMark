import QtQuick 2.15
import LiteMark
// 滑杆：设计稿 .sl（轨道 4px，滑块 18 白底描边）
Item {
    id: s

    property real from: 0
    property real to: 100
    property real step: 1
    property real value: 0
    signal moved(real v)

    // 拖动期间用内部值显示滑块，不去写 value：value 通常是调用方的绑定，
    // 直接赋值会永久破坏绑定，之后再改设置滑块就不动了。
    property real _dragValue: 0
    readonly property real _shownValue: ma.pressed ? _dragValue : value

    implicitHeight: 22
    height: 22

    readonly property real ratio: (to - from) <= 0 ? 0
                                   : Math.max(0, Math.min(1, (_shownValue - from) / (to - from)))

    Rectangle {
        id: track
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width
        height: 4
        radius: 2
        color: Tokens.surface3
    }
    Rectangle {
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, track.width * s.ratio)
        height: 4
        radius: 2
        color: Tokens.accent
    }
    Rectangle {
        id: knob
        width: 18
        height: 18
        radius: 9
        x: Math.max(0, Math.min(track.width - width, track.width * s.ratio - width / 2))
        anchors.verticalCenter: parent.verticalCenter
        color: "#FFFFFF"
        border.width: 1
        border.color: Tokens.line2

        Rectangle {
            anchors.fill: parent
            anchors.margins: 1
            radius: width / 2
            color: "transparent"
            border.width: 2
            border.color: Tokens.accent
            opacity: ma.pressed ? 1 : 0
            Behavior on opacity { enabled: Tokens.motion; NumberAnimation { duration: 120 } }
        }
    }

    function _apply(px) {
        const r = Math.max(0, Math.min(1, px / Math.max(1, track.width)));
        let v = s.from + r * (s.to - s.from);
        if (s.step > 0)
            v = Math.round(v / s.step) * s.step;
        v = Math.max(s.from, Math.min(s.to, v));
        s._dragValue = v;
        s.moved(v);
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        anchors.topMargin: -6
        anchors.bottomMargin: -6
        cursorShape: Qt.PointingHandCursor
        onPressed: (m) => { s._dragValue = s.value; s._apply(m.x); }
        onPositionChanged: (m) => { if (pressed) s._apply(m.x) }
    }
}
