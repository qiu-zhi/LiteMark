import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark

// 应用内更新弹窗：
//  - intro（点顶栏「更新」胶囊打开）：介绍新版本与更新说明，按钮「稍后」/「立即更新」；
//    点「立即更新」后弹窗关闭、进入后台下载，进度由顶栏胶囊上的进度圈显示。
//  - 下载过程中若用户主动点开弹窗：显示当前下载进度与「取消下载」/「后台下载」。
//  - confirm（更新包下载完成后再次点顶栏按钮）：提示即将重启安装，用户确认后才启动安装器。
Popup {
    id: dlg
    objectName: "updateDialog"

    // "intro" | "confirm"
    property string viewMode: "intro"
    property bool closedByUser: false
    property string errorText: ""
    // macOS 不自动覆盖正在运行的 .app：解压并在访达中显示新版本，由用户拖入「应用程序」。
    readonly property bool mac: Qt.platform.os === "osx"
    property bool macExtracted: false

    readonly property bool downloading: UpdateChecker.downloading
    readonly property bool readyToInstall: UpdateChecker.readyToInstall && !UpdateChecker.downloading
    readonly property bool hasNotes: UpdateChecker.releaseNotes.trim() !== ""
    readonly property bool interrupted: UpdateChecker.downloadInterrupted

    function fmtBytes(b) {
        if (b <= 0) return "0 B";
        if (b < 1024) return Math.round(b) + " B";
        if (b < 1024 * 1024) return (b / 1024).toFixed(b < 10240 ? 1 : 0) + " KB";
        if (b < 1024 * 1024 * 1024) return (b / 1048576).toFixed(1) + " MB";
        return (b / 1073741824).toFixed(2) + " GB";
    }


    function openIntro() {
        closedByUser = false;
        errorText = "";
        macExtracted = false;
        viewMode = UpdateChecker.readyToInstall ? "confirm" : "intro";
        open();
    }

    function openConfirm() {
        closedByUser = false;
        errorText = "";
        macExtracted = false;
        viewMode = "confirm";
        open();
    }

    onOpened: closedByUser = false

    width: Math.min(460, parent ? parent.width - (Tokens.mobile ? 28 : 80) : 460)
    padding: 0
    modal: true
    focus: true
    // 弹窗本身不阻塞后台下载：点空白 / Esc 关掉只是收起窗口，后台继续下。
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    anchors.centerIn: Overlay.overlay

    Connections {
        target: UpdateChecker
        function onDownloadCancelled() {
            // 用户主动取消下载：收起窗口即可，不报错、不重开旧窗口
            if (dlg.opened)
                dlg.close();
        }
        function onDownloadChanged() {
            if (UpdateChecker.downloading)
                dlg.errorText = "";
            if (dlg.opened && dlg.viewMode !== "confirm" && UpdateChecker.readyToInstall) {
                dlg.viewMode = "confirm";
                dlg.errorText = "";
            }
        }
        function onStatusChanged() {
            if (UpdateChecker.downloadInterrupted)
                return;
            const m = UpdateChecker.statusMessage;
            if (m.indexOf(Tr.t("下载失败")) !== 0 && m.indexOf(Tr.t("无法")) !== 0)
                return;
            // 主源失败不弹「下载失败」对话框；只有备用下载源失败才提示
            if (!UpdateChecker.isMirrorSource && m.indexOf("GitCode") < 0)
                return;
            if (!dlg.opened) {
                // 镜像源下载失败：直接打开带「重试下载」按钮的下载窗口，不弹只有「知道了」的死错误框
                closedByUser = false;
                errorText = m;
                viewMode = "intro";
                open();
                return;
            }
            dlg.errorText = m;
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
            text: {
                if (dlg.mac && dlg.viewMode === "confirm" && dlg.macExtracted)
                    return Tr.t("更新包已解压");
                if (dlg.viewMode === "confirm" && dlg.readyToInstall)
                    return dlg.mac ? Tr.f("更新到 %1", UpdateChecker.latestVersion)
                                   : Tr.f("重启以更新到 %1", UpdateChecker.latestVersion);
                if (UpdateChecker.downloading)
                    return Tr.t("正在后台下载更新");
                return Tr.f("发现新版本 %1", UpdateChecker.latestVersion);
            }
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
            text: {
                if (dlg.viewMode === "confirm" && dlg.readyToInstall) {
                    if (dlg.mac) {
                        if (dlg.macExtracted)
                            return Tr.t("已在访达中选中新版本。退出 LiteMark 后，把 LiteMark.app 拖入「应用程序」，选择「替换」即可。");
                        return Tr.t("更新包已下载并通过 SHA-256 校验。点击「解压并显示」，然后退出 LiteMark，把新的 LiteMark.app 拖入「应用程序」替换旧版本。");
                    }
                    return Tr.t("更新包已下载并通过 SHA-256 校验，现在可以安装。确认后 LiteMark 会先退出当前窗口并启动安装程序。");
                }
                if (UpdateChecker.downloading)
                    return Tr.t("下载在后台继续，你可以关闭此窗口并正常使用 LiteMark。");
                return Tr.f("当前版本 %1  →  %2", AppInfo.version, UpdateChecker.latestVersion);
            }
            font.family: Tokens.uiFont
            font.pixelSize: 12
            color: Tokens.ink3
            lineHeight: 1.5
            wrapMode: Text.WordWrap
        }

        // ---- 更新说明（介绍页展示） ----
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: 12
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            spacing: 8
            visible: dlg.viewMode === "intro" && !UpdateChecker.downloading && dlg.errorText === ""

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
                    width: Math.max(0, notesFlick.width - 12)
                    text: UpdateChecker.releaseNotes
                    textFormat: Text.MarkdownText
                    font.family: Tokens.uiFont
                    font.pixelSize: 13
                    color: Tokens.ink2
                    lineHeight: 1.45
                    wrapMode: Text.WordWrap
                    onLinkActivated: (link) => AppController.openExternal(link)
                }

                ScrollBar.vertical: ScrollBar {
                    policy: notesFlick.contentHeight > notesFlick.height
                            ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                }
            }

            Text {
                Layout.fillWidth: true
                visible: !dlg.hasNotes && UpdateChecker.statusMessage !== ""
                text: UpdateChecker.statusMessage
                font.family: Tokens.uiFont
                font.pixelSize: 12
                color: Tokens.ink3
                wrapMode: Text.WordWrap
            }
        }

        // ---- 错误提示（弹窗打开时下载失败） ----
        Text {
            Layout.fillWidth: true
            Layout.topMargin: 12
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            visible: dlg.errorText !== "" && !UpdateChecker.downloading
            text: Tr.f("%1\n你可以稍后重试，或点「稍后」关闭（下次启动会重新检测）。", dlg.errorText)
            font.family: Tokens.uiFont
            font.pixelSize: 13
            color: Tokens.danger
            lineHeight: 1.5
            wrapMode: Text.WordWrap
        }

        // ---- 主源中断提示 ----
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: 14
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            spacing: 6
            visible: dlg.viewMode !== "confirm" && dlg.interrupted && !UpdateChecker.downloading

            Text {
                Layout.fillWidth: true
                text: Tr.t("当前官方源连接较慢或暂时中断（已下载 ")
                      + Math.round(UpdateChecker.progress * 100) + "%）"
                font.family: Tokens.uiFont
                font.pixelSize: 13
                font.weight: Font.DemiBold
                color: Tokens.ink
                wrapMode: Text.WordWrap
            }
            Text {
                Layout.fillWidth: true
                text: Tr.t("可切换到备用下载源下载，或重试官方源。")
                font.family: Tokens.uiFont
                font.pixelSize: 12
                color: Tokens.ink3
                lineHeight: 1.45
                wrapMode: Text.WordWrap
            }
        }

        // ---- 下载进度（正在下载或中断时展示） ----
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: 16
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            spacing: 8
            visible: UpdateChecker.downloading || (dlg.interrupted && dlg.viewMode !== "confirm")

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 6
                radius: 3
                color: Tokens.surface3

                Rectangle {
                    width: Math.max(0, Math.min(1, UpdateChecker.progress)) * parent.width
                    height: parent.height
                    radius: height / 2
                    color: Tokens.accent
                }
            }

            Text {
                Layout.fillWidth: true
                text: Tr.f(UpdateChecker.downloading ? "正在下载 %1（%2%）" : "下载已暂停 %1（%2%）",
                           UpdateChecker.assetName, Math.round(UpdateChecker.progress * 100))
                font.family: Tokens.uiFont
                font.pixelSize: 12
                color: Tokens.ink3
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                visible: UpdateChecker.downloading
                text: {
                    const spd = Tr.f("速度：%1", UpdateChecker.downloadSpeedBps > 0
                        ? dlg.fmtBytes(UpdateChecker.downloadSpeedBps) + "/s" : "—");
                    const rec = UpdateChecker.downloadTotalBytes > 0
                        ? (dlg.fmtBytes(UpdateChecker.downloadReceivedBytes) + " / "
                           + dlg.fmtBytes(UpdateChecker.downloadTotalBytes))
                        : dlg.fmtBytes(UpdateChecker.downloadReceivedBytes);
                    return Tr.f("%1　已下载 %2", spd, rec);
                }
                font.family: Tokens.uiFont
                font.pixelSize: 12
                color: Tokens.ink2
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                text: Tr.f("当前下载源：%1", UpdateChecker.activeSourceName)
                font.family: Tokens.uiFont
                font.pixelSize: 11
                color: Tokens.ink3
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

            // 介绍页 / 确认页「稍后」
            Btn {
                objectName: "updateLaterBtn"
                visible: !UpdateChecker.downloading && !dlg.interrupted
                text: Tr.t("稍后")
                variant: "sec"
                onClicked: {
                    dlg.closedByUser = true;
                    dlg.close();
                }
            }

            // 下载中：取消下载（立即收起弹窗，不打断工作）
            Btn {
                objectName: "updateCancelBtn"
                visible: UpdateChecker.downloading
                text: Tr.t("取消下载")
                variant: "sec"
                onClicked: {
                    dlg.closedByUser = true;
                    UpdateChecker.cancelDownload();
                    if (dlg.opened)
                        dlg.close();
                }
            }

            // 下载中：收起弹窗继续后台下载
            Btn {
                objectName: "updateBackgroundBtn"
                visible: UpdateChecker.downloading
                text: Tr.t("后台下载")
                variant: "pri"
                onClicked: {
                    dlg.closedByUser = true;
                    dlg.close();
                }
            }

            // 中断时：「稍后」只关闭窗口（保留断点文件供下次重试/切源，不删除已下载部分）
            Btn {
                objectName: "updateInterruptCloseBtn"
                visible: dlg.interrupted && !UpdateChecker.downloading
                text: Tr.t("稍后")
                variant: "sec"
                onClicked: {
                    dlg.closedByUser = true;
                    dlg.close();
                }
            }

            // 中断时：重试 GitHub 源
            Btn {
                objectName: "updateRetryPrimaryBtn"
                visible: dlg.interrupted && !UpdateChecker.downloading && !UpdateChecker.isMirrorSource
                text: Tr.t("重试官方源")
                variant: "sec"
                onClicked: {
                    dlg.closedByUser = false;
                    UpdateChecker.retryFromPrimary();
                }
            }

            // 下载中或中断时：切换到备用下载源
            Btn {
                objectName: "updateSwitchMirrorBtn"
                visible: (dlg.interrupted || UpdateChecker.downloading) && !UpdateChecker.isMirrorSource
                         && dlg.viewMode !== "confirm"
                text: Tr.t("切换备用源")
                variant: "pri"
                onClicked: {
                    // 留在当前进度弹窗里，接着显示备用源的速度、已下载大小与进度
                    dlg.closedByUser = false;
                    dlg.errorText = "";
                    UpdateChecker.downloadFromMirror(false);
                }
            }

            // 下载失败后的重试
            Btn {
                objectName: "updateRetryBtn"
                visible: !UpdateChecker.downloading && dlg.viewMode !== "confirm"
                         && dlg.errorText !== "" && UpdateChecker.canDownload
                text: Tr.t("重试下载")
                variant: "pri"
                onClicked: {
                    dlg.errorText = "";
                    dlg.closedByUser = true;
                    UpdateChecker.retryDownload();
                    if (UpdateChecker.downloading && dlg.opened)
                        dlg.close();
                    else {
                        dlg.errorText = UpdateChecker.statusMessage;
                        dlg.closedByUser = false;
                    }
                }
            }

            // 介绍页：立即更新（点击后关闭弹窗，转入后台下载）
            Btn {
                objectName: "updateDownloadBtn"
                visible: !UpdateChecker.downloading && dlg.viewMode !== "confirm"
                         && dlg.errorText === "" && UpdateChecker.canDownload
                text: Tr.t("立即更新")
                variant: "pri"
                onClicked: {
                    dlg.closedByUser = true;
                    UpdateChecker.downloadUpdate();
                    // 立即进入后台下载：关闭介绍弹窗，顶栏胶囊显示进度圈
                    if (UpdateChecker.downloading && dlg.opened) {
                        dlg.close();
                    } else if (!UpdateChecker.downloading) {
                        dlg.errorText = UpdateChecker.statusMessage;
                        dlg.closedByUser = false;
                    }
                }
            }

            // 确认页：Windows / Android 确认重启并启动安装器；macOS 解压并在访达中显示
            Btn {
                objectName: "updateConfirmBtn"
                visible: !UpdateChecker.downloading && dlg.readyToInstall
                text: dlg.mac ? (dlg.macExtracted ? Tr.t("完成") : Tr.t("解压并显示")) : Tr.t("重启并更新")
                variant: "pri"
                onClicked: {
                    if (dlg.mac && dlg.macExtracted) {
                        dlg.closedByUser = true;
                        dlg.close();
                        return;
                    }
                    if (dlg.mac) {
                        if (UpdateChecker.installUpdate())
                            dlg.macExtracted = true;
                        else
                            dlg.errorText = UpdateChecker.statusMessage;
                        return;
                    }
                    dlg.closedByUser = true;
                    dlg.close();
                    UpdateChecker.installUpdate();
                }
            }
        }
    }
}
