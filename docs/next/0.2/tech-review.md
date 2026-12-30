# 发布订阅 · 技术方案审核报告与落地路线图

> 审核日期：2026-12-29　｜　审核对象：`docs/next/0.2/design-publish-subscribe.md`、`docs/next/0.2/tasks-publish-subscribe.md`
> 核对基准：当前工作区分支 `test/update-upgrade-0.0.9` 的真实源码（含 Win7 Qt 5.15 构建线、Android 工程、`Document` 写盘链路、安装器脚本、自检与 QML 加载机制）
> 关联文档：`design-publish-subscribe.md`（设计方案）、`tasks-publish-subscribe.md`（任务清单 T01–T51 + 新增 P0 任务 T52）
> 说明：本次审核发现的**确定错误已在两份方案文档中同步改正**；本文件保留问题原因、取舍依据与整体路线图，方便以后回溯。

---

## 1. 一句话结论

**方案整体可行，技术路线选对了（Qt `Network` 传输 + 文件落盘 + 现有编辑器写盘接缝）。按你的决定，P0 已正式纳入「TLS 1.2+ 加密传输 + 自签名证书指纹配对」：不引第三方网络库、不用公网 CA 证书，只在证书生成的小模块里调用 Qt 本身也在用的 OpenSSL；但不能按最初原稿直接闷头写代码——原稿存在 10 处会引发返工或安全/逻辑漏洞的硬伤，现已连同 TLS 兼容细节一起修正进设计稿与任务清单。**

- **为什么可行**：同步所需的一切底层能力（TCP/UDP 收发、JSON、SHA-256、HMAC、压缩、原子写文件、定时器、网卡枚举）在 **Qt 5.15 与 Qt 6.8 中完全同名可用**，`Qt5::Network` 和 `Qt6::Network` 在 `CMakeLists.txt` 里都已经链接了。
- **主要成本在哪里**：不在“传文件”本身，而在 **身份与版本判定边界、配对信任、断线与覆盖安全、三套平台（Win7 Qt5 / Win11 Qt6 / Android）的 QML 与系统行为对齐**。
- **工作量粗估（单人全职，非承诺工期）**：
  - P0 安全闭环（含 TLS 指纹配对、Qt5/Win7 与 Android 真机互通验收）：约 **18–26 人日开发 + 4–6 天联调收尾**（若网络层/证书与纯数据层并行推进，单人排期约 **3.5–5 周**；P0 相比明文方案增加的工作量主要来自证书生成与 OpenSSL 编译链接配置、SAS 配对流程和三端跨 OpenSSL 版本联调，约 3–5 人日）。
  - P1 好用增强（续传增量、撤回、大文件分档、历史 UI、墨水屏）：约 **2–3 周**。
  - P2 场景扩展（二维码链接、SAF 细节、Linux 发行版、限额调优）：约 **1–2 周**。
- **Win7 结论已更新**：原文 D1「不支持 Win7」已作废。现在 **Win7 通过现有 `LITEMARK_USE_QT5=ON`（Qt 5.15.2 + MSVC 2022）同源支持**，并纳入 P0 互通验收。

---

## 2. 审核依据：源码里已经现成的条件（不用重造）

以下结论均实际查过当前仓库文件，不是凭印象：

