#pragma once

#include <QObject>
#include <QUrl>
#include <qqmlintegration.h>

namespace LiteMark {

// 图片粘贴/插入：统一存到文档同级的 assets/ 目录，返回相对路径。
class ClipboardImage : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit ClipboardImage(QObject *parent = nullptr);

    Q_INVOKABLE QString saveClipboardImage(const QString &documentPath);
    Q_INVOKABLE QString importImage(const QUrl &sourceUrl, const QString &documentPath);
};

} // namespace LiteMark
