#include "DocxWriter.h"

#include "FileTaskRunner.h"
#include "app/I18n.h"
#include "md/MermaidExport.h"
#include "md/TocExport.h"
#include "md4c.h"

#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QSaveFile>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextImageFormat>
#include <QTextList>
#include <QTextTable>

#include <cmath>
#include <cstdio>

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

void debugDocxMem(const char *tag)
{
    if (!qEnvironmentVariableIsSet("LITEMARK_DOCX_DEBUG_MEM"))
        return;
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        std::fprintf(stderr, "docx-mem:%s rss=%lluMB peak=%lluMB\n", tag,
                     static_cast<unsigned long long>(pmc.WorkingSetSize >> 20),
                     static_cast<unsigned long long>(pmc.PeakWorkingSetSize >> 20));
        std::fflush(stderr);
    }
#endif
}

// ---------------- 基础工具 ----------------

QString xmlEscape(const QString &s)
{
    QString out;
    out.reserve(s.size() + 16);
    for (const QChar c : s) {
        switch (c.unicode()) {
        case '&': out += QLatin1String("&amp;"); break;
        case '<': out += QLatin1String("&lt;"); break;
        case '>': out += QLatin1String("&gt;"); break;
        case '"': out += QLatin1String("&quot;"); break;
        case '\'': out += QLatin1String("&apos;"); break;
        default: out += c; break;
        }
    }
    return out;
}

QString colorHex(const QColor &c)
{
    return c.name(QColor::HexRgb).mid(1).toUpper();
}

quint32 crc32Update(quint32 crc, const char *data, qsizetype len)
{
    static quint32 table[256];
    static bool inited = false;
    if (!inited) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        inited = true;
    }
    for (qsizetype i = 0; i < len; ++i)
        crc = table[(crc ^ quint8(data[i])) & 0xFFu] ^ (crc >> 8);
    return crc;
}

quint32 crc32(const QByteArray &data)
{
    return crc32Update(0xFFFFFFFFu, data.constData(), data.size()) ^ 0xFFFFFFFFu;
}

void appendU16(QByteArray &b, quint16 v)
{
    b.append(char(v & 0xFF));
    b.append(char((v >> 8) & 0xFF));
}
void appendU32(QByteArray &b, quint32 v)
{
    b.append(char(v & 0xFF));
    b.append(char((v >> 8) & 0xFF));
    b.append(char((v >> 16) & 0xFF));
    b.append(char((v >> 24) & 0xFF));
}

// 流式 zip（stored，无压缩）：
//   - 小条目（关系、图片等）先算好 CRC/大小，写普通 local header；
//   - document.xml 边生成边写，用 data descriptor（flag bit 3）在条目末尾补
//     CRC/大小，避免把整份 XML 拼成一个巨型 QByteArray；
//   - central directory 在最后统一写，QSaveFile 保证失败/取消不落半截文件。
class ZipStream
{
public:
    bool open(const QString &path, QString *error)
    {
        m_error = error;
        m_failed = false;
        m_offset = 0;
        m_entries.clear();
        m_file.setFileName(path);
        if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            fail(m_file.errorString());
            return false;
        }
        return true;
    }

    bool add(const QString &name, const QByteArray &data)
    {
        if (m_failed)
            return false;
        if (!m_inStream) {
            Entry e;
            e.name = name.toUtf8();
            e.crc = crc32(data);
            e.size = quint32(data.size());
            e.offset = quint32(m_offset);
            if (!writeLocalHeader(e, false))
                return false;
            if (writeRaw(data))
                return false;
            m_entries.append(e);
            return true;
        }
        return false;
    }

    bool beginStream(const QString &name)
    {
        if (m_failed || m_inStream)
            return false;
        m_cur = Entry();
        m_cur.name = name.toUtf8();
        m_cur.offset = quint32(m_offset);
        m_cur.descriptor = true;
        if (!writeLocalHeader(m_cur, true))
            return false;
        m_crc = 0xFFFFFFFFu;
        m_streamSize = 0;
        m_inStream = true;
        return true;
    }

    bool writeStream(const QByteArray &data)
    {
        if (m_failed || !m_inStream)
            return false;
        if (data.isEmpty())
            return true;
        m_crc = crc32Update(m_crc, data.constData(), data.size());
        m_streamSize += quint64(data.size());
        if (m_streamSize > 0xFFFFFFFFull) {
            fail(I18n::translate(QStringLiteral("文档过大，超出 DOCX 4GB 限制")));
            return false;
        }
        // writeRaw 返回 true 表示失败；writeStream 对外的约定是 true 表示成功。
        return !writeRaw(data);
    }

    bool endStream()
    {
        if (m_failed || !m_inStream)
            return false;
        m_cur.crc = m_crc ^ 0xFFFFFFFFu;
        m_cur.size = quint32(m_streamSize);
        QByteArray dd;
        appendU32(dd, 0x08074b50u);
        appendU32(dd, m_cur.crc);
        appendU32(dd, m_cur.size);
        appendU32(dd, m_cur.size);
        if (writeRaw(dd))
            return false;
        m_entries.append(m_cur);
        m_inStream = false;
        return true;
    }

    bool failed() const { return m_failed; }

    bool commit()
    {
        if (m_failed || m_inStream)
            return false;
        const quint64 cdOffset = m_offset;
        for (const Entry &e : m_entries) {
            QByteArray h;
            appendU32(h, 0x02014b50u);
            appendU16(h, 20);
            appendU16(h, 20);
            appendU16(h, e.descriptor ? 0x0808u : 0x0800u);
            appendU16(h, 0);
            appendU16(h, 0);
            appendU16(h, 0x0021);
            appendU32(h, e.crc);
            appendU32(h, e.size);
            appendU32(h, e.size);
            appendU16(h, quint16(e.name.size()));
            appendU16(h, 0);
            appendU16(h, 0);
            appendU16(h, 0);
            appendU16(h, 0);
            appendU32(h, 0);
            appendU32(h, e.offset);
            h.append(e.name);
            if (writeRaw(h))
                return false;
        }
        const quint64 cdSize = m_offset - cdOffset;
        if (cdOffset > 0xFFFFFFFFull || cdSize > 0xFFFFFFFFull
            || m_entries.size() > 0xFFFF) {
            fail(I18n::translate(QStringLiteral("文档过大，超出 DOCX zip 限制")));
            return false;
        }
        QByteArray tail;
        appendU32(tail, 0x06054b50u);
        appendU16(tail, 0);
        appendU16(tail, 0);
        appendU16(tail, quint16(m_entries.size()));
        appendU16(tail, quint16(m_entries.size()));
        appendU32(tail, quint32(cdSize));
        appendU32(tail, quint32(cdOffset));
        appendU16(tail, 0);
        if (writeRaw(tail))
            return false;
        if (!m_file.commit()) {
            fail(m_file.errorString());
            return false;
        }
        return true;
    }

    void abandon()
    {
        if (m_file.isOpen())
            m_file.cancelWriting();
        m_inStream = false;
    }

private:
    struct Entry {
        QByteArray name;
        quint32 crc = 0;
        quint32 size = 0;
        quint32 offset = 0;
        bool descriptor = false;
    };

    bool writeLocalHeader(const Entry &e, bool descriptor)
    {
        QByteArray h;
        appendU32(h, 0x04034b50u);
        appendU16(h, 20);
        appendU16(h, descriptor ? 0x0808u : 0x0800u);
        appendU16(h, 0);
        appendU16(h, 0);
        appendU16(h, 0x0021);       // 日期固定 1980-01-01
        appendU32(h, descriptor ? 0u : e.crc);
        appendU32(h, descriptor ? 0u : e.size);
        appendU32(h, descriptor ? 0u : e.size);
        appendU16(h, quint16(e.name.size()));
        appendU16(h, 0);
        h.append(e.name);
        return !writeRaw(h);
    }

    // 返回 true 表示失败（沿用调用点 `if (writeRaw(...)) return false;` 的写法）
    bool writeRaw(const QByteArray &data)
    {
        if (m_failed)
            return true;
        if (m_file.write(data) != data.size()) {
            fail(m_file.errorString());
            return true;
        }
        m_offset += quint64(data.size());
        return false;
    }

    void fail(const QString &msg)
    {
        if (m_failed)
            return;
        m_failed = true;
        if (m_error && m_error->isEmpty())
            *m_error = msg;
    }

    QSaveFile m_file;
    QString *m_error = nullptr;
    QVector<Entry> m_entries;
    Entry m_cur;
    quint32 m_crc = 0xFFFFFFFFu;
    quint64 m_streamSize = 0;
    quint64 m_offset = 0;
    bool m_inStream = false;
    bool m_failed = false;
};

