#include "FileUtils.h"

#include "app/AppSettings.h"
#include "app/I18n.h"
#include "gbk_table.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QThread>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#  include <QStringConverter>
#  include <QStringDecoder>
#  include <QStringEncoder>
#else
#  include <QTextCodec>
#endif
#include <initializer_list>

namespace LiteMark {

namespace {

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
// Qt5 没有 QStringDecoder：用 QTextCodec 顶替（UTF-16/32/GB18030 都是 Qt5Core 内置）。
QString decodeWithCodec(const char *name, const QByteArray &bytes)
{
    QTextCodec *codec = QTextCodec::codecForName(name);
    return codec ? codec->toUnicode(bytes) : QString();
}
#endif

bool validContinuation(const char *data, qsizetype size, qsizetype &i)
{
    if (i >= size || (quint8(data[i]) & 0xC0) != 0x80)
        return false;
    ++i;
    return true;
}

// 纯跨平台 GBK 解码（不依赖 Windows 代码页，也不要求 Qt 带 ICU）。
// 表覆盖 CP936 的双字节区；遇到无法映射的字节即判定失败，交给 Latin-1 兜底。
bool decodeGbk(const QByteArray &raw, QString *out)
{
    QString s;
    s.reserve(raw.size());
    int failures = 0;
    qsizetype i = 0;
    while (i < raw.size()) {
        const quint8 b = quint8(raw.at(i));
        if (b < 0x80) {
            s += QChar(ushort(b));
            ++i;
            continue;
        }
        if (b >= 0x81 && b <= 0xFE && i + 1 < raw.size()) {
            const quint8 t = quint8(raw.at(i + 1));
            int idx = -1;
            if (t >= 0x40 && t <= 0x7E)
                idx = t - 0x40;
            else if (t >= 0x80 && t <= 0xFE)
                idx = t - 0x80 + 63;
            if (idx >= 0) {
                const ushort u = kGbkTable[(b - 0x81) * 190 + idx];
                if (u != 0 && u != 0xFFFD) {
                    s += QChar(u);
                    i += 2;
                    continue;
                }
            }
        }
        ++failures;
        s += QChar::ReplacementCharacter;
        ++i;
    }
    if (failures > 0)
        return false;
    if (out)
        *out = s;
    return true;
}

} // namespace

bool isValidUtf8(const char *data, qsizetype size)
{
    qsizetype i = 0;
    while (i < size) {
        const quint8 b = quint8(data[i]);
        if (b < 0x80) {
            ++i;
        } else if ((b & 0xE0) == 0xC0) {
            if (b < 0xC2)
                return false;
            ++i;
            if (!validContinuation(data, size, i))
                return false;
        } else if ((b & 0xF0) == 0xE0) {
            ++i;
            if (!validContinuation(data, size, i) || !validContinuation(data, size, i))
                return false;
            // 必须用首字节和第一个后续字节判断过长编码 / 代理项；
            // 用最后两个字节会把 ED A0 80（UTF-16 代理项）当成合法 UTF-8。
            const quint8 b1 = quint8(data[i - 2]);
            if (b == 0xE0 && b1 < 0xA0)
                return false;
            if (b == 0xED && b1 >= 0xA0)
                return false;
        } else if ((b & 0xF8) == 0xF0) {
            if (b >= 0xF5)
                return false;
            ++i;
            if (!validContinuation(data, size, i) || !validContinuation(data, size, i)
                || !validContinuation(data, size, i))
                return false;
            const quint8 b1 = quint8(data[i - 3]);
            if (b == 0xF0 && b1 < 0x90)
                return false;
            if (b == 0xF4 && b1 >= 0x90)
                return false;
        } else {
            return false;
        }
    }
    return true;
}

bool copyFileToUrl(const QString &srcPath, const QString &dstUrl, QString *error)
{
    QFile src(srcPath);
    if (!src.open(QIODevice::ReadOnly)) {
        if (error)
            *error = src.errorString();
        return false;
    }

    // 不用 QSaveFile：SAF 的 content URI 不支持"临时文件 + rename"提交。
    // 由于写入只能直接 truncate + 重写，这里在动目标之前先把旧内容备份到本地
    // 临时文件；写入中途失败时尽量恢复原文件，避免把用户已有文件留成半截。
    QTemporaryFile backup;
    bool hasBackup = false;
    bool targetReadable = false;
    qint64 oldSize = -1;
    QString backupFailReason;
    {
        QFile old(dstUrl);
        targetReadable = old.open(QIODevice::ReadOnly);
        if (targetReadable) {
            oldSize = old.size();
            if (backup.open()) {
                qint64 copiedBytes = 0;
                bool ok = true;
                while (!old.atEnd()) {
                    const QByteArray chunk = old.read(1 << 20);
                    if (chunk.isEmpty()) {
                        if (old.error() != QFileDevice::NoError) {
                            ok = false;
                            backupFailReason = old.errorString();
                        }
                        break;
                    }
                    if (backup.write(chunk) != chunk.size()) {
                        ok = false;
                        backupFailReason = backup.errorString();
                        break;
                    }
                    copiedBytes += chunk.size();
                }
                if (old.error() != QFileDevice::NoError) {
                    ok = false;
                    if (backupFailReason.isEmpty())
                        backupFailReason = old.errorString();
                }
                // 长度核对：某些 ContentProvider 流会提前报 EOF；半截备份若拿去“恢复”
                // 反而会把用户原文件截短，绝不能当成有效备份。
                if (ok && oldSize >= 0 && copiedBytes != oldSize) {
                    ok = false;
                    backupFailReason = I18n::translate(QStringLiteral("备份字节数不完整"));
                }
                if (ok && backup.flush() && backup.size() == copiedBytes) {
                    backup.seek(0);
                    hasBackup = true;
                } else if (ok) {
                    ok = false;
                    backupFailReason = I18n::translate(QStringLiteral("临时备份写入不完整"));
                }
            } else {
                backupFailReason = backup.errorString();
            }
        }
    }

    // 关闭前失败保护：目标本来就有内容、且已读出内容，却没能完整备份 ——
    // 宁可不覆盖也不能把用户原文件直接 truncate 掉。
    if (targetReadable && oldSize > 0 && !hasBackup) {
        if (error)
            *error = I18n::translate(QStringLiteral("目标文件已有内容且备份未完成（%1），已取消覆盖以防丢失原数据"))
                             .arg(backupFailReason.isEmpty() ? I18n::translate(QStringLiteral("备份失败"))
                                                            : backupFailReason);
        return false;
    }

    QString failReason;
    bool writeFailed = false;
    QFile dst(dstUrl);
    if (!dst.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        failReason = dst.errorString();
        writeFailed = true;
    } else {
        while (!src.atEnd()) {
            const QByteArray chunk = src.read(1 << 20);
            if (chunk.isEmpty()) {
                if (src.error() != QFileDevice::NoError) {
                    failReason = src.errorString();
                    writeFailed = true;
                }
                break;
            }
            if (dst.write(chunk) != chunk.size()) {
                failReason = dst.errorString();
                writeFailed = true;
                break;
            }
        }
        if (!writeFailed && !dst.flush()) {
            failReason = dst.errorString();
            writeFailed = true;
        }
        if (!writeFailed && dst.error() != QFileDevice::NoError) {
            failReason = dst.errorString();
            writeFailed = true;
        }
        dst.close();
    }

    if (!writeFailed)
        return true;

    // 写坏了：尽量回滚目标文件。
    QString rollbackNote;
    if (hasBackup) {
        QFile restore(dstUrl);
        if (restore.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            backup.seek(0);
            bool ok = true;
            qint64 restoredBytes = 0;
            while (!backup.atEnd()) {
                const QByteArray chunk = backup.read(1 << 20);
                if (chunk.isEmpty()) {
                    if (backup.error() != QFileDevice::NoError)
                        ok = false;
                    break;
                }
                if (restore.write(chunk) != chunk.size()) {
                    ok = false;
                    break;
                }
                restoredBytes += chunk.size();
            }
            if (!restore.flush())
                ok = false;
            const QFileDevice::FileError rerr = restore.error();
            restore.close();
            if (ok && rerr == QFileDevice::NoError
                    && (oldSize < 0 || restoredBytes == oldSize))
                rollbackNote = I18n::translate(QStringLiteral("（原文件已恢复）"));
            else
                rollbackNote = I18n::translate(QStringLiteral("（原文件恢复不完整，请检查目标文件）"));
        } else {
            rollbackNote = I18n::translate(QStringLiteral("（原文件恢复失败）"));
        }
    }
    if (error)
        *error = failReason + rollbackNote;
    return false;
}

QString fileNameFromUrl(const QUrl &url)
{
    // content:// 的 path 是 percent-encoded 的（primary%3ADownload%2Ffoo.md），
    // 先解码再取最后一段；解码后可能带 "/"，QFileInfo::fileName() 正好取末段。
    const QString decoded = QUrl::fromPercentEncoding(url.path().toUtf8());
    return QFileInfo(decoded).fileName();
}

QString uniqueFilePath(const QString &dir, const QString &name)
{
    if (!QDir().mkpath(dir))
        return {};
    QString base = name;
    // 只留最后一段，别让 URI 里的斜杠跑到文件名里。
    base = QFileInfo(base).fileName();
    if (base.isEmpty())
        base = I18n::translate(QStringLiteral("未命名.md"));
    QString path = dir + QLatin1Char('/') + base;
    const int dot = base.lastIndexOf(QLatin1Char('.'));
    const QString stem = dot > 0 ? base.left(dot) : base;
    const QString suffix = dot > 0 ? base.mid(dot) : QString();
    for (int i = 1; QFileInfo::exists(path); ++i)
        path = dir + QLatin1Char('/') + stem + QLatin1Char('-')
                + QString::number(i) + suffix;
    return path;
}

bool samePath(const QString &a, const QString &b)
{
#ifdef Q_OS_WIN
    return QString::compare(a, b, Qt::CaseInsensitive) == 0;
#else
    return a == b;
#endif
}

namespace {

QString normalizedLocalKey(const QString &localPath)
{
    if (localPath.isEmpty())
        return {};
    const QString cleaned = QDir::cleanPath(QFileInfo(localPath).absoluteFilePath());
#ifdef Q_OS_WIN
    return cleaned.toLower();
#else
    return cleaned;
#endif
}

QString normalizedContentUrl(const QString &url)
{
    const QString trimmed = url.trimmed();
    if (trimmed.isEmpty())
        return {};
    const QUrl u(trimmed);
    if (!u.isValid() || u.scheme().compare(QStringLiteral("content"), Qt::CaseInsensitive) != 0)
        return {};
    return u.toString();
}

QMutex &safMapMutex()
{
    static QMutex mutex;
    return mutex;
}

QString safMapFilePath()
{
    return AppSettings::instance()->dataPath() + QStringLiteral("/saf-targets.json");
}

QJsonObject readSafMapUnlocked(const QString &filePath)
{
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    return doc.isObject() ? doc.object() : QJsonObject();
}

void writeSafMapUnlocked(const QString &filePath, const QJsonObject &root)
{
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QSaveFile out(filePath);
    if (!out.open(QIODevice::WriteOnly))
        return;
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (out.write(bytes) != bytes.size())
        return;
    out.commit();
}

} // namespace

QString savedTargetForLocalPath(const QString &localPath)
{
    const QString key = normalizedLocalKey(localPath);
    if (key.isEmpty())
        return {};
    QMutexLocker locker(&safMapMutex());
    const QJsonObject root = readSafMapUnlocked(safMapFilePath());
    const QString uri = root.value(QStringLiteral("targets")).toObject().value(key).toString();
    return normalizedContentUrl(uri);
}

void setSavedTargetForLocalPath(const QString &localPath, const QString &targetUrl)
{
    const QString key = normalizedLocalKey(localPath);
    if (key.isEmpty())
        return;
    const QString uri = normalizedContentUrl(targetUrl);
    QMutexLocker locker(&safMapMutex());
    const QString path = safMapFilePath();
    const QJsonObject root = readSafMapUnlocked(path);
    QJsonObject targets = root.value(QStringLiteral("targets")).toObject();
    QJsonObject sources = root.value(QStringLiteral("sources")).toObject();

    // 若新 URI 之前指向别的本地副本，把旧反向指针一并摘掉，保持双向一一对应。
    if (!uri.isEmpty()) {
        for (auto it = targets.begin(); it != targets.end(); ++it) {
            if (it.key() != key && it.value().toString() == uri)
                sources.remove(normalizedContentUrl(it.value().toString()));
        }
    }
    // 清理同一本地路径的旧 URI 反向项。
    const QString previous = normalizedContentUrl(targets.value(key).toString());
    if (!previous.isEmpty())
        sources.remove(previous);

    if (uri.isEmpty()) {
        targets.remove(key);
    } else {
        targets.insert(key, uri);
        sources.insert(uri, QDir::cleanPath(QFileInfo(localPath).absoluteFilePath()));
    }

    // 顺手清理本地副本已不存在的陈旧项，避免表无限增长或复用到死路径。
    for (auto it = sources.begin(); it != sources.end();) {
        const QString local = it.value().toString();
        if (local.isEmpty() || !QFileInfo::exists(local)
                || normalizedContentUrl(targets.value(normalizedLocalKey(local)).toString())
                           != it.key())
            it = sources.erase(it);
        else
            ++it;
    }

    QJsonObject outRoot;
    outRoot.insert(QStringLiteral("version"), 1);
    outRoot.insert(QStringLiteral("targets"), targets);
    outRoot.insert(QStringLiteral("sources"), sources);
    writeSafMapUnlocked(path, outRoot);
}

QString localPathForSourceUrl(const QString &sourceUrl)
{
    const QString uri = normalizedContentUrl(sourceUrl);
    if (uri.isEmpty())
        return {};
    QMutexLocker locker(&safMapMutex());
    const QJsonObject root = readSafMapUnlocked(safMapFilePath());
    const QString local = root.value(QStringLiteral("sources")).toObject().value(uri).toString();
    if (local.isEmpty() || !QFileInfo(local).isFile())
        return {};
    // 双向一致性：反向映射必须确实指回这个 URI（直接查 root，勿递归锁 mutex）。
    const QString backUri = root.value(QStringLiteral("targets")).toObject()
                                    .value(normalizedLocalKey(local)).toString();
    if (normalizedContentUrl(backUri) != uri)
        return {};
    return QDir::cleanPath(QFileInfo(local).absoluteFilePath());
}

DecodedText decodeFile(const QString &path)
{
    DecodedText out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        out.error = f.errorString();
        return out;
    }
    const QByteArray raw = f.readAll();
    if (raw.isEmpty()) {
        out.ok = true;
        return out;
    }

