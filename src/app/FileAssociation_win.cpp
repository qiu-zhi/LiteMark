#include "FileAssociation.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QUrl>

#include <vector>

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

namespace LiteMark::FileAssociation {

namespace {

const QString kProgId = QStringLiteral("LiteMark.md");
const QString kClasses = QStringLiteral("Software\\Classes");
// 两个档位（Qt6 / Qt5）统一使用同一个安装标记目录和安装目录，与安装器一致。
const QString kInstallMarkerDirName = QStringLiteral("LiteMark");
const QString kIconBackup = QStringLiteral("Software\\LiteMark\\IconBackup");
const QString kProgIdBackup = QStringLiteral("Software\\LiteMark\\ProgIdBackup");
const QString kProgIdIconBackup = QStringLiteral("Software\\LiteMark\\ProgIdIconBackup");
const QString kRepair = QStringLiteral("Software\\LiteMark\\Repair");

const QStringList &markdownExtensions()
{
    static const QStringList extensions = {
        QStringLiteral("md"), QStringLiteral("markdown"), QStringLiteral("mdown"),
        QStringLiteral("mkd"), QStringLiteral("mdwn")
    };
    return extensions;
}

// 让资源管理器丢掉文件类型与图标的旧缓存。
// ⚠️ 这里只能调 Win32：ie4uinit.exe 是控制台程序，从安装流程里拉起来会闪黑框。
void notifyShellChanged()
{
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

// 从打开命令里取出 exe 路径。命令形如 `"C:\path\app.exe" "%1"` 或 `C:\path\app.exe "%1"`。
QString commandExecutable(const QString &command)
{
    const QString trimmed = command.trimmed();
    if (trimmed.isEmpty())
        return {};
    if (trimmed.startsWith(QLatin1Char('"'))) {
        const int end = trimmed.indexOf(QLatin1Char('"'), 1);
        return end > 1 ? trimmed.mid(1, end - 1) : QString();
    }
    const int space = trimmed.indexOf(QLatin1Char(' '));
    return space > 0 ? trimmed.left(space) : trimmed;
}

// 注册表小工具。之所以不用 QSettings 枚举 OpenWithProgids：那些失效 ProgId
// 在真实机器上常常以 REG_NONE（零长度二进制）残留，QSettings 的枚举在这种
// 值上不可靠，而这类死 ProgId 恰恰是双击弹「打开方式」的直接原因。
class RegKey
{
public:
    RegKey(HKEY root, const QString &path, REGSAM access)
    {
        if (RegOpenKeyExW(root, reinterpret_cast<LPCWSTR>(path.utf16()), 0, access,
                          &m_handle)
            != ERROR_SUCCESS) {
            m_handle = nullptr;
        }
    }
    ~RegKey() { close(); }
    RegKey(const RegKey &) = delete;
    RegKey &operator=(const RegKey &) = delete;

    bool isValid() const { return m_handle != nullptr; }
    HKEY handle() const { return m_handle; }
    void close()
    {
        if (m_handle) {
            RegCloseKey(m_handle);
            m_handle = nullptr;
        }
    }

private:
    HKEY m_handle = nullptr;
};

QStringList regValueNames(HKEY key)
{
    QStringList names;
    if (!key)
        return names;
    std::vector<wchar_t> buf(512);
    for (DWORD index = 0;;) {
        // RegEnumValueW 的 size 参数单位是“字符数”而不是字节数（之前误传 sizeof(buf) = 1024，
        // 超过 512 字符的值名会栈溢出）。值名最长可达 16383 字符，遇到 ERROR_MORE_DATA 扩容后同索引重试。
        DWORD size = static_cast<DWORD>(buf.size());
        buf[0] = L'\0';
        const LONG rc = RegEnumValueW(key, index, buf.data(), &size, nullptr, nullptr,
                                      nullptr, nullptr);
        if (rc == ERROR_NO_MORE_ITEMS)
            break;
        if (rc == ERROR_MORE_DATA) {
            buf.resize(static_cast<size_t>(size) + 16);
            continue;
        }
        if (rc == ERROR_SUCCESS)
            names.append(QString::fromWCharArray(buf.data()));
        // 单条值异常（如并发删除）跳过当前索引继续枚举后面的，不能 break 漏掉全部。
        ++index;
    }
    return names;
}

QStringList regSubKeyNames(HKEY root, const QString &path)
{
    QStringList names;
    RegKey key(root, path, KEY_READ);
    if (!key.isValid())
        return names;
    for (DWORD index = 0;; ++index) {
        wchar_t name[512] = {};
        // 同上：RegEnumKeyExW 要字符数。子键名 Windows 上限 255 字符，512 足够。
        DWORD size = static_cast<DWORD>(sizeof(name) / sizeof(name[0]));
        const LONG rc = RegEnumKeyExW(key.handle(), index, name, &size, nullptr, nullptr,
                                      nullptr, nullptr);
        if (rc == ERROR_NO_MORE_ITEMS)
            break;
        if (rc != ERROR_SUCCESS)
            continue;
        names.append(QString::fromWCharArray(name));
    }
    return names;
}

bool regReadString(HKEY root, const QString &path, const QString &name, QString *value)
{
    RegKey key(root, path, KEY_READ);
    if (!key.isValid())
        return false;
    DWORD type = 0;
    DWORD size = 0;
    if (RegQueryValueExW(key.handle(), reinterpret_cast<LPCWSTR>(name.utf16()), nullptr,
                         &type, nullptr, &size)
        != ERROR_SUCCESS) {
        return false;
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ)
        return false;
    std::wstring buffer(static_cast<size_t>(size) + 2, L'\0');
    if (RegQueryValueExW(key.handle(), reinterpret_cast<LPCWSTR>(name.utf16()), nullptr,
                         &type, reinterpret_cast<LPBYTE>(buffer.data()), &size)
        != ERROR_SUCCESS) {
        return false;
    }
    *value = QString::fromWCharArray(buffer.c_str());
    return true;
}

bool regWriteString(HKEY root, const QString &path, const QString &name, const QString &value)
{
    RegKey key(root, path, KEY_SET_VALUE);
    if (!key.isValid())
        return false;
    const std::wstring data(reinterpret_cast<const wchar_t *>(value.utf16()));
    return RegSetValueExW(key.handle(), reinterpret_cast<LPCWSTR>(name.utf16()), 0, REG_SZ,
                          reinterpret_cast<const BYTE *>(data.c_str()),
                          static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)))
        == ERROR_SUCCESS;
}

bool regCreateKey(HKEY root, const QString &path)
{
    HKEY key = nullptr;
    const LONG rc = RegCreateKeyExW(root, reinterpret_cast<LPCWSTR>(path.utf16()), 0, nullptr,
                                     REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &key,
                                     nullptr);
    if (key)
        RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

void regDeleteValue(HKEY root, const QString &path, const QString &name)
{
    RegKey key(root, path, KEY_SET_VALUE);
    if (key.isValid()) {
        RegDeleteValueW(key.handle(), reinterpret_cast<LPCWSTR>(name.utf16()));
    }
}

void regDeleteTree(HKEY root, const QString &path)
{
    if (path.isEmpty())
        return;
    // 先取一次子键快照再逐个递归：旧实现固定按 index 0 枚举，遇到权限不足删不掉的
    // 子键会在 index 0 上无限循环。RegDeleteTreeW 最后兜底清整棵子树。
    const QStringList children = regSubKeyNames(root, path);
    for (const QString &child : children)
        regDeleteTree(root, path + QLatin1Char('\\') + child);
    RegDeleteTreeW(root, reinterpret_cast<LPCWSTR>(path.utf16()));

    const int slash = path.lastIndexOf(QLatin1Char('\\'));
    if (slash <= 0)
        return;
    RegKey parent(root, path.left(slash), KEY_WRITE);
    if (parent.isValid()) {
        RegDeleteKeyW(parent.handle(),
                      reinterpret_cast<LPCWSTR>(path.mid(slash + 1).utf16()));
    }
}

// OpenWithProgids 的值类型必须是 REG_NONE（零长度二进制），微软文档明确要求；
// QSettings 写空 QString 得到 REG_SZ，类型不对，资源管理器不认。
void regWriteNone(HKEY root, const QString &path, const QString &name)
{
    regCreateKey(root, path);
    RegKey key(root, path, KEY_SET_VALUE);
    if (key.isValid()) {
        RegSetValueExW(key.handle(), reinterpret_cast<LPCWSTR>(name.utf16()), 0, REG_NONE,
                       nullptr, 0);
    }
}

// 读 ProgId 的打开命令：HKCU 覆盖 HKLM。
QString progIdOpenCommand(const QString &progId)
{
    QString command;
    if (regReadString(HKEY_CURRENT_USER,
                      kClasses + QLatin1Char('\\') + progId
                              + QStringLiteral("\\shell\\open\\command"),
                      QString(), &command)) {
        return command;
    }
    regReadString(HKEY_LOCAL_MACHINE,
                  kClasses + QLatin1Char('\\') + progId
                          + QStringLiteral("\\shell\\open\\command"),
                  QString(), &command);
    return command;
}

bool progIdIsDead(const QString &progId)
{
    const QString command = progIdOpenCommand(progId);
    if (command.isEmpty())
        return true;
    const QString exe = commandExecutable(command);
    return exe.isEmpty() || !QFileInfo::exists(exe);
}

// 「打开方式」只应该列出真正的程序。判断依据是后缀是不是可执行文件，而不是某个
// 具体名字 —— 早期测试留下的坏条目可能是任意文件名（例如某个 .txt 被当成程序
// 注册），写死名字永远会漏。
bool looksLikeExecutable(const QString &path)
{
    static const QStringList suffixes = {
        QStringLiteral("exe"), QStringLiteral("com"), QStringLiteral("bat"),
        QStringLiteral("cmd"), QStringLiteral("scr")
    };
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

QString applicationsCommandExecutable(const QString &name)
{
    const QString rel = kClasses + QStringLiteral("\\Applications\\") + name
            + QStringLiteral("\\shell\\open\\command");
    QString command;
    if (!regReadString(HKEY_CURRENT_USER, rel, QString(), &command))
        regReadString(HKEY_LOCAL_MACHINE, rel, QString(), &command);
    return commandExecutable(command);
}

// Applications 下的键名必须是可执行文件名。只清理明确坏掉的条目：
// 1) 键名带路径分隔符；2) 我们自己的历史坏键名（LiteMark.md / *.lmdtest）；
// 3) 以 LiteMark 开头但其打开命令为空或目标 exe 已不存在的死条目。
// 不再对所有 "LiteMark*" 一刀切（避免误删同名前缀的正常软件）。
bool isStaleApplication(const QString &name)
{
    if (name.compare(QStringLiteral("LiteMark.exe"), Qt::CaseInsensitive) == 0)
        return false;
    if (name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char('/')))
        return true;
    if (!name.startsWith(QStringLiteral("LiteMark"), Qt::CaseInsensitive))
        return false;
    if (name.compare(kProgId, Qt::CaseInsensitive) == 0
            || name.endsWith(QStringLiteral(".lmdtest"), Qt::CaseInsensitive))
        return true;
    const QString target = applicationsCommandExecutable(name);
    return target.isEmpty() || !QFileInfo::exists(target);
}

// 清掉历史遗留的坏条目，避免「打开方式」列表越装越多。只清理已确认死掉的项。
void removeStaleEntries()
{
    const QString appsPath = kClasses + QStringLiteral("\\Applications");
    for (const QString &name : regSubKeyNames(HKEY_CURRENT_USER, appsPath)) {
        const QString base = appsPath + QLatin1Char('\\') + name;
        if (isStaleApplication(name))
            regDeleteTree(HKEY_CURRENT_USER, base);
    }
    // 早期测试注册过的扩展名（.lmdtest 之类）或默认 ProgId 指向已不存在的旧轻墨 ProgId 的残留。
    // 只清已死的默认 ProgId 值与死 ProgId 键，绝不删除扩展名下其它子键（如 OpenWithProgids）。
    for (const QString &extKey : regSubKeyNames(HKEY_CURRENT_USER, kClasses)) {
        if (!extKey.startsWith(QLatin1Char('.')))
            continue;
        const QString extPath = kClasses + QLatin1Char('\\') + extKey;
        QString progId;
        if (!regReadString(HKEY_CURRENT_USER, extPath, QString(), &progId))
            continue;
        if (progId.compare(kProgId, Qt::CaseInsensitive) == 0)
            continue;
        const bool knownTestExt = extKey.compare(QStringLiteral(".lmdtest"),
                                                  Qt::CaseInsensitive) == 0;
        if (!knownTestExt) {
            if (!progId.startsWith(QStringLiteral("LiteMark"), Qt::CaseInsensitive))
                continue;
            if (!progIdIsDead(progId))
                continue;
        }
        regDeleteValue(HKEY_CURRENT_USER, extPath, QString());
        if (progId.startsWith(QStringLiteral("LiteMark"), Qt::CaseInsensitive)
                && progIdIsDead(progId)) {
            regDeleteTree(HKEY_CURRENT_USER, kClasses + QLatin1Char('\\') + progId);
        }
    }

    // OpenWithProgids 里指向已卸载程序的死 ProgId：Windows 解析扩展名时命中它，
    // 整条关联就解析失败，退化成弹「打开方式」。HKCU 能删，HKLM 需要管理员权限。
    // 只删除确认已失效的 ProgId（命令为空或目标 exe 不存在），不碰仍存活的别家 ProgId。
    for (const QString &ext : markdownExtensions()) {
        const QString path =
                kClasses + QLatin1Char('\\') + QLatin1Char('.') + ext
                + QStringLiteral("\\OpenWithProgids");
        for (HKEY root : { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE }) {
            RegKey key(root, path, KEY_READ | KEY_SET_VALUE);
            if (!key.isValid())
                continue;
            for (const QString &progId : regValueNames(key.handle())) {
                if (progId.compare(kProgId, Qt::CaseInsensitive) == 0)
                    continue;
                if (progIdIsDead(progId))
                    RegDeleteValueW(key.handle(),
                                    reinterpret_cast<LPCWSTR>(progId.utf16()));
            }
        }
    }

    // FileExts 下的 OpenWithList 记录「最近用过的程序」，正常是一条 exe 路径。
    // 历史测试可能把普通文件（例如某个 .txt）塞了进来，它会在「打开方式 →
    // 更多选项」里多出一行。判定标准是「能不能解析成一个真实存在的可执行文件」。
    // ⚠️ 不能按“含路径分隔符”一刀切：记事本等正常条目也是完整路径。
    for (const QString &ext : markdownExtensions()) {
        const QString fileExts = QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft"
                                                "\\Windows\\CurrentVersion\\Explorer"
                                                "\\FileExts\\.")
                + ext;

        QSettings openWithList(fileExts + QStringLiteral("\\OpenWithList"),
                               QSettings::NativeFormat);
        QSet<QString> kept;
        for (const QString &key : openWithList.childKeys()) {
            if (key.compare(QStringLiteral("MRUList"), Qt::CaseInsensitive) == 0)
                continue;
            const QString value = openWithList.value(key).toString();
            QString path = value;
            if (path.startsWith(QLatin1Char('"'))) {
                const int end = path.indexOf(QLatin1Char('"'), 1);
                path = end > 1 ? path.mid(1, end - 1) : QString();
            } else {
                path = path.section(QLatin1Char(' '), 0, 0);
            }
            // 不带路径的条目（notepad.exe 这种）是合法写法，按 PATH 查找。
            bool stale = false;
            if (path.isEmpty()) {
                stale = true;
            } else if (path.contains(QLatin1Char('\\')) || path.contains(QLatin1Char('/'))) {
                stale = !QFileInfo::exists(path) || !looksLikeExecutable(path);
            } else {
                stale = QStandardPaths::findExecutable(path).isEmpty();
            }
            if (stale) {
                openWithList.remove(key);
            } else {
                kept.insert(key);
            }
        }
        // MRUList 是一串「值名首字母」的排序索引，删掉条目后要把对应字母摘掉。
        // 这里不能再用 contains() 判断：QSettings 在同一个实例里对刚删掉的键仍
        // 返回旧状态，会误删合法字母。kept 是本轮留下的键集合，最可靠。
        QString mru = openWithList.value(QStringLiteral("MRUList")).toString();
        QString filtered;
        for (const QChar ch : mru) {
            if (kept.contains(QString(ch)))
                filtered.append(ch);
        }
        if (filtered != mru)
            openWithList.setValue(QStringLiteral("MRUList"), filtered);
        openWithList.sync();
    }
}

// Windows 10/11 的双击行为由 FileExts\.ext\UserChoice 决定，程序不能改它。
// 但用户可能把 .md 交给了后来卸载的程序（ProgId 的 open command 指向不存在的
// exe），此时双击只会弹「打开方式」。安装侧可控的修复是：不改 UserChoice，
// 只在它指向的 ProgId 已失效时，在 HKCU 写一份同名 ProgId 指向轻墨。
void repairStaleUserChoice(const QString &exe, const QString &iconValue)
{
    QSettings repairBackup(QStringLiteral("HKEY_CURRENT_USER\\") + kRepair,
                           QSettings::NativeFormat);

    for (const QString &ext : markdownExtensions()) {
        QSettings userChoice(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft"
                                            "\\Windows\\CurrentVersion\\Explorer"
                                            "\\FileExts\\.")
                                     + ext + QStringLiteral("\\UserChoice"),
                             QSettings::NativeFormat);
        const QString progId = userChoice.value(QStringLiteral("ProgId")).toString();
        if (progId.isEmpty() || progId.compare(kProgId, Qt::CaseInsensitive) == 0)
            continue;

        // 只在 UserChoice 指向的 ProgId 确实已失效（打开命令为空或目标 exe 不存在，
        // 包括旧轻墨 ProgId 已失效的情况）时才在 HKCU 补同名 ProgId 接管。
        // 若它已经指向我们的 exe（target == ourExe）说明根本不需要接管，绝不改写；
        // 仍存活且指向其它正常程序的 ProgId 也一律不碰。
        const QString command = progIdOpenCommand(progId);
        const QString target = commandExecutable(command);
        const bool needRepair = command.isEmpty() || target.isEmpty()
                || !QFileInfo::exists(target);
        if (!needRepair)
            continue;

        // UserChoice 的 Hash 不动（Windows 不让程序改），但它指向的 ProgId 现在
        // 能真正打开文件了。原打开命令备份下来，卸载时还原。
        if (!command.isEmpty()
            && repairBackup.value(progId + QStringLiteral("/Command")).toString().isEmpty()) {
            repairBackup.setValue(progId + QStringLiteral("/Command"), command);
        }
        const QString progPath = kClasses + QLatin1Char('\\') + progId;
        const QString commandPath = progPath + QStringLiteral("\\shell\\open\\command");

        // 类型名（资源管理器「类型」列）顺手正一下：被接管的 ProgId 上常见的是
        // 空的、别家已卸载程序的旧名字、或轻墨早期写下的 "LiteMark.md" /
        // "轻墨 Markdown 文档"。前三种都归到 LiteMark；别家程序自己的类型名不动。
        {
            QString typeName;
            const bool hasType =
                    regReadString(HKEY_CURRENT_USER, progPath, QString(), &typeName);
            const bool ours = typeName.contains(QStringLiteral("LiteMark"), Qt::CaseInsensitive)
                    || typeName.contains(QStringLiteral("轻墨"));
            if (!hasType || typeName.isEmpty() || ours) {
                regCreateKey(HKEY_CURRENT_USER, progPath);
                regWriteString(HKEY_CURRENT_USER, progPath, QString(),
                               QStringLiteral("LiteMark"));
            }
        }

        // 接管别人 ProgId 的图标前先备份原值，否则卸载后那个 ProgId
        // 会留下轻墨的图标（文件可能还是那个程序打开的）。
        const QString iconKey = progPath + QStringLiteral("\\DefaultIcon");
        QString oldProgIcon;
        const bool hadIcon = regReadString(HKEY_CURRENT_USER, iconKey, QString(), &oldProgIcon);
        const bool backupIcon =
                hadIcon && !oldProgIcon.contains(QStringLiteral("LiteMark"), Qt::CaseInsensitive);
        if (backupIcon) {
            const QString backupKey =
                    kProgIdIconBackup + QLatin1Char('\\') + progId;
            QString already;
            if (!regReadString(HKEY_CURRENT_USER, backupKey, QString(), &already)) {
                regCreateKey(HKEY_CURRENT_USER, backupKey);
                regWriteString(HKEY_CURRENT_USER, backupKey, QString(), oldProgIcon);
            }
        } else {
            // 原来没有图标（或本来就是轻墨的图标）时留标记，卸载时删掉我们写的值，
            // 而不是把它当成用户原有图标保留。
            const QString backupKey = kProgIdIconBackup + QLatin1Char('\\') + progId;
            QString already;
            // 之前装过一轮、已经备份了用户原图标时，绝不能再用 NoIcon 覆盖它。
            if (!regReadString(HKEY_CURRENT_USER, backupKey, QString(), &already)) {
                regCreateKey(HKEY_CURRENT_USER, backupKey);
                regWriteString(HKEY_CURRENT_USER, backupKey, QStringLiteral("NoIcon"),
                               QStringLiteral("1"));
            }
        }

        // 目标 ProgId 可能只有 UserChoice 指向它、连 shell\open\command 键都没有；
        // 只调 regWriteString 会因键不存在而静默失败，双击依旧打不开。
        regCreateKey(HKEY_CURRENT_USER, commandPath);
        regCreateKey(HKEY_CURRENT_USER, iconKey);
        regWriteString(HKEY_CURRENT_USER, commandPath, QString(),
                       QLatin1Char('"') + exe + QStringLiteral("\" \"%1\""));
        regWriteString(HKEY_CURRENT_USER, iconKey, QString(), iconValue);

        // ⚠️ 不能把被接管的 ProgId 写回 <扩展名>\OpenWithProgids：那个子键是
        // 「打开方式」候选列表的来源，多写一条就会在列表里多出一行重复的轻墨。
        // UserChoice 已经指向它，双击时会直接命中。
    }
    repairBackup.sync();
}

