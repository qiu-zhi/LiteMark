#include "AppSettings.h"

#include "I18n.h"
#include "md/PreviewImageCache.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QJSEngine>
#include <QSet>
#include <QQmlEngine>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrl>

namespace LiteMark {

namespace {
AppSettings *g_settings = nullptr;

QString normalizeLanguage(const QString &v)
{
    if (v == QLatin1String("zh_TW") || v == QLatin1String("en"))
        return v;
    return QStringLiteral("zh_CN");
}

QStringList allFontFamilies()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QFontDatabase::families();
#else
    return QFontDatabase().families();
#endif
}

QString pickFamily(const QStringList &candidates)
{
    const QStringList families = allFontFamilies();
    for (const QString &c : candidates) {
        if (families.contains(c, Qt::CaseInsensitive))
            return c;
    }
    return {};
}

bool pathInsideDir(const QString &filePath, const QString &dirPath)
{
    QString dir = QDir(dirPath).absolutePath();
    if (!dir.endsWith(QLatin1Char('/')))
        dir += QLatin1Char('/');
    const QString file = QFileInfo(filePath).absoluteFilePath();
#ifdef Q_OS_WIN
    return file.startsWith(dir, Qt::CaseInsensitive);
#else
    return file.startsWith(dir);
#endif
}

// 临时注册字体读一下族名，读完立刻注销——导入/迁移时用，不让未选中的
// 字体常驻（29MB 的中文字体注册着不动就要多占 60MB 左右内存）。
QStringList probeFontFamilies(const QString &path)
{
    const int id = QFontDatabase::addApplicationFont(path);
    if (id < 0)
        return {};
    const QStringList families = QFontDatabase::applicationFontFamilies(id);
    QFontDatabase::removeApplicationFont(id);
    return families;
}

bool sameFileBytes(const QString &a, const QString &b)
{
    QFile fa(a);
    QFile fb(b);
    if (!fa.open(QIODevice::ReadOnly) || !fb.open(QIODevice::ReadOnly))
        return false;
    if (fa.size() != fb.size())
        return false;
    while (!fa.atEnd()) {
        const QByteArray chunk = fa.read(1 << 20);
        if (fb.read(chunk.size()) != chunk)
            return false;
    }
    return true;
}

// 把外部文件复制进应用自己的资源目录；内容相同的同名文件直接复用，
// 同名但内容不同则另起名字，避免 Windows 上覆盖正在被 QML/Qt 占用的文件。
QString copyIntoManagedDir(const QString &dirPath, const QFileInfo &info)
{
    if (!info.exists() || !info.isFile())
        return {};
    QDir dir(dirPath);
    if (!dir.exists() && !QDir().mkpath(dirPath))
        return {};
    const QFileInfo source(info.absoluteFilePath());
    const QString target = dir.absoluteFilePath(source.fileName());
    if (QFileInfo(target).absoluteFilePath() == source.absoluteFilePath())
        return target;
    if (QFileInfo::exists(target) && sameFileBytes(source.absoluteFilePath(), target))
        return target;

    QString chosen = target;
    if (QFileInfo::exists(chosen)) {
        const QString base = source.completeBaseName();
        const QString suffix = source.suffix();
        chosen.clear();
        for (int i = 2; i < 1000; ++i) {
            const QString name = suffix.isEmpty()
                    ? QStringLiteral("%1-%2").arg(base).arg(i)
                    : QStringLiteral("%1-%2.%3").arg(base).arg(i).arg(suffix);
            const QString candidate = dir.absoluteFilePath(name);
            if (!QFileInfo::exists(candidate)) {
                chosen = candidate;
                break;
            }
        }
        if (chosen.isEmpty())
            return {};
    }
    if (!QFile::copy(source.absoluteFilePath(), chosen))
        return {};
    return chosen;
}
} // namespace

AppSettings::AppSettings(QObject *parent)
    : QObject(parent)
    , m_settings(settingsPath(), QSettings::IniFormat)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    // Qt 5 的 QSettings 读写 INI 默认按 Latin-1 解码：中文等非 ASCII 文本
    // （最近文件、字体名、工作区名等）会被写成 \xNN 后按单字节读回，界面上就是
    // "æ›´æ–°..." 这种乱码。和 Qt6 统一成 UTF-8，已有 settings.ini 无需迁移。
    m_settings.setIniCodec("UTF-8");
#endif
    // 调试 HUD：默认关闭，启动时可用环境变量强开（自检 / 远程排查用）
    m_scrollHud = qEnvironmentVariableIsSet("LITEMARK_SCROLL_HUD");
    m_syncTimer.setSingleShot(true);
    m_syncTimer.setInterval(400);
    connect(&m_syncTimer, &QTimer::timeout, this, [this] { m_settings.sync(); });
    // 设置对象是常驻单例，退出时不会析构；必须在这里兜住最后一次未落盘的写入。
    if (QCoreApplication *app = QCoreApplication::instance())
        connect(app, &QCoreApplication::aboutToQuit, this, [this] { m_settings.sync(); });

    m_accent = m_settings.value(QStringLiteral("ui/accent"), m_accent).toString();
    // 手改 ini 写进无效颜色会让 Tokens 的整套强调色失效，读入时纠正。
    static const QStringList knownAccents = {
        QStringLiteral("mint"), QStringLiteral("crimson"), QStringLiteral("orange"),
        QStringLiteral("amber"), QStringLiteral("green"), QStringLiteral("teal"),
        QStringLiteral("cyan"), QStringLiteral("blue"), QStringLiteral("indigo"),
        QStringLiteral("plum"), QStringLiteral("rose"), QStringLiteral("brown"),
        QStringLiteral("slate")
    };
    if (!knownAccents.contains(m_accent) && !QColor(m_accent).isValid())
        m_accent = QStringLiteral("crimson");
    // 字体：新版本编辑与预览共用一个族名。老配置里是两套，迁移时取编辑栏那套。
    m_textFontFamily = m_settings.value(QStringLiteral("fonts/family"), QString()).toString();
    if (m_textFontFamily.isEmpty())
        m_textFontFamily = m_settings.value(QStringLiteral("editor/fontFamily"), QString()).toString();
    m_importedFonts = m_settings.value(QStringLiteral("fonts/imported")).toStringList();
    // 导入的字体不会进系统字体库：只有被选中的那个才在启动时注册（见下方
    // syncActiveImportedFont），其余只留路径 + 族名，不占字体内存。
    // 老版本把字体放在 AppData；统一迁到 exe 同级 fonts 目录，外部/旧目录变化不再影响。
    // 文件被删掉的顺手从列表里剔掉，免得选择器里留一个永远加载不出来的名字。
    {
        loadImportedFontMeta();
        QStringList loaded;
        bool metaDirty = false;
        const QString fontsDir = dataPath() + QStringLiteral("/fonts");
        for (const QString &stored : m_importedFonts) {
            QString path = stored;
            const QFileInfo info(path);
            if (info.exists() && info.isFile()
                && !pathInsideDir(info.absoluteFilePath(), fontsDir)) {
                const QString managed = copyIntoManagedDir(fontsDir, info);
                if (!managed.isEmpty())
                    path = managed;
            }
            if (loaded.contains(path, Qt::CaseInsensitive))
                continue;
            if (!QFileInfo::exists(path))
                continue;
            if (!m_importedFontFamilies.contains(path)) {
                // 老配置只有路径没有族名：临时读一次族名就注销，不常驻。
                const QStringList families = probeFontFamilies(path);
                if (families.isEmpty())
                    continue;
                m_importedFontFamilies.insert(path, families);
                metaDirty = true;
            }
            loaded.append(path);
        }
        const bool listChanged = loaded != m_importedFonts;
        m_importedFonts = loaded;
        for (auto it = m_importedFontFamilies.begin(); it != m_importedFontFamilies.end();) {
            if (!m_importedFonts.contains(it.key())) {
                it = m_importedFontFamilies.erase(it);
                metaDirty = true;
            } else {
                ++it;
            }
        }
        if (listChanged) {
            m_settings.setValue(QStringLiteral("fonts/imported"), m_importedFonts);
            metaDirty = true;
        }
        if (metaDirty)
            persistImportedFontMeta();
    }
    syncActiveImportedFont();

    // 移动端默认字号更小：墨水屏设备的逻辑密度普遍偏高（10.65" 往往只有
    // 600~800dp 宽），桌面的 14/15px 搬过去相当于小标题，正文一屏放不下几行。
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    const int kDefaultEditorPx = 11;
    const int kDefaultPreviewPx = 12;
    const bool kAndroid = true;
