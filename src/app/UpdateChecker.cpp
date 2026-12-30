#include "UpdateChecker.h"

#include "AppInfo.h"
#include "I18n.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QSharedPointer>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QAbstractSocket>
#include <QHostAddress>
#include <QHostInfo>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QVector>

#ifdef Q_OS_ANDROID
#  include <QJniObject>
#  include <QtCore/qcoreapplication_platform.h>
#  include <QtCore/qnativeinterface.h>
#endif

namespace LiteMark {

namespace {

UpdateChecker *g_updateChecker = nullptr;

QString cleanVersion(const QString &raw)
{
    QString v = raw.trimmed();
    while (v.startsWith(QLatin1Char('v')) || v.startsWith(QLatin1Char('V')))
        v.remove(0, 1);
    int cut = -1;
    for (int i = 0; i < v.size(); ++i) {
        const QChar c = v.at(i);
        if (c == QLatin1Char('-') || c == QLatin1Char('+') || c.isSpace()) {
            cut = i;
            break;
        }
    }
    if (cut >= 0)
        v = v.left(cut);
    return v;
}

QVector<int> versionParts(const QString &raw)
{
    const QString v = cleanVersion(raw);
    if (v.isEmpty())
        return {};
    const QStringList parts = v.split(QLatin1Char('.'));
    if (parts.isEmpty())
        return {};
    QVector<int> out;
    for (const QString &p : parts) {
        bool ok = false;
        const int n = p.toInt(&ok);
        if (!ok || n < 0)
            return {};
        out.append(n);
    }
    return out;
}

int compareVersions(const QString &a, const QString &b)
{
    const QVector<int> pa = versionParts(a);
    const QVector<int> pb = versionParts(b);
    if (pa.isEmpty() || pb.isEmpty())
        return 0;
    const int n = qMax(pa.size(), pb.size());
    for (int i = 0; i < n; ++i) {
        const int va = i < pa.size() ? pa.at(i) : 0;
        const int vb = i < pb.size() ? pb.at(i) : 0;
        if (va != vb)
            return va < vb ? -1 : 1;
    }
    return 0;
}

QString assetScoreName(const QJsonObject &asset)
{
    return asset.value(QStringLiteral("name")).toString();
}

bool isLoopbackHost(const QString &host)
{
    if (host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    const QHostAddress addr(host);
    return !addr.isNull() && addr.isLoopback();
}

int effectivePort(const QUrl &url)
{
    return url.port(url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0 ? 443 : 80);
}

QString normalizeDigest(const QString &digestValue)
{
    const QString d = digestValue.trimmed();
    if (d.startsWith(QStringLiteral("sha256:"), Qt::CaseInsensitive)) {
        const QString hex = d.mid(7).trimmed().toLower();
        if (UpdateChecker::isValidSha256Hex(hex))
            return hex;
    }
    return QString();
}

QString sanitizeReleaseNotes(const QString &raw)
{
    // 应用内更新弹窗只展示版本要点：
    // - 去掉与弹窗标题重复的“LiteMark vX.Y.Z”版本大标题；
    // - 去掉“下载”章节（安装包由客户端按当前平台自动选择，不在说明里罗列）；
    // - 去掉提及安装包文件名 / SHA256SUMS 的下载说明行。
    static const QRegularExpression assetLineRe(
            QStringLiteral("LiteMark-[\\w.\\-]+\\.(?:exe|apk|zip|dmg)"),
            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression versionTitleRe(
            QStringLiteral("^v?\\d+(?:\\.\\d+)*$"),
            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression firstReleasePrefixRe(
            QStringLiteral("^(?:首个|首次|第一个|第1个)(?:正式发布|公开|发布|正式)?版本\\s*[：:]\\s*"),
            QRegularExpression::CaseInsensitiveOption);
    QStringList out;
    int skipLevel = 0;
    bool seenContent = false;
    for (const QString &rawLine : raw.split(QLatin1Char('\n'))) {
        const QString trimmed = rawLine.trimmed();
        int level = 0;
        QString title;
        if (trimmed.startsWith(QLatin1Char('#'))) {
            int i = 0;
            while (i < trimmed.size() && trimmed.at(i) == QLatin1Char('#'))
                ++i;
            if (i < trimmed.size() && trimmed.at(i) == QLatin1Char(' ')) {
                level = i;
                title = trimmed.mid(i + 1).trimmed();
            }
        } else if (trimmed.startsWith(QLatin1String("**")) && trimmed.endsWith(QLatin1String("**"))
                   && trimmed.size() > 4 && trimmed.count(QLatin1String("**")) == 2) {
            level = 6;
            title = trimmed.mid(2, trimmed.size() - 4).trimmed();
        }
        if (level > 0) {
            if (skipLevel > 0 && level <= skipLevel)
                skipLevel = 0;
            if (skipLevel > 0)
                continue;
            const QString lowerTitle = title.toLower();
            if (lowerTitle.contains(QStringLiteral("下载"))
                || lowerTitle.contains(QStringLiteral("download"))
                || lowerTitle.contains(QStringLiteral("安装包"))) {
                skipLevel = level;
                continue;
            }
            if (!seenContent && level <= 2
                && (lowerTitle.contains(QStringLiteral("litemark"))
                    || versionTitleRe.match(lowerTitle).hasMatch())) {
                continue;
            }
        } else if (skipLevel > 0) {
            continue;
        }
        QString text = rawLine;
        const QRegularExpressionMatch firstMatch = firstReleasePrefixRe.match(trimmed);
        if (firstMatch.hasMatch()) {
            text = trimmed.mid(firstMatch.capturedLength());
            if (text.trimmed().isEmpty())
                continue;
        }
        if (text.contains(QLatin1String("SHA256SUMS"), Qt::CaseInsensitive)
            || assetLineRe.match(text).hasMatch()) {
            continue;
        }
        if (!text.trimmed().isEmpty())
            seenContent = true;
        out.append(text);
    }
    while (!out.isEmpty() && out.first().trimmed().isEmpty())
        out.removeFirst();
    while (!out.isEmpty() && out.last().trimmed().isEmpty())
        out.removeLast();
    QStringList collapsed;
    for (const QString &line : out) {
        if (line.trimmed().isEmpty() && !collapsed.isEmpty()
            && collapsed.last().trimmed().isEmpty()) {
            continue;
        }
        collapsed.append(line);
    }
    return collapsed.join(QLatin1Char('\n')).trimmed();
}

} // namespace

UpdateChecker *UpdateChecker::instance()
{
    if (!g_updateChecker)
        g_updateChecker = new UpdateChecker();
    return g_updateChecker;
}

UpdateChecker *UpdateChecker::create(QQmlEngine *, QJSEngine *)
{
    UpdateChecker *c = instance();
    QQmlEngine::setObjectOwnership(c, QQmlEngine::CppOwnership);
    return c;
}

UpdateChecker::UpdateChecker(QObject *parent)
    : QObject(parent)
{
    m_downloadIdleTimer = new QTimer(this);
    m_downloadIdleTimer->setSingleShot(true);
    m_downloadIdleTimer->setInterval(60 * 1000);
    connect(m_downloadIdleTimer, &QTimer::timeout, this, [this] {
        if (!m_downloading || !m_downloadReply)
            return;
        // 超时不直接当“下载失败”弹窗：打上中断标记（保留 .part 断点），由 finished 分支决定
        m_downloadFailureReason = I18n::translate(QStringLiteral("连接超时（60 秒未收到数据）"));
        m_downloadReply->abort();
    });

    m_speedEmitTimer = new QTimer(this);
    m_speedEmitTimer->setInterval(200);
    connect(m_speedEmitTimer, &QTimer::timeout, this, [this] {
        if (!m_downloading || m_downloadingChecksum)
            return;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        while (m_speedSamples.size() > 2 && now - m_speedSamples.front().first > 4000)
            m_speedSamples.pop_front();
        if (m_speedSamples.size() >= 2) {
            const qint64 dt = now - m_speedSamples.front().first;
            const qint64 db = m_speedSamples.back().second - m_speedSamples.front().second;
            if (dt >= 300 && db >= 0)
                m_speedBps = db * 1000 / dt;
            else if (now - m_speedSamples.back().first > 2000)
                m_speedBps = 0;
        } else {
            m_speedBps = 0;
        }
        emit downloadChanged();
    });
}

UpdateChecker::~UpdateChecker()
{
    if (m_checkReply)
        m_checkReply->abort();
    if (m_downloadReply)
        m_downloadReply->abort();
    if (m_downloadFile) {
        m_downloadFile->close();
        delete m_downloadFile;
        m_downloadFile = nullptr;
    }
    if (g_updateChecker == this)
        g_updateChecker = nullptr;
}

bool UpdateChecker::autoCheckEnabled() const
{
    if (qEnvironmentVariable("LITEMARK_UPDATE_AUTOCHECK") == QLatin1String("1"))
        return true;
    const QStringList args = QCoreApplication::arguments();
    for (const QString &a : args) {
        if (a == QLatin1String("--smoke") || a == QLatin1String("--selftest")
            || a == QLatin1String("--task-selftest"))
            return false;
    }
    return true;
}

QString UpdateChecker::currentVersion() const
{
    // 版本号只认 CMake 编译期注入的 LITEMARK_VERSION，不接受外部配置/环境变量覆盖。
    return AppInfo::version();
}

QString UpdateChecker::resolveRepository() const
{
    if (!m_repoOverride.trimmed().isEmpty())
        return m_repoOverride.trimmed();
#ifdef LITEMARK_UPDATE_REPO
    return QStringLiteral(LITEMARK_UPDATE_REPO).trimmed();
#else
    return {};
#endif
}

QString UpdateChecker::repositoryUrl() const
{
    return resolveRepository();
}

QString UpdateChecker::resolveToken() const
{
    return m_token;
}

QString UpdateChecker::token() const
{
    return resolveToken();
}

void UpdateChecker::setToken(const QString &token)
{
    const QString trimmed = token.trimmed();
    if (m_token == trimmed)
        return;
    m_token = trimmed;
    emit tokenChanged();
}

bool UpdateChecker::allowInsecureHttp() const
{
    return m_allowInsecureHttp;
}

void UpdateChecker::setAllowInsecureHttp(bool allowed)
{
    if (m_allowInsecureHttp == allowed)
        return;
    m_allowInsecureHttp = allowed;
    emit allowInsecureHttpChanged();
}

QUrl UpdateChecker::releaseApiUrl() const
{
    QString repo = resolveRepository();
    while (repo.endsWith(QLatin1Char('/')))
        repo.chop(1);
    if (repo.endsWith(QLatin1String(".git"), Qt::CaseInsensitive))
        repo.chop(4);
    if (repo.isEmpty())
        return {};
    QUrl base(repo);
    if (!base.isValid() || base.scheme().isEmpty() || base.host().isEmpty())
        return {};
    const QString host = base.host().toLower();
    const QString path = base.path();
    const QStringList segments = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (segments.size() < 2)
        return {};
    const QString owner = segments.at(0);
    const QString name = segments.at(1);
    const QString repoPath = owner + QLatin1Char('/') + name;
    if (host == QLatin1String("github.com") || host == QLatin1String("www.github.com")
        || host == QLatin1String("api.github.com")) {
        return QUrl(QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(repoPath));
    }
    if (host == QLatin1String("gitcode.com") || host == QLatin1String("www.gitcode.com")) {
        return QUrl(QStringLiteral("https://gitcode.com/api/v5/repos/%1/releases/latest").arg(repoPath));
    }
    // 非 GitHub 地址仅允许测试代码显式 setRepositoryOverride（本地 mock）。
    if (!m_repoOverride.trimmed().isEmpty()) {
        const int port = base.port(-1);
        const QString authority = port > 0 ? base.host() + QLatin1Char(':') + QString::number(port)
                                           : base.host();
        return QUrl(base.scheme() + QStringLiteral("://") + authority
                    + QStringLiteral("/releases/latest"));
    }
    return {};
}

QUrl UpdateChecker::assetDownloadUrl() const
{
    // 优先 API 资产地址（asset.url）：配合 Accept: application/octet-stream 可稳定返回二进制。
    const QUrl apiUrl(m_assetApiUrl.trimmed());
    if (!apiUrl.isEmpty() && apiUrl.isValid() && !apiUrl.isRelative())
        return apiUrl;
    QUrl url(m_assetUrl);
    if (url.isRelative() && !url.isEmpty()) {
        QUrl base(resolveRepository());
        url = base.resolved(url);
    }
    return url;
}

QString UpdateChecker::expectedSha256() const
{
    return m_assetDigest;
}

QString UpdateChecker::downloadDirectory() const
{
    if (!m_downloadDirOverride.trimmed().isEmpty())
        return QDir(m_downloadDirOverride.trimmed()).absolutePath();
#ifdef Q_OS_ANDROID
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.litemark");
    dir += QStringLiteral("/updates");
    return dir;
#else
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    return QDir(dir).absoluteFilePath(QStringLiteral("LiteMark"));
#endif
}

QNetworkAccessManager *UpdateChecker::network()
{
    if (!m_nam)
        m_nam = new QNetworkAccessManager(this);
    return m_nam;
}

void UpdateChecker::setStatus(const QString &message)
{
    if (m_statusMessage == message)
        return;
    m_statusMessage = message;
    emit statusChanged();
}

void UpdateChecker::setRepositoryOverride(const QString &repo)
{
    const QString trimmed = repo.trimmed();
    if (m_repoOverride == trimmed)
        return;
    m_repoOverride = trimmed;
    emit repositoryChanged();
    resetReleaseState();
    resetDownloadState(true);
    setStatus(QString());
}

void UpdateChecker::setDownloadDirOverride(const QString &dir)
{
    m_downloadDirOverride = dir;
}

void UpdateChecker::resetReleaseState()
{
    if (!m_latestVersion.isEmpty() || !m_releaseTag.isEmpty() || !m_releaseNotes.isEmpty()
        || !m_assetName.isEmpty() || !m_assetUrl.isEmpty() || m_hasUpdate) {
        m_latestVersion.clear();
        m_releaseTag.clear();
        m_releaseNotes.clear();
        m_assetName.clear();
        m_assetUrl.clear();
        m_assetApiUrl.clear();
        m_assetDigest.clear();
        m_checksumUrl.clear();
        m_checksumApiUrl.clear();
        m_assetSize = 0;
        m_hasUpdate = false;
        emit releaseChanged();
    }
}

void UpdateChecker::resetDownloadState(bool removeTemp)
{
    const bool hadState = m_downloading || m_readyToInstall || !m_downloadedPath.isEmpty()
            || m_progress != 0.0;
    m_downloadIdleTimer->stop();
    ++m_retryGeneration;
    if (m_retryReply) {
        disconnect(m_retryReply, nullptr, this, nullptr);
        m_retryReply->abort();
        m_retryReply->deleteLater();
        m_retryReply = nullptr;
    }
    if (m_downloadReply) {
        disconnect(m_downloadReply, nullptr, this, nullptr);
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }
    if (m_downloadFile) {
        m_downloadFile->close();
        m_downloadFile->deleteLater();
        m_downloadFile = nullptr;
    }
    m_downloadIdleTimer->stop();
    m_speedEmitTimer->stop();
    m_speedSamples.clear();
    m_speedBps = 0;
    m_receivedBase = 0;
    m_sessionBytes = 0;
    m_downloadInterrupted = false;
    m_downloading = false;
    m_downloadingChecksum = false;
    m_downloadCancelled = false;
    m_downloadFailureReason.clear();
    m_readyToInstall = false;
    m_progress = 0.0;
    m_downloadedPath.clear();
    m_verifiedSha256.clear();
    if (removeTemp) {
        // 主源 / 备用源的断点文件一并清理（cancelDownload 或整篇重置时不留半截包）
        const QStringList suffixes = { QStringLiteral(".part"), QStringLiteral(".gh.part"), QStringLiteral(".gc.part") };
        const QString dirPath = downloadDirectory();
        const QDir dir(dirPath);
        for (const QString &sfx : suffixes) {
            if (sfx == QLatin1String(".part") && !m_tempPath.isEmpty()) {
                QFile::remove(m_tempPath);
            } else if (!m_assetName.isEmpty()) {
                QFile::remove(dir.absoluteFilePath(m_assetName + sfx));
            }
        }
    }
    m_tempPath.clear();
    if (hadState) {
        emit stateChanged();
        emit downloadChanged();
    }
}

bool UpdateChecker::isTransportAllowed(const QUrl &url) const
{
    if (!url.isValid() || url.host().isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("https"))
        return true;
    if (scheme == QLatin1String("http"))
        return isLoopbackHost(url.host()) || allowInsecureHttp();
    return false;
}

QString UpdateChecker::transportErrorMessage(const QUrl &url) const
{
    if (!url.isValid() || url.host().isEmpty())
        return I18n::translate(QStringLiteral("地址无效（%1）")).arg(url.toString());
    if (url.scheme().compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0)
        return I18n::translate(QStringLiteral("拒绝通过明文 HTTP 访问非本机地址 %1：更新源必须使用 HTTPS"))
                .arg(url.host());
    return I18n::translate(QStringLiteral("不支持的非安全协议 %1（仅支持 HTTPS）")).arg(url.scheme());
}

QByteArray UpdateChecker::tokenHeaderFor(const QUrl &url) const
{
    const QString token = resolveToken();
    if (token.isEmpty())
        return {};
    const QUrl api = releaseApiUrl();
    if (!api.isValid() || url.host().isEmpty()
        || url.host().compare(api.host(), Qt::CaseInsensitive) != 0
        || effectivePort(url) != effectivePort(api)) {
        return {};
    }
    // token 不能走非加密公网链路：HTTPS、loopback HTTP 或显式开启明文开关时才附带。
    const bool https = url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0;
    if (!https && !isLoopbackHost(url.host()) && !allowInsecureHttp())
        return {};
    return QByteArray("token ") + token.toUtf8();
}

bool UpdateChecker::isRedirectAllowed(const QUrl &from, const QUrl &to, QString *reason) const
{
    if (!isTransportAllowed(to)) {
        if (reason)
            *reason = transportErrorMessage(to);
        return false;
    }
    // HTTPS → HTTP 即便目标也是 loopback 也不允许降级（防止 HTTPS 页面被劫持降级到本机伪造服务）。
    if (from.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0
        && to.scheme().compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0) {
        if (reason)
            *reason = I18n::translate(QStringLiteral("拒绝 HTTPS→HTTP 不安全降级重定向"));
        return false;
    }
    if (!to.userInfo().isEmpty()) {
        if (reason)
            *reason = I18n::translate(QStringLiteral("拒绝含内嵌账号密码的重定向地址"));
        return false;
    }
    return true;
}

QNetworkRequest UpdateChecker::makeRequest(const QUrl &url, bool attachToken,
                                           const QString &pinnedIp) const
{
    QUrl actual = url;
    if (!pinnedIp.isEmpty())
        actual.setHost(pinnedIp);
    QNetworkRequest request(actual);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LiteMark/") + currentVersion());
    if (!pinnedIp.isEmpty()) {
        // 用 IP 建连，但 TLS SNI / 证书校验名 / HTTP Host 都钉回原始域名：
        // 绕过被污染的 DNS，但不放松任何 TLS 身份验证。
        request.setPeerVerifyName(url.host());
        request.setRawHeader("Host", url.host().toUtf8());
        // Qt 自定义 Host 头 + HTTP/2 协商会导致部分 CDN 无响应，IP 直连固定走 HTTP/1.1。
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    }
    if (attachToken) {
        // token 只发给 API 原域名；IP 直连重试时不附带 token。
        const QByteArray auth = pinnedIp.isEmpty() ? tokenHeaderFor(url) : QByteArray();
        if (!auth.isEmpty())
            request.setRawHeader("Authorization", auth);
    }
    // Qt 的 NoLessSafeRedirectPolicy 只防 HTTPS→HTTP 降级，跨主机 302 会原样复制
    // Authorization 原始请求头！必须用 ManualRedirectPolicy 逐跳重算 token 再跟随。
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    return request;
}

void UpdateChecker::checkForUpdates()
{
    if (m_checking)
        return;
    if (m_checkReply) {
        disconnect(m_checkReply, nullptr, this, nullptr);
        m_checkReply->abort();
        m_checkReply = nullptr;
    }
    resetReleaseState();
    resetDownloadState(true);

    const QString current = currentVersion();
    if (resolveRepository().isEmpty()) {
        setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：未配置更新源仓库")).arg(current));
        return;
    }
    const QUrl api = releaseApiUrl();
    if (!api.isValid()) {
        setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：更新源地址无效（%2）"))
                          .arg(current, resolveRepository()));
        return;
    }
    if (!isTransportAllowed(api)) {
        setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：%2"))
                          .arg(current, transportErrorMessage(api)));
        return;
    }

    m_checking = true;
    emit stateChanged();
    setStatus(I18n::translate(QStringLiteral("正在检查更新…（当前版本 %1）")).arg(current));
    startCheckRequest(api, 5);
}

void UpdateChecker::startCheckRequest(const QUrl &url, int redirectsLeft, const QString &pinnedIp)
{
    QNetworkRequest request = makeRequest(url, true, pinnedIp);
    request.setRawHeader("Accept", "application/vnd.github+json, application/json");

    QNetworkReply *reply = network()->get(request);
    m_checkReply = reply;
    QTimer::singleShot(15000, reply, [reply] {
        if (reply->isRunning()) {
            reply->setProperty("litemarkTimedOut", true);
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, redirectsLeft, pinnedIp] {
        if (m_checkReply != reply) {
            reply->deleteLater();
            return;
        }
        m_checkReply = nullptr;
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (http == 301 || http == 302 || http == 303 || http == 307 || http == 308) {
            const QUrl loc = reply->header(QNetworkRequest::LocationHeader).toUrl();
            const QUrl next = loc.isValid() ? url.resolved(loc) : QUrl();
            QString reason;
            if (redirectsLeft > 0 && !next.isEmpty()
                && isRedirectAllowed(url, next, &reason)) {
                // 目标地址由 startCheckRequest 内部重新经 makeRequest -> tokenHeaderFor 计算，
                // 跨 host / 跨端口自动不带 Authorization。
                reply->deleteLater();
                startCheckRequest(next, redirectsLeft - 1, next.host() == url.host() ? pinnedIp : QString());
                return;
            }
            reply->deleteLater();
            m_checking = false;
            emit stateChanged();
            if (reason.isEmpty())
                reason = I18n::translate(QStringLiteral("重定向次数过多或地址无效"));
            setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：重定向被拒绝：%2"))
                              .arg(currentVersion(), reason));
            return;
        }
        if (needsDnsFallback(url, pinnedIp, reply->error(), http)) {
            reply->deleteLater();
            const quint64 gen = m_retryGeneration;
            setStatus(I18n::translate(QStringLiteral("检测到本地 DNS 解析异常，正在通过安全备用通道重试…")));
            retryWithDoh(url, [this, url, redirectsLeft, gen](const QString &ip, bool ok) {
                if (gen != m_retryGeneration)
                    return;
                if (ok) {
                    startCheckRequest(url, redirectsLeft, ip);
                } else {
                    m_checking = false;
                    emit stateChanged();
                    setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：Connection refused（域名解析异常，备用解析亦失败）"))
                                      .arg(currentVersion()));
                }
            });
            return;
        }
        handleCheckFinished(reply);
        reply->deleteLater();
    });
}

bool UpdateChecker::needsDnsFallback(const QUrl &url, const QString &pinnedIp,
                                     QNetworkReply::NetworkError err, int httpStatus) const
{
    if (!pinnedIp.isEmpty() || httpStatus > 0)
        return false;
    if (err != QNetworkReply::ConnectionRefusedError && err != QNetworkReply::HostNotFoundError
        && err != QNetworkReply::TimeoutError)
        return false;
    // 只兜底公网 HTTPS；localhost / 127.x / ::1 等本机测试源绝不改写地址。
    if (url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0)
        return false;
    if (isLoopbackHost(url.host()))
        return false;
    if (QHostAddress(url.host()).protocol() != QAbstractSocket::UnknownNetworkLayerProtocol)
        return false;
    // 仅对“已知公共域名被解析到本机回环 / 私网黑洞”或系统连接被拒做兜底，
    // 且仅由真实的非 2xx/3xx 网络错误触发。
    return true;
}

void UpdateChecker::retryWithDoh(const QUrl &url,
                                 const std::function<void(const QString &, bool)> &next)
{
    // 依次尝试 223.5.5.5 / 223.6.6.6（阿里公共 DNS 的固定 IPv4），用 HTTPS + peerVerifyName
    // 钉扎 dns.alidns.com 证书，不依赖可能被污染的本地 DNS。
    const QStringList dohIps = { QStringLiteral("223.5.5.5"), QStringLiteral("223.6.6.6") };
    auto attempt = std::make_shared<std::function<void(int)>>();
    QPointer<UpdateChecker> self(this);
    *attempt = [self, url, dohIps, next, attempt](int idx) {
        if (!self) {
            (*attempt)(-1);
            return;
        }
        if (idx >= dohIps.size()) {
            next(QString(), false);
            return;
        }
        QUrl q(QStringLiteral("https://%1/resolve?name=%2&type=1")
               .arg(dohIps.at(idx), QString::fromUtf8(QUrl::toPercentEncoding(url.host()))));
        QNetworkRequest req(q);
        req.setPeerVerifyName(QStringLiteral("dns.alidns.com"));
        req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        QNetworkReply *reply = self->network()->get(req);
        self->m_retryReply = reply;
        QTimer::singleShot(6000, reply, [reply] {
            if (reply->isRunning())
                reply->abort();
        });
        QObject::connect(reply, &QNetworkReply::finished, self, [self, reply, dohIps, next, attempt, idx] {
            if (self && self->m_retryReply == reply)
                self->m_retryReply = nullptr;
            QByteArray body = reply->error() == QNetworkReply::NoError ? reply->readAll() : QByteArray();
            reply->deleteLater();
            const QJsonObject root = QJsonDocument::fromJson(body).object();
            const QJsonArray ans = root.value(QStringLiteral("Answer")).toArray();
            for (const QJsonValue &v : ans) {
                const QJsonObject o = v.toObject();
                if (o.value(QStringLiteral("type")).toInt() != 1)
                    continue;
                const QString ip = o.value(QStringLiteral("data")).toString().trimmed();
                const QHostAddress ha(ip);
                if (ha.protocol() == QAbstractSocket::IPv4Protocol && !ha.isLoopback()) {
                    next(ip, true);
                    return;
                }
            }
            if (self) {
                (*attempt)(idx + 1);
            }
        });
    };
    (*attempt)(0);
}

void UpdateChecker::handleCheckFinished(QNetworkReply *reply)
{
    m_checking = false;
    emit stateChanged();

    const QString current = currentVersion();
    const QByteArray payload = reply->readAll();
    if (reply->property("litemarkTimedOut").toBool()) {
        setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：请求超时")).arg(current));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString detail = reply->errorString().trimmed();
        if (http == 404) {
            detail = I18n::translate(QStringLiteral("未找到发布信息（仓库不可访问或尚无 Release）"));
        } else if (http > 0) {
            detail = QStringLiteral("HTTP %1：%2").arg(http).arg(detail);
        }
        setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：%2")).arg(current, detail));
        return;
    }
    parseRelease(payload);
}

bool UpdateChecker::selectAssetForPlatform(const QJsonArray &assets, QJsonObject *chosen) const
{
    int bestScore = -1;
    QJsonObject best;
    for (const QJsonValue &value : assets) {
        if (!value.isObject())
            continue;
        const QJsonObject asset = value.toObject();
        const QString name = assetScoreName(asset);
        const QString url = asset.value(QStringLiteral("browser_download_url")).toString();
        const QString apiUrl = asset.value(QStringLiteral("url")).toString();
        if (name.isEmpty() || (url.isEmpty() && apiUrl.isEmpty()))
            continue;
        const QString lower = name.toLower();
        int score = -1;
#ifdef Q_OS_ANDROID
        if (!lower.endsWith(QLatin1String(".apk")))
            continue;
        if (lower.contains(QLatin1String("debug")))
            continue;
        score = 10;
        if (lower.contains(QLatin1String("arm64")))
            score += 30;
        if (lower.contains(QLatin1String("release")))
            score += 20;
#elif defined(Q_OS_WIN)
        if (!lower.endsWith(QLatin1String(".exe")))
            continue;
        if (lower.contains(QLatin1String("portable")))
            continue;
#  if defined(LITEMARK_QT_MAJOR) && LITEMARK_QT_MAJOR == 5
        // Win7 档位（Qt5 构建）只接受 win7 安装包，不回退到 Qt6 包。
        if (!lower.contains(QLatin1String("win7")))
            continue;
#  else
        // Win10/11 档位（Qt6 构建）只接受非 win7 安装包，不回退到 Qt5 包。
        if (lower.contains(QLatin1String("win7")))
            continue;
#  endif
        score = 10;
        if (lower.contains(QLatin1String("setup")))
            score += 20;
#elif defined(Q_OS_MACOS)
        // macOS 只接受通用二进制 zip（用于应用内解压更新）；DMG 留给手动安装，
        // 不会误选 Windows / Android / Win7 的包。
        if (!lower.endsWith(QLatin1String(".zip")))
            continue;
        if (!lower.contains(QLatin1String("macos")) && !lower.contains(QLatin1String("mac-")))
            continue;
        if (lower.contains(QLatin1String("win7")))
            continue;
        score = 10;
        if (lower.contains(QLatin1String("universal")))
            score += 20;
#else
        // Linux 暂未提供自动更新包，避免误选 Windows / Android 包。
        continue;
#endif
        if (score > bestScore) {
            bestScore = score;
            best = asset;
        }
    }
    if (bestScore < 0)
        return false;
    if (chosen)
        *chosen = best;
    return true;
}

void UpdateChecker::parseRelease(const QByteArray &payload)
{
    const QString current = currentVersion();
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：发布信息不是有效的 JSON")).arg(current));
        return;
    }