QString iconValueFor(const QString &exe)
{
    // 文件图标用随安装包一起装进来的 LiteMark.md.ico（白纸折角 + 亮绿 md 徽标），
    // 没有时退回 exe 自带图标。
    QString iconFile =
            QDir(QFileInfo(exe).absolutePath()).filePath(QStringLiteral("LiteMark.md.ico"));
    if (!QFileInfo::exists(iconFile))
        iconFile = exe;
    return QDir::toNativeSeparators(iconFile) + QStringLiteral(",0");
}

// 把 PE 头的 Subsystem 从 CONSOLE(3) 改成 WINDOWS_GUI(2)。
// QtIFW 的维护工具是从 installerbase 复制的控制台程序，卸载/修复时会被 Windows
// 先建一个控制台窗口再隐藏 —— 表现为卸载时闪一个黑框。
bool patchWindowsSubsystem(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite))
        return false;
    QByteArray bytes = file.readAll();
    if (bytes.size() < 0x100)
        return false;

    const auto read32 = [&bytes](int offset) -> quint32 {
        return static_cast<quint32>(static_cast<quint8>(bytes.at(offset)))
                | (static_cast<quint32>(static_cast<quint8>(bytes.at(offset + 1))) << 8)
                | (static_cast<quint32>(static_cast<quint8>(bytes.at(offset + 2))) << 16)
                | (static_cast<quint32>(static_cast<quint8>(bytes.at(offset + 3))) << 24);
    };
    // 必须先确认 PE 签名：否则对任意文件按偏移写两个字节就会静默破坏文件头。
    if (bytes.at(0) != 'M' || bytes.at(1) != 'Z')
        return false;
    // e_lfanew 在 0x3C。PE32 有 BaseOfData、PE32+ 改成 8 字节 ImageBase，
    // 两者刚好抵消，Subsystem 都在 OptionalHeader 起始 + 68（即 pe + 92）。
    const int peOffset = static_cast<int>(read32(0x3C));
    if (peOffset <= 0 || peOffset + 94 >= bytes.size())
        return false;
    if (bytes.at(peOffset) != 'P' || bytes.at(peOffset + 1) != 'E'
        || bytes.at(peOffset + 2) != 0 || bytes.at(peOffset + 3) != 0) {
        return false;
    }
    const quint16 magic = static_cast<quint8>(bytes.at(peOffset + 24))
            | (static_cast<quint16>(static_cast<quint8>(bytes.at(peOffset + 25))) << 8);
    if (magic != 0x10b && magic != 0x20b)
        return false;
    const int optionalHeader = peOffset + 24;
    const int subsystemOffset = optionalHeader + 68;
    if (subsystemOffset + 1 >= bytes.size())
        return false;
    const quint16 subsystem = static_cast<quint8>(bytes.at(subsystemOffset))
            | (static_cast<quint16>(static_cast<quint8>(bytes.at(subsystemOffset + 1))) << 8);
    if (subsystem == 2)
        return true;
    bytes[subsystemOffset] = 2;
    bytes[subsystemOffset + 1] = 0;
    if (!file.seek(0))
        return false;
    return file.write(bytes) == bytes.size();
}

} // namespace