// ---------------- DOCX 构建上下文 ----------------

struct MediaFile {
    QString relName;      // media/image1.png
    QByteArray data;
};

struct Rel {
    QString id;
    QString type;         // image / hyperlink
    QString target;
    bool external = false;
};

struct Ctx {
    // 流式输出：生成的 XML 先在 pending 里攒到 256KB，再交给 zip writer 写盘，
    // 不再把整篇 document.xml 拼成一个 QString/QByteArray。
    std::function<void(const QByteArray &)> sink;
    QByteArray pending;
    bool hasBody = false;
    QVector<MediaFile> media;
    QVector<Rel> rels;
    int imageCount = 0;
    int drawingId = 0;
    int linkCount = 0;
    // 同一个外部链接（比如大文档里反复出现的参考链接）共用一条关系记录，
    // 避免几万条重复 rel 把 document.xml.rels 撑到几十 MB。
    QHash<QString, QString> hyperlinkIds;
    // 内部目录跳转：锚点名（lmtoc_N）→ bookmark 数字 id
    QHash<QString, int> bookmarkIds;
    int nextBookmarkId = 1;

    void appendXml(const QString &xml)
    {
        if (xml.isEmpty())
            return;
        hasBody = true;
        pending += xml.toUtf8();
        if (pending.size() >= 256 * 1024)
            flush();
    }

    // 直出路径已经是 UTF-8 字节，跳过每段 QString → QByteArray 的转换。
    void appendXmlBytes(const QByteArray &xml)
    {
        if (xml.isEmpty())
            return;
        hasBody = true;
        pending += xml;
        if (pending.size() >= 256 * 1024)
            flush();
    }

    void flush()
    {
        if (!pending.isEmpty()) {
            if (sink)
                sink(pending);
            pending.clear();
        }
    }

    QString addMedia(const QImage &img)
    {
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");
        const QString relName = QStringLiteral("media/image%1.png").arg(++imageCount);
        media.append({ relName, bytes });
        const QString id = QStringLiteral("rId%1").arg(rels.size() + 1);
        rels.append({ id, QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/relationships/image"),
                      relName, false });
        return id;
    }

    QString addHyperlink(const QString &url)
    {
        const auto cached = hyperlinkIds.constFind(url);
        if (cached != hyperlinkIds.constEnd())
            return cached.value();
        const QString id = QStringLiteral("rId%1").arg(rels.size() + 1);
        rels.append({ id, QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink"),
                      url, true });
        hyperlinkIds.insert(url, id);
        ++linkCount;
        return id;
    }
};

QString runXml(const QString &text, const QTextCharFormat &cf, Ctx *ctx)
{
    if (text.isEmpty())
        return QString();
    QString rPr;
    const QFont f = cf.font();
    if (f.bold())
        rPr += QStringLiteral("<w:b/>");
    if (f.italic())
        rPr += QStringLiteral("<w:i/>");
    if (f.underline())
        rPr += QStringLiteral("<w:u w:val=\"single\"/>");
    if (f.strikeOut())
        rPr += QStringLiteral("<w:strike/>");
    const qreal px = f.pixelSize() > 0 ? f.pixelSize() : (f.pointSizeF() > 0 ? f.pointSizeF() * 96.0 / 72.0 : 0);
    if (px > 0)
        rPr += QStringLiteral("<w:sz w:val=\"%1\"/><w:szCs w:val=\"%1\"/>")
                       .arg(qMax(8, qRound(px * 72.0 / 96.0 * 2.0)));
    const QColor fg = cf.foreground().color();
    const QBrush bgBrush = cf.background();
    const QColor bg = bgBrush.style() != Qt::NoBrush ? bgBrush.color() : QColor();
    if (fg.isValid() && fg.alpha() > 0 && fg != QColor(0, 0, 0))
        rPr += QStringLiteral("<w:color w:val=\"%1\"/>").arg(colorHex(fg));
    if (bg.isValid() && bg.alpha() > 0 && bg != QColor(255, 255, 255))
        rPr += QStringLiteral("<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%1\"/>").arg(colorHex(bg));
    if (!f.family().isEmpty()) {
        const QString fam = xmlEscape(f.family());
        rPr += QStringLiteral("<w:rFonts w:ascii=\"%1\" w:hAnsi=\"%1\" w:eastAsia=\"%1\"/>").arg(fam);
    }
    QString rPrTag = rPr.isEmpty() ? QString() : QStringLiteral("<w:rPr>%1</w:rPr>").arg(rPr);
    // 换行拆成 <w:br/>
    QString runs;
    const QStringList parts = text.split(QLatin1Char('\n'));
    for (int i = 0; i < parts.size(); ++i) {
        if (i > 0)
            runs += QStringLiteral("</w:t></w:r><w:r>%1<w:br/></w:r><w:r>%1<w:t xml:space=\"preserve\">").arg(rPrTag);
        if (i == 0)
            runs += QStringLiteral("<w:r>%1<w:t xml:space=\"preserve\">").arg(rPrTag);
        runs += xmlEscape(parts.at(i));
    }
    runs += QStringLiteral("</w:t></w:r>");
    (void)ctx;
    return runs;
}

QString imageRunXml(const QTextImageFormat &ifmt, const QUrl &baseUrl, Ctx *ctx)
{
    QString path = ifmt.name();
    if (path.startsWith(QLatin1String("file:"), Qt::CaseInsensitive))
        path = QUrl(path).toLocalFile();
    else if (QUrl(path).isRelative() && baseUrl.isValid() && baseUrl.isLocalFile())
        path = QDir(baseUrl.toLocalFile()).filePath(path);
    if (path.startsWith(QLatin1String("qrc:")))
        path = path.mid(3);
    QImage img(path);
    if (img.isNull())
        return QString();
    // 显示宽度（px）：优先用 HTML 里的 width；没有就按原图尺寸缩到版心内
    qreal w = ifmt.width();
    qreal h = ifmt.height();
    const qreal maxW = 600.0;
    if (w <= 0 && h <= 0) {
        w = img.width();
        h = img.height();
    } else if (w <= 0) {
        w = h * img.width() / qMax(1, img.height());
    } else if (h <= 0) {
        h = w * img.height() / qMax(1, img.width());
    }
    if (w > maxW) {
        h *= maxW / w;
        w = maxW;
    }
    const QString rid = ctx->addMedia(img);
    const qint64 cx = qint64(std::llround(w * 9525.0));
    const qint64 cy = qint64(std::llround(h * 9525.0));
    const QString picId = QString::number(++ctx->drawingId + 100);

    return QStringLiteral(
            "<w:r><w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">"
            "<wp:extent cx=\"%1\" cy=\"%2\"/>"
            "<wp:docPr id=\"%3\" name=\"Picture %3\"/>"
            "<wp:cNvGraphicFramePr><a:graphicFrameLocks noChangeAspect=\"1\"/></wp:cNvGraphicFramePr>"
            "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
            "<pic:pic><pic:nvPicPr><pic:cNvPr id=\"%3\" name=\"Picture %3\"/><pic:cNvPicPr/></pic:nvPicPr>"
            "<pic:blipFill><a:blip r:embed=\"%4\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>"
            "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%1\" cy=\"%2\"/></a:xfrm>"
            "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr>"
            "</pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r>")
            .arg(cx).arg(cy).arg(picId).arg(rid);
}

// 从块的首个有效片段推断标题级别（Qt5 / 较早 Qt6 没有 blockFormat().headingLevel()）
int headingLevelFromBlock(const QTextBlock &b, int bodySizePx)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
    const int hl = b.blockFormat().headingLevel();
    if (hl >= 1 && hl <= 6)
        return hl;
#endif
    qreal maxPx = 0;
    for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
        if (it.fragment().isValid() && !it.fragment().charFormat().isImageFormat())
            maxPx = qMax(maxPx, qreal(it.fragment().charFormat().font().pixelSize()));
    }
    if (bodySizePx <= 0 || maxPx <= 0)
        return 0;
    const qreal ratio = maxPx / bodySizePx;
    if (ratio >= 1.45)
        return 1;
    if (ratio >= 1.33)
        return 2;
    if (ratio >= 1.20)
        return 3;
    if (ratio >= 1.09)
        return 4;
    if (ratio >= 1.03)
        return 5;
    if (ratio >= 1.0 && b.text().trimmed().size() > 0 && b.charFormat().font().bold() && maxPx > bodySizePx - 1)
        return 6;
    return 0;
}

