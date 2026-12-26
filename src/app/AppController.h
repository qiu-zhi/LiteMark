#pragma once

#include <atomic>

#include <QHash>
#include <QObject>
#include <QUrl>
#include <QVariantMap>
#include <qqmlintegration.h>

class QTimer;

namespace LiteMark {

// QML 侧的统一入口：区分“打开文件夹（保留目录树）”和
// “打开单个文件（隐藏目录树，侧栏切到历史）”。
class AppController : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool folderMode READ folderMode NOTIFY folderModeChanged)
    Q_PROPERTY(QString rootFolder READ rootFolder NOTIFY folderModeChanged)
    // 打开文件 / 扫描目录期间为 true（可能是多个请求叠加）：QML 据此显示窗口级遮罩。
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString busyMessage READ busyMessage NOTIFY busyChanged)
    // 是否已随程序提供操作指南 PDF：没有时「帮助 → 操作指南」灰显。
    Q_PROPERTY(bool userGuideAvailable READ userGuideAvailable CONSTANT)
    // 移动端布局分支用：Android / iOS 上侧栏走抽屉、窗口壳要收起。
    Q_PROPERTY(bool mobile READ mobile CONSTANT)
    // 逻辑屏幕尺寸（dp / 设备无关像素）：Android 上从 Java DisplayMetrics/WindowMetrics
    // 除以 density 得到（旋转、强制横屏都一致），桌面取 QScreen 的逻辑几何。
    // 移动端窗口宽高绑定到这两个值 —— 别在 QML 里拿 Screen.width / devicePixelRatio：
    // Android 启动时 Screen.width 是物理像素、旋转后又被 Qt 按 density 除成逻辑值，
    // 再除一次 dpr 就只剩四分之一屏（窗口缩在左上角、输入法跑到右侧）。
    Q_PROPERTY(int logicalScreenW READ logicalScreenW NOTIFY screenSizeChanged)
    Q_PROPERTY(int logicalScreenH READ logicalScreenH NOTIFY screenSizeChanged)
    // 是否允许把物理侧键 / 音量键拦截为翻页：由 QML 按“移动端 + 有编辑器 + 无弹窗 +
    // 无输入法”统一绑定。Java UI 线程跨线程读取（std::atomic），C++ eventFilter 也遵守同一开关。
    Q_PROPERTY(bool pageKeyInterceptEnabled READ pageKeyInterceptEnabled
               WRITE setPageKeyInterceptEnabled NOTIFY pageKeyInterceptEnabledChanged)

public:
    explicit AppController(QObject *parent = nullptr);
    ~AppController() override;
    // 当前实例（QML 单例，进程内只有一个）。Android 侧的 Java 活动类要靠它把
    // 音量键 / 翻页键转成 pageKeyRequested —— 那条路只拿得到 C++ 的静态入口。
    static AppController *instance() { return s_instance; }

    bool mobile() const;
    bool folderMode() const { return m_folderMode; }
    QString rootFolder() const { return m_rootFolder; }
    bool busy() const { return m_busyJobs > 0; }
    QString busyMessage() const { return m_busyMessage; }
    bool userGuideAvailable() const;
    int logicalScreenW() const { return m_logicalScreenW; }
    int logicalScreenH() const { return m_logicalScreenH; }
    bool pageKeyInterceptEnabled() const
    { return m_pageKeyInterceptEnabled.load(std::memory_order_relaxed); }
    void setPageKeyInterceptEnabled(bool on);

