import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 关于：品牌 + 版本 + 构建环境。
// 技术信息全部来自 AppInfo（编译期常量），不要在 QML 里手写版本号。
Popup {
    id: dlg

    readonly property var infoRows: [
        { k: Tr.t("版本"), v: AppInfo.version },
        { k: Tr.t("构建日期"), v: AppInfo.buildDate },
        { k: Tr.t("编译器"), v: AppInfo.compiler },
        { k: "Qt", v: AppInfo.qtVersion },
        { k: Tr.t("架构"), v: AppInfo.architecture + " · " + AppInfo.buildType },
        { k: Tr.t("系统"), v: AppInfo.system }
    ]

    width: Math.min(440, parent ? parent.width - (Tokens.mobile ? 28 : 80) : 440)
    padding: 0
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    anchors.centerIn: Overlay.overlay

    background: Rectangle {
        color: Tokens.surface
        radius: Tokens.rL
        border.width: 1
        border.color: Tokens.line2
    }

    contentItem: ColumnLayout {
        spacing: 0

        // ---- 品牌 ----
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.topMargin: 24
            spacing: 14

            Logo { size: 46; Layout.alignment: Qt.AlignVCenter }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4

                Text {
                    text: AppInfo.name
                    font.family: Tokens.uiFont
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                    color: Tokens.ink
                }
                Text {
                    Layout.fillWidth: true
                    text: AppInfo.tagline
                    font.family: Tokens.uiFont
                    font.pixelSize: 12
                    color: Tokens.ink3
                    wrapMode: Text.WordWrap
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.topMargin: 18
            height: 1
            color: Tokens.line
        }

        // ---- 构建信息 ----
        Column {
            id: info
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.topMargin: 16
            spacing: 9

            Repeater {
                model: dlg.infoRows
                delegate: Row {
                    required property var modelData

                    width: info.width

                    Text {
                        width: 82
                        text: modelData.k
                        font.family: Tokens.uiFont
                        font.pixelSize: 12
                        color: Tokens.ink3
                    }
                    Text {
                        width: Math.max(0, parent.width - 82)
                        text: modelData.v
                        font.family: Tokens.uiFont
                        font.pixelSize: 12
                        color: Tokens.ink2
                        // 手机上窗口窄，构建信息（编译器 / Qt / 系统）一行放不下：
                        // 必须换行，不能省略成 "GCC 13.1.0 MinGW…"（用户 2026-12-10 报）
                        wrapMode: Text.Wrap
                    }
                }
            }
        }

        // ---- 项目地址 ----
        // 桌面与安卓共用：点击用系统浏览器打开（经 AppController 的协议白名单校验）。
        RowLayout {
            visible: AppInfo.projectUrl !== ""
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.topMargin: 12
            spacing: 0

            Text {
                Layout.preferredWidth: 82
                text: Tr.t("项目地址")
                font.family: Tokens.uiFont
                font.pixelSize: 12
                color: Tokens.ink3
            }
            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: AppInfo.projectUrl
                font.family: Tokens.uiFont
                font.pixelSize: 12
                font.underline: projectHover.containsMouse
                color: Tokens.accent
                wrapMode: Text.Wrap

                MouseArea {
                    id: projectHover
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: AppController.openExternal(AppInfo.projectUrl)
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.topMargin: 20
            Layout.bottomMargin: 20
            spacing: 8

            Item { Layout.fillWidth: true }

            Btn {
                text: Tr.t("关闭")
                variant: "pri"
                onClicked: dlg.close()
            }
        }
    }
}
