#include "Document.h"

#include "DocxWriter.h"
#include "FileTaskRunner.h"
#include "FileUtils.h"
#include "app/AppSettings.h"
#include "app/I18n.h"
#include "md/MarkdownRenderer.h"
#include "md/MermaidExport.h"
#include "md/TocExport.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QPageLayout>
#include <QPageSize>
#include <QPdfWriter>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTextStream>

namespace LiteMark {

namespace {

bool isCjk(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x4E00 && u <= 0x9FFF)
            || (u >= 0x3400 && u <= 0x4DBF)
            || (u >= 0xF900 && u <= 0xFAFF)
            || (u >= 0x3040 && u <= 0x30FF)
            || (u >= 0xAC00 && u <= 0xD7AF);
}

QString detectLineEnding(const QString &text)
{
    const int crlf = text.indexOf(QLatin1String("\r\n"));
    if (crlf >= 0)
        return QStringLiteral("\r\n");
    const int cr = text.indexOf(QLatin1Char('\r'));
    if (cr >= 0)
        return QStringLiteral("\r");
    return QStringLiteral("\n");
}

QString normalizeNewlines(const QString &text)
{
    QString s = text;
    s.replace(QLatin1String("\r\n"), QStringLiteral("\n"));
    s.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return s;
}

QString restoreNewlines(const QString &text, const QString &ending)
{
    if (ending == QLatin1String("\n") || ending.isEmpty())
        return text;
    QString s = text;
    s.replace(QLatin1Char('\n'), ending);
    return s;
}

bool isContentUrl(const QUrl &url)
{
    return url.scheme().compare(QStringLiteral("content"), Qt::CaseInsensitive) == 0;
}

// Android SAF 的 content:// 没有真实路径：另存为先落到应用内 saved/（若该 URI 已有
// 映射副本则复用），写完再整份拷到用户选的位置（见 FileTaskRequest::copyToUrl）。
// 这样文档仍然按真实路径工作（标题、相对图片、Ctrl+S 都不受影响）。
QString contentWorkingPath(const QUrl &url)
{
    const QString existing = localPathForSourceUrl(url.toString());
    if (!existing.isEmpty())
        return existing;
    const QString dir = AppSettings::instance()->dataPath() + QStringLiteral("/saved");
    QString name = fileNameFromUrl(url);
    if (name.isEmpty() || !name.contains(QLatin1Char('.'))) {
        name = QStringLiteral("saved-%1.md")
                       .arg(QDateTime::currentDateTime().toString(
                               QStringLiteral("yyyyMMdd-HHmmss")));
    }
    return uniqueFilePath(dir, name);
}

QString tempExportPath(const QString &suffix)
{
    return QDir::tempPath() + QStringLiteral("/litemark-export-%1.%2")
            .arg(QDateTime::currentMSecsSinceEpoch())
            .arg(suffix);
}

} // namespace

Document::Document(QObject *parent)
    : QObject(parent)
{
    m_wordCountTimer.setSingleShot(true);
    m_wordCountTimer.setInterval(300);
    connect(&m_wordCountTimer, &QTimer::timeout, this, &Document::stepWordCount);

    // 语言切换后未命名文档的标题 / 路径要重新求值。
    connect(I18n::instance(), &I18n::languageChanged, this, [this] {
        if (m_filePath.isEmpty())
            emit filePathChanged();
    });

    // 外部改动去抖：编辑器保存 / 其他程序一次写多下会连发好几个通知。
    // 400ms 合并一次，再去比对 mtime/size 判断是不是真被外部改了。
    m_extChangeTimer.setSingleShot(true);
    m_extChangeTimer.setInterval(400);
    connect(&m_extChangeTimer, &QTimer::timeout, this, [this] {
        if (m_filePath.isEmpty())
            return;
        const QFileInfo fi(m_filePath);
        // 文件被删 / 改名：mtime 为 0，也算外部改动（用户可能想提示）
        const qint64 mt = fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : 0;
        const qint64 sz = fi.exists() ? fi.size() : -1;
        if (mt == m_knownMtimeMs && sz == m_knownSize)
            return;   // 我们自己保存造成的变化，已 noteOwnWrite 记过
        m_knownMtimeMs = mt;
        m_knownSize = sz;
        if (m_extPending)
            return;   // 已经弹过提示、还没确认，别重复弹
        setExtPending(true);
        emit externallyChanged();
    });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this,
            &Document::handleFileChanged);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
            &Document::handleDirectoryChanged);
    // 异步另存为完成后由执行器带着结果回来，本对象负责更新路径 / 脏标记。
    connect(FileTaskRunner::instance(), &FileTaskRunner::saveAsFinished, this,
            &Document::handleSaveAsFinished);
}

