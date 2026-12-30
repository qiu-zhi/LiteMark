#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QIcon>
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#  include <QtQml/qqml.h>
#  include <QQmlEngine>
#  include <QUrl>
#  include <QFileInfo>
#endif
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcessEnvironment>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSslSocket>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QVariant>
#include <QWindow>

#include <cstdio>
#include <functional>
#include <memory>
#include <utility>

#include "app/AppController.h"
#include "app/AppSettings.h"
#include "core/FileTaskRunner.h"
#include "dev/SelfTests.h"
#include "compat/Qt5QmlRegistration.h"

#ifdef Q_OS_MACOS
#  include <QFileOpenEvent>
#endif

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
#  include <dwmapi.h>
#endif

#ifndef LITEMARK_VERSION
#  define LITEMARK_VERSION "0.1.0"
#endif

namespace {

constexpr auto kServerName = "LiteMark.SingleInstance";

// 回归测试要同时跑两个互不打扰的实例（测"第二个进程唤醒第一个"），
// 不能让它们跟日常使用中的那个实例抢同一个管道。正常启动不设这个变量。
QString instanceName()
{
    const QString override = qEnvironmentVariable("LITEMARK_INSTANCE_NAME");
    return override.isEmpty() ? QString::fromLatin1(kServerName) : override;
}

#ifdef Q_OS_ANDROID
// "用 LiteMark 打开 .md" 进来的是 Activity 的 Intent，没有命令行参数。
// 通过 Java helper 校验 context 确实是 Activity 且 action 为 ACTION_VIEW / ACTION_EDIT，
// 只接受 data URI（content:// 或 file://）；没有就返回空串。
QString androidLaunchUri()
{
    if (!QNativeInterface::QAndroidApplication::isActivityContext())
        return {};
    QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (!ctx.isValid())
        return {};
    QJniObject uri = QJniObject::callStaticObjectMethod(
            "app/litemark/LiteMark/LiteMarkActivity", "currentLaunchDataUri",
            "(Landroid/content/Context;)Ljava/lang/String;",
            ctx.object<jobject>());
    return uri.isValid() ? uri.toString() : QString();
}
#endif

#ifdef Q_OS_MACOS
// macOS 的 Finder 双击 / 拖到 Dock / 右键「打开方式」不经过命令行参数，
// 而是由 LaunchServices 向已运行（或新启动）的进程投递 QFileOpenEvent。
// 应用过滤器在 QML 根对象就绪前先缓存文件路径，就绪后统一交给 openPath。
class MacFileOpenWatcher : public QObject
{
public:
    explicit MacFileOpenWatcher(QObject *parent = nullptr) : QObject(parent) {}

    void setHandler(std::function<void(const QString &)> handler)
    {
        m_handler = std::move(handler);
        const QStringList pending = m_pending;
        m_pending.clear();
        if (!m_handler)
            return;
        for (const QString &path : pending)
            m_handler(path);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::FileOpen) {
            auto *openEvent = static_cast<QFileOpenEvent *>(event);
            QString path;
            if (!openEvent->file().isEmpty())
                path = openEvent->file();
            else if (openEvent->url().isLocalFile())
                path = openEvent->url().toLocalFile();
            if (!path.isEmpty()) {
                if (m_handler)
                    m_handler(path);
                else
                    m_pending.append(path);
            }
            return true;
        }
        return QObject::eventFilter(watched, event);
    }

private:
    std::function<void(const QString &)> m_handler;
    QStringList m_pending;
};
#endif

} // namespace

#ifdef Q_OS_ANDROID
// RAII 包装 content / file 自定义 URL handler：保证 QAndroidPlatformServices 投递的
// ACTION_VIEW 由应用内部消化；析构时先注销 handler 再析构 AppController。
struct AndroidLaunchUrlHandlerGuard {
    explicit AndroidLaunchUrlHandlerGuard(QObject *receiver)
    {
        QDesktopServices::setUrlHandler(QStringLiteral("content"), receiver, "handleDesktopUrl");
        QDesktopServices::setUrlHandler(QStringLiteral("file"), receiver, "handleDesktopUrl");
    }
    ~AndroidLaunchUrlHandlerGuard()
    {
        QDesktopServices::unsetUrlHandler(QStringLiteral("content"));
        QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
    }
};
#endif

