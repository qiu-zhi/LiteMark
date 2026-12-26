#pragma once

#include "md/MarkdownRenderer.h"

#include <QString>
#include <QUrl>
#include <atomic>
#include <functional>

namespace LiteMark {

// 原生 DOCX 导出：Markdown → (Mermaid 渲染成 PNG) → Html → QTextDocument → WordprocessingML。
// 不依赖第三方库：OOXML 的 zip 容器用 stored（不压缩）条目手写，文档内容为 UTF-8 XML。
class DocxWriter
{
public:
    // 从 Markdown 直接生成 .docx。mermaid 图会渲染到 mermaidOutDir 并作为图片嵌入。
    // 大文档按顶层空行分块排版、document.xml 流式写入 zip，内存只与单块大小有关。
    // progress：0..1 进度回调（在工作线程/导出子进程里调用）；
    // cancel：可选原子取消标志，只在块边界检查；canceled：被取消时置 true。
    static bool writeFromMarkdown(const QString &markdown, const RenderTheme &theme,
                                  const QUrl &baseUrl, const QString &mermaidOutDir,
                                  const QString &outPath, QString *error = nullptr,
                                  const std::function<void(qreal)> &progress = {},
                                  const std::atomic_bool *cancel = nullptr,
                                  bool *canceled = nullptr);

    // 从 MarkdownRenderer::toHtml 生成的 HTML 生成 .docx（供测试/内部复用）。
    static bool writeFromHtml(const QString &html, const QUrl &baseUrl,
                              const QString &outPath, QString *error = nullptr);
};

} // namespace LiteMark