void Document::watchCurrentFile()
{
    // 先摘掉旧的，再按新路径挂上。文件可能还不存在（新建后尚未保存）——
    // 那种情况不挂文件，但挂父目录，等它被创建后再补挂文件。
    const QStringList oldFiles = m_watcher.files();
    if (!oldFiles.isEmpty())
        m_watcher.removePaths(oldFiles);
    const QStringList oldDirs = m_watcher.directories();
    if (!oldDirs.isEmpty())
        m_watcher.removePaths(oldDirs);
    if (m_filePath.isEmpty())
        return;
    if (QFileInfo::exists(m_filePath))
        m_watcher.addPath(m_filePath);
    const QString dir = QFileInfo(m_filePath).absolutePath();
    if (QFileInfo(dir).isDir() && !m_watcher.directories().contains(dir))
        m_watcher.addPath(dir);
    noteOwnWrite();
}

void Document::noteOwnWrite()
{
    const QFileInfo fi(m_filePath);
    m_knownMtimeMs = fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : 0;
    m_knownSize = fi.exists() ? fi.size() : -1;
}

void Document::setExtPending(bool v)
{
    if (m_extPending == v)
        return;
    m_extPending = v;
    emit externalChangePendingChanged();
}

void Document::dismissExternalChange()
{
    // 「保留当前内容」：只把待确认标记放掉，不碰正文。
    // m_knownMtimeMs/m_knownSize 保持为刚才那次外部改动的盘上状态 ——
    // 文件之后再次被外部改动，mtime/size 又会对不上，照样能再弹提示。
    setExtPending(false);
}

void Document::handleFileChanged(const QString &path)
{
    if (path != m_filePath)
        return;
    // 某些编辑器 / 保存方式是"删旧文件再写新文件"：路径会从监视列表里掉出去，
    // 重新加回来；此刻文件可能还不存在，等目录事件到了再补挂。
    if (!m_watcher.files().contains(m_filePath) && QFileInfo::exists(m_filePath))
        m_watcher.addPath(m_filePath);
    m_extChangeTimer.start();
}

void Document::handleDirectoryChanged(const QString &dir)
{
    if (m_filePath.isEmpty() || dir != QFileInfo(m_filePath).absolutePath())
        return;
    // 文件被删除后重建 / 原子替换：fileChanged 可能只在删除那一拍来过（那时文件
    // 还不存在，加不回监视列表）。父目录事件到了再补挂，否则之后永远收不到改动。
    // 文件真的被删了也要启动去抖比对，让外部删除同样能提示用户。
    if (QFileInfo::exists(m_filePath) && !m_watcher.files().contains(m_filePath))
        m_watcher.addPath(m_filePath);
    m_extChangeTimer.start();
}

