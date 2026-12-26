import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 应用内更新弹窗：展示新版本与更新内容；下载并强制通过 SHA-256 校验后，
// 由用户明确点击「安装更新」才开始安装（不再自动倒计时强退应用）。
Popup {
    id: dlg
    objectName: "updateDialog"

    property string errorText: ""

    readonly property bool downloading: UpdateChecker.downloading
    readonly property bool readyToInstall: UpdateChecker.readyToInstall
    readonly property bool progressView: downloading || readyToInstall
    readonly property bool hasNotes: UpdateChecker.releaseNotes.trim() !== ""

    width: Math.min(460, parent ? parent.width - (Tokens.mobile ? 28 : 80) : 460)
    padding: 0
    modal: true
    focus: true
    closePolicy: downloading ? Popup.NoAutoClose
                             : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
    anchors.centerIn: Overlay.overlay

    onOpened: {
        errorText = "";
    }

    Connections {
        target: UpdateChecker
        function onDownloadChanged() {
            if (UpdateChecker.downloading)
                dlg.errorText = "";
        }
        function onStatusChanged() {
            const m = UpdateChecker.statusMessage;
            if (m.indexOf("下载失败") === 0 || m.indexOf("安装包") === 0
                    || m.indexOf("无法") === 0) {
                dlg.errorText = m;
            } else if (m.indexOf("已取消") >= 0 || UpdateChecker.downloading) {
                dlg.errorText = "";
            }
        }
    }

    background: Rectangle {
        color: Tokens.surface
        radius: Tokens.rL
        border.width: 1
        border.color: Tokens.line2
    }

    contentItem: ColumnLayout {
        spacing: 0

        Text {
            Layout.fillWidth: true
            Layout.topMargin: 22
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            text: dlg.readyToInstall
                  ? "更新包已就绪"
                  : (dlg.downloading
                     ? "正在下载更新"
                     : "发现新版本 " + UpdateChecker.latestVersion)
            font.family: Tokens.uiFont
            font.pixelSize: 16
            font.weight: Font.DemiBold
            color: Tokens.ink
            wrapMode: Text.WordWrap
        }

        Text {
            Layout.fillWidth: true
            Layout.topMargin: 6
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            text: "当前版本 " + AppInfo.version + "  →  " + UpdateChecker.latestVersion
            font.family: Tokens.uiFont
            font.pixelSize: 12
            color: Tokens.ink3
            wrapMode: Text.WordWrap
        }

        // ---- 更新内容 ----
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: 16
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            spacing: 10
            visible: !dlg.progressView

            Text {
                Layout.fillWidth: true
                visible: dlg.hasNotes
                text: "更新内容"
                font.family: Tokens.uiFont
                font.pixelSize: 11
                color: Tokens.ink3
            }

            Flickable {
                id: notesFlick
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(notesText.paintedHeight, 260)
                visible: dlg.hasNotes
                contentWidth: width
                contentHeight: notesText.paintedHeight
                clip: true
                interactive: contentHeight > height
                boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.VerticalFlick

                Text {
                    id: notesText
                    width: notesFlick.width - (notesFlick.contentHeight > notesFlick.height ? 12 : 0)
                    text: UpdateChecker.releaseNotes
                    textFormat: Text.MarkdownText
                    font.family: Tokens.uiFont
                    font.pixelSize: 13
                    color: Tokens.ink2
                    lineHeight: 1.45
                    wrapMode: Text.WordWrap
                    // 更新说明来自远端 Release：链接统一走白名单外部打开（http/https/mailto），
                    // 不走默认行为（QML Text 默认会调 Qt.openUrlExternally，绕过白名单）。
                    onLinkActivated: (link) => AppController.openExternal(link)
                }

                ScrollBar.vertical: ScrollBar {
                    policy: notesFlick.contentHeight > notesFlick.height
                            ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                }
            }

            Text {
                Layout.fillWidth: true
                visible: !UpdateChecker.canDownload && UpdateChecker.statusMessage !== ""
                text: UpdateChecker.statusMessage
                font.family: Tokens.uiFont
                font.pixelSize: 12
                color: Tokens.ink3
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                visible: dlg.errorText !== ""
                text: dlg.errorText
                font.family: Tokens.uiFont
                font.pixelSize: 12
                color: Tokens.ink2
                wrapMode: Text.WordWrap
            }
        }

        // ---- 下载进度 / 校验通过提示 ----
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: 18
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            spacing: 10
            visible: dlg.progressView

            Item {
                Layout.fillWidth: true
                implicitHeight: 8
                visible: !dlg.readyToInstall

                Rectangle {
                    anchors.fill: parent
                    radius: height / 2
                    color: Tokens.surface3
                }

                Rectangle {
                    width: Math.max(0, Math.min(1, UpdateChecker.progress)) * parent.width
                    height: parent.height
                    radius: height / 2
                    color: Tokens.accent
                    Behavior on width { SmoothedAnimation { velocity: 240 } }
                }
            }

            Text {
                Layout.fillWidth: true
                text: dlg.readyToInstall
                      ? (UpdateChecker.statusMessage !== ""
                         ? "SHA-256 校验已通过。\n" + UpdateChecker.statusMessage
                         : "SHA-256 校验已通过，可安全安装。")
                      : (UpdateChecker.statusMessage !== ""
                         ? UpdateChecker.statusMessage
                         : "正在下载… " + Math.round(UpdateChecker.progress * 100) + "%")
                font.family: Tokens.uiFont
                font.pixelSize: 12
                color: Tokens.ink3
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                visible: dlg.errorText !== ""
                text: dlg.errorText
                font.family: Tokens.uiFont
                font.pixelSize: 12
                color: Tokens.ink2
                wrapMode: Text.WordWrap
            }
        }

        // ---- 操作按钮 ----
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.topMargin: 20
            Layout.bottomMargin: 20
            spacing: 8

            Item { Layout.fillWidth: true }

            Btn {
                visible: !dlg.progressView
                text: "稍后"
                variant: "ghost"
                onClicked: dlg.close()
            }

            Btn {
                visible: !dlg.progressView && UpdateChecker.canDownload
                text: "下载更新"
                variant: "pri"
                onClicked: {
                    dlg.errorText = "";
                    UpdateChecker.downloadUpdate();
                }
            }

            Btn {
                visible: !dlg.progressView && !UpdateChecker.canDownload
                text: "关闭"
                variant: "pri"
                onClicked: dlg.close()
            }

            Btn {
                visible: dlg.downloading
                text: "取消下载"
                variant: "sec"
                onClicked: UpdateChecker.cancelDownload()
            }

            Btn {
                // 下载完成/已取消/校验失败且不在下载时提供「打开所在目录」（桌面端）。
                visible: !dlg.downloading && !Tokens.mobile
                         && (dlg.readyToInstall || dlg.errorText !== "")
                text: "打开下载目录"
                variant: "ghost"
                onClicked: UpdateChecker.openDownloadFolder()
            }

            Btn {
                // Android 首次安装跳去“允许安装未知应用”设置页，返回后需要再点一次继续。
                visible: dlg.readyToInstall && !dlg.downloading
                text: dlg.errorText !== "" ? "重试安装" : "安装更新"
                variant: "pri"
                onClicked: {
                    dlg.errorText = "";
                    UpdateChecker.installUpdate();
                    // 不在点击后立刻关弹窗：Android 首次可能先跳“允许安装未知应用”授权页，
                    // 用户返回时弹窗仍在，直接再点一次「安装更新」即可。
                }
            }
        }
    }
}
