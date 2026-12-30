import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import LiteMark
// 编辑区（左侧源码）的右键菜单。
//
// 菜单项按"光标/选区是什么"来变，判定全在 C++（doc.contextAt）：
//   · 有选区 → 剪贴板 + 行内格式（已经加粗的显示"取消加粗"）+ 链接/图片 + 行级格式
//   · 空白行 → 以"插入"为主
//   · 普通行 → 剪贴板 + 插入 + 行级格式
//
// 这里只负责"展示 + 分发"：菜单项不自己拼字符串、不自己判断状态。
Item {
    id: root

    // 状态与模型由所在编辑面板注入
    property var editorState: null
    property var doc: null
    // 需要"插入图片"的文件对话框在面板那边（DualEditorPane）
    property var pane: null

    MenuPopup {
        id: pop
        parent: Overlay.overlay
        itemWidth: 236

        // 菜单开着的时候 Popup 会把焦点抢走（不然键盘选不中菜单项），
        // 关掉之后必须把焦点还给编辑器 —— 否则光标"消失"，用户会以为编辑器坏了。
        onClosed: {
            if (root.pane)
                root.pane.focusEditor();
        }
    }

    // 菜单总高（MenuPopup 的排版：条目高 + 分隔线 9 + 行间距 2 + 内边距 12）
    function menuHeight(items, ih) {
        let h = 0;
        for (let i = 0; i < items.length; ++i)
            h += (items[i].separator === true) ? 9 : ih;
        return h + 2 * Math.max(0, items.length - 1) + 12;
    }

    // 在窗口坐标 (x, y) 处弹出。ctx = EditorState.context() 的结果。
    function openAt(x, y, ctx) {
        if (!root.editorState)
            return;
        const items = buildItems(ctx || ({}));
        const win = root.Window.window;
        const avail = win ? win.height - 24 : 800;

        // 条目高度按窗口高度自适应：菜单项多，窗口又矮的时候压扁一点，
        // 别让下半截（撤销 / 重做）掉到窗口外面去。
        let ih = 32;
        while (ih > 22 && menuHeight(items, ih) > avail)
            ih -= 2;
        pop.itemHeight = ih;
        pop.items = items;

        const h = menuHeight(items, ih);
        pop.open();
        // 位置要在 open() 之后再定：Popup 打开时会自己摆一次位置，
        // 之前设的 x / y 会被冲掉（菜单就跑到窗口左上角去了）。
        pop.x = x;
        pop.y = y;
        if (win) {
            pop.x = Math.max(8, Math.min(pop.x, win.width - pop.width - 8));
            pop.y = Math.max(8, Math.min(pop.y, win.height - h - 8));
        }
    }

    // 相对链接按文档所在目录解析（和预览栏一致）；纯页内锚点原样交给
    // AppController 判掉 —— 先 resolved 会变成 file:///…/a.md#foo 被当成要打开文件。
    function linkUrl(target) {
        if (!root.doc || !target)
            return target;
        if (target.charAt(0) === "#")
            return target;
        return root.doc.resolveUrl(target);
    }

    // 去掉链接：把 [文字](地址) 换成 文字
    function removeLink(ctx) {
        const st = root.editorState;
        const doc = root.doc;
        if (!st || !doc || ctx.linkStart < 0)
            return;
        const len = ctx.linkEnd - ctx.linkStart;
        const text = ctx.linkText || "";
        doc.replaceRange(ctx.linkStart, len, text, false);
        st.selectAbsolute(ctx.linkStart, ctx.linkStart + text.length);
    }

    // 自检：菜单项的文字拼成一行（分隔线记成 "---"），C++ 侧好断言
    function itemText(ctx) {
        const it = buildItems(ctx || ({}));
        const out = [];
        for (let i = 0; i < it.length; ++i)
            out.push(it[i].separator === true ? "---" : (it[i].text || ""));
        return out.join("|");
    }

    // -----------------------------------------------------------------------
    // 菜单项
    //
    // 按"光标/选区是什么"分化（判定全在 C++ 的 doc.contextAt）：
    //   · 无选中     → 剪贴板 + 插入（链接 / 图片 / 代码块）+ 标题 1~5 + 列表 / 引用
    //   · 单行选区   → 剪贴板 + 行内样式（加粗 / 斜体 / 删除线 / 行内代码 / 下划线）
    //                  + 链接或图片那一组 + 标题 1~5（不给列表）
    //   · 多行选区   → 剪贴板 + 插入代码块 + 列表 / 引用（不给行内样式与标题）
    //   · 落在代码里 → 只剩剪贴板与撤销 / 重做（代码段里不支持行级格式）
    // -----------------------------------------------------------------------
    function buildItems(ctx) {
        const st = root.editorState;
        const doc = root.doc;
        const groups = [];

        const has = ctx.hasSelection === true;
        const multi = ctx.multiLine === true;
        const single = has && !multi;
        const inCode = ctx.selAnyCode === true;
        const isImage = ctx.isImage === true;
        // 图片行本身就是 ! [alt] (src)，链接扫描会把它当成一个链接 ——
        // 这种情况给图片菜单，别再给链接菜单。
        const isLink = ctx.link === true && !isImage;
        const level = ctx.headingLevel || 0;

        // ---- 剪贴板 ----
        const clip = [];
        if (has) {
            clip.push({ text: Tr.t("剪切"), action: () => st.cut() });
            clip.push({ text: Tr.t("复制"), action: () => st.copy() });
        }
        clip.push({ text: Tr.t("粘贴"), action: () => st.paste() });
        groups.push(clip);

        // ---- 行内样式：只有单行选区才对得上"加粗的是哪几个字" ----
        if (single && !inCode) {
            groups.push([
                { text: ctx.bold ? Tr.t("取消加粗") : Tr.t("加粗"), icon: "bold",
                  action: () => st.toggleStyle("bold") },
                { text: ctx.italic ? Tr.t("取消斜体") : Tr.t("斜体"), icon: "italic",
                  action: () => st.toggleStyle("italic") },
                { text: ctx.del ? Tr.t("取消删除线") : Tr.t("删除线"), icon: "strike",
                  action: () => st.toggleStyle("strike") },
                { text: ctx.inlineCode ? Tr.t("取消行内代码") : Tr.t("行内代码"), icon: "code",
                  action: () => st.toggleStyle("code") },
                { text: ctx.underline ? Tr.t("取消下划线") : Tr.t("下划线"), icon: "underline",
                  action: () => st.toggleStyle("underline") }
            ]);
        }

        // ---- 链接 / 图片：多行选区里说不清是哪一张图、哪一个链接 ----
        if (single) {
            if (isImage) {
                const url = doc ? doc.resolveUrl(ctx.imageSrc) : "";
                groups.push([
                    { text: Tr.t("复制图片"), icon: "image",
                      action: () => AppController.copyImage(url) },
                    { text: Tr.t("复制图片地址"), icon: "link",
                      action: () => doc.setClipboard(url.toString()) },
                    { text: Tr.t("打开图片"), icon: "eye",
                      action: () => AppController.openLink(url) },
                    { text: Tr.t("在文件夹中显示"), icon: "folder",
                      action: () => AppController.revealUrl(url) }
                ]);
            } else if (isLink) {
                groups.push([
                    { text: Tr.t("打开链接"), icon: "link",
                      action: () => AppController.openLink(root.linkUrl(ctx.linkTarget)) },
                    { text: Tr.t("复制链接地址"), icon: "copy",
                      action: () => doc.setClipboard(ctx.linkTarget) },
                    // 选中地址那一段，直接打字就能改
                    { text: Tr.t("编辑链接地址"), icon: "pen",
                      action: () => st.selectAbsolute(ctx.linkUrlStart, ctx.linkUrlEnd) },
                    { text: Tr.t("移除链接"), icon: "x", danger: true,
                      action: () => root.removeLink(ctx) }
                ]);
            }
        }

        // ---- 插入链接 / 图片 / 表格：只在没有选中时给（有选区时插进去会替掉选中的字）----
        if (!has) {
            const ins = [{ text: Tr.t("插入链接"), icon: "link", action: () => st.insertLink() }];
            if (root.pane)
                ins.push({ text: Tr.t("插入图片"), icon: "image",
                           action: () => root.pane.chooseImage() });
            // 表格插在光标处（空白行上最顺手），插完选中第一格，直接打字覆盖
            ins.push({ text: Tr.t("插入表格"), icon: "table", action: () => st.insertTable() });
            // 目录占位只允许一份：已有目录时置灰并提示，避免重复插入。
            const tocExists = doc && typeof doc.hasTocLine === "function" && doc.hasTocLine();
            ins.push({
                text: tocExists ? Tr.t("插入目录（已存在）") : Tr.t("插入目录"),
                icon: "list",
                enabled: !tocExists,
                action: () => st.insertToc()
            });
            groups.push(ins);
        }
        // 代码块：没有选中时插一对空围栏，跨行选中时把选区包起来；
        // 单行选区不给（半句话变成代码块没什么意义）。
        if ((!has || multi) && !inCode) {
            groups.push([{ text: Tr.t("插入代码块"), icon: "code",
                           action: () => st.insertCodeBlock() }]);
        }

        // ---- 行级格式 ----
        if (!inCode) {
            if (multi) {
                // 跨行选区：这几行一起变成列表 / 引用；不给标题（跨行标题没意义）
                groups.push([
                    { text: Tr.t("无序列表"), icon: "list-ul",
                      action: () => st.formatLines("ul") },
                    { text: Tr.t("有序列表"), icon: "list-ol",
                      action: () => st.formatLines("ol") },
                    { text: Tr.t("任务列表"), icon: "check",
                      action: () => st.formatLines("task") },
                    { text: Tr.t("引用"), icon: "quote",
                      action: () => st.formatLines("quote") }
                ]);
            } else {
                // 没有选区 / 只有一行选中：标题 1~5（当前是标题再加"转为正文段落"）
                const head = [];
                for (let lv = 1; lv <= 5; ++lv) {
                    head.push({ text: Tr.f("标题 %1", lv), icon: "type",
                                action: () => st.formatLines("h" + lv) });
                }
                if (level > 0)
                    head.push({ text: Tr.t("转为正文段落"), icon: "type",
                                action: () => st.formatLines("p") });
                groups.push(head);
                // 单行选区不给列表操作（那是"整行"的活）
                if (!single) {
                    groups.push([
                        { text: Tr.t("无序列表"), icon: "list-ul",
                          action: () => st.formatLines("ul") },
                        { text: Tr.t("有序列表"), icon: "list-ol",
                          action: () => st.formatLines("ol") },
                        { text: Tr.t("任务列表"), icon: "check",
                          action: () => st.formatLines("task") },
                        { text: Tr.t("引用"), icon: "quote",
                          action: () => st.formatLines("quote") }
                    ]);
                }
            }
        }

        // ---- 历史 ----
        groups.push([
            { text: Tr.t("撤销"), icon: "undo", action: () => st.undo() },
            { text: Tr.t("重做"), icon: "redo", action: () => st.redo() }
        ]);

        // 组与组之间插分隔线（空组不占位）
        const it = [];
        for (let g = 0; g < groups.length; ++g) {
            if (g > 0)
                it.push({ separator: true });
            for (let k = 0; k < groups[g].length; ++k)
                it.push(groups[g][k]);
        }
        return it;
    }
}
