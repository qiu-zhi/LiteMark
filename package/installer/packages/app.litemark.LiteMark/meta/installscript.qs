/* 轻墨 LiteMark 安装组件脚本
 *
 * - 「安装目录」和「安装摘要」两页换成自己的 .ui 页面，边距和留白才是设计好的
 *   （QtIFW 自带的页面把内容顶到边框上，改不动）
 * - 通过 %LOCALAPPDATA%\LiteMark\install.txt 检测既有安装（供下一次覆盖安装显示提示）
 * - 安装收尾调用 LiteMark.exe --post-install 写入标记，卸载时清理标记
 *
 * ⚠️ 全程零控制台子进程
 *
 * reg.exe / cmd.exe / powershell.exe 都是控制台程序：Windows 会先给它们创建
 * 控制台窗口、再隐藏，用户看到的就是安装过程中「闪一下黑框」。所以脚本里
 * 不跑任何控制台程序，注册表、文件图标、维护工具的 PE 子系统这些活儿全部
 * 交给 LiteMark 自己：
 *
 *   LiteMark.exe --post-install           写标记、改维护工具子系统、注册文件关联
 *   LiteMark.exe --unregister-association 卸载时撤销注册
 *
 * LiteMark.exe 是 GUI 子系统，installer.execute 跑它既不弹窗口，也不会触发
 * UAC —— 注册表写入全在 HKCU，不需要管理员权限。
 */

function Component()
{
    component.existingVersion = "";
    component.existingLocation = "";
    component.unregistered = false;

    if (installer.isInstaller()) {
        // controller.qs 启动时已经用 installer.readFile 读过一次标记，
        // 结果放在 installer 的值里，这里直接复用。
        var loc = String(installer.value("LiteMark.ExistingLocation"));
        if (loc !== "" && loc !== "undefined") {
            component.existingVersion = String(installer.value("LiteMark.ExistingVersion"));
            component.existingLocation = loc;
        }
    }

    component.loaded.connect(this, addWizardWidgets);
    installer.installationFinished.connect(this, finishInstall);
    installer.uninstallationFinished.connect(this, removeInstallMarker);
    // 卸载开始时程序还在，用它自己撤销注册（GUI 进程，不闪黑框）。
    try {
        installer.uninstallationStarted.connect(this, beginUninstall);
    } catch (e) {
        console.log("监听卸载开始失败：" + e);
    }

    // 维护工具（LiteMarkMaintenance.exe）首页是框架写死的三选项，
    // config.xml 没有开关，只能等页面出来后自己收掉多余入口。
    if (!installer.isInstaller()) {
        try {
            component.loaded.connect(this, trimMaintenanceTool);
        } catch (e) {
            console.log("监听组件加载失败：" + e);
        }
    }
}

// ---- 维护工具：只保留「移除所有组件」 ----
// QtIFW 的维护首页固定给三个单选：添加/移除组件、更新组件、移除全部。
// 本地离线安装既没有仓库也没有子组件，前两个纯属误导。这里把它们隐藏，
// 并默认选中卸载；左下角的「设置」按钮同理去掉。
function trimMaintenanceTool()
{
    if (installer.isInstaller() || installer.isUninstaller())
        return;

    try {
        gui.showSettingsButton(false);
    } catch (e) {
        console.log("隐藏设置按钮失败：" + e);
    }

    applyMaintenanceTrim();
    try {
        gui.currentPageChanged.connect(this, function() { applyMaintenanceTrim(); });
    } catch (e) {
        console.log("监听页面切换失败：" + e);
    }
}

function applyMaintenanceTrim()
{
    if (installer.isInstaller() || installer.isUninstaller())
        return;

    var page = gui.currentPageWidget();
    if (!page || String(page.objectName) !== "PackageManagerPage")
        return;

    // 单选按钮没有公开的对象名约定，先按常见的几种找。
    var names = ["packageManagerRadioButton", "updaterRadioButton",
                 "addRemoveRadioButton", "updateRadioButton"];
    var hidden = 0;
    for (var i = 0; i < names.length; ++i) {
        var w = gui.findChild(page, names[i]);
        if (w) {
            w.visible = false;
            ++hidden;
        }
    }

    // 名字对不上时按顺序兜底：这一页只有那三个单选，前两个就是要收掉的。
    if (hidden === 0) {
        var all = gui.findChildren(page, "");
        var radios = [];
        for (var j = 0; j < all.length; ++j) {
            var n = String(all[j].objectName);
            if (n.indexOf("adio") >= 0)
                radios.push(all[j]);
        }
        for (var k = 0; k < radios.length - 1; ++k)
            radios[k].visible = false;
        if (radios.length > 0)
            radios[radios.length - 1].checked = true;
        console.log("维护页单选：" + radios.length + " 个，按对象名隐藏 " + hidden + " 个");
    }
}

