# 发布订阅任务清单

> 依据：`docs/next/0.2/design-publish-subscribe.md`（2026-12-29 修订）　｜　审核与路线图：`docs/next/0.2/tech-review.md`
> 状态：待开工　｜　平台：Windows 11 / 10（Qt 6）与 Windows 7（Qt 5.15 同源，P0 起）、Android 手机（P0–P1）、Android 墨水屏（P1）、麒麟 / Ubuntu（P2）
> 已排除：公网中继、成员回传、成员之间互相通信、后台常驻（**Win7 已支持，不再排除**）

## 0. 开工前约定

### 0.1 每项任务都要顺手做的三件事

1. 新增 `.cpp` / `.h` → 加进 `CMakeLists.txt` 的 `LITEMARK_SOURCES`；新增 `.qml` → 放进 `qml/ui/`（或已在 Qt5 `foreach(_dir ...)` 登记的目录）并加进 `LITEMARK_QML_FILES`（Qt5 没有 `qt_add_qml_module`，走 qrc/qmldir）；**新增 C++ QML 类型/单例必须同步登记到 `src/compat/Qt5QmlRegistration.cpp`**，否则 Win7 报 `is not a type`。
2. 新增命令行自检 → 在 `src/main.cpp` 参数解析循环里注册**纯命令行开关**（如 `--rev-selftest`），并在 `src/dev/SelfTests.h` 声明；**不加 `LITEMARK_*_TEST=1` 环境变量前缀**。自检所有数据目录注入到独立临时目录，不读写用户真实 `AppData`。
3. 双配置验证：`cmake --build build`（Qt6）之外，还必须用 `LITEMARK_USE_QT5=ON` 的构建目录跑通编译与纯数据层自检；涉及数据层的跑对应自检，别只看编译过。

### 0.2 硬约束（写代码前先看，都是这个项目踩过的坑）

| 约束 | 说明 |
| --- | --- |
| 文本真相在 C++ | 判定、落盘、版本维护、组成员管理全放 C++；QML 只做视图 |
| 覆盖按是否打开分流 | **已打开且有活动行模型**：`lineModel.replaceRange(0, lineModel.textSize, newText)`（默认 `typing=false`，一条撤销记录）+ `doc.save()`（内部已 `noteOwnWrite()`，watcher 不误报；`setText` 会清撤销栈，禁用）。**未打开 / 无活动行模型**：先备份，再按原编码/BOM/EOL 原子写盘（`QSaveFile` / 临时文件改名），不要临时实例化行模型解析大文件。**SAF 目标**：走 `Document` 工作副本 + `copyFileToUrl` |
| 换行 / 编码只认 C++ | `MarkdownLineModel::eol()` 是换行唯一出口；编码 / BOM 只认 `Document` |
| 读正文走带锁入口 | `lineText` / `textRange`，不要直接摸 `lines()` |
| 落盘一律原子、立即落盘 | 本地文件用 `QSaveFile` / "临时文件 + 改名"（SAF `content://` 不直接支持 `QSaveFile`，走 `Document` 工作副本写回）；**`groups.json` / `doc-index.json` / `published.json` / `received.json` 变更立即原子落盘，不走 `AppSettings` 的 400ms `m_syncTimer` 防抖，也不走 QSettings** |
| 只用 Qt 网络栈，TLS 强制开启 | 帧编解码/收发在 `QSslSocket` 字节流上做（Qt5/Qt6 共有）；**监听端 `SyncServer` 继承 `QTcpServer` 包装 `QSslSocket`**（本机 Qt 5.15.2 **没有 `QSslServer` 类**，不要引用 `<QSslServer>` 或 `qsslserver.h`），客户端直接用 `QSslSocket`；`QUdpSocket` 只用于明文探测广播（不含文档内容）；最低 `QSsl::TlsV1_2OrLater`，**不提供关闭 TLS 的开关**；不引第三方网络库、不做传输层抽象 |
| OpenSSL 使用边界（P0 已纳入） | OpenSSL 头文件与 C API **只允许出现在 `src/net/TlsIdentity.cpp`**（生成 RSA 自签证书再导出 PEM 给 `QSslKey`/`QSslCertificate`），其余文件只 include Qt 头；CMake 链接**动态导入库**（`OPENSSL_USE_STATIC_LIBS FALSE`，禁止链 `libcrypto_static.lib` 避免与 Qt 加载的运行库双份状态）；Android 除现有 `QT_ANDROID_EXTRA_LIBS` 打包外，必须额外 `target_link_libraries` 链 `libcrypto_3.so` 并加 include 目录；Qt6 Windows 发布包 `plugins/tls` 只留 `qopensslbackend.dll`（剔除 `qschannelbackend.dll` 与 `qcertonlybackend.dll`）并补齐 OpenSSL 3 DLL |
| 密钥与证书信任铁律 | 私钥永不离开 `AppData/sync/identity/`；指纹一律用本端 `QSslSocket::peerCertificate().digest(Sha256)` 计算，**不信 JSON 里自报的 `fp` 字段**；`encrypted` 信号之前禁止发送任何协议字节；SSL/应用鉴权任一步失败直接关闭连接 |
| 重活放工作线程（但不共用 FileTaskRunner 单例） | diff、大文件哈希、编码转换放独立 `QThreadPool` / 专用工作对象（1 MiB 块 / 40 ms 上报 / `std::atomic_bool` 取消）。**禁用 `FileTaskRunner::instance()` 单例线程**（单 `QThread` + `running()` 互斥，会卡死另存/导出且跑不了 3 路并发）。网络 socket 与 `QTimer` 留在所属事件循环线程 |
| 快照与流式分离 | 发布端快照用 `QString` 隐式共享值拷贝（发布时刻冻结，后台哈希/编码基于快照，不回头摸正在变的行模型）；**接收端必须流式分块落盘**，不把 64 MB 正文拼成一个 `QString` 常驻内存 |
| 扫描 ≠ 信任 | 扫描只给地址，**加入组才给推送授权**；邀请必须弹窗确认，**永不自动接受** |
| 扫描只在"前台 + 总开关打开"时跑 | 后台 / 锁屏不跑；未开 `sync/enabled` **绝不扫描** |
| 清理连接只断连接 | 移除 / 退组 / 解散**不删对方已接收的文档、收件箱条目、版本库** |
| 重新加入必须重走确认 | 不能静默恢复；token 随组成员关系作废 |

