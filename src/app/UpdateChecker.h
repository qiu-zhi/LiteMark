#pragma once

#include <QObject>
#include <QNetworkReply>
#include <QPointer>
#include <QString>
#include <QUrl>

#include "I18n.h"

#include <functional>
#include <deque>
#include <qqmlintegration.h>

class QQmlEngine;
class QJSEngine;
class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QFile;
class QTimer;
class QJsonArray;
class QJsonObject;

namespace LiteMark {

// 应用内更新：检查 GitHub（主源）发布仓库的最新 Release，比较版本并选择当前平台安装包；
// 下载支持断点续传，并在 GitHub 网络中断 / 超时时切换到 GitCode 备用下载源下载。
// 下载完成且强制 SHA-256 校验通过后标记为可安装，由用户确认后启动安装器。
//
// 版本号只取 CMake 编译期注入的 project(VERSION)（AppInfo::version()）；
// 主发布仓库只取 CMake 的 LITEMARK_UPDATE_REPO，不读取 settings.ini 或环境变量，
// 仅测试代码可通过 setRepositoryOverride / setMirrorRepositoryOverride 指向本地 mock 服务。
// 传输安全规则：
//   - 只允许 HTTPS；http 仅允许 loopback（localhost/127.x）或测试显式开启
//     allowInsecureHttp（仅内存态，不落盘）。
//   - token 只发给与 Release API 同 host、同端口的地址（重定向逐跳由代码手动重算，
//     跨 host 或跨端口一律剥离）；DoH IP 直连重试时不附带 token。
//   - 安装包必须带期望 SHA-256（主源优先用 asset digest，否则查 SHA256SUMS；GitCode 备用源
//     统一拉取 GitCode Release 的 SHA256SUMS.txt 校验）；缺失或校验失败一律拒绝安装。
// 令牌仅内存态（测试用），不写入任何配置文件。
class UpdateChecker : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString repositoryUrl READ repositoryUrl NOTIFY repositoryChanged)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY releaseChanged)
    Q_PROPERTY(QString releaseTag READ releaseTag NOTIFY releaseChanged)
    Q_PROPERTY(QString releaseNotes READ releaseNotes NOTIFY releaseChanged)
    Q_PROPERTY(QString assetName READ assetName NOTIFY releaseChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(bool checking READ checking NOTIFY stateChanged)
    Q_PROPERTY(bool downloading READ downloading NOTIFY stateChanged)
    Q_PROPERTY(bool hasUpdate READ hasUpdate NOTIFY releaseChanged)
    Q_PROPERTY(bool canDownload READ canDownload NOTIFY releaseChanged)
    Q_PROPERTY(bool readyToInstall READ readyToInstall NOTIFY downloadChanged)
    Q_PROPERTY(qreal progress READ progress NOTIFY downloadChanged)
    Q_PROPERTY(qint64 downloadSpeedBps READ downloadSpeedBps NOTIFY downloadChanged)
    Q_PROPERTY(qint64 downloadReceivedBytes READ downloadReceivedBytes NOTIFY downloadChanged)
    Q_PROPERTY(qint64 downloadTotalBytes READ downloadTotalBytes NOTIFY downloadChanged)
    Q_PROPERTY(QString activeSourceName READ activeSourceName NOTIFY sourceChanged)
    Q_PROPERTY(bool isMirrorSource READ isMirrorSource NOTIFY sourceChanged)
    // 主源下载超时/连接中断（已保留 .part 进度，不弹错误框）：提示用户切换备用源
    Q_PROPERTY(bool downloadInterrupted READ downloadInterrupted NOTIFY downloadChanged)
    Q_PROPERTY(QString downloadedPath READ downloadedPath NOTIFY downloadChanged)
    Q_PROPERTY(QString token READ token WRITE setToken NOTIFY tokenChanged)
    Q_PROPERTY(bool allowInsecureHttp READ allowInsecureHttp WRITE setAllowInsecureHttp
                       NOTIFY allowInsecureHttpChanged)
    // 是否允许启动后自动延迟检查更新：正常启动恒 true；--smoke / --selftest 等自检进程
    // 默认 false（避免 mock 测试中途被后台请求改写状态），显式设 LITEMARK_UPDATE_AUTOCHECK=1 可开启。
    Q_PROPERTY(bool autoCheckEnabled READ autoCheckEnabled CONSTANT)

public:
    static UpdateChecker *instance();
    static UpdateChecker *create(QQmlEngine *qml, QJSEngine *js);

    ~UpdateChecker() override;

    QString currentVersion() const;
    bool autoCheckEnabled() const;
    QString repositoryUrl() const;
    QString latestVersion() const { return m_latestVersion; }
    QString releaseTag() const { return m_releaseTag; }
    QString releaseNotes() const { return m_releaseNotes; }
    QString assetName() const { return m_assetName; }
    QString statusMessage() const { return m_statusMessage; }
    bool checking() const { return m_checking; }
    bool downloading() const { return m_downloading; }
    bool hasUpdate() const { return m_hasUpdate; }
    bool canDownload() const {
        return m_hasUpdate && (!m_assetApiUrl.trimmed().isEmpty() || !m_assetUrl.trimmed().isEmpty());
    }
    bool readyToInstall() const { return m_readyToInstall && !m_downloadedPath.isEmpty(); }
    qreal progress() const { return m_progress; }
    qint64 downloadSpeedBps() const { return m_speedBps; }
    qint64 downloadReceivedBytes() const { return m_receivedBase + m_sessionBytes; }
    qint64 downloadTotalBytes() const { return m_totalBytes; }
    QString activeSourceName() const
    {
        return m_mirrorActive ? I18n::translate(QStringLiteral("备用源"))
                              : QStringLiteral("GitHub");
    }
    bool isMirrorSource() const { return m_mirrorActive; }
    bool downloadInterrupted() const { return m_downloadInterrupted; }
    QString downloadedPath() const { return m_downloadedPath; }

    QString token() const;
    void setToken(const QString &token);
    bool allowInsecureHttp() const;
    void setAllowInsecureHttp(bool allowed);

    Q_INVOKABLE void checkForUpdates();
    Q_INVOKABLE void downloadUpdate();
    // 按当前所选源重试下载（保留备用源选择，尽量从断点续传）
    Q_INVOKABLE void retryDownload();
    Q_INVOKABLE void cancelDownload();
    // 切换到备用下载源（GitCode）下载（resumeExisting=true 时从 GitCode 自己的 .gc.part 续传，
    // 不会拼接主源 .gh.part 的字节）
    Q_INVOKABLE void downloadFromMirror(bool resumeExisting = true);
    // 恢复使用主源（GitHub）下载
    Q_INVOKABLE void retryFromPrimary();
    // 返回是否已成功启动安装/解压流程；Windows 仍通过 requestCloseForInstall 走未保存确认链。
    Q_INVOKABLE bool installUpdate();
    Q_INVOKABLE void openDownloadFolder();
    // Windows 安装前走 QML 的未保存文档确认链：窗口真正确认关闭时在 onClosing
    // 里调用本方法拉起安装器；成功返回 true，失败返回 false 并取消关闭。
    Q_INVOKABLE bool launchInstallerNow();

    // 纯函数小工具：便于单元测试和流式校验复用。
    static bool isValidSha256Hex(const QString &hex);
    static QString sha256HexForFile(const QString &path);
    static QString findChecksumForFile(const QByteArray &checksums, const QString &fileName);

    // 测试覆盖入口（仅内存态）：主源仓库、下载目录、备用源仓库。
    void setRepositoryOverride(const QString &repo);
    void setDownloadDirOverride(const QString &dir);
    void setMirrorRepositoryOverride(const QString &repo);

signals:
    void repositoryChanged();
    void releaseChanged();
    void statusChanged();
    void stateChanged();
    void downloadChanged();
    // 用户主动取消下载：通知 UI 立即收起更新弹窗（无需再弹错误提示）。
    void downloadCancelled();
    void sourceChanged();
    void tokenChanged();
    void allowInsecureHttpChanged();
    // Windows 上 installUpdate() 发此信号，由 Main.qml 走未保存确认再关窗。
    void requestCloseForInstall();

private:
    // 构造函数必须 private：否则 Qt 6 会直接 new 一个 QML 单例，绕过 create()，
    // 导致 QML 侧与 C++ 侧 UpdateChecker::instance() 变成两个不同对象。
    explicit UpdateChecker(QObject *parent = nullptr);
    void setStatus(const QString &message);
    QString resolveRepository() const;
    QString resolveToken() const;
    QUrl releaseApiUrl() const;
    QUrl assetDownloadUrl() const;
    QString downloadDirectory() const;
    QString expectedSha256() const;
    QString checksumAssetUrl() const { return m_checksumUrl; }
    struct SourceAssets {
        QString assetName, assetUrl, assetApiUrl, digest, checksumUrl, checksumApiUrl;
        qint64 size = 0;
        bool valid = false;
    };
    QString mirrorRepositoryUrl() const;
    void startChecksumFetchForCurrentAsset();
    void downloadCurrentAsset(bool resumeExisting);
    void applySourceAssets(const SourceAssets &s);
    // isNetworkFailure=true 表示超时/断流/连接失败等网络错误：主源不弹错误框，保留断点并提示切源。
    void failDownloadInternal(const QString &reason, bool isNetworkFailure);

    bool isTransportAllowed(const QUrl &url) const;
    bool isRedirectAllowed(const QUrl &from, const QUrl &to, QString *reason) const;
    QString transportErrorMessage(const QUrl &url) const;
    QByteArray tokenHeaderFor(const QUrl &url) const;
    QNetworkRequest makeRequest(const QUrl &url, bool attachToken, const QString &pinnedIp = QString()) const;

    void startCheckRequest(const QUrl &url, int redirectsLeft, const QString &pinnedIp = QString());
    void startChecksumRequest(const QUrl &url, bool apiAccept, int redirectsLeft,
                              const QString &pinnedIp = QString());
    void startPackageRequest(const QUrl &url, const QString &tempPath, const QString &finalPath,
                             const QString &expectedSha256, bool apiAccept, int redirectsLeft,
                             const QString &pinnedIp = QString(), qint64 resumeOffset = 0);
    void beginPackageDownload(const QString &expectedSha256, bool resumePartial = false);
    // DNS 污染兜底：当域名被解析到 127.x / ::1 等本机回环而连接被拒（Connection refused）时，
    // 通过 HTTPS DoH（阿里公共 DNS，按 IP 直连 + 证书域名钉扎）查询真实 IPv4，再用
    // SNI + peerVerifyName + Host 头 + 关闭 HTTP/2 精确回退直连（TLS 证书校验不关闭）。
    // 仅对公网 HTTPS 域名生效（不碰 loopback 测试服务器）；每次请求最多自动回退一次。
    bool needsDnsFallback(const QUrl &url, const QString &pinnedIp,
                          QNetworkReply::NetworkError err, int httpStatus) const;
    void retryWithDoh(const QUrl &url, const std::function<void(const QString &ip, bool ok)> &next);

    void handleCheckFinished(QNetworkReply *reply);
    void parseRelease(const QByteArray &payload);
    void resetReleaseState();
    void resetDownloadState(bool removeTemp);
    bool selectAssetForPlatform(const QJsonArray &assets, QJsonObject *chosen) const;

    QNetworkAccessManager *network();

    QPointer<QNetworkReply> m_checkReply;
    QPointer<QNetworkReply> m_downloadReply;
    QPointer<QNetworkReply> m_retryReply;
    quint64 m_retryGeneration = 0;
    QTimer *m_downloadIdleTimer = nullptr;
    QTimer *m_speedEmitTimer = nullptr;
    QFile *m_downloadFile = nullptr;
    std::deque<std::pair<qint64, qint64>> m_speedSamples; // (时间戳 ms, 本次会话已收字节)
    qint64 m_lastSpeedTickMs = 0;
    qint64 m_speedBps = 0;
    qint64 m_receivedBase = 0;   // 断点续传前 .part 中已有的字节数
    qint64 m_sessionBytes = 0;   // 当前这次 HTTP 请求已收到的字节数
    qint64 m_totalBytes = 0;
    bool m_mirrorActive = false;
    bool m_downloadInterrupted = false;
    SourceAssets m_primAssets;
    QString m_mirrorRepoOverride;
    QNetworkAccessManager *m_nam = nullptr;

    QString m_repoOverride;
    QString m_downloadDirOverride;
    QString m_token;
    bool m_allowInsecureHttp = false;
    QString m_latestVersion;
    QString m_releaseTag;
    QString m_releaseNotes;
    QString m_assetName;
    QString m_assetUrl;
    QString m_assetApiUrl;
    QString m_assetDigest;
    qint64 m_assetSize = 0;
    QString m_checksumUrl;
    QString m_checksumApiUrl;

    QString m_statusMessage;
    QString m_downloadedPath;
    QString m_tempPath;
    QString m_verifiedSha256;
    QString m_downloadFailureReason;
    qreal m_progress = 0.0;
    bool m_checking = false;
    bool m_downloading = false;
    bool m_downloadingChecksum = false;
    bool m_hasUpdate = false;
    bool m_readyToInstall = false;
    bool m_downloadCancelled = false;
};

} // namespace LiteMark