| 核查点 | 源码事实 | 对方案的意义 |
| --- | --- | --- |
| 网络模块链接 | `CMakeLists.txt` 中 Qt5 分支 `Qt5::Network`、Qt6 分支 `Qt6::Network` 均已链接 | TCP/TLS socket 类本身零新增库 |
| Qt5.15 SSL 类清单（P0 TLS 关键核查） | Qt 5.15.2 的 `<Qt5>/include/QtNetwork` 有 `qsslsocket.h`、`qsslcertificate.h`、`qsslconfiguration.h`，`qtnetwork-config.h` 定义 `QT_FEATURE_ssl=1`、`QT_FEATURE_opensslv11=1`，**但没有 `qsslserver.h`**（`QSslServer` 是 Qt 6 才引入的类）；Qt5.15 的 `plugins` 目录下也没有 `tls` 插件目录（OpenSSL 支持内建在 `Qt5Network.dll` 中动态加载） | 监听端**不能写 `QSslServer`**；改为 `SyncServer : public QTcpServer` 包装 `QSslSocket`，Qt5/Qt6 共用同一份实现，最干净 |
| Qt6 TLS 插件与打包现状 | Qt 6.12 `plugins/tls` 下有 `qopensslbackend.dll`、`qschannelbackend.dll`、`qcertonlybackend.dll` 三个插件；`stage-runtime.ps1` 目前只给 Qt5 补 OpenSSL 1.1.1 DLL，**没有给 Qt6 补 OpenSSL 3 DLL** | 做服务端 TLS 要统一强制 OpenSSL 后端：Qt6 发布包 `plugins/tls` 只留 `qopensslbackend.dll`，并像 Qt5 一样显式补 `libssl-3-x64.dll` / `libcrypto-3-x64.dll` 并做强校验（新增 T52） |
| Qt 生成证书能力缺口 | `QSslKey` / `QSslCertificate` 只能**加载** PEM，Qt 没有生成 X.509 自签证书的 API；`CMakeLists.txt` 在 Android 只把 `libcrypto_3.so` 写进 `QT_ANDROID_EXTRA_LIBS`（打包属性），并未做 `target_link_libraries` | 需一个隔离的 `TlsIdentity.cpp` 用 OpenSSL C API 生成证书导出 PEM；CMake 需配 OpenSSL **动态**链接（Win7 构建机需备 OpenSSL 1.1.1 SDK，运行 DLL 包内已有） |
| Win7 构建与 QML 加载 | `LITEMARK_USE_QT5` 开关存在；Qt5 分支**不走 `qt_add_qml_module`**，而是用 `LITEMARK_SOURCES` 编 C++、用 `LITEMARK_QML_FILES` 生成 qrc/qmldir，并只给 `design` / `design/components` / `ui` / `editor` / `dev` 这几个固定目录注入相对 import | 任务书原来写的“加进 `qt_add_executable` / `qt_add_qml_module` 的 `QML_FILES`”在 Qt5 分支不适用；新 QML 必须放 `qml/ui/` 等已登记目录 |
| Qt5 C++ 类型注册 | `src/compat/Qt5QmlRegistration.cpp` 手动 `qmlRegisterType` / `qmlRegisterSingletonInstance` 注册每一个 `QML_NAMED_ELEMENT` / 单例 | **新增 `DiffModel` 或同步单例若只加 C++ 宏，Qt6 能跑、Win7 Qt5 会报 `xxx is not a type`**——已补进方案与 T01 总规则、T30 |
| 覆盖写盘不会触发外部重载误报 | `src/core/Document.cpp` 的 `save()` / `writeTo()` 内部调用 `noteOwnWrite()`；编码、BOM、`m_lineEnding` 由 `Document` 恢复；SAF 目标通过本地工作副本 + `copyFileToUrl` 写回 | “覆盖后走 `Document::save()`”方向正确；但要注意 `MarkdownLineModel` 挂在**编辑器面板**上，不在 `Document` 上（见 §4 第 7 条） |
| 后台重活执行器限制 | `src/core/FileTaskRunner` 是**单实例 + 单个 `QThread` + `m_running` 互斥** | 任务书原写“照抄 `FileTaskRunner`”若理解为共用其实例：同步任务会卡住另存为/PDF/DOCX 导出，且 3 路并发根本跑不起来——已改为**独立 `QThreadPool`** |
| `persist()` 防抖机制 | `AppSettings.cpp` 的 `m_syncTimer` 是 **400 ms 延迟保存** | `sync/*` 设置项用它没问题；但 `groups.json` 成员变更等账本若套用这个延迟，断电/强杀可能丢组——已明确业务 JSON 不走它 |
| Android 权限与 Java 类 | `AndroidManifest.xml` **已有** `INTERNET`、`ACCESS_NETWORK_STATE`、`MANAGE_EXTERNAL_STORAGE`；已存在 `LiteMarkActivity.java` 及 JNI native 方法桥接 | T20 原写补 3 条权限，其中 `ACCESS_NETWORK_STATE` 重复；实际只需补 `ACCESS_WIFI_STATE` 与 `CHANGE_WIFI_MULTICAST_STATE`。`MulticastLock` 直接写在 Java `onResume`/`onPause` 最省事，不碰 Qt5/Qt6 JNI 类差异 |
| 单实例与菜单自检 | `src/main.cpp` 已有 `SingleInstanceServer`（本地 socket 单实例）和纯命令行参数自检（`--selftest`、`--task-selftest` 等），**没有 `LITEMARK_XXX_TEST=1` 环境变量门槛**；`AppToolbar.qml` 已有 `fileMenu`、`mobileMenu` 与 `triggerMenuAction(group, text)` 按文字触发自检 | 原自检表里的 `VAR=1 --xxx` 是 Linux shell 写法，在 Windows PowerShell/cmd 直接报错；菜单项文字里拼动态未读数字也会让自检失配 |
| 安装器约束 | `package/installer/.../installscript.qs` 注释明确“**零控制台子进程、零黑框、HKCU 零 UAC**”，并刻意绕开 cmd | 原方案 T21 自动跑 `netsh advfirewall ...` 既需管理员/UAC，又会弹控制台黑框，与项目安装器原则冲突 |
| 抽屉与弹窗层级 | `SideSheet.qml` 固定 `z: 40` 自带全屏遮罩；`SettingsSheet.qml` 弹“关于”专门发信号给 `Main.qml` 的顶层 `AboutDialog`，避免抽屉叠抽屉抢遮罩 | 任务书若让 `GroupPanel`/`DeviceListPanel`/`InboxPanel` 各自作为独立遮罩面板叠着打开，层级必然出问题；已合并进一个顶层 `SyncSheet` 内切换 |

---

## 3. 总体架构与功能关联（技术路线图）

下图按 **UI → 业务服务 → 网络传输 → 数据存储与编辑器接缝 → 平台底座** 五层画清了模块关系、所用技术栈和 P0/P1/P2 分期（高清原图见 `images/tech-roadmap.png`）：

![技术路线图](images/tech-roadmap.png)

也可以用下面这张精简流程图在 Mermaid 预览里直接看主依赖链：

```mermaid
flowchart TD
    UI["UI 层：文件/更多菜单发布 + 同步与设备抽屉 + 四选一与对比弹窗"]
    G["GroupService + Discovery：UDP 发现、邀请配对、心跳在线"]
    P["PublishService：快照、rev+1、并发不超过3、回执记录"]
    R["ReceiveService：版本判定、四选一、分块接收与校验"]
    V["VersionModel + LineDiff：版本比较与行级 diff"]
    T["传输层：QSslSocket TLS 1.2+ 加密隧道（QTcpServer 包装 SSL 监听）+ 证书指纹 pinning + SAS 6位码配对 + HMAC 会话鉴权"]
    S["存储与写盘：JSON 原子账本 + VersionStore 覆盖前备份 + Document/replaceRange 覆盖"]
    PLAT["平台底座：Win11 Qt6 / Win7 Qt5.15 / Android Qt6"]

    UI --> G
    UI --> P
    G --> P
    G --> R
    P --> T
    R --> T
    P --> V
    R --> V
    T --> S
    V --> S
    S --> PLAT
    T --> PLAT
```

### 技术栈选型表（审核后确认）