#else
    const int kDefaultEditorPx = 14;
    const int kDefaultPreviewPx = 15;
    const bool kAndroid = false;
#endif

    m_editorFontPixelSize = qBound(6, m_settings.value(QStringLiteral("editor/fontSize"),
                                                       kDefaultEditorPx).toInt(), 40);
    m_editorWrap = m_settings.value(QStringLiteral("editor/wrap"), true).toBool();
    m_editorLineNumbers = m_settings.value(QStringLiteral("editor/lineNumbers"), true).toBool();
    m_syncScroll = m_settings.value(QStringLiteral("editor/syncScroll"), false).toBool();
    m_previewFontPixelSize = qBound(6, m_settings.value(QStringLiteral("preview/fontSize"),
                                                        kDefaultPreviewPx).toInt(), 40);
    m_previewMaxWidth = m_settings.value(QStringLiteral("preview/maxWidth"), 0).toInt();
    // 行距（百分比）/ 页边距（像素）。默认行距仍是 170%，页边距 0 = 自动。
    // 安卓（墨水屏平板）默认更紧一点：这些设备一行本来就没几个字，行距一松更跳行。
    m_previewLineSpacing = m_settings.value(QStringLiteral("preview/lineSpacing"),
                                           kAndroid ? 150 : 170).toInt();
    m_previewSideMargin = m_settings.value(QStringLiteral("preview/sideMargin"),
                                          kAndroid ? 20 : 0).toInt();
    // 正文上下留白：0~120，默认 8 / 24。所有模式共用，极简模式不再单独加大。
    m_pagePadTop = qBound(0, m_settings.value(QStringLiteral("preview/padTop"), 8).toInt(), 160);
    m_pagePadBottom = qBound(0, m_settings.value(QStringLiteral("preview/padBottom"), 24).toInt(), 200);
    // 页面底色：整个主页面一个色（用户 2026-12-02 定的："背景颜色是统一改的，
    // 不分区，直接针对整个主页面"）。空 = 默认浅色。
    //
    // 只认新键 ui/pageBg。老版本的 preview/bg 是"预览纸面底色"，语义不同，
    // 之前把它直接搬过来，结果把整个应用（工具栏、侧栏、编辑区）都刷成了
    // 那个颜色 —— 而老键里常见的值恰恰是自检跑出来的残留（previewBg=#FFFFFF），
    // 搬过来等于把整个程序锁成白色，深色主题跟着一起失效。
    // 所以不搬：老的纸面色就此作废，用户在设置里重新挑一次"主页面"底色。
    m_pageBg = m_settings.value(QStringLiteral("ui/pageBg"), QString()).toString();
    if (!m_pageBg.isEmpty() && !QColor(m_pageBg).isValid())
        m_pageBg.clear();
    // 背景层（三段式：背景 / 遮罩 / 文字）。bgKind 只认已知值，
    // 手改 ini 写错时退回"无背景"，免得 QML 里分支出一个空壳背景层。
    m_bgKind = m_settings.value(QStringLiteral("ui/bgKind"), QString()).toString();
    if (m_bgKind != QLatin1String("color") && m_bgKind != QLatin1String("image")
        && m_bgKind != QLatin1String("gif") && m_bgKind != QLatin1String("video")
        && m_bgKind != QLatin1String("particles")) {
        m_bgKind.clear();
    }
    m_bgParticle = m_settings.value(QStringLiteral("ui/bgParticle"),
                                    QStringLiteral("constellation")).toString();
    static const QStringList particleKinds = {
        QStringLiteral("constellation"), QStringLiteral("meteorDust"),
        QStringLiteral("starfield"), QStringLiteral("seasonRain")
    };
    if (!particleKinds.contains(m_bgParticle))
        m_bgParticle = QStringLiteral("constellation");
    m_bgSource = m_settings.value(QStringLiteral("ui/bgSource"), QString()).toString();
    m_bgImageSource = m_settings.value(QStringLiteral("ui/bgImageSource"), QString()).toString();
    m_bgVideoSource = m_settings.value(QStringLiteral("ui/bgVideoSource"), QString()).toString();
    m_bgHistory = m_settings.value(QStringLiteral("ui/bgHistory"), QStringList()).toStringList();
    // 老版本只有"当前资源"一个字段：按后缀补一份类型记忆，图片同时补进历史。
    // 即便当前类型是纯色，也保留这条资源作为"下次切回图片"的记忆。
    if (!m_bgSource.isEmpty()) {
        const QUrl sourceUrl(m_bgSource);
        const QString sourcePath = sourceUrl.isLocalFile() ? sourceUrl.toLocalFile()
                                                           : m_bgSource;
        const QString suffix = QFileInfo(sourcePath).suffix().toLower();
        const bool videoSource = suffix == QLatin1String("mp4")
                || suffix == QLatin1String("webm") || suffix == QLatin1String("mkv")
                || suffix == QLatin1String("mov") || suffix == QLatin1String("avi");
        if (videoSource && m_bgVideoSource.isEmpty()) {
            m_bgVideoSource = m_bgSource;
            m_settings.setValue(QStringLiteral("ui/bgVideoSource"), m_bgVideoSource);
        } else if (!videoSource && m_bgImageSource.isEmpty()) {
            m_bgImageSource = m_bgSource;
            m_settings.setValue(QStringLiteral("ui/bgImageSource"), m_bgImageSource);
        }
        // 纯色 / 粒子 / 无背景不使用资源，清掉以免留下"空壳"。
        if (m_bgKind != QLatin1String("image") && m_bgKind != QLatin1String("gif")
            && m_bgKind != QLatin1String("video")) {
            m_bgSource.clear();
            m_settings.setValue(QStringLiteral("ui/bgSource"), QString());
        }
    }
    // 旧配置里的背景资源可能还指向外部文件：启动时把仍在使用的资源复制进
    // exe 同级 backgrounds 目录，并同步更新配置与历史记录里对应的 URL。
    auto migrateBgValue = [this](QString &value, const char *key) {
        if (value.isEmpty())
            return;
        const QUrl url(value);
        const QString path = url.isLocalFile() ? url.toLocalFile() : value;
        const QFileInfo info(path);
        if (!info.exists() || !info.isFile())
            return;
        const QString dirPath = dataPath() + QStringLiteral("/backgrounds");
        if (pathInsideDir(info.absoluteFilePath(), dirPath))
            return;
        const QString managed = copyIntoManagedDir(dirPath, info);
        if (managed.isEmpty())
            return;
        const QString managedUrl = QUrl::fromLocalFile(managed).toString();
        const QString oldValue = value;
        if (managedUrl == oldValue)
            return;
        value = managedUrl;
        m_settings.setValue(QString::fromLatin1(key), value);
        for (int i = 0; i < m_bgHistory.size(); ++i) {
            if (m_bgHistory.at(i).compare(oldValue, Qt::CaseInsensitive) == 0)
                m_bgHistory[i] = managedUrl;
        }
    };
    migrateBgValue(m_bgSource, "ui/bgSource");
    migrateBgValue(m_bgImageSource, "ui/bgImageSource");
    migrateBgValue(m_bgVideoSource, "ui/bgVideoSource");

    if (!m_bgImageSource.isEmpty()) {
        bool present = false;
        for (const QString &h : std::as_const(m_bgHistory)) {
            if (h.compare(m_bgImageSource, Qt::CaseInsensitive) == 0) {
                present = true;
                break;
            }
        }
        if (!present)
            m_bgHistory.prepend(m_bgImageSource);
    }
    // 迁移后可能出现新旧 URL 指向同一份托管文件：历史记录去重，保留靠前的一条。
    for (int i = int(m_bgHistory.size()) - 1; i >= 0; --i) {
        bool duplicate = false;
        for (int j = 0; j < i; ++j) {
            if (m_bgHistory.at(j).compare(m_bgHistory.at(i), Qt::CaseInsensitive) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate)
            m_bgHistory.removeAt(i);
    }
    // 失效的历史项在启动时清掉，避免缩略条里留一串坏路径。
    for (int i = int(m_bgHistory.size()) - 1; i >= 0; --i) {
        const QUrl url(m_bgHistory.at(i));
        if (url.isLocalFile() && !QFileInfo::exists(url.toLocalFile()))
            m_bgHistory.removeAt(i);
    }
    if (m_bgHistory.isEmpty())
        m_settings.remove(QStringLiteral("ui/bgHistory"));
    else
        m_settings.setValue(QStringLiteral("ui/bgHistory"), m_bgHistory);
    m_bgMask = m_settings.value(QStringLiteral("ui/bgMask"), QString()).toString();
    if (m_bgMask != QLatin1String("light") && m_bgMask != QLatin1String("dark"))
        m_bgMask.clear();
    m_bgMaskOpacity = qBound(0, m_settings.value(QStringLiteral("ui/bgMaskOpacity"), 88).toInt(), 100);
    m_bgContentOpacity =
            qBound(0, m_settings.value(QStringLiteral("ui/bgContentOpacity"), 0).toInt(), 100);

    m_previewShowImages = m_settings.value(QStringLiteral("preview/showImages"), true).toBool();
    m_previewShowMermaid = m_settings.value(QStringLiteral("preview/showMermaid"), true).toBool();
    m_previewAllowEdit = m_settings.value(QStringLiteral("preview/allowEdit"), false).toBool();
    m_previewMinimal = m_settings.value(QStringLiteral("preview/minimal"), false).toBool();
    m_virtualPageButtons =
            m_settings.value(QStringLiteral("preview/virtualPageButtons"), false).toBool();
    m_autoSaveSeconds = m_settings.value(QStringLiteral("behavior/autoSaveSeconds"), 0).toInt();
    m_recentLimit = qBound(5, m_settings.value(QStringLiteral("behavior/recentLimit"), 30).toInt(), 200);
    // 未保存过界面语言时按系统首选语言自动识别（识别不到回退简体中文）；
    // 自动识别结果不写回 settings.ini，只有用户手动选择后才落到 ui/language。
    const QString savedLanguage =
            m_settings.value(QStringLiteral("ui/language")).toString().trimmed();
    m_language = savedLanguage.isEmpty()
            ? I18n::detectSystemLanguage()
            : normalizeLanguage(savedLanguage);
    m_sidebarVisible = m_settings.value(QStringLiteral("ui/sidebarVisible"), true).toBool();
    m_sidebarWidth = qBound(210, m_settings.value(QStringLiteral("ui/sidebarWidth"), 248).toInt(), 640);
    m_viewMode = qBound(0, m_settings.value(QStringLiteral("ui/viewMode"), 1).toInt(), 2);
    m_splitRatio = qBound(0.2, m_settings.value(QStringLiteral("ui/splitRatio"), 0.5).toDouble(), 0.8);
    m_workspaceRestoreLast =
            m_settings.value(QStringLiteral("workspace/restoreLast"), true).toBool();
    m_workspaceLastRoot =
            m_settings.value(QStringLiteral("workspace/lastRoot"), QString()).toString();
    m_workspaceRecentJson =
            m_settings.value(QStringLiteral("workspace/recent"), QString()).toString();
    m_workspaceMaxNodes =
            qBound(1000, m_settings.value(QStringLiteral("workspace/maxNodes"), 200000).toInt(),
                   2000000);
    m_workspaceMaxDepth =
            qBound(4, m_settings.value(QStringLiteral("workspace/maxDepth"), 32).toInt(), 256);
    m_workspaceExcludes =
            m_settings.value(QStringLiteral("workspace/excludes"), QStringList()).toStringList();
    m_windowWidth = qMax(760, m_settings.value(QStringLiteral("window/width"), 1280).toInt());
    m_windowHeight = qMax(480, m_settings.value(QStringLiteral("window/height"), 820).toInt());
    // 负坐标是合法的（副屏在主屏左侧），用远小于任何真实坐标的值表示“未保存”。
    m_windowX = m_settings.value(QStringLiteral("window/x"), -999999).toInt();
    m_windowY = m_settings.value(QStringLiteral("window/y"), -999999).toInt();
    m_windowMaximized = m_settings.value(QStringLiteral("window/maximized"), false).toBool();
    // 整个界面的背景透明度落盘；20 是下限（再低正文就糊在桌面上了）。
    // 老键 ui/readingOpacity 是上一版"只管阅读模式"的写法，值语义一样，直接迁移。
    const QVariant oldOpacity = m_settings.value(QStringLiteral("ui/readingOpacity"));
    m_bgOpacity = qBound(20,
                         m_settings.value(QStringLiteral("ui/bgOpacity"),
                                          oldOpacity.isValid() ? oldOpacity.toInt() : 100)
                                 .toInt(),
                         100);

    // 墨水屏：透明特效在这里就不成立（窗口必须不透明），同时把
    // "动图 / 粒子 / 旧视频"背景降级成静态图片；纯色和图片才保留。
    m_einkMode = m_settings.value(QStringLiteral("ui/einkMode"), false).toBool();
    if (m_einkMode) {
        m_bgOpacity = 100;
        if (m_bgKind == QLatin1String("gif")) {
            m_bgKind = m_bgSource.isEmpty() ? QString() : QStringLiteral("image");
        } else if (m_bgKind == QLatin1String("particles")
                   || m_bgKind == QLatin1String("video")) {
            m_bgKind.clear();
            m_bgSource.clear();
        }
    }
    // 已经加载的动图（启动时缓存通常是空的，这里兜底）也不许逐帧播放。
    PreviewImageCache::global()->setAnimationsEnabled(!m_einkMode);

}

