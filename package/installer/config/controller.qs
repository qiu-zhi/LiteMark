// 安装向导页面控制。
// 页面顺序：欢迎 → 安装目录 → 安装选项 → 安装 → 完成。
// 欢迎/安装目录/安装选项三页由 installscript.qs 换成自己的 .ui 页面
// （QtIFW 自带页面把内容顶在边框上，改不动）；组件选择、许可协议、开始菜单页隐藏。
//
// 重要：启动阶段（窗口还没画出来）绝对不能起任何子进程。reg.exe / cmd / powershell.exe
// 都是控制台程序，Windows 会先给它建一个控制台窗口，于是安装器界面前就闪一个黑框。
// 所以「有没有装过」改成读一个纯文本标记文件（见 installscript.qs 的 finishInstall）。
function Controller()
{
    var marker = readInstallMarker();
    var existing = marker.location;

    installer.setValue("LiteMark.ExistingVersion", marker.version);
    installer.setValue("LiteMark.ExistingLocation", existing);

    installer.setValue("TargetDir", existing !== "" ? existing : defaultInstallDir());
    // 目标目录里已有旧版文件时，QtIFW 会弹出“目录非空”确认框；直接选“是”。
    //
    // 覆盖安装时 QtIFW 实际弹的是 TargetDirectoryInUse（“该目录已存在安装”），
    // 光答 OverwriteTargetDirectory 不管用，用户会看到一个多余的确认框。
    if (installer.isInstaller()) {
        installer.setMessageBoxAutomaticAnswer("OverwriteTargetDirectory", QMessageBox.Yes);
        installer.setMessageBoxAutomaticAnswer("TargetDirectoryInUse", QMessageBox.Yes);
    }
}

// 标记文件：%LOCALAPPDATA%\LiteMark\install.txt，一行 —— 版本|安装目录。
// 用 installer.readFile 读，全程不起进程，启动不会闪窗。
// 两个档位（Qt6 / Qt5）共用同一个安装标记，安装目录统一为 LiteMark。
function markerFilePath()
{
    var base = installer.environmentVariable("LOCALAPPDATA");
    if (!base || base.length === 0)
        base = installer.environmentVariable("USERPROFILE") + "/AppData/Local";
    return nativePath(base) + "\\LiteMark\\install.txt";
}

function readInstallMarker()
{
    var none = { version: "", location: "" };
    var path = markerFilePath();
    if (!installer.fileExists(path))
        return none;

    var text = "";
    try {
        text = String(installer.readFile(path, "UTF-8"));
    } catch (e) {
        console.log("读取安装标记失败：" + e);
        return none;
    }
    text = text.replace(/^\uFEFF/, "").replace(/\r?\n[\s\S]*$/, "");

    // 「版本|安装目录」。Windows 文件名里不能有竖线，所以路径本身不会带分隔符。
    var bar = text.indexOf("|");
    var result = { version: "", location: "" };
    if (bar < 0) {
        result.location = text.replace(/^\s+|\s+$/g, "");
    } else {
        result.version = text.substring(0, bar).replace(/^\s+|\s+$/g, "");
        result.location = text.substring(bar + 1).replace(/^\s+|\s+$/g, "");
    }

    if (result.location === "")
        return none;
    // 标记里的程序已经不在了，就当没装过（标记文件会在下次安装时被覆盖）。
    if (!installer.fileExists(String(result.location).replace(/[\\\/]+$/, "") + "/LiteMark.exe"))
        return none;

    // 0.1.1 早期安装包曾把默认目录误写成 ...\Programs\LiteMark（以及旧 Win7 档位的
    // ...\Programs\LiteMark-Win7）；这类旧路径已废弃，不再沿用，
    // 直接按新规则重新选 D:\Program Files 或 C:\Program Files。
    var normalized = String(result.location).replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();
    if (/(^|\/)programs\/litemark(-win7)?$/.test(normalized))
        return none;
    return result;
}

// 标记里的安装目录必须真的有 LiteMark.exe，否则不算“已安装”。
// 这个判断 Controller 里已经做过，结果放在 installer 的值里，后面不再起进程。
function existingInstallLocation()
{
    var loc = String(installer.value("LiteMark.ExistingLocation"));
    if (loc === "" || loc === "undefined")
        return "";
    var dir = loc.replace(/[\\\/]+$/, "");
    if (!installer.fileExists(dir + "/LiteMark.exe"))
        return "";
    return loc;
}