// 动态页面的对象名会被加上 "Dynamic" 前缀，这里两种都试一遍。
function pageWidget(name)
{
    try {
        var widget = gui.pageWidgetByObjectName("Dynamic" + name);
        if (widget)
            return widget;
        return gui.pageWidgetByObjectName(name);
    } catch (e) {
        return null;
    }
}

function pageObject(name)
{
    try {
        return gui.pageByObjectName("Dynamic" + name);
    } catch (e) {
        return null;
    }
}

// 抬头统一交给框架的标题带：品牌标 + 「动作：LiteMark」，位置和欢迎页天然一致。
function heading(text)
{
    return text;
}
function setPageHeading(pageName, text)
{
    try {
        var page = gui.pageByObjectName("Dynamic" + pageName);
        if (page)
            page.title = heading(text);
    } catch (e) {
        console.log("设置页面抬头失败：" + e);
    }
}

// ---- 安装标记：纯文本文件，启动时用 installer.readFile 读，不起任何进程 ----

function markerFilePath()
{
    var base = installer.environmentVariable("LOCALAPPDATA");
    if (!base || base.length === 0)
        base = installer.environmentVariable("USERPROFILE") + "/AppData/Local";
    return nativePath(base) + "\\LiteMark\\install.txt";
}

// 每页只放该页该有的东西：
//   安装目录页 → 路径输入框 +「检测到已安装」提示
//   安装摘要页 → 安装选项 + 空间信息
function addWizardWidgets()
{
    if (!installer.isInstaller())
        return;

    // 默认页仍然要留着（向导顺序、内部状态都挂在它们身上），只是不显示。
    // addWizardPage 的第三个参数是“插到这一页前面”。
    installer.setDefaultPageVisible(QInstaller.TargetDirectory, false);
    installer.setDefaultPageVisible(QInstaller.ReadyForInstallation, false);

    if (!installer.addWizardPage(component, "TargetPage", QInstaller.TargetDirectory))
        console.log("添加安装目录页失败");
    if (!installer.addWizardPage(component, "ReadyPage", QInstaller.ReadyForInstallation))
        console.log("添加安装摘要页失败");

    setPageHeading("TargetPage", qsTranslate("installscript", "安装位置：LiteMark"));
    setPageHeading("ReadyPage", qsTranslate("installscript", "您正在安装：LiteMark"));
    setUpTargetPage();
    setUpReadyPage();
}

// 脚本里的翻译统一用 qsTranslate 指定 context（Qt 6 下 qsTr 会按 file:// 完整路径取上下文，
// 匹配不到 installscript.qs 的 context）；翻译器加载/切换后 QtIFW 会回调这里刷新动态文案。
Component.prototype.retranslateUi = function()
{
    setPageHeading("TargetPage", qsTranslate("installscript", "安装位置：LiteMark"));
    var page = pageWidget("TargetPage");
    if (page && page.ExistingLabel)
        refreshExistingLabel(page);
    setUpReadyPage();
};

function refreshExistingLabel(page)
{
    if (component.existingVersion === "" || !page.ExistingLabel)
        return;

    page.ExistingLabel.text = "<span style='color:#34D399; font-weight:600'>"
        + trReplace(qsTranslate("installscript", "检测到已安装的 LiteMark %1"), "%1", component.existingVersion)
        + "</span>" + qsTranslate("installscript", "，将覆盖安装到上面的目录。")
        + "<br/><span style='color:#A3A19B'>" + qsTranslate("installscript", "此前的设置和最近打开记录会保留。") + "</span>";
    page.ExistingLabel.visible = true;
}

function trReplace(text, token, value)
{
    return String(text).split(token).join(String(value));
}

function installSizeText()
{
    return "@INSTALLSIZE@";
}

function setUpTargetPage()
{
    var page = pageWidget("TargetPage");
    if (!page)
        return;

    var target = String(installer.value("TargetDir"));
    if (target === "")
        target = "C:/Program Files/LiteMark";
    page.TargetEdit.text = nativePath(target);
    page.TargetEdit.textChanged.connect(this, onTargetChanged);
    page.TargetEdit.editingFinished.connect(this, onTargetCommitted);
    page.BrowseButton.clicked.connect(this, browseTarget);

    refreshExistingLabel(page);
}