AppSettings *AppSettings::instance()
{
    if (!g_settings)
        g_settings = new AppSettings;
    return g_settings;
}

AppSettings *AppSettings::create(QQmlEngine *, QJSEngine *)
{
    auto *s = instance();
    QQmlEngine::setObjectOwnership(s, QQmlEngine::CppOwnership);
    return s;
}

QString AppSettings::settingsPath()
{
    // 进程内只解析一次并缓存：旧实现每次调用都重新做写探测，一旦 exe 目录临时不可写
    // 或文件被占用，m_settings 与 dataPath() 就会指向不同目录（配置“漂移”）。
    static const QString cachedPath = []() -> QString {
        // 显式指定配置文件路径（自检 / 自动化测试隔离用，绝不触碰真实 settings.ini）。
        const QString envPath = qEnvironmentVariable("LITEMARK_SETTINGS_PATH").trimmed();
        if (!envPath.isEmpty()) {
            const QString abs = QDir::cleanPath(QFileInfo(envPath).absoluteFilePath());
            QDir().mkpath(QFileInfo(abs).absolutePath());
            return abs;
        }
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_MACOS) && !defined(Q_OS_IOS)
        // Windows 桌面端：配置优先放 exe 同级（便携式，跟着安装目录走）。
        // macOS 的 exe 位于 .app/Contents/MacOS 内，不能往应用包里写配置（会破坏签名），
        // 因此 macOS 固定使用 AppDataLocation。
        // 首次升级时若同级还没有配置，把旧版 AppData 里的配置迁过来；
        // 安装目录不可写（如装在受保护目录且未提权）时回退 AppData，保证能启动。
        const QString appDir = QCoreApplication::applicationDirPath();
        if (!appDir.isEmpty()) {
            const QString portable = appDir + QStringLiteral("/settings.ini");
            const QString oldDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
            const QString oldPath = oldDir.isEmpty() ? QString()
                                                     : oldDir + QStringLiteral("/settings.ini");
            // 用临时文件探测目录写权限，避免像旧版那样在探测阶段先造出一个空 settings.ini，
            // 导致后续“若同级没有配置则从 AppData 迁移”的条件永远失效。
            bool writable = false;
            if (QFileInfo::exists(portable)) {
                QFile probe(portable);
                writable = probe.open(QIODevice::ReadWrite);
                probe.close();
            } else {
                QTemporaryFile probe(appDir + QStringLiteral("/.litemark-probe-XXXXXX"));
                probe.setAutoRemove(true);
                writable = probe.open();
            }
            if (writable) {
                if (!QFileInfo::exists(portable) && !oldPath.isEmpty()
                    && QFileInfo::exists(oldPath)) {
                    QFile::copy(oldPath, portable);
                }
                return portable;
            }
        }
#endif
        QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (dir.isEmpty())
            dir = QDir::homePath() + QStringLiteral("/.litemark");
        QDir().mkpath(dir);
        return dir + QStringLiteral("/settings.ini");
    }();
    return cachedPath;
}