    if (raw.startsWith("\xEF\xBB\xBF")) {
        out.text = QString::fromUtf8(raw.constData() + 3, raw.size() - 3);
        out.encoding = QStringLiteral("UTF-8 BOM");
        out.bom = true;
        out.ok = true;
        return out;
    }
    // UTF-32 的 BOM 以 UTF-16 的 BOM 开头，必须先判断，否则会被当成 UTF-16
    // 解出一串带 NUL 的乱码，保存后破坏原文件。
    // 注意：不能用 startsWith("\xFF\xFE\x00\x00")——C 字符串会在 NUL 处截断。
    const auto hasPrefix = [&raw](std::initializer_list<quint8> bytes) {
        if (raw.size() < qsizetype(bytes.size()))
            return false;
        qsizetype i = 0;
        for (const quint8 b : bytes) {
            if (quint8(raw.at(i)) != b)
                return false;
            ++i;
        }
        return true;
    };
    if (hasPrefix({ 0xFF, 0xFE, 0x00, 0x00 })) {
        #if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        out.text = QStringDecoder(QStringConverter::Utf32LE).decode(raw.mid(4));
#else
        out.text = decodeWithCodec("UTF-32LE", raw.mid(4));
#endif
        out.encoding = QStringLiteral("UTF-32 LE");
        out.ok = true;
        return out;
    }
    if (hasPrefix({ 0x00, 0x00, 0xFE, 0xFF })) {
        #if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        out.text = QStringDecoder(QStringConverter::Utf32BE).decode(raw.mid(4));
#else
        out.text = decodeWithCodec("UTF-32BE", raw.mid(4));
#endif
        out.encoding = QStringLiteral("UTF-32 BE");
        out.ok = true;
        return out;
    }
    if (raw.startsWith("\xFF\xFE")) {
        #if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        out.text = QStringDecoder(QStringConverter::Utf16LE).decode(raw.mid(2));
#else
        out.text = decodeWithCodec("UTF-16LE", raw.mid(2));
#endif
        out.encoding = QStringLiteral("UTF-16 LE");
        out.ok = true;
        return out;
    }
    if (raw.startsWith("\xFE\xFF")) {
        #if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        out.text = QStringDecoder(QStringConverter::Utf16BE).decode(raw.mid(2));
#else
        out.text = decodeWithCodec("UTF-16BE", raw.mid(2));
#endif
        out.encoding = QStringLiteral("UTF-16 BE");
        out.ok = true;
        return out;
    }