    QJsonObject release;
    if (doc.isObject()) {
        release = doc.object();
    } else if (doc.isArray()) {
        QString bestTag;
        QJsonObject best;
        for (const QJsonValue &value : doc.array()) {
            if (!value.isObject())
                continue;
            const QJsonObject item = value.toObject();
            if (item.value(QStringLiteral("draft")).toBool()
                || item.value(QStringLiteral("prerelease")).toBool())
                continue;
            const QString tag = item.value(QStringLiteral("tag_name")).toString();
            if (tag.isEmpty())
                continue;
            if (bestTag.isEmpty() || compareVersions(cleanVersion(tag), cleanVersion(bestTag)) > 0) {
                bestTag = tag;
                best = item;
            }
        }
        if (best.isEmpty()) {
            setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：尚未发布可用版本")).arg(current));
            return;
        }
        release = best;
    } else {
        setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：发布信息格式不正确")).arg(current));
        return;
    }

    const QString tag = release.value(QStringLiteral("tag_name")).toString().trimmed().isEmpty()
            ? release.value(QStringLiteral("name")).toString().trimmed()
            : release.value(QStringLiteral("tag_name")).toString().trimmed();
    const QString latest = cleanVersion(tag);
    if (latest.isEmpty() || versionParts(latest).isEmpty()) {
        setStatus(I18n::translate(QStringLiteral("检查更新失败（当前版本 %1）：发布版本号无法识别")).arg(current));
        return;
    }