### 0.3 编号规则

`T01`… 顺序编号；「数据层」= 纯 C++、无 GUI 依赖、可单测、可并行开发。

---

## 1. P0 —— 能用

> 目标：扫描发现 → 一键邀请 → 被邀请端弹窗确认 → 入组；主设备发布（全部 / 部分成员）→
> 成员四选一；成员列表在线 / 离线正确；移除 / 退组 / 解散都对；发布端看到回执。

### 1.1 数据层（可并行，互相无依赖）

| # | 任务 | 位置 | 规模 | 验收 |
| --- | --- | --- | --- | --- |
| T01 | **DocRegistry**：docId 三级键匹配；`doc-index.json` 原子读写；打开 / 保存 / 另存为 / 关闭时刷新；记录基线 canonical `hash` 与 `maxSeenRev`；**收件箱条目另存到工作区默认继承 `docId`**（仅显式"独立副本"才新建）；索引损坏自愈 | `src/net/DocRegistry.{h,cpp}` | 中 | 改名后 docId 不变；同卷移动命中；普通另存 = 新 docId、收件箱转正 = 继承 docId 且下次推送能命中更新；索引删掉能重建 |
| T02 | **VersionModel**：版本描述（含 `baseRev` + `baseHash`）；canonical hash（UTF-8、无 BOM、LF 归一）计算；`compare()` 七种判定（分叉用 `baseHash` ≠ 本地当前 hash，避免漏收中间版误判）；`orderKey` 全序；`nextRev(local, maxSeen)` | `src/net/VersionModel.{h,cpp}` | 小 | 七种判定各有断言；CRLF 差异不误报 hash 不同；漏收中间版（本地未改）不判分叉；rev 单调 |
| T03 | **VersionStore**：版本库存 / 取 / 列；**覆盖前强制备份核心 API + 回滚 API（P0 必备，备份失败返回 false 禁止覆盖）**；条数 + 总 MB 双配额；LRU 淘汰；钉住不淘汰（完整历史列表 UI 在 T39） | `src/net/VersionStore.{h,cpp}` | 中 | 存 6 版只留 5 版；超配额淘汰最久未用；备份失败不改动原文件；回滚恢复正文与 hash 一致 |
| T04 | **InboxStore**：`inbox/` 落盘与命名；`staging/`（`.part` + 位图）；`received.json`（含 `groupId` / 撤回标记）；启动清理残留 | `src/net/InboxStore.{h,cpp}` | 中 | 断电残留启动即清；同 `(docId,rev,origin)` 拒绝后不再提示 |
| T05 | **PublishStore**：`published.json`；回执状态机；perPeer 记账；`revoked`；"哪些成员还没收到"查询 | `src/net/PublishStore.{h,cpp}` | 中 | 非法状态迁移被拒；重复上报幂等；离线成员标 `pending` |
| T06 | **PeerStore**：设备簿 `peers.json`（deviceId / name / lastHost / lastPort / lastSeen） | `src/net/PeerStore.{h,cpp}` | 小 | 首次启动生成 deviceId；地址更新不丢记录 |
| T07 | **LineDiff**：Myers 行级 diff + hunk；行内字符级对齐；EOL 不参与比较；预算与降级 | `src/md/LineDiff.{h,cpp}` | 中 | 12 用例：空文档 / 全删全增 / 重复行 / CRLF-LF 混用 / 超预算降级 |
| T08 | **GroupStore**：`groups.json`（`hosted` 我建的组 + 成员表 + `pendingInvites` + `rejectedBy`；`joined` 我加入的组）；建组 / 改名 / 加减成员 / 退组 / 解散；**每次变更立刻原子落盘**；限额校验（16 组 / 32 成员） | `src/net/GroupStore.{h,cpp}` | 中 | 变更后立即落盘；重启后状态一致；超限被拒；被移除的成员不会"复活" |

**T01 平台细节**：`fileId` 在 Windows（含 Win7）用 `GetFileInformationByHandle`（卷序列号 + 文件索引），Linux / 麒麟 / Ubuntu 真实路径用 `stat` 的 `st_ino`；**Android 外置存储（FUSE/sdcardfs）的 `st_ino` 可能不稳定，只作辅助线索**，SAF-only 退化用 URI documentId，主匹配仍以 `doc-index.json` 的 path/uri 映射为准。
**T07 预算**：≤ 5 MB 且 ≤ 20 万行全量；5–64 MB 只算行哈希 + 分页；> 64 MB 退化为 1 MiB 块级概览。

### 1.2 安全传输与网络层（T09 与 T52 先行并行；业务任务依赖 T02 / T05 / T06 / T08）