QString AppSettings::dataPath() const
{
    return QFileInfo(settingsPath()).absolutePath();
}

bool AppSettings::pageBgDark() const
{
    if (m_pageBg.isEmpty())
        return false;   // 没有配底色时回到固定的浅色默认皮肤
    const QColor c(m_pageBg);
    return c.isValid() && c.lightnessF() < 0.45;
}

bool AppSettings::effectiveDark() const
{
    // 文字对比的**唯一**极性来源（三段式：背景 / 遮罩 / 文字）。
    // 遮罩只作用于贴图类背景（图片 / 动图 / 粒子）；纯色底没有遮罩，
    // 必须按底色明暗判断。否则上一次图片背景留下的 bgMask="dark" 会把浅色底
    // 强行判成深色，出现"浅底浅字、文件名看不见"的问题（2026-12-03 用户反馈）。
    // 遮罩只作用于贴图类背景（图片 / 动图）；粒子背景固定深色底 + 浅色粒子
    // （设置里也不暴露遮罩项），不能跟着图片背景留下的 bgMask 变成"浅底浅粒子"
    // 或让残留的 bgMaskOpacity=100 把粒子整块盖住。
    if (m_bgKind == QLatin1String("particles"))
        return true;
    const bool visualBg = m_bgKind == QLatin1String("image")
                          || m_bgKind == QLatin1String("gif")
                          || m_bgKind == QLatin1String("video");
    if (visualBg) {
        if (m_bgMask == QLatin1String("light"))
            return false;
        // 默认深遮罩：文字用浅色，保证大多数壁纸上可读。
        return true;
    }
    return pageBgDark();
}

void AppSettings::setBgKind(const QString &v)
{
    QString next = v;
    if (next != QLatin1String("color") && next != QLatin1String("image")
        && next != QLatin1String("gif") && next != QLatin1String("video")
        && next != QLatin1String("particles")) {
        next.clear();
    }
    // 墨水屏只允许纯色 / 静态图片：动图按图片处理（只显示首帧），
    // 粒子 / 旧视频没有渲染入口，直接退回无背景。
    if (m_einkMode) {
        if (next == QLatin1String("gif"))
            next = QStringLiteral("image");
        else if (next == QLatin1String("particles") || next == QLatin1String("video"))
            next.clear();
    }
    if (m_bgKind == next)
        return;
    const bool was = effectiveDark();
    m_bgKind = next;
    persist("ui/bgKind", next);

    // 按类型复用各自的记忆资源：图片资源互不串味，也不会把上一个类型的
    // 资源残留到新类型里（纯色 / 粒子不需要资源，直接清空）。
    if (next == QLatin1String("image") || next == QLatin1String("gif")) {
        if (m_bgImageSource.isEmpty() && !m_bgHistory.isEmpty()) {
            m_bgImageSource = m_bgHistory.constFirst();
            persist("ui/bgImageSource", m_bgImageSource);
            emit bgImageSourceChanged();
        }
        if (!m_bgImageSource.isEmpty() && m_bgSource != m_bgImageSource)
            setBgSource(m_bgImageSource);
        else if (m_bgImageSource.isEmpty() && !m_bgSource.isEmpty())
            setBgSource(QString());
    } else if (next == QLatin1String("video")) {
        if (!m_bgVideoSource.isEmpty() && m_bgSource != m_bgVideoSource)
            setBgSource(m_bgVideoSource);
        else if (m_bgVideoSource.isEmpty() && !m_bgSource.isEmpty())
            setBgSource(QString());
    } else if (next == QLatin1String("color") || next == QLatin1String("particles")
               || next.isEmpty()) {
        if (!m_bgSource.isEmpty())
            setBgSource(QString());
    }

    emit bgKindChanged();
    if (was != effectiveDark())
        emit effectiveDarkChanged();
}

