pragma Singleton
import QtQuick 2.15
import LiteMark

// 界面文案查表：source 是简体中文原文（字典 key），按当前语言返回译文；简体中文直接用原文。
// t() 会读取 I18n.catalog，语言切换时 QML 绑定自动重算。
QtObject {
    function t(source) {
        const table = I18n.catalog;
        const hit = table[source];
        return hit === undefined ? source : hit;
    }

    // 带 %1 / %2 占位符的模板，例如：f("第 %1 行，第 %2 列", line, col)
    function f(source) {
        let text = t(source);
        for (let i = 1; i < arguments.length; ++i)
            text = text.split("%" + i).join(String(arguments[i]));
        return text;
    }
}