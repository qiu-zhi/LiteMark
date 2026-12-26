#include "ClipboardImage.h"

#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QSaveFile>

namespace LiteMark {

namespace {

QString assetsDir(const QString &documentPath, bool *ok)
{
    const QFileInfo fi(documentPath);
    if (!fi.exists() || documentPath.isEmpty()) {
        if (ok)
            *ok = false;
        return {};
    }
    const QString dir = fi.absolutePath() + QStringLiteral("/assets");
    if (!QDir().mkpath(dir)) {
        if (ok)
            *ok = false;
        return {};
    }
    if (ok)
        *ok = true;
    return dir;
}

QString uniqueName(const QString &dir, const QString &ext)
{
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    QString base = QStringLiteral("img-%1").arg(stamp);
    QString path = dir + QLatin1Char('/') + base + QLatin1Char('.') + ext;
    int i = 1;
    while (QFileInfo::exists(path)) {
        path = dir + QLatin1Char('/') + base + QLatin1Char('-') + QString::number(i++)
                + QLatin1Char('.') + ext;
    }
    return path;
}

QString relativeTo(const QString &documentPath, const QString &imagePath)
{
    const QString docDir = QFileInfo(documentPath).absolutePath();
    QString rel = QDir(docDir).relativeFilePath(imagePath);
    return QDir::fromNativeSeparators(rel);
}

} // namespace

ClipboardImage::ClipboardImage(QObject *parent)
    : QObject(parent)
{
}

QString ClipboardImage::saveClipboardImage(const QString &docPath)
{
    bool ok = false;
    const QString dir = assetsDir(docPath, &ok);
    if (!ok)
        return {};
    QImage img = QGuiApplication::clipboard()->image();
    if (img.isNull())
        return {};
    const QString path = uniqueName(dir, QStringLiteral("png"));
    if (!img.save(path, "PNG"))
        return {};
    return relativeTo(docPath, path);
}

QString ClipboardImage::importImage(const QUrl &sourceUrl, const QString &docPath)
{
    bool ok = false;
    const QString dir = assetsDir(docPath, &ok);
    if (!ok)
        return {};
    const QString source = sourceUrl.toLocalFile();
    const QFileInfo src(source);
    if (!src.exists() || !src.isFile())
        return {};

    QString ext = src.suffix().toLower();
    static const QStringList direct = { "png", "jpg", "jpeg", "gif", "webp", "svg", "bmp" };
    if (direct.contains(ext)) {
        const QString target = uniqueName(dir, ext);
        if (!QFile::copy(source, target))
            return {};
        return relativeTo(docPath, target);
    }

    QImage img(source);
    if (img.isNull())
        return {};
    const QString target = uniqueName(dir, QStringLiteral("png"));
    if (!img.save(target, "PNG"))
        return {};
    return relativeTo(docPath, target);
}

} // namespace LiteMark