| 用途 | 选型 | 新增外部依赖？ | 备注 |
| --- | --- | --- | --- |
| TCP 监听（TLS 服务端） | 自写 `SyncServer : public QTcpServer` 包装 `QSslSocket` + `startServerEncryption()`（TCP 47650，可配） | 无第三方网络库 | **不用 `QSslServer`**（Qt 5.15.2 头文件无此类）；Qt5/Qt6 同一实现 |
| TCP 客户端加密收发 | `QSslSocket`（`connectToHostEncrypted`，最低 `QSsl::TlsV1_2OrLater`） | 无第三方网络库 | `VerifyNone`（不查公网 CA），信任完全靠证书 SHA-256 指纹比对；`encrypted` 信号后才跑协议帧 |
| 自签名证书生成 | 仅在 `src/net/TlsIdentity.cpp` 内调 OpenSSL C API（RSA 2048、SHA-256、10 年有效），导出 PEM 给 Qt | 编译期需 OpenSSL 动态 SDK（运行库 Win7 已带 1.1.1，Qt6 需补打 OpenSSL 3 DLL） | Qt 无生成 X.509 的 API；只链动态导入库，禁链静态库；指纹配对模型不需要 CA |
| UDP 发现与扫描 | `QUdpSocket`（UDP 47651，可配）+ `QNetworkInterface` | 无 | 广播 + 按网卡实际子网掩码单播扫描；仅前台运行 |
| 鉴权与完整性哈希 | `QMessageAuthenticationCode`（HMAC-SHA256）+ `QCryptographicHash`（SHA-256） | 无（QtCore 内置） | HMAC 库 Qt 自带，**不要手写 HMAC，也不要为此引 blake3** |
| 压缩 | `qCompress` / `qUncompress`（zlib） | 无（QtCore 内置） | 文本可省 60%–75% 流量；必须先查解压头声明长度，防解压炸弹 |
| 原子落盘 | `QSaveFile` / 临时文件 + `QFile::rename` | 无 | `content://` SAF URI 不支持直接 `QSaveFile`，复用 `Document` 工作副本回写 |
| 后台 diff / 哈希 | 独立 `QThreadPool` + `QRunnable` + `std::atomic_bool` 取消标志 | 无 | **不共用 `FileTaskRunner` 单例线程**；socket 与定时器留在网络事件循环线程 |
| JSON 账本读写 | `QJsonDocument` / `QJsonObject` + 临时文件原子替换 | 无 | `groups.json` / `doc-index.json` 等立即落盘；损坏备份成 `.corrupt` 后自愈 |
| UI 与 diff 展示 | QtQuick（QML）+ `DiffModel`（`QAbstractListModel` / `QObject`） | 无 | Win7 Qt5 需手动登记进 `src/compat/Qt5QmlRegistration.cpp` |
| 二维码（仅 P2 可选） | `qrencode` 静态小库（仅编码，不识别） | 仅 P2 一个极小的 C 库（可选） | 不引摄像头扫码库；且只在“路由可达”时有用 |

---

## 4. 审核发现的 10 个硬伤与修正结果（均已在两份方案文档落地）

### ① Win7 被错误排除（平台决策过时）
- **原稿**：D1 写“不支持 Win7（Qt 6 不支持）”，§3.2、§11、T51 均排除 Win7。
- **审核事实**：当前仓库早已通过 `LITEMARK_USE_QT5=ON` 支持 Win7（Qt 5.15.2 + MSVC 2022）。同步层所用 `QTcpSocket` / `QUdpSocket` / `QCryptographicHash` / `QSaveFile` / `QMessageAuthenticationCode` 全是 Qt 5.15 就有的 API，**与 Win7 没有硬冲突**。
- **修正**：D1 改为支持 Win7（Qt 5.15 构建线）；§11 平台表加入 Windows 7（P0 同源）；补充 Qt5 编码红线（禁用 `QByteArrayView`、`QStringView` 专属重载、`QChronoTimer`、`QHttpHeaders`；定时器统一 `QTimer`；离线判断用单调时钟 `QElapsedTimer` 防止改系统时间误判离线）。

### ② Qt5 构建与 QML 类型注册清单写错（Win7 必踩坑）
- **原稿**：写“新 `.cpp` 加进 `qt_add_executable`、`.qml` 加进 `qt_add_qml_module`”，完全没有提 Qt5 类型注册文件；还计划新建 `src/net/` 同时没约束 QML 目录。
- **后果**：Win7 分支编译时源文件/ QML 文件没进目标，或者 Qt6 上 `DiffModel` 正常显示、Win7 启动直接 QML 报错。
- **修正**：写死 `.cpp/.h` 加进 `LITEMARK_SOURCES`；QML 放 `qml/ui/` 并加进 `LITEMARK_QML_FILES`；所有 `QML_NAMED_ELEMENT` / `QML_SINGLETON` 同步登记进 `src/compat/Qt5QmlRegistration.cpp`（并在 T26/T30 验收里明确 Win7 Qt5 下实测打开）。

### ③ TCP 帧格式缺“负载长度”和上限保护（协议层阻断 bug）
- **原稿**：`[u32 headerLen][header JSON][payload]`，JSON 示例里没有规定 `payloadLen` 必填，也没写 `u32` 字节序（大端/小端）、最大 header 和 payload 上限。
- **后果**：TCP 是字节流，粘包时解析完 JSON 后**不知道后面跟多少字节二进制 payload**，无法准确切出下一帧；且不限制长度时，一个伪造 JSON 写 `headerLen: 4000000000` 就能把内存吃光；`qUncompress` 信任数据头 4 字节解压大小，存在“解压炸弹”风险。
- **修正**：§7.1 与 T09 明确：长度字段大端（`qToBigEndian`），JSON 头必带 `payloadLen`；`headerLen ≤ 64 KB`、块解压后 `≤ 1 MiB`、单帧总长 `≤ 2 MiB`；解压前校验 `qCompress` 头 4 字节声明长度 ≤ 1 MiB；握手 5 秒超时、单 IP 未认证连接 ≤ 8 个；`proto` 版本降级只允许降功能，**不允许关掉鉴权**。`DECISION` 帧枚举统一成 `inbox / overwrite / compare / reject`（原稿 `accept / saveAs` 与四选一文案对不上）。

### ④ 鉴权与会话存在三处漏洞（安全设计缺口）
- **原稿问题**：
  1. `GROUP_JOIN` 交换长期 token 只说“走加密/TCP”，未说明怎么防同网段被动抓包偷走 token（配对邀请本身是未认证帧）。
  2. 握手鉴权通过后，没有要求后续业务帧绑定这条已认证的 socket——攻击者只要连上 47650 自报一个 `deviceId`，或利用未鉴权帧就能冒充/干扰。
  3. `peers.json` 写存“token 摘要”，但 HMAC 需要的是完整密钥本身，存摘要没法算 HMAC；`peers.json` 与 `groups.json` 重复存密钥也容易不一致。