QString paragraphXml(const QTextBlock &b, int bodySizePx, const QUrl &baseUrl, Ctx *ctx)
{
    const QTextBlockFormat bf = b.blockFormat();
    const QBrush blockBgBrush = bf.background();
    const QColor blockBg = blockBgBrush.style() != Qt::NoBrush ? blockBgBrush.color() : QColor();
    QString pPr;
    const int heading = headingLevelFromBlock(b, bodySizePx);

    // 列表：手动输出项目符号 / 序号，保留缩进层级
    QString prefix;
    int indentTwips = 0;
    if (QTextList *list = b.textList()) {
        const QTextListFormat lf = list->format();
        const int level = qMax(1, lf.indent());
        indentTwips = level * 360;
        if (lf.style() == QTextListFormat::ListDecimal) {
            QTextListFormat f = lf;
            Q_UNUSED(f);
            prefix = QStringLiteral("%1. ").arg(list->itemNumber(b) + 1);
        } else {
            prefix = QStringLiteral("• ");
        }
    }
    if (heading > 0) {
        pPr += QStringLiteral("<w:spacing w:before=\"%1\" w:after=\"%2\"/>")
                       .arg(heading == 1 ? 360 : 240).arg(140);
    } else {
        pPr += QStringLiteral("<w:spacing w:before=\"0\" w:after=\"120\" w:line=\"360\" w:lineRule=\"auto\"/>");
    }
    if (indentTwips > 0) {
        pPr += QStringLiteral("<w:ind w:left=\"%1\" w:hanging=\"240\"/>").arg(indentTwips);
    } else {
        // 目录条目等通过 margin-left 缩进（px → twips：1px = 15 twips）
        const int lm = qRound(bf.leftMargin());
        if (lm > 0)
            pPr += QStringLiteral("<w:ind w:left=\"%1\"/>").arg(qRound(lm * 15.0));
    }

    QString runs;
    bool hasImage = false;
    bool hasText = false;
    QStringList bookmarkNames;
    auto collectAnchors = [&bookmarkNames](const QTextCharFormat &f) {
        for (const QString &nm : f.anchorNames()) {
            if (nm.startsWith(QLatin1String("lmtoc_")) && !bookmarkNames.contains(nm))
                bookmarkNames.append(nm);
        }
    };
    collectAnchors(b.charFormat());
    // 代码块底色：取片段背景色（MarkdownRenderer 给 <pre> 设置了 background-color，Qt 会落到块/片段背景）
    QColor preBg;
    for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
        const QTextFragment frag = it.fragment();
        if (!frag.isValid())
            continue;
        const QTextCharFormat cf = frag.charFormat();
        collectAnchors(cf);
        if (cf.isImageFormat()) {
            const QTextImageFormat ifmt = cf.toImageFormat();
            // QTextDocument 解析 <img width=...> 后片段 charFormat 带 width/height
            QTextImageFormat merged = ifmt;
            if (merged.width() <= 0 && cf.hasProperty(QTextFormat::ImageWidth))
                merged.setWidth(cf.doubleProperty(QTextFormat::ImageWidth));
            if (merged.height() <= 0 && cf.hasProperty(QTextFormat::ImageHeight))
                merged.setHeight(cf.doubleProperty(QTextFormat::ImageHeight));
            const QString r = imageRunXml(merged, baseUrl, ctx);
            if (!r.isEmpty()) {
                runs += r;
                hasImage = true;
            }
            continue;
        }
        QString text = frag.text();
        if (text.isEmpty())
            continue;
        QString linkId;
        QString internalAnchor;
        if (cf.isAnchor() && !cf.anchorHref().isEmpty()) {
            const QString href = cf.anchorHref();
            if (href.startsWith(QLatin1String("http://")) || href.startsWith(QLatin1String("https://"))
                || href.startsWith(QLatin1String("mailto:"))) {
                linkId = ctx->addHyperlink(href);
            } else if (href.startsWith(QLatin1Char('#'))) {
                const QString anchor = href.mid(1);
                if (anchor.startsWith(QLatin1String("lmtoc_")))
                    internalAnchor = anchor;
            }
        }
        const QString r = runXml(text, cf, ctx);
        if (r.isEmpty())
            continue;
        hasText = true;
        if (!linkId.isEmpty())
            runs += QStringLiteral("<w:hyperlink r:id=\"%1\">%2</w:hyperlink>").arg(linkId, r);
        else if (!internalAnchor.isEmpty())
            runs += QStringLiteral("<w:hyperlink w:anchor=\"%1\" w:history=\"1\">%2</w:hyperlink>")
                            .arg(internalAnchor, r);
        else
            runs += r;
        const QBrush fbgBrush = cf.background();
        const QColor fbg = fbgBrush.style() != Qt::NoBrush ? fbgBrush.color() : QColor();
        if (fbg.isValid() && fbg.alpha() > 0 && fbg != QColor(255, 255, 255) && !preBg.isValid())
            preBg = fbg;
        if (heading > 0 && !hasText)
            pPr += QStringLiteral("<w:jc w:val=\"left\"/>");
    }

    // 列表标记（独立 run）
    if (!prefix.isEmpty()) {
        QTextCharFormat pcf = b.charFormat();
        pcf.setFontWeight(QFont::Normal);
        runs = runXml(prefix, pcf, ctx) + runs;
    }

    // 代码块 / 引用底色：整段加底纹
    const QColor shade = blockBg.isValid() && blockBg.alpha() > 0 && blockBg != QColor(255, 255, 255)
            ? blockBg : preBg;
    if (shade.isValid() && shade.alpha() > 0 && shade != QColor(255, 255, 255)) {
        pPr += QStringLiteral("<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%1\"/>")
                       .arg(colorHex(shade));
    }

    // 空段落也需要保持高度；含图片的段落居中
    if (hasImage)
        pPr += QStringLiteral("<w:jc w:val=\"center\"/>");
    (void)hasText;

    // 标题锚点：让目录里的内部超链接在 Word 里可点击跳转。
    // bookmarkStart/End 要包住该段正文，零长度书签在部分 Word 版本里导航不到。
    QString bmStart;
    QString bmEnd;
    for (const QString &name : bookmarkNames) {
        auto itBm = ctx->bookmarkIds.constFind(name);
        int id;
        if (itBm == ctx->bookmarkIds.constEnd()) {
            id = ctx->nextBookmarkId++;
            ctx->bookmarkIds.insert(name, id);
        } else {
            id = itBm.value();
        }
        bmStart += QStringLiteral("<w:bookmarkStart w:id=\"%1\" w:name=\"%2\"/>").arg(id).arg(name);
        bmEnd += QStringLiteral("<w:bookmarkEnd w:id=\"%1\"/>").arg(id);
    }
    return QStringLiteral("<w:p><w:pPr>%1</w:pPr>%2%3%4</w:p>")
            .arg(pPr, bmStart, runs, bmEnd);
}

void walkFrame(QTextFrame *frame, int bodySizePx, const QUrl &baseUrl, Ctx *ctx);

QString tableXml(QTextTable *table, int bodySizePx, const QUrl &baseUrl, Ctx *ctx)
{
    QString out = QStringLiteral(
            "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>"
            "<w:tblBorders>"
            "<w:top w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
            "<w:left w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
            "<w:bottom w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
            "<w:right w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
            "<w:insideH w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
            "<w:insideV w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
            "</w:tblBorders></w:tblPr>");
    for (int r = 0; r < table->rows(); ++r) {
        out += QStringLiteral("<w:tr>");
        for (int c = 0; c < table->columns(); ++c) {
            QTextTableCell cell = table->cellAt(r, c);
            if (!cell.isValid())
                continue;
            QString cellBody;
            const QTextCursor first = cell.firstCursorPosition();
            const QTextCursor last = cell.lastCursorPosition();
            QTextBlock b = first.block();
            while (b.isValid()) {
                cellBody += paragraphXml(b, bodySizePx, baseUrl, ctx);
                if (b == last.block())
                    break;
                b = b.next();
            }
            if (cellBody.isEmpty())
                cellBody = QStringLiteral("<w:p/>");
            out += QStringLiteral("<w:tc><w:tcPr/>%1</w:tc>").arg(cellBody);
        }
        out += QStringLiteral("</w:tr>");
    }
    out += QStringLiteral("</w:tbl>");
    return out;
}

