.pragma library

// 行内片段的显示文本处理。
//
// 右侧的富文本渲染已经搬到 C++（行模型的 rich 角色），这里只剩表格单元格：
// 单元格是逐格画的，拿不到逐片段信息，只能把常见标记直接去掉。

function stripMarkers(text) {
    return text.replace(/\*\*|__|`|~~/g, "").replace(/\*([^*]+)\*/g, "$1");
}
