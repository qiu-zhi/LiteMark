import QtQuick 2.15
import QtQuick.Controls 2.15
import LiteMark
// 双视图探针（P1 交付物）：左右两个虚拟行列表共用一份行模型，行号保证"同下标对齐"；
// 滚动联动按小数行号锚定（见 DualLineView.pushTo / syncAnchor）。
// 两侧都只读；左侧是源码，右侧是按行渲染的结果。用来看"同下标"这条主线通不通。
Window {
    id: win
    width: 1280
    height: 820
    visible: true
    color: Tokens.bg
    title: "双视图探针 · 可编辑（P2）"

    Rectangle {
        id: header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 46
        color: Tokens.surface

        Column {
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2
            Text {
                text: "双视图探针 · " + lineModel.count + " 行"
                font.family: Tokens.uiFont
                font.pixelSize: 13
                font.weight: Font.DemiBold
                color: Tokens.ink
            }
            Text {
                text: "可编辑 · " + (dual.state.hasSelection
                      ? ("已选 " + (dual.state.selEnd() - dual.state.selBegin()) + " 字符")
                      : ("光标 " + (dual.state.cursorLine + 1) + ":" + dual.state.cursorOffset))
                      + " · undo=" + lineModel.canUndo + " · redo=" + lineModel.canRedo
                font.family: Tokens.uiFont
                font.pixelSize: 11
                color: Tokens.ink4
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Tokens.line
        }
    }

    readonly property int leftFirst: dual.leftFirstLine()
    readonly property int rightFirst: dual.rightFirstLine()

    function jumpTo(line) {
        dual.scrollLeftTo(line);
    }

    // 端到端：键入 → diff → 模型 → 撤销 → 还原。返回 "ok/ok" 才算通。
    function toggleFoldLine(line) {
        dual.state.toggleFold(line);
    }

    // 剪贴板是唯一依赖平台的一环：复制 → 取回 → 粘贴 → 撤销
    function runClipCheck(line) {
        const d = dual.leftDelegateAt(line);
        if (!d)
            return "no-delegate";
        dual.state.moveTo(line, 0);
        const before = lineModel.lineText(line);
        if (before.length < 4)
            return "too-short";
        const want = before.substr(0, 3);
        dual.state.selectRange(line, 0, line, 3);
        dual.state.copy();
        const got = lineModel.clipboardText();
        const okCopy = got === want;
        dual.state.moveTo(line, lineModel.lineLength(line));
        dual.state.paste();
        const afterPaste = lineModel.lineText(line);
        const okPaste = afterPaste === (before + want);
        dual.state.undo();
        const okUndo = lineModel.lineText(line) === before;
        dual.state.clearSelection();
        return (okCopy ? "copy=ok" : ("copy=FAIL[" + got + "]"))
                + " " + (okPaste ? "paste=ok" : ("paste=FAIL[" + afterPaste.substr(0, 16) + "]"))
                + " " + (okUndo ? "undo=ok" : "undo=FAIL");
    }

    // 结构编辑：拆行 / 合并行 / 撤销
    function selectDemo(line) {
        const last = Math.min(line + 2, lineModel.count - 1);
        dual.state.selectRange(line, 6, last, Math.min(12, lineModel.lineLength(last)));
    }

    function runStructCheck(line) {
        const before = lineModel.lineText(line);
        if (before.length < 6)
            return "too-short";
        const total = lineModel.count;

        dual.state.moveTo(line, 3);
        dual.state.newline();
        const okSplit = lineModel.count === total + 1
                && lineModel.lineText(line) === before.substr(0, 3)
                && lineModel.lineText(line + 1) === before.substr(3);

        dual.state.undo();
        const okSplitUndo = lineModel.count === total && lineModel.lineText(line) === before;

        // 合并：把下一行退格并到本行
        const next = lineModel.lineText(line + 1);
        dual.state.moveTo(line + 1, 0);
        const cntBefore = lineModel.count;
        dual.state.backspace();
        const cntAfter = lineModel.count;
        const cons = lineModel.checkConsistency();
        const merged = lineModel.lineText(line);
        const okMerge = lineModel.count === total - 1 && merged === (before + next);
        dual.state.undo();
        const okMergeUndo = lineModel.count === total && lineModel.lineText(line) === before;

        return (okSplit ? "split=ok" : "split=FAIL")
                + " " + (okSplitUndo ? "splitUndo=ok" : "splitUndo=FAIL")
                + " " + (okMerge ? "merge=ok"
                       : ("merge=FAIL cnt=" + cntBefore + "->" + cntAfter + " total=" + total
                          + " cons=[" + (cons === "" ? "ok" : cons) + "]"
                          + " want.len=" + (before + next).length
                          + " got.len=" + merged.length
                          + " got=" + JSON.stringify(merged)
                          + " want=" + JSON.stringify(before + next)))
                + " " + (okMergeUndo ? "mergeUndo=ok" : "mergeUndo=FAIL");
    }

    function runEditCheck(line) {
        const d = dual.leftDelegateAt(line);
        if (!d)
            return "no-delegate";
        dual.state.moveTo(line, 0);
        const before = lineModel.lineText(line);
        d.simulateType("XY");
        const typed = lineModel.lineText(line);
        const okType = typed === ("XY" + before);
        dual.state.undo();
        const undone = lineModel.lineText(line);
        const okUndo = undone === before;
        return (okType ? "type=ok" : ("type=FAIL[" + typed.substr(0, 12) + "]"))
                + " " + (okUndo ? "undo=ok" : ("undo=FAIL[" + undone.substr(0, 12) + "]"));
    }

    Component.onCompleted: contentItem.forceActiveFocus()

    DualLineView {
        id: dual
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
    }
}