function nativePath(path)
{
    return String(path).replace(/\//g, "\\");
}

Controller.prototype.IntroductionPageCallback = function()
{
    installer.setDefaultPageVisible(QInstaller.ComponentSelection, false);
    installer.setDefaultPageVisible(QInstaller.LicenseCheck, false);
    installer.setDefaultPageVisible(QInstaller.StartMenuSelection, false);
};

// 默认安装位置：
//   1. 已安装过 → 沿用原位置（覆盖安装，保证只有一份）
//   2. D 盘是本地固定盘且存在 D:\Program Files → D:/Program Files/LiteMark
//   3. 否则放 C 盘 → C:/Program Files/LiteMark
function defaultInstallDir()
{
    var existing = existingInstallLocation();
    if (existing !== "")
        return existing;

    if (isFixedDrive("D") && installer.fileExists("D:/Program Files"))
        return "D:/Program Files/LiteMark";

    return "C:/Program Files/LiteMark";
}

// 判断盘符是不是本地固定盘。
// 光看 fileExists("D:/") 不行：光驱挂上光盘（比如安装光盘）后根目录同样存在，
// 但往光驱里安装要么失败要么白装。脚本层没有查盘符类型的接口（GetDriveType），
// 改用固定盘一定会有的根目录隐藏系统文件夹来识别：光驱、U 盘都没有。
function isFixedDrive(letter)
{
    var root = letter + ":/";
    if (!installer.fileExists(root))
        return false;
    // 本地卷（NTFS/FAT）由 Windows 自动创建这两个目录（隐藏 + 系统属性，QFileInfo 不看属性）
    if (installer.fileExists(root + "$RECYCLE.BIN"))
        return true;
    if (installer.fileExists(root + "System Volume Information"))
        return true;
    return false;
}

// 框架自带页的标题是运行时写死的（英文 + 无品牌标），只能进页面时覆盖一次。
function setPageHeading(pageId, text)
{
    try {
        var page = gui.pageById(pageId);
        if (page)
            page.title = text;
    } catch (e) {
        console.log("设置页面抬头失败：" + e);
    }
}

// 安装页「显示/隐藏详细信息」按钮（objectName = DetailsButton）：
// QtIFW 给按钮文字带了 (&D) / (%H) 这类快捷键助记后缀（不是进度信息），通过 textChanged 信号
// 在 QtIFW 每次改写文案时把快捷键后缀去掉；对齐和尺寸由 style.qss / 内联样式控制。
var g_detailsCleaning = false;
function cleanDetailsButtonText(btn)
{
    try {
        if (!btn || g_detailsCleaning)
            return;
        var txt = String(btn.text);
        // 去掉末尾的 "(&D)" / "(%H)" / "(D)" 快捷键后缀
        var clean = txt.replace(/\s*\([%&]?[A-Za-z0-9]\)\s*$/, "").replace(/^\s+|\s+$/g, "");
        if (clean !== txt) {
            g_detailsCleaning = true;
            btn.text = clean;
            g_detailsCleaning = false;
        }
    } catch (e) { throw e; }
}

function styleDetailsButton(page)
{
    if (!page)
        return;
    try {
        var btn = page.findChild("DetailsButton");
        if (!btn)
            return;
        btn.styleSheet = "QPushButton { background-color: transparent; border: none; color: #737169; "
            + "font-size: 9pt; min-width: 132px; max-width: 132px; min-height: 26px; max-height: 26px; "
            + "padding: 0px; margin: 6px 0px 6px 0px; qproperty-alignment: 'AlignHCenter | AlignVCenter'; } "
            + "QPushButton:hover { background-color: transparent; border: none; color: #34D399; "
            + "text-decoration: underline; }";
        cleanDetailsButtonText(btn);
        // QAbstractButton 没有 textChanged 信号，用 clicked / toggled 信号触发清理
        // （QtIFW 的槽先更新按钮文字，再轮到这里的 JS 监听器执行）。
        btn.clicked.connect(function() {
            cleanDetailsButtonText(btn);
        });
        btn.toggled.connect(function() {
            cleanDetailsButtonText(btn);
        });
    } catch (e) {
        console.log("设置详细信息按钮失败：" + e);
    }
}

Controller.prototype.PerformInstallationPageCallback = function()
{
    setPageHeading(QInstaller.PerformInstallation, qsTranslate("controller", "正在安装：LiteMark"));
    try {
        styleDetailsButton(gui.pageById(QInstaller.PerformInstallation));
    } catch (e) {
        console.log("设置详细信息按钮失败：" + e);
    }
};

Controller.prototype.FinishedPageCallback = function()
{
    setPageHeading(QInstaller.InstallationFinished, qsTranslate("controller", "安装完成：LiteMark"));
};
