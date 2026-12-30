#include "FileTaskRunner.h"

#include "Document.h"
#include "app/I18n.h"
#include "DocxWriter.h"
#include "FileUtils.h"
#include "PdfMerger.h"
#include "md/MermaidExport.h"
#include "md/TocExport.h"

#include <QCoreApplication>
#include <QAbstractTextDocumentLayout>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QQmlEngine>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QThread>

#include <cstdio>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <psapi.h>
#endif

namespace LiteMark {

namespace {

enum TaskKind {
    TaskSaveAs = 0,
    TaskExportPdf = 1,
    TaskExportDocx = 2,
};

// 分块按"字符"而不是字节：QString → UTF-8 最多 3 字节/字符，1M 字符一块
// 最多 3MB，编码 + 写盘在毫秒级，进度粒度也够细。
constexpr qsizetype kChunkChars = 1 << 20;

// 进度回传至少间隔 40ms：再密就被主线程当成刷屏，QML 绑定也受不了。
constexpr int kProgressIntervalMs = 40;

QString kindTitle(int kind)
{
    switch (kind) {
    case TaskSaveAs:
        return I18n::translate(QStringLiteral("正在另存为…"));
    case TaskExportPdf:
        return I18n::translate(QStringLiteral("正在导出 PDF…"));
    case TaskExportDocx:
        return I18n::translate(QStringLiteral("正在导出 Word…"));
    default:
        return I18n::translate(QStringLiteral("正在导出…"));
    }
}

QString kindStage(int kind)
{
    switch (kind) {
    case TaskSaveAs:
        return I18n::translate(QStringLiteral("正在写入…"));
    case TaskExportPdf:
        return I18n::translate(QStringLiteral("正在渲染…"));
    case TaskExportDocx:
        return I18n::translate(QStringLiteral("正在生成 Word 文档…"));
    default:
        return I18n::translate(QStringLiteral("正在写入…"));
    }
}

bool checkTargetDir(const QString &path, QString *error)
{
    const QFileInfo fi(path);
    if (!fi.absoluteDir().exists()) {
        *error = I18n::translate(QStringLiteral("目录不存在：%1")).arg(fi.absolutePath());
        return false;
    }
    return true;
}

// 把 text 按原换行风格分块写成 UTF-8。QSaveFile 保证中途取消 / 失败时
// 原文件不被破坏；取消或失败都 cancelWriting()，不留半截文件。
// progress 只会收到 0~1 的真实进度（按已处理字符计）。
bool writeTextChunked(const QString &path, const QString &text, const QString &lineEnding,
                      bool bom, const std::atomic_bool &cancelled,
                      const std::function<void(qreal)> &progress,
                      QString *error, bool *wasCanceled)
{
    if (!checkTargetDir(path, error))
        return false;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *error = f.errorString();
        return false;
    }
    if (bom && f.write("\xEF\xBB\xBF", 3) != 3) {
        *error = f.errorString();
        f.cancelWriting();
        return false;
    }

    const qsizetype total = text.size();
    if (total <= 0) {
        progress(1.0);
        if (!f.commit()) {
            *error = f.errorString();
            return false;
        }
        return true;
    }

    const bool restoreEol = lineEnding != QLatin1String("\n") && !lineEnding.isEmpty();
    QElapsedTimer clock;
    clock.start();
    qsizetype pos = 0;
    while (pos < total) {
        if (cancelled.load(std::memory_order_relaxed)) {
            f.cancelWriting();
            *wasCanceled = true;
            return false;
        }
        qsizetype end = qMin(total, pos + kChunkChars);
        // 不把代理对拆到两个块里：孤立的高位代理会被编码成替换字符。
        if (end < total && text.at(end - 1).isHighSurrogate())
            --end;
        QString part = text.mid(pos, end - pos);
        if (restoreEol)
            part.replace(QLatin1Char('\n'), lineEnding);
        const QByteArray bytes = part.toUtf8();
        if (f.write(bytes) != bytes.size()) {
            *error = f.errorString();
            f.cancelWriting();
            return false;
        }
        pos = end;
        if (clock.elapsed() >= kProgressIntervalMs) {
            progress(qreal(pos) / qreal(total));
            clock.restart();
        }
    }

    progress(1.0);
    if (cancelled.load(std::memory_order_relaxed)) {
        f.cancelWriting();
        *wasCanceled = true;
        return false;
    }
    if (!f.commit()) {
        *error = f.errorString();
        return false;
    }
    return true;
}

// RenderTheme ⇄ JSON：PDF 交给子进程渲染，主题只能在主线程从设置里读，
// 所以要随任务一起传过去。颜色用 HexArgb（带 alpha）；无效色（pageBg
// 允许为空）存空串，恢复时还原成无效 QColor。
QJsonObject themeToJson(const RenderTheme &t)
{
    auto color = [](const QColor &c) {
        return c.isValid() ? c.name(QColor::HexArgb) : QString();
    };
    QJsonObject o;
    o.insert(QStringLiteral("dark"), t.dark);
    o.insert(QStringLiteral("text"), color(t.text));
    o.insert(QStringLiteral("muted"), color(t.muted));
    o.insert(QStringLiteral("link"), color(t.link));
    o.insert(QStringLiteral("codeBg"), color(t.codeBg));
    o.insert(QStringLiteral("codeText"), color(t.codeText));
    o.insert(QStringLiteral("quoteText"), color(t.quoteText));
    o.insert(QStringLiteral("border"), color(t.border));
    o.insert(QStringLiteral("tableHeaderBg"), color(t.tableHeaderBg));
    o.insert(QStringLiteral("tableRowAlt"), color(t.tableRowAlt));
    o.insert(QStringLiteral("pageBg"), color(t.pageBg));
    o.insert(QStringLiteral("inlineCodeBg"), color(t.inlineCodeBg));
    o.insert(QStringLiteral("inlineCodeText"), color(t.inlineCodeText));
    o.insert(QStringLiteral("quoteBg"), color(t.quoteBg));
    o.insert(QStringLiteral("quoteBar"), color(t.quoteBar));
    o.insert(QStringLiteral("selection"), color(t.selection));
    o.insert(QStringLiteral("kw"), color(t.kw));
    o.insert(QStringLiteral("string"), color(t.string));
    o.insert(QStringLiteral("comment"), color(t.comment));
    o.insert(QStringLiteral("number"), color(t.number));
    o.insert(QStringLiteral("type"), color(t.type));
    o.insert(QStringLiteral("literal"), color(t.literal));
    o.insert(QStringLiteral("preproc"), color(t.preproc));
    o.insert(QStringLiteral("bodyFamily"), t.bodyFamily);
    o.insert(QStringLiteral("bodySize"), t.bodySize);
    o.insert(QStringLiteral("monoFamily"), t.monoFamily);
    o.insert(QStringLiteral("codeSize"), t.codeSize);
    return o;
}

RenderTheme themeFromJson(const QJsonObject &o)
{
    // 颜色只在 JSON 里显式给出时才覆盖：手工调用 --docx-export/--pdf-export 的
    // job.json 常常只带少量字段，缺省时用浅色主题，避免出现无效色（被写成 000000）。
    const bool dark = o.value(QStringLiteral("dark")).toBool();
    RenderTheme t = dark ? MarkdownRenderer::darkTheme() : MarkdownRenderer::lightTheme();
    auto color = [&o](const char *key, const QColor &fallback) {
        const QString s = o.value(QLatin1String(key)).toString();
        const QColor c(s);
        return (!s.isEmpty() && c.isValid()) ? c : fallback;
    };
    t.dark = dark;
    t.text = color("text", t.text);
    t.muted = color("muted", t.muted);
    t.link = color("link", t.link);
    t.codeBg = color("codeBg", t.codeBg);
    t.codeText = color("codeText", t.codeText);
    t.quoteText = color("quoteText", t.quoteText);
    t.border = color("border", t.border);
    t.tableHeaderBg = color("tableHeaderBg", t.tableHeaderBg);
    t.tableRowAlt = color("tableRowAlt", t.tableRowAlt);
    t.pageBg = color("pageBg", t.pageBg);
    t.inlineCodeBg = color("inlineCodeBg", t.inlineCodeBg);
    t.inlineCodeText = color("inlineCodeText", t.inlineCodeText);
    t.quoteBg = color("quoteBg", t.quoteBg);
    t.quoteBar = color("quoteBar", t.quoteBar);
    t.selection = color("selection", t.selection);
    t.kw = color("kw", t.kw);
    t.string = color("string", t.string);
    t.comment = color("comment", t.comment);
    t.number = color("number", t.number);
    t.type = color("type", t.type);
    t.literal = color("literal", t.literal);
    t.preproc = color("preproc", t.preproc);
    t.bodyFamily = o.value(QStringLiteral("bodyFamily")).toString(t.bodyFamily);
    const int bodySize = o.value(QStringLiteral("bodySize")).toInt(t.bodySize);
    if (bodySize > 0)
        t.bodySize = bodySize;
    t.monoFamily = o.value(QStringLiteral("monoFamily")).toString(t.monoFamily);
    const int codeSize = o.value(QStringLiteral("codeSize")).toInt(t.codeSize);
    if (codeSize > 0)
        t.codeSize = codeSize;
    return t;
}

// 导出任务的临时目录统一用带前缀的模板：取消 / 失败由 QTemporaryDir 析构
// 整目录删除；进程被强杀时留下的残片，下次启动按前缀 + 时长兜底清理。
QString exportTempTemplate()
{
    return QDir::tempPath() + QStringLiteral("/LiteMark-XXXXXX");
}

} // namespace

