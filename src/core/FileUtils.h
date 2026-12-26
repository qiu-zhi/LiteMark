#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

namespace LiteMark {

struct DecodedText {
    QString text;
    QString encoding = QStringLiteral("UTF-8");
    bool bom = false;
    bool ok = false;
    QString error;
};

// 读取纯文本：BOM -> 严格 UTF-8 -> GB18030（若 Qt 提供）-> Latin-1 兜底。
// 不依赖任何 Windows 专有 API，保持跨平台。
DecodedText decodeFile(const QString &path);

// 写回文件：始终 UTF-8（可选 BOM），使用 QSaveFile 原子写入。
bool encodeFile(const QString &path, const QString &text, bool bom, QString *error);

// 严格 UTF-8 校验（QStringConverter::hasError 在替换字符场景下不可靠）。
bool isValidUtf8(const char *data, qsizetype size);

// 两个路径是否指向同一个文件。Windows 的文件系统不区分大小写，
// 直接比较 QString 会把 C:\a.md 和 c:\A.MD 当成两个文件。
bool samePath(const QString &a, const QString &b);

// Android SAF 的 content:// 目标不支持 QSaveFile 的"写临时文件再改名"，
// 统一先写本地文件，再整份拷进 content URI。srcPath 必须是真实路径。
bool copyFileToUrl(const QString &srcPath, const QString &dstUrl, QString *error);

// 从 URL 推测文件名。content://com.android…/document/primary%3ADownload%2Ffoo.md
// 的 path 要先 percent-decode 再取最后一段，否则拿到的是编码后的整串。
QString fileNameFromUrl(const QUrl &url);

// 在 dir 下生成一个不重名的文件名（保留扩展名，已存在就追加 -1/-2…）。
QString uniqueFilePath(const QString &dir, const QString &name);

// SAF content:// 持久关联表（存于 dataPath()/saf-targets.json）：
// 本地工作副本路径 <-> 用户源/目标 content:// URI 双向映射。
// 文档本身始终以真实本地路径（m_filePath）工作，保存时再写回 targetUrl。
QString savedTargetForLocalPath(const QString &localPath);
// targetUrl 为合法 content:// 时写入/更新映射；传空或非 content:// 时清除 localPath 的映射。
void setSavedTargetForLocalPath(const QString &localPath, const QString &targetUrl);
// 按源 content:// URI 反查已导入的本地工作副本（本地文件已不存在时返回空串）。
QString localPathForSourceUrl(const QString &sourceUrl);

} // namespace LiteMark
