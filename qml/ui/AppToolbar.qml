import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 顶部工具栏：左边是菜单栏（文件 / 编辑 / 帮助），右边是固定的视图区
// （编辑·分栏·预览 + 侧栏 / 设置）。
//
// 为什么把按钮收进菜单：新建/打开/保存/导出是"文件"动作，查找/插图是"编辑"动作，
// 平铺在一条工具栏上既挤又难分类，还和右侧的模式切换抢视觉重量。
// 右侧那组从分段控件开始固定，位置不随文档状态变化，闭着眼也能点到。
Item {
    id: bar
    objectName: "appToolbar"

    property var appWindow
    // 移动端：没有窗口壳（最小化 / 最大化 / 关闭），也没有"拖动标题栏"。
    property bool mobile: false
    property bool narrow: false
    // 当前是否在极简（预览）态：安卓的两档切换要据此回显"览"
    property bool appReading: false
    readonly property bool maximized: appWindow ? appWindow.maximized : false
    // macOS 使用左侧红黄绿窗口按钮；Windows / Linux 保持右侧 Windows 风格按钮。
    readonly property bool isMac: Qt.platform.os === "osx"
    // 弹出菜单与窗口边缘的最小间距
    readonly property int edgeMargin: 8
    // 当前打开的菜单（""/file/edit/help/mobile）：菜单按钮据此显示按下态，也用于悬停切换
    property string openMenu: ""

    readonly property bool hasDoc: !!(appWindow && appWindow.currentDoc)
    readonly property bool hasFile: hasDoc && appWindow.currentDoc && !appWindow.currentDoc.untitled

    signal newFile()
    signal openFile()
    signal openFolder()
    signal saveFile()
    signal saveAsFile()
    signal exportPdf()
    signal exportDocx()
    signal revealCurrent()
    signal closeTab()
    signal quitApp()
    signal aboutApp()
    // 桌面「帮助 → 操作指南」；安卓不提供该入口。
    signal openUserGuide()

    signal undoEdit()
    signal redoEdit()
    signal cutEdit()
    signal copyEdit()
    signal pasteEdit()
    signal selectAllEdit()
    signal toggleFind()
    signal insertImage()
    signal pasteImage()
    signal toggleBold()
    signal toggleItalic()
    signal toggleStrike()
    signal toggleInlineCode()
    signal toggleUnderline()
    signal insertLink()
    signal insertCodeBlock()
    signal linePrefix(string kind)


    signal openSettings()
    // 顶部「更新」胶囊：点击主体（查看介绍 / 下载完成后触发更新确认）
    signal updatePillClicked()
    signal checkUpdateRequested()
    signal enterReading()
    signal exitReading()
    signal modeChanged(int mode)
    signal minimize()
    signal toggleMaximize()
    signal close()

    // 菜单横向落点：左边缘对齐按钮，并保证整个菜单落在窗口内。
    // 必须在显示前算（mapToItem 是命令式调用，写进绑定只会求值一次）。
    function menuAnchorX(target, popupWidth) {
        if (!target)
            return edgeMargin;
        const left = target.mapToItem(null, 0, 0).x;
        return Math.max(edgeMargin,
                        Math.min(left, bar.width - popupWidth - edgeMargin));
    }

    function toggleMenu(name) {
        // 安卓：点顶部菜单就退出正文编辑态（收键盘）。否则菜单 Popup 关掉后
        // 焦点还给正文，输入法又被顶出来 —— 用户 2026-12-18 报的"点按钮弹键盘"。
        if (bar.mobile && bar.appWindow && bar.appWindow.currentEditor)
            bar.appWindow.currentEditor.exitMobileEditing();
        const target = name === "file" ? fileMenu
                     : (name === "edit" ? editMenu : helpMenu);
        if (target.opened) {
            bar.closeMenus();
            return;
        }
        // 先把另外两个关掉：多个 Popup 同时开着会叠在一起。
        // 只靠 openMenu 判断不够，Popup 的 opened 才是真实状态。
        if (name === "file") {
            editMenu.close();
            helpMenu.close();
        } else if (name === "edit") {
            fileMenu.close();
            helpMenu.close();
        } else {
            fileMenu.close();
            editMenu.close();
        }
        bar.openMenu = name;
        target.open();
    }

    function closeMenus() {
        fileMenu.close();
        editMenu.close();
        helpMenu.close();
        mobileMenu.close();
        bar.openMenu = "";
    }

    // 自检入口：按菜单项文字触发真实菜单项（走它的 action 闭包，验菜单到动作接线）。
    // 菜单项不存在 / 被禁用 / 没有动作返回 false。
    function triggerMenuAction(which, text) {
        const menu = which === "edit" ? editMenu
                   : (which === "file" ? fileMenu
                   : (which === "help" ? helpMenu : mobileMenu));
        if (!menu)
            return false;
        const list = menu.items;
        for (let i = 0; i < list.length; ++i) {
            const it = list[i];
            if (!it || it.separator || it.text !== text)
                continue;
            if (it.enabled === false)
                return false;
            if (typeof it.action === "function") {
                it.action();
                return true;
            }
            return false;
        }
        return false;
    }

    // 菜单关掉后把焦点还给编辑器：Popup 的 focus:true 会把焦点从正文拿走，
    // 直接 Esc / 点空白关掉菜单时，如果不还回去，接下来的键盘输入会落空。
    // 只有在"没有别的菜单接管、窗口里也没有别的焦点项（比如文件对话框）"时才还。
    function afterMenuClosed(name) {
        if (bar.openMenu === name)
            bar.openMenu = "";
        Qt.callLater(function () {
            if (bar.openMenu !== "")
                return;
            // 设置抽屉打开着：焦点不能还给编辑器（内联 TextEdit 一拿到焦点就会弹输入法）。
            if (bar.appWindow && bar.appWindow.settingsOpen)
                return;
            if (bar.appWindow && bar.appWindow.activeFocusItem)
                return;
            if (bar.appWindow && bar.appWindow.currentEditor)
                bar.appWindow.currentEditor.focusEditor();
        });
    }

    // 一个菜单开着时，鼠标划到另一个按钮直接切过去（和系统菜单栏一致）
    function hoverMenu(name) {
        if (bar.openMenu === "" || bar.openMenu === name)
            return;
        bar.toggleMenu(name);
    }

    Rectangle {
        anchors.fill: parent
        // 安卓：顶栏和正文同一个底色，不要"一条更高一档的横条"，也不画分隔线 ——
        // 屏幕上只有一块底色，工具栏安静地待在右上角（用户 2026-12-10 要求）。
        color: bar.mobile ? Tokens.bg : Tokens.chrome
    }
    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: Tokens.line
        visible: !bar.mobile
    }

    component WinBtn: Item {
        id: winBtn
        property string iconName: ""
        property bool danger: false
        signal clicked()

        // 命中区仍是 44×整高的格子（好点），但悬停底色收成和设置 / 侧栏
        // 按钮同一规格的 34×34 圆角块 —— 铺满整格会变成贴边一条大色块，太重。
        width: 44
        height: bar.height

        Rectangle {
            anchors.centerIn: parent
            width: 34
            height: 34
            radius: 11
            color: winMouse.containsMouse
                   ? (winBtn.danger ? "#C42B1C" : Tokens.surface2)
                   : "transparent"
        }
        MouseArea {
            id: winMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.ArrowCursor
            onClicked: winBtn.clicked()
        }
        Icon {
            anchors.centerIn: parent
            name: winBtn.iconName
            size: 14
            color: winMouse.containsMouse
                   ? (winBtn.danger ? "#FFFFFF" : Tokens.ink)
                   : Tokens.ink2
        }
    }

    // macOS 标题栏左侧的红黄绿窗口按钮（仅 macOS 显示；其他平台仍用右侧 WinBtn）
    component MacWinBtn: Item {
        id: macWinBtn
        property color dotColor: "#FF5F57"
        property string glyph: ""
        signal clicked()

        width: 22
        height: bar.height

        Rectangle {
            anchors.centerIn: parent
            width: 12
            height: 12
            radius: 6
            color: macWinBtn.dotColor
            border.width: 1
            border.color: Qt.rgba(0, 0, 0, 0.14)
        }
        Text {
            anchors.centerIn: parent
            visible: macMouse.containsMouse
            text: macWinBtn.glyph
            color: Qt.rgba(0, 0, 0, 0.55)
            font.pixelSize: 10
            font.weight: Font.Bold
        }
        MouseArea {
            id: macMouse
            anchors.fill: parent
            hoverEnabled: true
            onClicked: macWinBtn.clicked()
        }
    }

    // 窗口拖动区：放在按钮/菜单下面，空白处拖动窗口，双击最大化/还原。
    // 移动端没有窗口壳，整块关掉（否则手指在顶栏空白处拖会把"窗口"挪走）。
    MouseArea {
        id: dragArea
        anchors.fill: parent
        anchors.rightMargin: (bar.mobile || bar.isMac) ? 0 : 132
        z: -1
        enabled: !bar.mobile
        acceptedButtons: Qt.LeftButton

        property bool pending: false
        property bool manual: false
        property real pressGX: 0
        property real pressGY: 0

        onPressed: (m) => {
            const g = dragArea.mapToGlobal(m.x, m.y);
            dragArea.pressGX = g.x;
            dragArea.pressGY = g.y;
            dragArea.pending = true;
            dragArea.manual = false;
        }
        onPositionChanged: (m) => {
            if (!bar.appWindow)
                return;
            const g = dragArea.mapToGlobal(m.x, m.y);
            if (dragArea.pending) {
                if (Math.abs(g.x - dragArea.pressGX) < 3
                        && Math.abs(g.y - dragArea.pressGY) < 3)
                    return;
                dragArea.pending = false;
                if (bar.appWindow.maximized)
                    bar.appWindow.beginWindowDrag(dragArea.pressGX, dragArea.pressGY);
                if (AppController.startWindowMove(bar.appWindow))
                    return;
                if (!bar.appWindow.maximized)
                    bar.appWindow.beginWindowDrag(dragArea.pressGX, dragArea.pressGY);
                dragArea.manual = true;
            }
            if (dragArea.manual)
                bar.appWindow.moveWindowDrag(g.x, g.y);
        }
        onReleased: {
            dragArea.pending = false;
            dragArea.manual = false;
            if (bar.appWindow && !bar.appWindow.maximized)
                bar.appWindow.saveGeometryNow();
        }
        onCanceled: {
            dragArea.pending = false;
            dragArea.manual = false;
            if (bar.appWindow && !bar.appWindow.maximized)
                bar.appWindow.saveGeometryNow();
        }
        onDoubleClicked: bar.toggleMaximize()
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 10
        anchors.rightMargin: 12
        spacing: 4

        Row {
            visible: bar.isMac && !bar.mobile
            Layout.preferredWidth: visible ? 66 : 0
            Layout.preferredHeight: bar.height
            MacWinBtn {
                dotColor: "#FF5F57"
                glyph: "×"
                onClicked: bar.close()
            }
            MacWinBtn {
                dotColor: "#FEBC2E"
                glyph: "−"
                onClicked: bar.minimize()
            }
            MacWinBtn {
                dotColor: "#28C840"
                glyph: bar.maximized ? "−" : "+"
                onClicked: bar.toggleMaximize()
            }
        }

        Logo {
            size: 18
            Layout.leftMargin: 2
            // 安卓：顶部不放品牌标识，整条只留右上角的几个操作
            visible: !bar.mobile
        }

        Btn {
            id: fileBtn
            // 安卓/触屏上没有"菜单栏"这个习惯，也没有 Ctrl+N 这类快捷键，
            // 文字菜单换成右侧的「更多」图标菜单（见下面 moreBtn / mobileMenu）。
            visible: !bar.mobile
            text: Tr.t("文件")
            size: "sm"
            variant: "ghost"
            active: bar.openMenu === "file"
            onClicked: bar.toggleMenu("file")
            onHoverEnter: bar.hoverMenu("file")
        }
        Btn {
            id: editBtn
            visible: !bar.mobile
            text: Tr.t("编辑")
            size: "sm"
            variant: "ghost"
            active: bar.openMenu === "edit"
            onClicked: bar.toggleMenu("edit")
            onHoverEnter: bar.hoverMenu("edit")
        }
        Btn {
            id: helpBtn
            visible: !bar.mobile
            text: Tr.t("帮助")
            size: "sm"
            variant: "ghost"
            active: bar.openMenu === "help"
            onClicked: bar.toggleMenu("help")
            onHoverEnter: bar.hoverMenu("help")
        }

        // 桌面中间留白把左右两组分开；安卓顶栏左侧没有菜单按钮，这里改放
        // 当前文件名 + 未保存圆点（没有 TabBar 时唯一的保存状态提示）。
        Item {
            visible: !bar.mobile
            Layout.fillWidth: true
        }
        Item {
            visible: bar.mobile
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.fillHeight: true

            Row {
                anchors.left: parent.left
                anchors.leftMargin: 14
                anchors.right: parent.right
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6

                Text {
                    width: Math.min(implicitWidth,
                                    Math.max(0, parent.width - (mobileDirty.visible ? 13 : 0)))
                    text: bar.hasDoc ? bar.appWindow.currentDoc.title : ""
                    visible: bar.hasDoc
                    elide: Text.ElideMiddle
                    font.family: Tokens.uiFont
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                    color: Tokens.ink
                }

                Rectangle {
                    id: mobileDirty
                    visible: bar.hasDoc && bar.appWindow.currentDoc.modified
                    width: 7
                    height: 7
                    radius: 3.5
                    color: Tokens.warn
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }

        // ---- 更新提示胶囊：检测到新版本才出现；下载中显示进度圈，下好后点击可更新 ----
        Row {
            id: updateGroup
            objectName: "updateGroup"
            visible: !bar.mobile
                     && ((UpdateChecker.hasUpdate && !bar.appWindow.updateBannerDismissed)
                         || UpdateChecker.downloading || UpdateChecker.readyToInstall
                         || UpdateChecker.downloadInterrupted)
            Layout.preferredWidth: visible ? implicitWidth : 0
            Layout.preferredHeight: 28
            spacing: 2
            Layout.alignment: Qt.AlignVCenter

            readonly property bool downloading: UpdateChecker.downloading
            readonly property bool ready: UpdateChecker.readyToInstall && !UpdateChecker.downloading
            readonly property bool interrupted: UpdateChecker.downloadInterrupted && !updateGroup.downloading
            readonly property real dlProgress: UpdateChecker.progress

            Rectangle {
                id: updatePill
                objectName: "updatePill"
                signal clicked()
                width: pillContent.implicitWidth + 20
                height: 28
                radius: 14
                color: pillMouse.containsMouse ? Qt.darker(Tokens.accent, 1.12) : Tokens.accent

                Row {
                    id: pillContent
                    anchors.centerIn: parent
                    spacing: 6

                    // 下载中：圆弧进度圈（底环 + 随进度增长的实弧）；其余状态显示 refresh 图标
                    Item {
                        width: 14
                        height: 14
                        anchors.verticalCenter: parent.verticalCenter

                        Icon {
                            anchors.centerIn: parent
                            name: "refresh"
                            size: 14
                            color: Tokens.accentInk
                            visible: !updateGroup.downloading
                        }

                        Canvas {
                            id: progCanvas
                            anchors.fill: parent
                            visible: updateGroup.downloading
                            antialiasing: true
                            property real prog: updateGroup.dlProgress
                            onProgChanged: requestPaint()
                            Connections { target: Tokens; function onAccentChanged() { progCanvas.requestPaint(); } }
                            onVisibleChanged: requestPaint()
                            onWidthChanged: requestPaint()
                            onPaint: {
                                const ctx = getContext("2d");
                                ctx.reset();
                                const cx = width / 2, cy = height / 2, r = 5.2;
                                ctx.lineWidth = 2.0;
                                ctx.lineCap = "round";
                                ctx.strokeStyle = Qt.rgba(1, 1, 1, 0.35);
                                ctx.beginPath();
                                ctx.arc(cx, cy, r, 0, Math.PI * 2);
                                ctx.stroke();
                                ctx.strokeStyle = Tokens.accentInk;
                                ctx.beginPath();
                                ctx.arc(cx, cy, r, -Math.PI / 2,
                                        -Math.PI / 2 + Math.PI * 2 * Math.max(0.02, Math.min(1, prog)));
                                ctx.stroke();
                            }
                        }
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: {
                            if (updateGroup.downloading) {
                                if (UpdateChecker.progress > 0.0005)
                                    return Math.floor(UpdateChecker.progress * 100) + "%";
                                return UpdateChecker.statusMessage.indexOf(Tr.t("校验")) >= 0 ? Tr.t("校验中") : Tr.t("下载中");
                            }
                            if (updateGroup.ready)
                                return Tr.t("安装");
                            if (updateGroup.interrupted)
                                return Tr.t("继续下载");
                            return Tr.t("更新");
                        }
                        font.family: Tokens.uiFont
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                        color: Tokens.accentInk
                    }
                }

                MouseArea {
                    id: pillMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: updatePill.clicked()
                    ToolTip.visible: containsMouse
                    ToolTip.delay: 450
                    ToolTip.text: {
                        if (updateGroup.downloading)
                            return Tr.f("正在后台下载 %1（%2%）", UpdateChecker.latestVersion,
                                        Math.round(UpdateChecker.progress * 100));
                        if (updateGroup.ready)
                            return Tr.f("重启以更新到 %1", UpdateChecker.latestVersion);
                        if (updateGroup.interrupted)
                            return Tr.t("当前下载源中断，点击切换备用下载源或重试");
                        return Tr.f("发现新版本 %1，点击查看详情", UpdateChecker.latestVersion);
                    }
                }
            }

            Connections { target: updatePill; function onClicked() { bar.updatePillClicked(); } }

            // 点 × 关闭本次提示（仅“尚未点更新”时显示；点了更新进入下载/待安装后不再显示）
            Item {
                visible: !updateGroup.downloading && !updateGroup.ready && !updateGroup.interrupted
                width: visible ? 20 : 0
                height: 28
                IconBtn {
                    anchors.centerIn: parent
                    width: 20
                    height: 20
                    radius: 6
                    icon: "x"
                    iconSize: 11
                    onClicked: bar.appWindow.updateBannerDismissed = true
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: Tr.t("关闭提示（下次启动将重新检查）")
                }
            }
        }

        // ---- 以下是固定区：视图切换在 TabBar 最右侧；阅读夹在侧栏和设置之间 ----
        IconBtn {
            // 触屏按钮按 Android 的 44dp 命中区给，桌面维持 34
            width: bar.mobile ? 44 : 34
            height: bar.mobile ? 44 : 34
            icon: "panel"
            iconSize: bar.mobile ? 20 : 18
            on: AppSettings.sidebarVisible
            onClicked: AppSettings.sidebarVisible = !AppSettings.sidebarVisible
        }
        // 安卓（2026-12-10 用户定）：不要"编 / 览"胶囊。默认就是编辑模式，
        // 顶栏只留一个书本图标 → 进精简预览；精简里点右上角退出就回到编辑。
        // 两档切换的意义已经由"进入 / 退出精简"承担，胶囊是多余的一层。
        IconBtn {
            id: mobilePreviewBtn
            visible: bar.mobile
            width: 44
            height: 44
            icon: "book"
            iconSize: 20
            enabled: bar.hasDoc
            opacity: bar.hasDoc ? 1 : 0.35
            onClicked: bar.enterReading()
        }
        // 桌面上的「精简模式」按钮已去掉（2026-12-12 用户定：并进预览设置，
        // 「预览即精简模式」打开后进预览自动进位）。少一个按钮、少一层概念。
        IconBtn {
            // 安卓把设置收进「更多」菜单，顶栏不再单独摆齿轮
            visible: !bar.mobile
            icon: "gear"
            onClicked: bar.openSettings()
        }
        // 触屏 / 安卓：文件 + 编辑两个菜单收成一个「更多」图标菜单（无快捷键列）。
        IconBtn {
            id: moreBtn
            visible: bar.mobile
            width: bar.mobile ? 44 : 34
            height: bar.mobile ? 44 : 34
            icon: "more"
            iconSize: bar.mobile ? 20 : 18
            on: bar.openMenu === "mobile"
            onClicked: {
                if (mobileMenu.opened) {
                    mobileMenu.close();
                    return;
                }
                // 同上：手机上的「更多」菜单不带着输入法一起弹。
                if (bar.appWindow && bar.appWindow.currentEditor)
                    bar.appWindow.currentEditor.exitMobileEditing();
                fileMenu.close();
                editMenu.close();
                bar.openMenu = "mobile";
                mobileMenu.open();
            }
        }

        Item {
            // 最小化 / 最大化 / 关闭只属于桌面窗口壳；macOS 已放到左侧红黄绿按钮。
            visible: !bar.mobile && !bar.isMac
            Layout.preferredWidth: visible ? 132 : 0
            Layout.fillHeight: true

            Row {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom

                WinBtn {
                    iconName: "minus"
                    onClicked: bar.minimize()
                }
                WinBtn {
                    iconName: bar.maximized ? "restore" : "square"
                    onClicked: bar.toggleMaximize()
                }
                WinBtn {
                    iconName: "x"
                    danger: true
                    onClicked: bar.close()
                }
            }
        }
    }

    // ---------------- 触屏「更多」菜单 ----------------
    // 只留最常用的一小组：设置 / 新建 / 打开 / 另存为 / 导出 PDF / 关于。
    // 保存已并入右下角「完成」（对勾）：点对勾退出编辑时自动保存，不再单列。
    // 其余动作（查找、格式、列表、引用…）手机上用不到，写出来只是噪音（用户 2026-12-10 定）。
    // 也不显示快捷键列 —— 安卓没有物理键盘。
    MenuPopup {
        id: mobileMenu
        objectName: "mobileMenu"

        // 手机上菜单不必铺到 300dp（屏幕才 359）：条目最长的是"关于 LiteMark"，
        // 图标 + 8 个字 + 内边距 190 出头就够，留一圈边距更像系统菜单。
        itemWidth: Math.min(196, bar.width - 16)
        itemHeight: 40
        x: Math.max(bar.edgeMargin, bar.width - width - bar.edgeMargin)
        y: bar.height - 2

        onOpened: bar.openMenu = "mobile"
        onClosed: bar.afterMenuClosed("mobile")

        items: [
            { text: Tr.t("设置"), icon: "gear", action: () => bar.openSettings() },
            { text: UpdateChecker.readyToInstall ? Tr.f("重启以更新到 %1", UpdateChecker.latestVersion)
                    : (UpdateChecker.hasUpdate ? Tr.f("更新到 %1", UpdateChecker.latestVersion) : Tr.t("检查更新")),
              icon: "refresh",
              action: () => {
                  if (UpdateChecker.hasUpdate || UpdateChecker.readyToInstall)
                      bar.updatePillClicked();
                  else
                      bar.checkUpdateRequested();
              } },
            { separator: true },
            { text: Tr.t("新建文件"), icon: "plus", action: () => bar.newFile() },
            { text: Tr.t("打开文件…"), icon: "note", action: () => bar.openFile() },
            { text: Tr.t("另存为…"), icon: "save", enabled: bar.hasDoc,
              action: () => bar.saveAsFile() },
            { text: Tr.t("导出 PDF…"), icon: "download", enabled: bar.hasFile,
              action: () => bar.exportPdf() },
            { text: Tr.t("导出 Word (.docx)…"), icon: "download", enabled: bar.hasDoc,
              action: () => bar.exportDocx() },
            // 安卓窄屏没有标签条（2026-12-11 去掉了），关文件只剩这一个入口。
            { text: Tr.t("关闭当前文件"), icon: "x", enabled: bar.hasDoc,
              action: () => bar.closeTab() },
            { separator: true },
            { text: Tr.t("关于 LiteMark"), icon: "info", action: () => bar.aboutApp() }
        ]
    }

    // ---------------- 文件菜单 ----------------
    MenuPopup {
        id: fileMenu
        objectName: "fileMenu"

        property real anchorX: bar.edgeMargin
        x: anchorX
        y: bar.height - 2

        onAboutToShow: anchorX = bar.menuAnchorX(fileBtn, width)
        onOpened: bar.openMenu = "file"
        onClosed: bar.afterMenuClosed("file")

        items: [
            { text: Tr.t("新建"), icon: "plus", shortcut: "Ctrl+N",
              action: () => bar.newFile() },
            { text: Tr.t("打开…"), icon: "note", shortcut: "Ctrl+O",
              action: () => bar.openFile() },
            { text: Tr.t("打开文件夹…"), icon: "folder", shortcut: "Ctrl+Shift+O",
              action: () => bar.openFolder() },
            { text: Tr.t("保存"), icon: "save", shortcut: "Ctrl+S", enabled: bar.hasDoc,
              action: () => bar.saveFile() },
            { text: Tr.t("另存为…"), icon: "save", shortcut: "Ctrl+Shift+S", enabled: bar.hasDoc,
              action: () => bar.saveAsFile() },
            { separator: true },
            { text: Tr.t("导出 PDF…"), icon: "download", enabled: bar.hasFile,
              action: () => bar.exportPdf() },
            { text: Tr.t("导出 Word (.docx)…"), icon: "download", enabled: bar.hasDoc,
              action: () => bar.exportDocx() },
            { text: Tr.t("在文件夹中显示"), icon: "folder", enabled: bar.hasFile,
              action: () => bar.revealCurrent() },
            { separator: true },
            { text: Tr.t("关闭标签"), icon: "x", shortcut: "Ctrl+W", enabled: bar.hasDoc,
              action: () => bar.closeTab() },
            { text: Tr.t("退出"), icon: "arrow-l", shortcut: "Ctrl+Q",
              action: () => bar.quitApp() }
        ]
    }

    // ---------------- 帮助菜单 ----------------
    MenuPopup {
        id: helpMenu
        objectName: "helpMenu"

        property real anchorX: bar.edgeMargin
        x: anchorX
        y: bar.height - 2

        onAboutToShow: anchorX = bar.menuAnchorX(helpBtn, width)
        onOpened: bar.openMenu = "help"
        onClosed: bar.afterMenuClosed("help")

        items: [
            // PDF 还没写时灰显；把 PDF 放到 resources/guide/user-guide.pdf
            // （或 exe 同级 guide/user-guide.pdf）后重开即启用。
            { text: Tr.t("操作指南"), icon: "book", enabled: AppController.userGuideAvailable,
              action: () => bar.openUserGuide() },
            { separator: true },
            { text: Tr.t("关于 LiteMark"), icon: "info",
              action: () => bar.aboutApp() }
        ]
    }

    // ---------------- 编辑菜单 ----------------
    MenuPopup {
        id: editMenu
        objectName: "editMenu"

        property real anchorX: bar.edgeMargin
        x: anchorX
        y: bar.height - 2

        onAboutToShow: anchorX = bar.menuAnchorX(editBtn, width)
        onOpened: bar.openMenu = "edit"
        onClosed: bar.afterMenuClosed("edit")

        items: [
            { text: Tr.t("撤销"), icon: "undo", shortcut: "Ctrl+Z", enabled: bar.hasDoc,
              action: () => bar.undoEdit() },
            { text: Tr.t("重做"), icon: "redo", shortcut: "Ctrl+Shift+Z", enabled: bar.hasDoc,
              action: () => bar.redoEdit() },
            { separator: true },
            { text: Tr.t("剪切"), icon: "copy", shortcut: "Ctrl+X", enabled: bar.hasDoc,
              action: () => bar.cutEdit() },
            { text: Tr.t("复制"), icon: "copy", shortcut: "Ctrl+C", enabled: bar.hasDoc,
              action: () => bar.copyEdit() },
            { text: Tr.t("粘贴"), icon: "note", shortcut: "Ctrl+V", enabled: bar.hasDoc,
              action: () => bar.pasteEdit() },
            { text: Tr.t("全选"), icon: "select-all", shortcut: "Ctrl+A", enabled: bar.hasDoc,
              action: () => bar.selectAllEdit() },
            { separator: true },
            { text: Tr.t("查找与替换"), icon: "search", shortcut: "Ctrl+F", enabled: bar.hasDoc,
              action: () => bar.toggleFind() },
            { separator: true },
            { text: Tr.t("插入图片…"), icon: "image", shortcut: "Ctrl+Shift+I", enabled: bar.hasFile,
              action: () => bar.insertImage() },
            { text: Tr.t("粘贴剪贴板图片"), icon: "image", shortcut: "Ctrl+Shift+V",
              enabled: bar.hasFile,
              action: () => bar.pasteImage() },
            { separator: true },
            { text: Tr.t("加粗"), icon: "bold", shortcut: "Ctrl+B", enabled: bar.hasDoc,
              action: () => bar.toggleBold() },
            { text: Tr.t("斜体"), icon: "italic", shortcut: "Ctrl+I", enabled: bar.hasDoc,
              action: () => bar.toggleItalic() },
            { text: Tr.t("删除线"), icon: "strike", shortcut: "Ctrl+Shift+X", enabled: bar.hasDoc,
              action: () => bar.toggleStrike() },
            { text: Tr.t("行内代码"), icon: "code", shortcut: "Ctrl+`", enabled: bar.hasDoc,
              action: () => bar.toggleInlineCode() },
            { text: Tr.t("下划线"), icon: "underline", shortcut: "Ctrl+U", enabled: bar.hasDoc,
              action: () => bar.toggleUnderline() },
            { text: Tr.t("链接"), icon: "link", shortcut: "Ctrl+K", enabled: bar.hasDoc,
              action: () => bar.insertLink() },
            { separator: true },
            { text: Tr.t("无序列表"), icon: "list-ul", shortcut: "Ctrl+Shift+U", enabled: bar.hasDoc,
              action: () => bar.linePrefix("ul") },
            { text: Tr.t("有序列表"), icon: "list-ol", shortcut: "Ctrl+Shift+N", enabled: bar.hasDoc,
              action: () => bar.linePrefix("ol") },
            { text: Tr.t("引用"), icon: "quote", shortcut: "Ctrl+Shift+Q", enabled: bar.hasDoc,
              action: () => bar.linePrefix("quote") },
            { text: Tr.t("代码块"), icon: "box", shortcut: "Ctrl+Shift+K", enabled: bar.hasDoc,
              action: () => bar.insertCodeBlock() }
        ]
    }
}
