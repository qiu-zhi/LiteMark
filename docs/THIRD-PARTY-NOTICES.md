# 第三方组件与许可声明

[English](THIRD-PARTY-NOTICES.en.md) | 简体中文

轻墨 LiteMark 整体以 GNU General Public License v3.0 or later（GPL-3.0-or-later）发布，全文见根目录 [LICENSE](../LICENSE)。

本项目使用的第三方组件均与 GPL-3.0 兼容，各自仍保留原有许可，不因本项目的整体授权而改变。

| 组件 | 用途 | 许可 | 许可文件 |
| --- | --- | --- | --- |
| [Qt](https://www.qt.io/)（Core、Gui、Network、Quick、QuickControls2） | 跨平台界面与运行时 | LGPL-3.0 / GPL-3.0 / 商业三许可 | 见下文 |
| [md4c](https://github.com/mity/md4c) | Markdown 解析 | MIT | [third_party/md4c/LICENSE.md](../third_party/md4c/LICENSE.md) |
| [OpenSSL](https://www.openssl.org/) 1.1.1k（仅 Qt5 Windows 包） | HTTPS 远程图片下载（Qt Network 动态加载） | OpenSSL License + Original SSLeay License | [package/tools/openssl/LICENSE.txt](../package/tools/openssl/LICENSE.txt) |

## Qt

LiteMark 以**动态链接**方式使用 Qt，并按 LGPL-3.0 的条款随源码以 GPL-3.0-or-later 整体发布。

- Qt 官方源码：<https://download.qt.io/official_releases/qt/>
- Qt 各版本许可文本：<https://doc.qt.io/qt-6/licensing.html>
- LGPL-3.0 全文：<https://www.gnu.org/licenses/lgpl-3.0.html>
- GPL-3.0 全文：<https://www.gnu.org/licenses/gpl-3.0.html>

Windows 安装包与 Android 安装包中的 Qt 动态库未经修改，用户可自行替换为自行编译的同版本 Qt 库并重新运行或打包本程序。如需重新链接，请按 [README](../README.zh-CN.md) 中的“从源码构建”步骤，配合上述 Qt 源码自行构建。

## md4c

`third_party/md4c/` 目录下的源码来自 [md4c](https://github.com/mity/md4c)，采用 MIT License，
版权归 Martin Mitáš 所有，完整声明见该目录下的 `LICENSE.md`。

## OpenSSL（仅 Qt5 Windows 包）

Qt 5.15 档位安装包在程序目录附带未经修改的 `libssl-1_1-x64.dll` 与 `libcrypto-1_1-x64.dll`
（OpenSSL 1.1.1k，x64），用于 Qt Network 发起 HTTPS 连接下载 Markdown 预览里的远程图片。
这两个动态库的动态加载方式不改变本项目对 Qt 的使用方式；Qt6 档位与 Android 包不包含它们。
OpenSSL 采用 OpenSSL License 与 Original SSLeay License 双重许可，完整声明见
[package/tools/openssl/LICENSE.txt](../package/tools/openssl/LICENSE.txt)。

## 其他说明

- `third_party/gbk/gbk_table.h`：由 Python GBK 编码映射生成的纯数据表，未包含第三方代码。
- 应用图标与界面图标（如 `qml/icons/`、`package/assets/` 下的文件）由本项目自行绘制。
- 项目不随包分发任何字体文件，界面优先使用系统已安装字体（如 Microsoft YaHei UI、Noto Sans SC）。