- **修正（已升级为 P0 TLS 全套方案）**：
  - **传输加密**：全部业务连接跑在 `QSslSocket` TLS 隧道里（最低 `TlsV1_2OrLater`），被动抓包只能看到密文，正文与 token 都不会出现在网线明文里。
  - **防主动中间人（SAS 6 位安全码）**：首次配对在 TLS 内交换随机 `nonce`，双方用**本端实测的两端证书 SHA-256 指纹**排序后 + nonce 计算同一个 6 位码（`HMAC-SHA256` 取前 4 字节 `% 1000000`），双方屏幕大字显示并目视核对一致后点击确认。中间人转发时两侧是两条独立 TLS 连接、证书指纹不同，算出的 6 位码几乎必然不同。确认后在 TLS 内直接下发 `token`，无需手写 PBKDF2。
  - **会话强绑定与指纹固定**：指纹一律从 `QSslSocket::peerCertificate()` 本地计算（**不信包体 JSON 自报的 `fp` 字段**），已配对设备每次连接先比 `certFp` 再验组 `token`，socket 与已认证的 `peerDeviceId` + `certFp` 绑定，包体伪造身份无效；移除成员时同时撤销 token 与指纹信任，无需维护证书吊销列表。
- **TLS 落地后剩余的真实边界（告知用户即可，不再是明文漏洞）**：① 用户若不看屏幕直接乱点“一致”，目视核对 SAS 形同虚设——UI 必须用大字码和明确文案引导；② 本机 `identity/key.pem` 若被恶意软件直接从硬盘读走，对方可冒充本机（属操作系统账户被攻破范畴，超出局域网协议防护范围）；③ Win7 随包的 OpenSSL 1.1.1k 版本偏老（1.1.1 分支官方支持已结束），T52 已列入**同 ABI 升级到 1.1.1w** 的替换验证。

### ⑤ “收件箱另存到工作区分配新 docId”让后续更新永远失效（逻辑自相矛盾）
- **原稿**：§5.4 规则 7 和 T27 写“收件箱条目另存到工作区时分配**新 `docId`**”。
- **后果推演**：A 给 B 发文档 X（`docId=D1`，`rev=1`），B 选“不覆盖进收件箱”，觉得不错点“另存到工作区”。若 B 给它分配了新 `docId=D2`，等 A 改完发 `rev=2` 时，`D1` 在 B 的工作区里还是找不到映射——**这份文档之后的每次更新都会被当成“新文档”重新进收件箱**，升级链路断掉。
- **修正**：收件箱条目转正另存到工作区时**默认继承来源 `docId`**（更新 `doc-index.json` 的路径映射与基线 hash）；只有用户明确点“作为独立副本保存”才分配新 `docId`。同时补充 Android `st_ino` 在 FUSE/外置存储上可能不稳定，只作辅助线索不作唯一身份依据。

### ⑥ 分叉与“本地已改”判定逻辑有误
- **原稿问题**：
  1. 用 `baseRev ≠ 本地 rev` 判分叉，且示例写 `rev:12, baseRev:9` 语义不明。若只是漏收了中间版本（本地在 #10、对方从 #11 改出发 #12，本地根本没动），按这个公式会**误判为分叉**。
  2. 本地保存编辑**不涨 `rev`**（§5.1 明确 rev 只在发布时涨）。因此接收方把文档改了几行并本地保存后，`dirty` 变回 `false`、`rev` 也没变——原稿的“dirty 检查”完全拦不住，远端一推直接覆盖掉本地改过的内容。
  3. `hash` 没规定是否包含换行符差异——Windows CRLF 与 LF 仅换行不同就会算出不同 SHA-256，造成“版本号相同但 hash 不同”的假冲突。
- **修正**：引入 **canonical hash**（统一 UTF-8、无 BOM、换行归一 `\n` 后算 SHA-256）与 **`baseHash`**（发布者本次编辑前的基线正文 hash）：
  - `hash` 用于跨端比较与冲突判断，不受 CRLF/LF 差异干扰；
  - 分叉判断主看 `baseHash` 与本地当前 canonical `hash` 的关系（配合已知基线匹配区分“漏收中间版的正常快进”与“双方都独立改过”）；
  - 本地 dirty **或** 本地当前 hash ≠ `doc-index.json` 里上次同步基线 hash 时，都视为“本地有改动”，覆盖必须显式确认并优先引导对比。`baseRev` 仅作版本号展示参考。

### ⑦ P0 / P1 / P2 阶段划分自相矛盾（排期与依赖断裂）
- **原稿矛盾点**：
  - 正文和 §5.4 强调“大文件覆盖后不可撤销，**覆盖前备份是唯一兜底，必须做**”，但任务清单把版本库备份与“备份失败禁止覆盖”放在 **P1 的 T39**，而 P0 的 T13 和验收表第 4 条就要求“覆盖可回滚”——P0 时还没实现备份！
  - P0 协议自检 T32 期望输出 `resume=ok revoke=ok`，但 `resume`（T37）在 P1、`revoke`（T40）也在 P1，P0 自检永远过不去。
  - P0 的 `ReceiveDialog`（T28）要求处理“冲突/分叉”，但对应任务 T43 排在 **P2**，且 `tasks` 的 P0 验收写“两端同时改判分叉”、T02 又要测七种判定，三处互相打架。
- **修正（不改原任务编号 T01–T51，仅末尾新增 T52，方便追踪）**：
  - **P0 必须具备**：`T03` 的核心版本备份与最小回滚 API（备份失败禁止覆盖）、`T02` 七种基础数据判定（含 `baseHash` 快进区分）、基础四选一与 `DiffView`（T30）、三端 Qt5/Qt6/Android 互通验收。
  - **移到 P1 的项**：`T39` 缩窄为**历史版本列表 UI**（核心备份已在 P0）；`T43` 从 P2 前移到 P1（编号保留），专做漏收链匹配、跨 `origin` 冲突与对比引导强化；`T32` P0 自检去掉 `resume`/`revoke`，分别并入 T37、T40 的验收。

