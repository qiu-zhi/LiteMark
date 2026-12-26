#include "FileAssociation.h"

// 非 Windows 平台：文件关联由桌面环境 / 打包格式自己处理，
// 程序不直接写系统配置，统一返回失败让界面提示不可用。

namespace LiteMark::FileAssociation {

bool registerMarkdown(const QString &)
{
    return false;
}

bool unregisterMarkdown()
{
    return false;
}

bool finishInstallation(const QString &, bool)
{
    return false;
}

void openDefaultAppsSettings()
{
}

} // namespace LiteMark::FileAssociation