public slots:
    // 注册给 QDesktopServices::setUrlHandler 的 content / file 协议回调
    // （Qt Android 平台层收到 ACTION_VIEW 时会走 QDesktopServices::openUrl）。
    void handleDesktopUrl(const QUrl &url);

    // 重新查询逻辑屏幕尺寸；变了才发 screenSizeChanged。
    Q_INVOKABLE void refreshLogicalScreenSize();
    // 收起软键盘（打开设置等浮层时用）。Android 上 Qt 的 showSoftwareKeyboard 是
    // postDelayed(15ms) 异步弹出的，这里除立即 hide 外还会延后补两次 hide，避免
    // 弹层打开后键盘又被延迟弹出。
    Q_INVOKABLE void hideSoftKeyboard();
    // 弹出软键盘（安卓用户轻点正文时用）：Android 系统返回键收起输入法后，
    // 内联 TextEdit 仍然持有焦点，forceActiveFocus() 不会再触发 focusIn，
    // 这里显式向 Qt 和系统各请求一次。
    Q_INVOKABLE void showSoftKeyboard();

    Q_INVOKABLE void openPath(const QString &path);
    // 供 FileDialog / DropArea 使用：QML 的 url 对象不能调用 toLocalFile()，
    // 直接以 QUrl 传入，由 C++ 侧转换。
    Q_INVOKABLE void openUrl(const QUrl &url);
    // 预览中的链接：本地 Markdown 在编辑器内打开，其余交给系统。
    Q_INVOKABLE void openLink(const QUrl &url);
    // 来自系统“打开方式”/新 Intent/URL handler 的外部文档打开入口：内部消化
    // content:// 与 file://（绝不转发给外部 ACTION_VIEW，否则形成打开循环），并对
    // 同一 URI 做短时间窗口去重（Qt 平台层与 Activity.onNewIntent 可能各投一次）。
    Q_INVOKABLE void openExternalLaunchUrl(const QUrl &url);
    Q_INVOKABLE void openFileFromTree(const QString &path);
    Q_INVOKABLE void openFolder(const QString &path);
    Q_INVOKABLE void openExternal(const QUrl &url);
    // 「帮助 → 操作指南」：打开随程序提供的操作指南 PDF（没有则返回 false 并提示）。
    Q_INVOKABLE bool openUserGuide();
    // 工作区：启动恢复、取消加载、盘符根检测、快照保存。
    Q_INVOKABLE void restoreLastWorkspace();
    Q_INVOKABLE void openWorkspace(const QString &path);
    Q_INVOKABLE void cancelWorkspaceLoad();
    Q_INVOKABLE bool isRootDrive(const QString &path) const;
    Q_INVOKABLE QString urlToLocalFile(const QUrl &url) const;
    Q_INVOKABLE void saveCurrentWorkspaceSnapshot();
    Q_INVOKABLE void setWorkspaceScrollTop(int value);
    Q_INVOKABLE int workspaceScrollTop() const { return m_workspaceScrollTop; }
    // 跨平台“在文件夹中显示”：直接用系统文件管理器打开所在目录。
    Q_INVOKABLE void revealPath(const QString &path);
    Q_INVOKABLE void revealUrl(const QUrl &url);
    // 预览里图片的右键动作：复制到剪贴板 / 另存为。
    Q_INVOKABLE bool copyImage(const QUrl &url);
    // 调试：滚动 HUD 的数值落盘（%AppData%/LiteMark/scroll-debug.log），
    // 只在 HUD 打开时被调用，平时零开销。
    Q_INVOKABLE void scrollLog(const QString &line);
    Q_INVOKABLE bool saveImageAs(const QUrl &url, const QUrl &target);
    // 把 LiteMark 注册为 Windows 上 .md 等文件的打开方式并写入文件图标
    // （QSettings 写注册表 + SHChangeNotify 刷新资源管理器；其他平台返回 false）。
    Q_INVOKABLE bool registerMarkdownAssociation();
    // 撤销注册：还原用户原来的文件图标，删掉 LiteMark 的 ProgId 与应用登记。
    // 卸载流程用。
    Q_INVOKABLE bool unregisterMarkdownAssociation();
    // 安装收尾：写安装标记、把维护工具改成 GUI 子系统、注册文件关联、
    // 通知资源管理器刷新图标。安装器只跑这一个 GUI 进程（见 main.cpp），
    // 因此不会在安装过程中闪出控制台窗口。
    Q_INVOKABLE bool finishInstallation(bool registerAssociation = true);
    Q_INVOKABLE void openDefaultAppsSettings();
    // 屏幕工作区（不含任务栏）：自绘标题栏的"最大化"要用。
    // QML 的 Screen 类型**没有** availableGeometry 属性（只有 width/height，
    // 且那是含任务栏的整屏），所以只能从 C++ 拿。
    // screenName 为空 = 主屏。
    Q_INVOKABLE QVariantMap workArea(const QString &screenName = QString()) const;
    // 安全区（状态栏 / 导航条 / 刘海）：Qt 6.9 起 QWindow::safeAreaMargins()。
    // 返回 {left, top, right, bottom}，非移动端 / 旧 Qt 一律 0。
    Q_INVOKABLE QVariantMap safeArea(QObject *window) const;
    // Android 共享存储访问：判权、跳系统授权页。
    Q_INVOKABLE bool hasStorageAccess() const;
    Q_INVOKABLE void requestStorageAccess();
    // 把 content:// 文档拷进应用内 inbox，返回真实本地路径（失败返回空串）。
    // Android 的 SAF 选择器 / "打开方式" 给的都是 content URI，而编辑内核
    // 需要真实路径（相对图片、assets、QFileSystemWatcher 都按路径工作）。
    Q_INVOKABLE QString importToLibrary(const QUrl &url);

    // 无边框窗口的移动 / 缩放：交给系统（startSystemMove / startSystemResize），
    // 让系统管贴边、多屏 DPI 与平滑动画。QML 里 `Window.startSystemMove()`
    // 的文档返回类型是 void（拿不到"系统是否接管"），所以包一层返回 bool：
    // false 表示平台不支持，QML 退回自己按增量改 x/y/w/h。
    // edges 是 Qt::Edges 的位值：Top=1 Left=2 Right=4 Bottom=8。
    Q_INVOKABLE bool startWindowMove(QObject *window);
    Q_INVOKABLE bool startWindowResize(QObject *window, int edges);
    // 阅读模式把卡片"钉"在最上层。直接改窗口的 WS_EX_TOPMOST（SetWindowPos），
    // 不动 QML 的 flags：改 flags 会重建原生窗口，界面闪一下、预览的滚动位置也可能丢。
    // 非 Windows 平台返回 false，QML 侧当作"没有置顶能力"，其余行为照旧。
    Q_INVOKABLE bool setWindowTopMost(QObject *window, bool on);

    // 物理翻页键：+1 下一页，-1 上一页。键值由 eventFilter 里统一归一
    // （PageUp/PageDown、音量键、媒体上一首/下一首都算），QML 只负责翻。
    Q_INVOKABLE void installPageKeyFilter();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void pageKeyRequested(int dir);
    void pageKeyInterceptEnabledChanged();
    void screenSizeChanged();
    void folderModeChanged();
    void busyChanged();
    void errorOccurred(const QString &message);
    void workspaceRestored(const QString &root, bool partial);
    void workspaceLoadFailed(const QString &root, const QString &reason);
    void loadProgress(qint64 generation, int scanned, const QString &currentPath);

private:
    // 读写文件、递归扫描目录都是同步做在主线程上的。入口先 beginBusy() 并回到
    // 事件循环，让遮罩画出来，然后再执行真正的（会卡住界面的）工作。
    void beginBusy(const QString &message);
    void endBusy();
    void openPathNow(const QString &path);
    void openFolderNow(const QString &path);
    void openFolderInternal(const QString &path, const QStringList &expandedPaths,
                            int scrollTop = 0);
    void scheduleSnapshot();

    bool m_folderMode = false;
    bool m_pageKeyFilter = false;
    static AppController *s_instance;
    QString m_rootFolder;
    int m_busyJobs = 0;
    QString m_busyMessage;
    int m_workspaceScrollTop = 0;
    int m_logicalScreenW = 0;
    int m_logicalScreenH = 0;
    QTimer *m_snapshotTimer = nullptr;
    std::atomic<bool> m_pageKeyInterceptEnabled{false};
    // 外部启动 URI 去重表（只在 AppController 所在 Qt 主线程访问）：URI -> 上次投递时刻 ms。
    QHash<QString, qint64> m_recentLaunchUrls;
};

} // namespace LiteMark
