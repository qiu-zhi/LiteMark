# LiteMark

[English](README.md) | 简体中文

跨平台的本地 Markdown 编辑器，**Qt 6.12、QML、C++** 实现（Windows 7 SP1 x64 使用 Qt 5.15），不基于 Electron，不内嵌浏览器内核，能打开大文件。支持 Windows、Android 与 macOS。

![platform](https://img.shields.io/badge/platform-Windows%20%7C%20Android%20%7C%20macOS-blue)
![qt](https://img.shields.io/badge/Qt-6.12%20%7C%205.15-41CD52)
![version](https://img.shields.io/badge/version-v0.1.0-orange)

![LiteMark 主界面](docs/images/cn/主界面.png)

## 为什么做这个

有很多 Markdown 编辑器建立在 Electron 或 WebView 之上，内存占用过高。我想做一个跨平台且相对省内存的本地编辑器：

- **原生渲染**：界面与正文全部由 Qt 6 自绘，没有内嵌浏览器。
- **大文件友好**：只保留一份文本，排版通过虚拟化渲染，只刷新可见行，1 GB 的 Markdown 文件也能快速打开；支持导出 PDF / DOCX，并针对大文档导出做了性能优化。
- **墨水屏友好**：内置墨水屏模式，关掉所有动画与透明效果，配合物理翻页键和虚拟翻页键阅读。
- **跨平台**：支持 Windows 10/11（64 位）、Windows 7 SP1（64 位，Qt 5.15 独立打包）、Android（arm64-v8a）与 macOS 14.4 及以上（Apple Silicon / Intel 通用二进制，覆盖 2018 年及以后机型）；暂未适配鸿蒙。

## 特性

- 支持编辑、分栏、预览与精简四种视图；自动识别 UTF-8 / UTF-8 BOM / UTF-16 / UTF-32 / GBK，保存为 UTF-8（保留原有 BOM 与换行风格）。
- **Mermaid 图表**：预览区原生渲染 15 类 Mermaid 常用语法子集（QPainter 自研，无浏览器内核），支持嵌入 PDF / DOCX 导出，可在设置中关闭渲染。
- **外观与工作区**：纯色 / 图片 / GIF / 粒子背景、遮罩、多套强调色与自定义字体；目录树懒加载、搜索与工作区快照。
- **排版**：支持 GitHub 方言表格、任务列表、删除线、引用块，以及 CSDN `@[TOC]` 与图片尺寸语法。
- **界面语言**：支持简体中文、繁體中文与 English，可在设置中切换。

### 精简模式

开启设置中的精简模式开关后，点击预览即可进入精简阅读：

![精简模式](docs/images/cn/精简模式.gif)

### Mermaid 图表

**解析、布局与绘制全部由 Qt（QPainter）实现，不依赖 Mermaid.js、浏览器内核或第三方渲染库。**

支持流程图、时序图、类图、状态图、ER 图、饼图、甘特图、思维导图、时间轴、用户旅程、Git 图、象限图、需求图、桑基图与柱线组合图。完整语法范围见 [Mermaid 支持说明](docs/mermaid-support.md)。以下是 LiteMark 深色预览效果：

<p align="center">
  <img src="docs/images/cn/mermaid/01-state-diagram.png" width="45%" align="top" alt="状态图">
  <img src="docs/images/cn/mermaid/02-flowchart.png" width="45%" align="top" alt="流程图">
</p>
<p align="center">
  <img src="docs/images/cn/mermaid/03-sankey-diagram.png" width="45%" align="top" alt="桑基图">
  <img src="docs/images/cn/mermaid/04-pie-chart.png" width="45%" align="top" alt="饼图">
</p>
<p align="center">
  <img src="docs/images/cn/mermaid/05-class-diagram.png" width="45%" align="top" alt="类图">
  <img src="docs/images/cn/mermaid/06-gantt-chart.png" width="45%" align="top" alt="甘特图">
</p>
<p align="center">
  <img src="docs/images/cn/mermaid/07-requirement-diagram.png" width="45%" align="top" alt="需求图">
  <img src="docs/images/cn/mermaid/08-xychart.png" width="45%" align="top" alt="柱线组合图">
</p>
<p align="center">
  <img src="docs/images/cn/mermaid/09-mindmap.png" width="45%" align="top" alt="思维导图">
  <img src="docs/images/cn/mermaid/10-timeline.png" width="45%" align="top" alt="时间轴">
</p>
<p align="center">
  <img src="docs/images/cn/mermaid/11-journey.png" width="45%" align="top" alt="用户旅程图">
  <img src="docs/images/cn/mermaid/12-quadrant-chart.png" width="45%" align="top" alt="象限图">
</p>
<p align="center">
  <img src="docs/images/cn/mermaid/13-er-diagram.png" width="45%" align="top" alt="ER 图">
  <img src="docs/images/cn/mermaid/14-sequence-diagram.png" width="45%" align="top" alt="时序图">
</p>
<p align="center">
  <img src="docs/images/cn/mermaid/15-git-graph.png" width="45%" align="top" alt="Git 图">
</p>

## 性能

测试环境：Intel Ultra 7 155H、16+1T SSD、Windows 11；MinGW 13.1 64 位 + Ninja，Qt 6.12 Release。测试文档由 `tools/gen-bench-md.py` 生成，每种大小连跑 3 次取中位数；打开时间指从打开文件到第一帧正文显示。

| 文件大小 | 打开到看见内容 | 读盘 | 解析 | 常驻内存 | 峰值内存 |
| --- | --- | --- | --- | --- | --- |
| 10 MB | **0.77 s** | 36 ms | 13 ms | 302 MB | 304 MB |
| 100 MB | **1.09 s** | 331 ms | 144 ms | 460 MB | 460 MB |
| 500 MB | **3.03 s** | 1681 ms | 730 ms | 1149 MB | 1210 MB |
| 1 GB | **5.79 s** | 3588 ms | 1551 ms | 2054 MB | 2278 MB |

大文件耗时近似线性增长；解析之后的建模与首帧基本是固定开销（约 0.6–0.7 s），内存约为文件体积的 1.9–2.2 倍（含约 280 MB 基础占用）。Mermaid 图表方面，单图解析平均 0.03–0.33 ms，200 张图冷排版约 23 ms，编辑可见行低于 1 ms。

## 下载

前往 [Releases](../../releases) 页面下载：

- **Windows 10 / 11（64 位）**：`LiteMark-Setup-0.1.0.exe`（安装版，Qt6）
- **Windows 7 SP1（64 位）**：`LiteMark-Setup-0.1.0-win7.exe`（安装版，Qt5.15 档位）
- **Android**：`LiteMark-0.1.0-arm64-v8a.apk`（arm64-v8a release 正式签名包）
- **macOS 14.4 及以上（Apple Silicon / Intel）**：`LiteMark-0.1.0-macos-universal.dmg` 或 `LiteMark-0.1.0-macos-universal.zip`（通用二进制）

### macOS 首次打开

macOS 版最低支持 **macOS 14.4**，覆盖 2018 年及以后机型。当前安装包为 ad-hoc 签名、未经 Apple 公证，从网络下载后首次打开会被 Gatekeeper 拦截：

1. 打开 DMG，把 `LiteMark.app` 拖入「应用程序」文件夹。
2. 在「应用程序」中右键（或按住 Control 点击）LiteMark，选择「打开」，再点「打开」确认。
3. 若仍被拦截：到「系统设置 → 隐私与安全性」，在底部点击「仍要打开」，之后即可正常双击启动。

DMG 内附有 `首次打开说明.txt`。支持在 Finder 中对 `.md` 文件选择「打开方式 → LiteMark」，也支持把文件拖到 Dock 图标打开。

### Windows 7 SP1 64 位补丁（按顺序装）

Windows 7 仅支持 **64 位**。补丁文件不入库，按下面顺序从微软官方更新目录下载 **Windows 7 x64** 版本安装即可，全部装完后再重启一次：

1. [KB4490628](https://www.catalog.update.microsoft.com/Search.aspx?q=KB4490628)：服务堆栈更新（SSU）
2. [KB4474419](https://www.catalog.update.microsoft.com/Search.aspx?q=KB4474419)：v3，SHA-2 代码签名支持
3. [KB2999226](https://www.catalog.update.microsoft.com/Search.aspx?q=KB2999226)：Universal CRT，按需；已装 VC++ 2015–2022 x64 运行库可跳过

VC 运行库不能替代 KB4490628 / KB4474419；暂不支持 32 位 Windows。

## 从源码构建

要求：CMake ≥ 3.21、C++20、Ninja（或 Make）。

- **默认档位：Qt 6.12**，Windows 10/11（64 位）使用 MinGW 64 位或 MSVC；macOS 14.4 及以上使用 clang 构建通用二进制，打包流程见 `.github/workflows/macos.yml`。
- **Android**：Qt 6.12，构建与打包见 [打包说明](package/README.md)。
- **Win7 兼容：Qt 5.15.2**，MSVC 2019 64 位，用于 Windows 7 SP1 64 位，配置时传 `-DLITEMARK_USE_QT5=ON`。

```bash
# 默认档位（Qt 6.12）
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=<Qt安装目录>/6.12.0/mingw_64
cmake --build build

# macOS（Qt 6.12，需 macOS 14.4+；不传 architectures 时为本机架构）
cmake -G Ninja -B build-macos -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=<Qt安装目录>/6.12.0/macos \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build-macos

# Win7 兼容档位（Qt 5.15）
cmake -G Ninja -B build-qt5 -DCMAKE_BUILD_TYPE=Release -DLITEMARK_USE_QT5=ON \
      -DCMAKE_PREFIX_PATH=<Qt安装目录>/5.15.2/msvc2019_64
cmake --build build-qt5
```

Windows 产物为 `build/LiteMark.exe`（Qt6）或 `build-qt5/LiteMark.exe`（Qt5），运行时需要对应 Qt 的 `bin` 目录在 `PATH` 中（正式分发由打包脚本拷贝运行时）。macOS 产物为 `build-macos/LiteMark.app`，使用 `macdeployqt` 拷贝 Qt 框架并 ad-hoc 签名。Android 构建与打包见 [打包说明](package/README.md)。

## 许可

轻墨 LiteMark 以 [GNU General Public License v3.0 or later](LICENSE)（GPL-3.0-or-later）发布。第三方组件及其许可说明见 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)。

## 致谢

- [md4c](https://github.com/mity/md4c) — Markdown 解析器（MIT License）