// 单实例：第二个进程只把路径转发给已运行的窗口。
class SingleInstanceServer : public QObject
{
    Q_OBJECT
public:
    explicit SingleInstanceServer(QObject *parent = nullptr)
        : QObject(parent)
    {
        connect(&m_server, &QLocalServer::newConnection, this, [this] {
            while (QLocalSocket *socket = m_server.nextPendingConnection()) {
                // 协议帧：[4 字节大端长度 N][N 字节 UTF-8 路径（\n 分隔）]。
                // 收满一帧立即处理并回 1 字节 ACK（'1'）—— 客户端等 ACK 再断开，
                // 避免 Windows 命名管道在服务端尚未读取时 CloseHandle 丢数据。
                auto buffer = std::make_shared<QByteArray>();
                auto invalid = std::make_shared<bool>(false);
                auto processFrames = std::make_shared<std::function<void()>>();
                *processFrames = [this, socket, buffer, invalid]() {
                    if (*invalid)
                        return;
                    while (buffer->size() >= 4) {
                        const auto *p = reinterpret_cast<const uchar *>(buffer->constData());
                        const quint32 len = (quint32(p[0]) << 24) | (quint32(p[1]) << 16)
                                            | (quint32(p[2]) << 8) | quint32(p[3]);
                        if (len > 32u * 1024u * 1024u) {
                            *invalid = true;
                            buffer->clear();
                            socket->abort();
                            return;
                        }
                        if (buffer->size() < qint64(4) + qint64(len))
                            break;
                        const QByteArray body = buffer->mid(4, qint64(len));
                        buffer->remove(0, 4 + int(len));
                        socket->write("1", 1);
                        socket->flush();

                        const QStringList paths =
                                QString::fromUtf8(body)
                                        .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                        // 任何一次转发都代表"用户又点了它一次"，先唤醒窗口再塞文件；
                        // 空参数帧（len=0）也代表激活窗口。
                        emit activationRequested();
                        for (const QString &p : paths) {
                            if (!p.trimmed().isEmpty())
                                emit openRequested(p);
                        }
                    }
                };
                connect(socket, &QLocalSocket::readyRead, socket, [socket, buffer, processFrames] {
                    buffer->append(socket->readAll());
                    (*processFrames)();
                });
                connect(socket, &QLocalSocket::disconnected, socket,
                        [socket, buffer, processFrames] {
                            buffer->append(socket->readAll());
                            (*processFrames)();
                            socket->deleteLater();
                        });
            }
        });
    }

