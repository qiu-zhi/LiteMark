#pragma once

#include <QHash>
#include <QObject>
#include <QReadWriteLock>
#include <QVariantMap>
#include <qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

namespace LiteMark {

// 国际化：语言值 "zh_CN"（简体中文，源语言）/ "zh_TW"（繁體中文）/ "en"（English）。
// 语言本身保存在 AppSettings.language（settings.ini 的 ui/language）。
// QML 文案通过 Tr.t()/Tr.f() 查表；C++ 侧用 I18n::translate()。
class I18n : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString language READ language NOTIFY languageChanged)
    // 当前语言的「简体中文原文 → 译文」映射；简体中文为空表（直接用原文）。
    // QML 的 Tr.t() 会读取它，语言切换时随 languageChanged 通知所有绑定重算。
    Q_PROPERTY(QVariantMap catalog READ catalog NOTIFY languageChanged)

public:
    static I18n *instance();
    static I18n *create(QQmlEngine *qml, QJSEngine *js);
    // 按系统首选界面语言匹配支持的三种语言；识别不到或不是中/英文时回退简体中文。
    static QString detectSystemLanguage();

    // 线程安全：后台导出线程也可能拼提示文案。
    static QString translate(const QString &source);

    QString language() const;
    QVariantMap catalog() const;

    Q_INVOKABLE QString t(const QString &source) const { return translate(source); }

signals:
    void languageChanged();

private:
    explicit I18n(QObject *parent = nullptr);
    void applyLanguage(const QString &language, bool notify);

    mutable QReadWriteLock m_lock;
    QString m_language = QStringLiteral("zh_CN");
    QHash<QString, QString> m_map;
    QVariantMap m_catalog;
};

} // namespace LiteMark