### ⑧ 网络寻址、AP 隔离与防火墙判断有事实性错误
- **原稿错误**：
  1. 写死枚举 `/24` 子网——遇到 `/16` 校园网或 `/28` 小网段会漏扫或扫错；对网段里 254 个地址“未应答再 TCP connect 兜底”会产生大量 TCP RST 噪音，像端口扫描器。
  2. 声称“AP 隔离下可以用二维码 / 手动 IP 建组”（§6.4、T48、§13 验收）——**AP 隔离是二层阻断客户端互访，知道了对方 IP:端口 照样连不通**，二维码也救不了。QR 只解决“广播被禁、但 IP 路由可达”的寻址问题。
  3. T21 说通过“监听失败”判断 Windows 防火墙拦截，并自动运行 `netsh advfirewall`——`QTcpServer::listen()` 成功只说明本地端口绑上了，**外网能不能连进来取决于防火墙入站规则**；`netsh` 又需要管理员权限。
  4. T20 重复添加已存在的 `ACCESS_NETWORK_STATE` 权限。
- **修正**：Discovery 改用 `QNetworkInterface` 实际掩码、过滤回环/未连接/169.254/虚拟网卡、网段扫描数封顶 1024；广播改为前台 **10 秒一包**（原 2 秒过密），TCP connect 只做已知候选地址验证；AP 隔离改为**明确报错并引导换非访客 Wi-Fi**，二维码测试场景改为“路由可达但广播被禁的跨子网”；防火墙明确区分“端口占用”与“远端超时疑似被拦”，靠系统防火墙弹窗 + 手动说明，**不自动跑 netsh**；Android 只补缺的 2 个权限，`MulticastLock` 直接在 Java `onResume`/`onPause` 管理。

### ⑨ UI 面板层级与入口散落（会跟现有抽屉打架）
- **原稿问题**：
  - 规划了 `SyncSheet`、`GroupPanel`、`DeviceListPanel`、`PublishHistoryPanel`、`InboxPanel` 等多个独立面板，Q4 又说成员入口“待定（设置里还是侧栏）”。
  - 如果照搬侧栏第 4 个分段：`SidePanel` 的分段控件在 210dp 最小侧栏宽度下已排满 3 段，塞第 4 段太挤。
  - 如果把 `SyncSheet` 塞进 `SettingsSheet`：两者都是 `z:40` 的 `SideSheet` 全屏遮罩，会互相抢遮罩（项目里 `SettingsSheet` 打开 `AboutDialog` 就是专门避开这个问题的）。
  - 菜单项文字若拼动态未读数（如“收件箱(3)”），自检 `triggerMenuAction` 按固定字符串匹配会失效。
- **修正（见 §5 完整 UI 方案）**：合并为**一个**挂在 `Main.qml` 顶层的 `SyncSheet`（页签：`成员 / 收件箱 / 记录` + 右上角齿轮进设置子页）；`GroupPanel`/`DeviceListPanel`/`InboxPanel`/`PublishHistoryPanel` 降级为 `SyncSheet` 内部子组件，不叠独立全屏遮罩。菜单项文字固定，未读角标画在图标/面板内。

### ⑩ 自检规范与仓库现状脱节
- **原稿问题**：自检命令全用 `LITEMARK_REV_TEST=1 --rev-selftest` 形式，T49/T50 还要改 `AGENTS.md` 和 `docs/changelog.md`（这两个文件在当前分支 `345a90d` 已被删除）。
- **修正**：统一为纯命令行参数（`--rev-selftest`、`--sync-selftest`、`--group-selftest` 等），在 `main.cpp` 现有参数循环里注册；自检数据目录强制指向独立临时目录，防止在开发者本机跑自检把真实配置/组清掉；文档收尾改到 `docs/next/0.2/`、`README.md`、`docs/release-notes.md` 和 `docs/worklog/`。

---

## 5. UI 入口在哪里？交互路径怎么走？（已定方案）

下面这张图给出入口位置、四条主要交互路径和异常边界（高清原图 `images/ui-interaction-flow.png`）：

![UI 交互路径图](images/ui-interaction-flow.png)

### 5.1 为什么选这样的入口？（对设计原则的对照）

设计稿 D 系列原则要求：**零新增按钮歧义、文档级入口优先、不做复杂后台、管理类操作集中**。我们据此定了 **“一发、一管、一被动”** 三个入口：

1. **“发这篇文档” → 文件 / 更多菜单里的「发布…」**
   - 桌面（Win7/Win11）：顶栏 `文件` 下拉菜单，紧跟在「另存为…」下面（符合“文档级动作跟保存/导出放一起”的直觉）。
   - 手机（Android）：右上 `⋯`（`moreBtn`）菜单，紧跟在「另存为…」下面。
   - 不加键盘快捷键（D11），不放常驻大按钮，不占手机顶栏宝贵的文件名空间。
2. **“管设备、看收件箱、查回执” → 统一「同步与设备」抽屉 `SyncSheet`**
   - **桌面**：顶栏右侧设置齿轮旁放一个同步图标按钮（新增小图标，进面板）；也可以从 `设置` 里的同步说明跳到它。
   - **手机**：放在 `⋯` 菜单里，固定文字 `同步与设备`（不拼数字，角标画在面板内或更多按钮角上）。
   - **面板内部结构**：打开后顶部就是三个页签 `成员` ｜ `收件箱` ｜ `记录`，右上角一个小齿轮进 `同步设置`（17 个 `sync/*` 设置项放这里，不堆在设置首页里）。
   - **为什么不放侧栏第 4 个页签**：`SidePanel` 是找文件、最近打开和文章目录的地方，210dp 宽排 4 个分段太挤；而且收件箱/回执属于同步状态，跟目录层级不是一类事。
   - **为什么不只埋在设置里**：收稿后要看收件箱、推送后要查回执，属于**高频回看动作**，藏进二级设置菜单要多点 2–3 次，违背“像聊天工具一样方便回看”的初衷。