    bool tryForward(const QStringList &args)
    {
        QLocalSocket socket;
        // 老进程稍忙（正在加载大文件/首帧）时命名管道 backlog 可能短暂拒连；
        // 在最多 ~2.5 秒内多次重试，避免因 300ms 超时误判“没有实例在跑”而误删活动套接字。
        QElapsedTimer total;
        total.start();
        bool connected = false;
        while (total.elapsed() < 2500) {
            socket.connectToServer(instanceName(), QIODevice::ReadWrite);
            if (socket.waitForConnected(150)) {
                connected = true;
                break;
            }
            socket.abort();
            if (socket.error() == QLocalSocket::SocketAccessError)
                break;
            QThread::msleep(80);
        }
        if (!connected)
            return false;
#ifdef Q_OS_WIN
        // 双击是资源管理器发起的，前台权限这一刻在"第二个进程"手里。老进程去
        // ShowWindow(SW_RESTORE) 只会闪任务栏按钮、窗口不会真的到前面，除非先把
        // 这个权限转授给它。管道句柄上能直接问到服务端 pid，不用额外握手。
        const auto pipe = reinterpret_cast<HANDLE>(socket.socketDescriptor());
        ULONG serverPid = 0;
        const BOOL gotPid = pipe ? GetNamedPipeServerProcessId(pipe, &serverPid) : FALSE;
        const BOOL allowed = (gotPid && serverPid) ? AllowSetForegroundWindow(serverPid) : FALSE;
        if (qEnvironmentVariableIsSet("LITEMARK_DEBUG_INSTANCE")) {
            std::fprintf(stderr,
                         "instance-forward: handle=%p serverPid=%lu gotPid=%d allowed=%d\n",
                         static_cast<void *>(pipe), static_cast<unsigned long>(serverPid),
                         gotPid ? 1 : 0, allowed ? 1 : 0);
        }
#endif
        const QByteArray payload = args.join(QLatin1Char('\n')).toUtf8();
        QByteArray frame;
        frame.reserve(4 + payload.size());
        const quint32 len = quint32(payload.size());
        frame.append(char((len >> 24) & 0xFF));
        frame.append(char((len >> 16) & 0xFF));
        frame.append(char((len >> 8) & 0xFF));
        frame.append(char(len & 0xFF));
        frame.append(payload);

        socket.write(frame);
        socket.flush();
        while (socket.bytesToWrite() > 0 && total.elapsed() < 4000)
            socket.waitForBytesWritten(200);
        if (socket.bytesToWrite() > 0) {
            socket.abort();
            return false;
        }
        // 等服务端读完一帧后的 ACK 再退出，确保命名管道里的数据已被消费。
        QElapsedTimer ackTimer;
        ackTimer.start();
        while (socket.bytesAvailable() < 1 && ackTimer.elapsed() < 2000) {
            if (!socket.waitForReadyRead(200) && socket.state() != QLocalSocket::ConnectedState)
                break;
        }
        if (socket.bytesAvailable() > 0)
            socket.readAll();
        socket.disconnectFromServer();
        return true;
    }

    void listen()
    {
        if (!m_server.isListening()) {
            // tryForward 已在 ~2.5 秒内多次尝试连接失败，这里才兜底清理残留管道文件。
            QLocalServer::removeServer(instanceName());
            if (!m_server.listen(instanceName()))
                std::fprintf(stderr, "single-instance: listen failed: %s\n",
                             qPrintable(m_server.errorString()));
        }
    }

signals:
    void openRequested(const QString &path);
    // 转发过来的请求一律伴随一次"把窗口拿到前面"，与是否带文件路径无关。
    void activationRequested();

private:
    QLocalServer m_server;
};