void FileTaskRunner::cleanupStaleTempDirs()
{
    QDir dir(QDir::tempPath());
    const QDateTime cutoff = QDateTime::currentDateTime().addDays(-1);
    const QStringList names = dir.entryList({ QStringLiteral("LiteMark-*") },
                                            QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : names) {
        const QString path = dir.filePath(name);
        if (QFileInfo(path).lastModified() > cutoff)
            continue;   // 可能还有另一个实例在跑导出，别动新目录
        QDir(path).removeRecursively();
    }
}

namespace {

bool writeUtf8File(const QString &path, const QString &text, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *error = f.errorString();
        return false;
    }
    const QByteArray bytes = text.toUtf8();
    if (f.write(bytes) != bytes.size()) {
        *error = f.errorString();
        return false;
    }
    return true;
}

// 把子进程产出的 PDF 从任务临时目录拷回目标路径：QSaveFile 原子替换，
// 取消 / 失败都不动目标文件。按 1MB 块拷贝，块间检查取消。
bool copyFileChunked(const QString &srcPath, const QString &dstPath,
                     const std::atomic_bool &cancelled,
                     const std::function<void(qreal)> &progress,
                     QString *error, bool *wasCanceled)
{
    if (!checkTargetDir(dstPath, error))
        return false;
    QFile src(srcPath);
    if (!src.open(QIODevice::ReadOnly)) {
        *error = src.errorString();
        return false;
    }
    QSaveFile dst(dstPath);
    if (!dst.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *error = dst.errorString();
        return false;
    }
    const qint64 total = src.size();
    constexpr qint64 kBlock = 1 << 20;
    qint64 done = 0;
    QElapsedTimer clock;
    clock.start();
    while (done < total) {
        if (cancelled.load(std::memory_order_relaxed)) {
            dst.cancelWriting();
            *wasCanceled = true;
            return false;
        }
        const QByteArray block = src.read(qMin(kBlock, total - done));
        if (block.isEmpty()) {
            *error = src.errorString();
            dst.cancelWriting();
            return false;
        }
        if (dst.write(block) != block.size()) {
            *error = dst.errorString();
            dst.cancelWriting();
            return false;
        }
        done += block.size();
        if (clock.elapsed() >= kProgressIntervalMs) {
            progress(qreal(done) / qreal(total));
            clock.restart();
        }
    }
    progress(1.0);
    if (cancelled.load(std::memory_order_relaxed)) {
        dst.cancelWriting();
        *wasCanceled = true;
        return false;
    }
    if (!dst.commit()) {
        *error = dst.errorString();
        return false;
    }
    return true;
}

// 逐行扫描用来判断"这一行是不是围栏代码块的边界"。
struct FenceMark
{
    bool fence = false;   // 是围栏行（``` / ~~~）
    bool close = false;   // 标记之后全是空白 —— 在块内时是收尾行
    QChar ch;
    int len = 0;
};

FenceMark scanFenceMark(const QString &text, int lineBegin, int lineEnd)
{
    FenceMark m;
    int p = lineBegin;
    int spaces = 0;
    while (p < lineEnd && text.at(p) == QLatin1Char(' ') && spaces < 4) {
        ++p;
        ++spaces;
    }
    if (spaces > 3 || p >= lineEnd)
        return m;
    const QChar c = text.at(p);
    if (c != QLatin1Char('`') && c != QLatin1Char('~'))
        return m;
    int q = p;
    while (q < lineEnd && text.at(q) == c)
        ++q;
    const int run = q - p;
    if (run < 3)
        return m;
    bool onlySpace = true;
    for (int r = q; r < lineEnd; ++r) {
        if (text.at(r) != QLatin1Char(' ') && text.at(r) != QLatin1Char('\t')) {
            onlySpace = false;
            break;
        }
    }
    // CommonMark：反引号围栏的信息串里不能含反引号（含了就不是围栏行）。
    if (c == QLatin1Char('`') && !onlySpace) {
        for (int r = q; r < lineEnd; ++r) {
            if (text.at(r) == QLatin1Char('`'))
                return m;
        }
    }
    m.fence = true;
    m.close = onlySpace;
    m.ch = c;
    m.len = run;
    return m;
}

bool lineIsBlank(const QString &text, int lineBegin, int lineEnd)
{
    for (int i = lineBegin; i < lineEnd; ++i) {
        const QChar c = text.at(i);
        if (c != QLatin1Char(' ') && c != QLatin1Char('\t'))
            return false;
    }
    return true;
}

} // namespace

