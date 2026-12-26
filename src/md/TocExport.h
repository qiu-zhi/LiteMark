#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace LiteMark {

struct RenderTheme;

// 导出（PDF / Word）时的目录处理：
//   - 把 Markdown 里的 @[TOC] / @[TOC](标题) 占位替换成哨兵段落；
//   - 给 HTML 里的每个标题注入 <a name="lmtoc_N"> 锚点，并把哨兵段落替换成
//     带内部链接（#lmtoc_N）的目录列表。
// 这样 PDF 里的目录条目是 Qt PDF 引擎原生的 GoTo 链接，Word 里是内部超链接。
class TocExport
{
public:
    struct Heading {
        int level = 1;
        QString title;
    };

    // 替换围栏外的 @[TOC] 占位行；tocTitles 按出现顺序收集目录标题（默认“目录”）。
    static QString prepareMarkdown(const QString &markdown, QStringList *tocTitles);

    // 从（已 prepareMarkdown 的）Markdown 里收集标题，顺序与渲染出的 h1-h6 一致。
    static QVector<Heading> collectHeadings(const QString &markdown);

    // 给 HTML 里的标题注入锚点并替换哨兵段落。
    // headingOffset：分块导出时当前块之前已有的标题数量（锚点编号从 offset+1 开始）；
    // headingCount：输出本段 HTML 里实际命中的标题数量，供下一块累加。
    static QString injectIntoHtml(const QString &html, const RenderTheme &theme,
                                  const QVector<Heading> &headings,
                                  const QStringList &tocTitles,
                                  int headingOffset = 0, int *headingCount = nullptr);
};

} // namespace LiteMark