| # | 任务 | 位置 | 规模 | 验收 |
| --- | --- | --- | --- | --- |
| T09 | **SyncProtocol**：跑在 `QSslSocket` 字节流上的帧编解码（`[u32 headerLen 大端][JSON header][二进制 payload]`，**JSON 内必带 `payloadLen`**）；`DECISION` 枚举固定为 `inbox / overwrite / compare / reject`；**配对帧（`PAIR_NONCE` / `PAIR_CONFIRM`）** + **组帧** + `HEARTBEAT` + 发布帧 + `RECEIPT` / `REVOKE`；proto 协商（降级不降鉴权）；硬上限（header ≤64KB、块解压后 ≤1MiB、单帧 ≤2MiB）与解压炸弹头长度校验；未知帧 `ERR{UNSUPPORTED}` | `src/net/SyncProtocol.{h,cpp}` | 中 | 编解码往返；半包 / 粘包；超大 header/payloadLen 拒绝；伪造压缩长度拒绝；未知帧；proto 降级仍需鉴权 |
| T52（P0 新增） | **TlsIdentity 与 OpenSSL 构建/打包环境**（编号放末尾以免重排 T01–T51，执行顺序与 T09 并行最前）：① `TlsIdentity` 生成 RSA 2048 自签证书（SHA-256、10 年、CN=`LiteMark-<deviceId前8位>`、`CA:FALSE`）并持久化到 `AppData/sync/identity/`（POSIX 0600），损坏自动备份重建；`certFp = cert.digest(Sha256).toHex()`；OpenSSL 1.1.1 与 3.x 兼容 C API（`RSA_generate_key_ex`/`X509_*`/`PEM_write_bio_*`）**只写在这一个 `.cpp`**，导出 PEM 交 `QSslKey`/`QSslCertificate`；② CMake 动态链接 OpenSSL（`OPENSSL_USE_STATIC_LIBS FALSE`）：Win7/Qt5 用 `-DOPENSSL_ROOT_DIR` 指 1.1.1 动态 SDK，Qt6 用 3.x 动态 SDK，Android 补 `target_link_libraries` 链 `libcrypto_3.so` 与头文件目录（保留现有 `QT_ANDROID_EXTRA_LIBS`）；③ `stage-runtime.ps1` 增加 Qt6 分支：复制强校验 `libssl-3-x64.dll`/`libcrypto-3-x64.dll`，`plugins/tls` 只留 `qopensslbackend.dll`（剔除 `qschannelbackend.dll`、`qcertonlybackend.dll`）；④ Win7 随包 OpenSSL 1.1.1k 升级验证为同 ABI 的 **1.1.1w**（先验证 `QSslSocket::supportsSsl()` 与 HTTPS 图片正常） | `src/net/TlsIdentity.{h,cpp}`、`CMakeLists.txt`、`package/tools/stage-runtime.ps1`、`package/tools/openssl/` | 中 | `--tls-selftest` 全过；私钥权限正确且不外传；损坏重建指纹变化可感知；Win7/Win11/Android 包内 TLS 后端均为 OpenSSL | 
| T10 | **SyncServer（TLS 监听）+ SyncSession（加密会话）**（依赖 T09 + T52）：`SyncServer` 继承 `QTcpServer` 重写 `incomingConnection` 创建 `QSslSocket`（`setSocketDescriptor` → 证书/私钥/`TlsV1_2OrLater`/`VerifyNone` → `startServerEncryption()`），**Qt5/Qt6 同一实现**；客户端用 `QSslSocket` `connectToHostEncrypted`；**只在收到 `encrypted` 信号后启动协议**；已配对连接先比对 `peerCertificate` 指纹再跑 `QMessageAuthenticationCode` 挑战握手；**会话绑定已认证 `peerDeviceId` + `certFp`**；TLS 握手 5 s、应用鉴权 5 s 超时与单 IP 未认证连接 ≤8；断线清理；禁用 Qt6 专属 API | `src/net/SyncServer.{h,cpp}`、`SyncSession.{h,cpp}` | 大 | 未授权帧被拒；明文裸连 47650 被拒（收不到任何明文协议帧）；指纹不匹配立即断开；握手超时断开；伪造包体 deviceId 被拒；跨 Qt5/Qt6 本机回环互连通过；中途断线不留半截暂存 |
| T11 | **GroupService**：邀请（走 **TLS 加密直连**，离线进 `pendingInvites` 上线补发）；**SAS 6 位安全码配对**：TLS 内互发 16 字节 nonce（`PAIR_NONCE`），双方用本端实测两端证书指纹排序拼接 + nonce 做 `HMAC-SHA256` 取前 4 字节模 1000000 算出 6 位码，两端屏幕同时大字展示，双方各点"一致"（`PAIR_CONFIRM{ok}`）后**在 TLS 内下发 32 字节 token 并落库双方 `certFp`**；任一方点"不匹配"或 **60 s** 超时立即关闭连接；加入 / 拒绝（幂等、10 s 内只弹一次、已拒不再弹）；**移除（单选 / 多选 / 全部）**；成员退组；解散组；`HELLO` 应答 `GROUP_REMOVED`；**心跳 `QTimer` 10 s + `QElapsedTimer` 单调时钟 30 s 判离线**（防改系统时间误判）；token 随组成员关系交换与作废 | `src/net/GroupService.{h,cpp}` | 大 | 全部组操作行为正确；抓包无明文长期 token；被移除成员上线不补收；改系统时间不误判在线/离线；token 作废后重连被拒 |
| T12 | **PublishService**：输入为**发布弹窗已锁定的单个目标 `Document`**（D16：只处理这一篇，**接口签名只收单个 `Document*`/快照参数，不提供接收 `QList<Document>` 或遍历 Tab 的接口**）→ 冻结该篇快照（后台算 hash，不回头摸活动行模型）→ rev 分配 → **选成员（全部 / 勾选 / 跨组，同一篇可推多人）** → 并发 offer（**上限 3**，其余排队）→ 回执记账；离线补收；不可达**明确报错**（撤回放 T40，这里只预留 `revoked` 字段） | `src/net/PublishService.{h,cpp}` | 大 | 3 成员 1 离线 → `pending`，上线补收；并发上限生效；跨组不重复推；发布过程中继续打字不影响本次快照内容；同时开 10 个 Tab 时发出的 offer 只对应锁定的那一个 `docId` |
| T13 | **ReceiveService**：offer → 七种判定（含本地 hash ≠ 基线 hash）→ 策略 → 弹窗或自动 → `DECISION(inbox/overwrite/compare/reject)` → 收 `CHUNK`（**流式写 staging + 整体 SHA-256 校验**，内存不整篇常驻）→ 转正 → `ACK` + `RECEIPT`；dirty/本地已改检查；**覆盖前强制调用 T03 备份（失败禁止覆盖）**；**按 `(docId, rev, origin)` 跨组去重** | `src/net/ReceiveService.{h,cpp}` | 大 | 四选项四条路径各通；降级二次确认；拒绝后同版本不再弹；跨组重复 offer 只处理一次；模拟备份写满磁盘时原文件未被破坏 |
| T14 | **Discovery（扫描）**：UDP 探测包 JSON（含 `v/id/name/tcp/cap`）；广播 + 定向广播（前台 **10 s** 一包）；**按 `QNetworkInterface` 实际掩码算网段的单播扫描**（过滤回环、未连接、169.254 与虚拟/VPN 网卡或降权，网段扫描数封顶 1024，并发 ≤ 32，超时 200 ms；TCP connect 仅做已知地址验证不扫全网；前台 60 s 一轮 + "立即搜索"）；应答探测包；刷新 `lastHost` | `src/net/Discovery.{h,cpp}` | 大 | 同网段自动发现（含非 /24 掩码场景）；相邻路由可达子网能扫到；DHCP 换地址后仍连得上；切后台停止发包；虚拟网卡不产生大面积扫描 |
| T15 | **鉴权边界**：连接分三级放行——① TCP 未过 TLS：只跑 TLS 握手（`encrypted` 前零协议字节）；② 已过 TLS 但未入组/未配对完成：只放行 `PAIR_NONCE` / `PAIR_CONFIRM` / `GROUP_INVITE` / `GROUP_JOIN` / `GROUP_DECLINE` / `ERR`（以及 `PROBE` 发现应答），其余 `ERR{UNAUTHORIZED}`；③ 已配对入组设备：**每次先校验 `peerCertificate` 指纹 == 已存 `certFp`**（不一致直接断开）且 token 有效才放行 `HELLO` / `HEARTBEAT` / 发布与回执帧 | `SyncServer`、`SyncSession`、`GroupService` | 中 | 未配对连接不能发布/读清单；伪造证书指纹直接断连；token 作废或被移除后即使持有旧证书也重连被拒 |
| T16 | **离线补收策略**：只补**每个 `docId` 的最新一次发布**（不补历史）；`sync/offlineCatchUp` 关掉后只提示"有 N 篇可取"；被移除成员不补收 | `PublishService`、`ReceiveService` | 中 | 长期离线后上线只收到每个文档一版；关开关后不自动补 |