void AppSettings::setBgParticle(const QString &v)
{
    static const QStringList particleKinds = {
        QStringLiteral("constellation"), QStringLiteral("meteorDust"),
        QStringLiteral("starfield"), QStringLiteral("seasonRain")
    };
    if (!particleKinds.contains(v) || m_bgParticle == v)
        return;
    m_bgParticle = v;
    persist("ui/bgParticle", v);
    emit bgParticleChanged();
}

void AppSettings::setBgSource(const QString &v)
{
    if (m_bgSource == v)
        return;
    m_bgSource = v;
    persist("ui/bgSource", v);
    emit bgSourceChanged();
}

void AppSettings::setBgImageSource(const QString &v)
{
    if (m_bgImageSource == v)
        return;
    m_bgImageSource = v;
    persist("ui/bgImageSource", v);
    emit bgImageSourceChanged();
    if ((m_bgKind == QLatin1String("image") || m_bgKind == QLatin1String("gif"))
        && m_bgSource != v) {
        setBgSource(v);
    }
}

void AppSettings::setBgVideoSource(const QString &v)
{
    if (m_bgVideoSource == v)
        return;
    m_bgVideoSource = v;
    persist("ui/bgVideoSource", v);
    emit bgVideoSourceChanged();
    if (m_bgKind == QLatin1String("video") && m_bgSource != v)
        setBgSource(v);
}

void AppSettings::addBgHistory(const QString &url)
{
    const QString nextUrl = url.trimmed();
    if (nextUrl.isEmpty())
        return;
    QStringList next = m_bgHistory;
    for (int i = int(next.size()) - 1; i >= 0; --i) {
        if (next.at(i).compare(nextUrl, Qt::CaseInsensitive) == 0)
            next.removeAt(i);
    }
    next.prepend(nextUrl);
    constexpr int kHistoryLimit = 10;
    while (next.size() > kHistoryLimit)
        next.removeLast();
    if (next == m_bgHistory)
        return;
    m_bgHistory = next;
    persist("ui/bgHistory", m_bgHistory);
    emit bgHistoryChanged();
}

void AppSettings::removeBgHistory(const QString &url)
{
    QStringList next = m_bgHistory;
    bool removed = false;
    for (int i = int(next.size()) - 1; i >= 0; --i) {
        if (next.at(i).compare(url, Qt::CaseInsensitive) == 0) {
            next.removeAt(i);
            removed = true;
        }
    }
    if (!removed)
        return;
    const bool wasCurrent = !m_bgSource.isEmpty()
            && m_bgSource.compare(url, Qt::CaseInsensitive) == 0;
    m_bgHistory = next;
    persist("ui/bgHistory", m_bgHistory);
    emit bgHistoryChanged();
    if (wasCurrent) {
        if (m_bgImageSource.compare(url, Qt::CaseInsensitive) == 0)
            setBgImageSource(QString());
        setBgSource(QString());
        if (m_bgKind == QLatin1String("image") || m_bgKind == QLatin1String("gif"))
            setBgKind(QString());
    }
}

void AppSettings::setBgMask(const QString &v)
{
    QString next = v;
    if (next != QLatin1String("light") && next != QLatin1String("dark"))
        next.clear();
    if (m_bgMask == next)
        return;
    const bool was = effectiveDark();
    m_bgMask = next;
    persist("ui/bgMask", next);
    emit bgMaskChanged();
    if (was != effectiveDark())
        emit effectiveDarkChanged();
}

void AppSettings::setBgMaskOpacity(int v)
{
    const int next = qBound(0, v, 100);
    if (m_bgMaskOpacity == next)
        return;
    m_bgMaskOpacity = next;
    persist("ui/bgMaskOpacity", next);
    emit bgMaskOpacityChanged();
}

void AppSettings::setBgContentOpacity(int v)
{
    const int next = qBound(0, v, 100);
    if (m_bgContentOpacity == next)
        return;
    m_bgContentOpacity = next;
    persist("ui/bgContentOpacity", next);
    emit bgContentOpacityChanged();
}


void AppSettings::setPreviewShowImages(bool v)
{
    if (m_previewShowImages == v)
        return;
    m_previewShowImages = v;
    persist("preview/showImages", v);
    emit previewShowImagesChanged();
}

void AppSettings::setPreviewShowMermaid(bool v)
{
    if (m_previewShowMermaid == v)
        return;
    m_previewShowMermaid = v;
    persist("preview/showMermaid", v);
    emit previewShowMermaidChanged();
}

void AppSettings::setPreviewAllowEdit(bool v)
{
    if (m_previewAllowEdit == v)
        return;
    m_previewAllowEdit = v;
    persist("preview/allowEdit", v);
    emit previewAllowEditChanged();
}

void AppSettings::setPreviewMinimal(bool v)
{
    if (m_previewMinimal == v)
        return;
    m_previewMinimal = v;
    persist("preview/minimal", v);
    emit previewMinimalChanged();
}

void AppSettings::setVirtualPageButtons(bool v)
{
    if (m_virtualPageButtons == v)
        return;
    m_virtualPageButtons = v;
    persist("preview/virtualPageButtons", v);
    emit virtualPageButtonsChanged();
}

void AppSettings::setPageBg(const QString &v)
{
    const QString next = QColor(v).isValid() ? QColor(v).name(QColor::HexRgb).toUpper() : QString();
    if (m_pageBg == next)
        return;
    const bool was = effectiveDark();
    m_pageBg = next;
    persist("ui/pageBg", next);
    emit pageBgChanged();
    if (was != effectiveDark())
        emit effectiveDarkChanged();
}

QString AppSettings::uiFont() const
{
    static const QString family = [] {
        const QString picked = pickFamily({ QStringLiteral("Microsoft YaHei UI"),
                                            QStringLiteral("Microsoft YaHei"),
                                            QStringLiteral("Noto Sans SC"),
                                            QStringLiteral("Source Han Sans SC"),
                                            QStringLiteral("PingFang SC") });
        return picked.isEmpty()
                ? QFontDatabase::systemFont(QFontDatabase::GeneralFont).family()
                : picked;
    }();
    return family;
}

QString AppSettings::editorFont() const
{
    // 用户选了统一字体就两边都用它；没选时保留各自的老默认，
    // 免得升级后编辑栏从等宽字体变成正文衬线，看起来像换了个软件。
    if (!m_textFontFamily.isEmpty())
        return m_textFontFamily;
    static const QString family = [] {
        const QString picked = pickFamily({ QStringLiteral("Cascadia Mono"),
                                            QStringLiteral("Cascadia Code"),
                                            QStringLiteral("JetBrains Mono"),
                                            QStringLiteral("Consolas"),
                                            QStringLiteral("Menlo"),
                                            QStringLiteral("DejaVu Sans Mono") });
        return picked.isEmpty()
                ? QFontDatabase::systemFont(QFontDatabase::FixedFont).family()
                : picked;
    }();
    return family;
}