bool registerMarkdown(const QString &exePath)
{
    const QString exe = QDir::toNativeSeparators(exePath);
    if (exe.isEmpty())
        return false;

    removeStaleEntries();

    const QString iconValue = iconValueFor(exe);
    const QString command = QLatin1Char('"') + exe + QStringLiteral("\" \"%1\"");

    for (const QString &ext : markdownExtensions()) {
        const QString key = kClasses + QLatin1Char('\\') + QLatin1Char('.') + ext;

        // 覆盖之前先把用户原来的默认 ProgId 记下来，卸载时还原 —— 直接改掉
        // 不备份，卸载后 .md 就变成了「没有默认程序」。
        QString previousProgId;
        if (regReadString(HKEY_CURRENT_USER, key, QString(), &previousProgId)
            && !previousProgId.isEmpty()
            && previousProgId.compare(kProgId, Qt::CaseInsensitive) != 0) {
            const QString backupKey =
                    kProgIdBackup + QLatin1Char('\\') + QLatin1Char('.') + ext;
            QString backedUp;
            if (!regReadString(HKEY_CURRENT_USER, backupKey, QString(), &backedUp)) {
                regCreateKey(HKEY_CURRENT_USER, backupKey);
                regWriteString(HKEY_CURRENT_USER, backupKey, QString(), previousProgId);
            }
        }
        regCreateKey(HKEY_CURRENT_USER, key);
        regWriteString(HKEY_CURRENT_USER, key, QString(), kProgId);

        regWriteNone(HKEY_CURRENT_USER, key + QStringLiteral("\\OpenWithProgids"), kProgId);

        // 资源管理器优先使用扩展名键下的 DefaultIcon。只登记 ProgId 的图标时，
        // 已有 UserChoice（例如以前选过 MarkText）的机器仍会显示旧程序的图标，
        // 看起来就是“装了轻墨但 .md 图标没变”。
        const QString extIconKey = key + QStringLiteral("\\DefaultIcon");
        QString oldIcon;
        regReadString(HKEY_CURRENT_USER, extIconKey, QString(), &oldIcon);
        const bool oldIsOurs =
                oldIcon.contains(QStringLiteral("LiteMark.md.ico"), Qt::CaseInsensitive)
                || oldIcon.contains(QStringLiteral("LiteMark.exe"), Qt::CaseInsensitive);
        const QString iconBackupKey =
                kIconBackup + QLatin1Char('\\') + QLatin1Char('.') + ext;
        QString backedUp;
        regReadString(HKEY_CURRENT_USER, iconBackupKey, QString(), &backedUp);
        if (!oldIcon.isEmpty() && !oldIsOurs && backedUp.isEmpty()) {
            regCreateKey(HKEY_CURRENT_USER, iconBackupKey);
            regWriteString(HKEY_CURRENT_USER, iconBackupKey, QString(), oldIcon);
        }
        regCreateKey(HKEY_CURRENT_USER, extIconKey);
        regWriteString(HKEY_CURRENT_USER, extIconKey, QString(), iconValue);
    }

    // ProgId 本体。⚠️ shell\open\command 的默认值就是「双击时的命令行」，
    // 少了它或者写错路径，Windows 找不到处理器，双击直接弹「打开方式」。
    const QString progPath = kClasses + QLatin1Char('\\') + kProgId;
    regCreateKey(HKEY_CURRENT_USER, progPath);
    // 类型名（资源管理器「类型」列显示的就是它）只写 LiteMark：
    // 中文品牌名只留在「关于」里，其它任何露出的地方统一用 LiteMark。
    regWriteString(HKEY_CURRENT_USER, progPath, QString(), QStringLiteral("LiteMark"));
    regCreateKey(HKEY_CURRENT_USER, progPath + QStringLiteral("\\DefaultIcon"));
    regWriteString(HKEY_CURRENT_USER, progPath + QStringLiteral("\\DefaultIcon"), QString(),
                   iconValue);
    regCreateKey(HKEY_CURRENT_USER, progPath + QStringLiteral("\\shell"));
    regWriteString(HKEY_CURRENT_USER, progPath + QStringLiteral("\\shell"), QString(),
                   QStringLiteral("open"));
    regCreateKey(HKEY_CURRENT_USER, progPath + QStringLiteral("\\shell\\open\\command"));
    regWriteString(HKEY_CURRENT_USER, progPath + QStringLiteral("\\shell\\open\\command"),
                   QString(), command);

    // Windows 11 的「设置 → 默认应用」和右键「打开方式」只认登记过的应用：
    // Applications\<exe> 让「打开方式」显示带图标的 LiteMark，
    // Capabilities + RegisteredApplications 让设置页按文件类型列出 LiteMark。
    // 这些只是「可选项」登记，改不改变默认仍由用户在系统界面里决定。
    const QString appKey = kClasses + QStringLiteral("\\Applications\\LiteMark.exe");
    regCreateKey(HKEY_CURRENT_USER, appKey);
    regWriteString(HKEY_CURRENT_USER, appKey, QStringLiteral("FriendlyAppName"),
                   QStringLiteral("LiteMark"));
    regCreateKey(HKEY_CURRENT_USER, appKey + QStringLiteral("\\DefaultIcon"));
    regWriteString(HKEY_CURRENT_USER, appKey + QStringLiteral("\\DefaultIcon"), QString(),
                   iconValue);
    regCreateKey(HKEY_CURRENT_USER, appKey + QStringLiteral("\\shell\\open\\command"));
    regWriteString(HKEY_CURRENT_USER, appKey + QStringLiteral("\\shell\\open\\command"),
                   QString(), command);
    // SupportedTypes 与 Capabilities\FileAssociations 都是“父键下的 REG_SZ 值”，
    // 值名是 .md 这类扩展名（不能建成 .md 子键！Windows 只枚举值，不认子键）。
    // 顺手清理旧版本误建成同名子键的残留。
    const QString supportedKey = appKey + QStringLiteral("\\SupportedTypes");
    regCreateKey(HKEY_CURRENT_USER, supportedKey);
    for (const QString &ext : markdownExtensions()) {
        const QString sub = supportedKey + QLatin1Char('\\') + QLatin1Char('.') + ext;
        regDeleteTree(HKEY_CURRENT_USER, sub);
        regWriteString(HKEY_CURRENT_USER, supportedKey, QLatin1Char('.') + ext, kProgId);
    }

    const QString caps = QStringLiteral("Software\\LiteMark\\Capabilities");
    regCreateKey(HKEY_CURRENT_USER, caps);
    regWriteString(HKEY_CURRENT_USER, caps, QStringLiteral("ApplicationName"),
                   QStringLiteral("LiteMark"));
    regWriteString(HKEY_CURRENT_USER, caps, QStringLiteral("ApplicationDescription"),
                   QStringLiteral("Lightweight local Markdown editor"));
    const QString fileAssocKey = caps + QStringLiteral("\\FileAssociations");
    regCreateKey(HKEY_CURRENT_USER, fileAssocKey);
    for (const QString &ext : markdownExtensions()) {
        const QString sub = fileAssocKey + QLatin1Char('\\') + QLatin1Char('.') + ext;
        regDeleteTree(HKEY_CURRENT_USER, sub);
        regWriteString(HKEY_CURRENT_USER, fileAssocKey, QLatin1Char('.') + ext, kProgId);
    }
    regWriteString(HKEY_CURRENT_USER, QStringLiteral("Software\\RegisteredApplications"),
                   QStringLiteral("LiteMark"),
                   QStringLiteral("Software\\LiteMark\\Capabilities"));

    repairStaleUserChoice(exe, iconValue);
    notifyShellChanged();

    // 自检：ProgId 的打开命令必须真的写进去了，否则双击只会弹「打开方式」。
    QString written;
    return regReadString(HKEY_CURRENT_USER,
                         progPath + QStringLiteral("\\shell\\open\\command"), QString(),
                         &written)
            && written.contains(exe, Qt::CaseInsensitive);
}

