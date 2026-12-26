#pragma once

#include <QColor>
#include <QString>
#include <QVector>

namespace LiteMark {

struct CodeToken {
    int start = 0;
    int length = 0;
    QColor color;
    bool italic = false;
};

struct HighlightPalette {
    QColor keyword;
    QColor string;
    QColor comment;
    QColor number;
    QColor type;
    QColor literal;
    QColor preproc;
    QColor plain;
};

// 轻量语法着色器：不依赖任何第三方库，覆盖常用语言的
// 关键字 / 字符串 / 注释 / 数字 / 类型。无法识别的语言按纯文本返回。
class CodeHighlighter
{
public:
    // 返回 token 列表（按 start 升序、互不重叠）。code 必须是单行，
    // 否则注释/字符串会被截断到行尾 —— 调用方负责逐行切分。
    static QVector<CodeToken> tokenize(const QString &code, const QString &lang,
                                       const HighlightPalette &palette);

    // 转成带内联颜色的 HTML（可直接放进 <pre>）。
    static QString toHtml(const QString &code, const QString &lang,
                          const HighlightPalette &palette);

    static QString escapeHtml(const QString &text);
};

} // namespace LiteMark
