#pragma once

#include <QImage>
#include <QString>

namespace LiteMark {

struct RenderTheme;

// 导出（PDF / Word）时把 Markdown 里的 ```mermaid 围栏渲染成 PNG 图片：
//   - 每个成功解析的图保存到 outDir/mermaid_N.png；
//   - 原围栏替换成 Markdown 图片语法（带宽度提示），后续走统一的渲染链路；
//   - 解析失败或不是 mermaid 的围栏原样保留（降级为普通代码块）。
class MermaidExport
{
public:
    // 把单个 mermaid 源码渲染成图片。dpr>1 用于输出更清晰的打印图像。
    // 失败返回空 QImage，error 记录原因。
    static QImage renderImage(const QString &source, const RenderTheme &theme,
                              qreal maxWidth, qreal dpr, QString *error = nullptr);

    static QString replaceBlocksWithImages(const QString &markdown, const RenderTheme &theme,
                                           const QString &outDir, qreal maxWidth, qreal dpr);
};

} // namespace LiteMark