bool unregisterMarkdown()
{
    for (const QString &ext : markdownExtensions()) {
        const QString key = kClasses + QLatin1Char('\\') + QLatin1Char('.') + ext;
        const QString iconBackupKey = kIconBackup + QLatin1Char('\\') + QLatin1Char('.') + ext;
        const QString progIdBackupKey =
                kProgIdBackup + QLatin1Char('\\') + QLatin1Char('.') + ext;

        // 图标：只还原仍指向轻墨的值，避免误删用户后来改的图标。
        QString backup;
        const bool hasBackup = regReadString(HKEY_CURRENT_USER, iconBackupKey, QString(), &backup);
        QString icon;
        if (regReadString(HKEY_CURRENT_USER, key + QStringLiteral("\\DefaultIcon"), QString(),
                          &icon)
            && icon.contains(QStringLiteral("LiteMark"), Qt::CaseInsensitive)) {
            if (hasBackup) {
                regWriteString(HKEY_CURRENT_USER, key + QStringLiteral("\\DefaultIcon"),
                               QString(), backup);
            } else {
                regDeleteValue(HKEY_CURRENT_USER, key + QStringLiteral("\\DefaultIcon"),
                               QString());
            }
        }

        QString current;
        if (regReadString(HKEY_CURRENT_USER, key, QString(), &current)
            && current.compare(kProgId, Qt::CaseInsensitive) == 0) {
            QString backedUpProgId;
            if (regReadString(HKEY_CURRENT_USER, progIdBackupKey, QString(), &backedUpProgId)
                && !backedUpProgId.isEmpty()) {
                regWriteString(HKEY_CURRENT_USER, key, QString(), backedUpProgId);
            } else {
                regDeleteValue(HKEY_CURRENT_USER, key, QString());
            }
        }
        regDeleteValue(HKEY_CURRENT_USER, key + QStringLiteral("\\OpenWithProgids"), kProgId);
        regDeleteTree(HKEY_CURRENT_USER, iconBackupKey);
        regDeleteTree(HKEY_CURRENT_USER, progIdBackupKey);
    }

    // 轻墨自己的 ProgId 和应用登记。留着它们会让卸载后的 .md 指向一个
    // 不存在的程序，双击又变成「打开方式」。
    regDeleteTree(HKEY_CURRENT_USER, kClasses + QLatin1Char('\\') + kProgId);
    regDeleteTree(HKEY_CURRENT_USER,
                  kClasses + QStringLiteral("\\Applications\\LiteMark.exe"));
    regDeleteTree(HKEY_CURRENT_USER, QStringLiteral("Software\\LiteMark\\Capabilities"));
    regDeleteValue(HKEY_CURRENT_USER, QStringLiteral("Software\\RegisteredApplications"),
                   QStringLiteral("LiteMark"));

    // 还原被接管的孤立 ProgId 的原始打开命令（装轻墨时把它指向了轻墨）。
    for (const QString &stale : regSubKeyNames(HKEY_CURRENT_USER, kRepair)) {
        QString command;
        if (regReadString(HKEY_CURRENT_USER, kRepair + QLatin1Char('\\') + stale,
                          QStringLiteral("Command"), &command)
            && !command.isEmpty()) {
            const QString commandKey = kClasses + QLatin1Char('\\') + stale
                    + QStringLiteral("\\shell\\open\\command");
            regCreateKey(HKEY_CURRENT_USER, commandKey);
            regWriteString(HKEY_CURRENT_USER, commandKey, QString(), command);
        }
        regDeleteTree(HKEY_CURRENT_USER, kRepair + QLatin1Char('\\') + stale);
    }

    // 同样还原被接管的 ProgId 图标。
    for (const QString &progId : regSubKeyNames(HKEY_CURRENT_USER, kProgIdIconBackup)) {
        QString icon;
        const QString backupKey = kProgIdIconBackup + QLatin1Char('\\') + progId;
        const QString iconKey =
                kClasses + QLatin1Char('\\') + progId + QStringLiteral("\\DefaultIcon");
        if (regReadString(HKEY_CURRENT_USER, backupKey, QString(), &icon) && !icon.isEmpty()) {
            regCreateKey(HKEY_CURRENT_USER, iconKey);
            regWriteString(HKEY_CURRENT_USER, iconKey, QString(), icon);
        } else {
            QString noIcon;
            if (regReadString(HKEY_CURRENT_USER, backupKey, QStringLiteral("NoIcon"), &noIcon)
                && noIcon == QLatin1String("1")) {
                regDeleteValue(HKEY_CURRENT_USER, iconKey, QString());
            }
        }
        regDeleteTree(HKEY_CURRENT_USER, backupKey);
    }

    regDeleteTree(HKEY_CURRENT_USER, kIconBackup);
    regDeleteTree(HKEY_CURRENT_USER, kProgIdBackup);
    regDeleteTree(HKEY_CURRENT_USER, kProgIdIconBackup);
    regDeleteTree(HKEY_CURRENT_USER, kRepair);

    // 安装标记：下次启动安装器时它就是「已安装」的依据，卸载后必须清掉。
    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    if (!localAppData.isEmpty()) {
        const QString markerDir = QDir(localAppData).filePath(kInstallMarkerDirName);
        QFile::remove(QDir(markerDir).filePath(QStringLiteral("install.txt")));
        QDir(markerDir).rmdir(markerDir);
    }

    notifyShellChanged();
    return true;
}

