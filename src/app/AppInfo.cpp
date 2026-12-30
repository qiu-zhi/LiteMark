#include "AppInfo.h"

#include "I18n.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QSettings>
#include <QStringList>
#include <QSysInfo>

#if defined(Q_OS_WIN)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace LiteMark {

AppInfo::AppInfo(QObject *parent)
    : QObject(parent)
{
    connect(I18n::instance(), &I18n::languageChanged, this, &AppInfo::languageChanged);
}

QString AppInfo::name()
{
    return I18n::translate(QStringLiteral("轻墨 LiteMark"));
}

QString AppInfo::tagline()
{
    return I18n::translate(QStringLiteral("轻量本地 Markdown 编辑器 · 源码编辑 + 实时预览"));
}

#if defined(Q_OS_WIN)
namespace {

// QSysInfo::prettyProductName() 在 Qt 5.15.2 里只认到 20H2 附近，遇到 Win10 22H2 /
// Win11 会把 build 错映射成 "Windows 10 Version 2009"。改用 ntdll!RtlGetVersion
// 取真实版本号，再结合注册表里的 DisplayVersion（22H2 / 24H2 等）拼出可读名称。
struct WindowsVersion
{
    quint32 major = 0;
    quint32 minor = 0;
    quint32 build = 0;
};

WindowsVersion actualWindowsVersion()
{
    WindowsVersion v;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll)
        return v;
    using RtlGetVersionFn = LONG(WINAPI *)(OSVERSIONINFOW *);
    const auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(
            GetProcAddress(ntdll, "RtlGetVersion"));
    if (!rtlGetVersion)
        return v;
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (rtlGetVersion(&info) == 0) {
        v.major = info.dwMajorVersion;
        v.minor = info.dwMinorVersion;
        v.build = info.dwBuildNumber;
    }
    return v;
}

QString windowsReleaseFallback(quint32 build)
{
    if (build >= 26200)
        return QStringLiteral("25H2");
    if (build >= 26100)
        return QStringLiteral("24H2");
    if (build >= 22631)
        return QStringLiteral("23H2");
    if (build >= 22621)
        return QStringLiteral("22H2");
    if (build >= 22000)
        return QStringLiteral("21H2");
    if (build >= 19045)
        return QStringLiteral("22H2");
    if (build >= 19044)
        return QStringLiteral("21H2");
    if (build >= 19043)
        return QStringLiteral("21H1");
    if (build >= 19042)
        return QStringLiteral("20H2");
    if (build >= 19041)
        return QStringLiteral("2004");
    return {};
}

QString windowsProductName()
{
    const WindowsVersion v = actualWindowsVersion();
    if (v.major == 0)
        return QSysInfo::prettyProductName();

    QSettings reg(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"),
                  QSettings::NativeFormat);
    const QString product = reg.value(QStringLiteral("ProductName")).toString().trimmed();
    const QString display = reg.value(QStringLiteral("DisplayVersion")).toString().trimmed();
    const QString releaseId = reg.value(QStringLiteral("ReleaseId")).toString().trimmed();
    const QString csd = reg.value(QStringLiteral("CSDVersion")).toString().trimmed();

    if (v.major >= 10) {
        QString family;
        if (product.startsWith(QLatin1String("Windows Server"), Qt::CaseInsensitive))
            family = product;
        else
            family = v.build >= 22000 ? QStringLiteral("Windows 11") : QStringLiteral("Windows 10");
        QString release = !display.isEmpty() ? display : releaseId;
        if (release.isEmpty())
            release = windowsReleaseFallback(v.build);
        if (!release.isEmpty())
            return family + QStringLiteral(" Version ") + release;
        return QStringLiteral("%1 (Build %2)").arg(family).arg(v.build);
    }
    if (v.major == 6) {
        QString name;
        if (v.minor == 1)
            name = QStringLiteral("Windows 7");
        else if (v.minor == 2)
            name = QStringLiteral("Windows 8");
        else if (v.minor == 3)
            name = QStringLiteral("Windows 8.1");
        if (!name.isEmpty())
            return csd.isEmpty() ? name : (name + QLatin1Char(' ') + csd);
    }
    return QSysInfo::prettyProductName();
}

} // namespace
#endif