### 5.2 入口与平台对照表

| 场景 | 桌面（Win7 Qt5 / Win11 Qt6） | 手机（Android） | 墨水屏（P1） |
| --- | --- | --- | --- |
| 发布当前文档 | `文件` → `发布…` | `⋯` 菜单 → `发布…` | `文件` → `发布…`（仅手动发） |
| 管理成员 / 建组 / 邀请 | 顶栏齿轮旁同步图标 → `SyncSheet`「成员」 | `⋯` 菜单 → `同步与设备` →「成员」 | 同桌面入口，仅手动邀请 |
| 查看/处理收件箱 | 顶栏同步图标（带未读小圆点）→「收件箱」 | `⋯` →「同步与设备」（带未读提示）→「收件箱」 | 静默进收件箱，只更新角标，不弹窗 |
| 查看发布结果与回执 | 顶栏同步图标 →「记录」 | 「同步与设备」→「记录」 | 「同步与设备」→「记录」 |
| 默认接收策略等偏好 | `SyncSheet` 右上齿轮（或 `设置` 内快捷跳转） | `SyncSheet` 右上齿轮 | 默认同 `sync/einkQuiet = true` |
| 收到邀请 / 收到推送 | 顶层 `InviteDialog` / `ReceiveDialog`（`Popup` 模式，参照 `AboutDialog`） | 同左（App 在前台时弹；切后台未处理记 pending，回前台补处理） | 默认 `einkQuiet`：邀请/收稿都不连弹，进列表角标 |

### 5.3 核心交互时序（发布到回执，用序列图直观看）

下面这段 Mermaid 在 LiteMark 的 Mermaid 预览里可以直接渲染：

```mermaid
sequenceDiagram
    participant U as 发布者
    participant H as 主设备 App
    participant M as 成员端 App
    participant V as 成员用户
    Note over H,M: 首次配对时已完成 TLS 连接与两端 6 位安全码核对（日常重连只查证书指纹+token）
    U->>H: 点「发布…」并确认成员与备注
    H->>H: 冻结正文快照并分配新 rev（本地号加一）
    H->>M: 建立加密会话（TLS + 指纹/token 鉴权）并发送 PUBLISH_OFFER
    M->>V: 按策略弹出四选一（或按规则静默进收件箱）
    V->>M: 选择「覆盖」
    M->>H: 回复 DECISION{overwrite}
    H->>M: 分块发送 CHUNK（1 MiB 一块，带块哈希）
    M->>M: 先备份本地旧版到版本库，再落盘替换
    M->>H: 返回 ACK 与 RECEIPT（结果=overwrite）
    H->>U: 在「同步与设备 · 记录」更新成员回执
```

---

## 6. 修正后的落地路线图（任务执行顺序与卡点）

`tasks-publish-subscribe.md` 里原 T01–T51 的编号保持不变（另在末尾新增 P0 任务 **T52 TlsIdentity 与 OpenSSL 环境**，共 52 个任务），但**执行先后关系**建议严格按下面这条链推进，避免做到一半发现底层接口变了：

### 第一批：P0 安全闭环（先把“发出去、收得到、不丢数据、回执准”做扎实）

1. **纯数据地基（互不依赖，可并行写、全部先有自检）**
   - 先行：`T01` DocRegistry（含收件箱继承 `docId`）、`T02` VersionModel（canonical hash + `baseHash`）、`T07` LineDiff。
   - 紧跟存储四件套：`T03` VersionStore（**覆盖前备份核心先做**）、`T04` InboxStore、`T05` PublishStore、`T06` PeerStore + `T08` GroupStore（每次变更立即原子写）。
2. **协议、证书与网络会话**
   - **并行先行**：`T09` SyncProtocol（定死帧格式、`payloadLen`、上限、`DECISION` 枚举与 `PAIR_NONCE`/`PAIR_CONFIRM` 配对帧）+ **`T52` TlsIdentity 与 OpenSSL 环境**（生成/保存自签 RSA 证书；CMake 动态链接 OpenSSL；Qt6 Windows 打包只留 `qopensslbackend` 并补 OpenSSL 3 DLL；Win7 运行库建议升级验证 1.1.1w）。
   - 两者就绪后 → `T10` SyncServer / SyncSession（`QTcpServer` 包装 `QSslSocket` 监听、客户端 `QSslSocket`、收到 `encrypted` 信号后才跑协议、指纹比对 + HMAC 挑战握手、会话身份绑定 + 超时/连接限额）。
   - 再并行接上 `T15` 三级鉴权边界（TLS 前零协议字节 / TLS 内未配对白名单 / 已配对指纹+token 全功能）和 `T11` 组服务（`T11` 里把 **SAS 6 位码核对与 TLS 内 token 下发**及 `QTimer` + `QElapsedTimer` 心跳一起做）。
   - `T14` Discovery（实际掩码扫描 + 广播）与 `T11` 联调通：**这一步达成后，两台电脑能在列表里互相搜到、邀请入组、亮在线绿点**——第一个可演示里程碑。
3. **收发与覆盖闭环**
   - `T12` PublishService（快照、并发 ≤3、回执；预留 `revoked` 字段不做撤回）+ `T13` ReceiveService（流式收块、`(docId, rev, origin)` 去重、**调 T03 强制备份后再覆盖**）+ `T16` 离线补收策略（只补每个 `docId` 最新一版，被移除成员不补）。
   - `T18` Document 接缝（已打开 `replaceRange` + `save()`，未打开保编码原子写，SAF 走工作副本）保证覆盖/转正不破坏原编辑器行为。
4. **平台生命周期与防火墙（让真机网络通起来）**
   - `T19` 单实例挂接与前台重连（用 `applicationStateChanged`）→ `T20` Android 权限与 Java `MulticastLock` → `T21` Windows 端口占用 / 防火墙区分提示。