bool pruneEmptyDirectory(const QString &path)
{
    QDir dir(path);
    const QFileInfoList subdirs = dir.entryInfoList(
            QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System | QDir::NoSymLinks);
    for (const QFileInfo &sub : subdirs)
        pruneEmptyDirectory(sub.absoluteFilePath());
    if (dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).isEmpty())
        return QDir().rmdir(path);
    return false;
}

// 覆盖安装跨档位（Qt6 ↔ Qt5）时，QtIFW 只会覆盖同名文件，不会清掉上一档位
// 独有的运行库和 QML 插件（Qt6 的 qml/、Qt5 的 QtQuick.2/ 等），混在一起会
// 让新程序启动即报 invalid metadata / invalid version。这里按新包自带的
// runtime-manifest.txt 清理旧档位残留：只动运行时目录与 Qt 运行库根文件，
// settings.ini、workspaces、fonts、backgrounds 以及维护工具文件都不会碰。
void removeStaleRuntimeFiles(const QString &installDir)
{
    QDir root(installDir);
    QFile manifest(root.filePath(QStringLiteral("runtime-manifest.txt")));
    if (!manifest.open(QIODevice::ReadOnly | QIODevice::Text))
        return;

    QSet<QString> shipped;
    shipped.insert(QStringLiteral("runtime-manifest.txt"));
    while (!manifest.atEnd()) {
        const QString line = QString::fromUtf8(manifest.readLine()).trimmed();
        if (!line.isEmpty()) {
            shipped.insert(QString(line).replace(QLatin1Char('\\'), QLatin1Char('/')).toLower());
        }
    }
    manifest.close();
    if (shipped.size() <= 1)
        return;

    static const QStringList runtimeDirs = {
        QStringLiteral("qml"), QStringLiteral("qt"), QStringLiteral("qtquick"),
        QStringLiteral("qtquick.2"), QStringLiteral("qtqml"), QStringLiteral("platforms"),
        QStringLiteral("imageformats"), QStringLiteral("iconengines"), QStringLiteral("generic"),
        QStringLiteral("networkinformation"), QStringLiteral("platforminputcontexts"),
        QStringLiteral("qmltooling"), QStringLiteral("multimedia"),
        QStringLiteral("vectorimageformats"), QStringLiteral("styles"), QStringLiteral("tls")
    };
    const QFileInfoList dirs = root.entryInfoList(
            QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System | QDir::NoSymLinks);
    for (const QFileInfo &entry : dirs) {
        if (!runtimeDirs.contains(entry.fileName().toLower()))
            continue;
        QDirIterator it(entry.absoluteFilePath(),
                        QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = it.next();
            const QString rel = root.relativeFilePath(file)
                    .replace(QLatin1Char('\\'), QLatin1Char('/')).toLower();
            if (!shipped.contains(rel))
                QFile::remove(file);
        }
        pruneEmptyDirectory(entry.absoluteFilePath());
    }

    static const QStringList rootRuntimePatterns = {
        QStringLiteral("qt5*.dll"), QStringLiteral("qt6*.dll"),
        QStringLiteral("avcodec*.dll"), QStringLiteral("avformat*.dll"),
        QStringLiteral("avutil*.dll"), QStringLiteral("swresample*.dll"),
        QStringLiteral("swscale*.dll"), QStringLiteral("avfilter*.dll"),
        QStringLiteral("opengl32sw.dll"), QStringLiteral("d3dcompiler_47.dll"),
        QStringLiteral("libegl.dll"), QStringLiteral("libglesv2.dll"),
        QStringLiteral("libgcc_s_seh-1.dll"), QStringLiteral("libstdc++-6.dll"),
        QStringLiteral("libwinpthread-1.dll"), QStringLiteral("concrt140.dll"),
        QStringLiteral("msvcp140*.dll"), QStringLiteral("vcruntime140*.dll"),
        QStringLiteral("vcomp140.dll"), QStringLiteral("icu*.dll"),
        // Qt5 档位随包带的 OpenSSL 1.1.1（HTTPS 远程图片用）；切回 Qt6 时清掉。
        QStringLiteral("libssl*.dll"), QStringLiteral("libcrypto*.dll")
    };
    const QFileInfoList files = root.entryInfoList(
            QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks);
    for (const QFileInfo &entry : files) {
        const QString name = entry.fileName().toLower();
        if (shipped.contains(name))
            continue;
        bool stale = false;
        for (const QString &pattern : rootRuntimePatterns) {
            if (QDir::match(pattern, name)) {
                stale = true;
                break;
            }
        }
        if (stale)
            QFile::remove(entry.absoluteFilePath());
    }
}

