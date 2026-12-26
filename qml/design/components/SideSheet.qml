import QtQuick 2.15
import LiteMark
// 右侧抽屉：设计稿 .drawer（360 宽、头部 58、从左/右滑入 + 遮罩）
Item {
    id: sheet

    property bool open: false
    property int sheetWidth: 360
    // 手机上直接铺满整屏：手机宽度本来就只有三百多 dp，再留一条缝给底下的正文
    // 只会让内容更挤（用户 2026-12-10 定）。平板才保留"展开一部分"的抽屉形态。
    property bool fullWidth: Tokens.mobile && width < 520
    // 手机安全区：面板整体让开状态栏 / 导航条，遮罩仍然铺满整窗。
    property int safeTop: 0
    property int safeBottom: 0
    property string title: ""
    property string icon: ""
    property bool dim: true          // 遮罩是否压暗下层；设置抽屉需要压暗，避免后面内容抢注意力
    default property alias body: contentArea.data
    signal closed()

    anchors.fill: parent
    visible: open || scrim.opacity > 0.02
    z: 40

    Rectangle {
        id: scrim
        anchors.fill: parent
        color: Qt.rgba(0.047, 0.043, 0.039, sheet.dim ? 0.42 : 0.0)
        opacity: sheet.open ? 1 : 0
        Behavior on opacity { enabled: Tokens.motion; NumberAnimation { duration: 160 } }

        MouseArea {
            anchors.fill: parent
            enabled: sheet.open
            onClicked: {
                sheet.open = false;
                sheet.closed();
            }
        }
    }

    // 铺满整列（含状态栏 / 导航条那两段）的底色。面板本体为了让开安全区只占
    // 中间一段，不补这块的话上下会各露一条遮罩灰，看起来像"抽屉断成两截"。
    Rectangle {
        id: panel
        // 手机上 388 可能比屏幕还宽，夹到窗口宽度，别让面板左缘跑到屏幕外。
        // fullWidth 时（手机）就是整屏：连左边那条遮罩缝也去掉。
        width: sheet.fullWidth ? sheet.width : Math.min(sheet.sheetWidth, sheet.width)
        // 面板自己铺满整列，安全区改由内部上下留白让开 —— 这样状态栏 / 导航条
        // 那两段也是面板底色，不会露出遮罩灰。
        y: 0
        height: sheet.height
        x: sheet.open ? parent.width - width : parent.width
        color: Tokens.surfaceSolid
        // 移动端整块贴边，圆角没有意义还多一次边缘重绘（用户 2026-12-10 要求）
        radius: Tokens.mobile ? 0 : Tokens.rL
        border.width: 1
        border.color: Tokens.line

        Behavior on x {
            enabled: Tokens.motion
            NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
        }

        Column {
            anchors.fill: parent

            // 状态栏高度：面板铺满整列，内容从状态栏下面开始
            Item {
                width: parent.width
                height: sheet.safeTop
            }

            Item {
                width: parent.width
                height: Tokens.drawerHdH

                Row {
                    anchors.left: parent.left
                    anchors.leftMargin: 18
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 9
                    Icon {
                        visible: sheet.icon !== ""
                        name: sheet.icon
                        size: 18
                        anchors.verticalCenter: parent.verticalCenter
                        color: Tokens.ink2
                    }
                    Text {
                        text: sheet.title
                        anchors.verticalCenter: parent.verticalCenter
                        font.family: Tokens.uiFont
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                        color: Tokens.ink
                    }
                }

                IconBtn {
                    id: closeBtn
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    icon: "x"
                    onClicked: {
                        sheet.open = false;
                        sheet.closed();
                    }
                }

                Rectangle {
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: 1
                    color: Tokens.line
                }
            }

            Item {
                id: contentArea
                width: parent.width
                height: Math.max(0, parent.height - sheet.safeTop - sheet.safeBottom
                                 - Tokens.drawerHdH)
                clip: true
            }

            // 导航条高度
            Item {
                width: parent.width
                height: sheet.safeBottom
            }
        }
    }
}