// 把整篇 Markdown 切成适合逐块排版的片段。
// —— 为什么切：整篇喂给一个 QTextDocument，内存随字符数线性暴涨
//    （实测 10MB/540 万字符就要 955MB），500MB 文档要几十 GB，必然换页、
//    几个小时都出不来。切块后单块内存恒定，总量只和块大小有关。
// —— 在哪切：只切"顶层空行"（不在围栏代码块内）。表格里不会有空行，
//    所以表格永远不会被切开；setext 标题的正文行和下划线之间没有空行，
//    也不会被拆散；列表 / 引用块在空行处断开只会多一个段间距，不影响可读。
// —— 极端情况：一整块（比如一个几十 MB 的围栏代码块）超过 hardCap 时，
//    在行边界硬切；围栏里切会给这一块补上收尾栅栏、下一块重新开口，
//    保证每块单独交给 md4c 解析时语义不跑偏。
bool forEachMarkdownExportChunk(const QString &text, int softCap, int hardCap,
                                const std::function<bool(const QString &)> &onChunk)
{
    const int n = int(text.size());
    if (softCap < 64 * 1024)
        softCap = 64 * 1024;
    // hardCap 只兜底病态内容（整篇没有空行 / 单个围栏块巨大）：
    // 4M 字符一块约 700MB 瞬时内存，比 8M 稳，正常文档永远碰不到。
    // 调用方可以显式给一个更小的 hardCap（拆"排版高度撞上限"的超高块时用）。
    if (hardCap < 64 * 1024)
        hardCap = softCap * 4;
    if (n <= softCap)
        return onChunk(text);

    int chunkStart = 0;
    int pendingSplit = -1;   // 上一个顶层空行之后的位置（可用切点）
    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;
    QString fenceOpenLine;   // 开口栅栏原文（硬切后重开用）
    QString nextPrefix;      // 下一块开头要补的开口栅栏
    bool emitted = false;
    bool canceledCb = false;

    auto pushChunk = [&](QString &&piece) {
        emitted = true;
        if (!onChunk(piece)) {
            canceledCb = true;
            return false;
        }
        return true;
    };

    int lineBegin = 0;
    while (lineBegin <= n) {
        int lineEnd = text.indexOf(QLatin1Char('\n'), lineBegin);
        if (lineEnd < 0)
            lineEnd = n;
        const int next = lineEnd < n ? lineEnd + 1 : n;

        const FenceMark fence = scanFenceMark(text, lineBegin, lineEnd);
        if (!inFence && fence.fence) {
            inFence = true;
            fenceChar = fence.ch;
            fenceLen = fence.len;
            fenceOpenLine = text.mid(lineBegin, lineEnd - lineBegin);
        } else if (inFence && fence.fence && fence.close && fence.ch == fenceChar
                   && fence.len >= fenceLen) {
            inFence = false;
        }
        // 空行切点只在围栏外记录；连续空行顺延到最后一个（块尾留着空行没关系，
        // 下一块从内容行开始）。
        if (!inFence && next > lineBegin && next < n
                && lineIsBlank(text, lineBegin, lineEnd)) {
            pendingSplit = next;
        }

        const int size = next - chunkStart;
        if (size >= softCap && pendingSplit > chunkStart && pendingSplit <= next) {
            QString piece = nextPrefix;
            piece += text.mid(chunkStart, pendingSplit - chunkStart);
            nextPrefix.clear();
            chunkStart = pendingSplit;
            pendingSplit = -1;
            if (!pushChunk(std::move(piece)))
                return false;
        } else if (size >= hardCap) {
            QString piece = nextPrefix;
            piece += text.mid(chunkStart, next - chunkStart);
            if (!piece.endsWith(QLatin1Char('\n')))
                piece += QLatin1Char('\n');
            if (inFence) {
                piece += QString(fenceLen, fenceChar);
                piece += QLatin1Char('\n');
                nextPrefix = fenceOpenLine + QLatin1Char('\n');
            } else {
                nextPrefix.clear();
            }
            chunkStart = next;
            pendingSplit = -1;
            if (!pushChunk(std::move(piece)))
                return false;
        }

        if (lineBegin >= n)
            break;
        lineBegin = next;
    }

    if (chunkStart < n || !emitted) {
        QString piece = nextPrefix;
        piece += text.mid(chunkStart);
        // 原文结束时还在围栏里（没有收尾栅栏）：md4c 会把余下内容都当代码，
        // 保持原样即可，不补栅栏。
        if (!pushChunk(std::move(piece)))
            return false;
    }
    Q_UNUSED(canceledCb);
    return true;
}

QVector<QString> splitMarkdownForExport(const QString &text, int softCap, int hardCap)
{
    QVector<QString> chunks;
    forEachMarkdownExportChunk(text, softCap, hardCap, [&chunks](const QString &chunk) {
        chunks.append(chunk);
        return true;
    });
    return chunks;
}

// 找 parts - 1 个切点，把整篇切成几段，每段交给一个子进程独立排版。
// 切点只落在顶层空行上（围栏内不切），和 splitMarkdownForExport 同一个规矩。
// 返回每段的起始偏移（升序，含 0）；找不到足够切点时段数会少于 parts。
QVector<int> exportRangeStarts(const QString &text, int parts)
{
    QVector<int> starts;
    const int n = int(text.size());
    starts.append(0);
    if (parts <= 1 || n <= 0)
        return starts;

    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;
    int nextTarget = 1;
    int lineBegin = 0;
    while (lineBegin <= n && nextTarget < parts) {
        int lineEnd = text.indexOf(QLatin1Char('\n'), lineBegin);
        if (lineEnd < 0)
            lineEnd = n;
        const int next = lineEnd < n ? lineEnd + 1 : n;

        const FenceMark fence = scanFenceMark(text, lineBegin, lineEnd);
        if (!inFence && fence.fence) {
            inFence = true;
            fenceChar = fence.ch;
            fenceLen = fence.len;
        } else if (inFence && fence.fence && fence.close && fence.ch == fenceChar
                   && fence.len >= fenceLen) {
            inFence = false;
        }

        if (!inFence && next > lineBegin && next < n && lineIsBlank(text, lineBegin, lineEnd)) {
            // 越过下一个目标就用这个切点（离目标最近的"空行之后"位置）。
            while (nextTarget < parts && qint64(next) >= qint64(n) * nextTarget / parts) {
                if (next > starts.last())
                    starts.append(next);
                ++nextTarget;
            }
        }

        if (lineBegin >= n)
            break;
        lineBegin = next;
    }
    return starts;
}

// 并行排版的段数。小文档不值得开多个进程（进程启动 + 字体注册 + 合并都有固定开销），
// 大文档按核数开，但每个子进程排版峰值约 250MB（病态内容能到 600MB），
// 所以再按可用物理内存留一档。
int pdfWorkerCount(qint64 chars)
{
    constexpr qint64 kParallelMinChars = 4LL * 1024 * 1024;
    // 实测 30MB 文档：8 段 24.4s、12 段 18.0s、16 段 15.8s —— 12 段以上收益已经很薄
    // （内存带宽 + 超线程），内存却按段数线性涨，所以封顶 12。
    constexpr int kMaxWorkers = 12;
    // 自检用：LITEMARK_PDF_WORKERS=4 强制并行段数（1 = 走单进程路径），
    // 这样小文档也能跑到"合并"那一段。
    bool forcedOk = false;
    const int forced = qEnvironmentVariableIntValue("LITEMARK_PDF_WORKERS", &forcedOk);
    if (forcedOk && forced >= 1)
        return forced;
    if (chars < kParallelMinChars)
        return 1;
    int n = qBound(1, QThread::idealThreadCount() - 1, kMaxWorkers);
#ifdef Q_OS_WIN
    MEMORYSTATUSEX st;
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st)) {
        const qint64 availMB = qint64(st.ullAvailPhys >> 20);
        n = qMin(n, int(qMax<qint64>(1, availMB / 700)));
    }
