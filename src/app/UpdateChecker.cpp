#include "UpdateChecker.h"

#include "AppInfo.h"
#include "AppSettings.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QSharedPointer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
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
#include <QSettings>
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
    m_downloadIdleTimer->setInterval(30 * 1000);
    connect(m_downloadIdleTimer, &QTimer::timeout, this, [this] {
        if (!m_downloading || !m_downloadReply)
            return;
        m_downloadFailureReason = QStringLiteral("下载超时（30 秒没有收到数据）");
        m_downloadReply->abort();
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

QString UpdateChecker::currentVersion() const
{
    // 测试当前版本号覆盖：避免为了触发更新提示而回退 CMake 的 project(VERSION)。
    const QString env = qEnvironmentVariable("LITEMARK_TEST_CURRENT_VERSION").trimmed();
    if (!env.isEmpty())
        return cleanVersion(env);
#ifdef LITEMARK_TEST_CURRENT_VERSION
    {
        const QString macroVer = QStringLiteral(LITEMARK_TEST_CURRENT_VERSION).trimmed();
        if (!macroVer.isEmpty())
            return cleanVersion(macroVer);
    }
#endif
    return AppInfo::version();
}

QString UpdateChecker::resolveRepository() const
{
    if (!m_repoOverride.trimmed().isEmpty())
        return m_repoOverride.trimmed();
    const QString env = qEnvironmentVariable("LITEMARK_UPDATE_REPO").trimmed();
    if (!env.isEmpty())
        return env;
    const QString fromSettings = AppSettings::instance()->updateRepoSetting();
    if (!fromSettings.isEmpty())
        return fromSettings;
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
    const QString env = qEnvironmentVariable("LITEMARK_UPDATE_TOKEN").trimmed();
    if (!env.isEmpty())
        return env;
    return AppSettings::instance()->updateTokenSetting();
}

QString UpdateChecker::token() const
{
    return resolveToken();
}

void UpdateChecker::setToken(const QString &token)
{
    AppSettings::instance()->setUpdateTokenSetting(token.trimmed());
    emit tokenChanged();
}

bool UpdateChecker::allowInsecureHttp() const
{
    if (qEnvironmentVariable("LITEMARK_UPDATE_ALLOW_HTTP") == QLatin1String("1"))
        return true;
    return AppSettings::instance()->updateAllowHttpSetting();
}

void UpdateChecker::setAllowInsecureHttp(bool allowed)
{
    AppSettings::instance()->setUpdateAllowHttpSetting(allowed);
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
    const int port = base.port(-1);
    const QString authority = port > 0 ? base.host() + QLatin1Char(':') + QString::number(port)
                                       : base.host();
    return QUrl(base.scheme() + QStringLiteral("://") + authority
                + QStringLiteral("/api/v1/repos/") + repoPath
                + QStringLiteral("/releases/latest"));
}

QUrl UpdateChecker::assetDownloadUrl() const
{
    // 优先 API 资产地址（asset.url）：私有仓库的 browser_download_url 经常不能直接带 token 下载，
    // API 地址配合 Accept: application/octet-stream 在 GitHub / Gitea 都能稳定返回二进制。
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
    m_progress = 0.0;
    m_downloadedPath.clear();
    m_verifiedSha256.clear();
    if (removeTemp && !m_tempPath.isEmpty())
        QFile::remove(m_tempPath);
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
        return QStringLiteral("地址无效（%1）").arg(url.toString());
    if (url.scheme().compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("拒绝通过明文 HTTP 访问非本机地址 %1："
                              "如确为局域网自托管仓库测试，请在设置中开启「允许明文 HTTP 更新源」")
                .arg(url.host());
    return QStringLiteral("不支持的非安全协议 %1（仅支持 HTTPS）").arg(url.scheme());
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
            *reason = QStringLiteral("拒绝 HTTPS→HTTP 不安全降级重定向");
        return false;
    }
    if (!to.userInfo().isEmpty()) {
        if (reason)
            *reason = QStringLiteral("拒绝含内嵌账号密码的重定向地址");
        return false;
    }
    return true;
}

QNetworkRequest UpdateChecker::makeRequest(const QUrl &url, bool attachToken) const
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("LiteMark/") + currentVersion());
    if (attachToken) {
        const QByteArray auth = tokenHeaderFor(url);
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
        setStatus(QStringLiteral("检查更新失败（当前版本 %1）：未配置更新源仓库").arg(current));
        return;
    }
    const QUrl api = releaseApiUrl();
    if (!api.isValid()) {
        setStatus(QStringLiteral("检查更新失败（当前版本 %1）：更新源地址无效（%2）")
                          .arg(current, resolveRepository()));
        return;
    }
    if (!isTransportAllowed(api)) {
        setStatus(QStringLiteral("检查更新失败（当前版本 %1）：%2")
                          .arg(current, transportErrorMessage(api)));
        return;
    }

    m_checking = true;
    emit stateChanged();
    setStatus(QStringLiteral("正在检查更新…（当前版本 %1）").arg(current));
    startCheckRequest(api, 5);
}