bool finishInstallation(const QString &installDir, bool registerAssociation)
{
    const QString dir = QDir::toNativeSeparators(installDir);

    // 0) 安装收尾时清掉另一档位（Qt6 ↔ Qt5）残留的运行库和插件。
    removeStaleRuntimeFiles(dir);

    // 1) 安装标记：%LOCALAPPDATA%\LiteMark\install.txt，一行「版本|安装目录」。
    //    安装器下次启动用它判断“是否装过”，整个过程不需要起任何进程。
    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    if (!localAppData.isEmpty()) {
        const QString markerDir = QDir(localAppData).filePath(kInstallMarkerDirName);
        if (QDir().mkpath(markerDir)) {
            QFile marker(QDir(markerDir).filePath(QStringLiteral("install.txt")));
            if (marker.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                marker.write((QCoreApplication::applicationVersion() + QLatin1Char('|') + dir
                              + QLatin1Char('\n'))
                                     .toUtf8());
            }
        }
    }

    // 2) 维护工具改成 GUI 子系统，卸载时不再闪黑框。
    patchWindowsSubsystem(QDir(dir).filePath(QStringLiteral("LiteMarkMaintenance.exe")));

    // 3) 上次没装完留下的 .tmpUpdate（IFW 替换占用中的文件时留的）清掉。
    for (const QString &name :
         QDir(dir).entryList({ QStringLiteral("*.tmpUpdate") }, QDir::Files)) {
        QFile::remove(QDir(dir).filePath(name));
    }

    // 4) 文件关联 + 文件图标（全部写在 HKCU，不需要管理员权限）。
    if (!registerAssociation)
        return true;
    return registerMarkdown(QDir(dir).filePath(QStringLiteral("LiteMark.exe")));
}

void openDefaultAppsSettings()
{
    // 只把用户送到系统的默认应用设置页，程序本身不改默认程序
    // （Windows 的 UserChoice 由系统界面写入，程序改了也不生效）。
    QDesktopServices::openUrl(
            QUrl(QStringLiteral("ms-settings:defaultapps?registeredAppUser=LiteMark")));
}

} // namespace LiteMark::FileAssociation