#endif
    return qMax(1, n);
}

// 子进程入口：读 job.json，自己完成 Markdown → HTML → QTextDocument → PDF。
// 整段排版在独立进程里跑，父进程取消时直接 kill —— 线程里做不到这一点
// （QTextDocument::print 是一整段不可中断的同步调用，只能等它返回）。
// 产物只写临时目录；父进程确认成功后才原子拷回目标路径。
int runPdfExportJob(const QString &jobPath)
{
    QFile jobFile(jobPath);
    if (!jobFile.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "pdf-export: cannot open job file\n");
        return 1;
    }
    const QJsonObject job = QJsonDocument::fromJson(jobFile.readAll()).object();
    jobFile.close();

    QFile textFile(job.value(QStringLiteral("textPath")).toString());
    if (!textFile.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "pdf-export: cannot open text file\n");
        return 2;
    }
    QString text = QString::fromUtf8(textFile.readAll());
    textFile.close();

    // 导入的字体不会进系统字体库，子进程里也要重新注册一遍，
    // 否则主题字体回退成系统默认，导出的 PDF 和预览对不上。
    const QJsonArray fonts = job.value(QStringLiteral("fonts")).toArray();
    for (const QJsonValue &v : fonts)
        QFontDatabase::addApplicationFont(v.toString());

    const RenderTheme theme = themeFromJson(job.value(QStringLiteral("theme")).toObject());
    const QUrl baseUrl(job.value(QStringLiteral("baseUrl")).toString());

    // Mermaid 围栏 → PNG 图片（存到本任务的临时目录，随任务清理）。
    // 放在分块之前做：代码围栏不会被分块逻辑拆散，整张图只渲染一次。
    text = MermaidExport::replaceBlocksWithImages(
            text, theme, QFileInfo(jobPath).absolutePath(), 640.0, 2.5);
    // 目录（@[TOC]）：占位替换成哨兵，标题列表从整篇收集，后续按块注入锚点。
    QStringList tocTitles;
    text = TocExport::prepareMarkdown(text, &tocTitles);
    const QVector<TocExport::Heading> tocHeadings = TocExport::collectHeadings(text);

    // 分块排版：整篇塞进一个 QTextDocument 时内存随字符数线性暴涨
    // （10MB/540 万字符实测 955MB），500MB 文档要几十 GB，机器必然换页。
    // 切成 ~1M 字符的小块逐块排版、写进同一个 QPdfWriter：
    // 单块内存恒定、进度可按字符数真实上报。块与块之间强制换页 ——
    // 对几百页以上的文档，多出来的分页符可以忽略。
    QVector<QString> chunks = splitMarkdownForExport(text);
    // 原文的每一个字符都已经在 chunks 里了（另有少量补的栅栏行），
    // 早一点释放：500MB 中文文档的 QString 就是 ~1GB。
    text.clear();
    qint64 totalChars = 0;
    for (const QString &chunk : chunks)
        totalChars += chunk.size();
    if (totalChars <= 0)
        totalChars = 1;

    std::fprintf(stdout, "stage:%s\n",
                 I18n::translate(QStringLiteral("正在排版 PDF…")).toUtf8().constData());
    std::fprintf(stdout, "progress:0\n");
    std::fflush(stdout);
    QSaveFile f(job.value(QStringLiteral("outPath")).toString());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        std::fprintf(stderr, "pdf-export: cannot open output: %s\n",
                     f.errorString().toLocal8Bit().constData());
        return 3;
    }
    {
        QPdfWriter writer(&f);
        writer.setPageSize(QPageSize(QPageSize::A4));
        writer.setResolution(150);
        writer.setPageMargins(QMarginsF(16, 16, 16, 16), QPageLayout::Millimeter);
        writer.setTitle(job.value(QStringLiteral("title")).toString());
        // 页面尺寸用 96 dpi 坐标给，绘制时再按 logicalDpi/96 放大 —— 与
        // QTextDocument::print() 两段缩放的净效果一致（150 dpi 下字号不会被压成 0.64 倍）。
        const qreal dpiScaleX = writer.logicalDpiX() / 96.0;
        const qreal dpiScaleY = writer.logicalDpiY() / 96.0;
        const QSizeF pageSize(writer.width() / dpiScaleX, writer.height() / dpiScaleY);
        const QRectF body(QPointF(0, 0), pageSize);

        // 整篇共用**一个** QPainter 会话，逐页手绘（照 QTextDocument::print 的
        // printPage 逻辑）：QPdfPaintEngine 在 painter 结束时才收尾（写 xref +
        // trailer），所以每块各调一次 print() 会把文件追加成多段、末尾 startxref
        // 失效 —— poppler / Edge 会自动修复，PDFgear 直接崩。
        QPainter painter(&writer);
        if (!painter.isActive()) {
            std::fprintf(stderr, "pdf-export: cannot paint on writer\n");
            return 5;
        }
        painter.scale(dpiScaleX, dpiScaleY);

        bool firstPage = true;
        qint64 doneChars = 0;
        int headingCursor = 0;
        // 待排版片段（LIFO）。Qt 的排版高度有饱和上限（实测约 8.39M 逻辑像素
        // ≈ 8400 页 A4），超过后 pageCount() 少报、print() 静默截断整篇尾部
        // （12MB 文档实测丢了最后 3353 节）。分块后每块只有几百页，但病态内容
        // （几十万行单字符）仍可能撞上 —— 排出来超过 kPageGuard 页就拆半重排。
        struct Piece {
            QString text;
            int depth;
        };
        QVector<Piece> work;
        work.reserve(chunks.size());
        for (int i = chunks.size() - 1; i >= 0; --i)
            work.append({chunks.at(i), 0});
        chunks.clear();
        const int kPageGuard = 8000;
        const int kMaxSplitDepth = 6;
        const int kMinSplitChars = 64 * 1024;

        while (!work.isEmpty()) {
            Piece piece = work.takeLast();
            const bool canSplit = piece.depth < kMaxSplitDepth
                    && piece.text.size() > kMinSplitChars;
            // 排版前先按行数粗估：最坏情况每行独占一行，一页约 40 行。
            // 先判一次，免得给一个注定超高的块白做一遍上 GB 的排版。
            const int lineCount = piece.text.count(QLatin1Char('\n')) + 1;
            if (canSplit && lineCount / 40 >= kPageGuard) {
                // 显式给 hardCap = 一半字符数：没有空行的围栏块也保证每次至少减半。
                const QVector<QString> parts = splitMarkdownForExport(
                        piece.text, qMax(kMinSplitChars, piece.text.size() / 4),
                        qMax(kMinSplitChars, piece.text.size() / 2));
                for (int i = parts.size() - 1; i >= 0; --i)
                    work.append({parts.at(i), piece.depth + 1});
                continue;
            }

            QTextDocument doc;
            doc.setDocumentMargin(18);
            QFont bodyFont(theme.bodyFamily);
            bodyFont.setPixelSize(theme.bodySize);
            doc.setDefaultFont(bodyFont);
            int pieceHeadingCount = 0;
            QString html = MarkdownRenderer::toHtml(piece.text, theme, baseUrl);
            html = TocExport::injectIntoHtml(html, theme, tocHeadings, tocTitles,
                                             headingCursor, &pieceHeadingCount);
            doc.setHtml(html);
            doc.setPageSize(pageSize);
            const int pages = doc.pageCount();   // 顺带把整块布局做完
            if (canSplit && pages >= kPageGuard) {
                const QVector<QString> parts = splitMarkdownForExport(
                        piece.text, qMax(kMinSplitChars, piece.text.size() / 4),
                        qMax(kMinSplitChars, piece.text.size() / 2));
                for (int i = parts.size() - 1; i >= 0; --i)
                    work.append({parts.at(i), piece.depth + 1});
                continue;
            }
            if (pages >= kPageGuard) {
                std::fprintf(stderr, "pdf-export: chunk too tall (%d pages), may truncate\n",
                             pages);
            }
            for (int page = 1; page <= pages; ++page) {
                if (!firstPage && !writer.newPage()) {
                    std::fprintf(stderr, "pdf-export: newPage failed\n");
                    return 6;
                }
                firstPage = false;
                painter.save();
                painter.translate(body.left(), body.top() - (page - 1) * body.height());
                const QRectF view(0, (page - 1) * body.height(), body.width(), body.height());
                painter.setClipRect(view);
                QAbstractTextDocumentLayout::PaintContext ctx;
                ctx.clip = view;
                ctx.palette.setColor(QPalette::Text, Qt::black);
                doc.documentLayout()->draw(&painter, ctx);
                painter.restore();
            }
            headingCursor += pieceHeadingCount;
            doneChars += piece.text.size();
            std::fprintf(stdout, "progress:%d\n",
                         qBound(0, int(doneChars * 100 / totalChars), 100));
            std::fflush(stdout);
        }
    }
    if (!f.commit()) {
        std::fprintf(stderr, "pdf-export: commit failed: %s\n",
                     f.errorString().toLocal8Bit().constData());
        return 4;
    }
    // 排查"超大文档导出到底吃多少内存"用：LITEMARK_PDF_DEBUG_MEM=1 时
    // 子进程把工作集 / 峰值回一行。父进程只认 stage:/progress: 前缀，
    // 这行会被当成普通行忽略（成功路径不读 lastLine）。
    if (qEnvironmentVariableIsSet("LITEMARK_PDF_DEBUG_MEM")) {
#ifdef Q_OS_WIN
        PROCESS_MEMORY_COUNTERS pmc{};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
            std::fprintf(stdout, "debug:rss=%lluMB peak=%lluMB\n",
                         static_cast<unsigned long long>(pmc.WorkingSetSize >> 20),
                         static_cast<unsigned long long>(pmc.PeakWorkingSetSize >> 20));
            std::fflush(stdout);
        }