### 1.3 接入现有代码

| # | 任务 | 位置 | 规模 | 验收 |
| --- | --- | --- | --- | --- |
| T17 | **设置项**：按方案 §10 新增 `sync/*` 全部键（**去掉**黑白名单，**不加** relay）；`sync/*` 沿用 `persist()` + `m_syncTimer`（400ms 防抖仅用于 ini）；共用同一 `QSettings` 实例；**业务 JSON 账本不走这里** | `src/app/AppSettings.{h,cpp}`（界面在 `SyncSheet` 设置子页） | 中 | `LITEMARK_SMOKE_APPLY` 能改 `sync/*`；落盘；重启生效；关闭总开关后所有监听/扫描/收发立即停止 |
| T18 | **Document / DocumentModel 接缝**：发布入口（主线程取快照 + dirty + eol/bom/encoding + 本地 canonical hash）；覆盖分流入口（已打开有行模型 → `replaceRange` + `save()`；未打开 → 保编码原子写盘；SAF → 工作副本写回）；`Documents`（`DocumentModel`）按 `filePath` 查已打开文档并处理后台标签 | `src/core/Document.{h,cpp}`、`DocumentModel.{h,cpp}` | 中 | 已打开小文档覆盖可 Ctrl+Z 撤销；未打开文件覆盖不走行模型且保留原编码/BOM；watcher 不误报；本地 dirty / hash 偏离时按规则拦截 |
| T19 | **监听生命周期**：挂接 `main.cpp` 现有 `SingleInstanceServer` 判定结果（不另造一套锁），仅主实例起 `SyncServer`；Android 不走单实例；`sync/enabled` 关闭 / App 退出时释放端口并关会话；**回前台（`QGuiApplication::applicationStateChanged` → `Qt::ApplicationActive`）时立刻重连同步** | `src/main.cpp`、`AppController` | 小 | 开两个实例只有一个监听 47650；关开关后端口释放且连接断开；Android 切后台再回前台自动恢复同步 |
| T20 | **Android**：清单**只补** `ACCESS_WIFI_STATE` / `CHANGE_WIFI_MULTICAST_STATE`（`INTERNET` 与 `ACCESS_NETWORK_STATE` 已存在）；在 `LiteMarkActivity.java` 的 `onResume` / `onPause` 直接 acquire / release `WifiManager.MulticastLock`（Java 内闭环，不碰 Qt5/Qt6 JNI 类差异；静态引用计数防重复 acquire 漏 release） | `android/AndroidManifest.xml`、`android/java/app/litemark/LiteMark/LiteMarkActivity.java` | 中 | 真机同网段能扫到 UDP 广播与单播应答；锁屏/切后台锁释放且无扫描流量 |
| T21 | **Windows 防火墙与端口错误区分**：`listen()` 失败明确报"端口 X 被占用"并允许自动换端口（更新 UDP 广播里通告的 `tcp` 端口）；明文端口探针连入不会被误判为扫描可用（`SyncServer` 对非 TLS 握手超时断开）；`listen()` 成功但远端多次连接超时 → 提示"可能被系统防火墙拦截（当前网络为公用配置？）"并给出手动放行步骤，**不自动执行 `netsh`**（需管理员/UAC，且违反安装器零控制台黑框约定） | `src/net/SyncServer.cpp`、`AppController` | 小 | 故意占住 47650 → 提示占用或按策略换端口且对方能发现新端口；防火墙拦截时不报假"监听正常"而静默失败 |