int main(int argc, char *argv[])
{
    const qint64 gProcessStartMs = QDateTime::currentMSecsSinceEpoch();
    QGuiApplication app(argc, argv);
#ifdef Q_OS_MACOS
    MacFileOpenWatcher macFileOpenWatcher;
    app.installEventFilter(&macFileOpenWatcher);
#endif
#ifndef Q_OS_ANDROID
    // Qt 5.15 在 Windows 上默认不给 QQuickWindow 申请 alpha 通道：QML 里把根窗口色设成
    // 半透明也没用，DWM 仍按不透明窗口合成（纯色模式下「背景透明度」就只改得了面板、
    // 透不出桌面）。必须在创建任何 QQuickWindow 之前打开默认 alpha buffer。
    QQuickWindow::setDefaultAlphaBuffer(true);
#endif

    // QML 运行期错误默认走 OutputDebugString（GUI 子系统 + 重定向 stderr 时看不见），
    // 统一转一份到 stderr，探针/自检才有得查。
    qInstallMessageHandler([](QtMsgType, const QMessageLogContext &, const QString &msg) {
        std::fprintf(stderr, "%s\n", msg.toLocal8Bit().constData());
    });
    QCoreApplication::setOrganizationName(QStringLiteral("LiteMark"));
    QCoreApplication::setApplicationName(QStringLiteral("LiteMark"));
    QCoreApplication::setApplicationVersion(QString::fromLatin1(LITEMARK_VERSION));
    // 上次导出被强杀（崩溃 / 任务管理器结束进程）留下的临时目录：
    // 只清超过 24 小时的，避免误删另一个正在导出的实例的目录。
    // （延后到测试隔离块之后执行，避免自检触及真实环境前先做任何清理。）
    QQuickStyle::setStyle(QStringLiteral("Basic"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    app.setWindowIcon(QIcon(QStringLiteral(":/qt/qml/LiteMark/qml/icons/app_icon.png")));
#else
    app.setWindowIcon(QIcon(QStringLiteral(":/qml/icons/app_icon.png")));
#endif

    QStringList paths;
    bool smoke = false;
    bool selfTest = false;
    bool taskSelfTest = false;
    bool pdfChunkSelfTest = false;
    bool registerAssoc = false;
    bool unregisterAssoc = false;
    bool postInstall = false;
    bool postInstallAssoc = true;
    bool lineProbe = false;
    bool dualProbe = false;
    QString smokeOut;
    QString dualBenchPath;
    bool raceTest = false;
    QString editTestPath;
    QString reproPath;
    QString perfPath;
    QString pdfExportJob;
    QString docxExportJob;
    QString pdfBenchPath;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString a = args.at(i);
        if (a == QLatin1String("--smoke")) {
            smoke = true;
        } else if (a == QLatin1String("--selftest")) {
            selfTest = true;
        } else if (a == QLatin1String("--task-selftest")) {
            taskSelfTest = true;
        } else if (a == QLatin1String("--pdf-chunk-selftest")) {
            pdfChunkSelfTest = true;
        } else if (a == QLatin1String("--register-association")) {
            registerAssoc = true;
        } else if (a == QLatin1String("--unregister-association")) {
            unregisterAssoc = true;
        } else if (a == QLatin1String("--post-install")) {
            postInstall = true;
            if (i + 1 < args.size()
                && (args.at(i + 1) == QLatin1String("0") || args.at(i + 1) == QLatin1String("1"))) {
                postInstallAssoc = args.at(++i) == QLatin1String("1");
            }
        } else if (a == QLatin1String("--smoke-out") && i + 1 < args.size()) {
            smokeOut = args.at(++i);
        } else if (a == QLatin1String("--dual-bench") && i + 1 < args.size()) {
            dualBenchPath = args.at(++i);
        } else if (a == QLatin1String("--race-test")) {
            raceTest = true;
        } else if (a == QLatin1String("--edit-selftest") && i + 1 < args.size()) {
            editTestPath = args.at(++i);
        } else if (a == QLatin1String("--edit-repro") && i + 1 < args.size()) {
            reproPath = args.at(++i);
        } else if (a == QLatin1String("--perf-load") && i + 1 < args.size()) {
            perfPath = args.at(++i);
        } else if (a == QLatin1String("--line-probe")) {
            lineProbe = true;
        } else if (a == QLatin1String("--dual-probe")) {
            dualProbe = true;
        } else if (a == QLatin1String("--pdf-export") && i + 1 < args.size()) {
            pdfExportJob = args.at(++i);
        } else if (a == QLatin1String("--docx-export") && i + 1 < args.size()) {
            docxExportJob = args.at(++i);
        } else if (a == QLatin1String("--pdf-bench") && i + 1 < args.size()) {
            pdfBenchPath = args.at(++i);
        } else if (!a.startsWith(QLatin1Char('-'))) {
            paths.append(a);
        }
    }

    // 隐藏模式：主进程用 QProcess 把自己再启动一份来做 PDF 导出。
    // 必须赶在单实例 / QML 引擎之前返回 —— 子进程只干活，不建窗口、不抢实例。
    if (!pdfExportJob.isEmpty())
        return LiteMark::runPdfExportJob(pdfExportJob);
    if (!docxExportJob.isEmpty())
        return LiteMark::runDocxExportJob(docxExportJob);

    if (registerAssoc && !selfTest && !smoke) {
        LiteMark::AppController controller;
        const bool ok = controller.registerMarkdownAssociation();
        std::fprintf(stderr, "association: %s\n", ok ? "ok" : "failed");
        return ok ? 0 : 1;
    }

    if (unregisterAssoc && !selfTest && !smoke) {
        LiteMark::AppController controller;
        const bool ok = controller.unregisterMarkdownAssociation();
        std::fprintf(stderr, "unassociation: %s\n", ok ? "ok" : "failed");
        return ok ? 0 : 1;
    }

    // 安装收尾：写标记、改维护工具子系统、注册文件关联。
    // 安装器只调这一个 GUI 进程，全程不起控制台程序 → 安装过程中不闪黑框。
    if (postInstall && !selfTest && !smoke) {
        LiteMark::AppController controller;
        const bool ok = controller.finishInstallation(postInstallAssoc);
        std::fprintf(stderr, "post-install: %s\n", ok ? "ok" : "failed");
        return ok ? 0 : 1;
    }

    // 自检 / 冒烟 / 探针全部隔离到临时目录：必须在任何 AppSettings::instance() 调用之前
    // 指定 LITEMARK_SETTINGS_PATH（settingsPath() 会进程内缓存一次，dataPath() 也由它推导）。
    // 同时开启 QStandardPaths::TestMode，拦截其它直接使用 QStandardPaths 的库调用。
    bool envTestMode = qEnvironmentVariableIsSet("LITEMARK_EDIT_FUZZ");
    const QStringList envSnapshot = QProcessEnvironment::systemEnvironment().toStringList();
    for (const QString &kv : envSnapshot) {
        const QString k = kv.section(QLatin1Char('='), 0, 0);
        if (k.startsWith(QLatin1String("LITEMARK_"))
                && (k.endsWith(QLatin1String("_TEST")) || k.endsWith(QLatin1String("FUZZ")))) {
            envTestMode = true;
            break;
        }
    }
    const bool anyTestMode = selfTest || taskSelfTest || pdfChunkSelfTest || smoke || lineProbe
            || dualProbe || raceTest || !editTestPath.isEmpty() || !reproPath.isEmpty()
            || !perfPath.isEmpty() || !dualBenchPath.isEmpty() || !pdfBenchPath.isEmpty()
            || envTestMode;
    std::unique_ptr<QTemporaryDir> testSettingsDir;
    if (anyTestMode) {
        if (!qEnvironmentVariableIsSet("LITEMARK_SETTINGS_PATH")) {
            testSettingsDir = std::make_unique<QTemporaryDir>();
            if (testSettingsDir->isValid()) {
                const QString ini = testSettingsDir->path() + QStringLiteral("/settings.ini");
                qputenv("LITEMARK_SETTINGS_PATH",
                        QFileInfo(ini).absoluteFilePath().toUtf8());
            }
        }
        QStandardPaths::setTestModeEnabled(true);
    }
    LiteMark::FileTaskRunner::cleanupStaleTempDirs();

    if (selfTest)
        return LiteMark::Dev::runSelfTest();

    if (taskSelfTest)
        return LiteMark::Dev::runFileTaskSelfTest();

    if (pdfChunkSelfTest)
        return LiteMark::Dev::runPdfChunkSelfTest();

    if (!pdfBenchPath.isEmpty())
        return LiteMark::Dev::runPdfBench(pdfBenchPath);

    if (!dualBenchPath.isEmpty())
        return LiteMark::Dev::runDualBench(dualBenchPath);

    if (raceTest)
        return LiteMark::Dev::runRaceTest(QString());

    if (!editTestPath.isEmpty())
        return LiteMark::Dev::runEditSelfTest(editTestPath);
    if (qEnvironmentVariableIsSet("LITEMARK_EDIT_FUZZ"))
        return LiteMark::Dev::runEditFuzz();
    if (!reproPath.isEmpty())
        return LiteMark::Dev::runEditRepro(reproPath, qEnvironmentVariableIntValue("LITEMARK_EDIT_REPRO_LINE"));

    // 行模型探针：只验"数据层给出的行判得对不对"，不做样式。
    if (lineProbe)
        return LiteMark::Dev::runLineProbe(app, paths, smokeOut);

    // 双视图探针：左右两个 ListView 共用一份行模型，验证"同下标对齐"。
    if (dualProbe)
        return LiteMark::Dev::runDualProbe(app, paths, smokeOut);

    if (auto code = LiteMark::Dev::runEnvDataSelfTests())
        return *code;

    SingleInstanceServer instance;
    const bool perfMode = !perfPath.isEmpty();
#ifdef Q_OS_ANDROID
    // Android 由系统保证单 Activity；本地 socket 没有意义（进程被回收后还会
    // 留一个死管道）。冷启动 intent URI 走带去重的外部启动入口（见下方 openExternalLaunchUrl）。
    const QString androidInitialUri = androidLaunchUri();
#else
    if (!smoke && !perfMode && instance.tryForward(paths))
        return 0;
    if (!smoke && !perfMode)
        instance.listen();
#endif

#ifdef Q_OS_ANDROID
    // 外部启动 controller 必须先于 QML 引擎存活（析构顺序反过来），并在加载 QML 前：
    // 1) 注册 content / file 的自定义 URL handler（拦截 QAndroidPlatformServices 投递的 VIEW）；
    // 2) 通过 setExternalSingletonInstance 让 QML 的 AppController 单例与这里用的是同一个实例。
    LiteMark::AppController androidLaunchController;
    AndroidLaunchUrlHandlerGuard urlHandlerGuard(&androidLaunchController);
#endif
    QQmlApplicationEngine engine;
#ifdef Q_OS_ANDROID
    engine.setExternalSingletonInstance("LiteMark", "AppController", &androidLaunchController);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QObject::connect(
            &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
            [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("LiteMark", "Main");
#else
    LiteMark::registerQt5QmlTypes();
    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
#endif
    if (engine.rootObjects().isEmpty())
        return 1;

    QObject *root = engine.rootObjects().constFirst();

    // 无边框窗口自己画标题栏，但窗口外轮廓仍交给 Windows 11 的 DWM 圆角，
    // 避免四个角是直角、和参考图的圆角质感不统一。Win10 不支持时自然退回直角。
#ifdef Q_OS_WIN
    if (auto *window = qobject_cast<QQuickWindow *>(root)) {
        const HWND hwnd = reinterpret_cast<HWND>(window->winId());
        const DWORD cornerPref = 2;   // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */,
                              &cornerPref, sizeof(cornerPref));
    }
#endif

    // 恢复最大化状态。放在 C++ 而不是 QML 的 Component.onCompleted 里：
    // 那个阶段改 visibility 会被首帧 show 覆盖，窗口会停在普通尺寸，
    // 用户看到的是"上次最大化了，这次却没记住"。
#ifndef Q_OS_ANDROID
    if (auto *window = qobject_cast<QQuickWindow *>(root)) {
        if (LiteMark::AppSettings::instance()->windowMaximized())
            window->setVisibility(QWindow::Maximized);
    }
#endif

    // 记住"最小化之前是不是最大化"。Windows 一最小化，IsZoomed 就变 false、
    // Qt 的 visibility 也只剩 Minimized，不在状态变化的当下记一笔，
    // 双击回来就只能恢复成普通窗口（用户看到窗口"变小了"）。
    bool wasMaximized = false;
    if (auto *window = qobject_cast<QWindow *>(root)) {
        wasMaximized = window->visibility() == QWindow::Maximized;
        QObject::connect(window, &QWindow::visibilityChanged, window,
                         [&wasMaximized](QWindow::Visibility v) {
                             if (v == QWindow::Maximized)
                                 wasMaximized = true;
                             else if (v == QWindow::Windowed)
                                 wasMaximized = false;
                             // Minimized 不改这一位：它不代表用户改了窗口尺寸。
                         });
    }

    auto openPath = [root](const QString &path) {
        if (path.isEmpty())
            return;
        QMetaObject::invokeMethod(root, "openPath", Q_ARG(QVariant, QVariant(path)));
    };

    // 把窗口从任何"用户看不见它"的状态里捞出来：最小化、被别的窗口盖住、被隐藏。
    // 只 raise/requestActivate 是不够的 —— 最小化状态下这两个都是空转，
    // 必须先还原，否则双击多少次都还是那个缩在任务栏里的样子。
    auto activateWindow = [root, &wasMaximized] {
        auto *window = qobject_cast<QQuickWindow *>(root);
        if (!window)
            return;
        if (window->visibility() == QWindow::Minimized) {
            if (wasMaximized)
                window->showMaximized();
            else
                window->showNormal();
        } else if (!window->isVisible()) {
            window->show();
        }
        window->raise();
        window->requestActivate();
#ifdef Q_OS_WIN
        // Qt 的 requestActivate() 在 Windows 上就是 SetForegroundWindow，前台锁没解开时
        // 它只会闪任务栏按钮。AllowSetForegroundWindow 的授权是一次性的，restore 过程
        // 自己也可能消耗掉它，所以这里必须还有一条不依赖授权的路：把本线程挂到前台
        // 线程的输入队列上，此时设置前台窗口一定生效，做完立刻解开。
        if (!window->isActive()) {
            const auto hwnd = reinterpret_cast<HWND>(window->winId());
            const HWND foreground = GetForegroundWindow();
            const DWORD foregroundThread =
                    foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
            const DWORD currentThread = GetCurrentThreadId();
            const bool attached = foregroundThread != 0 && foregroundThread != currentThread
                    && AttachThreadInput(currentThread, foregroundThread, TRUE);
            SetForegroundWindow(hwnd);
            BringWindowToTop(hwnd);
            if (attached)
                AttachThreadInput(currentThread, foregroundThread, FALSE);
        }
        if (qEnvironmentVariableIsSet("LITEMARK_DEBUG_INSTANCE")) {
            std::fprintf(stderr, "activate: visibility=%d visible=%d active=%d\n",
                         static_cast<int>(window->visibility()), window->isVisible() ? 1 : 0,
                         window->isActive() ? 1 : 0);
        }
#endif
    };

#ifdef Q_OS_MACOS
    // 根对象就绪后再接管 FileOpen：历史待处理路径会在这里立即补开。
    macFileOpenWatcher.setHandler([openPath, activateWindow](const QString &path) {
        activateWindow();
        openPath(path);
    });
#endif

    if (perfMode) {
        // 性能测量：只开这一个文件，量完就退出
        LiteMark::Dev::runPerfLoad(root, perfPath, gProcessStartMs);
        return app.exec();
    }

    // 记录 TLS 后端是否可用：Android 上验证 OpenSSL 3（libssl_3.so / libcrypto_3.so）
    // 随包加载；Windows Qt6 正常为 Schannel。
    qInfo("tls-backend: supportsSsl=%d library=%s",
          QSslSocket::supportsSsl() ? 1 : 0,
          qPrintable(QSslSocket::sslLibraryVersionString()));

    for (const QString &p : std::as_const(paths))
        openPath(p);
#ifdef Q_OS_ANDROID
    if (!androidInitialUri.isEmpty()) {
        QTimer::singleShot(0, root, [androidInitialUri] {
            if (LiteMark::AppController *c = LiteMark::AppController::instance())
                c->openExternalLaunchUrl(QUrl(androidInitialUri));
        });
    }
#else
    QObject::connect(&instance, &SingleInstanceServer::openRequested, root,
                     [openPath](const QString &p) { openPath(p); });
    QObject::connect(&instance, &SingleInstanceServer::activationRequested, root,
                     activateWindow);
#endif

    if (smoke) {
        LiteMark::Dev::installSmokeHooks(app, root, paths, openPath, smokeOut);
    }

    return app.exec();
}

#include "main.moc"
