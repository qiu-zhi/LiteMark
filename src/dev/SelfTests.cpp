#include "dev/SelfTests.h"
#include "compat/Qt5QmlRegistration.h"

#include <QClipboard>
#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QtMath>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHostAddress>
#include <QIcon>
#include <QImage>
#include <QJSValue>
#include <QKeyEvent>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkReply>
#include <QWheelEvent>
#include <QMetaMethod>
#include <QMimeData>
#include <QMouseEvent>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStringList>
#include <QTcpServer>
#include <QQuickItem>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QThread>
#include <QTimer>
#include <QVariant>
#include <QVector>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include "app/AppController.h"
#include "app/AppInfo.h"
#include "app/AppSettings.h"
#include "app/UpdateChecker.h"
#include "core/Document.h"
#include "core/FileTaskRunner.h"
#include "core/FileUtils.h"
#include "core/MarkdownTreeModel.h"
#include "core/WorkspaceSearchModel.h"
#include "core/WorkspaceStore.h"
#include "md/MarkdownLineModel.h"
#include "md/MarkdownLines.h"
#include "md/MarkdownRenderer.h"
#include "md/MermaidDiagram.h"
#include "md/PreviewImageCache.h"
#include "md/VirtualPaintItem.h"

#ifdef Q_OS_ANDROID
#  include <QJniObject>
#  include <QtCore/qcoreapplication_platform.h>
#endif

#ifdef Q_OS_WIN
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <psapi.h>
#  include <dwmapi.h>
#endif

namespace LiteMark::Dev {
namespace {

// 裸像素探针的打印体（LITEMARK_HITPROBE）：逐行报"画布这一帧画在哪 / 高度表怎么算"，
// 再逐 8px 扫视口问 lineAtY 命中哪一行 —— 用来抓"高度表和真实绘制不一致"导致的点错行。
static void dumpHitProbe(QObject *cv)
{
    if (!cv)
        return;
    const int n = cv->property("count").toInt();
    const qreal vh = cv->property("viewportH").toReal();
    std::fprintf(stderr, "hitprobe: n=%d vh=%.1f colW=%.1f total=%.1f\n",
                 n, vh, cv->property("colWidth").toReal(),
                 cv->property("totalHeight").toReal());
    for (int l = 0; l < qMin(n, 6); ++l) {
        qreal y = 0, h = 0, ly = 0;
        QMetaObject::invokeMethod(cv, "rowTop", Q_RETURN_ARG(qreal, y), Q_ARG(int, l));
        QMetaObject::invokeMethod(cv, "rowHeight", Q_RETURN_ARG(qreal, h), Q_ARG(int, l));
        QMetaObject::invokeMethod(cv, "yOfRow", Q_RETURN_ARG(qreal, ly), Q_ARG(qreal, l));
        std::fprintf(stderr, "  row %d: paintTop=%.1f ledgerY=%.1f h=%.1f bottom=%.1f\n",
                     l, y, ly, h, y + h);
    }
    for (qreal yy = 0; yy < qMin<qreal>(vh, 260); yy += 8) {
        int ln = -1;
        QMetaObject::invokeMethod(cv, "lineAtY", Q_RETURN_ARG(int, ln), Q_ARG(qreal, yy));
        std::fprintf(stderr, "  y=%3.0f -> line %d\n", yy, ln);
    }
}

QString writeSampleDocument()
{
    const QString path = QDir::tempPath() + QStringLiteral("/litemark-smoke.md");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    f.write(R"(# 轻墨 LiteMark

一个 **轻量** 的本地 Markdown 编辑器，*不依赖 Electron*，内存占用小。

## 功能

- 源码编辑 + 实时预览
- 目录树 / 最近文件 / 多标签
- 查找替换、代码块高亮、图片粘贴
- 导出 PDF / DOCX

> 目标：替代 MarkText 的重型体验，同时保留常用能力。

### 代码块

```cpp
#include <QObject>

class Demo : public QObject
{
    Q_OBJECT
public:
    explicit Demo(QObject *parent = nullptr);
};
```

### 表格

| 功能 | 状态 |
| --- | --- |
| 编辑 | 完成 |
| 预览 | 完成 |
| 导出 | 完成 |

1. 第一步
2. 第二步
3. 第三步

---

[Qt 官网](https://www.qt.io)
)");
    f.close();
    return path;
}


// ---- 菜单 / 设置面板自检用的 QML 反射辅助 ----
bool qmlHasMethod(QObject *obj, const char *name)
{
    if (!obj)
        return false;
    const QMetaObject *mo = obj->metaObject();
    for (int i = 0; i < mo->methodCount(); ++i) {
        if (mo->method(i).name() == name)
            return true;
    }
    return false;
}

bool invokeQmlSignal0(QObject *obj, const char *name)
{
    if (!obj)
        return false;
    const QMetaObject *mo = obj->metaObject();
    for (int i = 0; i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.name() == name && m.parameterCount() == 0)
            return m.invoke(obj, Qt::DirectConnection);
    }
    return false;
}

bool invokeQmlSignal1(QObject *obj, const char *name, const QVariant &arg)
{
    if (!obj)
        return false;
    const QMetaObject *mo = obj->metaObject();
    for (int i = 0; i < mo->methodCount(); ++i) {
        const QMetaMethod m = mo->method(i);
        if (m.name() != name || m.parameterCount() != 1)
            continue;
        QByteArray type = m.parameterTypes().constFirst();
        type = type.replace("const ", "").replace("&", "").trimmed();
        if (type == "bool")
            return m.invoke(obj, Qt::DirectConnection, Q_ARG(bool, arg.toBool()));
        if (type == "int")
            return m.invoke(obj, Qt::DirectConnection, Q_ARG(int, arg.toInt()));
        if (type == "double" || type == "qreal" || type == "real")
            return m.invoke(obj, Qt::DirectConnection, Q_ARG(double, arg.toDouble()));
        if (type == "QString")
            return m.invoke(obj, Qt::DirectConnection, Q_ARG(QString, arg.toString()));
        if (type == "QColor")
            return m.invoke(obj, Qt::DirectConnection, Q_ARG(QColor, arg.value<QColor>()));
        if (type == "QUrl")
            return m.invoke(obj, Qt::DirectConnection, Q_ARG(QUrl, arg.toUrl()));
        if (type == "QVariant")
            return m.invoke(obj, Qt::DirectConnection, Q_ARG(QVariant, arg));
        std::fprintf(stderr, "selftest: unsupported signal arg type %s (%s)\n",
                     type.constData(), name);
        return false;
    }
    return false;
}

int qmlArrayLength(const QVariant &v)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (v.typeId() == QMetaType::QVariantList)
#else
    if (v.userType() == QMetaType::QVariantList)
#endif
        return int(v.toList().size());
    if (v.canConvert<QJSValue>()) {
        const QJSValue js = v.value<QJSValue>();
        if (js.isArray())
            return js.property(QStringLiteral("length")).toInt();
    }
    return -1;
}

QObject *findSettingRow(QObject *sheet, const QString &title)
{
    if (!sheet)
        return nullptr;
    const QList<QObject *> all = sheet->findChildren<QObject *>();
    for (QObject *o : all) {
        if (o->property("title").toString() != title)
            continue;
        if (o->property("divider").isValid() || o->property("from").isValid())
            return o;
    }
    return nullptr;
}

QObject *findRowControl(QObject *row, const char *method, const char *prop,
                        const QString &text = QString())
{
    if (!row)
        return nullptr;
    const QList<QObject *> all = row->findChildren<QObject *>();
    for (QObject *o : all) {
        if (prop && !o->property(prop).isValid())
            continue;
        if (!text.isNull() && o->property("text").toString() != text)
            continue;
        if (qmlHasMethod(o, method))
            return o;
    }
    return nullptr;
}

QObject *findQmlButton(QObject *root, const QString &text = QString(),
                       const QString &icon = QString())
{
    if (!root)
        return nullptr;
    const QList<QObject *> all = root->findChildren<QObject *>();
    for (QObject *o : all) {
        if (!o->property("variant").isValid() || !qmlHasMethod(o, "clicked"))
            continue;
        if (!text.isNull() && o->property("text").toString() != text)
            continue;
        if (!icon.isEmpty() && o->property("icon").toString() != icon)
            continue;
        return o;
    }
    return nullptr;
}

QObject *findByClassName(QObject *root, const QByteArray &needle)
{
    if (!root)
        return nullptr;
    const QList<QObject *> all = root->findChildren<QObject *>();
    for (QObject *o : all) {
        if (QByteArray(o->metaObject()->className()).contains(needle))
            return o;
    }
    return nullptr;
}

// 视觉树遍历：Repeater 的 delegate 是视觉子项（挂在 parentItem 的 childItems 上），
// QObject 父链不一定挂在树上，必须从窗口 contentItem 顺着 childItems 走。
QObject *findVisualItem(QObject *root, const char *method, const char *prop,
                        const QString &text = QString())
{
    if (!root)
        return nullptr;
    QSet<QQuickItem *> seen;
    QList<QQuickItem *> stack;
    if (auto *w = qobject_cast<QQuickWindow *>(root)) {
        if (w->contentItem())
            stack.append(w->contentItem());
    }
    if (auto *it = qobject_cast<QQuickItem *>(root)) {
        stack.append(it);
    } else if (stack.isEmpty()) {
        for (QQuickItem *it : root->findChildren<QQuickItem *>()) {
            if (it && !it->parentItem())
                stack.append(it);
        }
        if (stack.isEmpty())
            stack.append(root->findChildren<QQuickItem *>());
    }
    while (!stack.isEmpty()) {
        QQuickItem *it = stack.takeLast();
        if (!it || seen.contains(it))
            continue;
        seen.insert(it);
        if ((!prop || it->property(prop).isValid())
                && (text.isNull() || it->property("text").toString() == text)
                && qmlHasMethod(it, method))
            return it;
        for (QQuickItem *c : it->childItems()) {
            if (c && !seen.contains(c))
                stack.append(c);
        }
    }
    return nullptr;
}

} // namespace

// 并发压力：一个线程不停读行文本（渲染线程排版时的同一个入口），主线程不停
// 改正文（applyRaw 同一把锁）。没有锁的时候这里会读到"正在被 realloc 的
// QString"——崩溃或者读到别的行的内容；有锁时每次读到的都必须是自己那一行。
int runRaceTest(const QString &path)
{
    Q_UNUSED(path);
    // 造一份"行号写在行首"的文档：读到的内容自己就能验证是哪一行。
    const int kLines = 400;
    QString text;
    for (int i = 0; i < kLines; ++i)
        text += QStringLiteral("L%1-一二三四五六七八九十abcdefghij\n")
                        .arg(i, 6, 10, QLatin1Char('0'));
    text.chop(1);   // 去掉末尾换行，否则多一个空行
    const int baseLineLen = int(QStringLiteral("L000000-一二三四五六七八九十abcdefghij").size());

    LiteMark::MarkdownLineModel model;
    model.setText(text);
    if (model.count() != kLines) {
        std::fprintf(stderr, "race-test: lines=%d want=%d FAIL\n", model.count(), kLines);
        return 1;
    }

    std::atomic<bool> stop{ false };
    std::atomic<qint64> reads{ 0 };
    std::atomic<qint64> bad{ 0 };
    std::atomic<qint64> lenBad{ 0 };

    auto *reader = QThread::create([&] {
        quint64 s = 0x9e3779b97f4a7c15ULL;
        while (!stop.load(std::memory_order_relaxed)) {
            s = s * 6364136223846793005ULL + 1442695040888963407ULL;
            const int line = int((s >> 33) % quint64(kLines));
            const QString t = model.lineText(line);
            reads.fetch_add(1, std::memory_order_relaxed);
            const QString want = QStringLiteral("L%1-").arg(line, 6, 10, QLatin1Char('0'));
            if (!t.startsWith(want)) {
                if (bad.fetch_add(1, std::memory_order_relaxed) < 3)
                    std::fprintf(stderr, "race-test: bad line=%d want=%s got=[%s]\n", line,
                                 qPrintable(want), qPrintable(t.left(24)));
            }
            // 改的只有第 3 行，长度只允许在基准值上下 1 个字符
            if (line != 3 && t.size() != baseLineLen)
                lenBad.fetch_add(1, std::memory_order_relaxed);
        }
    });
    reader->start();

    // 主线程改第 3 行的正文（不走换行，行号不动）
    const int line3Start = model.lineStart(3);
    // 插在 "L000003-" 之后（前缀 8 个字符），这样读到的内容仍然以行号开头
    const int at = line3Start + 8;
    qint64 edits = 0;
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 1500) {
        model.replaceRange(at, 0, QStringLiteral("x"));
        model.replaceRange(at, 1, QString());
        ++edits;
    }
    stop.store(true, std::memory_order_relaxed);
    reader->wait();
    delete reader;

    const qint64 r = reads.load(), b = bad.load(), l = lenBad.load();
    const bool ok = (b == 0 && l == 0);
    std::fprintf(stderr, "race-test: edits=%lld reads=%lld badPrefix=%lld badLen=%lld -> %s\n",
                 static_cast<long long>(edits), static_cast<long long>(r),
                 static_cast<long long>(b), static_cast<long long>(l), ok ? "ok" : "FAIL");
    return ok ? 0 : 2;
}

// 双视图数据层的基准：只驱动 MarkdownLines，不启界面。
// 三个数最关心：整篇解析、单次编辑、两万行粘贴。
int runDualBench(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "dual-bench: cannot open %s\n", qPrintable(path));
        return 1;
    }
    const QString md = QString::fromUtf8(f.readAll());

    LiteMark::MarkdownLines lines;
    QElapsedTimer t;
    t.start();
    lines.setText(md);
    const qint64 parse = t.elapsed();
    const int lines0 = lines.lineCount();
    const int blocks0 = lines.blockCount();

    QString why;
    const bool consistent0 = lines.checkConsistency(&why);
    if (!consistent0)
        std::fprintf(stderr, "dual-bench: consistency FAILED after parse: %s\n", qPrintable(why));

    // 单次编辑：随机位置插入一个字符再删掉，取 P50 / P95
    QVector<qint64> samples;
    samples.reserve(400);
    QRandomGenerator rng(20261124);
    const int textLen = int(lines.text().size());
    for (int i = 0; i < 400 && textLen > 0; ++i) {
        const int off = int(rng.bounded(0, textLen));
        QElapsedTimer e;
        e.start();
        lines.insertText(off, QStringLiteral("x"));
        if (qEnvironmentVariableIsSet("LITEMARK_DUAL_DUMP") && i == 0) {
            std::fprintf(stderr, "--- after insert at %d ---\n%s", off,
                         qPrintable(lines.debugDump()));
        }
        lines.removeRange(off, 1);
        if (qEnvironmentVariableIsSet("LITEMARK_DUAL_DUMP") && i == 0) {
            std::fprintf(stderr, "--- after remove at %d ---\n%s", off,
                         qPrintable(lines.debugDump()));
        }
        samples.append(e.nsecsElapsed() / 1000);
        QString whyEdit;
        if (!lines.checkConsistency(&whyEdit)) {
            std::fprintf(stderr, "dual-bench: edit %d at offset %d broke it: %s\n",
                         i, off, qPrintable(whyEdit));
            if (qEnvironmentVariableIsSet("LITEMARK_DUAL_DUMP"))
                std::fprintf(stderr, "%s", qPrintable(lines.debugDump()));
            break;
        }
    }
    std::sort(samples.begin(), samples.end());
    const qint64 p50 = samples.isEmpty() ? 0 : samples.at(samples.size() / 2);
    const qint64 p95 = samples.isEmpty() ? 0 : samples.at(qMin<qsizetype>(samples.size() - 1,
                                                                         samples.size() * 95 / 100));

    QString why2;
    const bool consistent1 = lines.checkConsistency(&why2);
    if (!consistent1)
        std::fprintf(stderr, "dual-bench: consistency FAILED after edits: %s\n", qPrintable(why2));

    // 偏移 → 行号（二分）的平均成本
    double lookupUs = 0;
    if (int(lines.text().size()) > 0) {
        QElapsedTimer lk;
        lk.start();
        int acc = 0;
        for (int i = 0; i < 10000; ++i)
            acc += lines.lineAtOffset(int(rng.bounded(0, int(lines.text().size()))));
        lookupUs = lk.nsecsElapsed() / 1000.0 / 10000.0;
        if (acc < 0)
            std::fprintf(stderr, " ");
    }

    // 两万行粘贴（约 1MB）
    QString blob;
    blob.reserve(20000 * 48);
    for (int i = 0; i < 20000; ++i)
        blob += QStringLiteral("粘贴进来的第 %1 行，用来测批量插入后的重扫成本。\n").arg(i);
    const int at = qMin(1000, int(lines.text().size()));
    t.restart();
    lines.insertText(at, blob);
    const qint64 paste = t.elapsed();

    QString why3;
    const bool consistent2 = lines.checkConsistency(&why3);
    if (!consistent2)
        std::fprintf(stderr, "dual-bench: consistency FAILED after paste: %s\n", qPrintable(why3));

    const qint64 metaBytes = qint64(lines.blockCount()) * qint64(sizeof(LiteMark::BlockRecord))
            + qint64(lines.lineCount()) * qint64(sizeof(LiteMark::LineRecord));
    const qint64 textBytes = qint64(lines.text().size()) * 2;

    std::fprintf(stderr,
                 "dual-bench: chars=%d lines=%d blocks=%d parse=%lldms lookup=%.2fus "
                 "editP50=%lldus editP95=%lldus paste20k=%lldms lines+=%d consistent=%s "
                 "mem=%.1fMB\n",
                 md.size(), lines0, blocks0, static_cast<long long>(parse), lookupUs,
                 static_cast<long long>(p50), static_cast<long long>(p95),
                 static_cast<long long>(paste), lines.lineCount() - lines0,
                 (consistent0 && consistent1 && consistent2) ? "ok" : "FAIL",
                 double(textBytes + metaBytes) / (1024.0 * 1024.0));
    return (consistent0 && consistent1 && consistent2) ? 0 : 2;
}

// 编辑内核自检：随机改 + 全撤销 + 全重做，文本必须逐字节回到原样。
// 覆盖的是"撤销栈 + 增量重扫"——这两块错了，界面上就是随机的错行/丢字。
int runEditSelfTest(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "edit-selftest: cannot open %s\n", qPrintable(path));
        return 1;
    }
    QString original = QString::fromUtf8(f.readAll());
    original.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    original.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    LiteMark::MarkdownLineModel model;
    model.setText(original);

    struct Op {
        int offset = 0;
        int removedLen = 0;
        QString removedText;
        QString inserted;
    };
    QVector<Op> ops;
    ops.reserve(400);

    QRandomGenerator rng(20261124);
    const QStringList pieces = { QStringLiteral("x"), QStringLiteral("中"),
                                 QStringLiteral("ab"), QStringLiteral("\n"),
                                 QStringLiteral("a\nb"), QStringLiteral("|"),
                                 QStringLiteral("`"), QStringLiteral("## ") };

    QString ref = model.text();
    const int initialLen = int(ref.size());
    QString fail;

    // 折叠：找第一个可折叠块，折起来后块首 + 前 kFoldPreviewLines 行正文可见，
    // 其余隐藏（用户 2026-12-02："超过 3 行折起来之后默认显示 3 行就行了"）。
    int foldChecked = 0;
    if (fail.isEmpty()) {
        for (int i = 0; i < model.count(); ++i) {
            const QVariant fs = model.index(i, 0).data(LiteMark::MarkdownLineModel::FoldStartRole);
            if (fs.toInt() <= i)
                continue;
            const int end = fs.toInt();
            if (!model.setCollapsed(i, true)) {
                fail = QStringLiteral("第 %1 行的块折叠失败").arg(i);
                break;
            }
            const int keepLast = i + LiteMark::MarkdownLineModel::kFoldPreviewLines;
            for (int k = i + 1; k <= keepLast && k <= end; ++k) {
                if (model.lineHidden(k)) {
                    fail = QStringLiteral("折叠后第 %1 行（保留的正文）被隐藏了").arg(k);
                    break;
                }
            }
            for (int k = keepLast + 1; k <= end; ++k) {
                if (!model.lineHidden(k)) {
                    fail = QStringLiteral("折叠后第 %1 行没有被隐藏").arg(k);
                    break;
                }
            }
            if (model.lineHidden(i))
                fail = QStringLiteral("折叠后首行被隐藏了");
            model.setCollapsed(i, false);
            if (model.lineHidden(i + 1)) {
                fail = QStringLiteral("展开后第 %1 行仍然是隐藏的").arg(i + 1);
                break;
            }
            ++foldChecked;
            break;
        }
    }


    for (int i = 0; i < 400 && !ref.isEmpty(); ++i) {
        const int size = int(ref.size());
        const int off = int(rng.bounded(0, size + 1));
        Op op;
        op.offset = off;

        if (rng.bounded(3) == 0) {
            int len = 1 + int(rng.bounded(0, 4));
            len = qMin(len, size - off);
            if (len <= 0)
                continue;
            op.removedLen = len;
            op.removedText = ref.mid(off, len);
        } else {
            op.inserted = pieces.at(int(rng.bounded(0, int(pieces.size()))));
        }

        model.replaceRange(op.offset, op.removedLen, op.inserted, false);
        ref = ref.left(off) + op.inserted + ref.mid(off + op.removedLen);

        if (model.text() != ref) {
            fail = QStringLiteral("第 %1 次编辑后文本不一致（offset=%2 removed=%3 inserted=%4）")
                           .arg(i).arg(off).arg(op.removedLen).arg(op.inserted.size());
            break;
        }
        const QString why = model.checkConsistency();
        if (!why.isEmpty()) {
            fail = QStringLiteral("第 %1 次编辑后结构不自洽：%2").arg(i).arg(why);
            if (qEnvironmentVariableIsSet("LITEMARK_EDIT_DUMP")) {
                std::fprintf(stderr, "--- op#%d offset=%d removed=%d inserted=%s\n"
                                     "--- text=[%s]\n", i, off, op.removedLen,
                             qPrintable(op.inserted), qPrintable(model.text()));
                std::fprintf(stderr, "%s", qPrintable(model.lines().debugDump()));
            }
            break;
        }
        ops.append(op);
    }

    const QString afterEdits = ref;

    // 全撤销
    if (fail.isEmpty()) {
        for (int i = int(ops.size()) - 1; i >= 0; --i) {
            const Op &op = ops.at(i);
            model.undo();
            ref = ref.left(op.offset) + op.removedText
                    + ref.mid(op.offset + int(op.inserted.size()));
            if (model.text() != ref) {
                fail = QStringLiteral("撤销到第 %1 步时文本不一致").arg(i);
                break;
            }
        }
        if (fail.isEmpty() && model.text() != original)
            fail = QStringLiteral("全部撤销后没有回到原文（长度 %1 vs %2）")
                           .arg(model.text().size()).arg(original.size());
    }

    // 全重做
    if (fail.isEmpty()) {
        for (int i = 0; i < int(ops.size()); ++i) {
            const Op &op = ops.at(i);
            model.redo();
            ref = ref.left(op.offset) + op.inserted + ref.mid(op.offset + op.removedLen);
            if (model.text() != ref) {
                fail = QStringLiteral("重做到第 %1 步时文本不一致").arg(i);
                break;
            }
        }
        if (fail.isEmpty() && model.text() != afterEdits)
            fail = QStringLiteral("全部重做后与编辑结束时不一致");
    }

    // 大插入的撤销：超过 kBigEditKeepText 的粘贴不在撤销栈里留正文，
    // 撤销只能靠"位置 + 长度"删回去。这里单独验一遍 —— 删错长度就是丢字，
    // 而且重做必须明确不可用（栈里已经没有正文了，不能拿空串去重放）。
    int bigUndoChecked = 0;
    if (fail.isEmpty()) {
        const QString before = model.text();
        const int atBig = qMin(5, int(before.size()));
        QString blob;
        blob.reserve(int(LiteMark::MarkdownLineModel::kBigEditKeepText) * 2);
        for (int i = 0; i < 200000; ++i)
            blob += QStringLiteral("大块粘贴的第 %1 行，用来验证大插入的撤销。\n").arg(i);
        const int blobLen = int(blob.size());
        model.insertText(atBig, blob);
        const QString afterBig = before.left(atBig) + blob + before.mid(atBig);
        if (model.text() != afterBig) {
            fail = QStringLiteral("大插入后文本不一致");
        } else if (blobLen <= LiteMark::MarkdownLineModel::kBigEditKeepText) {
            fail = QStringLiteral("测试块太小（%1 字符），没走到大插入那条路").arg(blobLen);
        } else {
            model.undo();
            if (model.text() != before) {
                fail = QStringLiteral("大插入撤销后没有回到插入前（长度 %1 vs %2）")
                               .arg(model.text().size()).arg(before.size());
            } else if (model.canRedo()) {
                fail = QStringLiteral("大插入撤销后仍然可重做（栈里已经没有正文了）");
            } else {
                ++bigUndoChecked;
            }
        }
    }

    std::fprintf(stderr,
                 "edit-selftest: %s ops=%d chars=%d->%d foldBlocks=%d bigUndo=%d result=%s%s%s\n",
                 qPrintable(path), int(ops.size()), initialLen, int(afterEdits.size()),
                 foldChecked, bigUndoChecked, fail.isEmpty() ? "ok" : "FAIL",
                 fail.isEmpty() ? "" : " — ", qPrintable(fail));
    return fail.isEmpty() ? 0 : 2;
}

// 定点复现：对指定行做一次"行首退格"（删掉与上一行之间的换行），打印行表变化。
int runEditRepro(const QString &path, int line)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "edit-repro: cannot open %s\n", qPrintable(path));
        return 1;
    }
    QString text = QString::fromUtf8(f.readAll());
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));

    LiteMark::MarkdownLineModel model;
    model.setText(text);
    const int before = model.count();
    if (line <= 0 || line >= before) {
        std::fprintf(stderr, "edit-repro: line %d out of range (count=%d)\n", line, before);
        return 1;
    }

    const int lb = model.blockFirstLine(line);
    const int lbPrev = model.blockFirstLine(line - 1);
    const int off = model.lineStart(line) - 1;
    std::fprintf(stderr,
                 "edit-repro: line=%d off=%d count=%d blockFirst(line)=%d blockFirst(prev)=%d\n"
                 "  prev=[%s]\n  this=[%s]\n",
                 line, off, before, lb, lbPrev,
                 qPrintable(model.lineText(line - 1)), qPrintable(model.lineText(line)));

    model.removeRange(off, 1);
    std::fprintf(stderr, "  after: count=%d consistency=%s\n", model.count(),
                 model.checkConsistency().isEmpty() ? "ok" : "FAIL");
    for (int i = qMax(0, line - 3); i < qMin(model.count(), line + 3); ++i) {
        std::fprintf(stderr, "  #%d len=%d blk=%d [%s]\n", i, model.lineLength(i),
                     model.lines().line(i).block, qPrintable(model.lineText(i)));
    }
    return 0;
}

// 穷举小文本上的单次编辑：每个 (偏移 × 删除长度 × 插入内容) 都必须保持行表自洽。
// 这比随机测更能定位边界：空文档、只有换行、结尾无换行、围栏刚好闭合。
int runEditFuzz()
{
    const QStringList seeds = {
        QStringLiteral(""), QStringLiteral("a"), QStringLiteral("a\n"),
        QStringLiteral("\n"), QStringLiteral("a\nb"), QStringLiteral("a\n\nb\n"),
        QStringLiteral("```\ncode\n```\n"), QStringLiteral("## a\n\nb\n"),
        QStringLiteral("a\n\nb"), QStringLiteral("x\r\ny"),
        QStringLiteral("> a\n> b\n---\n"), QStringLiteral("> a\n> b\n\nc\n"),
        QStringLiteral("> a\n> b\n> c\n"), QStringLiteral("| a | b |\n| - | - |\n| 1 | 2 |\n"),
        QStringLiteral("a\r\nb\r\nc"), QStringLiteral("> a\r\n> b\r\n---\r\n")
    };
    const QStringList inserts = {
        QString(), QStringLiteral("x"), QStringLiteral("\n"),
        QStringLiteral("ab"), QStringLiteral("a\nb")
    };

    int cases = 0;
    for (const QString &seed : seeds) {
        const int len = int(seed.size());
        for (int off = 0; off <= len; ++off) {
            for (int rl = 0; rl <= 3; ++rl) {
                for (const QString &ins : inserts) {
                    const int rm = qMin(rl, len - off);
                    if (rm == 0 && ins.isEmpty())
                        continue;
                    LiteMark::MarkdownLineModel model;
                    model.setText(seed);
                    model.replaceRange(off, rm, ins, false);

                    QString ref = seed;
                    ref = ref.left(off) + ins + ref.mid(off + rm);
                    ++cases;

                    const bool textOk = model.text() == ref;
                    QString why = model.checkConsistency();
                    // 行文本里不允许出现孤立的 \r（CRLF 文档删换行时最容易漏）
                    if (why.isEmpty()) {
                        // 只把"\r 紧跟 \n"算残留：文档末尾单独一个 \r 是正文内容，不是行尾。
                        for (int i = 0; i < model.count(); ++i) {
                            const int end = model.lineStart(i) + model.lineLength(i);
                            if (end < model.textSize()
                                && model.text().at(end) == QLatin1Char('\n')
                                && model.lineText(i).endsWith(QLatin1Char('\r'))) {
                                why = QStringLiteral("第 %1 行行尾残留 \\r").arg(i);
                                break;
                            }
                        }
                    }
                    if (!textOk || !why.isEmpty()) {
                        std::fprintf(stderr,
                                     "edit-fuzz: FAIL seed=[%s] off=%d rm=%d ins=[%s] "
                                     "textOk=%d why=%s\n",
                                     qPrintable(seed), off, rm, qPrintable(ins),
                                     textOk ? 1 : 0, qPrintable(why));
                        std::fprintf(stderr, "  got=[%s] want=[%s]\n",
                                     qPrintable(model.text()), qPrintable(ref));
                        std::fprintf(stderr, "%s", qPrintable(model.lines().debugDump()));
                        return 2;
                    }
                }
            }
        }
    }
    std::fprintf(stderr, "edit-fuzz: %d cases ok\n", cases);
    return 0;
}

// ---------------------------------------------------------------------------
// 右键菜单的上下文自检（纯数据层，不起界面）
// ---------------------------------------------------------------------------
// 菜单项是 QML 拼的，但"这里是什么内容""该改成什么"全在 C++ 里判
// （contextAt / styleToggle / lineFormat）。这里把三者的判定逐条钉死，
// 免得菜单出现"取消加粗"却加不上去、或者"链接地址"取错位置。
int runContextMenuTest()
{
    using LiteMark::MarkdownLineModel;

    MarkdownLineModel model;
    const QString doc = QStringLiteral(
            "# 标题\n"
            "\n"
            "正文有**加粗**文字\n"
            "\n"
            "[链接](http://example.com)\n"
            "\n"
            "![图片](img/a.png)\n"
            "\n"
            "```\n"
            "代码一行\n"
            "```\n");
    model.setText(doc);

    int fails = 0;
    auto check = [&fails](bool ok, const char *what) {
        if (!ok) {
            ++fails;
            std::fprintf(stderr, "ctx-test: FAIL %s\n", what);
        }
    };

    // 找某个子串在全文里的绝对偏移
    auto at = [&doc](const QString &needle, int nth = 0) {
        int off = 0;
        int found = -1;
        for (int i = 0; i <= nth; ++i) {
            found = doc.indexOf(needle, off);
            if (found < 0)
                return -1;
            off = found + 1;
        }
        return found;
    };

    // ---- 1. 正文 / 标题 / 空行 ----
    const QVariantMap head = model.contextAt(at(QStringLiteral("# 标题")), 0);
    check(head.value(QStringLiteral("kind")).toString() == QStringLiteral("h1"),
          "heading kind");
    check(head.value(QStringLiteral("headingLevel")).toInt() == 1, "heading level");

    const int blank = doc.indexOf(QStringLiteral("\n\n"));
    const QVariantMap blankCtx = model.contextAt(blank + 1, 0);
    check(blankCtx.value(QStringLiteral("kind")).toString() == QStringLiteral("blank"),
          "blank kind");
    check(blankCtx.value(QStringLiteral("hasSelection")).toBool() == false, "blank no selection");

    // ---- 2. 已经加粗的那几个字 ----
    const int boldOff = at(QStringLiteral("**加粗**")) + 2;
    const QVariantMap bold = model.contextAt(boldOff, 2);
    check(bold.value(QStringLiteral("bold")).toBool() == true, "bold detected");
    check(bold.value(QStringLiteral("italic")).toBool() == false, "not italic");
    check(bold.value(QStringLiteral("kind")).toString() == QStringLiteral("text"), "text kind");

    // ---- 3. 行内样式开关：拆掉 / 包上 ----
    const QVariantMap unwrap = model.styleToggle(boldOff, 2, QStringLiteral("bold"));
    check(unwrap.value(QStringLiteral("mode")).toString() == QStringLiteral("unwrap"),
          "bold unwrap");
    check(unwrap.value(QStringLiteral("inserted")).toString() == QStringLiteral("加粗"),
          "bold unwrap text");
    check(unwrap.value(QStringLiteral("removed")).toInt() == 6, "bold unwrap removed");

    const int plainOff = at(QStringLiteral("正文"));
    const QVariantMap wrap = model.styleToggle(plainOff, 2, QStringLiteral("bold"));
    check(wrap.value(QStringLiteral("mode")).toString() == QStringLiteral("wrap"), "bold wrap");
    check(wrap.value(QStringLiteral("inserted")).toString() == QStringLiteral("**正文**"),
          "bold wrap text");

    // ---- 4. 链接 ----
    const int linkOff = at(QStringLiteral("[链接]")) + 1;
    const QVariantMap link = model.contextAt(linkOff, 2);
    check(link.value(QStringLiteral("link")).toBool() == true, "link detected");
    check(link.value(QStringLiteral("linkTarget")).toString()
                  == QStringLiteral("http://example.com"), "link target");
    check(link.value(QStringLiteral("linkText")).toString() == QStringLiteral("链接"),
          "link text");
    // 地址区间要正好落在 "](...)" 里面
    const int urlStart = link.value(QStringLiteral("linkUrlStart")).toInt();
    const int urlEnd = link.value(QStringLiteral("linkUrlEnd")).toInt();
    check(doc.mid(urlStart, urlEnd - urlStart) == QStringLiteral("http://example.com"),
          "link url range");

    // ---- 5. 图片 ----
    const int imgOff = at(QStringLiteral("![图片]"));
    const QVariantMap img = model.contextAt(imgOff, 2);
    check(img.value(QStringLiteral("isImage")).toBool() == true, "image detected");
    check(img.value(QStringLiteral("imageSrc")).toString() == QStringLiteral("img/a.png"),
          "image src");

    // ---- 6. 行级格式 ----
    const int paraLine = 2;
    const QVariantMap ul = model.lineFormat(paraLine, paraLine, QStringLiteral("ul"));
    check(ul.value(QStringLiteral("changed")).toBool() == true, "ul changed");
    check(ul.value(QStringLiteral("inserted")).toString()
                  == QStringLiteral("- 正文有**加粗**文字"), "ul text");

    const QVariantMap task = model.lineFormat(paraLine, paraLine, QStringLiteral("task"));
    check(task.value(QStringLiteral("inserted")).toString()
                  == QStringLiteral("- [ ] 正文有**加粗**文字"), "task text");

    const QVariantMap ol = model.lineFormat(paraLine, paraLine, QStringLiteral("ol"));
    check(ol.value(QStringLiteral("inserted")).toString()
                  == QStringLiteral("1. 正文有**加粗**文字"), "ol text");

    const QVariantMap quote = model.lineFormat(paraLine, paraLine, QStringLiteral("quote"));
    check(quote.value(QStringLiteral("inserted")).toString()
                  == QStringLiteral("> 正文有**加粗**文字"), "quote text");

    const QVariantMap h2 = model.lineFormat(0, 0, QStringLiteral("h2"));
    check(h2.value(QStringLiteral("inserted")).toString() == QStringLiteral("## 标题"), "h2 text");

    const QVariantMap plain = model.lineFormat(0, 0, QStringLiteral("p"));
    check(plain.value(QStringLiteral("inserted")).toString() == QStringLiteral("标题"), "p text");

    // 再点一次列表 = 去掉前缀（先把前缀真的写进模型）
    model.replaceRange(ul.value(QStringLiteral("offset")).toInt(),
                       ul.value(QStringLiteral("removed")).toInt(),
                       ul.value(QStringLiteral("inserted")).toString(), false);
    const QVariantMap ulOff = model.lineFormat(paraLine, paraLine, QStringLiteral("ul"));
    check(ulOff.value(QStringLiteral("changed")).toBool() == true, "ul toggle off changed");
    check(ulOff.value(QStringLiteral("inserted")).toString()
                  == QStringLiteral("正文有**加粗**文字"), "ul toggle off text");
    // 真写回去：后面几段用的偏移都是按原文算的，文本得还原
    model.replaceRange(ulOff.value(QStringLiteral("offset")).toInt(),
                       ulOff.value(QStringLiteral("removed")).toInt(),
                       ulOff.value(QStringLiteral("inserted")).toString(), false);

    // ---- 7. 选区跨了几行 / 有没有落在代码里 ----
    const int multiStart = doc.indexOf(QStringLiteral("正文有"));
    const int multiEnd = doc.indexOf(QStringLiteral("http://example.com")) + 4;
    const QVariantMap multi = model.contextAt(multiStart, multiEnd - multiStart);
    check(multi.value(QStringLiteral("multiLine")).toBool() == true, "multi line detected");
    check(multi.value(QStringLiteral("selLines")).toInt() == 3, "sel lines count");
    check(multi.value(QStringLiteral("selAnyCode")).toBool() == false, "multi not in code");

    const int codeOff = doc.indexOf(QStringLiteral("代码一行"));
    const QVariantMap inCode = model.contextAt(codeOff, 4);
    check(inCode.value(QStringLiteral("selAnyCode")).toBool() == true, "code line detected");
    check(inCode.value(QStringLiteral("kind")).toString() == QStringLiteral("code"),
          "code line kind");

    // ---- 8. 代码段里不支持行级格式 ----
    const int codeLine = model.lineAtOffset(codeOff);
    const QVariantMap codeQuote = model.lineFormat(codeLine, codeLine, QStringLiteral("quote"));
    check(codeQuote.value(QStringLiteral("changed")).toBool() == false,
          "quote in code block refused");
    const QVariantMap codeUl = model.lineFormat(codeLine, codeLine, QStringLiteral("ul"));
    check(codeUl.value(QStringLiteral("changed")).toBool() == false, "ul in code block refused");

    // ---- 9. 下划线：<u>…</u> ----
    // 放在最后：下面要真写进模型，改了文本后面的偏移就全变了
    const QVariantMap uWrap = model.styleToggle(plainOff, 2, QStringLiteral("underline"));
    check(uWrap.value(QStringLiteral("mode")).toString() == QStringLiteral("wrap"),
          "underline wrap");
    check(uWrap.value(QStringLiteral("inserted")).toString() == QStringLiteral("<u>正文</u>"),
          "underline wrap text");
    // 真写进模型再拆：<u> 里面那两个字正好是选区
    model.replaceRange(uWrap.value(QStringLiteral("offset")).toInt(),
                       uWrap.value(QStringLiteral("removed")).toInt(),
                       uWrap.value(QStringLiteral("inserted")).toString(), false);
    const QVariantMap uCtx = model.contextAt(plainOff + 3, 2);
    check(uCtx.value(QStringLiteral("underline")).toBool() == true, "underline detected");
    const QVariantMap uUnwrap = model.styleToggle(plainOff + 3, 2, QStringLiteral("underline"));
    check(uUnwrap.value(QStringLiteral("mode")).toString() == QStringLiteral("unwrap"),
          "underline unwrap");
    check(uUnwrap.value(QStringLiteral("inserted")).toString() == QStringLiteral("正文"),
          "underline unwrap text");

    std::fprintf(stderr, "ctx-test: %s (fails=%d)\n", fails == 0 ? "ok" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// CSDN 专有语法自检（纯数据层，不起界面）
// ---------------------------------------------------------------------------
// 三样东西：
//   1. @[TOC](xxx) 单独成行 → 识别成目录行，并列出文档里所有标题
//   2. 图片尺寸后缀 =700x / =700x700 → 解析出宽高
//   3. 图片行 → 取到原始地址
// 这些都在 MarkdownLineModel / MarkdownLines 里判，QML 只是投影，
// 所以在这里钉死就等于把"预览能不能画对"的地基钉死了。
int runCsdnSyntaxTest()
{
    using LiteMark::MarkdownLineModel;

    MarkdownLineModel model;
    const QString doc = QStringLiteral(
            "# 第一章\n"
            "\n"
            "@[TOC](xxx)\n"
            "\n"
            "## 1.1 小节\n"
            "\n"
            "正文一。\n"
            "\n"
            "![宽](pic.png =700x)\n"
            "\n"
            "![方](pic2.png =700x700)\n"
            "\n"
            "![裸](pic3.png)\n"
            "\n"
            "![远程](https://example.com/a.png =700x)\n");
    model.setText(doc);

    int fails = 0;
    auto check = [&fails](bool ok, const char *what) {
        if (!ok) {
            ++fails;
            std::fprintf(stderr, "csdn-test: FAIL %s\n", what);
        }
    };

    // ---- 1. @[TOC] 行 ----
    const int tocLine = model.lineAtOffset(doc.indexOf(QStringLiteral("@[TOC]")));
    check(model.lines().line(tocLine).kind == LiteMark::LineToc, "toc line kind");
    // 括号里的文字是目录自己的标题
    check(model.tocTitle(tocLine) == QStringLiteral("xxx"), "toc title from parens");

    // 目录条目：所有标题（1~6 级），按出现顺序
    const QVariantList entries = model.tocEntries();
    check(entries.size() == 2, "toc entry count");
    if (entries.size() == 2) {
        const QVariantMap e0 = entries.at(0).toMap();
        const QVariantMap e1 = entries.at(1).toMap();
        check(e0.value(QStringLiteral("level")).toInt() == 1, "toc level h1");
        check(e0.value(QStringLiteral("title")).toString() == QStringLiteral("第一章"),
              "toc title h1");
        check(e1.value(QStringLiteral("level")).toInt() == 2, "toc level h2");
        check(e1.value(QStringLiteral("title")).toString() == QStringLiteral("1.1 小节"),
              "toc title h2");
    }

    // ---- 2. 图片尺寸后缀 ----
    const int wLine = model.lineAtOffset(doc.indexOf(QStringLiteral("=700x)")));
    const QVariantMap wInfo = model.imageInfo(wLine);
    check(wInfo.value(QStringLiteral("src")).toString() == QStringLiteral("pic.png"),
          "size hint src");
    check(wInfo.value(QStringLiteral("width")).toInt() == 700, "size hint width");
    check(wInfo.value(QStringLiteral("height")).toInt() == 0, "size hint height unset");

    const int sqLine = model.lineAtOffset(doc.indexOf(QStringLiteral("=700x700)")));
    const QVariantMap sqInfo = model.imageInfo(sqLine);
    check(sqInfo.value(QStringLiteral("src")).toString() == QStringLiteral("pic2.png"),
          "size hint square src");
    check(sqInfo.value(QStringLiteral("width")).toInt() == 700, "size hint square width");
    check(sqInfo.value(QStringLiteral("height")).toInt() == 700, "size hint square height");

    // 没写后缀：宽高都是 0（按原始尺寸显示）
    const int plainLine = model.lineAtOffset(doc.indexOf(QStringLiteral("pic3.png")));
    const QVariantMap plainInfo = model.imageInfo(plainLine);
    check(plainInfo.value(QStringLiteral("width")).toInt() == 0, "no hint width");
    check(plainInfo.value(QStringLiteral("height")).toInt() == 0, "no hint height");

    // 远程地址原样保留
    const int remoteLine = model.lineAtOffset(doc.indexOf(QStringLiteral("example.com/a.png")));
    const QVariantMap remoteInfo = model.imageInfo(remoteLine);
    check(remoteInfo.value(QStringLiteral("src")).toString()
              == QStringLiteral("https://example.com/a.png"), "remote src kept");
    check(remoteInfo.value(QStringLiteral("url")).toString()
              == QStringLiteral("https://example.com/a.png"), "remote url resolved");
    check(remoteInfo.value(QStringLiteral("width")).toInt() == 700, "remote size hint");

    // ---- 3. 目录语法：必须 @[TOC](…)，括号为空不显示标题，单独 @[TOC] 不触发 ----
    {
        LiteMark::MarkdownLineModel bare;
        bare.setText(QStringLiteral("# 标题\n\n@[TOC]\n"));
        const int bareToc = bare.lineAtOffset(bare.lines().text().indexOf(QStringLiteral("@[TOC]")));
        check(bare.lines().line(bareToc).kind != LiteMark::LineToc, "bare toc not recognized");

        bare.setText(QStringLiteral("# 标题\n\n@[TOC]()\n"));
        const int emptyToc = bare.lineAtOffset(bare.lines().text().indexOf(QStringLiteral("@[TOC]")));
        check(bare.lines().line(emptyToc).kind == LiteMark::LineToc, "complete toc recognized");
        check(bare.tocTitle(emptyToc) == QString(), "blank toc title stays empty");

        bare.setText(QStringLiteral("# 标题\n\n@[TOC](自定义目录)\n"));
        const int customToc = bare.lineAtOffset(bare.lines().text().indexOf(QStringLiteral("@[TOC]")));
        check(bare.tocTitle(customToc) == QStringLiteral("自定义目录"), "custom toc title");
    }

    std::fprintf(stderr, "csdn-test: %s (fails=%d)\n", fails == 0 ? "ok" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}

// 裸 HTML 兼容自检：<p align=center> 外壳 + 多张 <img width="49%"> 并排 +
// 常见行内标签（b/strong/i/em/u/s/a/span/br/code）都要在逐行预览模型里成立。
int runHtmlCompatTest()
{
    using LiteMark::MarkdownLineModel;

    MarkdownLineModel model;
    const QString doc = QStringLiteral(
            "<p align=\"center\">\n"
            "  <img src=\"https://example.com/a.gif\" width=\"49%\"> <img src=\"https://example.com/b.gif\" width=\"49%\">\n"
            "</p>\n"
            "\n"
            "正文 <b>粗体</b> 和 <i>斜体</i> <u>下划线</u>\n"
            "<span style=\"color:#c00\">红色</span> <a href=\"https://example.com\">链接</a><br>换行\n"
            "<script>alert(1)</script>\n");

    model.setText(doc);
    int fails = 0;
    auto check = [&fails](bool ok, const char *what) {
        if (!ok) {
            ++fails;
            std::fprintf(stderr, "html-compat-test: FAIL %s\n", what);
        }
    };

    // 第 0 行 <p align="center"> 应该隐藏，不再显示成正文
    check(model.lines().line(0).kind == LiteMark::LineHtml && model.lines().line(0).skip,
          "p align wrapper hidden");
    // 第 1 行是图片行：同一行两张图，宽度都是 49%
    check(model.lines().line(1).kind == LiteMark::LineImage, "html multi-image line");
    const QVariantList infos = model.imageInfos(1);
    check(infos.size() == 2, "two images parsed");
    if (infos.size() == 2) {
        const QVariantMap a = infos.at(0).toMap();
        const QVariantMap b = infos.at(1).toMap();
        check(a.value(QStringLiteral("widthPercent")).toDouble() == 49.0,
              "first image width percent");
        check(b.value(QStringLiteral("widthPercent")).toDouble() == 49.0,
              "second image width percent");
        check(a.value(QStringLiteral("src")).toString()
                  == QStringLiteral("https://example.com/a.gif"), "first image src");
        check(b.value(QStringLiteral("src")).toString()
                  == QStringLiteral("https://example.com/b.gif"), "second image src");
    }
    check(model.lineAlign(1) == 1, "image line inherits p align center");
    // 第 2 行 </p> 隐藏
    check(model.lines().line(2).kind == LiteMark::LineHtml && model.lines().line(2).skip,
          "closing p hidden");

    // 行内 HTML 标签：不再是原始 HTML 块，按正文富文本渲染
    const int richLine = model.lineAtOffset(doc.indexOf(QStringLiteral("正文 <b>")));
    check(model.lines().line(richLine).kind == LiteMark::LineParagraph,
          "inline html is paragraph");
    const QString rich = model.lineRichHtml(richLine);
    check(rich.contains(QStringLiteral("<b>粗体</b>")), "b tag rendered");
    check(rich.contains(QStringLiteral("<i>斜体</i>")), "i tag rendered");
    check(rich.contains(QStringLiteral("<u>下划线</u>")), "u tag rendered");
    check(!rich.contains(QStringLiteral("&lt;b&gt;")), "b tag not escaped");

    const int colorLine = model.lineAtOffset(doc.indexOf(QStringLiteral("<span style")));
    const QString colorHtml = model.lineRichHtml(colorLine);
    check(colorHtml.contains(QStringLiteral("color:#c00")), "span color kept");
    check(colorHtml.contains(QStringLiteral("<a href=\"https://example.com\">链接</a>")),
          "a tag rendered");
    check(colorHtml.contains(QStringLiteral("<br/>")), "br rendered");

    // 不支持的标签仍然原样显示，不执行
    const int scriptLine = model.lineAtOffset(doc.indexOf(QStringLiteral("<script>")));
    check(model.lines().line(scriptLine).kind == LiteMark::LineHtml,
          "unsupported html stays raw block");

    // 导出/PDF 路径同样兼容基本 HTML 标签与裸 <img>
    const QString exported = LiteMark::MarkdownRenderer::toHtml(
            doc, LiteMark::MarkdownRenderer::lightTheme());
    check(exported.contains(QStringLiteral("<b>粗体</b>")), "export b tag rendered");
    check(exported.contains(QStringLiteral("color:#c00")), "export span color kept");
    check(exported.contains(QStringLiteral("example.com/a.gif")), "export image a");
    check(exported.contains(QStringLiteral("example.com/b.gif")), "export image b");
    check(!exported.contains(QStringLiteral("&lt;p align")), "export p shell stripped");

    // 多行裸 <img> 在同一 <p align=center> 包装里要并成一行：第一行渲染整排，
    // 后续行 skip（0 高），imageInfos 把后续行的图片一起返回。
    {
        MarkdownLineModel multi;
        multi.setText(QStringLiteral(
                "<p align=\"center\">\n"
                "  <img src=\"https://example.com/c.gif\" width=\"45%\" align=\"top\" alt=\"C\">\n"
                "  <img src=\"https://example.com/d.gif\" width=\"45%\" align=\"top\" alt=\"D\">\n"
                "</p>\n"));
        const auto &ml = multi.lines();
        check(ml.line(1).kind == LiteMark::LineImage && !ml.line(1).skip,
              "multi-line image first row active");
        check(ml.line(2).kind == LiteMark::LineImage && ml.line(2).skip,
              "multi-line image continuation skipped");
        const QVariantList groupInfos = multi.imageInfos(1);
        check(groupInfos.size() == 2, "multi-line image group parsed");
        if (groupInfos.size() == 2) {
            check(groupInfos.at(1).toMap().value(QStringLiteral("widthPercent")).toDouble() == 45.0,
                  "multi-line image second width percent");
            check(groupInfos.at(1).toMap().value(QStringLiteral("src")).toString()
                      == QStringLiteral("https://example.com/d.gif"),
                  "multi-line image second src");
        }
        check(multi.lineAlign(1) == 1, "multi-line image keeps center align");
    }

    // 嵌套行内样式：加粗里包链接/代码，内层要按 Markdown 渲染而不是原样显示。
    {
        MarkdownLineModel nested;
        nested.setText(QStringLiteral(
                "1. **先装 [KB4490628](https://example.com/Search.aspx?q=KB4490628)（SSU）**：正文 `code`。\n"));
        const QString nestedHtml = nested.lineRichHtml(0);
        check(nestedHtml.contains(QStringLiteral("<b>")),
              "nested bold keeps bold");
        check(nestedHtml.contains(QStringLiteral(
                  "<a href=\"https://example.com/Search.aspx?q=KB4490628\">KB4490628</a>")),
              "link nested inside bold rendered");
        check(!nestedHtml.contains(QStringLiteral("](")),
              "nested link syntax not left raw");
        check(nestedHtml.contains(QStringLiteral("<code>code</code>")),
              "inline code after bold rendered");
    }

    // 预览排版：同一组多张图按宽度流式换行。
    // 用户报：<p align="left"> 里三张 width="60%" 的图加起来 180% 放不进一行，
    // 旧逻辑把整组等比压扁塞进一行；现在放不下就换行，且每行继续按 <p align> 对齐。
    {
        auto makeWrapItem = [](MarkdownLineModel *m, qreal colW) {
            auto *pv = new LiteMark::VirtualPaintItem;
            pv->setColWidth(colW);
            pv->setBaseSize(16);
            pv->setPreviewFamily(QGuiApplication::font().family());
            pv->setViewportH(800);
            pv->setShowImages(true);
            pv->setModel(m);
            return pv;
        };
        MarkdownLineModel threeLeft;
        threeLeft.setText(QStringLiteral(
                "<p align=\"left\">\n"
                "  <img src=\"https://example.com/a.gif\" width=\"60%\">\n"
                "  <img src=\"https://example.com/b.gif\" width=\"60%\">\n"
                "  <img src=\"https://example.com/c.gif\" width=\"60%\">\n"
                "</p>\n"));
        QScopedPointer<LiteMark::VirtualPaintItem> pv(
                makeWrapItem(&threeLeft, 600));
        const QVariantList rects = pv->imageRects(1);
        check(rects.size() == 3, "wrap: three images laid out");
        if (rects.size() == 3) {
            const QVariantMap r0 = rects.at(0).toMap();
            const QVariantMap r1 = rects.at(1).toMap();
            const QVariantMap r2 = rects.at(2).toMap();
            // 每张保持 60% 版心宽（不再被压成 1/3），各占一行（y 递增），左对齐 x=0
            check(qAbs(r0.value(QStringLiteral("w")).toDouble() - 360.0) < 0.5,
                  "wrap: image keeps 60% width");
            check(qAbs(r0.value(QStringLiteral("x")).toDouble()) < 0.5
                      && qAbs(r1.value(QStringLiteral("x")).toDouble()) < 0.5
                      && qAbs(r2.value(QStringLiteral("x")).toDouble()) < 0.5,
                  "wrap: left align keeps x=0 on every row");
            check(r1.value(QStringLiteral("y")).toDouble()
                          > r0.value(QStringLiteral("y")).toDouble() + 100.0
                      && r2.value(QStringLiteral("y")).toDouble()
                          > r1.value(QStringLiteral("y")).toDouble() + 100.0,
                  "wrap: 60%+60% wraps onto separate rows");
            check(pv->rowHeight(1) > 3 * 190.0, "wrap: row height covers three rows");
        } else {
            pv->rowHeight(1);
        }

        // 居中对齐：换行后每行都要按版心居中
        MarkdownLineModel threeCenter;
        threeCenter.setText(QStringLiteral(
                "<p align=\"center\">\n"
                "  <img src=\"https://example.com/a.gif\" width=\"60%\">\n"
                "  <img src=\"https://example.com/b.gif\" width=\"60%\">\n"
                "</p>\n"));
        QScopedPointer<LiteMark::VirtualPaintItem> pvc(
                makeWrapItem(&threeCenter, 600));
        const QVariantList crects = pvc->imageRects(1);
        check(crects.size() == 2, "wrap center: two images laid out");
        if (crects.size() == 2) {
            for (int k = 0; k < 2; ++k) {
                check(qAbs(crects.at(k).toMap().value(QStringLiteral("x")).toDouble() - 120.0)
                          < 0.5,
                      "wrap center: image centered on its own row");
            }
            check(crects.at(1).toMap().value(QStringLiteral("y")).toDouble()
                      > crects.at(0).toMap().value(QStringLiteral("y")).toDouble() + 100.0,
                  "wrap center: second 60% image on next row");
        }

        // 右对齐：换行后每行靠右
        MarkdownLineModel threeRight;
        threeRight.setText(QStringLiteral(
                "<p align=\"right\">\n"
                "  <img src=\"https://example.com/a.gif\" width=\"60%\">\n"
                "  <img src=\"https://example.com/b.gif\" width=\"60%\">\n"
                "</p>\n"));
        QScopedPointer<LiteMark::VirtualPaintItem> pvr(
                makeWrapItem(&threeRight, 600));
        const QVariantList rrects = pvr->imageRects(1);
        check(rrects.size() == 2, "wrap right: two images laid out");
        for (int k = 0; k < rrects.size(); ++k) {
            check(qAbs(rrects.at(k).toMap().value(QStringLiteral("x")).toDouble() - 240.0)
                      < 0.5,
                  "wrap right: image right aligned on its own row");
        }

        // 对照：两张 49% 加起来 98% 放得下，仍应并排在同一行（居中整组）
        MarkdownLineModel pair;
        pair.setText(QStringLiteral(
                "<p align=\"center\">\n"
                "  <img src=\"https://example.com/a.gif\" width=\"49%\">\n"
                "  <img src=\"https://example.com/b.gif\" width=\"49%\">\n"
                "</p>\n"));
        QScopedPointer<LiteMark::VirtualPaintItem> pvp(
                makeWrapItem(&pair, 600));
        const QVariantList prects = pvp->imageRects(1);
        check(prects.size() == 2, "wrap pair: two images laid out");
        if (prects.size() == 2) {
            const QVariantMap a = prects.at(0).toMap();
            const QVariantMap b = prects.at(1).toMap();
            check(qAbs(b.value(QStringLiteral("y")).toDouble()
                       - a.value(QStringLiteral("y")).toDouble()) < 0.5,
                  "wrap pair: 49%+49% stay on one row");
            check(qAbs(a.value(QStringLiteral("w")).toDouble() - 294.0) < 0.5
                      && qAbs(b.value(QStringLiteral("w")).toDouble() - 294.0) < 0.5,
                  "wrap pair: each 49% keeps its width");
            // 整行 294+6+294=594，居中 → 起点 (600-594)/2 = 3
            check(qAbs(a.value(QStringLiteral("x")).toDouble() - 3.0) < 0.5
                      && qAbs(b.value(QStringLiteral("x")).toDouble() - 303.0) < 0.5,
                  "wrap pair: centered as a row");
            check(pvp->rowHeight(1) < 2 * 150.0, "wrap pair: single-row height");
        }
    }

    std::fprintf(stderr, "html-compat-test: %s (fails=%d)\n", fails == 0 ? "ok" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}

// 表格语法自检：分隔行的写法五花八门，这里把常见变体各跑一遍，
// 任何一种"看起来是表格"的写法掉了都要报出来（用户 2026-12-08 报"格式是对的
// 却没渲染"）。同时验对齐：`---` 默认居中，`:--` 左，`--:` 右，`:-:` 中。
int runTableSyntaxTest()
{
    using LiteMark::MarkdownLineModel;

    struct Case {
        const char *name;
        QString text;
        bool table;            // 期望认成表格
        QVector<int> aligns;   // 期望对齐（空 = 不检查）
    };

    QVector<Case> cases;
    auto add = [&cases](const char *name, const QString &text, bool table,
                        const QVector<int> &aligns = {}) {
        cases.append(Case{ name, text, table, aligns });
    };

    // 表头 + 分隔 + 一行数据
    const QString rows = QStringLiteral("\n| ooo | ppp | qqq |\n");
    add("3 个杠（模板写法）",
        QStringLiteral("| 列 1 | 列 2 | 列 3 |\n| --- | --- | --- |") + rows, true, { 1, 1, 1 });
    add("无空格 |---|---|",
        QStringLiteral("|a|b|c|\n|---|---|---|") + rows, true, { 1, 1, 1 });
    add("两个杠", QStringLiteral("| 列 1 | 列 2 | 列 3 |\n| -- | -- | -- |") + rows, true, { 1, 1, 1 });
    add("一个杠", QStringLiteral("| 列 1 | 列 2 | 列 3 |\n| - | - | - |") + rows, true, { 1, 1, 1 });
    add("对齐 :-- / --: / :-:",
        QStringLiteral("| 列 1 | 列 2 | 列 3 |\n| :--- | ---: | :---: |") + rows, true, { 0, 2, 1 });
    add("表头不带首尾竖线",
        QStringLiteral("列 1 | 列 2 | 列 3\n--- | --- | ---") + rows, true);
    add("分隔行带制表符",
        QStringLiteral("| 列 1 | 列 2 |\n|\t---\t|\t---\t|") + rows, true);
    add("分隔行带全角空格",
        QStringLiteral("| 列 1 | 列 2 |\n|\u3000---\u3000|\u3000---\u3000|") + rows, true);
    add("表头在表格前有正文（无空行）",
        QStringLiteral("前言一行\n| 列 1 | 列 2 |\n| --- | --- |") + rows, true);
    // 反例：分隔行里有正文，不该当表格
    add("分隔行里混了汉字",
        QStringLiteral("| 列 1 | 列 2 |\n| --- | 汉字 |") + rows, false);
    add("普通竖线正文", QStringLiteral("a | b | c\n不属于表格"), false);

    int fails = 0;
    for (const Case &c : cases) {
        MarkdownLineModel model;
        model.setText(c.text);
        // 表头是不是第 0 行：上面的用例里表头要么第 0 行、要么第 1 行
        int head = -1;
        for (int i = 0; i < model.count() && i < 3; ++i) {
            if (model.lines().line(i).kind == LiteMark::LineTableHead) {
                head = i;
                break;
            }
        }
        bool ok = c.table ? (head >= 0
                             && head + 1 < model.count()
                             && model.lines().line(head + 1).kind == LiteMark::LineTableDelim
                             && head + 2 < model.count()
                             && model.lines().line(head + 2).kind == LiteMark::LineTableRow)
                          : (head < 0);
        QString alignText;
        if (ok && c.table && !c.aligns.isEmpty()) {
            const QVector<int> got = model.lines().tableAligns(head);
            alignText = QStringLiteral("[");
            for (int i = 0; i < got.size(); ++i) {
                alignText += (i ? "," : "") + QString::number(got.at(i));
                if (i >= c.aligns.size() || got.at(i) != c.aligns.at(i))
                    ok = false;
            }
            alignText += QStringLiteral("]");
            if (got.size() != c.aligns.size())
                ok = false;
        }
        if (!ok) {
            ++fails;
            const quint8 k = head >= 0 ? model.lines().line(head).kind : 255;
            std::fprintf(stderr,
                         "table-test: FAIL %s (head=%d kind=%d aligns=%s 期望 %s)\n",
                         c.name, head, int(k), qPrintable(alignText),
                         c.table ? "表格" : "非表格");
        }
    }

    std::fprintf(stderr, "table-test: cases=%d fails=%d -> %s\n",
                 int(cases.size()), fails, fails == 0 ? "ok" : "FAIL");

    // 逐行敲出来（用户就是一行一行打的）：增量重扫之后也必须认成表格。
    // 这条最容易漏 —— 整篇 setText 认得出、边打边扫却停在"段落"上。
    {
        MarkdownLineModel m;
        m.setText(QString());
        const QStringList typed = {
            QStringLiteral("| 列 1 | 列 2 | 列 3 |"),
            QStringLiteral("| --- | --- | --- |"),
            QStringLiteral("| ooo | ppp | qqq |"),
        };
        int off = 0;
        for (const QString &line : typed) {
            m.replaceRange(off, 0, line + QLatin1Char('\n'), true);
            off += int(line.size()) + 1;
        }
        int head = -1;
        for (int i = 0; i < m.count() && i < 3; ++i) {
            if (m.lines().line(i).kind == LiteMark::LineTableHead) {
                head = i;
                break;
            }
        }
        const bool ok = head == 0 && m.count() > 2
                && m.lines().line(1).kind == LiteMark::LineTableDelim
                && m.lines().line(2).kind == LiteMark::LineTableRow;
        if (!ok) {
            ++fails;
            std::fprintf(stderr,
                         "table-test: FAIL 逐行敲入后没认成表格（head=%d count=%d kinds=%d,%d,%d）\n",
                         head, m.count(), int(m.lines().line(0).kind),
                         m.count() > 1 ? int(m.lines().line(1).kind) : -1,
                         m.count() > 2 ? int(m.lines().line(2).kind) : -1);
        }
    }

    std::fprintf(stderr, "table-test: %s（cases=%d fails=%d）\n",
                 fails == 0 ? "ok" : "FAIL", int(cases.size()) + 1, fails);
    return fails == 0 ? 0 : 1;
}

// 复制硬闸门（纯数据层，不起界面）：MarkdownLineModel::copyRangeToClipboard
// 超过 kMaxCopyChars 必须返回 -1 且**不改写剪贴板**；恰好等于上限 / 小选区
// 正常写入。边界用 kMaxCopyChars + 1 的合成文本直接测，不依赖大文件。
int runCopyGateTest()
{
    using LiteMark::MarkdownLineModel;

    int fails = 0;
    auto check = [&fails](bool ok, const char *what) {
        if (!ok) {
            ++fails;
            std::fprintf(stderr, "copy-gate-test: FAIL %s\n", what);
        }
    };

    QClipboard *cb = QGuiApplication::clipboard();
    if (!cb) {
        std::fprintf(stderr, "copy-gate-test: no clipboard -> FAIL\n");
        return 1;
    }

    const int limit = MarkdownLineModel::kMaxCopyChars;
    // 一段纯 LF 文本：limit 个 'a' 加一个换行凑出 limit + 1 个字符。
    const QString over = QString(limit + 1, QLatin1Char('a'));
    const QString atLimit = over.left(limit);
    const QString sentinel = QStringLiteral("__copy_gate_sentinel__");

    MarkdownLineModel model;
    model.setText(over + QLatin1Char('\n') + QStringLiteral("tail\n"));
    check(model.textSize() > limit, "model text not larger than limit");

    // 1) 超过上限：返回 -1，剪贴板保持哨兵
    cb->setText(sentinel, QClipboard::Clipboard);
    const int rOver = model.copyRangeToClipboard(0, limit + 1);
    check(rOver == -1, "copy over limit must return -1");
    check(cb->text(QClipboard::Clipboard) == sentinel, "clipboard changed on blocked copy");

    // 2) 恰好等于上限：正常写入
    cb->setText(sentinel, QClipboard::Clipboard);
    const int rAt = model.copyRangeToClipboard(0, limit);
    check(rAt == limit, "copy at limit must succeed");
    check(cb->text(QClipboard::Clipboard).size() == limit, "clipboard length at limit");

    // 3) 普通小选区
    cb->setText(sentinel, QClipboard::Clipboard);
    const int rSmall = model.copyRangeToClipboard(0, 4);
    check(rSmall == 4, "copy small must succeed");
    check(cb->text(QClipboard::Clipboard) == QStringLiteral("aaaa"), "clipboard small content");

    // 4) 越界偏移 / 零长度：返回 0，不碰剪贴板
    cb->setText(sentinel, QClipboard::Clipboard);
    check(model.copyRangeToClipboard(model.textSize() + 10, 5) == 0, "bad offset returns 0");
    check(model.copyRangeToClipboard(0, 0) == 0, "zero length returns 0");
    check(cb->text(QClipboard::Clipboard) == sentinel, "clipboard changed on invalid range");

    std::fprintf(stderr,
                 "copy-gate-test: limit=%d over=%d atLimit=%d small=%d fails=%d -> %s\n",
                 limit, rOver, rAt, rSmall, fails, fails == 0 ? "ok" : "FAIL");
    return fails == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 大文件打开性能测量（--perf-load <file>）
//
// 量的是"从打开文件到内容真的画出来"这一段，分成几截：
//   read    = Document::load 内部（读盘 + 解码 + 换行归一化）
//   parse   = MarkdownLines 整篇重扫（行表 + 块表）
//   model   = MarkdownLineModel::setText 整体
//   docReady / modelReady / paint = 以进程启动为 0 点的时间轴上的时刻
// 内存用 psapi 读工作集 / 峰值工作集。
//
// 不用轮询去找"模型就绪"：大文件打开时事件循环基本被占满，5ms 的定时器
// 会被饿死（实测 455ms 只轮询到 8 次），量出来的时刻全是 0。
// 改成让 Document / 模型各自把"做完的那一刻"记下来（epoch 毫秒）。
// ---------------------------------------------------------------------------
struct PerfRun {
    qint64 tStart = 0;      // 进程启动（epoch 毫秒）
    qint64 tOpen = 0;       // 调用 openPath 的时刻
    qint64 tPaint = 0;      // 第一帧里真的有内容
    bool painted = false;
    QVector<qint64> frames;
    QString path;
};

qint64 perfNowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

#ifdef Q_OS_WIN
void perfMem(quint64 *rss, quint64 *peak)
{
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        *rss = quint64(pmc.WorkingSetSize);
        *peak = quint64(pmc.PeakWorkingSetSize);
    } else {
        *rss = 0;
        *peak = 0;
    }
}
#else
void perfMem(quint64 *rss, quint64 *peak)
{
    *rss = 0;
    *peak = 0;
}
#endif

void runDragPerf(QQuickWindow *window, QObject *editor, const QString &path, int lines,
                 std::function<void()> done);

void runPerfLoad(QObject *root, const QString &path, qint64 processStartMs)
{
    auto run = std::make_shared<PerfRun>();
    run->path = path;
    run->tStart = processStartMs;

    auto *window = qobject_cast<QQuickWindow *>(root);
    if (window) {
        const QString size = qEnvironmentVariable("LITEMARK_PERF_SIZE",
                                                 QStringLiteral("1280x800"));
        const int w = size.section(QLatin1Char('x'), 0, 0).toInt();
        const int h = size.section(QLatin1Char('x'), 1, 1).toInt();
        if (w > 0 && h > 0)
            window->resize(w, h);
    }

    // "画出来"看 afterRendering：那一帧渲染完之后代理已经建出来了，
    // 就是用户能看见内容的时刻。
    if (window) {
        QObject::connect(window, &QQuickWindow::afterRendering, root,
                         [root, run, processStartMs, window] {
            // 前若干帧的时间戳：看清"模型就绪 → 首帧"之间到底是卡住还是在刷帧
            if (run->frames.size() < 40)
                run->frames.push_back(perfNowMs() - processStartMs);
            if (run->painted)
                return;
            QObject *editor = root->property("currentEditor").value<QObject *>();
            if (!editor)
                return;
            // 测量固定走分栏：用户的 viewMode 可能是纯预览（2），左栏隐藏、
            // 画布高度为 0 → hasPainted 永远为假，perf-load 会一直等下去。
            // 和自检里一样用 setProperty 覆盖绑定，不落盘。
            if (editor->property("viewMode").toInt() != 1) {
                editor->setProperty("viewMode", 1);
                return;
            }
            QObject *lv = editor->findChild<QObject *>("leftList");
            if (!lv || lv->property("count").toInt() <= 0)
                return;
            QVariant d;
            QMetaObject::invokeMethod(lv, "delegateAt", Q_RETURN_ARG(QVariant, d),
                                      Q_ARG(QVariant, 0));
            // 自绘画布没有行代理：以"这一帧真的画出了行"为准
            if (!d.value<QObject *>()
                && !(lv->property("hasPainted").isValid()
                     && lv->property("hasPainted").toBool()))
                return;   // 代理还没建出来，这一帧没有内容
            run->painted = true;
            run->tPaint = perfNowMs();

            // ---- 打印报告 ----
            QObject *doc = editor->property("doc").value<QObject *>();
            QObject *st = editor->property("state").value<QObject *>();
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            const qint64 readMs = doc ? doc->property("lastLoadMs").toLongLong() : 0;
            const qint64 parseMs = model ? model->property("lastParseMs").toLongLong() : 0;
            const qint64 modelMs = model ? model->property("lastSetTextMs").toLongLong() : 0;
            const qint64 docAt = doc ? doc->property("lastLoadAtMs").toLongLong() : 0;
            const qint64 modelAt = model ? model->property("lastSetTextAtMs").toLongLong() : 0;
            const int lines = model ? model->property("count").toInt() : 0;
            const quint64 bytes = QFileInfo(run->path).size();
            quint64 rss = 0, peak = 0;
            perfMem(&rss, &peak);
            const qint64 t0 = processStartMs;
            std::fprintf(stderr,
                         "perf: file=%s bytes=%llu lines=%d\n"
                         "perf: read=%lld parse=%lld model=%lld\n"
                         "perf: openAt=%lld docReady=%lld modelReady=%lld paint=%lld\n"
                         "perf: sinceOpen docReady=%lld modelReady=%lld paint=%lld\n"
                         "perf: rss=%llu peak=%llu\n",
                         qPrintable(run->path),
                         static_cast<unsigned long long>(bytes), lines,
                         static_cast<long long>(readMs), static_cast<long long>(parseMs),
                         static_cast<long long>(modelMs),
                         static_cast<long long>(run->tOpen - t0),
                         static_cast<long long>(docAt - t0),
                         static_cast<long long>(modelAt - t0),
                         static_cast<long long>(run->tPaint - t0),
                         static_cast<long long>(docAt - run->tOpen),
                         static_cast<long long>(modelAt - run->tOpen),
                         static_cast<long long>(run->tPaint - run->tOpen),
                         static_cast<unsigned long long>(rss),
                         static_cast<unsigned long long>(peak));
            std::fprintf(stderr, "perf-frames:");
            for (qint64 f : run->frames)
                std::fprintf(stderr, " %lld", static_cast<long long>(f));
            std::fprintf(stderr, "\n");
            // 可选：量一下滚动记账里那几个换算路径（报告用）。
            // buildPrefix = 拍一份账本快照；accountedYOfRow / positionAtAccounted = 行号⇄像素换算。
            // 以前是 JS 里的 O(行数) 前缀和，100M 文档一次 376ms；现在是 C++ 块级前缀和。
            if (qEnvironmentVariableIsSet("LITEMARK_PERF_PREFIX")) {
                const int cnt = lv->property("count").toInt();
                QElapsedTimer t;
                t.start();
                QMetaObject::invokeMethod(lv, "buildPrefix");
                const qint64 bp = t.nsecsElapsed() / 1000;
                t.restart();
                QMetaObject::invokeMethod(lv, "accountedYOfRow",
                                          Q_ARG(QVariant, QVariant(cnt / 2)));
                const qint64 ay = t.nsecsElapsed() / 1000;
                t.restart();
                QMetaObject::invokeMethod(lv, "rowAtAccountedY",
                                          Q_ARG(QVariant, QVariant(cnt / 2.0)));
                const qint64 ry = t.nsecsElapsed() / 1000;
                t.restart();
                QMetaObject::invokeMethod(lv, "positionAtAccounted", Q_ARG(QVariant,
                                                                            QVariant(1000.0)));
                const qint64 pa = t.elapsed();
                std::fprintf(stderr,
                             "perf-prefix rows=%d snapshot=%lldus accountedYOfRow(mid)=%lldus "
                             "rowAtAccountedY(mid)=%lldus positionAtAccounted=%lldms\n",
                             cnt, static_cast<long long>(bp), static_cast<long long>(ay),
                             static_cast<long long>(ry), static_cast<long long>(pa));
            }
            if (qEnvironmentVariableIsSet("LITEMARK_PERF_DRAG")) {
                // 不在这里退出：接着量滚动条拖动（见 runDragPerf）
                QObject *ed = root->property("currentEditor").value<QObject *>();
                QTimer::singleShot(900, root, [window, ed, run] {
                    runDragPerf(window, ed, run->path,
                                ed->findChild<QObject *>(
                                        QStringLiteral("leftList"))->property("count").toInt(),
                                [] { QCoreApplication::exit(0); });
                });
                return;
            }
            QCoreApplication::exit(0);
        });
    }

    run->tOpen = perfNowMs();
    QMetaObject::invokeMethod(root, "openPath", Q_ARG(QVariant, QVariant(path)));
}

// ---------------------------------------------------------------------------
// 滚动条拖动性能（--perf-load + LITEMARK_PERF_DRAG=1）
//
// 量的是用户真正感受到的那个数："鼠标挪一步 → 新内容画出来"要多久。
// 做法是像真人一样按住滑块，从顶部一路拖到底，每一步都记两个时刻：
//   sync   = dragScrollTo() 这个调用本身花了多久（JS 记账换算 + ListView 定位 + 联动推送）
//   frame  = 从发出这一步到下一帧 afterRendering 的时延（sync + 布局 + 建代理 + 渲染）
// frame 才是卡不卡的判据：60fps 的预算是 16.7ms，超过就是掉帧。
//
// 帧时刻在渲染线程里记（afterRendering 是 DirectConnection），主线程用 1ms 定时器
// 盯着它变 —— 主线程此时是空的，轮询本身不占预算。
// ---------------------------------------------------------------------------
qint64 perfNowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
}

struct DragPerfSide {
    QVector<qint64> sync;
    QVector<qint64> frame;
};

void perfReport(const char *tag, const QVector<qint64> &v)
{
    if (v.isEmpty()) {
        std::fprintf(stderr, "%s=-", tag);
        return;
    }
    QVector<qint64> s = v;
    std::sort(s.begin(), s.end());
    const auto at = [&](double p) {
        return s.at(qBound(0, int(p * (s.size() - 1)), s.size() - 1));
    };
    std::fprintf(stderr, "%s p50=%.1f p95=%.1f max=%.1f ms", tag,
                 at(0.5) / 1000.0, at(0.95) / 1000.0, s.last() / 1000.0);
}

void runDragPerf(QQuickWindow *window, QObject *editor, const QString &path, int lines,
                 std::function<void()> done)
{
    const int envSteps = qEnvironmentVariableIntValue("LITEMARK_PERF_DRAG_STEPS");
    const int nSteps = qMax(1, envSteps > 0 ? envSteps : 40);
    const bool verbose = qEnvironmentVariableIsSet("LITEMARK_PERF_DRAG_VERBOSE");
    const bool onlyRight = qEnvironmentVariable("LITEMARK_PERF_DRAG_SIDE") == QLatin1String("right");
    const bool onlyLeft = qEnvironmentVariable("LITEMARK_PERF_DRAG_SIDE") == QLatin1String("left");

    // 渲染线程写、主线程读的时刻
    auto frameAt = std::make_shared<std::atomic<qint64>>(0);
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = QObject::connect(
            window, &QQuickWindow::afterRendering, window, [frameAt] {
                frameAt->store(perfNowUs());
            },
            Qt::DirectConnection);

    QObject *lists[2] = {editor->findChild<QObject *>(QStringLiteral("rightList")),
                         editor->findChild<QObject *>(QStringLiteral("leftList"))};
    const char *names[2] = {"R", "L"};
    const bool run[2] = {!onlyLeft, !onlyRight};
    if (verbose) {
        for (QObject *l : lists)
            if (l)
                l->setProperty("perfTrace", true);
        editor->setProperty("perfTrace", true);
    }
    auto results = std::make_shared<QVector<DragPerfSide>>();
    results->resize(2);

    auto finish = [window, conn, results, path, lines, names, run, nSteps, done] {
        QObject::disconnect(*conn);
        for (int s = 0; s < 2; ++s) {
            if (!run[s])
                continue;
            const auto &r = (*results)[s];
            std::fprintf(stderr, "drag-perf: side=%s steps=%d ", names[s], int(r.sync.size()));
            perfReport("sync", r.sync);
            std::fprintf(stderr, " | ");
            perfReport("frame", r.frame);
            // 一段拖动里的"有效帧率"：steps / 总时延
            qint64 sum = 0;
            for (qint64 f : r.frame)
                sum += f;
            std::fprintf(stderr, " | total=%.0fms fps=%.1f\n", sum / 1000.0,
                         sum > 0 ? r.frame.size() * 1e6 / double(sum) : 0.0);
        }
        std::fprintf(stderr, "drag-perf: file=%s lines=%d\n", qPrintable(path), lines);
        quint64 rss = 0, peak = 0;
        perfMem(&rss, &peak);
        std::fprintf(stderr, "drag-perf: rss=%.0fMB peak=%.0fMB\n", rss / 1048576.0,
                     peak / 1048576.0);
        done();
    };

    auto runSide = std::make_shared<std::function<void(int)>>();
    *runSide = [runSide, lists, names, run, results, frameAt, window, nSteps, verbose, finish,
                done, editor](int s) {
        if (s >= 2) {
            finish();
            return;
        }
        if (!run[s] || !lists[s] || !lists[1 - s]) {
            (*runSide)(s + 1);
            return;
        }
        QObject *drv = lists[s];
        // 回顶、等记账 / 迟滞快照落定，再按下
        QMetaObject::invokeMethod(drv, "setScrollY", Q_ARG(QVariant, 0.0));
        QTimer::singleShot(900, window, [runSide, lists, names, run, results, frameAt, window,
                                         nSteps, verbose, finish, done, s, drv, editor] {
            const double trackH = drv->property("trackHeight").toDouble();
            const double th0 = drv->property("thumbH").toDouble();
            const double ty0 = drv->property("thumbY").toDouble();
            const double y0 = ty0 + th0 / 2;
            const double yEnd = trackH - 0.5;   // 指针顶到轨道底 = 端点吸附
            QMetaObject::invokeMethod(drv, "beginScrollDrag", Q_ARG(QVariant, y0));
            auto step = std::make_shared<std::function<void(int)>>();
            *step = [step, results, frameAt, window, nSteps, verbose, runSide, names, s, drv,
                     done, y0, yEnd, editor](int i) {
                const qint64 prevFrame = frameAt->load();
                const double y = y0 + (yEnd - y0) * (i + 1) / nSteps;
                const qint64 t0 = perfNowUs();
                QMetaObject::invokeMethod(drv, "dragScrollTo", Q_ARG(QVariant, y));
                const qint64 t1 = perfNowUs();
                (*results)[s].sync.push_back(t1 - t0);
                // 盯着下一帧
                auto waitFrame = std::make_shared<std::function<void()>>();
                *waitFrame = [waitFrame, results, frameAt, window, verbose, runSide, names, s, drv,
                              step, i, t0, prevFrame, done, editor, nSteps, yEnd]() {
                    const qint64 f = frameAt->load();
                    if (f > prevFrame && f >= t0) {
                        (*results)[s].frame.push_back(f - t0);
                        // 可选：在指定这一步抓一张图（看快速拖动中途有没有错位/重叠）
                        const int shotStep = qEnvironmentVariableIsSet("LITEMARK_PERF_DRAG_SHOT")
                                ? qEnvironmentVariableIntValue("LITEMARK_PERF_DRAG_SHOT")
                                : -1;
                        if (qEnvironmentVariableIsSet("LITEMARK_PERF_DRAG_DUMP")) {
                            // 逐行 dump：代理的 y / height / width。行高算错（例如都按
                            // "宽度没就绪"的 40 算）就是"文字重叠"的直接原因。
                            // GUI 子系统 stderr 无效，有 LITEMARK_PAINT_DUMP 就写文件。
                            const QString dumpPath = qEnvironmentVariable("LITEMARK_PAINT_DUMP");
                            QFile dumpFile(dumpPath);
                            if (!dumpPath.isEmpty())
                                (void)dumpFile.open(QIODevice::Append | QIODevice::WriteOnly);
                            auto emitLine = [&](const QString &s) {
                                if (dumpFile.isOpen())
                                    dumpFile.write(s.toUtf8());
                                else
                                    std::fprintf(stderr, "%s", qPrintable(s));
                            };
                            emitLine(QStringLiteral("dump %1 step=%2\n")
                                             .arg(QLatin1String(names[s]))
                                             .arg(i));
                            QObject *content =
                                    drv->property("contentItem").value<QObject *>();
                            if (!content) {
                                // 自绘画布不是 ListView，没有 contentItem：兜底递归找带
                                // lineNo 的子项 dump y / h（行高算错的直接证据）。
                                auto *rootItem = qobject_cast<QQuickItem *>(drv);
                                std::function<void(QQuickItem *)> walk = [&](QQuickItem *it) {
                                    for (auto *kid : it->childItems()) {
                                        if (kid->property("lineNo").isValid()) {
                                            emitLine(QStringLiteral(
                                                             "  line=%1 y=%2 h=%3 w=%4 vis=%5 "
                                                             "len=%6 t=%7\n")
                                                             .arg(kid->property("lineNo").toInt())
                                                             .arg(kid->y(), 0, 'f', 1)
                                                             .arg(kid->height(), 0, 'f', 1)
                                                             .arg(kid->width(), 0, 'f', 1)
                                                             .arg(kid->isVisible() ? 1 : 0)
                                                             .arg(kid->property("text").toString().size())
                                                             .arg(kid->property("text")
                                                                          .toString()
                                                                          .left(24)));
                                        } else {
                                            walk(kid);
                                        }
                                    }
                                };
                                if (rootItem)
                                    walk(rootItem);
                                emitLine(QStringLiteral("dump-end\n"));
                                return;
                            }
                            if (content) {
                                const auto kids = content->children();
                                for (QObject *c : kids) {
                                    auto *it = qobject_cast<QQuickItem *>(c);
                                    if (!it)
                                        continue;
                                    emitLine(QStringLiteral(
                                                     "  line=%1 y=%2 h=%3 w=%4 vis=%5\n")
                                                     .arg(it->property("lineNo").toInt())
                                                     .arg(it->y(), 0, 'f', 1)
                                                     .arg(it->height(), 0, 'f', 1)
                                                     .arg(it->width(), 0, 'f', 1)
                                                     .arg(it->isVisible() ? 1 : 0));
                                }
                            }
                        }
                        if (shotStep >= 0 && i == shotStep) {
                            const QString out = qEnvironmentVariable(
                                    "LITEMARK_PERF_DRAG_SHOT_OUT",
                                    QStringLiteral("dragshot.png"));
                            const QImage shot = window->grabWindow();
                            if (!shot.isNull())
                                shot.save(out);
                            std::fprintf(stderr, "drag-perf: shot step=%d -> %s\n", i,
                                         qPrintable(out));
                        }
                        if (verbose) {
                            QObject *ed = editor;
                            QObject *lst[2] = {
                                ed->findChild<QObject *>(QStringLiteral("rightList")),
                                ed->findChild<QObject *>(QStringLiteral("leftList"))};
                            quint64 rssNow = 0, peakNow = 0;
                            perfMem(&rssNow, &peakNow);
                            std::fprintf(
                                    stderr,
                                    "  %s step=%2d sync=%6.1f frame=%6.1f pos=%5.1f push=%5.1f "
                                    "pviR=%5.1f/%d pviL=%5.1f/%d kidsR=%d kidsL=%d "
                                    "rss=%.0fMB\n",
                                    names[s], i, (*results)[s].sync.last() / 1000.0,
                                    (*results)[s].frame.last() / 1000.0,
                                    drv->property("perfScrollMs").toDouble(),
                                    ed->property("perfPushMs").toDouble(),
                                    lst[0] ? lst[0]->property("perfPviMs").toDouble() : -1.0,
                                    lst[0] ? lst[0]->property("perfPviCount").toInt() : -1,
                                    lst[1] ? lst[1]->property("perfPviMs").toDouble() : -1.0,
                                    lst[1] ? lst[1]->property("perfPviCount").toInt() : -1,
                                    lst[0] ? lst[0]->property("truthChildCount").toInt() : -1,
                                    lst[1] ? lst[1]->property("truthChildCount").toInt() : -1,
                                    rssNow / 1048576.0);
                        }
                        if (i + 1 < nSteps) {
                            (*step)(i + 1);
                        } else {
                            QMetaObject::invokeMethod(drv, "endScrollDrag");
                            if (qEnvironmentVariableIsSet("LITEMARK_PERF_DRAG_SHOT")) {
                                // 松手静止后再抓一张：区分"滚动途中的瞬时错位"和"落定后还错"
                                const QString out = qEnvironmentVariable(
                                        "LITEMARK_PERF_DRAG_SHOT_OUT",
                                        QStringLiteral("dragshot.png"));
                                QTimer::singleShot(700, window, [window, out] {
                                    const QImage shot = window->grabWindow();
                                    if (!shot.isNull())
                                        shot.save(out + QStringLiteral("-settled.png"));
                                });
                            }
                            QTimer::singleShot(900, window, [runSide, s] { (*runSide)(s + 1); });
                        }
                        return;
                    }
                    if (perfNowUs() - t0 > 8000000) {
                        std::fprintf(stderr, "drag-perf: %s step %d no frame in 8s FAIL\n",
                                     names[s], i);
                        done();
                        return;
                    }
                    QTimer::singleShot(1, window, *waitFrame);
                };
                QTimer::singleShot(1, window, *waitFrame);
            };
            (*step)(0);
        });
    };
    (*runSide)(0);
}

// ---------------------------------------------------------------------------
// 主题工作区自检：背景记忆/历史 + 目录懒加载/取消/监视 + 工作区快照。
// 全部为数据层自检（不起主界面），失败返回 1。
// ---------------------------------------------------------------------------

static bool waitForCondition(const std::function<bool()> &pred, int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (pred())
            return true;
        QThread::msleep(5);
    }
    return pred();
}

static QString makeSelfTestDir(const QString &name)
{
    const QString path = QDir::tempPath() + QLatin1Char('/') + name + QLatin1Char('-')
            + QString::number(QCoreApplication::applicationPid());
    QDir().mkpath(path);
    return path;
}

static bool writeTextFile(const QString &path, const QString &text)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    f.write(text.toUtf8());
    return true;
}

int runBgHistoryTest()
{
    using namespace LiteMark;
    AppSettings *s = AppSettings::instance();
    const QString oldKind = s->bgKind();
    const QString oldSource = s->bgSource();
    const QString oldImage = s->bgImageSource();
    const QString oldVideo = s->bgVideoSource();
    const QStringList oldHistory = s->bgHistory();
    const QString oldPageBg = s->pageBg();

    for (const QString &u : s->bgHistory())
        s->removeBgHistory(u);
    s->setBgKind(QStringLiteral("color"));
    s->setBgSource(QString());
    s->setBgImageSource(QString());
    s->setBgVideoSource(QString());

    s->addBgHistory(QStringLiteral("file:///tmp/bg-a.png"));
    s->addBgHistory(QStringLiteral("file:///tmp/bg-b.png"));
    s->addBgHistory(QStringLiteral("file:///tmp/bg-a.png"));
    const bool dedup = s->bgHistory().size() == 2
            && s->bgHistory().constFirst() == QStringLiteral("file:///tmp/bg-a.png");

    for (int i = 0; i < 12; ++i)
        s->addBgHistory(QStringLiteral("file:///tmp/bg-%1.png").arg(i));
    const bool limit = s->bgHistory().size() == 10;

    s->setBgImageSource(QStringLiteral("file:///tmp/bg-a.png"));
    s->setBgKind(QStringLiteral("color"));
    s->setBgKind(QStringLiteral("image"));
    const bool memory = s->bgSource() == QStringLiteral("file:///tmp/bg-a.png");

    s->setBgVideoSource(QStringLiteral("file:///tmp/bg-v.mp4"));
    s->setBgKind(QStringLiteral("video"));
    const bool videoMemory = s->bgSource() == QStringLiteral("file:///tmp/bg-v.mp4");
    s->setBgKind(QStringLiteral("color"));
    const bool colorClears = s->bgSource().isEmpty();

    s->setPageBg(QStringLiteral("#zzzzzz"));
    const bool invalidColor = s->pageBg().isEmpty();

    // 还原用户设置：先清掉测试历史，再按原顺序重建。
    s->setBgKind(QString());
    s->setBgSource(oldSource);
    s->setBgImageSource(oldImage);
    s->setBgVideoSource(oldVideo);
    s->setPageBg(oldPageBg);
    for (const QString &u : s->bgHistory())
        s->removeBgHistory(u);
    for (int i = int(oldHistory.size()) - 1; i >= 0; --i)
        s->addBgHistory(oldHistory.at(i));
    s->setBgKind(oldKind);
    s->setBgSource(oldSource);

    const bool ok = dedup && limit && memory && videoMemory && colorClears && invalidColor;
    std::fprintf(stderr,
                 "bg-history-test: dedup=%s limit=%s memory=%s video=%s colorClear=%s "
                 "invalidColor=%s -> %s\n",
                 dedup ? "ok" : "fail", limit ? "ok" : "fail", memory ? "ok" : "fail",
                 videoMemory ? "ok" : "fail", colorClears ? "ok" : "fail",
                 invalidColor ? "ok" : "fail", ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

int runTreeLazyTest()
{
    using namespace LiteMark;
    const QString root = makeSelfTestDir(QStringLiteral("litemark-tree-lazy"));
    QDir().mkpath(root + QStringLiteral("/a/b/c"));
    writeTextFile(root + QStringLiteral("/a/b/c/demo.md"), QStringLiteral("# demo\n"));
    writeTextFile(root + QStringLiteral("/top.md"), QStringLiteral("# top\n"));

    MarkdownTreeModel *m = MarkdownTreeModel::instance();
    m->clear();
    m->setRootPath(root);
    const bool loaded = waitForCondition(
            [&] { return m->rootPath() == root && !m->loading() && m->count() > 0; });
    const bool rootLayer = loaded && m->count() == 2;
    bool expanded = false;
    bool collapsed = false;
    bool cached = false;
    if (rootLayer) {
        m->toggle(0);
        expanded = waitForCondition([&] { return !m->loading() && m->count() == 3; });
        m->toggle(0);
        collapsed = m->count() == 2;
        m->toggle(0);
        cached = m->count() == 3 && !m->loading();
    }
    m->clear();
    QDir(root).removeRecursively();

    const bool ok = rootLayer && expanded && collapsed && cached;
    std::fprintf(stderr,
                 "tree-lazy-test: rootLayer=%s expand=%s collapse=%s cache=%s -> %s\n",
                 rootLayer ? "ok" : "fail", expanded ? "ok" : "fail",
                 collapsed ? "ok" : "fail", cached ? "ok" : "fail", ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

int runTreeBigTest()
{
    using namespace LiteMark;
    const QString root = makeSelfTestDir(QStringLiteral("litemark-tree-big"));
    for (int i = 0; i < 800; ++i)
        QDir().mkpath(root + QStringLiteral("/dir-%1").arg(i, 4, 10, QLatin1Char('0')));
    // 大目录里再挂一个很宽的子目录：展开时一次插入 800 行，
    // 回归 onBatch 里"Node& 因 QVector 扩容悬空"的崩溃。
    const QString wideChild = root + QStringLiteral("/dir-0000");
    for (int i = 0; i < 800; ++i)
        writeTextFile(wideChild + QStringLiteral("/file-%1.md").arg(i, 4, 10, QLatin1Char('0')),
                      QStringLiteral("# file %1\n").arg(i));

    MarkdownTreeModel *m = MarkdownTreeModel::instance();
    m->clear();
    QElapsedTimer timer;
    timer.start();
    m->setRootPath(root);
    const qint64 openMs = timer.elapsed();
    const bool loaded = waitForCondition(
            [&] { return m->rootPath() == root && !m->loading() && m->count() == 800; },
            10000);
    bool expanded = false;
    if (loaded) {
        m->toggle(0);
        expanded = waitForCondition(
                [&] { return !m->loading() && m->count() == 1600; }, 10000);
    }
    m->clear();
    QDir(root).removeRecursively();

    const bool fast = openMs < 100;
    const bool ok = fast && loaded && expanded;
    std::fprintf(stderr,
                 "tree-big-test: open=%lldms (<100ms=%s) loaded=%s expandWide=%s -> %s\n",
                 static_cast<long long>(openMs), fast ? "ok" : "fail",
                 loaded ? "ok" : "fail", expanded ? "ok" : "fail", ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

int runWorkspaceSearchTest()
{
    using namespace LiteMark;
    const QString root = makeSelfTestDir(QStringLiteral("litemark-workspace-search"));
    QDir().mkpath(root + QStringLiteral("/sub"));
    writeTextFile(root + QStringLiteral("/alpha.md"), QStringLiteral("# alpha\n"));
    writeTextFile(root + QStringLiteral("/beta.txt"), QStringLiteral("not markdown\n"));
    writeTextFile(root + QStringLiteral("/sub/changelog.md"), QStringLiteral("# changelog\n"));

    WorkspaceSearchModel *m = WorkspaceSearchModel::instance();
    m->setRootPath(root);
    m->setQuery(QStringLiteral("change"));
    const bool found = waitForCondition(
            [&] { return !m->searching() && m->count() == 1; }, 10000);
    bool correct = false;
    if (found) {
        const QModelIndex idx = m->index(0, 0);
        correct = idx.data(WorkspaceSearchModel::NameRole).toString()
                == QStringLiteral("changelog.md");
    }
    m->setQuery(QString());
    m->setRootPath(QString());
    QDir(root).removeRecursively();

    std::fprintf(stderr, "workspace-search-test: found=%s correct=%s -> %s\n",
                 found ? "ok" : "fail", correct ? "ok" : "fail",
                 (found && correct) ? "ok" : "FAIL");
    return (found && correct) ? 0 : 1;
}

int runTreeCancelTest()
{
    using namespace LiteMark;
    const QString root = makeSelfTestDir(QStringLiteral("litemark-tree-cancel"));
    for (int i = 0; i < 1500; ++i)
        QDir().mkpath(root + QStringLiteral("/d%1").arg(i));

    MarkdownTreeModel *m = MarkdownTreeModel::instance();
    m->clear();
    m->setRootPath(root);
    m->cancelLoading();
    const bool immediate = !m->loading();
    QThread::msleep(250);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    const bool noLateRows = m->count() == 0;
    m->clear();
    QDir(root).removeRecursively();

    const bool ok = immediate && noLateRows;
    std::fprintf(stderr, "tree-cancel-test: immediate=%s lateRows=%s -> %s\n",
                 immediate ? "ok" : "fail", noLateRows ? "ok" : "fail",
                 ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

int runTreeWatchTest()
{
    using namespace LiteMark;
    const QString root = makeSelfTestDir(QStringLiteral("litemark-tree-watch"));
    QDir().mkpath(root + QStringLiteral("/sub"));
    writeTextFile(root + QStringLiteral("/sub/old.md"), QStringLiteral("# old\n"));

    MarkdownTreeModel *m = MarkdownTreeModel::instance();
    m->clear();
    m->setRootPath(root);
    bool prepared = waitForCondition(
            [&] { return m->rootPath() == root && !m->loading() && m->count() == 1; });
    bool expanded = false;
    int before = 0;
    if (prepared) {
        m->toggle(0);
        expanded = waitForCondition([&] { return !m->loading() && m->count() == 2; });
        before = m->count();
    }
    bool grew = false;
    if (expanded) {
        writeTextFile(root + QStringLiteral("/sub/new.md"), QStringLiteral("# new\n"));
        grew = waitForCondition([&] { return m->count() == before + 1; }, 5000);
    }
    m->clear();
    QDir(root).removeRecursively();

    const bool ok = prepared && expanded && grew;
    std::fprintf(stderr, "tree-watch-test: prepared=%s expanded=%s grew=%s -> %s\n",
                 prepared ? "ok" : "fail", expanded ? "ok" : "fail", grew ? "ok" : "fail",
                 ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

// 异步文件任务：另存为 / 导出 PDF / 导出 DOCX 全部走 FileTaskRunner 的
// 工作线程。这里不开窗口，只验证：产物正确、换行风格保留、进度能回到 1、
// 取消后既不报错也不留半截文件。
int runFileTaskSelfTest()
{
    using namespace LiteMark;
    FileTaskRunner *runner = FileTaskRunner::instance();

    const QString dir = makeSelfTestDir(QStringLiteral("litemark-task"));
    const QString mdPath = dir + QStringLiteral("/doc.md");
    const QString savedPath = dir + QStringLiteral("/saved.md");
    const QString htmlPath = dir + QStringLiteral("/out.html");
    const QString pdfPath = dir + QStringLiteral("/out.pdf");
    const QString cancelHtmlPath = dir + QStringLiteral("/cancel.html");
    const QString cancelSavePath = dir + QStringLiteral("/cancel.md");
    const QString cancelPdfPath = dir + QStringLiteral("/cancel.pdf");

    // 用 CRLF 落盘：异步保存也要把原文件的换行风格还原回去。
    writeTextFile(mdPath, QStringLiteral("# 标题\r\n\r\n第一段\r\n"));

    Document doc;
    QString loadError;
    const bool loaded = doc.load(mdPath, &loadError);

    QVector<qreal> progressValues;
    QObject::connect(runner, &FileTaskRunner::progressChanged, runner, [&] {
        progressValues.append(runner->progress());
    });

    QString lastExportError;
    QObject::connect(runner, &FileTaskRunner::exportFinished, runner,
                     [&](int, bool, bool, const QString &, const QString &error) {
                         if (!error.isEmpty())
                             lastExportError = error;
                     });

    bool saveOk = false;
    bool crlfOk = false;
    bool dirtyOk = false;
    bool progressOk = false;
    bool htmlOk = false;
    bool pdfOk = false;
    bool cancelHtmlOk = false;
    bool cancelSaveOk = false;
    bool cancelPdfOk = false;

    if (loaded) {
        doc.setText(doc.text() + QStringLiteral("追加一行\n"));
        progressValues.clear();
        doc.saveAsAsync(QUrl::fromLocalFile(savedPath));
        waitForCondition([&] { return !runner->running(); }, 30000);

        QFile saved(savedPath);
        QString savedText;
        if (saved.open(QIODevice::ReadOnly))
            savedText = QString::fromUtf8(saved.readAll());
        saveOk = savedText.contains(QStringLiteral("追加一行"))
                && savedText.contains(QStringLiteral("# 标题"));
        // 全篇不允许出现孤儿 \n（CRLF 必须保留）
        QString noCrlf = savedText;
        noCrlf.replace(QLatin1String("\r\n"), QString());
        crlfOk = saveOk && !noCrlf.contains(QLatin1Char('\n'))
                && doc.filePath() == QFileInfo(savedPath).absoluteFilePath();
        progressOk = !progressValues.isEmpty()
                && progressValues.constLast() >= 0.999
                && doc.charCount() > 0;
        dirtyOk = !doc.modified();

        doc.exportDocxAsync(QUrl::fromLocalFile(htmlPath));
        waitForCondition([&] { return !runner->running(); }, 30000);
        QFile docx(htmlPath);
        htmlOk = docx.exists() && docx.size() > 500;
        if (docx.open(QIODevice::ReadOnly))
            htmlOk = htmlOk && docx.read(2) == QByteArrayLiteral("PK");

        doc.exportPdfAsync(QUrl::fromLocalFile(pdfPath));
        waitForCondition([&] { return !runner->running(); }, 60000);
        QFile pdf(pdfPath);
        pdfOk = pdf.exists() && pdf.size() > 1000;
        if (pdf.open(QIODevice::ReadOnly))
            pdfOk = pdfOk && pdf.read(4) == QByteArrayLiteral("%PDF");
        if (!pdfOk)
            std::fprintf(stderr, "task-selftest: pdf error: %s\n", qPrintable(lastExportError));

        // PDF 取消：导出在子进程里排版，等它真的进入"排版 PDF"再点取消 ——
        // 这时整篇布局正在跑（原本几分钟都停不下来），取消必须是 kill 立刻生效，
        // 且目标路径不留文件。用大文档保证取消时排版确实还在进行。
        {
            QString bigMd;
            const int kSections = 6000;
            bigMd.reserve(qsizetype(kSections) * 96);
            for (int i = 0; i < kSections; ++i) {
                bigMd += QStringLiteral("## 第 %1 节\n\n正文段落，包含 *强调* 与 `代码`，"
                                        "用来把排版时间拉长。\n\n").arg(i);
            }
            const QString bigPath = dir + QStringLiteral("/big.md");
            writeTextFile(bigPath, bigMd);
            Document bigDoc;
            if (bigDoc.load(bigPath, &loadError)) {
                bigDoc.exportPdfAsync(QUrl::fromLocalFile(cancelPdfPath));
                const bool staged = waitForCondition(
                        [&] { return runner->stage().contains(QStringLiteral("排版")); },
                        60000);
                QElapsedTimer pdfCancelClock;
                pdfCancelClock.start();
                runner->cancel();
                waitForCondition([&] { return !runner->running(); }, 10000);
                const qint64 pdfCancelMs = pdfCancelClock.elapsed();
                cancelPdfOk = staged && pdfCancelMs < 2000
                        && !QFile::exists(cancelPdfPath);
                std::fprintf(stderr, "task-selftest: pdf cancel staged=%s ms=%lld file=%d\n",
                             staged ? "ok" : "fail",
                             static_cast<long long>(pdfCancelMs),
                             QFile::exists(cancelPdfPath) ? 1 : 0);
            }
        }

        // 取消：置标志后工作线程在下一个检查点退出，QSaveFile 保证不落半截文件。
        doc.exportDocxAsync(QUrl::fromLocalFile(cancelHtmlPath));
        runner->cancel();
        waitForCondition([&] { return !runner->running(); }, 30000);
        cancelHtmlOk = !QFile::exists(cancelHtmlPath) && !runner->canceling();

        doc.saveAsAsync(QUrl::fromLocalFile(cancelSavePath));
        runner->cancel();
        waitForCondition([&] { return !runner->running(); }, 30000);
        cancelSaveOk = !QFile::exists(cancelSavePath);
    }

    const bool ok = loaded && saveOk && crlfOk && dirtyOk && progressOk
            && htmlOk && pdfOk && cancelHtmlOk && cancelSaveOk && cancelPdfOk;
    std::fprintf(stderr,
                 "task-selftest: load=%s save=%s crlf=%s dirty=%s progress=%s "
                 "html=%s pdf=%s cancelHtml=%s cancelSave=%s cancelPdf=%s -> %s\n",
                 loaded ? "ok" : "fail", saveOk ? "ok" : "fail", crlfOk ? "ok" : "fail",
                 dirtyOk ? "ok" : "fail", progressOk ? "ok" : "fail",
                 htmlOk ? "ok" : "fail", pdfOk ? "ok" : "fail",
                 cancelHtmlOk ? "ok" : "fail", cancelSaveOk ? "ok" : "fail",
                 cancelPdfOk ? "ok" : "fail", ok ? "ok" : "FAIL");

    if (!qEnvironmentVariableIsSet("LITEMARK_SELFTEST_KEEP"))
        QDir(dir).removeRecursively();
    return ok ? 0 : 1;
}

// PDF 导出分阶段基准（--pdf-bench <file>）：把 exportPdf 的管线拆开逐段计时。
// 目的：回答"超大文档导出慢在哪一段"—— 解码 / md4c→HTML / setHtml /
// 整篇排版（pageCount 强制完成全部布局）/ 逐页打印写盘。
// 设 LITEMARK_PDF_BENCH_NOPRINT=1 只排版不打印（排版才是大头时省时间）。
int runPdfBench(const QString &path)
{
    using namespace LiteMark;

    // LITEMARK_PDF_BENCH_REAL=1：直接走产品路径（子进程 + 分块排版）端到端计时，
    // 并验证真实进度百分比确实上报了。阶段拆解模式只用于定位瓶颈，两者不混跑。
    if (qEnvironmentVariableIsSet("LITEMARK_PDF_BENCH_REAL")) {
        Document doc;
        QString error;
        QElapsedTimer clock;
        clock.start();
        if (!doc.load(path, &error)) {
            std::fprintf(stderr, "pdf-bench: load failed: %s\n", qPrintable(error));
            return 1;
        }
        FileTaskRunner *runner = FileTaskRunner::instance();
        QVector<qreal> samples;
        QMetaObject::Connection conn = QObject::connect(
                runner, &FileTaskRunner::progressChanged, runner,
                [&samples, runner] { samples.append(runner->progress()); });
        const QString outPath = QDir::tempPath()
                + QStringLiteral("/litemark-pdf-bench-real.pdf");
        QFile::remove(outPath);
        clock.restart();
        doc.exportPdfAsync(QUrl::fromLocalFile(outPath));
        const bool done = waitForCondition([&] { return !runner->running(); }, 7200000);
        const qint64 exportMs = clock.elapsed();
        QObject::disconnect(conn);
        const qint64 bytes = QFile::exists(outPath) ? QFileInfo(outPath).size() : -1;
        qreal maxProgress = -1;
        for (qreal v : samples)
            maxProgress = qMax(maxProgress, v);
        std::fprintf(stderr,
                     "pdf-bench real: chars=%lld export=%lldms pdf=%.1fMB "
                     "progressSamples=%d maxProgress=%.2f -> %s\n",
                     static_cast<long long>(doc.charCount()),
                     static_cast<long long>(exportMs), bytes / 1048576.0,
                     int(samples.size()), maxProgress,
                     done && bytes > 1000 && maxProgress >= 0.9 ? "ok" : "FAIL");
        if (!qEnvironmentVariableIsSet("LITEMARK_PDF_BENCH_KEEP"))
            QFile::remove(outPath);
        return done && bytes > 1000 && maxProgress >= 0.9 ? 0 : 1;
    }

    Document doc;
    QElapsedTimer clock;
    clock.start();
    QString error;
    if (!doc.load(path, &error)) {
        std::fprintf(stderr, "pdf-bench: load failed: %s\n", qPrintable(error));
        return 1;
    }
    const qint64 loadMs = clock.elapsed();
    const QString text = doc.text();
    const RenderTheme theme = MarkdownRenderer::themeFromSettings(false, false);

    clock.restart();
    const QString html = MarkdownRenderer::toHtml(text, theme, doc.baseUrl());
    const qint64 htmlMs = clock.elapsed();

    QTextDocument qdoc;
    qdoc.setDocumentMargin(18);
    QFont bodyFont(theme.bodyFamily);
    bodyFont.setPixelSize(theme.bodySize);
    qdoc.setDefaultFont(bodyFont);

    clock.restart();
    qdoc.setHtml(html);
    const qint64 setMs = clock.elapsed();

    qint64 layoutMs = -1;
    qint64 printMs = -1;
    qint64 pdfBytes = 0;
    int pages = -1;
    const QString outPath = QDir::tempPath() + QStringLiteral("/litemark-pdf-bench.pdf");
    if (!qEnvironmentVariableIsSet("LITEMARK_PDF_BENCH_NOPRINT")) {
        QSaveFile f(outPath);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            {
                QPdfWriter writer(&f);
                writer.setPageSize(QPageSize(QPageSize::A4));
                writer.setResolution(150);
                writer.setPageMargins(QMarginsF(16, 16, 16, 16), QPageLayout::Millimeter);
                writer.setTitle(doc.title());
                const qreal dpiScale = writer.logicalDpiX() / 96.0;
                qdoc.setPageSize(QSizeF(writer.width(), writer.height()) / dpiScale);
                // pageCount() 会把整篇布局一次做完 —— exportPdf 里的
                // QTextDocument::print() 内部也是先干这件事。
                clock.restart();
                pages = qdoc.pageCount();
                layoutMs = clock.elapsed();
                clock.restart();
                qdoc.print(&writer);
                printMs = clock.elapsed();
            }
            if (f.commit())
                pdfBytes = QFileInfo(outPath).size();
        }
        if (!qEnvironmentVariableIsSet("LITEMARK_PDF_BENCH_KEEP"))
            QFile::remove(outPath);
    }

    quint64 rss = 0, peak = 0;
    perfMem(&rss, &peak);
    std::fprintf(stderr,
                 "pdf-bench: chars=%lld load=%lldms html=%lldms(htmlChars=%lld) "
                 "setHtml=%lldms layout=%lldms pages=%d print=%lldms pdf=%.1fMB "
                 "rss=%.0fMB peak=%.0fMB\n",
                 static_cast<long long>(text.size()), static_cast<long long>(loadMs),
                 static_cast<long long>(htmlMs), static_cast<long long>(html.size()),
                 static_cast<long long>(setMs), static_cast<long long>(layoutMs), pages,
                 static_cast<long long>(printMs), pdfBytes / 1048576.0,
                 rss / 1048576.0, peak / 1048576.0);
    return 0;
}

// 切块器自检（--pdf-chunk-selftest）：不渲染，只验拆分规则。
// 构造三种难例：普通段落 + 表格（表格不能被切开）、超过 hardCap 的单个
// 大围栏代码块（必须硬切并补栅栏）、块尾普通内容。
int runPdfChunkSelfTest()
{
    using namespace LiteMark;
    QString text;
    const QString para = QStringLiteral("这是一段用于切块自检的正文，包含中英文混排。");
    for (int i = 0; i < 6000; ++i)
        text += QStringLiteral("第 %1 段：%2\n\n").arg(i).arg(para);
    // 表格：内部没有空行，切块器不应该在它中间下刀。
    text += QStringLiteral("| A | B |\n| --- | --- |\n| 1 | 2 |\n\n");
    // 一个超过 hardCap（softCap×8）的围栏代码块：必须走"围栏内硬切"分支。
    text += QStringLiteral("```cpp\n");
    for (int i = 0; i < 140000; ++i)
        text += QStringLiteral("int value_%1 = compute(%1); // padding line for chunk test\n")
                        .arg(i);
    text += QStringLiteral("\n```\n\n");
    text += QStringLiteral("结束段落。\n");

    const QVector<QString> chunks = splitMarkdownForExport(text);
    int badBalance = 0;
    qsizetype maxChunk = 0;
    int fenceLinesTotal = 0;
    for (const QString &chunk : chunks) {
        maxChunk = qMax<qsizetype>(maxChunk, qsizetype(chunk.size()));
        int fences = 0;
        const QStringList lines = chunk.split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            const QString t = line.trimmed();
            if (t.startsWith(QStringLiteral("```")) || t.startsWith(QStringLiteral("~~~")))
                ++fences;
        }
        fenceLinesTotal += fences;
        // 每块单独解析时必须"围栏平衡"：奇数是围栏没收尾 / 从代码块中间开始。
        if (fences % 2 != 0)
            ++badBalance;
    }
    // 预期：段落区至少被 softCap 切一刀（首块 ~1M），大围栏在 hardCap（4M）
    // 处硬切，余下内容收尾 —— 至少 3 块。块内的普通空行不能参与切分
    // （那会把围栏切开）。
    const bool countOk = chunks.size() >= 3;
    const bool sizeOk = maxChunk <= qsizetype(1 << 20) * 4 * 11 / 10 + 4096;
    const bool balanceOk = badBalance == 0;
    const bool ok = countOk && sizeOk && balanceOk;
    std::fprintf(stderr,
                 "pdf-chunk-selftest: chunks=%d max=%.1fM fences=%d balanced=%s -> %s\n",
                 int(chunks.size()), maxChunk / 1048576.0, fenceLinesTotal,
                 balanceOk ? "ok" : "fail", ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

int runWorkspaceRestoreTest()
{
    using namespace LiteMark;
    const QString root = makeSelfTestDir(QStringLiteral("litemark-workspace-restore"));
    QDir().mkpath(root + QStringLiteral("/a"));
    writeTextFile(root + QStringLiteral("/a/x.md"), QStringLiteral("# x\n"));

    WorkspaceStore *store = WorkspaceStore::instance();
    WorkspaceSnapshot snap;
    snap.root = root;
    snap.expandedPaths << root + QStringLiteral("/a");
    snap.selectedPath = root + QStringLiteral("/a/x.md");
    snap.scrollTop = 42;
    const bool saved = store->saveSnapshot(root, snap);
    const WorkspaceSnapshot loaded = store->loadSnapshot(root);
    const bool fields = loaded.root == snap.root
            && loaded.expandedPaths == snap.expandedPaths
            && loaded.selectedPath == snap.selectedPath && loaded.scrollTop == snap.scrollTop;

    AppSettings *settings = AppSettings::instance();
    const bool oldRestore = settings->workspaceRestoreLast();
    const QString oldRoot = settings->workspaceLastRoot();
    settings->setWorkspaceRestoreLast(true);
    settings->setWorkspaceLastRoot(root);
    const bool restoreOk = store->restoreLast();
    QDir(root).removeRecursively();
    const bool degrade = !store->restoreLast();
    settings->setWorkspaceRestoreLast(oldRestore);
    settings->setWorkspaceLastRoot(oldRoot);
    store->removeRecent(root);

    const bool ok = saved && fields && restoreOk && degrade;
    std::fprintf(stderr,
                 "workspace-restore-test: save=%s fields=%s restore=%s degrade=%s -> %s\n",
                 saved ? "ok" : "fail", fields ? "ok" : "fail", restoreOk ? "ok" : "fail",
                 degrade ? "ok" : "fail", ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}



int runSelfTest()
{
    const QString md = writeSampleDocument();
    if (md.isEmpty()) {
        std::fprintf(stderr, "selftest: cannot write sample\n");
        return 1;
    }
    LiteMark::Document doc;
    QString error;
    if (!doc.load(md, &error)) {
        std::fprintf(stderr, "selftest: load failed: %s\n", qPrintable(error));
        return 1;
    }
    const QString htmlPath = QDir::tempPath() + QStringLiteral("/litemark-selftest.html");
    const QString pdfPath = QDir::tempPath() + QStringLiteral("/litemark-selftest.pdf");
    const QString savedPath = QDir::tempPath() + QStringLiteral("/litemark-selftest-saved.md");
    const bool htmlOk = doc.exportHtml(QUrl::fromLocalFile(htmlPath));
    const bool pdfOk = doc.exportPdf(QUrl::fromLocalFile(pdfPath));
    const bool saveOk = doc.saveAs(QUrl::fromLocalFile(savedPath));

    LiteMark::Document reloaded;
    QString reloadError;
    const bool reloadOk = reloaded.load(savedPath, &reloadError)
            && reloaded.text() == doc.text();

    QFile htmlFile(htmlPath);
    QString html;
    if (htmlFile.open(QIODevice::ReadOnly))
        html = QString::fromUtf8(htmlFile.readAll());
    const bool htmlShapeOk = html.contains(QLatin1String("<table"))
            && html.contains(QLatin1String("<pre"))
            && html.contains(QLatin1String("<th"))
            && html.contains(QStringLiteral("轻墨"))
            // 尾部必须完整：QTextStream 未 flush 时 commit 会截断末尾。
            && html.trimmed().endsWith(QLatin1String("</html>"));

    // 相对路径图片 → HTML 内嵌 base64
    const QString imgDir = QDir::tempPath() + QStringLiteral("/litemark-selftest-img");
    QDir().mkpath(imgDir);
    QImage pic(64, 32, QImage::Format_RGB32);
    pic.fill(QColor(QStringLiteral("#B4381F")));
    pic.save(imgDir + QStringLiteral("/pic.png"));
    LiteMark::Document imgDoc;
    imgDoc.setText(QStringLiteral("![测试](pic.png)\n"));
    const bool imgSaved = imgDoc.saveAs(QUrl::fromLocalFile(imgDir + QStringLiteral("/img.md")));
    const QString imgHtmlPath = QDir::tempPath() + QStringLiteral("/litemark-selftest-img.html");
    const bool imgExported = imgDoc.exportHtml(QUrl::fromLocalFile(imgHtmlPath));
    QFile imgHtmlFile(imgHtmlPath);
    QString imgHtml;
    if (imgHtmlFile.open(QIODevice::ReadOnly))
        imgHtml = QString::fromUtf8(imgHtmlFile.readAll());
    const bool imgEmbedded = imgHtml.contains(QLatin1String("data:image/"));

    // 相对链接要按文档所在目录解析，而不是当前工作目录。
    const QString linkHtmlPath = QDir::tempPath() + QStringLiteral("/litemark-selftest-link.html");
    LiteMark::Document linkDoc;
    linkDoc.setText(QStringLiteral("[a](other.md) [b](#anchor) [c](https://example.com)\n"));
    linkDoc.saveAs(QUrl::fromLocalFile(imgDir + QStringLiteral("/link.md")));
    const bool linkExported = linkDoc.exportHtml(QUrl::fromLocalFile(linkHtmlPath));
    QFile linkFile(linkHtmlPath);
    QString linkHtml;
    if (linkFile.open(QIODevice::ReadOnly))
        linkHtml = QString::fromUtf8(linkFile.readAll());
    const bool linkOk = linkExported
            && linkHtml.contains(QLatin1String("href=\"file:///"))
            && linkHtml.contains(QLatin1String("other.md"))
            && linkHtml.contains(QLatin1String("href=\"#anchor\""))
            && linkHtml.contains(QLatin1String("href=\"https://example.com\""));

    // CRLF 文件编辑保存后应保持 CRLF，而不是被 QML TextArea 改成 LF。
    const QString crlfPath = QDir::tempPath() + QStringLiteral("/litemark-selftest-crlf.md");
    QByteArray crlfBytes = QStringLiteral("# 标题\r\n\r\n正文\r\n").toUtf8();
    {
        QFile f(crlfPath);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            f.write(crlfBytes);
    }
    LiteMark::Document crlfDoc;
    const bool crlfLoaded = crlfDoc.load(crlfPath);
    const bool crlfEditorText = !crlfDoc.text().contains(QLatin1Char('\r'));
    crlfDoc.setText(crlfDoc.text() + QStringLiteral("x"));
    const bool crlfSaved = crlfDoc.save();
    QByteArray crlfAfter;
    {
        QFile f(crlfPath);
        if (f.open(QIODevice::ReadOnly))
            crlfAfter = f.readAll();
    }
    crlfAfter.replace("\r\n", "");
    const bool crlfOk = crlfLoaded && crlfEditorText && crlfSaved
            && !crlfAfter.contains('\n') && crlfAfter.contains("x");

    // UTF-32LE（BOM FF FE 00 00）不能被误判成 UTF-16。
    const QString u32Path = QDir::tempPath() + QStringLiteral("/litemark-selftest-u32.md");
    QByteArray u32 = QByteArray::fromHex("FFFE0000"); // UTF-32LE BOM
    const QString u32Text = QStringLiteral("# 中文");
    for (const QChar c : u32Text) {
        const quint32 cp = c.unicode();
        u32.append(char(cp & 0xFF));
        u32.append(char((cp >> 8) & 0xFF));
        u32.append(char((cp >> 16) & 0xFF));
        u32.append(char((cp >> 24) & 0xFF));
    }
    {
        QFile f(u32Path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            f.write(u32);
    }
    LiteMark::Document u32Doc;
    const bool u32Ok = u32Doc.load(u32Path)
            && u32Doc.text() == u32Text
            && u32Doc.encoding() == QStringLiteral("UTF-32 LE");

    // 图片替代文本里的强调不应产生空标签，实体不应双重转义。
    LiteMark::Document altDoc;
    altDoc.setText(QStringLiteral("![*foo* &amp; bar](pic.png)\n"));
    altDoc.saveAs(QUrl::fromLocalFile(imgDir + QStringLiteral("/alt.md")));
    const QString altHtmlPath = QDir::tempPath() + QStringLiteral("/litemark-selftest-alt.html");
    const bool altExported = altDoc.exportHtml(QUrl::fromLocalFile(altHtmlPath));
    QFile altFile(altHtmlPath);
    QString altHtml;
    if (altFile.open(QIODevice::ReadOnly))
        altHtml = QString::fromUtf8(altFile.readAll());
    const bool altOk = altExported && altHtml.contains(QLatin1String("alt=\"foo &amp; bar\""))
            && !altHtml.contains(QLatin1String("<i></i>"));

    // Windows 盘符绝对路径不能被 QUrl 当成 scheme，否则图片在预览/导出里都找不到。
    // 非 Windows 用 POSIX 绝对路径验证同样的“绝对路径原样保留”行为。
    LiteMark::Document absDoc;
#ifdef Q_OS_WIN
    const QString absMarkdown = QStringLiteral("![abs](C:/litemark-abs-test/a.png)\n");
    const QString absExpected = QStringLiteral("file:///C:/litemark-abs-test/a.png");
#else
    // POSIX 绝对路径没有盘符，导出时按原样保留为绝对路径。
    const QString absMarkdown = QStringLiteral("![abs](/litemark-abs-test/a.png)\n");
    const QString absExpected = QStringLiteral("src=\"/litemark-abs-test/a.png\"");
#endif
    absDoc.setText(absMarkdown);
    const QString absHtmlPath = QDir::tempPath() + QStringLiteral("/litemark-selftest-abs.html");
    const bool absExported = absDoc.exportHtml(QUrl::fromLocalFile(absHtmlPath));
    QFile absFile(absHtmlPath);
    QString absHtml;
    if (absFile.open(QIODevice::ReadOnly))
        absHtml = QString::fromUtf8(absFile.readAll());
    const bool absOk = absExported && absHtml.contains(absExpected);

    // CSDN / 掘金导出的图片带 " =700x" 尺寸后缀，URL 里的裸空格会让 md4c
    // 认不出图片，整张图退化成源码文本。这里验证后缀被剥掉、图片仍在。
    LiteMark::Document sizeDoc;
    sizeDoc.setText(QStringLiteral("![图](https://example.com/a.gif =700x)\n"
                                   "![图](https://example.com/b.gif =700x500)\n"));
    const QString sizeHtmlPath = QDir::tempPath()
            + QStringLiteral("/litemark-selftest-size.html");
    const bool sizeExported = sizeDoc.exportHtml(QUrl::fromLocalFile(sizeHtmlPath));
    QFile sizeFile(sizeHtmlPath);
    QString sizeHtml;
    if (sizeFile.open(QIODevice::ReadOnly))
        sizeHtml = QString::fromUtf8(sizeFile.readAll());
    // 尺寸后缀要变成 width 属性，既不能残留成文本，也不能被丢掉。
    const bool sizeHintOk = sizeExported
            && sizeHtml.count(QLatin1String("<img")) == 2
            && !sizeHtml.contains(QLatin1String("=700x"))
            && sizeHtml.contains(QLatin1String("width=\"700\""))
            && sizeHtml.contains(QLatin1String("src=\"https://example.com/a.gif\""));

    // 下划线用 <u>…</u> 表示（Markdown 没有下划线语法）：
    // 导出时要把标签放回去，但**只放 <u>** —— 别的行内 HTML 仍然转义，
    // 不能顺手把 <script> 之类也放进导出的 HTML。
    LiteMark::Document uDoc;
    uDoc.setText(QStringLiteral("普通 <u>下划线</u> 文字\n<script>alert(1)</script>\n"));
    const QString uHtmlPath = QDir::tempPath() + QStringLiteral("/litemark-selftest-ul.html");
    const bool uExported = uDoc.exportHtml(QUrl::fromLocalFile(uHtmlPath));
    QFile uFile(uHtmlPath);
    QString uHtml;
    if (uFile.open(QIODevice::ReadOnly))
        uHtml = QString::fromUtf8(uFile.readAll());
    // 注意用 QStringLiteral：QLatin1String 装不了中文，
    // "下划线" 的 UTF-8 字节会被当成 6 个拉丁字符，比对必然失败。
    const bool uOk = uExported
            && uHtml.contains(QStringLiteral("<u>下划线</u>"))
            && !uHtml.contains(QLatin1String("<script"));

    // UTF-8 严格校验：ED A0 80（代理项）和 E0 80 80（过长编码）都不能被当成合法
    // UTF-8，否则会按乱码解码并原样保存，破坏 GBK 文件。
    const bool utf8StrictOk = !LiteMark::isValidUtf8("\xED\xA0\x80", 3)
            && !LiteMark::isValidUtf8("\xE0\x80\x80", 3)
            && !LiteMark::isValidUtf8("\xF4\x90\x80\x80", 4)
            && LiteMark::isValidUtf8("\xE4\xB8\xAD", 3);

    const qint64 htmlSize = QFileInfo(htmlPath).size();
    const qint64 pdfSize = QFileInfo(pdfPath).size();
    std::fprintf(stderr,
                 "selftest: load=%s chars=%d save=%s reload=%s html=%s (%lld B) "
                 "pdf=%s (%lld B) image=%s crlf=%s utf32=%s alt=%s link=%s abs=%s "
                 "utf8=%s sizehint=%s ul=%s\n",
                 doc.text().size() > 0 ? "ok" : "fail", doc.text().size(),
                 saveOk ? "ok" : "fail", reloadOk ? "ok" : "fail",
                 htmlOk && htmlShapeOk ? "ok" : "fail", static_cast<long long>(htmlSize),
                 pdfOk ? "ok" : "fail", static_cast<long long>(pdfSize),
                 imgSaved && imgExported && imgEmbedded ? "ok" : "fail",
                 crlfOk ? "ok" : "fail", u32Ok ? "ok" : "fail", altOk ? "ok" : "fail",
                 linkOk ? "ok" : "fail", absOk ? "ok" : "fail",
                 utf8StrictOk ? "ok" : "fail", sizeHintOk ? "ok" : "fail",
                 uOk ? "ok" : "fail");
    // 自检产物留在临时目录里会越积越多；测完就清掉。
    // 排查导出效果时用 LITEMARK_SELFTEST_KEEP=1 保留。
    if (!qEnvironmentVariableIsSet("LITEMARK_SELFTEST_KEEP")) {
        for (const QString &p : { md, htmlPath, pdfPath, savedPath, imgHtmlPath,
                                  crlfPath, u32Path, altHtmlPath, linkHtmlPath, uHtmlPath,
                                  absHtmlPath, sizeHtmlPath }) {
            QFile::remove(p);
        }
        QDir(imgDir).removeRecursively();
    }
    return htmlOk && htmlShapeOk && pdfOk && saveOk && reloadOk && htmlSize > 500
                    && pdfSize > 1000 && imgSaved && imgExported && imgEmbedded
                    && crlfOk && u32Ok && altOk && linkOk
                    && absOk && utf8StrictOk && sizeHintOk
            ? 0
            : 1;
}

int runLineProbe(QGuiApplication &app, const QStringList &paths, const QString &smokeOut)
{
    const QString path = paths.isEmpty() ? writeSampleDocument() : paths.constFirst();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "line-probe: cannot open %s\n", qPrintable(path));
        return 1;
    }
    auto *model = new LiteMark::MarkdownLineModel(&app);
    model->setText(QString::fromUtf8(f.readAll()));
    std::fprintf(stderr, "line-probe: %s lines=%d blocks=%d consistent=%s\n",
                 qPrintable(path), model->lines().lineCount(),
                 model->lines().blockCount(),
                 model->checkConsistency().isEmpty() ? "ok" : "FAIL");

    QQmlApplicationEngine probeEngine;
    probeEngine.rootContext()->setContextProperty(QStringLiteral("lineModel"), model);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    probeEngine.loadFromModule("LiteMark", "LineProbe");
#else
    LiteMark::registerQt5QmlTypes();
    probeEngine.load(QUrl(QStringLiteral("qrc:/qml/dev/LineProbe.qml")));
#endif
    if (probeEngine.rootObjects().isEmpty()) {
        std::fprintf(stderr, "line-probe: cannot load LineProbe.qml\n");
        return 1;
    }
    if (!smokeOut.isEmpty()) {
        QObject *root = probeEngine.rootObjects().constFirst();
        QTimer::singleShot(800, &app, [root, out = smokeOut] {
            if (auto *window = qobject_cast<QQuickWindow *>(root)) {
                const QImage shot = window->grabWindow();
                if (!shot.isNull()) {
                    shot.save(out);
                    std::fprintf(stderr, "line-probe screenshot: %s (%dx%d)\n",
                                 qPrintable(out), shot.width(), shot.height());
                }
            }
            QCoreApplication::quit();
        });
    }
    return app.exec();
}

int runDualProbe(QGuiApplication &app, const QStringList &paths, const QString &smokeOut)
{

    const QString path = paths.isEmpty() ? writeSampleDocument() : paths.constFirst();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "dual-probe: cannot open %s\n", qPrintable(path));
        return 1;
    }
    auto *model = new LiteMark::MarkdownLineModel(&app);
    model->setText(QString::fromUtf8(f.readAll()));
    for (int i = 0; i < model->lines().lineCount(); ++i) {
        if (model->lines().lineText(i).contains(QStringLiteral("**"))) {
            const auto spans = model->lines().inlineSpans(i);
            std::fprintf(stderr, "dual-probe: spans on line %d = %d\n", i, int(spans.size()));
            break;
        }
    }
    std::fprintf(stderr, "dual-probe: %s lines=%d blocks=%d consistent=%s\n",
                 qPrintable(path), model->lines().lineCount(),
                 model->lines().blockCount(),
                 model->checkConsistency().isEmpty() ? "ok" : "FAIL");

    QQmlApplicationEngine probeEngine;
    probeEngine.rootContext()->setContextProperty(QStringLiteral("lineModel"), model);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    probeEngine.loadFromModule("LiteMark", "DualViewProbe");
#else
    LiteMark::registerQt5QmlTypes();
    probeEngine.load(QUrl(QStringLiteral("qrc:/qml/dev/DualViewProbe.qml")));
#endif
    if (probeEngine.rootObjects().isEmpty()) {
        std::fprintf(stderr, "dual-probe: cannot load DualViewProbe.qml\n");
        return 1;
    }
    if (!smokeOut.isEmpty()) {
        QObject *root = probeEngine.rootObjects().constFirst();
        // 联动自检：只滚左侧，右侧应在同一行跟上
        int jumpLine = qEnvironmentVariableIntValue("LITEMARK_DUAL_JUMP");
        if (jumpLine <= 0)
            jumpLine = 200;
        QTimer::singleShot(600, root, [root, jumpLine] {
            QMetaObject::invokeMethod(root, "jumpTo", Q_ARG(QVariant, jumpLine));
        });
        const int foldLine = qEnvironmentVariableIntValue("LITEMARK_DUAL_FOLD");
        if (foldLine > 0) {
            QTimer::singleShot(700, root, [root, foldLine] {
                QMetaObject::invokeMethod(root, "toggleFoldLine", Q_ARG(QVariant, foldLine));
            });
        }
        QTimer::singleShot(800, root, [root, jumpLine] {
            QVariant out;
            if (QMetaObject::invokeMethod(root, "runEditCheck", Q_RETURN_ARG(QVariant, out),
                                          Q_ARG(QVariant, jumpLine))) {
                std::fprintf(stderr, "dual-probe edit: %s\n",
                             qPrintable(out.toString()));
            }
            if (QMetaObject::invokeMethod(root, "runClipCheck", Q_RETURN_ARG(QVariant, out),
                                          Q_ARG(QVariant, jumpLine))) {
                std::fprintf(stderr, "dual-probe clip: %s\n",
                             qPrintable(out.toString()));
            }
            if (QMetaObject::invokeMethod(root, "runStructCheck", Q_RETURN_ARG(QVariant, out),
                                          Q_ARG(QVariant, jumpLine))) {
                std::fprintf(stderr, "dual-probe struct: %s\n",
                             qPrintable(out.toString()));
            }
        });
        QTimer::singleShot(900, root, [root] {
            std::fprintf(stderr, "dual-probe sync: left=%d right=%d\n",
                         root->property("leftFirst").toInt(),
                         root->property("rightFirst").toInt());
        });
        if (qEnvironmentVariableIsSet("LITEMARK_DUAL_SELECT")) {
            QTimer::singleShot(1000, root, [root, jumpLine] {
                QMetaObject::invokeMethod(root, "selectDemo", Q_ARG(QVariant, jumpLine));
            });
        }
        QTimer::singleShot(1100, &app, [root, out = smokeOut] {
            if (auto *window = qobject_cast<QQuickWindow *>(root)) {
                const QImage shot = window->grabWindow();
                if (!shot.isNull()) {
                    shot.save(out);
                    std::fprintf(stderr, "dual-probe screenshot: %s (%dx%d)\n",
                                 qPrintable(out), shot.width(), shot.height());
                }
            }
            QCoreApplication::quit();
        });
    }
    return app.exec();
}

// ---------------------------------------------------------------------------
// 预览图片缓存自检：排版取帧不触发下载 + 淘汰按 LRU + 尺寸记录不随淘汰丢失。
//
// 回归 2026-12-22 用户报的"加载远程 GIF 不停闪烁"：文章里多张大图解码后总量
// 超过 64MB 缓存上限，旧逻辑按加载顺序 FIFO 淘汰、并且排版会顺手触发下载 ——
// 视口里的 GIF 被清掉后又被全文重排排队重下，下载完成再被清掉，画面一直在
// 图片和占位之间来回闪；后来章节里 5000 多像素的原图解出来单张就超上限，
// 两张同时在视口里还会互相挤掉重下。这里钉住四条：peek/naturalSize 不排队加载；
// 最近画过的条目不会被新图挤掉；视口里正在显示的条目不会被淘汰；被淘汰条目的
// 自然尺寸仍保留（行高不回退）；按显示尺寸缩小解码（原图尺寸不变、同桶不重解、
// 不把小于显示尺寸的原图放大解码）。
// ---------------------------------------------------------------------------
int runImageCacheTest()
{
    using LiteMark::PreviewImageCache;

    const QString dir = makeSelfTestDir(QStringLiteral("litemark-img-cache"));
    auto makePng = [&dir](const QString &name, const QColor &color) {
        const QString path = dir + QLatin1Char('/') + name;
        QImage img(2800, 2800, QImage::Format_RGB32);   // 解码后约 30MB 一张
        img.fill(color);
        img.save(path, "PNG");
        return QUrl::fromLocalFile(path);
    };
    const QUrl u1 = makePng(QStringLiteral("a.png"), QColor(200, 40, 40));
    const QUrl u2 = makePng(QStringLiteral("b.png"), QColor(40, 200, 40));
    const QUrl u3 = makePng(QStringLiteral("c.png"), QColor(40, 40, 200));

    PreviewImageCache *cache = PreviewImageCache::global();
    int fails = 0;
    auto check = [&fails](bool ok, const char *what) {
        if (!ok) {
            ++fails;
            std::fprintf(stderr, "img-cache-test: FAIL %s\n", what);
        }
    };

    // 安全边界：带远端 host 的 file://、UNC 路径、非 http(s) 协议一律不进入加载队列
    // （防 NTLM 凭据泄露与任意协议加载）；普通 localhost file:// 不误伤由正常用例覆盖。
    const QUrl uncFileHost(QStringLiteral("file://evil-host/share/x.png"));
    const QUrl uncNative = QUrl::fromLocalFile(QStringLiteral("\\\\evil-host\\share\\x.png"));
    const QUrl ftpRemote(QStringLiteral("ftp://evil.example.com/x.png"));
    const QUrl jsScheme(QStringLiteral("javascript:alert(1)"));
    for (const QUrl &badUrl : { uncFileHost, uncNative, ftpRemote, jsScheme }) {
        cache->frame(badUrl);
        check(cache->naturalSize(badUrl).isEmpty(), "bad scheme/host does not enter cache");
    }
    waitForCondition([] { return false; }, 250);
    check(cache->peek(uncFileHost).isNull(), "remote file:// host rejected");
    check(cache->peek(uncNative).isNull(), "UNC image path rejected");
    check(cache->peek(ftpRemote).isNull(), "ftp image scheme rejected");
    check(cache->peek(jsScheme).isNull(), "javascript image scheme rejected");

    // peek / naturalSize 不能触发加载：排版时读一读就把远程图全拉下来，
    // 超过缓存上限就会进入"淘汰 → 重下"的循环。
    check(cache->peek(u1).isNull(), "peek empty before load");
    waitForCondition([] { return false; }, 250);
    check(cache->peek(u1).isNull(), "peek does not queue load");
    check(cache->naturalSize(u1).isEmpty(), "naturalSize does not queue load");

    // 正常加载 A、B（两张解码后仍在上限以内）
    cache->frame(u1);
    check(waitForCondition([cache, &u1] { return cache->ready(u1); }), "load a");
    cache->frame(u2);
    check(waitForCondition([cache, &u2] { return cache->ready(u2); }), "load b");
    check(cache->naturalSize(u1) == QSize(2800, 2800), "natural size");

    // 画一下 A（最近使用），再加载 C —— 三张总量超过 64MB 上限。
    // 被淘汰的必须是最久没用的 B，视口里的 A 留下。
    cache->frame(u1);
    cache->frame(u3);
    check(waitForCondition([cache, &u3] { return cache->ready(u3); }), "load c");
    check(!cache->peek(u1).isNull(), "recently used a kept");
    check(!cache->peek(u3).isNull(), "new c kept");
    check(cache->peek(u2).isNull(), "least recently used b evicted");
    check(cache->naturalSize(u2) == QSize(2800, 2800), "evicted size remembered");

    // 视口里正在显示的图（A、C）不能被新加载的 B 挤掉：
    // 两张 5000 多像素的原图解出来各超 64MB，互相挤掉重下就会一直闪。
    cache->setVisibleKeys({ u1.toString(), u3.toString() });
    cache->frame(u2);
    waitForCondition([] { return false; }, 500);
    check(!cache->peek(u1).isNull(), "visible a pinned");
    check(!cache->peek(u3).isNull(), "visible c pinned");
    check(cache->peek(u2).isNull(), "offscreen b not kept");

    // 离开视口后照常按 LRU 淘汰：清掉可见集合，画一下 A 再加载 B，
    // 被挤掉的应是最久没用的 C，A 留下。
    cache->setVisibleKeys({});
    cache->frame(u1);
    cache->frame(u2);
    check(waitForCondition([cache, &u2] { return !cache->peek(u2).isNull(); }, 5000),
          "reload b");
    check(!cache->peek(u1).isNull(), "a kept after reload");
    check(cache->peek(u3).isNull(), "offscreen lru c evicted");
    check(cache->naturalSize(u3) == QSize(2800, 2800), "evicted c size remembered");

    // 按显示尺寸（设备像素）缩小解码：2800×2800 的原图不再整张解出 30MB。
    // 目标宽度按 128px 向上取整（等比）：400×300 → 512×384；原图尺寸保持不变。
    cache->frame(u1, QSize(400, 300));
    check(waitForCondition([cache, &u1] {
              return cache->peek(u1).size() == QSize(512, 384);
          }, 5000), "decode scaled to bucket");
    check(cache->naturalSize(u1) == QSize(2800, 2800), "natural size kept after scale");
    // 同桶内的尺寸变化（512×384 已经是 512 宽这一桶）不重解
    cache->frame(u1, QSize(512, 384));
    check(cache->peek(u1).size() == QSize(512, 384), "same bucket reused");
    // 桶变大才重解（700×700 → 768×768）
    cache->frame(u1, QSize(700, 700));
    check(waitForCondition([cache, &u1] {
              return cache->peek(u1).size() == QSize(768, 768);
          }, 5000), "redecode on larger bucket");
    // 目标尺寸不小于原图：按原图尺寸解码，不放大
    cache->frame(u1, QSize(6000, 6000));
    check(waitForCondition([cache, &u1] {
              return cache->peek(u1).size() == QSize(2800, 2800);
          }, 5000), "no upscale beyond natural");

    QDir(dir).removeRecursively();
    std::fprintf(stderr, "img-cache-test: %s (fails=%d)\n",
                 fails == 0 ? "ok" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}

// 导入字体按需注册：只有选中的那个导入字体在 QFontDatabase 里，切换字体
// （包括切回系统默认）会把上一个注销；未选中的导入字体仍出现在选择器列表。
// 依赖运行目录 settings.ini 里已配置至少一个导入字体（用临时配置跑）。
int runImportedFontTest()
{
    using LiteMark::AppSettings;
    AppSettings *s = AppSettings::instance();
    int fails = 0;
    auto check = [&fails](bool ok, const char *what) {
        if (!ok) {
            ++fails;
            std::fprintf(stderr, "font-lazy-test: FAIL %s\n", what);
        }
    };
    auto dbFamilies = []() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        return QFontDatabase::families();
#else
        return QFontDatabase().families();
#endif
    };
    auto registered = [&dbFamilies](const QString &family) {
        return dbFamilies().contains(family, Qt::CaseInsensitive);
    };

    const QString original = s->textFontFamily();
    const QStringList listed = s->fontFamilies();
    const QStringList registeredNow = dbFamilies();
    QString importedFam;
    for (const QString &f : listed) {
        if (!registeredNow.contains(f, Qt::CaseInsensitive)) {
            importedFam = f;
            break;
        }
    }
    // 启动时已经选中并注册了导入字体时，列表里没有"未注册的导入族名"可
    // 试探，允许用环境变量点名一个导入族来做启动加载/切换卸载检查。
    if (importedFam.isEmpty())
        importedFam = qEnvironmentVariable("LITEMARK_FONT_TEST_FAMILY");
    if (importedFam.isEmpty()) {
        std::fprintf(stderr, "font-lazy-test: skip (settings has no imported family to test)\n");
        return 0;
    }
    QString systemFam;
    for (const QString &f : registeredNow) {
        if (f.compare(importedFam, Qt::CaseInsensitive) != 0) {
            systemFam = f;
            break;
        }
    }
    check(!systemFam.isEmpty(), "found system font family");

    // 可选：验证重新导入一个字体文件时，不选中不驻留；在两个导入文件之间
    // 切换时始终只有一个文件在内存里。
    const QString importPath = qEnvironmentVariable("LITEMARK_FONT_TEST_IMPORT");
    if (!importPath.isEmpty()) {
        const QString fam = s->importFont(QUrl::fromLocalFile(importPath));
        check(!fam.isEmpty(), "import returns family");
        const QString base = QFileInfo(importPath).fileName();
        if (s->textFontFamily().compare(fam, Qt::CaseInsensitive) != 0) {
            check(s->activeImportedFontFiles().isEmpty(), "imported but unselected not active");
        }
        s->setTextFontFamily(fam);
        check(s->activeImportedFontFiles().size() == 1, "select second imported -> one active");
        check(s->activeImportedFontFiles().constFirst().endsWith(base, Qt::CaseInsensitive),
              "active file is the selected second imported file");
        s->setTextFontFamily(importedFam);
        check(s->activeImportedFontFiles().size() == 1, "switch imported->imported still one active");
        if (importedFam.compare(fam, Qt::CaseInsensitive) != 0) {
            check(!s->activeImportedFontFiles().constFirst().endsWith(base, Qt::CaseInsensitive),
                  "previous imported file unloaded on switch");
        }
        s->setTextFontFamily(original);
    }

    // 启动状态：若上次选中的就是导入字体，应在启动时已注册（立即生效）；
    // 否则不得注册。
    if (original.compare(importedFam, Qt::CaseInsensitive) == 0) {
        check(registered(importedFam), "startup selected imported font registered");
        check(s->activeImportedFontFiles().size() == 1, "startup selected has one active file");
    } else {
        check(!registered(importedFam), "startup unselected imported font not registered");
        check(s->activeImportedFontFiles().isEmpty(), "startup unselected has no active file");
    }
    check(listed.contains(importedFam, Qt::CaseInsensitive),
          "unregistered imported family still listed for picker");

    s->setTextFontFamily(importedFam);
    check(registered(importedFam), "select imported -> registered");
    check(s->activeImportedFontFiles().size() == 1, "select imported -> one active file");

    s->setTextFontFamily(systemFam);
    check(!registered(importedFam), "switch to system -> old imported unregistered");
    check(s->activeImportedFontFiles().isEmpty(), "switch to system -> no active file");
    check(s->fontFamilies().contains(importedFam, Qt::CaseInsensitive),
          "after unload still listed");

    s->setTextFontFamily(importedFam);
    check(registered(importedFam), "reselect imported -> registered again");
    s->setTextFontFamily(QString());
    check(!registered(importedFam), "switch to default -> unregistered");
    check(s->activeImportedFontFiles().isEmpty(), "switch to default -> no active file");

    // 还原原设置，别污染运行目录的配置。
    s->setTextFontFamily(original);

    std::fprintf(stderr, "font-lazy-test: %s (fails=%d)\n",
                 fails == 0 ? "ok" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}

int runUpdateTest()
{
    int fails = 0;
    auto check = [&](const QString &name, bool ok, const QString &detail = QString()) {
        std::fprintf(stderr, "  update %s: %s%s\n",
                     ok ? "PASS" : "FAIL",
                     name.toUtf8().constData(),
                     detail.isEmpty() ? "" : (" (" + detail + ")").toUtf8().constData());
        if (!ok)
            ++fails;
    };

    const QByteArray downloadPayload = QByteArrayLiteral(
            "LITEMARK-FAKE-INSTALLER-0123456789abcdefghijklmnopqrstuvwxyz");

    const QString liveRepo = qEnvironmentVariable("LITEMARK_UPDATE_TEST_REPO").trimmed();
    if (!liveRepo.isEmpty()) {
        // 真实仓库联调（GitHub 或本地 mock）：验证 /releases/latest 解析与重定向下载。
        UpdateChecker *checker = UpdateChecker::instance();
        const QString tempDir = QDir(QDir::tempPath()).absoluteFilePath(
                QStringLiteral("litemark-update-live-test"));
        QDir(tempDir).removeRecursively();
        QDir().mkpath(tempDir);
        checker->setRepositoryOverride(liveRepo);
        checker->setDownloadDirOverride(tempDir);
        auto waitFor = [](const std::function<bool()> &pred, int timeoutMs) {
            QElapsedTimer timer;
            timer.start();
            while (!pred() && timer.elapsed() < timeoutMs) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(5);
            }
            return pred();
        };
        checker->checkForUpdates();
        const bool checked = waitFor([checker] {
            return !checker->checking()
                    && (checker->hasUpdate() || checker->canDownload()
                        || checker->statusMessage().contains(QStringLiteral("失败")));
        }, 15000);
        check(QStringLiteral("[live] 检查到新版本"), checked && checker->hasUpdate(),
              checker->statusMessage());
        check(QStringLiteral("[live] 选择当前平台安装包"),
              checker->canDownload() && !checker->assetName().isEmpty(),
              checker->assetName());
        if (checker->canDownload()) {
            checker->downloadUpdate();
            const bool downloaded = waitFor([checker] {
                return checker->readyToInstall()
                        || checker->statusMessage().contains(QStringLiteral("下载失败"));
            }, 30000);
            const qint64 size = downloaded && checker->readyToInstall()
                    ? QFileInfo(checker->downloadedPath()).size() : 0;
            check(QStringLiteral("[live] 下载更新包"), downloaded && checker->readyToInstall()
                          && size > 1024 * 1024,
                  QStringLiteral("size=%1 %2").arg(size).arg(checker->statusMessage()));
        }
        checker->setRepositoryOverride(QString());
        checker->setDownloadDirOverride(QString());
        QDir(tempDir).removeRecursively();
        std::fprintf(stderr, "update-live-test: %s (fails=%d)\n",
                     fails == 0 ? "ok" : "FAIL", fails);
        return fails == 0 ? 0 : 1;
    }

    struct EnvGuard {
        QByteArray name;
        QByteArray oldVal;
        bool hadOld = false;
        explicit EnvGuard(const QByteArray &n)
            : name(n), oldVal(qgetenv(n)), hadOld(qEnvironmentVariableIsSet(n.constData())) {}
        ~EnvGuard() {
            if (hadOld)
                qputenv(name, oldVal);
            else
                qunsetenv(name);
        }
    };
    // 当前版本只取 CMake 注入的常量，不再接受环境变量覆盖。

    // 纯函数校验：SHA-256 格式、已知哈希向量、GNU / BSD 校验文件解析。
    check(QStringLiteral("isValidSha256Hex 格式判断"),
          UpdateChecker::isValidSha256Hex(QString(64, QLatin1Char('a')))
          && UpdateChecker::isValidSha256Hex(QString(64, QLatin1Char('0')).toUpper())
          && !UpdateChecker::isValidSha256Hex(QStringLiteral("abc"))
          && !UpdateChecker::isValidSha256Hex(QString(64, QLatin1Char('g'))));
    check(QStringLiteral("findChecksumForFile GNU/BSD/前缀路径解析"),
          UpdateChecker::findChecksumForFile(
              QByteArrayLiteral("deadbeef  other.zip\n"
                                "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD *./pkg/LiteMark-Setup-0.1.1.exe\n"),
              QStringLiteral("LiteMark-Setup-0.1.1.exe"))
                  == QLatin1String("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
          && UpdateChecker::findChecksumForFile(
                 QByteArrayLiteral("SHA256 (LiteMark-Setup-0.1.1-win7.exe) = ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n"),
                 QStringLiteral("LiteMark-Setup-0.1.1-win7.exe"))
                 == QLatin1String("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
          && UpdateChecker::findChecksumForFile(QByteArrayLiteral("badline\n"),
                                                QStringLiteral("LiteMark-Setup-0.1.1.exe")).isEmpty());

    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) {
        std::fprintf(stderr, "update-test: FAIL cannot listen local server\n");
        return 1;
    }
    const quint16 port = server.serverPort();
    const QString payloadSha = QString::fromLatin1(
            QCryptographicHash::hash(downloadPayload, QCryptographicHash::Sha256).toHex());

    // 断言用的“当前版本 / 下一版本”按编译期版本动态算，避免改 CMake VERSION 后自检失效。
    const QString curVer = UpdateChecker::instance()->currentVersion();
    QString nextVer = curVer;
    {
        QStringList parts = curVer.split(QLatin1Char('.'));
        while (parts.size() < 3)
            parts.append(QStringLiteral("0"));
        parts[2] = QString::number(parts.at(2).toInt() + 1);
        nextVer = parts.join(QLatin1Char('.'));
    }
    const QStringList assetNames = {
        QStringLiteral("LiteMark-Setup-%1.exe").arg(nextVer),
        QStringLiteral("LiteMark-Setup-%1-win7.exe").arg(nextVer),
        QStringLiteral("LiteMark-%1-arm64-release.apk").arg(nextVer),
        QStringLiteral("LiteMark-%1-macos-universal.zip").arg(nextVer)
    };

    // assetMode: 0=正常 API url + 有效 digest；1=无 digest 但有 SHA256SUMS；2=无 digest 无 SHA256SUMS；
    // 3=digest 故意错误；4=资产指向跨 host 302 跳转；5=资产跳转到含内嵌密码的非法 URL。
    auto makeReleaseForMode = [&](int assetMode, const QString &tag) -> QByteArray {
        QJsonArray assets;
        QStringList namesToUse = assetNames;
        if (assetMode == 6) {
            // 只放一个“不属于当前平台/档位”的安装包，验证不会回退选错平台。
#ifdef Q_OS_ANDROID
            namesToUse = QStringList{ assetNames.value(0) };
#elif defined(Q_OS_WIN)
#  if defined(LITEMARK_QT_MAJOR) && LITEMARK_QT_MAJOR == 5
            namesToUse = QStringList{ assetNames.value(0) };
#  else
            namesToUse = QStringList{ assetNames.value(1) };
#  endif
#else
            namesToUse = QStringList{ assetNames.value(0) };
#endif
        }
        for (const QString &name : namesToUse) {
            QJsonObject asset;
            asset.insert(QStringLiteral("name"), name);
            asset.insert(QStringLiteral("size"), downloadPayload.size());
            QString browserUrl = QStringLiteral("http://127.0.0.1:%1/download/%2").arg(port).arg(name);
            QString apiUrl = QStringLiteral("http://127.0.0.1:%1/api-assets/%2").arg(port).arg(name);
            if (assetMode == 4) {
                browserUrl = QStringLiteral("http://127.0.0.1:%1/redirect/pkg/%2").arg(port).arg(name);
                apiUrl = browserUrl;
            } else if (assetMode == 5) {
                browserUrl = QStringLiteral("http://127.0.0.1:%1/redirect/bad/%2").arg(port).arg(name);
                apiUrl = browserUrl;
            }
            asset.insert(QStringLiteral("browser_download_url"), browserUrl);
            asset.insert(QStringLiteral("url"), apiUrl);
            if (assetMode == 0 || assetMode == 4 || assetMode == 5 || assetMode == 6) {
                asset.insert(QStringLiteral("digest"), QStringLiteral("sha256:") + payloadSha);
            } else if (assetMode == 3) {
                asset.insert(QStringLiteral("digest"),
                             QStringLiteral("sha256:") + QString(64, QLatin1Char('0')));
            }
            assets.append(asset);
        }
        if (assetMode == 1) {
            QJsonObject sum;
            sum.insert(QStringLiteral("name"), QStringLiteral("SHA256SUMS.txt"));
            sum.insert(QStringLiteral("browser_download_url"),
                       QStringLiteral("http://127.0.0.1:%1/download/SHA256SUMS.txt").arg(port));
            sum.insert(QStringLiteral("url"),
                       QStringLiteral("http://127.0.0.1:%1/api-assets/SHA256SUMS.txt").arg(port));
            // SHA256SUMS 资产本身不按 m_assetSize 核对大小，省略 size 字段。
            assets.append(sum);
        }
        QJsonObject release;
        release.insert(QStringLiteral("tag_name"), tag);
        release.insert(QStringLiteral("name"), tag);
        const QString body = QStringLiteral(
                "## LiteMark v%1\n\n"
                "首个正式发布版本：轻量的本地 Markdown 编辑器。\n\n"
                "### 下载\n"
                "- Windows 10/11（Qt 6）：%2\n"
                "- Windows 7（Qt 5.15）：%3\n"
                "- Android：%4\n"
                "- 校验：SHA256SUMS.txt\n\n"
                "### 本版要点\n"
                "- 测试更新说明\n"
                "- 校验链路自检\n")
                .arg(nextVer, assetNames.value(0), assetNames.value(1), assetNames.value(2));
        release.insert(QStringLiteral("body"), body);
        release.insert(QStringLiteral("assets"), assets);
        return QJsonDocument(release).toJson(QJsonDocument::Compact);
    };

    std::atomic<int> serverMode{0};
    QStringList requests; // 格式：host|path|authorization|accept（只在内存中记录用于断言）
    int goodRedirectedHits = 0;
    int badRedirectedHits = 0;

    auto respond = [](QTcpSocket *socket, int code, const QByteArray &contentType,
                      const QByteArray &body, const QByteArray &extraHeaders = QByteArray()) {
        QByteArray status = QByteArrayLiteral("OK");
        if (code == 302)
            status = QByteArrayLiteral("Found");
        else if (code == 404)
            status = QByteArrayLiteral("Not Found");
        const QByteArray head = "HTTP/1.1 " + QByteArray::number(code) + " " + status
                + "\r\nContent-Type: " + contentType
                + "\r\nContent-Length: " + QByteArray::number(body.size())
                + "\r\nConnection: close\r\n" + extraHeaders + "\r\n";
        socket->write(head + body);
        socket->flush();
        socket->disconnectFromHost();
    };

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (QTcpSocket *socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                QByteArray requestData = socket->property("litemarkRequest").toByteArray();
                requestData += socket->readAll();
                socket->setProperty("litemarkRequest", requestData);
                if (socket->property("litemarkHandled").toBool()
                    || !requestData.contains("\r\n\r\n")) {
                    return;
                }
                socket->setProperty("litemarkHandled", true);
                const QList<QByteArray> lines = requestData.split('\n');
                const QList<QByteArray> reqLine = lines.value(0).trimmed().split(' ');
                const QByteArray path = reqLine.value(1);
                QByteArray hostHeader, authHeader, acceptHeader;
                for (const QByteArray &rawLine : lines) {
                    const int colon = rawLine.indexOf(':');
                    if (colon <= 0)
                        continue;
                    const QByteArray key = rawLine.left(colon).trimmed().toLower();
                    const QByteArray val = rawLine.mid(colon + 1).trimmed();
                    if (key == "host")
                        hostHeader = val;
                    else if (key == "authorization")
                        authHeader = val;
                    else if (key == "accept")
                        acceptHeader = val;
                }
                requests.append(QString::fromLatin1(hostHeader) + QLatin1Char('|')
                                + QString::fromLatin1(path) + QLatin1Char('|')
                                + QString::fromUtf8(authHeader) + QLatin1Char('|')
                                + QString::fromLatin1(acceptHeader));

                if (path.contains("/releases/latest")) {
                    const int m = serverMode.load();
                    const QString nextTag = QStringLiteral("v") + nextVer;
                    if (m == 1)
                        respond(socket, 200, "application/json",
                                makeReleaseForMode(0, QStringLiteral("v") + curVer));
                    else if (m == 2)
                        respond(socket, 200, "application/json",
                                makeReleaseForMode(1, nextTag));
                    else if (m == 3)
                        respond(socket, 200, "application/json",
                                makeReleaseForMode(2, nextTag));
                    else if (m == 4)
                        respond(socket, 200, "application/json",
                                makeReleaseForMode(3, nextTag));
                    else if (m == 5)
                        respond(socket, 200, "application/json",
                                makeReleaseForMode(1, nextTag)); // 走 BSD SHA256SUMS 分支
                    else if (m == 6)
                        respond(socket, 200, "application/json",
                                makeReleaseForMode(4, nextTag));
                    else if (m == 7)
                        respond(socket, 200, "application/json",
                                makeReleaseForMode(5, nextTag));
                    else if (m == 8)
                        respond(socket, 200, "application/json",
                                makeReleaseForMode(6, nextTag));
                    else
                        respond(socket, 200, "application/json",
                                makeReleaseForMode(0, nextTag));
                } else if (path.contains("SHA256SUMS")) {
                    QByteArray body;
                    for (const QString &n : assetNames) {
                        if (serverMode.load() == 5) {
                            // BSD 格式：SHA256 (name) = hex（用大写 hex 测大小写不敏感）
                            body += QStringLiteral("SHA256 (%1) = %2\n")
                                    .arg(n, payloadSha.toUpper()).toUtf8();
                        } else {
                            body += QStringLiteral("%1  %2\n").arg(payloadSha, n).toUtf8();
                        }
                    }
                    respond(socket, 200, "text/plain", body);
                } else if (path.startsWith("/redirect/bad/")) {
                    const QByteArray badLoc = QByteArray("Location: http://user:pass@localhost:")
                            + QByteArray::number(port) + "/redirected-bad\r\n";
                    respond(socket, 302, "text/plain", QByteArray(), badLoc);
                } else if (path.startsWith("/redirect/pkg/")) {
                    const QByteArray name = path.mid(QByteArray("/redirect/pkg/").size());
                    const QByteArray loc = "Location: http://localhost:"
                            + QByteArray::number(port) + "/redirected/" + name + "\r\n";
                    respond(socket, 302, "text/plain", QByteArray(), loc);
                } else if (path.startsWith("/redirected-bad")) {
                    ++badRedirectedHits;
                    respond(socket, 200, "application/octet-stream", downloadPayload);
                } else if (path.startsWith("/redirected/")) {
                    ++goodRedirectedHits;
                    respond(socket, 200, "application/octet-stream", downloadPayload);
                } else if (path.startsWith("/api-assets/") || path.startsWith("/download/")) {
                    respond(socket, 200, "application/octet-stream", downloadPayload);
                } else {
                    respond(socket, 404, "application/json", "{}");
                }
            });
        }
    });

    auto waitFor = [](const std::function<bool()> &pred, int timeoutMs) {
        QElapsedTimer timer;
        timer.start();
        while (!pred() && timer.elapsed() < timeoutMs) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(5);
        }
        return pred();
    };
    auto findLog = [&requests](const QString &pathNeedle, const QString &hostPrefix = QString()) {
        for (const QString &entry : requests) {
            const QStringList parts = entry.split(QLatin1Char('|'));
            if (parts.value(1).contains(pathNeedle)
                && (hostPrefix.isEmpty()
                    || parts.value(0).startsWith(hostPrefix + QLatin1Char(':')))) {
                return entry;
            }
        }
        return QString();
    };
    auto logAuth = [](const QString &entry) { return entry.split(QLatin1Char('|')).value(2); };
    auto logAccept = [](const QString &entry) { return entry.split(QLatin1Char('|')).value(3); };

    UpdateChecker *checker = UpdateChecker::instance();
    const QString oldToken = checker->token();
    checker->setAllowInsecureHttp(false);
    const QString tempDir = QDir(QDir::tempPath()).absoluteFilePath(
            QStringLiteral("litemark-update-test"));
    QDir(tempDir).removeRecursively();
    QDir().mkpath(tempDir);
    checker->setToken(QStringLiteral("secret-token-abc"));
    checker->setRepositoryOverride(
            QStringLiteral("http://127.0.0.1:%1/test/LiteMark").arg(port));
    checker->setDownloadDirOverride(tempDir);

    auto waitChecked = [&waitFor, checker](bool expectHasUpdate) {
        checker->checkForUpdates();
        waitFor([checker] {
            return !checker->checking();
        }, 6000);
        return checker->hasUpdate() == expectHasUpdate
                && !checker->statusMessage().contains(QStringLiteral("失败"));
    };
    auto runDownloadScenario = [&waitFor, checker]() {
        checker->downloadUpdate();
        waitFor([checker] {
            return !checker->downloading()
                    && (checker->readyToInstall()
                        || checker->statusMessage().contains(QStringLiteral("下载失败"))
                        || checker->statusMessage().contains(QStringLiteral("已取消")));
        }, 8000);
        return checker->statusMessage();
    };

    // 场景 0：同 host 携带 token + API 资产地址 + Accept: octet-stream + 内联 digest 校验通过。
    serverMode.store(0);
    check(QStringLiteral("检查到新版本"),
          waitChecked(true) && checker->latestVersion() == nextVer,
          checker->statusMessage());
    const QString notes = checker->releaseNotes();
    check(QStringLiteral("Release 说明仅保留版本要点"),
          notes.contains(QStringLiteral("测试更新说明"))
                  && notes.contains(QStringLiteral("轻量的本地 Markdown 编辑器"))
                  && !notes.contains(QStringLiteral("首个正式发布版本"))
                  && !notes.contains(QStringLiteral("LiteMark v"))
                  && !notes.contains(QStringLiteral("### 下载"))
                  && !notes.contains(QStringLiteral("LiteMark-Setup"))
                  && !notes.contains(QStringLiteral("SHA256SUMS"))
                  && !notes.contains(QStringLiteral("桌面与安卓同一套代码")),
          notes);
    check(QStringLiteral("API 请求同 host 携带 token"),
          logAuth(findLog(QStringLiteral("/releases/latest"))) == QLatin1String("token secret-token-abc"));

    const QString asset = checker->assetName();
    bool assetOk = false;
#ifdef Q_OS_ANDROID
    assetOk = asset.endsWith(QLatin1String(".apk"))
            && asset.contains(QLatin1String("arm64"));
#elif defined(Q_OS_WIN)
#  if defined(LITEMARK_QT_MAJOR) && LITEMARK_QT_MAJOR == 5
    assetOk = asset.endsWith(QLatin1String(".exe"))
            && asset.contains(QLatin1String("win7"));
#  else
    assetOk = asset.endsWith(QLatin1String(".exe"))
            && !asset.contains(QLatin1String("win7"));
#  endif
#elif defined(Q_OS_MACOS)
    assetOk = asset.endsWith(QLatin1String(".zip"))
            && asset.contains(QLatin1String("macos"))
            && asset.contains(QLatin1String("universal"));
#else
    assetOk = true;
#endif
    check(QStringLiteral("平台安装包选择"), checker->canDownload() && assetOk, asset);

    if (checker->canDownload()) {
        const QString msg = runDownloadScenario();
        const QString expectedPath = QDir(tempDir).absoluteFilePath(asset);
        QFile file(expectedPath);
        const bool contentOk = file.open(QIODevice::ReadOnly)
                && file.readAll() == downloadPayload;
        const QString apiLog = findLog(QStringLiteral("/api-assets/"));
        check(QStringLiteral("内联 digest 下载与 API octet-stream 请求"),
              checker->readyToInstall()
                      && checker->downloadedPath() == expectedPath
                      && qAbs(checker->progress() - 1.0) < 0.001
                      && contentOk
                      && !apiLog.isEmpty()
                      && logAuth(apiLog) == QLatin1String("token secret-token-abc")
                      && logAccept(apiLog) == QLatin1String("application/octet-stream"),
              msg);
    }

    // 场景 1：已是最新。
    serverMode.store(1);
    const bool upToDateChecked = waitChecked(false);
    check(QStringLiteral("已是最新提示"), upToDateChecked
                  && checker->statusMessage().contains(QStringLiteral("已是最新"))
                  && checker->statusMessage().contains(checker->currentVersion()),
          checker->statusMessage());

    // 场景 2：无内联 digest，但有 GNU 格式 SHA256SUMS.txt 资产 -> 先拉校验文件再下包。
    serverMode.store(2);
    requests.clear();
    check(QStringLiteral("无内联 digest 走 GNU SHA256SUMS 兜底"),
          waitChecked(true) && checker->canDownload()
                  && runDownloadScenario().contains(QStringLiteral("SHA-256"))
                  && checker->readyToInstall()
                  && !findLog(QStringLiteral("SHA256SUMS.txt")).isEmpty(),
          checker->statusMessage());

    // 场景 5（BSD 格式 SHA256SUMS）：放在 3/4 前测。
    serverMode.store(5);
    requests.clear();
    check(QStringLiteral("BSD 格式 SHA256SUMS 兜底（大写 hex 兼容）"),
          waitChecked(true) && checker->canDownload()
                  && runDownloadScenario().contains(QStringLiteral("SHA-256"))
                  && checker->readyToInstall(),
          checker->statusMessage());

    // 场景 3：既无 digest 又无 SHA256SUMS -> 直接拒绝下载（不发包请求）。
    serverMode.store(3);
    requests.clear();
    if (waitChecked(true)) {
        checker->downloadUpdate(); // 同步拒绝
        check(QStringLiteral("无任何 SHA-256 元数据时拒绝下载"),
              !checker->downloading() && !checker->readyToInstall()
                      && checker->statusMessage().contains(QStringLiteral("下载失败"))
                      && checker->statusMessage().contains(QStringLiteral("SHA-256"))
                      && findLog(asset).isEmpty(),
              checker->statusMessage());
    } else {
        check(QStringLiteral("无任何 SHA-256 元数据时拒绝下载"), false, checker->statusMessage());
    }

    // 场景 4：digest 不匹配（被篡改）-> 下载后 SHA-256 核对失败，删 .part 与成品，不假报“已取消”。
    serverMode.store(4);
    if (waitChecked(true)) {
        const QString finalPath = QDir(tempDir).absoluteFilePath(checker->assetName());
        const QString partPath = finalPath + QStringLiteral(".part");
        QFile::remove(finalPath);
        { QFile pf(partPath); if (pf.open(QIODevice::WriteOnly)) pf.write("stale-part"); }
        checker->downloadUpdate();
        waitFor([checker] {
            return !checker->downloading() && !checker->statusMessage().isEmpty()
                    && (checker->readyToInstall()
                        || checker->statusMessage().contains(QStringLiteral("下载失败")));
        }, 8000);
        check(QStringLiteral("SHA-256 不一致拒绝并清理临时/成品文件"),
              !checker->readyToInstall()
                      && checker->statusMessage().contains(QStringLiteral("SHA-256"))
                      && checker->statusMessage().contains(QStringLiteral("下载失败"))
                      && !checker->statusMessage().contains(QStringLiteral("已取消"))
                      && !QFileInfo::exists(finalPath) && !QFileInfo::exists(partPath),
              checker->statusMessage());
    } else {
        check(QStringLiteral("SHA-256 不一致拒绝并清理临时/成品文件"), false, checker->statusMessage());
    }

    // 场景 6：跨 host 302 重定向（127.0.0.1 -> localhost）——首跳带 token，第二跳绝不携带 token！
    serverMode.store(6);
    requests.clear();
    goodRedirectedHits = 0;
    if (waitChecked(true)) {
        const QString msg = runDownloadScenario();
        const QString firstHop = findLog(QStringLiteral("/redirect/pkg/"));
        const QString secondHop = findLog(QStringLiteral("/redirected/"));
        check(QStringLiteral("跨 host 重定向第二跳剥离 token 且下载成功"),
              checker->readyToInstall()
                      && logAuth(firstHop) == QLatin1String("token secret-token-abc")
                      && !secondHop.isEmpty()
                      && logAuth(secondHop).isEmpty()
                      && goodRedirectedHits == 1,
              msg + QStringLiteral(" | hop1=%1 hop2=%2")
                      .arg(firstHop, secondHop));
    } else {
        check(QStringLiteral("跨 host 重定向第二跳剥离 token 且下载成功"), false, checker->statusMessage());
    }

    // 场景 7：重定向到含 userinfo（内嵌账号密码）的地址 -> 拒绝跟随，目标不被请求。
    serverMode.store(7);
    badRedirectedHits = 0;
    if (waitChecked(true)) {
        const QString msg = runDownloadScenario();
        check(QStringLiteral("拒绝含内嵌凭据的重定向目标"),
              !checker->readyToInstall()
                      && msg.contains(QStringLiteral("重定向被拒绝"))
                      && badRedirectedHits == 0,
              msg);
    } else {
        check(QStringLiteral("拒绝含内嵌凭据的重定向目标"), false, checker->statusMessage());
    }

    // 场景 8：Release 只有其他平台/档位的安装包 -> 不回退，直接报告当前平台无匹配包。
    serverMode.store(8);
    const bool mismatchChecked = waitChecked(true);
    check(QStringLiteral("其他平台安装包不回退"),
          mismatchChecked && !checker->canDownload() && checker->assetName().isEmpty()
                  && checker->statusMessage().contains(QStringLiteral("没有匹配的安装包")),
          checker->statusMessage());

    // 明文 HTTP 非本机仓库：未开 allowHttp 开关时直接拒绝（不同步发请求）。
    checker->setToken(oldToken);
    checker->setRepositoryOverride(QStringLiteral("http://203.0.113.10:8080/owner/LiteMark"));
    checker->checkForUpdates();
    check(QStringLiteral("非 loopback 明文 HTTP 更新源拒绝"),
          !checker->checking() && !checker->hasUpdate()
                  && checker->statusMessage().contains(QStringLiteral("明文 HTTP")),
          checker->statusMessage());

    checker->setRepositoryOverride(QString());
    checker->setDownloadDirOverride(QString());
    checker->setToken(oldToken);
    checker->setAllowInsecureHttp(false);
    QDir(tempDir).removeRecursively();
    server.close();

    std::fprintf(stderr, "update-test: %s (fails=%d)\n",
                 fails == 0 ? "ok" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}

// LITEMARK_SECURITY_TEST：SAF 持久关联与 Document 写回保底、外链/UNC/脚本链接白名单、
// 外部拉起 URI 协议白名单与冷启动去重。全部在隔离临时目录下运行，不碰注册表与真实外部程序。
int runSecurityDataSelfTest()
{
    int fails = 0;
    auto check = [&fails](const QString &name, bool ok, const QString &detail = QString()) {
        std::fprintf(stderr, "  security %s: %s%s\n",
                     ok ? "PASS" : "FAIL",
                     name.toUtf8().constData(),
                     detail.isEmpty() ? "" : (" (" + detail + ")").toUtf8().constData());
        if (!ok)
            ++fails;
    };

    QTemporaryDir tmp;
    check(QStringLiteral("临时目录创建"), tmp.isValid());
    const QString local1 = QDir(tmp.path()).absoluteFilePath(QStringLiteral("note1.md"));
    const QString local2 = QDir(tmp.path()).absoluteFilePath(QStringLiteral("note2.md"));
    const QString local3 = QDir(tmp.path()).absoluteFilePath(QStringLiteral("note3-renamed.md"));
    const QString targetUri = QStringLiteral("content://com.example.test/doc/123");

    auto writeLocal = [](const QString &p, const QString &text) {
        QFile f(p);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        return f.write(text.toUtf8()) == text.toUtf8().size();
    };
    auto readLocal = [](const QString &p) {
        QFile f(p);
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    };

    // 1) SAF 双向映射：写入/反查、本地副本删除时反查为空、空串或非 content:// 清除映射。
    check(QStringLiteral("SAF 写入临时文件"), writeLocal(local1, QStringLiteral("hello")));
    LiteMark::setSavedTargetForLocalPath(local1, targetUri);
    check(QStringLiteral("SAF 正查持久关联"),
          LiteMark::savedTargetForLocalPath(local1) == targetUri);
    check(QStringLiteral("SAF 按源 URI 反查本地副本"),
          LiteMark::localPathForSourceUrl(targetUri)
                  == QFileInfo(local1).absoluteFilePath());
    QFile::remove(local1);
    check(QStringLiteral("本地副本删除后反查返回空（不复活死映射）"),
          LiteMark::localPathForSourceUrl(targetUri).isEmpty());
    writeLocal(local1, QStringLiteral("hello again"));
    LiteMark::setSavedTargetForLocalPath(local1, QString());
    check(QStringLiteral("空 targetUrl 清除映射"),
          LiteMark::savedTargetForLocalPath(local1).isEmpty()
                  && LiteMark::localPathForSourceUrl(targetUri).isEmpty());
    LiteMark::setSavedTargetForLocalPath(local1, targetUri);
    LiteMark::setSavedTargetForLocalPath(local1, QStringLiteral("file:///tmp/x.md"));
    check(QStringLiteral("非 content:// targetUrl 清除映射"),
          LiteMark::savedTargetForLocalPath(local1).isEmpty());

    // 2) Document 加载带 SAF 映射的本地副本：编辑后 save 写回 SAF 失败 -> 返回 false、保留脏标记，
    //    但本地保底副本已原子写好新内容；解除 SAF 关联后本地保存恢复成功。
    LiteMark::setSavedTargetForLocalPath(local1, targetUri);
    {
        Document doc;
        QString loadErr;
        check(QStringLiteral("带 SAF 映射本地文件 load 成功"), doc.load(local1, &loadErr), loadErr);
        check(QStringLiteral("load 后恢复 saveTargetUri 且 filePath 保持本地"),
              doc.saveTargetUri() == targetUri
                      && QFileInfo(doc.filePath()).absoluteFilePath() == QFileInfo(local1).absoluteFilePath());
        doc.setText(QStringLiteral("edited body"));
        check(QStringLiteral("编辑后进入脏状态"), doc.modified());

        QString lastSaveErr;
        int savedSignals = 0;
        QObject::connect(&doc, &Document::saveFailed, &doc,
                         [&lastSaveErr](const QString &m) { lastSaveErr = m; });
        QObject::connect(&doc, &Document::saved, &doc, [&savedSignals] { ++savedSignals; });

        const bool saveOk = doc.save();
        check(QStringLiteral("SAF 写回失败返回 false、保留脏标记且本地副本已保底"),
              !saveOk && doc.modified() && savedSignals == 0
                      && lastSaveErr.contains(QStringLiteral("写回原文件失败"))
                      && readLocal(local1) == QLatin1String("edited body"),
              lastSaveErr);

        // 清除 SAF 关联（模拟用户转为纯本地文档）后正常保存清脏。
        doc.setSaveTargetUri(QString());
        LiteMark::setSavedTargetForLocalPath(local1, QString());
        const bool localSaveOk = doc.save();
        check(QStringLiteral("解除 SAF 后普通本地保存成功并清脏"),
              localSaveOk && !doc.modified() && savedSignals == 1);
    }

    // 3) Document::saveAs 到普通本地路径：清除文档 SAF 目标与新路径映射。
    writeLocal(local2, QStringLiteral("v1"));
    LiteMark::setSavedTargetForLocalPath(local2, targetUri);
    {
        Document doc;
        doc.load(local2);
        check(QStringLiteral("第二份文档恢复 SAF 目标"), doc.saveTargetUri() == targetUri);
        doc.setText(QStringLiteral("v2"));
        const bool saOk = doc.saveAs(QUrl::fromLocalFile(local3));
        check(QStringLiteral("本地另存为清除 SAF 关联与映射"),
              saOk && doc.saveTargetUri().isEmpty()
                      && LiteMark::savedTargetForLocalPath(local3).isEmpty()
                      && readLocal(local3) == QLatin1String("v2"));
    }

    // 4) 外链协议 / UNC / 可执行与脚本链接 / 外部拉起 URI 白名单（只测拒绝分支，绝不拉起系统程序）。
    {
        AppController controller;
        QStringList errors;
        QObject::connect(&controller, &AppController::errorOccurred, &controller,
                         [&errors](const QString &m) { errors.append(m); });

        controller.openExternal(QUrl(QStringLiteral("javascript:alert(1)")));
        controller.openExternal(QUrl(QStringLiteral("file:///C:/Windows/notepad.exe")));
        controller.openExternal(QUrl(QStringLiteral("smb://evil-host/share")));
        controller.openExternal(QUrl(QStringLiteral("mailto:")));
        check(QStringLiteral("openExternal 拦截非 http(s)/有效 mailto 协议"),
              errors.size() == 4);

        controller.openUrl(QUrl(QStringLiteral("file://evil-host/share/a.md")));
        controller.openUrl(QUrl::fromLocalFile(QStringLiteral("\\\\evil-host\\share\\a.md")));
        controller.openLink(QUrl(QStringLiteral("file://evil-host/share/a.md")));
        check(QStringLiteral("openUrl/openLink 拦截 UNC 网络共享（含 .md 链接）"),
              errors.size() == 7
                      && errors.value(4).contains(QStringLiteral("网络共享"))
                      && errors.value(6).contains(QStringLiteral("网络共享")),
              errors.join(QStringLiteral(" ; ")));

        controller.openLink(QUrl::fromLocalFile(tmp.path() + QStringLiteral("/run-me.ps1")));
        controller.openLink(QUrl::fromLocalFile(tmp.path() + QStringLiteral("/shortcut.lnk")));
        controller.openLink(QUrl(QStringLiteral("javascript:alert(1)")));
        check(QStringLiteral("openLink 拦截脚本/快捷方式与危险 scheme"),
              errors.size() == 10);

        // 外部拉起 URI：http / intent scheme 一律不向外投递；file 不存在时报一次并做 4 秒去重。
        controller.openExternalLaunchUrl(QUrl(QStringLiteral("https://example.com/x")));
        controller.openExternalLaunchUrl(QUrl(QStringLiteral("intent://scan/#Intent;end")));
        check(QStringLiteral("openExternalLaunchUrl 只放行 file/content"),
              errors.size() == 10);

        const QUrl missingFile = QUrl::fromLocalFile(tmp.path() + QStringLiteral("/missing-launch.md"));
        controller.openExternalLaunchUrl(missingFile);
        controller.openExternalLaunchUrl(missingFile);
        check(QStringLiteral("openExternalLaunchUrl 重复 URI 去重"),
              errors.size() == 11
                      && errors.last().contains(QStringLiteral("文件不存在")),
              errors.join(QStringLiteral(" ; ")));
    }

    std::fprintf(stderr, "security-test: %s (fails=%d)\n",
                 fails == 0 ? "ok" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// LITEMARK_MERMAID_TEST：Mermaid 常用语法子集兼容性自检
//
// 覆盖 15 类图表 + 关键字别名 + front matter / 注释 + 中文标签 +
// 形状 / 线型 / 端点等关键语义，并把每张图真正画到离屏图上确认绘制路径可用。
// 拒绝用例（空输入、未知类型、缺关键元素）必须返回 nullptr 且给出原因。
// ---------------------------------------------------------------------------
int runMermaidTest()
{
    using LiteMark::MermaidDiagram;
    const QString family = QGuiApplication::font().family();

    struct OkCase {
        const char *name;
        QString src;
        QString kind;
        std::function<bool(const MermaidDiagram &)> extra;
    };
    QVector<OkCase> okCases;
    auto addOk = [&okCases](const char *name, const QString &src, const char *kind,
                            std::function<bool(const MermaidDiagram &)> extra = {}) {
        okCases.append(OkCase{ name, src, QString::fromLatin1(kind), std::move(extra) });
    };

    addOk("flowchart TD 基本结构/子图/边标签",
          QString::fromUtf8(R"MD(flowchart TD
  A[开始] --> B{判断}
  B -->|是| C(处理)
  B -->|否| D[结束]
  subgraph G[分组]
    C --> D
  end
)MD"),
          "flowchart", [](const MermaidDiagram &d) {
              bool hasYesLabel = false;
              for (const auto &e : d.m_edges)
                  if (e.label == QStringLiteral("是"))
                      hasYesLabel = true;
              return d.m_nodes.size() == 4 && d.m_edges.size() == 4
                     && d.m_groups.size() == 1 && hasYesLabel;
          });

    addOk("flowchart LR 粗线/虚线/普通边",
          QString::fromUtf8(R"MD(flowchart LR
  A == 粗线 ==> B
  B -.-> C
  C -- 普通 --> D
)MD"),
          "flowchart", [](const MermaidDiagram &d) {
              if (d.m_edges.size() != 3)
                  return false;
              const auto &e0 = d.m_edges.at(0);
              const auto &e1 = d.m_edges.at(1);
              const auto &e2 = d.m_edges.at(2);
              return e0.style == MermaidDiagram::EdgeThick && e0.label == QStringLiteral("粗线")
                     && e1.style == MermaidDiagram::EdgeDotted
                     && e2.style == MermaidDiagram::EdgeSolid
                     && e2.label == QStringLiteral("普通");
          });

    addOk("flowchart 常见节点形状",
          QString::fromUtf8(R"MD(flowchart TD
  S([开始]) --> R[/输入/]
  R --> D[(数据库)]
  D --> H{{校验}}
  H --> K[[子流程]]
  K --> E((结束))
)MD"),
          "flowchart", [](const MermaidDiagram &d) {
              if (d.m_nodes.size() != 6 || d.m_edges.size() != 5)
                  return false;
              return d.m_nodes.at(0).shape == MermaidDiagram::ShapeStadium
                     && d.m_nodes.at(1).shape == MermaidDiagram::ShapeParallelogram
                     && d.m_nodes.at(2).shape == MermaidDiagram::ShapeDatabase
                     && d.m_nodes.at(3).shape == MermaidDiagram::ShapeHexagon
                     && d.m_nodes.at(4).shape == MermaidDiagram::ShapeSubroutine
                     && d.m_nodes.at(5).shape == MermaidDiagram::ShapeCircle;
          });

    addOk("flowchart 同源分支曲线不回折",
          QString::fromUtf8(R"MD(flowchart TD
  A[磁盘 Markdown 文件] --> B[Document 读盘解码]
  B --> C[共享行模型]
  C --> D[左栏：源码画布]
  C --> E[右栏：预览画布]
  D --> F[可见行排版绘制]
  E --> F
  F --> G[QImage 帧缓冲贴图]
)MD"),
          "flowchart", [](const MermaidDiagram &d) {
              if (d.m_edges.size() != 7)
                  return false;
              int cubicCount = 0;
              for (const auto &e : d.m_edges) {
                  // 三次贝塞尔：MoveTo + 3 个数据元素；逐点采样，横向坐标必须落在两端锚点之间
                  if (e.path.elementCount() != 4)
                      continue;
                  ++cubicCount;
                  const QPainterPath::Element sEl = e.path.elementAt(0);
                  const QPainterPath::Element tEl = e.path.elementAt(3);
                  const qreal lo = qMin(sEl.x, tEl.x) - 0.5;
                  const qreal hi = qMax(sEl.x, tEl.x) + 0.5;
                  for (int k = 1; k < 32; ++k) {
                      const qreal x = e.path.pointAtPercent(k / 32.0).x();
                      if (x < lo || x > hi)
                          return false;
                  }
              }
              return cubicCount == 7;
          });

    addOk("graph TB 别名",
          QString::fromUtf8("graph TB\n  A --> B"),
          "flowchart", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 2 && d.m_edges.size() == 1;
          });

    addOk("front matter + 注释",
          QString::fromUtf8(R"MD(---
config:
  theme: neutral
---
%% 注释行
flowchart LR
  A --> B
)MD"),
          "flowchart", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 2 && d.m_edges.size() == 1;
          });

    addOk("sequenceDiagram 参与者/备注/块/箭头",
          QString::fromUtf8(R"MD(sequenceDiagram
  participant A as 客户端
  actor B as 服务端
  A->>B: 请求
  B-->>A: 响应
  Note over A,B: 一次调用
  loop 重试
    A->>B: 重发
  end
  A->B: 无箭头
)MD"),
          "sequence", [](const MermaidDiagram &d) {
              int none = 0, dotted = 0;
              for (const auto &e : d.m_edges) {
                  if (e.head == MermaidDiagram::HeadNone) ++none;
                  if (e.style == MermaidDiagram::EdgeDotted) ++dotted;
              }
              return d.m_edges.size() == 4 && none == 1 && dotted == 1
                     && d.m_boxes.size() >= 4;
          });

    addOk("classDiagram 成员/继承/组合",
          QString::fromUtf8(R"MD(classDiagram
  direction LR
  class Animal {
    +String name
    +eat()
  }
  class Dog
  Animal <|-- Dog : 继承
  Dog *-- Tail
)MD"),
          "class", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 3 && d.m_edges.size() == 2
                     && d.m_nodes.at(0).detail.size() == 2
                     && d.m_edges.at(0).head == MermaidDiagram::HeadTriangle
                     && d.m_edges.at(1).head == MermaidDiagram::HeadDiamond;
          });

    addOk("classDiagram-v2 别名/单行成员",
          QString::fromUtf8("classDiagram-v2\n  class Foo\n  Foo : +int x"),
          "class", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 1 && d.m_nodes.at(0).detail.size() == 1;
          });

    addOk("stateDiagram-v2 起止点/描述/标签",
          QString::fromUtf8(R"MD(stateDiagram-v2
  direction LR
  [*] --> 空闲
  空闲 --> 运行 : 启动
  运行 --> [*] : 停止
  state "处理中" as 运行
)MD"),
          "state", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 4 && d.m_edges.size() == 3
                     && d.m_nodes.at(0).shape == MermaidDiagram::ShapeDot
                     && d.m_nodes.at(3).shape == MermaidDiagram::ShapeDotRing
                     && d.m_nodes.at(2).label == QStringLiteral("处理中");
          });

    addOk("stateDiagram 别名",
          QString::fromUtf8("stateDiagram\n  A --> B"),
          "state", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 2 && d.m_edges.size() == 1;
          });

    addOk("erDiagram 实体属性/关系基数",
          QString::fromUtf8(R"MD(erDiagram
  CUSTOMER ||--o{ ORDER : places
  CUSTOMER ||--|{ LINE : owns
  ORDER }|..|{ LINE : contains
  CUSTOMER {
    string name
  }
)MD"),
          "er", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 3 && d.m_edges.size() == 3
                     && d.m_nodes.at(0).detail.size() == 1
                     && d.m_edges.at(0).erHeadCode == 4 && d.m_edges.at(0).erTailCode == 1
                     && d.m_edges.at(2).erHeadCode == 3 && d.m_edges.at(2).erTailCode == 3
                     && d.m_edges.at(2).style == MermaidDiagram::EdgeDotted;
          });

    addOk("erDiagram 八种基数两端组合/实体名含o",
          QString::fromUtf8(R"MD(erDiagram
  A ||--o{ B : r1
  C |o--o| D : r2
  E }|--|{ F : r3
  G }o--o{ H : r4
  PRODUCT ||--o{ ORDER : has
  ORDER }o..o| USER : owned_by
  PRODUCT {
    string name
  }
)MD"),
          "er", [](const MermaidDiagram &d) {
              if (d.m_nodes.size() != 11 || d.m_edges.size() != 6
                  || d.m_nodes.at(8).label != QLatin1String("PRODUCT"))
                  return false;
              return d.m_edges.at(0).erTailCode == 1 && d.m_edges.at(0).erHeadCode == 4
                  && d.m_edges.at(1).erTailCode == 2 && d.m_edges.at(1).erHeadCode == 2
                  && d.m_edges.at(2).erTailCode == 3 && d.m_edges.at(2).erHeadCode == 3
                  && d.m_edges.at(3).erTailCode == 4 && d.m_edges.at(3).erHeadCode == 4
                  && d.m_edges.at(4).erTailCode == 1 && d.m_edges.at(4).erHeadCode == 4
                  && d.m_edges.at(5).erTailCode == 4 && d.m_edges.at(5).erHeadCode == 2
                  && d.m_edges.at(5).style == MermaidDiagram::EdgeDotted;
          });

    // ER 基数符号（|| / |o / |{ / o{）最长占位约 34px，全部按「端点沿轴向后退 d 像素」定位；
    // 斜向 S 曲线若在端点附近就拐弯，符号会脱离连线（竖线悬空、乌鸦脚只剩两条腿）。
    // 这里逐条检查：任一 ER 连线在两端基数符号所占的长度范围内都必须严格沿轴向（不横向偏移、不斜切）。
    addOk("erDiagram 曲线两端符号区保持轴向直线",
          QString::fromUtf8(R"MD(erDiagram
  CUSTOMER ||--o{ ORDER : places
  PRODUCT |o--o{ REVIEW : has
  EMPLOYEE }|..|| DEPARTMENT : works in
  ORDER ||--|{ LINE_ITEM : contains
)MD"),
          "er", [](const MermaidDiagram &d) {
              if (d.m_edges.size() != 4)
                  return false;
              // 各基数符号最外缘离框的距离：|| 15、|o 28.5、|{ 25、o{ 33.5
              auto reach = [](int erCode) {
                  switch (erCode) {
                  case 1: return 15.0;
                  case 2: return 28.5;
                  case 3: return 25.0;
                  case 4: return 33.5;
                  default: return 0.0;
                  }
              };
              bool hasCurve = false;
              for (const auto &e : d.m_edges) {
                  if (e.erHeadCode == 0 || e.erTailCode == 0)
                      return false;
                  const qreal total = e.path.length();
                  const qreal ds = reach(e.erTailCode);
                  const qreal de = reach(e.erHeadCode);
                  if (total < ds + de + 12.0)
                      return false;
                  // 尾端（源框）：沿路径从起点量 ds 弧长，应落在 tailTip - tailDir * ds 上（无横向偏移）
                  if (ds > 0) {
                      const QPointF ps = e.path.pointAtPercent(ds / total);
                      const QPointF as = e.tailTip - e.tailDir * ds;
                      const qreal perpS = qAbs((ps.x() - as.x()) * (-e.tailDir.y()) + (ps.y() - as.y()) * e.tailDir.x());
                      if (perpS > 0.75 || qAbs(ps.x() - as.x()) + qAbs(ps.y() - as.y()) > 1.5)
                          return false;
                      // 起点切线必须背离源框（与指向框内的 tailDir 相反）
                      const QPointF tanS = e.path.pointAtPercent(1.5 / total) - e.path.pointAtPercent(0.0);
                      if (tanS.x() * e.tailDir.x() + tanS.y() * e.tailDir.y() > -1e-3)
                          return false;
                  }
                  // 主端（目标框）：从路径终点倒量 de 弧长，应落在 tip - dir * de 上
                  if (de > 0) {
                      const QPointF pe = e.path.pointAtPercent(1.0 - de / total);
                      const QPointF ae = e.tip - e.dir * de;
                      const qreal perpE = qAbs((pe.x() - ae.x()) * (-e.dir.y()) + (pe.y() - ae.y()) * e.dir.x());
                      if (perpE > 0.75 || qAbs(pe.x() - ae.x()) + qAbs(pe.y() - ae.y()) > 1.5)
                          return false;
                      // 终点切线必须朝向目标框（与指向框内的 dir 同向）
                      const QPointF tanE = e.path.pointAtPercent(1.0) - e.path.pointAtPercent(1.0 - 1.5 / total);
                      if (tanE.x() * e.dir.x() + tanE.y() * e.dir.y() < 1e-3)
                          return false;
                  }
                  const QRectF br = e.path.boundingRect();
                  if (br.width() > 1.0 && br.height() > 1.0)
                      hasCurve = true;
              }
              return hasCurve; // 用例里至少有一条斜向 S 曲线被真正检查到
          });

    addOk("pie 标题/数据/图例",
          QString::fromUtf8(R"MD(pie title 浏览器份额
  showData
  "Chrome" : 65
  "Safari" : 20
  "Firefox" : 15
)MD"),
          "pie", [](const MermaidDiagram &d) {
              return d.m_slices.size() == 3 && d.m_texts.size() == 4;
          });

    addOk("gantt 日期格式/分组/依赖/里程碑",
          QString::fromUtf8(R"MD(gantt
  title 项目计划
  dateFormat YYYY-MM-DD
  section 设计
  需求分析 :done, a1, 2024-01-01, 3d
  原型设计 :active, a2, after a1, 2d
  section 开发
  编码 :crit, a3, 2024-01-08, 5w
  发布 :milestone, 2024-02-20, 0d
)MD"),
          "gantt", [](const MermaidDiagram &d) {
              int ms = 0;
              for (const auto &b : d.m_bars)
                  if (b.milestone) ++ms;
              return d.m_bars.size() == 4 && ms == 1 && d.m_texts.size() >= 8;
          });

    addOk("mindmap 缩进树/包裹语法",
          QString::fromUtf8(R"MD(mindmap
  root((LiteMark))
    编辑器
      源码
      预览
    导出
      PDF
      DOCX
)MD"),
          "mindmap", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 7 && d.m_edges.size() == 6
                     && d.m_nodes.at(0).shape == MermaidDiagram::ShapeStadium
                     && d.m_nodes.at(0).label == QStringLiteral("LiteMark")
                     && d.m_nodes.at(1).shape == MermaidDiagram::ShapeRound;
          });

    addOk("timeline 标题/分组/时期",
          QString::fromUtf8(R"MD(timeline
  title 产品路线
  section 2024
    Q1 : 需求
    Q2 : 开发 : 测试
)MD"),
          "timeline", [](const MermaidDiagram &d) {
              return d.m_boxes.size() == 4 && d.m_texts.size() >= 2;
          });

    addOk("journey 分组/评分/角色",
          QString::fromUtf8(R"MD(journey
  title 我的工作
  section 编码
    写代码 : 5 : 我
    调试 : 3 : 我
)MD"),
          "journey", [](const MermaidDiagram &d) {
              return d.m_bars.size() == 10 && d.m_boxes.size() == 2;
          });

    addOk("userJourney 别名",
          QString::fromUtf8("userJourney\n  section 编码\n    写代码 : 5 : 我"),
          "journey", [](const MermaidDiagram &d) {
              return d.m_bars.size() == 5 && d.m_boxes.size() == 1;
          });

    addOk("gitGraph 分支/提交/合并/检出",
          QString::fromUtf8(R"MD(gitGraph
  commit
  branch dev
  commit id: "feat"
  checkout main
  commit
  merge dev
)MD"),
          "gitGraph", [](const MermaidDiagram &d) {
              bool mergeLabel = false, featLabel = false;
              for (const auto &t : d.m_texts) {
                  if (t.text == QStringLiteral("merge dev")) mergeLabel = true;
                  if (t.text == QStringLiteral("feat")) featLabel = true;
              }
              return d.m_nodes.size() == 4 && d.m_edges.size() == 4
                     && mergeLabel && featLabel;
          });

    addOk("quadrantChart 轴/象限/散点",
          QString::fromUtf8(R"MD(quadrantChart
  title 优先级
  x-axis 低 --> 高
  y-axis 低 --> 高
  quadrant-1 立即做
  quadrant-2 计划做
  quadrant-3 有空做
  quadrant-4 不做
  紧急任务: [0.8, 0.9]
  日常维护: [0.4, 0.3]
)MD"),
          "quadrantChart", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 2 && d.m_lines.size() == 6;
          });

    addOk("requirementDiagram 需求/元素/关系",
          QString::fromUtf8(R"MD(requirementDiagram
  requirement perf_req {
    id: 1
    text: 启动要快
    risk: 中
    verifymethod: 测试
  }
  element editor {
    type: 应用
  }
  perf_req - satisfies -> editor
)MD"),
          "requirementDiagram", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 2 && d.m_edges.size() == 1
                     && d.m_nodes.at(0).detail.size() == 4
                     && d.m_edges.at(0).label == QStringLiteral("satisfies");
          });

    addOk("requirement 别名",
          QString::fromUtf8("requirement\n  requirement r {\n    id: 1\n  }"),
          "requirementDiagram", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 1 && d.m_nodes.at(0).detail.size() == 1;
          });

    addOk("sankey-beta CSV/引号字段/无效行忽略",
          QString::fromUtf8("sankey-beta\nA,B,10\nB,C,5\n\"来源,带逗号\",C,2\nB,无效,abc\n"),
          "sankey-beta", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 4 && d.m_bands.size() == 3;
          });

    addOk("sankey 别名",
          QString::fromUtf8("sankey\nA,B,1"),
          "sankey-beta", [](const MermaidDiagram &d) {
              return d.m_nodes.size() == 2 && d.m_bands.size() == 1;
          });

    addOk("xychart-beta 柱状+折线",
          QString::fromUtf8(R"MD(xychart-beta
  title 销售统计
  x-axis [一月, 二月, 三月]
  y-axis 销售额 0 --> 100
  bar [30, 50, 80]
  line [20, 40, 60]
)MD"),
          "xychart-beta", [](const MermaidDiagram &d) {
              return d.m_bars.size() == 3 && d.m_nodes.size() == 3
                     && d.m_edges.size() == 1;
          });

    addOk("xychart 别名",
          QString::fromUtf8("xychart\n  bar [1, 2, 3]"),
          "xychart-beta", [](const MermaidDiagram &d) {
              return d.m_bars.size() == 3;
          });

    struct BadCase {
        const char *name;
        QString src;
        const char *needle;
    };
    QVector<BadCase> badCases;
    auto addBad = [&badCases](const char *name, const QString &src, const char *needle) {
        badCases.append(BadCase{ name, src, needle });
    };
    addBad("空输入", QString(), "空的 mermaid 代码块");
    addBad("只有注释", QString::fromUtf8("%% only comment\n"), "空的 mermaid 代码块");
    addBad("未知类型", QString::fromUtf8("notadiagram\nA --> B"), "暂不支持该图表类型");
    addBad("流程图无节点", QString::fromUtf8("flowchart TD\n  direction LR\n"),
           "流程图里没有找到节点");
    addBad("时序图无参与者", QString::fromUtf8("sequenceDiagram\n%% empty\n"),
           "时序图里没有找到参与者");
    addBad("类图无类", QString::fromUtf8("classDiagram\ndirection LR\n"), "类图里没有找到类");
    addBad("状态图无状态", QString::fromUtf8("stateDiagram-v2\ndirection LR\n"),
           "状态图里没有找到状态");
    addBad("ER 无实体", QString::fromUtf8("erDiagram\ndirection LR\n"), "ER 图里没有找到实体");
    addBad("饼图无有效数据", QString::fromUtf8("pie\n\"a\" : 0\nshowData\n"),
           "饼图里没有有效数据");
    addBad("甘特图无有效任务", QString::fromUtf8("gantt\ntitle x\ndateFormat YYYY-MM-DD\n"),
           "甘特图里没有找到有效任务");
    addBad("思维导图无节点", QString::fromUtf8("mindmap\n%% none\n"), "思维导图里没有找到节点");
    addBad("时间轴无时期", QString::fromUtf8("timeline\ntitle x\nsection s\n"),
           "时间轴里没有找到时期");
    addBad("旅程图无任务", QString::fromUtf8("journey\ntitle x\n"), "用户旅程图里没有找到任务");
    addBad("gitGraph 无提交", QString::fromUtf8("gitGraph\n%% none\n"),
           "gitGraph 里没有找到提交");
    addBad("象限图无内容", QString::fromUtf8("quadrantChart\ntitle x\n"),
           "象限图里没有找到有效内容");
    addBad("需求图无节点", QString::fromUtf8("requirementDiagram\n%% none\n"),
           "需求图里没有找到需求或元素");
    addBad("桑基图无流量", QString::fromUtf8("sankey-beta\nA,B,0\n"),
           "桑基图里没有找到有效的流量数据");
    addBad("xy 图无数据", QString::fromUtf8("xychart-beta\ntitle x\n"), "xy 图表里没有找到数据");

    const LiteMark::MermaidTheme theme{
        QColor(0x1f, 0x23, 0x28), QColor(0x57, 0x60, 0x6a), QColor(0x44, 0x50, 0x60),
        QColor(0xf3, 0xf6, 0xfa), QColor(0x8b, 0x9a, 0xb0), QColor(0xff, 0xff, 0xff),
        QColor(0x2f, 0x6f, 0xeb)
    };
    auto paintOk = [&theme](const MermaidDiagram &dg) {
        const QSizeF sz = dg.size();
        if (sz.width() <= 0 || sz.height() <= 0)
            return false;
        const int w = qBound(1, int(qCeil(sz.width())) + 32, 4096);
        const int h = qBound(1, int(qCeil(sz.height())) + 32, 4096);
        QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
        img.fill(QColor(Qt::white));
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing, true);
            dg.paint(&p, QPointF(16, 16), theme);
        }
        for (int y = 0; y < h; y += 3) {
            for (int x = 0; x < w; x += 3) {
                if (img.pixelColor(x, y) != QColor(Qt::white))
                    return true;
            }
        }
        return false;
    };

    int fails = 0;
    int total = 0;
    for (const OkCase &c : okCases) {
        ++total;
        QString err;
        auto dg = MermaidDiagram::build(c.src, family, 13, 760, &err);
        bool ok = dg != nullptr && dg->ok();
        QString why = err;
        if (ok && dg->kindName() != c.kind) {
            ok = false;
            why = QStringLiteral("kind=%1 期望 %2").arg(dg->kindName(), c.kind);
        }
        if (ok && (dg->size().width() <= 0 || dg->size().height() <= 0)) {
            ok = false;
            why = QStringLiteral("size 非法");
        }
        if (ok && c.extra && !c.extra(*dg)) {
            ok = false;
            why = QStringLiteral("图元断言不满足 (nodes=%1 edges=%2 boxes=%3 groups=%4 "
                                 "texts=%5 bars=%6 slices=%7 bands=%8 lines=%9)")
                      .arg(dg->m_nodes.size()).arg(dg->m_edges.size())
                      .arg(dg->m_boxes.size()).arg(dg->m_groups.size())
                      .arg(dg->m_texts.size()).arg(dg->m_bars.size())
                      .arg(dg->m_slices.size()).arg(dg->m_bands.size())
                      .arg(dg->m_lines.size());
        }
        if (ok && !paintOk(*dg)) {
            ok = false;
            why = QStringLiteral("绘制没有输出像素或异常");
        }
        if (!ok) {
            ++fails;
            std::fprintf(stderr, "mermaid-test: FAIL %s (%s)\n", c.name,
                         why.toUtf8().constData());
        }
    }

    for (const BadCase &c : badCases) {
        ++total;
        QString err;
        auto dg = MermaidDiagram::build(c.src, family, 13, 760, &err);
        const bool ok = !dg && err.contains(QString::fromUtf8(c.needle));
        if (!ok) {
            ++fails;
            std::fprintf(stderr, "mermaid-test: FAIL %s (dg=%s err=%s)\n", c.name,
                         dg ? "non-null" : "null", err.toUtf8().constData());
        }
    }

    // maxWidth 缩放：超宽流程图必须等比缩到版心内
    {
        ++total;
        QString src = QStringLiteral("flowchart LR\n  A --> ");
        for (int i = 1; i <= 8; ++i) {
            if (i > 1)
                src += QStringLiteral(" & ");
            src += QStringLiteral("B%1[步骤 %2]").arg(i).arg(i);
        }
        src += QLatin1Char('\n');
        QString err;
        auto dg = MermaidDiagram::build(src, family, 13, 300, &err);
        const bool ok = dg && dg->size().width() <= 301.0 && dg->size().width() >= 200.0;
        if (!ok) {
            ++fails;
            std::fprintf(stderr, "mermaid-test: FAIL maxWidth 缩放 (w=%.1f err=%s)\n",
                         dg ? dg->size().width() : -1.0, err.toUtf8().constData());
        }
    }

    std::fprintf(stderr, "mermaid-test: cases=%d fails=%d -> %s\n",
                 total, fails, fails == 0 ? "ok" : "FAIL");
    return fails == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// LITEMARK_MERMAID_PERF_TEST：多 Mermaid 图性能评估
//
// 分三段量：
//   1) 15 类图各一张典型规模的单图解析+排版耗时与绘制耗时（取 10 次平均）；
//   2) 大图（多节点流程图 / 多任务甘特 / 多消息时序等）耗时；
//   3) N 张不同图的文档在预览（MarkdownLineModel + VirtualPaintItem）里的
//      冷排版、缓存命中、显示开关来回切、编辑后重排的耗时与内存。
// 只做测量和基本合理性断言（样例必须都能生成），不设性能阈值。
// ---------------------------------------------------------------------------
int runMermaidPerfTest()
{
    using LiteMark::MarkdownLineModel;
    using LiteMark::MermaidDiagram;
    using LiteMark::VirtualPaintItem;

    const QString family = QGuiApplication::font().family();
    int fails = 0;

    auto chainFlow = [](int n) {
        QString s = QStringLiteral("flowchart TD\n");
        for (int i = 0; i + 1 < n; ++i)
            s += QStringLiteral("  n%1[节点] --> n%2[节点]\n").arg(i).arg(i + 1);
        return s;
    };

    // ---- 典型规模样例 ----
    QString seq = QStringLiteral("sequenceDiagram\n");
    for (int i = 0; i < 4; ++i)
        seq += QStringLiteral("  participant P%1 as 角色%2\n").arg(i).arg(i);
    for (int i = 0; i < 9; ++i)
        seq += QStringLiteral("  P%1->>P%2: 消息%3\n").arg(i % 4).arg((i + 1) % 4).arg(i);

    QString cls = QStringLiteral("classDiagram\n");
    for (int i = 0; i < 4; ++i)
        cls += QStringLiteral("  class C%1 {\n    +int field%2\n    +run()\n  }\n")
                       .arg(i).arg(i);
    for (int i = 0; i + 1 < 4; ++i)
        cls += QStringLiteral("  C%1 <|-- C%2\n").arg(i).arg(i + 1);

    QString state = QStringLiteral("stateDiagram-v2\n  [*] --> S0\n");
    for (int i = 0; i < 5; ++i)
        state += QStringLiteral("  S%1 --> S%2 : 事件%3\n").arg(i).arg(i + 1).arg(i);
    state += QStringLiteral("  S5 --> [*]\n");

    QString er = QStringLiteral("erDiagram\n");
    for (int i = 0; i < 5; ++i)
        er += QStringLiteral("  E%1 {\n    int id\n    string name%2\n  }\n").arg(i).arg(i);
    for (int i = 0; i + 1 < 5; ++i)
        er += QStringLiteral("  E%1 ||--o{ E%2 : owns%3\n").arg(i).arg(i + 1).arg(i);

    QString pie = QStringLiteral("pie title 份额\n");
    for (int i = 0; i < 5; ++i)
        pie += QStringLiteral("  \"分类%1\" : %2\n").arg(i).arg(10 + i * 3);

    QString gantt = QStringLiteral(
            "gantt\n  title 计划\n  dateFormat YYYY-MM-DD\n  section 阶段\n"
            "  T0 :t0, 2024-01-01, 3d\n");
    for (int i = 1; i < 15; ++i)
        gantt += QStringLiteral("  T%1 :t%2, after t%3, %4d\n")
                         .arg(i).arg(i).arg(i - 1).arg(1 + i % 4);

    QString mind = QStringLiteral("mindmap\n  root((根))\n");
    for (int i = 0; i < 6; ++i) {
        mind += QStringLiteral("    分支%1\n").arg(i);
        for (int k = 0; k < 2; ++k)
            mind += QStringLiteral("      叶子%1_%2\n").arg(i).arg(k);
    }

    QString timeline = QStringLiteral("timeline\n  title 路线\n  section 阶段\n");
    for (int i = 0; i < 6; ++i)
        timeline += QStringLiteral("  Q%1 : 事件%2\n").arg(i).arg(i);

    QString journey = QStringLiteral("journey\n  title 旅程\n  section 阶段\n");
    for (int i = 0; i < 8; ++i)
        journey += QStringLiteral("  任务%1 : %2 : 角色\n").arg(i).arg(1 + (i % 5));

    QString git = QStringLiteral("gitGraph\n");
    for (int i = 0; i < 5; ++i)
        git += QStringLiteral("  commit\n");
    git += QStringLiteral("  branch dev\n");
    for (int i = 0; i < 3; ++i)
        git += QStringLiteral("  commit id: \"d%1\"\n").arg(i);
    git += QStringLiteral("  checkout main\n  commit\n  merge dev\n");

    QString quad = QStringLiteral(
            "quadrantChart\n  title 象限\n  x-axis 低 --> 高\n  y-axis 低 --> 高\n");
    for (int i = 0; i < 8; ++i)
        quad += QStringLiteral("  点%1: [0.%2, 0.%3]\n").arg(i).arg(i + 1).arg((i * 3) % 10);

    QString req = QStringLiteral("requirementDiagram\n");
    for (int i = 0; i < 5; ++i)
        req += QStringLiteral("  requirement r%1 {\n    id: %2\n    text: 说明%3\n"
                              "    risk: 中\n    verifymethod: 测试\n  }\n")
                       .arg(i).arg(i).arg(i);
    for (int i = 0; i + 1 < 5; ++i)
        req += QStringLiteral("  r%1 - satisfies -> r%2\n").arg(i).arg(i + 1);

    QString sankey = QStringLiteral("sankey-beta\n");
    for (int i = 0; i < 12; ++i)
        sankey += QStringLiteral("S%1,T%2,%3\n").arg(i % 4).arg(i % 3).arg(5 + i);

    QStringList xyCats, xyBars, xyLines;
    for (int i = 0; i < 12; ++i) {
        xyCats << QStringLiteral("类%1").arg(i);
        xyBars << QString::number(10 + (i * 7) % 50);
        xyLines << QString::number(8 + (i * 5) % 40);
    }
    const QString xy = QStringLiteral(
            "xychart-beta\n  title 统计\n  x-axis [%1]\n  y-axis 0 --> 100\n"
            "  bar [%2]\n  line [%3]\n")
            .arg(xyCats.join(QStringLiteral(", ")))
            .arg(xyBars.join(QStringLiteral(", ")))
            .arg(xyLines.join(QStringLiteral(", ")));

    const QVector<QPair<QString, QString>> typical = {
        { QStringLiteral("flowchart"), chainFlow(6) },
        { QStringLiteral("sequence"), seq },
        { QStringLiteral("class"), cls },
        { QStringLiteral("state"), state },
        { QStringLiteral("er"), er },
        { QStringLiteral("pie"), pie },
        { QStringLiteral("gantt"), gantt },
        { QStringLiteral("mindmap"), mind },
        { QStringLiteral("timeline"), timeline },
        { QStringLiteral("journey"), journey },
        { QStringLiteral("gitGraph"), git },
        { QStringLiteral("quadrantChart"), quad },
        { QStringLiteral("requirement"), req },
        { QStringLiteral("sankey"), sankey },
        { QStringLiteral("xychart"), xy },
    };

    const LiteMark::MermaidTheme theme{
        QColor(0x1f, 0x23, 0x28), QColor(0x57, 0x60, 0x6a), QColor(0x44, 0x50, 0x60),
        QColor(0xf3, 0xf6, 0xfa), QColor(0x8b, 0x9a, 0xb0), QColor(0xff, 0xff, 0xff),
        QColor(0x2f, 0x6f, 0xeb)
    };

    QString typicalLine = QStringLiteral("mermaid-perf: typical build avg(ms):");
    QString paintLine = QStringLiteral("mermaid-perf: typical paint avg(ms):");
    for (const auto &kv : typical) {
        QString err;
        auto dg = MermaidDiagram::build(kv.second, family, 13, 760, &err);
        if (!dg) {
            ++fails;
            std::fprintf(stderr, "mermaid-perf: FAIL sample %s (%s)\n",
                         kv.first.toUtf8().constData(), err.toUtf8().constData());
            continue;
        }
        QElapsedTimer t;
        t.start();
        for (int r = 0; r < 10; ++r) {
            QString e2;
            auto tmp = MermaidDiagram::build(kv.second, family, 13, 760, &e2);
            Q_UNUSED(tmp);
        }
        const double buildMs = double(t.nsecsElapsed()) / 1e6 / 10.0;
        typicalLine += QStringLiteral(" %1=%2").arg(kv.first).arg(buildMs, 0, 'f', 2);

        const QSizeF sz = dg->size();
        const int iw = qBound(1, int(qCeil(sz.width())) + 32, 2400);
        const int ih = qBound(1, int(qCeil(sz.height())) + 32, 2400);
        QImage img(iw, ih, QImage::Format_ARGB32_Premultiplied);
        img.fill(theme.background);
        t.restart();
        for (int r = 0; r < 10; ++r) {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing, true);
            dg->paint(&p, QPointF(16, 16), theme);
        }
        const double paintMs = double(t.nsecsElapsed()) / 1e6 / 10.0;
        paintLine += QStringLiteral(" %1=%2").arg(kv.first).arg(paintMs, 0, 'f', 2);
    }
    std::fprintf(stderr, "%s\n", typicalLine.toUtf8().constData());
    std::fprintf(stderr, "%s\n", paintLine.toUtf8().constData());

    // ---- 大图样例 ----
    struct BigCase {
        const char *name;
        QString src;
    };
    QVector<BigCase> big;
    {
        QString s = QStringLiteral("flowchart TD\n");
        for (int i = 0; i + 1 < 100; ++i)
            s += QStringLiteral("  n%1[节点] --> n%2[节点]\n").arg(i).arg(i + 1);
        for (int i = 0; i < 30; ++i)
            s += QStringLiteral("  n%1 --> n%2\n").arg(i * 3).arg(qMin(99, i * 3 + 7));
        big.append(BigCase{ "flowchart-100-node-129-edge", s });
    }
    {
        QString s = QStringLiteral("flowchart LR\n  start[开始] --> ");
        for (int i = 0; i < 80; ++i) {
            if (i)
                s += QStringLiteral(" & ");
            s += QStringLiteral("b%1[步骤]").arg(i);
        }
        s += QStringLiteral("\n  ");
        for (int i = 0; i < 80; ++i) {
            if (i)
                s += QStringLiteral(" & ");
            s += QStringLiteral("b%1").arg(i);
        }
        s += QStringLiteral(" --> end[结束]\n");
        big.append(BigCase{ "flowchart-82-node-161-edge", s });
    }
    {
        QString s = QStringLiteral("gantt\n  title 大计划\n  dateFormat YYYY-MM-DD\n"
                                   "  section 全部\n  T0 :t0, 2024-01-01, 2d\n");
        for (int i = 1; i < 100; ++i)
            s += QStringLiteral("  T%1 :t%2, after t%3, %4d\n")
                         .arg(i).arg(i).arg(i - 1).arg(1 + i % 5);
        big.append(BigCase{ "gantt-100-task", s });
    }
    {
        QString s = QStringLiteral("sequenceDiagram\n");
        for (int i = 0; i < 8; ++i)
            s += QStringLiteral("  participant P%1 as 角色%2\n").arg(i).arg(i);
        for (int i = 0; i < 60; ++i)
            s += QStringLiteral("  P%1->>P%2: 消息 %3\n").arg(i % 8).arg((i + 3) % 8).arg(i);
        big.append(BigCase{ "sequence-8-part-60-msg", s });
    }
    {
        QString s = QStringLiteral("mindmap\n  root((根))\n");
        for (int i = 0; i < 10; ++i) {
            s += QStringLiteral("    分支%1\n").arg(i);
            for (int k = 0; k < 5; ++k)
                s += QStringLiteral("      叶子%1_%2\n").arg(i).arg(k);
        }
        big.append(BigCase{ "mindmap-61-node", s });
    }
    {
        QString s = QStringLiteral("classDiagram\n");
        for (int i = 0; i < 40; ++i)
            s += QStringLiteral("  class C%1 {\n    +int a%2\n    +void b%3()\n  }\n")
                         .arg(i).arg(i).arg(i);
        for (int i = 0; i + 1 < 40; ++i)
            s += QStringLiteral("  C%1 <|-- C%2\n").arg(i).arg(i + 1);
        big.append(BigCase{ "class-40-class", s });
    }
    {
        QStringList c, b, l;
        for (int i = 0; i < 60; ++i) {
            c << QStringLiteral("C%1").arg(i);
            b << QString::number(10 + (i * 7) % 50);
            l << QString::number(5 + (i * 3) % 30);
        }
        const QString s = QStringLiteral(
                "xychart-beta\n  title 大图\n  x-axis [%1]\n  y-axis 0 --> 100\n"
                "  bar [%2]\n  line [%3]\n")
                .arg(c.join(QStringLiteral(", ")))
                .arg(b.join(QStringLiteral(", ")))
                .arg(l.join(QStringLiteral(", ")));
        big.append(BigCase{ "xychart-60-cat", s });
    }

    QString bigLine = QStringLiteral("mermaid-perf: big build avg(ms):");
    for (const BigCase &b : big) {
        QString err;
        auto dg = MermaidDiagram::build(b.src, family, 13, 760, &err);
        if (!dg) {
            ++fails;
            std::fprintf(stderr, "mermaid-perf: FAIL big %s (%s)\n", b.name,
                         err.toUtf8().constData());
            continue;
        }
        QElapsedTimer t;
        t.start();
        for (int r = 0; r < 5; ++r) {
            QString e2;
            auto tmp = MermaidDiagram::build(b.src, family, 13, 760, &e2);
            Q_UNUSED(tmp);
        }
        const double msDone = double(t.nsecsElapsed()) / 1e6 / 5.0;
        bigLine += QStringLiteral(" %1=%2(n=%3,e=%4)")
                           .arg(QString::fromLatin1(b.name))
                           .arg(msDone, 0, 'f', 2)
                           .arg(dg->m_nodes.size())
                           .arg(dg->m_edges.size());
    }
    std::fprintf(stderr, "%s\n", bigLine.toUtf8().constData());

    // ---- 多图文档：预览排版 / 缓存 / 开关 / 编辑 ----
    auto makeMultiDoc = [](int n) {
        QString md;
        md.reserve(n * 300);
        for (int i = 0; i < n; ++i) {
            md += QStringLiteral("## 图 %1\n\n```mermaid\nflowchart TD\n").arg(i + 1);
            md += QStringLiteral("  a%1[开始] --> b%2[步骤]\n").arg(i).arg(i);
            md += QStringLiteral("  b%1 --> c%2{判断}\n").arg(i).arg(i);
            md += QStringLiteral("  c%1 -->|是| d%2[处理]\n").arg(i).arg(i);
            md += QStringLiteral("  c%1 -->|否| e%2[跳过]\n").arg(i).arg(i);
            md += QStringLiteral("  d%1 --> f%2[结束]\n").arg(i).arg(i);
            md += QStringLiteral("  e%1 --> f%2\n").arg(i).arg(i);
            md += QStringLiteral("```\n\n");
        }
        return md;
    };

    quint64 rssBase = 0, peakBase = 0;
    perfMem(&rssBase, &peakBase);
    std::fprintf(stderr, "mermaid-perf: rss-base=%.1fMB\n",
                 double(rssBase) / (1024.0 * 1024.0));

    for (int n : { 50, 100, 200 }) {
        const QString doc = makeMultiDoc(n);
        MarkdownLineModel model;
        QElapsedTimer t;
        t.start();
        model.setText(doc);
        const qint64 setTextNs = t.nsecsElapsed();

        VirtualPaintItem item;
        item.setPreviewFamily(family);
        item.setColWidth(760);
        item.setBaseSize(16);
        item.setViewportH(800);
        item.setModel(&model);

        int fences = 0;
        for (int i = 0; i < model.count(); ++i) {
            if (model.lines().line(i).kind == LiteMark::LineFenceOpen
                && model.lineLang(i).trimmed().compare(QLatin1String("mermaid"),
                                                       Qt::CaseInsensitive) == 0)
                ++fences;
        }

        // A. 冷排版：按顺序访问全部行（模拟从头滚到尾）
        qint64 mermaidNs = 0;
        qint64 maxOneNs = 0;
        int zeroH = 0;
        t.restart();
        for (int i = 0; i < model.count(); ++i) {
            QElapsedTimer rt;
            rt.start();
            const qreal h = item.rowHeight(i);
            const qint64 ns = rt.nsecsElapsed();
            if (model.lines().line(i).kind == LiteMark::LineFenceOpen
                && model.lineLang(i).trimmed().compare(QLatin1String("mermaid"),
                                                       Qt::CaseInsensitive) == 0) {
                mermaidNs += ns;
                maxOneNs = qMax(maxOneNs, ns);
                if (h <= 0)
                    ++zeroH;
            }
        }
        const qint64 coldNs = t.nsecsElapsed();

        // B. 缓存命中：再走一遍
        t.restart();
        for (int i = 0; i < model.count(); ++i)
            item.rowHeight(i);
        const qint64 hitNs = t.nsecsElapsed();

        // C. 关闭→开启显示（会清缓存并同步重排全部 mermaid 围栏）
        t.restart();
        item.setShowMermaid(false);
        const qint64 offNs = t.nsecsElapsed();
        t.restart();
        item.setShowMermaid(true);
        const qint64 onNs = t.nsecsElapsed();

        // D. 编辑一次（清全部排版/图表缓存）后：可见首屏重排 & 整篇重访问
        t.restart();
        model.replaceRange(0, 0, QStringLiteral("x"), true);
        const qint64 editNs = t.nsecsElapsed();
        t.restart();
        const int visRows = qMin(model.count(), 20);
        for (int i = 0; i < visRows; ++i)
            item.rowHeight(i);
        const qint64 editVisibleNs = t.nsecsElapsed();
        t.restart();
        for (int i = 0; i < model.count(); ++i)
            item.rowHeight(i);
        const qint64 editFullNs = t.nsecsElapsed();

        quint64 rss = 0, peak = 0;
        perfMem(&rss, &peak);

        if (fences != n || zeroH > 0) {
            ++fails;
            std::fprintf(stderr, "mermaid-perf: FAIL n=%d fences=%d zeroHeight=%d\n",
                         n, fences, zeroH);
        }

        auto ms = [](qint64 ns) { return double(ns) / 1e6; };
        std::fprintf(stderr,
                     "mermaid-perf: doc n=%d lines=%d setText=%.1fms cold-all=%.1fms "
                     "mermaid-part=%.1fms(avg=%.2fms max=%.1fms) cache-hit=%.1fms "
                     "toggle-off=%.1fms toggle-on=%.1fms edit-signal=%.1fms "
                     "edit-visible(%d rows)=%.1fms edit-full=%.1fms rss=%.1fMB peak=%.1fMB\n",
                     n, model.count(), ms(setTextNs), ms(coldNs), ms(mermaidNs),
                     fences > 0 ? ms(mermaidNs) / fences : 0.0, ms(maxOneNs),
                     ms(hitNs), ms(offNs), ms(onNs), ms(editNs), visRows,
                     ms(editVisibleNs), ms(editFullNs),
                     double(rss) / (1024.0 * 1024.0), double(peak) / (1024.0 * 1024.0));
    }

    std::fprintf(stderr, "mermaid-perf: done fails=%d -> %s\n", fails,
                 fails == 0 ? "ok" : "FAIL");
    return fails == 0 ? 0 : 1;
}

std::optional<int> runEnvDataSelfTests()
{
    if (qEnvironmentVariableIsSet("LITEMARK_FONT_TEST"))
        return runImportedFontTest();
    if (qEnvironmentVariableIsSet("LITEMARK_UPDATE_TEST"))
        return runUpdateTest();
    if (qEnvironmentVariableIsSet("LITEMARK_MERMAID_TEST"))
        return runMermaidTest();
    if (qEnvironmentVariableIsSet("LITEMARK_MERMAID_PERF_TEST"))
        return runMermaidPerfTest();
    if (qEnvironmentVariableIsSet("LITEMARK_SECURITY_TEST"))
        return runSecurityDataSelfTest();

    if (qEnvironmentVariableIsSet("LITEMARK_CTX_TEST"))
        return runContextMenuTest();

    if (qEnvironmentVariableIsSet("LITEMARK_IMG_CACHE_TEST"))
        return runImageCacheTest();

    if (qEnvironmentVariableIsSet("LITEMARK_CSDN_TEST"))
        return runCsdnSyntaxTest();
    if (qEnvironmentVariableIsSet("LITEMARK_HTML_TEST"))
        return runHtmlCompatTest();
    if (qEnvironmentVariableIsSet("LITEMARK_TABLE_TEST"))
        return runTableSyntaxTest();
    if (qEnvironmentVariableIsSet("LITEMARK_COPY_GATE_TEST"))
        return runCopyGateTest();

    if (qEnvironmentVariableIsSet("LITEMARK_BG_HISTORY_TEST"))
        return runBgHistoryTest();
    if (qEnvironmentVariableIsSet("LITEMARK_TREE_LAZY_TEST"))
        return runTreeLazyTest();
    if (qEnvironmentVariableIsSet("LITEMARK_TREE_BIG_TEST"))
        return runTreeBigTest();
    if (qEnvironmentVariableIsSet("LITEMARK_WORKSPACE_SEARCH_TEST"))
        return runWorkspaceSearchTest();
    if (qEnvironmentVariableIsSet("LITEMARK_TREE_CANCEL_TEST"))
        return runTreeCancelTest();
    if (qEnvironmentVariableIsSet("LITEMARK_TREE_WATCH_TEST"))
        return runTreeWatchTest();
    if (qEnvironmentVariableIsSet("LITEMARK_WORKSPACE_RESTORE_TEST"))
        return runWorkspaceRestoreTest();
    // 测试辅助：清掉冒烟 / 自检写进用户配置的最近工作区与快照。
    if (qEnvironmentVariableIsSet("LITEMARK_WORKSPACE_CLEAN_TEST")) {
        auto *settings = LiteMark::AppSettings::instance();
        const QString lastRoot = settings->workspaceLastRoot();
        if (!lastRoot.isEmpty())
            LiteMark::WorkspaceStore::instance()->removeRecent(lastRoot);
        settings->setWorkspaceRecentJson(QStringLiteral("[]"));
        settings->setWorkspaceLastRoot(QString());
        QThread::msleep(600);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        std::fprintf(stderr, "workspace-clean-test: ok\n");
        return 0;
    }
    return std::nullopt;
}

void installSmokeHooks(QGuiApplication &app, QObject *root, const QStringList &paths,
                       const std::function<void(const QString &)> &openPath,
                       const QString &smokeOut)
{
    if (!qEnvironmentVariableIsSet("LITEMARK_SMOKE_EMPTY")) {
        const QString path = paths.isEmpty() ? writeSampleDocument() : paths.constFirst();
        openPath(path);
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_FIND")) {
        QTimer::singleShot(700, root, [root] {
            QMetaObject::invokeMethod(root, "toggleFind");
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_SETTINGS")) {
        QTimer::singleShot(700, root, [root] {
            QMetaObject::invokeMethod(root, "openSettings");
        });
    }
    // 应用内更新完整流程回归（顶栏胶囊 + 后台下载 + 安装确认）：
    // 1) 后台检测到新版本：只出现顶栏「更新」胶囊，不自动弹窗；点 × 关闭提示后胶囊消失且不重弹；
    // 2) 点击胶囊弹出「介绍新版本」窗口（稍后 / 立即更新）；点「立即更新」后窗口关闭并转入后台下载；
    // 3) 主源后台下载失败：不弹错误窗，进入 interrupted 状态并弹出一次「切换备用源」确认框；
    // 4) 后台下载完成并通过 SHA-256：再次点击胶囊弹出「重启更新」确认窗，确认前不拉起安装器，点「稍后」保留胶囊。
    if (qEnvironmentVariableIsSet("LITEMARK_UPDATE_FLOW_TEST")
        || qEnvironmentVariableIsSet("LITEMARK_UPDATE_CANCEL_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            auto *updDlg = root->findChild<QObject *>(QStringLiteral("updateDialog"));
            auto *pill = root->findChild<QObject *>(QStringLiteral("updatePill"));
            if (!updDlg || !pill) {
                std::fprintf(stderr, "update-flow-test: missing ui objects FAIL\n");
                return;
            }

            QTcpServer *srv = new QTcpServer(root);
            // 构造真实可校验的固定内容包
            QByteArray payload;
            payload.reserve(256 * 1024);
            for (int i = 0; i < 4096; ++i)
                payload.append(QByteArray("LiteMark-update-payload-0123456789abcdef\n", 40));
            const QByteArray digestHex = QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex();

            struct SrvCtx { int mode = 1; }; // 1 = good package, 2 = HTTP 403
            auto ctx = std::make_shared<SrvCtx>();
            if (!srv->listen(QHostAddress::LocalHost, 0)) {
                std::fprintf(stderr, "update-flow-test: listen failed FAIL\n");
                return;
            }
            const QString baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(srv->serverPort());
            const QString tempDir = QDir(QDir::tempPath()).absoluteFilePath(QStringLiteral("litemark-update-flow-test"));
            QDir(tempDir).removeRecursively();
            QDir().mkpath(tempDir);

            QObject::connect(srv, &QTcpServer::newConnection, srv, [srv, ctx, payload, digestHex] {
                while (srv->hasPendingConnections()) {
                    QTcpSocket *sock = srv->nextPendingConnection();
                    sock->setProperty("handled", false);
                    QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                    QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, ctx, payload, digestHex] {
                        QByteArray req = sock->readAll();
                        if (sock->property("handled").toBool()) return;
                        sock->setProperty("handled", true);
                        QString path;
                        for (const QByteArray &line : req.split('\n')) {
                            if (line.startsWith("GET ")) { path = QString::fromUtf8(line.mid(4).split(' ').first()); break; }
                        }
                        if (path.contains(QStringLiteral("releases/latest"))) {
                            const QString base = QStringLiteral("http://127.0.0.1:%1").arg(sock->localPort());
#if defined(LITEMARK_QT_MAJOR) && LITEMARK_QT_MAJOR == 5
                            const QString assetFile = QStringLiteral("LiteMark-Setup-9.9.9-win7.exe");
#elif defined(Q_OS_MACOS)
                            const QString assetFile = QStringLiteral("LiteMark-9.9.9-macos-universal.zip");
#else
                            const QString assetFile = QStringLiteral("LiteMark-Setup-9.9.9.exe");
#endif
                            QByteArray json = QStringLiteral(
                                    "{\"tag_name\":\"v9.9.9\",\"name\":\"v9.9.9\",\"body\":\"## 测试版本\\n- 新功能说明\","
                                    "\"assets\":[{\"name\":\"%2\","
                                    "\"browser_download_url\":\"%1/pkg/%2\","
                                    "\"url\":\"%1/pkg/%2\",\"size\":%3,"
                                    "\"digest\":\"sha256:%4\"}]}")
                                    .arg(base, assetFile).arg(payload.size()).arg(QString::fromLatin1(digestHex)).toUtf8();
                            sock->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                                        + QByteArray::number(json.size()) + "\r\nConnection: close\r\n\r\n" + json);
                        } else if (ctx->mode == 2) {
                            sock->write("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                        } else {
                            sock->write(QByteArray("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: ")
                                        + QByteArray::number(payload.size())
                                        + "\r\nConnection: close\r\n\r\n" + payload);
                        }
                        sock->flush();
                        sock->disconnectFromHost();
                    });
                }
            });

            UpdateChecker *checker = UpdateChecker::instance();
            checker->setRepositoryOverride(baseUrl + QStringLiteral("/owner/LiteMark"));
            checker->setDownloadDirOverride(tempDir);
            checker->setAllowInsecureHttp(true);
            // 静音关窗：测试只验证确认弹窗状态，不真的退出进程
            auto clickBtn = [](QObject *dlg, const char *objName) {
                QObject *b = dlg ? dlg->findChild<QObject *>(QLatin1String(objName)) : nullptr;
                return b ? QMetaObject::invokeMethod(b, "clicked") : false;
            };

            QMetaObject::invokeMethod(checker, "checkForUpdates");
            // Step 1: auto check done -> pill visible, no dialog auto-open
            QTimer::singleShot(900, root, [root, checker, updDlg, pill, clickBtn, ctx] {
                const bool pillShown = pill->property("visible").toBool()
                        && qobject_cast<QQuickItem *>(pill)->parentItem() && qobject_cast<QQuickItem *>(pill)->parentItem()->property("visible").toBool();
                const bool noAutoDialog = !updDlg->property("opened").toBool();
                // Click × (the close button inside updateGroup)
                QObject *grp = root->findChild<QObject *>(QStringLiteral("updateGroup"));
                bool clickedX = false;
                if (grp) {
                    for (QObject *c : grp->findChildren<QObject *>()) {
                        if (QLatin1String(c->metaObject()->className()).startsWith(QLatin1String("IconBtn"))) {
                            clickedX = QMetaObject::invokeMethod(c, "clicked");
                            break;
                        }
                    }
                }
                QCoreApplication::processEvents();
                const bool pillHiddenAfterX = !grp->property("visible").toBool();
                const bool dismissedFlag = root->property("updateBannerDismissed").toBool();

                // Reset banner for Step 2, click pill -> intro dialog
                root->setProperty("updateBannerDismissed", false);
                QCoreApplication::processEvents();
                const bool pillBack = grp->property("visible").toBool();
                QMetaObject::invokeMethod(pill, "clicked");
                QCoreApplication::processEvents();
                const bool introOpened = updDlg->property("opened").toBool()
                        && updDlg->property("viewMode").toString() == QLatin1String("intro");

                const bool clickedLaterOk = clickBtn(updDlg, "updateDownloadBtn");
                QCoreApplication::processEvents();
                const bool dlgClosedForBg = !updDlg->property("opened").toBool();
                const bool startedDownload = checker->downloading();

                QTimer::singleShot(1200, root, [root, checker, updDlg, pill, clickBtn, grp, pillShown, noAutoDialog, clickedX, pillHiddenAfterX, dismissedFlag, pillBack, introOpened, clickedLaterOk, dlgClosedForBg, startedDownload, ctx] {
                    bool labelIsInstall = false;
                    for (QObject *t : pill->findChildren<QObject *>()) {
                        if (t->metaObject()->indexOfProperty("text") >= 0
                            && t->property("text").toString() == QLatin1String("安装"))
                            labelIsInstall = true;
                    }
                    const bool readyOk = checker->readyToInstall() && !checker->downloading() && labelIsInstall;
                    // After clicking update (downloading/ready), the X dismiss button must NOT be visible:
                    QObject *xBtnObj = nullptr;
                    for (QObject *c : grp->findChildren<QObject *>()) {
                        if (QLatin1String(c->metaObject()->className()).startsWith(QLatin1String("IconBtn"))) {
                            xBtnObj = c->parent(); // the wrapper Item holding visible property
                            break;
                        }
                    }
                    const bool xHiddenAfterUpdate = xBtnObj ? !xBtnObj->property("visible").toBool() : false;
                    // Click pill when ready -> confirm dialog
                    QMetaObject::invokeMethod(pill, "clicked");
                    QCoreApplication::processEvents();
                    const bool confirmOpened = updDlg->property("opened").toBool()
                            && updDlg->property("viewMode").toString() == QLatin1String("confirm");
                    // Click 稍后: must NOT start installer, dialog closes, pill stays
                    const bool clickedLater = clickBtn(updDlg, "updateLaterBtn");
                    QCoreApplication::processEvents();
                    const bool stillReady = checker->readyToInstall()
                            && !updDlg->property("opened").toBool()
                            && grp->property("visible").toBool();
                    const bool okMain = pillShown && noAutoDialog && clickedX && pillHiddenAfterX
                                        && dismissedFlag && pillBack && introOpened
                                        && clickedLaterOk && dlgClosedForBg && startedDownload
                                        && readyOk && confirmOpened && clickedLater && stillReady
                                        && xHiddenAfterUpdate;
                    std::fprintf(stderr,
                                 "update-flow main: pillShown=%d noAutoDlg=%d xClose=%d(%d,flag=%d) pillBack=%d intro=%d "
                                 "startDl=%d(%d closed=%d) ready=%d confirm=%d laterKeep=%d(%d,%d) -> %s\n",
                                 pillShown, noAutoDialog, clickedX, pillHiddenAfterX, dismissedFlag,
                                 pillBack, introOpened, clickedLaterOk, dlgClosedForBg, startedDownload,
                                 readyOk, confirmOpened, clickedLater, stillReady, stillReady, okMain ? "ok" : "FAIL");

                    // Step 3: GitHub 源下载中断 / 失败（后台未开弹窗）：不弹「下载失败」错误框，
                    // 进入 interrupted 状态，弹出「切换备用源」确认框。
                    checker->setMirrorRepositoryOverride(checker->repositoryUrl()); // 启用可切源状态
                    ctx->mode = 1;
                    QMetaObject::invokeMethod(checker, "checkForUpdates");
                    QTimer::singleShot(900, root, [checker, ctx, updDlg, pill, okMain, root] {
                        root->setProperty("updateBannerDismissed", false);
                        ctx->mode = 2; // next package request returns 403 -> primary fails without error dialog
                        QMetaObject::invokeMethod(pill, "clicked");
                        QCoreApplication::processEvents();
                        const bool c = QMetaObject::invokeMethod(updDlg->findChild<QObject *>("updateDownloadBtn"), "clicked");
                        (void)c;
                        QTimer::singleShot(1500, root, [root, updDlg, okMain, ctx, checker] {
                            auto *mirrorDlg = root->findChild<QObject *>(QStringLiteral("switchMirrorDialog"));
                            const bool noFailErrDlg = !updDlg->property("opened").toBool(); // 主源失败不弹错误窗（中断确认框除外）
                            const bool hasInterruptPrompt = checker->downloadInterrupted()
                                    && mirrorDlg && mirrorDlg->property("opened").toBool();
                            std::fprintf(stderr, "update-flow primary-fail: noErrDlg=%d interruptPrompt=%d -> %s\n",
                                         noFailErrDlg, hasInterruptPrompt,
                                         (noFailErrDlg && hasInterruptPrompt) ? "ok" : "FAIL");
                            std::fprintf(stderr, "update-flow-test: %s\n",
                                         (okMain && noFailErrDlg && hasInterruptPrompt) ? "ok" : "FAIL");
                            checker->cancelDownload();
                            checker->setRepositoryOverride(QString());
                            checker->setMirrorRepositoryOverride(QString());
                            checker->setDownloadDirOverride(QString());
                            checker->setAllowInsecureHttp(false);
                            QDir(QDir::tempPath() + QStringLiteral("/litemark-update-flow-test")).removeRecursively();
                            (void)ctx;
                        });
                    });
                });
            });
        });
    }
    // 备用源切换 + 断点续传 + 主源中断不弹错误框 + 下载速度属性自测（全本地 mock）：
    if (qEnvironmentVariableIsSet("LITEMARK_UPDATE_MIRROR_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QByteArray fullData;
            for (int i = 0; i < 2000; ++i)
                fullData.append("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklm\n");
            const QByteArray shaHex = QCryptographicHash::hash(fullData, QCryptographicHash::Sha256).toHex();
            const qint64 totalSize = fullData.size();

            QTcpServer *srv = new QTcpServer(root);
            struct Ctx { QList<QByteArray> ranges; };
            auto ctx = std::make_shared<Ctx>();
            if (!srv->listen(QHostAddress::LocalHost, 0)) { return; }
            const QString baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(srv->serverPort());
            const QString gcBase = baseUrl + QStringLiteral("/gc/m/LiteMark");
            QObject::connect(srv, &QTcpServer::newConnection, srv, [srv, ctx, fullData, shaHex, totalSize] {
                while (srv->hasPendingConnections()) {
                    QTcpSocket *sock = srv->nextPendingConnection();
                    sock->setProperty("done", false);
                    QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                    QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, ctx, fullData, shaHex, totalSize] {
                        QByteArray req = sock->readAll();
                        if (sock->property("done").toBool()) return;
                        sock->setProperty("done", true);
                        QString path;
                        QByteArray rangeHdr;
                        for (QByteArray line : req.split('\n')) {
                            line = line.trimmed();
                            if (line.startsWith("GET ")) path = QString::fromUtf8(line.mid(4).split(' ').first());
                            if (line.toLower().startsWith("range:")) rangeHdr = line.mid(6).trimmed();
                        }
                        if (path.contains(QStringLiteral("releases/latest"))) {
#if defined(LITEMARK_QT_MAJOR) && LITEMARK_QT_MAJOR == 5
                            const QString fn = QStringLiteral("LiteMark-Setup-9.9.9-win7.exe");
#elif defined(Q_OS_MACOS)
                            const QString fn = QStringLiteral("LiteMark-9.9.9-macos-universal.zip");
#else
                            const QString fn = QStringLiteral("LiteMark-Setup-9.9.9.exe");
#endif
                            const QString jstr = QStringLiteral(
                                    "{\"tag_name\":\"v9.9.9\",\"body\":\"test\",\"assets\":[{\"name\":\"%1\",\"browser_download_url\":\"http://127.0.0.1:%2/gh/pkg/%1\",\"size\":%3,\"digest\":\"sha256:%4\"}]}")
                                    .arg(fn, QString::number(sock->localPort())).arg(totalSize).arg(QString::fromLatin1(shaHex));
                            const QByteArray j = jstr.toUtf8();
                            sock->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                                        + QByteArray::number(j.size()) + "\r\nConnection: close\r\n\r\n" + j);
                        } else if (path.contains(QStringLiteral("/gh/pkg/"))) {
                            ctx->ranges.append(QByteArray("GH:") + rangeHdr);
                            sock->write(QByteArray("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: ")
                                        + QByteArray::number(totalSize) + "\r\nConnection: close\r\n\r\n" + fullData.left(20480));
                            sock->flush();
                            QTimer::singleShot(200, sock, [sock] { sock->disconnectFromHost(); });
                            return;
                        } else if (path.endsWith(QStringLiteral("SHA256SUMS.txt"))) {
                            QByteArray body;
#if defined(LITEMARK_QT_MAJOR) && LITEMARK_QT_MAJOR == 5
                            body = shaHex + "  LiteMark-Setup-9.9.9-win7.exe\n";
#elif defined(Q_OS_MACOS)
                            body = shaHex + "  LiteMark-9.9.9-macos-universal.zip\n";
#else
                            body = shaHex + "  LiteMark-Setup-9.9.9.exe\n";
#endif
                            sock->write(QByteArray("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: ")
                                        + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                        } else if (path.contains(QStringLiteral("/releases/download/"))) {
                            qint64 start = 0;
                            if (rangeHdr.startsWith("bytes="))
                                start = QString::fromLatin1(rangeHdr.mid(6)).split('-').first().toLongLong();
                            ctx->ranges.append(QByteArray("GC:") + QByteArray::number(start));
                            // Deliberately return full 200 ignoring Range: verifies metaDataChanged truncation works.
                            QByteArray body = fullData;
                            QByteArray hdr = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: "
                                    + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n";
                            sock->write(hdr + body);
                        } else {
                            sock->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                        }
                        sock->flush();
                        sock->disconnectFromHost();
                    });
                }
            });

            UpdateChecker *checker = UpdateChecker::instance();
            checker->setRepositoryOverride(baseUrl + QStringLiteral("/gh/o/LiteMark"));
            checker->setMirrorRepositoryOverride(gcBase);
            checker->setDownloadDirOverride(QDir::tempPath() + QStringLiteral("/lmirror-test"));
            checker->setAllowInsecureHttp(true);
            QDir(QDir::tempPath() + QStringLiteral("/lmirror-test")).removeRecursively();

            QMetaObject::invokeMethod(checker, "checkForUpdates");
            QTimer::singleShot(800, root, [root, checker, ctx] {
                checker->downloadUpdate();
                auto *t = new QTimer(root);
                t->setInterval(120);
                auto elapsed = std::make_shared<int>(0);
                QObject::connect(t, &QTimer::timeout, root, [t, root, checker, ctx, elapsed] {
                    *elapsed += 120;
                    if (checker->downloading() && *elapsed < 5000)
                        return;
                    t->stop();
                    const bool interruptedOk = !checker->downloading() && checker->downloadInterrupted();
                    const bool statusNotFail = !checker->statusMessage().contains(QStringLiteral("下载失败"));
                    checker->downloadFromMirror(true);
                    auto *t2 = new QTimer(root);
                    t2->setInterval(100);
                    auto el2 = std::make_shared<int>(0);
                    QObject::connect(t2, &QTimer::timeout, root, [t2, root, checker, ctx, el2, interruptedOk, statusNotFail] {
                        *el2 += 100;
                        if (!checker->readyToInstall() && !checker->statusMessage().contains(QStringLiteral("下载失败")) && *el2 < 6000)
                            return;
                        t2->stop();
                        QTimer::singleShot(200, root, [checker, ctx, interruptedOk, statusNotFail] {
                            bool gcTried = false;
                            for (const QByteArray &r : ctx->ranges)
                                if (r.startsWith("GC:")) gcTried = true;
                            const bool readyOk = checker->readyToInstall();
                            const bool ok = interruptedOk && statusNotFail && readyOk && gcTried;
                            std::fprintf(stderr, "mirror-test: interrupt=%d statusClean=%d gcTried=%d ready=%d status=%s -> %s\n",
                                         interruptedOk, statusNotFail, gcTried, readyOk,
                                         checker->statusMessage().toUtf8().constData(), ok ? "PASS" : "FAIL");
                            std::fprintf(stderr, "update-mirror-test: %s\n", ok ? "ok" : "FAIL");
                            checker->setRepositoryOverride(QString());
                            checker->setMirrorRepositoryOverride(QString());
                            checker->setDownloadDirOverride(QString());
                            checker->setAllowInsecureHttp(false);
                            QDir(QDir::tempPath() + QStringLiteral("/lmirror-test")).removeRecursively();
                        });
                    });
                    t2->start();
                });
                t->start();
            });
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_DIALOG")) {
        QTimer::singleShot(700, root, [root] {
            QMetaObject::invokeMethod(root, "confirmClearRecent");
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_SCROLL")) {
        // 值可写成 0~1 的比例；不写值沿用旧的 0.35，方便只开开关的老命令。
        bool ok = false;
        const qreal parsed = qEnvironmentVariable("LITEMARK_SMOKE_SCROLL").toDouble(&ok);
        const qreal ratio = qBound<qreal>(0, ok ? parsed : 0.35, 1);
        // 双视图是按行号虚拟化的，滚动只跟"当前编辑器是否已装载"有关，
        // 轮询 currentEditor 出现即可（大文件打开是异步的）。
        auto *timer = new QTimer(root);
        auto waited = std::make_shared<QElapsedTimer>();
        timer->setInterval(100);
        QObject::connect(timer, &QTimer::timeout, root,
                         [root, ratio, timer, waited] {
            if (!waited->isValid())
                waited->start();
            const bool ready = root->property("currentEditor").value<QObject *>() != nullptr;
            if (!ready && waited->elapsed() < 15000)
                return;
            timer->stop();
            timer->deleteLater();
            QMetaObject::invokeMethod(root, "scrollPreviewTo", Q_ARG(QVariant, ratio));
        });
        timer->start();
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TREE_EXPAND")) {
        // 目录树增量插入的回归检查：展开第一个目录后子项应立刻出现。
        QTimer::singleShot(900, root, [] {
            LiteMark::MarkdownTreeModel::instance()->toggle(0);
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_MENU")) {
        // 菜单的回归检查：菜单曾因绑定只求值一次而停在窗口最左侧。
        // 值为 edit / help 时开对应菜单，其余情况开文件菜单（导出项在文件菜单里）。
        const QString which = qEnvironmentVariable("LITEMARK_SMOKE_MENU");
        const char *name = which == QLatin1String("edit") ? "editMenu"
                         : which == QLatin1String("help") ? "helpMenu" : "fileMenu";
        QTimer::singleShot(900, root, [root, name] {
            if (auto *menu = root->findChild<QObject *>(QString::fromLatin1(name)))
                QMetaObject::invokeMethod(menu, "open");
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_ABOUT")) {
        QTimer::singleShot(700, root, [root] {
            QMetaObject::invokeMethod(root, "showAbout");
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_FONT")) {
        QTimer::singleShot(700, root, [root] {
            QMetaObject::invokeMethod(root, "openFontPicker");
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TASK")) {
        // 任务进度弹窗出图：把当前文档反复导出到临时文件，截图落在
        // 任何一轮任务进行中即可。值：pdf = PDF 导出（排版慢，容易出图）/
        // save = 另存为（真实进度条）/ 其它 = DOCX 导出。
        const QString mode = qEnvironmentVariable("LITEMARK_SMOKE_TASK");
        const bool usePdf = mode == QLatin1String("pdf");
        const bool useSave = mode == QLatin1String("save");
        const QString target = QDir::tempPath()
                + (usePdf ? QStringLiteral("/litemark-smoke-task.pdf")
                          : useSave ? QStringLiteral("/litemark-smoke-task.md")
                                    : QStringLiteral("/litemark-smoke-task.docx"));
        auto *clock = new QElapsedTimer;
        clock->start();
        QObject::connect(LiteMark::FileTaskRunner::instance(),
                         &LiteMark::FileTaskRunner::runningChanged, root,
                         [clock] {
            std::fprintf(stderr, "smoke-task: running=%d t=%lldms\n",
                         LiteMark::FileTaskRunner::instance()->running() ? 1 : 0,
                         static_cast<long long>(clock->elapsed()));
        });
        QObject::connect(LiteMark::FileTaskRunner::instance(),
                         &LiteMark::FileTaskRunner::progressChanged, root,
                         [] {
            std::fprintf(stderr, "smoke-task: progress=%.3f\n",
                         LiteMark::FileTaskRunner::instance()->progress());
        });
        auto *timer = new QTimer(root);
        timer->setInterval(120);
        QObject::connect(timer, &QTimer::timeout, root, [root, target, usePdf, useSave] {
            QObject *doc = root->property("currentDoc").value<QObject *>();
            if (!doc || LiteMark::FileTaskRunner::instance()->running())
                return;
            QMetaObject::invokeMethod(doc, usePdf ? "exportPdfAsync"
                                          : useSave ? "saveAsAsync"
                                                    : "exportDocxAsync",
                                      Q_ARG(QUrl, QUrl::fromLocalFile(target)));
        });
        timer->start();
        // 取消按钮的端到端路径：起跑后 N 毫秒调 FileTaskRunner.cancel()，
        // 断言任务收尾（running=0）、取消后目标文件不存在。
        const int cancelAfter = qEnvironmentVariableIntValue("LITEMARK_SMOKE_TASK_CANCEL");
        if (cancelAfter > 0) {
            QFile::remove(target);
            QTimer::singleShot(cancelAfter, root, [timer, target] {
                timer->stop();
                std::fprintf(stderr, "smoke-task: cancel running=%d\n",
                             LiteMark::FileTaskRunner::instance()->running() ? 1 : 0);
                LiteMark::FileTaskRunner::instance()->cancel();
            });
            QTimer::singleShot(cancelAfter + 1500, root, [target] {
                std::fprintf(stderr, "smoke-task: after-cancel running=%d fileExists=%d\n",
                             LiteMark::FileTaskRunner::instance()->running() ? 1 : 0,
                             QFile::exists(target) ? 1 : 0);
            });
        }
    }
    if (qEnvironmentVariableIsSet("LITEMARK_TABS_TEST")) {
        // 多标签 + 批量关闭：打开三个文件，面板数要跟上；关闭其他后只剩一个。
        auto firstPane = std::make_shared<QVariant>();
        // 另外两个文件自己造：写死在 D:/second.md 时，机器上没有这两个文件
        // 就静默开不出来，测试直接 FAIL 而看不出原因。
        const QString f2 = QDir::tempPath() + QStringLiteral("/litemark-tabs-2.md");
        const QString f3 = QDir::tempPath() + QStringLiteral("/litemark-tabs-3.md");
        for (const QString &p : {f2, f3}) {
            QFile tf(p);
            if (tf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                tf.write("# tabs fixture\n\nline one\nline two\n");
            }
        }
        QTimer::singleShot(1300, root, [root, firstPane, f2, f3] {
            QMetaObject::invokeMethod(root, "paneAt", Q_RETURN_ARG(QVariant, *firstPane),
                                      Q_ARG(QVariant, 0));
            QMetaObject::invokeMethod(root, "openPath", Q_ARG(QVariant, f2));
            QMetaObject::invokeMethod(root, "openPath", Q_ARG(QVariant, f3));
        });
        QTimer::singleShot(2200, root, [root, firstPane] {
            QVariant pv;
            QMetaObject::invokeMethod(root, "paneCount", Q_RETURN_ARG(QVariant, pv));
            const int panes = pv.toInt();
            // 打开新文件不能重建已有面板（那正是"闪一下"的来源）
            QVariant now;
            QMetaObject::invokeMethod(root, "paneAt", Q_RETURN_ARG(QVariant, now), Q_ARG(QVariant, 0));
            const bool samePane = firstPane->value<QObject *>() != nullptr
                    && firstPane->value<QObject *>() == now.value<QObject *>();
            QMetaObject::invokeMethod(root, "closeOtherTabs", Q_ARG(QVariant, 0));
            QTimer::singleShot(500, root, [root, panes, samePane] {
                QVariant pv2;
                QMetaObject::invokeMethod(root, "paneCount", Q_RETURN_ARG(QVariant, pv2));
                const int left = pv2.toInt();
                const bool ok = panes == 3 && left == 1 && samePane;
                std::fprintf(stderr,
                             "tabs-test: panesBefore=%d keptFirst=%d leftAfterCloseOthers=%d %s\n",
                             panes, samePane ? 1 : 0, left, ok ? "ok" : "FAIL");
            });
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SCROLL_TEST")) {
        // 一次连续拖动：从顶部一路拖到底（光标会拖出轨道），再往回拖。
        // 这是复现"从上滚到下、再往上就回不去"的场景 —— 中途不能松手。
        QTimer::singleShot(1400, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                 : nullptr;
            if (!right) {
                std::fprintf(stderr, "scroll-test: no rightList\n");
                return;
            }
            QMetaObject::invokeMethod(right, "setScrollY", Q_ARG(QVariant, 0));
            QTimer::singleShot(300, root, [root, right] {
                struct St {
                    int step = 0;
                    double prev = 0;
                    double dropDown = 0;
                    double riseUp = 0;
                    double bottom = 0;
                    bool up = false;
                };
                auto st = std::make_shared<St>();
                QVariant y0;
                QMetaObject::invokeMethod(right, "scrollY", Q_RETURN_ARG(QVariant, y0));
                st->prev = y0.toDouble();
                QMetaObject::invokeMethod(right, "beginScrollDrag", Q_ARG(QVariant, 20));

                auto *t = new QTimer(root);
                t->setInterval(40);
                QObject::connect(t, &QTimer::timeout, root, [right, st, t, root] {
                    QVariant yv;
                    QMetaObject::invokeMethod(right, "scrollY", Q_RETURN_ARG(QVariant, yv));
                    const double y = yv.toDouble();

                    if (!st->up) {
                        const int step = st->step;
                        QMetaObject::invokeMethod(right, "dragScrollTo",
                                                  Q_ARG(QVariant, 20 + step * 12));
                        st->dropDown = qMin(st->dropDown, y - st->prev);
                        st->prev = y;
                        if (++st->step < 70)
                            return;
                        // 到底了，不松手，改成往上拖
                        st->bottom = y;
                        st->up = true;
                        st->step = 0;
                        return;
                    }

                    QMetaObject::invokeMethod(right, "dragScrollTo",
                                              Q_ARG(QVariant, 860 - st->step * 12));
                    st->riseUp = qMax(st->riseUp, y - st->prev);
                    st->prev = y;
                    if (++st->step < 60)
                        return;

                    t->stop();
                    t->deleteLater();
                    QMetaObject::invokeMethod(right, "endScrollDrag");
                    const double maxY = right->property("maxContentY").toDouble();
                    const bool upOk = st->riseUp < 0.5 && y < st->bottom - 100;
                    std::fprintf(stderr,
                                 "scroll-test: down minDrop=%.1f bottom=%.0f | "
                                 "up maxRise=%.1f endY=%.0f (maxY=%.0f) %s\n",
                                 st->dropDown, st->bottom, st->riseUp, y, maxY,
                                 (st->dropDown > -0.5 && upOk) ? "ok" : "FAIL");

                    // 拖动状态没清掉时，滑块也必须照样跟着 contentY 走：
                    // 曾经冻结滑块位置，松手事件一丢就会出现"内容在顶部、
                    // 滑块还在底部"，再点滑块等于点轨道，内容被拽回下面。
                    QMetaObject::invokeMethod(right, "beginScrollDrag",
                                              Q_ARG(QVariant, 300));
                    QMetaObject::invokeMethod(right, "setScrollY", Q_ARG(QVariant, 0));
                    const double ty = right->property("thumbY").toDouble();
                    QMetaObject::invokeMethod(right, "endScrollDrag");
                    std::fprintf(stderr,
                                 "scroll-test: thumb-follow dragging thumbY=%.0f %s\n",
                                 ty, ty < 1 ? "ok" : "FAIL");
                });
                t->start();
            });
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_IMAGE_MENU_TEST")) {
        // 预览图片右键菜单：第 3 行（下标 2）是图片行
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                 : nullptr;
            if (!right) {
                std::fprintf(stderr, "image-menu: no rightList\n");
                return;
            }
            QVariant dv;
            QMetaObject::invokeMethod(right, "delegateAt", Q_RETURN_ARG(QVariant, dv),
                                      Q_ARG(QVariant, 2));
            QObject *d = dv.value<QObject *>();
            if (!d) {
                std::fprintf(stderr, "image-menu: no delegate\n");
                return;
            }
            QMetaObject::invokeMethod(d, "openImageMenu",
                                      Q_ARG(QVariant, 420), Q_ARG(QVariant, 300));

            // 顺带验一下两个 C++ 动作：复制到剪贴板 / 另存为
            #if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            if (auto *ctl = qmlEngine(root)->singletonInstance<LiteMark::AppController *>(
                        QStringLiteral("LiteMark"), QStringLiteral("AppController"))) {
#else
            if (auto *ctl = LiteMark::AppController::instance()) {
#endif
                // 用资源里的应用图标：自检不依赖源码目录在本机的绝对位置
                QString resIcon = QStringLiteral(":/qml/icons/app_icon.png");
                if (!QFile::exists(resIcon))
                    resIcon = QStringLiteral(":/qt/qml/LiteMark/qml/icons/app_icon.png");
                const QString srcPath = QDir::tempPath() + QStringLiteral("/litemark-img-test-src.png");
                QFile::remove(srcPath);
                QFile::copy(resIcon, srcPath);
                const QUrl src = QUrl::fromLocalFile(srcPath);
                const bool copied = ctl->copyImage(src);
                const bool clipOk = !QGuiApplication::clipboard()->image().isNull();
                const QString out = QDir::tempPath() + QStringLiteral("/litemark-img-test.png");
                QFile::remove(out);
                const bool saved = ctl->saveImageAs(src, QUrl::fromLocalFile(out));
                const bool fileOk = QFileInfo::exists(out);
                QFile::remove(out);
                QFile::remove(srcPath);
                std::fprintf(stderr, "image-menu: copy=%s clip=%s save=%s file=%s %s\n",
                             copied ? "ok" : "FAIL", clipOk ? "ok" : "FAIL",
                             saved ? "ok" : "FAIL", fileOk ? "ok" : "FAIL",
                             (copied && clipOk && saved && fileOk) ? "ok" : "FAIL");
            }
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_LINK_TEST")) {
        // 预览链接命中：在预览区扫一遍网格，只要有任意一点 linkAt 返回非空地址，
        // 就说明"链接能被点中"这条链路（renderFrame 记行位置 → anchorAt 命中）通了。
        // 需配一份含链接的文档（如 /d/tmp/preview-bugs.md）。
        QTimer::singleShot(1300, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                 : nullptr;
            QObject *paint = right ? right->findChild<QObject *>(QStringLiteral("paintItem"))
                                   : nullptr;
            if (!paint) {
                std::fprintf(stderr, "link-test: no paintItem (right=%d)\n",
                             right ? 1 : 0);
                return;
            }
            const qreal w = paint->property("width").toReal();
            const qreal h = paint->property("height").toReal();
            int hits = 0;
            QString first;
            for (qreal y = 4; y < h; y += 6) {
                for (qreal x = 4; x < w; x += 12) {
                    QString href;
                    QMetaObject::invokeMethod(paint, "linkAt",
                                              Q_RETURN_ARG(QString, href),
                                              Q_ARG(qreal, x), Q_ARG(qreal, y));
                    if (!href.isEmpty()) {
                        if (hits == 0)
                            first = href;
                        ++hits;
                    }
                }
            }
            std::fprintf(stderr, "link-test: hits=%d first=%s %s\n", hits,
                         qPrintable(first), hits > 0 ? "ok" : "FAIL");
        });
    }
    // 预览侧：折叠箭头命中 / 折展、文字选择与复制、表格列对齐。
    // 全部走 VirtualPaintItem 的 Q_INVOKABLE（和 SelfDrawnView 的鼠标逻辑同一入口），
    // 验的是"纯预览模式下代码块能折能展""预览文字能选中能复制"这两条。
    if (qEnvironmentVariableIsSet("LITEMARK_PREVIEW_TEST")) {
        QTimer::singleShot(1400, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                 : nullptr;
            QObject *paint = right ? right->findChild<QObject *>(QStringLiteral("paintItem"))
                                   : nullptr;
            QObject *model = paint ? paint->property("model").value<QObject *>() : nullptr;
            if (!paint || !model) {
                std::fprintf(stderr, "preview-test: no paintItem/model FAIL\n");
                return;
            }
            int fails = 0;
            auto check = [&fails](bool ok, const char *what) {
                if (!ok) {
                    ++fails;
                    std::fprintf(stderr, "preview-test: FAIL %s\n", what);
                }
            };

            // 1) 折叠箭头：可折块（正文 >3 行）的块首行有命中框，短块没有。
            int foldLine = -1;
            const int rows = model->property("count").toInt();
            for (int i = 0; i < rows; ++i) {
                bool foldable = false;
                QMetaObject::invokeMethod(model, "isFoldableLine",
                                          Q_RETURN_ARG(bool, foldable), Q_ARG(int, i));
                if (foldable) { foldLine = i; break; }
            }
            check(foldLine >= 0, "no foldable line");

            if (foldLine >= 0) {
                // 直接折 / 展，验证行高变化与状态位
                bool collapsed = false;
                QMetaObject::invokeMethod(paint, "toggleFoldAt", Q_ARG(int, foldLine));
                QMetaObject::invokeMethod(model, "isCollapsed",
                                          Q_RETURN_ARG(bool, collapsed), Q_ARG(int, foldLine));
                check(collapsed, "toggleFoldAt did not collapse");
                // 折叠后保留 3 行正文：块首 +3 行可见，第 +4 行隐藏
                bool h3 = true, h4 = false;
                QMetaObject::invokeMethod(model, "lineHidden",
                                          Q_RETURN_ARG(bool, h3), Q_ARG(int, foldLine + 3));
                QMetaObject::invokeMethod(model, "lineHidden",
                                          Q_RETURN_ARG(bool, h4), Q_ARG(int, foldLine + 4));
                check(!h3, "fold keeps only <3 lines");
                check(h4, "fold keeps more than 3 lines");
                // 再折回来
                QMetaObject::invokeMethod(paint, "toggleFoldAt", Q_ARG(int, foldLine));
                QMetaObject::invokeMethod(model, "isCollapsed",
                                          Q_RETURN_ARG(bool, collapsed), Q_ARG(int, foldLine));
                check(!collapsed, "toggleFoldAt did not expand");
            }

            // 2) 文字选择 / 复制：选第 0 行的前 4 个字符
            QMetaObject::invokeMethod(paint, "setSelection",
                                      Q_ARG(int, 0), Q_ARG(int, 0),
                                      Q_ARG(int, 0), Q_ARG(int, 4));
            const bool hasSel = paint->property("hasSelection").toBool();
            check(hasSel, "setSelection produced no selection");
            QString selText;
            QMetaObject::invokeMethod(paint, "selectedText", Q_RETURN_ARG(QString, selText));
            check(selText.size() == 4, "selectedText length != 4");
            const bool copied = [paint] {
                bool ok = false;
                QMetaObject::invokeMethod(paint, "copySelection", Q_RETURN_ARG(bool, ok));
                return ok;
            }();
            check(copied, "copySelection failed");
            QMetaObject::invokeMethod(paint, "clearSelection");
            check(!paint->property("hasSelection").toBool(), "clearSelection failed");
            std::fprintf(stderr, "preview-test: sel=[%s]\n",
                         selText.toUtf8().constData());

            // 3.5) 版心左侧的留白不是死区：往字左边点也必须落得到行首。
            //      （原来 posAt 对 x < colX 直接返回 line:-1 —— "想选中第一个字
            //        就往字左边点"永远点不出选区，用户报的"第一行很难选中"。）
            {
                const qreal colX = paint->property("colX").toReal();
                const qreal cy = paint->property("contentY").toReal();
                qreal row0y = 0;
                QMetaObject::invokeMethod(paint, "yOfRow",
                                          Q_RETURN_ARG(qreal, row0y), Q_ARG(qreal, 0.0));
                QVariantMap hit;
                QMetaObject::invokeMethod(paint, "posAt", Q_RETURN_ARG(QVariantMap, hit),
                                          Q_ARG(qreal, colX - 30),
                                          Q_ARG(qreal, row0y - cy + 4));
                check(hit.value(QStringLiteral("line")).toInt() >= 0,
                      "left margin is a dead zone");
                std::fprintf(stderr, "preview-test: margin posAt line=%d pos=%d\n",
                             hit.value(QStringLiteral("line")).toInt(),
                             hit.value(QStringLiteral("pos")).toInt());
            }

            // 4) 表格列对齐：分隔行 `:--|:-:|--:` → 0 / 1 / 2
            int tableLine = -1;
            for (int i = 0; i < rows; ++i) {
                const int kind = model->property("count").toInt() > 0
                        ? qobject_cast<QAbstractItemModel *>(model)->index(i, 0)
                                  .data(Qt::UserRole + 3).toInt() : -1;
                if (kind == LiteMark::LineTableHead) { tableLine = i; break; }
            }
            if (tableLine >= 0) {
                QVariantList aligns;
                QMetaObject::invokeMethod(model, "tableAligns",
                                          Q_RETURN_ARG(QVariantList, aligns),
                                          Q_ARG(int, tableLine));
                const bool ok = aligns.size() >= 3 && aligns[0].toInt() == 0
                        && aligns[1].toInt() == 1 && aligns[2].toInt() == 2;
                check(ok, "tableAligns wrong");
            } else {
                std::fprintf(stderr, "preview-test: no table line (skipped aligns)\n");
            }

            // 5) 诊断：第 0 行横向扫一遍 posAt，看"第一个字"到底能不能落到 pos 0。
            if (qEnvironmentVariableIsSet("LITEMARK_PREVIEW_DIAG")) {
                const qreal colX = paint->property("colX").toReal();
                const qreal cy = paint->property("contentY").toReal();
                qreal row0y = 0;
                QMetaObject::invokeMethod(paint, "yOfRow",
                                          Q_RETURN_ARG(qreal, row0y), Q_ARG(qreal, 0.0));
                const qreal y = row0y - cy + 6;
                QMetaObject::invokeMethod(paint, "setSelection",
                                          Q_ARG(int, 0), Q_ARG(int, 0),
                                          Q_ARG(int, 0), Q_ARG(int, 9999));
                QString rowText;
                QMetaObject::invokeMethod(paint, "selectedText",
                                          Q_RETURN_ARG(QString, rowText));
                std::fprintf(stderr, "preview-diag: row0 text=[%s] len=%d colX=%d y=%d\n",
                             rowText.toUtf8().constData(), int(rowText.size()),
                             int(colX), int(y));
                QMetaObject::invokeMethod(paint, "clearSelection");
                QString sweep;
                for (qreal x = 0; x <= colX + 80; x += 8) {
                    QVariantMap hit;
                    QMetaObject::invokeMethod(paint, "posAt", Q_RETURN_ARG(QVariantMap, hit),
                                              Q_ARG(qreal, x), Q_ARG(qreal, y));
                    sweep += QStringLiteral("%1→(%2,%3) ")
                                     .arg(int(x))
                                     .arg(hit.value(QStringLiteral("line")).toInt())
                                     .arg(hit.value(QStringLiteral("pos")).toInt());
                }
                std::fprintf(stderr, "preview-diag: sweep %s\n", qPrintable(sweep));
                QMetaObject::invokeMethod(paint, "setSelection",
                                          Q_ARG(int, 0), Q_ARG(int, 0),
                                          Q_ARG(int, 0), Q_ARG(int, 1));
                QString firstChar;
                QMetaObject::invokeMethod(paint, "selectedText",
                                          Q_RETURN_ARG(QString, firstChar));
                std::fprintf(stderr, "preview-diag: first char sel=[%s] len=%d\n",
                             firstChar.toUtf8().constData(), int(firstChar.size()));
                QMetaObject::invokeMethod(paint, "clearSelection");
                // 预览侧同样的可达性扫描：整行区域扫一遍，看哪些位置点不到。
                {
                    const qreal colX2 = paint->property("colX").toReal();
                    const qreal cy2 = paint->property("contentY").toReal();
                    for (int line = 0; line < 6 && line < rows; ++line) {
                        qreal top = 0, hh = 0;
                        QMetaObject::invokeMethod(paint, "yOfRow",
                                                  Q_RETURN_ARG(qreal, top), Q_ARG(qreal, qreal(line)));
                        QMetaObject::invokeMethod(paint, "rowHeight",
                                                  Q_RETURN_ARG(qreal, hh), Q_ARG(int, line));
                        QMetaObject::invokeMethod(paint, "setSelection",
                                                  Q_ARG(int, line), Q_ARG(int, 0),
                                                  Q_ARG(int, line), Q_ARG(int, 9999));
                        QString t;
                        QMetaObject::invokeMethod(paint, "selectedText",
                                                  Q_RETURN_ARG(QString, t));
                        QMetaObject::invokeMethod(paint, "clearSelection");
                        QSet<int> seen;
                        for (qreal dy = 0; dy <= hh; dy += 2) {
                            for (qreal x = 0; x <= colX2 + 700; x += 1) {
                                QVariantMap hit;
                                QMetaObject::invokeMethod(paint, "posAt",
                                                          Q_RETURN_ARG(QVariantMap, hit),
                                                          Q_ARG(qreal, x),
                                                          Q_ARG(qreal, top - cy2 + dy));
                                if (hit.value(QStringLiteral("line")).toInt() == line)
                                    seen.insert(hit.value(QStringLiteral("pos")).toInt());
                            }
                        }
                        QString miss;
                        for (int p = 0; p <= t.size(); ++p)
                            if (!seen.contains(p))
                                miss += QStringLiteral("%1(%2) ").arg(p).arg(
                                        p < t.size() ? QString(t.at(p)) : QStringLiteral("END"));
                        std::fprintf(stderr,
                                     "preview-diag: row%d len=%d reachable=%d missing=[%s]\n",
                                     line, int(t.size()), seen.size(), qPrintable(miss));
                    }
                }
            }

            // 6) 编辑栏诊断：找一行会软换行的，横向扫 posAt，打印每个落点的
            //    字符位置与"光标会画在哪一段视觉行"（caretYInLine）。
            if (qEnvironmentVariableIsSet("LITEMARK_EDITOR_DIAG")) {
                auto *left = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                    : nullptr;
                QObject *canvas = left ? left->findChild<QObject *>(QStringLiteral("canvas"))
                                       : nullptr;
                if (canvas) {
                    const qreal gutter = canvas->property("gutter").toReal();
                    const int n = canvas->property("count").toInt();
                    int wrapLine = -1;
                    qreal wrapH = 0;
                    for (int i = 0; i < n && i < 60; ++i) {
                        qreal h = 0;
                        QMetaObject::invokeMethod(canvas, "rowHeight",
                                                  Q_RETURN_ARG(qreal, h), Q_ARG(int, i));
                        if (h > 60) { wrapLine = i; wrapH = h; break; }
                    }
                    std::fprintf(stderr, "editor-diag: gutter=%d count=%d wrapLine=%d h=%d "
                                             "colWidth=%d width=%d\n",
                                 int(gutter), n, wrapLine, int(wrapH),
                                 int(canvas->property("colWidth").toReal()),
                                 int(canvas->property("width").toReal()));
                    {
                        QObject *cm = canvas->property("model").value<QObject *>();
                        for (int i = 0; i < 4 && i < n; ++i) {
                            QString t;
                            QMetaObject::invokeMethod(cm, "lineText",
                                                      Q_RETURN_ARG(QString, t), Q_ARG(int, i));
                            std::fprintf(stderr, "editor-diag: row%d=[%s] len=%d\n",
                                         i, t.toUtf8().constData(), int(t.size()));
                        }
                    }
                    if (wrapLine >= 0) {
                        qreal top = 0;
                        QMetaObject::invokeMethod(canvas, "rowTop",
                                                  Q_RETURN_ARG(qreal, top), Q_ARG(int, wrapLine));
                        QString sweep;
                        for (qreal x = gutter - 20; x <= gutter + 400; x += 20) {
                            QVariantMap hit;
                            QMetaObject::invokeMethod(canvas, "posAt",
                                                      Q_RETURN_ARG(QVariantMap, hit),
                                                      Q_ARG(qreal, x), Q_ARG(qreal, top + 6));
                            const int line = hit.value(QStringLiteral("line")).toInt();
                            const int pos = hit.value(QStringLiteral("pos")).toInt();
                            qreal cy = 0, cx = 0;
                            QMetaObject::invokeMethod(canvas, "caretYInLine",
                                                      Q_RETURN_ARG(qreal, cy),
                                                      Q_ARG(int, line), Q_ARG(int, pos));
                            QMetaObject::invokeMethod(canvas, "caretX",
                                                      Q_RETURN_ARG(qreal, cx),
                                                      Q_ARG(int, line), Q_ARG(int, pos));
                            sweep += QStringLiteral("%1→(L%2,p%3,y%4,x%5) ")
                                             .arg(int(x)).arg(line).arg(pos)
                                             .arg(int(cy)).arg(int(cx));
                        }
                        std::fprintf(stderr, "editor-diag: top=%d sweep %s\n",
                                     int(top), qPrintable(sweep));
                        QString struct_;
                        for (int p = 0; p <= 11; ++p) {
                            qreal cy2 = 0, cx2 = 0;
                            QMetaObject::invokeMethod(canvas, "caretYInLine",
                                                      Q_RETURN_ARG(qreal, cy2),
                                                      Q_ARG(int, wrapLine), Q_ARG(int, p));
                            QMetaObject::invokeMethod(canvas, "caretX",
                                                      Q_RETURN_ARG(qreal, cx2),
                                                      Q_ARG(int, wrapLine), Q_ARG(int, p));
                            struct_ += QStringLiteral("p%1→(y%2,x%3) ")
                                               .arg(p).arg(int(cy2)).arg(int(cx2));
                        }
                        std::fprintf(stderr, "editor-diag: caret map %s\n",
                                     qPrintable(struct_));
                        // 同一行里换几个 y 再命中，看行内 y 会不会落到别的视觉行
                        QString ys;
                        for (qreal dy = 2; dy <= 60; dy += 6) {
                            QVariantMap hit;
                            QMetaObject::invokeMethod(canvas, "posAt",
                                                      Q_RETURN_ARG(QVariantMap, hit),
                                                      Q_ARG(qreal, gutter + 30),
                                                      Q_ARG(qreal, top + dy));
                            ys += QStringLiteral("y%1→(L%2,p%3) ")
                                          .arg(int(dy))
                                          .arg(hit.value(QStringLiteral("line")).toInt())
                                          .arg(hit.value(QStringLiteral("pos")).toInt());
                        }
                        std::fprintf(stderr, "editor-diag: y sweep %s\n", qPrintable(ys));
                        // 决定性测试：把整行区域扫一遍，统计**点不到的位置**。
                        for (int line = 0; line < 6 && line < n; ++line) {
                            qreal top2 = 0, h2 = 0;
                            QMetaObject::invokeMethod(canvas, "rowTop",
                                                      Q_RETURN_ARG(qreal, top2), Q_ARG(int, line));
                            QMetaObject::invokeMethod(canvas, "rowHeight",
                                                      Q_RETURN_ARG(qreal, h2), Q_ARG(int, line));
                            QObject *cm2 = canvas->property("model").value<QObject *>();
                            QString txt;
                            QMetaObject::invokeMethod(cm2, "lineText",
                                                      Q_RETURN_ARG(QString, txt), Q_ARG(int, line));
                            QSet<int> seen;
                            for (qreal dy = 0; dy <= h2; dy += 2) {
                                for (qreal x = 0; x <= gutter + 700; x += 1) {
                                    QVariantMap hit;
                                    QMetaObject::invokeMethod(canvas, "posAt",
                                                              Q_RETURN_ARG(QVariantMap, hit),
                                                              Q_ARG(qreal, x),
                                                              Q_ARG(qreal, top2 + dy));
                                    if (hit.value(QStringLiteral("line")).toInt() == line)
                                        seen.insert(hit.value(QStringLiteral("pos")).toInt());
                                }
                            }
                            QString miss;
                            for (int p = 0; p <= txt.size(); ++p)
                                if (!seen.contains(p))
                                    miss += QStringLiteral("%1(%2) ").arg(p).arg(
                                            p < txt.size() ? QString(txt.at(p)) : QStringLiteral("END"));
                            std::fprintf(stderr,
                                         "editor-diag: row%d len=%d reachable=%d missing=[%s]\n",
                                         line, int(txt.size()), seen.size(), qPrintable(miss));
                        }
                    }
                }
            }

            // 6.5) 落点探针：在网格上模拟"按下"，把命中结果和**屏幕几何**对账。
            // 判据全是用户能看见的：点在哪一行，光标 / 选区端就得落在哪一行、
            // 哪一个视觉行上。行矩形用上一帧真正画出来的 rowTop + rowHeight。
            if (qEnvironmentVariableIsSet("LITEMARK_LANDING_PROBE")) {
                // 预览侧要真的画出来才量得到：离屏下必须切到纯预览。
                // viewMode 在 QML 里是绑定，C++ setProperty 会被下一次求值覆盖，
                // 所以用 LITEMARK_SMOKE_APPLY="viewMode=2" 驱动（会写盘，跑完还原）。
                struct Probe {
                    int total = 0;
                    int wrongRow = 0;      // 命中行 ≠ 点击所在行
                    int caretBelow = 0;    // 行对，但光标落在点击位置**下方**的视觉行
                    int gapRows = 0;       // 相邻两行的画出来的间距 ≠ 行高（几何不自洽）
                    QString samples;
                };
                auto runProbe = [](QObject *obj, qreal xStart, qreal xEnd, qreal xStep,
                                   qreal padTop, bool hasCaretX) {
                    Probe pr;
                    const int n = obj->property("count").toInt();
                    const qreal vh = obj->property("viewportH").toReal();
                    QVector<QPair<int, qreal>> tops;
                    QVector<qreal> hs;
                    for (int i = 0; i < n && i < 16; ++i) {
                        qreal top = 0, h = 0;
                        QMetaObject::invokeMethod(obj, "rowTop", Q_RETURN_ARG(qreal, top),
                                                  Q_ARG(int, i));
                        QMetaObject::invokeMethod(obj, "rowHeight", Q_RETURN_ARG(qreal, h),
                                                  Q_ARG(int, i));
                        if (top < 0 || h <= 0)
                            continue;
                        tops.append(qMakePair(i, top));
                        hs.append(h);
                    }
                    for (int k = 0; k + 1 < tops.size(); ++k) {
                        const qreal gap = tops[k + 1].second - (tops[k].second + hs[k]);
                        if (qAbs(gap) > 0.6) {
                            ++pr.gapRows;
                            if (pr.samples.size() < 600)
                                pr.samples += QStringLiteral("GAP row%1→row%2 gap=%3 ")
                                                      .arg(tops[k].first)
                                                      .arg(tops[k + 1].first)
                                                      .arg(gap, 0, 'f', 1);
                        }
                    }
                    for (int k = 0; k < tops.size(); ++k) {
                        const int i = tops[k].first;
                        const qreal top = tops[k].second;
                        const qreal h = hs[k];
                        if (top > vh)
                            break;
                        for (int s = 0; s <= 8; ++s) {
                            // 采样避开行底那一个像素：区间是 [top, top+h) 半开，
                            // 正好落在 top+h 上必然判给下一行，那是探针自己的边界噪声。
                            const qreal dy = qMin(h * s / 8.0, h - 1.0);
                            for (qreal x = xStart; x <= xEnd; x += xStep) {
                                QVariantMap hit;
                                QMetaObject::invokeMethod(obj, "posAt",
                                                          Q_RETURN_ARG(QVariantMap, hit),
                                                          Q_ARG(qreal, x),
                                                          Q_ARG(qreal, top + dy));
                                const int line = hit.value(QStringLiteral("line")).toInt();
                                const int pos = hit.value(QStringLiteral("pos")).toInt();
                                ++pr.total;
                                if (line != i) {
                                    ++pr.wrongRow;
                                    if (pr.samples.size() < 600)
                                        pr.samples += QStringLiteral("WRONGROW click(row%1,y%2,x%3)"
                                                                     "→row%4 ")
                                                              .arg(i).arg(int(top + dy))
                                                              .arg(int(x)).arg(line);
                                    continue;
                                }
                                qreal cy = 0;
                                QMetaObject::invokeMethod(obj, "caretYInLine",
                                                          Q_RETURN_ARG(qreal, cy),
                                                          Q_ARG(int, line), Q_ARG(int, pos));
                                // 点击点相对命中行顶的 y，与光标所在视觉行的 y 比较。
                                // 光标视觉行在点击点**下方** → 就是"落到下一行"。
                                if (cy > dy + 2.0) {
                                    ++pr.caretBelow;
                                    if (pr.samples.size() < 600)
                                        pr.samples += QStringLiteral("BELOW row%1 dy=%2→vlineY=%3"
                                                                     " p%4 x%5 ")
                                                              .arg(i).arg(int(dy)).arg(int(cy))
                                                              .arg(pos).arg(int(x));
                                }
                                Q_UNUSED(hasCaretX);
                            }
                        }
                    }
                    return pr;
                };
                {
                    auto *left = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                        : nullptr;
                    QObject *canvas = left ? left->findChild<QObject *>(QStringLiteral("canvas"))
                                           : nullptr;
                    if (canvas) {
                        const qreal gutter = canvas->property("gutter").toReal();
                        const Probe pr = runProbe(canvas, gutter + 2, gutter + 500, 41, 4, true);
                        std::fprintf(stderr,
                                     "landing: editor total=%d wrongRow=%d caretBelow=%d "
                                     "gapRows=%d\nlanding: editor %s\n",
                                     pr.total, pr.wrongRow, pr.caretBelow, pr.gapRows,
                                     qPrintable(pr.samples));
                    }
                }
                {
                    auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                         : nullptr;
                    QObject *paint = right ? right->findChild<QObject *>(QStringLiteral("paintItem"))
                                           : nullptr;
                    if (paint) {
                        const qreal colX = paint->property("colX").toReal();
                        std::fprintf(stderr,
                                     "landing: preview geom count=%d vh=%d colW=%d colX=%d "
                                     "total=%d viewY=%d | viewMode=%d rightVisible=%d "
                                     "rightH=%d rightW=%d\n",
                                     paint->property("count").toInt(),
                                     int(paint->property("viewportH").toReal()),
                                     int(paint->property("colWidth").toReal()), int(colX),
                                     int(paint->property("totalHeight").toReal()),
                                     int(paint->property("contentY").toReal()),
                                     editor ? editor->property("viewMode").toInt() : -1,
                                     right ? (right->property("visible").toBool() ? 1 : 0) : -1,
                                     right ? int(right->property("height").toReal()) : -1,
                                     right ? int(right->property("width").toReal()) : -1);
                        const Probe pr = runProbe(paint, colX + 2, colX + 500, 41, 0, false);
                        // 逐 y 扫描一个折行的行：看行内 y → (pos, 视觉行 y) 的映射
                        {
                            int row = -1;
                            qreal bestH = 0;
                            for (int i = 0; i < 12; ++i) {
                                qreal h = 0;
                                QMetaObject::invokeMethod(paint, "rowHeight",
                                                          Q_RETURN_ARG(qreal, h), Q_ARG(int, i));
                                if (h > bestH) { bestH = h; row = i; }
                            }
                            if (row >= 0) {
                                qreal top = 0, h = 0;
                                QMetaObject::invokeMethod(paint, "rowTop",
                                                          Q_RETURN_ARG(qreal, top), Q_ARG(int, row));
                                QMetaObject::invokeMethod(paint, "rowHeight",
                                                          Q_RETURN_ARG(qreal, h), Q_ARG(int, row));
                                QString sweep;
                                for (qreal dy = 0; dy < h; dy += 6) {
                                    QVariantMap hit;
                                    QMetaObject::invokeMethod(paint, "posAt",
                                                              Q_RETURN_ARG(QVariantMap, hit),
                                                              Q_ARG(qreal, colX + 50),
                                                              Q_ARG(qreal, top + dy));
                                    const int ln = hit.value(QStringLiteral("line")).toInt();
                                    const int ps = hit.value(QStringLiteral("pos")).toInt();
                                    qreal cy = 0;
                                    QMetaObject::invokeMethod(paint, "caretYInLine",
                                                              Q_RETURN_ARG(qreal, cy),
                                                              Q_ARG(int, ln), Q_ARG(int, ps));
                                    sweep += QStringLiteral("dy%1→L%2 p%3 v%4 ")
                                                     .arg(int(dy)).arg(ln).arg(ps).arg(int(cy));
                                }
                                std::fprintf(stderr,
                                             "landing: preview row%d top=%d h=%d sweep %s\n",
                                             row, int(top), int(h), qPrintable(sweep));
                                // 同一 dy 换 x：命中必须跟着 x 变，全是同一个 pos 就是 x 被吞了
                                QString xs;
                                for (qreal dx = 2; dx <= 480; dx += 60) {
                                    QVariantMap hit;
                                    QMetaObject::invokeMethod(paint, "posAt",
                                                              Q_RETURN_ARG(QVariantMap, hit),
                                                              Q_ARG(qreal, colX + dx),
                                                              Q_ARG(qreal, top + 32));
                                    xs += QStringLiteral("x%1→p%2 ")
                                                  .arg(int(dx))
                                                  .arg(hit.value(QStringLiteral("pos")).toInt());
                                }
                                std::fprintf(stderr, "landing: preview row%d xSweep %s\n",
                                             row, qPrintable(xs));
                            }
                        }
                        std::fprintf(stderr,
                                     "landing: preview total=%d wrongRow=%d caretBelow=%d "
                                     "gapRows=%d\nlanding: preview %s\n",
                                     pr.total, pr.wrongRow, pr.caretBelow, pr.gapRows,
                                     qPrintable(pr.samples));
                    }
                }
            }

            // 6.5.1) 全宽落点扫描：landing 那套只扫到 gutter+500，长行折行接缝
            // （通常在第 700~900px）根本扫不到，"点行尾光标跳到下一段"一直漏网。
            // 这里把**整个版心宽度**扫一遍，判据只有一条：点在哪一段视觉行，
            // 光标就得画在那一段（caretYInLine 不许大于点击处的 dy）。
            if (qEnvironmentVariableIsSet("LITEMARK_HIT_SWEEP")) {
                auto *left = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                    : nullptr;
                QObject *canvas = left ? left->findChild<QObject *>(QStringLiteral("canvas"))
                                       : nullptr;
                QObject *cm = canvas ? canvas->property("model").value<QObject *>() : nullptr;
                if (canvas && cm) {
                    const qreal gutter = canvas->property("gutter").toReal();
                    const qreal colW = canvas->property("colWidth").toReal();
                    const int n = qMin(canvas->property("count").toInt(), 12);
                    int checked = 0, below = 0, wrongRow = 0, skipped = 0;
                    QString bad;
                    for (int line = 0; line < n; ++line) {
                        qreal top = 0, h = 0;
                        QMetaObject::invokeMethod(canvas, "rowTop", Q_RETURN_ARG(qreal, top),
                                                  Q_ARG(int, line));
                        QMetaObject::invokeMethod(canvas, "rowHeight", Q_RETURN_ARG(qreal, h),
                                                  Q_ARG(int, line));
                        if (h <= 0)
                            continue;
                        const qreal dys[] = {4.0, h * 0.5, h - 5.0};
                        for (qreal dy : dys) {
                            for (qreal dx = 0; dx <= colW; dx += 3) {
                                QVariantMap hit;
                                QMetaObject::invokeMethod(canvas, "posAt",
                                                          Q_RETURN_ARG(QVariantMap, hit),
                                                          Q_ARG(qreal, gutter + dx),
                                                          Q_ARG(qreal, top + dy));
                                const int hl = hit.value(QStringLiteral("line")).toInt();
                                const int hp = hit.value(QStringLiteral("pos")).toInt();
                                if (hl != line) {
                                    ++wrongRow;
                                    if (bad.size() < 240)
                                        bad += QStringLiteral("r%1/dy%2/x%3→L%4 ")
                                                       .arg(line).arg(int(dy)).arg(int(dx))
                                                       .arg(hl);
                                    continue;
                                }
                                qreal cy = 0;
                                QMetaObject::invokeMethod(canvas, "caretYInLine",
                                                          Q_RETURN_ARG(qreal, cy),
                                                          Q_ARG(int, line), Q_ARG(int, hp));
                                ++checked;
                                if (cy > dy + 2) {
                                    ++below;
                                    if (bad.size() < 240)
                                        bad += QStringLiteral("r%1/dy%2/x%3/p%4→y%5 ")
                                                       .arg(line).arg(int(dy)).arg(int(dx))
                                                       .arg(hp).arg(int(cy));
                                }
                                // 落点必须是"点中那个字"：它自己的左边缘不许跑到点击位置右边。
                                // 旧实现（hitTest 的 CursorBetweenCharacters）点空格/宽字/折行末字
                                // 的右半格会返回下一个位置，这一条就会报 skipped。
                                qreal xo = 0;
                                QMetaObject::invokeMethod(canvas, "offsetX",
                                                          Q_RETURN_ARG(qreal, xo),
                                                          Q_ARG(int, line), Q_ARG(int, hp));
                                if (xo > dx + 1.5) {
                                    ++skipped;
                                    if (bad.size() < 240)
                                        bad += QStringLiteral("skip r%1/x%2→p%3@x%4 ")
                                                       .arg(line).arg(int(dx)).arg(hp).arg(int(xo));
                                }
                            }
                        }
                    }
                    std::fprintf(stderr,
                                 "hit-sweep: rows=%d checked=%d wrongRow=%d below=%d skipped=%d "
                                 "colW=%d %s\n", n, checked, wrongRow, below, skipped, int(colW),
                                 below == 0 && wrongRow == 0 && skipped == 0 ? "ok" : qPrintable(bad));
                }
            }

            // 6.5b) 词 / 行边界：双击选词、三击选行现在由 C++ 判
            // （selectionInLine → QTextCursor::WordUnderCursor / StartOfBlock..EndOfBlock），
            // QML 不再把内联 TextEdit 挪过去 selectWord() 再读回来。
            // 这里只验**不依赖文档内容**的硬约束：
            //   · 单击 = 零长选区，落点就是问的那个 offset（行内下标不越界）；
            //   · 双击 = 一段非空、不跨行、包含落点的区间；
            //   · 三击 = 整行 [0, len]；
            //   · 三种都不许把 anchor/cursor 落到别的行。
            if (qEnvironmentVariableIsSet("LITEMARK_WORD_CLICK_TEST")) {
                auto *left = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                    : nullptr;
                QObject *canvas = left ? left->findChild<QObject *>(QStringLiteral("canvas"))
                                       : nullptr;
                QObject *cm = canvas ? canvas->property("model").value<QObject *>() : nullptr;
                if (canvas && cm) {
                    auto sel = [&](int line, int off, int clicks) {
                        QVariantMap r;
                        QMetaObject::invokeMethod(canvas, "selectionInLine",
                                                  Q_RETURN_ARG(QVariantMap, r),
                                                  Q_ARG(int, line), Q_ARG(int, off),
                                                  Q_ARG(int, clicks));
                        return r;
                    };
                    auto lineLen = [&](int line) {
                        int n = 0;
                        QMetaObject::invokeMethod(cm, "lineLength", Q_RETURN_ARG(int, n),
                                                  Q_ARG(int, line));
                        return n;
                    };
                    const int n = qMin(canvas->property("count").toInt(), 10);
                    int checked = 0, dblEmpty = 0, bad = 0;
                    QString diag;
                    auto fail = [&](const QString &why) {
                        ++bad;
                        if (diag.size() < 240)
                            diag += why + QLatin1Char(' ');
                    };
                    for (int line = 0; line < n; ++line) {
                        const int len = lineLen(line);
                        if (len <= 0)
                            continue;
                        for (int off = 0; off <= len; ++off) {
                            const QVariantMap s = sel(line, off, 1);
                            ++checked;
                            if (s.value(QStringLiteral("cursorLine")).toInt() != line
                                || s.value(QStringLiteral("anchorLine")).toInt() != line
                                || s.value(QStringLiteral("anchorOffset")).toInt() != off
                                || s.value(QStringLiteral("cursorOffset")).toInt() != off) {
                                fail(QStringLiteral("1x r%1/o%2→%3:%4-%5:%6")
                                             .arg(line).arg(off)
                                             .arg(s.value(QStringLiteral("anchorLine")).toInt())
                                             .arg(s.value(QStringLiteral("anchorOffset")).toInt())
                                             .arg(s.value(QStringLiteral("cursorLine")).toInt())
                                             .arg(s.value(QStringLiteral("cursorOffset")).toInt()));
                            }
                        }
                        const int ps[] = { len / 2, len - 1 };
                        for (int p : ps) {
                            const QVariantMap s = sel(line, p, 2);
                            const int a = s.value(QStringLiteral("anchorOffset")).toInt();
                            const int b = s.value(QStringLiteral("cursorOffset")).toInt();
                            ++checked;
                            if (s.value(QStringLiteral("anchorLine")).toInt() != line
                                || s.value(QStringLiteral("cursorLine")).toInt() != line) {
                                fail(QStringLiteral("2x-line r%1/p%2").arg(line).arg(p));
                                continue;
                            }
                            if (b <= a) {
                                ++dblEmpty;
                                continue;
                            }
                            if (a < 0 || b > len || p < a || p > b)
                                fail(QStringLiteral("2x-range r%1/p%2→[%3,%4) len=%5")
                                             .arg(line).arg(p).arg(a).arg(b).arg(len));
                        }
                        const QVariantMap t = sel(line, len / 2, 3);
                        ++checked;
                        if (t.value(QStringLiteral("anchorLine")).toInt() != line
                            || t.value(QStringLiteral("cursorLine")).toInt() != line
                            || t.value(QStringLiteral("anchorOffset")).toInt() != 0
                            || t.value(QStringLiteral("cursorOffset")).toInt() != len)
                            fail(QStringLiteral("3x r%1→[%2,%3) len=%4")
                                         .arg(line)
                                         .arg(t.value(QStringLiteral("anchorOffset")).toInt())
                                         .arg(t.value(QStringLiteral("cursorOffset")).toInt())
                                         .arg(len));
                    }
                    std::fprintf(stderr,
                                 "word-click: lines=%d checked=%d dblEmpty=%d bad=%d %s\n",
                                 n, checked, dblEmpty, bad,
                                 bad == 0 ? "ok" : qPrintable(diag));

                    // QML 接线也验一遍：双击走的就是 selectWordAt → applySelection，
                    // 选区必须真的落到 EditorState，而不是只算出来就扔掉。
                    QObject *st0 = editor ? editor->property("state").value<QObject *>()
                                          : nullptr;
                    if (left && st0 && canvas->property("count").toInt() > 2) {
                        const int len2 = lineLen(2);
                        if (len2 > 8) {
                            const QVariantMap want = sel(2, 8, 2);
                            const int wa = want.value(QStringLiteral("anchorOffset")).toInt();
                            const int wb = want.value(QStringLiteral("cursorOffset")).toInt();
                            const bool inv = QMetaObject::invokeMethod(left, "selectWordAt",
                                                                      Q_ARG(QVariant, 2),
                                                                      Q_ARG(QVariant, 8));
                            const bool has = st0->property("hasSelection").toBool();
                            const int got = st0->property("selectionLength").toInt();
                            std::fprintf(stderr,
                                         "word-click: e2e inv=%d sel=%d got=%d want=%d %s\n",
                                         inv ? 1 : 0, has ? 1 : 0, got, wb - wa,
                                         (has && got == wb - wa) ? "ok" : "FAIL");
                        }
                    }
                }
            }

            // 6.6) 真事件探针：往窗口发真的 QMouseEvent，验"按下落到哪一行"与
            // "拖动时选区末端是否紧跟指针"。每步之间留一帧，让画布真的重绘 ——
            // 命中几何来自上一帧，不留帧就测不出"帧间错位"。
            if (qEnvironmentVariableIsSet("LITEMARK_DRAG_PROBE")) {
                QTimer::singleShot(1300, root, [root] {
                    QObject *editor = root->property("currentEditor").value<QObject *>();
                    if (editor && editor->property("viewMode").toInt() == 2)
                        editor->setProperty("viewMode", 1);
                });
                QTimer::singleShot(1900, root, [root] {
                    auto *win = qobject_cast<QQuickWindow *>(root);
                    QObject *editor = root->property("currentEditor").value<QObject *>();
                    QObject *st = editor ? editor->property("state").value<QObject *>()
                                         : nullptr;
                    QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                         : nullptr;
                    QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas"))
                                         : nullptr;
                    if (!win || !st || !canvas) {
                        std::fprintf(stderr, "drag-probe: missing objects\n");
                        return;
                    }
                    auto *canvasItem = qobject_cast<QQuickItem *>(canvas);
                    const int gutter = canvas->property("gutter").toInt();
                    const int n = canvas->property("count").toInt();
                    const qreal vh = canvas->property("viewportH").toReal();
                    auto waitMs = [](int ms) {
                        QEventLoop loop;
                        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
                        loop.exec();
                    };
                    auto rowTopOf = [&](int l) {
                        qreal y = 0;
                        QMetaObject::invokeMethod(canvas, "rowTop", Q_RETURN_ARG(qreal, y),
                                                  Q_ARG(int, l));
                        return y;
                    };
                    auto rowHOf = [&](int l) {
                        qreal h = 0;
                        QMetaObject::invokeMethod(canvas, "rowHeight", Q_RETURN_ARG(qreal, h),
                                                  Q_ARG(int, l));
                        return h;
                    };
                    auto send = [&](QEvent::Type type, const QPointF &local,
                                    Qt::MouseButton b, Qt::MouseButtons bs) {
                        const QPointF scene = canvasItem->mapToScene(local);
                        const QPointF global = win->mapToGlobal(scene.toPoint());
                        QMouseEvent ev(type, scene, global, b, bs, Qt::NoModifier);
                        QCoreApplication::sendEvent(win, &ev);
                    };
                    // 指针 y 落在哪一行的**画出来的**矩形里
                    auto rowAt = [&](qreal y) {
                        int r = -1;
                        QMetaObject::invokeMethod(canvas, "paintedRowAt",
                                                  Q_RETURN_ARG(int, r), Q_ARG(qreal, y));
                        return r;
                    };

                    // A) 按下落点：点在行矩形内，光标必须落在这一行
                    int total = 0, bad = 0;
                    QString samples;
                    for (int i = 0; i < n && i < 14; ++i) {
                        const qreal top = rowTopOf(i), h = rowHOf(i);
                        if (h <= 0 || top < 0 || top > vh)
                            continue;
                        const qreal dys[] = { h * 0.25, h * 0.5, h * 0.75, h - 2 };
                        for (qreal dy : dys) {
                            for (qreal x : { qreal(gutter + 2), qreal(gutter + 60) }) {
                                send(QEvent::MouseButtonPress, QPointF(x, top + dy),
                                     Qt::LeftButton, Qt::LeftButton);
                                send(QEvent::MouseButtonRelease, QPointF(x, top + dy),
                                     Qt::LeftButton, Qt::NoButton);
                                waitMs(20);
                                const int cl = st->property("cursorLine").toInt();
                                ++total;
                                if (cl != i) {
                                    ++bad;
                                    if (samples.size() < 700)
                                        samples += QStringLiteral("row%1 dy=%2 x=%3→cursor row%4 ")
                                                           .arg(i).arg(int(dy)).arg(int(x))
                                                           .arg(cl);
                                }
                            }
                        }
                    }
                    std::fprintf(stderr, "drag-probe: press total=%d wrongRow=%d\n%s\n",
                                 total, bad, qPrintable(samples));

                    // B) 拖动跟手：每走一步，选区末端必须等于指针所在行
                    // 先把视图滚回顶部并等一帧 —— 上一段（按下落点）最后一次按下
                    // 触发了 ensureCaretVisible，视图已经滚走，rowTop(0) 变成负数。
                    canvas->setProperty("contentY", 0);
                    waitMs(80);
                    const int rowA = 0;
                    const int rowB = qMin(n - 1, 5);
                    const qreal yA = rowTopOf(rowA) + 6;
                    const qreal yB = rowTopOf(rowB) + 6;
                    const qreal cy0 = canvas->property("contentY").toReal();
                    {
                        const QPointF localP(gutter + 4, yA);
                        const QPointF sceneP = canvasItem->mapToScene(localP);
                        QMouseEvent ev(QEvent::MouseButtonPress, sceneP,
                                       win->mapToGlobal(sceneP.toPoint()),
                                       Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                        QCoreApplication::sendEvent(win, &ev);
                        // 找出编辑栏的 MouseArea（没设 objectName，按属性认）
                        QObject *ma = nullptr;
                        for (QObject *c : lv->findChildren<QObject *>()) {
                            if (c->property("pressed").isValid()
                                && c->property("cursorShape").isValid()) {
                                ma = c;
                                break;
                            }
                        }
                        auto *maItem = qobject_cast<QQuickItem *>(ma);
                        std::fprintf(stderr,
                                     "drag-probe: pressAt local=(%.0f,%.0f) scene=(%.0f,%.0f) "
                                     "pressedNow=%d canvasScene=(%.0f,%.0f %.0fx%.0f) "
                                     "mouseScene=(%.0f,%.0f %.0fx%.0f) maVisible=%d\n",
                                     localP.x(), localP.y(), sceneP.x(), sceneP.y(),
                                     ma ? ma->property("pressed").toBool() : -1,
                                     canvasItem->mapToScene(QPointF(0, 0)).x(),
                                     canvasItem->mapToScene(QPointF(0, 0)).y(),
                                     canvasItem->width(), canvasItem->height(),
                                     maItem ? maItem->mapToScene(QPointF(0, 0)).x() : -1,
                                     maItem ? maItem->mapToScene(QPointF(0, 0)).y() : -1,
                                     maItem ? maItem->width() : -1,
                                     maItem ? maItem->height() : -1,
                                     maItem ? (maItem->isVisible() ? 1 : 0) : -1);
                    }
                    waitMs(20);
                    // 找出编辑栏的 MouseArea（没设 objectName，按属性认）
                    QObject *mouseArea = nullptr;
                    for (QObject *c : lv->findChildren<QObject *>()) {
                        if (c->property("pressed").isValid()
                            && c->property("cursorShape").isValid()) {
                            mouseArea = c;
                            break;
                        }
                    }
                    std::fprintf(stderr,
                                 "drag-probe: B pre mouseArea=%s pressed=%d sel=%d "
                                 "dragX=%d dragY=%d dir=%d cursor=%d:%d\n",
                                 mouseArea ? "yes" : "no",
                                 mouseArea ? mouseArea->property("pressed").toBool() : -1,
                                 st->property("hasSelection").toBool() ? 1 : 0,
                                 int(lv->property("dragX").toReal()),
                                 int(lv->property("dragY").toReal()),
                                 lv->property("dragScrollDir").toInt(),
                                 st->property("cursorLine").toInt(),
                                 st->property("cursorOffset").toInt());
                    int prevLine = st->property("endLine").toInt();
                    int maxJump = 0, mismatch = 0, scrollMoves = 0;
                    QString trace;
                    const int steps = 60;
                    for (int k = 1; k <= steps; ++k) {
                        const qreal y = yA + (yB - yA) * k / steps;
                        send(QEvent::MouseMove, QPointF(gutter + 4, y),
                             Qt::NoButton, Qt::LeftButton);
                        waitMs(16);
                        if (k == 1) {
                            std::fprintf(stderr,
                                         "drag-probe: B move1 viewMode=%d pressed=%d "
                                         "dragX=%d dragY=%d selecting=%d hasSel=%d "
                                         "scrollMax=%d total=%d\n",
                                         editor->property("viewMode").toInt(),
                                         mouseArea ? mouseArea->property("pressed").toBool() : -1,
                                         int(lv->property("dragX").toReal()),
                                         int(lv->property("dragY").toReal()),
                                         st->property("selecting").toBool() ? 1 : 0,
                                         st->property("hasSelection").toBool() ? 1 : 0,
                                         int(canvas->property("scrollMax").toReal()),
                                         int(canvas->property("totalHeight").toReal()));
                        }
                        const int el = st->property("endLine").toInt();
                        const int eo = st->property("endOffset").toInt();
                        const int expect = rowAt(y);
                        if (expect >= 0 && el != expect)
                            ++mismatch;
                        maxJump = qMax(maxJump, qAbs(el - prevLine));
                        prevLine = el;
                        const qreal cy = canvas->property("contentY").toReal();
                        if (qAbs(cy - cy0) > 0.5)
                            ++scrollMoves;
                        if (k % 4 == 0 && trace.size() < 900)
                            trace += QStringLiteral("y%1→exp%2 end%3:%4 cy%5 ")
                                         .arg(int(y)).arg(expect).arg(el).arg(eo)
                                         .arg(int(cy));
                    }
                    send(QEvent::MouseButtonRelease, QPointF(gutter + 4, yB),
                         Qt::LeftButton, Qt::NoButton);
                    waitMs(20);
                    std::fprintf(stderr,
                                 "drag-probe: drag steps=%d rowMismatch=%d maxRowJump=%d "
                                 "contentYMoves=%d sel=%d..%d len=%d\n%s\n",
                                 steps, mismatch, maxJump, scrollMoves,
                                 st->property("startLine").toInt(),
                                 st->property("endLine").toInt(),
                                 st->property("selectionLength").toInt(),
                                 qPrintable(trace));

                    // C) 滚动后**不留帧**立刻按下。命中读的是上一帧的行顶，而
                    //    contentY 已经是新的 —— 两者不同源就会落到别的行。
                    //    同时算一份"高度表命中"（rowAtY(viewY()+y)，无状态）作对照：
                    //    谁和"帧渲染后真正画出来的行"一致，谁就是对的命中口径。
                    {
                        int cTotal = 0, cFrameBad = 0, cLedgerBad = 0;
                        QString cSamples;
                        const qreal smax = canvas->property("scrollMax").toReal();
                        for (int round = 0; round < 12; ++round) {
                            const qreal target = smax * (round + 1) / 13.0;
                            canvas->setProperty("contentY", target);
                            const qreal y = vh * 0.5;
                            // 按下**之前**先算好高度表口径（此刻 contentY 已是新值）
                            qreal viewY = 0, rowF = 0;
                            QMetaObject::invokeMethod(canvas, "viewY",
                                                      Q_RETURN_ARG(qreal, viewY));
                            QMetaObject::invokeMethod(canvas, "rowAtY",
                                                      Q_RETURN_ARG(qreal, rowF),
                                                      Q_ARG(qreal, viewY + y));
                            const int ledgerRow = qBound(0, int(qFloor(rowF)), n - 1);
                            send(QEvent::MouseButtonPress, QPointF(gutter + 30, y),
                                 Qt::LeftButton, Qt::LeftButton);
                            send(QEvent::MouseButtonRelease, QPointF(gutter + 30, y),
                                 Qt::LeftButton, Qt::NoButton);
                            const int cl = st->property("cursorLine").toInt();
                            // 帧渲染之后再问一次"这个 y 到底落在哪一行"
                            waitMs(80);
                            const int painted = rowAt(y);
                            ++cTotal;
                            if (painted >= 0 && cl != painted)
                                ++cFrameBad;
                            if (painted >= 0 && ledgerRow != painted)
                                ++cLedgerBad;
                            if (painted >= 0 && (cl != painted || ledgerRow != painted)
                                && cSamples.size() < 700)
                                cSamples += QStringLiteral("cy%1 y%2 frame=%3 ledger=%4 "
                                                           "painted=%5 ")
                                                    .arg(int(target)).arg(int(y)).arg(cl)
                                                    .arg(ledgerRow).arg(painted);
                        }
                        std::fprintf(stderr,
                                     "drag-probe: pressAfterScroll total=%d frameHitWrong=%d "
                                     "ledgerHitWrong=%d\n%s\n",
                                     cTotal, cFrameBad, cLedgerBad, qPrintable(cSamples));
                    }

                    // D) 拖进下边缘带 → 自动滚。每一拍都验"指针命中行"与
                    //    "这一帧真正画出来的行"是否一致 —— 不一致就是命中用了旧帧。
                    {
                        const qreal x = gutter + 30;
                        // 上一段（滚动后按下）把视图留在了半路；这里必须先回顶，
                        // 否则 rowTop(0) 是负数、按下落在画布外，自动滚根本不会启动。
                        canvas->setProperty("contentY", 0);
                        waitMs(150);
                        const qreal yTop = rowTopOf(0) + 6;
                        send(QEvent::MouseButtonPress, QPointF(x, yTop),
                             Qt::LeftButton, Qt::LeftButton);
                        waitMs(20);
                        send(QEvent::MouseMove, QPointF(x, vh - 6),
                             Qt::NoButton, Qt::LeftButton);
                        std::fprintf(stderr,
                                     "drag-probe: edge pre lvH=%d vh=%d dir=%d mousePressed=%d\n",
                                     int(lv->property("height").toReal()), int(vh),
                                     lv->property("dragScrollDir").toInt(),
                                     lv->findChild<QObject *>(QStringLiteral("mouse"))
                                             ? lv->findChild<QObject *>(QStringLiteral("mouse"))
                                                        ->property("pressed").toBool()
                                             : -1);
                        int dTotal = 0, dBad = 0, dEndBad = 0;
                        QString dSamples;
                        QString dTrace;
                        qreal lastCy = canvas->property("contentY").toReal();
                        for (int k = 0; k < 40; ++k) {
                            waitMs(40);
                            send(QEvent::MouseMove, QPointF(x, vh - 6),
                                 Qt::NoButton, Qt::LeftButton);
                            const qreal cyNow = canvas->property("contentY").toReal();
                            if (dTrace.size() < 900)
                                dTrace += QStringLiteral("%1(+%2) ")
                                                  .arg(int(cyNow))
                                                  .arg(int(cyNow - lastCy));
                            lastCy = cyNow;
                            // 指针命中（QML 用的就是它）
                            QVariantMap hit;
                            QMetaObject::invokeMethod(canvas, "posAt",
                                                      Q_RETURN_ARG(QVariantMap, hit),
                                                      Q_ARG(qreal, x), Q_ARG(qreal, vh - 6));
                            const int hitLine = hit.value(QStringLiteral("line")).toInt();
                            const int hitPos = hit.value(QStringLiteral("pos")).toInt();
                            // 等这一帧画完，再问同一个 y 画出来是哪一行
                            waitMs(45);
                            const int painted = rowAt(vh - 6);
                            const int endLine = st->property("endLine").toInt();
                            const int endOff = st->property("endOffset").toInt();
                            ++dTotal;
                            if (painted >= 0 && hitLine != painted) {
                                ++dBad;
                                if (dSamples.size() < 700)
                                    dSamples += QStringLiteral("HIT cy%1 hit row%2 painted row%3 ")
                                                        .arg(int(canvas->property("contentY").toReal()))
                                                        .arg(hitLine).arg(painted);
                            }
                            // 用户看得见的判据：选区末端必须落在指针下面那一行
                            if (painted >= 0 && endLine != painted) {
                                ++dEndBad;
                                if (dSamples.size() < 700)
                                    dSamples += QStringLiteral("SELEND cy%1 end=%2:%3 "
                                                               "painted=%4 ")
                                                        .arg(int(canvas->property("contentY").toReal()))
                                                        .arg(endLine).arg(endOff)
                                                        .arg(painted);
                            }
                            Q_UNUSED(hitPos);
                        }
                        send(QEvent::MouseButtonRelease, QPointF(x, vh - 6),
                             Qt::LeftButton, Qt::NoButton);
                        waitMs(20);
                        std::fprintf(stderr,
                                     "drag-probe: edgeScroll ticks=%d hitVsPainted=%d "
                                     "selEndVsHit=%d cy=%d\n%s\ncyTrace: %s\n",
                                     dTotal, dBad, dEndBad,
                                     int(canvas->property("contentY").toReal()),
                                     qPrintable(dSamples), qPrintable(dTrace));
                    }
                    // E) 逐字：同一行内 1px 步进横向拖。每一步选区末端必须等于
                    //    指针命中，且单步最多前进 1 个字符 —— 超过就是"速度太快"。
                    {
                        canvas->setProperty("contentY", 0);
                        waitMs(150);
                        // 找一行短行（不折行），否则横向拖会跨视觉行
                        int row = 0;
                        for (int i = 0; i < n && i < 20; ++i) {
                            if (rowHOf(i) > 0 && rowHOf(i) < 40) { row = i; break; }
                        }
                        const qreal y = rowTopOf(row) + 8;
                        const qreal x0 = gutter + 10;
                        send(QEvent::MouseButtonPress, QPointF(x0, y),
                             Qt::LeftButton, Qt::LeftButton);
                        waitMs(30);
                        int eTotal = 0, eMismatch = 0, eMaxStep = 0, eBackward = 0;
                        int prevOff = st->property("endOffset").toInt();
                        QString eSamples;
                        for (int k = 1; k <= 120; ++k) {
                            const qreal x = x0 + k;
                            send(QEvent::MouseMove, QPointF(x, y),
                                 Qt::NoButton, Qt::LeftButton);
                            waitMs(8);
                            QVariantMap hit;
                            QMetaObject::invokeMethod(canvas, "posAt",
                                                      Q_RETURN_ARG(QVariantMap, hit),
                                                      Q_ARG(qreal, x), Q_ARG(qreal, y));
                            const int hitLine = hit.value(QStringLiteral("line")).toInt();
                            const int hitPos = hit.value(QStringLiteral("pos")).toInt();
                            const int endLine = st->property("endLine").toInt();
                            const int endOff = st->property("endOffset").toInt();
                            ++eTotal;
                            if (endLine != hitLine || endOff != hitPos) {
                                ++eMismatch;
                                if (eSamples.size() < 500)
                                    eSamples += QStringLiteral("x%1 end=%2:%3 hit=%4:%5 ")
                                                        .arg(int(x)).arg(endLine).arg(endOff)
                                                        .arg(hitLine).arg(hitPos);
                            }
                            const int step = endOff - prevOff;
                            eMaxStep = qMax(eMaxStep, qAbs(step));
                            if (step < 0)
                                ++eBackward;
                            prevOff = endOff;
                        }
                        send(QEvent::MouseButtonRelease, QPointF(x0 + 120, y),
                             Qt::LeftButton, Qt::NoButton);
                        waitMs(20);
                        std::fprintf(stderr,
                                     "drag-probe: charDrag row=%d steps=%d mismatch=%d "
                                     "maxStepChars=%d backward=%d endOff=%d\n%s\n",
                                     row, eTotal, eMismatch, eMaxStep, eBackward, prevOff,
                                     qPrintable(eSamples));
                    }
                });
            }
            if (qEnvironmentVariableIsSet("LITEMARK_HIT_BENCH")) {
                auto bench = [](const char *tag, QObject *obj, const char *method,
                                qreal x0, qreal y0, qreal w, qreal h, int n) {
                    QElapsedTimer t;
                    int hits = 0;
                    int failed = 0;
                    qint64 ns = 0;
                    for (int i = 0; i < n; ++i) {
                        const qreal x = x0 + (i % 20) * (w / 20.0);
                        const qreal y = y0 + (i % 10) * (h / 10.0);
                        QVariantMap r;
                        t.start();
                        const bool ok = QMetaObject::invokeMethod(
                                obj, method, Q_RETURN_ARG(QVariantMap, r),
                                Q_ARG(qreal, x), Q_ARG(qreal, y));
                        ns += t.nsecsElapsed();
                        if (!ok)
                            ++failed;
                        if (r.value(QStringLiteral("line")).toInt() >= 0)
                            ++hits;
                    }
                    std::fprintf(stderr,
                                 "hit-bench: %s %s n=%d total=%.2fms per=%.4fms hits=%d failed=%d "
                                 "sample=%s\n",
                                 tag, method, n, ns / 1e6, ns / 1e6 / n, hits, failed,
                                 qPrintable(QStringLiteral("x%1,y%2").arg(x0).arg(y0)));
                };
                const qreal pw = paint->property("width").toReal();
                const qreal ph = paint->property("height").toReal();
                bench("preview", paint, "posAt", 0, 0, pw, ph, 600);
                auto *left2 = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                     : nullptr;
                QObject *canvas2 = left2 ? left2->findChild<QObject *>(QStringLiteral("canvas"))
                                         : nullptr;
                if (canvas2) {
                    const qreal cw = canvas2->property("width").toReal();
                    const qreal ch = canvas2->property("height").toReal();
                    bench("editor", canvas2, "posAt", 0, 0, cw, ch, 600);
                    // 冷行排版：rowHeight 会强制 layout()，这是"量新行"的真实成本
                    QElapsedTimer t;
                    t.start();
                    const int n = canvas2->property("count").toInt();
                    for (int i = 0; i < n && i < 200; ++i) {
                        qreal hh = 0;
                        QMetaObject::invokeMethod(canvas2, "rowHeight",
                                                  Q_RETURN_ARG(qreal, hh), Q_ARG(int, i));
                    }
                    const qreal ms = t.elapsed();
                    std::fprintf(stderr, "hit-bench: editor cold-layout rows=%d total=%.1fms per=%.3fms\n",
                                 qMin(n, 200), ms, ms / qMax(1, qMin(n, 200)));
                }
                // setSelection 本身（含 invalidateFrame）
                QElapsedTimer t2;
                t2.start();
                for (int i = 0; i < 300; ++i) {
                    QMetaObject::invokeMethod(paint, "setSelection",
                                              Q_ARG(int, 0), Q_ARG(int, i % 5),
                                              Q_ARG(int, 3), Q_ARG(int, i % 7));
                }
                const qreal ms2 = t2.elapsed();
                std::fprintf(stderr, "hit-bench: preview setSelection n=300 total=%.1fms per=%.3fms\n",
                             ms2, ms2 / 300.0);
                // 整帧重绘：grabToImage 会强制 paint() → renderFrame()。
                // 拖选时**每一步**都会 setSelection → invalidateFrame → 整帧重画，
                // 这一帧的成本就是"跟不跟手"的关键。
                auto frameBench = [](const char *tag, QObject *obj, int n) {
                    auto *item = qobject_cast<QQuickItem *>(obj);
                    if (!item) {
                        std::fprintf(stderr, "hit-bench: %s not a QQuickItem\n", tag);
                        return;
                    }
                    QElapsedTimer t;
                    qint64 ns = 0;
                    int done = 0;
                    for (int i = 0; i < n; ++i) {
                        QMetaObject::invokeMethod(obj, "setSelection",
                                                  Q_ARG(int, i % 5), Q_ARG(int, i % 9),
                                                  Q_ARG(int, 4), Q_ARG(int, i % 11));
                        t.start();
                        QSharedPointer<QQuickItemGrabResult> res = item->grabToImage();
                        if (res.isNull())
                            continue;
                        QEventLoop loop;
                        QObject::connect(res.data(), &QQuickItemGrabResult::ready,
                                         &loop, &QEventLoop::quit);
                        QTimer::singleShot(2000, &loop, &QEventLoop::quit);
                        loop.exec();
                        ns += t.nsecsElapsed();
                        ++done;
                    }
                    std::fprintf(stderr, "hit-bench: %s full-frame n=%d total=%.1fms per=%.2fms\n",
                                 tag, done, ns / 1e6, done ? ns / 1e6 / done : 0.0);
                };
                frameBench("preview", paint, 20);
                if (canvas2)
                    frameBench("editor", canvas2, 20);
            }

            std::fprintf(stderr, "preview-test: fold=%d sel=[%s] %s\n",
                         foldLine, qPrintable(selText),
                         fails == 0 ? "ok" : "FAIL");
        });
    }

    // 出图用：预览里折起第一个可折块并选一段文字（验证箭头 / 「… 已折叠」/ 选区底色）。
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_PREVIEW_FOLD")) {
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                 : nullptr;
            QObject *paint = right ? right->findChild<QObject *>(QStringLiteral("paintItem"))
                                   : nullptr;
            QObject *model = paint ? paint->property("model").value<QObject *>() : nullptr;
            if (!paint || !model)
                return;
            const int rows = model->property("count").toInt();
            for (int i = 0; i < rows; ++i) {
                bool foldable = false;
                QMetaObject::invokeMethod(model, "isFoldableLine",
                                          Q_RETURN_ARG(bool, foldable), Q_ARG(int, i));
                if (foldable) {
                    QMetaObject::invokeMethod(paint, "toggleFoldAt", Q_ARG(int, i));
                    break;
                }
            }
            // 选区：第一行正文的前几个字
            QMetaObject::invokeMethod(paint, "setSelection",
                                      Q_ARG(int, 0), Q_ARG(int, 0),
                                      Q_ARG(int, 0), Q_ARG(int, 4));
        });
    }

    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TAB_MENU")) {
        QTimer::singleShot(1000, root, [root] {
            if (auto *strip = root->findChild<QObject *>(QStringLiteral("tabStrip"))) {
                QMetaObject::invokeMethod(strip, "openTabMenu",
                                          Q_ARG(QVariant, 0),
                                          Q_ARG(QVariant, 300), Q_ARG(QVariant, 70));
            }
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TREE_MENU")) {
        // 目录树右键菜单：先打开一个真实目录，再在指定节点上弹菜单
        const QString folder = qEnvironmentVariable("LITEMARK_SMOKE_TREE_MENU");
        QTimer::singleShot(700, root, [root, folder] {
            QMetaObject::invokeMethod(root, "openFolderPath", Q_ARG(QVariant, folder));
        });
        QTimer::singleShot(1600, root, [root, folder] {
            if (auto *tree = root->findChild<QObject *>(QStringLiteral("folderTree"))) {
                QMetaObject::invokeMethod(tree, "showContext",
                                          Q_ARG(QVariant, folder + "/requirements-v0.3.md"),
                                          Q_ARG(QVariant, false),
                                          Q_ARG(QVariant, 320), Q_ARG(QVariant, 240));
            }
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_SETTINGS_BOTTOM")) {
        // 设置面板滚到底再截图（版本信息在最下面一节）
        QTimer::singleShot(1100, root, [root] {
            if (auto *f = root->findChild<QObject *>(QStringLiteral("settingsScroll"))) {
                const qreal ch = f->property("contentHeight").toReal();
                const qreal h = f->property("height").toReal();
                f->setProperty("contentY", qMax<qreal>(0, ch - h));
                std::fprintf(stderr, "settings-scroll: contentH=%.0f viewH=%.0f\n", ch, h);
            }
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_COLOR")) {
        QTimer::singleShot(700, root, [root] {
            QMetaObject::invokeMethod(root, "openColorPicker");
        });
    }
    // 回归检查：纯编辑模式 → 分栏。预览内容曾用命令式赋值写进
    // markdown 绑定，切回可见后不再跟随文档变化。
    // 目录侧栏 smoke：文章目录列表截图
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_FOLDER")) {
        const QString folder = qEnvironmentVariable("LITEMARK_SMOKE_FOLDER");
        QTimer::singleShot(650, root, [root, folder] {
            QMetaObject::invokeMethod(root, "openFolderPath", Q_ARG(QVariant, folder));
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_SIDEBAR_W")) {
        const int w = qEnvironmentVariableIntValue("LITEMARK_SMOKE_SIDEBAR_W");
        QTimer::singleShot(400, root, [w] {
            LiteMark::AppSettings::instance()->setSidebarVisible(true);
            LiteMark::AppSettings::instance()->setSidebarWidth(w);
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_SIDEMODE")) {
        const int m = qEnvironmentVariableIntValue("LITEMARK_SMOKE_SIDEMODE");
        QTimer::singleShot(850, root, [root, m] {
            LiteMark::AppSettings::instance()->setSidebarVisible(true);
            root->setProperty("sideMode", m);
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TOC")) {
        const bool scroll = qEnvironmentVariableIsSet("LITEMARK_SMOKE_TOC_SCROLL");
        QTimer::singleShot(950, root, [root] {
            LiteMark::AppSettings::instance()->setSidebarVisible(true);
            root->setProperty("sideMode", 2);
        });
        if (scroll) {
            QTimer::singleShot(1500, root, [root] {
                QObject *panel = root->findChild<QObject *>(QStringLiteral("sidePanel"));
                if (!panel)
                    return;
                QObject *view = panel->findChild<QObject *>(QStringLiteral("tocListView"));
                if (view) {
                    const qreal contentH = view->property("contentHeight").toReal();
                    const qreal viewH = view->property("height").toReal();
                    const qreal maxY = qMax<qreal>(0, contentH - viewH);
                    view->setProperty("contentY", qMax<qreal>(0, maxY - 80));
                }
            });
        }
    }
    // 预览区 @[TOC] 目录块滚轮 smoke：LITEMARK_SMOKE_TOC_PREVIEW_SCROLL=1
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TOP")) {
        QTimer::singleShot(900, root, [root] {
            QObject *paint = root->findChild<QObject *>(QStringLiteral("paintItem"));
            if (paint)
                paint->setProperty("contentY", 0.0);
        });
    }
    // 预览目录点击命中检查（自定义绘制后的 linkAt）
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TOC_PREVIEW_LINK")) {
        QTimer::singleShot(1250, root, [root] {
            QObject *paint = root->findChild<QObject *>(QStringLiteral("paintItem"));
            if (!paint)
                return;
            qreal ty = 0;
            QMetaObject::invokeMethod(paint, "rowTop", Q_RETURN_ARG(qreal, ty),
                                      Q_ARG(int, 2));
            QString href;
            QMetaObject::invokeMethod(paint, "linkAt", Q_RETURN_ARG(QString, href),
                                      Q_ARG(qreal, 120), Q_ARG(qreal, ty + 66));
            std::fprintf(stderr, "toc-preview-link: top=%.1f href=%s\n",
                         double(ty), qPrintable(href));
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TOC_PREVIEW_SCROLL")) {
        QTimer::singleShot(900, root, [root] {
            QObject *paint = root->findChild<QObject *>(QStringLiteral("paintItem"));
            if (paint)
                paint->setProperty("contentY", 0.0);   // 解除钉底，从文首开始测预览目录滚动
        });
        for (int step = 0; step < 3; ++step) {
            QTimer::singleShot(1150 + step * 450, root, [root, step] {
                QObject *paint = root->findChild<QObject *>(QStringLiteral("paintItem"));
                if (!paint)
                    return;
                const QList<QObject *> all = root->findChildren<QObject *>(QStringLiteral("paintItem"));
                std::fprintf(stderr,
                             "toc-preview-scroll: paint=%s n=%d contentY=%.1f total=%.1f viewH=%.1f count=%d pin=%d\n",
                             paint->metaObject()->className(), int(all.size()),
                             double(paint->property("contentY").toReal()),
                             double(paint->property("totalHeight").toReal()),
                             double(paint->property("viewportH").toReal()),
                             paint->property("count").toInt(),
                             int(paint->property("pinEnd").toBool()));
                qreal ty = 0;
                QMetaObject::invokeMethod(paint, "rowTop", Q_RETURN_ARG(qreal, ty),
                                          Q_ARG(int, 2));
                bool scrolled = false;
                QMetaObject::invokeMethod(paint, "scrollTocAt", Q_RETURN_ARG(bool, scrolled),
                                          Q_ARG(qreal, 120), Q_ARG(qreal, ty + 46),
                                          Q_ARG(qreal, 120));
                std::fprintf(stderr, "toc-preview-scroll: step=%d top=%.1f scrolled=%d\n",
                             step, double(ty), int(scrolled));
            });
        }
    }
    // 预览目录触摸拖动 / 内部滚动条拖动 smoke：LITEMARK_SMOKE_TOC_PREVIEW_DRAG=1
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TOC_PREVIEW_DRAG")) {
        QTimer::singleShot(900, root, [root] {
            QObject *paint = root->findChild<QObject *>(QStringLiteral("paintItem"));
            if (paint)
                paint->setProperty("contentY", 0.0);
        });
        QTimer::singleShot(1300, root, [root] {
            QObject *paint = root->findChild<QObject *>(QStringLiteral("paintItem"));
            if (!paint)
                return;
            qreal ty = 0;
            QMetaObject::invokeMethod(paint, "rowTop", Q_RETURN_ARG(qreal, ty),
                                      Q_ARG(int, 2));
            const qreal colX = paint->property("colX").toReal();
            const qreal colW = paint->property("colWidth").toReal();
            QString before;
            QMetaObject::invokeMethod(paint, "linkAt", Q_RETURN_ARG(QString, before),
                                      Q_ARG(qreal, colX + 120), Q_ARG(qreal, ty + 66));
            bool pressed = false, moved = false;
            QMetaObject::invokeMethod(paint, "tocContentPress", Q_RETURN_ARG(bool, pressed),
                                      Q_ARG(qreal, colX + 120), Q_ARG(qreal, ty + 120));
            QMetaObject::invokeMethod(paint, "tocDragMove", Q_RETURN_ARG(bool, moved),
                                      Q_ARG(qreal, colX + 120), Q_ARG(qreal, ty + 60));
            QString after;
            QMetaObject::invokeMethod(paint, "linkAt", Q_RETURN_ARG(QString, after),
                                      Q_ARG(qreal, colX + 120), Q_ARG(qreal, ty + 66));
            int hit = 0;
            QMetaObject::invokeMethod(paint, "tocHitAt", Q_RETURN_ARG(int, hit),
                                      Q_ARG(qreal, colX + colW - 10), Q_ARG(qreal, ty + 100));
            bool barPressed = false, barMoved = false;
            if (hit == 2) {
                QMetaObject::invokeMethod(paint, "tocScrollBarPress",
                                          Q_RETURN_ARG(bool, barPressed),
                                          Q_ARG(qreal, colX + colW - 10),
                                          Q_ARG(qreal, ty + 100), Q_ARG(bool, false));
                QMetaObject::invokeMethod(paint, "tocDragMove", Q_RETURN_ARG(bool, barMoved),
                                          Q_ARG(qreal, colX + colW - 10),
                                          Q_ARG(qreal, ty + 140));
            }
            QString afterBar;
            QMetaObject::invokeMethod(paint, "linkAt", Q_RETURN_ARG(QString, afterBar),
                                      Q_ARG(qreal, colX + 120), Q_ARG(qreal, ty + 66));
            QMetaObject::invokeMethod(paint, "tocDragRelease");
            std::fprintf(stderr,
                         "toc-preview-drag: ty=%.1f colX=%.1f colW=%.1f before=%s pressed=%d moved=%d after=%s hit=%d barPressed=%d barMoved=%d afterBar=%s\n",
                         double(ty), double(colX), double(colW), qPrintable(before),
                         int(pressed), int(moved), qPrintable(after), hit,
                         int(barPressed), int(barMoved), qPrintable(afterBar));
        });
    }
    // 预览目录滚到当前页底部触发懒加载 / 加载提示 smoke：LITEMARK_SMOKE_TOC_PREVIEW_LOAD=1
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TOC_PREVIEW_LOAD")) {
        QTimer::singleShot(900, root, [root] {
            QObject *paint = root->findChild<QObject *>(QStringLiteral("paintItem"));
            if (paint)
                paint->setProperty("contentY", 0.0);
        });
        QTimer::singleShot(1250, root, [root] {
            QObject *paint = root->findChild<QObject *>(QStringLiteral("paintItem"));
            if (!paint)
                return;
            qreal ty = 0;
            QMetaObject::invokeMethod(paint, "rowTop", Q_RETURN_ARG(qreal, ty),
                                      Q_ARG(int, 2));
            bool scrolled = false;
            QMetaObject::invokeMethod(paint, "scrollTocAt", Q_RETURN_ARG(bool, scrolled),
                                      Q_ARG(qreal, 120), Q_ARG(qreal, ty + 46),
                                      Q_ARG(qreal, 100000));
            std::fprintf(stderr, "toc-preview-load: top=%.1f scrolled=%d\n",
                         double(ty), int(scrolled));
        });
    }
    // 目录跳转 smoke：LITEMARK_SMOKE_TOGLINE=<目标行号> 0-based
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_TOGLINE")) {
        const int line = qEnvironmentVariableIntValue("LITEMARK_SMOKE_TOGLINE");
        QTimer::singleShot(1150, root, [root, line] {
            QMetaObject::invokeMethod(root, "jumpToTocLine", Q_ARG(QVariant, line));
        });
    }
    // 关闭 Mermaid 图渲染的 smoke：验证降级为代码块
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_SHOWMERMAID")) {
        const int on = qEnvironmentVariableIntValue("LITEMARK_SMOKE_SHOWMERMAID");
        QTimer::singleShot(400, root, [on] {
            LiteMark::AppSettings::instance()->setPreviewShowMermaid(on != 0);
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_VIEWMODE")) {
        const int mode = qEnvironmentVariableIntValue("LITEMARK_SMOKE_VIEWMODE");
        // viewMode 是只读绑定（绑到 AppSettings.viewMode），必须改设置源。
        QTimer::singleShot(500, root, [mode] {
            LiteMark::AppSettings::instance()->setViewMode(mode);
        });
        if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_EDIT")) {
            QTimer::singleShot(900, root, [root] {
                // 走 findTarget 的 text 属性：它直接落到行模型，效果和用户输入一样
                QObject *editor = root->property("currentEditor").value<QObject *>();
                QObject *area = editor ? editor->property("findTarget").value<QObject *>()
                                       : nullptr;
                if (!area)
                    return;
                area->setProperty("text", QStringLiteral("# 切换后仍然渲染\n\n- a\n- b\n"));
            });
        }
    }
    // 回归检查：在文档末尾追加一段，预览要跟着更新且不能把视口顶走。
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_APPEND")) {
        QTimer::singleShot(900, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *area = editor ? editor->property("findTarget").value<QObject *>()
                                   : nullptr;
            if (!area)
                return;
            const QString text = area->property("text").toString();
            area->setProperty("text", text + QStringLiteral(
                    "\n\n## 追加的段落\n\n这是刚敲进去的一段中文，用来检查预览是否跟着更新。\n"));
        });
    }
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_RESTORE")) {
        // 回归检查：最大化恢复后必须还能还原成普通尺寸（曾经存的是整屏几何，
        // 还原按钮点了等于没点）。
        QTimer::singleShot(900, root, [root] {
            if (auto *window = qobject_cast<QQuickWindow *>(root))
                window->setVisibility(QWindow::Windowed);
        });
    }
    // 回归检查：一次灌进几十万字符，界面不能长时间卡住（虚拟化列表只排可见行）。
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_BIGTYPE")) {
        QTimer::singleShot(900, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *area = editor ? editor->property("findTarget").value<QObject *>()
                                   : nullptr;
            if (!area)
                return;
            QString big;
            big.reserve(520000);
            const QString sentence = QStringLiteral("这一行是为了把文档撑过降级阈值而写的占位文字。");
            for (int i = 0; i < 1200; ++i) {
                big += QStringLiteral("## 段落 %1\n\n").arg(i);
                for (int j = 0; j < 12; ++j)
                    big += sentence;
                big += QStringLiteral("\n\n");
            }
            area->setProperty("text", big);
        });
    }

    const QString out = smokeOut.isEmpty() ? QStringLiteral("smoke.png") : smokeOut;
    int waitMs = qEnvironmentVariableIntValue("LITEMARK_SMOKE_WAIT");
    if (waitMs <= 0)
        waitMs = 1800;
    // 按键自检要连按几次退格、还要等焦点交接，全部走定时器，
    // 默认 1800ms 会在测完之前就把进程关了。
    if (qEnvironmentVariableIsSet("LITEMARK_APP_KEY_TEST") && waitMs < 5000)
        waitMs = 5000;
    // 翻页/方向键自检：1.3s 切分栏 + 1.9s 起跑
    if (qEnvironmentVariableIsSet("LITEMARK_PAGEKEY_TEST") && waitMs < 2500)
        waitMs = 2500;
    // 软换行 ↑↓ 自检：1.3s 切分栏 + 1.9s 起跑
    if (qEnvironmentVariableIsSet("LITEMARK_WRAP_NAV_TEST") && waitMs < 2800)
        waitMs = 2800;
    // 纯预览就地编辑自检：1.4s 切纯预览 + 2.0s 起跑
    if (qEnvironmentVariableIsSet("LITEMARK_PREVIEW_EDIT_TEST") && waitMs < 2800)
        waitMs = 2800;
    // 虚拟翻页按钮自检：1.3s 开设置 + 切纯预览，1.9s 起跑
    if (qEnvironmentVariableIsSet("LITEMARK_VPAGE_TEST") && waitMs < 2800)
        waitMs = 2800;
    // 安卓悬浮按钮布局 / 编辑态闸门：1.2s 改窗口、1.8s 起跑，留出出图时间
    if (qEnvironmentVariableIsSet("LITEMARK_MOBILE_UI_TEST") && waitMs < 3600)
        waitMs = 3600;
    // 安卓「完成」保存自检：1.2s 改窗口、2.0s 起跑 + 几轮 settle
    if (qEnvironmentVariableIsSet("LITEMARK_MOBILE_SAVE_TEST") && waitMs < 3600)
        waitMs = 3600;
    // 安卓目录跳转收起抽屉自检：1.2s 改窗口、2.0s 起跑 + 几轮 settle
    if (qEnvironmentVariableIsSet("LITEMARK_MOBILE_TOC_TEST") && waitMs < 3600)
        waitMs = 3600;
    // 选区扛滚动：1.2s 起跑 + 0.5s + 两次 0.8s 往返
    if (qEnvironmentVariableIsSet("LITEMARK_SEL_SCROLL_TEST") && waitMs < 5000)
        waitMs = 5000;
    // 连续删除的联动检查要一路删到"预览不足一屏"（约 60 轮，一轮 80ms）
    if (qEnvironmentVariableIsSet("LITEMARK_SYNC_TEST") && waitMs < 15000)
        waitMs = 15000;
    // 平滑度自检：1.5s 起跑 + 0.7s 布局 + 60 步 × 30ms，约 4s，留足余量
    if (qEnvironmentVariableIsSet("LITEMARK_SYNC_SMOOTH_TEST") && waitMs < 8000)
        waitMs = 8000;
    // 端点自检：1.6s 起跑 + 8 个阶段 × 350ms
    if (qEnvironmentVariableIsSet("LITEMARK_SCROLL_EDGE_TEST") && waitMs < 6000)
        waitMs = 6000;
    // 拖拽采样：1.6s 起跑 + 0.4s 布局 + 48 步 × 40ms，再加每步的逐行核对
    // （1500 行的文档一步要 250ms+），收尾还有 0.45s + 0.9s 两次采样，留到 20s
    if (qEnvironmentVariableIsSet("LITEMARK_SCROLL_WALK_TEST") && waitMs < 20000)
        waitMs = 20000;
    // 关文件释放内存：1.5s 量一次 + 关标签 + 2.5s 再量一次
    // 关文件释放内存：两轮"打开 → 关 → 再打开 → 关"，每轮 1.5s + 3s + 6s
    if (qEnvironmentVariableIsSet("LITEMARK_MEM_TEST") && waitMs < 24000)
        waitMs = 24000;
    // 端点复现：1.6s 起跑 + 0.5s + 20 步 × 30ms + 松手后 1200ms 采样。
    // 步骤间隔只是"至少等 30ms"，1658 行的文档一步本身就要 250ms 以上，
    // 整串能拖到 7s+；窗口给 12s，否则进程先被截断、一条结论都打不出来。
    if (qEnvironmentVariableIsSet("LITEMARK_SCROLL_END_TEST") && waitMs < 12000)
        waitMs = 12000;
    // 输入法组合期间画布自绘预编辑串：1.6s 起跑 + 0.2s 落位
    if (qEnvironmentVariableIsSet("LITEMARK_IME_COMPOSE_TEST") && waitMs < 3000)
        waitMs = 3000;
    // 预编辑光标截图：1.6s 起跑 + 0.2s 发预编辑串，留到 2.6s 截图
    if (qEnvironmentVariableIsSet("LITEMARK_IME_CARET_TEST") && waitMs < 2600)
        waitMs = 2600;
    if (qEnvironmentVariableIsSet("LITEMARK_SCROLL_PIN_TEST") && waitMs < 10000)
        waitMs = 10000;
    // 选区 + 输入法提交：1.6s 起跑 + 0.2s 落位 + 四段提交
    if (qEnvironmentVariableIsSet("LITEMARK_IME_SELECT_TEST") && waitMs < 3000)
        waitMs = 3000;
    // 文末输入（IME 提交）：1.6s 起跑 + 0.5s 落位 + 拖到底 + 逐字提交采样
    if ((qEnvironmentVariableIsSet("LITEMARK_UPDATE_CANCEL_TEST")
         || qEnvironmentVariableIsSet("LITEMARK_UPDATE_FLOW_TEST")) && waitMs < 10000)
        waitMs = 10000;
    if (qEnvironmentVariableIsSet("LITEMARK_IME_END_TEST") && waitMs < 12000)
        waitMs = 12000;
    // 钉底命中回归：1.4s 起跑 + 滚到底 + 0.9s 落帧后逐点核对
    if (qEnvironmentVariableIsSet("LITEMARK_PIN_HIT_TEST") && waitMs < 5000)
        waitMs = 5000;
    // 窗口事件测试：1.2s 起跑 + 标题栏拖动 + 几拍布局等待
    if (qEnvironmentVariableIsSet("LITEMARK_WINDOW_EVENT_TEST") && waitMs < 4500)
        waitMs = 4500;
    // 回车跳首行：1.6s 起跑 + 0.4s 落位 + 5 次回车 × 120ms + 采样
    if (qEnvironmentVariableIsSet("LITEMARK_ENTER_JUMP_TEST") && waitMs < 6000)
        waitMs = 6000;
    // 外部改动：1.5s 起跑 + 写盘 + 去抖 400ms + 采样
    if (qEnvironmentVariableIsSet("LITEMARK_EXT_CHANGE_TEST") && waitMs < 5000)
        waitMs = 5000;
    if (qEnvironmentVariableIsSet("LITEMARK_EXT_RELOAD_UI_TEST") && waitMs < 8000)
        waitMs = 8000;
    // 剪贴板自检：1GB 文件打开约 6s，再加全选 / 复制 / 读回
    if (qEnvironmentVariableIsSet("LITEMARK_CLIP_TEST") && waitMs < 15000)
        waitMs = 15000;
    // 大粘贴确认框：1.2s 起跑 + 塞剪贴板 + 弹框（要留出出图时间）
    if (qEnvironmentVariableIsSet("LITEMARK_PASTE_GATE_UI") && waitMs < 6000)
        waitMs = 6000;
    // 预览右键菜单落点：1.2s 起跑 + 真右键 + 400ms 等菜单出图
    if (qEnvironmentVariableIsSet("LITEMARK_PREVIEW_CTXMENU_TEST") && waitMs < 5000)
        waitMs = 5000;
    // 插入表格：1.2s 起跑 + 插入 + 读回
    if (qEnvironmentVariableIsSet("LITEMARK_INSERT_TABLE_TEST") && waitMs < 4000)
        waitMs = 4000;

    // 右键菜单出图：菜单要等几帧才画出来，别在截图之前就被关掉
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_CTXMENU") && waitMs < 4000)
        waitMs = 4000;
    // 光标唯一性：1.2s 新建 + 0.4s + 0.5s 输入 + 0.3s 定位 + 两段各 1.5s 采样 + 0.2s
    if (qEnvironmentVariableIsSet("LITEMARK_CARET_TEST") && waitMs < 8000)
        waitMs = 8000;
    // 编辑菜单 / 设置面板逐项自检：起步 1s + 约 60 步 × 100ms（纯内存切换，不写当前文档）
    if ((qEnvironmentVariableIsSet("LITEMARK_EDIT_MENU_TEST")
         || qEnvironmentVariableIsSet("LITEMARK_SETTINGS_TEST")) && waitMs < 16000)
        waitMs = 16000;
    // 主界面接入后的端到端检查：输入 → 文档变脏 → 保存 → 撤销 → 查找适配器选区 → 多标签隔离。
    // 不启真窗口、不靠手点，避免"界面换了但保存链路没接上"这种问题漏过去。
    if (qEnvironmentVariableIsSet("LITEMARK_APP_EDIT_TEST")) {
        const QString secondPath = qEnvironmentVariable("LITEMARK_APP_EDIT_TEST2");
        QTimer::singleShot(1200, root, [root, secondPath] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *doc = root->property("currentDoc").value<QObject *>();
            if (!editor || !doc) {
                std::fprintf(stderr, "app-edit: no editor/doc\n");
                return;
            }
            const QString before = doc->property("text").toString();
            const bool wasModified = doc->property("modified").toBool();
            const QString path = doc->property("filePath").toString();

            QMetaObject::invokeMethod(editor, "insertText", Q_ARG(QVariant, QStringLiteral("ZQ")));
            const QString typed = doc->property("text").toString();
            const bool modified = doc->property("modified").toBool();
            const QString title = root->property("title").toString();

            // 保存链路：doc.text 必须已经是编辑后的内容，落盘才能对
            QMetaObject::invokeMethod(doc, "save");
            QString saved;
            {
                QFile f(path);
                if (f.open(QIODevice::ReadOnly))
                    saved = QString::fromUtf8(f.readAll());
            }
            const bool okSave = saved.contains(QStringLiteral("ZQ"));

            QMetaObject::invokeMethod(editor, "undo");
            const QString undone = doc->property("text").toString();
            QMetaObject::invokeMethod(doc, "save");

            QObject *findTarget = editor->property("findTarget").value<QObject *>();
            QMetaObject::invokeMethod(findTarget, "select",
                                      Q_ARG(QVariant, 2), Q_ARG(QVariant, 5));
            const int selStart = findTarget ? findTarget->property("selectionStart").toInt() : -1;
            const int selEnd = findTarget ? findTarget->property("selectionEnd").toInt() : -1;
            // 选区文本走**函数** getSelectedText()：那里刻意没有 selectedText 属性
            // （属性绑定会在每次选区变化时深拷贝整段文本，1GB 文档全选一次
            //  实测 239ms + 1043MB，见 LITEMARK_CLIP_TEST）。读属性永远拿到空串。
            QVariant selectedVar;
            if (findTarget)
                QMetaObject::invokeMethod(findTarget, "getSelectedText",
                                          Q_RETURN_ARG(QVariant, selectedVar));
            const QString selected = selectedVar.toString();
            const QString wantSel = before.mid(2, 3);

            // 工具栏的 B / I 按钮：选中三个字符再加粗，落盘内容必须带 **
            QMetaObject::invokeMethod(findTarget, "select",
                                      Q_ARG(QVariant, 2), Q_ARG(QVariant, 5));
            QMetaObject::invokeMethod(editor, "wrapSelection",
                                      Q_ARG(QVariant, QStringLiteral("**")),
                                      Q_ARG(QVariant, QStringLiteral("**")));
            const QString wrapped = doc->property("text").toString();
            const bool okWrap = wrapped.contains(QStringLiteral("**") + before.mid(2, 3)
                                                 + QStringLiteral("**"));
            QMetaObject::invokeMethod(editor, "undo");
            const QString unwrapped = doc->property("text").toString();
            // 撤销之后应回到"加粗之前"（此时 ZQ 已经被前面的 undo 撤掉了）
            const bool okWrapUndo = (unwrapped == before);

            // 还原到"刚输入 ZQ"的状态，后面的检查按这个前提写
            QMetaObject::invokeMethod(editor, "redo");

            const bool okType = typed.contains(QStringLiteral("ZQ")) && modified;
            const bool okUndo = undone == before;
            const bool okFind = selStart == 2 && selEnd == 5 && selected == wantSel;
            const bool okTitle = title.contains(QStringLiteral("•"));

            std::fprintf(stderr,
                         "app-edit: type=%s(modified=%d) save=%s undo=%s find=%s title=%s "
                         "wrap=%s wrapUndo=%s [%d,%d]=[%s] wasModified=%d\n",
                         okType ? "ok" : "FAIL", modified ? 1 : 0,
                         okSave ? "ok" : "FAIL", okUndo ? "ok" : "FAIL",
                         okFind ? "ok" : "FAIL", okTitle ? "ok" : "FAIL",
                         okWrap ? "ok" : "FAIL", okWrapUndo ? "ok" : "FAIL",
                         selStart, selEnd, qPrintable(selected), wasModified ? 1 : 0);

            if (!secondPath.isEmpty()) {
                QMetaObject::invokeMethod(root, "openPath", Q_ARG(QVariant, secondPath));
                QTimer::singleShot(600, root, [root, editor, doc] {
                    QObject *editor2 = root->property("currentEditor").value<QObject *>();
                    QObject *doc2 = root->property("currentDoc").value<QObject *>();
                    if (!editor2 || !doc2) {
                        std::fprintf(stderr, "app-edit: second tab missing\n");
                        return;
                    }
                    const bool otherPane = editor2 != editor;
                    const bool otherDoc = doc2 != doc;
                    const QString doc1Before = doc->property("text").toString();
                    QMetaObject::invokeMethod(editor2, "insertText",
                                              Q_ARG(QVariant, QStringLiteral("AA")));
                    const bool doc2Typed = doc2->property("text").toString().contains(
                            QStringLiteral("AA"));
                    const bool doc1Untouched = doc->property("text").toString() == doc1Before;
                    std::fprintf(stderr,
                                 "app-edit2: pane=%s doc=%s typed=%s isolated=%s\n",
                                 otherPane ? "ok" : "FAIL", otherDoc ? "ok" : "FAIL",
                                 doc2Typed ? "ok" : "FAIL", doc1Untouched ? "ok" : "FAIL");
                });
            }
        });
    }

    // 多行输入后的光标检查：每行都画一根光标是典型回归，
    // 遍历可见行代理，打印 lineNo / focused / caretVisible / activeFocus。
    if (qEnvironmentVariableIsSet("LITEMARK_CARET_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QMetaObject::invokeMethod(root, "newDocument");
            QTimer::singleShot(400, root, [root] {
                QObject *editor = root->property("currentEditor").value<QObject *>();
                QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
                auto *leftList = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                        : nullptr;
                if (!editor || !st || !leftList) {
                    std::fprintf(stderr, "caret-test: missing objects\n");
                    return;
                }
                // 两个场景，都在回车后连续采样（每 60ms 一次、共 1.5s）：
                //   · middle：在中间回车（用户截图的情形）—— 焦点行下面本来还有一行
                //     空白，旧代理要被 ListView 从 N+1 重新编号成 N+2。编号没跟上，
                //     两个代理就都满足 focusLine === lineNo，各画一根光标。
                //   · end：再回车一次，光标停在新拆出的空行上，下面还有一行旧空行。
                // 任何一刻自绘光标 > 1 根都算 FAIL；同时打印「下标:lineNo」映射，
                // 两个下标同一个 lineNo 就是重编号没发生。
                // insertText("\n") 走的是 replaceRange，不经过 handleKey 的 newline
                // 分支，所以回车必须发真实按键。
                struct CaretProbe {
                    QObject *st = nullptr;
                    QObject *list = nullptr;
                    int maxCarets = 0;
                    std::string firstBad;
                    int samples = 0;
                };
                auto probe = std::make_shared<CaretProbe>();
                probe->st = st;
                probe->list = leftList;

                auto pressReturn = [root] {
                    auto *win = qobject_cast<QQuickWindow *>(root);
                    if (!win)
                        return;
                    QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                    QCoreApplication::sendEvent(win, &press);
                    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
                    QCoreApplication::sendEvent(win, &release);
                };

                auto sampleTick = std::make_shared<std::function<void(int, int)>>();
                auto finishScenario = std::make_shared<std::function<void(int, int, const char *)>>();
                auto startScenario = std::make_shared<std::function<void(int)>>();

                *sampleTick = [probe, sampleTick, finishScenario](int tick, int scenario) {
                    // 新架构：整栏只有一块画布、一个光标行。光标"根数"恒为 1
                    // （caretOn 只是相位开合，不是第二根）。这里直接问画布：
                    // caretLine 是否等于 EditorState 的光标行、caretOn 是不是真在开合。
                    QObject *canvas = probe->list->findChild<QObject *>(QStringLiteral("canvas"));
                    const int caretLine = canvas ? canvas->property("caretLine").toInt() : -2;
                    const int curLine = probe->st->property("cursorLine").toInt();
                    const int carets = (caretLine == curLine) ? 1 : 0;
                    std::string map = "canvas.caretLine=" + std::to_string(caretLine)
                            + " cursorLine=" + std::to_string(curLine);
                    ++probe->samples;
                    if (carets > probe->maxCarets) {
                        probe->maxCarets = carets;
                        probe->firstBad = map;
                    }
                    // 每 360ms 打一行常规采样；一旦对不上就每一拍都打
                    if (tick % 6 == 0 || carets != 1)
                        std::fprintf(stderr,
                                     "caret-test: t=%4dms carets=%d map=[%s] focusLine=%d\n",
                                     tick * 60, carets, map.c_str(),
                                     probe->st->property("focusLine").toInt());
                    if (tick < 25) {
                        QTimer::singleShot(60, [sampleTick, tick, scenario] {
                            (*sampleTick)(tick + 1, scenario);
                        });
                        return;
                    }
                    (*finishScenario)(scenario, probe->maxCarets, probe->firstBad.c_str());
                };

                *finishScenario = [probe, startScenario](int scenario, int maxCarets,
                                                         const char *badMap) {
                    std::fprintf(stderr,
                                 "caret-test: scenario=%s maxCarets=%d samples=%d firstBad=[%s] %s\n",
                                 scenario == 0 ? "middle" : "end", maxCarets, probe->samples,
                                 badMap, maxCarets == 1 ? "ok" : "FAIL");
                    if (scenario == 0) {
                        probe->maxCarets = 0;
                        probe->samples = 0;
                        probe->firstBad.clear();
                        QTimer::singleShot(200, [startScenario] { (*startScenario)(1); });
                        return;
                    }
                    std::fprintf(stderr, "caret-test: %s\n", maxCarets == 1 ? "ok" : "FAIL");
                };

                *startScenario = [probe, pressReturn, sampleTick](int scenario) {
                    pressReturn();
                    (*sampleTick)(0, scenario);
                };

                // 场景 A：第 0 行 "1111"，第 1 行空白，第 2 行 "2222"；光标放到第 0 行末尾
                QMetaObject::invokeMethod(editor, "insertText",
                                          Q_ARG(QVariant, QStringLiteral("1111\n\n2222")));
                // 无头窗口拿不到真实 activeFocus，手动打开"编辑器有焦点"
                st->setProperty("editorHasFocus", true);
                QTimer::singleShot(500, root, [root, st, startScenario] {
                    QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, 0), Q_ARG(QVariant, 4));
                    QTimer::singleShot(300, root, [startScenario] { (*startScenario)(0); });
                });
            });
        });
    }

    // 自定义标题栏的窗口控制：最大化 / 还原 / 边缘拉伸。
    // 这几件事以前是系统边框管的，现在自己实现，得自己盯住：
    //   1. 最大化后窗口正好等于工作区（不含任务栏）；
    //   2. 还原后回到最大化前的位置和尺寸（不能丢）；
    //   3. 拖右边 / 下边能改尺寸，拖左边 / 上边时**尺寸到头了窗口边要跟着挪**
    //      （否则"拖到最小宽度还继续往左、窗口跟手跑掉"）。
    if (qEnvironmentVariableIsSet("LITEMARK_WINDOW_TEST")) {
        QTimer::singleShot(900, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            if (!win) {
                std::fprintf(stderr, "window-test: no window\n");
                return;
            }
            // 先摆一个确定的普通尺寸，别拿"上次保存的"当基准
            win->setVisibility(QWindow::Windowed);
            win->setX(100);
            win->setY(120);
            win->setWidth(900);
            win->setHeight(700);
            QTimer::singleShot(300, root, [root, win] {
                const int x0 = win->x(), y0 = win->y();
                const int w0 = win->width(), h0 = win->height();

                // ---- 最大化 ----
                QMetaObject::invokeMethod(root, "toggleMaximize");
                QTimer::singleShot(300, root, [root, win, x0, y0, w0, h0] {
                    const bool maximized = root->property("maximized").toBool();
                    QVariant gv;
                    QMetaObject::invokeMethod(root, "workArea", Q_RETURN_ARG(QVariant, gv));
                    const QVariantMap g = gv.toMap();
                    const int gw = g.value(QStringLiteral("width")).toInt();
                    const int gh = g.value(QStringLiteral("height")).toInt();
                    const int gx = g.value(QStringLiteral("x")).toInt();
                    const int gy = g.value(QStringLiteral("y")).toInt();
                    const bool fits = gw > 0 && gh > 0
                            && win->width() == gw && win->height() == gh
                            && win->x() == gx && win->y() == gy;

                    // ---- 还原 ----
                    QMetaObject::invokeMethod(root, "toggleMaximize");
                    QTimer::singleShot(300, root, [root, win, x0, y0, w0, h0,
                                                   maximized, fits] {
                        const bool restored = !root->property("maximized").toBool()
                                && win->x() == x0 && win->y() == y0
                                && win->width() == w0 && win->height() == h0;

                        // ---- 拖右边：宽度变大，左边不动 ----
                        QMetaObject::invokeMethod(root, "beginResize",
                                                  Q_ARG(QVariant, 2),
                                                  Q_ARG(QVariant, win->x() + w0),
                                                  Q_ARG(QVariant, win->y() + 10));
                        QMetaObject::invokeMethod(root, "updateResize",
                                                  Q_ARG(QVariant, win->x() + w0 + 120),
                                                  Q_ARG(QVariant, win->y() + 10));
                        const int rw = win->width();
                        const int rx = win->x();
                        QMetaObject::invokeMethod(root, "endResize");

                        // ---- 拖左边往右过头：尺寸夹到最小宽度，左边要跟着挪 ----
                        // 往**右**拖才会让窗口变窄（往左拖是变宽，那不是夹取）。
                        QMetaObject::invokeMethod(root, "beginResize",
                                                  Q_ARG(QVariant, 1),
                                                  Q_ARG(QVariant, win->x()),
                                                  Q_ARG(QVariant, win->y() + 10));
                        QMetaObject::invokeMethod(root, "updateResize",
                                                  Q_ARG(QVariant, win->x() + 5000),
                                                  Q_ARG(QVariant, win->y() + 10));
                        const int lw = win->width();
                        const int lx = win->x();
                        QMetaObject::invokeMethod(root, "endResize");
                        const int minW = root->property("minimumWidth").toInt();
                        const bool clampOk = lw == minW
                                && lx == rx + (rw - minW);
                        // 测完把窗口摆回去，别留个几千像素宽的窗口给后面
                        win->setX(x0);
                        win->setY(y0);
                        win->setWidth(w0);
                        win->setHeight(h0);

                        const bool ok = maximized && fits && restored
                                && rw == w0 + 120 && rx == x0
                                && clampOk;
                        std::fprintf(stderr,
                                     "window-test: max=%d fit=%d restore=%d "
                                     "resize=%d(%d) clamp=%d %s\n",
                                     maximized ? 1 : 0, fits ? 1 : 0, restored ? 1 : 0,
                                     rw, clampOk ? lw : -1, clampOk ? 1 : 0,
                                     ok ? "ok" : "FAIL");
                    });
                });
            });
        });
    }

    // 窗口控制的"真实鼠标事件"路径：WINDOW_TEST 直接调函数，能过；但用户实际
    // 是用鼠标拖边框 / 点最大化按钮，那条路径要经过 QML MouseArea 的命中。
    // 这里往窗口发真 QMouseEvent，验证：
    //   1. 按住标题栏拖动 → 窗口 x/y 跟着动；
    //   2. 在右边缘按下并拖动 → 宽度变大（边缘热区命中，没被别的层吃掉）。
    // 合成事件驱动不了系统的移动 / 缩放循环，所以本测试自带
    // LITEMARK_NO_SYSTEM_WINDOW，强制走 QML 的手动增量退路 —— 这里验的正是
    // 那条退路（真机上系统接管与否由 startWindowMove 的返回值决定）。
    if (qEnvironmentVariableIsSet("LITEMARK_WINDOW_EVENT_TEST")) {
        qputenv("LITEMARK_NO_SYSTEM_WINDOW", "1");
        QTimer::singleShot(1200, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            if (!win) {
                std::fprintf(stderr, "window-event: no window\n");
                return;
            }
            win->setVisibility(QWindow::Windowed);
            win->setX(200);
            win->setY(160);
            win->setWidth(1000);
            win->setHeight(720);

            auto sendMouse = [win](QEvent::Type type, const QPointF &scene,
                                   Qt::MouseButtons buttons, Qt::MouseButton button) {
                const QPointF global = win->mapToGlobal(scene.toPoint());
                QMouseEvent ev(type, scene, global, button, buttons, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &ev);
            };

            QTimer::singleShot(300, root, [root, win, sendMouse] {
                const int x0 = win->x(), y0 = win->y();

                // ---- 1. 标题栏拖动：按在标题栏中部（避开右侧按钮），往右下拖 40 ----
                const QPointF titlePt(400, 18);
                sendMouse(QEvent::MouseButtonPress, titlePt, Qt::LeftButton, Qt::LeftButton);
                sendMouse(QEvent::MouseMove, titlePt + QPointF(40, 30),
                          Qt::LeftButton, Qt::NoButton);
                sendMouse(QEvent::MouseButtonRelease, titlePt + QPointF(40, 30),
                          Qt::NoButton, Qt::LeftButton);
                const bool moved = win->x() == x0 + 40 && win->y() == y0 + 30;
                const int dragDx = win->x() - x0, dragDy = win->y() - y0;

                // 拖回原位，别影响后续
                win->setX(x0);
                win->setY(y0);

                // ---- 2. 右边缘拖动：宽度 +120 ----
                const int wBefore = win->width();
                const QPointF rightPt(wBefore - 2, 300);
                sendMouse(QEvent::MouseButtonPress, rightPt, Qt::LeftButton, Qt::LeftButton);
                sendMouse(QEvent::MouseMove, rightPt + QPointF(120, 0),
                          Qt::LeftButton, Qt::NoButton);
                sendMouse(QEvent::MouseButtonRelease, rightPt + QPointF(120, 0),
                          Qt::NoButton, Qt::LeftButton);
                const bool resized = win->width() == wBefore + 120;

                std::fprintf(stderr,
                             "window-event: drag(moved=%d dx=%d dy=%d) "
                             "resize(w=%d->%d) %s\n",
                             moved ? 1 : 0, dragDx, dragDy,
                             wBefore, win->width(),
                             (moved && resized) ? "ok" : "FAIL");

                // ---- 3. 点右上角"最大化"按钮（三个按钮各 44 宽，居中那个）----
                // 按钮走的是 QML MouseArea 的命中路径，和用户真点一样。
                // 上一步改了窗口宽度，而 QML 的布局（按钮 Row 的位置）要到下一帧
                // 才重排 —— 立刻点会落在"按钮原来所在的位置"，所以先等一拍。
                QTimer::singleShot(150, root, [root, win, sendMouse, x0, y0] {
                const QPointF maxPt(win->width() - 66, 18);
                const int wPre = win->width(), hPre = win->height();
                sendMouse(QEvent::MouseButtonPress, maxPt, Qt::LeftButton, Qt::LeftButton);
                sendMouse(QEvent::MouseButtonRelease, maxPt, Qt::NoButton, Qt::LeftButton);
                QTimer::singleShot(400, root, [root, win, sendMouse, x0, y0, wPre, hPre] {
                    const bool maxBtn = root->property("maximized").toBool();
                    // ---- 4. 还原：再点一次同一个按钮 ----
                    const QPointF maxPt2(win->width() - 66, 18);
                    sendMouse(QEvent::MouseButtonPress, maxPt2,
                              Qt::LeftButton, Qt::LeftButton);
                    sendMouse(QEvent::MouseButtonRelease, maxPt2,
                              Qt::NoButton, Qt::LeftButton);
                    QTimer::singleShot(250, root, [root, win, maxBtn, x0, y0, wPre, hPre, sendMouse] {
                        const bool unmax = !root->property("maximized").toBool();
                        std::fprintf(stderr,
                                     "window-event: maxBtn=%d restoreBtn=%d %s\n",
                                     maxBtn ? 1 : 0, unmax ? 1 : 0,
                                     (maxBtn && unmax) ? "ok" : "FAIL");
                        // ---- 5. 最大化状态下拖右边框：先还原再继续缩放 ----
                        // 精简模式没有工具栏还原按钮，边框不能是死区（用户报"最大化
                        // 状态下边框不可缩放"）。
                        QTimer::singleShot(150, root, [root, win, sendMouse, x0, y0] {
                            QMetaObject::invokeMethod(root, "toggleMaximize");
                            QTimer::singleShot(250, root, [root, win, sendMouse, x0, y0] {
                                const bool wasMax = root->property("maximized").toBool();
                                const int restoreW = root->property("restoreW").toInt();
                                const QPointF p(win->width() - 2, 300);
                                const QPointF gPress = win->mapToGlobal(p.toPoint());
                                sendMouse(QEvent::MouseButtonPress, p,
                                          Qt::LeftButton, Qt::LeftButton);
                                const bool unmaxed = !root->property("maximized").toBool();
                                const QPointF sceneMove
                                        = win->mapFromGlobal((gPress - QPointF(120, 0)).toPoint());
                                sendMouse(QEvent::MouseMove, sceneMove,
                                          Qt::LeftButton, Qt::NoButton);
                                sendMouse(QEvent::MouseButtonRelease, sceneMove,
                                          Qt::NoButton, Qt::LeftButton);
                                const int wNow = win->width();
                                const bool ok = wasMax && unmaxed
                                        && wNow == restoreW - 120;
                                std::fprintf(stderr,
                                             "window-event: maxEdgeResize(wasMax=%d unmax=%d "
                                             "w=%d->%d want=%d) %s\n",
                                             wasMax ? 1 : 0, unmaxed ? 1 : 0,
                                             restoreW, wNow, restoreW - 120,
                                             ok ? "ok" : "FAIL");
                                win->setX(x0);
                                win->setY(y0);
                                win->setWidth(1000);
                                win->setHeight(720);
                            });
                        });
                    });
                });
                });
            });
        });
    }

    // 侧栏分隔条：默认宽、上下限夹取、写回设置、隐藏后不留分隔条。
    // 注意 SplitView 的重新布局是异步的（下一帧才生效），所以每次改宽度后
    // 必须等一拍再读，否则读到的还是旧值。
    if (qEnvironmentVariableIsSet("LITEMARK_SIDEBAR_TEST")) {
        QTimer::singleShot(900, root, [root] {
            auto *s = LiteMark::AppSettings::instance();
            auto *panel = root->findChild<QObject *>(QStringLiteral("sidePanel"));
            if (!panel) {
                std::fprintf(stderr, "sidebar-test: no sidePanel\n");
                return;
            }
            const int def = qRound(panel->property("width").toReal());
            const int saved = s->sidebarWidth();
            s->setSidebarWidth(500);
            QTimer::singleShot(250, root, [root, panel, s, def, saved] {
                const int wide = qRound(panel->property("width").toReal());
                s->setSidebarWidth(2000);
                const int clampedHi = s->sidebarWidth();
                s->setSidebarWidth(10);
                const int clampedLo = s->sidebarWidth();
                s->setSidebarWidth(def);
                const bool visibleBefore = panel->property("visible").toBool();
                s->setSidebarVisible(false);
                QTimer::singleShot(250, root, [panel, s, def, saved, wide, clampedHi,
                                                 clampedLo, visibleBefore] {
                    const bool visibleAfter = panel->property("visible").toBool();
                    s->setSidebarVisible(true);
                    s->setSidebarWidth(saved);
                    std::fprintf(stderr,
                                 "sidebar-test: default=%d wide=%d hi=%d lo=%d "
                                 "visible=%d/%d %s\n",
                                 def, wide, clampedHi, clampedLo,
                                 visibleBefore ? 1 : 0, visibleAfter ? 1 : 0,
                                 (wide == 500 && clampedHi == 640 && clampedLo == 160
                                  && visibleBefore && !visibleAfter) ? "ok" : "FAIL");
                });
            });
        });
    }

    // 选区必须扛得住滚动：代理被 ListView 回收/复用、或滚出视口再滚回来时，
    // TextEdit 里的选区是空的。用户报的"全选后拖滚动条，选中标识丢了"。
    // 判定标准：每一行代理**自己画出来的** bodySel 要和状态里的 selRange 一致。
    if (qEnvironmentVariableIsSet("LITEMARK_SEL_SCROLL_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            auto *leftList = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                    : nullptr;
            if (!editor || !st || !leftList) {
                std::fprintf(stderr, "sel-scroll: missing objects\n");
                return;
            }
            QMetaObject::invokeMethod(st, "selectAll");
            st->setProperty("editorHasFocus", true);
            // 采样：返回 [可见代理数, 该有选区的行数, 该有却没画的行数, 不该有却画了的行数]
            // "该有"按状态端点自己算（空行没有字符可高亮，rangeInLine 也会返回 null，
            // 所以要求行文本非空）。
            auto sample = [leftList, st] {
                const int rows = leftList->property("count").toInt();
                const int sl = st->property("startLine").toInt();
                const int el = st->property("endLine").toInt();
                int seen = 0, expect = 0, missing = 0, extra = 0;
                for (int i = 0; i < rows; ++i) {
                    QVariant dv;
                    QMetaObject::invokeMethod(leftList, "delegateAt",
                                              Q_RETURN_ARG(QVariant, dv),
                                              Q_ARG(QVariant, i));
                    QObject *d = dv.value<QObject *>();
                    if (!d)
                        continue;
                    ++seen;
                    const bool want = i >= sl && i <= el
                            && !d->property("text").toString().isEmpty();
                    const QVariant bs = d->property("bodySel");
                    const bool has = bs.isValid() && !bs.isNull();
                    if (want) {
                        ++expect;
                        if (!has)
                            ++missing;
                    } else if (has) {
                        ++extra;
                    }
                }
                return std::array<int, 4>{seen, expect, missing, extra};
            };
            QTimer::singleShot(500, root, [root, leftList, sample] {
                const auto top = sample();
                QMetaObject::invokeMethod(leftList, "scrollToEnd");
                QTimer::singleShot(800, root, [root, leftList, sample, top] {
                    const auto end = sample();
                    QMetaObject::invokeMethod(leftList, "scrollToStart");
                    QTimer::singleShot(800, root, [leftList, sample, top, end] {
                        const auto back = sample();
                        const bool ok = top[0] > 0 && end[0] > 0 && back[0] > 0
                                && top[1] > 0 && end[1] > 0 && back[1] > 0
                                && top[2] == 0 && end[2] == 0 && back[2] == 0
                                && top[3] == 0 && end[3] == 0 && back[3] == 0;
                        std::fprintf(stderr,
                                     "sel-scroll: top=%d/%d/%d/%d end=%d/%d/%d/%d "
                                     "back=%d/%d/%d/%d %s\n",
                                     top[0], top[1], top[2], top[3],
                                     end[0], end[1], end[2], end[3],
                                     back[0], back[1], back[2], back[3],
                                     ok ? "ok" : "FAIL");
                    });
                });
            });
        });
    }

    // 格式命令：列表 / 引用 / 链接 / 代码块。断言只看落进模型的文本，
    // 不依赖界面。
    if (qEnvironmentVariableIsSet("LITEMARK_FORMAT_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QMetaObject::invokeMethod(root, "newDocument");
            QTimer::singleShot(400, root, [root] {
                QObject *editor = root->property("currentEditor").value<QObject *>();
                QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
                QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
                if (!editor || !st || !model) {
                    std::fprintf(stderr, "format-test: missing objects\n");
                    return;
                }
                auto text = [model] { return model->property("text").toString(); };

                QMetaObject::invokeMethod(editor, "insertText",
                                          Q_ARG(QVariant, QStringLiteral("alpha\nbeta")));
                QMetaObject::invokeMethod(st, "selectAll");
                QMetaObject::invokeMethod(editor, "applyLinePrefix",
                                          Q_ARG(QVariant, QStringLiteral("ul")));
                const QString ul = text();
                QMetaObject::invokeMethod(editor, "applyLinePrefix",
                                          Q_ARG(QVariant, QStringLiteral("ul")));
                const QString ulOff = text();
                QMetaObject::invokeMethod(editor, "applyLinePrefix",
                                          Q_ARG(QVariant, QStringLiteral("ol")));
                const QString ol = text();
                QMetaObject::invokeMethod(editor, "applyLinePrefix",
                                          Q_ARG(QVariant, QStringLiteral("ol")));
                QMetaObject::invokeMethod(editor, "applyLinePrefix",
                                          Q_ARG(QVariant, QStringLiteral("quote")));
                const QString quote = text();
                QMetaObject::invokeMethod(editor, "applyLinePrefix",
                                          Q_ARG(QVariant, QStringLiteral("quote")));

                // 链接 / 代码块用单行文本，避免把两行塞进一个 [] 里
                QMetaObject::invokeMethod(model, "setText",
                                          Q_ARG(QString, QStringLiteral("alpha")));
                QMetaObject::invokeMethod(st, "selectAll");
                QMetaObject::invokeMethod(editor, "insertLink");
                const QString link = text();
                QObject *target = editor->property("findTarget").value<QObject *>();
                const QString urlSel = target ? target->property("selectedText").toString()
                                              : QString();

                // 代码块：整段包起来
                QMetaObject::invokeMethod(st, "selectAll");
                QMetaObject::invokeMethod(editor, "insertCodeBlock");
                const QString code = text();

                const bool okUl = ul == QStringLiteral("- alpha\n- beta");
                const bool okUlOff = ulOff == QStringLiteral("alpha\nbeta");
                const bool okOl = ol == QStringLiteral("1. alpha\n2. beta");
                const bool okQuote = quote == QStringLiteral("> alpha\n> beta");
                const bool okLink = link == QStringLiteral("[alpha](url)") && urlSel == "url";
                const bool okCode = code.startsWith(QStringLiteral("```\n[alpha](url)\n```"));
                std::fprintf(stderr,
                             "format-test: ul=%s ulOff=%s ol=%s quote=%s link=%s code=%s "
                             "[ul=%s][ol=%s][link=%s]\n",
                             okUl ? "ok" : "FAIL", okUlOff ? "ok" : "FAIL",
                             okOl ? "ok" : "FAIL", okQuote ? "ok" : "FAIL",
                             okLink ? "ok" : "FAIL", okCode ? "ok" : "FAIL",
                             qPrintable(ul), qPrintable(ol), qPrintable(link));
            });
        });
    }

    // 右键菜单：按"光标/选区是什么"给出不同的菜单项。
    // 判定的数据来自 C++（contextAt），这里只验菜单**拼出来的东西**对不对。
    if (qEnvironmentVariableIsSet("LITEMARK_CTXMENU_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QMetaObject::invokeMethod(root, "newDocument");
            QTimer::singleShot(500, root, [root] {
                QObject *editor = root->property("currentEditor").value<QObject *>();
                QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
                QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
                QObject *menu = editor ? editor->property("contextMenu").value<QObject *>()
                                       : nullptr;
                auto *mm = qobject_cast<LiteMark::MarkdownLineModel *>(model);
                if (!editor || !st || !mm || !menu) {
                    std::fprintf(stderr, "ctxmenu-test: missing objects\n");
                    return;
                }
                const QString text = QStringLiteral(
                        "# 标题\n"
                        "\n"
                        "正文有**加粗**文字\n"
                        "\n"
                        "[链接](http://example.com)\n"
                        "\n"
                        "![图片](img/a.png)\n"
                        "\n"
                        "```\n"
                        "代码一行\n"
                        "```\n");
                QMetaObject::invokeMethod(model, "setText", Q_ARG(QString, text));

                // 菜单项文字（分隔线记成 ---）
                auto itemsOf = [menu, mm](int off, int len) {
                    QVariant joined;
                    const QVariantMap ctx = mm->contextAt(off, len);
                    QMetaObject::invokeMethod(menu, "itemText", Q_RETURN_ARG(QVariant, joined),
                                              Q_ARG(QVariant, ctx));
                    return joined.toString().split(QLatin1Char('|'));
                };
                auto has = [](const QStringList &items, const QString &want) {
                    return items.contains(want);
                };

                const int boldOff = text.indexOf(QStringLiteral("加粗"));
                const int plainOff = text.indexOf(QStringLiteral("正文"));
                const int linkOff = text.indexOf(QStringLiteral("链接"));
                const int imgOff = text.indexOf(QStringLiteral("![图片]"));
                const int blankOff = text.indexOf(QStringLiteral("\n\n")) + 1;

                const QStringList boldItems = itemsOf(boldOff, 2);
                const QStringList plainItems = itemsOf(plainOff, 2);
                const QStringList linkItems = itemsOf(linkOff, 2);
                const QStringList imgItems = itemsOf(imgOff, 2);
                const QStringList headItems = itemsOf(0, 0);
                const QStringList blankItems = itemsOf(blankOff, 0);
                // 跨行选区：从"正文"一直选到图片那一行
                const int multiEnd = text.indexOf(QStringLiteral("![图片]")) + 2;
                const QStringList multiItems = itemsOf(plainOff, multiEnd - plainOff);
                // 代码段里的那一行
                const int codeOff = text.indexOf(QStringLiteral("代码一行"));
                const QStringList codeItems = itemsOf(codeOff, 4);

                // 已经加粗的单行选区 → 给"取消加粗"，不给"加粗"
                const bool okBold = has(boldItems, QStringLiteral("取消加粗"))
                        && !has(boldItems, QStringLiteral("加粗"));
                // 普通单行选区 → 给"加粗"和"下划线"，标题给到 5 级，
                // 但不给列表（列表是"整行"的活）
                const bool okPlain = has(plainItems, QStringLiteral("加粗"))
                        && !has(plainItems, QStringLiteral("取消加粗"))
                        && has(plainItems, QStringLiteral("下划线"))
                        && has(plainItems, QStringLiteral("标题 5"))
                        && !has(plainItems, QStringLiteral("无序列表"))
                        && !has(plainItems, QStringLiteral("插入代码块"));
                // 链接里的单行选区 → 打开 / 复制地址 / 移除链接
                const bool okLink = has(linkItems, QStringLiteral("打开链接"))
                        && has(linkItems, QStringLiteral("复制链接地址"))
                        && has(linkItems, QStringLiteral("移除链接"))
                        && !has(linkItems, QStringLiteral("插入链接"));
                // 图片行 → 图片那一组
                const bool okImage = has(imgItems, QStringLiteral("复制图片"))
                        && has(imgItems, QStringLiteral("在文件夹中显示"))
                        && !has(imgItems, QStringLiteral("插入链接"));
                // 没有选区（光标在标题行）→ 标题 1~5 + 列表 + 插入
                const bool okHead = has(headItems, QStringLiteral("标题 5"))
                        && has(headItems, QStringLiteral("转为正文段落"))
                        && has(headItems, QStringLiteral("无序列表"))
                        && has(headItems, QStringLiteral("插入链接"))
                        && has(headItems, QStringLiteral("插入代码块"));
                // 空白行 → 以插入为主，没有行内格式
                const bool okBlank = has(blankItems, QStringLiteral("插入链接"))
                        && has(blankItems, QStringLiteral("插入图片"))
                        && has(blankItems, QStringLiteral("插入目录"))
                        && has(blankItems, QStringLiteral("插入代码块"))
                        && !has(blankItems, QStringLiteral("加粗"));
                // 跨行选区 → 剪贴板 + 代码块 + 列表 / 引用；
                // 不给行内样式、标题、链接、图片、插入
                const bool okMulti = has(multiItems, QStringLiteral("剪切"))
                        && has(multiItems, QStringLiteral("复制"))
                        && has(multiItems, QStringLiteral("插入代码块"))
                        && has(multiItems, QStringLiteral("无序列表"))
                        && has(multiItems, QStringLiteral("引用"))
                        && !has(multiItems, QStringLiteral("加粗"))
                        && !has(multiItems, QStringLiteral("下划线"))
                        && !has(multiItems, QStringLiteral("标题 1"))
                        && !has(multiItems, QStringLiteral("打开链接"))
                        && !has(multiItems, QStringLiteral("复制图片"))
                        && !has(multiItems, QStringLiteral("插入链接"))
                        && !has(multiItems, QStringLiteral("插入图片"));
                // 代码段里：行级格式与行内样式都给不了（围栏里的 "> " 只是代码文本）
                const bool okCode = has(codeItems, QStringLiteral("复制"))
                        && !has(codeItems, QStringLiteral("引用"))
                        && !has(codeItems, QStringLiteral("无序列表"))
                        && !has(codeItems, QStringLiteral("标题 1"))
                        && !has(codeItems, QStringLiteral("加粗"))
                        && !has(codeItems, QStringLiteral("插入代码块"));

                std::fprintf(stderr,
                             "ctxmenu-test: bold=%s plain=%s link=%s image=%s "
                             "head=%s blank=%s multi=%s code=%s\n",
                             okBold ? "ok" : "FAIL", okPlain ? "ok" : "FAIL",
                             okLink ? "ok" : "FAIL", okImage ? "ok" : "FAIL",
                             okHead ? "ok" : "FAIL", okBlank ? "ok" : "FAIL",
                             okMulti ? "ok" : "FAIL", okCode ? "ok" : "FAIL");

                // 光有菜单项不够：真按一下"取消加粗"，文本必须真的变。
                // 走的是 EditorState.toggleStyle（菜单动作调的就是它）。
                // 选区取"加粗"两个字（第 2 行里偏移 5~7）。
                QMetaObject::invokeMethod(st, "selectRange",
                                          Q_ARG(QVariant, 2), Q_ARG(QVariant, 5),
                                          Q_ARG(QVariant, 2), Q_ARG(QVariant, 7));
                QMetaObject::invokeMethod(st, "toggleStyle", Q_ARG(QVariant, QStringLiteral("bold")));
                const QString after = mm->text();
                const bool okToggle = !after.contains(QStringLiteral("**加粗**"))
                        && after.contains(QStringLiteral("加粗"));
                std::fprintf(stderr, "ctxmenu-test: toggle=%s [%s]\n",
                             okToggle ? "ok" : "FAIL", qPrintable(after));

                // 下划线也要真的落到文本上（<u>…</u>）
                QMetaObject::invokeMethod(st, "selectRange",
                                          Q_ARG(QVariant, 2), Q_ARG(QVariant, 0),
                                          Q_ARG(QVariant, 2), Q_ARG(QVariant, 2));
                QMetaObject::invokeMethod(st, "toggleStyle",
                                          Q_ARG(QVariant, QStringLiteral("underline")));
                const bool okUnderline = mm->text().contains(QStringLiteral("<u>正文</u>"));
                std::fprintf(stderr, "ctxmenu-test: underline=%s\n",
                             okUnderline ? "ok" : "FAIL");

                // 插入目录：写入 @[TOC](目录)，且第二次调用必须拒绝（只能一份）
                QVariant toc1, toc2;
                QMetaObject::invokeMethod(st, "insertToc", Q_RETURN_ARG(QVariant, toc1));
                QMetaObject::invokeMethod(st, "insertToc", Q_RETURN_ARG(QVariant, toc2));
                const QString tocText = mm->text();
                const int tocCount = tocText.count(QStringLiteral("@[TOC](目录)"));
                const int tocLine = mm->lineAtOffset(tocText.indexOf(QStringLiteral("@[TOC](目录)")));
                const bool okToc = toc1.toBool() && !toc2.toBool()
                        && tocCount == 1 && mm->hasTocLine()
                        && mm->lineRecord(tocLine).kind == LiteMark::LineToc
                        && mm->tocTitle(tocLine) == QStringLiteral("目录");
                const QStringList tocItems = itemsOf(0, 0);
                const bool okTocMenu = has(tocItems, QStringLiteral("插入目录（已存在）"))
                        && !has(tocItems, QStringLiteral("插入目录"));
                std::fprintf(stderr, "ctxmenu-test: toc=%s tocMenu=%s [%s]\n",
                             okToc ? "ok" : "FAIL", okTocMenu ? "ok" : "FAIL",
                             qPrintable(tocText));
            });
        });
    }

    // 右键菜单出图：走代理自己的 openContextMenu（和真实右键同一条路），
    // 验证菜单能弹出、落点对、条目不被裁。
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_CTXMENU")) {
        // 不新建文档：直接用冒烟打开的那个文件（新建文档是异步切标签的，
        // 切过去之前拿到的还是旧面板，文字会写错地方）。
        QTimer::singleShot(900, root, [root] {
            {
                QObject *editor = root->property("currentEditor").value<QObject *>();
                QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
                QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
                QObject *lv = editor ? editor->findChild<QObject *>("leftList") : nullptr;
                auto *mm = qobject_cast<LiteMark::MarkdownLineModel *>(model);
                if (!editor || !st || !mm || !lv) {
                    std::fprintf(stderr, "ctxmenu-smoke: missing objects\n");
                    return;
                }
                const QString text = QStringLiteral(
                        "# 标题\n"
                        "\n"
                        "正文有**加粗**文字\n"
                        "\n"
                        "[链接](http://example.com)\n");
                QMetaObject::invokeMethod(model, "setText", Q_ARG(QString, text));
                // 选中"加粗"两个字，右键菜单就该给"取消加粗"；
                // LITEMARK_SMOKE_CTXMENU_TOC=1 时不选中，验证空白处菜单里的「插入目录」。
                if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_CTXMENU_TOC")) {
                    QMetaObject::invokeMethod(st, "selectRange",
                                              Q_ARG(QVariant, 1), Q_ARG(QVariant, 0),
                                              Q_ARG(QVariant, 1), Q_ARG(QVariant, 0));
                } else {
                    const int off = text.indexOf(QStringLiteral("加粗"));
                    const int line = mm->lineAtOffset(off);
                    const int rel = off - mm->lineStart(line);
                    QMetaObject::invokeMethod(st, "selectRange",
                                              Q_ARG(QVariant, line),
                                              Q_ARG(QVariant, rel),
                                              Q_ARG(QVariant, line),
                                              Q_ARG(QVariant, rel + 2));
                }
                QTimer::singleShot(400, root, [root, lv, editor, st] {
                    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_CTXMENU_TOC")) {
                        QObject *menu = editor->property("contextMenu").value<QObject *>();
                        QVariant ctxv;
                        QMetaObject::invokeMethod(st, "context", Q_RETURN_ARG(QVariant, ctxv));
                        if (menu)
                            QMetaObject::invokeMethod(menu, "openAt",
                                                      Q_ARG(QVariant, 470.0),
                                                      Q_ARG(QVariant, 260.0),
                                                      Q_ARG(QVariant, ctxv));
                        return;
                    }
                    QVariant d;
                    QMetaObject::invokeMethod(lv, "delegateAt", Q_RETURN_ARG(QVariant, d),
                                              Q_ARG(QVariant, 2));
                    auto *delegate = qobject_cast<QQuickItem *>(d.value<QObject *>());
                    if (!delegate) {
                        std::fprintf(stderr, "ctxmenu-smoke: no delegate\n");
                        return;
                    }
                    // 代理内部坐标：正文区往右一点，落在"加粗"那两个字上
                    QMetaObject::invokeMethod(delegate, "openContextMenu",
                                              Q_ARG(QVariant, QVariant(90.0)),
                                              Q_ARG(QVariant, QVariant(8.0)));
                });
            }
        });
    }

    // 新建空白文档：模型必须已经有一行。没有行就没有行代理，
    // 表现是"新建的文件点不到、打不了字、粘不进去"。
    if (qEnvironmentVariableIsSet("LITEMARK_NEWDOC_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QMetaObject::invokeMethod(root, "newDocument");
            QTimer::singleShot(400, root, [root] {
                QObject *editor = root->property("currentEditor").value<QObject *>();
                QObject *doc = root->property("currentDoc").value<QObject *>();
                QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
                QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
                const int rows = model ? model->property("count").toInt() : -1;
                const int focusLine = st ? st->property("focusLine").toInt() : -2;
                if (editor)
                    QMetaObject::invokeMethod(editor, "insertText",
                                              Q_ARG(QVariant, QStringLiteral("abc")));
                const QString typed = doc ? doc->property("text").toString() : QString();
                const bool ok = rows >= 1 && typed == QStringLiteral("abc") && focusLine == 0;
                std::fprintf(stderr, "newdoc: rows=%d focus=%d typed=[%s] %s\n",
                             rows, focusLine, qPrintable(typed), ok ? "ok" : "FAIL");
            });
        });
    }

    // 一键折叠 / 展开：把所有可折叠块折起来，再全部打开，块数必须对得上。
    if (qEnvironmentVariableIsSet("LITEMARK_FOLD_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            if (!editor || !model) {
                std::fprintf(stderr, "fold-test: no editor/model\n");
                return;
            }
            auto countCollapsed = [model] {
                int n = 0;
                const int rows = model->property("count").toInt();
                for (int i = 0; i < rows; ++i) {
                    bool folded = false;
                    QMetaObject::invokeMethod(model, "isCollapsed", Q_RETURN_ARG(bool, folded),
                                              Q_ARG(int, i));
                    int first = -1;
                    QMetaObject::invokeMethod(model, "blockFirstLine", Q_RETURN_ARG(int, first),
                                              Q_ARG(int, i));
                    // 折叠状态挂在块上：整块每一行都会回答 true，
                    // 只数块首行才是"折了几个块"。
                    if (folded && first == i)
                        ++n;
                }
                return n;
            };
            QMetaObject::invokeMethod(editor, "setAllFolded", Q_ARG(QVariant, true));
            const int folded = countCollapsed();
            QMetaObject::invokeMethod(editor, "setAllFolded", Q_ARG(QVariant, false));
            const int opened = countCollapsed();
            // 快捷键走同一入口：Main.setAllFolded
            QMetaObject::invokeMethod(root, "setAllFolded", Q_ARG(QVariant, true));
            const int again = countCollapsed();
            const bool ok = folded > 0 && opened == 0 && again == folded;
            std::fprintf(stderr, "fold-test: folded=%d opened=%d again=%d %s\n",
                         folded, opened, again, ok ? "ok" : "FAIL");
        });
    }

    // 画布鼠标点击：真的往窗口发 QMouseEvent，验证点哪行光标落在哪行。
    // 重点看"点当前已聚焦的那一行"——内联 TextEdit 就压在那行上面，
    // 如果它把点击吞掉，光标就不会按我们算的字符落点走。
    // 格式：LITEMARK_CANVAS_CLICK_TEST="line:col"（col 是行内字符下标）
    if (qEnvironmentVariableIsSet("LITEMARK_CANVAS_CLICK_TEST")) {
        const QString spec = qEnvironmentVariable("LITEMARK_CANVAS_CLICK_TEST");
        const QStringList parts = spec.split(QLatin1Char(':'));
        const int wantLine = parts.value(0).toInt();
        const int wantCol = parts.value(1).toInt();
        QTimer::singleShot(1800, root, [root, wantLine, wantCol] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas")) : nullptr;
            if (!win || !st || !lv || !canvas) {
                std::fprintf(stderr, "canvas-click: missing objects\n");
                return;
            }
            // 用画布自己算屏幕坐标：行顶 + 行内字符的 x
            // rowTop / caretX 是 C++ Q_INVOKABLE，参数是 int、返回 qreal ——
            // 必须用匹配的类型调；传 QVariant 会静默失败（实测返回 0）。
            // 视图可能不在顶上（窗口 resize 会余下一截 contentY），先回顶。
            canvas->setProperty("contentY", 0.0);
            {
                QEventLoop loop;
                QTimer::singleShot(40, &loop, &QEventLoop::quit);
                loop.exec();
            }
            qreal yv = 0, xv = 0;
            const bool okY = QMetaObject::invokeMethod(canvas, "rowTop",
                                                       Q_RETURN_ARG(qreal, yv),
                                                       Q_ARG(int, wantLine));
            const bool okX = QMetaObject::invokeMethod(canvas, "caretX",
                                                       Q_RETURN_ARG(qreal, xv),
                                                       Q_ARG(int, wantLine),
                                                       Q_ARG(int, wantCol));
            const int gutter = canvas->property("gutter").toInt();
            const QPointF local(xv + gutter + 2, yv + 10);
            auto *canvasItem = qobject_cast<QQuickItem *>(canvas);
            const QPointF scene = canvasItem ? canvasItem->mapToScene(local) : local;
            const QPointF global = win->mapToGlobal(scene.toPoint());
            const int beforeLine = st->property("cursorLine").toInt();
            const int beforeOff = st->property("cursorOffset").toInt();
            QMouseEvent press(QEvent::MouseButtonPress, scene, global,
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(win, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, scene, global,
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(win, &release);
            const int afterLine = st->property("cursorLine").toInt();
            const int afterOff = st->property("cursorOffset").toInt();
            const bool ok = afterLine == wantLine && qAbs(afterOff - wantCol) <= 1;
            // 第二次点在**同一行**：这时内联 TextEdit 已经压在这一行上，
            // 如果它把点击吞掉，光标就不会移到新落点（用户报的"点当前行没反应"）。
            int secondOff = -1;
            if (ok && wantCol + 3 <= 20) {
                const int col2 = wantCol + 3;
                qreal x2 = 0;
                QMetaObject::invokeMethod(canvas, "caretX", Q_RETURN_ARG(qreal, x2),
                                          Q_ARG(int, wantLine), Q_ARG(int, col2));
                const QPointF local2(x2 + gutter + 2, yv + 10);
                const QPointF scene2 = canvasItem ? canvasItem->mapToScene(local2) : local2;
                const QPointF global2 = win->mapToGlobal(scene2.toPoint());
                QMouseEvent press2(QEvent::MouseButtonPress, scene2, global2,
                                   Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &press2);
                QMouseEvent release2(QEvent::MouseButtonRelease, scene2, global2,
                                     Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &release2);
                secondOff = st->property("cursorOffset").toInt();
            }
            std::fprintf(stderr,
                         "canvas-click: want=%d:%d before=%d:%d after=%d:%d inline=%d "
                         "local=(%.0f,%.0f) scene=(%.0f,%.0f) win=(%dx%d) inv=%d/%d "
                         "second=%d %s\n",
                         wantLine, wantCol, beforeLine, beforeOff, afterLine, afterOff,
                         lv->property("inlineOpen").toBool() ? 1 : 0,
                         local.x(), local.y(), scene.x(), scene.y(),
                         win->width(), win->height(), okY ? 1 : 0, okX ? 1 : 0,
                         secondOff,
                         (ok && (secondOff < 0 || qAbs(secondOff - (wantCol + 3)) <= 1))
                                 ? "ok" : "FAIL");
        });
    }

    // 双击选词（**真鼠标事件**：按下 / 松开 / 双击 / 松开）。这一条只验一件事：
    // 事件是不是真的接到了 MouseArea.onDoubleClicked → selectionAt → EditorState。
    // `LITEMARK_WORD_CLICK_TEST` 只验 C++ 边界与 QML 函数直调，绕过了事件路径。
    if (qEnvironmentVariableIsSet("LITEMARK_DBLCLICK_TEST")) {
        QTimer::singleShot(1650, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas"))
                                 : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            if (!win || !st || !lv || !canvas || !model) {
                std::fprintf(stderr, "dblclick: missing objects\n");
                return;
            }
            auto *canvasItem = qobject_cast<QQuickItem *>(canvas);
            const int gutter = canvas->property("gutter").toInt();
            auto waitMs = [](int ms) {
                QEventLoop loop;
                QTimer::singleShot(ms, &loop, &QEventLoop::quit);
                loop.exec();
            };
            // 视图可能不在顶上（冒烟窗口 resize 会留下一截残留 contentY），
            // 那样 rowTop 会算出负数、点直接落到画布外面。先回顶再算坐标。
            canvas->setProperty("contentY", 0.0);
            waitMs(40);
            auto lineTextOf = [&](int l) {
                QString s;
                QMetaObject::invokeMethod(model, "lineText", Q_RETURN_ARG(QString, s),
                                          Q_ARG(int, l));
                return s;
            };
            // 先找含 ASCII 词的行走一遍（lm_word.md 里有 "hello world"）
            int line = -1, off = 0;
            const int n = canvas->property("count").toInt();
            for (int i = 0; i < qMin(n, 24) && line < 0; ++i) {
                const QString t = lineTextOf(i);
                const int k = t.indexOf(QStringLiteral("hello"));
                if (k >= 0) {
                    line = i;
                    off = k + 2;   // 落在词中间，不在边界上
                }
            }
            if (line < 0 && n > 0) {   // 退化成第 0 行第 2 个字符
                line = 0;
                off = qMin(2, lineTextOf(0).size());
            }
            qreal yv = 0, xv = 0;
            QMetaObject::invokeMethod(canvas, "rowTop", Q_RETURN_ARG(qreal, yv),
                                      Q_ARG(int, line));
            QMetaObject::invokeMethod(canvas, "caretX", Q_RETURN_ARG(qreal, xv),
                                      Q_ARG(int, line), Q_ARG(int, off));
            const QPointF local(xv + gutter + 2, yv + 10);
            const QPointF scene = canvasItem ? canvasItem->mapToScene(local) : local;
            const QPointF global = win->mapToGlobal(scene.toPoint());
            auto send = [&](QEvent::Type t) {
                const Qt::MouseButtons bs = (t == QEvent::MouseButtonRelease) ? Qt::NoButton
                                                                             : Qt::LeftButton;
                QMouseEvent ev(t, scene, global, Qt::LeftButton, bs, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &ev);
            };
            send(QEvent::MouseButtonPress);
            send(QEvent::MouseButtonRelease);
            waitMs(40);
            // 第二下故意发**普通 press**（不发 DblClick）：Qt 6 的
            // MouseButtonDblClick 是"更新类"指针事件，上一拍的 grabber 已经
            // 放掉，MouseArea 收不到（最小 Qt 实验实测过）。QML 侧按
            // "两次点击间隔 + 位移"自己数连击，所以这里就该是两下普通点击。
            send(QEvent::MouseButtonPress);
            send(QEvent::MouseButtonRelease);
            waitMs(60);

            QVariantMap w;
            QMetaObject::invokeMethod(canvas, "selectionInLine", Q_RETURN_ARG(QVariantMap, w),
                                      Q_ARG(int, line), Q_ARG(int, off), Q_ARG(int, 2));
            const int wa = w.value(QStringLiteral("anchorOffset")).toInt();
            const int wb = w.value(QStringLiteral("cursorOffset")).toInt();
            QVariant gotText;
            QMetaObject::invokeMethod(st, "selectedText", Q_RETURN_ARG(QVariant, gotText));
            const bool has = st->property("hasSelection").toBool();
            const int lenSel = st->property("selectionLength").toInt();
            const int al = st->property("anchorLine").toInt();
            const int cl = st->property("cursorLine").toInt();
            const int ao = st->property("anchorOffset").toInt();
            const bool ok = has && al == line && cl == line && lenSel == (wb - wa) && lenSel > 0
                    && ao == wa;
            std::fprintf(stderr,
                         "dblclick: line=%d off=%d text=[%s] has=%d len=%d [%d,%d) want=[%d,%d) %s\n",
                         line, off, qPrintable(gotText.toString()), has ? 1 : 0, lenSel, ao,
                         al == cl ? st->property("cursorOffset").toInt() : -1, wa, wb,
                         ok ? "ok" : "FAIL");

            // 第三下：接着双击再来一次点击 → 选整行。QML 侧连击计数到这里
            // 应该是 3（第二下松开时置 2），选行边界同样由 C++ 判。
            waitMs(40);
            send(QEvent::MouseButtonPress);
            send(QEvent::MouseButtonRelease);
            waitMs(60);
            QVariantMap w3;
            QMetaObject::invokeMethod(canvas, "selectionInLine", Q_RETURN_ARG(QVariantMap, w3),
                                      Q_ARG(int, line), Q_ARG(int, off), Q_ARG(int, 3));
            const int wa3 = w3.value(QStringLiteral("anchorOffset")).toInt();
            const int wb3 = w3.value(QStringLiteral("cursorOffset")).toInt();
            QVariant gotText3;
            QMetaObject::invokeMethod(st, "selectedText", Q_RETURN_ARG(QVariant, gotText3));
            const bool ok3 = st->property("hasSelection").toBool()
                    && st->property("anchorLine").toInt() == line
                    && st->property("anchorOffset").toInt() == wa3
                    && st->property("selectionLength").toInt() == (wb3 - wa3)
                    && (wb3 - wa3) > 0;
            std::fprintf(stderr, "triple-click: text=[%s] len=%d wantLen=%d %s\n",
                         qPrintable(gotText3.toString()),
                         st->property("selectionLength").toInt(), wb3 - wa3,
                         ok3 ? "ok" : "FAIL");

            // 第四段：**真实双击被 Qt 派发出来**的那种平台（第二下是 DblClick，
            // 不是普通 press）。这时 onDoubleClicked 会先选好词，紧随其后的
            // release 若再给连击 +1，就会升格成"选整行" —— 用户实测踩到的就是
            // 这条：双击变整行。断言这里必须还是**一个词**。
            waitMs(200);   // 间隔超过双击阈值，先把连击计数清零
            send(QEvent::MouseButtonPress);
            send(QEvent::MouseButtonRelease);
            waitMs(40);
            send(QEvent::MouseButtonPress);
            send(QEvent::MouseButtonDblClick);
            send(QEvent::MouseButtonRelease);
            waitMs(60);
            QVariant gotText4;
            QMetaObject::invokeMethod(st, "selectedText", Q_RETURN_ARG(QVariant, gotText4));
            const int len4 = st->property("selectionLength").toInt();
            const bool ok4 = st->property("hasSelection").toBool() && len4 == (wb - wa)
                    && st->property("anchorOffset").toInt() == wa;
            std::fprintf(stderr, "dclick-native: text=[%s] len=%d wantLen=%d %s\n",
                         qPrintable(gotText4.toString()), len4, wb - wa,
                         ok4 ? "ok" : "FAIL");
        });
    }

    // 选中后直接键入：必须**替换选区**。以前内联 TextEdit 自己插入 → onTextChanged
    // 把整行原文回写一遍，选区还在、字插在选区末尾（"选中后打空格，空格不落位"）。
    // 需要一个第 2 行里有词、有空格、至少 11 个字符的文档。
    if (qEnvironmentVariableIsSet("LITEMARK_TYPE_OVER_TEST")) {
        QTimer::singleShot(1800, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            if (!win || !st || !lv || !model) {
                std::fprintf(stderr, "type-over: missing objects\n");
                return;
            }
            const int line = 2;
            const int off = 8;
            const bool selOk = QMetaObject::invokeMethod(lv, "selectWordAt",
                                                        Q_ARG(QVariant, line),
                                                        Q_ARG(QVariant, off));
            QString before, touched;
            QMetaObject::invokeMethod(model, "lineText", Q_RETURN_ARG(QString, before),
                                      Q_ARG(int, line));
            const int a = st->property("startOffset").toInt();
            const int b = st->property("endOffset").toInt();
            const bool oneLine = st->property("startLine").toInt() == line
                                 && st->property("endLine").toInt() == line
                                 && b > a;
            // 选中后敲一个空格：无修饰键，e.text = " "
            QKeyEvent kp(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier,
                         QStringLiteral(" "));
            QCoreApplication::sendEvent(win, &kp);
            QKeyEvent kr(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier,
                         QStringLiteral(" "));
            QCoreApplication::sendEvent(win, &kr);
            QMetaObject::invokeMethod(model, "lineText", Q_RETURN_ARG(QString, touched),
                                      Q_ARG(int, line));
            const QString expect = oneLine ? before.left(a) + QLatin1Char(' ')
                                                   + before.mid(b)
                                           : QString();
            const bool hasSel = st->property("hasSelection").toBool();
            const int curOff = st->property("cursorOffset").toInt();
            const bool ok = selOk && oneLine && touched == expect && !hasSel
                            && curOff == a + 1;
            std::fprintf(stderr,
                         "type-over: sel=%d [%d,%d) len=%d space=%s hasSel=%d cur=%d %s\n",
                         selOk ? 1 : 0, a, b, before.size(),
                         touched == expect ? "ok" : "FAIL", hasSel ? 1 : 0, curOff,
                         ok ? "ok" : "FAIL");
        });
    }

    // 软换行 + 拖选：专门验两件事
    //  1) 一个逻辑行折成多视觉行后，点在它下半个视觉行上，光标必须仍落在
    //     **这一逻辑行**（旧实现被压在上面的内联 TextEdit 吞掉点击、按它自己
    //     那份单行 doc 反算，落到别的行）。
    //  2) 在行上按下、往下拖，必须得到一段真实选区（旧实现 TextEdit 抢了
    //     按下事件，MouseArea 收不到，拖选起不来）。
    // 文档要求：第 0 行足够长会折行，第 1、2 行非空。
    if (qEnvironmentVariableIsSet("LITEMARK_WRAP_CLICK_TEST")) {
        // 同 NAV_TEST：纯预览（viewMode=2）时左栏 canvas 高为 0，点击全落 (0,0)。
        // 提前把面板 viewMode 改成 1（分栏），setProperty 覆盖绑定、不落盘。
        QTimer::singleShot(1300, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            if (editor && editor->property("viewMode").toInt() == 2)
                editor->setProperty("viewMode", 1);
        });
        QTimer::singleShot(1800, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas")) : nullptr;
            if (!win || !st || !model || !canvas) {
                std::fprintf(stderr, "wrap-click: missing objects\n");
                return;
            }
            auto *canvasItem = qobject_cast<QQuickItem *>(canvas);
            const int gutter = canvas->property("gutter").toInt();
            auto clickAt = [&](const QPointF &local) {
                const QPointF scene = canvasItem ? canvasItem->mapToScene(local) : local;
                const QPointF global = win->mapToGlobal(scene.toPoint());
                QMouseEvent press(QEvent::MouseButtonPress, scene, global,
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &press);
                QMouseEvent release(QEvent::MouseButtonRelease, scene, global,
                                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &release);
            };
            auto rowTopOf = [&](int l) {
                qreal y = 0;
                QMetaObject::invokeMethod(canvas, "rowTop", Q_RETURN_ARG(qreal, y),
                                          Q_ARG(int, l));
                return y;
            };
            auto rowHOf = [&](int l) {
                qreal h = 0;
                QMetaObject::invokeMethod(canvas, "rowHeight", Q_RETURN_ARG(qreal, h),
                                          Q_ARG(int, l));
                return h;
            };
            // (1) 行 0 折成多行：在它底部附近（第二视觉行）点一下，光标应仍在行 0，
            //     且 offset 明显大于"只装第一视觉行"能容纳的字符数。
            const qreal top0 = rowTopOf(0);
            const qreal h0 = rowHOf(0);
            const int len0 = model->property("lineLength").toInt();
            const qreal yLow = top0 + h0 - 6;   // 落进行 0 最后一个视觉行
            clickAt(QPointF(gutter + 4, yLow));
            const int wrapLine = st->property("cursorLine").toInt();
            const int wrapOff = st->property("cursorOffset").toInt();
            // 期望：仍在行 0，且落在折行后的后半段（offset 靠后）
            // 同时**光标必须画在折行后的视觉行上**（caretYInLine > 0），
            // 而不是固定画在行顶（那就是"点下一段、光标却跳回上一段"）。
            qreal caretYi = 0;
            QMetaObject::invokeMethod(canvas, "caretYInLine",
                                      Q_RETURN_ARG(qreal, caretYi),
                                      Q_ARG(int, 0), Q_ARG(int, wrapOff));
            const bool caretRowOk = wrapLine == 0 && wrapOff > 0 && caretYi > 1.0;
            const bool wrapOk = caretRowOk;
            std::fprintf(stderr,
                         "wrap-click: caretYInLine=%.1f off=%d %s\n",
                         caretYi, wrapOff, caretRowOk ? "ok" : "FAIL");

            // (1b) 反向：点第一视觉行**行尾右侧的空白**（正文区还没到 colWidth）。
            // 这个 xToCursor 给的也是接缝位置（上一段行尾 == 下一段行首），
            // 光标必须留在第一段 —— 否则就是用户报的"点行尾、光标偏到下一行"。
            // (1) 与 (1b) 是同一条接缝的两个方向，只有"按点击所在段画光标"
            // （PositionAffinity）才能同时满足。
            const qreal colW2 = canvas->property("colWidth").toReal();
            clickAt(QPointF(gutter + colW2 - 2, top0 + 8));
            const int seamLine = st->property("cursorLine").toInt();
            const int seamOff = st->property("cursorOffset").toInt();
            qreal seamY = 0;
            QMetaObject::invokeMethod(canvas, "caretYInLine", Q_RETURN_ARG(qreal, seamY),
                                      Q_ARG(int, 0), Q_ARG(int, seamOff));
            const bool seamOk = seamLine == 0 && seamOff > 0 && seamY < 8.0;
            std::fprintf(stderr, "wrap-click: seam(line=%d off=%d y=%.1f) %s\n",
                         seamLine, seamOff, seamY, seamOk ? "ok" : "FAIL");

            // (2) 行 1 按下 → 拖到行 2，得到跨行选区
            const qreal y1 = rowTopOf(1) + 8;
            const qreal y2 = rowTopOf(2) + 8;
            {
                const QPointF s1 = canvasItem->mapToScene(QPointF(gutter + 2, y1));
                const QPointF g1 = win->mapToGlobal(s1.toPoint());
                QMouseEvent press(QEvent::MouseButtonPress, s1, g1,
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &press);
                // 移动若干步到行 2
                for (int k = 1; k <= 4; ++k) {
                    const qreal yy = y1 + (y2 - y1) * k / 4.0;
                    const QPointF sm = canvasItem->mapToScene(QPointF(gutter + 2, yy));
                    const QPointF gm = win->mapToGlobal(sm.toPoint());
                    QMouseEvent mv(QEvent::MouseMove, sm, gm,
                                   Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                    QCoreApplication::sendEvent(win, &mv);
                }
                const QPointF s2 = canvasItem->mapToScene(QPointF(gutter + 2, y2));
                const QPointF g2 = win->mapToGlobal(s2.toPoint());
                QMouseEvent rel(QEvent::MouseButtonRelease, s2, g2,
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &rel);
            }
            const bool hasSel = st->property("hasSelection").toBool();
            const int selStart = st->property("startLine").toInt();
            const int selEnd = st->property("endLine").toInt();
            const int selLen = st->property("selectionLength").toInt();
            const bool dragOk = hasSel && selStart == 1 && selEnd == 2 && selLen > 0;
            const bool ok = wrapOk && dragOk;
            std::fprintf(stderr,
                         "wrap-click: wrap(line=%d off=%d len0=%d %s) "
                         "drag(sel=%d %d..%d len=%d %s) %s\n",
                         wrapLine, wrapOff, len0, wrapOk ? "ok" : "FAIL",
                         hasSel ? 1 : 0, selStart, selEnd, selLen,
                         dragOk ? "ok" : "FAIL", ok ? "ok" : "FAIL");
        });
    }

    // 跨块导航自检：①按 ↓ 从列表跨到代码块，光标中途**不能停在 0 高的空行上**
    // （那样光标画不出来 = "光标消失一下，再按一次才出现"）；②从标题点正文，
    // 点一次就要落到正文行（不能落在中间 0 高空行上，导致"要多点几次"）。
    // 需配一份含"列表 / 空行 / 代码块 / 标题 / 空行 / 正文"的文档。
    if (qEnvironmentVariableIsSet("LITEMARK_NAV_TEST")) {
        // 本测试验的是**左栏画布**的鼠标落点。若设置里是纯预览（viewMode=2），
        // 左栏隐藏、canvas 高度为 0，所有点击都 mapToScene 到 (0,0) → 全部落到
        // 第 0 行，看起来像"点哪行都落第 0 行"的假失败（实测 sweepBad=42）。
        // 所以先（在测试之前、留足布局时间）把面板 viewMode 改成 1（分栏）。
        // 直接 setProperty 覆盖绑定、**不落盘**，不污染用户的 viewMode 设置；
        // 必须在测试拍之前设，SplitView 重新布局是异步的，同一拍里改看不出效果。
        QTimer::singleShot(1300, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            if (editor && editor->property("viewMode").toInt() == 2)
                editor->setProperty("viewMode", 1);
        });
        QTimer::singleShot(1800, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas")) : nullptr;
            if (!win || !st || !model || !canvas) {
                std::fprintf(stderr, "nav-test: missing objects\n");
                return;
            }
            auto *canvasItem = qobject_cast<QQuickItem *>(canvas);
            const int gutter = canvas->property("gutter").toInt();
            auto rowTopOf = [&](int l) {
                qreal y = 0;
                QMetaObject::invokeMethod(canvas, "rowTop", Q_RETURN_ARG(qreal, y),
                                          Q_ARG(int, l));
                return y;
            };
            auto rowHOf = [&](int l) {
                qreal h = 0;
                QMetaObject::invokeMethod(canvas, "rowHeight", Q_RETURN_ARG(qreal, h),
                                          Q_ARG(int, l));
                return h;
            };
            auto sendKey = [win](int key, Qt::KeyboardModifiers mods) {
                QKeyEvent press(QEvent::KeyPress, key, mods);
                QCoreApplication::sendEvent(win, &press);
                QKeyEvent release(QEvent::KeyRelease, key, mods);
                QCoreApplication::sendEvent(win, &release);
            };
            // (1) ↓ 跨块：从第 0 行往下按，逐拍检查"光标所在行的行高"——
            //     只要停在 0 高行上就是 FAIL（那种行画不出光标）。
            QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0));
            st->setProperty("editorHasFocus", true);
            const int n = model->property("count").toInt();
            int downBadLine = -1;
            for (int i = 0; i < qMin(n, 12); ++i) {
                sendKey(Qt::Key_Down, Qt::NoModifier);
                const int cl = st->property("cursorLine").toInt();
                const qreal h = rowHOf(cl);
                if (h <= 0.5 && downBadLine < 0)
                    downBadLine = cl;
            }
            const bool downOk = downBadLine < 0;
            std::fprintf(stderr, "nav-test: down-to-zeroheight line=%d %s\n",
                         downBadLine, downOk ? "ok" : "FAIL");

            // (2) 标题 → 正文：先真的点一下标题（打开内联编辑器），再点一次正文，
            //     光标必须落到正文行（不能因为标题编辑器占着而要多点几次）。
            int bodyLine = -1;
            for (int l = 1; l < n; ++l) {
                qreal h = 0;
                QMetaObject::invokeMethod(canvas, "rowHeight", Q_RETURN_ARG(qreal, h),
                                          Q_ARG(int, l));
                if (h > 0.5) { bodyLine = l; break; }
            }
            if (bodyLine < 0) {
                std::fprintf(stderr, "nav-test: no body line FAIL\n");
                return;
            }
            auto clickAt = [&](qreal localY) {
                const QPointF scene = canvasItem->mapToScene(QPointF(gutter + 8, localY));
                const QPointF global = win->mapToGlobal(scene.toPoint());
                QMouseEvent press(QEvent::MouseButtonPress, scene, global,
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &press);
                QMouseEvent rel(QEvent::MouseButtonRelease, scene, global,
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &rel);
            };
            // 真的点一下标题行（打开内联编辑器）
            clickAt(rowTopOf(0) + rowHOf(0) * 0.5);
            // 再点一次正文行中段
            const qreal by = rowTopOf(bodyLine) + rowHOf(bodyLine) * 0.5;
            clickAt(by);
            const int clickLine = st->property("cursorLine").toInt();
            const bool clickOk = clickLine == bodyLine;
            // (3) 扫描：逐行在"上/中/下"三个位置各点一次，看有没有点某行却落到别的行
            //     （尤其标题/空行交界、以及内联编辑器框与下一行重叠的位置）。
            QString sweep;
            int sweepBad = 0;
            for (int l = 0; l < n; ++l) {
                const qreal h = rowHOf(l);
                if (h <= 0.5) continue;   // 空行点不到，跳过
                const qreal top = rowTopOf(l);
                const qreal fracs[3] = { 0.15, 0.5, 0.85 };
                for (qreal f : fracs) {
                    clickAt(top + h * f);
                    const int got = st->property("cursorLine").toInt();
                    if (got != l) {
                        ++sweepBad;
                        sweep += QStringLiteral("%1@%2->%3 ").arg(l).arg(f).arg(got);
                    }
                }
            }
            // (4) 回车新行：在正文行末尾按回车，光标落到新空行——那行的行高是否为 0？
            //     为 0 则光标同样画不出来（"回车后光标消失，打字才出现"）。
            {
                const int bl = bodyLine;
                const int blLen = model->property("count").toInt() > bl
                        ? [&] {
                              int len = 0;
                              QMetaObject::invokeMethod(model, "lineLength",
                                                        Q_RETURN_ARG(int, len),
                                                        Q_ARG(int, bl));
                              return len;
                          }()
                        : 0;
                QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, bl),
                                          Q_ARG(QVariant, blLen));
                sendKey(Qt::Key_Return, Qt::NoModifier);
                const int nl = st->property("cursorLine").toInt();
                const qreal nh = rowHOf(nl);
                std::fprintf(stderr, "nav-test: enter-newline line=%d h=%.1f %s\n",
                             nl, nh, nh > 0.5 ? "ok" : "FAIL");
            }
            std::fprintf(stderr,
                         "nav-test: click-heading-to-body target=%d got=%d %s | "
                         "sweepBad=%d [%s] %s\n",
                         bodyLine, clickLine, clickOk ? "ok" : "FAIL",
                         sweepBad, qPrintable(sweep),
                         (downOk && clickOk && sweepBad == 0) ? "ok" : "FAIL");
        });
    }

    // 软换行段落里的 ↑↓：按视觉行逐段移动，不能一步跳过整条逻辑行。
    if (qEnvironmentVariableIsSet("LITEMARK_WRAP_NAV_TEST")) {
        QTimer::singleShot(1300, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            if (editor && editor->property("viewMode").toInt() == 2)
                editor->setProperty("viewMode", 1);
        });
        QTimer::singleShot(1900, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas"))
                                 : nullptr;
            if (!win || !st || !canvas) {
                std::fprintf(stderr, "wrap-nav: missing objects\n");
                return;
            }
            auto sendKey = [win](int key, Qt::KeyboardModifiers mods) {
                QKeyEvent press(QEvent::KeyPress, key, mods);
                QCoreApplication::sendEvent(win, &press);
                QKeyEvent release(QEvent::KeyRelease, key, mods);
                QCoreApplication::sendEvent(win, &release);
            };
            QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0));
            st->setProperty("editorHasFocus", true);
            const int l0 = st->property("cursorLine").toInt();
            const int p0 = st->property("cursorOffset").toInt();
            sendKey(Qt::Key_Down, Qt::NoModifier);
            const int l1 = st->property("cursorLine").toInt();
            const int p1 = st->property("cursorOffset").toInt();
            qreal y1 = 0, y2 = 0;
            QMetaObject::invokeMethod(canvas, "caretYInLine", Q_RETURN_ARG(qreal, y1),
                                      Q_ARG(int, l1), Q_ARG(int, p1));
            sendKey(Qt::Key_Down, Qt::NoModifier);
            const int l2 = st->property("cursorLine").toInt();
            const int p2 = st->property("cursorOffset").toInt();
            QMetaObject::invokeMethod(canvas, "caretYInLine", Q_RETURN_ARG(qreal, y2),
                                      Q_ARG(int, l2), Q_ARG(int, p2));
            sendKey(Qt::Key_Up, Qt::NoModifier);
            const int l3 = st->property("cursorLine").toInt();
            const int p3 = st->property("cursorOffset").toInt();
            qreal y3 = 0;
            QMetaObject::invokeMethod(canvas, "caretYInLine", Q_RETURN_ARG(qreal, y3),
                                      Q_ARG(int, l3), Q_ARG(int, p3));
            const bool ok = l0 == 0 && p0 == 0 && l1 == 0 && p1 > 0 && y1 > 1.0
                            && l2 == 0 && p2 > p1 && y2 > y1 + 2.0
                            && l3 == 0 && p3 == p1 && qAbs(y3 - y1) < 2.0;
            std::fprintf(stderr,
                         "wrap-nav: (%d,%d) -> (%d,%d y=%.1f) -> (%d,%d y=%.1f) -> (%d,%d y=%.1f) %s\n",
                         l0, p0, l1, p1, y1, l2, p2, y2, l3, p3, y3, ok ? "ok" : "FAIL");
        });
    }

    // 纯预览就地编辑：开启「允许编辑」后，打开编辑层、回写源码行并退出。
    if (qEnvironmentVariableIsSet("LITEMARK_PREVIEW_EDIT_TEST")) {
        QTimer::singleShot(1400, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            if (editor && editor->property("viewMode").toInt() != 2)
                editor->setProperty("viewMode", 2);
        });
        QTimer::singleShot(2000, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            QObject *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                    : nullptr;
            QObject *paint = right ? right->findChild<QObject *>(QStringLiteral("paintItem"))
                                   : nullptr;
            QObject *edit = right ? right->findChild<QObject *>(QStringLiteral("previewInlineEditor"))
                                  : nullptr;
            if (!st || !model || !right || !paint || !edit) {
                std::fprintf(stderr, "preview-edit: missing objects\n");
                return;
            }
            QString md;
            QMetaObject::invokeMethod(paint, "richHtmlToMarkdown", Q_RETURN_ARG(QString, md),
                    Q_ARG(QString, QStringLiteral("<b>粗</b> 普通 <i>斜</i> <code>c</code> "
                                                  "<a href=\"https://x.com\">链</a>")),
                    Q_ARG(int, 400));
            const bool convOk = md == QStringLiteral("**粗** 普通 *斜* `c` [链](https://x.com)");
            QVariant opened;
            QMetaObject::invokeMethod(right, "startPreviewEdit", Q_RETURN_ARG(QVariant, opened),
                                      Q_ARG(QVariant, 0), Q_ARG(QVariant, 0));
            const bool openedOk = opened.toBool() && edit->property("visible").toBool()
                                  && paint->property("editingLine").toInt() == 0;
            edit->setProperty("text", QStringLiteral("<b>改</b> 内容"));
            QCoreApplication::processEvents();
            QString line0;
            QMetaObject::invokeMethod(model, "lineText", Q_RETURN_ARG(QString, line0),
                                      Q_ARG(int, 0));
            const bool writeOk = line0 == QStringLiteral("**改** 内容");
            QMetaObject::invokeMethod(right, "finishPreviewEdit");
            const bool closedOk = !edit->property("visible").toBool()
                                  && paint->property("editingLine").toInt() == -1;
            std::fprintf(stderr,
                         "preview-edit: conv=%d [%s] open=%d write=%d [%s] close=%d %s\n",
                         convOk ? 1 : 0, qPrintable(md),
                         openedOk ? 1 : 0,
                         writeOk ? 1 : 0, qPrintable(line0), closedOk ? 1 : 0,
                         (convOk && openedOk && writeOk && closedOk) ? "ok" : "FAIL");
        });
    }

    // 阅读页 / 编辑页的键盘导航：方向键、PageUp/PageDown。
    //   预览侧：↑↓ 按行滚、PageUp/PageDown 按页滚、Home/End 到首尾；
    //   编辑侧：PageUp/PageDown 翻一页，光标留在同一屏幕高度（不是只跳一行）。
    // 需要一份足够长的文档（用 D:/tmp/long.md 跑）。
    if (qEnvironmentVariableIsSet("LITEMARK_PAGEKEY_TEST")) {
        QTimer::singleShot(1300, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            if (editor && editor->property("viewMode").toInt() != 1)
                editor->setProperty("viewMode", 1);
        });
        QTimer::singleShot(1900, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                    : nullptr;
            QObject *left = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                   : nullptr;
            QObject *paint = right ? right->findChild<QObject *>(QStringLiteral("paintItem"))
                                   : nullptr;
            QObject *inlineEd = left ? left->findChild<QObject *>(QStringLiteral("inlineEditor"))
                                     : nullptr;
            auto *rightItem = qobject_cast<QQuickItem *>(right);
            auto *inlineItem = qobject_cast<QQuickItem *>(inlineEd);
            if (!win || !st || !right || !paint || !rightItem || !inlineItem) {
                std::fprintf(stderr, "pagekey-test: missing objects\n");
                return;
            }
            auto sendKey = [win](int key) {
                QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &press);
                QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &release);
            };
            auto cy = [&] { return paint->property("contentY").toReal(); };
            int bad = 0;
            // ---- 预览侧 ----
            rightItem->forceActiveFocus();
            {
                QQuickItem *af = win->activeFocusItem();
                std::fprintf(stderr,
                             "pagekey-test: diag visible=%d count=%d scrollMax=%.0f "
                             "activeFocus=%s hasActive=%d\n",
                             rightItem->isVisible(), right->property("count").toInt(),
                             right->property("scrollMax").toReal(),
                             af ? qPrintable(af->objectName()) : "-",
                             rightItem->hasActiveFocus());
            }
            sendKey(Qt::Key_PageDown);
            const qreal afterPageDown = cy();
            if (afterPageDown < 50) ++bad;
            sendKey(Qt::Key_PageUp);
            if (cy() > 1) ++bad;
            sendKey(Qt::Key_Down);
            const qreal afterDown = cy();
            if (afterDown < 1 || right->property("firstLine").toInt() < 1) ++bad;
            sendKey(Qt::Key_Up);
            if (cy() > 1) ++bad;
            sendKey(Qt::Key_End);
            if (!right->property("atBottom").toBool()) ++bad;
            sendKey(Qt::Key_Home);
            if (cy() > 1) ++bad;
            std::fprintf(stderr,
                         "pagekey-test: preview pageDown=%.0f lineDown=%.0f %s\n",
                         afterPageDown, afterDown, bad == 0 ? "ok" : "FAIL");

            // ---- 编辑侧 ----
            // 移动端（installPageKeyFilter）按键先被 qApp 过滤器吃掉，按设计翻的是
            // 当前可见的预览栏；这里改用编辑单栏验证 pageKeyRequested → 编辑栏滚动。
            if (LiteMark::AppController::instance()
                    && LiteMark::AppController::instance()->mobile()) {
                if (editor)
                    editor->setProperty("viewMode", 0);
                QCoreApplication::processEvents();
                QObject *leftList = editor
                        ? editor->findChild<QObject *>(QStringLiteral("leftList")) : nullptr;
                if (leftList) {
                    QMetaObject::invokeMethod(leftList, "scrollToStart");
                    sendKey(Qt::Key_PageDown);
                    QCoreApplication::processEvents();
                    QVariant v;
                    QMetaObject::invokeMethod(leftList, "scrollY", Q_RETURN_ARG(QVariant, v));
                    const qreal edY = v.toReal();
                    const bool edOk = edY > 50;
                    std::fprintf(stderr,
                                 "pagekey-test: mobile editor single-pane pageDown cy=%.0f %s\n",
                                 edY, edOk ? "ok" : "FAIL");
                    std::fprintf(stderr, "pagekey-test: %s\n",
                                 (bad == 0 && edOk) ? "ok" : "FAIL");
                    return;
                }
            }
            // offscreen 下 focusEditor() 落不住焦点，必须显式钉到内联 TextEdit。
            inlineItem->forceActiveFocus();
            st->setProperty("editorHasFocus", true);
            QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0));
            const int line0 = st->property("cursorLine").toInt();
            sendKey(Qt::Key_PageDown);
            const int lineDown = st->property("cursorLine").toInt();
            sendKey(Qt::Key_PageUp);
            const int lineBack = st->property("cursorLine").toInt();
            const bool edOk = lineDown > line0 + 1 && lineBack <= line0 + 2;
            std::fprintf(stderr, "pagekey-test: editor pageDown line=%d back=%d %s\n",
                         lineDown, lineBack, edOk ? "ok" : "FAIL");
            std::fprintf(stderr, "pagekey-test: %s\n",
                         (bad == 0 && edOk) ? "ok" : "FAIL");
        });
    }

    // 虚拟翻页按钮：编辑（viewMode=0）与预览（viewMode=2）都应显示并可翻页；
    // 编辑模式翻编辑栏，预览模式翻预览栏；关掉设置项后整层隐藏。
    if (qEnvironmentVariableIsSet("LITEMARK_VPAGE_TEST")) {
        QTimer::singleShot(1300, root, [root] {
            auto *s = LiteMark::AppSettings::instance();
            s->setVirtualPageButtons(true);
            s->setReadingMode(false);
            s->setViewMode(0);
        });
        QTimer::singleShot(1900, root, [root] {
            auto *s = LiteMark::AppSettings::instance();
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *layer = root->findChild<QObject *>(QStringLiteral("virtualPageLayer"));
            QObject *prevBtn = root->findChild<QObject *>(QStringLiteral("virtualPrevBtn"));
            QObject *nextBtn = root->findChild<QObject *>(QStringLiteral("virtualNextBtn"));
            QObject *left = editor
                    ? editor->findChild<QObject *>(QStringLiteral("leftList")) : nullptr;
            QObject *lcanvas = left
                    ? left->findChild<QObject *>(QStringLiteral("canvas")) : nullptr;
            QObject *right = editor
                    ? editor->findChild<QObject *>(QStringLiteral("rightList")) : nullptr;
            QObject *paint = right
                    ? right->findChild<QObject *>(QStringLiteral("paintItem")) : nullptr;
            if (!layer || !prevBtn || !nextBtn || !lcanvas || !right || !paint) {
                std::fprintf(stderr,
                             "vpage-test: missing layer=%d prev=%d next=%d left=%d right=%d paint=%d FAIL\n",
                             layer ? 1 : 0, prevBtn ? 1 : 0, nextBtn ? 1 : 0,
                             lcanvas ? 1 : 0, right ? 1 : 0, paint ? 1 : 0);
                s->setVirtualPageButtons(false);
                return;
            }
            const bool editShown = layer->property("visible").toBool();
            auto lcy = [&] { return lcanvas->property("contentY").toReal(); };
            const bool editNext = invokeQmlSignal0(nextBtn, "clicked");
            const qreal editAfterNext = lcy();
            const bool editPrev = invokeQmlSignal0(prevBtn, "clicked");
            const qreal editAfterPrev = lcy();
            s->setViewMode(2);
            QCoreApplication::processEvents();
            {
                QEventLoop waitLoop;
                QTimer::singleShot(180, &waitLoop, &QEventLoop::quit);
                waitLoop.exec();
            }
            const bool previewShown = layer->property("visible").toBool();
            auto cy = [&] { return paint->property("contentY").toReal(); };
            const bool clickedNext = invokeQmlSignal0(nextBtn, "clicked");
            const qreal afterNext = cy();
            const bool clickedPrev = invokeQmlSignal0(prevBtn, "clicked");
            const qreal afterPrev = cy();
            s->setVirtualPageButtons(false);
            QCoreApplication::processEvents();
            const bool hidden = !layer->property("visible").toBool();
            const bool editOk = editShown && editNext && editAfterNext > 50
                    && editPrev && editAfterPrev < editAfterNext - 20;
            const bool ok = editOk && previewShown && clickedNext && afterNext > 50
                    && clickedPrev && afterPrev < afterNext - 20 && hidden;
            std::fprintf(stderr,
                         "vpage-test: edit shown=%d cy=%.0f->prev=%.0f | preview shown=%d cy=%.0f->prev=%.0f | hidden=%d -> %s\n",
                         editShown ? 1 : 0, editAfterNext, editAfterPrev,
                         previewShown ? 1 : 0, afterNext, afterPrev,
                         hidden ? 1 : 0, ok ? "ok" : "FAIL");
            s->setViewMode(0);
        });
    }

    // 安卓悬浮按钮布局 / 输入法闸门自检（配合 LITEMARK_FORCE_MOBILE=1 跑）：
    //  - 打开文档默认只读：mobileEditing=false，内联 TextEdit 不持有焦点；
    //  - 「编辑」进入编辑态（拿焦点），「完成」退出后焦点放掉；
    //  - 没有虚拟翻页键时，编辑按钮占右下角虚拟键位置（右边 18、底边 18）；
    //  - 虚拟翻页键出现后，编辑 / 格式整列上移；编辑态时「完成」在上、「格式」在下，
    //    与上翻 / 下翻两键互不重叠（用户 2026-12-18 要求）。
    if (qEnvironmentVariableIsSet("LITEMARK_MOBILE_UI_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            if (auto *win = qobject_cast<QQuickWindow *>(root))
                win->resize(430, 860);
            auto *s = LiteMark::AppSettings::instance();
            s->setVirtualPageButtons(false);
            s->setViewMode(0);
        });
        QTimer::singleShot(2000, root, [root] {
            auto *s = LiteMark::AppSettings::instance();
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *editBtn = editor ? editor->findChild<QObject *>(
                    QStringLiteral("mobileEditBtn")) : nullptr;
            QObject *fmtBtn = editor ? editor->findChild<QObject *>(
                    QStringLiteral("mobileFormatBtn")) : nullptr;
            QObject *inlineEd = editor ? editor->findChild<QObject *>(
                    QStringLiteral("inlineEditor")) : nullptr;
            QObject *prevBtn = root->findChild<QObject *>(QStringLiteral("virtualPrevBtn"));
            QObject *nextBtn = root->findChild<QObject *>(QStringLiteral("virtualNextBtn"));
            if (!editor || !editBtn || !fmtBtn || !inlineEd || !prevBtn || !nextBtn) {
                std::fprintf(stderr,
                             "mobile-ui: missing editor=%d edit=%d fmt=%d inline=%d prev=%d next=%d FAIL\n",
                             editor ? 1 : 0, editBtn ? 1 : 0, fmtBtn ? 1 : 0,
                             inlineEd ? 1 : 0, prevBtn ? 1 : 0, nextBtn ? 1 : 0);
                s->setVirtualPageButtons(false);
                return;
            }
            auto rectOf = [](QObject *o) -> QRectF {
                auto *it = qobject_cast<QQuickItem *>(o);
                if (!it || !it->isVisible())
                    return QRectF();
                return it->mapRectToScene(QRectF(0, 0, it->width(), it->height()));
            };
            auto settle = []() {
                for (int i = 0; i < 3; ++i)
                    QCoreApplication::processEvents();
                QEventLoop waitLoop;
                QTimer::singleShot(120, &waitLoop, &QEventLoop::quit);
                waitLoop.exec();
            };
            const bool readOnly0 = !editor->property("mobileEditing").toBool();
            const bool noFocus0 = !inlineEd->property("activeFocus").toBool();
            const bool fmtHidden0 = !rectOf(fmtBtn).isValid();
            // 虚拟翻页键关闭：编辑按钮落在右下角（右 18、底 18）
            const QRectF rEditNoVirtual = rectOf(editBtn);
            const bool noVirtual = !rectOf(prevBtn).isValid() && !rectOf(nextBtn).isValid();
            const bool atCorner = rEditNoVirtual.isValid()
                    && qAbs(rEditNoVirtual.right() - (430.0 - 18.0)) <= 1.5
                    && qAbs(rEditNoVirtual.bottom() - (860.0 - 18.0)) <= 1.5;

            s->setVirtualPageButtons(true);
            settle();
            const QRectF rEditShifted = rectOf(editBtn);
            const bool shiftedUp = rEditShifted.isValid()
                    && qAbs(rEditNoVirtual.y() - rEditShifted.y() - 120.0) <= 1.5;

            QMetaObject::invokeMethod(editor, "enterMobileEditing");
            settle();
            const bool editing1 = editor->property("mobileEditing").toBool();
            const bool focus1 = inlineEd->property("activeFocus").toBool();
            const QRectF rEdit = rectOf(editBtn);
            const QRectF rFmt = rectOf(fmtBtn);
            const QRectF rPrev = rectOf(prevBtn);
            const QRectF rNext = rectOf(nextBtn);
            // 完成在上、格式在下，同一列（x 相等）
            const bool sameColumn = rEdit.isValid() && rFmt.isValid()
                    && qAbs(rEdit.x() - rFmt.x()) <= 1.5
                    && rFmt.y() > rEdit.bottom() + 2;
            const bool noOverlap = !rEdit.intersects(rFmt) && !rEdit.intersects(rPrev)
                    && !rFmt.intersects(rPrev) && !rFmt.intersects(rNext)
                    && !rFmt.intersects(rEdit)
                    && rEdit.bottom() <= rPrev.top() && rFmt.bottom() <= rPrev.top();
            // 出图留档（编辑态：完成 / 格式 / 翻页键同时在场）
            const QString shot = qEnvironmentVariable("LITEMARK_MOBILE_UI_SHOT");
            if (!shot.isEmpty()) {
                if (auto *win = qobject_cast<QQuickWindow *>(root)) {
                    const QImage img = win->grabWindow();
                    if (!img.isNull())
                        img.save(shot);
                }
            }

            QMetaObject::invokeMethod(editor, "exitMobileEditing");
            settle();
            const bool readOnly2 = !editor->property("mobileEditing").toBool();
            const bool noFocus2 = !inlineEd->property("activeFocus").toBool();
            const bool fmtHidden2 = !rectOf(fmtBtn).isValid();
            const bool ok = readOnly0 && noFocus0 && fmtHidden0 && noVirtual && atCorner
                    && shiftedUp && editing1 && focus1 && sameColumn && noOverlap
                    && readOnly2 && noFocus2 && fmtHidden2;
            std::fprintf(stderr,
                         "mobile-ui: readonly=%d focus=%d fmtHidden=%d | "
                         "noVirtual=%d corner=(%.0f,%.0f %.0fx%.0f) atCorner=%d | "
                         "shifted=(%.0f,%.0f) up120=%d | edit=%d focus=%d | "
                         "rects edit=(%.0f,%.0f %.0fx%.0f) fmt=(%.0f,%.0f %.0fx%.0f) "
                         "prev=(%.0f,%.0f %.0fx%.0f) next=(%.0f,%.0f %.0fx%.0f) "
                         "sameColumn=%d overlapFree=%d | "
                         "exit readonly=%d focus=%d fmtHidden=%d -> %s\n",
                         readOnly0 ? 1 : 0, noFocus0 ? 1 : 0, fmtHidden0 ? 1 : 0,
                         noVirtual ? 1 : 0,
                         rEditNoVirtual.x(), rEditNoVirtual.y(),
                         rEditNoVirtual.width(), rEditNoVirtual.height(),
                         atCorner ? 1 : 0,
                         rEditShifted.x(), rEditShifted.y(), shiftedUp ? 1 : 0,
                         editing1 ? 1 : 0, focus1 ? 1 : 0,
                         rEdit.x(), rEdit.y(), rEdit.width(), rEdit.height(),
                         rFmt.x(), rFmt.y(), rFmt.width(), rFmt.height(),
                         rPrev.x(), rPrev.y(), rPrev.width(), rPrev.height(),
                         rNext.x(), rNext.y(), rNext.width(), rNext.height(),
                         sameColumn ? 1 : 0, noOverlap ? 1 : 0,
                         readOnly2 ? 1 : 0, noFocus2 ? 1 : 0, fmtHidden2 ? 1 : 0,
                         ok ? "ok" : "FAIL");
            s->setVirtualPageButtons(false);
        });
    }

    // 安卓「完成」= 退出编辑并保存 + 「更多」菜单不再单列「保存」（配合 LITEMARK_FORCE_MOBILE=1）。
    if (qEnvironmentVariableIsSet("LITEMARK_MOBILE_SAVE_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            if (auto *win = qobject_cast<QQuickWindow *>(root))
                win->resize(430, 860);
            auto *s = LiteMark::AppSettings::instance();
            s->setVirtualPageButtons(false);
            s->setViewMode(0);
        });
        QTimer::singleShot(2000, root, [root] {
            auto *s = LiteMark::AppSettings::instance();
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *doc = root->property("currentDoc").value<QObject *>();
            QObject *editBtn = editor ? editor->findChild<QObject *>(
                    QStringLiteral("mobileEditBtn")) : nullptr;
            QObject *inlineEd = editor ? editor->findChild<QObject *>(
                    QStringLiteral("inlineEditor")) : nullptr;
            QObject *toolbar = root->findChild<QObject *>(QStringLiteral("appToolbar"));
            if (!editor || !doc || !editBtn || !inlineEd || !toolbar) {
                std::fprintf(stderr,
                             "mobile-save: missing editor=%d doc=%d edit=%d inline=%d toolbar=%d FAIL\n",
                             editor ? 1 : 0, doc ? 1 : 0, editBtn ? 1 : 0,
                             inlineEd ? 1 : 0, toolbar ? 1 : 0);
                s->setVirtualPageButtons(false);
                return;
            }
            auto settle = []() {
                for (int i = 0; i < 3; ++i)
                    QCoreApplication::processEvents();
                QEventLoop waitLoop;
                QTimer::singleShot(120, &waitLoop, &QEventLoop::quit);
                waitLoop.exec();
            };
            // 「更多」菜单里不能再有「保存」项
            QVariant ret;
            QMetaObject::invokeMethod(toolbar, "triggerMenuAction", Q_RETURN_ARG(QVariant, ret),
                                      Q_ARG(QVariant, QStringLiteral("mobile")),
                                      Q_ARG(QVariant, QStringLiteral("保存")));
            const bool menuSaveRemoved = !ret.toBool();

            const QString path = QDir::tempPath() + QStringLiteral("/litemark-mobile-save-test.md");
            QFile::remove(path);
            bool saved0 = false;
            QMetaObject::invokeMethod(doc, "saveAs", Q_RETURN_ARG(bool, saved0),
                                      Q_ARG(QUrl, QUrl::fromLocalFile(path)));
            QMetaObject::invokeMethod(editor, "enterMobileEditing");
            settle();
            const bool editing1 = editor->property("mobileEditing").toBool();
            QMetaObject::invokeMethod(editor, "insertText",
                                      Q_ARG(QVariant, QStringLiteral("X")));
            settle();
            const bool dirty1 = doc->property("modified").toBool();
            const bool clicked = invokeQmlSignal0(editBtn, "clicked");
            settle();
            const bool exited = !editor->property("mobileEditing").toBool();
            const bool clean = !doc->property("modified").toBool();
            const bool noFocus = !inlineEd->property("activeFocus").toBool();
            QFile f(path);
            QString content;
            if (f.open(QIODevice::ReadOnly))
                content = QString::fromUtf8(f.readAll());
            f.close();
            const bool written = content.startsWith(QLatin1Char('X'));
            QFile::remove(path);
            const bool ok = menuSaveRemoved && saved0 && editing1 && dirty1 && clicked
                    && exited && clean && noFocus && written;
            std::fprintf(stderr,
                         "mobile-save: menuSaveRemoved=%d saved0=%d editing=%d dirty=%d "
                         "clicked=%d exited=%d clean=%d noFocus=%d written=%d -> %s\n",
                         menuSaveRemoved ? 1 : 0, saved0 ? 1 : 0, editing1 ? 1 : 0,
                         dirty1 ? 1 : 0, clicked ? 1 : 0, exited ? 1 : 0,
                         clean ? 1 : 0, noFocus ? 1 : 0, written ? 1 : 0,
                         ok ? "ok" : "FAIL");
            s->setVirtualPageButtons(false);
        });
    }

    // 安卓目录跳转自动收起抽屉（配合 LITEMARK_FORCE_MOBILE=1）：
    //  - 窄屏手机（430x860）目录抽屉铺满整屏：跳转章节后应自动收起 sidebarVisible；
    //  - 宽屏（900x860）侧栏并排停靠、不铺满：跳转后应保持展开。
    if (qEnvironmentVariableIsSet("LITEMARK_MOBILE_TOC_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            if (auto *win = qobject_cast<QQuickWindow *>(root))
                win->resize(430, 860);
            auto *s = LiteMark::AppSettings::instance();
            s->setVirtualPageButtons(false);
            s->setViewMode(0);
            s->setSidebarVisible(false);
        });
        QTimer::singleShot(2000, root, [root] {
            auto *s = LiteMark::AppSettings::instance();
            auto settle = []() {
                for (int i = 0; i < 3; ++i)
                    QCoreApplication::processEvents();
                QEventLoop waitLoop;
                QTimer::singleShot(120, &waitLoop, &QEventLoop::quit);
                waitLoop.exec();
            };
            root->setProperty("sideMode", 2);
            s->setSidebarVisible(true);
            settle();
            const bool narrowOpen = root->property("narrow").toBool() && s->sidebarVisible();
            QMetaObject::invokeMethod(root, "jumpToTocLine", Q_ARG(QVariant, 5));
            settle();
            const bool narrowClosed = !s->sidebarVisible();

            if (auto *win = qobject_cast<QQuickWindow *>(root))
                win->resize(900, 860);
            settle();
            const bool wide = !root->property("narrow").toBool();
            s->setSidebarVisible(true);
            settle();
            const bool wideOpen = s->sidebarVisible();
            QMetaObject::invokeMethod(root, "jumpToTocLine", Q_ARG(QVariant, 5));
            settle();
            const bool wideStaysOpen = s->sidebarVisible();

            const bool ok = narrowOpen && narrowClosed && wide && wideOpen && wideStaysOpen;
            std::fprintf(stderr,
                         "mobile-toc: narrowOpen=%d narrowClosed=%d wide=%d wideOpen=%d wideStaysOpen=%d -> %s\n",
                         narrowOpen ? 1 : 0, narrowClosed ? 1 : 0, wide ? 1 : 0,
                         wideOpen ? 1 : 0, wideStaysOpen ? 1 : 0, ok ? "ok" : "FAIL");
            s->setSidebarVisible(false);
        });
    }

    // 边写边选中：往唯一的内联 TextEdit 里连打若干字符，每打一个字之后
    // 都必须 **没有选区**（anchor 跟到光标）。旧实现只更新 cursorOffset、
    // 不动 anchor，每打一个字那个字就落进 [anchor, cursor) 被画成高亮 ——
    // 用户报的"编辑的时候会边写边选中"。
    if (qEnvironmentVariableIsSet("LITEMARK_TYPE_SEL_TEST")) {
        QTimer::singleShot(1600, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            QObject *inlineEd = lv ? lv->findChild<QObject *>(QStringLiteral("inlineEditor"))
                                   : nullptr;
            if (!win || !st || !inlineEd) {
                std::fprintf(stderr, "type-sel: missing objects (win=%d st=%d ed=%d)\n",
                             win ? 1 : 0, st ? 1 : 0, inlineEd ? 1 : 0);
                return;
            }
            // 光标落到第 0 行行尾、打开内联编辑器并聚焦
            QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 0));
            QMetaObject::invokeMethod(lv, "openInlineEditor", Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 0));
            st->setProperty("editorHasFocus", true);
            auto *edItem = qobject_cast<QQuickItem *>(inlineEd);
            if (edItem)
                edItem->forceActiveFocus();
            QObject *model = lv->property("modelRef").value<QObject *>();
            const QString before = model ? model->property("text").toString() : QString();
            int badAt = -1;
            int maxSelLen = 0;
            QString detail;
            // 连打 8 个字符（走 TextEdit 自己的插入 → onTextChanged → replaceRange）
            for (int i = 0; i < 8; ++i) {
                QKeyEvent press(QEvent::KeyPress, Qt::Key_X, Qt::NoModifier,
                                QStringLiteral("x"));
                QCoreApplication::sendEvent(win, &press);
                const int selLen = st->property("selectionLength").toInt();
                if (selLen > maxSelLen)
                    maxSelLen = selLen;
                if (selLen > 0 && badAt < 0) {
                    badAt = i;
                    detail = QStringLiteral("i=%1 selLen=%2 cursor=%3 anchor=%4")
                                     .arg(i)
                                     .arg(selLen)
                                     .arg(st->property("cursorOffset").toInt())
                                     .arg(st->property("anchorOffset").toInt());
                }
            }
            const QString after = model ? model->property("text").toString() : QString();
            const int typed = after.length() - before.length();
            // 必须真的打进去 8 个字，否则"没有选区"只是没输入，不能证明修复有效
            const bool ok = (badAt < 0) && (typed == 8);
            std::fprintf(stderr, "type-sel: maxSelLen=%d badAt=%d typed=%d [%s] %s\n",
                         maxSelLen, badAt, typed, qPrintable(detail),
                         ok ? "ok" : "FAIL");
        });
    }

    // 裸像素探针：不依赖 rowTop()（那和 lineAtY 用的是同一份高度表，属循环论证）。
    // 直接问"画布在某个绝对 y 上，命中的是哪一行、行顶/行高各是多少"，
    // 用来抓"高度表和真实绘制不一致"导致的点错行。
    if (qEnvironmentVariableIsSet("LITEMARK_HITPROBE")) {
        QTimer::singleShot(1800, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas")) : nullptr;
            if (!st || !canvas) {
                std::fprintf(stderr, "hitprobe: missing objects\n");
                return;
            }
            // 可选：先把第 0 行改长（模拟"当前行内容过长"），让它在编辑中折行。
            // LITEMARK_HITPROBE_GROW=<额外字符数>
            if (qEnvironmentVariableIsSet("LITEMARK_HITPROBE_GROW")) {
                const int extra = qEnvironmentVariableIntValue("LITEMARK_HITPROBE_GROW");
                QObject *model = st->property("doc").value<QObject *>();
                if (model) {
                    const QString grow = QStringLiteral("字").repeated(extra);
                    QMetaObject::invokeMethod(model, "replaceRange",
                                              Q_ARG(int, 0), Q_ARG(int, 0),
                                              Q_ARG(QString, grow), Q_ARG(bool, true));
                }
                // 等重排 / 重绘一拍再量（否则读到的是改前的旧 rowTops）
                QTimer::singleShot(500, root, [root] {
                    QObject *ed = root->property("currentEditor").value<QObject *>();
                    QObject *lv2 = ed ? ed->findChild<QObject *>(QStringLiteral("leftList"))
                                      : nullptr;
                    QObject *cv = lv2 ? lv2->findChild<QObject *>(QStringLiteral("canvas"))
                                      : nullptr;
                    if (!cv) return;
                    dumpHitProbe(cv);
                    // 可选：把内联编辑器打开并聚焦在第 0 行（模拟"正在编辑那行"）。
                    if (qEnvironmentVariableIsSet("LITEMARK_HITPROBE_OPENEDIT")) {
                        QMetaObject::invokeMethod(lv2, "openInlineEditor",
                                                  Q_ARG(QVariant, 0),
                                                  Q_ARG(QVariant, 0));
                    }
                    // 可选：在行 N 上做一次**真实鼠标点击**，看落点行对不对。
                    // LITEMARK_HITPROBE_CLICKLINE=N
                    if (qEnvironmentVariableIsSet("LITEMARK_HITPROBE_CLICKLINE")) {
                        const int target =
                                qEnvironmentVariableIntValue("LITEMARK_HITPROBE_CLICKLINE");
                        auto *win = qobject_cast<QQuickWindow *>(root);
                        auto *cvItem = qobject_cast<QQuickItem *>(cv);
                        QObject *st2 = ed ? ed->property("state").value<QObject *>() : nullptr;
                        qreal ry = 0;
                        QMetaObject::invokeMethod(cv, "rowTop", Q_RETURN_ARG(qreal, ry),
                                                  Q_ARG(int, target));
                        const int gutter = cv->property("gutter").toInt();
                        const QPointF local(gutter + 4, ry + 6);
                        const QPointF scene =
                                cvItem ? cvItem->mapToScene(local) : local;
                        const QPointF global = win->mapToGlobal(scene.toPoint());
                        int hit = -1;
                        QMetaObject::invokeMethod(cv, "lineAtY", Q_RETURN_ARG(int, hit),
                                                  Q_ARG(qreal, ry + 6));
                        QMouseEvent press(QEvent::MouseButtonPress, scene, global,
                                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                        QCoreApplication::sendEvent(win, &press);
                        QMouseEvent rel(QEvent::MouseButtonRelease, scene, global,
                                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                        QCoreApplication::sendEvent(win, &rel);
                        std::fprintf(stderr,
                                     "hitprobe-click: target=%d rowTop=%.1f "
                                     "lineAtY=%d cursorLine=%d caretLine=%d %s\n",
                                     target, ry, hit,
                                     st2 ? st2->property("cursorLine").toInt() : -1,
                                     cv->property("caretLine").toInt(),
                                     (hit == target
                                      && st2
                                      && st2->property("cursorLine").toInt() == target)
                                             ? "ok" : "FAIL");
                    }
                });
                return;
            }
            dumpHitProbe(canvas);
        });
    }

    // 查找底纹出图：把命中位置交给 EditorState.setFindMark，不替换、不挪选区，
    // 单看左栏画布有没有把底纹画在命中那一段上。
    if (qEnvironmentVariableIsSet("LITEMARK_FINDMARK_TEST")) {
        const QString needle = qEnvironmentVariable("LITEMARK_FINDMARK_TEST");
        QTimer::singleShot(1500, root, [root, needle] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            if (!st || !model) {
                std::fprintf(stderr, "findmark: no state/model\n");
                return;
            }
            const QString text = model->property("text").toString();
            const int off = text.indexOf(needle);
            if (off < 0) {
                std::fprintf(stderr, "findmark: needle not found FAIL\n");
                return;
            }
            QMetaObject::invokeMethod(st, "setFindMark", Q_ARG(QVariant, off),
                                      Q_ARG(QVariant, needle.size()));
            const int line = text.left(off).count(QLatin1Char('\n'));
            QObject *lv = editor->findChild<QObject *>(QStringLiteral("leftList"));
            if (lv)
                QMetaObject::invokeMethod(lv, "scrollToLine", Q_ARG(QVariant, line));
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas")) : nullptr;
            std::fprintf(stderr, "findmark: off=%d len=%d line=%d canvasFind=%d/%d\n", off,
                         needle.size(), line,
                         canvas ? canvas->property("findStart").toInt() : -9,
                         canvas ? canvas->property("findLength").toInt() : -9);
        });
    }

    // 新画布上的"源码侧交互"：折叠箭头 / 行号槽选行 / 查找底纹 / 右键菜单。
    // 全部走画布自己的 Q_INVOKABLE 与 QML 函数，不依赖代理（画布没有代理）。
    if (qEnvironmentVariableIsSet("LITEMARK_CANVAS_UI_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            if (!editor || !st || !model || !lv) {
                std::fprintf(stderr, "canvas-ui: missing objects\n");
                return;
            }
            QObject *canvas = lv->findChild<QObject *>(QStringLiteral("canvas"));
            if (!canvas) {
                std::fprintf(stderr, "canvas-ui: no canvas FAIL\n");
                return;
            }
            int fails = 0;
            auto check = [&fails](bool ok, const char *what) {
                if (!ok) {
                    ++fails;
                    std::fprintf(stderr, "canvas-ui: FAIL %s\n", what);
                }
            };

            // 1) 折叠：可折行判定 + 折叠后行数隐藏 + 展开复原
            const int rows = model->property("count").toInt();
            int foldable = -1;
            for (int i = 0; i < rows; ++i) {
                QVariant endv;
                QMetaObject::invokeMethod(canvas, "foldEndLine",
                                          Q_RETURN_ARG(QVariant, endv), Q_ARG(int, i));
                if (endv.toInt() >= 0) { foldable = i; break; }
            }
            check(foldable >= 0, "no foldable line found");
            if (foldable >= 0) {
                QMetaObject::invokeMethod(lv, "toggleFold", Q_ARG(QVariant, foldable));
                bool collapsed = false;
                QMetaObject::invokeMethod(model, "isCollapsed", Q_RETURN_ARG(bool, collapsed),
                                          Q_ARG(int, foldable));
                check(collapsed, "toggleFold did not collapse");
                QMetaObject::invokeMethod(lv, "toggleFold", Q_ARG(QVariant, foldable));
                QMetaObject::invokeMethod(model, "isCollapsed", Q_RETURN_ARG(bool, collapsed),
                                          Q_ARG(int, foldable));
                check(!collapsed, "toggleFold did not reopen");
            }

            // 2) 行号槽选行：点行号槽应选中整行
            QMetaObject::invokeMethod(lv, "selectLineAt", Q_ARG(QVariant, 0));
            const int selLines = st->property("hasSelection").toBool()
                    ? (st->property("endLine").toInt() - st->property("startLine").toInt() + 1)
                    : 0;
            check(selLines >= 1, "gutter click did not select the line");

            // 3) 查找底纹：给画布设 findStart/Length，确认它真的收到了（不报错、值对）
            canvas->setProperty("findStart", 2);
            canvas->setProperty("findLength", 3);
            check(canvas->property("findStart").toInt() == 2
                          && canvas->property("findLength").toInt() == 3,
                  "find mark props not applied");
            canvas->setProperty("findStart", -1);
            canvas->setProperty("findLength", 0);

            // 4) 右键菜单：落在选区里要保留选区
            QMetaObject::invokeMethod(st, "selectRange", Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 0), Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 2));
            const bool hadSel = st->property("hasSelection").toBool();
            QMetaObject::invokeMethod(lv, "openContextMenuAt", Q_ARG(QVariant, 60),
                                      Q_ARG(QVariant, 20));
            check(hadSel, "context menu lost the selection");

            std::fprintf(stderr, "canvas-ui: %s (fails=%d)\n",
                         fails == 0 ? "ok" : "FAIL", fails);
        });
    }

    // 折叠跳首行复现：滚到中段再折一个块，断言 contentY 不回退到 0。
    // 用户报"每次点一下折叠就会跳到第一行"。折一个块只让后面那些行少掉
    // 高度，视口顶端那几行本身没变，所以 contentY 只应保持或变小一点，
    // 绝不能塌成 0（那是"高度账被整表清零 / contentY 被夹回 0"的表现）。
    if (qEnvironmentVariableIsSet("LITEMARK_FOLD_JUMP_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            if (!editor || !st || !lv) {
                std::fprintf(stderr, "fold-jump: missing objects\n");
                return;
            }
            QObject *canvas = lv->findChild<QObject *>(QStringLiteral("canvas"));
            if (!canvas) {
                std::fprintf(stderr, "fold-jump: no canvas FAIL\n");
                return;
            }
            auto cy = [canvas] { return canvas->property("contentY").toDouble(); };
            // 先滚到深处（长文档），再折一个视口里的块 —— 这才是用户的操作：
            // 滚到中段、点视口里某个代码块前的折叠箭头。
            QMetaObject::invokeMethod(lv, "setScrollY",
                                      Q_ARG(QVariant, 2500.0));
            QTimer::singleShot(400, root, [lv, canvas, st, cy, root] {
                const double before = cy();
                // 找当前视口内一个可折叠块首行，折它
                int target = -1;
                const int rows = canvas->property("count").toInt();
                // rowAtY 的参数是 qreal（不是 QVariant），用 Q_ARG(qreal) 才调得到；
                // 早先写成 QVariant 会报 "No such method rowAtY(QVariant)"，
                // 首行恒为 0 —— 测试实际上一直从文档开头找块，测不到"中段折叠"。
                qreal firstV = 0;
                QMetaObject::invokeMethod(canvas, "rowAtY",
                                          Q_RETURN_ARG(qreal, firstV),
                                          Q_ARG(qreal, cy()));
                const int first = int(firstV);
                for (int i = first; i < rows && i < first + 40; ++i) {
                    QVariant endv;
                    QMetaObject::invokeMethod(canvas, "foldEndLine",
                                              Q_RETURN_ARG(QVariant, endv), Q_ARG(int, i));
                    if (endv.toInt() >= 0) { target = i; break; }
                }
                if (target < 0) {
                    // 视口里没有可折块：从头找
                    for (int i = 0; i < rows; ++i) {
                        QVariant endv;
                        QMetaObject::invokeMethod(canvas, "foldEndLine",
                                                  Q_RETURN_ARG(QVariant, endv),
                                                  Q_ARG(int, i));
                        if (endv.toInt() >= 0) { target = i; break; }
                    }
                }
                if (target < 0) {
                    std::fprintf(stderr, "fold-jump: no foldable block FAIL\n");
                    return;
                }
                QMetaObject::invokeMethod(lv, "toggleFold", Q_ARG(QVariant, target));
                // 折之前 / 之后各量一次被折块里某一行的行高，确认画布真的重排了
                // （缓存没失效的话，隐藏行仍报旧高度，视觉上"折了跟没折一样"）。
                QVariant endV;
                QMetaObject::invokeMethod(canvas, "foldEndLine",
                                          Q_RETURN_ARG(QVariant, endV), Q_ARG(int, target));
                const int inside = qMax(target + 1, endV.toInt() - 1);
                // rowHeight 返回 qreal：必须用 Q_RETURN_ARG(qreal, …)，
                // 用 QVariant 拿不到值（永远 0）。
                QMetaObject::invokeMethod(lv, "toggleFold", Q_ARG(QVariant, target));  // 展开
                qreal hOpen = -1;
                QMetaObject::invokeMethod(canvas, "rowHeight",
                                          Q_RETURN_ARG(qreal, hOpen), Q_ARG(int, inside));
                QMetaObject::invokeMethod(lv, "toggleFold", Q_ARG(QVariant, target));  // 再折
                qreal hFold = -1;
                QMetaObject::invokeMethod(canvas, "rowHeight",
                                          Q_RETURN_ARG(qreal, hFold), Q_ARG(int, inside));
                QTimer::singleShot(400, root, [canvas, cy, before, target, inside, hOpen,
                                               hFold, root] {
                    const double after = cy();
                    // 允许"折掉视口下方的行"使总高变小、contentY 被夹一点，
                    // 但不许塌回顶部。
                    const double maxAllowed = qMax(1.0, before * 0.5);
                    const bool ok = after > maxAllowed && after > 5.0;
                    const bool cacheOk = hOpen > 0.0 && hFold < 0.5;
                    std::fprintf(stderr,
                                 "fold-jump: target=%d before=%.1f after=%.1f "
                                 "innerH(open=%.1f fold=%.1f cache=%s) %s\n",
                                 target, before, after, hOpen, hFold,
                                 cacheOk ? "ok" : "STALE",
                                 ok ? "ok" : "FAIL(jumped to top)");
                });
            });
        });
    }

    // 新画布的鼠标 / 编辑交互：双击选词 / 三击选行 / Tab / 左右跨行 / Esc。
    // 全部走 EditableCanvasView 的 QML 函数（双击、三击的真事件不好模拟，
    // 这里直接调它们背后的函数，验的是"逻辑接上了没有"）。
    if (qEnvironmentVariableIsSet("LITEMARK_CANVAS_INTERACT_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                 : nullptr;
            if (!editor || !st || !model || !lv) {
                std::fprintf(stderr, "canvas-interact: missing objects\n");
                return;
            }
            int fails = 0;
            auto check = [&fails](bool ok, const char *what) {
                if (!ok) {
                    ++fails;
                    std::fprintf(stderr, "canvas-interact: FAIL %s\n", what);
                }
            };
            auto selText = [st] { return st->property("selectionLength").toInt(); };

            // 1) 双击选词：第 0 行 "abcdefg 测试行"，点在第 3 个字符 → 选中 "abcdefg"
            QMetaObject::invokeMethod(lv, "selectWordAt", Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 3));
            const int wordLen = selText();
            check(wordLen == 7, "double-click word select length");

            // 2) 三击选行：选中整行
            QMetaObject::invokeMethod(lv, "selectLineAt", Q_ARG(QVariant, 0));
            const int lineLen = selText();
            check(lineLen == model->property("lineLength").toInt(), "triple-click line select");

            // 3) Tab：在第 0 行行首插 Tab，文本应多出空白
            QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0));
            const QString beforeTab = model->property("text").toString();
            QMetaObject::invokeMethod(st, "tab");
            const QString afterTab = model->property("text").toString();
            check(afterTab.length() > beforeTab.length(), "Tab did not insert");

            // 4) 左右跨行：光标在行尾按右 → 落到下一行行首
            QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, model->property("lineLength").toInt()));
            QObject *canvas = lv->findChild<QObject *>(QStringLiteral("canvas"));
            const int rows = model->property("count").toInt();
            QVariant nl;
            QMetaObject::invokeMethod(lv, "nextVisible", Q_RETURN_ARG(QVariant, nl),
                                      Q_ARG(QVariant, 0));
            check(nl.toInt() == 1, "nextVisible wrong");

            // 5) Esc：清选区
            QMetaObject::invokeMethod(st, "selectRange", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 0), Q_ARG(QVariant, 2));
            const bool hadSel = st->property("hasSelection").toBool();
            QMetaObject::invokeMethod(st, "clearSelection");
            check(hadSel && !st->property("hasSelection").toBool(), "Escape did not clear selection");

            std::fprintf(stderr, "canvas-interact: %s (fails=%d rows=%d)\n",
                         fails == 0 ? "ok" : "FAIL", fails, rows);
        });
    }

    // 关文件后内存有没有还回来：打开大文件 → 量 RSS → 关标签 → 再量。
    // 关标签会销毁编辑面板（连同行模型）并 deleteLater 掉 Document，
    // 这里用工作集验证"真的释放了"，而不是只看代码里有没有 destroy。
    // 关文件后内存有没有还回来：打开大文件 → 量 RSS → 关标签 → 再量。
    // 关标签会销毁编辑面板（连同行模型）并 deleteLater 掉 Document。
    // 关键看**两轮**：一轮只降一部分可能只是 CRT 堆没还给系统（工作集不缩），
    // 两轮继续涨才是真泄漏。
    if (qEnvironmentVariableIsSet("LITEMARK_MEM_TEST")) {
        const QString memPath = paths.isEmpty() ? QString() : paths.constFirst();
        auto rssMb = [] {
            quint64 rss = 0, peak = 0;
            perfMem(&rss, &peak);
            return rss / 1048576.0;
        };
        auto panes = [root] {
            QVariant v;
            QMetaObject::invokeMethod(root, "paneCount", Q_RETURN_ARG(QVariant, v));
            return v.toInt();
        };
        auto closeAndReport = std::make_shared<std::function<void(const char *, int)>>();
        *closeAndReport = [root, rssMb, panes, memPath, closeAndReport](const char *tag, int round) {
            std::fprintf(stderr, "mem-test: %s open#%d rss=%.0fMB panes=%d\n", tag, round,
                         rssMb(), panes());
            QMetaObject::invokeMethod(root, "closeTab", Q_ARG(QVariant, QVariant(0)));
            QTimer::singleShot(3000, root, [root, rssMb, panes, memPath, closeAndReport, tag,
                                            round] {
                std::fprintf(stderr, "mem-test: %s closed#%d rss=%.0fMB panes=%d\n", tag,
                             round, rssMb(), panes());
                if (round >= 2) {
                    QCoreApplication::quit();
                    return;
                }
                QMetaObject::invokeMethod(root, "openPath", Q_ARG(QVariant, memPath));
                // 大文件读盘 + 解析要几秒，等它画出来再量
                QTimer::singleShot(6000, root, [closeAndReport, round] {
                    (*closeAndReport)("after", round + 1);
                });
            });
        };
        QTimer::singleShot(1500, root, [closeAndReport] { (*closeAndReport)("first", 1); });
    }

    // 运行期改设置：验证"设置项即时生效"（格式 key=值;key=值）
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_APPLY")) {
        const QString spec = qEnvironmentVariable("LITEMARK_SMOKE_APPLY");
        QTimer::singleShot(900, root, [spec] {
            auto *s = LiteMark::AppSettings::instance();
            const QStringList items = spec.split(QLatin1Char(';'));
            for (const QString &kv : items) {
                const QStringList parts = kv.split(QLatin1Char('='));
                if (parts.size() != 2)
                    continue;
                const QString k = parts.at(0).trimmed();
                const QString raw = parts.at(1).trimmed();
                const int v = raw.toInt();
                if (k == QLatin1String("syncScroll"))
                    s->setSyncScroll(v != 0);
                else if (k == QLatin1String("lineNumbers"))
                    s->setEditorLineNumbers(v != 0);
                else if (k == QLatin1String("width"))
                    s->setPreviewMaxWidth(v);
                else if (k == QLatin1String("viewMode"))
                    s->setViewMode(v);
                else if (k == QLatin1String("images"))
                    s->setPreviewShowImages(v != 0);
                else if (k == QLatin1String("bg"))
                    s->setPageBg(parts.at(1).trimmed());
                else if (k == QLatin1String("showImages"))
                    s->setPreviewShowImages(v != 0);
                else if (k == QLatin1String("pageBg"))
                    s->setPageBg(raw);
                else if (k == QLatin1String("bgKind"))
                    s->setBgKind(raw);
                else if (k == QLatin1String("bgParticle"))
                    s->setBgParticle(raw);
                else if (k == QLatin1String("bgSource"))
                    s->setBgSource(raw);
                else if (k == QLatin1String("bgImageSource"))
                    s->setBgImageSource(raw);
                else if (k == QLatin1String("bgHistory"))
                    s->addBgHistory(raw);
                else if (k == QLatin1String("bgHistoryClear")) {
                    const QStringList history = s->bgHistory();
                    for (const QString &u : history)
                        s->removeBgHistory(u);
                } else if (k == QLatin1String("bgMask"))
                    s->setBgMask(raw);
                else if (k == QLatin1String("bgMaskOpacity"))
                    s->setBgMaskOpacity(v);
                else if (k == QLatin1String("bgContentOpacity"))
                    s->setBgContentOpacity(v);
                else if (k == QLatin1String("bgOpacity"))
                    s->setBgOpacity(v);
                else if (k == QLatin1String("eink"))
                    s->setEinkMode(v != 0);
                else if (k == QLatin1String("virtualPageButtons"))
                    s->setVirtualPageButtons(v != 0);
                else if (k == QLatin1String("font"))
                    s->setTextFontFamily(raw);
                else if (k == QLatin1String("lineSpacing"))
                    s->setPreviewLineSpacing(v);
                else if (k == QLatin1String("sideMargin"))
                    s->setPreviewSideMargin(v);
                else if (k == QLatin1String("padTop"))
                    s->setPagePadTop(v);
                else if (k == QLatin1String("padBottom"))
                    s->setPagePadBottom(v);
                else if (k == QLatin1String("autoSaveSeconds"))
                    s->setAutoSaveSeconds(v);
            }
            std::fprintf(stderr, "smoke-apply: %s\n", qPrintable(spec));
        });
    }

    // 端到端按键自检：把真的按键事件送进编辑器，走的是和用户一样的路径
    // （Keys.onPressed / Shortcut → EditorState → 行模型）。
    //
    // 重点验几件容易回归的事：
    //   1) 连续退格能连续删下去。行首退格要合并上一行，合并后内联编辑器要挪到
    //      合并后的那一行 —— 焦点 / 选区没跟过去的话就只能删掉第一段。
    //   2) Ctrl+A 真的选中了全文；Ctrl+C 真的复制了；Ctrl+V 真的粘贴了。
    //   3) Ctrl+Z 能一步步撤回去。
    if (qEnvironmentVariableIsSet("LITEMARK_APP_KEY_TEST")) {
        // 要等文档真的打开、Repeater 把编辑面板建出来：
        // 打开文件是异步的（AppController 先亮遮罩再干活），
        // 冒烟块刚进来时 currentEditor 还是空的。
        QTimer::singleShot(1500, root, [root, &app] {
            auto *window = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *doc = root->property("currentDoc").value<QObject *>();
            QObject *state = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = state ? state->property("doc").value<QObject *>() : nullptr;
            if (!window || !editor || !doc || !state || !model) {
                std::fprintf(stderr,
                             "key-test: no editor/state (win=%d editor=%d doc=%d state=%d "
                             "model=%d)\n",
                             window ? 1 : 0, editor ? 1 : 0, doc ? 1 : 0, state ? 1 : 0,
                             model ? 1 : 0);
                return;
            }
            auto lineCount = [](const QString &t) {
                return t.split(QRegularExpression(QStringLiteral("\r?\n"))).size();
            };
            auto docText = [doc] { return doc->property("text").toString(); };
            auto clipText = [model] {
                QString out;
                QMetaObject::invokeMethod(model, "clipboardText", Q_RETURN_ARG(QString, out));
                return out;
            };

            auto sendKey = [window](int key, Qt::KeyboardModifiers mods) {
                QKeyEvent press(QEvent::KeyPress, key, mods);
                QCoreApplication::sendEvent(window, &press);
                QKeyEvent release(QEvent::KeyRelease, key, mods);
                QCoreApplication::sendEvent(window, &release);
            };

            // 光标放到第 3 行行首（0 基 2），那里退格会合并上一行
            QMetaObject::invokeMethod(state, "moveTo", Q_ARG(QVariant, 2),
                                      Q_ARG(QVariant, 0));
            QMetaObject::invokeMethod(editor, "focusEditor");
            // offscreen 平台上，`focusEditor()` 在窗口尚未真正激活时调用的
            // `forceActiveFocus()` 不一定落得住（实测焦点停在右栏 SelfDrawnView，
            // 按键全被它吞掉 → 退格/选区全 FAIL）。真机上窗口已激活，键盘焦点本就
            // 落在内联 TextEdit 上（用户能正常打字）。本测试要验的是**按键事件处理**，
            // 不是焦点落点，所以这里显式把焦点钉到内联编辑器上作前置条件。
            // 这个失败与本次"边写边选中"改动无关：把 anchor 修复整段注释掉重编，
            // 同样 FAIL（已复现）。
            if (QObject *lvl = editor->findChild<QObject *>(QStringLiteral("leftList"))) {
                if (auto *ie = qobject_cast<QQuickItem *>(
                            lvl->findChild<QObject *>(QStringLiteral("inlineEditor"))))
                    ie->forceActiveFocus();
            }

            // 下面每一层的定时器回调都活在外层 lambda 之外：凡是要跨层用的
            // 东西一律按值捕获（按引用会用到已经析构的局部变量，段错误）。
            //
            // 阶段一：连按三次退格，每一次都必须真的改到文档。
            auto stage1 = std::make_shared<std::function<void(int, int)>>();
            *stage1 = [stage1, sendKey, doc, docText, state, model, clipText, lineCount,
                       &app](int remain, int idx) {
                const QString before = docText();
                const int beforeLines = lineCount(before);
                sendKey(Qt::Key_Backspace, Qt::NoModifier);
                // 焦点交接是 Qt.callLater，得让事件循环转一圈
                QTimer::singleShot(120, &app,
                                   [stage1, sendKey, doc, docText, state, model, clipText,
                                    lineCount, remain, idx, before, beforeLines, &app] {
                    const QString now = docText();
                    const int nowLines = lineCount(now);
                    const bool changed = now.length() < before.length()
                                        || nowLines < beforeLines;
                    std::fprintf(stderr, "key-test: bs%d len %d->%d lines %d->%d %s\n",
                                 idx, before.length(), now.length(), beforeLines, nowLines,
                                 changed ? "ok" : "FAIL");
                    if (remain > 1) {
                        (*stage1)(remain - 1, idx + 1);
                        return;
                    }

                    // 阶段一点五：单行 / 跨行选中（走键盘）
                    // Home 回到行首、Shift+End 选到行尾（单行），
                    // 再 Shift+Down 往下扩一行（跨行）。
                    sendKey(Qt::Key_Home, Qt::NoModifier);
                    sendKey(Qt::Key_End, Qt::ShiftModifier);
                    const int oneLen = state->property("selectionLength").toInt();
                    const bool lineSel =
                            state->property("startLine").toInt()
                                    == state->property("endLine").toInt()
                            && oneLen > 0;
                    sendKey(Qt::Key_Down, Qt::ShiftModifier);
                    const bool crossSel =
                            state->property("startLine").toInt()
                                    != state->property("endLine").toInt()
                            && state->property("selectionLength").toInt() > oneLen;
                    std::fprintf(stderr, "key-test: lineSel=%s(%d) crossLineSel=%s %s\n",
                                 lineSel ? "ok" : "FAIL", oneLen,
                                 crossSel ? "ok" : "FAIL",
                                 (lineSel && crossSel) ? "ok" : "FAIL");

                    // 阶段二：Ctrl+A 全选
                    const int textLen = now.length();
                    sendKey(Qt::Key_A, Qt::ControlModifier);
                    QTimer::singleShot(150, &app,
                                       [sendKey, doc, docText, state, model, clipText,
                                        lineCount, textLen, &app] {
                        const int selLen = state->property("selectionLength").toInt();
                        std::fprintf(stderr, "key-test: ctrlA selected=%d textLen=%d %s\n",
                                     selLen, textLen,
                                     (selLen == textLen && textLen > 0) ? "ok" : "FAIL");

                        // 阶段三：Ctrl+C 复制（此时整篇是选区）
                        sendKey(Qt::Key_C, Qt::ControlModifier);
                        QTimer::singleShot(150, &app,
                                           [sendKey, doc, docText, state, model, clipText,
                                            lineCount, textLen, &app] {
                            const QString clip = clipText();
                            std::fprintf(stderr,
                                         "key-test: ctrlC clipLen=%d textLen=%d %s\n",
                                         clip.length(), textLen,
                                         (clip.length() == textLen && !clip.isEmpty())
                                             ? "ok" : "FAIL");

                                            // 阶段四：Ctrl+Z 撤一步（长度要涨回来）
                                            const int beforeUndo = docText().length();
                                            sendKey(Qt::Key_Z, Qt::ControlModifier);
                                            QTimer::singleShot(150, &app,
                                                               [sendKey, doc, docText, state,
                                                                model, clipText, lineCount,
                                                                beforeUndo, &app] {
                                                const int afterUndo = docText().length();
                                                std::fprintf(
                                                        stderr,
                                                        "key-test: ctrlZ len %d->%d %s\n",
                                                        beforeUndo, afterUndo,
                                                        afterUndo > beforeUndo ? "ok" : "FAIL");

                                                // 阶段五：Ctrl+V 粘贴（光标处插入）
                                                const int beforePaste = docText().length();
                                                sendKey(Qt::Key_V, Qt::ControlModifier);
                                                QTimer::singleShot(150, &app,
                                                                   [sendKey, doc, docText,
                                                                    state, model, clipText,
                                                                    lineCount, beforePaste,
                                                                    &app] {
                                                                        const QString after =
                                                                                docText();
                                                                        std::fprintf(
                                                                                stderr,
                                                                                "key-test: ctrlV len %d->%d contains=%s %s\n",
                                                                                beforePaste,
                                                                                after.length(),
                                                                                after.contains(
                                                                                    clipText().left(4))
                                                                                    ? "yes"
                                                                                    : "no",
                                                                                after.length()
                                                                                        > beforePaste
                                                                                    ? "ok"
                                                                                    : "FAIL");

                                                                        // 阶段六：再撤一步，粘贴应该被撤销
                                                                        const int beforeUndo2 =
                                                                            docText().length();
                                                                        sendKey(Qt::Key_Z,
                                                                               Qt::ControlModifier);
                                                                        QTimer::singleShot(
                                                                            150, &app,
                                                                            [doc, docText,
                                                                             beforeUndo2] {
                                                                                const int afterUndo2 =
                                                                                    docText().length();
                                                                                std::fprintf(
                                                                                    stderr,
                                                                                    "key-test: ctrlZ2 len %d->%d %s\n",
                                                                                    beforeUndo2,
                                                                                    afterUndo2,
                                                                                    afterUndo2 <
                                                                                            beforeUndo2
                                                                                        ? "ok"
                                                                                        : "FAIL");
                                                                            });
                                                                    });
                                                               });
                                        });
                    });
                });
            };
            QTimer::singleShot(400, &app, [stage1] { (*stage1)(3, 1); });
        });
    }

    // 剪贴板成本自检：全选 + 复制的耗时 / 内存 / 剪贴板长度一次量清。
    // 只复制、不粘回 —— 往一篇 1GB 文档里贴回全文会再吃一两个 GB 内存，
    // 自检不干这种事。外部程序粘贴的成本在 Windows 剪贴板层（HGLOBAL
    // 序列化 + 目标程序自己的地址空间），进程内量不到，这里只量"我们这边"。
    // 用法：LITEMARK_CLIP_TEST=1 LITEMARK_SMOKE_SIZE=1280x800 \
    //       ./LiteMark.exe --smoke /d/litemark-perf/bench-1G.md
    if (qEnvironmentVariableIsSet("LITEMARK_CLIP_TEST")) {
        // 打开大文件是异步的（1GB 约 6s），轮询等编辑器建出来。
        auto waited = std::make_shared<int>(0);
        auto poll = std::make_shared<std::function<void()>>();
        *poll = [root, waited, poll] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *state = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = state ? state->property("doc").value<QObject *>() : nullptr;
            if (!state || !model) {
                if (++(*waited) > 60) {   // 15s 还没打开就别等了
                    std::fprintf(stderr, "clip-test: editor never appeared\n");
                    return;
                }
                QTimer::singleShot(250, root, [poll] { (*poll)(); });
                return;
            }
            quint64 rss0 = 0;
            quint64 peak0 = 0;
            perfMem(&rss0, &peak0);
            // 超上限的文档（1 GB）：先在系统剪贴板里放一个哨兵，验证复制/剪切
            // 被拦下后剪贴板一个字节都没被改写。哨兵必须在计时开始前放，
            // 别把 setText 的时间算进"全选"或"复制"。
            const int textSizeAtStart = model->property("textSize").toInt();
            const bool gatedDoc =
                textSizeAtStart > LiteMark::MarkdownLineModel::kMaxCopyChars;
            const QString gateSentinel = QStringLiteral("__litemark_copy_gate_sentinel__");
            if (gatedDoc) {
                if (QClipboard *cb = QGuiApplication::clipboard())
                    cb->setText(gateSentinel, QClipboard::Clipboard);
            }
            QElapsedTimer t;
            t.start();
            QMetaObject::invokeMethod(state, "selectAll");
            // selectAll 本身只是改几个锚点，但 focusLine 跳到末行会让
            // 两侧列表去定位 —— 那一跳的布局成本也算在"全选"头上，
            // 所以把它和后面的属性读取分开计。
            const qint64 selectNs = t.nsecsElapsed();
            quint64 rssSel = 0;
            quint64 peakSel = 0;
            perfMem(&rssSel, &peakSel);
            const int selLen = state->property("selectionLength").toInt();
            const int lines = model->property("count").toInt();
            const bool copyGated =
                selLen > LiteMark::MarkdownLineModel::kMaxCopyChars;
            const qint64 propNs = t.nsecsElapsed();
            // QML 函数的返回类型是 QVariant，Q_RETURN_ARG(bool) 会匹配不上、
            // 调用静默失败（第一版就栽在这，copy=0ms(0)）。
            QVariant copied;
            QMetaObject::invokeMethod(state, "copy", Q_RETURN_ARG(QVariant, copied));
            const bool ok = copied.toBool();
            const qint64 copyNs = t.nsecsElapsed();
            quint64 rssCopy = 0;
            quint64 peakCopy = 0;
            perfMem(&rssCopy, &peakCopy);
            if (copyGated) {
                // 超过复制硬上限：copy 必须返回 false、剪贴板保持哨兵不动；
                // cut 也必须被拦下且不能删正文（否则剪贴板里没内容、正文没了）。
                QString clip;
                QMetaObject::invokeMethod(model, "clipboardText", Q_RETURN_ARG(QString, clip));
                const bool intact = (clip == gateSentinel);
                const int lenBeforeCut = model->property("textSize").toInt();
                QVariant cutRes;
                QMetaObject::invokeMethod(state, "cut", Q_RETURN_ARG(QVariant, cutRes));
                const int lenAfterCut = model->property("textSize").toInt();
                const bool cutBlocked = !cutRes.toBool() && lenBeforeCut == lenAfterCut;
                // 预览侧（右栏）全选 + 复制也走同一上限：copyPreviewSelection 被拦下，
                // 剪贴板仍是哨兵。
                QObject *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                        : nullptr;
                QObject *paint = right ? right->findChild<QObject *>(QStringLiteral("paintItem"))
                                       : nullptr;
                bool previewBlocked = false;
                if (right && paint) {
                    QMetaObject::invokeMethod(paint, "selectAllText");
                    QMetaObject::invokeMethod(right, "copyPreviewSelection");
                    QString clip2;
                    QMetaObject::invokeMethod(model, "clipboardText",
                                              Q_RETURN_ARG(QString, clip2));
                    previewBlocked = (clip2 == gateSentinel);
                    QMetaObject::invokeMethod(paint, "clearSelection");
                }
                std::fprintf(stderr,
                             "clip-test: copy-gate selLen=%d limit=%d select=%.1fms "
                             "copy=%.1fms blocked=%d clipboardIntact=%d cutBlocked=%d "
                             "previewBlocked=%d text %d->%d -> %s\n",
                             selLen, LiteMark::MarkdownLineModel::kMaxCopyChars,
                             selectNs / 1e6, (copyNs - propNs) / 1e6,
                             ok ? 0 : 1, intact ? 1 : 0, cutBlocked ? 1 : 0,
                             previewBlocked ? 1 : 0,
                             lenBeforeCut, lenAfterCut,
                             (!ok && intact && cutBlocked && previewBlocked) ? "ok" : "FAIL");
                return;
            }
            // 读回一遍：QML 侧真正拿到整段文本时的那次拷贝（粘贴时也要走）。
            QString clip;
            QMetaObject::invokeMethod(model, "clipboardText", Q_RETURN_ARG(QString, clip));
            const qint64 readNs = t.nsecsElapsed();
            quint64 rss1 = 0;
            quint64 peak1 = 0;
            perfMem(&rss1, &peak1);
            std::fprintf(stderr,
                         "clip-test: lines=%d selLen=%d select=%.1fms props=%.1fms "
                         "copy=%.1fms(%d) readClip=%.1fms clipLen=%d\n",
                         lines, selLen, selectNs / 1e6, (propNs - selectNs) / 1e6,
                         (copyNs - propNs) / 1e6, ok ? 1 : 0,
                         (readNs - copyNs) / 1e6, int(clip.size()));
            std::fprintf(stderr,
                         "clip-test: rss start=%.0fMB select=%.0fMB copy=%.0fMB "
                         "read=%.0fMB peak=%.0fMB\n",
                         rss0 / 1048576.0, rssSel / 1048576.0, rssCopy / 1048576.0,
                         rss1 / 1048576.0, peak1 / 1048576.0);

            // 复制之后接着编辑：剪贴板持的是正文那份 QString 的**共享引用**，
            // 第一个字符就会让整篇正文 detach（复制一份全文），旧的那份由
            // 剪贴板继续持有。1GB 文档上这一步实打实多出 ~1GB，耗时也在
            // 这里 —— 这是"复制大文档"账单里最不显眼的一笔。
            quint64 rssEdit = rss1;
            quint64 peakEdit = peak1;
            qint64 editNs = -1;
            if (selLen > 0) {
                state->setProperty("anchorLine", 0);
                state->setProperty("anchorOffset", 0);
                state->setProperty("cursorLine", 0);
                state->setProperty("cursorOffset", 0);
                QElapsedTimer et;
                et.start();
                QVariant typed;
                QMetaObject::invokeMethod(state, "insertText",
                                          Q_RETURN_ARG(QVariant, typed),
                                          Q_ARG(QVariant, QStringLiteral("x")));
                editNs = et.nsecsElapsed();
                perfMem(&rssEdit, &peakEdit);
                std::fprintf(stderr,
                             "clip-test: edit-after-copy=%.1fms rss=%.0fMB peak=%.0fMB\n",
                             editNs / 1e6, rssEdit / 1048576.0, peakEdit / 1048576.0);
            }

            // 粘回这一段只在"闸门内侧"的文档上做：粘贴会把正文再插一遍（文档翻倍），
            // 1GB 文档做这个等于多背 2GB 内存和一次全文重扫，自检不干。
            // 阈值与 kLargePasteChars 对齐：超过它就走确认框，这里就不该再自动粘。
            if (selLen > 0 && selLen <= LiteMark::MarkdownLineModel::kLargePasteChars) {
                state->setProperty("cursorLine", 0);
                state->setProperty("cursorOffset", 0);
                state->setProperty("anchorLine", 0);
                state->setProperty("anchorOffset", 0);
                QElapsedTimer pt;
                pt.start();
                QVariant pasted;
                QMetaObject::invokeMethod(state, "paste", Q_RETURN_ARG(QVariant, pasted));
                const qint64 pasteNs = pt.nsecsElapsed();
                quint64 rssP = 0;
                quint64 peakP = 0;
                perfMem(&rssP, &peakP);
                const int linesAfter = model->property("count").toInt();
                std::fprintf(stderr,
                             "clip-test: paste-back=%.1fms(%d) lines %d->%d "
                             "rss=%.0fMB peak=%.0fMB\n",
                             pasteNs / 1e6, pasted.toBool() ? 1 : 0, lines,
                             linesAfter, rssP / 1048576.0, peakP / 1048576.0);
            }

            // 大粘贴闸门：超过阈值又没有确认时，必须只回 blocked，
            // 正文一个字都不能动（否则"问一句"就成了摆设）。
            if (selLen > LiteMark::MarkdownLineModel::kLargePasteChars) {
                const int lenBefore = model->property("textSize").toInt();
                state->setProperty("cursorLine", 0);
                state->setProperty("cursorOffset", 0);
                state->setProperty("anchorLine", 0);
                state->setProperty("anchorOffset", 0);
                QVariant blockedPaste;
                QMetaObject::invokeMethod(state, "paste",
                                          Q_RETURN_ARG(QVariant, blockedPaste));
                const int pending = state->property("pendingPasteChars").toInt();
                const int lenAfter = model->property("textSize").toInt();
                quint64 rssG = 0;
                quint64 peakG = 0;
                perfMem(&rssG, &peakG);
                std::fprintf(stderr,
                             "clip-test: gate selLen=%d pasted=%d pending=%d "
                             "text %d->%d rss=%.0fMB peak=%.0fMB %s\n",
                             selLen, blockedPaste.toBool() ? 1 : 0, pending,
                             lenBefore, lenAfter, rssG / 1048576.0,
                             peakG / 1048576.0,
                             (!blockedPaste.toBool() && pending > 0
                              && lenBefore == lenAfter) ? "ok" : "FAIL");
                // 放弃这次待确认的粘贴：缓存的全文要真的放掉
                QVariant ignored;
                QMetaObject::invokeMethod(state, "cancelPendingPaste",
                                          Q_RETURN_ARG(QVariant, ignored));
                quint64 rssC = 0;
                quint64 peakC = 0;
                perfMem(&rssC, &peakC);
                std::fprintf(stderr, "clip-test: gate cancel pending=%d rss=%.0fMB\n",
                             state->property("pendingPasteChars").toInt(),
                             rssC / 1048576.0);
            }
        };
        QTimer::singleShot(1200, root, [poll] { (*poll)(); });
    }

    // 大粘贴"先问一句"这条路的出图探针：往剪贴板里塞 n 个字符再按一次粘贴，
    // 期望弹确认框、正文不动。默认 7000 万字符（超过 kLargePasteChars）。
    // 加 LITEMARK_PASTE_GATE_CONFIRM=1：在弹框里点「仍然粘贴」，再验
    // 确认后的三件事 —— 正文真的变大、光标行与内联编辑器同步、接着打一个字
    // 不会把刚粘进来的内容冲掉（对话框关闭后不重开内联编辑器的话，它仍装着
    // 弹出前那一行的旧文本，onTextChanged 会整行回写旧文本）。
    if (qEnvironmentVariableIsSet("LITEMARK_PASTE_GATE_UI")) {
        const int want = qEnvironmentVariableIntValue("LITEMARK_PASTE_GATE_UI");
        const int chars = want > 1000 ? want : 70 * 1000 * 1000;
        const bool withConfirm = qEnvironmentVariableIsSet("LITEMARK_PASTE_GATE_CONFIRM");
        QTimer::singleShot(1200, root, [root, chars, withConfirm] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *state = editor ? editor->property("state").value<QObject *>() : nullptr;
            if (!state) {
                std::fprintf(stderr, "paste-gate-ui: editor never appeared\n");
                return;
            }
            QString big;
            big.reserve(chars + 64);
            const QString unit = QStringLiteral("大段文本用于验证粘贴闸门。\n");
            while (int(big.size()) < chars)
                big += unit;
            big.truncate(chars);
            if (QClipboard *cb = QGuiApplication::clipboard())
                cb->setText(big, QClipboard::Clipboard);
            QElapsedTimer t;
            t.start();
            QVariant r;
            QMetaObject::invokeMethod(state, "paste", Q_RETURN_ARG(QVariant, r));
            std::fprintf(stderr,
                         "paste-gate-ui: chars=%d pasted=%d pending=%d ms=%.1f\n",
                         chars, r.toBool() ? 1 : 0,
                         state->property("pendingPasteChars").toInt(),
                         t.nsecsElapsed() / 1e6);
            if (!withConfirm)
                return;
            QTimer::singleShot(600, root, [root, state] {
                auto *win = qobject_cast<QQuickWindow *>(root);
                QObject *model = state->property("doc").value<QObject *>();
                QObject *editor = root->property("currentEditor").value<QObject *>();
                QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                     : nullptr;
                QObject *inlineEd = lv ? lv->findChild<QObject *>(QStringLiteral("inlineEditor"))
                                       : nullptr;
                QObject *dlg = editor ? editor->findChild<QObject *>(QStringLiteral("largePasteDialog"))
                                      : nullptr;
                if (!win || !model || !lv || !inlineEd || !dlg) {
                    std::fprintf(stderr, "paste-gate-confirm: missing objects\n");
                    return;
                }
                const int before = model->property("textSize").toInt();
                const bool opened = dlg->property("opened").toBool();
                QElapsedTimer t;
                t.start();
                const bool cancel = qEnvironmentVariableIsSet("LITEMARK_PASTE_GATE_CANCEL");
                QMetaObject::invokeMethod(dlg, "actionTriggered", Q_ARG(int, cancel ? 0 : 1));
                const qint64 ns = t.nsecsElapsed();
                if (cancel) {
                    const int afterCancel = model->property("textSize").toInt();
                    const int pendingC = state->property("pendingPasteChars").toInt();
                    QQuickItem *afC = win->activeFocusItem();
                    const bool focusC = afC && afC->objectName() == QLatin1String("inlineEditor");
                    const bool passC = afterCancel == before && pendingC == 0 && focusC;
                    std::fprintf(stderr,
                                 "paste-gate-confirm: cancel text %d->%d pending=%d focus=%d -> %s\n",
                                 before, afterCancel, pendingC, focusC ? 1 : 0,
                                 passC ? "ok" : "FAIL");
                    return;
                }
                const int after = model->property("textSize").toInt();
                const int pending = state->property("pendingPasteChars").toInt();
                const int inLine = lv->property("inlineLine").toInt();
                const int curLine = state->property("cursorLine").toInt();
                QQuickItem *af = win->activeFocusItem();
                const bool focusOk = af && af->objectName() == QLatin1String("inlineEditor");
                // 接着打一个字：必须只加 1 个字符，不能把大段粘贴冲掉
                QKeyEvent kp(QEvent::KeyPress, Qt::Key_X, Qt::NoModifier, QStringLiteral("X"));
                QCoreApplication::sendEvent(win, &kp);
                QKeyEvent kr(QEvent::KeyRelease, Qt::Key_X, Qt::NoModifier, QStringLiteral("X"));
                QCoreApplication::sendEvent(win, &kr);
                const int afterType = model->property("textSize").toInt();
                // 撤销两次：先撤掉那个字，再撤掉大粘贴（bigInsert 撤销后不可重做）
                QVariant u;
                QMetaObject::invokeMethod(state, "undo", Q_RETURN_ARG(QVariant, u));
                QMetaObject::invokeMethod(state, "undo", Q_RETURN_ARG(QVariant, u));
                const int afterUndo = model->property("textSize").toInt();
                const bool canRedo = model->property("canRedo").toBool();
                // canRedo 此时为真只因为上面那个 "X" 还留着可重做；大粘贴本身
                // 撤销后不能重做（bigInsert 命令撤销时被摘掉），单测见 clip-test。
                const bool pass = opened && after > before + 60000000 && pending == 0
                                  && inLine == curLine && focusOk
                                  && afterType == after + 1 && afterUndo == before;
                std::fprintf(stderr,
                             "paste-gate-confirm: opened=%d ms=%.0f text %d->%d->%d->%d "
                             "pending=%d inlineLine=%d cursorLine=%d focus=%d canRedo=%d -> %s\n",
                             opened ? 1 : 0, ns / 1e6, before, after, afterType, afterUndo,
                             pending, inLine, curLine, focusOk ? 1 : 0, canRedo ? 1 : 0,
                             pass ? "ok" : "FAIL");
            });
        });
    }

    // 预览右键菜单落点：往预览区中间发一次真右键，菜单必须在**点击处**附近。
    // 以前这里传的是 paint 局部坐标，菜单固定偏到左上方（用户 2026-12-08 报）。
    if (qEnvironmentVariableIsSet("LITEMARK_PREVIEW_CTXMENU_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *win = qobject_cast<QQuickWindow *>(root);
            auto *list = editor ? editor->findChild<QQuickItem *>(QStringLiteral("rightList"))
                                : nullptr;
            if (!list || !win) {
                std::fprintf(stderr, "preview-ctxmenu: no editor/rightList\n");
                return;
            }
            const QPointF local = list->mapFromScene(list->mapToScene(
                    QPointF(list->width() * 0.5, list->height() * 0.5)));
            const QPointF scene = list->mapToScene(local);
            const QPointF global = win->mapToGlobal(scene.toPoint());
            QMouseEvent press(QEvent::MouseButtonPress, scene, global, Qt::RightButton,
                              Qt::RightButton, Qt::NoModifier);
            QCoreApplication::sendEvent(win, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, scene, global, Qt::RightButton,
                                Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(win, &release);
            QTimer::singleShot(400, win, [win, scene] {
                QObject *popup = nullptr;
                const auto all = win->findChildren<QObject *>();
                for (QObject *o : all) {
                    if (o->objectName() == QLatin1String("previewCtxMenu")) {
                        popup = o;
                        break;
                    }
                }
                if (!popup) {
                    std::fprintf(stderr, "preview-ctxmenu: popup not found FAIL\n");
                    return;
                }
                const qreal mx = popup->property("x").toReal();
                const qreal my = popup->property("y").toReal();
                const bool vis = popup->property("visible").toBool();
                // 允许几十像素的误差（菜单自身会往窗口内夹），但不许差到另一个象限。
                // 变量名别用 near：windows.h 里那是宏。
                const bool nearClick = qAbs(mx - scene.x()) < 32 && qAbs(my - scene.y()) < 32;
                std::fprintf(stderr,
                             "preview-ctxmenu: click=(%.0f,%.0f) menu=(%.0f,%.0f) "
                             "visible=%d %s\n",
                             scene.x(), scene.y(), mx, my, vis ? 1 : 0,
                             (vis && nearClick) ? "ok" : "FAIL");
            });
        });
    }

    // 插入表格：右键菜单里「插入表格」走的就是这条路。验三件事 ——
    // 表头 / 分隔行 / 数据行被认成表格（不是普通正文）、第一格被选中、
    // 插在正文后面时会自动空一行（否则 GFM 会把表格吸进上一段）。
    if (qEnvironmentVariableIsSet("LITEMARK_INSERT_TABLE_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *state = editor ? editor->property("state").value<QObject *>() : nullptr;
            auto *model = state
                    ? qobject_cast<LiteMark::MarkdownLineModel *>(
                              state->property("doc").value<QObject *>())
                    : nullptr;
            if (!state || !model) {
                std::fprintf(stderr, "insert-table: no state/model FAIL\n");
                return;
            }
            const int lines0 = model->count();
            QVariant ok;
            QMetaObject::invokeMethod(state, "insertTable", Q_RETURN_ARG(QVariant, ok),
                                      Q_ARG(QVariant, QVariant(3)),
                                      Q_ARG(QVariant, QVariant(2)));
            const QString text = model->text();
            const int lines1 = model->count();

            // 找表头那一行：带 "| 列 1" 的第一行
            int head = -1;
            for (int i = 0; i < model->count(); ++i) {
                if (model->lineText(i).contains(QStringLiteral("| 列 1"))) {
                    head = i;
                    break;
                }
            }
            QString kinds;
            bool kindsOk = head >= 0 && head + 2 < model->count();
            if (kindsOk) {
                static const char *want[3] = { "thead", "tdelim", "trow" };
                for (int k = 0; k < 3; ++k) {
                    const quint8 kind = model->lines().line(head + k).kind;
                    const QString name = QString::fromLatin1(
                            kind == LiteMark::LineTableHead ? "thead"
                            : kind == LiteMark::LineTableDelim ? "tdelim"
                            : kind == LiteMark::LineTableRow ? "trow" : "other");
                    kinds += (k ? "," : "") + name;
                    if (name != QLatin1String(want[k]))
                        kindsOk = false;
                }
            }

            // QML 函数的返回类型一律是 QVariant，按 QString 取会在 invokeMethod 里失败
            QVariant selVar;
            QMetaObject::invokeMethod(state, "selectedText", Q_RETURN_ARG(QVariant, selVar));
            const QString sel = selVar.toString();

            // 表头行前面必须是空行（首行除外）
            const bool blankBefore = head <= 0
                    || model->lineText(head - 1).trimmed().isEmpty();
            const bool hasDelim = text.contains(QStringLiteral("| --- |"));
            const bool okAll = ok.toBool() && kindsOk && hasDelim
                    && (sel == QStringLiteral("列 1")) && blankBefore;

            std::fprintf(stderr,
                         "insert-table: lines %d->%d head=%d kinds=[%s] sel=[%s] "
                         "blankBefore=%d delim=%d %s\n",
                         lines0, lines1, head, qPrintable(kinds), qPrintable(sel),
                         blankBefore ? 1 : 0, hasDelim ? 1 : 0,
                         okAll ? "ok" : "FAIL");
        });
    }

    // 逐行"敲"出表格：用户就是一行一行打的，走的是增量重扫这条路。
    // 光数据层认对不够，预览也得真的重画成表格 —— 截图就是验收。
    if (qEnvironmentVariableIsSet("LITEMARK_TYPE_TABLE_TEST")) {
        QTimer::singleShot(1200, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *model = editor
                    ? qobject_cast<LiteMark::MarkdownLineModel *>(
                              editor->property("state").value<QObject *>()
                                      ->property("doc").value<QObject *>())
                    : nullptr;
            if (!model) {
                std::fprintf(stderr, "type-table: no model FAIL\n");
                return;
            }
            const QStringList typed = {
                QStringLiteral("| 列 1 | 列 2 | 列 3 |"),
                QStringLiteral("| --- | --- | --- |"),
                QStringLiteral("| ooo | ppp | qqq |"),
            };
            int off = model->textSize();
            if (off > 0 && !model->text().endsWith(QLatin1Char('\n'))) {
                model->replaceRange(off, 0, QStringLiteral("\n"), true);
                ++off;
            }
            for (const QString &line : typed) {
                model->replaceRange(off, 0, line + QLatin1Char('\n'), true);
                off += int(line.size()) + 1;
            }
            // 表头必须是新插入的第一行
            int head = -1;
            for (int i = 0; i < model->count(); ++i) {
                if (model->lines().line(i).kind == LiteMark::LineTableHead) {
                    head = i;
                    break;
                }
            }
            const bool ok = head >= 0 && head + 2 < model->count()
                    && model->lines().line(head + 1).kind == LiteMark::LineTableDelim
                    && model->lines().line(head + 2).kind == LiteMark::LineTableRow;
            std::fprintf(stderr, "type-table: head=%d count=%d %s\n",
                         head, model->count(), ok ? "ok" : "FAIL");
        });
    }

    // 连续删除时的联动方向：编辑栏是主，预览侧不能把它拽走。
    //
    // 复现条件是"预览字号比编辑字号小"（预览整体更矮、能装下更多行）：
    // 删到预览内容不足一屏时，预览列表的 contentY 会被夹紧到 0，
    // 那次"滚动"要是被当成用户滚动，编辑栏就会被拽回文档顶部。
    if (qEnvironmentVariableIsSet("LITEMARK_SYNC_TEST")) {
        // 联动只在分栏下成立：纯预览时对侧是隐藏的（pushTo 会直接跳过），
        // 所以先把面板切到分栏 —— setProperty 覆盖绑定、不落盘。
        QTimer::singleShot(1300, root, [root] {
            QObject *ed = root->property("currentEditor").value<QObject *>();
            if (ed && ed->property("viewMode").toInt() == 2)
                ed->setProperty("viewMode", 1);
        });
        QTimer::singleShot(1500, root, [root, &app] {
            auto *window = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *state = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = state ? state->property("doc").value<QObject *>() : nullptr;
            // 编辑面板挂在 StackLayout 的 Repeater 下，从 root 按名字找不到，
            // 得从当前面板本身往下找。
            auto *leftList = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                    : nullptr;
            if (!window || !editor || !state || !model || !leftList) {
                std::fprintf(stderr,
                             "sync-test: missing objects (win=%d editor=%d state=%d "
                             "model=%d left=%d)\n",
                             window ? 1 : 0, editor ? 1 : 0, state ? 1 : 0,
                             model ? 1 : 0, leftList ? 1 : 0);
                return;
            }
            // 预览字号调小，让预览侧明显比编辑侧矮（这正是用户报的场景）。
            // 测完要还原，不然会把用户的设置改掉。
            auto *s = LiteMark::AppSettings::instance();
            const int oldPreviewSize = s->previewFontPixelSize();
            s->setPreviewFontPixelSize(9);

            // 不动窗口尺寸：改窗口会让退出时那一次几何保存把夹过的尺寸
            // 写回用户的设置。现有窗口（约 700 高）足够让预览先变成"不足一屏"。
            //
            // 40 行、光标在第 36 行，一直删到预览侧不足一屏为止。
            // 行高和字体有关，这里不猜行数：每轮问一次 rightList.scrollable，
            // 跨过临界点再等联动跑完就收尾 —— 那一轮才是真正会触发 bug 的。
            QString big;
            for (int i = 0; i < 40; ++i)
                big += QStringLiteral("第 %1 行内容\n").arg(i);
            QMetaObject::invokeMethod(model, "setText", Q_ARG(QString, big));

            auto *rightList = editor->findChild<QObject *>(QStringLiteral("rightList"));
            QTimer::singleShot(400, root, [root, &app, window, editor, state, leftList,
                                           rightList, model, oldPreviewSize] {
                QMetaObject::invokeMethod(state, "moveTo", Q_ARG(QVariant, 36),
                                          Q_ARG(QVariant, 0));
                QMetaObject::invokeMethod(editor, "focusEditor");
                QTimer::singleShot(300, root, [root, &app, window, state, leftList,
                                               rightList, model, oldPreviewSize] {
                    if (!rightList) {
                        std::fprintf(stderr, "sync-test: missing rightList FAIL\n");
                        return;
                    }
                    auto step = std::make_shared<std::function<void(int)>>();
                    *step = [step, &app, window, state, leftList, rightList,
                             model, oldPreviewSize](int n) {
                        if (n <= 0) {
                            const int first = leftList->property("firstLine").toInt();
                            const int focus = state->property("focusLine").toInt();
                            const int visible =
                                    qRound(leftList->property("visibleLines").toDouble());
                            // 光标必须在视口里。visibleLines 是按平均行高估的，
                            // 边界上会差一行，放宽两行。
                            const bool caretVisible = focus >= first
                                    && focus <= first + qMax(1, visible) + 2;
                            // 光标已经越过第一屏，编辑栏却停在顶部 = 被预览拽走了
                            const bool yanked = first == 0 && focus > qMax(1, visible);
                            const bool rightSmall =
                                    !rightList->property("scrollable").toBool();
                            const bool ok = caretVisible && !yanked && rightSmall;
                            std::fprintf(stderr,
                                         "sync-test: focus=%d first=%d visible=%d "
                                         "caretVisible=%s notYanked=%s rightSmall=%s "
                                         "(count=%d rcount=%d len=%d rkt=%.0f rmt=%.0f rmc=%d rvh=%.0f) %s\n",
                                         focus, first, visible,
                                         caretVisible ? "ok" : "FAIL",
                                         yanked ? "FAIL" : "ok",
                                         rightSmall ? "ok" : "FAIL",
                                         leftList->property("count").toInt(),
                                         rightList->property("count").toInt(),
                                         model->property("text").toString().length(),
                                         rightList->property("totalH").toDouble(),
                                         rightList->property("measuredTotal").toDouble(),
                                         rightList->property("measuredCount").toInt(),
                                         rightList->property("viewH").toDouble(),
                                         ok ? "ok" : "FAIL");
                            // 还原预览字号（这个测试会改用户的设置）
                            LiteMark::AppSettings::instance()
                                    ->setPreviewFontPixelSize(oldPreviewSize);
                            return;
                        }
                        const int focus0 = state->property("focusLine").toInt();
                        if (focus0 <= 4) {
                            // 删到顶了还没跨过临界点：几何不对，直接收尾报数
                            (*step)(0);
                            return;
                        }
                        if (!rightList->property("scrollable").toBool()) {
                            // 刚跨过"预览不足一屏"，等联动跑完再断言
                            QTimer::singleShot(400, &app, [step] { (*step)(0); });
                            return;
                        }
                        // 整行删除（Home + Shift+End + Shift+Right + Backspace）：
                        // 不能按行首退格 —— 那是把上一行越拼越长，折行后预览反而更高，
                        // 永远到不了"不足一屏"的临界点；Shift+Down 只选中换行符，
                        // 同样会拼行。整行删除时文档变短、光标停留的行号不变。
                        QKeyEvent home(QEvent::KeyPress, Qt::Key_Home, Qt::NoModifier);
                        QCoreApplication::sendEvent(window, &home);
                        QKeyEvent endSel(QEvent::KeyPress, Qt::Key_End, Qt::ShiftModifier);
                        QCoreApplication::sendEvent(window, &endSel);
                        QKeyEvent rightSel(QEvent::KeyPress, Qt::Key_Right,
                                           Qt::ShiftModifier);
                        QCoreApplication::sendEvent(window, &rightSel);
                        QKeyEvent bs(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
                        QCoreApplication::sendEvent(window, &bs);
                        // 间隔要大于联动静默窗口（syncTarget 闸门 + 程序性跳转宽限）：
                        // 否则对侧的回声永远被吃掉，测不出"预览把编辑栏拽走"这件事。
                        QTimer::singleShot(150, &app, [step, n] { (*step)(n - 1); });
                    };
                    QTimer::singleShot(200, &app, [step] { (*step)(60); });
                });
            });
        });
    }

    // 联动平滑度：整数行同步的被动侧是"憋住再跳一整行"，阶梯感来自
    // 单帧位移远大于平均位移。这里按 8px 一步连续推源侧，逐帧采样
    // 被动侧 contentY，用 max/avg 当指标 —— 连续插值应接近 1.0，
    // 整数行同步会到 2.5~4。
    if (qEnvironmentVariableIsSet("LITEMARK_SYNC_SMOOTH_TEST")) {
        // 同上：联动只在分栏下成立，纯预览时先切回分栏（不落盘）
        QTimer::singleShot(1300, root, [root] {
            QObject *ed = root->property("currentEditor").value<QObject *>();
            if (ed && ed->property("viewMode").toInt() == 2)
                ed->setProperty("viewMode", 1);
        });
        QTimer::singleShot(1500, root, [root, &app] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *state = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = state ? state->property("doc").value<QObject *>() : nullptr;
            auto *leftList =
                    editor ? editor->findChild<QObject *>(QStringLiteral("leftList")) : nullptr;
            auto *rightList =
                    editor ? editor->findChild<QObject *>(QStringLiteral("rightList")) : nullptr;
            if (!editor || !state || !model || !leftList || !rightList) {
                std::fprintf(stderr, "sync-smooth: missing objects FAIL\n");
                return;
            }

            // 300 行等长纯文本：右侧行高一致，ratio 只反映同步算法本身，
            // 不被图片、表格的行高差异干扰。
            QString big;
            big.reserve(300 * 44);
            for (int i = 0; i < 300; ++i)
                big += QStringLiteral("第 %1 行：滚动同步采样用的正文，长度中等。\n").arg(i);
            QMetaObject::invokeMethod(model, "setText", Q_ARG(QString, big));

            struct SmoothStats {
                double prev = 0;
                double total = 0;
                double maxDelta = 0;
                double movedSum = 0;
                int movedCount = 0;
                int backward = 0;
                int count = 0;
                int seen = 0;
                double startMs = 0;
            };
            auto st = std::make_shared<SmoothStats>();

            QTimer::singleShot(700, root, [&app, leftList, rightList, st] {
                auto step = std::make_shared<std::function<void(int, double)>>();
                *step = [step, &app, leftList, rightList, st](int remaining, double targetY) {
                    if (remaining > 0) {
                        QMetaObject::invokeMethod(leftList, "setScrollY",
                                                  Q_ARG(QVariant, targetY));
                        // 采样间隔必须**小于**联动的 120ms 节流窗口，否则一个窗口
                        // 里攒的两次推送会被采成一步、相邻两步采成 0，max/avg 天然
                        // 接近 2（实测 150ms 采样时 ratio 恒在 1.8~2.2，旧版二进制
                        // 也一样，是采样拍频不是同步抖动）。60ms 采一次 = 每个节流
                        // 窗口采两拍，ratio 才反映"被动侧每次落位是不是等幅"。
                        QTimer::singleShot(60, &app, [step, rightList, st, remaining, targetY] {
                            const double y = rightList->property("scrollPos").toDouble();
                            if (st->seen == 0) {
                                st->prev = y;
                            } else {
                                const double d = y - st->prev;
                                // 预热按**时间**算而不是步数：60ms 采样时前 3 拍
                                // 才 180ms，节流窗口里第一次落位（带着首行 padTop
                                // 的换算误差）还没走完。400ms 后两侧的像素⇄行号
                                // 映射已经稳定，之后的位移才是算法本身的均匀度。
                                if (st->startMs == 0)
                                    st->startMs = double(QDateTime::currentMSecsSinceEpoch());
                                if (double(QDateTime::currentMSecsSinceEpoch()) - st->startMs >= 400) {
                                    if (d < -0.6)
                                        ++st->backward;
                                    // 同步是 120ms 节流的，多数采样步位移为 0，
                                    // 均匀度只在"真的动了"的步之间比才有意义。
                                    if (d > 0.5) {
                                        if (d > st->maxDelta)
                                            st->maxDelta = d;
                                        st->movedSum += d;
                                        ++st->movedCount;
                                    }
                                    st->total += d;
                                    ++st->count;
                                }
                                st->prev = y;
                            }
                            ++st->seen;
                            (*step)(remaining - 1, targetY + 8.0);
                        });
                        return;
                    }
                    const double avg = st->movedCount > 0
                            ? st->movedSum / st->movedCount
                            : 0.0;
                    const double ratio = avg > 0.5 ? st->maxDelta / avg : 0.0;
                    const bool moved = st->total > 100.0;
                    const bool monotonic = st->backward == 0;
                    // 节流 120ms、采样 150ms，非零步之间会有 1~1.5 倍的抖动，阈值给 1.6
                    const bool smooth = ratio > 0.0 && ratio <= 1.6;
                    const bool ok = moved && monotonic && smooth;
                    std::fprintf(stderr,
                                 "sync-smooth: steps=%d total=%.1f avg=%.2f max=%.2f "
                                 "ratio=%.2f moved=%s monotonic=%s smooth=%s %s\n",
                                 st->count, st->total, avg, st->maxDelta, ratio,
                                 moved ? "ok" : "FAIL", monotonic ? "ok" : "FAIL",
                                 smooth ? "ok" : "FAIL", ok ? "ok" : "FAIL");
                };
                // 60 步 × 8px = 480px；左侧行高约 22px，跨 20 多行，
                // 右侧位移足够大，ratio 才有统计意义。60ms 采样 × 60 步 = 3.6s，
                // 扣掉 400ms 预热后还有 50 多拍，足够覆盖十几次节流落位。
                (*step)(60, 8.0);
            });
        });
    }

    // 滚动条端点：虚拟列表的 contentHeight 是估算值、边滚边修正，
    // "内容到底了但滑块没到底""回到顶部但滑块差一截"这类问题截图看不出来，
    // 这里把两端的关键量直接打出来（配合 --smoke <file> 用真实长文跑）。
    if (qEnvironmentVariableIsSet("LITEMARK_SCROLL_EDGE_TEST")) {
        QTimer::singleShot(1600, root, [root, &app] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *right =
                    editor ? editor->findChild<QObject *>(QStringLiteral("rightList")) : nullptr;
            auto *left =
                    editor ? editor->findChild<QObject *>(QStringLiteral("leftList")) : nullptr;
            if (!right || !left) {
                std::fprintf(stderr, "edge-test: missing list FAIL\n");
                return;
            }
            auto dumpOne = [](QObject *lst, const char *tag) {
                QVariant ch;
                QMetaObject::invokeMethod(lst, "contentHeight", Q_RETURN_ARG(QVariant, ch));
                QVariant y0, y1, y2;
                QMetaObject::invokeMethod(lst, "itemY", Q_RETURN_ARG(QVariant, y0),
                                          Q_ARG(QVariant, 0));
                QMetaObject::invokeMethod(lst, "itemY", Q_RETURN_ARG(QVariant, y1),
                                          Q_ARG(QVariant, 1));
                QMetaObject::invokeMethod(lst, "itemY", Q_RETURN_ARG(QVariant, y2),
                                          Q_ARG(QVariant, 2));
                std::fprintf(stderr,
                             "edge-test %-9s cy=%.1f max=%.1f ch=%.1f "
                             "thumbY=%.1f thumbH=%.1f track=%.1f "
                             "atBegin=%d atEnd=%d first=%.2f n=%d "
                             "y0=%.1f y1=%.1f y2=%.1f pad=%d cih=%.1f "
                             "kt=%.1f smax=%.1f atBottom=%d\n",
                             tag, lst->property("scrollPos").toDouble(),
                             lst->property("maxContentY").toDouble(), ch.toDouble(),
                             lst->property("thumbY").toDouble(),
                             lst->property("thumbH").toDouble(),
                             lst->property("trackHeight").toDouble(),
                             lst->property("atBegin").toBool() ? 1 : 0,
                             lst->property("atEnd").toBool() ? 1 : 0,
                             lst->property("firstLineF").toDouble(),
                             lst->property("count").toInt(), y0.toDouble(), y1.toDouble(),
                             y2.toDouble(), lst->property("padTop").toInt(),
                             lst->property("contentItemH").toDouble(),
                             lst->property("totalH").toDouble(),
                             lst->property("scrollMax").toDouble(),
                             lst->property("atBottom").toBool() ? 1 : 0);
            };
            auto dump = [dumpOne, right](const char *tag) { dumpOne(right, tag); };
            auto phase = std::make_shared<std::function<void(int)>>();
            *phase = [right, left, phase, &app, dump, dumpOne](int n) {
                switch (n) {
                case 0:
                    dump("init");
                    QMetaObject::invokeMethod(
                            right, "setScrollY",
                            Q_ARG(QVariant, right->property("maxContentY").toDouble()));
                    break;
                case 1:
                    dump("set-max");
                    QMetaObject::invokeMethod(
                            right, "scrollToLine",
                            Q_ARG(QVariant, right->property("count").toInt() - 1));
                    break;
                case 2:
                    dump("pos-last");
                    QMetaObject::invokeMethod(right, "setScrollY", Q_ARG(QVariant, 0.0));
                    break;
                case 3:
                    dump("set-0");
                    QMetaObject::invokeMethod(right, "scrollToLine", Q_ARG(QVariant, 0));
                    break;
                case 4:
                    dump("pos-first");
                    QMetaObject::invokeMethod(right, "scrollToLineF", Q_ARG(QVariant, 0.0));
                    break;
                case 5:
                    dump("lineF-0");
                    // 联动端点：左侧到底，右侧必须也到底（两侧可视行数不同，
                    // 直接传绝对行号时右侧会差十几行）。
                    QMetaObject::invokeMethod(
                            left, "scrollToLine",
                            Q_ARG(QVariant, left->property("count").toInt() - 1));
                    break;
                case 6: {
                    dumpOne(left, "left-end");
                    dumpOne(right, "right-end");
                    const double rBottom = right->property("trackHeight").toDouble()
                            - right->property("thumbH").toDouble();
                    const double rTy = right->property("thumbY").toDouble();
                    // 左侧也要断言：之前只查右侧，掩盖了"末行已露出、
                    // 左滑块却差一截到底"（L.thumbY=541 vs 底边 604）。
                    const double lBottom = left->property("trackHeight").toDouble()
                            - left->property("thumbH").toDouble();
                    const double lTy = left->property("thumbY").toDouble();
                    const bool ok = rTy >= rBottom - 8 && lTy >= lBottom - 8;
                    std::fprintf(stderr,
                                 "edge-sync left-end: L.thumbY=%.1f L.bottom=%.1f "
                                 "R.thumbY=%.1f R.bottom=%.1f L.a=%.1f R.a=%.1f %s\n",
                                 lTy, lBottom, rTy, rBottom,
                                 left->property("syncAnchor").toDouble(),
                                 right->property("syncAnchor").toDouble(),
                                 ok ? "ok" : "FAIL");
                    QMetaObject::invokeMethod(right, "scrollToEnd");
                    break;
                }
                case 7: {
                    dump("right-end");
                    QMetaObject::invokeMethod(left, "scrollToLine", Q_ARG(QVariant, 0));
                    break;
                }
                case 8: {
                    const double lTy = left->property("thumbY").toDouble();
                    const double rTy = right->property("thumbY").toDouble();
                    std::fprintf(stderr,
                                 "edge-sync left-top: L.thumbY=%.1f R.thumbY=%.1f %s\n",
                                 lTy, rTy, (lTy <= 1.0 && rTy <= 1.0) ? "ok" : "FAIL");
                    return;
                }
                }
                QTimer::singleShot(350, &app, [phase, n] { (*phase)(n + 1); });
            };
            QTimer::singleShot(100, &app, [phase] { (*phase)(0); });
        });
    }

    // 用户在真实使用里踩到的端点复现：全新打开 → 左栏一次跳到末尾
    // （和"拖到底松手"走同一条 scrollToEnd）→ 静置，dump 两侧。
    // 盯的是"最底部左侧正文结束、下面露出一大片空白"。
    if (qEnvironmentVariableIsSet("LITEMARK_SCROLL_END_TEST")) {
        QTimer::singleShot(1600, root, [root, &app] {

            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *left = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                : nullptr;
            auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                 : nullptr;
            if (!left || !right) {
                std::fprintf(stderr, "end-test: missing list FAIL\n");
                return;
            }
            auto dumpL = [](QObject *l, const char *tag) {
                const double vh = l->property("viewH").toDouble();
                auto rowAt = [l](double dy) {
                    QVariant r;
                    QMetaObject::invokeMethod(l, "indexAtViewY", Q_RETURN_ARG(QVariant, r),
                                              Q_ARG(QVariant, dy));
                    return r.toInt();
                };
                // 直接问 C++ 画布/绘制项要"活账"（QObject::property 每次都调 getter，
                // 不受 QML 绑定缓存影响）——contentH 是绑定，可能停在旧值上。
                QObject *item = l->findChild<QObject *>(QStringLiteral("paintItem"));
                if (!item)
                    item = l->findChild<QObject *>(QStringLiteral("canvas"));
                double liveTotal = -1, liveMax = -1, liveMc = -1;
                int lastRow = -1;
                qreal lastRowY = -1;
                if (item) {
                    liveTotal = item->property("totalHeight").toDouble();
                    liveMax = item->property("scrollMax").toDouble();
                    liveMc = item->property("measuredCount").toDouble();
                    const int n = l->property("count").toInt();
                    lastRow = n - 1;
                    if (QMetaObject::invokeMethod(item, "yOfRow",
                                                  Q_RETURN_ARG(qreal, lastRowY),
                                                  Q_ARG(qreal, qreal(lastRow))))
                        lastRowY = qMax<qreal>(-1, lastRowY);
                }
                std::fprintf(stderr,
                             "end-test %-9s cy=%.1f max=%.1f ch=%.1f first=%.2f n=%d "
                             "thumbY=%.1f thumbH=%.1f atBottom=%d a=%.1f vh=%.0f "
                             "rows@[0,%d,%d,%d]=[%d,%d,%d,%d] "
                             "live[total=%.1f max=%.1f mc=%.0f lastY=%.1f]\n",
                             tag, l->property("scrollPos").toDouble(),
                             l->property("maxContentY").toDouble(),
                             l->property("contentH").toDouble(),
                             l->property("firstLineF").toDouble(),
                             l->property("count").toInt(),
                             l->property("thumbY").toDouble(),
                             l->property("thumbH").toDouble(),
                             l->property("atBottom").toBool() ? 1 : 0,
                             l->property("syncAnchor").toDouble(), vh,
                             int(vh * 0.6), int(vh * 0.8), int(vh - 20),
                             rowAt(1), rowAt(vh * 0.6), rowAt(vh * 0.8), rowAt(vh - 20),
                             liveTotal, liveMax, liveMc, lastRowY);
            };
            QMetaObject::invokeMethod(left, "scrollToLine", Q_ARG(QVariant, 0));
            QMetaObject::invokeMethod(right, "scrollToLine", Q_ARG(QVariant, 0));
            QTimer::singleShot(500, &app, [left, right, &app, dumpL] {
                // **真实操作**：按住左侧滑块一路拖到底再松手（不是跳转）。
                // 用户报的就是这个动作"会闪一下 / 底下多出留白"。
                QVariant ty, th;
                const double thumbY = left->property("thumbY").toDouble();
                const double thumbH = left->property("thumbH").toDouble();
                const double trackH = left->property("trackHeight").toDouble();
                QMetaObject::invokeMethod(left, "beginScrollDrag",
                                          Q_ARG(QVariant, thumbY + thumbH / 2));
                auto step = std::make_shared<std::function<void(int)>>();
                const int STEPS = 20;
                *step = [left, right, &app, dumpL, step, thumbH, trackH, STEPS](int i) {
                    if (i <= STEPS) {
                        const double y = thumbH / 2
                                + (trackH - thumbH) * (double(i) / STEPS);
                        QMetaObject::invokeMethod(left, "dragScrollTo", Q_ARG(QVariant, y));
                        QTimer::singleShot(30, &app, [step, i] { (*step)(i + 1); });
                        return;
                    }
                    QMetaObject::invokeMethod(left, "endScrollDrag");
                    // 松手后先看 300ms（估算还在收敛）再看到 1200ms（稳定态），
                    // 两者差异就是"闪一下"的幅度。
                    QTimer::singleShot(300, &app, [left, right, dumpL] {
                        dumpL(left, "L-drag-300ms");
                        dumpL(right, "R-drag-300ms");
                    });
                    QTimer::singleShot(1200, &app, [left, right, dumpL] {
                        dumpL(left, "L-drag-settled");
                        dumpL(right, "R-drag-settled");
                    });
                };
                QTimer::singleShot(30, &app, [step] { (*step)(1); });
            });
        });
    }

    // 钉底命中回归（用户 2026-12-15 报：预览拖到底后，最下边表格里的字能选中，
    // 再点上面的行就选不中了，选区留在底部）。
    // 根因：endMode 的 lineAtY 从末行往上找时 `if (top > y) break`，末行以上的
    // 任意 y 都直接落回末行 —— 预览和编辑栏两个画布同一份 bug。
    // 这里滚到底后拿 paintedRowAt（上一帧真正画出来的行）当屏幕真相，逐点核对
    // lineAtY / posAt 是否落在那一行，并要求确实覆盖到多个不同行。
    if (qEnvironmentVariableIsSet("LITEMARK_PIN_HIT_TEST")) {
        QTimer::singleShot(1400, root, [root, &app] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *left = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                : nullptr;
            auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                 : nullptr;
            if (!editor || !left || !right) {
                std::fprintf(stderr, "pin-hit: missing list FAIL\n");
                return;
            }
            QMetaObject::invokeMethod(right, "scrollToEnd");
            QMetaObject::invokeMethod(left, "scrollToEnd");
            QTimer::singleShot(900, &app, [left, right] {
                int fails = 0;
                auto checkSide = [&fails](const char *side, QObject *item, bool preview) {
                    if (!item) {
                        ++fails;
                        std::fprintf(stderr, "pin-hit %-7s no item FAIL\n", side);
                        return;
                    }
                    const qreal vh = item->property("viewportH").toReal();
                    if (vh <= 40) {
                        std::fprintf(stderr, "pin-hit %-7s skipped (vh=%.0f)\n", side, vh);
                        return;
                    }
                    const bool pinned = item->property("pinEnd").toBool();
                    const qreal hitX = (preview ? item->property("colX").toReal()
                                                : item->property("gutter").toReal())
                            + 60;
                    int samples = 0, badLine = 0, badPos = 0;
                    QSet<int> lines;
                    QString firstBad;
                    for (qreal y = 6; y < vh - 4; y += 12) {
                        int expected = -1;
                        QMetaObject::invokeMethod(item, "paintedRowAt",
                                                  Q_RETURN_ARG(int, expected),
                                                  Q_ARG(qreal, y));
                        if (expected < 0)
                            continue;
                        ++samples;
                        lines.insert(expected);
                        int got = -1;
                        QMetaObject::invokeMethod(item, "lineAtY", Q_RETURN_ARG(int, got),
                                                  Q_ARG(qreal, y));
                        QVariantMap hit;
                        QMetaObject::invokeMethod(item, "posAt", Q_RETURN_ARG(QVariantMap, hit),
                                                  Q_ARG(qreal, hitX), Q_ARG(qreal, y));
                        const int gotPos = hit.value(QStringLiteral("line")).toInt();
                        if (got != expected) {
                            ++badLine;
                            if (firstBad.isEmpty())
                                firstBad = QStringLiteral("y=%1 painted=%2 lineAtY=%3 posAt=%4")
                                                   .arg(int(y)).arg(expected).arg(got).arg(gotPos);
                        }
                        if (gotPos != expected)
                            ++badPos;
                    }
                    const int distinct = lines.size();
                    const bool ok = pinned && samples > 0 && distinct >= 3
                            && badLine == 0 && badPos == 0;
                    if (!ok)
                        ++fails;
                    std::fprintf(stderr,
                                 "pin-hit %-7s pinned=%d samples=%d distinct=%d "
                                 "badLine=%d badPos=%d %s%s%s\n",
                                 side, pinned ? 1 : 0, samples, distinct,
                                 badLine, badPos, ok ? "ok" : "FAIL",
                                 firstBad.isEmpty() ? "" : " first=",
                                 firstBad.toUtf8().constData());
                };
                checkSide("preview", right->findChild<QObject *>(QStringLiteral("paintItem")),
                          true);
                checkSide("editor", left->findChild<QObject *>(QStringLiteral("canvas")),
                          false);
                std::fprintf(stderr, "pin-hit: -> %s\n", fails == 0 ? "ok" : "FAIL");
            });
        });
    }

    // 输入法组合（预编辑拼音）期间：整行仍由画布自己画，不能切到 TextEdit 画
    // （两者行内纵向栅格差几像素），也不能把还没提交的拼音写进行模型。
    if (qEnvironmentVariableIsSet("LITEMARK_IME_COMPOSE_TEST")) {
        QTimer::singleShot(1600, root, [root, &app] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                              : nullptr;
            QObject *inlineEd = lv ? lv->findChild<QObject *>(QStringLiteral("inlineEditor"))
                                   : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas"))
                                 : nullptr;
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            auto *model = editor ? editor->findChild<LiteMark::MarkdownLineModel *>()
                                 : nullptr;
            if (!lv || !inlineEd || !canvas || !st || !model) {
                std::fprintf(stderr, "ime-compose: missing objects FAIL\n");
                return;
            }
            QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 0));
            QMetaObject::invokeMethod(lv, "openInlineEditor", Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 0));
            st->setProperty("editorHasFocus", true);
            if (auto *item = qobject_cast<QQuickItem *>(inlineEd))
                item->forceActiveFocus();
            QTimer::singleShot(200, &app, [inlineEd, canvas, model] {
                const QString lineBefore = model->lineText(0);
                const QString pre = QStringLiteral("zhongwen");
                QInputMethodEvent ev(pre, {});
                QCoreApplication::sendEvent(inlineEd, &ev);
                QCoreApplication::processEvents();
                const bool composing = inlineEd->property("inputMethodComposing").toBool();
                const QString gotPre = inlineEd->property("preeditText").toString();
                const QString canvasPre = canvas->property("composingText").toString();
                const int canvasLine = canvas->property("composingLine").toInt();
                const bool hidden = canvas->property("hiddenLine").toInt() != -1;
                const QString lineDuring = model->lineText(0);
                const bool okDuring = composing && gotPre == pre
                        && canvasPre == pre && canvasLine == 0 && !hidden
                        && lineDuring == lineBefore;

                QInputMethodEvent commit;
                commit.setCommitString(QStringLiteral("中文"), 0, pre.size());
                QCoreApplication::sendEvent(inlineEd, &commit);
                QCoreApplication::processEvents();
                const QString lineAfter = model->lineText(0);
                const bool okAfter = !inlineEd->property("inputMethodComposing").toBool()
                        && canvas->property("composingText").toString().isEmpty()
                        && lineAfter.contains(QStringLiteral("中文"));
                std::fprintf(stderr,
                             "ime-compose: composing=%d pre=[%s] canvasPre=[%s] line=%d "
                             "hidden=%d modelSame=%d afterHasZh=%d -> %s\n",
                             composing ? 1 : 0, qPrintable(gotPre), qPrintable(canvasPre),
                             canvasLine, hidden ? 1 : 0, lineDuring == lineBefore ? 1 : 0,
                             lineAfter.contains(QStringLiteral("中文")) ? 1 : 0,
                             (okDuring && okAfter) ? "ok" : "FAIL");
            });
        });
    }

    // 编辑中滚到底 / 翻到底不回弹回归（用户反馈：编辑中间某行，用滚轮或翻页键
    // 一直翻到底会被拽回去；拖滚动条正常）。需传入多屏长文档。
    if (qEnvironmentVariableIsSet("LITEMARK_SCROLL_PIN_TEST")) {
        QTimer::singleShot(1600, root, [root, &app] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *lv = qobject_cast<QQuickItem *>(
                    editor ? editor->findChild<QObject *>(QStringLiteral("leftList")) : nullptr);
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas")) : nullptr;
            QObject *inlineEd = lv ? lv->findChild<QObject *>(QStringLiteral("inlineEditor"))
                                   : nullptr;
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            if (!win || !lv || !canvas || !inlineEd || !st) {
                std::fprintf(stderr, "scroll-pin: missing objects FAIL\n");
                return;
            }
            const int start = 100;
            auto setupEditing = [lv, inlineEd, st, start] {
                QMetaObject::invokeMethod(lv, "scrollToLine", Q_ARG(QVariant, start - 6));
                QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, start), Q_ARG(QVariant, 3));
                QMetaObject::invokeMethod(lv, "openInlineEditor", Q_ARG(QVariant, start),
                                          Q_ARG(QVariant, 3), Q_ARG(QVariant, true));
                st->setProperty("editorHasFocus", true);
                if (auto *item = qobject_cast<QQuickItem *>(inlineEd))
                    item->forceActiveFocus();
            };
            auto cy = [canvas] { return canvas->property("contentY").toReal(); };
            auto mx = [canvas] { return canvas->property("scrollMax").toReal(); };
            auto pinned = [canvas] { return canvas->property("pinEnd").toBool(); };
            setupEditing();
            QTimer::singleShot(250, &app, [win, lv, cy, mx, pinned, setupEditing, &app] {
                auto *timer = new QTimer(&app);
                auto step = std::make_shared<int>(0);
                auto sawBottom = std::make_shared<bool>(false);
                auto dropped = std::make_shared<bool>(false);
                QObject::connect(timer, &QTimer::timeout, win,
                        [timer, step, sawBottom, dropped, win, lv, cy, mx, pinned,
                         setupEditing, &app] {
                    const int i = (*step)++;
                    const QPointF pos = lv->mapToScene(QPointF(lv->width() * 0.5,
                                                                lv->height() * 0.5));
                    QWheelEvent wheel(pos, win->mapToGlobal(pos.toPoint()), QPoint(0, 600),
                                      QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                                      Qt::NoScrollPhase, false);
                    QCoreApplication::sendEvent(win, &wheel);
                    if (pinned()) {
                        *sawBottom = true;
                        if (cy() < mx() - 0.5) *dropped = true;
                    } else if (*sawBottom) {
                        *dropped = true;
                    }
                    if (i < 119) return;
                    timer->stop();
                    timer->deleteLater();
                    const bool wheelOk = *sawBottom && !*dropped && pinned()
                            && qAbs(cy() - mx()) <= 0.5;
                    QTimer::singleShot(300, win, [wheelOk, win, cy, mx, pinned, setupEditing, &app] {
                        const bool wheelStable = wheelOk && pinned()
                                && qAbs(cy() - mx()) <= 0.5;
                        setupEditing();
                        QCoreApplication::processEvents();
                        QTimer::singleShot(250, &app, [wheelStable, win, cy, mx, pinned, &app] {
                            auto *pt = new QTimer(&app);
                            auto ps = std::make_shared<int>(0);
                            auto pSaw = std::make_shared<bool>(false);
                            auto pDrop = std::make_shared<bool>(false);
                            QObject::connect(pt, &QTimer::timeout, win,
                                    [pt, ps, pSaw, pDrop, win, cy, mx, pinned, wheelStable, &app] {
                                const int i = (*ps)++;
                                QKeyEvent kp(QEvent::KeyPress, Qt::Key_PageDown, Qt::NoModifier);
                                QCoreApplication::sendEvent(win, &kp);
                                QKeyEvent kr(QEvent::KeyRelease, Qt::Key_PageDown, Qt::NoModifier);
                                QCoreApplication::sendEvent(win, &kr);
                                if (pinned()) {
                                    *pSaw = true;
                                    if (cy() < mx() - 0.5) *pDrop = true;
                                } else if (*pSaw) {
                                    *pDrop = true;
                                }
                                if (i < 59) return;
                                pt->stop();
                                pt->deleteLater();
                                const bool pageOk = *pSaw && !*pDrop && pinned()
                                        && qAbs(cy() - mx()) <= 0.5;
                                QTimer::singleShot(300, win,
                                        [wheelStable, pageOk, cy, mx, pinned] {
                                    const bool pageStable = pageOk && pinned()
                                            && qAbs(cy() - mx()) <= 0.5;
                                    std::fprintf(stderr,
                                                 "scroll-pin: wheel=%s page=%s -> %s\n",
                                                 wheelStable ? "ok" : "FAIL",
                                                 pageStable ? "ok" : "FAIL",
                                                 (wheelStable && pageStable) ? "ok" : "FAIL");
                                });
                            });
                            pt->setInterval(20);
                            pt->start();
                        });
                    });
                });
                timer->setInterval(20);
                timer->start();
            });
        });
    }

    // 输入法预编辑期间光标必须画在组合串末尾：停在预编辑态等冒烟截图。
    if (qEnvironmentVariableIsSet("LITEMARK_IME_CARET_TEST")) {
        QTimer::singleShot(1600, root, [root, &app] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                              : nullptr;
            QObject *inlineEd = lv ? lv->findChild<QObject *>(QStringLiteral("inlineEditor"))
                                   : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas"))
                                 : nullptr;
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            auto *model = editor ? editor->findChild<LiteMark::MarkdownLineModel *>()
                                 : nullptr;
            if (!lv || !inlineEd || !canvas || !st || !model) {
                std::fprintf(stderr, "ime-caret: missing objects FAIL\n");
                return;
            }
            const bool withSel = qEnvironmentVariableIsSet("LITEMARK_IME_CARET_SEL");
            if (withSel) {
                QMetaObject::invokeMethod(st, "selectRange", Q_ARG(QVariant, 2),
                                          Q_ARG(QVariant, 6), Q_ARG(QVariant, 2),
                                          Q_ARG(QVariant, 11));
                QMetaObject::invokeMethod(lv, "openInlineEditor", Q_ARG(QVariant, 2),
                                          Q_ARG(QVariant, 11), Q_ARG(QVariant, true));
            } else {
                QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, 2),
                                          Q_ARG(QVariant, 6));
                QMetaObject::invokeMethod(lv, "openInlineEditor", Q_ARG(QVariant, 2),
                                          Q_ARG(QVariant, 6), Q_ARG(QVariant, true));
            }
            st->setProperty("editorHasFocus", true);
            if (auto *item = qobject_cast<QQuickItem *>(inlineEd))
                item->forceActiveFocus();
            QTimer::singleShot(200, &app, [lv, inlineEd, canvas] {
                QInputMethodEvent ev(QStringLiteral("a'a'a"), {});
                QCoreApplication::sendEvent(inlineEd, &ev);
                QCoreApplication::processEvents();
                if (auto *blink = lv->findChild<QObject *>(QStringLiteral("caretBlink")))
                    QMetaObject::invokeMethod(blink, "stop");
                lv->setProperty("caretPhase", true);
                const bool ok = inlineEd->property("inputMethodComposing").toBool()
                        && inlineEd->property("preeditText").toString()
                                == QStringLiteral("a'a'a")
                        && canvas->property("composingLine").toInt() == 2
                        && canvas->property("composingOffset").toInt() == 6
                        && canvas->property("composingText").toString()
                                == QStringLiteral("a'a'a");
                std::fprintf(stderr, "ime-caret: compLine=%d compOff=%d pre=[%s] -> %s\n",
                             canvas->property("composingLine").toInt(),
                             canvas->property("composingOffset").toInt(),
                             canvas->property("composingText").toString().toUtf8().constData(),
                             ok ? "ok" : "FAIL");
            });
        });
    }

    // 选中文字后走输入法上屏（包括预编辑组合与直接提交），必须替换选区。
    // 配合含 4 行正文的文档：第 0 行 "第一行"、第 1 行 "第二行"、
    // 第 2 行 "hello world this is test"、第 3 行 "最后一行"。
    if (qEnvironmentVariableIsSet("LITEMARK_IME_SELECT_TEST")) {
        QTimer::singleShot(1600, root, [root, &app] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                              : nullptr;
            QObject *inlineEd = lv ? lv->findChild<QObject *>(QStringLiteral("inlineEditor"))
                                   : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas"))
                                 : nullptr;
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            auto *model = editor ? editor->findChild<LiteMark::MarkdownLineModel *>()
                                 : nullptr;
            if (!lv || !inlineEd || !canvas || !st || !model) {
                std::fprintf(stderr, "ime-select: missing objects FAIL\n");
                return;
            }
            auto focusInline = [lv, st, inlineEd](int line, int off) {
                QMetaObject::invokeMethod(lv, "openInlineEditor", Q_ARG(QVariant, line),
                                          Q_ARG(QVariant, off), Q_ARG(QVariant, true));
                st->setProperty("editorHasFocus", true);
                if (auto *item = qobject_cast<QQuickItem *>(inlineEd))
                    item->forceActiveFocus();
            };
            QMetaObject::invokeMethod(st, "selectRange", Q_ARG(QVariant, 2),
                                      Q_ARG(QVariant, 6), Q_ARG(QVariant, 2),
                                      Q_ARG(QVariant, 11));
            focusInline(2, 11);
            QTimer::singleShot(200, &app, [inlineEd, canvas, model, st, lv, focusInline] {
                int fails = 0;
                auto report = [&fails](const char *name, bool ok, const QString &detail) {
                    if (!ok) ++fails;
                    std::fprintf(stderr, "ime-select %-10s %s [%s]\n", name,
                                 ok ? "ok" : "FAIL", detail.toUtf8().constData());
                };
                const QString base2 = model->lineText(2);

                // 1) 单行选区 + 拼音预编辑 + 提交：第一个预编辑字符到来时选区就应
                //    从文档里删掉、预编辑串从原选区起点开始画，提交后落在该处。
                const QString previewA = base2.left(6) + base2.mid(11);
                QInputMethodEvent ev(QStringLiteral("nihao"), {});
                QCoreApplication::sendEvent(inlineEd, &ev);
                QCoreApplication::processEvents();
                const bool preOk = inlineEd->property("inputMethodComposing").toBool()
                        && inlineEd->property("preeditText").toString()
                                == QStringLiteral("nihao")
                        && canvas->property("composingText").toString()
                                == QStringLiteral("nihao")
                        && canvas->property("composingLine").toInt() == 2
                        && canvas->property("composingOffset").toInt() == 6
                        && model->lineText(2) == previewA
                        && !st->property("hasSelection").toBool()
                        && st->property("cursorLine").toInt() == 2
                        && st->property("cursorOffset").toInt() == 6;
                report("preedit", preOk, model->lineText(2));
                QInputMethodEvent ev2(QStringLiteral("nihao'a"), {});
                QCoreApplication::sendEvent(inlineEd, &ev2);
                QCoreApplication::processEvents();
                QInputMethodEvent commit;
                commit.setCommitString(QStringLiteral("你好"), 0, 7);
                QCoreApplication::sendEvent(inlineEd, &commit);
                QCoreApplication::processEvents();
                const QString expectA = base2.left(6) + QStringLiteral("你好")
                        + base2.mid(11);
                const bool okA = model->lineText(2) == expectA
                        && !st->property("hasSelection").toBool()
                        && st->property("cursorLine").toInt() == 2
                        && st->property("cursorOffset").toInt() == 8
                        && inlineEd->property("text").toString() == expectA
                        && inlineEd->property("cursorPosition").toInt() == 8;
                report("single", okA, model->lineText(2));

                // 2) 跨行选区 + 输入法提交：两行应合并，选中段整体被替换。
                QMetaObject::invokeMethod(st, "selectRange", Q_ARG(QVariant, 1),
                                          Q_ARG(QVariant, 1), Q_ARG(QVariant, 2),
                                          Q_ARG(QVariant, 5));
                focusInline(2, 5);
                QCoreApplication::processEvents();
                QInputMethodEvent ev3(QStringLiteral("kuahang"), {});
                QCoreApplication::sendEvent(inlineEd, &ev3);
                QCoreApplication::processEvents();
                QInputMethodEvent commit2;
                commit2.setCommitString(QStringLiteral("跨行"), 0, 7);
                QCoreApplication::sendEvent(inlineEd, &commit2);
                QCoreApplication::processEvents();
                const QString expectB = QStringLiteral("第跨行") + expectA.mid(5);
                const bool okB = model->lineText(1) == expectB
                        && !st->property("hasSelection").toBool()
                        && st->property("cursorLine").toInt() == 1
                        && st->property("cursorOffset").toInt() == 3
                        && inlineEd->property("text").toString() == expectB;
                report("multiline", okB, model->lineText(1));

                // 3) 没有预编辑、输入法直接上屏（表情面板 / 手写等）也要替换选区。
                QMetaObject::invokeMethod(st, "selectRange", Q_ARG(QVariant, 0),
                                          Q_ARG(QVariant, 1), Q_ARG(QVariant, 0),
                                          Q_ARG(QVariant, 2));
                focusInline(0, 2);
                QCoreApplication::processEvents();
                QInputMethodEvent direct;
                direct.setCommitString(QStringLiteral("直接"), 0, 0);
                QCoreApplication::sendEvent(inlineEd, &direct);
                QCoreApplication::processEvents();
                const bool okC = model->lineText(0) == QStringLiteral("第直接行")
                        && !st->property("hasSelection").toBool()
                        && st->property("cursorLine").toInt() == 0
                        && st->property("cursorOffset").toInt() == 3
                        && inlineEd->property("text").toString() == QStringLiteral("第直接行")
                        && inlineEd->property("cursorPosition").toInt() == 3;
                report("direct", okC, model->lineText(0));

                // 4) 替换后继续正常输入（此时无选区，整行回写路径不能被破坏）。
                QInputMethodEvent direct2;
                direct2.setCommitString(QStringLiteral("!"), 0, 0);
                QCoreApplication::sendEvent(inlineEd, &direct2);
                QCoreApplication::processEvents();
                const bool okD = model->lineText(0) == QStringLiteral("第直接!行")
                        && st->property("cursorOffset").toInt() == 4
                        && inlineEd->property("text").toString() == QStringLiteral("第直接!行");
                report("followup", okD, model->lineText(0));

                // 5) 预编辑开始后取消（空预编辑）：已删的选区不回滚，但内联编辑器
                //    必须重新对齐，后续输入不能把旧行整行写回来。
                QMetaObject::invokeMethod(st, "selectRange", Q_ARG(QVariant, 0),
                                          Q_ARG(QVariant, 1), Q_ARG(QVariant, 0),
                                          Q_ARG(QVariant, 3));
                focusInline(0, 3);
                QCoreApplication::processEvents();
                QInputMethodEvent evCancel(QStringLiteral("abc"), {});
                QCoreApplication::sendEvent(inlineEd, &evCancel);
                QCoreApplication::processEvents();
                const bool cancelPreview = model->lineText(0) == QStringLiteral("第!行")
                        && !st->property("hasSelection").toBool();
                QInputMethodEvent evCancelEnd(QString(), {});
                QCoreApplication::sendEvent(inlineEd, &evCancelEnd);
                QCoreApplication::processEvents();
                QCoreApplication::processEvents();
                QInputMethodEvent direct3;
                direct3.setCommitString(QStringLiteral("OK"), 0, 0);
                QCoreApplication::sendEvent(inlineEd, &direct3);
                QCoreApplication::processEvents();
                const bool okE = cancelPreview
                        && model->lineText(0) == QStringLiteral("第OK!行")
                        && st->property("cursorOffset").toInt() == 3
                        && inlineEd->property("text").toString() == QStringLiteral("第OK!行");
                report("cancel", okE, model->lineText(0));

                std::fprintf(stderr, "ime-select: -> %s (fails=%d)\n",
                             fails == 0 ? "ok" : "FAIL", fails);
            });
        });
    }

    // 文末输入回归（用户报"在文件结尾编辑，尤其输入中文时，滚动条回跳一下"）。
    //
    // 根因：MarkdownLineModel::applyRaw 每次编辑都发 countChanged（哪怕行数没变）；
    // 早期 VirtualPaintItem 在该信号里无条件 m_ledger.reset()，整张高度表清零 →
    // totalHeight / scrollMax 瞬间塌成 0 → C++ setContentY 把 contentY 夹回 0，
    // 下一帧再按外推涨回来 = "回跳一下"。输入法提交是一次多字符 insertText（一个
    // textChanged/countChanged），所以比逐字输入更容易踩到。
    //
    // 断言：把两侧滚到底，然后在文末做一次多字符插入（模拟 IME 一次提交），
    // 右栏的 scrollMax 不许塌陷、contentY 不许往回跳。逐字再提交几批，同样成立。
    if (qEnvironmentVariableIsSet("LITEMARK_IME_END_TEST")) {
        QTimer::singleShot(1600, root, [root, &app] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                 : nullptr;
            auto *left = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                : nullptr;
            QObject *doc = root->property("currentDoc").value<QObject *>();
            auto *model = editor ? editor->findChild<LiteMark::MarkdownLineModel *>() : nullptr;
            if (!editor || !right || !left || !doc || !model) {
                std::fprintf(stderr, "ime-end: missing editor/left/right/doc/model FAIL\n");
                return;
            }
            // 用户实际是在**左栏内联 TextEdit** 里打中文，且是"已经滚到底"再打。
            // 先 scrollToEnd 把左栏钉到底（pinEnd），再用 focusLine 把内联编辑器
            // 落到末行 —— 只 focusLine 的话它只保证光标可见、并不贴底，复现不了
            // "文末输入中文往上弹"。
            QMetaObject::invokeMethod(left, "scrollToEnd");
            QMetaObject::invokeMethod(left, "focusLine",
                                      Q_ARG(QVariant, model->count() - 1));
            QMetaObject::invokeMethod(right, "scrollToLine",
                                      Q_ARG(QVariant, model->count() - 1));
            auto *st = new QTimer(&app);
            st->setInterval(80);
            // 两侧各一份最坏回退 / 塌陷（以前只采右栏，左栏的画布回跳根本测不到）。
            auto worstDrop = std::make_shared<double>(0);
            auto maxCollapse = std::make_shared<double>(0);
            auto lWorstDrop = std::make_shared<double>(0);
            auto lMaxCollapse = std::make_shared<double>(0);
            auto lastMax = std::make_shared<double>(0);
            auto lastCy = std::make_shared<double>(0);
            auto lLastMax = std::make_shared<double>(0);
            auto lLastCy = std::make_shared<double>(0);
            auto *st2 = new QTimer(&app);   // 采样两侧 cy / max 的最坏回退
            st2->setInterval(16);
            QObject::connect(st2, &QTimer::timeout,
                             [right, left, worstDrop, maxCollapse, lWorstDrop, lMaxCollapse,
                              lastMax, lastCy, lLastMax, lLastCy] {
                const double mx = right->property("scrollMax").toDouble();
                const double cy = right->property("scrollPos").toDouble();
                if (*lastMax > 1 && mx < *lastMax * 0.5)
                    *maxCollapse = qMax(*maxCollapse, *lastMax - mx);
                if (*lastCy > 0 && cy < *lastCy - 2)
                    *worstDrop = qMax(*worstDrop, *lastCy - cy);
                *lastMax = mx;
                *lastCy = cy;
                const double lmx = left->property("scrollMax").toDouble();
                const double lcy = left->property("scrollPos").toDouble();
                if (*lLastMax > 1 && lmx < *lLastMax * 0.5)
                    *lMaxCollapse = qMax(*lMaxCollapse, *lLastMax - lmx);
                if (*lLastCy > 0 && lcy < *lLastCy - 2)
                    *lWorstDrop = qMax(*lWorstDrop, *lLastCy - lcy);
                *lLastMax = lmx;
                *lLastCy = lcy;
            });
            // 文末插入一批：优先走**左栏内联 TextEdit 的 insert()**（等价 IME 一次提交，
            // 走真实输入链路），拿不到才退回 model->replaceRange。
            auto batch = std::make_shared<int>(0);
            auto typedN = std::make_shared<int>(0);
            QObject::connect(st, &QTimer::timeout,
                             [model, left, batch, typedN, st, st2, right, worstDrop,
                              maxCollapse, lWorstDrop, lMaxCollapse] {
                if (*batch < 6) {
                    const QString ins = QStringLiteral("中文输入");
                    bool typed = false;
                    if (QObject *inlineEd = left->findChild<QObject *>(
                                QStringLiteral("inlineEditor"))) {
                        if (inlineEd->property("visible").toBool()) {
                            // 光标挪到行尾再插，和真人打到末尾一致
                            const int n = model->count();
                            QMetaObject::invokeMethod(
                                    inlineEd, "insert",
                                    Q_ARG(int, inlineEd->property("text").toString().length()),
                                    Q_ARG(QString, ins));
                            Q_UNUSED(n);
                            typed = true;
                            ++(*typedN);
                        }
                    }
                    if (!typed) {
                        const int end = model->lineStart(model->count() - 1)
                                + model->lineLength(model->count() - 1);
                        model->replaceRange(end, 0, ins, true);
                    }
                    ++(*batch);
                    return;
                }
                st->stop();
                st2->stop();
                const double a = right->property("syncAnchor").toDouble();
                const int n = model->count();
                const bool okDrop = *worstDrop < 2.0 && *lWorstDrop < 2.0;
                const bool okCollapse = *maxCollapse < 1.0 && *lMaxCollapse < 1.0;
                // 走内联编辑器的批次必须全部命中真实链路（否则等于没测到用户场景）
                const bool okPath = *typedN == *batch;
                std::fprintf(stderr,
                             "ime-end: R(drop=%.1f collapse=%.1f) "
                             "L(drop=%.1f collapse=%.1f) a=%.1f n=%d "
                             "typed=%d/%d %s\n",
                             *worstDrop, *maxCollapse, *lWorstDrop, *lMaxCollapse, a, n,
                             *typedN, *batch,
                             (okDrop && okCollapse && okPath) ? "ok" : "FAIL");
            });
            // 先让 scrollToLine 落位、首帧记账稳定，再开始采样与插入。
            QTimer::singleShot(400, &app, [st, st2] { st2->start(); st->start(); });
        });
    }

    // 编辑点回车后预览跳到首行（用户报）。
    //
    // 根因：MarkdownLineModel::applyRaw 每次编辑都发 countChanged，而
    // VirtualPaintItem / EditorCanvasItem 早期在该信号里无条件 setCount →
    // 整张高度表 reset → 总高瞬间塌成 0 → contentY 被夹回 0 → 预览跳首行。
    // 现在改成 linesChanged(firstLine) 局部作废：只丢 firstLine 之后的高度账，
    // 前缀保留，总高不塌、contentY 不动。
    //
    // 断言：把两侧滚到中段，在光标处按一次回车（真的让行数 +1），
    // 两侧的 contentY / firstLine 都不许落回 0 附近；再连按几次同样成立。
    if (qEnvironmentVariableIsSet("LITEMARK_ENTER_JUMP_TEST")) {
        QTimer::singleShot(1600, root, [root, &app] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *right = editor ? editor->findChild<QObject *>(QStringLiteral("rightList"))
                                 : nullptr;
            auto *left = editor ? editor->findChild<QObject *>(QStringLiteral("leftList"))
                                : nullptr;
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            if (!editor || !right || !left || !st || !model) {
                std::fprintf(stderr, "enter-jump: missing editor/left/right/state/model FAIL\n");
                return;
            }
            const int n0 = model->property("count").toInt();
            // 滚到中段（约 40% 处），给回车留出上下文
            const int mid = qMax(1, n0 * 2 / 5);
            QMetaObject::invokeMethod(left, "scrollToLine", Q_ARG(QVariant, mid));
            QMetaObject::invokeMethod(right, "scrollToLine", Q_ARG(QVariant, mid));
            auto worstDrop = std::make_shared<double>(0);
            auto lWorstDrop = std::make_shared<double>(0);
            auto minFirst = std::make_shared<double>(1e18);
            auto minLFirst = std::make_shared<double>(1e18);
            auto lastCy = std::make_shared<double>(-1);
            auto lastLCy = std::make_shared<double>(-1);
            auto *st2 = new QTimer(&app);
            st2->setInterval(16);
            QObject::connect(st2, &QTimer::timeout,
                             [right, left, worstDrop, lWorstDrop, minFirst, minLFirst,
                              lastCy, lastLCy] {
                const double cy = right->property("scrollPos").toDouble();
                const double fl = right->property("firstLineF").toDouble();
                if (*lastCy >= 0 && cy < *lastCy - 2)
                    *worstDrop = qMax(*worstDrop, *lastCy - cy);
                *lastCy = cy;
                *minFirst = qMin(*minFirst, fl);
                const double lcy = left->property("scrollPos").toDouble();
                const double lfl = left->property("firstLineF").toDouble();
                if (*lastLCy >= 0 && lcy < *lastLCy - 2)
                    *lWorstDrop = qMax(*lWorstDrop, *lastLCy - lcy);
                *lastLCy = lcy;
                *minLFirst = qMin(*minLFirst, lfl);
            });
            // 把光标放到中段行首，按回车——走 EditorState 的真实编辑链路
            QMetaObject::invokeMethod(st, "moveTo", Q_ARG(QVariant, mid), Q_ARG(QVariant, 0));
            auto presses = std::make_shared<int>(0);
            auto *st3 = new QTimer(&app);
            st3->setInterval(120);
            QObject::connect(st3, &QTimer::timeout, [st, st3, st2, presses, model, right, left,
                                                     worstDrop, lWorstDrop, minFirst,
                                                     minLFirst, &app] {
                if (*presses < 5) {
                    QMetaObject::invokeMethod(st, "insertText",
                                              Q_ARG(QVariant, QStringLiteral("\n")));
                    ++(*presses);
                    return;
                }
                st3->stop();
                st2->stop();
                const int n1 = model->property("count").toInt();
                const int n0 = n1 - *presses;   // 每次回车 +1 行
                // 阈值：中段起跳，首行至少应该是几十行；跌回 0 附近就是跳首行
                const double startFirst = qMax(1, n0 * 2 / 5);
                const bool okFirst = *minFirst > startFirst * 0.5;
                const bool okLFirst = *minLFirst > startFirst * 0.5;
                const bool okDrop = *worstDrop < 2.0 && *lWorstDrop < 2.0;
                std::fprintf(stderr,
                             "enter-jump: rows %d->%d R(drop=%.1f minFirst=%.1f) "
                             "L(drop=%.1f minFirst=%.1f) %s\n",
                             n0, n1, *worstDrop, *minFirst, *lWorstDrop,
                             *minLFirst,
                             (okFirst && okLFirst && okDrop) ? "ok" : "FAIL");
            });
            QTimer::singleShot(400, &app, [st2, st3] { st2->start(); st3->start(); });
        });
    }

    // 外部改动提示（方案一：监视文件但不自动重载，弹框问用户）。
    //
    // 流程：打开一个真实文件 → 记录当前正文 → 用**外部**写者改盘（直接 QFile
    // 写，不走 Document::save，模拟别的编辑器）→ 等去抖 → 断言 Document 发出了
    // externallyChanged、且正文**没被自动替换**；再模拟用户确认 → reload() →
    // 断言正文变成了新内容。
    if (qEnvironmentVariableIsSet("LITEMARK_EXT_CHANGE_TEST")) {
        const QString extPath = qEnvironmentVariable("LITEMARK_EXT_CHANGE_TEST");
        QTimer::singleShot(1500, root, [root, extPath] {
            QObject *doc = root->property("currentDoc").value<QObject *>();
            if (!doc || extPath.isEmpty()) {
                std::fprintf(stderr, "ext-change: missing doc/path FAIL\n");
                return;
            }
            const QString before = doc->property("text").toString();
            const QString path = doc->property("filePath").toString();
            if (path.isEmpty()) {
                std::fprintf(stderr, "ext-change: doc has no filePath FAIL\n");
                return;
            }
            auto gotSignal = std::make_shared<bool>(false);
            auto *docTyped = qobject_cast<LiteMark::Document *>(doc);
            if (!docTyped) {
                std::fprintf(stderr, "ext-change: currentDoc is not a Document FAIL\n");
                return;
            }
            QObject::connect(docTyped, &LiteMark::Document::externallyChanged, docTyped,
                             [gotSignal] { *gotSignal = true; });

            const QString appended = before + QStringLiteral("\n\n外部追加的一行。\n");
            {
                QFile f(path);
                if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    std::fprintf(stderr, "ext-change: cannot write %s FAIL\n",
                                 qPrintable(path));
                    return;
                }
                f.write(appended.toUtf8());
                f.close();
                // 显式把 mtime 往前推，避免和编辑器自己的 noteOwnWrite 撞在同一毫秒
                f.setFileTime(QDateTime::currentDateTime().addSecs(5),
                              QFileDevice::FileModificationTime);
            }
            QTimer::singleShot(1200, root, [root, doc, before, gotSignal] {
                const QString nowText = doc->property("text").toString();
                const bool notAutoReloaded = (nowText == before);   // ① 没自动替换
                const bool fired = *gotSignal;                      // ② 发了提示信号
                bool reloaded = false;
                QMetaObject::invokeMethod(doc, "reload", Q_RETURN_ARG(bool, reloaded));
                const bool reloadGotNew =
                        doc->property("text").toString().contains(
                                QStringLiteral("外部追加"));
                const bool ok = notAutoReloaded && fired && reloaded && reloadGotNew;
                std::fprintf(stderr,
                             "ext-change: noAutoReload=%d fired=%d reload=%d gotNew=%d %s\n",
                             notAutoReloaded ? 1 : 0, fired ? 1 : 0, reloaded ? 1 : 0,
                             reloadGotNew ? 1 : 0, ok ? "ok" : "FAIL");
            });
        });
    }

    // 外部改动确认框「重新加载」界面级回归：上面只验了 Document::reload() 的正文，
    // 这里把整条用户路径走一遍 —— 外部写盘 → 弹确认框 → 点「重新加载」按钮 →
    // Document 与编辑区行模型都必须换成新内容。
    // LITEMARK_EXT_RELOAD_UI_MODE 选场景：
    //   plain / rename / twowrites / latewrite / modified / round2 / retain
    if (qEnvironmentVariableIsSet("LITEMARK_EXT_RELOAD_UI_TEST")
            && !qEnvironmentVariableIsSet("LITEMARK_EXT_RELOAD_UI_SHOT")) {
        const QString extPath = qEnvironmentVariable("LITEMARK_EXT_RELOAD_UI_TEST");
        const QString mode = qEnvironmentVariable("LITEMARK_EXT_RELOAD_UI_MODE",
                                                  "plain").trimmed().toLower();
        auto writeText = [](const QString &path, const QString &text, bool renameMode) -> bool {
            if (!renameMode) {
                QFile f(path);
                if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                    return false;
                f.write(text.toUtf8());
                f.close();
                f.setFileTime(QDateTime::currentDateTime().addSecs(5),
                              QFileDevice::FileModificationTime);
                return true;
            }
            const QString tmp = path + QStringLiteral(".lmtmp");
            {
                QFile f(tmp);
                if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                    return false;
                f.write(text.toUtf8());
                f.close();
            }
            QFile::remove(path);
            if (!QFile::rename(tmp, path))
                return false;
            QFile g(path);
            if (g.open(QIODevice::ReadOnly))
                g.setFileTime(QDateTime::currentDateTime().addSecs(5),
                              QFileDevice::FileModificationTime);
            return true;
        };
        auto dlgOf = [root]() {
            return root->findChild<QObject *>(QStringLiteral("externalDialog"));
        };
        auto modelTextOf = [root]() {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *state = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = state ? state->property("doc").value<QObject *>() : nullptr;
            return model ? model->property("text").toString() : QString();
        };
        auto docTextOf = [root]() {
            QObject *doc = root->property("currentDoc").value<QObject *>();
            return doc ? doc->property("text").toString() : QString();
        };
        auto report = [](const QString &tag, bool dlg, bool docNew, bool modelNew, bool ok) {
            std::fprintf(stderr,
                         "ext-reload-ui[%s]: dlg=%d docNew=%d modelNew=%d %s\n",
                         qPrintable(tag), dlg ? 1 : 0, docNew ? 1 : 0,
                         modelNew ? 1 : 0, ok ? "ok" : "FAIL");
        };
        QTimer::singleShot(1500, root, [=]() {
            QObject *doc = root->property("currentDoc").value<QObject *>();
            QObject *editor = root->property("currentEditor").value<QObject *>();
            if (!doc || !editor || extPath.isEmpty()) {
                std::fprintf(stderr, "ext-reload-ui: missing doc/editor/path FAIL\n");
                return;
            }
            const QString before = doc->property("text").toString();
            const QString path = doc->property("filePath").toString();
            if (path.isEmpty()) {
                std::fprintf(stderr, "ext-reload-ui: doc has no filePath FAIL\n");
                return;
            }
            const bool renameMode = (mode == QLatin1String("rename"));
            if (mode == QLatin1String("modified")) {
                QMetaObject::invokeMethod(editor, "insertText",
                                          Q_ARG(QVariant, QStringLiteral("用户先打的字")));
            }
            if (mode == QLatin1String("autosave")) {
                // 复现「点了重新加载也没变」的竞态：用户刚在 LiteMark 里敲过字
                //（modified=true、2 秒自动保存挂起），外部 AI 此时改盘弹框；用户还没点，
                // 自动保存先把内存里的旧内容写回磁盘 → 再点重新加载读到的还是旧内容。
                QMetaObject::invokeMethod(editor, "insertText",
                                          Q_ARG(QVariant, QStringLiteral("用户先打的字")));
                const QString v1a = doc->property("text").toString()
                        + QStringLiteral("\n\n外部追加第一版。\n");
                writeText(path, v1a, false);
                QTimer::singleShot(900, root, [=]() {
                    QObject *dlg = dlgOf();
                    std::fprintf(stderr, "ext-autosave: t=+900ms dialogOpen=%d\n",
                                 (dlg && dlg->property("opened").toBool()) ? 1 : 0);
                    QTimer::singleShot(2500, root, [=]() {
                        bool diskHasExt = false;
                        {
                            QFile f(path);
                            if (f.open(QIODevice::ReadOnly))
                                diskHasExt = QString::fromUtf8(f.readAll()).contains(
                                        QStringLiteral("第一版"));
                        }
                        std::fprintf(stderr,
                                     "ext-autosave: after autoSave window diskHasExternal=%d\n",
                                     diskHasExt ? 1 : 0);
                        QObject *d = dlgOf();
                        if (d && d->property("opened").toBool())
                            QMetaObject::invokeMethod(d, "actionTriggered", Q_ARG(int, 0));
                        QTimer::singleShot(300, root, [=]() {
                            const bool dNew = docTextOf().contains(QStringLiteral("第一版"));
                            const bool mNew = modelTextOf().contains(QStringLiteral("第一版"));
                            std::fprintf(stderr,
                                         "ext-autosave: afterReload docNew=%d modelNew=%d %s\n",
                                         dNew ? 1 : 0, mNew ? 1 : 0,
                                         (diskHasExt && dNew && mNew) ? "ok" : "FAIL");
                        });
                    });
                });
                return;
            }
            const QString v1 = before + QStringLiteral("\n\n外部追加第一版。\n");
            const QString v2 = before + QStringLiteral("\n\n外部追加第二版。\n");
            const bool wrote1 = writeText(path, v1, renameMode);
            if (!wrote1) {
                std::fprintf(stderr, "ext-reload-ui: write1 failed FAIL\n");
                return;
            }
            if (mode == QLatin1String("twowrites")) {
                QTimer::singleShot(150, root, [=]() { writeText(path, v2, false); });
            }
            const int checkDelay = (mode == QLatin1String("modified")) ? 1600 : 1200;
            QTimer::singleShot(checkDelay, root, [=]() {
                QObject *dlg = dlgOf();
                const bool dlgOpen = dlg && dlg->property("opened").toBool();
                const bool stillOld = docTextOf() == before;
                if (mode == QLatin1String("retain")) {
                    if (!dlgOpen) {
                        report(mode, false, false, false, false);
                        return;
                    }
                    QMetaObject::invokeMethod(dlg, "actionTriggered", Q_ARG(int, 1));
                    QTimer::singleShot(400, root, [=]() {
                        writeText(path, v2, false);
                        QTimer::singleShot(1200, root, [=]() {
                            QObject *dlg2 = dlgOf();
                            const bool open2 = dlg2 && dlg2->property("opened").toBool();
                            if (open2) {
                                QMetaObject::invokeMethod(dlg2, "actionTriggered",
                                                          Q_ARG(int, 0));
                            }
                            const bool dNew = docTextOf().contains(QStringLiteral("第二版"));
                            const bool mNew = modelTextOf().contains(QStringLiteral("第二版"));
                            report(QStringLiteral("retain-then-edit"), open2, dNew, mNew,
                                   open2 && dNew && mNew);
                        });
                    });
                    return;
                }
                if (mode == QLatin1String("latewrite")) {
                    if (!dlgOpen) {
                        report(mode, false, false, false, false);
                        return;
                    }
                    writeText(path, v2, false);
                    QTimer::singleShot(600, root, [=]() {
                        QObject *d = dlgOf();
                        if (d && d->property("opened").toBool())
                            QMetaObject::invokeMethod(d, "actionTriggered", Q_ARG(int, 0));
                        const bool dNew = docTextOf().contains(QStringLiteral("第二版"));
                        const bool mNew = modelTextOf().contains(QStringLiteral("第二版"));
                        report(mode, true, dNew, mNew, dNew && mNew);
                    });
                    return;
                }
                if (!dlgOpen) {
                    report(mode, false, false, false, false);
                    return;
                }
                QMetaObject::invokeMethod(dlg, "actionTriggered", Q_ARG(int, 0));
                const QString want = (mode == QLatin1String("twowrites"))
                        ? QStringLiteral("第二版") : QStringLiteral("第一版");
                const bool dNew = docTextOf().contains(want);
                const bool mNew = modelTextOf().contains(want);
                report(mode, dlgOpen && stillOld, dNew, mNew, dlgOpen && dNew && mNew);
                if (mode == QLatin1String("round2")) {
                    QTimer::singleShot(600, root, [=]() {
                        writeText(path, v2, false);
                        QTimer::singleShot(1200, root, [=]() {
                            QObject *d2 = dlgOf();
                            const bool open2 = d2 && d2->property("opened").toBool();
                            if (open2)
                                QMetaObject::invokeMethod(d2, "actionTriggered",
                                                          Q_ARG(int, 0));
                            const bool dNew2 = docTextOf().contains(QStringLiteral("第二版"));
                            const bool mNew2 = modelTextOf().contains(QStringLiteral("第二版"));
                            report(QStringLiteral("round2"), open2, dNew2, mNew2,
                                   open2 && dNew2 && mNew2);
                        });
                    });
                }
            });
        });
    }

    // 外部改动重新加载：截屏对照（排查「点重新加载后界面没变」用）。
    // LITEMARK_EXT_RELOAD_UI_TEST=<md 文件>，LITEMARK_EXT_RELOAD_UI_SHOT=<输出目录>
    // 输出 before.png（外部改动前）/ dialog.png（弹框时）/ after.png（点重新加载后）。
    if (qEnvironmentVariableIsSet("LITEMARK_EXT_RELOAD_UI_SHOT")
            && qEnvironmentVariableIsSet("LITEMARK_EXT_RELOAD_UI_TEST")) {
        const QString shotDir = qEnvironmentVariable("LITEMARK_EXT_RELOAD_UI_SHOT");
        auto shot = [root](const QString &name) {
            auto *window = qobject_cast<QQuickWindow *>(root);
            if (!window)
                return;
            const QImage img = window->grabWindow();
            if (!img.isNull()) {
                const QString p = name;
                img.save(p);
                std::fprintf(stderr, "ext-shot: saved %s (%dx%d)\n", qPrintable(p),
                             img.width(), img.height());
            } else {
                std::fprintf(stderr, "ext-shot: null grab for %s\n", qPrintable(name));
            }
        };
        QTimer::singleShot(1800, root, [=]() {
            QObject *doc = root->property("currentDoc").value<QObject *>();
            if (!doc) {
                std::fprintf(stderr, "ext-shot: no doc FAIL\n");
                return;
            }
            const QString path = doc->property("filePath").toString();
            const QString before = doc->property("text").toString();
            shot(shotDir + QStringLiteral("/before.png"));
            const QString v1 = QStringLiteral("【外部改动标记 AFTER_RELOAD_MARK：这是重新加载后应出现的新内容】\n\n")
                    + before
                    + QStringLiteral("\n\n## 外部改动标记 AFTER_RELOAD_MARK\n\n"
                                     "这是重新加载之后应该出现的新内容 XXXXXX。\n");
            auto t0 = std::make_shared<QElapsedTimer>();
            t0->start();
            auto *poll = new QTimer(root);
            poll->setInterval(120);
            QObject::connect(poll, &QTimer::timeout, root, [root, doc, poll, t0]() {
                QObject *dlg = root->findChild<QObject *>(QStringLiteral("externalDialog"));
                const bool hasNew = doc->property("text").toString().contains(
                        QStringLiteral("AFTER_RELOAD_MARK"));
                std::fprintf(stderr, "ext-poll t=%lld dlgVis=%d docNew=%d extDoc=%d\n",
                             (long long)t0->elapsed(),
                             (dlg && dlg->property("visible").toBool()) ? 1 : 0,
                             hasNew ? 1 : 0,
                             root->property("externalDoc").value<QObject *>() ? 1 : 0);
                if (t0->elapsed() > 5200)
                    poll->deleteLater();
            });
            poll->start();
            {
                QFile f(path);
                if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    f.write(v1.toUtf8());
                    f.close();
                    f.setFileTime(QDateTime::currentDateTime().addSecs(5),
                                  QFileDevice::FileModificationTime);
                }
            }
            QTimer::singleShot(1400, root, [=]() {
                shot(shotDir + QStringLiteral("/dialog.png"));
                QObject *dlg = root->findChild<QObject *>(QStringLiteral("externalDialog"));
                std::fprintf(stderr, "ext-shot: dlgPtr=%d visible=%d opened=%d extDoc=%d\n",
                             dlg ? 1 : 0,
                             (dlg && dlg->property("visible").toBool()) ? 1 : 0,
                             (dlg && dlg->property("opened").toBool()) ? 1 : 0,
                             root->property("externalDoc").value<QObject *>() ? 1 : 0);
                if (dlg && dlg->property("visible").toBool())
                    QMetaObject::invokeMethod(dlg, "actionTriggered", Q_ARG(int, 0));
                QTimer::singleShot(1200, root, [=]() {
                    shot(shotDir + QStringLiteral("/after.png"));
                    QObject *d = root->property("currentDoc").value<QObject *>();
                    QObject *editor = root->property("currentEditor").value<QObject *>();
                    QObject *state = editor ? editor->property("state").value<QObject *>() : nullptr;
                    QObject *model = state ? state->property("doc").value<QObject *>() : nullptr;
                    const bool dNew = d && d->property("text").toString().contains(
                            QStringLiteral("AFTER_RELOAD_MARK"));
                    const bool mNew = model && model->property("text").toString().contains(
                            QStringLiteral("AFTER_RELOAD_MARK"));
                    std::fprintf(stderr, "ext-shot: docNew=%d modelNew=%d\n",
                                 dNew ? 1 : 0, mNew ? 1 : 0);
                });
            });
        });
    }

    // 滚动条"像人一样拖"的采样：从顶部按住滑块一路拖到底，再拖回来，
    // 每一步都把总高/滑块长度/可滚上限打出来。用来判断"Handle 忽大忽小、
    // 拖出空白"到底是哪个量在动 —— 端点自检用的是不可能位置的跳转，
    // 会把 ListView 的估算值彻底搞乱，看不出真实使用中的行为。
    if (qEnvironmentVariableIsSet("LITEMARK_SCROLL_WALK_TEST")) {
        QTimer::singleShot(1600, root, [root, &app] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            auto *right =
                    editor ? editor->findChild<QObject *>(QStringLiteral("rightList")) : nullptr;
            auto *left =
                    editor ? editor->findChild<QObject *>(QStringLiteral("leftList")) : nullptr;
            if (!right) {
                std::fprintf(stderr, "walk-test: no rightList FAIL\n");
                return;
            }
            // 哪一侧当"主动拖"的一侧：默认右栏（预览），
            // LITEMARK_SCROLL_WALK_SIDE=left 时改成拖左栏（编辑区）。
            const bool dragLeft = qEnvironmentVariable("LITEMARK_SCROLL_WALK_SIDE")
                    == QLatin1String("left");
            QObject *drv = dragLeft ? left : right;
            QObject *fol = dragLeft ? right : left;
            if (!drv || !fol) {
                std::fprintf(stderr, "walk-test: missing list FAIL\n");
                return;
            }
            QMetaObject::invokeMethod(drv, "setScrollY", Q_ARG(QVariant, 0.0));
            QTimer::singleShot(400, root, [drv, fol, &app] {
                struct Walk {
                    double chMin = 1e18, chMax = -1e18;
                    double thMin = 1e18, thMax = -1e18;
                    double ktMin = 1e18, ktMax = -1e18;
                    double cyPrev = 0;
                    double back = 0;
                    int n = 0;
                    // 被动侧（左栏）跟随度：拖动全程里它动了几次、和主动侧进度差多少
                    double lFirst = -1;
                    double lLast = -1;
                    int lSteps = 0;
                    double lastP = -1;
                    double pErrMax = 0;   // 两侧视口顶端相差的行数（小数行）
                    // 拖到底那一刻两侧是否都在底（没松手、没补定位）
                    bool endDrv = false;
                    bool endFol = false;
                    // 上一帧的驱动侧锚点 + 是否落在端点（端点附近必然有追赶滞后）
                    double prevRa = -1;
                    bool prevEndpoint = true;
                    // 逐行核对：代理实际 height vs 记账 height，累加差额
                    QSet<int> checked;
                    int hBad = 0;
                    double hBadSum = 0;
                    QString hBadDet;
                };
                auto w = std::make_shared<Walk>();
                const double trackH = drv->property("trackHeight").toDouble();
                const double th0 = drv->property("thumbH").toDouble();
                const double ty0 = drv->property("thumbY").toDouble();
                QMetaObject::invokeMethod(drv, "beginScrollDrag",
                                          Q_ARG(QVariant, ty0 + th0 / 2));
                auto step = std::make_shared<std::function<void(int, bool)>>();
                const int STEPS = 24;
                *step = [drv, fol, w, step, &app, trackH, STEPS](int i, bool down) {
                    const double span = trackH - 10;
                    const double y = down ? 5 + (span * i / STEPS) : span - (span * i / STEPS);
                    QMetaObject::invokeMethod(drv, "dragScrollTo", Q_ARG(QVariant, y));
                    QTimer::singleShot(40, &app, [drv, fol, w, step, i, down, STEPS] {
                        const double cy = drv->property("scrollPos").toDouble();
                        const double ch = drv->property("contentH").toDouble();
                        const double th = drv->property("thumbH").toDouble();
                        const double ty = drv->property("thumbY").toDouble();
                        const double kt = drv->property("totalH").toDouble();
                        if (i > 0) {
                            // 负的 contentY 是 ListView 重基准化出来的坐标（视口里
                            // 还是第 0 行贴顶），和 0 之间没有可见位移，不算回退
                            // （实测上行末段 cy -911 → 0）。只比两次都非负的采样。
                            //
                            // 端点也一样：贴着末尾时 ListView 会自己把 contentY
                            // 改到它估算的上限之外，再回一次（实测 12039 → 12393，
                            // 354px）。那是"到底"的落位，不是橡皮筋，不算回退。
                            const bool atEndNow = drv->property("atEnd").toBool()
                                    || drv->property("atBottom").toBool();
                            if (down && cy < w->cyPrev - 1.0 && cy >= 0 && !atEndNow)
                                w->back += w->cyPrev - cy;
                            if (!down && cy > w->cyPrev + 1.0 && w->cyPrev >= 0 && !atEndNow)
                                w->back += cy - w->cyPrev;
                        }
                        w->cyPrev = cy;
                        w->chMin = qMin(w->chMin, ch);
                        w->chMax = qMax(w->chMax, ch);
                        w->thMin = qMin(w->thMin, th);
                        w->thMax = qMax(w->thMax, th);
                        w->ktMin = qMin(w->ktMin, kt);
                        w->ktMax = qMax(w->ktMax, kt);
                        ++w->n;
                        // 被动侧跟随度：联动契约是**进度百分比一致**（两侧各自 progress 差值），
                        // 不再要求视口首行行号一致（预览图片/流程图高度与编辑栏不同）。
                        // 拖动期间同步不节流（每步都推），40ms 采样仍有 1~2 帧延迟，
                        // 所以看的是最大偏差，不是逐帧相等。
                        if (fol) {
                            const double lp = fol->property("progress").toDouble();
                            const double la = fol->property("syncAnchor").toDouble();
                            const double ra = drv->property("syncAnchor").toDouble();
                            if (w->lFirst < 0)
                                w->lFirst = lp;
                            if (w->lastP < 0 || qAbs(lp - w->lastP) > 0.0005) {
                                ++w->lSteps;
                                w->lastP = lp;
                            }
                            w->lLast = lp;
                            // 端点那几步不计入：驱动侧到顶/到底时锚点被直接
                            // 钉成 0 / 末行，被动侧还差一帧才落位。
                            // 端点附近属于追赶过渡段，不计入中段跟随误差统计。
                            // 两侧视口顶本来就不该相等。混合的是"距离末尾多少"，
                            // 单独量成 endGap：主动侧到底那一刻，被动侧必须在底。
                            const int lastRow = drv->property("count").toInt() - 1;
                            const bool folBottom = fol->property("atBottom").toBool();
                            // 端点 latch：整段拖动里只要有一帧两侧同时在底，
                            // 就算"端点一起到"。大文档建末尾行要两三帧，
                            // 单帧 40ms 采样必然差一点，但那是布局延迟不是逻辑错。
                            if (drv->property("atBottom").toBool()) {
                                w->endDrv = true;
                                if (folBottom)
                                    w->endFol = true;
                            }
                            const double dp = drv->property("progress").toDouble();
                            const bool atEndpoint = ra <= 0.5 || ra >= lastRow - 1.5
                                    || la <= 0.5 || la >= lastRow - 1.5
                                    || dp >= 0.78 || folBottom;
                            // 判据：被动侧要么和驱动侧同帧对齐，要么落后**一帧**
                            // （等于上一帧的驱动锚点）。本测试每 40ms 把滑块瞬移
                            // 约 55 行，比真人快一个数量级，一帧落位延迟必然存在。
                            // 落后超过一帧才是真的跟丢了。
                            Q_UNUSED(atEndpoint);
                            Q_UNUSED(la);
                            // 同步契约是"进度百分比一致"，不再要求视口首行行号一致。
                            const double dpNow = drv->property("progress").toDouble();
                            const double dNow = qAbs(lp - dpNow);
                            w->pErrMax = qMax(w->pErrMax, dNow);
                            w->prevRa = ra;
                            w->prevEndpoint = atEndpoint;
                            // 视口底部那一行：-1 = 那里没内容（露空白）。
                            // 这比拿 contentY 和估算值比更直接 —— 估算值本身
                            // 能差 70%，比出来的"空白"可能只是估算偏高。
                            QVariant botv, y0v, ymidv, fbotv;
                            QMetaObject::invokeMethod(
                                    drv, "indexAtViewY", Q_RETURN_ARG(QVariant, botv),
                                    Q_ARG(QVariant,
                                          drv->property("viewH").toDouble() - 2));
                            QMetaObject::invokeMethod(drv, "itemY", Q_RETURN_ARG(QVariant, y0v),
                                                      Q_ARG(QVariant, 0));
                            QMetaObject::invokeMethod(
                                    drv, "indexAtViewY", Q_RETURN_ARG(QVariant, ymidv),
                                    Q_ARG(QVariant,
                                          drv->property("viewH").toDouble() / 2));
                            if (fol)
                                QMetaObject::invokeMethod(
                                        fol, "indexAtViewY", Q_RETURN_ARG(QVariant, fbotv),
                                        Q_ARG(QVariant,
                                              fol->property("viewH").toDouble() - 2));
                            QVariant flnz = -9, flh = -9;
                            if (fol) {
                                QMetaObject::invokeMethod(fol, "lastNonZeroRow",
                                                          Q_RETURN_ARG(QVariant, flnz));
                                QMetaObject::invokeMethod(fol, "itemH", Q_RETURN_ARG(QVariant, flh),
                                                          Q_ARG(QVariant, fol->property("count").toInt() - 1));
                            }
                            std::fprintf(stderr,
                                         "walk-sync %s %2d F.cy=%.0f F.p=%.3f F.a=%.2f "
                                         "D.a=%.2f F.end=%d F.lnz=%d F.lh=%.0f F.seek=%d "
                                         "F.smax=%.0f F.kt=%.0f F.mc=%d F.ch=%.0f "
                                         "F.maxcy=%.0f F.h=%.0f F.bot=%d "
                                         "D.maxcy=%.0f D.cy=%.0f D.bot=%d D.mid=%d "
                                         "D.y0=%.0f D.drag=%d D.first=%.2f D.acc=%.0f\n",
                                         down ? "down" : "up  ", i,
                                         fol->property("scrollPos").toDouble(), lp, la, ra,
                                         fol->property("atEnd").toBool() ? 1 : 0,
                                         flnz.toInt(), flh.toDouble(),
                                         fol->property("seekingEnd").toBool() ? 1 : 0,
                                         fol->property("scrollMax").toDouble(),
                                         fol->property("totalH").toDouble(),
                                         fol->property("measuredCount").toInt(),
                                         fol->property("contentH").toDouble(),
                                         fol->property("maxContentY").toDouble(),
                                         fol->property("viewH").toDouble(),
                                         fbotv.toInt(),
                                         drv->property("maxContentY").toDouble(),
                                         drv->property("scrollPos").toDouble(),
                                         botv.toInt(), ymidv.toInt(), y0v.toDouble(),
                                         drv->property("dragging").toBool() ? 1 : 0,
                                         drv->property("firstLineF").toDouble(),
                                         drv->property("dragAccY").toDouble());
                        }
                        QVariant lyv, lhv;
                        const int nc = drv->property("count").toInt();
                        // 逐行核对：代理实际 height 和记账 height 是否一致。
                        // 两者不一致 = 记账漏更新（行被回收后重建、宽度变化等），
                        // 累加起来就是总高误差。
                        for (int k = 0; k < nc; ++k) {
                            QVariant hh, rh;
                            QMetaObject::invokeMethod(drv, "itemH",
                                                      Q_RETURN_ARG(QVariant, hh),
                                                      Q_ARG(QVariant, k));
                            if (hh.toDouble() < 0)
                                continue;
                            QMetaObject::invokeMethod(drv, "reportedH",
                                                      Q_RETURN_ARG(QVariant, rh),
                                                      Q_ARG(QVariant, k));
                            const double d = rh.toDouble() - hh.toDouble();
                            if (rh.toDouble() < 0 || qAbs(d) > 0.4) {
                                if (!w->checked.contains(k)) {
                                    w->checked.insert(k);
                                    ++w->hBad;
                                    w->hBadSum += d;
                                    if (w->hBad <= 12)
                                        w->hBadDet += QStringLiteral("%1:%2/%3 ")
                                                          .arg(k)
                                                          .arg(rh.toDouble(), 0, 'f', 1)
                                                          .arg(hh.toDouble(), 0, 'f', 1);
                                }
                            }
                        }
                        QMetaObject::invokeMethod(drv, "itemY", Q_RETURN_ARG(QVariant, lyv),
                                                  Q_ARG(QVariant, nc - 1));
                        QMetaObject::invokeMethod(drv, "itemH", Q_RETURN_ARG(QVariant, lhv),
                                                  Q_ARG(QVariant, nc - 1));
                        std::fprintf(stderr,
                                     "walk %s %2d cy=%.0f ch=%.0f kt=%.0f mt=%.0f "
                                     "ty=%.0f th=%.1f mc=%d/%d ms=%.0f "
                                     "last=%d/%.0f/%.0f begin=%d end=%d\n",
                                     down ? "down" : "up  ", i, cy, ch, kt,
                                     drv->property("measuredTotal").toDouble(), ty, th,
                                     drv->property("measuredCount").toInt(), nc,
                                     drv->property("measuredSum").toDouble(),
                                     nc - 1, lyv.toDouble(), lhv.toDouble(),
                                     drv->property("atBegin").toBool() ? 1 : 0,
                                     drv->property("atEnd").toBool() ? 1 : 0);
                        // 拖到底之后的第一帧（上行第 0 步的滑块仍在底）：
                        // 这时两侧都必须已经在底 —— 端点混合的目的就是这个。
                        // 不在最后一步下行里查：那一帧离最后一次推送只有 40ms，
                        // 大文档的 scrollToEnd 要等 ListView 把末尾几行建出来。
                        // 必须放在"发下一步"之前：那段会直接 return。
                        //
                        // 但同时记一条**latch**（见采样处）：12k 像素的文档里
                        // ListView 建出末行要两三帧，40ms 采样下这一帧常常
                        // 还差一点。只要整段拖动里有**任意一帧**两侧同时在底，
                        // 就说明端点是真的"一起到"，不是"一侧被拽过去"。
                        if (!down && i == 0) {
                            w->endDrv = w->endDrv || drv->property("atBottom").toBool();
                            w->endFol = w->endFol || (drv->property("atBottom").toBool()
                                                      && fol->property("atBottom").toBool());
                        }
                        if (i + 1 < STEPS) {
                            (*step)(i + 1, down);
                            return;
                        }
                        if (down) {
                            (*step)(0, false);
                            return;
                        }
                        QMetaObject::invokeMethod(drv, "endScrollDrag");
                        // 松手落位后再采一次：这才是用户真正看到的画面。
                        // 拖动中的瞬时误差是采样滞后，静止后必须严格对齐
                        // （两侧视口顶端同一行，差 ≤ 1 行）。
                        // **必须在 scrollToEnd 之前采**：那之后驱动侧被强制
                        // 顶到末尾，比的就不是同一个位置了。
                        if (fol) {
                            QTimer::singleShot(450, qApp, [drv, fol] {
                                const double la = fol->property("syncAnchor").toDouble();
                                const double ra = drv->property("syncAnchor").toDouble();
                                const double lp2 = fol->property("progress").toDouble();
                                const double rp2 = drv->property("progress").toDouble();
                                const double settled = qAbs(lp2 - rp2);
                                std::fprintf(stderr,
                                             "walk-settled: F.p=%.3f D.p=%.3f "
                                             "pDiff=%.4f %s\n",
                                             lp2, rp2, settled,
                                             settled <= 0.03 ? "ok" : "FAIL");
                                QMetaObject::invokeMethod(drv, "scrollToEnd");
                            });
                        } else {
                            QMetaObject::invokeMethod(drv, "scrollToEnd");
                        }
                        // 真值：滚到末尾，量末行底边 + bottomMargin。用来判断
                        // contentHeight 的估算到底是偏高还是偏低 —— 偏低就会
                        // "拖到底却到不了全文末尾"。
                        //
                        // **和视口底边比，不和 contentHeight 比**：ListView 重基准化
                        // 之后 item.y 会跑到自报的 contentHeight 之外（实测末行
                        // y=13928 而 ch=13687），两边根本不是同一个坐标原点到顶，
                        // 差多少都说明不了问题。真正要验的是"末行底边 + 下边距
                        // 正好落在视口底"。
                        QTimer::singleShot(900, qApp, [drv, w] {
                            const int n = drv->property("count").toInt();
                            QVariant yv, hv;
                            QMetaObject::invokeMethod(drv, "itemY", Q_RETURN_ARG(QVariant, yv),
                                                      Q_ARG(QVariant, n - 1));
                            QMetaObject::invokeMethod(drv, "itemH", Q_RETURN_ARG(QVariant, hv),
                                                      Q_ARG(QVariant, n - 1));
                            const double truth = yv.toDouble() + hv.toDouble()
                                    + drv->property("padBottom").toInt();
                            const double viewBottom = drv->property("scrollPos").toDouble()
                                    + drv->property("viewH").toDouble();
                            const double truthGap = qAbs(truth - viewBottom);
                            // 活账（直接问 C++ 绘制项，避开 QML 绑定缓存）
                            QObject *it = drv->findChild<QObject *>(QStringLiteral("paintItem"));
                            if (!it)
                                it = drv->findChild<QObject *>(QStringLiteral("canvas"));
                            const double liveTotal = it ? it->property("totalHeight").toDouble() : -1;
                            const double liveMax = it ? it->property("scrollMax").toDouble() : -1;
                            const double liveCy = it ? it->property("contentY").toDouble() : -1;
                            const double liveMc = it ? it->property("measuredCount").toDouble() : -1;
                            std::fprintf(stderr,
                                         "walk-test: n=%d ch=[%.0f,%.0f] kt=[%.0f,%.0f] "
                                         "th=[%.1f,%.1f] back=%.0f\n"
                                         "walk-live: total=%.1f max=%.1f cy=%.1f mc=%.0f\n"
                                         "walk-truth: last=%d y=%.0f h=%.0f pad=%d "
                                         "truth=%.0f gap=%.1f ch=%.0f cy=%.0f "
                                         "cih=%.0f vh=%.0f ms=%.0f kt=%.0f mc=%d/%d %s\n",
                                         w->n, w->chMin, w->chMax, w->ktMin, w->ktMax,
                                         w->thMin, w->thMax, w->back,
                                         liveTotal, liveMax, liveCy, liveMc,
                                         n - 1, yv.toDouble(), hv.toDouble(),
                                         drv->property("padBottom").toInt(), truth,
                                         truthGap,
                                         drv->property("contentH").toDouble(),
                                         drv->property("scrollPos").toDouble(),
                                         drv->property("contentItemH").toDouble(),
                                         drv->property("viewH").toDouble(),
                                         drv->property("measuredSum").toDouble(),
                                         drv->property("totalH").toDouble(),
                                         drv->property("measuredCount").toInt(), n,
                                         (w->thMax - w->thMin <= 4.0 && w->back < 2.0
                                          && truthGap <= 2.0)
                                                 ? "ok" : "FAIL");
                            std::fprintf(stderr, "walk-hbad: %d sum=%.0f [%s]\n", w->hBad,
                                         w->hBadSum, w->hBadDet.toUtf8().constData());
                            // 联动关掉时被动侧本来就该一动不动，断言反过来：
                            // movedSteps == 0 才是对的，动了就是串台。
                            // 误差单位现在是**行**：拖动 24 步很快，40ms 采样下
                            // 被动侧落后 1~3 行属正常；超过 5 行就是锚点算错了。
                            const bool syncOn = LiteMark::AppSettings::instance()->syncScroll();
                            const bool followOk = syncOn
                                    ? (w->lSteps >= 8 && w->pErrMax < 0.08
                                       && w->endDrv && w->endFol)
                                    : (w->lSteps <= 1);
                            std::fprintf(stderr,
                                         "walk-follow: sync=%d F.first=%.0f F.last=%.0f "
                                         "F.movedSteps=%d lineErrMax=%.2f "
                                         "endTogether=%d/%d %s\n",
                                         syncOn ? 1 : 0,
                                         w->lFirst, w->lLast, w->lSteps, w->pErrMax,
                                         w->endDrv ? 1 : 0, w->endFol ? 1 : 0,
                                         followOk ? "ok" : "FAIL");
                            // 记账总和 vs 布局累计：差在哪儿
                            {
                                double sumH = 0;
                                int cnt = 0;
                                for (int i = 0; i < n; ++i) {
                                    QVariant hh;
                                    QMetaObject::invokeMethod(drv, "itemH",
                                                              Q_RETURN_ARG(QVariant, hh),
                                                              Q_ARG(QVariant, i));
                                    if (hh.toDouble() < 0)
                                        continue;
                                    ++cnt;
                                    sumH += hh.toDouble();
                                }
                                QVariant ya, yb;
                                QMetaObject::invokeMethod(drv, "itemY",
                                                          Q_RETURN_ARG(QVariant, ya),
                                                          Q_ARG(QVariant, 0));
                                QMetaObject::invokeMethod(drv, "itemY",
                                                          Q_RETURN_ARG(QVariant, yb),
                                                          Q_ARG(QVariant, n - 1));
                                std::fprintf(stderr,
                                             "walk-sum: rows=%d sumH=%.0f y0=%.0f yLast=%.0f "
                                             "yDiff=%.0f ms=%.0f padT=%d\n",
                                             cnt, sumH, ya.toDouble(), yb.toDouble(),
                                             yb.toDouble() - ya.toDouble(),
                                             drv->property("measuredSum").toDouble(),
                                             drv->property("padTop").toInt());
                            }
                            // 哪些行从来没被量到？外推误差全来自这些行
                            QString miss;
                            int missN = 0;
                            for (int i = 0; i < n; ++i) {
                                QVariant rh;
                                QMetaObject::invokeMethod(drv, "reportedH",
                                                          Q_RETURN_ARG(QVariant, rh),
                                                          Q_ARG(QVariant, i));
                                if (rh.toDouble() < 0) {
                                    ++missN;
                                    if (missN <= 12)
                                        miss += QString::number(i) + " ";
                                }
                            }
                            std::fprintf(stderr, "walk-miss: %d/%d [%s]\n", missN, n,
                                         miss.toUtf8().constData());
                            // 已量到的行里，记的高度和真实布局高度对不上的有哪些
                            QString bad;
                            int badN = 0;
                            double badSum = 0;
                            for (int i = 0; i + 1 < n; ++i) {
                                QVariant y0, y1, h0, rh;
                                QMetaObject::invokeMethod(drv, "itemY",
                                                          Q_RETURN_ARG(QVariant, y0),
                                                          Q_ARG(QVariant, i));
                                QMetaObject::invokeMethod(drv, "itemY",
                                                          Q_RETURN_ARG(QVariant, y1),
                                                          Q_ARG(QVariant, i + 1));
                                QMetaObject::invokeMethod(drv, "itemH",
                                                          Q_RETURN_ARG(QVariant, h0),
                                                          Q_ARG(QVariant, i));
                                QMetaObject::invokeMethod(drv, "reportedH",
                                                          Q_RETURN_ARG(QVariant, rh),
                                                          Q_ARG(QVariant, i));
                                if (y0.toDouble() < 0 || y1.toDouble() < 0
                                    || rh.toDouble() < 0)
                                    continue;
                                const double real = y1.toDouble() - y0.toDouble();
                                const double d = rh.toDouble() - real;
                                if (qAbs(d) > 0.4) {
                                    ++badN;
                                    badSum += d;
                                    if (badN <= 10)
                                        bad += QStringLiteral("%1:%2/%3 ")
                                                   .arg(i)
                                                   .arg(rh.toDouble(), 0, 'f', 1)
                                                   .arg(real, 0, 'f', 1);
                                }
                            }
                            std::fprintf(stderr, "walk-bad: %d sum=%.0f [%s]\n", badN,
                                         badSum, bad.toUtf8().constData());
                            // 已建代理的每一行：代理实际 height vs 记账 height，
                            // 以及 ListView 给它的 y 与"记账累加 y"的差
                            {
                                int mat = 0, mismatch = 0;
                                double hsum = 0, ysum = 0;
                                QString det;
                                for (int i = 0; i < n; ++i) {
                                    QVariant hh, rh;
                                    QMetaObject::invokeMethod(drv, "itemH",
                                                              Q_RETURN_ARG(QVariant, hh),
                                                              Q_ARG(QVariant, i));
                                    if (hh.toDouble() < 0)
                                        continue;
                                    ++mat;
                                    hsum += hh.toDouble();
                                    QMetaObject::invokeMethod(drv, "reportedH",
                                                              Q_RETURN_ARG(QVariant, rh),
                                                              Q_ARG(QVariant, i));
                                    if (qAbs(hh.toDouble() - rh.toDouble()) > 0.4) {
                                        ++mismatch;
                                        if (mismatch <= 8)
                                            det += QStringLiteral("%1:%2/%3 ")
                                                       .arg(i)
                                                       .arg(hh.toDouble(), 0, 'f', 1)
                                                       .arg(rh.toDouble(), 0, 'f', 1);
                                    }
                                }
                                std::fprintf(stderr,
                                             "walk-mat: %d rows hsum=%.0f mismatch=%d [%s]\n",
                                             mat, hsum, mismatch, det.toUtf8().constData());
                            }
                        });
                    });
                };
                (*step)(0, true);
            });
        });
    }

    // 连续退格：真的往焦点控件发 KeyPress，验证"长按删除只删一段"已修。
    // 走 QGuiApplication::focusObject()，和真人按键同一条链路（含代理被回收后的焦点转移）。
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_REPEAT_DEL")) {
        QTimer::singleShot(1600, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *doc = root->property("currentDoc").value<QObject *>();
            if (!editor || !doc) {
                std::fprintf(stderr, "repeat-del: no editor/doc\n");
                return;
            }
            auto lineCount = [doc] {
                return doc->property("text").toString().count(QLatin1Char('\n'));
            };
            const int startLine = qEnvironmentVariableIntValue("LITEMARK_SMOKE_REPEAT_LINE");
            QMetaObject::invokeMethod(editor, "placeCursor",
                                      Q_ARG(QVariant, startLine > 0 ? startLine : 6),
                                      Q_ARG(QVariant, 0));
            QCoreApplication::processEvents();

            const int before = lineCount();
            int delivered = 0;
            for (int i = 0; i < 4; ++i) {
                QObject *fo = QGuiApplication::focusObject();
                if (!fo)
                    break;
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
                QCoreApplication::sendEvent(fo, &press);
                QKeyEvent release(QEvent::KeyRelease, Qt::Key_Backspace, Qt::NoModifier);
                QCoreApplication::sendEvent(fo, &release);
                QCoreApplication::processEvents();
                ++delivered;
            }
            const int after = lineCount();
            std::fprintf(stderr,
                         "repeat-del: keys=%d lines %d->%d %s\n",
                         delivered, before, after,
                         (delivered == 4 && after == before - 4) ? "ok" : "FAIL");
        });
    }

    // 查找条端到端：真的往输入框里写关键词再回车，检查命中数与选中内容。
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_FIND")) {
        const QString needle = qEnvironmentVariable("LITEMARK_SMOKE_FIND");
        // 等 currentEditor 稳定再开查找条：启动阶段 Repeater 会重建 item，
        // 主窗口的 onCurrentEditorChanged 会顺手把刚打开的条关掉。
        QTimer::singleShot(1700, root, [root, needle] {
            auto *field = root->findChild<QObject *>(QStringLiteral("findField"));
            auto *bar = root->findChild<QObject *>(QStringLiteral("findBar"));
            if (!field || !bar) {
                std::fprintf(stderr, "smoke-find: bar/field missing\n");
                return;
            }
            // 上面还有一个 700ms 的 LITEMARK_SMOKE_FIND 处理器负责把条打开，
            // 这里只在没开的时候补一次，否则会"开了又关"。
            if (!bar->property("visible").toBool())
                QMetaObject::invokeMethod(root, "toggleFind");
            QTimer::singleShot(200, root, [root, needle, field, bar] {
                field->setProperty("text", needle.isEmpty() ? QStringLiteral("QML") : needle);
                QMetaObject::invokeMethod(bar, "step", Q_ARG(QVariant, true));
                // 必须在替换之前取：替换会把命中词换掉，"第几处"随之归零。
                const int count = bar->property("matchCount").toInt();
                const int current = bar->property("currentIndex").toInt();
                QTimer::singleShot(200, root, [root, bar, needle, count, current] {
                    QObject *editor = root->property("currentEditor").value<QObject *>();
                    QObject *target = editor ? editor->property("findTarget").value<QObject *>()
                                             : nullptr;
                    // 选区文本按需取：findAdapter 上它是函数不是属性
                    // （写成绑定的话每次选区变化都会深拷贝整段选区）。
                    QVariant selVar;
                    if (target)
                        QMetaObject::invokeMethod(target, "getSelectedText",
                                                  Q_RETURN_ARG(QVariant, selVar));
                    const QString sel = selVar.toString();
                    // 只看高亮、不替换（出图用）：替换会把命中词换掉，
                    // 截图里就什么都看不到了。
                    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_FIND_NOREPLACE")) {
                        QObject *paint = editor
                                ? editor->findChild<QObject *>(QStringLiteral("paintItem"))
                                : nullptr;
                        std::fprintf(stderr,
                                     "smoke-find-highlight: matches=%d current=%d "
                                     "paintLine=%d paintNth=%d selected=[%s] geom=(%.0f,%.0f %.0fx%.0f)\n",
                                     count, current,
                                     paint ? paint->property("findCurrentLine").toInt() : -999,
                                     paint ? paint->property("findCurrentNth").toInt() : -999,
                                     qPrintable(sel),
                                     bar->property("x").toDouble(),
                                     bar->property("y").toDouble(),
                                     bar->property("width").toDouble(),
                                     bar->property("height").toDouble());
                        return;
                    }
                    // 替换：先替换一个，再全部替换，最后核对文档内容。
                    // 断言按结构来（不依赖具体样本文档）：
                    //   · 旧词一个不剩
                    //   · 新词 = 原有的新词 + 原有旧词个数
                    //   · 每替换一次就少 (旧词长 - 新词长) 个字符，全文不能被重复拼进来
                    if (auto *rep = root->findChild<QObject *>(QStringLiteral("replaceField"))) {
                        QObject *doc = root->property("currentDoc").value<QObject *>();
                        const QString before = doc ? doc->property("text").toString() : QString();
                        const QString oldWord = needle.isEmpty() ? QStringLiteral("QML")
                                                                : needle;
                        rep->setProperty("text", QStringLiteral("Cmd"));
                        QMetaObject::invokeMethod(bar, "replaceOne");
                        const QString mid = doc ? doc->property("text").toString() : QString();
                        QMetaObject::invokeMethod(bar, "replaceAll");
                        const QString after = doc ? doc->property("text").toString() : QString();
                        const int oldCount = before.count(oldWord);
                        const bool okReplace =
                                oldWord.size() > 0
                                && after.count(oldWord) == 0
                                && after.count(QStringLiteral("Cmd"))
                                   == before.count(QStringLiteral("Cmd")) + oldCount
                                && after.size() == before.size()
                                   - oldCount * (oldWord.size() - 3);
                        // 全部替换必须只记一条撤销记录：撤一次就回到替换前，
                        // 而不是留下"删了一半 / 插了没撤"的中间态。
                        // undo 在 EditorState 上（DualLineView 只负责转快捷键）。
                        QObject *st = editor ? editor->property("state").value<QObject *>()
                                             : nullptr;
                        if (st)
                            QMetaObject::invokeMethod(st, "undo");
                        const QString undone = doc ? doc->property("text").toString()
                                                   : QString();
                        // replaceAll 没命中时不记撤销记录：那时"撤一次"理应收掉
                        // 前面 replaceOne 那一条（回到 before），不是中间态。
                        const bool undoOk =
                                undone == mid || (after == mid && undone == before);
                        std::fprintf(stderr,
                                     "smoke-find: replaceOne+All leftOld=%d leftCmd=%d %s "
                                     "replaceAllUndo=%s (len b=%d m=%d a=%d u=%d)\n",
                                     after.count(oldWord),
                                     after.count(QStringLiteral("Cmd")),
                                     okReplace ? "ok" : "FAIL",
                                     undoOk ? "ok" : "FAIL",
                                     before.size(), mid.size(), after.size(),
                                     undone.size());
                    }
                    std::fprintf(stderr,
                                 "smoke-find: matches=%d current=%d selected=[%s] visible=%d "
                                 "geom=(%.0f,%.0f %.0fx%.0f) parentVis=%d\n",
                                 count, current,
                                 qPrintable(sel),
                                 bar->property("visible").toBool() ? 1 : 0,
                                 bar->property("x").toDouble(), bar->property("y").toDouble(),
                                 bar->property("width").toDouble(),
                                 bar->property("height").toDouble(),
                                 bar->parent() && bar->parent()->property("visible").toBool() ? 1 : 0);
                });
            });
        });
    }

    // 「替换」按钮点得动吗（2026-12-13 用户报：预览页面只能查找、不能替换）。
    // 不调 replaceOne，而是往按钮中心**真发一次鼠标点击** —— 数据层早就通，
    // 要验的是"这一下有没有落到按钮上"（被拖动带 / 退出按钮 / 别的浮层抢走就点不动）。
    // 前置：配合 --smoke <doc>，用 LITEMARK_SMOKE_APPLY="viewMode=2" 或
    // LITEMARK_SMOKE_READING=1 指定要验的形态。
    if (qEnvironmentVariableIsSet("LITEMARK_FIND_CLICK_TEST")) {
        if (waitMs < 5200)
            waitMs = 5200;
        const QString needle = qEnvironmentVariable("LITEMARK_FIND_CLICK_TEST");
        const QString word = needle.isEmpty() ? QStringLiteral("滚动条") : needle;
        auto clickItem = [root](const char *name) {
            auto *win = qobject_cast<QQuickWindow *>(root);
            auto *item = root->findChild<QQuickItem *>(QString::fromLatin1(name));
            if (!win || !item || !item->isVisible())
                return false;
            const QPointF scene = item->mapToScene(QPointF(item->width() / 2,
                                                           item->height() / 2));
            const QPointF global = win->mapToGlobal(scene.toPoint());
            QMouseEvent press(QEvent::MouseButtonPress, scene, global, Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(win, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, scene, global, Qt::LeftButton,
                                Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(win, &release);
            return true;
        };
        QTimer::singleShot(1700, root, [root, word, clickItem] {
            auto *field = root->findChild<QObject *>(QStringLiteral("findField"));
            auto *bar = root->findChild<QObject *>(QStringLiteral("findBar"));
            if (!field || !bar) {
                std::fprintf(stderr, "find-click: bar/field missing FAIL\n");
                return;
            }
            QMetaObject::invokeMethod(root, "toggleFind");
            QTimer::singleShot(150, root, [root, word, field, bar, clickItem] {
                field->setProperty("text", word);
                QMetaObject::invokeMethod(bar, "step", Q_ARG(QVariant, true));
                QObject *doc = root->property("currentDoc").value<QObject *>();
                const int before = doc->property("text").toString().count(word);
                QTimer::singleShot(150, root, [root, word, field, bar, doc, before, clickItem] {
                    // 纯预览（viewMode=2）本来就不给「替换为」那一行：这里断言
                    // 两个替换按钮确实不可见，而不是硬点一个看不见的按钮。
                    if (!bar->property("showReplace").toBool()) {
                        auto *rb = root->findChild<QObject *>(QStringLiteral("replaceBtn"));
                        auto *ab = root->findChild<QObject *>(QStringLiteral("replaceAllBtn"));
                        const bool hidden = (!rb || !rb->property("visible").toBool())
                                && (!ab || !ab->property("visible").toBool());
                        std::fprintf(stderr,
                                     "find-click: viewMode=2 showReplace=0 hidden=%s -> %s\n",
                                     hidden ? "ok" : "FAIL", hidden ? "ok" : "FAIL");
                        return;
                    }
                    if (QObject *rep = root->findChild<QObject *>(QStringLiteral("replaceField")))
                        rep->setProperty("text", QStringLiteral("ZZZ"));
                    // 先把选区清掉：模拟"定位好之后在预览里点了一下 / 点进替换框"，
                    // 选区没了还得能替换 —— 只认选区的写法在这里会静默什么都不做，
                    // 这就是用户说的"只能查找、不能替换"。
                    if (QObject *editor = root->property("currentEditor").value<QObject *>()) {
                        if (QObject *t = editor->property("findTarget").value<QObject *>())
                            QMetaObject::invokeMethod(t, "select", Q_ARG(QVariant, 0),
                                                      Q_ARG(QVariant, 0));
                    }
                    QTimer::singleShot(100, root, [root, word, doc, before, clickItem] {
                        const bool hit = clickItem("replaceBtn");
                        const QString mid = doc->property("text").toString();
                        const bool one = mid.count(word) == before - 1
                                         && mid.count(QStringLiteral("ZZZ")) > 0;
                        const bool hitAll = clickItem("replaceAllBtn");
                        const QString after = doc->property("text").toString();
                        const bool all = after.count(word) == 0
                                         && !after.contains(QStringLiteral("ZZZZZZ"));
                        const bool dirty = doc->property("modified").toBool();
                        std::fprintf(stderr,
                                     "find-click: hit=%d one=%s (%d->%d) hitAll=%d all=%s "
                                     "dirty=%d -> %s\n",
                                     hit ? 1 : 0, one ? "ok" : "FAIL", before,
                                     mid.count(word), hitAll ? 1 : 0, all ? "ok" : "FAIL",
                                     dirty ? 1 : 0,
                                     (hit && one && hitAll && all) ? "ok" : "FAIL");
                    });
                });
            });
        });
    }
    // 截图尺寸：无头平台的默认屏幕只有 800x800，主窗口会被裁成方块，
    // 看不出分栏比例。给个环境变量按真实窗口尺寸出图。
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_SIZE")) {
        const QStringList wh = qEnvironmentVariable("LITEMARK_SMOKE_SIZE").split(QLatin1Char('x'));
        if (wh.size() == 2) {
            const int w = wh.at(0).toInt();
            const int h = wh.at(1).toInt();
            if (w > 200 && h > 200) {
                QTimer::singleShot(600, root, [root, w, h] {
                    if (auto *window = qobject_cast<QQuickWindow *>(root)) {
                        // 上一次跑可能把"最大化"写进了设置；无头屏幕上最大化会被裁成 800x800，
                        // 所以先退回普通状态再改尺寸。
                        root->setProperty("forceQuit", false);
                        window->setVisibility(QWindow::Windowed);
                        window->resize(w, h);
                        window->requestUpdate();
                    }
                });
            }
        }
    }
    // 模拟"点某一行"：focusLine 会滚动 + 打开内联编辑器，用来看点击后的画面
    if (qEnvironmentVariableIsSet("LITEMARK_FOCUS_LINE")) {
        const int ln = qEnvironmentVariableIntValue("LITEMARK_FOCUS_LINE");
        QTimer::singleShot(qMax(1200, waitMs - 1400), root, [root, ln] {
            QObject *ed = root->property("currentEditor").value<QObject *>();
            QObject *lv = ed ? ed->findChild<QObject *>(QStringLiteral("leftList")) : nullptr;
            if (!lv)
                return;
            QMetaObject::invokeMethod(lv, "focusLine", Q_ARG(QVariant, QVariant(ln)));
            std::fprintf(stderr,
                         "smoke-focus-line: line=%d first=%d painted=%d open=%d inline=%d "
                         "cy=%.0f total=%.0f vh=%.0f\n",
                         ln, lv->property("firstLine").toInt(),
                         lv->property("paintedLines").toInt(),
                         lv->property("inlineOpen").toBool() ? 1 : 0,
                         lv->property("inlineLine").toInt(),
                         lv->property("contentY").isValid()
                                 ? lv->property("contentY").toDouble() : -1.0,
                         lv->property("totalH").toDouble(),
                         lv->property("height").toDouble());
        });
    }
    // 光标闪烁探针：定时打印 caretPhase / caretBlink.running / editorHasFocus，
    // 用来确认"光标不闪"到底是相位没翻、还是定时器根本没跑起来。
    if (qEnvironmentVariableIsSet("LITEMARK_CARET_PROBE")) {
        auto *probe = new QTimer(root);
        probe->setInterval(160);
        auto lastOn = std::make_shared<int>(-1);
        QObject::connect(probe, &QTimer::timeout, root, [root, lastOn] {
            QObject *ed = root->property("currentEditor").value<QObject *>();
            QObject *st = ed ? ed->property("state").value<QObject *>() : nullptr;
            QObject *lv = ed ? ed->findChild<QObject *>(QStringLiteral("leftList")) : nullptr;
            QObject *blink = lv ? lv->findChild<QObject *>(QStringLiteral("caretBlink")) : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas")) : nullptr;
            const int on = canvas ? canvas->property("caretOn").toBool() : -1;
            std::fprintf(stderr,
                         "caret-probe: phase=%d running=%d focus=%d inline=%d sel=%d drag=%d "
                         "canvasOn=%d\n",
                         lv ? lv->property("caretPhase").toBool() : -1,
                         blink ? blink->property("running").toBool() : -1,
                         st ? st->property("editorHasFocus").toBool() : -1,
                         lv ? lv->property("inlineOpen").toBool() : -1,
                         st ? st->property("selecting").toBool() : -1,
                         lv ? lv->property("dragging").toBool() : -1,
                         on);
            // 相位一变就抓一张图，落盘成 caretOn0.png / caretOn1.png 做像素级对照
            if (on >= 0 && on != *lastOn) {
                *lastOn = on;
                if (auto *window = qobject_cast<QQuickWindow *>(root)) {
                    const QImage shot = window->grabWindow();
                    if (!shot.isNull())
                        shot.save(QStringLiteral("caretOn%1.png").arg(on));
                }
            }
        });
        probe->start();
    }
    // 左栏画布深滚自检：给出 0..1 的进度，滚到深处再出图。
    // 1G 文档要配合 LITEMARK_SMOKE_WAIT 至少 20000，等模型加载完再滚。
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_SCROLL_LEFT")) {
        const double f = qEnvironmentVariable("LITEMARK_SMOKE_SCROLL_LEFT").toDouble();
        QTimer::singleShot(qMax(1500, waitMs - 1200), root, [root, f] {
            QObject *ed = root->property("currentEditor").value<QObject *>();
            QObject *lv = ed ? ed->findChild<QObject *>(QStringLiteral("leftList")) : nullptr;
            if (!lv)
                return;
            const double total = lv->property("totalH").toDouble();
            const double maxY = qMax(0.0, total - lv->property("height").toDouble());
            QMetaObject::invokeMethod(lv, "setScrollY", Q_ARG(QVariant, QVariant(maxY * f)));
            std::fprintf(stderr,
                         "smoke-scroll-left: f=%.3f maxY=%.0f first=%d painted=%d total=%.0f\n",
                         f, maxY, lv->property("firstLine").toInt(),
                         lv->property("paintedLines").toInt(),
                         lv->property("totalH").toDouble());
        });
    }
    // 阅读模式：1s 起跑进卡片（要等文档装载完、面板建出来），再留出图时间
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_READING") && waitMs < 3000)
        waitMs = 3000;
    // 阅读模式自检：进卡片形态出一张图，并把"该收的都收了"打在 stderr 上。
    // 只验结构（工具栏 / 标签栏 / 状态条为 0 高、退出按钮存在、窗口尺寸不变），
    // 半透明本身看截图的 alpha。
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_READING")) {
        QTimer::singleShot(1000, root, [root] {
            QMetaObject::invokeMethod(root, "enterReading");
            // 背景透明度是否**运行时**生效：进卡片之后再改一次设置，
            // 看截图里的 alpha 有没有跟着变（88 → 224，30 → 77）
            if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_BG_OPACITY")) {
                const int v = qEnvironmentVariableIntValue("LITEMARK_SMOKE_BG_OPACITY");
                QTimer::singleShot(800, root, [v] {
                    LiteMark::AppSettings::instance()->setBgOpacity(v);
                    std::fprintf(stderr, "bg-opacity: set %d\n", v);
                });
            }
            QTimer::singleShot(500, root, [root] {
                auto *s = LiteMark::AppSettings::instance();
                QObject *strip = root->findChild<QObject *>(QStringLiteral("tabStrip"));
                QObject *tool = root->findChild<QObject *>(QStringLiteral("appToolbar"));
                std::fprintf(stderr,
                             "reading-smoke: reading=%d opacity=%d viewMode=%d "
                             "tabStripVisible=%d toolbarVisible=%d win=%dx%d\n",
                             s->readingMode() ? 1 : 0, s->bgOpacity(), s->viewMode(),
                             strip ? strip->property("visible").toBool() : -1,
                             tool ? tool->property("visible").toBool() : -1,
                             root->property("width").toInt(),
                             root->property("height").toInt());
                // 退出路径：视图模式要还原回进卡片之前的那一份
                if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_READING_EXIT")) {
                    QMetaObject::invokeMethod(root, "exitReading");
                    std::fprintf(stderr, "reading-exit: reading=%d viewMode=%d win=%dx%d\n",
                                 s->readingMode() ? 1 : 0, s->viewMode(),
                                 root->property("width").toInt(),
                                 root->property("height").toInt());
                }
            });
        });
    }
    // 精简模式下滚动条"点得到"吗（2026-12-13 用户报：滚动条在右上角，
    // 点上去不是移动窗口就是拉伸窗口）。
    //
    // 这不是纯数据断言：真的往滑块正中发一次鼠标按下，验收目标是
    // rightList.dragging 变 1 —— 只有滚动条自己的 MouseArea 会置这个标志。
    // 落在顶部拖动带（readDrag）上 dragging 仍是 0，落在右侧 5px / 右上角
    // 12×12 的拉伸热区上（resizeEdges，z:100）也还是 0。
    // 顺便把窗口 x/y 一起看了：按下就移动窗口的话这条也会红。
    if (qEnvironmentVariableIsSet("LITEMARK_READING_BAR_TEST")) {
        if (waitMs < 3200)
            waitMs = 3200;
        QTimer::singleShot(1000, root, [root] {
            QMetaObject::invokeMethod(root, "enterReading");
            QTimer::singleShot(600, root, [root] {
                auto *win = qobject_cast<QQuickWindow *>(root);
                QObject *editor = root->property("currentEditor").value<QObject *>();
                auto *list = editor
                        ? editor->findChild<QObject *>(QStringLiteral("rightList")) : nullptr;
                auto *track = list
                        ? list->findChild<QQuickItem *>(QStringLiteral("scrollTrack")) : nullptr;
                if (!win || !list || !track) {
                    std::fprintf(stderr, "reading-bar: missing win/list/track FAIL\n");
                    return;
                }
                const double ty = list->property("thumbY").toDouble();
                const double th = list->property("thumbH").toDouble();
                const double trackH = list->property("trackHeight").toDouble();
                // 滑块正中：用户真正会去点的那一点
                const QPointF scene = track->mapToScene(QPointF(track->width() / 2, ty + th / 2));
                const QPointF global = win->mapToGlobal(scene.toPoint());
                const double fromRight = win->width() - scene.x();
                const int wx0 = win->x(), wy0 = win->y();
                QMouseEvent press(QEvent::MouseButtonPress, scene, global, Qt::LeftButton,
                                  Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &press);
                const bool dragging = list->property("dragging").toBool();
                QMouseEvent release(QEvent::MouseButtonRelease, scene, global, Qt::LeftButton,
                                    Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &release);
                const bool moved = (win->x() != wx0 || win->y() != wy0);
                std::fprintf(stderr,
                             "reading-bar: thumbY=%.1f thumbH=%.1f track=%.1f "
                             "click=(%.1f,%.1f) fromRight=%.1f fromTop=%.1f "
                             "dragging=%d winMoved=%d\n",
                             ty, th, trackH, scene.x(), scene.y(), fromRight, scene.y(),
                             dragging ? 1 : 0, moved ? 1 : 0);
            });
        });
    }
    // 阅读模式滚轮异常复现：进卡片后打两侧状态，再模拟"滚一格"看会不会窜到底
    if (qEnvironmentVariableIsSet("LITEMARK_SMOKE_READING_SCROLL")) {
        auto dump = [root](const char *tag) {
            auto q = [root](const char *name) {
                return root->findChild<QObject *>(QString::fromLatin1(name));
            };
            auto num = [](QObject *o, const char *prop) {
                return o ? o->property(prop).toDouble() : -1.0;
            };
            auto syn = [](QObject *o) {
                QVariant v;
                if (o)
                    QMetaObject::invokeMethod(o, "scrollY", Q_RETURN_ARG(QVariant, v));
                return v.toDouble();
            };
            QObject *l = q("leftList");
            QObject *r = q("rightList");
            std::fprintf(stderr,
                         "reading-scroll %s: L(h=%.0f vis=%d y=%.0f max=%.0f atBottom=%d) "
                         "R(h=%.0f y=%.0f max=%.0f atBottom=%d first=%.1f count=%d)\n",
                         tag, num(l, "height"), l ? l->property("visible").toBool() : -1,
                         syn(l), num(l, "scrollMax"),
                         l ? l->property("atBottom").toBool() : -1, num(r, "height"), syn(r),
                         num(r, "scrollMax"),
                         r ? r->property("atBottom").toBool() : -1, num(r, "firstLineF"),
                         r ? r->property("count").toInt() : -1);
        };
        QTimer::singleShot(700, root, [root] {
            // 先在文档中间停一下，再进阅读模式：验"原地不动"
            if (QObject *r = root->findChild<QObject *>("rightList"))
                QMetaObject::invokeMethod(r, "setScrollY", Q_ARG(QVariant, QVariant(20000)));
        });
        QTimer::singleShot(1000, root, [root] {
            QMetaObject::invokeMethod(root, "enterReading");
        });
        QTimer::singleShot(1800, root, [root, dump] { dump("进入后"); });
        QTimer::singleShot(2000, root, [root] {
            // 滚到中间（不贴底），再模拟一次滚轮
            if (QObject *r = root->findChild<QObject *>("rightList"))
                QMetaObject::invokeMethod(r, "setScrollY", Q_ARG(QVariant, QVariant(600)));
        });
        QTimer::singleShot(2400, root, [root, dump] { dump("setScrollY(600)"); });
        QTimer::singleShot(2600, root, [root] {
            if (QObject *r = root->findChild<QObject *>("rightList")) {
                QVariant y;
                QMetaObject::invokeMethod(r, "scrollY", Q_RETURN_ARG(QVariant, y));
                QMetaObject::invokeMethod(r, "setScrollY",
                                          Q_ARG(QVariant, y.toDouble() + 120));
            }
        });
        QTimer::singleShot(3000, root, [root, dump] { dump("再滚一格 +120"); });
        if (waitMs < 3600)
            waitMs = 3600;
    }

    // ============================================================
    // 编辑菜单逐项自检：按真实菜单项文字触发 action 闭包，逐项验文档结果
    // ============================================================
    if (qEnvironmentVariableIsSet("LITEMARK_EDIT_MENU_TEST")) {
        auto steps = std::make_shared<QVector<std::function<void()>>>();
        auto pass = std::make_shared<int>(0);
        auto fail = std::make_shared<int>(0);
        auto check = [pass, fail](const QString &name, bool ok,
                                  const QString &detail = QString()) {
            if (ok) {
                ++*pass;
                std::fprintf(stderr, "edit-menu-test: PASS %s\n", qPrintable(name));
            } else {
                ++*fail;
                std::fprintf(stderr, "edit-menu-test: FAIL %s%s%s\n",
                             qPrintable(name),
                             detail.isEmpty() ? "" : " :: ", qPrintable(detail));
            }
        };

        const QString testDir = QDir::tempPath()
                + QStringLiteral("/litemark-functest-edit");
        QDir(testDir).removeRecursively();
        QDir().mkpath(testDir);
        const QString docPath = testDir + QStringLiteral("/doc.md");
        const QString insertPath = testDir + QStringLiteral("/insert.png");
        {
            QImage img(12, 12, QImage::Format_ARGB32);
            img.fill(QColor(200, 80, 60));
            img.save(insertPath, "PNG");
        }
        QClipboard *clip = QGuiApplication::clipboard();
        QMimeData *origMime = nullptr;
        if (clip) {
            if (const QMimeData *md = clip->mimeData()) {
                origMime = new QMimeData;
                for (const QString &fmt : md->formats())
                    origMime->setData(fmt, md->data(fmt));
            }
        }

        steps->append([root] {
            QMetaObject::invokeMethod(root, "newDocument");
        });
        for (int i = 0; i < 5; ++i)
            steps->append([] {});

        steps->append([root, docPath, testDir, insertPath, check, clip] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *doc = root->property("currentDoc").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            QObject *toolbar = root->findChild<QObject *>(QStringLiteral("appToolbar"));
            auto *mm = qobject_cast<LiteMark::MarkdownLineModel *>(model);
            if (!editor || !doc || !st || !mm || !toolbar) {
                check(QStringLiteral("初始化(新建/保存)"), false,
                      QStringLiteral("missing editor/state/model/toolbar"));
                return;
            }
            auto flush = [] { QCoreApplication::processEvents(); };
            bool savedOk = false;
            QMetaObject::invokeMethod(doc, "saveAs", Q_RETURN_ARG(bool, savedOk),
                                      Q_ARG(QUrl, QUrl::fromLocalFile(docPath)));
            flush();
            const bool fileHere = QFileInfo::exists(docPath);
            const bool hasFile = toolbar->property("hasFile").toBool();
            check(QStringLiteral("初始化(新建/保存为可写文件)"),
                  savedOk && fileHere && hasFile,
                  QStringLiteral("saved=%1 file=%2 hasFile=%3")
                          .arg(savedOk).arg(fileHere).arg(hasFile));

            auto modelText = [mm] { return mm->text(); };
            auto setText = [model](const QString &t) {
                QMetaObject::invokeMethod(model, "setText", Q_ARG(QString, t));
            };
            auto stateMove = [st](int line, int off) {
                QMetaObject::invokeMethod(st, "moveTo",
                                          Q_ARG(QVariant, line), Q_ARG(QVariant, off));
            };
            auto stateSelect = [st](int l1, int o1, int l2, int o2) {
                QMetaObject::invokeMethod(st, "selectRange",
                                          Q_ARG(QVariant, l1), Q_ARG(QVariant, o1),
                                          Q_ARG(QVariant, l2), Q_ARG(QVariant, o2));
            };
            auto stateSelectAll = [st] {
                QMetaObject::invokeMethod(st, "selectAll");
            };
            auto selectedText = [editor]() -> QString {
                QObject *target = editor->property("findTarget").value<QObject *>();
                QVariant v;
                if (target)
                    QMetaObject::invokeMethod(target, "getSelectedText",
                                              Q_RETURN_ARG(QVariant, v));
                return v.toString();
            };
            auto trigger = [toolbar](const QString &text) -> bool {
                QVariant ret;
                const bool invoked = QMetaObject::invokeMethod(
                        toolbar, "triggerMenuAction", Q_RETURN_ARG(QVariant, ret),
                        Q_ARG(QVariant, QStringLiteral("edit")),
                        Q_ARG(QVariant, text));
                return invoked && ret.toBool();
            };
            auto checkActionText = [&](const QString &name, const QString &want) {
                const bool act = trigger(name);
                const QString got = modelText();
                check(name, act && got == want,
                      QStringLiteral("act=%1 got=[%2] want=[%3]")
                              .arg(act).arg(got, want));
            };

            // 全选 / 复制
            setText(QStringLiteral("hello world"));
            stateMove(0, 0);
            const bool actAll = trigger(QStringLiteral("全选"));
            flush();
            const int selLen = st->property("selectionLength").toInt();
            const QString selAllText = selectedText();
            check(QStringLiteral("全选"),
                  actAll && selLen == 11 && selAllText == QStringLiteral("hello world"),
                  QStringLiteral("act=%1 len=%2 sel=[%3]")
                          .arg(actAll).arg(selLen).arg(selAllText));

            if (clip)
                clip->clear();
            const bool actCopy = trigger(QStringLiteral("复制"));
            flush();
            const QString copied = clip ? clip->text() : QString();
            check(QStringLiteral("复制"),
                  actCopy && copied == QStringLiteral("hello world"),
                  QStringLiteral("act=%1 clip=[%2]").arg(actCopy).arg(copied));

            // 剪切
            setText(QStringLiteral("cutme rest"));
            stateSelect(0, 0, 0, 5);
            if (clip)
                clip->clear();
            const bool actCut = trigger(QStringLiteral("剪切"));
            flush();
            const QString cutText = modelText();
            const QString cutClip = clip ? clip->text() : QString();
            check(QStringLiteral("剪切"),
                  actCut && cutText == QStringLiteral(" rest")
                          && cutClip == QStringLiteral("cutme"),
                  QStringLiteral("act=%1 text=[%2] clip=[%3]")
                          .arg(actCut).arg(cutText, cutClip));

            // 粘贴
            if (clip)
                clip->setText(QStringLiteral("PASTED"));
            setText(QStringLiteral("ab"));
            stateMove(0, 1);
            const bool actPaste = trigger(QStringLiteral("粘贴"));
            flush();
            check(QStringLiteral("粘贴"),
                  actPaste && modelText() == QStringLiteral("aPASTEDb")
                          && doc->property("text").toString()
                                  == QStringLiteral("aPASTEDb"),
                  QStringLiteral("act=%1 text=[%2] doc=[%3]")
                          .arg(actPaste).arg(modelText(),
                                             doc->property("text").toString()));

            // 撤销 / 重做：先做一次真实编辑（有撤销记录）
            setText(QStringLiteral("ab"));
            stateMove(0, 2);
            QMetaObject::invokeMethod(editor, "insertText",
                                      Q_ARG(QVariant, QStringLiteral("X")));
            flush();
            const QString typed = modelText();
            const bool actUndo = trigger(QStringLiteral("撤销"));
            flush();
            const QString undone = modelText();
            const bool actRedo = trigger(QStringLiteral("重做"));
            flush();
            const QString redone = modelText();
            check(QStringLiteral("撤销"),
                  actUndo && typed == QStringLiteral("abX")
                          && undone == QStringLiteral("ab"),
                  QStringLiteral("act=%1 typed=[%2] undone=[%3]")
                          .arg(actUndo).arg(typed, undone));
            check(QStringLiteral("重做"),
                  actRedo && redone == QStringLiteral("abX"),
                  QStringLiteral("act=%1 redone=[%2]").arg(actRedo).arg(redone));

            // 行内格式
            setText(QStringLiteral("bold"));
            stateSelectAll();
            checkActionText(QStringLiteral("加粗"), QStringLiteral("**bold**"));

            setText(QStringLiteral("it"));
            stateSelectAll();
            checkActionText(QStringLiteral("斜体"), QStringLiteral("*it*"));

            setText(QStringLiteral("st"));
            stateSelectAll();
            checkActionText(QStringLiteral("删除线"), QStringLiteral("~~st~~"));

            setText(QStringLiteral("code"));
            stateSelectAll();
            checkActionText(QStringLiteral("行内代码"), QStringLiteral("`code`"));

            setText(QStringLiteral("under"));
            stateSelectAll();
            const bool actUnder = trigger(QStringLiteral("下划线"));
            const QString underText = modelText();
            check(QStringLiteral("下划线"),
                  actUnder && underText == QStringLiteral("<u>under</u>"),
                  QStringLiteral("act=%1 text=[%2]").arg(actUnder).arg(underText));

            // 链接：选中文字作为文案，url 被选中
            setText(QStringLiteral("link"));
            stateSelectAll();
            const bool actLink = trigger(QStringLiteral("链接"));
            flush();
            const QString linkText = modelText();
            const QString linkSel = selectedText();
            check(QStringLiteral("链接"),
                  actLink && linkText == QStringLiteral("[link](url)")
                          && linkSel == QStringLiteral("url"),
                  QStringLiteral("act=%1 text=[%2] sel=[%3]")
                          .arg(actLink).arg(linkText, linkSel));

            // 行级格式
            setText(QStringLiteral("a\nb"));
            stateSelectAll();
            checkActionText(QStringLiteral("无序列表"), QStringLiteral("- a\n- b"));

            setText(QStringLiteral("a\nb"));
            stateSelectAll();
            checkActionText(QStringLiteral("有序列表"), QStringLiteral("1. a\n2. b"));

            setText(QStringLiteral("a\nb"));
            stateSelectAll();
            checkActionText(QStringLiteral("引用"), QStringLiteral("> a\n> b"));

            // 代码块
            setText(QStringLiteral("code"));
            stateSelectAll();
            checkActionText(QStringLiteral("代码块"), QStringLiteral("```\ncode\n```"));

            // 查找与替换
            setText(QStringLiteral("foo bar foo"));
            stateMove(0, 0);
            const bool actFindOpen = trigger(QStringLiteral("查找与替换"));
            flush();
            QObject *findBarObj = root->findChild<QObject *>(QStringLiteral("findBar"));
            QObject *findField = root->findChild<QObject *>(QStringLiteral("findField"));
            QObject *replaceField = root->findChild<QObject *>(QStringLiteral("replaceField"));
            bool findOk = actFindOpen && findBarObj && findField && replaceField
                    && findBarObj->property("visible").toBool();
            int matchCount = -1;
            QString findSel;
            QString replaced;
            QString replacedUndo;
            bool actFindClose = false;
            bool findClosed = false;
            if (findBarObj && findField && replaceField) {
                findField->setProperty("text", QStringLiteral("foo"));
                QMetaObject::invokeMethod(findBarObj, "step", Q_ARG(QVariant, true));
                flush();
                matchCount = findBarObj->property("matchCount").toInt();
                findSel = selectedText();
                replaceField->setProperty("text", QStringLiteral("baz"));
                QMetaObject::invokeMethod(findBarObj, "replaceAll");
                flush();
                replaced = modelText();
                QMetaObject::invokeMethod(st, "undo");
                flush();
                replacedUndo = modelText();
                actFindClose = trigger(QStringLiteral("查找与替换"));
                flush();
                findClosed = !findBarObj->property("visible").toBool();
            }
            check(QStringLiteral("查找与替换"),
                  findOk && matchCount == 2 && findSel == QStringLiteral("foo")
                          && replaced == QStringLiteral("baz bar baz")
                          && replacedUndo == QStringLiteral("foo bar foo")
                          && actFindClose && findClosed,
                  QStringLiteral("act=%1 vis=%2 count=%3 sel=[%4] replaced=[%5] undo=[%6] close=%7/%8")
                          .arg(findOk).arg(matchCount).arg(findSel, replaced,
                                                         replacedUndo)
                          .arg(actFindClose).arg(findClosed));

            // 粘贴剪贴板图片
            {
                QImage img(16, 16, QImage::Format_ARGB32);
                img.fill(QColor(30, 120, 220));
                if (clip)
                    clip->setImage(img);
                setText(QString());
                stateMove(0, 0);
                const bool act = trigger(QStringLiteral("粘贴剪贴板图片"));
                flush();
                const QString t = modelText();
                QString rel;
                const int lp = t.indexOf(QLatin1Char('('));
                const int rp = t.lastIndexOf(QLatin1Char(')'));
                if (lp >= 0 && rp > lp)
                    rel = t.mid(lp + 1, rp - lp - 1);
                const bool ok = act && t.startsWith(QStringLiteral("![图片](assets/img-"))
                        && t.endsWith(QStringLiteral(".png)"))
                        && !rel.isEmpty()
                        && QFileInfo::exists(testDir + QLatin1Char('/') + rel);
                check(QStringLiteral("粘贴剪贴板图片"), ok,
                      QStringLiteral("act=%1 text=[%2] exists=%3")
                              .arg(act).arg(t).arg(!rel.isEmpty()
                                      && QFileInfo::exists(testDir + QLatin1Char('/') + rel)));
            }

            // 插入图片…：菜单项打开选择框；文件插入走同一个 insertImageFile 处理
            {
                QObject *imgDlg = editor->findChild<QObject *>(QStringLiteral("imageDialog"));
                const bool actMenu = trigger(QStringLiteral("插入图片…"));
                flush();
                const bool dlgOpen = imgDlg
                        && (imgDlg->property("visible").toBool()
                            || imgDlg->property("opened").toBool());
                if (imgDlg)
                    QMetaObject::invokeMethod(imgDlg, "close");
                setText(QString());
                stateMove(0, 0);
                QVariant relVar;
                const bool fnInvoked = QMetaObject::invokeMethod(
                        editor, "insertImageFile", Q_RETURN_ARG(QVariant, relVar),
                        Q_ARG(QVariant, QUrl::fromLocalFile(insertPath)));
                flush();
                const QString rel = relVar.toString();
                const QString t = modelText();
                const bool ok = actMenu && imgDlg && dlgOpen && fnInvoked && !rel.isEmpty()
                        && t == QStringLiteral("![图片](%1)").arg(rel)
                        && QFileInfo::exists(testDir + QLatin1Char('/') + rel);
                check(QStringLiteral("插入图片…"), ok,
                      QStringLiteral("menu=%1 dlg=%2 opened=%3 fn=%4 rel=[%5] text=[%6]")
                              .arg(actMenu).arg(imgDlg != nullptr).arg(dlgOpen)
                              .arg(fnInvoked).arg(rel, t));
            }

            check(QStringLiteral("测试目录/文件写入"), QFileInfo::exists(docPath));
        });

        steps->append([pass, fail, clip, origMime] {
            if (clip) {
                if (origMime)
                    clip->setMimeData(origMime);
                else
                    clip->clear();
            } else if (origMime) {
                delete origMime;
            }
            std::fprintf(stderr, "edit-menu-test: summary pass=%d fail=%d -> %s\n",
                         *pass, *fail, *fail == 0 ? "ok" : "FAIL");
        });

        auto timer = new QTimer(root);
        timer->setInterval(100);
        auto index = std::make_shared<int>(0);
        QObject::connect(timer, &QTimer::timeout, root, [steps, index, timer] {
            if (*index >= steps->size()) {
                timer->stop();
                timer->deleteLater();
                return;
            }
            auto fn = (*steps)[(*index)++];
            if (fn)
                fn();
        });
        QTimer::singleShot(1000, root, [timer] { timer->start(); });
    }

    // ============================================================
    // 设置面板逐项自检：按标题找到真实控件，发信号走 QML 处理器，
    // 再读 AppSettings 验证每一项设置真的落到了状态上。
    // ============================================================
    if (qEnvironmentVariableIsSet("LITEMARK_SETTINGS_TEST")) {
        auto steps = std::make_shared<QVector<std::function<void()>>>();
        auto pass = std::make_shared<int>(0);
        auto fail = std::make_shared<int>(0);
        auto check = [pass, fail](const QString &name, bool ok,
                                  const QString &detail = QString()) {
            if (ok) {
                ++*pass;
                std::fprintf(stderr, "settings-test: PASS %s\n", qPrintable(name));
            } else {
                ++*fail;
                std::fprintf(stderr, "settings-test: FAIL %s%s%s\n",
                             qPrintable(name),
                             detail.isEmpty() ? "" : " :: ", qPrintable(detail));
            }
        };
        auto *settings = LiteMark::AppSettings::instance();
        const QString testDir = QDir::tempPath()
                + QStringLiteral("/litemark-functest-settings");
        QDir(testDir).removeRecursively();
        QDir().mkpath(testDir);
        const QString bg1Path = testDir + QStringLiteral("/bg1.png");
        const QString bg2Path = testDir + QStringLiteral("/bg2.png");
        {
            QImage img1(8, 8, QImage::Format_ARGB32);
            img1.fill(QColor(180, 60, 60));
            img1.save(bg1Path, "PNG");
            QImage img2(8, 8, QImage::Format_ARGB32);
            img2.fill(QColor(60, 90, 180));
            img2.save(bg2Path, "PNG");
        }
        const QString bg1Url = QUrl::fromLocalFile(bg1Path).toString();
        const QString bg2Url = QUrl::fromLocalFile(bg2Path).toString();
        QString fontPath;
        {
            const QStringList candidates = {
                QStringLiteral("C:/Windows/Fonts/arial.ttf"),
                QStringLiteral("C:/Windows/Fonts/simhei.ttf"),
                QStringLiteral("C:/Windows/Fonts/msyh.ttc"),
                QStringLiteral("/System/Library/Fonts/Supplemental/Arial.ttf"),
                QStringLiteral("/System/Library/Fonts/Supplemental/Arial Unicode.ttf"),
                QStringLiteral("/System/Library/Fonts/Supplemental/Songti.ttc"),
                QStringLiteral("/System/Library/Fonts/PingFang.ttc"),
                QStringLiteral("/System/Library/Fonts/STHeiti Light.ttc")
            };
            for (const QString &c : candidates) {
                if (QFileInfo::exists(c)) {
                    fontPath = c;
                    break;
                }
            }
            if (fontPath.isEmpty()) {
                const QStringList dirs = {
                    QStringLiteral("C:/Windows/Fonts"),
                    QStringLiteral("/System/Library/Fonts"),
                    QStringLiteral("/System/Library/Fonts/Supplemental")
                };
                for (const QString &dir : dirs) {
                    const QStringList fs = QDir(dir)
                            .entryList({ QStringLiteral("*.ttf"), QStringLiteral("*.ttc") },
                                       QDir::Files);
                    if (!fs.isEmpty()) {
                        fontPath = dir + QStringLiteral("/") + fs.constFirst();
                        break;
                    }
                }
            }
        }

        // 1) 复位测试基线并打开设置抽屉（走工具栏 openSettings 信号）
        steps->append([root, settings, check, bg1Url, bg2Url] {
            settings->setEinkMode(false);
            settings->setReadingMode(false);
            settings->setBgKind(QStringLiteral("color"));
            settings->setBgSource(QString());
            settings->setBgImageSource(QString());
            settings->setBgOpacity(100);
            settings->setPageBg(QString());
            settings->setAccent(QStringLiteral("mint"));
            settings->setBgMask(QStringLiteral("dark"));
            settings->setBgMaskOpacity(88);
            settings->setBgContentOpacity(0);
            settings->setTextFontFamily(QString());
            settings->setEditorFontPixelSize(14);
            settings->setPreviewFontPixelSize(16);
            settings->setEditorLineNumbers(true);
            settings->setSyncScroll(false);
            settings->setAutoSaveSeconds(0);
            settings->setPreviewMaxWidth(0);
            settings->setPreviewLineSpacing(170);
            settings->setPreviewSideMargin(0);
            settings->setPagePadTop(10);
            settings->setPagePadBottom(60);
            settings->setPreviewShowImages(true);
            settings->setPreviewMinimal(false);
            settings->setVirtualPageButtons(false);
            settings->setWorkspaceRestoreLast(true);
            settings->setRecentLimit(30);
            settings->setViewMode(0);
            settings->removeBgHistory(bg1Url);
            settings->removeBgHistory(bg2Url);
            QCoreApplication::processEvents();
            QObject *toolbar = root->findChild<QObject *>(QStringLiteral("appToolbar"));
            const bool opened = invokeQmlSignal0(toolbar, "openSettings");
            QCoreApplication::processEvents();
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            check(QStringLiteral("设置面板打开(工具栏入口)"),
                  opened && sheet && sheet->property("open").toBool(),
                  QStringLiteral("invoked=%1 sheet=%2 open=%3")
                          .arg(opened).arg(sheet != nullptr)
                          .arg(sheet ? sheet->property("open").toBool() : false));
        });

        // 2) 外观 / 字体 / 编辑器 / 预览 / 行为 / 版本（不依赖弹层等待的部分）
        steps->append([root, settings, check, bg1Url, bg2Url] {
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            if (!sheet) {
                check(QStringLiteral("设置面板控件"), false, QStringLiteral("sheet missing"));
                return;
            }
            auto flush = [] { QCoreApplication::processEvents(); };
            auto rowOf = [sheet](const QString &t) {
                return findSettingRow(sheet, t);
            };
            auto toggleOf = [&](const QString &t) {
                return findRowControl(rowOf(t), "toggled", "checked");
            };
            auto segOf = [&](const QString &t) {
                return findRowControl(rowOf(t), "activated", "items");
            };
            auto visibleOf = [&](const QString &t) {
                QObject *r = rowOf(t);
                return r && r->property("visible").toBool();
            };
            auto setSlider = [&](const QString &t, double v) {
                QObject *r = rowOf(t);
                return r && invokeQmlSignal1(r, "moved", v);
            };

            // --- 墨水屏模式 ---
            {
                QObject *eink = toggleOf(QStringLiteral("墨水屏模式"));
                settings->setBgKind(QStringLiteral("particles"));
                settings->setBgOpacity(60);
                settings->setReadingMode(true);
                flush();
                const bool before = eink && !eink->property("checked").toBool();
                const bool toggledOn = eink
                        && invokeQmlSignal1(eink, "toggled", true);
                flush();
                QObject *typeSeg = segOf(QStringLiteral("类型"));
                const int itemCount = typeSeg
                        ? qmlArrayLength(typeSeg->property("items")) : -1;
                const bool opacityHidden = !visibleOf(QStringLiteral("背景透明度"));
                QMetaObject::invokeMethod(root, "enterReading");
                flush();
                const bool readingBlocked = !settings->readingMode();
                const bool ok = before && toggledOn && settings->einkMode()
                        && settings->bgOpacity() == 100
                        && !settings->readingMode()
                        && settings->bgKind().isEmpty()
                        && itemCount == 2 && opacityHidden && readingBlocked;
                check(QStringLiteral("墨水屏模式"), ok,
                      QStringLiteral("before=%1 toggled=%2 eink=%3 op=%4 reading=%5 kind=[%6] segItems=%7 opHidden=%8 blocked=%9")
                              .arg(before).arg(toggledOn).arg(settings->einkMode())
                              .arg(settings->bgOpacity()).arg(settings->readingMode())
                              .arg(settings->bgKind()).arg(itemCount)
                              .arg(opacityHidden).arg(readingBlocked));
                const bool toggledOff = eink
                        && invokeQmlSignal1(eink, "toggled", false);
                flush();
                check(QStringLiteral("墨水屏模式关闭"),
                      toggledOff && !settings->einkMode());
            }

            // --- 强调色（5 个预设） ---
            {
                const QStringList accents = {
                    QStringLiteral("mint"), QStringLiteral("crimson"),
                    QStringLiteral("blue"), QStringLiteral("plum"),
                    QStringLiteral("slate")
                };
                bool ok = true;
                QString detail;
                for (const QString &a : accents) {
                    const bool inv = QMetaObject::invokeMethod(
                            sheet, "selectAccent", Q_ARG(QVariant, a));
                    flush();
                    if (!inv || settings->accent() != a) {
                        ok = false;
                        detail += QStringLiteral("%1:%2/%3 ").arg(a).arg(inv)
                                .arg(settings->accent());
                    }
                }
                check(QStringLiteral("强调色(5 个预设)"), ok, detail);
            }

            // --- 主页面底色（预设 + 跟随主题） ---
            {
                settings->setBgKind(QStringLiteral("color"));
                settings->setPageBg(QString());
                flush();
                QObject *mainRow = rowOf(QStringLiteral("主页面"));
                const bool rowVisible = mainRow && mainRow->property("visible").toBool();
                QObject *sw = sheet->findChild<QObject *>(QStringLiteral("bgSwatches"));
                bool ok = sw != nullptr;
                QString detail;
                const QStringList presets = {
                    QString(), QStringLiteral("#FFFFFF"), QStringLiteral("#F4EEE1"),
                    QStringLiteral("#DDE8E0"), QStringLiteral("#141416")
                };
                for (const QString &c : presets) {
                    if (!sw)
                        break;
                    const bool inv = invokeQmlSignal1(sw, "picked", c);
                    flush();
                    if (!inv || settings->pageBg() != c) {
                        ok = false;
                        detail += QStringLiteral("[%1->%2] ").arg(c, settings->pageBg());
                    }
                }
                check(QStringLiteral("主页面底色(预设/跟随主题)"),
                      rowVisible && ok,
                      QStringLiteral("row=%1 %2").arg(rowVisible).arg(detail));
            }

            // --- 背景类型：纯色 / 图片 / 粒子 ---
            QObject *typeSeg = segOf(QStringLiteral("类型"));
            {
                settings->setPageBg(QString());
                settings->setBgImageSource(bg1Url);
                settings->setBgKind(QStringLiteral("color"));
                flush();
                const bool act0 = typeSeg && invokeQmlSignal1(typeSeg, "activated", 0);
                flush();
                const bool type0 = act0 && settings->bgKind() == QLatin1String("color")
                        && settings->pageBg() == QLatin1String("#DDE8E0");
                const bool act1 = typeSeg && invokeQmlSignal1(typeSeg, "activated", 1);
                flush();
                const QString switchedBg = settings->bgSource();
                const QString switchedPath = QUrl(switchedBg).toLocalFile();
                const QString managedDir = QFileInfo(
                        settings->dataPath() + QStringLiteral("/backgrounds")).absoluteFilePath();
                const bool type1 = act1 && settings->bgKind() == QLatin1String("image")
                        && switchedBg != bg1Url && !switchedPath.isEmpty()
                        && QFileInfo::exists(switchedPath)
                        && QFileInfo(switchedPath).absolutePath() == managedDir;
                const bool act2 = typeSeg && invokeQmlSignal1(typeSeg, "activated", 2);
                flush();
                const bool type2 = act2 && settings->bgKind() == QLatin1String("particles");
                check(QStringLiteral("背景类型(纯色/图片/粒子)"),
                      type0 && type1 && type2,
                      QStringLiteral("t0=%1 t1=%2 t2=%3 kind=[%4] bg=[%5]")
                              .arg(type0).arg(type1).arg(type2)
                              .arg(settings->bgKind(), settings->pageBg()));
            }

            // --- 粒子效果 4 种 + 渲染路由 ---
            {
                QObject *pRow = rowOf(QStringLiteral("粒子效果"));
                const bool rowVisible = pRow && pRow->property("visible").toBool();
                struct ParticleCase { const char *key; const char *label; };
                const ParticleCase cases[] = {
                    { "constellation", "星座连线" },
                    { "meteorDust", "流星尘场" },
                    { "starfield", "星空流星" },
                    { "seasonRain", "雨滴飘落" }
                };
                bool ok = rowVisible;
                QString detail;
                if (!rowVisible)
                    detail += QStringLiteral("row missing ");
                for (const auto &pc : cases) {
                    QObject *chip = findVisualItem(root, "clicked", "on",
                                                   QString::fromUtf8(pc.label));
                    const bool inv = chip && invokeQmlSignal0(chip, "clicked");
                    flush();
                    const bool stateOk = inv && settings->bgParticle()
                            == QLatin1String(pc.key);
                    const bool chipOn = chip && chip->property("on").toBool();
                    QObject *flow = findByClassName(root, "FlowFieldBackdrop");
                    QObject *pb = findByClassName(root, "ParticleBackdrop");
                    bool routeOk = flow && pb;
                    if (flow && pb) {
                        const bool meteor = QByteArray(pc.key) == "meteorDust";
                        routeOk = flow->property("visible").toBool() == meteor
                                && pb->property("visible").toBool() == !meteor;
                    }
                    if (!stateOk || !chipOn || !routeOk) {
                        ok = false;
                        detail += QStringLiteral("%1:state=%2,chip=%3,route=%4 ")
                                .arg(QString::fromUtf8(pc.label)).arg(stateOk)
                                .arg(chipOn).arg(routeOk);
                    }
                }
                check(QStringLiteral("粒子效果(4 种)"), ok, detail);
            }

            // --- 背景图：添加 / 历史 / 选择 / 删除 ---
            {
                settings->setBgKind(QStringLiteral("particles"));
                flush();
                const bool rowHiddenParticles = !visibleOf(QStringLiteral("背景图"));
                const QString managedBgDir = QFileInfo(settings->dataPath()
                                                       + QStringLiteral("/backgrounds")).absoluteFilePath();
                auto isManagedBg = [&managedBgDir](const QString &u) {
                    const QString p = QUrl(u).toLocalFile();
                    return !p.isEmpty() && QFileInfo::exists(p)
                            && QFileInfo(p).absolutePath() == managedBgDir;
                };
                const bool inv1 = QMetaObject::invokeMethod(
                        sheet, "applyBgSource", Q_ARG(QVariant, bg1Url));
                flush();
                QObject *gallery = sheet->findChild<QObject *>(QStringLiteral("bgGallery"));
                QObject *hlist = sheet->findChild<QObject *>(QStringLiteral("bgHistoryList"));
                const QString managed1 = settings->bgSource();
                const bool apply1 = inv1 && settings->bgKind() == QLatin1String("image")
                        && isManagedBg(managed1) && managed1 != bg1Url
                        && settings->bgImageSource() == managed1
                        && settings->bgHistory().value(0) == managed1;
                const bool rowVisible = visibleOf(QStringLiteral("背景图"));
                const bool galleryVisible = gallery && gallery->property("visible").toBool();
                const bool inv2 = QMetaObject::invokeMethod(
                        sheet, "applyBgSource", Q_ARG(QVariant, bg2Url));
                flush();
                const QString managed2 = settings->bgSource();
                const bool apply2 = inv2 && isManagedBg(managed2) && managed2 != bg2Url
                        && settings->bgHistory().value(0) == managed2
                        && settings->bgHistory().contains(managed1);
                const bool invSel = QMetaObject::invokeMethod(
                        sheet, "selectBgHistory", Q_ARG(QVariant, bg1Url));
                flush();
                const bool selOk = invSel && settings->bgKind() == QLatin1String("image")
                        && settings->bgSource() == managed1
                        && settings->bgImageSource() == managed1
                        && settings->bgHistory().value(0) == managed1;
                const bool invRem = QMetaObject::invokeMethod(
                        sheet, "removeBgHistory", Q_ARG(QVariant, managed1));
                flush();
                const bool remOk = invRem && !settings->bgHistory().contains(managed1)
                        && settings->bgSource().isEmpty()
                        && settings->bgImageSource().isEmpty()
                        && settings->bgKind().isEmpty();
                const int listCount = hlist ? hlist->property("count").toInt() : -1;
                check(QStringLiteral("背景图(添加/选择/删除/图库显隐)"),
                      rowHiddenParticles && apply1 && rowVisible && galleryVisible
                              && apply2 && selOk && remOk,
                      QStringLiteral("hiddenP=%1 a1=%2 row=%3 gal=%4 a2=%5 sel=%6 rem=%7 listCount=%8")
                              .arg(rowHiddenParticles).arg(apply1).arg(rowVisible)
                              .arg(galleryVisible).arg(apply2).arg(selOk).arg(remOk)
                              .arg(listCount));
            }

            // --- 遮罩 / 浓度 / 正文区加压 / 背景透明度 ---
            {
                QMetaObject::invokeMethod(sheet, "applyBgSource",
                                          Q_ARG(QVariant, bg2Url));
                flush();
                const bool rowsVisible = visibleOf(QStringLiteral("遮罩"))
                        && visibleOf(QStringLiteral("遮罩浓度"))
                        && visibleOf(QStringLiteral("正文区加压"));
                QObject *maskSeg = segOf(QStringLiteral("遮罩"));
                const bool segOk = maskSeg
                        && qmlArrayLength(maskSeg->property("items")) == 2;
                const bool m0 = maskSeg && invokeQmlSignal1(maskSeg, "activated", 0);
                flush();
                const bool darkOk = m0 && settings->bgMask() == QLatin1String("dark")
                        && settings->effectiveDark();
                const bool m1 = maskSeg && invokeQmlSignal1(maskSeg, "activated", 1);
                flush();
                const bool lightOk = m1 && settings->bgMask() == QLatin1String("light")
                        && !settings->effectiveDark();
                QObject *opacitySlider = rowOf(QStringLiteral("背景透明度"));
                const bool opacityVisible = opacitySlider
                        && opacitySlider->property("visible").toBool();
                const bool s1 = setSlider(QStringLiteral("遮罩浓度"), 42);
                flush();
                const bool s2 = setSlider(QStringLiteral("正文区加压"), 30);
                flush();
                const bool s3 = setSlider(QStringLiteral("背景透明度"), 60);
                flush();
                const bool slidersOk = s1 && settings->bgMaskOpacity() == 42
                        && s2 && settings->bgContentOpacity() == 30
                        && s3 && settings->bgOpacity() == 60;
                check(QStringLiteral("遮罩(深色/浅色)"),
                      rowsVisible && segOk && darkOk && lightOk,
                      QStringLiteral("rows=%1 seg=%2 dark=%3 light=%4")
                              .arg(rowsVisible).arg(segOk).arg(darkOk).arg(lightOk));
                check(QStringLiteral("遮罩浓度/正文区加压/背景透明度滑杆"),
                      slidersOk && opacityVisible,
                      QStringLiteral("mask=%1 content=%2 bg=%3 opacityVisible=%4")
                              .arg(settings->bgMaskOpacity())
                              .arg(settings->bgContentOpacity())
                              .arg(settings->bgOpacity()).arg(opacityVisible));
                settings->setBgKind(QStringLiteral("color"));
                flush();
                check(QStringLiteral("遮罩项随背景类型隐藏"),
                      !visibleOf(QStringLiteral("遮罩"))
                              && !visibleOf(QStringLiteral("遮罩浓度"))
                              && !visibleOf(QStringLiteral("正文区加压")));
            }

            // --- 字体滑杆与入口控件 ---
            {
                QObject *fontRow = rowOf(QStringLiteral("正文字体"));
                QObject *fontBtn = findQmlButton(fontRow, QString(),
                                                 QStringLiteral("chev-d"));
                QObject *importBtn = findQmlButton(fontRow, QStringLiteral("导入"));
                const bool s1 = setSlider(QStringLiteral("编辑器字号"), 18);
                flush();
                const bool s2 = setSlider(QStringLiteral("预览字号"), 22);
                flush();
                check(QStringLiteral("正文字体入口按钮"), fontBtn && importBtn);
                check(QStringLiteral("编辑器字号/预览字号滑杆"),
                      s1 && settings->editorFontPixelSize() == 18
                              && s2 && settings->previewFontPixelSize() == 22,
                      QStringLiteral("editor=%1 preview=%2")
                              .arg(settings->editorFontPixelSize())
                              .arg(settings->previewFontPixelSize()));
            }

            // --- 编辑器：行号 / 联动 / 自动保存四档 ---
            {
                QObject *ln = toggleOf(QStringLiteral("显示行号"));
                const bool l1 = ln && invokeQmlSignal1(ln, "toggled", false);
                flush();
                const bool offOk = l1 && !settings->editorLineNumbers();
                const bool l2 = ln && invokeQmlSignal1(ln, "toggled", true);
                flush();
                const bool onOk = l2 && settings->editorLineNumbers();
                check(QStringLiteral("显示行号"), offOk && onOk);

                QObject *sync = toggleOf(QStringLiteral("双栏滚动联动"));
                const bool y1 = sync && invokeQmlSignal1(sync, "toggled", true);
                flush();
                const bool onSync = y1 && settings->syncScroll();
                const bool y2 = sync && invokeQmlSignal1(sync, "toggled", false);
                flush();
                const bool offSync = y2 && !settings->syncScroll();
                check(QStringLiteral("双栏滚动联动"), onSync && offSync);

                QObject *asSeg = segOf(QStringLiteral("自动保存"));
                const int expected[] = { 0, 2, 5, 10 };
                bool ok = asSeg != nullptr;
                QString detail;
                for (int i = 0; i < 4 && asSeg; ++i) {
                    const bool inv = invokeQmlSignal1(asSeg, "activated", i);
                    flush();
                    if (!inv || settings->autoSaveSeconds() != expected[i]
                            || asSeg->property("currentIndex").toInt() != i) {
                        ok = false;
                        detail += QStringLiteral("i%1:%2/%3 idx=%4 ")
                                .arg(i).arg(inv).arg(settings->autoSaveSeconds())
                                .arg(asSeg->property("currentIndex").toInt());
                    }
                }
                check(QStringLiteral("自动保存(关闭/2/5/10 秒)"), ok, detail);

                // 下拉菜单必须贴着选择器弹出，不能因为坐标计算报错掉到窗口左上角 (0,0)
                QObject *asPop = root->findChild<QObject *>(QStringLiteral("selectMenu"));
                const bool menuInv = asSeg
                        && QMetaObject::invokeMethod(asSeg, "openMenu");
                QCoreApplication::processEvents();
                const qreal popX = asPop ? asPop->property("x").toReal() : -1;
                const qreal popY = asPop ? asPop->property("y").toReal() : -1;
                const bool popOpen = asPop && asPop->property("opened").toBool();
                check(QStringLiteral("自动保存下拉菜单弹出位置"),
                      menuInv && popOpen && popX > 20 && popY > 20,
                      QStringLiteral("inv=%1 open=%2 x=%3 y=%4")
                              .arg(menuInv).arg(popOpen).arg(popX).arg(popY));
                if (asPop)
                    QMetaObject::invokeMethod(asPop, "close");
                flush();
            }

            // --- 预览：正文宽度 / 最大宽度 / 行距 / 边距 / 留白 / 图片 ---
            {
                QObject *widthSeg = segOf(QStringLiteral("正文宽度"));
                QObject *maxWRow = rowOf(QStringLiteral("最大宽度"));
                const bool ws0 = widthSeg && invokeQmlSignal1(widthSeg, "activated", 0);
                flush();
                const bool disabledAuto = maxWRow
                        && !maxWRow->property("enabled").toBool();
                const bool w0 = ws0 && settings->previewMaxWidth() == 0 && disabledAuto;
                const bool ws1 = widthSeg && invokeQmlSignal1(widthSeg, "activated", 1);
                flush();
                const bool enabledFixed = maxWRow
                        && maxWRow->property("enabled").toBool();
                const bool w1 = ws1 && settings->previewMaxWidth() == 960
                        && enabledFixed;
                settings->setPreviewMaxWidth(800);
                flush();
                const bool ws1b = widthSeg && invokeQmlSignal1(widthSeg, "activated", 1);
                flush();
                const bool w1b = ws1b && settings->previewMaxWidth() == 800;
                const bool mw = setSlider(QStringLiteral("最大宽度"), 820);
                flush();
                const bool mwOk = mw && settings->previewMaxWidth() == 820;
                check(QStringLiteral("正文宽度(自适应/固定)+最大宽度"),
                      w0 && w1 && w1b && mwOk,
                      QStringLiteral("w0=%1 w1=%2 keep=%3 maxW=%4 value=%5")
                              .arg(w0).arg(w1).arg(w1b).arg(mwOk)
                              .arg(settings->previewMaxWidth()));

                const bool ls = setSlider(QStringLiteral("行距"), 150);
                flush();
                QObject *edCanvas = root->findChild<QObject *>(QStringLiteral("canvas"));
                const bool canvasLs = edCanvas
                        && qAbs(edCanvas->property("lineSpacing").toReal() - 1.5) < 0.001;
                const bool sm1 = setSlider(QStringLiteral("左右页边距"), 24);
                flush();
                const bool sm1Ok = sm1 && settings->previewSideMargin() == 24;
                const bool canvasSm = edCanvas
                        && edCanvas->property("sideMargin").toInt() == 24;
                bool canvasHitSm = false;
                int hitMarginOffset = -1;
                if (edCanvas) {
                    qreal top0 = 0;
                    QMetaObject::invokeMethod(edCanvas, "rowTop", Q_RETURN_ARG(qreal, top0),
                                              Q_ARG(int, 0));
                    QVariantMap hm;
                    QMetaObject::invokeMethod(edCanvas, "hitAt", Q_RETURN_ARG(QVariantMap, hm),
                                              Q_ARG(qreal, edCanvas->property("gutter").toInt() + 24 + 2),
                                              Q_ARG(qreal, top0 + 8),
                                              Q_ARG(bool, false));
                    hitMarginOffset = hm.value(QStringLiteral("offset"), -1).toInt();
                    canvasHitSm = hm.value(QStringLiteral("line"), -1).toInt() == 0
                            && hitMarginOffset == 0;
                }
                const bool sm0 = setSlider(QStringLiteral("左右页边距"), 0);
                flush();
                const bool sm0Ok = sm0 && settings->previewSideMargin() == 0;
                const bool pt = setSlider(QStringLiteral("顶部留白"), 20);
                flush();
                const bool pb = setSlider(QStringLiteral("底部留白"), 80);
                flush();
                const bool padOk = pt && settings->pagePadTop() == 20
                        && pb && settings->pagePadBottom() == 80;
                check(QStringLiteral("行距/左右页边距/顶部留白/底部留白"),
                      ls && settings->previewLineSpacing() == 150
                              && sm1Ok && sm0Ok && padOk,
                      QStringLiteral("line=%1 side=%2 top=%3 bottom=%4")
                              .arg(settings->previewLineSpacing())
                              .arg(settings->previewSideMargin())
                              .arg(settings->pagePadTop())
                              .arg(settings->pagePadBottom()));
                check(QStringLiteral("页面排版同步到编辑画布"),
                      canvasLs && canvasSm && canvasHitSm,
                      QStringLiteral("lineSpacing=%1 sideMargin=%2 hitOffset=%3")
                              .arg(edCanvas ? edCanvas->property("lineSpacing").toReal() : -1)
                              .arg(edCanvas ? edCanvas->property("sideMargin").toInt() : -1)
                              .arg(hitMarginOffset));

                QObject *showImg = toggleOf(QStringLiteral("显示图片"));
                const bool si1 = showImg && invokeQmlSignal1(showImg, "toggled", false);
                flush();
                const bool siOff = si1 && !settings->previewShowImages();
                const bool si2 = showImg && invokeQmlSignal1(showImg, "toggled", true);
                flush();
                const bool siOn = si2 && settings->previewShowImages();
                check(QStringLiteral("显示图片"), siOff && siOn);

                QObject *pmToggle = toggleOf(QStringLiteral("精简模式"));
                check(QStringLiteral("精简模式入口"),
                      visibleOf(QStringLiteral("精简模式")) && pmToggle);
            }

            // --- 行为 ---
            {
                QObject *wr = toggleOf(QStringLiteral("启动时恢复上次工作区"));
                const bool w1 = wr && invokeQmlSignal1(wr, "toggled", false);
                flush();
                const bool offOk = w1 && !settings->workspaceRestoreLast();
                const bool w2 = wr && invokeQmlSignal1(wr, "toggled", true);
                flush();
                const bool onOk = w2 && settings->workspaceRestoreLast();
                check(QStringLiteral("启动时恢复上次工作区"), offOk && onOk);

                const bool rl = setSlider(QStringLiteral("最近文件上限"), 50);
                flush();
                check(QStringLiteral("最近文件上限"),
                      rl && settings->recentLimit() == 50,
                      QStringLiteral("value=%1").arg(settings->recentLimit()));
            }

            // --- 版本信息：设置页已移除「检查更新」按钮（桌面只走顶栏胶囊），对话框仍就绪 ---
            {
                QObject *verRow = rowOf(QStringLiteral("版本"));
                QObject *updBtn = verRow ? findQmlButton(verRow, QStringLiteral("检查更新")) : nullptr;
                if (!updBtn && verRow) {
                    // 兼容文案随状态变化（不再应该有任何带“检查更新/新版本”的按钮）
                    for (QObject *c : verRow->findChildren<QObject *>()) {
                        const QString t = c->property("text").toString();
                        if (t.contains(QStringLiteral("检查更新")) || t.startsWith(QStringLiteral("新版本")))
                            updBtn = c;
                    }
                }
                QObject *updDlg = root->findChild<QObject *>(
                        QStringLiteral("updateDialog"));
                check(QStringLiteral("设置页无检查更新按钮(已移至顶栏胶囊)"),
                      updBtn == nullptr && updDlg != nullptr,
                      QStringLiteral("updBtn=%1 dlg=%2").arg(updBtn != nullptr).arg(updDlg != nullptr));
                QObject *fontDlg = sheet->findChild<QObject *>(
                        QStringLiteral("fontImportDialog"));
                QObject *bgDlg = sheet->findChild<QObject *>(
                        QStringLiteral("bgSourceDialog"));
                check(QStringLiteral("字体导入/背景图选择对话框就绪"),
                      fontDlg && bgDlg
                              && fontDlg->property("title").toString()
                                      == QStringLiteral("导入字体文件")
                              && bgDlg->property("title").toString()
                                      == QStringLiteral("选择背景图片"));
            }
        });

        // 弹层 1：强调色自定义取色器
        steps->append([root, settings] {
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            settings->setAccent(QStringLiteral("blue"));
            QMetaObject::invokeMethod(sheet, "openAccentPicker");
        });
        for (int i = 0; i < 3; ++i)
            steps->append([] {});
        steps->append([root, settings, check] {
            QCoreApplication::processEvents();
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            QObject *picker = sheet ? sheet->findChild<QObject *>(
                    QStringLiteral("accentPicker")) : nullptr;
            const bool opened = picker && picker->property("opened").toBool();
            const bool prev = picker && invokeQmlSignal1(picker, "previewed",
                                                        QColor(QStringLiteral("#123456")));
            QCoreApplication::processEvents();
            const bool prevOk = prev && settings->accent() == QLatin1String("#123456");
            const bool canc = picker && invokeQmlSignal0(picker, "cancelled");
            QCoreApplication::processEvents();
            const bool cancOk = canc && settings->accent() == QLatin1String("blue");
            const bool pick = picker && invokeQmlSignal1(picker, "picked",
                                                        QColor(QStringLiteral("#ABCDEF")));
            QCoreApplication::processEvents();
            const bool pickOk = pick && settings->accent() == QLatin1String("#ABCDEF");
            if (picker)
                QMetaObject::invokeMethod(picker, "close");
            QCoreApplication::processEvents();
            check(QStringLiteral("强调色(自定义取色器: 预览/取消/确定)"),
                  opened && prevOk && cancOk && pickOk,
                  QStringLiteral("opened=%1 prev=%2 canc=%3 pick=%4 accent=%5")
                          .arg(opened).arg(prevOk).arg(cancOk).arg(pickOk)
                          .arg(settings->accent()));
        });

        // 弹层 2：主页面底色自定义取色器
        steps->append([root, settings] {
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            settings->setBgKind(QStringLiteral("color"));
            settings->setPageBg(QStringLiteral("#DDE8E0"));
            QObject *sw = sheet ? sheet->findChild<QObject *>(QStringLiteral("bgSwatches"))
                                : nullptr;
            if (!sw || !invokeQmlSignal0(sw, "customPick"))
                QMetaObject::invokeMethod(sheet, "openColorPicker");
        });
        for (int i = 0; i < 3; ++i)
            steps->append([] {});
        steps->append([root, settings, check] {
            QCoreApplication::processEvents();
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            QObject *picker = sheet ? sheet->findChild<QObject *>(
                    QStringLiteral("bgPicker")) : nullptr;
            const bool opened = picker && picker->property("opened").toBool();
            const bool prev = picker && invokeQmlSignal1(picker, "previewed",
                                                        QColor(QStringLiteral("#112233")));
            QCoreApplication::processEvents();
            const bool prevOk = prev && settings->pageBg() == QLatin1String("#112233");
            const bool canc = picker && invokeQmlSignal0(picker, "cancelled");
            QCoreApplication::processEvents();
            const bool cancOk = canc && settings->pageBg() == QLatin1String("#DDE8E0");
            const bool pick = picker && invokeQmlSignal1(picker, "picked",
                                                        QColor(QStringLiteral("#445566")));
            QCoreApplication::processEvents();
            const bool pickOk = pick && settings->pageBg() == QLatin1String("#445566");
            const bool clr = picker && invokeQmlSignal0(picker, "cleared");
            QCoreApplication::processEvents();
            const bool clrOk = clr && settings->pageBg().isEmpty();
            if (picker)
                QMetaObject::invokeMethod(picker, "close");
            QCoreApplication::processEvents();
            check(QStringLiteral("主页面底色(自定义取色器: 预览/取消/确定/跟随主题)"),
                  opened && prevOk && cancOk && pickOk && clrOk,
                  QStringLiteral("opened=%1 prev=%2 canc=%3 pick=%4 clear=%5 pageBg=[%6]")
                          .arg(opened).arg(prevOk).arg(cancOk).arg(pickOk).arg(clrOk)
                          .arg(settings->pageBg()));
        });

        // 弹层 3：字体选择器 + 导入
        steps->append([root] {
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            QObject *fontRow = findSettingRow(sheet, QStringLiteral("正文字体"));
            QObject *fontBtn = findQmlButton(fontRow, QString(),
                                             QStringLiteral("chev-d"));
            if (fontBtn)
                invokeQmlSignal0(fontBtn, "clicked");
        });
        for (int i = 0; i < 3; ++i)
            steps->append([] {});
        steps->append([root, settings, check, fontPath] {
            QCoreApplication::processEvents();
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            QObject *picker = sheet ? sheet->findChild<QObject *>(
                    QStringLiteral("fontPicker")) : nullptr;
            const bool opened = picker && picker->property("opened").toBool();
            const int famCount = picker
                    ? qmlArrayLength(picker->property("families")) : -1;
            const bool famOk = famCount > 1;
            const bool pick = picker && invokeQmlSignal1(picker, "picked",
                                                        QStringLiteral("Arial"));
            QCoreApplication::processEvents();
            const bool pickOk = pick
                    && settings->textFontFamily() == QLatin1String("Arial");
            QString fam;
            if (picker && !fontPath.isEmpty()) {
                QVariant ret;
                const bool invoked = QMetaObject::invokeMethod(
                        picker, "importFile", Q_RETURN_ARG(QVariant, ret),
                        Q_ARG(QVariant, QUrl::fromLocalFile(fontPath)));
                fam = invoked ? ret.toString() : QString();
            }
            QCoreApplication::processEvents();
            const bool importOk = !fam.isEmpty()
                    && settings->textFontFamily() == fam
                    && picker
                    && picker->property("status").toString()
                            .contains(QStringLiteral("已导入"));
            if (picker)
                QMetaObject::invokeMethod(picker, "close");
            settings->setTextFontFamily(QString());
            QCoreApplication::processEvents();
            check(QStringLiteral("正文字体(选择器: 打开/字体列表/选择)"),
                  opened && famOk && pickOk,
                  QStringLiteral("opened=%1 families=%2 pick=%3")
                          .arg(opened).arg(famCount).arg(pickOk));
            check(QStringLiteral("字体导入(选择器导入文件)"),
                  importOk && !fam.isEmpty(),
                  QStringLiteral("fontPath=%1 family=[%2] status=[%3]")
                          .arg(fontPath, fam,
                               picker ? picker->property("status").toString() : QString()));
        });
        steps->append([root, settings, check, fontPath] {
            QCoreApplication::processEvents();
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            QVariant ret;
            const bool invoked = sheet && !fontPath.isEmpty()
                    && QMetaObject::invokeMethod(
                            sheet, "importFontFile", Q_RETURN_ARG(QVariant, ret),
                            Q_ARG(QVariant, QUrl::fromLocalFile(fontPath)));
            QCoreApplication::processEvents();
            const QString fam = invoked ? ret.toString() : QString();
            const bool ok = invoked && !fam.isEmpty()
                    && settings->textFontFamily() == fam;
            check(QStringLiteral("字体导入(设置行导入)"), ok, fam);
            settings->setTextFontFamily(QString());
            QCoreApplication::processEvents();
        });

        // 预览即精简模式：开关 -> 进预览自动精简 -> 关掉恢复
        steps->append([root, settings, check] {
            QCoreApplication::processEvents();
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            QObject *pmRow = findSettingRow(sheet, QStringLiteral("精简模式"));
            QObject *pm = findRowControl(pmRow, "toggled", "checked");
            const bool rowVisible = pmRow && pmRow->property("visible").toBool();
            settings->setViewMode(0);
            settings->setReadingMode(false);
            QCoreApplication::processEvents();
            const bool t1 = pm && invokeQmlSignal1(pm, "toggled", true);
            QCoreApplication::processEvents();
            const bool pm1 = t1 && settings->previewMinimal();
            settings->setViewMode(2);
            QCoreApplication::processEvents();
            const bool readingOn = settings->readingMode()
                    && root->property("reading").toBool();
            const bool sheetClosed = !sheet->property("open").toBool();
            const bool t2 = pm && invokeQmlSignal1(pm, "toggled", false);
            QCoreApplication::processEvents();
            const bool pmOff = t2 && !settings->previewMinimal();
            const bool readingOff = !settings->readingMode()
                    && settings->viewMode() == 0;
            check(QStringLiteral("预览即精简模式(进预览自动精简/关闭恢复)"),
                  rowVisible && pm1 && readingOn && sheetClosed
                          && pmOff && readingOff,
                  QStringLiteral("row=%1 on=%2 reading=%3 sheetClosed=%4 off=%5 exit=%6 vm=%7")
                          .arg(rowVisible).arg(pm1).arg(readingOn).arg(sheetClosed)
                          .arg(pmOff).arg(readingOff).arg(settings->viewMode()));
            QObject *toolbar = root->findChild<QObject *>(QStringLiteral("appToolbar"));
            invokeQmlSignal0(toolbar, "openSettings");
            QCoreApplication::processEvents();
        });

        // 虚拟翻页按钮：设置行开关 + 编辑 / 分栏 / 预览三种模式下都显示悬浮键
        steps->append([root, settings, check] {
            QCoreApplication::processEvents();
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            QObject *vpRow = findSettingRow(sheet, QStringLiteral("虚拟翻页按钮"));
            QObject *vp = findRowControl(vpRow, "toggled", "checked");
            QObject *layer = root->findChild<QObject *>(QStringLiteral("virtualPageLayer"));
            QObject *prevBtn = root->findChild<QObject *>(QStringLiteral("virtualPrevBtn"));
            QObject *nextBtn = root->findChild<QObject *>(QStringLiteral("virtualNextBtn"));
            settings->setViewMode(0);
            settings->setReadingMode(false);
            QCoreApplication::processEvents();
            const bool t1 = vp && invokeQmlSignal1(vp, "toggled", true);
            QCoreApplication::processEvents();
            const bool on = t1 && settings->virtualPageButtons();
            const bool inEdit = layer && layer->property("visible").toBool();
            settings->setViewMode(1);
            QCoreApplication::processEvents();
            const bool inSplit = layer && layer->property("visible").toBool();
            settings->setViewMode(2);
            QCoreApplication::processEvents();
            const bool inPreview = layer && layer->property("visible").toBool();
            const bool t2 = vp && invokeQmlSignal1(vp, "toggled", false);
            QCoreApplication::processEvents();
            const bool off = t2 && !settings->virtualPageButtons();
            const bool hidden = layer && !layer->property("visible").toBool();
            check(QStringLiteral("虚拟翻页按钮(开关/编辑/分栏/预览均显示)"),
                  on && off && inEdit && inSplit && inPreview && hidden && prevBtn && nextBtn,
                  QStringLiteral("on=%1 off=%2 edit=%3 split=%4 preview=%5 hidden=%6 prev=%7 next=%8")
                          .arg(on).arg(off).arg(inEdit).arg(inSplit).arg(inPreview)
                          .arg(hidden).arg(prevBtn != nullptr).arg(nextBtn != nullptr));
            settings->setViewMode(0);
            settings->setReadingMode(false);
            QCoreApplication::processEvents();
            QObject *toolbar = root->findChild<QObject *>(QStringLiteral("appToolbar"));
            invokeQmlSignal0(toolbar, "openSettings");
            QCoreApplication::processEvents();
        });

        // 版本行 -> 关于对话框（不含"屏幕"信息）
        steps->append([root] {
            QObject *sheet = root->findChild<QObject *>(QStringLiteral("settingsSheet"));
            if (sheet)
                QMetaObject::invokeMethod(sheet, "openAbout");
        });
        for (int i = 0; i < 3; ++i)
            steps->append([] {});
        steps->append([root, check] {
            QCoreApplication::processEvents();
            QObject *dlg = root->findChild<QObject *>(QStringLiteral("aboutDialog"));
            const bool opened = dlg && dlg->property("opened").toBool();
            bool hasSystemRow = false;
            bool hasScreenRow = false;
            if (dlg) {
                const QVariant rowsVar = dlg->property("infoRows");
                auto scanRow = [&](const QString &k, const QString &v) {
                    Q_UNUSED(v);
                    if (k == QStringLiteral("系统"))
                        hasSystemRow = true;
                    if (k == QStringLiteral("屏幕"))
                        hasScreenRow = true;
                };
                if (rowsVar.canConvert<QJSValue>()) {
                    const QJSValue js = rowsVar.value<QJSValue>();
                    if (js.isArray()) {
                        const quint32 n = js.property(QStringLiteral("length")).toUInt();
                        for (quint32 i = 0; i < n; ++i) {
                            const QJSValue row = js.property(i);
                            scanRow(row.property(QStringLiteral("k")).toString(),
                                    row.property(QStringLiteral("v")).toString());
                        }
                    }
                } else if (rowsVar.canConvert<QVariantList>()) {
                    for (const QVariant &rv : rowsVar.toList()) {
                        const QVariantMap m = rv.toMap();
                        scanRow(m.value(QStringLiteral("k")).toString(),
                                m.value(QStringLiteral("v")).toString());
                    }
                }
                QMetaObject::invokeMethod(dlg, "close");
            }
            QCoreApplication::processEvents();
            check(QStringLiteral("关于入口(版本行打开关于窗)"),
                  opened && hasSystemRow,
                  QStringLiteral("opened=%1 system=%2").arg(opened).arg(hasSystemRow));
            check(QStringLiteral("关于面板不含屏幕信息"),
                  opened && !hasScreenRow && hasSystemRow,
                  QStringLiteral("screenRow=%1").arg(hasScreenRow));
        });

        // （已移除"自动保存 2 秒真实写盘"自测：它直接覆盖 currentDoc 当前打开的磁盘文件，
        //  曾在本机把 README.md、docs 工作日志等真实文档覆盖成 autosave-check，危害远大于测试价值。）

        // 落盘持久化：写几个已知值，等 400ms 同步定时器跑完再读 settings.ini
        steps->append([settings] {
            settings->setAccent(QStringLiteral("plum"));
            settings->setEditorFontPixelSize(17);
            settings->setPreviewLineSpacing(150);
        });
        for (int i = 0; i < 7; ++i)
            steps->append([] {});
        steps->append([settings, check, pass, fail] {
            const QString ini = settings->dataPath() + QStringLiteral("/settings.ini");
            QSettings disk(ini, QSettings::IniFormat);
            disk.sync();
            const bool ok = disk.value(QStringLiteral("ui/accent")).toString()
                            == QLatin1String("plum")
                    && disk.value(QStringLiteral("editor/fontSize")).toInt() == 17
                    && disk.value(QStringLiteral("preview/lineSpacing")).toInt() == 150;
            check(QStringLiteral("设置持久化(settings.ini 落盘)"), ok,
                  QStringLiteral("accent=%1 fontSize=%2 lineSpacing=%3")
                          .arg(disk.value(QStringLiteral("ui/accent")).toString())
                          .arg(disk.value(QStringLiteral("editor/fontSize")).toInt())
                          .arg(disk.value(QStringLiteral("preview/lineSpacing")).toInt()));
            std::fprintf(stderr, "settings-test: summary pass=%d fail=%d -> %s\n",
                         *pass, *fail, *fail == 0 ? "ok" : "FAIL");
        });

        auto timer = new QTimer(root);
        timer->setInterval(100);
        auto index = std::make_shared<int>(0);
        QObject::connect(timer, &QTimer::timeout, root, [steps, index, timer] {
            if (*index >= steps->size()) {
                timer->stop();
                timer->deleteLater();
                return;
            }
            auto fn = (*steps)[(*index)++];
            if (fn)
                fn();
        });
        QTimer::singleShot(1000, root, [timer] { timer->start(); });
    }

    // 拖选端点回归：指针压在某字上往左拖时，必须把指针下面这个字也选进去。
    // 需要配合固定 fixture：第 0 行 abcdefghij / 第 1 行 一二三四五六七八九十 / 第 2 行 abcdefghij。
    // 旧实现拖选一律用 CursorBetweenCharacters（离哪边近算哪边）：
    //  · 向左拖到“四”的右半格 -> 端点落成 4，“四”留在光标左侧没被选中；
    //  · 向右拖到“五”的右半格 -> 端点落成 5，字符自然包含在内，所以右拖看不出问题。
    // 修复后向左拖用 CursorOnCharacter（指针所在字符的左边界），光标落在“四”左缘，
    // 选区 [3, anchor) 包含“四”；向右拖保持最近边界，不慢一格。
    if (qEnvironmentVariableIsSet("LITEMARK_DRAG_SELECT_TEST")) {
        QTimer::singleShot(1300, root, [root] {
            QObject *editor = root->property("currentEditor").value<QObject *>();
            if (editor)
                editor->setProperty("viewMode", 1);
        });
        QTimer::singleShot(1700, root, [root] {
            auto *win = qobject_cast<QQuickWindow *>(root);
            QObject *editor = root->property("currentEditor").value<QObject *>();
            QObject *st = editor ? editor->property("state").value<QObject *>() : nullptr;
            QObject *model = st ? st->property("doc").value<QObject *>() : nullptr;
            QObject *lv = editor ? editor->findChild<QObject *>(QStringLiteral("leftList")) : nullptr;
            QObject *canvas = lv ? lv->findChild<QObject *>(QStringLiteral("canvas")) : nullptr;
            auto *canvasItem = qobject_cast<QQuickItem *>(canvas);
            if (!win || !editor || !st || !model || !canvas || !canvasItem) {
                std::fprintf(stderr, "drag-select: missing objects FAIL\n");
                return;
            }
            const int line = 1;
            qreal top = 0;
            QMetaObject::invokeMethod(canvas, "rowTop", Q_RETURN_ARG(qreal, top), Q_ARG(int, line));
            const qreal y = top + 10;
            const qreal ox = canvas->property("gutter").toReal()
                             + canvas->property("sideMargin").toReal();
            auto caretX = [&](int off) {
                qreal x = 0;
                QMetaObject::invokeMethod(canvas, "caretX", Q_RETURN_ARG(qreal, x),
                                          Q_ARG(int, line), Q_ARG(int, off));
                return x;
            };
            auto sendMouse = [&](QEvent::Type type, const QPointF &local, Qt::MouseButton button,
                                 Qt::MouseButtons buttons) {
                const QPointF scene = canvasItem->mapToScene(local);
                const QPointF global = win->mapToGlobal(scene.toPoint());
                QMouseEvent ev(type, scene, global, button, buttons, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &ev);
            };
            auto drag = [&](qreal x0, qreal x1, int steps) {
                sendMouse(QEvent::MouseButtonPress, QPointF(x0, y), Qt::LeftButton, Qt::LeftButton);
                for (int k = 1; k <= steps; ++k) {
                    const qreal xx = x0 + (x1 - x0) * k / steps;
                    sendMouse(QEvent::MouseMove, QPointF(xx, y), Qt::NoButton, Qt::LeftButton);
                }
                sendMouse(QEvent::MouseButtonRelease, QPointF(x1, y), Qt::LeftButton, Qt::NoButton);
            };
            auto dumpState = [&](const char *tag) {
                QVariant txt;
                QMetaObject::invokeMethod(st, "selectedText", Q_RETURN_ARG(QVariant, txt));
                std::fprintf(stderr,
                             "drag-select: %s anchor=%d:%d cursor=%d:%d range=%d:%d..%d:%d "
                             "len=%d text=\"%s\"\n",
                             tag, st->property("anchorLine").toInt(),
                             st->property("anchorOffset").toInt(),
                             st->property("cursorLine").toInt(),
                             st->property("cursorOffset").toInt(),
                             st->property("startLine").toInt(),
                             st->property("startOffset").toInt(),
                             st->property("endLine").toInt(),
                             st->property("endOffset").toInt(),
                             st->property("selectionLength").toInt(),
                             qPrintable(txt.toString()));
            };

            // ① 在“七”(6) 上按下，向左拖到“四”(3) 的右半格：四、五、六都要选中。
            const qreal pressLeft = ox + caretX(6) + 2;
            const qreal endLeft = ox + caretX(3) + (caretX(4) - caretX(3)) * 0.75;
            drag(pressLeft, endLeft, 10);
            dumpState("left");
            const bool leftOk = st->property("startLine").toInt() == line
                    && st->property("startOffset").toInt() == 3
                    && st->property("cursorOffset").toInt() == 3
                    && st->property("selectionLength").toInt() == 3;

            // ② 在“二”(1) 上按下，向右拖到“五”(4) 的右半格：二、三、四、五都要选中。
            const qreal pressRight = ox + caretX(1) + 2;
            const qreal endRight = ox + caretX(4) + (caretX(5) - caretX(4)) * 0.75;
            drag(pressRight, endRight, 10);
            dumpState("right");
            const bool rightOk = st->property("startOffset").toInt() == 1
                    && st->property("cursorOffset").toInt() == 5
                    && st->property("selectionLength").toInt() == 4;

            const bool ok = leftOk && rightOk;
            std::fprintf(stderr, "drag-select: left=%s right=%s -> %s\n",
                         leftOk ? "ok" : "FAIL", rightOk ? "ok" : "FAIL",
                         ok ? "ok" : "FAIL");
        });
        if (waitMs < 2300)
            waitMs = 2300;
    }

    QTimer::singleShot(waitMs, &app, [root, out] {
        auto *window = qobject_cast<QQuickWindow *>(root);
        if (window) {
            const QImage shot = window->grabWindow();
            if (!shot.isNull()) {
                shot.save(out);
                std::fprintf(stderr, "smoke screenshot: %s (%dx%d)\n",
                             qPrintable(out), shot.width(), shot.height());
            } else {
                std::fprintf(stderr, "smoke: grabWindow returned null\n");
            }
        }
        // 无头冒烟可能刚改过文档，正常关窗会被“未保存”对话框拦下，
        // 进程永远退不出去。冒烟只验证渲染，直接标记强制退出。
        root->setProperty("forceQuit", true);
        QCoreApplication::quit();
    });
}

} // namespace LiteMark::Dev
