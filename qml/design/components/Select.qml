import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Window 2.15
import LiteMark
// 紧凑下拉选择器：比 Seg 省一半横向空间，用于选项较多 / 标签较长的设置行。
Rectangle {
    id: sel

    property var items: []
    property int currentIndex: 0
    signal activated(int index)
    readonly property string currentText: (currentIndex >= 0 && currentIndex < items.length)
                                          ? items[currentIndex] : ""

    implicitWidth: Math.max(104, label.implicitWidth + 48)
    implicitHeight: 34
    width: implicitWidth
    height: implicitHeight
    radius: 9
    color: mouse.containsMouse || pop.opened ? Tokens.surface2 : Tokens.surface
    border.width: 1
    border.color: pop.opened || mouse.containsMouse ? Tokens.accent : Tokens.line2

    function openMenu() {
        pop.open();
        const win = sel.Window.window;
        const p = sel.mapToItem(null, 0, 0);
        const n = sel.items.length;
        const h = n * pop.itemHeight + Math.max(0, n - 1) * 2 + 12;
        let x = p.x;
        let y = p.y + sel.height + 4;
        if (win) {
            if (y + h > win.height - 8)
                y = Math.max(8, p.y - h - 4);
            x = Math.max(8, Math.min(x, win.width - pop.itemWidth - 8));
        }
        pop.x = x;
        pop.y = y;
    }

    Text {
        id: label
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.right: chev.left
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        text: sel.currentText
        elide: Text.ElideRight
        font.family: Tokens.uiFont
        font.pixelSize: 13
        font.weight: Font.Medium
        color: Tokens.ink
    }

    Icon {
        id: chev
        anchors.right: parent.right
        anchors.rightMargin: 9
        anchors.verticalCenter: parent.verticalCenter
        name: "chev-d"
        size: 12
        color: pop.opened ? Tokens.accent : Tokens.ink3
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: {
            if (pop.opened)
                pop.close();
            else
                sel.openMenu();
        }
    }

    MenuPopup {
        id: pop
        objectName: "selectMenu"
        parent: Overlay.overlay
        itemWidth: Math.max(sel.width, 108)
        itemHeight: 32
        items: {
            const out = [];
            for (let i = 0; i < sel.items.length; ++i) {
                out.push({
                    text: sel.items[i],
                    checked: i === sel.currentIndex,
                    action: function () { sel.activated(i); }
                });
            }
            return out;
        }
    }
}