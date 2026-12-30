import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 颜色选择器：自绘 HSV 面板 + 色相条 + Hex 输入。
// 不用 Qt 自带的 ColorDialog：那是平台原生样式，和轻墨的界面配色完全不搭。
Popup {
    id: picker

    // 打开时的初始颜色
    property color value: "#FFFFFF"
    property string heading: Tr.t("主页面底色")
    property bool showFollowTheme: true
    // 拖动过程中实时抛出：调用方先更新预览，确定后才作为最终值
    signal previewed(color c)
    // 确定后抛出（取消不抛）
    signal picked(color c)
    // 「跟随主题」：预览背景清空，交回主题决定
    signal cleared()
    // Esc / 点遮罩 / 右上角关闭：调用方把预览值还原
    signal cancelled()

    // HSV 状态自己存一份：灰色（s=0）时 color.hsvHue 是 -1，不能反推
    property real hue: 0
    property real sat: 0
    property real val: 1
    property bool syncing: false
    property bool committed: false

    readonly property color current: Qt.hsva(hue, sat, val, 1)

    function loadColor(c) {
        if (!c || !c.valid)
            return;
        syncing = true;
        // QML 的 hsvHue 是 0~1（不是 QColor 的 0~359），全文件统一用 0~1
        if (c.hsvSaturation > 0)
            hue = Math.max(0, Math.min(1, c.hsvHue));
        sat = Math.max(0, Math.min(1, c.hsvSaturation));
        val = Math.max(0, Math.min(1, c.hsvValue));
        hexField.text = c.toString().toUpperCase();
        syncing = false;
        svCanvas.requestPaint();
        hueCanvas.requestPaint();
    }

    property color pendingColor: "#FFFFFF"

    // 打开时 contentItem 还没实例化，hexField 等 id 是 null ——
    // 必须等 onOpened 再灌值，否则 hex 输入框会停在空串。
    function openWith(c) {
        // 调用方可能传字符串（settings.ini 里存的是 "#RRGGBB"）
        const col = Tokens.colorOf(c);
        pendingColor = (col && col.valid) ? col : "#FFFFFF";
        committed = false;
        open();
    }

    onOpened: loadColor(pendingColor)
    onClosed: if (!picker.committed) picker.cancelled()

    function applyHex(text) {
        let s = text.trim();
        if (s.charAt(0) === "#")
            s = s.substring(1);
        if (s.length === 3)
            s = s.charAt(0) + s.charAt(0) + s.charAt(1) + s.charAt(1) + s.charAt(2) + s.charAt(2);
        if (!/^[0-9a-fA-F]{6}$/.test(s))
            return;
        loadColor(Tokens.colorOf("#" + s));
        picker.previewed(picker.current);
    }

    width: 372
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

        // ---- 头部 ----
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 52

            Text {
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                text: picker.heading
                font.family: Tokens.uiFont
                font.pixelSize: 15
                font.weight: Font.DemiBold
                color: Tokens.ink
            }
            IconBtn {
                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                icon: "x"
                onClicked: picker.close()
            }
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Tokens.line
            }
        }

        // ---- 饱和度 / 明度面板 ----
        Item {
            Layout.fillWidth: true
            Layout.leftMargin: 18
            Layout.rightMargin: 18
            Layout.topMargin: 14
            Layout.preferredHeight: 176

            Canvas {
                id: svCanvas
                anchors.fill: parent
                onPaint: {
                    const ctx = getContext("2d");
                    ctx.clearRect(0, 0, width, height);
                    let g = ctx.createLinearGradient(0, 0, width, 0);
                    g.addColorStop(0, "#FFFFFF");
                    g.addColorStop(1, Qt.hsva(picker.hue, 1, 1, 1));
                    ctx.fillStyle = g;
                    ctx.fillRect(0, 0, width, height);
                    g = ctx.createLinearGradient(0, 0, 0, height);
                    g.addColorStop(0, Qt.rgba(0, 0, 0, 0));
                    g.addColorStop(1, Qt.rgba(0, 0, 0, 1));
                    ctx.fillStyle = g;
                    ctx.fillRect(0, 0, width, height);
                }
            }

            Rectangle {
                anchors.fill: svCanvas
                color: "transparent"
                border.width: 1
                border.color: Tokens.line2
                radius: 6
            }

            // 取色点：白圈 + 深色外圈，深浅底上都看得见
            Rectangle {
                width: 14
                height: 14
                radius: 7
                x: Math.max(0, Math.min(svCanvas.width - width, picker.sat * svCanvas.width - width / 2))
                y: Math.max(0, Math.min(svCanvas.height - height,
                                      (1 - picker.val) * svCanvas.height - height / 2))
                color: "transparent"
                border.width: 2
                border.color: "#FFFFFF"
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -1
                    radius: width / 2
                    color: "transparent"
                    border.width: 1
                    border.color: Qt.rgba(0, 0, 0, 0.35)
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.CrossCursor
                function pick(mx, my) {
                    picker.syncing = true;
                    picker.sat = Math.max(0, Math.min(1, mx / width));
                    picker.val = 1 - Math.max(0, Math.min(1, my / height));
                    hexField.text = picker.current.toString().toUpperCase();
                    picker.syncing = false;
                    picker.previewed(picker.current);
                }
                onPressed: (m) => pick(m.x, m.y)
                onPositionChanged: (m) => { if (pressed) pick(m.x, m.y); }
            }
        }

        // ---- 色相条 ----
        Item {
            Layout.fillWidth: true
            Layout.leftMargin: 18
            Layout.rightMargin: 18
            Layout.topMargin: 12
            Layout.preferredHeight: 14

            Canvas {
                id: hueCanvas
                anchors.fill: parent
                onPaint: {
                    const ctx = getContext("2d");
                    const g = ctx.createLinearGradient(0, 0, width, 0);
                    for (let i = 0; i <= 6; ++i)
                        g.addColorStop(i / 6, Qt.hsva(i / 6, 1, 1, 1));
                    ctx.fillStyle = g;
                    ctx.fillRect(0, 0, width, height);
                }
            }
            Rectangle {
                anchors.fill: hueCanvas
                color: "transparent"
                radius: 7
                border.width: 1
                border.color: Tokens.line2
            }
            Rectangle {
                width: 8
                height: 18
                radius: 4
                y: -2
                x: Math.max(0, Math.min(hueCanvas.width - width, picker.hue * hueCanvas.width - width / 2))
                color: "#FFFFFF"
                border.width: 1
                border.color: Qt.rgba(0, 0, 0, 0.35)
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.CrossCursor
                function pick(mx) {
                    picker.syncing = true;
                    picker.hue = Math.max(0, Math.min(1, mx / width));
                    hexField.text = picker.current.toString().toUpperCase();
                    picker.syncing = false;
                    svCanvas.requestPaint();   // 色相变了，饱和度面板整个要重画
                    picker.previewed(picker.current);
                }
                onPressed: (m) => pick(m.x)
                onPositionChanged: (m) => { if (pressed) pick(m.x); }
            }
        }

        // ---- Hex + 预览 ----
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 18
            Layout.rightMargin: 18
            Layout.topMargin: 14
            spacing: 10

            Rectangle {
                Layout.preferredWidth: 36
                Layout.preferredHeight: 36
                radius: 8
                color: picker.current
                border.width: 1
                border.color: Tokens.line2
            }

            Field {
                id: hexField
                Layout.fillWidth: true
                Layout.preferredHeight: 36
                icon: ""
                placeholder: "#RRGGBB"
                onEdited: (text) => { if (!picker.syncing) picker.applyHex(text); }
                onAccepted: picker.applyHex(hexField.text)
            }
        }

        // ---- 底部按钮 ----
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 18
            Layout.rightMargin: 18
            Layout.topMargin: 16
            Layout.bottomMargin: 16
            spacing: 8

            Btn {
                visible: picker.showFollowTheme
                text: Tr.t("跟随默认")
                size: "sm"
                variant: "ghost"
                onClicked: {
                    picker.committed = true;
                    picker.close();
                    picker.cleared();
                }
            }

            Item { Layout.fillWidth: true }

            Btn {
                text: Tr.t("取消")
                size: "sm"
                variant: "sec"
                onClicked: picker.close()
            }
            Btn {
                text: Tr.t("确定")
                size: "sm"
                variant: "pri"
                onClicked: {
                    picker.committed = true;
                    picker.close();
                    picker.picked(picker.current);
                }
            }
        }
    }
}
