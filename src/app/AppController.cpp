#include "AppController.h"

#include "AppSettings.h"
#include "FileAssociation.h"
#include "I18n.h"
#include "core/DocumentModel.h"
#include "core/FileUtils.h"
#include "core/MarkdownTreeModel.h"
#include "core/WorkspaceStore.h"

#include <QClipboard>
#include <QCryptographicHash>
#include <QDateTime>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSaveFile>
#include <QScreen>
#include <QStandardPaths>
#include <QThread>
#include <QWindow>
#include <QImage>
#include <QKeyEvent>
#include <QTimer>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#endif

#ifdef Q_OS_ANDROID
#  include <QJniObject>
#  include <QtCore/qcoreapplication_platform.h>
#  include <QtCore/qnativeinterface.h>
#endif

namespace LiteMark {

namespace {

// 外部链接仅允许 http / https / mailto：阻止 file://、smb://（UNC 触发 NTLM 认证）、
// javascript:、intent:、market: 以及自定义协议唤起本机程序/参数注入。
bool isAllowedExternalHttpMail(const QUrl &url)
{
    if (!url.isValid() || url.isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https"))
        return !url.host().isEmpty();
    if (scheme == QLatin1String("mailto"))
        return !url.path().isEmpty() || !url.query().isEmpty();
    return false;
}

bool isNetworkUncPath(const QUrl &url, const QString &localPath)
{
    if (localPath.startsWith(QStringLiteral("\\\\")) || localPath.startsWith(QStringLiteral("//")))
        return true;
    const QString host = url.host();
    return !host.isEmpty() && host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) != 0;
}

bool isExecutableOrScriptSuffix(const QString &suffix)
{
    static const QStringList bad = {
        QStringLiteral("exe"), QStringLiteral("dll"), QStringLiteral("com"),
        QStringLiteral("bat"), QStringLiteral("cmd"), QStringLiteral("msi"),
        QStringLiteral("scr"), QStringLiteral("pif"), QStringLiteral("cpl"),
        QStringLiteral("msc"), QStringLiteral("ps1"), QStringLiteral("psm1"),
        QStringLiteral("ps1xml"), QStringLiteral("vbs"), QStringLiteral("vbe"),
        QStringLiteral("js"), QStringLiteral("jse"), QStringLiteral("wsf"),
        QStringLiteral("wsc"), QStringLiteral("hta"), QStringLiteral("lnk"),
        QStringLiteral("url"), QStringLiteral("jar"), QStringLiteral("reg"),
        QStringLiteral("sh"), QStringLiteral("command"), QStringLiteral("app"),
        QStringLiteral("apk"), QStringLiteral("appimage")
    };
    return bad.contains(suffix.toLower());
}

// 两个已定位到开头并打开的只读流内容是否完全一致（用于 SAF 重复导入时不重写本地副本，
// 避免 mtime 变化触发“文件已被外部修改”提示，或在打开脏文档时覆盖掉未保存编辑）。
bool streamsEqual(QFile &a, QFile &b)
{
    forever {
        const QByteArray ca = a.read(65536);
        const QByteArray cb = b.read(65536);
        if (ca != cb || a.error() != QFileDevice::NoError || b.error() != QFileDevice::NoError)
            return false;
        if (ca.isEmpty())
            return a.atEnd() && b.atEnd();
    }
}

#ifdef Q_OS_ANDROID
QJniObject androidContextObject()
{
    return QNativeInterface::QAndroidApplication::context();
}
#endif

} // namespace

AppController *AppController::s_instance = nullptr;

void AppController::setPageKeyInterceptEnabled(bool on)
{
    const bool prev = m_pageKeyInterceptEnabled.exchange(on, std::memory_order_relaxed);
    if (prev != on)
        emit pageKeyInterceptEnabledChanged();
}

AppController::AppController(QObject *parent)
    : QObject(parent)
{
    s_instance = this;
    connect(DocumentModel::instance(), &DocumentModel::openFailed, this,
            [this](const QString &path, const QString &reason) {
                emit errorOccurred(I18n::translate(QStringLiteral("无法打开 %1：%2")).arg(path, reason));
            });

    // 展开 / 折叠 / 切当前文件后 500ms 防抖写快照；退出时同步补一次。
    m_snapshotTimer = new QTimer(this);
    m_snapshotTimer->setSingleShot(true);
    m_snapshotTimer->setInterval(500);
    connect(m_snapshotTimer, &QTimer::timeout, this,
            &AppController::saveCurrentWorkspaceSnapshot);
    connect(MarkdownTreeModel::instance(), &MarkdownTreeModel::expandedChanged, this,
            &AppController::scheduleSnapshot);
    connect(DocumentModel::instance(), &DocumentModel::currentIndexChanged, this,
            &AppController::scheduleSnapshot);
    connect(qApp, &QCoreApplication::aboutToQuit, this,
            &AppController::saveCurrentWorkspaceSnapshot);

    MarkdownTreeModel *tree = MarkdownTreeModel::instance();
    connect(tree, &MarkdownTreeModel::scanProgress, this,
            [this](qint64 generation, int scanned, const QString &path) {
                emit loadProgress(generation, scanned, path);
            });

    // 逻辑屏幕尺寸：初始取一次，之后主屏几何 / 朝向变化（旋转、强制横屏）时刷新。
    // 延时再补一次：Android 上 Qt 的 geometryChanged 可能早于 Java 的 WindowMetrics
    // 更新完（旋转动画期间），120ms 后再读一遍才稳。
    refreshLogicalScreenSize();
    auto refreshSoon = [this] {
        refreshLogicalScreenSize();
        QTimer::singleShot(120, this, &AppController::refreshLogicalScreenSize);
    };
    if (QScreen *scr = QGuiApplication::primaryScreen()) {
        connect(scr, &QScreen::geometryChanged, this, refreshSoon);
        connect(scr, &QScreen::orientationChanged, this, refreshSoon);
    }
    connect(qGuiApp, &QGuiApplication::primaryScreenChanged, this,
            [this, refreshSoon](QScreen *scr) {
                if (scr) {
                    connect(scr, &QScreen::geometryChanged, this, refreshSoon);
                    connect(scr, &QScreen::orientationChanged, this, refreshSoon);
                }
                refreshSoon();
            });
}

AppController::~AppController()
{
    if (s_instance == this)
        s_instance = nullptr;
}

void AppController::beginBusy(const QString &message)
{
    ++m_busyJobs;
    if (m_busyJobs == 1) {
        m_busyMessage = message;
        emit busyChanged();
    }
}

void AppController::endBusy()
{
    if (m_busyJobs <= 0)
        return;
    --m_busyJobs;
    if (m_busyJobs == 0) {
        m_busyMessage.clear();
        emit busyChanged();
    }
}

void AppController::openPath(const QString &path)
{
    if (path.isEmpty())
        return;
    const QFileInfo info(path);
    // 小文件直接同步打开，不亮遮罩。
    // 原来不管多大都先 beginBusy + 等 40ms 再干活：打开一个几十 KB 的文件也会
    // 闪一层全窗遮罩（约 40~80ms），看起来就是"UI 闪一下"。
    if (info.isFile() && info.size() < 512 * 1024) {
        openPathNow(path);
        return;
    }
    // 一次点击拖进多个文件会排成多个 job，计数器保证最后一个结束才撤遮罩。
    // 大文件读进来要几秒，消息里带上体量，用户才知道慢在哪一步。
    const qint64 bytes = info.size();
    beginBusy(bytes >= 1024 * 1024
                      ? I18n::translate(QStringLiteral("正在打开大文件（%1 MB）…"))
                                .arg(QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 1))
                      : I18n::translate(QStringLiteral("正在打开…")));
    // 等一帧再干活：遮罩要先被画出来。0ms 会抢在下一帧之前，遮罩等于没显示。
    QTimer::singleShot(40, this, [this, path] {
        openPathNow(path);
        endBusy();
    });
}