void walkFrame(QTextFrame *frame, int bodySizePx, const QUrl &baseUrl, Ctx *ctx)
{
    if (!frame)
        return;
    for (QTextFrame::iterator it = frame->begin(); !it.atEnd(); ++it) {
        if (QTextFrame *child = it.currentFrame()) {
            if (QTextTable *table = qobject_cast<QTextTable *>(child)) {
                ctx->appendXml(tableXml(table, bodySizePx, baseUrl, ctx));
                ctx->appendXml(QStringLiteral("<w:p/>"));
            } else {
                walkFrame(child, bodySizePx, baseUrl, ctx);
            }
        } else if (it.currentBlock().isValid()) {
            ctx->appendXml(paragraphXml(it.currentBlock(), bodySizePx, baseUrl, ctx));
        }
    }
}

QByteArray stylesXml(const RenderTheme *theme)
{
    const QString family = (theme && !theme->bodyFamily.isEmpty())
            ? theme->bodyFamily : QStringLiteral("Microsoft YaHei");
    const int px = (theme && theme->bodySize > 0) ? theme->bodySize : 15;
    const int halfPts = qMax(8, qRound(px * 1.5));   // 96dpi px → half-points
    const QString fg = colorHex(theme ? theme->text : QColor(QStringLiteral("#17161A")));
    const QString fam = xmlEscape(family);
    return QStringLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
            "<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
            "<w:docDefaults><w:rPrDefault><w:rPr>"
            "<w:rFonts w:ascii=\"%1\" w:hAnsi=\"%1\" w:eastAsia=\"%1\" w:cs=\"%1\"/>"
            "<w:color w:val=\"%3\"/>"
            "<w:sz w:val=\"%2\"/><w:szCs w:val=\"%2\"/>"
            "</w:rPr></w:rPrDefault>"
            "<w:pPrDefault><w:pPr>"
            "<w:spacing w:before=\"0\" w:after=\"120\" w:line=\"360\" w:lineRule=\"auto\"/>"
            "</w:pPr></w:pPrDefault></w:docDefaults>"
            "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\">"
            "<w:name w:val=\"Normal\"/><w:qFormat/>"
            "</w:style></w:styles>")
            .arg(fam).arg(halfPts).arg(fg).toUtf8();
}

QByteArray contentTypesXml()
{
    return QByteArrayLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
            "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
            "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
            "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
            "<Default Extension=\"png\" ContentType=\"image/png\"/>"
            "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
            "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>"
            "</Types>");
}

QByteArray rootRelsXml()
{
    return QByteArrayLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>"
            "</Relationships>");
}

QByteArray documentRelsXml(const Ctx &ctx)
{
    QByteArray out = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                    "<Relationship Id=\"rIdStyles\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>";
    for (const Rel &r : ctx.rels) {
        out += "<Relationship Id=\"" + r.id.toUtf8() + "\" Type=\"" + r.type.toUtf8()
                + "\" Target=\"" + xmlEscape(r.target).toUtf8() + "\"";
        if (r.external)
            out += " TargetMode=\"External\"";
        out += "/>";
    }
    out += "</Relationships>";
    return out;
}

void setupDoc(QTextDocument &doc)
{
    doc.setDocumentMargin(12);
    QFont bodyFont(QStringLiteral("Microsoft YaHei"));
    bodyFont.setPixelSize(15);
    doc.setDefaultFont(bodyFont);
}

// 统一的流式写出：document.xml 的正文由 produceBody 逐段/逐块交给 ctx.sink，
// 写完后再补 rels 与图片条目，最后 commit QSaveFile。
bool writeDocxStream(const QString &outPath,
                     const std::function<bool(Ctx &ctx)> &produceBody,
                     QString *error, const RenderTheme *styleTheme = nullptr)
{
    ZipStream zip;
    if (!zip.open(outPath, error))
        return false;
    if (!zip.add(QStringLiteral("[Content_Types].xml"), contentTypesXml())
        || !zip.add(QStringLiteral("_rels/.rels"), rootRelsXml())
        || !zip.add(QStringLiteral("word/styles.xml"), stylesXml(styleTheme))) {
        if (error && error->isEmpty())
            *error = I18n::translate(QStringLiteral("写入 DOCX 失败"));
        zip.abandon();
        return false;
    }
    if (!zip.beginStream(QStringLiteral("word/document.xml"))) {
        if (error && error->isEmpty())
            *error = I18n::translate(QStringLiteral("写入 DOCX 失败"));
        zip.abandon();
        return false;
    }
    const QByteArray head = QByteArrayLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
            "<w:document "
            "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
            "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
            "xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" "
            "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
            "xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
            "<w:body>");
    if (!zip.writeStream(head)) {
        zip.abandon();
        return false;
    }
    Ctx ctx;
    ctx.sink = [&zip](const QByteArray &bytes) { zip.writeStream(bytes); };
    if (!produceBody(ctx) || zip.failed()) {
        ctx.pending.clear();
        zip.abandon();
        if (error && error->isEmpty() && !zip.failed())
            *error = I18n::translate(QStringLiteral("生成 DOCX 失败"));
        return false;
    }
    ctx.flush();
    if (!zip.writeStream(ctx.hasBody ? QByteArray() : QByteArrayLiteral("<w:p/>"))) {
        zip.abandon();
        return false;
    }
    const QByteArray foot = QByteArrayLiteral(
            "</w:body></w:document>");
    if (!zip.writeStream(foot) || !zip.endStream()) {
        zip.abandon();
        return false;
    }
    if (!zip.add(QStringLiteral("word/_rels/document.xml.rels"), documentRelsXml(ctx))) {
        zip.abandon();
        return false;
    }
    for (const MediaFile &m : ctx.media) {
        if (!zip.add(QStringLiteral("word/") + m.relName, m.data)) {
            zip.abandon();
            return false;
        }
    }
    if (!zip.commit()) {
        zip.abandon();
        if (error && error->isEmpty())
            *error = I18n::translate(QStringLiteral("写入 DOCX 失败"));
        return false;
    }
    return true;
}

} // namespace

// ---------------- 大文档快速直出路径 ----------------
// 标题 / 段落 / 列表 / 引用 / 代码块 / GFM 表格以及常见行内样式，直接由 md4c
// 事件生成 WordprocessingML，跳过 QTextDocument::setHtml 的富文本解析（实测
// 100MB 文档里 setHtml 占导出耗时六成以上）。遇到图片、脚注、提示块、LaTeX、
// 原始 HTML 等复杂结构时整块返回 false，回退到 HTML → QTextDocument 路径，
// 保证功能完整；失败时不会向 Ctx / 输出流提交任何半成品。

void appendXmlEscapedText(QByteArray &out, const char *p, int n)
{
    int last = 0;
    for (int i = 0; i < n; ++i) {
        const char c = p[i];
        const char *rep = nullptr;
        int rlen = 0;
        if (c == '&') {
            rep = "&amp;";
            rlen = 5;
        } else if (c == '<') {
            rep = "&lt;";
            rlen = 4;
        } else if (c == '>') {
            rep = "&gt;";
            rlen = 4;
        } else {
            continue;
        }
        if (i > last)
            out.append(p + last, i - last);
        out.append(rep, rlen);
        last = i + 1;
    }
    if (n > last)
        out.append(p + last, n - last);
}

void appendXmlEscapedAttr(QByteArray &out, const QByteArray &s)
{
    for (int i = 0; i < s.size(); ++i) {
        const char c = s.at(i);
        if (c == '&')
            out += "&amp;";
        else if (c == '<')
            out += "&lt;";
        else if (c == '>')
            out += "&gt;";
        else if (c == '"')
            out += "&quot;";
        else if (c == '\'')
            out += "&apos;";
        else
            out.append(c);
    }
}

// 行内原始 HTML（<b> / <img> 等）在旧路径由 HtmlCompat 处理，直出路径遇到
// 类似标签就回退，避免把标签当普通文字写进 Word。
bool hasHtmlTagLike(const char *p, int n)
{
    for (int i = 0; i < n; ++i) {
        if (p[i] != '<' || i + 1 >= n)
            continue;
        const unsigned char nx = static_cast<unsigned char>(p[i + 1]);
        if (nx == '!' || nx == '/' || (nx >= 'a' && nx <= 'z') || (nx >= 'A' && nx <= 'Z')) {
            for (int j = i + 1; j < n && j < i + 80; ++j) {
                if (p[j] == '>')
                    return true;
            }
        }
    }
    return false;
}