### 1.4 UI（依赖 1.1–1.3）

| # | 任务 | 位置 | 规模 | 验收 |
| --- | --- | --- | --- | --- |
| T22 | **SyncSheet（统一「同步与设备」抽屉）**：挂在 `Main.qml` 顶层（`SideSheet` 模式，不嵌套进 `SettingsSheet`）；顶部 3 个主切换：`成员`（内嵌 T23/T24）、`收件箱`（内嵌 T27）、`记录`（内嵌 T29）+ 右上角齿轮进 `同步设置` 子页（`sync/*` 设置项，遵循"有标题不加描述小字"、同类并成小节） | `qml/ui/SyncSheet.qml` | 大 | 三个页签切换不叠独立遮罩；与设置双向同步；手机全屏/平板与桌面右侧抽屉显示正常；打开时收起同层设置/侧栏抽屉 |
| T23 | **GroupPanel（组管理）**：建组 + 起名；改名；扫描结果列表（标注"已在组内"）；勾选邀请；成员多选移除；全部清理；解散组；限额提示 | `qml/ui/GroupPanel.qml` | 大 | 建组 / 邀请 / 移除 / 解散都能走通；超限按钮禁用并提示 |
| T24 | **DeviceListPanel（SyncSheet「成员」页成员区）**：设备类型图标 / 设备名 / 组名 / **在线绿点·离线灰点** / 上次同步时间（在线状态由 C++ 信号推送，UI 不轮询）；操作（推送给他 / 移除 / 退组）；离线成员显示"离线 · 上次同步 xx"，并附一行提示「手机熄屏后不上线（省电设计）」 | `qml/ui/DeviceListPanel.qml` | 大 | 在线 / 离线与心跳一致；熄屏约 30 s 变离线；回前台恢复；墨水屏模式不高频闪烁刷新（倒计时文本按分钟粒度） |
| T25 | **InviteDialog（SAS 核对弹窗）**：双方屏幕同步展示**大号 6 位安全码**（格式如 `04 8291`，等宽醒目）+ 对方设备名 + 邀请方组名，引导文案"请对照两台屏幕上的数字是否相同"；按钮：【数字一致，同意加入】/【不匹配，拒绝】（邀请方同屏显示【确认邀请码一致】状态）；任一方点不匹配或 60 s 超时立即关闭本次配对；10 s 内重复邀请去重，已明确拒绝过的同组不自动重弹（主设备显式重发除外） | `qml/ui/InviteDialog.qml` | 中 | 弹窗文案含主设备名、组名与 6 位码；两端码一致断言；任一端点不匹配另一端立即收到关闭；拒绝后同组不自动重弹 |
| T26 | **PublishDialog + 发布入口（单文档作用域 D16，已拍板）**：`AppToolbar` 加 `signal publishDoc()`；**桌面（Win7 同）** 在 `fileMenu`（"另存为…"之后）、**Android** 在 `mobileMenu`（"另存为…"之后），菜单文字统一 `"发布…"`；`Main.qml` 接 `onPublishDoc:`——无打开文档时轻提示"请先打开一篇文档再发布"不弹窗；**有打开文档时弹出瞬间用 `QPointer<Document>` 锁定当前活动 `Document`**，弹窗标题/顶部大字显示该篇文件名（`发布文档：<文件名>`），弹窗内不可切换目标文档；**确认发布始终针对锁定的这个 `Document`，绝不重新取 `currentDocument`**（用户中途切 Tab 不会串稿），目标文档中途被关闭则自动关弹窗并提示重新发起；选成员（全部 / 勾选 / 跨组，1 对多分发给多人）、备注、dirty 时"先保存再发布 / 仅发布内存快照"选项；**同步中心入口（顶栏同步图标已拍板正式纳入）**：固定文字 `"同步与设备"`（桌面顶栏齿轮旁同步图标带未读圆点 + 手机 `mobileMenu` 项，角标不拼进 `text`），信号在 `Main.qml` 接开 `SyncSheet` | `qml/ui/AppToolbar.qml`、`qml/Main.qml`、`qml/ui/PublishDialog.qml` | 中 | `LITEMARK_SMOKE_MENU=file` 与 `"mobile"` 出图能看到；`triggerMenuAction("file","发布…")` 与 `triggerMenuAction("mobile","同步与设备")` 返回 true；Win7 Qt5 下同样编译运行通过；模拟开 10 个 Tab 从 A 发起、弹窗中切到 B 再确认，只发 A 那一篇（`activeOnly=ok tabSwitchNoDrift=ok`） |
| T27 | **InboxPanel（SyncSheet「收件箱」页）**：收件箱列表（标题 / **来源组 + 主设备名** / rev / 时间 / 大小）；新到角标（同步面板入口角标由它驱动）；撤回提示；条目操作（打开 / 对比 / 覆盖到原位置 / 另存到工作区 / 删除） | `qml/ui/InboxPanel.qml` | 大 | 条目带组与来源信息；不进工作区主索引；**另存到工作区默认继承来源 `docId`**（后续同文档推送能按 rev 升级，不反复当新文档弹窗） |
| T28 | **ReceiveDialog**：四选一（不覆盖进收件箱 / 覆盖 / 对比预览 / 拒绝）+ 判定信息（新文档 / 升级 / 降级 / 同版本 / 本地已改或分叉）+ 大小 + 改动摘要；降级二次确认；本地 dirty 或本地 hash 偏离基线时默认选中对比/收件箱（直接覆盖需显式确认） | `qml/ui/ReceiveDialog.qml` | 大 | 七类判定文案映射正确；降级点两次才执行；本地 dirty 时直接覆盖不可静默发生；点击对比预览能打开真实 DiffView |
| T29 | **PublishHistoryPanel**（SyncSheet「记录」页）：发布历史（标题 / rev / label / 时间 / 回执汇总）；每成员状态明细；撤回按钮（P0 先隐藏，待 P1 T40 实现后启用且仅最近一次可撤） | `qml/ui/PublishHistoryPanel.qml` | 中 | 回执与实际一致；撤回只对最近一次可用 |
| T30 | **DiffView（基础版）**：`DiffModel`（`QAbstractListModel` 或 `QObject` 属性暴露给 QML；若用 `QML_NAMED_ELEMENT` 必须同时登记 `src/compat/Qt5QmlRegistration.cpp`）+ 改动项列表 + 逐行视图；点击跳转；由 `Main.qml` 顶层打开（对比预览拉正文期间显示进度与取消） | `src/md/DiffModel.{h,cpp}`、`qml/ui/DiffView.qml` | 大 | 改动项数与 diff 一致；跳转准确；四选项里的"对比预览"在 Qt6 与 Win7 Qt5 下都能真正打开 |