bool Document::reload()
{
    if (m_filePath.isEmpty())
        return false;
    // SAF 关联文档：磁盘外部改动发生在 content:// 源文件上，本地副本只是缓存。
    // 重新加载时从源 URI 读最新内容，但 m_filePath 保持本地工作副本路径不变。
    if (!m_saveTargetUri.isEmpty()) {
        const DecodedText decoded = decodeFile(m_saveTargetUri);
        if (!decoded.ok) {
            // 读失败也要把"待确认"放掉：否则之后外部再改永远不会再弹提示。
            setExtPending(false);
            emit saveFailed(I18n::translate(QStringLiteral("重新加载失败：%1"))
                                    .arg(decoded.error.isEmpty() ? I18n::translate(QStringLiteral("读取失败"))
                                                                 : decoded.error));
            return false;
        }
        applyDecodedText(decoded);
        if (!m_filePath.isEmpty()) {
            QString cacheErr;
            writeTo(m_filePath, &cacheErr); // 同步本地保底副本；缓存写失败不阻塞内存内容更新
        }
        noteOwnWrite();
        setExtPending(false);
        return true;
    }
    const QString path = m_filePath;
    QString error;
    if (!load(path, &error)) {
        // 同上：读失败放掉待确认（文件恢复可读后外部再改还能再提示），
        // 但不能清 modified —— 用户未保存的修改还在内存里。
        setExtPending(false);
        emit saveFailed(I18n::translate(QStringLiteral("重新加载失败：%1"))
                                .arg(error.isEmpty() ? I18n::translate(QStringLiteral("无法读取文件")) : error));
        return false;
    }
    // load() 已经刷新 mtime / 内容 / modified=false；清掉待确认标记，
    // 之后的外部改动才能再弹提示。
    setExtPending(false);
    return true;
}

QString Document::fileName() const
{
    return m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).fileName();
}

QString Document::folderPath() const
{
    return m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).absolutePath();
}

QString Document::title() const
{
    if (m_filePath.isEmpty())
        return I18n::translate(QStringLiteral("未命名"));
    return QFileInfo(m_filePath).fileName();
}

QUrl Document::baseUrl() const
{
    if (m_filePath.isEmpty())
        return {};
    return QUrl::fromLocalFile(QFileInfo(m_filePath).absolutePath() + QLatin1Char('/'));
}

void Document::setText(const QString &v)
{
    if (m_text == v)
        return;
    m_text = v;
    ++m_textRevision;
    emit textChanged();
    invalidateWordCount();
    if (!m_suppressDirty)
        setModified(true);
}

void Document::setModified(bool v)
{
    if (m_modified == v)
        return;
    m_modified = v;
    emit modifiedChanged();
}

void Document::setFilePathInternal(const QString &path)
{
    if (m_filePath == path)
        return;
    m_filePath = path;
    emit filePathChanged();
}

void Document::setSaveTargetUri(const QString &uri)
{
    const QString trimmed = uri.trimmed();
    const QString clean = trimmed.startsWith(QStringLiteral("content://"), Qt::CaseInsensitive)
            ? trimmed : QString();
    if (m_saveTargetUri == clean)
        return;
    m_saveTargetUri = clean;
    emit saveTargetUriChanged();
}

void Document::applyDecodedText(const DecodedText &decoded)
{
    m_lineEnding = detectLineEnding(decoded.text);
    m_suppressDirty = true;
    m_text = normalizeNewlines(decoded.text);
    m_suppressDirty = false;
    ++m_textRevision;
    emit textChanged();
    invalidateWordCount();

    m_modified = false;
    emit modifiedChanged();
    m_encoding = decoded.encoding;
    m_bom = decoded.bom;
    emit encodingChanged();
}