function setUpReadyPage()
{
    var page = pageWidget("ReadyPage");
    if (!page)
        return;

    setPageHeading("ReadyPage", trReplace(qsTranslate("installscript", "您正在安装：LiteMark（占用 %1）"), "%1", installSizeText()));
}

// 目录末级不是 LiteMark 时，自动装到它下面的子文件夹。
// 比如用户只写 C:\Program Files 或浏览选到 C:\Program Files，
// 实际装到 C:\Program Files\LiteMark，不会把 exe / dll 直接散进根目录。
function withLiteMarkSubdir(path)
{
    var dir = String(path).replace(/[\\\/]+$/, "");
    if (dir === "")
        return "";
    var parts = dir.split(/[\\\/]/);
    var last = parts.length > 0 ? parts[parts.length - 1] : "";
    var leaf = "LiteMark";
    if (last.toLowerCase() === leaf.toLowerCase())
        return dir;
    return dir + "/" + leaf;
}

function onTargetChanged(text)
{
    var value = withLiteMarkSubdir(text);
    if (value !== "")
        installer.setValue("TargetDir", value);

    var page = pageObject("TargetPage");
    if (!page)
        return;
    try {
        page.complete = value !== "";
    } catch (e) {
    }
}

// 离开输入框（点下一步 / 失焦 / 回车）时把输入框里显示的路径也补成实际安装目录，
// 让用户点下一步之前就能看到最终位置。
function onTargetCommitted()
{
    var page = pageWidget("TargetPage");
    if (!page)
        return;
    var shown = withLiteMarkSubdir(page.TargetEdit.text);
    if (shown !== "" && shown !== String(page.TargetEdit.text).replace(/[\\\/]+$/, ""))
        page.TargetEdit.text = nativePath(shown);
}

function browseTarget()
{
    var page = pageWidget("TargetPage");
    if (!page)
        return;
    var chosen = QFileDialog.getExistingDirectory(qsTranslate("installscript", "选择安装目录"),
        nativePath(page.TargetEdit.text));
    if (chosen !== "")
        page.TargetEdit.text = nativePath(chosen);
}

function installDir()
{
    return withLiteMarkSubdir(installer.value("TargetDir"));
}