5. **UI 汇合（从第一天起保持 Qt5 同步编译）**
   - 先做面板骨架与静态状态：`T17` 设置键 → `T22` `SyncSheet` 骨架 → `T23`/`T24`/`T25`/`T27`/`T29` 五个子页组件填入。
   - 再做动作弹窗与对比：`T26` 发布入口与 `PublishDialog` → `T28` `ReceiveDialog` → `T30` `DiffView`（每加一个 C++ 类型就查一次 `Qt5QmlRegistration.cpp`）。
6. **自检与三端真机验收（P0 出口门禁）**
   - `T31`–`T35` 五个纯 CLI 自检全过；**Win7(Qt5) ↔ Win11(Qt6) ↔ Android** 三向交叉跑：邀请入组、四选一覆盖、撤销/回滚、拒绝去重、离线补最新版、16 MB 小于 5 秒、移除成员断连保留文档。

> **一句话卡点**：**T30（DiffView）不做完，“对比预览”就是假按钮；T03 核心备份没上线，绝不开 P0 的覆盖入口。**

### 第二批：P1 好用增强（闭环稳定后再加，不阻塞 P0 使用）

- **传输效率**：`T37` 断点续传与块级增量（`.bitmap` 只补缺块）+ `T38` 大文件分档（8 MB–1 GB 阈值与 1 GiB 硬上限、不整篇进内存）。
- **安全与体验**：`T40` 撤回（补测 `revoke=ok`）+ `T41` 重连退避（3 s → 10 s → 30 s → 120 s 封顶）+ `T43` 分叉链匹配与对比引导强化（从 P2 前移）+ `T39` 历史版本列表 UI。
- **diff 性能与墨水屏**：`T36` 分页/块级概览/线程进度（16 MB <2 s）+ `T42` 墨水屏黑白静默模式。

### 第三批：P2 场景扩展（只在特定网络或平台需要时做）

- `T44` 扫描网卡/邻居表调优、`T45` Android SAF 场景完善（复用 `Document` 工作副本，不另起裸写流）、`T46` 麒麟/Ubuntu 打包与防火墙提示、`T47` 并发与配额限额、`T48` 二维码/链接兜底（只解决广播被禁但 IP 可达的场景）。

---

## 7. 审核时还顺手排掉的“小坑”（实现时请对照）

- **编码与换行双字段**：`Document` 自己有 `m_lineEnding`/`m_bom`，`MarkdownLineModel` 有 `eol()`，`Document::writeTo` 落盘时用的是 `m_lineEnding`。未打开文件直接写盘时，务必先读原文件用 `decodeFile` 判断原编码/BOM（例如原来是 GBK/ANSI），再编码回去，否则 UTF-8 覆盖 GBK 会让外部阅读器乱码。对已打开文档 `replaceRange` 后调 `doc.save()`，自然会沿用 `Document` 原编码与换行设置。
- **SAF 路径不是本地文件路径**：`content://...` 字符串交给 `QFileInfo`/`QFile` 会失败。`Document` 内部已经通过 `contentWorkingPath` 建本地缓存副本再 `copyFileToUrl` 回写——凡是涉及 `filePath` 匹配、`fileId`、未打开原子写的地方，先走 `AppController` / `Document` 的路径归一接口，不要直接把 `content://` 当磁盘路径。
- **对比预览也要传全文**：用户点“对比预览”时，必须先把远端正文拉到本地 `staging` 才能做 diff。64 MB 的文件点“对比”就意味着先拉 64 MB 再决定要不要——界面要显示正在下载的进度和取消按钮，不要点完干等 10 秒像卡死（已在 §7.3 / T30 补上）。
- **墨水屏别开自动弹窗**：`ReceiveDialog` 每次弹出和关闭都是大面积闪屏。P1 之前如果在墨水屏测试包里跑 P0，建议测试包先默认开启“静默进收件箱”，避免未适配前体验太差。
- **自测固定端口号冲突**：同一台电脑开两个测试实例时，第二个实例抢不到 47650。真实场景单实例无影响，但开发联调时 `sync/port` 应支持手动改端口并在 UDP 探测包 `tcp` 字段里通告真实监听端口（方案原本已有 `tcp` 字段，保持用它连即可，不要写死只连 47650）。
- **关联参考文档本地已不在**：`docs/design-eink-companion.md` 和 `docs/design-workspace-provider.md` 在当前分支本地已删除（只留在 `origin/main` 历史里），本次已在设计稿头部注明，不需要为此恢复旧文档也能开工。

---

## 8. 关键拍板记录与剩余待拍板项

1. **Q1：局域网内文档正文是否加密？→ 已拍板：TLS 加密 + 自签名证书指纹配对纳入 P0（2026-12-29）。**
   - 已同步进 `design-publish-subscribe.md`（§3.2、§4.3 重写、§6.5、§7.1/§7.2、§12、§13）与 `tasks-publish-subscribe.md`（0.2 硬规则、T09–T11/T15/T25/T33，并新增 **P0 任务 T52 `TlsIdentity` + OpenSSL 构建/打包**与 `--tls-selftest` 自检项），两张路线图 PNG 已同步重绘。
   - 实现路线定稿要点（已按本机环境核实）：
     1. 监听端不用 `QSslServer`（Qt 5.15.2 没有该类），统一用 `SyncServer : public QTcpServer` 包装 `QSslSocket`；客户端直接用 `QSslSocket`；强制 `TlsV1_2OrLater`，不提供关 TLS 的开关。
     2. 仅 `TlsIdentity.cpp` 用 OpenSSL C API 生成 RSA 2048 自签证书导出 PEM 交给 Qt，链接**动态导入库**；日常连信任靠 `peerCertificate` SHA-256 指纹固定 + 组 `token` 双重校验。
     3. 配对时 TLS 内交换 nonce，两端按实测证书指纹算同一个 **6 位 SAS 安全码**，目视核对两端一致后点确认（零打字），确认后在 TLS 内下发 `token`；移除成员同时作废 token 与指纹信任，无需证书吊销列表。
   - **新增的工程前提（开工前必须备好，已写入 T52）**：
     - Win7/Qt5 构建机需准备一份 **OpenSSL 1.1.1 动态版开发 SDK（头文件 + `.lib`）**（运行 DLL 包内已有，不额外打包；建议把运行库 1.1.1k 升级验证为同 ABI 的 1.1.1w）；
     - Qt6 Windows 构建需 OpenSSL 3 SDK 用于编译 `TlsIdentity.cpp`，发布包补 `libssl-3-x64.dll`/`libcrypto-3-x64.dll` 并把 `plugins/tls` 中 `qschannelbackend.dll`、`qcertonlybackend.dll` 剔除（只留 `qopensslbackend.dll`）；
     - Android 现有 CMake 只把 OpenSSL 3 `.so` 打包进 APK，还需补 `target_link_libraries` 链接 `libcrypto_3.so` 与头文件目录（T52 第一件事是找到构建机上 `android_openssl` 头文件实际位置）。