bool Document::load(const QString &path, QString *error)
{
    // 计时：读盘 + 解码 + 换行归一化。大文件打开慢的时候，
    // 要能把这段和"整篇重扫行/块"（模型的 lastParseMs）分开看。
    QElapsedTimer timer;
    timer.start();
    // m_filePath 始终是本地真实路径；content:// 仅放在 saveTargetUri 中用于写回/重载源。
    const bool isContent = isContentUrl(QUrl(path));
    const QString srcPath = isContent ? path : QFileInfo(path).absoluteFilePath();
    const DecodedText decoded = decodeFile(srcPath);
    if (!decoded.ok) {
        if (error)
            *error = decoded.error.isEmpty() ? I18n::translate(QStringLiteral("无法读取文件")) : decoded.error;
        return false;
    }

    applyDecodedText(decoded);
    QString absolute = srcPath;
    if (isContent) {
        // 若直接把 content:// 塞进 m_filePath，下次 save() 会拿 QSaveFile 写 URI 失败，
        // QFileSystemWatcher 也会去监听不存在的盘符目录。统一落到本地工作副本。
        absolute = QFileInfo(contentWorkingPath(QUrl(path))).absoluteFilePath();
        QString writeErr;
        if (!writeTo(absolute, &writeErr)) {
            if (error)
                *error = writeErr.isEmpty() ? I18n::translate(QStringLiteral("无法写入本地副本")) : writeErr;
            return false;
        }
        setSavedTargetForLocalPath(absolute, path);
    }
    setFilePathInternal(absolute);
    // 本地路径若已有 SAF 映射，恢复目标 URI；普通本地文件会得到空串（同时清掉旧映射）。
    setSaveTargetUri(isContent ? path : savedTargetForLocalPath(absolute));
    setExtPending(false);
    watchCurrentFile();
    m_lastLoadMs = timer.elapsed();
    m_lastLoadAtMs = QDateTime::currentMSecsSinceEpoch();
    emit lastLoadMsChanged();
    return true;
}

bool Document::writeTo(const QString &path, QString *error)
{
    QFileInfo fi(path);
    if (!fi.absoluteDir().exists()) {
        if (error)
            *error = I18n::translate(QStringLiteral("目录不存在：%1")).arg(fi.absolutePath());
        return false;
    }
    QString err;
    if (!encodeFile(path, restoreNewlines(m_text, m_lineEnding), m_bom, &err)) {
        if (error)
            *error = err;
        return false;
    }
    m_encoding = m_bom ? QStringLiteral("UTF-8 BOM") : QStringLiteral("UTF-8");
    emit encodingChanged();
    return true;
}

bool Document::save()
{
    if (m_filePath.isEmpty()) {
        emit saveFailed(I18n::translate(QStringLiteral("尚未指定文件名")));
        return false;
    }
    QString error;
    if (!writeTo(m_filePath, &error)) {
        emit saveFailed(error);
        return false;
    }
    // 自己写的：记下新 mtime/size，避免被监视器当成外部改动弹提示
    noteOwnWrite();
    // SAF 关联目标：本地副本已经原子写好（内容有安全副本），继续写回源/目标 URI。
    // 任一步失败都不能清脏标记、不能发 saved()，让调用方明确知道原文件尚未写入。
    if (!m_saveTargetUri.isEmpty()) {
        QString targetErr;
        if (!copyFileToUrl(m_filePath, m_saveTargetUri, &targetErr)) {
            emit saveFailed(I18n::translate(QStringLiteral("已保存到应用内副本（%1），但写回原文件失败：%2"))
                                    .arg(m_filePath, targetErr));
            return false;
        }
    }
    setModified(false);
    emit saved();
    return true;
}

bool Document::saveAs(const QUrl &url)
{
    const bool content = isContentUrl(url);
    QString path = content ? contentWorkingPath(url) : url.toLocalFile();
    if (path.isEmpty()) {
        emit saveFailed(I18n::translate(QStringLiteral("无效的文件路径")));
        return false;
    }
    if (!content && QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".md");
    path = QFileInfo(path).absoluteFilePath();
    QString error;
    if (!writeTo(path, &error)) {
        emit saveFailed(error);
        return false;
    }
    // SAF 目标：本地副本已写好，再整份拷到用户选的位置。
    if (content && !copyFileToUrl(path, url.toString(), &error)) {
        if (samePath(path, m_filePath))
            noteOwnWrite();
        emit saveFailed(I18n::translate(QStringLiteral("已保存到应用内副本（%1），但写入所选位置失败：%2"))
                                .arg(path, error));
        return false;
    }
    setFilePathInternal(path);
    // 持久化 SAF 双向映射：下次打开同一 URI 复用此副本，Ctrl+S 直接写回该 URI。
    // 若另存为普通本地文件，则清除旧的 SAF 映射。
    setSavedTargetForLocalPath(path, content ? url.toString() : QString());
    setSaveTargetUri(content ? savedTargetForLocalPath(path) : QString());
    // 另存为：路径变了，监视对象跟着换；记下新状态，别把自己的写入当外部改动
    watchCurrentFile();
    setModified(false);
    emit saved();
    return true;
}