#endif
    }
    return 0;
}

// 隐藏命令行模式 `--docx-export <job.json>`：与 PDF 一样在独立子进程里生成
// Word，取消 = kill 立刻生效；子进程只往任务临时目录写产物，父进程最后原子
// 拷回目标路径，任何时刻取消都不会在用户目录留下半截文件。
int runDocxExportJob(const QString &jobPath)
{
    QFile jobFile(jobPath);
    if (!jobFile.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "docx-export: cannot open job file\n");
        return 1;
    }
    const QJsonObject job = QJsonDocument::fromJson(jobFile.readAll()).object();
    jobFile.close();

    QFile textFile(job.value(QStringLiteral("textPath")).toString());
    if (!textFile.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "docx-export: cannot open text file\n");
        return 2;
    }
    QString text = QString::fromUtf8(textFile.readAll());
    textFile.close();

    const QJsonArray fonts = job.value(QStringLiteral("fonts")).toArray();
    for (const QJsonValue &v : fonts)
        QFontDatabase::addApplicationFont(v.toString());

    const RenderTheme theme = themeFromJson(job.value(QStringLiteral("theme")).toObject());
    const QUrl baseUrl(job.value(QStringLiteral("baseUrl")).toString());
    const QString outPath = job.value(QStringLiteral("outPath")).toString();
    QString mermaidDir = job.value(QStringLiteral("mermaidDir")).toString();
    if (mermaidDir.isEmpty())
        mermaidDir = QFileInfo(jobPath).absolutePath();
    QDir().mkpath(mermaidDir);

    std::fprintf(stdout, "stage:%s\n",
                 I18n::translate(QStringLiteral("正在生成 Word 文档…")).toUtf8().constData());
    std::fprintf(stdout, "progress:0\n");
    std::fflush(stdout);

    auto progress = [](qreal v) {
        std::fprintf(stdout, "progress:%d\n", qBound(0, int(v * 100.0), 100));
        std::fflush(stdout);
    };
    QString err;
    bool canceled = false;
    if (!DocxWriter::writeFromMarkdown(text, theme, baseUrl, mermaidDir, outPath,
                                       &err, progress, nullptr, &canceled)) {
        if (!canceled) {
            std::fprintf(stderr, "docx-export: %s\n",
                         err.isEmpty() ? "failed" : err.toLocal8Bit().constData());
            std::fflush(stderr);
        }
        return canceled ? 5 : 4;
    }
    std::fprintf(stdout, "progress:100\n");
    std::fflush(stdout);
    if (qEnvironmentVariableIsSet("LITEMARK_DOCX_DEBUG_MEM")) {
#ifdef Q_OS_WIN
        PROCESS_MEMORY_COUNTERS pmc{};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
            std::fprintf(stdout, "debug:rss=%lluMB peak=%lluMB\n",
                         static_cast<unsigned long long>(pmc.WorkingSetSize >> 20),
                         static_cast<unsigned long long>(pmc.PeakWorkingSetSize >> 20));
            std::fflush(stdout);
        }
#endif
    }
    return 0;
}

// 专用线程里的执行体：只碰 FileTaskRequest 的值拷贝，结果 / 进度全部
// 通过信号回主线程。取消标志是 std::atomic_bool，随时可打断分块循环。
class FileTaskRunner::Worker : public QObject
{
    Q_OBJECT

public:
    explicit Worker(FileTaskRunner *owner) : m_owner(owner) {}

public slots:
    void doRun(LiteMark::FileTaskRequest request);

signals:
    void taskProgress(qreal value, const QString &stage);
    void taskDone(LiteMark::FileTaskResult result);

private:
    bool cancelled() const { return m_owner->m_cancelled.load(std::memory_order_relaxed); }
    // stage 变化立刻发（-1 = 不确定进度），进度值走限流。
    void reportStage(const QString &stage) { emit taskProgress(-1, stage); }
    void reportProgress(qreal value, bool force = false);

    FileTaskRunner *m_owner = nullptr;
    QElapsedTimer m_clock;
};