    m_latestVersion = latest;
    m_releaseTag = tag;
    m_releaseNotes = sanitizeReleaseNotes(release.value(QStringLiteral("body")).toString());
    if (m_releaseNotes.size() > 4000)
        m_releaseNotes = m_releaseNotes.left(4000) + QStringLiteral("…");

    if (compareVersions(latest, current) <= 0) {
        m_hasUpdate = false;
        m_assetName.clear();
        m_assetUrl.clear();
        m_assetApiUrl.clear();
        m_assetDigest.clear();
        m_checksumUrl.clear();
        m_checksumApiUrl.clear();
        m_assetSize = 0;
        emit releaseChanged();
        setStatus(I18n::translate(QStringLiteral("当前版本 %1 已是最新（最新发布 %2）")).arg(current, latest));
        return;
    }

    m_hasUpdate = true;
    const QJsonArray assets = release.value(QStringLiteral("assets")).toArray();
    m_assetDigest.clear();
    m_checksumUrl.clear();
    m_checksumApiUrl.clear();
    m_assetSize = 0;
    QJsonObject chosen;
    if (selectAssetForPlatform(assets, &chosen)) {
        m_assetName = chosen.value(QStringLiteral("name")).toString();
        m_assetUrl = chosen.value(QStringLiteral("browser_download_url")).toString();
        m_assetApiUrl = chosen.value(QStringLiteral("url")).toString();
        m_assetDigest = normalizeDigest(chosen.value(QStringLiteral("digest")).toString());
        m_assetSize = chosen.value(QStringLiteral("size")).toVariant().toLongLong();
    } else {
        m_assetName.clear();
        m_assetUrl.clear();
        m_assetApiUrl.clear();
        m_assetSize = 0;
    }