void UpdateChecker::startCheckRequest(const QUrl &url, int redirectsLeft)
{
    QNetworkRequest request = makeRequest(url, true);
    request.setRawHeader("Accept", "application/vnd.github+json, application/json");

    QNetworkReply *reply = network()->get(request);
    m_checkReply = reply;
    QTimer::singleShot(15000, reply, [reply] {
        if (reply->isRunning()) {
            reply->setProperty("litemarkTimedOut", true);
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, redirectsLeft] {
        if (m_checkReply != reply) {
            reply->deleteLater();
            return;
        }
        m_checkReply = nullptr;
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (http == 301 || http == 302 || http == 303 || http == 307 || http == 308) {
            const QUrl loc = reply->header(QNetworkRequest::LocationHeader).toUrl();
            const QUrl next = loc.isValid() ? reply->url().resolved(loc) : QUrl();
            QString reason;
            if (redirectsLeft > 0 && !next.isEmpty()
                && isRedirectAllowed(url, next, &reason)) {
                // 目标地址由 startCheckRequest 内部重新经 makeRequest -> tokenHeaderFor 计算，
                // 跨 host / 跨端口自动不带 Authorization。
                reply->deleteLater();
                startCheckRequest(next, redirectsLeft - 1);
                return;
            }
            reply->deleteLater();
            m_checking = false;
            emit stateChanged();
            if (reason.isEmpty())
                reason = QStringLiteral("重定向次数过多或地址无效");
            setStatus(QStringLiteral("检查更新失败（当前版本 %1）：重定向被拒绝：%2")
                              .arg(currentVersion(), reason));
            return;
        }
        handleCheckFinished(reply);
        reply->deleteLater();
    });
}

void UpdateChecker::handleCheckFinished(QNetworkReply *reply)
{
    m_checking = false;
    emit stateChanged();

    const QString current = currentVersion();
    const QByteArray payload = reply->readAll();
    if (reply->property("litemarkTimedOut").toBool()) {
        setStatus(QStringLiteral("检查更新失败（当前版本 %1）：请求超时").arg(current));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString detail = reply->errorString().trimmed();
        if (http == 404) {
            detail = QStringLiteral("未找到发布信息（仓库不可访问或尚无 Release）");
        } else if (http > 0) {
            detail = QStringLiteral("HTTP %1：%2").arg(http).arg(detail);
        }
        setStatus(QStringLiteral("检查更新失败（当前版本 %1）：%2").arg(current, detail));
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
        score = 10;
        if (lower.contains(QLatin1String("arm64")))
            score += 30;
        if (lower.contains(QLatin1String("release")))
            score += 20;
        if (lower.contains(QLatin1String("debug")))
            score -= 30;
#elif defined(Q_OS_WIN)
        if (!lower.endsWith(QLatin1String(".exe")))
            continue;
        if (lower.contains(QLatin1String("portable")))
            continue;
        score = 10;
        if (lower.contains(QLatin1String("setup")))
            score += 20;
#  if defined(LITEMARK_QT_MAJOR) && LITEMARK_QT_MAJOR == 5
        if (lower.contains(QLatin1String("win7")))
            score += 40;
        else
            score -= 10;
#  else
        if (lower.contains(QLatin1String("win7")))
            score -= 10;
        else
            score += 40;
#  endif
#else
        // macOS / Linux 暂未提供自动更新包，避免误选 Windows / Android 包。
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
        setStatus(QStringLiteral("检查更新失败（当前版本 %1）：发布信息不是有效的 JSON").arg(current));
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
            setStatus(QStringLiteral("检查更新失败（当前版本 %1）：尚未发布可用版本").arg(current));
            return;
        }
        release = best;
    } else {
        setStatus(QStringLiteral("检查更新失败（当前版本 %1）：发布信息格式不正确").arg(current));
        return;
    }

    const QString tag = release.value(QStringLiteral("tag_name")).toString().trimmed().isEmpty()
            ? release.value(QStringLiteral("name")).toString().trimmed()
            : release.value(QStringLiteral("tag_name")).toString().trimmed();
    const QString latest = cleanVersion(tag);
    if (latest.isEmpty() || versionParts(latest).isEmpty()) {
        setStatus(QStringLiteral("检查更新失败（当前版本 %1）：发布版本号无法识别").arg(current));
        return;
    }

    m_latestVersion = latest;
    m_releaseTag = tag;
    m_releaseNotes = release.value(QStringLiteral("body")).toString().trimmed();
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
        setStatus(QStringLiteral("当前版本 %1 已是最新（最新发布 %2）").arg(current, latest));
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
    if (m_assetDigest.isEmpty() && !m_assetName.isEmpty()) {
        for (const QJsonValue &v : assets) {
            if (!v.isObject())
                continue;
            const QJsonObject a = v.toObject();
            const QString name = a.value(QStringLiteral("name")).toString().trimmed().toLower();
            if (name == QLatin1String("sha256sums") || name == QLatin1String("sha256sums.txt")
                || name == QLatin1String("checksums.txt") || name == QLatin1String("checksums")) {
                m_checksumUrl = a.value(QStringLiteral("browser_download_url")).toString();
                m_checksumApiUrl = a.value(QStringLiteral("url")).toString();
                if (!m_checksumUrl.isEmpty() || !m_checksumApiUrl.isEmpty())
                    break;
            }
        }
    }

    emit releaseChanged();
    if (m_assetUrl.isEmpty()) {
        setStatus(QStringLiteral("发现新版本 %1（当前版本 %2），但当前平台没有匹配的安装包")
                          .arg(latest, current));
    } else if (m_assetDigest.isEmpty() && m_checksumUrl.isEmpty()) {
        setStatus(QStringLiteral("发现新版本 %1（当前版本 %2），但 Release 缺少 SHA-256 校验信息"
                                 "（未提供 asset digest 或 SHA256SUMS.txt），为保证安全暂不可自动下载")
                          .arg(latest, current));
    } else {
        setStatus(QStringLiteral("发现新版本 %1（当前版本 %2），可下载更新").arg(latest, current));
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

void UpdateChecker::downloadUpdate()
{
    if (m_downloading || !canDownload())
        return;
    const QUrl url = assetDownloadUrl();
    if (!url.isValid() || url.isEmpty()) {
        setStatus(QStringLiteral("下载失败：安装包地址无效"));
        return;
    }
    if (!isTransportAllowed(url)) {
        setStatus(QStringLiteral("下载失败：") + transportErrorMessage(url));
        return;
    }

    resetDownloadState(true);

    const QString hash = expectedSha256();
    if (!hash.isEmpty()) {
        beginPackageDownload(hash);
        return;
    }

    // 校验来源优先级：API url > browser_download_url；二者皆空再查 SHA256SUMS 资产。
    QUrl sumUrl(m_checksumApiUrl.trimmed());
    bool sumIsApi = !sumUrl.isEmpty() && sumUrl.isValid() && !sumUrl.isRelative();
    if (!sumIsApi) {
        sumUrl = QUrl(m_checksumUrl.trimmed());
        sumIsApi = false;
    }
    if (sumUrl.isEmpty() || !sumUrl.isValid()) {
        setStatus(QStringLiteral("下载失败：发布页缺少 SHA-256 校验信息（asset digest 与 SHA256SUMS 均无），已拒绝下载"));
        return;
    }
    if (!isTransportAllowed(sumUrl)) {
        setStatus(QStringLiteral("下载失败：校验文件地址不受支持（") + transportErrorMessage(sumUrl)
                  + QStringLiteral("）"));
        return;
    }

    // 先拉取小的 SHA256SUMS 文件（限制最多 1MB，30 秒无数据超时），解析出目标文件的哈希后再下大包。
    m_downloading = true;
    m_downloadingChecksum = true;
    m_downloadCancelled = false;
    m_downloadFailureReason.clear();
    m_progress = 0.0;
    emit stateChanged();
    emit downloadChanged();
    setStatus(QStringLiteral("正在获取 SHA-256 校验信息…"));
    startChecksumRequest(sumUrl, sumIsApi, 5);
}

void UpdateChecker::startChecksumRequest(const QUrl &url, bool apiAccept, int redirectsLeft)
{
    QNetworkRequest req = makeRequest(url, true);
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
            m_downloadFailureReason = QStringLiteral("SHA-256 校验文件异常过大，已拒绝");
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, collected, url, apiAccept, redirectsLeft] {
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
            const QUrl next = loc.isValid() ? reply->url().resolved(loc) : QUrl();
            QString reason;
            if (!wasCancelled && redirectsLeft > 0 && !next.isEmpty()
                && isRedirectAllowed(url, next, &reason)) {
                reply->deleteLater();
                const bool nextApi = !m_checksumApiUrl.trimmed().isEmpty()
                        && next == QUrl(m_checksumApiUrl.trimmed());
                startChecksumRequest(next, nextApi, redirectsLeft - 1);
                return;
            }
            m_downloading = false;
            m_downloadingChecksum = false;
            m_downloadFailureReason.clear();
            m_downloadCancelled = false;
            emit stateChanged();
            emit downloadChanged();
            if (wasCancelled)
                setStatus(QStringLiteral("已取消下载"));
            else
                setStatus(QStringLiteral("下载失败：SHA-256 校验文件重定向被拒绝（%1）")
                                  .arg(redirectsLeft <= 0 ? QStringLiteral("重定向次数过多")
                                                         : (reason.isEmpty() ? QStringLiteral("地址无效") : reason)));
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
            m_downloading = false;
            m_downloadingChecksum = false;
            emit stateChanged();
            emit downloadChanged();
            setStatus(QStringLiteral("已取消下载"));
            return;
        }
        if (!localErr.isEmpty()) {
            failDownload(localErr);
            return;
        }
        if (!netErr.isEmpty()) {
            failDownload(QStringLiteral("无法下载 SHA-256 校验文件：%1").arg(netErr));
            return;
        }
        const QString fileHash = findChecksumForFile(*collected, m_assetName);
        if (fileHash.isEmpty()) {
            failDownload(QStringLiteral("校验文件里找不到 %1 的 SHA-256 记录，已拒绝安装").arg(m_assetName));
            return;
        }
        beginPackageDownload(fileHash);
    });
}

