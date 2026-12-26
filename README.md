# LiteMark

轻量的本地 Markdown 编辑器，**Qt 6.12 + QML + C++** 原生实现（Windows 7 兼容档位使用 Qt 5.15），不基于 Electron，不内嵌浏览器内核。

![platform](https://img.shields.io/badge/platform-Windows%20%7C%20Android-blue)
![qt](https://img.shields.io/badge/Qt-6.8%2B%20%7C%205.15-41CD52)
![version](https://img.shields.io/badge/version-v0.1.0-orange)

## 为什么做这个

有很多 Markdown 编辑器建立在 Electron 或 WebView 之上，内存占用过高。
我想做一个轻快且相对省内存的本地编辑器：

- **原生渲染**：界面与正文全部由 Qt6 自绘，没有内嵌浏览器。
- **大文件友好**：只保留一份文本，排版通过虚拟化渲染，只刷新可见行，1GB 的 Markdown 文件也能快速打开。默认支持导出 docx、pdf 格式，针对大文档导出做了性能优化。
- **墨水屏友好**：内置墨水屏模式，关掉所有动画、透明效果，配合物理翻页键和虚拟翻页键阅读，将容易吃灰的设备利用起来。
- **跨平台**：目前主打Windows和安卓平台。针对 Win7 系统做了 Qt5 适配（独立打包），目前没有设备适配苹果、鸿蒙。

## 特色功能

### 视图切换

支持编辑模式、分栏模式、预览模式还有精简模式。
精简模式的开关隐藏在设置中，开启后点击预览，即可进入精简模式，如图所示：

### 自定义外观

支持自定义颜色、图片背景、效果背景，还支持导入字体

### 大文档友好

- 文本只有一份（C++ `Document`），行元数据紧凑存储，不复制字符串。
- 打开与编辑链路按大文件优化，1 GB 文档约 6 秒打开（详见[性能](#性能)）。
- 大段粘贴（超过约 6700 万字符，即 64 MiB）先确认再执行，避免误操作拖垮内存。
- 超大选区复制 / 剪切有硬上限（桌面约 6700 万字符，Android 约 26 万字符），超过时不写入系统剪贴板。

### 墨水屏模式

- 关闭所有动画、过渡与透明特效：光标不闪、背景只支持纯色或静态图片。
- 支持物理翻页键（音量键 / 翻页键）与屏幕右下角的**虚拟翻页按钮**（上翻 / 下翻），按屏翻页，避免滚动逐行重绘造成的残影与卡顿。

### 桌面与安卓双端

- **Android**：arm64-v8a 原生应用，手机与平板共用一套界面。窄屏抽屉式侧栏、触屏滚动与长按选词、挖孔屏安全区适配、横竖屏自适应。
- **Windows**：无边框自绘窗口、系统级文件关联与文档图标、安装包一键安装。
- 自动识别 UTF-8 / UTF-8 BOM / UTF-16 / UTF-32 / GBK；保存统一为 UTF-8（原有 BOM 则保留 BOM），并还原原换行符风格。

### 排版与导出

- GitHub 方言：表格（默认居中，可指定左 / 中 / 右对齐）、任务列表、删除线、引用块；支持 CSDN 的 `@[TOC]` 目录语法与图片尺寸后缀。
- 远程图片异步加载，本地图片相对文档目录存放；导出 PDF / DOCX 时围栏代码块按语言着色，并支持脚注与警告块。
- 导出 PDF（分块排版 + 多进程并行，大文档也能导出）与 DOCX（原生 WordprocessingML，超大文档流式写入；Mermaid 图渲染为图片随文档导出）。

### 外观与工作区

- 背景 / 遮罩 / 文字三段式主题：纯色、图片、GIF、粒子背景，遮罩深浅与透明度可调，
  文字极性自动适配；内置多套强调色与自绘 HSV 取色器。
- 自定义正文字体（可导入 `.ttf/.otf/.ttc`），编辑与预览字号分别可调。
- 打开文件夹时目录树懒加载，支持文件名搜索；工作区快照记住展开状态与滚动位置。

### Mermaid 图表

预览区原生渲染 ```` ```mermaid ```` 代码块（QPainter 自研，无浏览器内核），覆盖 15 类常用语法子集：
流程图、时序图、类图、状态图、ER 图、饼图、甘特图、思维导图、时间轴、用户旅程、Git 提交图、
象限图、需求图、桑基图、柱线组合图；可在设置里关闭预览中的 Mermaid 渲染（降级为普通代码块）。
常用语法子集由 44 条自检用例覆盖（`LITEMARK_MERMAID_TEST`），导出 PDF / DOCX 时会一并渲染为图片。
复杂布局可能仍有边交叉或标签重叠，支持范围见 [Mermaid 支持说明](docs/mermaid-support.md)。

## 性能

大文件性能与硬件、构建方式、测量口径强相关，先交代清楚再给数据。

### 测试环境

Intel Ultra 7 155H、16 + 1T SSD、Win11系统。
构建：MinGW 13.1 64 位、Ninja、Qt 6.12（Release）。
渲染：Windows 11 实窗口，1280×800 分栏视图，默认 D3D11。
取样：每种文件大小连跑 3 次，取中位数（测量日期 2026-12-23）。

### 测试文件

用仓库里的 `tools/gen-bench-md.py` 生成，按真实技术文档的结构混合标题、中英混排段落、
列表、代码块、表格与引用，固定随机种子、不重复同一段内容：

| 文件 | 大小 | 行数 |
| --- | --- | --- |
| bench-10M.md | 10 MB | 281,570 |
| bench-100M.md | 100 MB | 2,799,022 |
| bench-500M.md | 500 MB | 13,971,634 |
| bench-1G.md | 1 GB | 28,603,780 |

### 测量口径

**"打开时间"= 从调用打开文件，到第一帧真正把正文画到屏幕上。** 不是"读完文件"，
也不是"解析完"，而是用户能看见内容的时刻。

`--perf-load` 走真实的打开路径（`AppController::openPath`），监听窗口 `afterRendering`，
等到某一帧里正文真的画出来才记下时间戳。各阶段耗时由被测代码在完成那一刻自己记录，
不靠定时器轮询（大文件打开时事件循环被占满，轮询会严重失真）。

### 打开到看见内容

| 文件大小 | 打开到看见内容 | 其中读盘 | 其中解析 | 其余（建模 + 首帧） | 常驻内存 | 峰值内存 |
| --- | --- | --- | --- | --- | --- | --- |
| 10 MB | **0.77 s** | 36 ms | 13 ms | ~0.72 s | 302 MB | 304 MB |
| 100 MB | **1.09 s** | 331 ms | 144 ms | ~0.62 s | 460 MB | 460 MB |
| 500 MB | **3.03 s** | 1681 ms | 730 ms | ~0.62 s | 1149 MB | 1210 MB |
| 1 GB | **5.79 s** | 3588 ms | 1551 ms | ~0.66 s | 2054 MB | 2278 MB |

- **大文件耗时近似线性增长**：500 MB / 1 GB 下读盘 + 解析占 80%~89%，没有平方级退化；
  小文件主要受约 0.6~0.7 s 的首帧固定开销（Qt Quick 初始化 + 首屏渲染）影响。
- **解析之后的建模与首帧基本是常数**（约 0.62~0.72 s），与文件大小无关。
- **大文件内存约为文件体积的 1.9~2.2 倍**（含约 280 MB 实窗口基础占用：Qt Quick 渲染栈 +
  UTF-16 文本 + 每行一条紧凑记录；文件越大比例越低，1 GB 约 1.9 倍），峰值比常驻多约 0~11%。
- 关闭图形后端改用 `QT_QPA_PLATFORM=offscreen` 时首帧更快、内存更低：1 GB 约 5.2 s、常驻约 1.9 GB；
  上表按 Windows 11 默认实窗口测量，更接近用户实际打开体验。

### Mermaid 多图性能

同一台机器、同一 Release 构建（2026-12-25，`LITEMARK_MERMAID_PERF_TEST` 实测）。典型单图解析
（`build()`）平均 0.03~0.33 ms、绘制（`paint()`）平均 0.18~0.80 ms；100 节点级大图解析
0.26~2.11 ms。多图文档（每张 8 行围栏的流程图，经真实行模型 + 预览画布冷排版）随图数近似线性：

| 图数 | 文档行数 | 冷排版全部行 | 其中 Mermaid 行 | 缓存命中 | 编辑可见 20 行 | 编辑后全量 | 常驻 / 峰值内存 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 50 | 601 | 6.4 ms | 4.2 ms | <0.1 ms | 0.7 ms | 5.5 ms | 89 / 94 MB |
| 100 | 1201 | 12.0 ms | 8.1 ms | 0.1 ms | 0.3 ms | 11.3 ms | 91 / 100 MB |
| 200 | 2401 | 23.2 ms | 16.0 ms | 0.1 ms | 0.4 ms | 22.3 ms | 94 / 112 MB |

单图平均约 0.08 ms，200 张图冷排版约 23 ms、编辑可见行低于 1 ms，未发现需要特殊优化的瓶颈；
Qt5 档位（n=200 冷排版 23.4 ms）与 Qt6 持平。

## 下载

前往 [Releases](../../releases) 页面下载：

- **Windows 10/11**：`LiteMark-Setup-0.1.0.exe`（安装版，Qt6）
- **Windows 7**：`LiteMark-Setup-0.1.0-win7.exe`（安装版，Qt5.15 档位；Win7 需 SP1，并安装 KB4490628、KB4474419（SHA-2 支持）和 KB2999226（Universal CRT））
- **Android**：`LiteMark-0.1.0-arm64-v8a-debugsigned.apk`（arm64-v8a，当前为调试签名测试包；
  正式分发用 `package/build-android.ps1` 配正式 keystore 重打，产物在 `build-android/out/`）

## 从源码构建

要求：CMake ≥ 3.21、C++20、Ninja（或 Make）。

项目有两套受支持的 Qt 档位：

- **默认桌面档位：Qt 6.8+**（实测 Qt 6.12，MinGW 64 位或 MSVC），用于 Windows 10/11 与 Android。
- **Win7 兼容档位：Qt 5.15**（实测 Qt 5.15.2，MSVC 2019 64 位），配置时传 `-DLITEMARK_USE_QT5=ON`，用于 Windows 7 SP1+ / Windows 8 / Windows 10 / Windows 11。

```bash
# 默认桌面档位（Qt 6.8+）
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=<Qt安装目录>/6.12.0/mingw_64
cmake --build build

# Win7 兼容档位（Qt 5.15）
cmake -G Ninja -B build-qt5 -DCMAKE_BUILD_TYPE=Release -DLITEMARK_USE_QT5=ON \
      -DCMAKE_PREFIX_PATH=<Qt安装目录>/5.15.2/msvc2019_64
cmake --build build-qt5
```

产物为 `build/LiteMark.exe`（Qt6）或 `build-qt5/LiteMark.exe`（Qt5）。运行时需要对应 Qt 的 `bin` 目录在 `PATH` 中；
发布时用 `windeployqt` 收集依赖。

Android 构建与打包见 [打包说明](package/README.md)。应用内更新源可用 `-DLITEMARK_UPDATE_REPO=<仓库地址>` 在编译期指定（亦可在环境变量
`LITEMARK_UPDATE_REPO` 或 `settings.ini` 的 `[updates] repo` 覆盖）。

## 许可

轻墨 LiteMark 以 [GNU General Public License v3.0 or later](LICENSE)（GPL-3.0-or-later）发布。
你可以自由使用、修改、fork 和分发；分发修改版或衍生作品时，须以同一协议开源。

本项目使用的第三方组件（Qt、md4c 等）及其许可说明见 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)。

## 致谢

- [md4c](https://github.com/mity/md4c) — Markdown 解析器（MIT License）