void Document::saveAsAsync(const QUrl &url)
{
    if (FileTaskRunner::instance()->running())
        return;
    const bool content = isContentUrl(url);
    QString path = content ? contentWorkingPath(url) : url.toLocalFile();
    if (path.isEmpty()) {
        m_pendingSaveAsTargetUrl.clear();
        emit saveFailed(I18n::translate(QStringLiteral("无效的文件路径")));
        return;
    }
    if (!content && QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".md");

    m_pendingSaveAsTargetUrl = content ? QUrl(url).toString() : QString();
    FileTaskRequest req;
    req.kind = 0;   // SaveAs
    // content:// 写应用内工作副本，完成时由工作线程再拷到用户选的位置；
    // 文档路径仍然用这个本地副本，持久 SAF 目标在成功回调里写入 m_saveTargetUri。
    req.path = QFileInfo(path).absoluteFilePath();
    if (content)
        req.copyToUrl = url.toString();
    req.text = m_text;
    req.lineEnding = m_lineEnding;
    req.bom = m_bom;
    req.startRevision = m_textRevision;
    FileTaskRunner::instance()->run(req, this);
}

void Document::handleSaveAsFinished(bool ok, bool canceled, Document *doc,
                                    const QString &path, qint64 startRevision,
                                    const QString &error)
{
    Q_UNUSED(error);
    if (doc != this)
        return;
    const QString pendingTarget = m_pendingSaveAsTargetUrl;
    m_pendingSaveAsTargetUrl.clear();
    if (canceled || !ok)
        return;
    m_encoding = m_bom ? QStringLiteral("UTF-8 BOM") : QStringLiteral("UTF-8");
    emit encodingChanged();
    const QString absPath = QFileInfo(path).absoluteFilePath();
    setFilePathInternal(absPath);
    setSavedTargetForLocalPath(absPath, pendingTarget);
    setSaveTargetUri(savedTargetForLocalPath(absPath));
    // 另存为：路径变了，监视对象跟着换；记下新状态，别把自己的写入当外部改动
    watchCurrentFile();
    // 保存期间用户又改了正文（理论上弹窗挡着，但别赌）：别把新的改动标成已保存。
    if (m_textRevision == startRevision)
        setModified(false);
    emit saved();
}

void Document::exportPdfAsync(const QUrl &url)
{
    if (FileTaskRunner::instance()->running())
        return;
    const bool content = isContentUrl(url);
    const QString path = content ? tempExportPath(QStringLiteral("pdf")) : url.toLocalFile();
    if (path.isEmpty())
        return;

    FileTaskRequest req;
    req.kind = 1;   // ExportPdf
    req.path = path;
    if (content) {
        req.copyToUrl = url.toString();
        req.removeLocalAfterCopy = true;
    }
    req.text = m_text;
    req.baseUrl = baseUrl();
    req.title = title();
    // 主题只能在主线程读设置，快照好再交给工作线程。
    req.theme = MarkdownRenderer::themeFromSettings(false, false);
    // PDF 走子进程：导入字体不会进系统字体库，子进程要重新注册一遍。
    // 只带当前选中的那个导入字体文件——没选中的不占内存，也不需要导出。
    req.fontFiles = AppSettings::instance()->activeImportedFontFiles();
    FileTaskRunner::instance()->run(req, this);
}