    // 没有内联 digest 时，找 Release 附带的 SHA256SUMS / checksums 文件（排除 .sig 签名文件）。
    // macOS 构建单独产出 SHA256SUMS-macos.txt，优先选它；其他平台保持原有选择顺序。
    if (m_assetDigest.isEmpty() && !m_assetName.isEmpty()) {
        int bestRank = -1;
        for (const QJsonValue &v : assets) {
            if (!v.isObject())
                continue;
            const QJsonObject a = v.toObject();
            const QString name = a.value(QStringLiteral("name")).toString().trimmed().toLower();
            const bool candidate = name == QLatin1String("sha256sums")
                    || name == QLatin1String("sha256sums.txt")
                    || name == QLatin1String("checksums.txt")
                    || name == QLatin1String("checksums")
                    || (name.startsWith(QLatin1String("sha256sums"))
                        && (name.endsWith(QLatin1String(".txt"))
                            || name.endsWith(QLatin1String(".sha256"))));
            if (!candidate)
                continue;
            int rank = 1;
#ifdef Q_OS_MACOS
            rank = name.contains(QLatin1String("macos")) ? 2 : 0;
#endif
            if (rank <= bestRank)
                continue;
            const QString url = a.value(QStringLiteral("browser_download_url")).toString();
            const QString apiUrl = a.value(QStringLiteral("url")).toString();
            if (url.isEmpty() && apiUrl.isEmpty())
                continue;
            bestRank = rank;
            m_checksumUrl = url;
            m_checksumApiUrl = apiUrl;
        }
    }

    emit releaseChanged();
    if (m_assetUrl.isEmpty()) {
        setStatus(I18n::translate(QStringLiteral("发现新版本 %1（当前版本 %2），但当前平台没有匹配的安装包"))
                          .arg(latest, current));
    } else if (m_assetDigest.isEmpty() && m_checksumUrl.isEmpty()) {
        setStatus(I18n::translate(QStringLiteral(
                          "发现新版本 %1（当前版本 %2），但 Release 缺少 SHA-256 校验信息"
                          "（未提供 asset digest 或 SHA256SUMS.txt），为保证安全暂不可自动下载"))
                          .arg(latest, current));
    } else {
        setStatus(I18n::translate(QStringLiteral("发现新版本 %1（当前版本 %2），可下载更新")).arg(latest, current));
    }
}

bool UpdateChecker::isValidSha256Hex(const QString &hex)
{
    if (hex.size() != 64)
        return false;
    for (const QChar c : hex) {
        const bool ok = (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
                || (c >= QLatin1Char('a') && c <= QLatin1Char('f'))
                || (c >= QLatin1Char('A') && c <= QLatin1Char('F'));
        if (!ok)
            return false;
    }
    return true;
}

QString UpdateChecker::sha256HexForFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray buf;
    buf.resize(1 << 20);
    for (;;) {
        const qint64 n = f.read(buf.data(), buf.size());
        if (n < 0)
            return {};
        if (n == 0)
            break;
        hash.addData(QByteArray::fromRawData(buf.constData(), static_cast<int>(n)));
    }
    if (f.error() != QFileDevice::NoError)
        return {};
    return QString::fromLatin1(hash.result().toHex()).toLower();
}

QString UpdateChecker::findChecksumForFile(const QByteArray &checksums, const QString &fileName)
{
    static const QRegularExpression unixLine(
            QStringLiteral("^([0-9a-fA-F]{64})\\s+\\*?(.+?)\\s*$"));
    static const QRegularExpression bsdLine(
            QStringLiteral("^SHA256\\s*\\((.+)\\)\\s*=\\s*([0-9a-fA-F]{64})\\s*$"),
            QRegularExpression::CaseInsensitiveOption);
    const QString wanted = fileName.trimmed();
    const QString wantedBase = QFileInfo(wanted).fileName();
    QString caseInsensitiveMatch;
    const QStringList lines = QString::fromUtf8(checksums).split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        QString hex;
        QString name;
        const QRegularExpressionMatch m1 = unixLine.match(line);
        if (m1.hasMatch()) {
            hex = m1.captured(1).toLower();
            name = m1.captured(2).trimmed();
        } else {
            const QRegularExpressionMatch m2 = bsdLine.match(line);
            if (!m2.hasMatch())
                continue;
            name = m2.captured(1).trimmed();
            hex = m2.captured(2).toLower();
        }
        if (!isValidSha256Hex(hex) || name.isEmpty())
            continue;
        // 允许清单里写相对路径（./dist/foo.exe）
        const QString entryBase = QFileInfo(name).fileName();
        if (name == wanted || entryBase == wantedBase)
            return hex;
        if (name.compare(wanted, Qt::CaseInsensitive) == 0
            || entryBase.compare(wantedBase, Qt::CaseInsensitive) == 0) {
            if (caseInsensitiveMatch.isEmpty())
                caseInsensitiveMatch = hex;
        }
    }
    return caseInsensitiveMatch;
}

QString UpdateChecker::mirrorRepositoryUrl() const
{
    if (!m_mirrorRepoOverride.trimmed().isEmpty())
        return m_mirrorRepoOverride.trimmed();
#ifdef LITEMARK_UPDATE_MIRROR_REPO
    return QStringLiteral(LITEMARK_UPDATE_MIRROR_REPO).trimmed();
#else
    return QString();
#endif
}

void UpdateChecker::setMirrorRepositoryOverride(const QString &repo)
{
    m_mirrorRepoOverride = repo.trimmed();
}

void UpdateChecker::applySourceAssets(const SourceAssets &s)
{
    m_assetName = s.assetName;
    m_assetUrl = s.assetUrl;
    m_assetApiUrl = s.assetApiUrl;
    m_assetDigest = s.digest;
    m_checksumUrl = s.checksumUrl;
    m_checksumApiUrl = s.checksumApiUrl;
    m_assetSize = s.size;
    emit releaseChanged();
}

