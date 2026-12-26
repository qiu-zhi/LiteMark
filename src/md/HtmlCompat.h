#pragma once

#include <QString>
#include <QVector>

namespace LiteMark {
namespace HtmlCompat {

// 裸 HTML 里的一张图（<img src="..." width="49%">）。
// width/height 是像素；widthPercent/heightPercent 是百分比（0 表示没写）。
struct ImageSpec {
    QString src;
    QString alt;
    int width = 0;
    int height = 0;
    double widthPercent = 0.0;
    double heightPercent = 0.0;
};

// 一行里只有 HTML 块容器标签（<p align="center"> / </p> / <div> / <center> 等），
// 没有实际文字或图片。预览里这种行要隐藏（占 0 高），不能当作正文显示出来。
bool isContainerOnlyLine(const QString &trimmedLine);

// 这一行是否包含我们支持渲染的 HTML 标签（用于决定按正文富文本走，而不是原始 HTML 块）。
bool hasSupportedTag(const QString &line);

// 这一行是否只有 <img> 标签（可带 <p>/<div>/<center> 外壳）。
bool isHtmlImageLine(const QString &trimmedLine);

// 这一行是不是单独的 <hr> 标签。
bool isHtmlHrLine(const QString &trimmedLine);

// 解析一行里所有 <img ...> 标签（按出现顺序）。
QVector<ImageSpec> parseImages(const QString &line);

// 把一段文本里的基本 HTML 标签转成 Qt 富文本可识别的安全标签。
// 只放行常见排版标签（b/strong/i/em/u/s/del/code/a/span/font/br/sup/sub 等），
// 其余标签按普通文字转义，属性只保留安全的 href / color / 少量 style。
QString renderInline(const QString &text);

} // namespace HtmlCompat
} // namespace LiteMark