void AppController::openPathNow(const QString &path)
{
    const QFileInfo fi(path);
    if (fi.isDir()) {
        openFolderNow(path);
        return;
    }
    if (!fi.exists()) {
        emit errorOccurred(I18n::translate(QStringLiteral("文件不存在：%1")).arg(path));
        return;
    }
    if (m_folderMode) {
        m_folderMode = false;
        emit folderModeChanged();
    }
    DocumentModel::instance()->openPath(fi.absoluteFilePath());
}

bool AppController::mobile() const
{
    // 自检逃生口：桌面无头环境也能把 QML 切到手机窄屏布局出图，
    // 否则 Qt.platform.os 永远是 windows，抽屉 / 安全区都没法验。
    static const bool forced = qEnvironmentVariableIsSet("LITEMARK_FORCE_MOBILE")
            && qEnvironmentVariableIntValue("LITEMARK_FORCE_MOBILE") != 0;
    if (forced)
        return true;
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return true;
#else
    return false;
#endif
}

void AppController::refreshLogicalScreenSize()
{
    int w = 0;
    int h = 0;
#ifdef Q_OS_ANDROID
    // 安卓：从 Java 侧按 density 折成 dp。Qt 的 QScreen::geometry 在启动时给物理像素、
    // 旋转后又被 QHighDpiScaling 除成逻辑值，前后口径不一致；Java 的
    // WindowMetrics/DisplayMetrics ÷ density 在旋转、强制横屏下始终是逻辑尺寸。
    {
        QJniObject ctx = QNativeInterface::QAndroidApplication::context();
        if (ctx.isValid()) {
            QJniObject s = QJniObject::callStaticObjectMethod(
                    "app/litemark/LiteMark/LiteMarkActivity", "logicalScreenSizeDp",
                    "(Landroid/content/Context;)Ljava/lang/String;",
                    ctx.object<jobject>());
            const QString str = s.isValid() ? s.toString() : QString();
            const QStringList parts = str.split(QLatin1Char(','));
            if (parts.size() == 2) {
                w = parts.at(0).toInt();
                h = parts.at(1).toInt();
            }
        }
    }
    // Java 侧无 Activity 窗口或窗口尺寸尚未就绪时退回 QScreen，别留下 0×0 宽度。
    if (w <= 0 || h <= 0) {
        if (QScreen *scr = QGuiApplication::primaryScreen()) {
            const QSize sz = scr->geometry().size();
            w = sz.width();
            h = sz.height();
        }
    }
    if (w <= 0 || h <= 0)
        return;
#else
    if (QScreen *scr = QGuiApplication::primaryScreen()) {
        // Qt 6 的 QScreen::geometry() 已经是设备无关像素（逻辑尺寸）。
        const QSize sz = scr->geometry().size();
        w = sz.width();
        h = sz.height();
    }
    if (w <= 0 || h <= 0)
        return;
#endif
    if (w == m_logicalScreenW && h == m_logicalScreenH)
        return;
    m_logicalScreenW = w;
    m_logicalScreenH = h;
    emit screenSizeChanged();
}

void AppController::hideSoftKeyboard()
{
    if (QGuiApplication::inputMethod())
        QGuiApplication::inputMethod()->hide();
#ifdef Q_OS_ANDROID
    QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (ctx.isValid()) {
        QJniObject::callStaticMethod<void>(
                "app/litemark/LiteMark/LiteMarkActivity", "hideIme",
                "(Landroid/content/Context;)V", ctx.object<jobject>());
    }
#endif
}

void AppController::showSoftKeyboard()
{
    if (QGuiApplication::inputMethod())
        QGuiApplication::inputMethod()->show();
#ifdef Q_OS_ANDROID
    QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (ctx.isValid()) {
        QJniObject::callStaticMethod<void>(
                "app/litemark/LiteMark/LiteMarkActivity", "showIme",
                "(Landroid/content/Context;)V", ctx.object<jobject>());
    }
#endif
}