void UpdateChecker::downloadFromMirror(bool resumeExisting)
{
    // 保存主源（GitHub）的资产信息，供「重试 GitHub 源」时恢复
    if (!m_mirrorActive) {
        m_primAssets.assetName = m_assetName;
        m_primAssets.assetUrl = m_assetUrl;
        m_primAssets.assetApiUrl = m_assetApiUrl;
        m_primAssets.digest = m_assetDigest;
        m_primAssets.checksumUrl = m_checksumUrl;
        m_primAssets.checksumApiUrl = m_checksumApiUrl;
        m_primAssets.size = m_assetSize;
        m_primAssets.valid = !m_assetUrl.isEmpty() || !m_assetApiUrl.isEmpty();
    }

    // 中止当前下载但保留 .part 供断点续传
    ++m_retryGeneration;
    m_downloadIdleTimer->stop();
    m_speedEmitTimer->stop();
    if (m_retryReply) {
        disconnect(m_retryReply, nullptr, this, nullptr);
        m_retryReply->abort();
        m_retryReply->deleteLater();
        m_retryReply = nullptr;
    }
    if (m_checkReply) {
        disconnect(m_checkReply, nullptr, this, nullptr);
        m_checkReply->abort();
        m_checkReply->deleteLater();
        m_checkReply = nullptr;
    }
    if (m_downloadReply) {
        disconnect(m_downloadReply, nullptr, this, nullptr);
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }
    if (m_downloadFile) {
        m_downloadFile->close();
        m_downloadFile->deleteLater();
        m_downloadFile = nullptr;
    }
    m_downloading = false;
    m_downloadingChecksum = false;
    m_downloadCancelled = false;
    m_downloadFailureReason.clear();
    m_speedBps = 0;
    m_downloadInterrupted = false;
    m_mirrorActive = true;
    emit sourceChanged();

    // GitCode 的 API 对匿名请求有严格 IP 频率限制（429），但
    // https://gitcode.com/<owner>/<repo>/releases/download/<tag>/<fileName>
    // 与 releases/download/<tag>/SHA256SUMS.txt 直链匿名访问不限流且支持 Range。
    // 因此切源时直接按当前 Release 的 tag 与包名拼直链，不走 /releases API！
    QUrl base(mirrorRepositoryUrl());
    QString repoPath = base.path();
    while (repoPath.startsWith(QLatin1Char('/'))) repoPath = repoPath.mid(1);
    while (repoPath.endsWith(QLatin1Char('/'))) repoPath.chop(1);
    if (repoPath.endsWith(QStringLiteral(".git"), Qt::CaseInsensitive)) repoPath.chop(4);

    QString tag = m_releaseTag.trimmed();
    if (tag.isEmpty())
        tag = QStringLiteral("v") + m_latestVersion;
    if (m_latestVersion.isEmpty()) {
        m_downloadInterrupted = false;
        emit downloadChanged();
        setStatus(I18n::translate(QStringLiteral("下载失败：尚未获取到版本信息，请先点「检查更新」")));
        return;
    }

    QString fileName = m_assetName.trimmed();
    if (fileName.isEmpty()) {
#if defined(Q_OS_ANDROID)
        fileName = QStringLiteral("LiteMark-%1-arm64-v8a.apk").arg(m_latestVersion);
#elif defined(Q_OS_MACOS)
        fileName = QStringLiteral("LiteMark-%1-macos-universal.zip").arg(m_latestVersion);
#elif defined(Q_OS_WIN) && defined(LITEMARK_QT_MAJOR) && LITEMARK_QT_MAJOR == 5
        fileName = QStringLiteral("LiteMark-Setup-%1-win7.exe").arg(m_latestVersion);
#else
        fileName = QStringLiteral("LiteMark-Setup-%1.exe").arg(m_latestVersion);
#endif
    }

    QString dlRoot;
    if (base.scheme().compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0
        || base.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0) {
        dlRoot = base.scheme() + QStringLiteral("://") + base.authority() + QStringLiteral("/") + repoPath;
    } else {
        dlRoot = QStringLiteral("https://gitcode.com/") + repoPath;
    }

    // 文件下载直链不走 API：不在下载 URL 上附带任何 token
    SourceAssets mir;
    mir.assetName = fileName;
    mir.assetUrl = dlRoot + QStringLiteral("/releases/download/") + tag + QStringLiteral("/") + fileName;
    mir.checksumUrl = dlRoot + QStringLiteral("/releases/download/") + tag
            + QStringLiteral("/SHA256SUMS.txt");
    // 大小与完整性完全交给下载后的实际字节数 + GitCode 自己的 SHA256SUMS.txt 强校验；
    // 绝不拿 GitHub 的文件大小去卡 GitCode 安装包（两次构建字节数天然不同）。
    mir.size = 0;
    mir.valid = true;
    applySourceAssets(mir);
    m_mirrorActive = true;
    emit sourceChanged();
    downloadCurrentAsset(resumeExisting);
}

void UpdateChecker::retryFromPrimary()
{
    // 先彻底停掉当前可能仍在运行的下载/校验请求（否则 downloadCurrentAsset 会因 m_downloading 直接忽略）
    ++m_retryGeneration;
    m_downloadIdleTimer->stop();
    m_speedEmitTimer->stop();
    if (m_downloadReply) {
        disconnect(m_downloadReply, nullptr, this, nullptr);
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }
    if (m_downloadFile) {
        m_downloadFile->close();
        m_downloadFile->deleteLater();
        m_downloadFile = nullptr;
    }
    m_downloading = false;
    m_downloadingChecksum = false;
    m_downloadCancelled = false;

    m_mirrorActive = false;
    m_downloadInterrupted = false;
    emit sourceChanged();
    if (m_primAssets.valid)
        applySourceAssets(m_primAssets);
    downloadCurrentAsset(true); // resume=true 时主源使用它自己的 .gh.part，不与备用源的断点文件串数据
}

void UpdateChecker::downloadUpdate()
{
    m_mirrorActive = false;
    emit sourceChanged();
    downloadCurrentAsset(false);
}

void UpdateChecker::retryDownload()
{
    if (m_downloading)
        return;
    downloadCurrentAsset(/*resumeExisting*/ true);
}

void UpdateChecker::downloadCurrentAsset(bool resumeExisting)
{
    if (m_downloading)
        return;
    if (!canDownload()) {
        setStatus(I18n::translate(QStringLiteral("下载失败：没有可用的安装包下载地址")));
        return;
    }
    const QUrl url = assetDownloadUrl();
    if (!url.isValid() || url.isEmpty()) {
        setStatus(I18n::translate(QStringLiteral("下载失败：安装包地址无效")));
        return;
    }
    if (!isTransportAllowed(url)) {
        setStatus(I18n::translate(QStringLiteral("下载失败：")) + transportErrorMessage(url));
        return;
    }

    m_downloadIdleTimer->stop();
    m_speedEmitTimer->stop();
    if (m_downloadReply) {
        disconnect(m_downloadReply, nullptr, this, nullptr);
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }
    if (m_downloadFile) {
        m_downloadFile->close();
        m_downloadFile->deleteLater();
        m_downloadFile = nullptr;
    }
    m_downloading = false;
    m_downloadingChecksum = false;
    m_downloadCancelled = false;
    m_downloadFailureReason.clear();
    m_readyToInstall = false;
    m_downloadedPath.clear();
    m_verifiedSha256.clear();
    m_downloadInterrupted = false;
    m_speedBps = 0;
    m_speedSamples.clear();

    // 断点续传：如果 .part 存在且大小在合理范围内，保留它并在 beginPackageDownload 中计算 offset
    const QString oldPart = m_tempPath;
    if (!resumeExisting && !oldPart.isEmpty())
        QFile::remove(oldPart);
    m_tempPath.clear();
    if (!resumeExisting)
        m_progress = 0.0;

    const QString hash = expectedSha256();
    if (!hash.isEmpty()) {
        beginPackageDownload(hash, resumeExisting);
        return;
    }
    startChecksumFetchForCurrentAsset();
}

void UpdateChecker::startChecksumFetchForCurrentAsset()
{
    QUrl sumUrl(m_checksumApiUrl.trimmed());
    bool sumIsApi = !sumUrl.isEmpty() && sumUrl.isValid() && !sumUrl.isRelative();
    if (!sumIsApi) {
        sumUrl = QUrl(m_checksumUrl.trimmed());
        sumIsApi = false;
    }
    if (sumUrl.isEmpty() || !sumUrl.isValid()) {
        setStatus(I18n::translate(QStringLiteral("下载失败：发布页缺少 SHA-256 校验信息，已拒绝下载")));
        return;
    }
    if (!isTransportAllowed(sumUrl)) {
        setStatus(I18n::translate(QStringLiteral("下载失败：校验文件地址不受支持（")) + transportErrorMessage(sumUrl)
                  + QStringLiteral("）"));
        return;
    }

    m_downloading = true;
    m_downloadingChecksum = true;
    m_downloadCancelled = false;
    m_downloadFailureReason.clear();
    m_speedBps = 0;
    emit stateChanged();
    emit downloadChanged();
    setStatus(I18n::translate(QStringLiteral("正在获取 SHA-256 校验信息…")));
    startChecksumRequest(sumUrl, sumIsApi, 5);
}