QString AppSettings::previewFont() const
{
    if (!m_textFontFamily.isEmpty())
        return m_textFontFamily;
    return uiFont();
}

QStringList AppSettings::fontFamilies() const
{
    // 已注册的（系统字体 + 当前选中的导入字体）走 QFontDatabase；
    // 其余没注册的导入字体用持久化的族名补进列表，选择器里照样能挑，
    // 但不会为了列个名字就把几十 MB 的字体全加载进来。
    QStringList families = allFontFamilies();
    QSet<QString> seen;
    for (const QString &f : families)
        seen.insert(f.toCaseFolded());
    for (const QString &path : m_importedFonts) {
        const QStringList nums = m_importedFontFamilies.value(path);
        for (const QString &f : nums) {
            const QString key = f.toCaseFolded();
            if (!seen.contains(key)) {
                seen.insert(key);
                families.append(f);
            }
        }
    }
    families.sort(Qt::CaseInsensitive);
    return families;
}

QStringList AppSettings::activeImportedFontFiles() const
{
    if (m_activeImportedFontPath.isEmpty())
        return {};
    return { m_activeImportedFontPath };
}

void AppSettings::loadImportedFontMeta()
{
    m_importedFontFamilies.clear();
    const QByteArray raw =
            m_settings.value(QStringLiteral("fonts/importedMeta")).toString().toUtf8();
    if (raw.isEmpty())
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    const QJsonArray arr = doc.array();
    for (const QJsonValue &v : arr) {
        const QJsonObject obj = v.toObject();
        const QString path = obj.value(QStringLiteral("path")).toString();
        if (path.isEmpty())
            continue;
        QStringList families;
        const QJsonArray famArr = obj.value(QStringLiteral("families")).toArray();
        for (const QJsonValue &fv : famArr) {
            const QString f = fv.toString();
            if (!f.isEmpty() && !families.contains(f))
                families.append(f);
        }
        if (!families.isEmpty())
            m_importedFontFamilies.insert(path, families);
    }
}

void AppSettings::persistImportedFontMeta()
{
    QJsonArray arr;
    for (const QString &path : m_importedFonts) {
        const QStringList families = m_importedFontFamilies.value(path);
        if (families.isEmpty())
            continue;
        QJsonObject obj;
        obj.insert(QStringLiteral("path"), path);
        QJsonArray famArr;
        for (const QString &f : families)
            famArr.append(f);
        obj.insert(QStringLiteral("families"), famArr);
        arr.append(obj);
    }
    const QString json =
            QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    m_settings.setValue(QStringLiteral("fonts/importedMeta"), json);
    m_settings.sync();
}

QString AppSettings::importedPathForFamily(const QString &family) const
{
    if (family.isEmpty())
        return {};
    // 倒序找：同名字体文件重新导入时，以最后导入的那份为准。
    for (int i = m_importedFonts.size() - 1; i >= 0; --i) {
        const QString &path = m_importedFonts.at(i);
        const QStringList families = m_importedFontFamilies.value(path);
        for (const QString &f : families) {
            if (f.compare(family, Qt::CaseInsensitive) == 0)
                return path;
        }
    }
    return {};
}

void AppSettings::syncActiveImportedFont()
{
    const QString desired = importedPathForFamily(m_textFontFamily);
    if (desired == m_activeImportedFontPath) {
        if (desired.isEmpty() || m_activeImportedFontId >= 0)
            return;
    }
    if (m_activeImportedFontId >= 0) {
        QFontDatabase::removeApplicationFont(m_activeImportedFontId);
        m_activeImportedFontId = -1;
        m_activeImportedFontPath.clear();
    }
    if (desired.isEmpty())
        return;
    const int id = QFontDatabase::addApplicationFont(desired);
    if (id < 0)
        return;
    m_activeImportedFontId = id;
    m_activeImportedFontPath = desired;
}

QString AppSettings::importFont(const QUrl &url)
{
    const QString source = url.isLocalFile() ? url.toLocalFile() : url.toString();
    const QFileInfo info(source);
    if (!info.exists() || !info.isFile())
        return {};
    const QString suffix = info.suffix().toLower();
    if (suffix != QLatin1String("ttf") && suffix != QLatin1String("otf")
        && suffix != QLatin1String("ttc")) {
        return {};
    }

    const QString target = copyIntoManagedDir(dataPath() + QStringLiteral("/fonts"), info);
    if (target.isEmpty())
        return {};

    // 导入时临时注册只为读族名，读完马上注销；真正驻留要等它被选为正文
    // 字体（setTextFontFamily → syncActiveImportedFont）。
    QStringList families = m_importedFontFamilies.value(target);
    bool changed = false;
    if (families.isEmpty()) {
        families = probeFontFamilies(target);
        if (families.isEmpty())
            return {};
        m_importedFontFamilies.insert(target, families);
        changed = true;
    }
    if (!m_importedFonts.contains(target)) {
        m_importedFonts.append(target);
        m_settings.setValue(QStringLiteral("fonts/imported"), m_importedFonts);
        changed = true;
    }
    if (changed) {
        persistImportedFontMeta();
        emit importedFontsChanged();
    }
    // 导入的文件正是当前选中的字体：确保驻留的是这一份。
    if (!m_textFontFamily.isEmpty()
        && families.contains(m_textFontFamily, Qt::CaseInsensitive)) {
        syncActiveImportedFont();
    }
    return families.constFirst();
}

QString AppSettings::importBackground(const QUrl &url)
{
    QString source = url.isLocalFile() ? url.toLocalFile() : url.toString();
    QFileInfo info(source);
    if ((!info.exists() || !info.isFile()) && !url.isLocalFile())
        info = QFileInfo(url.toString());
    if (!info.exists() || !info.isFile())
        return {};
    static const QStringList allowed = {
        QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
        QStringLiteral("webp"), QStringLiteral("gif"), QStringLiteral("bmp"),
        QStringLiteral("svg"), QStringLiteral("mp4"), QStringLiteral("webm"),
        QStringLiteral("mkv"), QStringLiteral("mov"), QStringLiteral("avi")
    };
    if (!allowed.contains(info.suffix().toLower()))
        return {};
    const QString dirPath = dataPath() + QStringLiteral("/backgrounds");
    const QString target = pathInsideDir(info.absoluteFilePath(), dirPath)
            ? QFileInfo(info.absoluteFilePath()).absoluteFilePath()
            : copyIntoManagedDir(dirPath, info);
    if (target.isEmpty())
        return {};
    return QUrl::fromLocalFile(target).toString();
}