void AppController::openUrl(const QUrl &url)
{
    if (!url.isValid())
        return;
    // Android 的 SAF / "打开方式"给的是 content://：先拷进应用内库再按真实路径打开。
    if (url.scheme().compare(QStringLiteral("content"), Qt::CaseInsensitive) == 0) {
        const QString imported = importToLibrary(url);
        if (imported.isEmpty()) {
            emit errorOccurred(I18n::translate(QStringLiteral("无法读取所选文件")));
            return;
        }
        openPath(imported);
        return;
    }
    if (url.isLocalFile()) {
        const QString path = url.toLocalFile();
        if (isNetworkUncPath(url, path)) {
            emit errorOccurred(I18n::translate(QStringLiteral("为保护安全，不打开网络共享路径文件（NTLM 风险）")));
            return;
        }
        const QFileInfo fi(path);
        if (fi.isDir())
            openFolder(fi.absoluteFilePath());
        else if (fi.exists())
            openPath(fi.absoluteFilePath());
        else
            emit errorOccurred(I18n::translate(QStringLiteral("文件不存在：%1")).arg(path));
        return;
    }
    openExternal(url);
}

void AppController::openLink(const QUrl &url)
{
    if (!url.isValid())
        return;
    // 页内锚点（#标题）暂不跳转，避免交给浏览器打开。
    // 锚点有三种到达形式：QUrl("#foo")（scheme/path 都为空）、
    // QUrl("about:blank#foo")（path 是 "blank"），以及相对链接解析后的
    // file:///…/a.md#foo（path 非空，属于真正要打开的文件，不能当成锚点）。
    const bool inPageAnchor = !url.fragment().isEmpty()
            && (url.scheme().isEmpty() || url.scheme() == QLatin1String("about"))
            && (url.path().isEmpty() || url.path() == QLatin1String("blank"));
    if (inPageAnchor)
        return;
    if (url.isLocalFile()) {
        const QString path = url.toLocalFile();
        // 先查 UNC（含 .md 链接）：file://evil-host/share/x.md 也会触发 SMB/NTLM 认证。
        if (isNetworkUncPath(url, path)) {
            emit errorOccurred(I18n::translate(QStringLiteral("为保护安全，不打开网络共享路径链接")));
            return;
        }
        const QString suffix = QFileInfo(path).suffix().toLower();
        const bool markdown = suffix == QLatin1String("md") || suffix == QLatin1String("markdown")
                || suffix == QLatin1String("mdown") || suffix == QLatin1String("mkd")
                || suffix == QLatin1String("mdwn");
        if (markdown)
            openPath(path);
        else {
            // 非 Markdown 本地文件：禁止脚本/可执行文件与快捷方式。
            if (isExecutableOrScriptSuffix(suffix)) {
                emit errorOccurred(I18n::translate(QStringLiteral("为保护安全，不直接打开该本地文件链接（%1）")).arg(suffix));
                return;
            }
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        }
        return;
    }
    openExternal(url);
}

void AppController::openExternalLaunchUrl(const QUrl &url)
{
    if (!url.isValid() || url.isEmpty())
        return;
    const QString scheme = url.scheme().toLower();
    // 只消化应用内能打开的文件 URI；http/https/mailto 等绝不从这里转发给系统。
    if (scheme != QLatin1String("content") && scheme != QLatin1String("file"))
        return;
    if (scheme == QLatin1String("file") && url.path().isEmpty())
        return;

    // Qt 的 QAndroidPlatformServices 在启动时会对初始 Intent 投递一次 ACTION_VIEW，
    // 我们 Activity.onNewIntent / main() 冷启动又会各收到一次。按 URI 在 4 秒窗口内去重，
    // 既防止重复开标签，也彻底掐灭“外部拉起 LiteMark -> 又投给外部”的循环。
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString key = url.toString(QUrl::FullyEncoded);
    for (auto it = m_recentLaunchUrls.begin(); it != m_recentLaunchUrls.end();) {
        if (now - it.value() > 4000)
            it = m_recentLaunchUrls.erase(it);
        else
            ++it;
    }
    if (m_recentLaunchUrls.contains(key))
        return;
    m_recentLaunchUrls.insert(key, now);

    // 确保在主（GUI）线程内执行导入与 openUrl。
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, [this, url] { openUrl(url); }, Qt::QueuedConnection);
        return;
    }
    openUrl(url);
}

void AppController::handleDesktopUrl(const QUrl &url)
{
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, [this, url] { openExternalLaunchUrl(url); },
                                  Qt::QueuedConnection);
        return;
    }
    openExternalLaunchUrl(url);
}

void AppController::openFileFromTree(const QString &path)
{
    if (path.isEmpty())
        return;
    // 不能转给 openPath：那会顺手把 folderMode 关掉，侧栏的目录树就没了。
    // 小文件同样不亮遮罩（理由见 openPath），否则点一下树就闪一下。
    const QFileInfo info(path);
    if (info.isFile() && info.size() < 512 * 1024) {
        DocumentModel::instance()->openPath(info.absoluteFilePath());
        return;
    }
    beginBusy(I18n::translate(QStringLiteral("正在打开…")));
    QTimer::singleShot(40, this, [this, path] {
        DocumentModel::instance()->openPath(path);
        endBusy();
    });
}

void AppController::openFolder(const QString &path)
{
    if (path.isEmpty())
        return;
    openFolderInternal(path, {});
}

void AppController::openFolderNow(const QString &path)
{
    openFolderInternal(path, {});
}