void UpdateChecker::startChecksumRequest(const QUrl &url, bool apiAccept, int redirectsLeft,
                                         const QString &pinnedIp)
{
    QNetworkRequest req = makeRequest(url, true, pinnedIp);
    if (apiAccept)
        req.setRawHeader("Accept", "application/octet-stream");
    QNetworkReply *reply = network()->get(req);
    m_downloadReply = reply;
    m_downloadIdleTimer->start();

    auto collected = QSharedPointer<QByteArray>::create();
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, collected] {
        if (m_downloadReply != reply) {
            reply->readAll();
            return;
        }
        m_downloadIdleTimer->start();
        collected->append(reply->readAll());
        if (collected->size() > (1 << 20)) {
            m_downloadFailureReason = I18n::translate(QStringLiteral("SHA-256 校验文件异常过大，已拒绝"));
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, collected, url, apiAccept, redirectsLeft, pinnedIp] {
        if (m_downloadReply != reply) {
            reply->deleteLater();
            return;
        }
        m_downloadIdleTimer->stop();
        m_downloadReply = nullptr;

        const bool wasCancelled = m_downloadCancelled;
        const QString localErr = m_downloadFailureReason;

        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (http == 301 || http == 302 || http == 303 || http == 307 || http == 308) {
            const QUrl loc = reply->header(QNetworkRequest::LocationHeader).toUrl();
            const QUrl next = loc.isValid() ? url.resolved(loc) : QUrl();
            QString reason;
            if (!wasCancelled && redirectsLeft > 0 && !next.isEmpty()
                && isRedirectAllowed(url, next, &reason)) {
                reply->deleteLater();
                const bool nextApi = !m_checksumApiUrl.trimmed().isEmpty()
                        && next == QUrl(m_checksumApiUrl.trimmed());
                startChecksumRequest(next, nextApi, redirectsLeft - 1, next.host() == url.host() ? pinnedIp : QString());
                return;
            }
            m_downloading = false;
            m_downloadingChecksum = false;
            m_downloadFailureReason.clear();
            m_downloadCancelled = false;
            emit stateChanged();
            emit downloadChanged();
            if (wasCancelled)
                setStatus(I18n::translate(QStringLiteral("已取消下载")));
            else
                setStatus(I18n::translate(QStringLiteral("下载失败：SHA-256 校验文件重定向被拒绝（%1）"))
                                  .arg(redirectsLeft <= 0 ? I18n::translate(QStringLiteral("重定向次数过多"))
                                                         : (reason.isEmpty() ? I18n::translate(QStringLiteral("地址无效")) : reason)));
            reply->deleteLater();
            return;
        }

        if (!collected->isEmpty() || reply->bytesAvailable() > 0) {
            collected->append(reply->readAll());
        }
        m_downloadCancelled = false;
        m_downloadFailureReason.clear();
        const QString netErr = (reply->error() != QNetworkReply::NoError) ? reply->errorString() : QString();
        reply->deleteLater();

        if (wasCancelled) {
            // 主动取消：清掉 .part 等临时状态并立刻发 downloadCancelled（不弹错误框）。
            resetDownloadState(true);
            setStatus(I18n::translate(QStringLiteral("已取消下载")));
            emit downloadCancelled();
            return;
        }
        if (localErr.isEmpty() && needsDnsFallback(url, pinnedIp, reply->error(), http)) {
            const quint64 gen = m_retryGeneration;
            retryWithDoh(url, [this, url, apiAccept, redirectsLeft, gen, netErr](const QString &ip, bool ok) {
                if (gen != m_retryGeneration)
                    return;
                if (ok) {
                    startChecksumRequest(url, apiAccept, redirectsLeft, ip);
                } else {
                    failDownloadInternal(I18n::translate(QStringLiteral("无法下载 SHA-256 校验文件：%1（备用解析亦失败）")).arg(netErr), true);
                }
            });
            return;
        }
        if (!localErr.isEmpty()) {
            failDownloadInternal(localErr, false);
            return;
        }
        if (!netErr.isEmpty()) {
            failDownloadInternal(I18n::translate(QStringLiteral("无法下载 SHA-256 校验文件：%1")).arg(netErr), true);
            return;
        }
        const QString fileHash = findChecksumForFile(*collected, m_assetName);
        if (fileHash.isEmpty()) {
            failDownloadInternal(I18n::translate(QStringLiteral("校验文件里找不到 %1 的 SHA-256 记录，已拒绝安装")).arg(m_assetName), false);
            return;
        }
        beginPackageDownload(fileHash);
    });
}

void UpdateChecker::beginPackageDownload(const QString &expectedSha256, bool resumePartial)
{
    m_downloadIdleTimer->stop();
    if (m_downloadReply) {
        disconnect(m_downloadReply, nullptr, this, nullptr);
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }
    if (m_downloadFile) {
        m_downloadFile->close();
        m_downloadFile->deleteLater();
        m_downloadFile = nullptr;
    }
    if (!isValidSha256Hex(expectedSha256)) {
        failDownloadInternal(I18n::translate(QStringLiteral("缺少有效的 SHA-256 校验值，已拒绝下载")), false);
        return;
    }

    const QUrl url = assetDownloadUrl();
    if (!url.isValid() || url.isEmpty() || !isTransportAllowed(url)) {
        failDownloadInternal(url.isValid() && !url.isEmpty()
                             ? transportErrorMessage(url)
                             : I18n::translate(QStringLiteral("安装包地址无效")), false);
        return;
    }
    const bool useApiUrl = !m_assetApiUrl.trimmed().isEmpty() && url == QUrl(m_assetApiUrl.trimmed());

    QString fileName = m_assetName.trimmed();
    if (fileName.isEmpty())
        fileName = QFileInfo(url.path()).fileName();
    fileName = QFileInfo(fileName).fileName();
    if (fileName.isEmpty())
        fileName = QStringLiteral("LiteMark-Setup-%1.exe").arg(m_latestVersion);

    const QString dirPath = downloadDirectory();
    if (!QDir().mkpath(dirPath)) {
        failDownloadInternal(I18n::translate(QStringLiteral("无法创建下载目录 %1")).arg(QDir::toNativeSeparators(dirPath)), false);
        return;
    }
    const QString finalPath = QDir(dirPath).absoluteFilePath(fileName);
    // 主源与备用源各自使用独立的断点临时文件：防止两边包字节不同时把断点字节串在一起，
    // 拼出必然校验失败但已下载几十 MB 的混合文件。
    const QString tempPath = finalPath + (m_mirrorActive ? QStringLiteral(".gc.part")
                                                         : QStringLiteral(".gh.part"));

    qint64 offset = 0;
    if (resumePartial && QFileInfo::exists(tempPath)) {
        offset = QFileInfo(tempPath).size();
        if (offset <= 0 || (m_assetSize > 0 && offset >= m_assetSize))
            offset = 0;
    }
    if (offset == 0)
        QFile::remove(tempPath);

    m_tempPath = tempPath;
    m_downloadCancelled = false;
    m_downloadFailureReason.clear();
    m_downloadInterrupted = false;
    m_downloadingChecksum = false;
    m_downloading = true;
    m_speedBps = 0;
    m_speedSamples.clear();
    m_speedSamples.push_back({ QDateTime::currentMSecsSinceEpoch(), 0 });
    m_lastSpeedTickMs = QDateTime::currentMSecsSinceEpoch();
    m_receivedBase = offset;
    m_sessionBytes = 0;
    m_totalBytes = m_assetSize > 0 ? m_assetSize : 0;
    m_progress = (m_totalBytes > 0) ? qBound<qreal>(0.0, static_cast<qreal>(offset) / m_totalBytes, 1.0) : 0.0;

    emit stateChanged();
    emit downloadChanged();
    setStatus(I18n::translate(QStringLiteral("正在下载 %1（%2%）")).arg(fileName)
                  .arg(qRound(m_progress * 100)));
    startPackageRequest(url, tempPath, finalPath, expectedSha256, useApiUrl, 5, QString(), offset);
}

