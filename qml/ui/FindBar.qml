import QtQuick 2.15
import QtQuick.Layouts 1.15
import LiteMark
Rectangle {
    id: bar
    objectName: "findBar"

    property var target: null
    property var scroller: null
    // 替换那一行：纯预览（没有编辑栏）时不给 —— 那里本来就没法把改动写回文档，
    // 摆一行"替换为"只是让人觉得能用（2026-12-13 用户定）。
    property bool showReplace: true
    // 命中总数（自检直接读这个属性，别改名）
    property int matchCount: 0
    // 命中列表与"第几处"：0 基。-1 = 还没定位过（刚输入、或没有命中）
    property var matches: []
    property int currentIndex: -1

    visible: false
    // 两行输入各 38 高 + 行距 6 + 上下留白 16 = 98。写死 88 会把
    // 第二行（替换）裁掉一截，所以按内容撑开。
    height: content.implicitHeight + 16
    radius: Tokens.rM
    color: Tokens.surface
    border.width: 1
    border.color: Tokens.line2

    function openBar() {
        visible = true;
        matches = [];
        matchCount = 0;
        currentIndex = -1;
        findField.takeFocus();
        if (findField.text.length > 0)
            locateFirst();
        else
            updateCount();
    }

    function closeBar() {
        visible = false;
        matches = [];
        matchCount = 0;
        currentIndex = -1;
        if (target && target.clearFind)
            target.clearFind();
        if (target)
            target.forceActiveFocus();
    }

    function focusFind() {
        findField.takeFocus();
    }

    function wordBoundary(text, idx, len) {
        const before = idx > 0 ? text.charAt(idx - 1) : "";
        const after = idx + len < text.length ? text.charAt(idx + len) : "";
        const isWord = (c) => /[A-Za-z0-9_]/.test(c);
        return !isWord(before) && !isWord(after);
    }

    // 查找词来自用户输入，必须转义后再当正则用，否则 "." 会变成通配符。
    function escapeRegExp(s) {
        return s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
    }

    function computeIndices() {
        const out = [];
        if (!target || findField.text.length === 0)
            return out;
        const text = target.text;
        const needle = findField.text;
        // 不要为了忽略大小写把整篇文档 toLowerCase()：大文件里每次按键都要
        // 复制一份全文。改用正则的 i 标志，只在真正比较时做大小写折叠。
        const re = new RegExp(escapeRegExp(needle), caseChip.on ? "g" : "gi");
        let m;
        while ((m = re.exec(text)) !== null && out.length < 20000) {
            const idx = m.index;
            if (!wordChip.on || wordBoundary(text, idx, needle.length))
                out.push(idx);
            // 零宽匹配保护：否则 lastIndex 不前进会死循环。
            if (m[0].length === 0)
                re.lastIndex = idx + 1;
        }
        return out;
    }

    function updateCount() {
        const list = computeIndices();
        matches = list;
        matchCount = list.length;
        if (matchCount === 0) {
            currentIndex = -1;
            if (target && target.clearFind)
                target.clearFind();
        } else if (currentIndex >= matchCount) {
            currentIndex = matchCount - 1;
        }
    }

    // 计数文案：定了位就显示 "3/9"，只统计到数量时显示 "9 处"。
    // 用户能一眼看出当前是第几处、按回车会往哪走。
    function countText() {
        if (findField.text.length === 0)
            return "";
        if (matchCount === 0)
            return Tr.t("无结果");
        if (currentIndex >= 0 && currentIndex < matchCount)
            return (currentIndex + 1) + "/" + matchCount;
        return Tr.f("%1 处", matchCount);
    }

    function selectAt(idx, len) {
        // 不抢焦点：否则按 Enter 查找后焦点回到编辑器，下一次 Enter 会插入换行。
        target.select(idx, idx + len);
        // 预览侧高亮（纯预览 / 精简模式里唯一的可视反馈）：把词和"当前第几处"
        // 一起交下去，paint 在自己渲染出来的文本里搜，位置才不会被 Markdown 标记带偏。
        if (target.setFindHighlight)
            target.setFindHighlight(idx, len, findField.text, caseChip.on, wordChip.on);
        if (scroller && scroller.contentItem) {
            const f = scroller.contentItem;
            const r = target.positionToRectangle(idx);
            if (r.y < f.contentY + 10)
                f.contentY = Math.max(0, r.y - 40);
            else if (r.y + r.height > f.contentY + f.height - 10)
                f.contentY = r.y + r.height - f.height + 40;
        }
    }

    function step(forward) {
        if (!target || findField.text.length === 0) {
            updateCount();
            return;
        }
        // 基于完整匹配列表跳转：自然循环，且不会在全词不匹配时无限重试。
        const list = computeIndices();
        matches = list;
        matchCount = list.length;
        if (matchCount === 0) {
            currentIndex = -1;
            if (target.clearFind)
                target.clearFind();
            return;
        }

        const len = findField.text.length;
        let idx = -1;

        if (currentIndex >= 0 && currentIndex < matchCount) {
            // 已经在某一处：下一处 / 上一处，到头循环
            idx = forward ? (currentIndex + 1) % matchCount
                          : (currentIndex - 1 + matchCount) % matchCount;
        } else if (forward) {
            // 首次导航：从光标位置往后找第一个
            const from = target.cursorPosition;
            for (let i = 0; i < matchCount; ++i) {
                if (list[i] >= from) {
                    idx = i;
                    break;
                }
            }
            if (idx < 0)
                idx = 0;
        } else {
            const before = target.cursorPosition;
            for (let i = matchCount - 1; i >= 0; --i) {
                if (list[i] < before) {
                    idx = i;
                    break;
                }
            }
            if (idx < 0)
                idx = matchCount - 1;
        }

        currentIndex = idx;
        selectAt(list[idx], len);
    }

    // 边输入边定位：直接跳到第一处并高亮，编辑栏和预览都能立刻看到"找到了"。
    // 输入框有焦点，不会抢走编辑器的光标。
    function locateFirst() {
        updateCount();
        if (matchCount === 0)
            return;
        currentIndex = 0;
        selectAt(matches[0], findField.text.length);
    }

    function replaceOne() {
        if (!target || findField.text.length === 0)
            return;
        const len = findField.text.length;
        const selStart = target.selectionStart;
        const selEnd = target.selectionEnd;
        // 替换位置优先认「当前第几处」（matches[currentIndex]），选区只当快速路径。
        //
        // 原来只认选区：选区一旦被别处动过（在预览里点一下、点进替换框、
        // 切个标签），selEnd-selStart 就对不上查找词，函数直接 return ——
        // 按「替换」什么都不发生、也不报错。用户看到的就是"只能查找、不能替换"
        // （2026-12-13 报，极简模式预览里尤其容易踩：那儿只有预览可点）。
        // 先比长度、长度相等才取选区文本：全选 1GB 时把整段取出来只是为了
        // 和几个字比一下，取一次就多复制一份全文（~240ms + 1GB），不划算。
        let at = -1;
        if (selEnd - selStart === len) {
            const selected = target.getSelectedText();
            if (caseChip.on ? selected === findField.text
                            : selected.toLowerCase() === findField.text.toLowerCase())
                at = selStart;
        }
        if (at < 0 && currentIndex >= 0 && currentIndex < matches.length)
            at = matches[currentIndex];
        if (at < 0) {
            // 还没定位过（或者命中表过期）：先定位到第一处，下一次点替换就生效，
            // 不要静默吞掉这一下。
            locateFirst();
            return;
        }
        // 能一步替换就一步：拆成"先删后插"会留下两条撤销记录，
        // Ctrl+Z 一次只能撤掉插入，删除还留在那儿。
        if (target.replace)
            target.replace(at, at + len, replaceField.text);
        else {
            target.remove(at, at + len);
            target.insert(at, replaceField.text);
        }
        step(true);
    }

    function replaceAll() {
        if (!target || findField.text.length === 0)
            return;
        const needle = findField.text;
        // 走模型的 replaceAll：整段替换记成一条撤销记录，
        // 直接给 text 赋值会清空撤销栈（按 Ctrl+Z 没反应）。
        if (target.replaceAll) {
            target.replaceAll(needle, replaceField.text, caseChip.on, wordChip.on);
            // 全部替换后原来的"第 N 处"没有意义了：重新统计，但不自动选中
            currentIndex = -1;
            updateCount();
            return;
        }
        const text = target.text;
        // 逐次 += 拼接在大文档、多命中时是 O(n²)；先收集片段再一次 join。
        const parts = [];
        let i = 0;
        // 与 computeIndices 共用同一套匹配规则（正则 i 标志 + 全词判断）。
        const re = new RegExp(escapeRegExp(needle), caseChip.on ? "g" : "gi");
        let m;
        while ((m = re.exec(text)) !== null) {
            const idx = m.index;
            if (wordChip.on && !wordBoundary(text, idx, m[0].length)) {
                if (m[0].length === 0)
                    re.lastIndex = idx + 1;
                continue;
            }
            parts.push(text.substring(i, idx));
            parts.push(replaceField.text);
            i = idx + m[0].length;
            if (m[0].length === 0)
                re.lastIndex = idx + 1;
        }
        parts.push(text.substring(i));
        target.text = parts.join("");
        updateCount();
    }

    Connections {
        target: bar.target
        ignoreUnknownSignals: true
        function onTextChanged() { if (bar.visible) bar.updateCount(); }
    }

    Connections {
        target: findField
        function onEdited(text) { bar.locateFirst(); }
    }

    ColumnLayout {
        id: content
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: 10
        anchors.rightMargin: 8
        anchors.topMargin: 8
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Field {
                id: findField
                objectName: "findField"
                Layout.fillWidth: true
                Layout.minimumWidth: 90
                placeholder: Tr.t("查找")
                icon: "search"
                onAccepted: bar.step(true)
                Keys.onEscapePressed: bar.closeBar()
            }

            Chip {
                id: caseChip
                text: "Aa"
                on: false
                onClicked: { on = !on; bar.locateFirst(); }
            }
            Chip {
                id: wordChip
                text: Tr.t("全词")
                on: false
                onClicked: { on = !on; bar.locateFirst(); }
            }

            Text {
                Layout.preferredWidth: 64
                text: bar.countText()
                font.family: Tokens.uiFont
                font.pixelSize: 11
                color: bar.currentIndex >= 0 ? Tokens.accent : Tokens.ink3
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
            }

            IconBtn { icon: "chev-l"; onClicked: bar.step(false) }
            IconBtn { icon: "chev-r"; onClicked: bar.step(true) }

            IconBtn {
                icon: "x"
                onClicked: bar.closeBar()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            visible: bar.showReplace

            Field {
                id: replaceField
                objectName: "replaceField"
                Layout.fillWidth: true
                Layout.minimumWidth: 90
                placeholder: Tr.t("替换为")
                icon: "pen"
                onAccepted: bar.replaceOne()
            }

            Btn {
                objectName: "replaceBtn"
                text: Tr.t("替换")
                size: "sm"
                variant: "sec"
                onClicked: bar.replaceOne()
            }
            Btn {
                objectName: "replaceAllBtn"
                text: Tr.t("全部")
                size: "sm"
                variant: "tint"
                onClicked: bar.replaceAll()
            }
        }
    }
}