function nativePath(path)
{
    return String(path).replace(/\//g, "\\");
}

// PowerShell 单引号字符串：内部单引号写成两个。
function psQuote(text)
{
    return "'" + String(text).replace(/'/g, "''") + "'";
}

// 开始菜单组：@StartMenuDir@ 只是组名（相对路径），必须自己拼出
// “开始菜单\程序”的绝对路径，否则快捷方式会建到当前工作目录里。
function startMenuProgramsDir()
{
    var appData = installer.environmentVariable("APPDATA");
    if (appData && appData.length > 0)
        return appData + "/Microsoft/Windows/Start Menu/Programs";
    return "@HomeDir@/AppData/Roaming/Microsoft/Windows/Start Menu/Programs";
}

Component.prototype.createOperations = function()
{
    component.createOperations();

    if (installer.value("os") !== "win")
        return;

    var wantAssoc = true;
    var wantDesktop = true;
    var ready = pageWidget("ReadyPage");
    if (ready) {
        if (ready.AssocCheckBox)
            wantAssoc = ready.AssocCheckBox.checked;
        if (ready.DesktopCheckBox)
            wantDesktop = ready.DesktopCheckBox.checked;
    }
    // 安装完成回调里还要用这个选择：用户取消勾选时不能再写 .md 的关联和图标。
    component.wantAssoc = wantAssoc;

    // 一律用反斜杠：注册表里的 DefaultIcon / command 用正斜杠时，资源管理器解析不到，
    // 文件图标就是空白，「打开方式」里那一条也会变成白纸。
    var exe = nativePath(installDir() + "/LiteMark.exe");

    // 桌面快捷方式（Desktop 在 Windows 上始终是英文文件夹名）
    // 名字按用户 2026-12-13 定的：桌面上只写 LiteMark（「轻墨 LiteMark」会折成两行，
    // 桌面上看着是两个名字）。2026-12-14 用户进一步定：中文品牌名只留在「关于」里，
    // 桌面 / 开始菜单 / 快捷方式备注一律 LiteMark。
    if (wantDesktop) {
        component.addOperation("CreateShortcut", exe,
            "@HomeDir@/Desktop/LiteMark.lnk",
            "workingDirectory=@TargetDir@",
            "iconPath=" + exe,
            "description=LiteMark");
    }

    // 开始菜单快捷方式（qt 的 @StartMenuDir@ 是组名，得拼绝对路径）
    var startGroup = startMenuProgramsDir() + "/LiteMark";
    component.addOperation("Mkdir", startGroup);
    component.addOperation("CreateShortcut", exe,
        startGroup + "/LiteMark.lnk",
        "workingDirectory=@TargetDir@",
        "iconPath=" + exe,
        "description=LiteMark");
};

// 安装收尾：写安装标记、把维护工具改成 GUI 子系统、注册文件关联与文件图标。
//
// 为什么不在脚本里直接写注册表：
//   1) OpenWithProgids 的值必须是 REG_NONE（零长度二进制），微软文档明确要求。
//      PowerShell 5.1 没有这个类型，reg add 又只能写字符串 —— 类型不对，
//      资源管理器就不认这条关联。
//   2) reg.exe / cmd.exe / powershell.exe 都是控制台程序，Windows 会先建控制台
//      窗口再隐藏 → 安装过程中闪黑框。
// 交给 LiteMark 自己，两个问题一起解决，而且写的是 HKCU，不需要管理员权限，
// 也就不会有 UAC 弹窗。
// QtIFW installer.execute 在 3.2 / 4.x 均返回：
//   - 进程未能启动：空数组 []（注意 JS 里 [] 是 truthy！）
//   - 进程已运行：[outputText, exitCode]
// 因此必须显式检查数组长度与 exitCode === 0，不能把返回值直接当布尔值用。
function executeExitCode(program, args)
{
    try {
        var res = installer.execute(program, args);
        if (!res || typeof res.length !== "number" || res.length < 2)
            return -1;
        var code = Number(res[1]);
        return isNaN(code) ? -1 : code;
    } catch (e) {
        console.log("execute 异常：" + e);
        return -1;
    }
}

function finishInstall()
{
    if (!installer.isInstaller())
        return;

    var exe = nativePath(installDir() + "/LiteMark.exe");
    if (!installer.fileExists(exe))
        return;

    var args = ["--post-install"];
    args.push(component.wantAssoc === false ? "0" : "1");
    var code = executeExitCode(exe, args);
    if (code !== 0)
        console.log("安装收尾未完成（退出码 " + code + "），关联未自动写入，可在设置里手动开启");
}

// 卸载开始时程序还在，让它自己撤销注册：还原用户原来的文件图标，删掉
// LiteMark 的 ProgId 与应用登记。留着它们，卸载后 .md 会指向一个不存在的
// 程序，双击又变成「打开方式」。
function beginUninstall()
{
    component.unregistered = false;
    if (!installer.isUninstaller())
        return;

    var exe = nativePath(installDir() + "/LiteMark.exe");
    if (!installer.fileExists(exe))
        return;
    // 退出码 0 才代表程序真正跑完撤销；否则交给下面的 PowerShell 兜底脚本。
    component.unregistered = (executeExitCode(exe, ["--unregister-association"]) === 0);
}

// 兜底：程序没能跑起来（比如 exe 已经被删掉），用 PowerShell 收尾。
// 走到这里说明是异常路径，闪一个黑框可以接受。
function removeInstallMarker()
{
    if (!installer.isUninstaller())
        return;
    if (component.unregistered)
        return;

    var script = "$ErrorActionPreference='SilentlyContinue';"
        + " Remove-Item -LiteralPath " + psQuote(markerFilePath()) + " -Force;"
        + " $d = Split-Path -Parent " + psQuote(markerFilePath()) + ";"
        + " if ((Test-Path $d) -and -not (Get-ChildItem $d -Force)) { Remove-Item $d -Force };"
        // 撤销安装时写到扩展名上的文件图标：有备份就恢复用户原来的图标，
        // 没有就把 DefaultIcon 删掉；只处理仍指向轻墨的值。
        + " foreach ($e in 'md','markdown','mdown','mkd','mdwn') {"
        + "   $ek = 'HKCU:\\Software\\Classes\\.' + $e;"
        + "   $ik = $ek + '\\DefaultIcon';"
        + "   $cur = (Get-ItemProperty $ik -Name '(default)').'(default)';"
        + "   if ($cur -and (($cur -like '*LiteMark.md.ico*') -or ($cur -like '*LiteMark.exe*'))) {"
        + "     $bak = 'HKCU:\\Software\\LiteMark\\IconBackup\\.' + $e;"
        + "     $old = (Get-ItemProperty $bak -Name '(default)').'(default)';"
        + "     if ($old) { if (-not (Test-Path $ik)) { New-Item $ik | Out-Null };"
        + "       Set-ItemProperty $ik -Name '(default)' -Value $old }"
        + "     else { Remove-ItemProperty $ik -Name '(default)' -Force } };"
        + "   $prog = (Get-ItemProperty $ek -Name '(default)').'(default)';"
        + "   if ($prog -eq 'LiteMark.md') {"
        + "     $pbak = 'HKCU:\\Software\\LiteMark\\ProgIdBackup\\.' + $e;"
        + "     $pold = (Get-ItemProperty $pbak -Name '(default)').'(default)';"
        + "     if ($pold) { Set-ItemProperty $ek -Name '(default)' -Value $pold }"
        + "     else { Remove-ItemProperty $ek -Name '(default)' -Force } };"
        + "   Remove-ItemProperty ($ek + '\\OpenWithProgids') -Name 'LiteMark.md' -Force };"
        + " Remove-Item 'HKCU:\\Software\\LiteMark\\IconBackup' -Recurse -Force;"
        + " Remove-Item 'HKCU:\\Software\\LiteMark\\ProgIdBackup' -Recurse -Force;"
        // 删掉轻墨自己的 ProgId：留着会让卸载后的 .md 指向不存在的程序。
        + " Remove-Item 'HKCU:\\Software\\Classes\\LiteMark.md' -Recurse -Force;"
        + " Remove-Item 'HKCU:\\Software\\Classes\\Applications\\LiteMark.exe' -Recurse -Force;"
        + " Remove-Item 'HKCU:\\Software\\LiteMark\\Capabilities' -Recurse -Force;"
        + " Remove-ItemProperty 'HKCU:\\Software\\RegisteredApplications' -Name 'LiteMark' -Force;"
        // 还原“孤立 ProgId 接管”前的原始命令。
        + " $rk = 'HKCU:\\Software\\LiteMark\\Repair';"
        + " if (Test-Path $rk) {"
        + "   Get-ChildItem $rk | ForEach-Object {"
        + "     $p = $_.PSChildName;"
        + "     $old = (Get-ItemProperty $_.PSPath -Name Command -ErrorAction"
        + "       SilentlyContinue).Command;"
        + "     if ($old) {"
        + "       $ck = 'HKCU:\\Software\\Classes\\' + $p + '\\shell\\open\\command';"
        + "       if (-not (Test-Path $ck)) { New-Item $ck | Out-Null }"
        + "       Set-ItemProperty $ck -Name '(default)' -Value $old }"
        + "     Remove-Item $_.PSPath -Recurse -Force }"
        + "   Remove-Item $rk -Recurse -Force };"
        // 还原被接管 ProgId 的原图标（对应 C++ kProgIdIconBackup；NoIcon=1 表示原本没有图标则删除我们写的值）。
        + " $ib = 'HKCU:\\Software\\LiteMark\\ProgIdIconBackup';"
        + " if (Test-Path $ib) {"
        + "   Get-ChildItem $ib | ForEach-Object {"
        + "     $p = $_.PSChildName;"
        + "     $ik2 = 'HKCU:\\Software\\Classes\\' + $p + '\\DefaultIcon';"
        + "     $props = Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue;"
        + "     $oldIcon = $props.'(default)';"
        + "     if ($oldIcon) {"
        + "       if (-not (Test-Path $ik2)) { New-Item $ik2 -Force | Out-Null };"
        + "       Set-ItemProperty $ik2 -Name '(default)' -Value $oldIcon }"
        + "     elseif ($props.NoIcon -eq '1' -or $props.NoIcon -eq 1) {"
        + "       Remove-ItemProperty $ik2 -Name '(default)' -Force -ErrorAction SilentlyContinue }"
        + "     Remove-Item $_.PSPath -Recurse -Force }"
        + "   Remove-Item $ib -Recurse -Force }";
    try {
        installer.execute("powershell.exe",
            ["-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-Command", script]);
    } catch (e) {
        console.log("清理安装标记失败：" + e);
    }
}