void Document::exportDocxAsync(const QUrl &url)
{
    if (FileTaskRunner::instance()->running())
        return;
    const bool content = isContentUrl(url);
    const QString path = content ? tempExportPath(QStringLiteral("docx")) : url.toLocalFile();
    if (path.isEmpty())
        return;

    FileTaskRequest req;
    req.kind = 2;   // ExportDocx
    req.path = path;
    if (content) {
        req.copyToUrl = url.toString();
        req.removeLocalAfterCopy = true;
    }
    req.text = m_text;
    req.baseUrl = baseUrl();
    req.title = title();
    // Word 文档用浅色打印主题（白纸黑字），与 PDF 导出一致。
    req.theme = MarkdownRenderer::themeFromSettings(false, false);
    FileTaskRunner::instance()->run(req, this);
}

bool Document::exportPdf(const QUrl &url)
{
    const QString path = url.toLocalFile();
    if (path.isEmpty())
        return false;

    // PDF：打印稿的纸永远是白的，按浅色主题导出；
    // 界面上的深色纸面没法在纸上还原（QTextDocument 也不支持整页底色）。
    const RenderTheme theme = MarkdownRenderer::themeFromSettings(false, false);
    QTextDocument doc;
    doc.setDocumentMargin(18);
    // theme.bodySize 是 CSS 像素（96 dpi），QFont 的第二个参数是磅值，
    // 直接用会把 15px 当成 15pt。
    QFont bodyFont(theme.bodyFamily);
    bodyFont.setPixelSize(theme.bodySize);
    doc.setDefaultFont(bodyFont);
    QTemporaryDir mermaidDir;
    QString prepared = MermaidExport::replaceBlocksWithImages(
            m_text, theme, mermaidDir.path(), 640.0, 2.5);
    QStringList tocTitles;
    prepared = TocExport::prepareMarkdown(prepared, &tocTitles);
    const QVector<TocExport::Heading> headings = TocExport::collectHeadings(prepared);
    QString html = MarkdownRenderer::toHtml(prepared, theme, baseUrl());
    html = TocExport::injectIntoHtml(html, theme, headings, tocTitles);
    doc.setHtml(html);

    // 先写临时文件再原子替换，写失败时不会留下半个 PDF，也能如实返回错误。
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    {
        QPdfWriter writer(&f);
        writer.setPageSize(QPageSize(QPageSize::A4));
        writer.setResolution(150);
        writer.setPageMargins(QMarginsF(16, 16, 16, 16), QPageLayout::Millimeter);
        writer.setTitle(title());
        // QTextDocument::print() 会把文档坐标按 logicalDpi/96 放大后再缩回页面，
        // 页面尺寸必须也用 96 dpi 的坐标给，否则 150 dpi 下字号会被压成 0.64 倍。
        const qreal dpiScale = writer.logicalDpiX() / 96.0;
        doc.setPageSize(QSizeF(writer.width(), writer.height()) / dpiScale);
        doc.print(&writer);
    }
    return f.commit();
}

bool Document::exportDocx(const QUrl &url)
{
    const QString path = url.toLocalFile();
    if (path.isEmpty())
        return false;
    const RenderTheme theme = MarkdownRenderer::themeFromSettings(false, false);
    QTemporaryDir mermaidDir;
    QString error;
    return DocxWriter::writeFromMarkdown(m_text, theme, baseUrl(), mermaidDir.path(), path,
                                         &error);
}

bool Document::exportHtml(const QUrl &url)
{
    const QString path = url.toLocalFile();
    if (path.isEmpty())
        return false;
    // HTML：跟着界面的明暗与纸面走，导出的页面和预览长得一样。
    const RenderTheme theme = MarkdownRenderer::themeFromSettings(
                AppSettings::instance()->effectiveDark());
    const QString html = MarkdownRenderer::toStandaloneHtml(m_text, theme, baseUrl(), true,
                                                            title());

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    QTextStream stream(&f);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    stream.setEncoding(QStringConverter::Utf8);
#else
    stream.setCodec("UTF-8");
#endif
    stream << html;
    // QTextStream 有内部缓冲，不 flush 就直接 commit 会丢掉尾部内容。
    stream.flush();
    return f.commit();
}