QString AppInfo::version()
{
#ifdef LITEMARK_VERSION
    return QString::fromLatin1(LITEMARK_VERSION);
#else
    return QCoreApplication::applicationVersion();
#endif
}

QString AppInfo::buildDate()
{
    // 优先用可执行文件的修改时间：__DATE__ 是 AppInfo.cpp 的编译时刻，
    // 增量编译时这个文件不会重编，日期会一直停在第一次构建那天。
    // 链接产物每次都会刷新，才是真正的"这次构建"。
    const QFileInfo exe(QCoreApplication::applicationFilePath());
    if (exe.exists()) {
        const QDateTime modified = exe.lastModified();
        if (modified.isValid())
            return modified.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    }

    // 兜底：__DATE__ 的格式是 "Nov 25 2026"，日号个位数时会写成 "Nov  5 2026"
    // （两个空格）。直接按空格切并丢掉空段最稳。
    static const char *const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    const QString date = QString::fromLatin1(__DATE__);
    const QStringList parts = date.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QString time = QString::fromLatin1(__TIME__).left(5);   // hh:mm
    if (parts.size() == 3) {
        int month = 0;
        for (int i = 0; i < 12; ++i) {
            if (parts.at(0) == QLatin1String(months[i])) {
                month = i + 1;
                break;
            }
        }
        if (month > 0) {
            return QStringLiteral("%1-%2-%3 %4")
                    .arg(parts.at(2))
                    .arg(month, 2, 10, QLatin1Char('0'))
                    .arg(parts.at(1).toInt(), 2, 10, QLatin1Char('0'))
                    .arg(time);
        }
    }
    return date + QLatin1Char(' ') + time;
}

QString AppInfo::compiler()
{
#if defined(__clang__)
    return QStringLiteral("Clang %1.%2.%3")
            .arg(__clang_major__)
            .arg(__clang_minor__)
            .arg(__clang_patchlevel__);
#elif defined(__GNUC__)
    QString v = QStringLiteral("GCC %1.%2.%3")
                        .arg(__GNUC__)
                        .arg(__GNUC_MINOR__)
                        .arg(__GNUC_PATCHLEVEL__);
#  if defined(__MINGW64__)
    v += I18n::translate(QStringLiteral(" · MinGW-w64 64 位"));
#  elif defined(__MINGW32__)
    v += I18n::translate(QStringLiteral(" · MinGW 32 位"));
#  endif
    return v;
#elif defined(_MSC_VER)
    return QStringLiteral("MSVC %1").arg(_MSC_VER);
#else
    return I18n::translate(QStringLiteral("未知编译器"));
#endif
}

QString AppInfo::qtVersion()
{
    return QStringLiteral(QT_VERSION_STR);
}

QString AppInfo::architecture()
{
    const QString arch = QSysInfo::buildCpuArchitecture();
    return arch.isEmpty() ? I18n::translate(QStringLiteral("未知架构")) : arch;
}

QString AppInfo::buildType()
{
#ifdef LITEMARK_BUILD_TYPE
    return QString::fromLatin1(LITEMARK_BUILD_TYPE);
#elif defined(NDEBUG)
    return QStringLiteral("Release");
#else
    return QStringLiteral("Debug");
#endif
}

QString AppInfo::system()
{
#if defined(Q_OS_WIN)
    return windowsProductName();
#else
    return QSysInfo::prettyProductName();
#endif
}

QString AppInfo::projectUrl()
{
#ifdef LITEMARK_PROJECT_URL
    return QString::fromLatin1(LITEMARK_PROJECT_URL).trimmed();
#elif defined(LITEMARK_UPDATE_REPO)
    return QString::fromLatin1(LITEMARK_UPDATE_REPO).trimmed();
#else
    return {};
#endif
}

} // namespace LiteMark