void FileTaskRunner::Worker::reportProgress(qreal value, bool force)
{
    if (!force && value < 1.0 && m_clock.isValid()
        && m_clock.elapsed() < kProgressIntervalMs)
        return;
    m_clock.restart();
    emit taskProgress(value, QString());
}

void FileTaskRunner::Worker::doRun(LiteMark::FileTaskRequest request)
{
    m_clock.start();
    LiteMark::FileTaskResult result;
    result.kind = request.kind;
    result.path = request.path;
    result.startRevision = request.startRevision;

    auto progress = [this](qreal v) { reportProgress(v); };

    // SAF 目标：本地文件写成功后整份拷进 content://。失败按任务失败上报
    // （另存为的本地副本还在，不会丢内容，但用户选的位置没写成必须让他知道）。
    // 另存为的 result.path 保持本地工作副本路径：Document 把文档路径指向该本地副本，
    // 同时在成功回调里把 SAF URI 记入 m_saveTargetUri 与 saf-targets.json；之后
    // Ctrl+S 会先写本地副本再写回 m_saveTargetUri。导出任务完成后清理本地临时件。
    auto copyToContentIfNeeded = [&]() {
        if (request.copyToUrl.isEmpty())
            return;
        if (result.ok) {
            QString err;
            if (!copyFileToUrl(request.path, request.copyToUrl, &err)) {
                result.ok = false;
                result.error = I18n::translate(QStringLiteral("写入所选位置失败：%1")).arg(err);
            } else if (request.kind != TaskSaveAs) {
                result.path = request.copyToUrl;
            }
        }
        if (request.removeLocalAfterCopy)
            QFile::remove(request.path);
    };

    if (request.kind == TaskExportDocx) {
        if (!checkTargetDir(request.path, &result.error)) {
            emit taskDone(result);
            return;
        }
#ifdef Q_OS_ANDROID
        // Android 上不能重启自身子进程：退回到工作线程内分块 + 取消标志。
        reportStage(I18n::translate(QStringLiteral("正在生成 Word 文档…")));
        QTemporaryDir mermaidDir(exportTempTemplate());
        if (!mermaidDir.isValid()) {
            result.error = I18n::translate(QStringLiteral("无法创建临时目录"));
            emit taskDone(result);
            return;
        }
        auto docxProgress = [this](qreal v) { reportProgress(v); };
        bool wasCanceled = false;
        if (!DocxWriter::writeFromMarkdown(request.text, request.theme, request.baseUrl,
                                           mermaidDir.path(), request.path, &result.error,
                                           docxProgress, &m_owner->m_cancelled,
                                           &wasCanceled)) {
            if (wasCanceled || cancelled())
                result.canceled = true;
            emit taskDone(result);
            return;
        }
        result.ok = true;
        reportProgress(1.0, true);
        copyToContentIfNeeded();
#else
        // 与 PDF 同一套架构：独立子进程生成（取消 = kill 立刻生效），
        // 子进程先写到任务临时目录，父进程按块原子拷回用户目标路径。
        reportStage(I18n::translate(QStringLiteral("正在准备…")));
        QTemporaryDir jobDir(exportTempTemplate());
        if (!jobDir.isValid()) {
            result.error = I18n::translate(QStringLiteral("无法创建临时目录"));
            emit taskDone(result);
            return;
        }
        const QString textPath = jobDir.filePath(QStringLiteral("input.md"));
        if (!writeUtf8File(textPath, request.text, &result.error)) {
            emit taskDone(result);
            return;
        }
        const QString outPath = jobDir.filePath(QStringLiteral("out.docx"));
        const QString mermaidDir = jobDir.filePath(QStringLiteral("mermaid"));
        QDir().mkpath(mermaidDir);
        QJsonObject job;
        job.insert(QStringLiteral("textPath"), textPath);
        job.insert(QStringLiteral("outPath"), outPath);
        job.insert(QStringLiteral("mermaidDir"), mermaidDir);
        job.insert(QStringLiteral("baseUrl"), request.baseUrl.toString());
        job.insert(QStringLiteral("theme"), themeToJson(request.theme));
        QJsonArray fonts;
        for (const QString &font : request.fontFiles)
            fonts.append(font);
        job.insert(QStringLiteral("fonts"), fonts);
        const QString jobPath = jobDir.filePath(QStringLiteral("docx-job.json"));
        {
            QFile jobFile(jobPath);
            if (!jobFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                result.error = jobFile.errorString();
                emit taskDone(result);
                return;
            }
            jobFile.write(QJsonDocument(job).toJson(QJsonDocument::Compact));
        }
        if (cancelled()) {
            result.canceled = true;
            emit taskDone(result);
            return;
        }

        QProcess proc;
        proc.setProgram(QCoreApplication::applicationFilePath());
        proc.setArguments({QStringLiteral("--docx-export"), jobPath});
        proc.setProcessChannelMode(QProcess::MergedChannels);
        proc.start();
        if (!proc.waitForStarted(5000)) {
            if (proc.state() != QProcess::NotRunning) {
                proc.kill();
                proc.waitForFinished(1000);
            }
            result.error = I18n::translate(QStringLiteral("无法启动导出进程"));
            emit taskDone(result);
            return;
        }

        constexpr qreal kBuildShare = 0.94;
        constexpr qreal kCopyShare = 0.06;
        reportStage(I18n::translate(QStringLiteral("正在生成 Word 文档…")));
        QByteArray output;
        QString lastLine;
        qreal childProgress = 0;
        auto drain = [&]() {
            output += proc.readAllStandardOutput();
            int nl = -1;
            while ((nl = output.indexOf('\n')) >= 0) {
                const QString line = QString::fromUtf8(output.left(nl)).trimmed();
                output.remove(0, nl + 1);
                if (line.startsWith(QStringLiteral("progress:"))) {
                    childProgress = qBound<qreal>(0.0, line.mid(9).toDouble() / 100.0, 1.0);
                } else if (line.startsWith(QStringLiteral("debug:"))) {
                    std::fprintf(stderr, "%s\n", qPrintable(line));
                } else if (!line.isEmpty() && !line.startsWith(QStringLiteral("stage:"))) {
                    lastLine = line;
                }
            }
        };
        bool killed = false;
        while (proc.state() != QProcess::NotRunning) {
            proc.waitForFinished(50);
            drain();
            reportProgress(kBuildShare * childProgress, true);
            if (cancelled()) {
                proc.kill();
                proc.waitForFinished(3000);
                drain();
                killed = true;
                break;
            }
        }
        if (killed || cancelled()) {
            result.canceled = true;
            emit taskDone(result);
            return;
        }
        drain();
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            result.error = lastLine.isEmpty()
                    ? I18n::translate(QStringLiteral("导出进程失败（退出码 %1）")).arg(proc.exitCode())
                    : I18n::translate(QStringLiteral("导出失败：%1")).arg(lastLine);
            emit taskDone(result);
            return;
        }
        if (!QFileInfo::exists(outPath)) {
            result.error = I18n::translate(QStringLiteral("导出进程没有产出文件"));
            emit taskDone(result);
            return;
        }
        reportStage(I18n::translate(QStringLiteral("正在写入…")));
        bool wasCanceled = false;
        result.ok = copyFileChunked(outPath, request.path, m_owner->m_cancelled,
                                    [this](qreal v) {
                                        reportProgress(kBuildShare
                                                           + kCopyShare * qBound<qreal>(0.0, v, 1.0),
                                                       true);
                                    },
                                    &result.error, &wasCanceled);
        if (wasCanceled) {
            result.ok = false;
            result.canceled = true;
        } else if (result.ok) {
            reportProgress(1.0, true);
        }
        copyToContentIfNeeded();
#endif
    } else if (request.kind == TaskSaveAs) {
        result.ok = writeTextChunked(request.path, request.text, request.lineEnding,
                                     request.bom, m_owner->m_cancelled, progress,
                                     &result.error, &result.canceled);
        copyToContentIfNeeded();
    } else {
#ifdef Q_OS_ANDROID
        // Android 上 Qt 应用不是可直接 exec 的独立可执行文件（applicationFilePath
        // 指向 .so），QProcess 自身重启导出子进程的路径不可用。这里明确报错，
        // 而不是让子进程启动失败给用户一个含糊的“无法启动导出进程”。
        result.error = I18n::translate(QStringLiteral("当前平台暂不支持导出 PDF"));
        emit taskDone(result);
        return;
#endif
        // PDF：整篇排版 + 打印（QTextDocument::print）是 Qt 里一整段不可中断的
        // 同步调用 —— 放在工作线程里，用户点取消也只能等它跑完，大文档上
        // "几分钟都取消不掉"。改成交给子进程：取消 = kill，立刻生效。
        // 大文档再按顶层空行切成几段，每段一个子进程并行排版，最后由 PdfMerger
        // 合并成一份。所有中间产物只写临时目录，进程被杀的残片随目录一起清掉。
        if (!checkTargetDir(request.path, &result.error)) {
            emit taskDone(result);
            return;
        }
        reportStage(I18n::translate(QStringLiteral("正在准备…")));
        QTemporaryDir jobDir(exportTempTemplate());   // 系统临时目录，析构时整目录删除
        if (!jobDir.isValid()) {
            result.error = I18n::translate(QStringLiteral("无法创建临时目录"));
            emit taskDone(result);
            return;
        }

        const qint64 totalChars = qMax<qint64>(1, request.text.size());
        const QVector<int> starts = exportRangeStarts(request.text, pdfWorkerCount(totalChars));
        QVector<QPair<int, int>> ranges;
        for (int i = 0; i < starts.size(); ++i) {
            const int begin = starts.at(i);
            const int end = (i + 1 < starts.size()) ? starts.at(i + 1) : int(request.text.size());
            if (end > begin)
                ranges.append({begin, end});
        }
        if (ranges.isEmpty())
            ranges.append({0, int(request.text.size())});

        struct Child {
            std::unique_ptr<QProcess> proc;
            QByteArray output;
            QString lastLine;
            QString outPath;
            qreal weight = 0;
            qreal progress = 0;
        };
        std::vector<Child> children;
        children.reserve(size_t(ranges.size()));
        // 任何提前返回（写作业文件失败 / 被取消 / 启动子进程失败）都要先收掉已经
        // 启动的子进程：否则 jobDir 析构删临时目录时子进程还在写，Windows 上还会
        // 因为目录被占用而删不掉。
        struct ChildGuard {
            std::vector<Child> *children;
            ~ChildGuard() {
                if (!children)
                    return;
                for (Child &c : *children) {
                    if (c.proc && c.proc->state() != QProcess::NotRunning) {
                        c.proc->kill();
                        c.proc->waitForFinished(1000);
                    }
                }
            }
        } killChildrenGuard{ &children };

        for (int i = 0; i < ranges.size(); ++i) {
            const int begin = ranges.at(i).first;
            const int len = ranges.at(i).second - begin;
            const QString textPath = jobDir.filePath(QStringLiteral("part%1.md").arg(i));
            if (!writeUtf8File(textPath, request.text.mid(begin, len), &result.error)) {
                emit taskDone(result);
                return;
            }
            const QString outPath = jobDir.filePath(QStringLiteral("part%1.pdf").arg(i));
            QJsonObject job;
            job.insert(QStringLiteral("textPath"), textPath);
            job.insert(QStringLiteral("outPath"), outPath);
            job.insert(QStringLiteral("title"), request.title);
            job.insert(QStringLiteral("baseUrl"), request.baseUrl.toString());
            job.insert(QStringLiteral("theme"), themeToJson(request.theme));
            QJsonArray fonts;
            for (const QString &font : request.fontFiles)
                fonts.append(font);
            job.insert(QStringLiteral("fonts"), fonts);
            const QString jobPath = jobDir.filePath(QStringLiteral("job%1.json").arg(i));
            {
                QFile jobFile(jobPath);
                if (!jobFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    result.error = jobFile.errorString();
                    emit taskDone(result);
                    return;
                }
                jobFile.write(QJsonDocument(job).toJson(QJsonDocument::Compact));
            }
            if (cancelled()) {
                result.canceled = true;
                emit taskDone(result);
                return;
            }

            Child child;
            child.outPath = outPath;
            child.weight = qreal(len) / qreal(totalChars);
            child.proc = std::make_unique<QProcess>();
            child.proc->setProgram(QCoreApplication::applicationFilePath());
            child.proc->setArguments({QStringLiteral("--pdf-export"), jobPath});
            // stderr 并进 stdout：子进程的 Qt 警告不会把管道写满把子进程卡死，
            // 父进程只认带 "progress:" / "debug:" 前缀的行。
            child.proc->setProcessChannelMode(QProcess::MergedChannels);
            child.proc->start();
            if (!child.proc->waitForStarted(5000)) {
                if (child.proc->state() != QProcess::NotRunning) {
                    child.proc->kill();
                    child.proc->waitForFinished(1000);
                }
                result.error = I18n::translate(QStringLiteral("无法启动导出进程"));
                emit taskDone(result);
                return;
            }
            children.push_back(std::move(child));
        }

        // 进度分段：排版 0~90%，合并 90~97%，拷回 97~100%。
        constexpr qreal kLayoutShare = 0.90;
        constexpr qreal kMergeShare = 0.07;
        constexpr qreal kCopyShare = 0.03;

        auto drainChild = [](Child &c) {
            c.output += c.proc->readAllStandardOutput();
            int nl = -1;
            while ((nl = c.output.indexOf('\n')) >= 0) {
                const QString line = QString::fromUtf8(c.output.left(nl)).trimmed();
                c.output.remove(0, nl + 1);
                if (line.startsWith(QStringLiteral("progress:"))) {
                    c.progress = qBound<qreal>(0.0, line.mid(9).toDouble() / 100.0, 1.0);
                } else if (line.startsWith(QStringLiteral("debug:"))) {
                    std::fprintf(stderr, "%s\n", qPrintable(line));
                } else if (!line.isEmpty() && !line.startsWith(QStringLiteral("stage:"))) {
                    c.lastLine = line;
                }
            }
        };
        auto reportLayout = [&] {
            qreal v = 0;
            for (const Child &c : children)
                v += c.weight * c.progress;
            reportProgress(kLayoutShare * qBound<qreal>(0.0, v, 1.0), true);
        };

        reportStage(I18n::translate(QStringLiteral("正在排版 PDF…")));
        const int slice = qMax(5, 50 / int(children.size()));
        bool killed = false;
        while (true) {
            int running = 0;
            for (Child &c : children) {
                if (c.proc->state() != QProcess::NotRunning) {
                    ++running;
                    c.proc->waitForFinished(slice);
                }
                drainChild(c);
            }
            reportLayout();
            if (running == 0)
                break;
            if (cancelled()) {
                for (Child &c : children) {
                    if (c.proc->state() != QProcess::NotRunning) {
                        c.proc->kill();
                        c.proc->waitForFinished(3000);
                    }
                    drainChild(c);
                }
                killed = true;
                break;
            }
        }
        if (killed || cancelled()) {
            result.canceled = true;
            emit taskDone(result);
            return;
        }
        for (const Child &c : children) {
            if (c.proc->exitStatus() != QProcess::NormalExit || c.proc->exitCode() != 0) {
                result.error = c.lastLine.isEmpty()
                        ? I18n::translate(QStringLiteral("导出进程失败（退出码 %1）")).arg(c.proc->exitCode())
                        : I18n::translate(QStringLiteral("导出失败：%1")).arg(c.lastLine);
                emit taskDone(result);
                return;
            }
            if (!QFileInfo::exists(c.outPath)) {
                result.error = I18n::translate(QStringLiteral("导出进程没有产出文件"));
                emit taskDone(result);
                return;
            }
        }

        QString finalPath = children.front().outPath;
        if (children.size() > 1) {
            reportStage(I18n::translate(QStringLiteral("正在合并 PDF…")));
            QStringList parts;
            for (const Child &c : children)
                parts << c.outPath;
            const QString mergedPath = jobDir.filePath(QStringLiteral("merged.pdf"));
            PdfMergeHooks hooks;
            hooks.cancel = &m_owner->m_cancelled;
            hooks.progress = [this](qreal v) {
                reportProgress(kLayoutShare + kMergeShare * qBound<qreal>(0.0, v, 1.0), true);
            };
            QString mergeError;
            if (!mergePdfs(parts, mergedPath, hooks, &mergeError)) {
                if (cancelled())
                    result.canceled = true;
                else
                    result.error = mergeError.isEmpty() ? I18n::translate(QStringLiteral("合并 PDF 失败")) : mergeError;
                emit taskDone(result);
                return;
            }
            finalPath = mergedPath;
        }

        reportStage(I18n::translate(QStringLiteral("正在写入…")));
        auto copyProgress = [this](qreal v) {
            reportProgress(kLayoutShare + kMergeShare + kCopyShare * qBound<qreal>(0.0, v, 1.0), true);
        };
        result.ok = copyFileChunked(finalPath, request.path, m_owner->m_cancelled,
                                    copyProgress, &result.error, &result.canceled);
        copyToContentIfNeeded();
    }

    emit taskDone(result);
}