### 1.5 自检（可与 1.1–1.4 并行）

| # | 任务 | 入口 | 验收 |
| --- | --- | --- | --- |
| T31 | 版本判定自检 | `--rev-selftest` | `new=ok upgrade=ok downgrade=ok same=ok conflict=ok fork=ok fastForward=ok crlfSame=ok alloc=ok` |
| T32 | 协议自检（本机 server + 内置 client，纯参数 `--sync-selftest`） | `--sync-selftest`（Qt6 与 Qt5 两个构建各跑一遍） | P0 期望：`hello=ok authFail=ok invite=ok join=ok offer=ok decision=ok chunk=ok ack=ok receipt=ok reject=ok inbox=ok overwrite=ok backupFailGuard=ok downgrade=ok`（`revoke` 移到 T40 自检，`resume` 断点续传验收随 T37 在 P1 补测） |
| T33 | **组管理自检** | `--group-selftest` | `create=ok invite=ok sasMatch=ok sasMismatchAbort=ok sasTimeout=ok join=ok dupInvite=ok decline=ok noRepeat=ok remove=ok multiRemove=ok clearAll=ok leave=ok dismiss=ok limits=ok tokenRevoke=ok certPinRevoke=ok removedOnHello=ok` |
| T52 | **TLS 与证书自检** | `--tls-selftest`（在 `main.cpp` 注册） | `gen=ok pemLoad=ok persist=ok corruptRebuild=ok tls12=ok tlsInterOp=ok sslSupport=1 backendOpenSsl=1` |
| T34 | 版本库 / 收件箱 / 回执自检 | `--sync-store-selftest` | 配额淘汰、原子改名、断电残留清理、状态机非法迁移 |
| T35 | diff 自检 | `--diff-selftest` | `cases=12 charlevel=ok budget=ok degrade=ok` |

### 1.6 P0 验收（真机 + 人工）

1. 扫描发现 → 一键邀请 → 两端屏幕核对同一 6 位安全码后点确认 → 入组，**全程零打字（核对数字后点确认）**。
2. 成员列表在线 / 离线正确；熄屏 30 s 内变离线；回前台恢复。
3. 发布选"全部"与"勾选部分成员"都正确；跨组发布接收端不重复处理。
4. 四选项行为正确；覆盖后 rev 正确；拒绝后同版本不再弹。
5. 发布端回执状态与实际一致。
6. 移除单个 / 多个 / 全部成员后，对方断连、**已收文档保留**、上线不补收。
7. 成员主动退组、主设备解散组行为正确。
8. 16 MB 文档局域网 5 s 内落盘（Win11 Qt6、Win7 Qt5、Android 三端交叉各测一轮）。
9. 设备不可达时**明确报错**；切后台后无扫描流量；Win7 上顶栏同步入口、对比预览和接收弹窗均正常显示（验证 `Qt5QmlRegistration` 无漏注册）。
10. **TLS 安全验收全过**：Wireshark/抓包工具抓 47650 端口只见 TLS Application Data（无文档正文明文、无 token 明文）；用 mitmproxy 或自写转发代理夹在中间时，两台设备屏幕上的 6 位配对码**不一致**；篡改任一证书文件重启后，对端拒连并提示重新配对；Win11 Qt6 确认当前 TLS 后端为 OpenSSL（非 Schannel）。
11. **单文档作用域验收全过（D16）**：同时打开 ≥10 个不同内容的 Tab，从当前这一篇发起发布，只产生这一个 `docId` 的 `PUBLISH_OFFER`；弹窗打开后切到其他 Tab 再点确认，收到的仍是弹窗标题标明的那一篇；无打开文档时点击「发布…」不发任何业务帧。

---

## 2. P1 —— 好用