QByteArray decodeHtmlEntity(const char *s, int n)
{
    if (n < 3 || s[0] != '&' || s[n - 1] != ';')
        return QByteArray(s, n);
    if (s[1] == '#') {
        bool ok = false;
        uint code = 0;
        if (n > 3 && (s[2] == 'x' || s[2] == 'X'))
            code = QString::fromLatin1(s + 3, n - 4).toUInt(&ok, 16);
        else
            code = QString::fromLatin1(s + 2, n - 3).toUInt(&ok, 10);
        if (ok && code > 0 && code <= 0x10FFFF) {
            QByteArray utf8;
            if (code < 0x80) {
                utf8.append(char(code));
            } else if (code < 0x800) {
                utf8.append(char(0xC0 | (code >> 6)));
                utf8.append(char(0x80 | (code & 0x3F)));
            } else if (code < 0x10000) {
                utf8.append(char(0xE0 | (code >> 12)));
                utf8.append(char(0x80 | ((code >> 6) & 0x3F)));
                utf8.append(char(0x80 | (code & 0x3F)));
            } else {
                utf8.append(char(0xF0 | (code >> 18)));
                utf8.append(char(0x80 | ((code >> 12) & 0x3F)));
                utf8.append(char(0x80 | ((code >> 6) & 0x3F)));
                utf8.append(char(0x80 | (code & 0x3F)));
            }
            return utf8;
        }
        return QByteArray(s, n);
    }
    const QByteArray name(s + 1, n - 2);
    if (name == "amp") return QByteArray("&");
    if (name == "lt") return QByteArray("<");
    if (name == "gt") return QByteArray(">");
    if (name == "quot") return QByteArray("\"");
    if (name == "apos") return QByteArray("'");
    if (name == "nbsp") return QByteArray("\xC2\xA0");
    return QByteArray(s, n);
}

QString resolveFastHref(const QString &href, const QUrl &base)
{
    const QString s = href.trimmed();
    if (s.startsWith(QLatin1Char('#')))
        return s;
    if (s.startsWith(QLatin1String("http://")) || s.startsWith(QLatin1String("https://"))
        || s.startsWith(QLatin1String("mailto:")) || s.startsWith(QLatin1String("file:"))
        || s.startsWith(QLatin1String("ftp:"))) {
        return s;
    }
    QUrl u(s);
    if (u.isRelative() && base.isValid())
        u = base.resolved(u);
    return u.toString();
}

struct FastRunState
{
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    bool code = false;
    bool mark = false;
    bool sup = false;
    bool sub = false;
    bool link = false;
};

struct FastListState
{
    bool ordered = false;
    unsigned next = 1;
};

struct FastLiState
{
    QString prefix;
    int level = 1;
    bool pending = true;
};

struct FastState
{
    const RenderTheme *theme = nullptr;
    QUrl base;
    Ctx *ctx = nullptr;
    QByteArray out;

    bool parActive = false;
    int parKind = 0;          // 0 普通段落 / 1 标题 / 2 代码行
    int parLevel = 0;
    QByteArray parRuns;
    QString parPrefix;
    int parListLevel = 0;
    int parQuoteDepth = 0;
    bool parForceBold = false;
    QByteArray parAlign;
    QByteArray parBuf;        // 以下三个只用于表格

    QByteArray cellBuf;
    QByteArray rowBuf;
    QByteArray tableBuf;
    bool inTable = false;
    bool inCell = false;
    bool cellHeader = false;
    QByteArray cellAlign;
    int tableRow = 0;

    QVector<FastListState> lists;
    QVector<FastLiState> lis;
    int quoteDepth = 0;

    bool inCodeBlock = false;
    QByteArray codeBuf;

    FastRunState rs;
    QVector<FastRunState> spanStack;
    QVector<QByteArray> spanClosers;

    int localHeadings = 0;
    int headingOffset = 0;
    bool needAnchors = false;
    bool failed = false;

    int oldRelCount = 0;
    int oldLinkCount = 0;
    int oldNextBookmarkId = 1;
    QStringList addedHyperlinks;
    QStringList addedBookmarks;
};

int halfPointsFromPx(qreal px)
{
    return qMax(8, qRound(px * 1.5));
}

void fastFail(FastState &st)
{
    st.failed = true;
}

void fastCloseParagraph(FastState &st);

QByteArray fastRunPr(const FastState &st)
{
    const RenderTheme &t = *st.theme;
    const FastRunState &rs = st.rs;
    const bool heading = st.parKind == 1;
    const bool codeBlock = st.parKind == 2;
    const bool bold = rs.bold || heading || st.parForceBold;
    const bool italic = rs.italic;
    const bool underline = rs.underline || rs.link;
    const bool strike = rs.strike;
    const bool code = rs.code || codeBlock;

    QByteArray rPr;
    QString family;
    if (code) {
        family = t.monoFamily.isEmpty() ? QStringLiteral("Consolas") : t.monoFamily;
        if (family == t.bodyFamily)
            family.clear();
    }
    if (!family.isEmpty()) {
        const QByteArray fam = family.toUtf8();
        rPr += "<w:rFonts w:ascii=\"";
        appendXmlEscapedAttr(rPr, fam);
        rPr += "\" w:hAnsi=\"";
        appendXmlEscapedAttr(rPr, fam);
        rPr += "\" w:eastAsia=\"";
        appendXmlEscapedAttr(rPr, fam);
        rPr += "\" w:cs=\"";
        appendXmlEscapedAttr(rPr, fam);
        rPr += "\"/>";
    }
    if (bold)
        rPr += "<w:b/>";
    if (italic)
        rPr += "<w:i/>";
    if (strike)
        rPr += "<w:strike/>";

    QColor color;
    bool hasColor = false;
    if (rs.code) {
        color = t.inlineCodeText;
        hasColor = true;
    } else if (codeBlock) {
        color = t.codeText;
        hasColor = true;
    } else if (rs.link) {
        color = t.link;
        hasColor = true;
    } else if (st.parQuoteDepth > 0) {
        color = t.quoteText;
        hasColor = true;
    }
    if (hasColor && color.isValid() && colorHex(color) != colorHex(t.text))
        rPr += "<w:color w:val=\"" + colorHex(color).toLatin1() + "\"/>";

    int half = 0;
    if (heading) {
        static const double scale[7] = { 0, 1.5, 1.375, 1.25, 1.125, 1.0625, 1.0 };
        const int lv = qBound(1, st.parLevel, 6);
        const int px = qMax(12, int(qRound(t.bodySize * scale[lv])));
        half = halfPointsFromPx(px);
    } else if (codeBlock) {
        half = halfPointsFromPx(qMax(10, t.codeSize));
    } else if (rs.code) {
        half = halfPointsFromPx(qMax(10, int(qRound(t.bodySize * 0.9))));
    }
    if (half > 0) {
        const QByteArray hs = QByteArray::number(half);
        rPr += "<w:sz w:val=\"" + hs + "\"/><w:szCs w:val=\"" + hs + "\"/>";
    }
    if (underline)
        rPr += "<w:u w:val=\"single\"/>";
    if (rs.code) {
        const QString bg = colorHex(t.inlineCodeBg);
        if (bg != QStringLiteral("FFFFFF"))
            rPr += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + bg.toLatin1() + "\"/>";
    } else if (rs.mark) {
        rPr += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\""
               + colorHex(t.tableHeaderBg).toLatin1() + "\"/>";
    }
    if (rs.sup)
        rPr += "<w:vertAlign w:val=\"superscript\"/>";
    else if (rs.sub)
        rPr += "<w:vertAlign w:val=\"subscript\"/>";
    return rPr;
}

void fastAppendTextBytes(FastState &st, const char *p, int n, bool forceBold = false)
{
    if (n <= 0)
        return;
    if (!st.parActive) {
        st.parActive = true;
        st.parKind = 0;
        st.parLevel = 0;
        st.parRuns.clear();
        st.parPrefix.clear();
        st.parListLevel = 0;
        st.parQuoteDepth = st.quoteDepth;
        st.parForceBold = false;
        st.parAlign.clear();
        if (st.inCell) {
            st.parForceBold = st.cellHeader;
            st.parAlign = st.cellAlign;
        } else if (!st.lis.isEmpty()) {
            FastLiState &li = st.lis.last();
            st.parListLevel = li.level;
            if (li.pending) {
                st.parPrefix = li.prefix;
                li.pending = false;
            }
        }
    }
    if (forceBold)
        st.parForceBold = true;
    const QByteArray rPr = fastRunPr(st);
    st.parRuns += "<w:r>";
    if (!rPr.isEmpty()) {
        st.parRuns += "<w:rPr>";
        st.parRuns += rPr;
        st.parRuns += "</w:rPr>";
    }
    st.parRuns += "<w:t xml:space=\"preserve\">";
    appendXmlEscapedText(st.parRuns, p, n);
    st.parRuns += "</w:t></w:r>";
}

