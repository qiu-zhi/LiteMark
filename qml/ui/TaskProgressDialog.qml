import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 文件任务进度弹窗（另存为 / 导出 PDF / 导出 DOCX）。
// 任务本身跑在工作线程里，这里只负责展示：拿得到真实进度就画确定进度条，
// 拿不到（渲染 / 排版阶段）就退回不确定模式的往返滑块。取消只是置一个
// 原子标志，由工作线程在每个分块 / 阶段之间响应。
Popup {
    id: dlg

    property string title: ""
    property string detail: ""
    property string stage: ""
    // < 0 = 算不出进度（不确定模式）
    property real progress: -1
    property bool canceling: false

    signal cancelClicked()

    width: Math.min(440, parent ? parent.width - 80 : 440)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.NoAutoClose
    anchors.centerIn: Overlay.overlay

    background: Rectangle {
        color: Tokens.surface
        radius: Tokens.rL
        border.width: 1
        border.color: Tokens.line2
    }

    contentItem: ColumnLayout {
        spacing: 12

        Text {
            Layout.fillWidth: true
            Layout.topMargin: 22
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            text: dlg.title
            font.family: Tokens.uiFont
            font.pixelSize: 16
            font.weight: Font.DemiBold
            color: Tokens.ink
            elide: Text.ElideMiddle
        }

        Text {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            text: dlg.detail
            visible: dlg.detail !== ""
            font.family: Tokens.uiFont
            font.pixelSize: 12
            color: Tokens.ink2
            elide: Text.ElideMiddle
        }

        Item {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.topMargin: 4
            implicitHeight: 6

            Rectangle {
                anchors.fill: parent
                radius: height / 2
                color: Tokens.surface3
            }

            Rectangle {
                visible: dlg.progress >= 0
                width: Math.max(0, Math.min(1, dlg.progress)) * parent.width
                height: parent.height
                radius: height / 2
                color: Tokens.accent
            }

            // 不确定模式：一段滑块在轨道里往返
            Rectangle {
                id: indet
                visible: dlg.visible && dlg.progress < 0
                height: parent.height
                width: Math.max(24, parent.width * 0.32)
                radius: height / 2
                color: Tokens.accent

                SequentialAnimation on x {
                    // 墨水屏：不来回滑动，只留一段静态进度条。
                    running: indet.visible && !Tokens.eink
                    loops: Animation.Infinite
                    NumberAnimation {
                        from: 0
                        to: Math.max(0, indet.parent.width - indet.width)
                        duration: 760
                        easing.type: Easing.InOutQuad
                    }
                    NumberAnimation {
                        from: Math.max(0, indet.parent.width - indet.width)
                        to: 0
                        duration: 760
                        easing.type: Easing.InOutQuad
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            text: dlg.progress >= 0 && !dlg.canceling
                  ? dlg.stage + " " + Math.round(dlg.progress * 100) + "%"
                  : dlg.stage
            font.family: Tokens.uiFont
            font.pixelSize: 12
            color: Tokens.ink3
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.bottomMargin: 20
            Layout.topMargin: 2
            spacing: 8

            Item { Layout.fillWidth: true }

            Btn {
                text: dlg.canceling ? Tr.t("正在取消…") : Tr.t("取消")
                variant: "sec"
                enabled: !dlg.canceling
                onClicked: dlg.cancelClicked()
            }
        }
    }

    Shortcut {
        sequence: "Esc"
        enabled: dlg.visible && !dlg.canceling
        onActivated: dlg.cancelClicked()
    }
}