    // 文本文件不应包含 NUL；直接拒绝，避免把任意二进制当成 Latin-1 “成功”打开。
    if (raw.contains('\0')) {
        out.error = I18n::translate(QStringLiteral("不是文本文件"));
        return out;
    }

    if (isValidUtf8(raw.constData(), raw.size())) {
        out.text = QString::fromUtf8(raw);
        out.encoding = QStringLiteral("UTF-8");
        out.ok = true;
        return out;
    }

    #if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (QStringConverter::availableCodecs().contains(QByteArrayLiteral("GB18030"), Qt::CaseInsensitive)) {
        QStringDecoder gb("GB18030");
        const QString s = gb.decode(raw);
        if (!gb.hasError() && !s.contains(QChar::ReplacementCharacter)) {
            out.text = s;
            out.encoding = QStringLiteral("GB18030");
            out.ok = true;
            return out;
        }
    }
#else
    if (QTextCodec *gb = QTextCodec::codecForName("GB18030")) {
        const QString s = gb->toUnicode(raw);
        if (!s.contains(QChar::ReplacementCharacter)) {
            out.text = s;
            out.encoding = QStringLiteral("GB18030");
            out.ok = true;
            return out;
        }
    }
#endif

    QString gbk;
    if (decodeGbk(raw, &gbk)) {
        out.text = gbk;
        out.encoding = QStringLiteral("GBK");
        out.ok = true;
        return out;
    }

    out.text = QString::fromLatin1(raw);
    out.encoding = QStringLiteral("Latin-1");
    out.ok = true;
    return out;
}