QColor AppSettings::accentColor(bool dark) const
{
    static const QHash<QString, QPair<QString, QString>> presets = {
        { QStringLiteral("mint"), { QStringLiteral("#1F9F77"), QStringLiteral("#34D399") } },
        { QStringLiteral("crimson"), { QStringLiteral("#B4381F"), QStringLiteral("#E0674A") } },
        { QStringLiteral("orange"), { QStringLiteral("#B8511B"), QStringLiteral("#E8874A") } },
        { QStringLiteral("amber"), { QStringLiteral("#8F6508"), QStringLiteral("#D2A24A") } },
        { QStringLiteral("green"), { QStringLiteral("#3E7D5A"), QStringLiteral("#5E9E79") } },
        { QStringLiteral("teal"), { QStringLiteral("#13756D"), QStringLiteral("#4FB3A9") } },
        { QStringLiteral("cyan"), { QStringLiteral("#146E8C"), QStringLiteral("#58B5D4") } },
        { QStringLiteral("blue"), { QStringLiteral("#3A5FA8"), QStringLiteral("#6E8FCB") } },
        { QStringLiteral("indigo"), { QStringLiteral("#474B9E"), QStringLiteral("#8A8CD8") } },
        { QStringLiteral("plum"), { QStringLiteral("#8A5AA8"), QStringLiteral("#B98BD4") } },
        { QStringLiteral("rose"), { QStringLiteral("#A33E6B"), QStringLiteral("#D884AA") } },
        { QStringLiteral("brown"), { QStringLiteral("#74502F"), QStringLiteral("#B08A64") } },
        { QStringLiteral("slate"), { QStringLiteral("#5A6570"), QStringLiteral("#8C99A6") } },
    };
    const auto it = presets.constFind(m_accent);
    if (it != presets.constEnd())
        return QColor(dark ? it->second : it->first);
    QColor custom(m_accent);
    if (!custom.isValid())
        custom = QColor(QStringLiteral("#B4381F"));
    return dark ? custom.lighter(135) : custom;
}


void AppSettings::setScrollHud(bool on)
{
    if (m_scrollHud == on)
        return;
    m_scrollHud = on;
    emit scrollHudChanged();
}

void AppSettings::setAccent(const QString &v)
{
    // 强调色要么是预设名，要么是合法颜色；任意字符串会让 Tokens 里的
    // Qt.lighter() 拿到无效颜色，整套强调色直接失效。
    static const QStringList presets = {
        QStringLiteral("mint"), QStringLiteral("crimson"), QStringLiteral("orange"),
        QStringLiteral("amber"), QStringLiteral("green"), QStringLiteral("teal"),
        QStringLiteral("cyan"), QStringLiteral("blue"), QStringLiteral("indigo"),
        QStringLiteral("plum"), QStringLiteral("rose"), QStringLiteral("brown"),
        QStringLiteral("slate")
    };
    if (!presets.contains(v) && !QColor(v).isValid())
        return;
    if (m_accent == v)
        return;
    m_accent = v;
    persist("ui/accent", v);
    emit accentChanged();
}

void AppSettings::setTextFontFamily(const QString &v)
{
    if (m_textFontFamily == v)
        return;
    m_textFontFamily = v;
    persist("fonts/family", v);
    // 换字体就换驻留的那一个导入字体文件：先把上一个卸载，再注册新的。
    syncActiveImportedFont();
    emit textFontChanged();
}

void AppSettings::setEditorFontPixelSize(int v)
{
    // 下限 6：墨水屏上 10px 已经相当于小标题，再往下要靠更小的档位（见 SettingsSheet）
    v = qBound(6, v, 40);
    if (m_editorFontPixelSize == v)
        return;
    m_editorFontPixelSize = v;
    persist("editor/fontSize", v);
    emit editorFontChanged();
}

void AppSettings::setEditorLineNumbers(bool v)
{
    if (m_editorLineNumbers == v)
        return;
    m_editorLineNumbers = v;
    persist("editor/lineNumbers", v);
    emit editorLineNumbersChanged();
}

void AppSettings::setSyncScroll(bool v)
{
    if (m_syncScroll == v)
        return;
    m_syncScroll = v;
    persist("editor/syncScroll", v);
    emit syncScrollChanged();
}

void AppSettings::setEditorWrap(bool v)
{
    if (m_editorWrap == v)
        return;
    m_editorWrap = v;
    persist("editor/wrap", v);
    emit editorWrapChanged();
}

void AppSettings::setPreviewFontPixelSize(int v)
{
    v = qBound(6, v, 40);
    if (m_previewFontPixelSize == v)
        return;
    m_previewFontPixelSize = v;
    persist("preview/fontSize", v);
    emit previewFontChanged();
}

void AppSettings::setPreviewMaxWidth(int v)
{
    // 0 = 自适应（跟随面板宽度）；其余夹在 600~1600
    const int clamped = v <= 0 ? 0 : qBound(600, v, 1600);
    if (m_previewMaxWidth == clamped)
        return;
    m_previewMaxWidth = clamped;
    persist("preview/maxWidth", clamped);
    emit previewMaxWidthChanged();
}

void AppSettings::setPreviewLineSpacing(int v)
{
    const int clamped = qBound(100, v, 240);
    if (m_previewLineSpacing == clamped)
        return;
    m_previewLineSpacing = clamped;
    persist("preview/lineSpacing", clamped);
    emit previewLineSpacingChanged();
}

void AppSettings::setPreviewSideMargin(int v)
{
    // 0 = 自动（沿用 44~96 的浮动值）；其余夹在 0~160
    const int clamped = v <= 0 ? 0 : qBound(4, v, 160);
    if (m_previewSideMargin == clamped)
        return;
    m_previewSideMargin = clamped;
    persist("preview/sideMargin", clamped);
    emit previewSideMarginChanged();
}

void AppSettings::setPagePadTop(int v)
{
    const int clamped = qBound(0, v, 160);
    if (m_pagePadTop == clamped)
        return;
    m_pagePadTop = clamped;
    persist("preview/padTop", clamped);
    emit pagePadChanged();
}

void AppSettings::setPagePadBottom(int v)
{
    const int clamped = qBound(0, v, 200);
    if (m_pagePadBottom == clamped)
        return;
    m_pagePadBottom = clamped;
    persist("preview/padBottom", clamped);
    emit pagePadChanged();
}

void AppSettings::setAutoSaveSeconds(int v)
{
    v = qBound(0, v, 120);
    if (m_autoSaveSeconds == v)
        return;
    m_autoSaveSeconds = v;
    persist("behavior/autoSaveSeconds", v);
    emit autoSaveSecondsChanged();
}

void AppSettings::setRecentLimit(int v)
{
    v = qBound(5, v, 200);
    if (m_recentLimit == v)
        return;
    m_recentLimit = v;
    persist("behavior/recentLimit", v);
    emit recentLimitChanged();
}

void AppSettings::setSidebarVisible(bool v)
{
    if (m_sidebarVisible == v)
        return;
    m_sidebarVisible = v;
    persist("ui/sidebarVisible", v);
    emit sidebarVisibleChanged();
}

void AppSettings::setSidebarWidth(int v)
{
    v = qBound(210, v, 640);
    if (m_sidebarWidth == v)
        return;
    m_sidebarWidth = v;
    persist("ui/sidebarWidth", v);
    emit sidebarWidthChanged();
}

void AppSettings::setViewMode(int v)
{
    v = qBound(0, v, 2);
    if (m_viewMode == v)
        return;
    m_viewMode = v;
    persist("ui/viewMode", v);
    emit viewModeChanged();
}