void UpdateChecker::beginPackageDownload(const QString &expectedSha256)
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
        failDownload(QStringLiteral("缺少有效的 SHA-256 校验值，已拒绝下载"));
        return;
    }

    const QUrl url = assetDownloadUrl();
    if (!url.isValid() || url.isEmpty() || !isTransportAllowed(url)) {
        failDownload(url.isValid() && !url.isEmpty()
                             ? transportErrorMessage(url)
                             : QStringLiteral("安装包地址无效"));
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
        failDownload(QStringLiteral("无法创建下载目录 %1").arg(QDir::toNativeSeparators(dirPath)));
        return;
    }
    const QString finalPath = QDir(dirPath).absoluteFilePath(fileName);
    const QString tempPath = finalPath + QStringLiteral(".part");
    QFile::remove(tempPath);
    m_tempPath = tempPath;
    m_downloadCancelled = false;
    m_downloadFailureReason.clear();
    m_downloadingChecksum = false;
    m_downloading = true;
    m_progress = 0.0;
    emit stateChanged();
    emit downloadChanged();
    setStatus(QStringLiteral("正在下载 %1（0%）").arg(fileName));
    startPackageRequest(url, tempPath, finalPath, expectedSha256, useApiUrl, 5);
}

void UpdateChecker::startPackageRequest(const QUrl &url, const QString &tempPath,
                                        const QString &finalPath, const QString &expectedSha256,
                                        bool apiAccept, int redirectsLeft)
{
    m_tempPath = tempPath;
    m_downloadFile = new QFile(tempPath);
    if (!m_downloadFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString err = m_downloadFile->errorString();
        m_downloadFile->close();
        m_downloadFile->deleteLater();
        m_downloadFile = nullptr;
        m_tempPath.clear();
        failDownload(QStringLiteral("无法写入 %1（%2）")
                             .arg(QDir::toNativeSeparators(tempPath), err));
        return;
    }

    QNetworkRequest request = makeRequest(url, true);
    if (apiAccept)
        request.setRawHeader("Accept", "application/octet-stream");

    QNetworkReply *reply = network()->get(request);
    m_downloadReply = reply;
    m_downloadIdleTimer->start();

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
            m_downloadFailureReason = QStringLiteral("写入磁盘失败（可能磁盘空间不足）：%1")
                                              .arg(m_downloadFile->errorString());
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (!m_downloading)
            return;
        m_downloadIdleTimer->start();
        if (total > 0)
            m_progress = qBound<qreal>(0.0, static_cast<qreal>(received) / total, 1.0);
        emit downloadChanged();
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, url, finalPath, tempPath, expectedSha256, redirectsLeft] {
        m_downloadIdleTimer->stop();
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
                    m_downloadFailureReason = QStringLiteral("写入末尾数据失败：%1").arg(file->errorString());
            }
            if (file->isOpen()) {
                if (!file->flush() || file->error() != QFileDevice::NoError) {
                    ioOk = false;
                    if (m_downloadFailureReason.isEmpty())
                        m_downloadFailureReason = QStringLiteral("保存文件到磁盘失败（flush）：%1")
                                                          .arg(file->errorString());
                }
                file->close();
            }
            file->deleteLater();
        }

        const bool wasCancelled = m_downloadCancelled;
        const QString ioFailure = (!ioOk || !m_downloadFailureReason.isEmpty())
                ? m_downloadFailureReason : QString();
        m_downloadFailureReason.clear();

        // 手动跟随重定向（ManualRedirectPolicy 下 3xx 无网络错误，需要在此识别 Location）。
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (!wasCancelled && httpStatus >= 301 && httpStatus <= 308
            && (httpStatus == 301 || httpStatus == 302 || httpStatus == 303
                || httpStatus == 307 || httpStatus == 308)) {
            const QUrl loc = reply->header(QNetworkRequest::LocationHeader).toUrl();
            const QUrl next = loc.isValid() ? reply->url().resolved(loc) : QUrl();
            QString reason;
            if (redirectsLeft > 0 && !next.isEmpty()
                && isRedirectAllowed(url, next, &reason)) {
                QFile::remove(tempPath);
                m_progress = 0.0;
                reply->deleteLater();
                const bool nextApi = !m_assetApiUrl.trimmed().isEmpty()
                        && next == QUrl(m_assetApiUrl.trimmed());
                startPackageRequest(next, tempPath, finalPath, expectedSha256, nextApi, redirectsLeft - 1);
                return;
            }
            m_downloadCancelled = false;
            m_downloading = false;
            m_downloadingChecksum = false;
            m_tempPath.clear();
            m_progress = 0.0;
            m_readyToInstall = false;
            m_downloadedPath.clear();
            QFile::remove(tempPath);
            emit stateChanged();
            emit downloadChanged();
            setStatus(QStringLiteral("下载失败：重定向被拒绝（%1），未生成可安装文件")
                              .arg(redirectsLeft <= 0 ? QStringLiteral("重定向次数过多")
                                                     : (reason.isEmpty() ? QStringLiteral("地址无效") : reason)));
            reply->deleteLater();
            return;
        }

        m_downloadCancelled = false;
        m_downloading = false;
        m_tempPath.clear();

        if (wasCancelled) {
            QFile::remove(tempPath);
            m_progress = 0.0;
            emit stateChanged();
            emit downloadChanged();
            setStatus(QStringLiteral("已取消下载"));
            reply->deleteLater();
            return;
        }
        if (!ioFailure.isEmpty()) {
            QFile::remove(tempPath);
            emit stateChanged();
            emit downloadChanged();
            setStatus(QStringLiteral("下载失败：%1").arg(ioFailure));
            reply->deleteLater();
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            const QString err = reply->errorString().trimmed();
            QFile::remove(tempPath);
            m_progress = 0.0;
            emit stateChanged();
            emit downloadChanged();
            setStatus(QStringLiteral("下载失败：%1").arg(err));
            reply->deleteLater();
            return;
        }

        // 1) 文件大小核对（Release 给了 size 且 > 0 时）
        const qint64 actualSize = QFileInfo(tempPath).size();
        if (m_assetSize > 0 && actualSize != m_assetSize) {
            QFile::remove(tempPath);
            m_progress = 0.0;
            emit stateChanged();
            emit downloadChanged();
            setStatus(QStringLiteral("下载失败：安装包大小不符（期望 %1 字节，实际 %2 字节），已删除")
                              .arg(m_assetSize).arg(actualSize));
            reply->deleteLater();
            return;
        }
        // 2) 流式 SHA-256 强校验（不把整份安装包读进内存）
        const QString actualHash = sha256HexForFile(tempPath);
        if (actualHash.isEmpty() || actualHash.compare(expectedSha256, Qt::CaseInsensitive) != 0) {
            QFile::remove(tempPath);
            m_progress = 0.0;
            emit stateChanged();
            emit downloadChanged();
            setStatus(QStringLiteral("下载失败：安装包 SHA-256 校验不一致，已删除损坏/被篡改的安装包"));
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
            setStatus(QStringLiteral("下载失败：无法保存到 %1").arg(QDir::toNativeSeparators(finalPath)));
            reply->deleteLater();
            return;
        }
        m_downloadedPath = finalPath;
        m_readyToInstall = true;
        m_progress = 1.0;
        emit stateChanged();
        emit downloadChanged();
        setStatus(QStringLiteral("更新包已下载并通过 SHA-256 校验：点击“安装更新”开始安装"));
        reply->deleteLater();
    });
}