void AppController::openFolderInternal(const QString &path, const QStringList &expandedPaths,
                                       int scrollTop)
{
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isDir()) {
        emit errorOccurred(I18n::translate(QStringLiteral("目录不存在：%1")).arg(path));
        emit workspaceLoadFailed(path, I18n::translate(QStringLiteral("目录不存在")));
        return;
    }
    if (!fi.isReadable()) {
        emit errorOccurred(I18n::translate(QStringLiteral("无法读取目录：%1")).arg(path));
        emit workspaceLoadFailed(path, I18n::translate(QStringLiteral("无法读取目录")));
        return;
    }
    const QString absolute = fi.absoluteFilePath();
    m_workspaceScrollTop = qMax(0, scrollTop);
    MarkdownTreeModel *tree = MarkdownTreeModel::instance();
    // setRootPath 异步：立即返回，旧树保留到新树首层就绪再交换。
    tree->setRootPath(absolute);
    if (!expandedPaths.isEmpty())
        tree->applyExpandedPaths(expandedPaths);

    const bool changed = !m_folderMode || m_rootFolder != absolute;
    m_folderMode = true;
    m_rootFolder = absolute;
    if (changed)
        emit folderModeChanged();

    WorkspaceStore::instance()->addRecentWorkspace(absolute);
    emit workspaceRestored(absolute, false);

    // 打开工作区只恢复目录树，**不自动打开上次选中的文件**。
    // 上次选中的可能是超大文件，换工作区（尤其启动恢复）时同步加载会直接
    // 卡死界面，而用户要的往往只是"回到这个目录看看"。打开文件只走显式
    // 入口：点文件树 / 最近文件 / 打开对话框 / 命令行参数。
}

void AppController::restoreLastWorkspace()
{
    WorkspaceStore *store = WorkspaceStore::instance();
    if (!store->restoreLast())
        return;
    const QString root = store->lastRoot();
    const WorkspaceSnapshot snap = store->loadSnapshot(root);
    openFolderInternal(root, snap.expandedPaths, snap.scrollTop);
}

void AppController::openWorkspace(const QString &path)
{
    const WorkspaceSnapshot snap = WorkspaceStore::instance()->loadSnapshot(path);
    openFolderInternal(path, snap.expandedPaths, snap.scrollTop);
}

void AppController::cancelWorkspaceLoad()
{
    MarkdownTreeModel::instance()->cancelLoading();
}

bool AppController::isRootDrive(const QString &path) const
{
    return QDir(path).isRoot();
}

QString AppController::urlToLocalFile(const QUrl &url) const
{
    return url.isLocalFile() ? url.toLocalFile() : url.toString();
}

void AppController::setWorkspaceScrollTop(int value)
{
    m_workspaceScrollTop = value;
}

void AppController::scheduleSnapshot()
{
    if (!m_folderMode || m_rootFolder.isEmpty())
        return;
    if (m_snapshotTimer)
        m_snapshotTimer->start();
}

void AppController::saveCurrentWorkspaceSnapshot()
{
    if (!m_folderMode || m_rootFolder.isEmpty())
        return;
    // 冒烟跑的目录不是用户工作区，不能把真实快照覆盖掉。
    if (QCoreApplication::arguments().contains(QStringLiteral("--smoke")))
        return;
    MarkdownTreeModel *tree = MarkdownTreeModel::instance();
    if (tree->rootPath().isEmpty())
        return;
    WorkspaceSnapshot snap;
    snap.version = 1;
    snap.root = m_rootFolder;
    snap.expandedPaths = tree->expandedPaths();
    if (Document *doc = DocumentModel::instance()->currentDocument()) {
        if (!doc->filePath().isEmpty())
            snap.selectedPath = doc->filePath();
    }
    snap.scrollTop = m_workspaceScrollTop;
    snap.savedAt = QDateTime::currentMSecsSinceEpoch();
    snap.rootMtime = QFileInfo(m_rootFolder).lastModified().toMSecsSinceEpoch();
    WorkspaceStore::instance()->saveSnapshot(m_rootFolder, snap);
}

void AppController::openExternal(const QUrl &url)
{
    if (!isAllowedExternalHttpMail(url)) {
        const QString scheme = url.scheme().isEmpty() ? url.toString(QUrl::RemovePassword).left(30)
                                                      : url.scheme();
        emit errorOccurred(I18n::translate(QStringLiteral("已阻止不安全的链接协议“%1”（仅允许 http / https / mailto）"))
                                   .arg(scheme));
        return;
    }
    QDesktopServices::openUrl(url);
}

namespace {
// 操作指南 PDF 的查找顺序：先看打进资源的副本（Qt6 QML 模块资源前缀与
// Qt5 qrc 前缀不同），再看 exe 同级目录，方便测试时直接丢一份 PDF 进去。
QString userGuideSource()
{
    const QString exeDir = QCoreApplication::applicationDirPath();
    QStringList candidates;
#ifdef LITEMARK_QT_MAJOR
#  if LITEMARK_QT_MAJOR == 6
    candidates << QStringLiteral(":/qt/qml/LiteMark/resources/guide/user-guide.pdf");
#  else
    candidates << QStringLiteral(":/resources/guide/user-guide.pdf");
#  endif
#endif
    candidates << exeDir + QStringLiteral("/guide/user-guide.pdf")
               << exeDir + QStringLiteral("/user-guide.pdf")
               << exeDir + QStringLiteral("/操作指南.pdf");
    for (const QString &path : candidates) {
        if (QFileInfo::exists(path))
            return path;
    }
    return {};
}
} // namespace

bool AppController::userGuideAvailable() const
{
    return !userGuideSource().isEmpty();
}

bool AppController::openUserGuide()
{
    const QString source = userGuideSource();
    if (source.isEmpty()) {
        emit errorOccurred(I18n::translate(QStringLiteral("操作指南尚未提供")));
        return false;
    }
    QString target = source;
    if (source.startsWith(QLatin1String(":/"))) {
        // 资源在 exe 内部，系统 PDF 阅读器打不开 qrc 路径，先释放到临时文件。
        target = QDir(QDir::tempPath())
                .filePath(I18n::translate(QStringLiteral("LiteMark-操作指南.pdf")));
        QFile::remove(target);
        if (!QFile::copy(source, target)) {
            emit errorOccurred(I18n::translate(QStringLiteral("操作指南释放失败")));
            return false;
        }
    }
    return QDesktopServices::openUrl(QUrl::fromLocalFile(target));
}