FileTaskRunner::FileTaskRunner(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<LiteMark::FileTaskRequest>("LiteMark::FileTaskRequest");
    qRegisterMetaType<LiteMark::FileTaskResult>("LiteMark::FileTaskResult");

    m_worker = new Worker(this);
    m_worker->moveToThread(&m_thread);
    m_thread.setObjectName(QStringLiteral("FileTaskRunner"));
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &Worker::taskProgress, this, &FileTaskRunner::onWorkerProgress,
            Qt::QueuedConnection);
    connect(m_worker, &Worker::taskDone, this, &FileTaskRunner::onWorkerDone,
            Qt::QueuedConnection);
    // 导出是用户正在等的前台操作，但低优先级能让后台扫描 / 输入保持顺滑。
    m_thread.start(QThread::LowPriority);
}

FileTaskRunner::~FileTaskRunner()
{
    m_cancelled.store(true);
    m_thread.quit();
    if (!m_thread.wait(5000)) {
        // 工作线程可能卡在不可中断的系统调用（磁盘 / 子进程回收）。绝不能让
        // QThread 在仍运行时析构（Qt 会直接 abort）；最后一档强制终止再等收尾。
        m_thread.requestInterruption();
        m_thread.terminate();
        m_thread.wait();
    }
}

FileTaskRunner *FileTaskRunner::instance()
{
    static FileTaskRunner *runner = new FileTaskRunner;
    return runner;
}