void AppSettings::setSplitRatio(qreal v)
{
    v = qBound(0.2, v, 0.8);
    if (qFuzzyCompare(m_splitRatio, v))
        return;
    m_splitRatio = v;
    persist("ui/splitRatio", v);
    emit splitRatioChanged();
}

void AppSettings::setWorkspaceRestoreLast(bool v)
{
    if (m_workspaceRestoreLast == v)
        return;
    m_workspaceRestoreLast = v;
    persist("workspace/restoreLast", v);
    emit workspaceRestoreLastChanged();
}

void AppSettings::setWorkspaceMaxNodes(int v)
{
    v = qBound(1000, v, 2000000);
    if (m_workspaceMaxNodes == v)
        return;
    m_workspaceMaxNodes = v;
    persist("workspace/maxNodes", v);
    emit workspaceMaxNodesChanged();
}

void AppSettings::setWorkspaceMaxDepth(int v)
{
    v = qBound(4, v, 256);
    if (m_workspaceMaxDepth == v)
        return;
    m_workspaceMaxDepth = v;
    persist("workspace/maxDepth", v);
    emit workspaceMaxDepthChanged();
}

void AppSettings::setWorkspaceExcludes(const QStringList &v)
{
    if (m_workspaceExcludes == v)
        return;
    m_workspaceExcludes = v;
    persist("workspace/excludes", v);
    emit workspaceExcludesChanged();
}

void AppSettings::setWorkspaceLastRoot(const QString &v)
{
    if (m_workspaceLastRoot == v)
        return;
    m_workspaceLastRoot = v;
    persist("workspace/lastRoot", v);
}

void AppSettings::setWorkspaceRecentJson(const QString &v)
{
    if (m_workspaceRecentJson == v)
        return;
    m_workspaceRecentJson = v;
    persist("workspace/recent", v);
}

void AppSettings::setWindowWidth(int v)
{
    if (m_windowWidth == v)
        return;
    m_windowWidth = v;
    persist("window/width", v);
    emit windowGeometryChanged();
}

void AppSettings::setWindowHeight(int v)
{
    if (m_windowHeight == v)
        return;
    m_windowHeight = v;
    persist("window/height", v);
    emit windowGeometryChanged();
}

void AppSettings::setWindowX(int v)
{
    if (m_windowX == v)
        return;
    m_windowX = v;
    persist("window/x", v);
    emit windowGeometryChanged();
}

void AppSettings::setWindowY(int v)
{
    if (m_windowY == v)
        return;
    m_windowY = v;
    persist("window/y", v);
    emit windowGeometryChanged();
}

void AppSettings::setWindowMaximized(bool v)
{
    if (m_windowMaximized == v)
        return;
    m_windowMaximized = v;
    persist("window/maximized", v);
    emit windowGeometryChanged();
}

void AppSettings::setReadingMode(bool v)
{
    // 桌面墨水屏：阅读模式是"半透明卡片 + 置顶窗口"，在 e-ink 上会整屏刷新，所以不许进。
    // 移动端（墨水屏平板）不一样：那边阅读模式只是"收掉工具栏 / 标签条"的精简 UI，
    // 卡片本来就不透明，照常允许（用户 2026-12-10 明确要求）。
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    if (v && m_einkMode)
        return;
#endif
    if (m_readingMode == v)
        return;
    // 会话状态，不写盘：见头文件里的说明。
    m_readingMode = v;
    emit readingModeChanged();
}

void AppSettings::setBgOpacity(int v)
{
    // 墨水屏不允许把整个窗口做成半透明（移动端不透明由 Tokens 强制，不在这里改值）。
    if (m_einkMode)
        v = 100;
    v = qBound(20, v, 100);
    if (m_bgOpacity == v)
        return;
    m_bgOpacity = v;
    persist("ui/bgOpacity", v);
    emit bgOpacityChanged();
}

void AppSettings::setLanguage(const QString &v)
{
    const QString lang = normalizeLanguage(v);
    if (m_language == lang) {
        // 即使与当前自动识别结果相同，用户手动选择也要落盘，后续不再跟随系统。
        if (!m_settings.contains(QStringLiteral("ui/language")))
            persist("ui/language", lang);
        return;
    }
    m_language = lang;
    persist("ui/language", lang);
    emit languageChanged();
}

void AppSettings::setEinkMode(bool v)
{
    if (m_einkMode == v)
        return;
    const bool wasDark = effectiveDark();
    m_einkMode = v;
    persist("ui/einkMode", v);

    if (v) {
        // 1) 进入墨水屏时退出阅读模式（桌面端卡片是半透明的，不适配墨水屏刷新）。
        if (m_readingMode) {
            m_readingMode = false;
            emit readingModeChanged();
        }
        // 2) 整个界面的透明度必须回到不透明。
        if (m_bgOpacity != 100) {
            m_bgOpacity = 100;
            persist("ui/bgOpacity", 100);
            emit bgOpacityChanged();
        }
        // 3) 背景只留纯色 / 静态图片：动图按图片处理，粒子 / 旧视频退回无背景。
        if (m_bgKind == QLatin1String("gif")) {
            m_bgKind = m_bgSource.isEmpty() ? QString() : QStringLiteral("image");
            persist("ui/bgKind", m_bgKind);
            emit bgKindChanged();
        } else if (m_bgKind == QLatin1String("particles")
                   || m_bgKind == QLatin1String("video")) {
            m_bgKind.clear();
            persist("ui/bgKind", m_bgKind);
            if (!m_bgSource.isEmpty()) {
                m_bgSource.clear();
                persist("ui/bgSource", m_bgSource);
                emit bgSourceChanged();
            }
            emit bgKindChanged();
        }
    }

    // 预览里的 GIF / 动态 WebP 只显示首帧；关掉墨水屏后自动恢复播放。
    PreviewImageCache::global()->setAnimationsEnabled(!v);

    emit einkModeChanged();
    if (wasDark != effectiveDark())
        emit effectiveDarkChanged();
}

void AppSettings::saveWindowGeometry(int x, int y, int w, int h)
{
    m_settings.beginGroup(QStringLiteral("window"));
    m_settings.setValue(QStringLiteral("x"), x);
    m_settings.setValue(QStringLiteral("y"), y);
    m_settings.setValue(QStringLiteral("width"), w);
    m_settings.setValue(QStringLiteral("height"), h);
    // 能写下普通几何，说明窗口此刻确实不是最大化；标志要跟着一起复位，
    // 否则下次启动会先还原成普通尺寸又被旧标志顶回最大化。
    m_settings.setValue(QStringLiteral("maximized"), false);
    m_settings.endGroup();
    // 关窗路径是最后一步，这里必须立刻落盘：窗口都关了，定时器不会再跑。
    m_settings.sync();
    m_windowX = x;
    m_windowY = y;
    m_windowWidth = w;
    m_windowHeight = h;
    m_windowMaximized = false;
    emit windowGeometryChanged();
}

QStringList AppSettings::recentFiles() const
{
    return m_settings.value(QStringLiteral("recent/files")).toStringList();
}

void AppSettings::setRecentFiles(const QStringList &paths)
{
    m_settings.setValue(QStringLiteral("recent/files"), paths);
    m_syncTimer.start();
}

} // namespace LiteMark
