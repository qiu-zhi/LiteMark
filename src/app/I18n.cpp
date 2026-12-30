#include "I18n.h"

#include "AppSettings.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QJSEngine>
#include <QLocale>
#include <QQmlEngine>

namespace LiteMark {

namespace {

QString normalizeLanguage(const QString &language)
{
    if (language == QLatin1String("zh_TW") || language == QLatin1String("en"))
        return language;
    return QStringLiteral("zh_CN");
}

// 把 BCP 47 / POSIX 语言标签映射到支持的三种语言；其他语言与无效标签回退简体中文。
QString languageFromTag(const QString &raw)
{
    QString tag = raw.trimmed();
    tag.replace(QLatin1Char('_'), QLatin1Char('-'));
    tag = tag.toLower();
    if (tag == QLatin1String("zh") || tag.startsWith(QLatin1String("zh-"))) {
        if (tag.contains(QLatin1String("hant"))
                || tag.contains(QLatin1String("-tw"))
                || tag.contains(QLatin1String("-hk"))
                || tag.contains(QLatin1String("-mo"))) {
            return QStringLiteral("zh_TW");
        }
        return QStringLiteral("zh_CN");
    }
    if (tag == QLatin1String("en") || tag.startsWith(QLatin1String("en-")))
        return QStringLiteral("en");
    return QStringLiteral("zh_CN");
}

// 译文以 JSON 对象存放：key 是简体中文原文，value 是对应语言译文。
// 简体中文是源语言，不需要查表。
QHash<QString, QString> loadCatalog(const QString &language)
{
    QHash<QString, QString> map;
    if (language == QLatin1String("zh_CN"))
        return map;
    QFile file(QStringLiteral(":/i18n/%1.json").arg(language));
    if (!file.open(QIODevice::ReadOnly))
        return map;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    const QJsonObject obj = doc.object();
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        if (it.value().isString())
            map.insert(it.key(), it.value().toString());
    }
    return map;
}

} // namespace

I18n::I18n(QObject *parent)
    : QObject(parent)
{
    AppSettings *settings = AppSettings::instance();
    applyLanguage(settings->language(), false);
    connect(settings, &AppSettings::languageChanged, this, [this] {
        applyLanguage(AppSettings::instance()->language(), true);
    });
}

I18n *I18n::instance()
{
    static I18n *s = new I18n;
    return s;
}

I18n *I18n::create(QQmlEngine *, QJSEngine *)
{
    I18n *s = instance();
    QQmlEngine::setObjectOwnership(s, QQmlEngine::CppOwnership);
    return s;
}

QString I18n::detectSystemLanguage()
{
    const QLocale locale = QLocale::system();
    // Windows 上 Qt 5 返回 "zh-CN"/"en-US"，Qt 6 返回 "zh-Hans-CN"/"en-Latn-US"；
    // 都取首选界面语言，识别不到时由 languageFromTag 回退简体中文。
    const QStringList uiLanguages = locale.uiLanguages();
    for (const QString &tag : uiLanguages) {
        if (!tag.trimmed().isEmpty())
            return languageFromTag(tag);
    }
    return languageFromTag(locale.name());
}

QString I18n::translate(const QString &source)
{
    if (source.isEmpty())
        return source;
    I18n *self = instance();
    QReadLocker locker(&self->m_lock);
    if (self->m_map.isEmpty())
        return source;
    const auto it = self->m_map.constFind(source);
    return it == self->m_map.constEnd() ? source : it.value();
}

QString I18n::language() const
{
    QReadLocker locker(&m_lock);
    return m_language;
}

QVariantMap I18n::catalog() const
{
    QReadLocker locker(&m_lock);
    return m_catalog;
}

void I18n::applyLanguage(const QString &language, bool notify)
{
    const QString lang = normalizeLanguage(language);
    QHash<QString, QString> map = loadCatalog(lang);
    QVariantMap catalog;
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        catalog.insert(it.key(), it.value());
    bool changed = false;
    {
        QWriteLocker locker(&m_lock);
        changed = (m_language != lang) || (m_map != map);
        m_language = lang;
        m_map = std::move(map);
        m_catalog = std::move(catalog);
    }
    if (notify && changed)
        emit languageChanged();
}

} // namespace LiteMark