#pragma once

#include <QColor>
#include <QString>
#include <QUrl>

namespace LiteMark {

struct RenderTheme {
    bool dark = false;
    QColor text;
    QColor muted;
    QColor link;
    QColor codeBg;
    QColor codeText;
    QColor quoteText;
    QColor border;
    QColor tableHeaderBg;
    QColor tableRowAlt;
    // 纸面底色（预览背景色）。为空表示不指定背景。
    QColor pageBg;
    // 行内代码与引用块的底色单独一套：掘金那种红底代码、浅灰引用块
    // 在深色主题下必须换成各自的暗色等价物，不能直接用 codeBg。
    QColor inlineCodeBg;
    QColor inlineCodeText;
    QColor quoteBg;
    // 引用块左侧的竖线。比 border 深一档：border 用在这里几乎看不见。
    QColor quoteBar;
    QColor selection;

    QColor kw;
    QColor string;
    QColor comment;
    QColor number;
    QColor type;
    QColor literal;
    QColor preproc;

#if defined(Q_OS_MACOS) || defined(Q_OS_MAC)
    QString bodyFamily = QStringLiteral("PingFang SC");
    QString monoFamily = QStringLiteral("Menlo");
#else
    QString bodyFamily = QStringLiteral("Segoe UI");
    QString monoFamily = QStringLiteral("Consolas");
#endif
    int bodySize = 15;
    int codeSize = 13;
};

// md4c -> QTextDocument 可用的 HTML。故意只使用 Qt 富文本支持的那部分
// HTML/CSS（见 Qt 文档 Supported HTML Subset），主题色全部内联。
class MarkdownRenderer
{
public:
    // 主题取自设置：字体、字号、强调色都跟着界面走。
    // followPaper=false 时不套用"预览背景色"（PDF 打印稿的纸永远是白的）。
    static RenderTheme themeFromSettings(bool dark, bool followPaper = true);
    static RenderTheme lightTheme();
    static RenderTheme darkTheme();

    // baseUrl 用于把相对图片路径解析成 file:// URL。
    static QString toHtml(const QString &markdown, const RenderTheme &theme,
                          const QUrl &baseUrl = {});

    // 导出用完整 HTML；embedImages 时把本地图片转成 data: URI，单文件可独立打开。
    static QString toStandaloneHtml(const QString &markdown, const RenderTheme &theme,
                                    const QUrl &baseUrl = {}, bool embedImages = true,
                                    const QString &title = {});};

} // namespace LiteMark