void UpdateChecker::startPackageRequest(const QUrl &url, const QString &tempPath,
                                        const QString &finalPath, const QString &expectedSha256,
                                        bool apiAccept, int redirectsLeft,
                                        const QString &pinnedIp, qint64 resumeOffset)
{
    m_tempPath = tempPath;
    m_downloadFile = new QFile(tempPath);
    if (!m_downloadFile->open(QIODevice::WriteOnly
                              | (resumeOffset > 0 ? QIODevice::Append : QIODevice::Truncate))) {
        const QString err = m_downloadFile->errorString();
        m_downloadFile->close();
        m_downloadFile->deleteLater();
        m_downloadFile = nullptr;
        failDownloadInternal(I18n::translate(QStringLiteral("无法写入 %1（%2）"))
                             .arg(QDir::toNativeSeparators(tempPath), err), false);
        return;
    }
    if (resumeOffset > 0)
        m_downloadFile->seek(resumeOffset);

    QNetworkRequest request = makeRequest(url, true, pinnedIp);
    if (apiAccept)
        request.setRawHeader("Accept", "application/octet-stream");
    if (resumeOffset > 0)
        request.setRawHeader("Range", QByteArray("bytes=") + QByteArray::number(resumeOffset) + "-");

    QNetworkReply *reply = network()->get(request);
    m_downloadReply = reply;
    m_downloadIdleTimer->start();
    m_speedEmitTimer->start();

    // 断点续传协商：在收到响应头（metaDataChanged，先于任何 readyRead）时确认服务端是否真的支持 206。
    // 若我们发了 Range 但服务端回 200（返回全量），立刻把文件截断为 0 并定位到开头，从头写；
    // 若返回 416（本地 .part 比远端还大），交给 finished 分支删 .part 重新下载。
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply, resumeOffset] {
        if (m_downloadReply != reply || !m_downloadFile || !m_downloadFile->isOpen())
            return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (resumeOffset > 0 && code == 200) {
            m_downloadFile->resize(0);
            m_downloadFile->seek(0);
            m_receivedBase = 0;
            m_sessionBytes = 0;
            m_progress = 0.0;
        } else if (resumeOffset > 0 && code == 206) {
            // 确认从断点继续写（文件指针已在 resumeOffset）
        }
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (m_downloadReply != reply) {
            reply->readAll();
            return;
        }
        m_downloadIdleTimer->start();
        if (!m_downloadFile || !m_downloadFile->isOpen())
            return;
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty())
            return;
        if (m_downloadFile->write(chunk) != chunk.size()) {
            m_downloadFailureReason = I18n::translate(QStringLiteral("写入磁盘失败（可能磁盘空间不足）：%1"))
                                              .arg(m_downloadFile->errorString());
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (!m_downloading)
            return;
        m_downloadIdleTimer->start();
        m_sessionBytes = received;
        if (total > 0) {
            const qint64 allTotal = m_receivedBase + total;
            m_totalBytes = allTotal;
            m_progress = qBound<qreal>(0.0, static_cast<qreal>(m_receivedBase + received)
                                              / static_cast<qreal>(allTotal), 1.0);
        } else if (m_totalBytes > 0) {
            m_progress = qBound<qreal>(0.0, static_cast<qreal>(m_receivedBase + received)
                                              / static_cast<qreal>(m_totalBytes), 1.0);
        }
        // 200ms 节流发 downloadChanged，避免小块高频刷新 UI
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        m_speedSamples.push_back({ now, m_sessionBytes });
        if (now - m_lastSpeedTickMs >= 180) {
            m_lastSpeedTickMs = now;
            while (m_speedSamples.size() > 2 && now - m_speedSamples.front().first > 3000)
                m_speedSamples.pop_front();
            if (m_speedSamples.size() >= 2) {
                const qint64 dt = now - m_speedSamples.front().first;
                const qint64 db = m_speedSamples.back().second - m_speedSamples.front().second;
                if (dt >= 150)
                    m_speedBps = db * 1000 / dt;
            }
            emit downloadChanged();
        }
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, url, finalPath, tempPath, expectedSha256, apiAccept, redirectsLeft, pinnedIp, resumeOffset] {
        m_downloadIdleTimer->stop();
        m_speedEmitTimer->stop();
        if (m_downloadReply != reply) {
            reply->deleteLater();
            return;
        }
        m_downloadReply = nullptr;

        QFile *file = m_downloadFile;
        m_downloadFile = nullptr;
        bool ioOk = true;
        if (file) {
            const QByteArray tail = reply->readAll();
            if (!tail.isEmpty() && file->isOpen()
                && file->write(tail) != tail.size()) {
                ioOk = false;
                if (m_downloadFailureReason.isEmpty())
                    m_downloadFailureReason = I18n::translate(QStringLiteral("写入末尾数据失败：%1")).arg(file->errorString());
            }
            if (file->isOpen()) {
                if (!file->flush() || file->error() != QFileDevice::NoError) {
                    ioOk = false;
                    if (m_downloadFailureReason.isEmpty())
                        m_downloadFailureReason = I18n::translate(QStringLiteral("保存文件到磁盘失败（flush）：%1"))
                                                          .arg(file->errorString());
                }
                file->close();
            }
            file->deleteLater();
        }

        const bool wasCancelled = m_downloadCancelled;
        const QString ioFailure = ioOk ? QString() : m_downloadFailureReason;
        m_downloadFailureReason.clear();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

        // 手动跟随重定向
        if (!wasCancelled && httpStatus >= 301 && httpStatus <= 308) {
            const QUrl loc = reply->header(QNetworkRequest::LocationHeader).toUrl();
            const QUrl next = loc.isValid() ? url.resolved(loc) : QUrl();
            QString reason;
            if (redirectsLeft > 0 && !next.isEmpty()
                && isRedirectAllowed(url, next, &reason)) {
                const bool nextApi = !m_assetApiUrl.trimmed().isEmpty()
                        && next == QUrl(m_assetApiUrl.trimmed());
                const qint64 nextOffset = (next.host() == url.host()) ? resumeOffset : 0;
                const qint64 existing = nextOffset > 0 ? QFileInfo(tempPath).size() : 0;
                reply->deleteLater();
                m_downloading = true;
                emit stateChanged();
                startPackageRequest(next, tempPath, finalPath, expectedSha256, nextApi, redirectsLeft - 1,
                                    next.host() == url.host() ? pinnedIp : QString(), existing);
                return;
            }
            m_downloading = false;
            m_downloadingChecksum = false;
            m_progress = 0.0;
            m_speedBps = 0;
            QFile::remove(tempPath);
            emit stateChanged();
            emit downloadChanged();
            setStatus(I18n::translate(QStringLiteral("下载失败：重定向被拒绝（%1）"))
                              .arg(redirectsLeft <= 0 ? I18n::translate(QStringLiteral("重定向次数过多"))
                                                     : (reason.isEmpty() ? I18n::translate(QStringLiteral("地址无效")) : reason)));
            reply->deleteLater();
            return;
        }

        // 校验 Range 416（本地 .part 可能比源文件还大）：删 .part 从头下一次
        if (httpStatus == 416 && !wasCancelled) {
            QFile::remove(tempPath);
            reply->deleteLater();
            m_downloading = false;
            beginPackageDownload(expectedSha256, false);
            return;
        }

        m_downloadCancelled = false;

        if (wasCancelled) {
            QFile::remove(tempPath);
            m_progress = 0.0;
            m_speedBps = 0;
            m_downloadInterrupted = false;
            m_readyToInstall = false;
            m_downloadedPath.clear();
            emit stateChanged();
            emit downloadChanged();
            setStatus(I18n::translate(QStringLiteral("已取消下载")));
            emit downloadCancelled();
            reply->deleteLater();
            return;
        }
        if (!ioFailure.isEmpty()) {
            m_downloading = false;
            m_speedBps = 0;
            failDownloadInternal(ioFailure, false);
            reply->deleteLater();
            return;
        }
        if (reply->error() != QNetworkReply::NoError || (httpStatus > 0 && httpStatus != 200 && httpStatus != 206)) {
            const QString err = (reply->error() != QNetworkReply::NoError)
                    ? reply->errorString().trimmed()
                    : QStringLiteral("HTTP %1").arg(httpStatus);
            if (needsDnsFallback(url, pinnedIp, reply->error(), httpStatus)) {
                reply->deleteLater();
                const quint64 gen = m_retryGeneration;
                setStatus(I18n::translate(QStringLiteral("正在重试连接…")));
                retryWithDoh(url, [this, url, tempPath, finalPath, expectedSha256, apiAccept, redirectsLeft, gen, resumeOffset, err](const QString &ip, bool ok) {
                    if (gen != m_retryGeneration)
                        return;
                    if (ok) {
                        m_downloading = true;
                        m_downloadingChecksum = false;
                        emit stateChanged();
                        const qint64 existing = resumeOffset > 0 ? QFileInfo(tempPath).size() : 0;
                        startPackageRequest(url, tempPath, finalPath, expectedSha256, apiAccept, redirectsLeft, ip, existing);
                    } else {
                        failDownloadInternal(err, true);
                    }
                });
                return;
            }
            // 网络错误 / 超时 / 断流：GitHub 主源保留 .part 并进入「切换备用源」提示，不弹错误框
            failDownloadInternal(err, true);
            reply->deleteLater();
            return;
        }

        m_downloading = false;
        m_speedBps = 0;
        m_downloadInterrupted = false;

        // 1) 文件大小核对（按实际文件字节数核对完整大小）
        const qint64 actualSize = QFileInfo(tempPath).size();
        if (m_assetSize > 0 && actualSize != m_assetSize) {
            QFile::remove(tempPath);
            m_progress = 0.0;
            emit stateChanged();
            emit downloadChanged();
            setStatus(I18n::translate(QStringLiteral("下载失败：安装包大小不符（期望 %1 字节，实际 %2 字节），已删除"))
                              .arg(m_assetSize).arg(actualSize));
            reply->deleteLater();
            return;
        }
        // 2) 流式 SHA-256 强校验
        const QString actualHash = sha256HexForFile(tempPath);
        if (actualHash.isEmpty() || actualHash.compare(expectedSha256, Qt::CaseInsensitive) != 0) {
            QFile::remove(tempPath);
            m_progress = 0.0;
            emit stateChanged();
            emit downloadChanged();
            setStatus(I18n::translate(QStringLiteral("下载失败：安装包 SHA-256 校验不一致，已删除损坏/被篡改的安装包")));
            reply->deleteLater();
            return;
        }

        m_verifiedSha256 = expectedSha256.toLower();
        QFile::remove(finalPath);
        if (!QFile::rename(tempPath, finalPath)) {
            QFile::remove(tempPath);
            m_progress = 0.0;
            emit stateChanged();
            emit downloadChanged();
            setStatus(I18n::translate(QStringLiteral("下载失败：无法保存到 %1")).arg(QDir::toNativeSeparators(finalPath)));
            reply->deleteLater();
            return;
        }
        m_tempPath.clear();
        m_downloadedPath = finalPath;
        m_readyToInstall = true;
        m_progress = 1.0;
        emit stateChanged();
        emit downloadChanged();
        setStatus(I18n::translate(QStringLiteral("更新包已下载并通过 SHA-256 校验：点击“安装”开始安装")));
        reply->deleteLater();
    });
}

void UpdateChecker::failDownloadInternal(const QString &reason, bool isNetworkFailure)
{
    m_downloadIdleTimer->stop();
    m_speedEmitTimer->stop();
    if (m_downloadReply) {
        disconnect(m_downloadReply, nullptr, this, nullptr);
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }
    if (m_downloadFile) {
        m_downloadFile->close();
        m_downloadFile->deleteLater();
        m_downloadFile = nullptr;
    }

    // 只有在主源（GitHub）发生真实“网络中断 / 超时 / 连接失败”时才按断流处理：
    // 保留 .part 进度、不弹错误框、提示切换备用下载源。业务校验失败、磁盘写入错误、
    // 安装包大小不符或备用源本身失败一律走正常报错（删除对应的损坏 .part）。
    const bool treatInterrupted = isNetworkFailure && !m_mirrorActive;

    m_downloading = false;
    m_downloadingChecksum = false;
    m_downloadCancelled = false;
    m_downloadFailureReason.clear();
    m_speedBps = 0;

    if (treatInterrupted) {
        m_downloadInterrupted = true;
        if (m_assetSize > 0 && !m_tempPath.isEmpty()) {
            const qreal sz = QFileInfo(m_tempPath).size();
            if (sz > 0)
                m_progress = qBound<qreal>(0.0, sz / static_cast<qreal>(m_assetSize), 1.0);
        }
        emit stateChanged();
        emit downloadChanged();
        setStatus(I18n::translate(QStringLiteral("当前 GitHub 源连接较慢或已中断，可切换备用下载源下载")));
        return;
    }

    if (!m_tempPath.isEmpty())
        QFile::remove(m_tempPath);
    m_tempPath.clear();
    m_downloadInterrupted = false;
    m_progress = 0.0;
    emit stateChanged();
    emit downloadChanged();
    setStatus(reason.startsWith(I18n::translate(QStringLiteral("下载失败"))) ? reason
                                                           : I18n::translate(QStringLiteral("下载失败：")) + reason);
}