void fastStartParagraph(FastState &st, int kind, int level = 0)
{
    if (st.parActive)
        fastCloseParagraph(st);
    st.parActive = true;
    st.parKind = kind;
    st.parLevel = level;
    st.parRuns.clear();
    st.parPrefix.clear();
    st.parListLevel = 0;
    st.parQuoteDepth = st.quoteDepth;
    st.parForceBold = false;
    st.parAlign.clear();
    if (st.inCell) {
        st.parForceBold = st.cellHeader;
        st.parAlign = st.cellAlign;
    } else if (!st.lis.isEmpty()) {
        FastLiState &li = st.lis.last();
        st.parListLevel = li.level;
        if (li.pending) {
            st.parPrefix = li.prefix;
            li.pending = false;
        }
    }
}

void fastCloseParagraph(FastState &st)
{
    if (!st.parActive)
        return;
    const RenderTheme &t = *st.theme;
    QByteArray pPr;
    if (st.parKind == 1) {
        pPr += "<w:spacing w:before=\"";
        pPr += (st.parLevel == 1 ? "360" : "240");
        pPr += "\" w:after=\"140\"/>";
    } else if (st.parKind == 2) {
        const QString bg = colorHex(t.codeBg);
        if (bg != QStringLiteral("FFFFFF"))
            pPr += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + bg.toLatin1() + "\"/>";
        pPr += "<w:spacing w:before=\"0\" w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/>";
    }

    if (st.parQuoteDepth > 0) {
        pPr += "<w:pBdr><w:left w:val=\"single\" w:sz=\"18\" w:space=\"8\" w:color=\""
               + colorHex(t.quoteBar).toLatin1() + "\"/></w:pBdr>";
        const QString bg = colorHex(t.quoteBg);
        if (bg != QStringLiteral("FFFFFF"))
            pPr += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + bg.toLatin1() + "\"/>";
    }

    int leftTwips = st.parQuoteDepth * 360;
    bool hanging = false;
    if (st.parListLevel > 0) {
        leftTwips += st.parListLevel * 360;
        hanging = !st.parPrefix.isEmpty();
    }
    if (leftTwips > 0) {
        pPr += "<w:ind w:left=\"" + QByteArray::number(leftTwips) + "\"";
        if (hanging)
            pPr += " w:hanging=\"240\"";
        pPr += "/>";
    }
    if (!st.parAlign.isEmpty()) {
        pPr += "<w:jc w:val=\"";
        pPr += st.parAlign;
        pPr += "\"/>";
    }

    QByteArray bmStart;
    QByteArray bmEnd;
    if (st.parKind == 1) {
        ++st.localHeadings;
        if (st.needAnchors) {
            const QByteArray name = "lmtoc_" + QByteArray::number(st.headingOffset + st.localHeadings);
            const QString qname = QString::fromLatin1(name);
            int id = 0;
            const auto it = st.ctx->bookmarkIds.constFind(qname);
            if (it == st.ctx->bookmarkIds.constEnd()) {
                id = st.ctx->nextBookmarkId++;
                st.ctx->bookmarkIds.insert(qname, id);
                st.addedBookmarks.append(qname);
            } else {
                id = it.value();
            }
            bmStart = "<w:bookmarkStart w:id=\"" + QByteArray::number(id) + "\" w:name=\"" + name + "\"/>";
            bmEnd = "<w:bookmarkEnd w:id=\"" + QByteArray::number(id) + "\"/>";
        }
    }

    QByteArray p;
    p += "<w:p>";
    if (!pPr.isEmpty()) {
        p += "<w:pPr>";
        p += pPr;
        p += "</w:pPr>";
    }
    p += bmStart;
    if (!st.parPrefix.isEmpty()) {
        const QByteArray prefixUtf8 = st.parPrefix.toUtf8();
        p += "<w:r><w:t xml:space=\"preserve\">";
        appendXmlEscapedText(p, prefixUtf8.constData(), prefixUtf8.size());
        p += "</w:t></w:r>";
    }
    p += st.parRuns;
    p += bmEnd;
    p += "</w:p>";
    if (st.inCell)
        st.cellBuf += p;
    else
        st.out += p;
    st.parActive = false;
    st.parRuns.clear();
    st.parPrefix.clear();
}

void fastEmitHr(FastState &st)
{
    const RenderTheme &t = *st.theme;
    st.out += "<w:p><w:pPr><w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\" w:space=\"1\" w:color=\"";
    st.out += colorHex(t.border).toLatin1();
    st.out += "\"/></w:pBdr><w:spacing w:before=\"120\" w:after=\"120\"/></w:pPr></w:p>";
}

void fastEmitCodeBlock(FastState &st)
{
    const QByteArray &buf = st.codeBuf;
    int n = buf.size();
    if (n > 0 && buf.at(n - 1) == '\n')
        --n;
    int start = 0;
    bool any = false;
    while (start <= n) {
        int nl = buf.indexOf('\n', start);
        if (nl < 0 || nl > n)
            nl = n;
        fastStartParagraph(st, 2);
        const QByteArray rPr = fastRunPr(st);
        st.parRuns += "<w:r>";
        if (!rPr.isEmpty()) {
            st.parRuns += "<w:rPr>";
            st.parRuns += rPr;
            st.parRuns += "</w:rPr>";
        }
        st.parRuns += "<w:t xml:space=\"preserve\">";
        appendXmlEscapedText(st.parRuns, buf.constData() + start, nl - start);
        st.parRuns += "</w:t></w:r>";
        fastCloseParagraph(st);
        any = true;
        if (nl >= n)
            break;
        start = nl + 1;
    }
    if (!any) {
        fastStartParagraph(st, 2);
        fastCloseParagraph(st);
    }
    st.codeBuf.clear();
}

int fastEnterBlock(MD_BLOCKTYPE type, void *detail, void *userdata)
{
    auto &st = *static_cast<FastState *>(userdata);
    if (st.failed)
        return 1;
    switch (type) {
    case MD_BLOCK_DOC:
        break;
    case MD_BLOCK_P:
        fastStartParagraph(st, 0);
        break;
    case MD_BLOCK_H: {
        if (st.inCell) {
            fastFail(st);
            return 1;
        }
        fastCloseParagraph(st);
        int level = 1;
        if (detail)
            level = qBound(1, int(static_cast<MD_BLOCK_H_DETAIL *>(detail)->level), 6);
        fastStartParagraph(st, 1, level);
        break;
    }
    case MD_BLOCK_HR:
        if (st.inCell) {
            fastFail(st);
            return 1;
        }
        fastCloseParagraph(st);
        fastEmitHr(st);
        break;
    case MD_BLOCK_QUOTE:
        if (st.inCell) {
            fastFail(st);
            return 1;
        }
        fastCloseParagraph(st);
        ++st.quoteDepth;
        break;
    case MD_BLOCK_UL:
    case MD_BLOCK_OL: {
        if (st.inCell) {
            fastFail(st);
            return 1;
        }
        fastCloseParagraph(st);
        FastListState ls;
        ls.ordered = (type == MD_BLOCK_OL);
        if (ls.ordered && detail)
            ls.next = static_cast<MD_BLOCK_OL_DETAIL *>(detail)->start;
        st.lists.append(ls);
        break;
    }
    case MD_BLOCK_LI: {
        if (st.inCell || st.lists.isEmpty()) {
            fastFail(st);
            return 1;
        }
        auto *li = static_cast<MD_BLOCK_LI_DETAIL *>(detail);
        if (li && li->is_task) {
            fastFail(st);
            return 1;
        }
        FastListState &ls = st.lists.last();
        FastLiState item;
        item.level = st.lists.size();
        if (ls.ordered) {
            item.prefix = QStringLiteral("%1. ").arg(ls.next++);
        } else {
            item.prefix = QStringLiteral("• ");
        }
        st.lis.append(item);
        break;
    }
    case MD_BLOCK_CODE:
        if (st.inCell) {
            fastFail(st);
            return 1;
        }
        fastCloseParagraph(st);
        st.inCodeBlock = true;
        st.codeBuf.clear();
        break;
    case MD_BLOCK_TABLE:
        if (st.inCell || st.inTable) {
            fastFail(st);
            return 1;
        }
        fastCloseParagraph(st);
        st.inTable = true;
        st.tableRow = 0;
        st.tableBuf.clear();
        st.tableBuf += "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>"
                      "<w:tblBorders>"
                      "<w:top w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
                      "<w:left w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
                      "<w:bottom w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
                      "<w:right w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
                      "<w:insideH w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
                      "<w:insideV w:val=\"single\" w:sz=\"4\" w:color=\"BFBFBF\"/>"
                      "</w:tblBorders></w:tblPr>";
        break;
    case MD_BLOCK_THEAD:
    case MD_BLOCK_TBODY:
        break;
    case MD_BLOCK_TR:
        if (!st.inTable) {
            fastFail(st);
            return 1;
        }
        ++st.tableRow;
        st.rowBuf.clear();
        break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        if (!st.inTable || st.inCell) {
            fastFail(st);
            return 1;
        }
        fastCloseParagraph(st);
        st.inCell = true;
        st.cellHeader = (type == MD_BLOCK_TH);
        st.cellBuf.clear();
        st.cellAlign = "center";
        if (detail) {
            switch (static_cast<MD_BLOCK_TD_DETAIL *>(detail)->align) {
            case MD_ALIGN_LEFT: st.cellAlign = "left"; break;
            case MD_ALIGN_RIGHT: st.cellAlign = "right"; break;
            case MD_ALIGN_CENTER:
            default: st.cellAlign = "center"; break;
            }
        }
        break;
    case MD_BLOCK_BLANK:
        break;
    case MD_BLOCK_HTML:
    case MD_BLOCK_FOOTNOTE_DEF_SECTION:
    case MD_BLOCK_FOOTNOTE_DEF:
    case MD_BLOCK_ADMONITION:
    default:
        fastFail(st);
        return 1;
    }
    return 0;
}