2. **Q2：桌面顶栏齿轮旁是否新增一个「同步」小图标？→ 已拍板：纳入，按推荐位置加（2026-12-29）。**
   - 定案：桌面顶栏设置齿轮旁加固定同步图标（跟齿轮并排，未读收件箱带小圆点，点它直接开 `SyncSheet`「同步与设备」抽屉）；发当前这篇走 `文件` → `发布…`，手机端保持 `⋯` 菜单里的 `发布…` / `同步与设备`，不加手机顶栏图标、不占侧栏第 4 页签。`design-publish-subscribe.md` 中“（可选）”字样已去掉。
   - **Qt5 适配范围说明（针对你的反馈）**：同步网络层、版本/账本逻辑和界面主流程全部用标准 Qt（C++ QtCore/QtNetwork + QML）写，不为桌面端写 Win32 原生代码；Qt5 适配集中在同一套代码下的 `LITEMARK_USE_QT5=ON` 编译开关、`Qt5QmlRegistration.cpp` 类型登记，以及禁用 Qt6 专属 API（不用 `QByteArrayView`/`QChronoTimer`/`QSslServer` 等）。Win7/Qt5 桌面作为主适配与验证重点跑通后，Win11/Qt6 与 Android/Qt6 复用同一份 `src/net/` 和 `qml/ui/` 源码，只有少量平台桥接（防火墙提示、Android 多播锁与 SAF）各自保留。
3. **Q3：Win7 是否纳入 P0 第一批真机互通验收？**
   - 我在修订稿里**已默认纳入 P0**（既然 LiteMark 已正式支持 Win7，同一套代码只在 Qt5 下编一下而不做真机验收，很容易漏掉 `Qt5QmlRegistration` 和防火墙这类只在真机暴露的问题）。如果你希望 P0 先只做 Win11 + Android，Win7 放 P1，告诉我一声即可把验收表里 Win7 的位置后移（代码依然保持 Qt5 可编译）。

4. **补充拍板：同步是单文件还是多文件？只发当前打开的还是所有 Tab？→ 只同步当前激活的这一篇（D16，2026-12-29）。**
   - **按文档维度 = 单篇**：一次「发布…」只发发起那一刻当前激活 Tab 的那一篇，**绝不同步 Tab 栏里所有打开的文档**，也不做 P0 多文件打包。理由正是你担心的两点：Tab 开得多（20 个、50 个）全推会把接收端弹窗/收件箱轰炸爆；而且 Tab 栏里常放着只是用来参考的稿子，推过去有**误发私人草稿/资料**的隐私风险。
   - **按接收人数维度 = 可多人**：这“一篇”文档可以一次发给一个、勾选几个或整个组的成员（1 对 N 分发，并发 ≤3，离线成员后补最新版）。想发几篇不同文档，就切 Tab 逐篇点「发布…」，各自独立记账与四选一。
   - **防串稿实现铁律（已写进设计 §7.3、任务 T12/T26）**：`PublishDialog` 弹出瞬间就用 `QPointer<Document>` 锁定当前 `Document` 并把文件名写进弹窗标题；用户弹窗期间切了 Tab 再点确认，发的仍是弹窗标明的那篇（绝不能点确认时才去取 `currentDocument`）；目标文档中途被关闭则关掉弹窗提示重来；没打开任何文档时点「发布…」只轻提示“请先打开一篇文档”，不发帧。
   - **给未来留的口子（不占 P0/P1）**：如果以后真的有“一次发 5 篇资料”的强需求，另立 P2 任务做成“显式勾选文件清单 + 接收端按一个批次汇总收纳/一次弹窗展示清单”，而不是拿 Tab 栏列表当待同步列表。

---

## 9. 本次审核改了哪些文件

- `docs/next/0.2/design-publish-subscribe.md`：D1 与平台表改为支持 Win7；补齐 Qt5 构建/注册/编码红线；修正帧格式 `payloadLen` 与长度上限、`baseHash`/canonical hash、收件箱转正继承 `docId`、覆盖路径分流、UI 入口定案（Q4，桌面顶栏同步图标已拍板）、防火墙与 AP 隔离表述；写入 **TLS 1.2+ 加密 + TlsIdentity 自签证书 + SAS 指纹码配对 + 指纹固定**（§3.2、§4.3、§6.5、§7.1/§7.2、§12、§13）；新增 **D16 只同步当前激活单篇文档** 与防切 Tab 串稿锁定规则（§7.3）并清理自检环境变量写法。
- `docs/next/0.2/tasks-publish-subscribe.md`：同步修正平台、构建自检规范、`LITEMARK_SOURCES` / `LITEMARK_QML_FILES` / `Qt5QmlRegistration.cpp` 要求；更新 T01–T21、T22–T30、T31–T35、T39–T51 的任务描述与验收标准；T43 从 P2 前移到 P1；补跨 Qt 大版本真机互通验收行。
- `docs/next/0.2/tech-review.md`（本文件，新增）。
- `docs/next/0.2/images/tech-roadmap.png`、`docs/next/0.2/images/ui-interaction-flow.png`（两张配图，新增）。

以上改动**只在 `docs/next/0.2/` 目录内**，未触碰当前工作区其它未提交的代码或文档，也未做任何 Git 提交。