void UpdateChecker::cancelDownload()
{
    if (!m_downloading) {
        if (m_downloadInterrupted) {
            m_downloadInterrupted = false;
            setStatus(I18n::translate(QStringLiteral("已取消下载")));
            emit downloadChanged();
        }
        return;
    }
    m_downloadCancelled = true;
    m_downloadFailureReason.clear();
    // 立即中止并清理全部下载状态（含 DoH 重试中的请求），同步发出 downloadCancelled。
    // 旧实现只调 reply->abort()、等 finished 信号异步收尾，期间 closePolicy 仍是 NoAutoClose、
    // 界面卡在下载态，甚至把上层刚打开的设置抽屉挡住，看起来像是“关不掉 / 又弹出旧窗口”。
    if (m_downloadReply) {
        disconnect(m_downloadReply, nullptr, this, nullptr);
        m_downloadReply->abort();
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
    }
    m_downloadCancelled = false;
    resetDownloadState(true);
    setStatus(I18n::translate(QStringLiteral("已取消下载")));
    emit downloadCancelled();
}

void UpdateChecker::openDownloadFolder()
{
    if (m_downloadedPath.isEmpty())
        return;
    const QString folder = QFileInfo(m_downloadedPath).absolutePath();
#ifndef Q_OS_ANDROID
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
#endif
}

bool UpdateChecker::installUpdate()
{
    if (!readyToInstall())
        return false;
#ifdef Q_OS_ANDROID
    // 安装前再验一次已下载包的 SHA-256，防止下载完成后到点击安装之间文件被替换。
    if (!m_verifiedSha256.isEmpty()) {
        const QString actual = sha256HexForFile(m_downloadedPath);
        if (actual.compare(m_verifiedSha256, Qt::CaseInsensitive) != 0) {
            QFile::remove(m_downloadedPath);
            resetDownloadState(true);
            emit releaseChanged();
            setStatus(I18n::translate(QStringLiteral("安装包在下载后被修改，已删除，请重新下载")));
            return false;
        }
    }
    const QString path = m_downloadedPath;
    QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (ctx.isValid()) {
        const QJniObject jpath = QJniObject::fromString(path);
        // Java launchApkInstaller 接收 Context，返回 0=失败、1=已拉起系统安装器、
        // 2=已跳“允许安装未知应用”设置页（此时授权后还需用户再点一次“安装更新”）。
        const jint result = QJniObject::callStaticMethod<jint>(
                "app/litemark/LiteMark/LiteMarkActivity", "launchApkInstaller",
                "(Landroid/content/Context;Ljava/lang/String;)I",
                ctx.object<jobject>(), jpath.object<jstring>());
        if (result == 2) {
            setStatus(I18n::translate(QStringLiteral("已打开“安装未知应用”授权页；请允许后返回，再点一次「安装更新」")));
        } else if (result == 1) {
            setStatus(I18n::translate(QStringLiteral("已打开系统安装界面")));
        } else {
            setStatus(I18n::translate(QStringLiteral("无法启动安装器，请在系统设置中允许 LiteMark 安装未知应用")));
        }
        return result != 0;
    }
    setStatus(I18n::translate(QStringLiteral("无法启动安装器：缺少 Android 上下文")));
    return false;
#elif defined(Q_OS_WIN)
    // 进入未保存确认弹窗前先验一次哈希，避免已被篡改的包白白触发关窗确认链。
    if (!m_verifiedSha256.isEmpty()
        && sha256HexForFile(m_downloadedPath).compare(m_verifiedSha256, Qt::CaseInsensitive) != 0) {
        QFile::remove(m_downloadedPath);
        resetDownloadState(true);
        setStatus(I18n::translate(QStringLiteral("安装包在下载后被修改，已删除，请重新下载")));
        return false;
    }
    // Windows 不能 QCoreApplication::quit() 强退（会绕过 QML 未保存文档确认导致丢稿），
    // 也不能在这里直接拉安装器（拉起来后用户取消关闭，安装器却还在跑）。
    // 统一发信号给 Main.qml：由 QML 确认所有未保存文档后，在 onClosing 里调 launchInstallerNow()。
    emit requestCloseForInstall();
    return true;
#elif defined(Q_OS_MACOS)
    // macOS 不自动覆盖正在运行的 .app：解压 zip 到下载目录旁的版本文件夹，
    // 在访达中选中新的 LiteMark.app，由用户退出旧版本后拖入「应用程序」替换。
    if (!m_verifiedSha256.isEmpty()
        && sha256HexForFile(m_downloadedPath).compare(m_verifiedSha256, Qt::CaseInsensitive) != 0) {
        QFile::remove(m_downloadedPath);
        resetDownloadState(true);
        setStatus(I18n::translate(QStringLiteral("安装包在下载后被修改，已删除，请重新下载")));
        return false;
    }
    const QString zipPath = m_downloadedPath;
    const QString versionTag = m_latestVersion.isEmpty() ? QStringLiteral("update") : m_latestVersion;
    const QString stagingDir = QDir(QFileInfo(zipPath).absolutePath())
            .absoluteFilePath(QStringLiteral("LiteMark-%1-macos").arg(versionTag));
    QDir(stagingDir).removeRecursively();
    if (!QDir().mkpath(stagingDir)) {
        setStatus(I18n::translate(QStringLiteral("无法创建更新解压目录：%1")).arg(QDir::toNativeSeparators(stagingDir)));
        return false;
    }
    QProcess ditto;
    ditto.start(QStringLiteral("/usr/bin/ditto"),
                { QStringLiteral("-x"), QStringLiteral("-k"), zipPath, stagingDir });
    if (!ditto.waitForStarted(5000) || !ditto.waitForFinished(120000)
        || ditto.exitStatus() != QProcess::NormalExit || ditto.exitCode() != 0) {
        QDir(stagingDir).removeRecursively();
        setStatus(I18n::translate(QStringLiteral("解压更新包失败，请手动打开下载的压缩包")));
        return false;
    }
    QString appPath;
    QDirIterator it(stagingDir, QStringList{ QStringLiteral("*.app") },
                    QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString candidate = it.next();
        if (candidate.endsWith(QStringLiteral(".app"), Qt::CaseInsensitive)) {
            appPath = candidate;
            break;
        }
    }
    if (appPath.isEmpty()) {
        QDir(stagingDir).removeRecursively();
        setStatus(I18n::translate(QStringLiteral("更新包中没有找到 LiteMark.app，请手动打开下载的压缩包")));
        return false;
    }
    if (!QProcess::startDetached(QStringLiteral("/usr/bin/open"),
                                 { QStringLiteral("-R"), appPath })) {
        setStatus(I18n::translate(QStringLiteral("更新包已解压到 %1，但无法打开访达"))
                          .arg(QDir::toNativeSeparators(stagingDir)));
        return false;
    }
    setStatus(I18n::translate(QStringLiteral("已解压并在访达中显示新版本：退出 LiteMark 后把 LiteMark.app 拖入“应用程序”替换旧版本")));
    return true;
#else
    const bool ok = QDesktopServices::openUrl(QUrl::fromLocalFile(m_downloadedPath));
    setStatus(I18n::translate(QStringLiteral("已打开下载的更新包")));
    return ok;
#endif
}

bool UpdateChecker::launchInstallerNow()
{
    if (!readyToInstall())
        return false;
    // 未保存确认弹窗可能停留较久，拉起安装器前最后核对一次哈希。
    if (!m_verifiedSha256.isEmpty()
        && sha256HexForFile(m_downloadedPath).compare(m_verifiedSha256, Qt::CaseInsensitive) != 0) {
        QFile::remove(m_downloadedPath);
        resetDownloadState(true);
        setStatus(I18n::translate(QStringLiteral("安装包在确认期间被修改，已删除，请重新下载")));
        return false;
    }
    const QString path = m_downloadedPath;
#ifdef Q_OS_WIN
    if (!QProcess::startDetached(path, QStringList())) {
        setStatus(I18n::translate(QStringLiteral("无法启动安装程序，请手动运行 %1")).arg(QDir::toNativeSeparators(path)));
        return false;
    }
    setStatus(I18n::translate(QStringLiteral("已启动安装程序，LiteMark 即将退出…")));
    return true;
#elif defined(Q_OS_ANDROID)
    const QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (!ctx.isValid()) {
        setStatus(I18n::translate(QStringLiteral("无法启动安装器：缺少 Android 上下文")));
        return false;
    }
    const QJniObject jpath = QJniObject::fromString(path);
    const jint result = QJniObject::callStaticMethod<jint>(
            "app/litemark/LiteMark/LiteMarkActivity", "launchApkInstaller",
            "(Landroid/content/Context;Ljava/lang/String;)I",
            ctx.object<jobject>(), jpath.object<jstring>());
    if (result == 2)
        setStatus(I18n::translate(QStringLiteral("已打开“安装未知应用”授权页；请允许后返回，再点一次「安装更新」")));
    else if (result == 1)
        setStatus(I18n::translate(QStringLiteral("已打开系统安装界面")));
    else
        setStatus(I18n::translate(QStringLiteral("无法启动安装器，请在系统设置中允许 LiteMark 安装未知应用")));
    return result != 0;
#else
    const bool ok = QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    if (!ok)
        setStatus(I18n::translate(QStringLiteral("无法启动安装程序，请手动运行 %1")).arg(path));
    return ok;
#endif
}

} // namespace LiteMark