void AppController::revealPath(const QString &path)
{
    if (path.isEmpty())
        return;
    const QFileInfo fi(path);
    if (!fi.exists()) {
        emit errorOccurred(I18n::translate(QStringLiteral("文件不存在：%1")).arg(path));
        return;
    }
    const QString dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    if (dir.isEmpty())
        return;
#ifdef Q_OS_WIN
    // Windows 上用 explorer /select 才能真正「在文件夹中显示」并选中文件。
    // ⚠️ 必须走 ShellExecuteW：explorer.exe 是 GUI 程序，但用 QProcess
    // 从 GUI 进程拉起时仍可能短暂创建控制台窗口。
    if (!fi.isDir()) {
        const QString args = QStringLiteral("/select,\"")
                + QDir::toNativeSeparators(fi.absoluteFilePath()) + QLatin1Char('"');
        const HINSTANCE rc = ShellExecuteW(nullptr, L"open", L"explorer.exe",
                                           reinterpret_cast<LPCWSTR>(args.utf16()), nullptr,
                                           SW_SHOWNORMAL);
        if (reinterpret_cast<qintptr>(rc) > 32)
            return;
    }
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void AppController::scrollLog(const QString &line)
{
    static const QString path = AppSettings::instance()->dataPath()
            + QStringLiteral("/scroll-debug.log");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;
    // 别让它无限长大：超过 2MB 直接重开
    if (file.size() > 2 * 1024 * 1024) {
        file.close();
        QFile::remove(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
            return;
    }
    file.write(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")).toUtf8());
    file.write("  ");
    file.write(line.toUtf8());
    file.write("\n");
}

void AppController::revealUrl(const QUrl &url)
{
    if (url.isLocalFile())
        revealPath(url.toLocalFile());
}

bool AppController::copyImage(const QUrl &url)
{
    if (!url.isLocalFile()) {
        emit errorOccurred(I18n::translate(QStringLiteral("只能复制本地图片")));
        return false;
    }
    const QImage image(url.toLocalFile());
    if (image.isNull()) {
        emit errorOccurred(I18n::translate(QStringLiteral("图片读取失败")));
        return false;
    }
    if (QClipboard *clip = QGuiApplication::clipboard()) {
        clip->setImage(image);
        return true;
    }
    return false;
}

bool AppController::saveImageAs(const QUrl &url, const QUrl &target)
{
    if (!url.isLocalFile() || !target.isLocalFile())
        return false;
    const QImage image(url.toLocalFile());
    if (image.isNull()) {
        emit errorOccurred(I18n::translate(QStringLiteral("图片读取失败")));
        return false;
    }
    const QString path = target.toLocalFile();
    QString format = QFileInfo(path).suffix().toLower();
    if (format == QLatin1String("jpg"))
        format = QStringLiteral("jpeg");
    const QByteArray fmt = format.isEmpty() ? QByteArray() : format.toLatin1();
    if (!image.save(path, fmt.isEmpty() ? nullptr : fmt.constData())) {
        emit errorOccurred(I18n::translate(QStringLiteral("保存图片失败")));
        return false;
    }
    return true;
}

bool AppController::registerMarkdownAssociation()
{
    return FileAssociation::registerMarkdown(QCoreApplication::applicationFilePath());
}

QVariantMap AppController::workArea(const QString &screenName) const
{
    QScreen *scr = nullptr;
    const auto screens = QGuiApplication::screens();
    if (!screenName.isEmpty()) {
        for (QScreen *s : screens) {
            if (s->name() == screenName) {
                scr = s;
                break;
            }
        }
    }
    if (!scr)
        scr = QGuiApplication::primaryScreen();
    QVariantMap m;
    if (scr) {
        const QRect r = scr->availableGeometry();
        m.insert(QStringLiteral("x"), r.x());
        m.insert(QStringLiteral("y"), r.y());
        m.insert(QStringLiteral("width"), r.width());
        m.insert(QStringLiteral("height"), r.height());
    }
    return m;
}

QVariantMap AppController::safeArea(QObject *window) const
{
    QVariantMap m;
    m.insert(QStringLiteral("left"), 0);
    m.insert(QStringLiteral("top"), 0);
    m.insert(QStringLiteral("right"), 0);
    m.insert(QStringLiteral("bottom"), 0);
#ifdef Q_OS_ANDROID
    // 安卓：只让底部。
    // 顶部/左右不能让：系统已经把 Qt 的 surface 摆在状态栏下面了（decor fits），
    // 而 WindowInsets / safeAreaMargins 报的仍然是**整屏**的系统栏高度 ——
    // 再让一次就多出一条状态栏高的空白（用户 2026-12-10 报的"顶部大额头"，
    // 实测窗口内容原点比屏幕顶低 40dp，QML 里 Y=0 的标记画在屏幕 40dp 处）。
    // 底部要留：手势条 / 导航条是**压在窗口上**的，不让就把最后一行盖住。
    {
        QJniObject ctx = QNativeInterface::QAndroidApplication::context();
        if (ctx.isValid()) {
            QJniObject s = QJniObject::callStaticObjectMethod(
                    "app/litemark/LiteMark/LiteMarkActivity", "safeInsetsDp",
                    "(Landroid/content/Context;)Ljava/lang/String;",
                    ctx.object<jobject>());
            const QString str = s.isValid() ? s.toString() : QString();
            const QStringList parts = str.split(QLatin1Char(','));
            if (parts.size() == 4)
                m.insert(QStringLiteral("bottom"), parts.at(3).toInt());
        }
    }
    Q_UNUSED(window);
#elif QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    auto *w = qobject_cast<QWindow *>(window);
    if (!w)
        return m;
    const QMargins g = w->safeAreaMargins();
    m.insert(QStringLiteral("left"), g.left());
    m.insert(QStringLiteral("top"), g.top());
    m.insert(QStringLiteral("right"), g.right());
    m.insert(QStringLiteral("bottom"), g.bottom());
#else
    Q_UNUSED(window);
#endif
    return m;
}

bool AppController::hasStorageAccess() const
{
#ifndef Q_OS_ANDROID
    return true;
#else
    const int sdk = QNativeInterface::QAndroidApplication::sdkVersion();
    if (sdk >= 30)
        return QJniObject::callStaticMethod<jboolean>(
                "android/os/Environment", "isExternalStorageManager", "()Z");
    if (sdk < 23)
        return true;
    // Android 6–10：看运行时 READ_EXTERNAL_STORAGE 是否已授予（写权限按系统版本声明）。
    QJniObject ctx = androidContextObject();
    if (!ctx.isValid())
        return false;
    QJniObject perm = QJniObject::fromString(
            QStringLiteral("android.permission.READ_EXTERNAL_STORAGE"));
    return ctx.callMethod<jint>("checkSelfPermission", "(Ljava/lang/String;)I",
                                perm.object<jstring>())
            == 0;   // PackageManager.PERMISSION_GRANTED
#endif
}

void AppController::requestStorageAccess()
{
#ifdef Q_OS_ANDROID
    const int sdk = QNativeInterface::QAndroidApplication::sdkVersion();
    QJniObject ctx = androidContextObject();
    if (!ctx.isValid()) {
        emit errorOccurred(I18n::translate(QStringLiteral("无法获取系统上下文，请在系统设置中手动授予存储权限")));
        return;
    }
    if (sdk < 30) {
        if (sdk >= 23) {
            const jboolean requested = QJniObject::callStaticMethod<jboolean>(
                    "app/litemark/LiteMark/LiteMarkActivity",
                    "requestLegacyStoragePermissions",
                    "(Landroid/content/Context;)Z", ctx.object<jobject>());
            if (requested)
                return;
        }
        // context() 不是 Activity（或系统低于 Android 6）时退到本应用的系统设置详情页，
        // 让用户手动开启权限，而不是只弹一句“请用应用内库”什么都不做。
        const jboolean opened = QJniObject::callStaticMethod<jboolean>(
                "app/litemark/LiteMark/LiteMarkActivity", "openAppDetailsSettings",
                "(Landroid/content/Context;)Z", ctx.object<jobject>());
        if (opened)
            emit errorOccurred(I18n::translate(QStringLiteral("已打开应用系统设置，请在“权限”中允许读取文件")));
        else
            emit errorOccurred(I18n::translate(QStringLiteral("无法打开权限设置页，请在系统设置中手动授予存储权限")));
        return;
    }
    // Android 11+：MANAGE_APP_ALL_FILES_ACCESS_PERMISSION（Java 内部处理非 Activity
    // context 的 FLAG_ACTIVITY_NEW_TASK 与 ActivityNotFoundException 回退）。
    const jboolean opened = QJniObject::callStaticMethod<jboolean>(
            "app/litemark/LiteMark/LiteMarkActivity", "openAllFilesSettings",
            "(Landroid/content/Context;)Z", ctx.object<jobject>());
    if (!opened)
        emit errorOccurred(I18n::translate(QStringLiteral("无法打开“所有文件访问”设置页，请在系统设置中手动授权")));
#endif
}

QString AppController::importToLibrary(const QUrl &url)
{
    if (!url.isValid())
        return {};
    if (url.isLocalFile())
        return QFileInfo(url.toLocalFile()).absoluteFilePath();
    if (url.scheme().compare(QStringLiteral("content"), Qt::CaseInsensitive) != 0)
        return {};

    const QString sourceUrl = QUrl(url.toString()).toString();
    const QString dir = AppSettings::instance()->dataPath() + QStringLiteral("/inbox");
    if (!QDir().mkpath(dir)) {
        emit errorOccurred(I18n::translate(QStringLiteral("无法创建应用内文档库目录：%1")).arg(dir));
        return {};
    }

#ifdef Q_OS_ANDROID
    QJniObject ctx = androidContextObject();
    if (ctx.isValid()) {
        const QJniObject uriArg = QJniObject::fromString(sourceUrl);
        // 尽量把临时读/写授权升级为持久 URI 权限（SAF 持久写回的前提）。部分第三方
        // 文件管理器不支持持久授权，会抛 SecurityException —— Java 内部已捕获，导入照常。
        QJniObject::callStaticMethod<jboolean>(
                "app/litemark/LiteMark/LiteMarkActivity", "takeUriPermission",
                "(Landroid/content/Context;Ljava/lang/String;)Z",
                ctx.object<jobject>(), uriArg.object<jstring>());
    }
#endif

    // 文件名：优先 Java 查询 OpenableColumns.DISPLAY_NAME（content:// 的路径段经常是
    // 一串 documentId 而不是真文件名），拿不到再退回 URI path 末段。
    QString name;
#ifdef Q_OS_ANDROID
    {
        QJniObject ctx = androidContextObject();
        if (ctx.isValid()) {
            const QJniObject uriArg = QJniObject::fromString(sourceUrl);
            const QJniObject jname = QJniObject::callStaticObjectMethod(
                    "app/litemark/LiteMark/LiteMarkActivity", "displayName",
                    "(Landroid/content/Context;Ljava/lang/String;)Ljava/lang/String;",
                    ctx.object<jobject>(), uriArg.object<jstring>());
            if (jname.isValid())
                name = jname.toString();
        }
    }
#endif
    name = QFileInfo(name).fileName().trimmed();
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")
            || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')))
        name = QFileInfo(fileNameFromUrl(url)).fileName();
    if (name.isEmpty()) {
        name = QStringLiteral("import-%1.md")
                       .arg(QDateTime::currentDateTime().toString(
                               QStringLiteral("yyyyMMdd-HHmmss")));
    }

    // 先反查持久映射：同一个 SAF 文件再次从“打开方式”进来，直接复用已有工作副本，
    // 绝不再产生 -1/-2 一堆副本，也保住用户此前关联的编辑上下文。
    QString path = localPathForSourceUrl(sourceUrl);
    const bool reuseExisting = !path.isEmpty() && QFileInfo(path).isFile();

    if (!reuseExisting) {
        const int dot = name.lastIndexOf(QLatin1Char('.'));
        const QString stem = (dot > 0 ? name.left(dot) : name).left(60);
        const QString suffix = dot > 0 ? name.mid(dot) : QStringLiteral(".md");
        const QString digest = QString::fromLatin1(
                QCryptographicHash::hash(sourceUrl.toUtf8(), QCryptographicHash::Sha1).toHex().left(6));
        path = dir + QLatin1Char('/') + stem + QLatin1Char('-') + digest + suffix;
        int bump = 1;
        // 已存在的同名文件若已映射给别的 URI（或未登记的旧孤儿文件），换短哈希后缀避开，
        // 绝不覆盖不属于自己的文件。
        while (QFileInfo::exists(path)) {
            const QString mappedOther = savedTargetForLocalPath(path);
            if (!mappedOther.isEmpty() && QUrl(mappedOther) == url)
                break;
            if (mappedOther.isEmpty()) {
                // 非映射表里的孤儿本地副本也可能有用户在别的标签打开编辑 —— 同样不碰。
                path = dir + QLatin1Char('/') + stem + QLatin1Char('-') + digest
                        + QLatin1Char('-') + QString::number(bump++) + suffix;
                continue;
            }
            path = dir + QLatin1Char('/') + stem + QLatin1Char('-') + digest
                    + QLatin1Char('-') + QString::number(bump++) + suffix;
        }
    }

    QFile src(url.toString());
    if (!src.open(QIODevice::ReadOnly)) {
        emit errorOccurred(I18n::translate(QStringLiteral("无法读取所选文件：%1")).arg(src.errorString()));
        return {};
    }

    // 看本地副本是否已有打开的标签页；若有未保存修改，绝不直接用源文件覆盖磁盘副本。
    Document *openDoc = nullptr;
    DocumentModel *docs = DocumentModel::instance();
    for (int i = 0; i < docs->count(); ++i) {
        Document *d = docs->documentAt(i);
        if (d && !d->filePath().isEmpty() && samePath(d->filePath(), path)) {
            openDoc = d;
            break;
        }
    }

    const QString absPath = QFileInfo(path).absoluteFilePath();
    bool contentIdentical = false;
    if (QFileInfo::exists(absPath)) {
        QFile local(absPath);
        if (local.open(QIODevice::ReadOnly)) {
            contentIdentical = streamsEqual(src, local);
            local.close();
        }
        if (!src.seek(0)) {
            src.close();
            if (!src.open(QIODevice::ReadOnly)) {
                emit errorOccurred(I18n::translate(QStringLiteral("无法重新读取所选文件")));
                return {};
            }
        }
    }

    if (!contentIdentical) {
        if (openDoc && openDoc->modified()) {
            // 已有未保存编辑：只绑定/确认映射并返回本地路径（DocumentModel::openPath 会
            // 聚焦已有标签），把外部新版本留给用户手动“重新加载”，绝不悄悄丢稿。
            setSavedTargetForLocalPath(absPath, sourceUrl);
            openDoc->setSaveTargetUri(sourceUrl);
            emit errorOccurred(I18n::translate(QStringLiteral("原文件在外部有更新；已保留当前标签页中未保存的修改")));
            return absPath;
        }

        QSaveFile dst(absPath);
        if (!dst.open(QIODevice::WriteOnly)) {
            emit errorOccurred(I18n::translate(QStringLiteral("无法写入应用内文档库：%1")).arg(dst.errorString()));
            return {};
        }
        bool ok = true;
        while (!src.atEnd()) {
            const QByteArray chunk = src.read(1 << 20);
            if (chunk.isEmpty()) {
                if (src.error() != QFileDevice::NoError)
                    ok = false;
                break;
            }
            if (dst.write(chunk) != chunk.size()) {
                ok = false;
                break;
            }
        }
        if (!ok || dst.error() != QFileDevice::NoError || !dst.commit()) {
            dst.cancelWriting();
            emit errorOccurred(I18n::translate(QStringLiteral("导入文件失败（写入未完成）")));
            return {};
        }
    }

    setSavedTargetForLocalPath(absPath, sourceUrl);
    if (openDoc) {
        // 已打开但不脏的文档：立即同步新内容并更新 m_knownMtimeMs，避免 watcher 400ms 后
        // 把我们刚刷新的副本误报成“外部程序修改了文件”。
        openDoc->setSaveTargetUri(sourceUrl);
        if (!contentIdentical)
            openDoc->reload();
    }
    return absPath;
}

void AppController::openDefaultAppsSettings()
{
    FileAssociation::openDefaultAppsSettings();
}

bool AppController::startWindowMove(QObject *window)
{
    // 移动端窗口由系统全屏托管，没有"拖动无边框窗口"这回事。
    if (mobile())
        return false;
    // 自检用：合成的 QMouseEvent 进不了系统移动循环（Windows 只认真实按键状态），
    // 强制走 QML 的手动增量路径，才能验证那条退路没坏。
    if (qEnvironmentVariableIsSet("LITEMARK_NO_SYSTEM_WINDOW"))
        return false;
    auto *w = qobject_cast<QWindow *>(window);
    if (!w)
        return false;
    return w->startSystemMove();
}

bool AppController::startWindowResize(QObject *window, int edges)
{
    if (mobile())
        return false;
    if (qEnvironmentVariableIsSet("LITEMARK_NO_SYSTEM_WINDOW"))
        return false;
    auto *w = qobject_cast<QWindow *>(window);
    if (!w)
        return false;
    // Qt::Edges 的合法组合只有"单边"和"相邻两边的角"，其余值系统不认。
    const Qt::Edges e = Qt::Edges(edges);
    const int n = int(e);
    const int ones = ((n & 1) ? 1 : 0) + ((n & 2) ? 1 : 0)
                   + ((n & 4) ? 1 : 0) + ((n & 8) ? 1 : 0);
    if (ones == 0 || ones > 2)
        return false;
    return w->startSystemResize(e);
}

bool AppController::setWindowTopMost(QObject *window, bool on)
{
    auto *w = qobject_cast<QWindow *>(window);
    if (!w || !w->handle())
        return false;
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(w->winId());
    if (!hwnd)
        return false;
    // 只改 z 序：尺寸、位置、"是否激活"都不动，免得抢焦点或触发一次布局。
    return SetWindowPos(hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#else
    Q_UNUSED(on);
    return false;
#endif
}

bool AppController::unregisterMarkdownAssociation()
{
    return FileAssociation::unregisterMarkdown();
}

bool AppController::finishInstallation(bool registerAssociation)
{
    return FileAssociation::finishInstallation(QCoreApplication::applicationDirPath(),
                                               registerAssociation);
}

// ---- 物理翻页键 ----
//
// 为什么不在 QML 里挂 Keys：QML 的键事件只从**焦点控件**往上冒泡，墨水屏平板上
// 经常没有 activeFocus（刚打开文档、刚退出菜单），整条链路就断了 —— 实测装到
// Smart X5 Ultra 上音量键 / 侧键都不翻页。装在 qApp 上的 eventFilter 不依赖焦点。
//
// 键值归一：墨水屏阅读器的侧键在不同厂商固件里映射不一样，能见到的几类一起收：
//   PageUp / PageDown     纯阅读器最常见（Boox、汉王多为此）
//   VolumeUp / VolumeDown 掌阅系与"音量键翻页"开关打开时的常见映射
//   MediaPrevious / MediaNext  少数把侧键注册成媒体键的固件
// 方向按"物理上/下键 = 上一页/下一页"，和音量键的习惯一致（上 = 上翻）。
void AppController::installPageKeyFilter()
{
    if (m_pageKeyFilter)
        return;
    qApp->installEventFilter(this);
    m_pageKeyFilter = true;
}

bool AppController::eventFilter(QObject *watched, QEvent *event)
{
    if (!m_pageKeyFilter)
        return QObject::eventFilter(watched, event);
    if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease)
        return QObject::eventFilter(watched, event);

    auto *ke = static_cast<QKeyEvent *>(event);
    int dir = 0;
    switch (ke->key()) {
    case Qt::Key_PageDown:
    case Qt::Key_VolumeDown:
    case Qt::Key_MediaNext:
        dir = 1;
        break;
    case Qt::Key_PageUp:
    case Qt::Key_VolumeUp:
    case Qt::Key_MediaPrevious:
        dir = -1;
        break;
    default:
        return QObject::eventFilter(watched, event);
    }
    // 只有处于可翻页状态（移动端 + 有编辑器 + 无弹窗 + 未弹输入法）才拦截按键；
    // 否则按键交回原处理链（例如输入法可见时 PageUp/Down 供编辑器翻页）。
    if (!pageKeyInterceptEnabled())
        return QObject::eventFilter(watched, event);
    // 按下只发一次，长按靠系统重复（isAutoRepeat）—— 连续翻页是好事；
    // 松开吞掉，免得某些平台把 KeyRelease 再走一遍默认处理。
    if (event->type() == QEvent::KeyPress)
        emit pageKeyRequested(dir);
    return true;
}

#if defined(Q_OS_ANDROID)
// Java 侧 LiteMarkActivity.dispatchKeyEvent 在 ACTION_DOWN 时询问是否拦截。
// 这条路径是必须的 —— Qt 的 Android 集成不把 VOLUME_UP/DOWN 转成 QKeyEvent，
// 上面那个 eventFilter 在真机上根本收不到音量键（按下去只会调音量）。
// 编译默认可能是 -fvisibility=hidden，JNI 的 dlsym 找不到符号就抛
// UnsatisfiedLinkError（翻页键失效），所以显式导出一次。
// 返回 true 才吞键（Java 记录本次 ACTION_DOWN 已拦截，对应 ACTION_UP 也一起吞）；
// 返回 false 时 Java 放行给系统/Activity，非翻页状态下音量键照常调音量。
extern "C" Q_DECL_EXPORT JNIEXPORT jboolean JNICALL
Java_app_litemark_LiteMark_LiteMarkActivity_nativePageKey(JNIEnv *, jclass, jint dir)
{
    AppController *c = AppController::instance();
    if (!c || !c->pageKeyInterceptEnabled())
        return JNI_FALSE;
    // Java UI 线程与 Qt 事件循环线程不一定相同：投回 AppController 所在线程执行；
    // 执行时若开关刚关闭（如弹窗刚打开）则不翻页。
    QMetaObject::invokeMethod(c, [c, dir] {
        if (c->pageKeyInterceptEnabled())
            emit c->pageKeyRequested(int(dir));
    }, Qt::QueuedConnection);
    return JNI_TRUE;
}

// LiteMarkActivity.onNewIntent 回调：热启动的 ACTION_VIEW / ACTION_EDIT data URI。
extern "C" Q_DECL_EXPORT JNIEXPORT void JNICALL
Java_app_litemark_LiteMark_LiteMarkActivity_nativeOpenUri(JNIEnv *env, jclass, jstring uriString)
{
    AppController *c = AppController::instance();
    if (!c || !env || !uriString)
        return;
    const char *utf = env->GetStringUTFChars(uriString, nullptr);
    const QString uri = utf ? QString::fromUtf8(utf) : QString();
    if (utf)
        env->ReleaseStringUTFChars(uriString, utf);
    if (uri.isEmpty())
        return;
    QMetaObject::invokeMethod(c, [c, uri] { c->openExternalLaunchUrl(QUrl(uri)); },
                              Qt::QueuedConnection);
}

extern "C" Q_DECL_EXPORT JNIEXPORT void JNICALL
Java_app_litemark_LiteMark_LiteMarkActivity_nativeScreenSizeChanged(JNIEnv *, jclass)
{
    AppController *c = AppController::instance();
    if (!c)
        return;
    QMetaObject::invokeMethod(c, [c] { c->refreshLogicalScreenSize(); }, Qt::QueuedConnection);
}
#endif

} // namespace LiteMark
