#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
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

// 应用内更新：检查发布仓库（GitHub / Gitea）的最新 Release，比较版本，
// 选择当前平台对应的安装包并下载（强制 SHA-256 校验通过后标记为可安装），
// 再由用户点击「安装更新」启动安装器。
//
// 发布仓库地址按以下优先级解析：
//   1. 测试/命令行 setRepositoryOverride
//   2. 环境变量 LITEMARK_UPDATE_REPO
//   3. settings.ini 的 [updates] repo
//   4. 编译期默认值 LITEMARK_UPDATE_REPO（CMake -DLITEMARK_UPDATE_REPO=...）
// 传输安全规则：
//   - 只允许 HTTPS；http 仅允许 loopback（localhost/127.x）或用户显式开启
//     allowInsecureHttp（环境变量 LITEMARK_UPDATE_ALLOW_HTTP=1 或 [updates] allowHttp=true，
//     仅供局域网自托管仓库联调）。
//   - token 只发给与 Release API 同 host、同端口的地址，且要求 HTTPS（loopback HTTP 或显式
//     allowInsecureHttp 除外）；跨域重定向由 Qt 剥离敏感头。
//   - 安装包必须有期望 SHA-256（优先 Release asset 的 digest 字段，其次 Release 中的
//     SHA256SUMS / SHA256SUMS.txt / checksums.txt 资产）；缺失或校验失败一律拒绝安装。
// 私有仓库令牌可在环境变量 LITEMARK_UPDATE_TOKEN 或 settings.ini [updates] token
// （或设置页输入框）中配置。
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
    Q_PROPERTY(QString downloadedPath READ downloadedPath NOTIFY downloadChanged)
    Q_PROPERTY(QString token READ token WRITE setToken NOTIFY tokenChanged)
    Q_PROPERTY(bool allowInsecureHttp READ allowInsecureHttp WRITE setAllowInsecureHttp
                       NOTIFY allowInsecureHttpChanged)

public:
    static UpdateChecker *instance();
    static UpdateChecker *create(QQmlEngine *qml, QJSEngine *js);

    explicit UpdateChecker(QObject *parent = nullptr);
    ~UpdateChecker() override;

    QString currentVersion() const;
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
    QString downloadedPath() const { return m_downloadedPath; }

    QString token() const;
    void setToken(const QString &token);
    bool allowInsecureHttp() const;
    void setAllowInsecureHttp(bool allowed);

    Q_INVOKABLE void checkForUpdates();
    Q_INVOKABLE void downloadUpdate();
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE void installUpdate();
    Q_INVOKABLE void openDownloadFolder();
    // Windows 安装前走 QML 的未保存文档确认链：窗口真正确认关闭时在 onClosing
    // 里调用本方法拉起安装器；成功返回 true，失败返回 false 并取消关闭。
    Q_INVOKABLE bool launchInstallerNow();

    // 纯函数小工具：便于单元测试和流式校验复用。
    static bool isValidSha256Hex(const QString &hex);
    static QString sha256HexForFile(const QString &path);
    static QString findChecksumForFile(const QByteArray &checksums, const QString &fileName);

    // 测试 / 命令行覆盖用；正式运行优先环境变量与配置。
    void setRepositoryOverride(const QString &repo);
    void setDownloadDirOverride(const QString &dir);

signals:
    void repositoryChanged();
    void releaseChanged();
    void statusChanged();
    void stateChanged();
    void downloadChanged();
    void tokenChanged();
    void allowInsecureHttpChanged();
    // Windows 上 installUpdate() 发此信号，由 Main.qml 走未保存确认再关窗。
    void requestCloseForInstall();

private:
    void setStatus(const QString &message);
    QString resolveRepository() const;
    QString resolveToken() const;
    QUrl releaseApiUrl() const;
    QUrl assetDownloadUrl() const;
    QString downloadDirectory() const;
    QString expectedSha256() const;
    QString checksumAssetUrl() const { return m_checksumUrl; }

    bool isTransportAllowed(const QUrl &url) const;
    bool isRedirectAllowed(const QUrl &from, const QUrl &to, QString *reason) const;
    QString transportErrorMessage(const QUrl &url) const;
    QByteArray tokenHeaderFor(const QUrl &url) const;
    QNetworkRequest makeRequest(const QUrl &url, bool attachToken) const;

    void startCheckRequest(const QUrl &url, int redirectsLeft);
    void startChecksumRequest(const QUrl &url, bool apiAccept, int redirectsLeft);
    void startPackageRequest(const QUrl &url, const QString &tempPath, const QString &finalPath,
                             const QString &expectedSha256, bool apiAccept, int redirectsLeft);
    void beginPackageDownload(const QString &expectedSha256);
    void failDownload(const QString &reason);

    void handleCheckFinished(QNetworkReply *reply);
    void parseRelease(const QByteArray &payload);
    void resetReleaseState();
    void resetDownloadState(bool removeTemp);
    bool selectAssetForPlatform(const QJsonArray &assets, QJsonObject *chosen) const;

    QNetworkAccessManager *network();

    QPointer<QNetworkReply> m_checkReply;
    QPointer<QNetworkReply> m_downloadReply;
    QTimer *m_downloadIdleTimer = nullptr;
    QFile *m_downloadFile = nullptr;
    QNetworkAccessManager *m_nam = nullptr;

    QString m_repoOverride;
    QString m_downloadDirOverride;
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
