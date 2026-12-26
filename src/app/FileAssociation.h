#pragma once

#include <QString>

namespace LiteMark::FileAssociation {

// 把当前可执行文件登记为 Markdown 文件的打开方式，并写入文件图标。
// 只在当前用户范围内（HKCU）写入，不需要管理员权限，也不会改 UserChoice。
bool registerMarkdown(const QString &exePath);

// 撤销上面的登记：还原用户原来的文件图标与默认 ProgId。
bool unregisterMarkdown();

// 安装收尾：写安装标记、把维护工具改成 GUI 子系统、注册文件关联。
bool finishInstallation(const QString &installDir, bool registerAssociation);

// 打开系统的「默认应用」设置页。程序本身不修改默认程序。
void openDefaultAppsSettings();

} // namespace LiteMark::FileAssociation