void UpdateChecker::failDownload(const QString &reason)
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
    if (!m_tempPath.isEmpty())
        QFile::remove(m_tempPath);
    m_tempPath.clear();
    m_downloading = false;
    m_downloadingChecksum = false;
    m_downloadCancelled = false;
    m_downloadFailureReason.clear();
    m_progress = 0.0;
    emit stateChanged();
    emit downloadChanged();
    setStatus(reason.startsWith(QStringLiteral("下载失败")) ? reason
                                                           : QStringLiteral("下载失败：") + reason);
}

void UpdateChecker::cancelDownload()
{
    if (!m_downloading)
        return;
    m_downloadCancelled = true;
    m_downloadFailureReason.clear();
    if (m_downloadReply) {
        m_downloadReply->abort();
    } else {
        resetDownloadState(true);
        setStatus(QStringLiteral("已取消下载"));
    }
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

void UpdateChecker::installUpdate()
{
    if (!readyToInstall())
        return;
#ifdef Q_OS_ANDROID
    // 安装前再验一次已下载包的 SHA-256，防止下载完成后到点击安装之间文件被替换。
    if (!m_verifiedSha256.isEmpty()) {
        const QString actual = sha256HexForFile(m_downloadedPath);
        if (actual.compare(m_verifiedSha256, Qt::CaseInsensitive) != 0) {
            QFile::remove(m_downloadedPath);
            resetDownloadState(true);
            emit releaseChanged();
            setStatus(QStringLiteral("安装包在下载后被修改，已删除，请重新下载"));
            return;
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
            setStatus(QStringLiteral("已打开“安装未知应用”授权页；请允许后返回，再点一次「安装更新」"));
        } else if (result == 1) {
            setStatus(QStringLiteral("已打开系统安装界面"));
        } else {
            setStatus(QStringLiteral("无法启动安装器，请在系统设置中允许 LiteMark 安装未知应用"));
        }
    } else {
        setStatus(QStringLiteral("无法启动安装器：缺少 Android 上下文"));
    }
#elif defined(Q_OS_WIN)
    // 进入未保存确认弹窗前先验一次哈希，避免已被篡改的包白白触发关窗确认链。
    if (!m_verifiedSha256.isEmpty()
        && sha256HexForFile(m_downloadedPath).compare(m_verifiedSha256, Qt::CaseInsensitive) != 0) {
        QFile::remove(m_downloadedPath);
        resetDownloadState(true);
        setStatus(QStringLiteral("安装包在下载后被修改，已删除，请重新下载"));
        return;
    }
    // Windows 不能 QCoreApplication::quit() 强退（会绕过 QML 未保存文档确认导致丢稿），
    // 也不能在这里直接拉安装器（拉起来后用户取消关闭，安装器却还在跑）。
    // 统一发信号给 Main.qml：由 QML 确认所有未保存文档后，在 onClosing 里调 launchInstallerNow()。
    emit requestCloseForInstall();
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_downloadedPath));
    setStatus(QStringLiteral("已打开下载的更新包"));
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
        setStatus(QStringLiteral("安装包在确认期间被修改，已删除，请重新下载"));
        return false;
    }
    const QString path = m_downloadedPath;
