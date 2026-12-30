import QtQuick 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 欢迎页只保留两排：Logo + 软件名；新建 / 打开文件 / 打开文件夹。
// 最近工作区 / 最近打开统一放在左侧侧栏，避免首页重复。
Item {
    id: root

    property var appWindow

    Rectangle {
        anchors.fill: parent
        visible: Tokens.imgBg
        color: Tokens.surfaceSolid
        opacity: 0.72
    }

    ColumnLayout {
        width: Math.min(680, root.width - 48)
        spacing: root.width < 440 ? 24 : 32
        // 桌面：正中；安卓：从顶部往下 18% 起排（**相对父项高度的比例，不是绝对坐标** ——
        // 换手机 / 平板 / 横屏都按各自的内容区高度换算，不会被写死的 px 顶歪）。
        // 12% 试过，手机竖屏上偏上、logo 快贴住顶栏；18% 是"抬起来但还留呼吸感"的位置。
        anchors.horizontalCenter: parent.horizontalCenter
        y: Tokens.mobile ? Math.round(root.height * 0.18)
                         : Math.round((root.height - height) / 2)

        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 16

            // 手机上整体收一档：72 的 Logo + 34px 标题在 359dp 宽的屏上太占地方
            Logo {
                size: root.width < 440 ? 52 : 72
            }

            Text {
                text: "LiteMark"
                font.family: Tokens.uiFont
                font.pixelSize: root.width < 440 ? 26 : 34
                font.weight: Font.DemiBold
                color: Tokens.ink
            }
        }

        // 三个主按钮：宽屏横排，窄屏（手机竖屏）竖排铺满 —— 横排每个 lg 按钮
        // 要 130dp 以上，三个加间距超过 400dp，竖屏只有 300dp 出头，右侧那个
        // 直接被挤出屏幕（用户真机截图 + 明确要求"竖着排"）。
        GridLayout {
            id: btnGrid
            readonly property bool stacked: root.width < 520
            Layout.alignment: Qt.AlignHCenter
            columns: stacked ? 1 : 3
            columnSpacing: 12
            rowSpacing: 10

            Btn {
                text: Tr.t("新建文件")
                icon: "plus"
                size: "lg"
                variant: "sec"
                Layout.fillWidth: btnGrid.stacked
                onClicked: {
                    if (root.appWindow)
                        root.appWindow.newDocument();
                }
            }
            Btn {
                text: Tr.t("打开文件")
                icon: "folder"
                size: "lg"
                variant: "sec"
                Layout.fillWidth: btnGrid.stacked
                onClicked: {
                    if (root.appWindow)
                        root.appWindow.openFileDialog();
                }
            }
            Btn {
                text: Tr.t("打开文件夹")
                icon: "book"
                size: "lg"
                variant: "sec"
                Layout.fillWidth: btnGrid.stacked
                onClicked: {
                    if (root.appWindow)
                        root.appWindow.openFolderDialog();
                }
            }
        }
    }
}