QString Document::displayPath() const
{
    return m_filePath.isEmpty() ? I18n::translate(QStringLiteral("未命名")) : m_filePath;
}

void Document::invalidateWordCount()
{
    m_wordCountDirty = true;
    // 重新扫：分片游标归零，之前没扫完的进度作废。
    m_wcScanning = false;
    m_wcPos = 0;
    m_wcWords = 0;
    m_wcInWord = false;
    // 防抖间隔要**显式写回**：分片续扫用的是 start(0)，而 start(int) 会把
    // 定时器自身的 interval 改掉；这里只 start() 的话，下一次编辑就变成
    // 0ms 立即扫，防抖形同虚设。
    m_wordCountTimer.start(300);
}

void Document::resetWordCountScan()
{
    m_wcScanning = false;
    m_wcPos = 0;
    m_wcWords = 0;
    m_wcInWord = false;
}

// 分片统计：每次最多占用 8ms，扫不完就排下一轮。
// 为什么要分片：状态栏的 `doc.wordCount` 绑定在**首帧之前**就会求值，
// 一次扫完 2.6 亿字符要 370ms，全算在"打开到看见内容"里（500MB 实测）。
// 按**时间**切而不是按固定字符数切：固定 64K 一片，1GB 文档要排 4000 多轮
// 0ms 定时器，事件循环被它塞满；按 8ms 一片，1GB 大约 50 轮扫完，期间
// 界面照常响应。
void Document::stepWordCount()
{
    if (!m_wordCountDirty)
        return;
    const int n = int(m_text.size());
    if (!m_wcScanning) {
        m_wcScanning = true;
        m_wcPos = 0;
        m_wcWords = 0;
        m_wcInWord = false;
    }
    QElapsedTimer slice;
    slice.start();
    int words = m_wcWords;
    bool inWord = m_wcInWord;
    int i = m_wcPos;
    while (i < n) {
        // 每 16K 字符看一次表，避免每字符调一次 elapsed()
        const int stop = qMin(n, i + 16384);
        for (; i < stop; ++i) {
            const QChar c = m_text.at(i);
            if (isCjk(c)) {
                ++words;
                inWord = false;
            } else if (c.isLetterOrNumber() || c == QLatin1Char('_')
                       || c == QLatin1Char('\'')) {
                if (!inWord) {
                    ++words;
                    inWord = true;
                }
            } else {
                inWord = false;
            }
        }
        if (slice.elapsed() >= 8)
            break;
    }
    m_wcWords = words;
    m_wcInWord = inWord;
    m_wcPos = i;
    if (m_wcPos >= n) {
        m_wordCount = m_wcWords;
        m_wordCountDirty = false;
        resetWordCountScan();
        emit wordCountChanged();
        return;
    }
    // 还没扫完：下一轮事件循环接着扫，不阻塞输入。
    m_wordCountTimer.start(0);
}

int Document::computeWordCount() const
{
    int words = 0;
    bool inWord = false;
    for (const QChar c : m_text) {
        if (isCjk(c)) {
            ++words;
            inWord = false;
        } else if (c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('\'')) {
            if (!inWord) {
                ++words;
                inWord = true;
            }
        } else {
            inWord = false;
        }
    }
    return words;
}

int Document::wordCount() const
{
    if (!m_wordCountDirty)
        return m_wordCount;
    // 小文档（< 200 万字符，同步扫一次约 3ms）直接算，显示不用等那 300ms 防抖；
    // 大文档返回上一次的值，分片扫描扫完后发 wordCountChanged 刷新绑定。
    // 注意不能在这里对大文档全量扫：这个 getter 是首帧前的绑定求值。
    if (m_text.size() < 2000000) {
        m_wordCount = computeWordCount();
        m_wordCountDirty = false;
        return m_wordCount;
    }
    return m_wordCount;
}

} // namespace LiteMark