#ifdef Q_OS_WIN
    if (!QProcess::startDetached(path, QStringList())) {
        setStatus(QStringLiteral("无法启动安装程序，请手动运行 %1").arg(QDir::toNativeSeparators(path)));
        return false;
    }
    setStatus(QStringLiteral("已启动安装程序，LiteMark 即将退出…"));
    return true;
#elif defined(Q_OS_ANDROID)
    const QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (!ctx.isValid()) {
        setStatus(QStringLiteral("无法启动安装器：缺少 Android 上下文"));
        return false;
    }
    const QJniObject jpath = QJniObject::fromString(path);
    const jint result = QJniObject::callStaticMethod<jint>(
            "app/litemark/LiteMark/LiteMarkActivity", "launchApkInstaller",
            "(Landroid/content/Context;Ljava/lang/String;)I",
            ctx.object<jobject>(), jpath.object<jstring>());
    if (result == 2)
        setStatus(QStringLiteral("已打开“安装未知应用”授权页；请允许后返回，再点一次「安装更新」"));
    else if (result == 1)
        setStatus(QStringLiteral("已打开系统安装界面"));
    else
        setStatus(QStringLiteral("无法启动安装器，请在系统设置中允许 LiteMark 安装未知应用"));
    return result != 0;
#else
    const bool ok = QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    if (!ok)
        setStatus(QStringLiteral("无法启动安装程序，请手动运行 %1").arg(path));
    return ok;
#endif
}

} // namespace LiteMark