int fastLeaveBlock(MD_BLOCKTYPE type, void *detail, void *userdata)
{
    Q_UNUSED(detail);
    auto &st = *static_cast<FastState *>(userdata);
    if (st.failed)
        return 1;
    switch (type) {
    case MD_BLOCK_DOC:
        break;
    case MD_BLOCK_P:
    case MD_BLOCK_H:
        fastCloseParagraph(st);
        break;
    case MD_BLOCK_QUOTE:
        fastCloseParagraph(st);
        if (st.quoteDepth > 0)
            --st.quoteDepth;
        break;
    case MD_BLOCK_UL:
    case MD_BLOCK_OL:
        fastCloseParagraph(st);
        if (!st.lists.isEmpty())
            st.lists.removeLast();
        break;
    case MD_BLOCK_LI:
        fastCloseParagraph(st);
        if (!st.lis.isEmpty())
            st.lis.removeLast();
        break;
    case MD_BLOCK_CODE:
        st.inCodeBlock = false;
        fastEmitCodeBlock(st);
        break;
    case MD_BLOCK_HR:
    case MD_BLOCK_THEAD:
    case MD_BLOCK_TBODY:
    case MD_BLOCK_BLANK:
        break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        fastCloseParagraph(st);
        if (st.inCell) {
            if (st.cellBuf.isEmpty())
                st.cellBuf = "<w:p/>";
            QByteArray tcPr;
            if (st.cellHeader) {
                tcPr += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"";
                tcPr += colorHex(st.theme->tableHeaderBg).toLatin1();
                tcPr += "\"/>";
            }
            st.rowBuf += "<w:tc><w:tcPr>";
            st.rowBuf += tcPr;
            st.rowBuf += "</w:tcPr>";
            st.rowBuf += st.cellBuf;
            st.rowBuf += "</w:tc>";
            st.cellBuf.clear();
            st.inCell = false;
            st.cellHeader = false;
        }
        break;
    case MD_BLOCK_TR:
        if (!st.inTable) {
            fastFail(st);
            return 1;
        }
        st.tableBuf += "<w:tr>";
        st.tableBuf += st.rowBuf;
        st.tableBuf += "</w:tr>";
        st.rowBuf.clear();
        break;
    case MD_BLOCK_TABLE:
        if (!st.inTable) {
            fastFail(st);
            return 1;
        }
        st.tableBuf += "</w:tbl>";
        st.out += st.tableBuf;
        st.out += "<w:p/>";
        st.tableBuf.clear();
        st.inTable = false;
        break;
    default:
        fastFail(st);
        return 1;
    }
    return 0;
}

int fastEnterSpan(MD_SPANTYPE type, void *detail, void *userdata)
{
    auto &st = *static_cast<FastState *>(userdata);
    if (st.failed)
        return 1;
    st.spanStack.append(st.rs);
    st.spanClosers.append(QByteArray());
    switch (type) {
    case MD_SPAN_EM:
        st.rs.italic = true;
        break;
    case MD_SPAN_STRONG:
        st.rs.bold = true;
        break;
    case MD_SPAN_A: {
        auto *a = static_cast<MD_SPAN_A_DETAIL *>(detail);
        if (!a) {
            fastFail(st);
            return 1;
        }
        const QString href = resolveFastHref(
                QString::fromUtf8(a->href.text, int(a->href.size)), st.base);
        st.rs.link = true;
        if (!st.parActive)
            fastStartParagraph(st, 0);
        if (href.startsWith(QLatin1String("http://")) || href.startsWith(QLatin1String("https://"))
            || href.startsWith(QLatin1String("mailto:"))) {
            const bool existed = st.ctx->hyperlinkIds.contains(href);
            const QString id = st.ctx->addHyperlink(href);
            if (!existed)
                st.addedHyperlinks.append(href);
            QByteArray open = "<w:hyperlink r:id=\"";
            appendXmlEscapedAttr(open, id.toUtf8());
            open += "\">";
            st.parRuns += open;
            st.spanClosers.last() = "</w:hyperlink>";
        } else if (href.startsWith(QLatin1Char('#')) && href.mid(1).startsWith(QLatin1String("lmtoc_"))) {
            QByteArray open = "<w:hyperlink w:anchor=\"";
            appendXmlEscapedAttr(open, href.mid(1).toUtf8());
            open += "\" w:history=\"1\">";
            st.parRuns += open;
            st.spanClosers.last() = "</w:hyperlink>";
        }
        break;
    }
    case MD_SPAN_CODE:
        st.rs.code = true;
        break;
    case MD_SPAN_DEL:
        st.rs.strike = true;
        break;
    case MD_SPAN_INS:
    case MD_SPAN_U:
        st.rs.underline = true;
        break;
    case MD_SPAN_MARK:
        st.rs.mark = true;
        break;
    case MD_SPAN_SUPERSCRIPT:
        st.rs.sup = true;
        break;
    case MD_SPAN_SUBSCRIPT:
        st.rs.sub = true;
        break;
    case MD_SPAN_IMG:
    case MD_SPAN_LATEXMATH:
    case MD_SPAN_LATEXMATH_DISPLAY:
    case MD_SPAN_WIKILINK:
    case MD_SPAN_FOOTNOTE_REF:
    case MD_SPAN_SPOILER:
    default:
        fastFail(st);
        return 1;
    }
    return 0;
}

int fastLeaveSpan(MD_SPANTYPE type, void *detail, void *userdata)
{
    Q_UNUSED(type);
    Q_UNUSED(detail);
    auto &st = *static_cast<FastState *>(userdata);
    if (st.failed)
        return 1;
    if (!st.spanStack.isEmpty()) {
        st.rs = st.spanStack.takeLast();
    }
    if (!st.spanClosers.isEmpty()) {
        const QByteArray close = st.spanClosers.takeLast();
        if (!close.isEmpty())
            st.parRuns += close;
    }
    return 0;
}

int fastOnText(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *userdata)
{
    auto &st = *static_cast<FastState *>(userdata);
    if (st.failed)
        return 1;
    if (type == MD_TEXT_NULLCHAR) {
        if (st.inCodeBlock)
            st.codeBuf += "\xEF\xBF\xBD";
        else
            fastAppendTextBytes(st, "\xEF\xBF\xBD", 3);
        return 0;
    }
    if (st.inCodeBlock) {
        if (type == MD_TEXT_CODE || type == MD_TEXT_NORMAL || type == MD_TEXT_LATEXMATH)
            st.codeBuf.append(text, int(size));
        return 0;
    }
    switch (type) {
    case MD_TEXT_NORMAL:
        if (hasHtmlTagLike(text, int(size))) {
            fastFail(st);
            return 1;
        }
        fastAppendTextBytes(st, text, int(size));
        break;
    case MD_TEXT_BR:
    case MD_TEXT_SOFTBR:
        if (!st.parActive)
            fastStartParagraph(st, 0);
        st.parRuns += "<w:r><w:br/></w:r>";
        break;
    case MD_TEXT_ENTITY: {
        const QByteArray decoded = decodeHtmlEntity(text, int(size));
        fastAppendTextBytes(st, decoded.constData(), int(decoded.size()));
        break;
    }
    case MD_TEXT_CODE:
        fastAppendTextBytes(st, text, int(size));
        break;
    case MD_TEXT_HTML:
        break;
    case MD_TEXT_LATEXMATH:
    default:
        fastFail(st);
        return 1;
    }
    return 0;
}