FileTaskRunner *FileTaskRunner::create(QQmlEngine *, QJSEngine *)
{
    auto *r = instance();
    QQmlEngine::setObjectOwnership(r, QQmlEngine::CppOwnership);
    return r;
}

void FileTaskRunner::run(const FileTaskRequest &request, Document *doc)
{
    if (m_running || !doc)
        return;
    start(request, doc);
}

void FileTaskRunner::start(const FileTaskRequest &request, Document *doc)
{
    m_running = true;
    m_canceling = false;
    m_cancelled.store(false, std::memory_order_relaxed);
    m_kind = request.kind;
    m_doc = doc;
    m_title = kindTitle(request.kind);
    m_detail = request.copyToUrl.isEmpty()
            ? QFileInfo(request.path).fileName()
            : fileNameFromUrl(QUrl(request.copyToUrl));
    m_stage = kindStage(request.kind);
    // 另存为能拿到真实进度；导出先按不确定模式起跑。
    m_progress = request.kind == TaskSaveAs ? 0.0 : -1.0;

    emit stateChanged();
    emit progressChanged();
    emit cancelingChanged();
    emit runningChanged();

    QMetaObject::invokeMethod(m_worker, "doRun", Qt::QueuedConnection,
                              Q_ARG(LiteMark::FileTaskRequest, request));
}

void FileTaskRunner::cancel()
{
    if (!m_running || m_canceling)
        return;
    m_cancelled.store(true, std::memory_order_relaxed);
    m_canceling = true;
    // 不覆盖 stage：标签继续显示当前真实阶段（如「正在排版 PDF…」），
    // 取消状态交给按钮（变文字、置灰）表达，两处不重复报同一句话。
    // PDF 的排版 / 打印是一整段 C++ 调用，取消在它返回后的检查点生效。
    emit cancelingChanged();
}

void FileTaskRunner::onWorkerProgress(qreal value, const QString &stage)
{
    if (!m_running || m_canceling)
        return;
    bool stageChanged = false;
    if (!stage.isEmpty() && stage != m_stage) {
        m_stage = stage;
        stageChanged = true;
    }
    if (!qFuzzyCompare(m_progress + 1.0, value + 1.0)) {
        m_progress = value;
        emit progressChanged();
    }
    if (stageChanged)
        emit stateChanged();
}

void FileTaskRunner::onWorkerDone(const FileTaskResult &result)
{
    if (!m_running)
        return;
    m_running = false;
    m_canceling = false;
    Document *doc = m_doc.data();
    m_doc = nullptr;
    m_stage.clear();
    emit runningChanged();
    emit cancelingChanged();
    emit stateChanged();

    if (result.kind == TaskSaveAs) {
        emit saveAsFinished(result.ok, result.canceled, doc, result.path,
                            result.startRevision, result.error);
    } else {
        emit exportFinished(result.kind, result.ok, result.canceled,
                            result.path, result.error);
    }
}

} // namespace LiteMark

#include "FileTaskRunner.moc"
