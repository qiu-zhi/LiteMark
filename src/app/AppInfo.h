#pragma once

#include <QObject>
#include <qqmlintegration.h>

namespace LiteMark {

// 构建信息：给「关于」面板用。
// 版本号来自 CMake 的 PROJECT_VERSION（编译期宏），构建日期优先取 exe 的
// 修改时间（运行期），其余编译器 / Qt 信息来自编译期；QML 侧只读。
// 不放进 AppSettings：那是用户可写的设置，混进只读信息会被误当成可改项。
class AppInfo : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString name READ name NOTIFY languageChanged)
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QString tagline READ tagline NOTIFY languageChanged)
    Q_PROPERTY(QString buildDate READ buildDate CONSTANT)
    Q_PROPERTY(QString compiler READ compiler NOTIFY languageChanged)
    Q_PROPERTY(QString qtVersion READ qtVersion CONSTANT)
    Q_PROPERTY(QString architecture READ architecture NOTIFY languageChanged)
    Q_PROPERTY(QString buildType READ buildType CONSTANT)
    Q_PROPERTY(QString system READ system CONSTANT)
    Q_PROPERTY(QString projectUrl READ projectUrl CONSTANT)

public:
    explicit AppInfo(QObject *parent = nullptr);

    static QString name();
    static QString version();
    static QString tagline();
    // 优先取可执行文件修改时间（链接时刻）；取不到时回退到 __DATE__ / __TIME__。
    static QString buildDate();
    static QString compiler();
    static QString qtVersion();
    static QString architecture();
    static QString buildType();
    static QString system();
    // 项目主页：编译期由 CMake 的 LITEMARK_PROJECT_URL 注入（默认沿用更新源仓库），
    // 「关于」面板点击后用系统浏览器打开。
    static QString projectUrl();

signals:
    // 界面语言切换：name / tagline / compiler / architecture 会跟着变。
    void languageChanged();
};

} // namespace LiteMark