void fastRollback(FastState &st)
{
    Ctx *ctx = st.ctx;
    if (!ctx)
        return;
    if (ctx->rels.size() > st.oldRelCount)
        ctx->rels.resize(st.oldRelCount);
    ctx->linkCount = st.oldLinkCount;
    ctx->nextBookmarkId = st.oldNextBookmarkId;
    for (const QString &k : st.addedHyperlinks)
        ctx->hyperlinkIds.remove(k);
    for (const QString &b : st.addedBookmarks)
        ctx->bookmarkIds.remove(b);
}

bool fastChunkToXml(const QString &chunk, const RenderTheme &theme, const QUrl &baseUrl,
                    int headingOffset, bool needAnchors, Ctx *ctx, int *headingCount)
{
    if (headingCount)
        *headingCount = 0;
    // 含目录占位符（需要注入整份目录列表）或 7~9 级标题（需先折叠成 6 级）
    // 的块直接走旧路径，保证与预览 / PDF 行为一致。
    if (chunk.contains(QLatin1String("LITEMARKTOCTOKEN"))
        || chunk.contains(QLatin1String("#######"))) {
        return false;
    }
    FastState st;
    st.theme = &theme;
    st.base = baseUrl;
    st.ctx = ctx;
    st.headingOffset = headingOffset;
    st.needAnchors = needAnchors;
    st.oldRelCount = ctx->rels.size();
    st.oldLinkCount = ctx->linkCount;
    st.oldNextBookmarkId = ctx->nextBookmarkId;

    const QByteArray utf8 = chunk.toUtf8();
    MD_PARSER parser{};
    parser.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTMLBLOCKS | MD_FLAG_NOHTMLSPANS;
    parser.enter_block = &fastEnterBlock;
    parser.leave_block = &fastLeaveBlock;
    parser.enter_span = &fastEnterSpan;
    parser.leave_span = &fastLeaveSpan;
    parser.text = &fastOnText;
    const int rc = md_parse(utf8.constData(), MD_SIZE(utf8.size()), &parser, &st);
    if (rc != 0 || st.failed) {
        fastRollback(st);
        return false;
    }
    ctx->appendXmlBytes(st.out);
    if (headingCount)
        *headingCount = st.localHeadings;
    return true;
}

bool DocxWriter::writeFromMarkdown(const QString &markdown, const RenderTheme &theme,
                                   const QUrl &baseUrl, const QString &mermaidOutDir,
                                   const QString &outPath, QString *error,
                                   const std::function<void(qreal)> &progress,
                                   const std::atomic_bool *cancel, bool *canceled)
{
    if (canceled)
        *canceled = false;
    if (progress)
        progress(0.0);

    QString replaced = MermaidExport::replaceBlocksWithImages(markdown, theme, mermaidOutDir,
                                                              600.0, 2.5);
    debugDocxMem("after-mermaid");
    QStringList tocTitles;
    replaced = TocExport::prepareMarkdown(replaced, &tocTitles);
    debugDocxMem("after-prepare");
    // 没有目录占位符时不需要全篇扫描标题；injectIntoHtml 会用每块自己的标题兜底。
    const QVector<TocExport::Heading> headings = tocTitles.isEmpty()
            ? QVector<TocExport::Heading>()
            : TocExport::collectHeadings(replaced);
    debugDocxMem("after-headings");

    // 大文档按顶层空行分块（256K 字符/块），逐块流式处理，不再把整篇复制成
    // QVector<QString>（500MB 文档能省下约 1GB 常驻内存）。
    const qint64 totalChars = qMax<qint64>(1, replaced.size());
    if (progress)
        progress(0.02);

    bool wasCanceled = false;
    qint64 msFast = 0, msRender = 0, msInject = 0, msSetHtml = 0, msWalk = 0;
    int chunkCount = 0, fastChunks = 0, slowChunks = 0;
    QElapsedTimer profTimer;
    const bool prof = qEnvironmentVariableIsSet("LITEMARK_DOCX_DEBUG_MEM");
    const bool needAnchors = !tocTitles.isEmpty();
    const bool ok = writeDocxStream(outPath, [&](Ctx &ctx) -> bool {
        qint64 doneChars = 0;
        int headingCursor = 0;
        const bool iterOk = forEachMarkdownExportChunk(
                replaced, 256 * 1024, 0, [&](const QString &chunk) -> bool {
            if (cancel && cancel->load(std::memory_order_relaxed)) {
                wasCanceled = true;
                return false;
            }
            bool blank = true;
            for (const QChar c : chunk) {
                if (!c.isSpace()) {
                    blank = false;
                    break;
                }
            }
            if (blank) {
                doneChars += chunk.size();
                if (progress) {
                    progress(0.02 + 0.96 * qBound<qreal>(
                            0.0, qreal(doneChars) / qreal(totalChars), 1.0));
                }
                return true;
            }
            ++chunkCount;
            int pieceHeadingCount = 0;
            if (prof)
                profTimer.start();
            const bool fast = fastChunkToXml(chunk, theme, baseUrl, headingCursor,
                                             needAnchors, &ctx, &pieceHeadingCount);
            if (prof) {
                msFast += profTimer.elapsed();
                profTimer.restart();
            }
            if (!fast) {
                ++slowChunks;
                QString html = MarkdownRenderer::toHtml(chunk, theme, baseUrl);
                if (prof) {
                    msRender += profTimer.elapsed();
                    profTimer.restart();
                }
                if (needAnchors) {
                    html = TocExport::injectIntoHtml(html, theme, headings, tocTitles,
                                                     headingCursor, &pieceHeadingCount);
                    if (prof) {
                        msInject += profTimer.elapsed();
                        profTimer.restart();
                    }
                } else {
                    pieceHeadingCount = 0;
                }
                QTextDocument doc;
                setupDoc(doc);
                doc.setHtml(html);
                if (prof) {
                    msSetHtml += profTimer.elapsed();
                    profTimer.restart();
                }
                html.clear();
                if (cancel && cancel->load(std::memory_order_relaxed)) {
                    wasCanceled = true;
                    return false;
                }
                walkFrame(doc.rootFrame(), 15, baseUrl, &ctx);
                ctx.flush();
                if (prof) {
                    msWalk += profTimer.elapsed();
                    profTimer.restart();
                }
            } else {
                ++fastChunks;
            }
            headingCursor += pieceHeadingCount;
            doneChars += chunk.size();
            if (progress) {
                progress(0.02 + 0.96 * qBound<qreal>(
                        0.0, qreal(doneChars) / qreal(totalChars), 1.0));
            }
            if (chunkCount > 0 && (chunkCount % 20 == 0))
                debugDocxMem("chunk");
            return true;
        });
        if (!iterOk) {
            if (canceled)
                *canceled = wasCanceled;
            if (error && error->isEmpty())
                *error = wasCanceled ? I18n::translate(QStringLiteral("已取消")) : I18n::translate(QStringLiteral("生成 DOCX 失败"));
            return false;
        }
        if (prof) {
            std::fprintf(stderr,
                         "docx-profile: chunks=%d fast=%d slow=%d fastMs=%lldms render=%lldms "
                         "inject=%lldms setHtml=%lldms walk=%lldms\n",
                         chunkCount, fastChunks, slowChunks,
                         static_cast<long long>(msFast),
                         static_cast<long long>(msRender),
                         static_cast<long long>(msInject),
                         static_cast<long long>(msSetHtml),
                         static_cast<long long>(msWalk));
            std::fflush(stderr);
        }
        debugDocxMem("after-loop");
        return true;
    }, error, &theme);

    if (!ok) {
        if (canceled)
            *canceled = wasCanceled;
        return false;
    }
    if (progress)
        progress(1.0);
    return true;
}

bool DocxWriter::writeFromHtml(const QString &html, const QUrl &baseUrl,
                               const QString &outPath, QString *error)
{
    return writeDocxStream(outPath, [&](Ctx &ctx) -> bool {
        QTextDocument doc;
        setupDoc(doc);
        doc.setHtml(html);
        walkFrame(doc.rootFrame(), 15, baseUrl, &ctx);
        return true;
    }, error);
}

} // namespace LiteMark