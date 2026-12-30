import QtQuick 2.15
import LiteMark
// 启动加载遮罩：窗口首帧渲染前盖住整个界面，避免出现白屏或半成品界面一闪。
// 普通 Item 覆盖 ApplicationWindow 的 contentItem；header/footer 由 Main.qml
// 在就绪前一并隐藏，两者同为 Tokens.bg，视觉上即整窗完全覆盖。
// 只依赖基础类型，保证它本身就是最先能画出来的东西。
Rectangle {
    id: overlay

    // 由外部绑定：组件就绪后设为 true，遮罩淡出。
    property bool ready: false
    // 主窗口会按情况改写：打开大文件时换成"正在排版大文件"，说明慢在哪一步。
    property string message: Tr.t("正在准备界面…")

    anchors.fill: parent
    z: 100000
    color: Tokens.bg
    opacity: ready ? 0 : 1
    visible: opacity > 0.001
    // 未就绪时吸收鼠标/滚轮，防止误点到还没布局好的控件。
    enabled: !ready

    Behavior on opacity {
        // 墨水屏不做淡出：直接切换，避免整屏闪一下。
        enabled: !Tokens.eink
        NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
    }

    MouseArea {
        anchors.fill: parent
        enabled: !overlay.ready
        preventStealing: true
        onWheel: (wheel) => wheel.accepted = true
    }

    Column {
        anchors.centerIn: parent
        spacing: 22
        width: Math.min(360, overlay.width - 80)

        Logo {
            anchors.horizontalCenter: parent.horizontalCenter
            size: 64
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: "LiteMark"
            font.family: Tokens.uiFont
            font.pixelSize: 24
            font.weight: Font.DemiBold
            color: Tokens.ink
        }

        Spinner {
            anchors.horizontalCenter: parent.horizontalCenter
            size: 36
            running: !overlay.ready
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(overlay.width - 80, 320)
            horizontalAlignment: Text.AlignHCenter
            text: overlay.message
            font.family: Tokens.uiFont
            font.pixelSize: 12
            color: Tokens.ink3
        }
    }
}