| # | 任务 | 位置 | 规模 | 验收 |
| --- | --- | --- | --- | --- |
| T36 | **diff 增强**：工作线程 + 进度；改动项分页（每页 200 hunk）；> 64 MB 退化为块级概览；可只拉某一块局部对比 | `LineDiff`、`DiffModel`、`DiffView` | 中 | 5–64 MB 分页不卡；超预算有明确降级提示 |
| T37 | **块级增量 + 续传**：1 MiB 块哈希表；`FETCH{have:[…]}` 只补缺块；变化块 > 70% 改走全量；传输中 `rev` 变了就重来 | `SyncSession`、`ReceiveService` | 大 | 离线改 3 行再发布只传 < 2 块；中断后重连只补缺块 |
| T38 | **大文件分档 + 流式落盘**：体积提示（8–64 MB）；> 64 MB 显式确认；> 1 GB 拒绝；块级试压；流式写 + 内存上限 | `PublishService`、`ReceiveService` | 大 | 64 MB / 200 MB 不炸内存；取消后无残文件 |
| T39 | **版本历史列表 UI**（覆盖前自动备份与最小回滚已在 P0 的 T03/T13 落地）：历史版本列表、查看某版详情、一键回滚（回滚前再备份当前版）、钉住防淘汰 | `VersionStore`、`SyncSheet` 记录/历史子页 | 中 | 从历史列表任选旧版回滚成功；备份失败时禁止覆盖并说明原因 |
| T40 | **撤回（REVOKE）**：帧收发；成员端五种状态分别处理（已覆盖且未再编辑的回滚前仍先备份）；主设备撤回按钮 + `revoked`；跨组发布对所有相关组发；`rev` 不回收；补 `--sync-selftest` 的 `revoke=ok` 用例 | `SyncProtocol`、`PublishService`、`ReceiveService`、`SyncSheet`（记录页） | 大 | 收件箱条目被删；已覆盖未编辑 → 三选一；已编辑（本地 hash 变化）→ 只提示不动文件；离线上线补收撤回；自检输出 `revoke=ok` |
| T41 | **重连退避**：1 / 2 / 5 / 15 / 60 s 封顶；锁屏不轮询；回前台立刻同步 | `SyncServer`、`AppController` | 中 | 熄屏后不耗电；回前台 200 ms 内完成协商 |
| T42 | **墨水屏适配**：`sync/einkQuiet`；收件箱静默（新到只更新角标，不弹 `ReceiveDialog`）；diff 黑白版式（`+` / `−` + 删除线）；改动项默认折叠；重绘面积控制 | `qml/ui/*`、`AppSettings` | 中 | 墨水屏收件箱 10 分钟内无连续闪屏 |
| T43 | **分叉与冲突引导强化**（自 P2 前移，编号保留）：漏收中间版本 vs 真分叉区分（`baseHash` 链匹配）；跨 `origin` 同 `rev` 冲突处理；一键跳 `DiffView` 高亮双方差异；**不做自动合并** | `VersionModel`、`VersionStore`、`ReceiveDialog` | 中 | 漏收中间版不误判分叉；本地也改过必提示并给对比入口 |

### 2.1 P1 验收

1. 对比预览能列出全部改动项并准确定位；5–64 MB 分页不卡；> 64 MB 退化为块级概览。
2. 传输中断电 → 重连只补缺块。
3. 覆盖后可从版本库回滚；大文件覆盖前有备份且弹窗说明"不可撤销"。
4. 撤回五种状态行为都正确（含跨组）。
5. 墨水屏：无连续闪屏、不自动弹窗。

---

## 3. P2 —— 稳用

| # | 任务 | 位置 | 规模 | 验收 |
| --- | --- | --- | --- | --- |
| T44 | **扫描策略调优**：大网段 / 多网卡扫描策略调优（实际掩码过滤已在 T14 P0 实现）；ARP 邻居表优先探测（Windows / Linux 可读，Android 受限）；按真机耗电调并发与频率 | `Discovery` | 中 | 多网卡与超大子网发现更快更安静；耗电可接受 |
| T45 | **Android SAF 场景完善**：复用 `Document` 现有 SAF 工作副本链路（`contentWorkingPath` 本地原子写 + `copyFileToUrl` 回写 + `persistableUriPermission` 已授权 URI）；权限失效提示重新授权；应用私有目录收件箱兜底。**不在 `InboxStore` 另起一套裸 `ContentResolver.openOutputStream` 绕过工作副本与 dirty 状态** | `InboxStore` 调用侧、`AppController`、`Document` | 大 | SAF URI 来源文档覆盖后能正确写回原 URI；权限回收时不崩溃且原应用内副本不丢 |
| T46 | **麒麟 / Ubuntu 验证**：`st_ino` 作 fileId；`ufw` / `firewalld` 放行提示；AppImage / DEB 打包带 `src/net/` | 构建配置 | 中 | 麒麟 / Ubuntu 上能建组、发布、接收 |
| T47 | **并发与限额调优**：3 并发上限实测；16 组 / 32 成员上限；大文件并发时的进度与内存 | `PublishService`、`GroupStore` | 中 | 3 台同时收不互相拖慢；发布端内存平稳 |
| T48 | **二维码 / 链接配对兜底**（只生成不识别，不引摄像头库）：`third_party/qrencode`（许可与体积审查后按 `md4c` 静态库方式接入）；`litemark://join?ip=…&port=…&token=一次性配对串` 编码；Android `intent-filter` 配 `litemark` scheme + Windows HKCU `Software\Classes\litemark` 注册（无需管理员）；界面同时显示二维码与可手输的 `IP:端口` + 一次性配对码。**明确标注：仅解决广播被禁但 IP 路由可达场景，AP 隔离下不可用** | `src/net/QrCode.{h,cpp}`、`third_party/qrencode/`、清单、`FileAssociation_win.cpp` | 中 | **路由可达但 UDP 广播被禁**的跨子网环境下能靠链接/手输配对；AP 隔离环境下明确提示二层隔离、不误报"扫码即可连"；未安装默认相机/浏览器对自定义协议的处理有兜底提示 |

### 3.1 P2 验收

1. 相邻子网（路由可达）能自动发现；AP 隔离下明确报"不可达"，且能用二维码 / 手动 IP 建组。
2. Android SAF 目录落盘正常。
3. 麒麟 / Ubuntu 全流程通。

---

## 4. 收尾

| # | 任务 | 位置 |
| --- | --- | --- |
| T49 | **开发说明**（`AGENTS.md` 已在 `345a90d` 删除，不复活那份 58KB 旧文件）：在 `docs/next/0.2/` 维护 `src/net/` 架构说明、组模型、自检入口、`sync/*` 设置项、覆盖链路分流与 Qt5 注册坑、扫描与鉴权边界 | `docs/next/0.2/` |
| T50 | **更新说明与日志**：按当前仓库惯例补条目（`docs/changelog.md` 已删除，不再使用） | `docs/release-notes.md`、`docs/worklog/worklog-YYYY-MM-DD.md` |
| T51 | **README / 平台说明**：支持 Win7（Qt 5.15 线）、Win11/10（Qt 6）、Android；端对端不做中继、成员熄屏即离线（省电取舍）、AP 隔离为网络层硬限制 | `README.md` |

---