bool encodeFile(const QString &path, const QString &text, bool bom, QString *error)
{
    #if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QStringEncoder enc(QStringConverter::Utf8);
    const QByteArray bytes = enc.encode(text);
#else
    const QByteArray bytes = text.toUtf8();
#endif
    // Windows 下杀毒软件 / 搜索索引 / OneDrive 会短暂占用目标文件句柄（未共享 DELETE），
    // 导致 QSaveFile 打开临时文件或 commit 原子重命名偶发 Access denied。
    // QSaveFile 失败不破坏原文件，因此对 open/commit 做最多 4 次短退避重试（总计最多 ~180ms）；
    // 真正的写入错误（如磁盘满）不重试，立即 cancelWriting 退出。
    QString lastError;
    for (int attempt = 0; attempt < 4; ++attempt) {
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            lastError = f.errorString();
            if (attempt < 3)
                QThread::msleep(60);
            continue;
        }
        if ((bom && f.write("\xEF\xBB\xBF", 3) != 3)
                || f.write(bytes) != bytes.size()) {
            lastError = f.errorString();
            f.cancelWriting();
            if (error)
                *error = lastError;
            return false;
        }
        if (f.commit())
            return true;
        lastError = f.errorString();
        if (attempt < 3)
            QThread::msleep(60);
    }
    if (error)
        *error = lastError;
    return false;
}

} // namespace LiteMark