## 5. 依赖关系（谁挡谁）

```
① 数据地基（纯数据，可并行）：T01、T02、T03、T04、T05、T06、T07、T08（T08 是组服务地基）
② 安全与协议地基（与①并行先行）：T09（帧格式） + T52（TlsIdentity / OpenSSL 构建打包）
   ↓ ② 就绪后解锁
③ 网络传输与组信任：T10（TLS 监听与加密会话）→ T11（SAS 配对与组管理）→ T15（三级鉴权边界）
                    T10 → T14（扫描发现，与 T11 并行联调）→ T20（Android 权限与 MulticastLock）
   ↓ 依赖①的存储与模型 + ③的会话
④ 发布接收闭环：T12（发布）→ T13（接收四选一）→ T16（离线补收）← 依赖 T03 覆盖前备份
⑤ 覆盖与入口接缝：T17（设置）→ T18（Document 接缝）→ T19（监听生命周期与单实例）→ T21（防火墙）
⑥ UI 汇合：T22（SyncSheet）→ T23 ~ T30（全程保持 Qt5 编译通过，新类型登记 Qt5QmlRegistration）
   ↓
⑦ 出口门禁：T31 ~ T35 与 --tls-selftest 全过 + Win7(Qt5) / Win11(Qt6) / Android 三端 TLS 真机互通验收
```

关键阻塞点：

- **T08（GroupStore）不定，组服务写不了**——组成员表是所有组操作的地基。
- **T52（TlsIdentity 与 OpenSSL 打包链接）与 T09（SyncProtocol 帧格式）并行先行**，二者都就绪后才能写 T10 的 `SyncServer`/`SyncSession`（没有证书与链接好的 `libcrypto`，TLS 监听起不来；没有帧格式，会话状态机无从写起）。
- **T11 是本轮新增的核心**（邀请 / 移除 / 退组 / 解散 / 心跳），T12 / T13 都依赖它的组成员表。
- **T15 是安全边界**：未入组设备不能做任何事，必须先有。
- **T18 是覆盖链路的成败点**，T13 的"覆盖"分支必须等它。
- **T30 不做完，四选项里的"对比预览"是空的**。
- **T03 的核心备份必须在 P0 先于 T13 覆盖上线**（T39 只是 P1 补历史列表 UI），不能出现"P0 能覆盖但 P1 才有备份"。
- **Qt5 专属检查点贯穿全程**：T26 / T30 / T22 每次加 C++ QML 类型或新 QML 文件后，都要过一遍 Qt5 构建目录，不能攒到 P0 最后才发现 Win7 白屏。

## 6. 建议推进顺序（三条并行线）

| 线 | 顺序 | 说明 |
| --- | --- | --- |
| **A 数据层** | T01 → T02 → T08 → T03 / T04 / T05 / T06 → T07 | 纯 C++，可单测；**T08（GroupStore）优先**，它是本轮新增地基 |
| **B 接入 + UI** | T17 → T18 → T19 → T22 → T23 → T24 → T25 → T26 → T28 → T30 → T27 → T29（`SyncSheet` 三页签整合 T23/T24/T27/T29） | 可先用假数据把交互跑通；全程保持 Qt5 可编译 |
| **C 网络层与安全** | T09 与 **T52** 并行先行 → T10（TLS 监听与加密会话）→ T11（SAS 配对与组管理）→ T15（三级鉴权边界）→ T14（与 T11 并行调通发现）→ T12 → T13 → T16 | 等 A 的 T02 / T05 / T06 / T08 完成后开工 T11–T16；撤回（T40）与续传（T37）在 P0 闭环验收后接 |

汇合点：**T31–T35 自检 + P0 真机验收**。

## 7. 必须真机验证的项

| 项 | 设备 | 验证什么 |
| --- | --- | --- |
| 扫描发现 | Android 手机 + Win11 同网段 | `MulticastLock` 生效、探测包互达（T14 / T20） |
| 邀请 / 入组 | 任意两端 | 两端显示同一 6 位码、目视核对后点击确认入组（零打字）；一端点不匹配时另一端立即中断（T11 / T25） |
| 单文档作用域（D16） | 任意两端 | 开 ≥10 个 Tab，弹窗中切换 Tab 再确认：只发弹窗标题那一篇；一篇可同发给 3 台；无文档时只提示不发帧（T12 / T26） |
| TLS 加密与防抓包 | Win7 / Win11 / Android 互推 | 抓包无明文正文/token；OpenSSL 1.1.1 ↔ 3.x 跨版本 TLS 握手与吞吐稳定（T10 / T52） |
| 在线状态 | Android 手机 | 熄屏 30 s 内变离线、回前台恢复、后台不耗电（T11 / T24 / T41） |
| 跨子网发现 | 两台设备相邻子网 | 子网单播扫描能扫到（T14 / T44） |
| AP 隔离 vs 跨子网 | 访客网络 / 无路由子网 | **AP 隔离**：明确报二层隔离并指引换网（P0）；**广播被禁但 IP 可达的跨子网**：手动 IP / 二维码链接可配对（P0 / T48） |
| 成员管理 | 任意两端 | 单选 / 多选 / 全部清理；对方已收文档保留；上线不补收（T11 / T23） |
| 跨 Qt 大版本互通 | Win7（Qt 5.15）↔ Win11（Qt 6.8）↔ Android（Qt 6） | 组邀请/入组、心跳在线状态、四选一、对比预览、覆盖撤销与回滚（P0 必测） |
| 大文件 | Win11 → Android / Win7 | 64 MB / 200 MB 流式落盘、内存不涨（T38） |
| 撤回 | 任意两端 | 五种本地状态行为（T40） |
| 墨水屏 | 掌阅 X5 Ultra / 汉王 Clear7 | 收件箱无连续闪屏、diff 黑白可读（T42） |
| SAF 落盘 | Android 11+ | 收件箱 / 覆盖写入授权目录（T45） |
