# 文档发布订阅（组推送）方案

> 状态：设计稿（2026-12-16 初稿；2026-12-29 按当前仓库核实修订：支持 Win7、修正协议/覆盖/阶段依赖与 UI 入口），未实现
> 关联（仅保留在 `origin/main` 历史，本地 `345a90d` 已移除）：`docs/design-eink-companion.md`（墨水屏第二屏）、`docs/design-workspace-provider.md`（Android SAF）
> 任务清单：`docs/next/tasks-publish-subscribe.md`　｜　审核与路线图：`docs/next/tech-review.md`

## 0. 一句话

主设备**建组并起名** → **扫描**发现局域网里的设备 → 被扫到的设备弹窗问"是否加入「XX」组" →
加入后主设备就能向组内成员**发布文档**（全部成员或勾选的部分成员）；
接收端自己决定**接收不覆盖 / 接收覆盖 / 对比预览 / 拒绝接收**。
发布端看到每个成员的**回执**（已送达 / 已覆盖 / 进收件箱 / 已拒绝），可以**撤回**最近一次发布；
成员列表像聊天工具一样显示**在线 / 离线**，连接关系可以**单选、多选、全部清理**。

## 1. 已定决策

| # | 决策 | 含义 |
| --- | --- | --- |
| D1 | **支持 Win7（Qt 5.15 构建线）** | 仓库已支持 Win7：`-DLITEMARK_USE_QT5=ON` 走 Qt 5.15.2 + `Qt5::Network`；Win10/11 默认走 Qt 6.8。同步层只用 Qt5/Qt6 共有的 QtCore / QtNetwork API |
| D2 | **版本号自动递增** | `rev` 发布时自动 +1，用户不填；`label` 仅作可选备注 |
| D3 | **端对端，不做中继** | 纯局域网直连；完全不可达（AP 隔离）时**明确报错** |
| D4 | **"接收不覆盖"默认进收件箱** | 落在 `AppData/sync/inbox/`，不进工作区、不进主索引 |
| D5 | **支持发布回执** | 订阅端每次状态变化上报 `RECEIPT`，发布端展示"已送达 2/3 · 覆盖 1 · 收件箱 1 · 拒绝 0" |
| D6 | **支持撤回** | 发布者可撤回最近一次发布；订阅端按本地状态分别处理 |
| D7 | **不支持订阅者回传** | 正文只从主设备流向成员，成员永不回写正文 |
| D8 | **与墨水屏稿合并成一套协议栈** | 共用同一套 `src/net/`，不写两套网络栈（见 §2） |
| D9 | **扫描是主路径，二维码降级为兜底** | 能扫到就零打字（首次配对目视核对两端 6 位安全码后点确认）；二维码只在扫描覆盖不到时用（AP 隔离除外，AP 隔离连不上），放到 P2 |
| D10 | **自研发现协议** | 广播 + 子网单播扫描，不引 mDNS；目标是用户什么都不用输 |
| D11 | **发布入口位置（已拍板）** | Windows：「文件」→「发布…」（另存为之后）；Android：「更多」→「发布…」。管理同步的 `SyncSheet` 入口：桌面顶栏齿轮旁固定加同步图标（已拍板纳入）+「文件」菜单，手机「更多」→「同步与设备」 |
| D12 | **星型组模型** | 主设备建组、起名、唯一发布者；成员只接收。**成员之间互不可见、互不通信** |
| D13 | **加入组必须弹窗确认** | 主设备发起邀请，被扫到的设备弹"是否加入「XX」组"，**永不自动接受** |
| D14 | **成员管理像好友管理** | 单选 / 多选 / 全部清理；成员也可主动退组；主设备可解散组 |
| D15 | **在线列表** | 成员列表显示在线 / 离线 + 上次同步时间；基于心跳，**不做后台常驻**（熄屏即离线） |
| D16 | **只同步当前激活的一篇文档（单文件作用域）** | 一次发布只针对点击发起时的当前活动 Tab 那一篇，**绝不遍历或打包 Tab 栏里所有文档**；可同时推给多个成员（1 对多分发）。要发多篇就切 Tab 逐篇发；多 Tab 批量同步明确不做 |

## 2. "合并协议栈"是什么意思

`design-eink-companion.md`（墨水屏第二屏）已经设计过一套网络方案：文档身份、帧格式、端口、鉴权、分块传输。
本方案**底层用的是同一件事**——都是"两台设备在局域网里安全地传一份 Markdown"。
不合并会出现两个监听端口、两套帧格式、两套鉴权、两份文档身份表，还会互相抢端口。

| 复用项 | 出处 |
| --- | --- |
| `docId` 三级键（UUID / fileId / hash） | 墨水屏稿 §4 |
| 帧格式 `[u32 len][JSON header][payload]`、TCP 47650 / UDP 47651 | 墨水屏稿 §3.3、§7 |
| token + HMAC-SHA256 挑战应答（保留，跑在 TLS 加密隧道之内，再叠加证书指纹固定） | 墨水屏稿 §3.3 + 本次安全升级 |
| 1 MiB 分块 + 块哈希 + 断点续传位图 | 墨水屏稿 §6 |
| `staging/` 临时文件 + 原子改名 | 墨水屏稿 §5 |

**差异只是"成员拿到之后怎么用"**：墨水屏是收下就跟着看，发布订阅是四选一。
墨水屏跟随是订阅模式的一种（永远 accept 且不落盘），作为后续增量挂上来，不在本期范围。

## 3. 需求与边界

### 3.1 要做

1. 主设备建组 / 起名 / 扫描发现 / 邀请；被邀请设备弹窗确认加入。
2. 主设备向**全部成员或勾选的部分成员**发布**当前激活的这一篇文档**（单篇文档 × 多个接收人，可跨组；D16）。
3. 接收端四选一：不覆盖（进收件箱）/ 覆盖 / 对比预览 / 拒绝。
4. 版本号自动递增 + 升降级 / 冲突 / 分叉判定。
5. 跨频段、跨网段可达性（扫描 + 单播直连）；不可达明确报错。
6. 大文件不炸内存、可续传。
7. 设置项：接收策略、版本保留、扫描开关、离线补收。
8. 版本维护：版本库、回滚、已收 / 已拒记录、索引自愈。
9. 发布回执 + 撤回最近一次发布。
10. **成员列表（在线 / 离线 / 上次同步）+ 成员管理（单选 / 多选 / 全部清理 / 退组 / 解散组）**。

### 3.2 明确不做

| 不做 | 原因 |
| --- | --- |
| **公网中继 / NAT 穿透** | D3 |
| **成员回传 / 双向自动合并** | D7；冲突只**暴露**（对比预览），由人决定 |
| **成员之间互相通信** | D12 星型；减少安全面与 UI 复杂度 |
| **后台常驻 / 开机自启** | 与省电冲突（安卓、墨水屏）；代价是熄屏即离线（D15） |
| **文件系统级同步（整目录镜像）、多 Tab / 全 Tab 批量同步** | 与"只推我要发的"相反；Tab 栏开得多 ≠ 都想发（会误发参考稿/私人草稿，还会让对方连弹 N 个窗、收满一屏）。未来若确需"一次发多篇"，须另立 P2 方案做"显式勾选文件清单 + 接收端按批次汇总收纳（单次弹窗）"，绝不按 Tab 列表自动打包 |
| **公网 CA / 域名证书体系、自研加密算法** | 局域网按 IP 直连没有域名，不申请公网证书、不自建 CA、不手写加密算法；**P0 用 TLS 1.2+ 加密传输 + 自签名证书 SHA-256 指纹固定 + SAS 6 位码配对** |
| **mDNS** | 两端都没有现成客户端；自研发现协议已够（D10） |
| **自动接受邀请** | D13：加入组是一次授权，必须人工确认 |

## 4. 组模型（核心）

### 4.1 角色与拓扑

```
        主设备（建组 / 起名 / 唯一发布者）
        ┌───────────────────────────┐
        │ 组「家庭」  3 个成员        │
        └────┬────────┬────────┬────┘
             │        │        │        ← 单向：只从主设备流向成员
          成员 A    成员 B    成员 C
        （只接收，成员之间互不可见、互不通信）
```

- **主设备**：建组的设备，组名由它起，**唯一发布者**。
- **成员**：被扫到、受邀并确认加入的设备，**只接收不发布**。
- **角色按组区分**：一台设备可以对 A 组是主设备，同时是 B 组的成员。
- **成员只看得到组名和主设备**，看不到组里其他成员（星型，隐私与复杂度都更省）。

### 4.2 组的生命周期

```
① 主设备「新建组」→ 起名（如"家庭"）→ 生成 groupId
② 主设备扫描 → 发现列表（在线设备，标注"已在组内"）
③ 主设备勾选设备 → 发 GROUP_INVITE{groupId, name, hostId, hostName}
④ 被邀请设备弹窗："书房台式机 邀请你加入「家庭」组，是否加入？"
   ├─ 同意 → 回 GROUP_JOIN{groupId, memberId, memberName}，存 groups.json，交换 token
   └─ 拒绝 → 记 rejectedInvites，同一组再次邀请不再弹（除非主设备显式重发）
⑤ 加入后：主设备成员表 +1，此后可向其发布；双方心跳维护在线状态
⑥ 清理：主设备移除成员（单选/多选/全部）｜成员主动退组｜主设备解散组
⑦ 重新加入必须重走 ②–④，**不能静默恢复**
```

### 4.3 安全传输与鉴权：TLS 全程加密 + 证书指纹固定 + token（P0 必做，已定）

**三层各司其职，缺一层都不行**：TLS 负责“网线全加密、别人抓包看不到正文”，证书指纹 + 6 位安全码负责“确认屏幕对面真是那台设备、没有中间人”，组 `token` 负责“确认对方仍在这个组的授权名单里”。

**（A）TLS 传输层（默认强制，不提供关闭开关）**

- 所有同步 TCP 连接强制走 TLS，最低协议版本 `QSsl::TlsV1_2OrLater`（Qt 5.15 与 Qt 6 共有枚举），**不支持降级明文**，不新增 `sync/tls` 开关。
- **监听端跨 Qt5/Qt6 统一写法（源码已核实的关键兼容点）**：`QSslServer` 是 Qt 6 才有的类，本机 Qt 5.15.2（`D:\Qt\5.15.2\msvc2019_64`）头文件里**没有 `qsslserver.h`**（`QT_FEATURE_ssl=1`、`QT_FEATURE_opensslv11=1`，`QSslSocket`/`QSslCertificate` 齐全）。因此 **`SyncServer` 继承 `QTcpServer`**，重写 `incomingConnection(qintptr)`：
  1. 创建 `QSslSocket`（设为本对象子对象），调用 `setSocketDescriptor(handle)`；
  2. 设置本机证书/私钥、`setProtocol(QSsl::TlsV1_2OrLater)`、`setPeerVerifyMode(QSslSocket::VerifyNone)`（不查系统 CA、不绑 IP SAN，身份由应用层指纹比对）；
  3. 调 `startServerEncryption()`，连接纳入待处理队列并触发 `newConnection()`。这套写法在 Qt5 和 Qt6 上**完全一致**，不引入 Qt6 专属分支。
- **客户端连接端**：直接用 `QSslSocket`（Qt5/Qt6 都有），`setProtocol(TlsV1_2OrLater)`、`setPeerVerifyMode(VerifyNone)` 后 `connectToHostEncrypted`。
- **会话时序铁律**：`SyncSession` 必须等到 `QSslSocket::encrypted` 信号发出后，才允许启动 `SyncProtocol` 分帧与发送任何业务字节；`sslErrors` 或握手超时一律关闭连接。帧格式本身跑在 TLS 记录层之上，编解码层完全无感。
- TLS 连接阶段的资源保护同样提前到解密前：未完成 SSL 握手超过 **5 s** 断开；**单源 IP 未完成认证的并发连接 ≤ 8**（覆盖“未过 TLS”与“已过 TLS 但未过 token 鉴权”两个阶段）。

**（B）设备证书身份 `TlsIdentity`（新模块 `src/net/TlsIdentity.{h,cpp}`）**

- 每台设备首次启用同步时生成一对长期 **RSA 2048 自签名 X.509 证书 + 私钥**：SHA-256 签名、有效期 10 年、CN = `LiteMark-<deviceId前8位>`、`BasicConstraints = CA:FALSE`、随机正整数序列号。
- 存储在应用私有目录 `AppData/sync/identity/`（`cert.pem`、`key.pem`，不进工作区、不进版本库；POSIX 设 `0600` 权限，Windows 依靠用户目录 ACL 隔离）。**私钥永不出本机、永不通过网络传输**。
- **Qt 不能自己生成 X.509 证书**（`QSslKey`/`QSslCertificate` 只能加载解析），所以**仅 `TlsIdentity.cpp` 这一个文件**包含 `<openssl/...>` 头并调 OpenSSL C API 生成证书与密钥，导出 PEM 字节后立刻交给 Qt：
  - 私钥 → `QSslKey(pem, QSsl::Rsa, QSsl::Pem)`
  - 证书 → `QSslCertificate(pem, QSsl::Pem)`
  - 其余所有 `src/net/` 文件（`SyncServer`、`SyncSession`、`GroupService` 等）**只 include Qt 头，不碰 OpenSSL C API**。
- OpenSSL 1.1.1 与 3.x 兼容写法：用 `RSA_new()` / `RSA_generate_key_ex()` + `EVP_PKEY_assign_RSA()` + `X509_*` / `PEM_write_bio_*`（1.1.1 与 3.0 都支持），**不要用 OpenSSL 3 才有的 `EVP_RSA_gen`**；`OPENSSL_VERSION_NUMBER` 差异只在必要时用宏隔离。
- **证书指纹 `certFp`**：本端对 `QSslCertificate` 直接算 `cert.digest(QCryptographicHash::Sha256).toHex()`（即对证书 DER 字节做 SHA-256 的小写 hex）。信任比对一律基于本端 socket 的 `peerCertificate()` 计算结果，**绝不拿对方 JSON 里自报的 `fp` 字段当信任依据**（JSON 里的字段只可用于提示日志）。
- 若本机证书或私钥文件损坏/丢失 → 备份损坏文件并重新生成；这会导致证书指纹改变，对端会因指纹不匹配拒绝连接并提示“对方证书已变更，需重新邀请配对”，**不静默覆盖对端已存指纹**。

**（C）首次配对：TLS 内交换随机数 + 两端核对 6 位安全码（SAS 防中间人）**

- 首次配对时两端还没有对方的指纹记录，先通过**已加密的 TLS 通道**交换 16 字节随机 `nonce`（帧 `PAIR_NONCE`）。
- 双方各自在本地计算同一个 **6 位安全码（SAS）**：
  - 两端 TLS 证书指纹按字典序排序：`pairFp = min(fpSelf, fpPeer) + "|" + max(fpSelf, fpPeer)`（注意 `fpPeer` 必须来自本端 `peerCertificate()` 实测，不能取包体自报值）；
  - 按固定主动/被动角色顺序拼 nonce：`msg = nonceInitiator + "|" + nonceResponder`；
  - `digest = QMessageAuthenticationCode::hash(msg.toUtf8(), pairFp.toUtf8(), QCryptographicHash::Sha256)`，取 `digest` 前 4 字节大端无符号整数 `% 1000000`，补零为 6 位十进制字符串（如 `048291`）。
- **交互（零打字，只核对点击）**：双方屏幕同时用大字显示这个 6 位码（如 `04 8291`）、对方设备名与目标组名，按钮为【数字一致，同意加入】/【不匹配，拒绝】（邀请方也显示同样面板确认邀请）。用户对照两台屏幕：
  - 一致 → 双方都点“一致”（任一方超时未确认则本轮配对作废）；
  - 不一致 → 任一方点“不匹配” → 两端立即中断配对、关闭连接并记一次告警。
- **为什么能防主动中间人（MITM）**：若黑客插在中间转发，他会分别与主设备和成员建立**两条独立的 TLS 连接**（黑客自己的两张证书指纹 `fpM1`、`fpM2`）。主设备本地看到的 `peerCertificate` 是黑客证书（`fpM1`），成员看到的是 `fpM2`，两端算 `pairFp` 用的组合不同 → 两端屏幕显示的 6 位码几乎必然不同（碰撞概率约百万分之一），被用户一眼识别；被动抓包者则全程只能看到 TLS 密文。
- 双方确认一致后，邀请方在**这条已加密的 TLS 通道内**发送组 `token`（32 字节随机，`QRandomGenerator::system()` 生成）及成员条目信息；双方把 `certFp` 与成员身份一起写入 `groups.json` / `peers.json`。**不再需要手写 PBKDF2 或自己加密 token**。

**（D）日常连接与组内授权（每次连上必查）**

- TLS 握手完成（`encrypted` 信号）后，先从 `QSslSocket::peerCertificate()` 算出对端 `certFp`，与该 `peerDeviceId` 在 `groups.json` 成员表 / `peers.json` 中登记的指纹比对：**指纹不存在或不匹配 → 立即断开**，UI 提示“对方证书指纹已变化（可能重装软件或网络异常），需重新邀请配对”，绝不继续收发文档。
- 指纹匹配后，仍跑 `QMessageAuthenticationCode`（HMAC-SHA256）双向挑战应答确认组 `token` 有效（防 token 被盗但指纹未过的纵深防御）。**会话绑定**：握手通过后该 socket 的 `peerDeviceId` 与 `certFp` 固定，后续帧里出现的 deviceId / groupId 必须与已认证会话及组成员关系匹配，**绝不信任包体自报的 deviceId**。
- **移除 / 退组 / 解散时立即生效**：本地删除该成员的组 `token` 绑定与指纹信任记录并断开连接。由于日常连接每次都校验 `certFp` + `token`，被移除者即使以后重连也会被直接拒掉——**不需要做 X.509 CRL / OCSP 吊销列表**，这正是选自签证书指纹固定而不是自建 CA 的核心收益。
- 未在任何组内且未完成配对确认的连接，只允许收发配对白名单帧（`PAIR_NONCE` / `GROUP_INVITE` / `GROUP_JOIN` / `GROUP_DECLINE` / `PAIR_CONFIRM` / `ERR`）以及 `PROBE`（仅应答发现）；其余帧一律 `ERR{UNAUTHORIZED}` 并断开。
- **发现 ≠ 信任**：UDP 发现包本身是明文广播（只含设备名/ID/端口，不含文档内容），扫描到地址不等于获得推送权限。

### 4.4 在线状态

- 成员每 **10 s** 发 `HEARTBEAT{groupId, deviceId, state}`（走已建立的连接；无连接时靠发现协议的探测包）。
- 主设备记 `lastSeen`，**超过 30 s 判离线**；列表 UI 收到心跳信号时刷新（不轮询）。
- 主设备同样发心跳，成员端显示"主设备在线 / 离线 · 上次同步 xx"。
- **必须写进用户预期**：不做后台常驻（D15），**成员熄屏 / 切后台就显示离线**。聊天工具的"在线"靠后台常驻实现，我们用省电换掉了它——这是设计选择，不是缺陷。

### 4.5 限额与并发

| 项 | 上限 | 超出时 |
| --- | --- | --- |
| 单设备建的组 | 16 | 建组按钮禁用 + 提示 |
| 每组成员 | 32 | 邀请按钮禁用 + 提示 |
| 同时传输的成员 | 3 | 其余排队，进度里显示"等待中" |

局域网场景这些数字足够；上限是为了防止误操作把带宽和内存吃满（主设备并发推大文件是真会卡的）。

### 4.6 隐私

- 扫描暴露的是 `deviceId` / 设备名 / TCP 端口；未加入任何组时对方**不能做任何事**。
- 成员看不到同组其他成员。
- `sync/discoverable` 关掉后不再响应扫描（但已加入的组仍能正常推送，因为走已知地址直连）。
- **只读取当前要发的一篇文档**：同步模块只访问发布弹窗锁定的那个 `Document`，绝不遍历 Tab 列表去读取其他打开文档的正文、路径或元数据。

### 4.7 存储

`AppData/sync/groups.json`（原子写）：

```json
{
  "version": 1,
  "hosted": [
    { "groupId": "g-3f2a", "name": "家庭", "createdAt": 1765330000,
      "members": [
        { "deviceId": "dev-7a31", "name": "我的手机", "joinedAt": 1765330100,
          "lastSeenAt": 1765412345, "online": true, "token": "…" }
      ],
      "pendingInvites": [ { "deviceId": "dev-9b02", "sentAt": 1765330050 } ],
      "rejectedBy": [ "dev-4d10" ]
    }
  ],
  "joined": [
    { "groupId": "g-8c11", "name": "工作", "hostId": "dev-1a00",
      "hostName": "公司台式机", "joinedAt": 1765300000,
      "lastSeenAt": 1765410000, "token": "…" }
  ]
}
```

- `hosted` = 我建的组（我是主设备）；`joined` = 我加入的组（我是成员）。
- **成员移除 / 加入 / 退组 / 解散都要立刻落盘**（避免重启后"复活"）。
- 离线设备上线 `HELLO` 时，主设备按当前成员表回答"你不在这个组里"（`GROUP_REMOVED`），成员端自行清理——**不需要永久黑名单**。

## 5. 身份与版本号

### 5.1 文档身份 `docId`

沿用墨水屏稿的三级键，**永远不拿文件名或路径当主键**：

| 层级 | 键 | 说明 |
| --- | --- | --- |
| 主键 | `docId`（UUIDv4） | 文档第一次进入体系时分配，存在 `doc-index.json`，永不变 |
| 次键 | `fileId` | Windows：NTFS FileID（卷序列号 + 文件索引）；Linux / 麒麟 / Ubuntu / Android 真实路径：`st_ino`；SAF-only 时退化为 documentId |
| 兜底 | `contentHash`（SHA-256 前 16 字节） | 只作匹配线索，**绝不当主键** |

匹配顺序：当前标签 / 最近打开的 `docId` → 路径相同 → `fileId` 相同（改名 / 同卷移动后仍命中）→ hash 相同（疑似同一文档，待确认）→ 都不中则分配新 `docId`。
> 平台注意：`st_ino` 在 Android 外置存储（FUSE/sdcardfs）或 exFAT 卡上可能是合成值或重挂载后变化，只作辅助线索，**不能单独当身份依据**；以 `doc-index.json` 的路径/URI 映射 + 用户确认优先。
**另存为 / 复制 = 新 `docId`**。

### 5.2 版本模型

```json
{
  "docId": "5f2c…", "rev": 12, "label": "初稿",
  "origin": "dev-7a31", "originName": "书房台式机",
  "hash": "9f2c…", "baseHash": "7a11…", "chars": 18234, "eol": "\n", "bom": false,
  "baseRev": 11, "publishedAt": 1765330000,
  "groups": [ "g-3f2a" ]
}
```

| 字段 | 含义 | 谁维护 |
| --- | --- | --- |
| `rev` | **整数版本号，自动递增**（D2） | 发布时自动分配 |
| `label` | 可选备注（"初稿""定稿"），只用于显示 | 发布时手填，可空 |
| `origin` | 这一版由哪台设备产生 | 发布者 |
| `hash` | 正文 SHA-256，**内容身份** | 发布者 |
| `baseRev` | 这一版基于哪个版本号（仅用于显示/追溯） | 发布者 |
| `baseHash` | 本次修改前基线正文的 canonical hash（精准判断"对方是不是在我的当前内容上改的"） | 发布者；分叉/本地改动判定主依据 |
| `groups` | 这次发布推给了哪些组 | 发布者 |

**`rev` 分配规则**（保证多主设备轮流发布也单调递增）：

```
pubRev = max(本地 rev, 该 docId 见过的最大远端 rev) + 1
```

本地**保存不涨** `rev`；只有**发布**才 +1；接收覆盖后 `本地 rev = 远端 rev`。
`maxSeenRev` 记在索引里（接收不覆盖 / 拒绝 / 被撤回时看到的远端版本也要记）。

**两个必须写死的字段口径**（审核修正）：
- **`hash` 口径**：对规范化文本（UTF-8、无 BOM、换行统一为 `\n`）做 SHA-256；原始字节编码 / BOM / CRLF 只在本机落盘时恢复，**不参与跨端 hash**，否则仅换行符不同就会误报“版本号相同但内容不同”。
- **`baseRev` 口径**：本次发布基于哪一版改的——即发布端本次修改前该文档的版本号（例：从 #11 改完发 #12，则 `rev=12, baseRev=11`；全新未同步文档首发 `baseRev=0`）。
- **为什么用 `baseHash` 而不只用 `baseRev` 判分叉**：`baseRev != local.rev` 会把"漏收中间版（如本地 #10 直接收 #12，但本地没改过）"误判成分叉；用 `baseHash`（或远端附带的基线 hash 链可匹配本地已知 hash）则能区分"正常快进"和"双方都独立改过"。
- **“本地是否改过”不要只看 `rev`**：本地保存不涨 `rev`，因此接收端判断本地有没有被改过，还要比较**当前正文 canonical `hash` 是否等于 `doc-index.json` 里上次同步/确认的 `hash`**——不同即说明本地有独立改动，优先引导对比，不能直接覆盖。

### 5.3 升降级判定（接收端第一屏就显示）

| 本地 vs 远端 | 判定 | 界面文案 | 默认动作 |
| --- | --- | --- | --- |
| 本地无此 `docId` | **新文档** | "新文档" | 询问；默认落收件箱 |
| 远端 `rev` > 本地，hash 不同 | **升级** | "升级 #11 → #12" | 询问；可设"升级自动覆盖" |
| 远端 `rev` < 本地 | **降级** | "⚠ 降级 #13 → #12" | **强制询问 + 二次确认，永不自动** |
| `rev` 相同、hash 相同 | **同版本** | 不弹 | 静默忽略，记一次"已收" |
| `rev` 相同、hash 不同 | **版本号冲突** | "⚠ 版本号相同但内容不同" | 强制询问 |
| 远端 `rev` > 本地，但 `baseHash` ≠ 本地当前 hash | **本地也改过 / 分叉** | "⚠ 本地也改过这份" | 强制询问，优先引导对比预览（若只是漏收中间版本、本地未改，则 `baseHash` 链或 `VersionStore` 可匹配，不报分叉） |
| 本地正文 hash ≠ 上次同步 hash（含本地保存过但未发布的改动） | **本地有独立改动** | "⚠ 本地也改过这份" | 引导对比；直接覆盖需二次确认 |

全序（多端判断必须一致）：`orderKey = (rev, publishedAt, origin)` 字典序。

### 5.4 版本维护

```
AppData/sync/
  doc-index.json          docId → { path/uri, fileId, title, rev, label, origin, hash, chars,
                                   eol, bom, maxSeenRev, lastPublishedRev, firstSeenAt, updatedAt }
  groups.json             组与成员（见 §4.7）
  versions/<docId>/<rev>.md / .json   历史版本正文与元数据
  received.json           docId → { lastSeenRev, lastAction, from, groupId, at, revoked }
  published.json          docId → { rev, label, hash, publishedAt, revoked,
                                   peers: { deviceId: { state, at, note } } }
  peers.json              设备簿：deviceId / name / lastHost / lastPort / lastSeen（密钥只放 groups.json）
  inbox/                  「接收不覆盖」的落点（D4）
  staging/                传输中的临时文件 + 位图
```

规则：

1. **所有写入走"临时文件 + 原子改名"**；断电只留 `staging/*.part`，启动时清理。
2. **版本库配额**：每文档保留最近 5 版、总配额 512 MB；超限按最久未用淘汰；**钉住的不淘汰**。
3. **覆盖前必备份**（大文件覆盖不可撤销时的唯一兜底，见 §9.4）。
4. **已拒记录**：同一 `(docId, rev, origin)` 拒绝过就不再弹；升级到更高 `rev` 重新询问。
5. **索引自愈**：`doc-index.json` 损坏 → 按 `path + hash` 重建（最坏一次重复询问，不丢正文）。
6. **换行 / 编码只认 C++**：`MarkdownLineModel::eol()` 与 `Document` 的 encoding / BOM 是唯一出口。
7. **一个 `docId` 在本地只有一个主副本**：收件箱条目不进主索引；收件箱条目「另存到工作区」默认**继承原 `docId`**（更新 `doc-index.json` 的 `path/uri` 映射与基线 `hash`，保证后续 #13 还能认出是这份文档的更新）。只有用户显式选「作为独立副本保存」时才分配新 `docId`。

### 5.5 回滚

版本库任一历史版本可回滚（= 一次本地覆盖，走 §7.5 同一条链路，备份当前版本后再替换）。

## 6. 网络（端对端，无中继）

### 6.1 事实先摆清楚

- 同一台路由器的 2.4G 与 5G 通常是**同一个二层网桥、同一网段、互相可达**，"不同频段"本身不构成跨网。
- 真正拦断的是：① 路由器 **AP 隔离 / 访客网络**；② 不同 VLAN / 子网（双频分 SSID 且分网段、Mesh 跨网段、光猫下挂二级路由）；③ **Windows 防火墙**拦入站；④ 一端走手机热点。
- **关键结论**：UDP 广播 / 组播**不跨网段**（TTL=1），但**单播 IP 直连可以跨网段**（只要路由可达 + 防火墙放行）。

### 6.2 自研发现协议（扫描是主路径，D9 / D10）

不引 mDNS / Bonjour / NsdManager，自己定一套，目标是**正常情况下什么都不用输**。

**探测包**（UDP 47651，60 字节左右 JSON）：

```json
{"v":1,"id":"dev-7a31","name":"书房台式机","tcp":47650,"cap":"ps2"}
```

每台设备既**周期性广播**自己，也**应答**收到的探测包；收到后刷新设备簿的 `lastHost`（顺带解决 DHCP 换地址）。

| 通道 | 手段 | 覆盖范围 | 频率 |
| --- | --- | --- | --- |
| ① 广播 / 定向广播 | `255.255.255.255:47651` + 活动物理网卡的网络广播地址 | 同网段 | 前台 10 s 一包（点"立即搜索"立即发） |
| ② **子网单播扫描** | 按 `QNetworkInterface` 返回的**实际子网掩码**计算网段（不写死 `/24`），跳过回环、未连接、169.254 链路本地与 VPN/虚拟网卡（或降优先级），并发 ≤ 32 单播发探测包；未应答的再并发 TCP connect 47650 兜底（超时 200 ms） | **相邻 / 路由可达的子网** | 前台 60 s 一轮；点"立即搜索"立刻跑一轮（并发可到 64） |
| ③ 已知地址直连 | 设备簿 `lastHost:lastPort` | 已建连设备 | 按需 |

**为什么扫描能解决跨网段**：广播不跨网段，但**单播可以**——这是自研协议相对 mDNS 的实际优势。

**成本与边界**：

- 一轮 `/24` 网段 ≈ 254 地址，单播 UDP 小包很轻；超网/大网段按实际掩码截断最大扫描地址数（如最多 1024 个）防扫全网。注意：UDP 扫描不能用"TCP connect 探测"当主手段（未监听设备回 RST 会产生大量 TCP 握手噪音），TCP connect 只用于已知候选地址验证。
- **只在 App 前台且 `sync/enabled` 打开时跑**；后台 / 锁屏不跑；未开总开关**绝不扫描**。
- **扫描只给地址，加入组才给授权**（§4.3）。

**仍然无解的情况**（网络层不可达，不是协议问题）：AP 隔离 / 访客网络 / 子网间无路由。
此时只能走 §6.4 的兜底，界面必须**明确报"不可达"**而不是静默失败。

### 6.3 连接模型：双方都监听，双方都能发起

```
每台设备：TLS 加密监听 47650（`SyncServer` 为 `QTcpServer` 子类包装 `QSslSocket`，可随同步开关启停监听，但连接本身始终强制 TLS）
邀请 / 发布：主设备 → 主动连成员的 lastHost
离线补收：  成员上线 → 主动连所有"我加入的组"的主设备 → HELLO{have:[…]} → 补收
```

为什么不是单向模型：安卓主设备熄屏后进程会被冻结，成员连不进来 → 由离线方主动连出去更可靠；成员大部分时间离线，主动拉代价最小。

**主设备自己也离线**时成员收不到——端对端场景接受这个代价（D3 不做中继）。

### 6.4 不可达时的兜底阶梯

| 情况 | 处理 |
| --- | --- |
| 同网段 | 扫描自动发现 + 一键邀请，**全自动** |
| 相邻 / 路由可达的子网 | 子网单播扫描自动发现；扫不到再手动 IP |
| AP 隔离 / 访客网络 / 无路由 | **网络二层隔离，知道 IP:端口 也连不通** → 扫描/直连明确报错「当前网络隔离了设备互访（AP 隔离）」，给出换非访客 Wi-Fi / 关闭隔离的指引；发布记录标 `pending`，**绝不静默失败** |
| 跨子网 / 广播被禁但 IP 路由可达 | 手动输入 `IP:端口` + 邀请码，或 P2 二维码/链接把地址交给对方 App → 单播 TCP 直连可通 |
| 手机热点 | 两台设备**都连同一个热点** = 同一子网（可正常发现，除非热点自带客户端隔离）；一端连热点另一端连别的 Wi-Fi 才是跨网不可达 |

> 二维码（原 D9 的第二种配对）**降级为 P2 兜底**：只用于把 `IP:端口` / 配对信息带给对方（**只生成不识别**，不引摄像头解码库），解决"广播被禁但 IP 可达"。**二维码不能解决 AP 隔离**；且系统相机对 `litemark://` 自定义协议拉起行为不统一，界面必须同时显示可手抄的 IP 与邀请码。P0 不做。

### 6.5 各平台网络约束

| 平台 | 约束 | 处理 |
| --- | --- | --- |
| Windows 11 / 10 | ① 防火墙可能拦入站；`listen` 成功**不代表**外机能连进来；② Qt6 Windows 默认 TLS 插件含 `qschannelbackend`（Schannel），服务端加密与自定义自签证书需强制统一走 OpenSSL 后端；③ `stage-runtime.ps1` 目前只给 Qt5 补了 OpenSSL 1.1.1 DLL，**未给 Qt6 补 OpenSSL 3 DLL** | 防火墙报错与放行指引同原方案（不自动跑 `netsh`）；**打包时 `plugins/tls` 剔除 `qschannelbackend.dll` 和 `qcertonlybackend.dll`、只留 `qopensslbackend.dll`**；显式复制并校验 `libssl-3-x64.dll` / `libcrypto-3-x64.dll`（缺失即构建报错） |
| Windows 7 | Qt 5.15.2 `Qt5::Network`（`QT_FEATURE_ssl=1`、`QT_FEATURE_opensslv11=1`，内置 OpenSSL 后端）；**本机 Qt 5.15.2 无 `qsslserver.h`**；包内已有 OpenSSL 1.1.1k 运行 DLL；防火墙按专用/公用配置文件生效 | 监听用 `QTcpServer` 子类包装 `QSslSocket`；运行库复用包内 OpenSSL 1.1.1 DLL（建议升级到同 ABI 的 **1.1.1w** 修复已知 CVE，T52 处理）；**构建机需另备 OpenSSL 1.1.1 动态导入库 SDK（头文件 + `.lib`）供 `TlsIdentity.cpp` 编译**，只链动态导入库勿链静态库；真机验证防火墙与 TLS 互连 |
| Android 手机 / 墨水屏 | ① 收广播需多播权限并持 `WifiManager.MulticastLock`；② 后台冻结；③ DHCP 地址会变；④ CMake 现有 `_litemark_ossl_libs` 只通过 `QT_ANDROID_EXTRA_LIBS` 把 OpenSSL 3 `.so` 塞进 APK，**不做链接期符号链接** | 清单只补缺的 `ACCESS_WIFI_STATE` / `CHANGE_WIFI_MULTICAST_STATE`（`INTERNET` / `ACCESS_NETWORK_STATE` 已有）；Java `onResume`/`onPause` 管 `MulticastLock`；`TlsIdentity` 若要调 `libcrypto` C API，CMake 还必须把 `libcrypto_3.so` 加进 `target_link_libraries` 并加 `android_openssl` 头文件目录（APK 内 TLS 插件确认 `qopensslbackend` 保留，不做后台常驻） |
| 麒麟 / Ubuntu | `ufw` / `firewalld` 可能拦入站 | 首次监听提示放行；`st_ino` 作 `fileId` |

## 7. 协议与流程

### 7.1 帧

- 帧格式沿用墨水屏稿并补齐流式分帧必需字段：`[u32 headerLen（大端）][header JSON（UTF-8）][payload 二进制字节]`，JSON 头里**必须带 `payloadLen`（整数）**，否则 TCP 流读完 JSON 后不知道后面跟多少字节正文；所有整数长度统一大端（`qToBigEndian` / `qFromBigEndian`）。
- **底层承载**：帧字节流通过 `QSslSocket` 读写（必须先收到 `encrypted` 信号）；TLS 记录层的分片与重传由 OpenSSL 处理，上层仍按累计缓冲区处理帧的半包 / 粘包。
- **硬上限与超时**（防畸形包撑爆内存）：`headerLen ≤ 64 KB`、单块解压后 `payloadLen ≤ 1 MiB`、单帧总长 ≤ 2 MiB；TLS 握手 5 s 超时、应用层鉴权握手 5 s 超时；每个源 IP 未认证并发连接 ≤ 8。
- 所有帧带 `proto`；未知帧回 `ERR{code:UNSUPPORTED}` 并断开，**不要猜**；`proto` 降级只能降能力，**不允许降级掉握手鉴权**。
- 压缩载荷标记 `z:1` 时，`qUncompress` 前先读前 4 字节大端原始长度，**声明值 > 1 MiB 直接拒绝**，防解压炸弹。

| 帧 | 方向 | 负载 |
| --- | --- | --- |
| `PAIR_NONCE` | 双向 | 首次配对时交换 16 字节随机 `nonce` + `role`（initiator/responder，用于固定两端拼码顺序） |
| `PAIR_CONFIRM` | 双向 | 用户点击"一致"或"不匹配"的结果（`ok` / `mismatch`）；两端都回 `ok` 才进入下发 token |
| `HELLO` | 双向 | proto / deviceId / name / token 挑战应答 / `certFp`（仅作日志提示，不作信任依据）/ `have:[{docId,rev,hash,state}]` / `groups:[…]` |
| `PROBE` | 双向 | 未建组时的设备信息（扫描用） |
| `GROUP_INVITE` | 主→成员 | groupId / name / hostId / hostName / cap（在 TLS 隧道内发送） |
| `GROUP_JOIN` | 成员→主 | groupId / memberId / memberName（成员确认一致并同意后发送；随后主在 TLS 内下发 token） |
| `GROUP_DECLINE` | 成员→主 | groupId / memberId / reason |
| `GROUP_REMOVE` | 主→成员 | groupId / memberId / reason（主设备移除成员） |
| `GROUP_REMOVED` | 主→成员 | （`HELLO` 应答）你已不在该组，成员端自行清理 |
| `GROUP_LEAVE` | 成员→主 | groupId / memberId（成员主动退组） |
| `GROUP_DISMISS` | 主→成员 | groupId / reason（解散组） |
| `GROUP_LIST` | 双向 | 组与成员清单（列表页刷新用） |
| `HEARTBEAT` | 双向 | groupId / deviceId / state / at（在线状态，10 s） |
| `PUBLISH_OFFER` | 主→成员 | §5.2 版本描述 + size + chunks + z |
| `DECISION` | 成员→主 | `inbox`（不覆盖进收件箱）/ `overwrite`（覆盖）/ `compare`（对比预览）/ `reject`（拒绝）+ reason |
| `FETCH` | 成员→主 | docId / rev / `have:[块位图]`（续传） |
| `CHUNK` | 主→成员 | index / len / h / data |
| `ACK` | 成员→主 | docId / rev / resultHash / 落点 |
| `RECEIPT` | 成员→主 | docId / rev / state / at（**回执**，见 §7.6） |
| `REVOKE` | 主→成员 | docId / rev / at / reason（**撤回**，见 §7.7） |
| `VERSION_LIST` | 双向 | 某 `docId` 的历史版本清单（回滚用） |
| `BYE` / `ERR` | 双向 | 正常关闭 / 错误码 |

### 7.2 邀请与加入

```
主设备（邀请方）                              成员（被邀方）
  │  UDP 扫描 → 发现 dev-9b02（拿到 IP:端口，尚不信任）
  │  QSslSocket TLS 连接（最低 TLS 1.2）  ⇄  TLS 握手（服务端为 QTcpServer 包装的 QSslSocket）
  │  ───────  收到双方 encrypted 信号后进入 TLS 密文通道  ───────
  │  PAIR_NONCE{nonceA, role:initiator}      →
  │  ← PAIR_NONCE{nonceB, role:responder}
  │  本地用两端 peerCertificate 指纹 + nonce 算出 6 位 SAS 码（两端应相同）
  │  屏幕大字显示 6 位码 + 组名"家庭"             屏幕弹窗大字显示同一 6 位码
  │  用户对照两台屏幕后点【数字一致】            用户对照两台屏幕后点【一致，同意】
  │  ← PAIR_CONFIRM{ok} 与 GROUP_JOIN{g-3f2a, memberId, memberName}
  │  PAIR_CONFIRM{ok} →                       （任一端 mismatch / 超时 → 双方断开）
  │  在 TLS 内下发 32 字节组 token + 成员表
  │  双方写入 groups.json（含对方 certFp）并立即原子落盘；开始心跳与推送授权
  │  〔另：若用户点【不匹配】或 60 s 未确认 → PAIR_CONFIRM{mismatch} → 关闭连接、记告警〕
```

规则：

- **邀请走 TLS 加密直连**（扫描走 UDP 明文广播、只带设备基础信息；邀请与 token 交换全部在 TLS 内）；成员离线时邀请进 `pendingInvites`，上线时补发（补发同样先建 TLS 并做指纹/首次配对流程）。
- 配对确认有效期 **60 s**（给用户留时间对照两台屏幕，原 10 s 只用于去重判断；60 s 未完成视为放弃本轮配对）。
- 同一主设备对同一成员的重复邀请，成员端 **10 s 内只弹一次**；已拒绝过的同组邀请不再弹（主设备显式重发除外）。
- 已在组内 → 幂等忽略；组已满（32）→ 主设备按钮禁用。
- **重新加入必须重走一遍**，不能静默恢复（§4.2 ⑦）。

### 7.3 发布流程（先问后传）

```
主设备                                       成员
  │  锁文档：点「发布…」瞬间锁定当前活动 Tab 的那 1 篇 Document
  │  选对象：全部成员 / 勾选部分成员 / 可跨组（同一篇可推多人）
  │  PUBLISH_OFFER{版本描述, size, chunks}  →   ① 判定升降级 / 冲突
  │                                            ② 查接收策略：自动 or 弹窗四选一
  │  ← DECISION{inbox|overwrite|compare|reject}
  │  CHUNK × N（仅 inbox / overwrite / compare）→ ③ staging 流式落盘 + 块校验（界面有进度、可取消）
  │  ← ACK{resultHash, 落点}                   ④ 按选项转正
  │  ← RECEIPT{state}                          ⑤ 每次状态变化上报
```

**为什么先 offer 后传正文**：拒绝接收不浪费带宽；"对比预览"必须拿到正文（拉完留 `staging/`，看完可转正或丢弃）。
**同一文档推给多个组**：接收端按 `(docId, rev, origin)` 去重（与 `received.json` 键一致），只处理一次；并发连入的重复 offer 挂到同一个进行中的接收任务上，不重复下载。
**并发上限 3 个成员**，其余排队（§4.5）。

**单文档作用域铁律（D16，已拍板）——回答“单文件还是多文件、只发当前还是所有 Tab”**：

1. **单文件 vs 多人，是两个维度**：
   - 按**文档**算：一次「发布…」只处理**一篇文档**（当前激活 Tab 这篇），不是一次打包多篇文件，也**不是同步 Tab 栏所有文档**。
   - 按**接收人**算：这**一篇**文档可以一次发给组里 1 台、勾选几台、整个组或跨组成员（1 对 N 分发，并发 ≤3、其余排队；离线成员上线只补这篇的最新版）。
   - 要发好几篇时：切到那一篇 Tab → 再点一次「发布…」。不同文档各用自己的 `docId`、`rev` 和回执账本，互不影响。
2. **为什么坚决不做“把 Tab 栏里的文档一起同步”**：
   - **防误发与隐私**：Tab 里常开着只是用来参考的对照稿、私人草稿，不能默认它们都想发出去。
   - **防 Tab 过多撑爆体验**：开 20 个 Tab 全推，对方就连弹 20 次窗、收件箱瞬间塞满，网络队列与 diff 判定也成倍膨胀；本设备同时冻结/序列化十几篇快照也会明显卡顿。
   - **语义最直观**：“发布…”这个动作的名字就是“发我正在写的这篇”，菜单项放在文档级动作里语义一致。
3. **防“串稿”细节（实现必做）**：
   - `PublishDialog` **弹出的那一刻**就锁定当前活动 `Document`（用 `QPointer<Document>` 持有，防对象销毁后悬空指针），并在弹窗标题/顶部醒目显示该文档名（如 `发布文档：架构笔记.md`）。
   - 用户弹窗没关时又切到了别的 Tab，再点【确认发布】——**发的仍然是弹窗上标明的那一篇**，绝不能在点确认时重新去取 `currentDocument`（否则切了 Tab 就会拿错文档）。若弹窗期间被锁定的文档已被用户关闭 → 自动关掉弹窗并轻提示“目标文档已关闭，请重新发布”。
   - 没有任何打开文档时点「发布…」→ 轻提示“请先打开一篇文档再发布”，不弹成员选择框、不发网络帧。
   - 若文档从未落盘（无路径的新建草稿）：允许发内存快照，`docId` 用 UUID 分支生成并写入收件箱/发布记录；对方“另存到工作区”时继承该 `docId`（§5.1），避免下次发同一草稿被判成新文档。dirty 时仍提供“先保存再发布 / 仅发布内存快照”选项。

### 7.4 离线补收

主设备把"发布过但某成员没回执"记进 `published.json` 的 `peers[deviceId].state = pending`。
成员上线发 `HELLO{have:[…], groups:[…]}`，主设备对比后补发。

**只补每个 `docId` 的最新一次发布**（不是全部历史）——长期离线的成员重新上线时不该被几十个旧版本轰炸。
设置项 `sync/offlineCatchUp` 关掉后，上线不自动补，只在收件箱提示"有 N 篇更新可取"，由用户手动取。

**被移除的成员不补收任何东西**：主设备在 `HELLO` 应答里回 `GROUP_REMOVED`，成员端清理组记录。

### 7.5 接收四选项的落盘语义

| 选项 | 本地原文档 | 新内容落点 | 本地版本 | 备注 |
| --- | --- | --- | --- | --- |
| **接收不覆盖** | 不动 | `inbox/<title> (来自 X · #12).md`（D4） | 不变，`maxSeenRev` 记录远端 `rev` | 收件箱条目带 `groupId` 与来源 `origin`，不进主索引；另存到工作区默认继承 `docId`（§5.4 规则 7） |
| **接收覆盖** | **先备份进版本库**再替换 | 原路径（或已绑定 `content://` 对应的工作副本） | `rev = 远端 rev`，`origin = 远端 origin` | 本地 dirty 或本地 hash ≠ 基线 hash 时须确认；**备份失败禁止覆盖**（P0 就做，不等 P1） |
| **对比预览** | 不动 | `staging/<docId>.<rev>.part`（完成后校验整体 SHA-256） | 不变 | 看完可一键转"覆盖"或"另存到工作区"；取消即清理 |
| **拒绝接收** | 不动 | 无（删暂存） | 不变，`maxSeenRev` 记录 | 记 `received.json`，同 `(docId,rev,origin)` 不再弹 |

**覆盖的实现约束**（已对照当前源码核实）：

- **已打开且编辑器行模型存在**（`MarkdownLineModel` 挂在编辑器面板上，不在 `Document` 上）：主线程调用 `lineModel.replaceRange(0, lineModel.textSize, newText)`（`offset/removedLen` 是**字符偏移**，默认 `typing=false` 即**一条撤销记录**；不要用 `setText` 清撤销栈），随后 `doc.save()`。行模型 `onTextChanged` 会同步 `doc.text`；`Document::save()` 内部已调 `noteOwnWrite()`，**不会**被 `QFileSystemWatcher` 误判为外部改动。
- **文档未打开 / 后台标签无活动行模型**：不要为覆盖临时实例化 `MarkdownLineModel` 去解析 64 MB 文本——按原文件编码/BOM/换行风格编码后**原子写盘**（先备份进版本库）。同样，未打开文档没有 `doc.save()` 可调，任务书里"所有覆盖都 `replaceRange + save()`"只对已打开文档成立。
- **SAF（`content://`）文档**：复用 `Document` 现有机制（本地工作副本 `contentWorkingPath` 原子写好 + `copyFileToUrl` 写回 `m_saveTargetUri`），不要在 `InboxStore` 里另写一套裸 `openOutputStream` 绕过工作副本与 dirty 状态。
- 超大编辑不进撤销栈（`kBigEditKeepText` = 4M 字符）→ 版本库备份是回滚兜底；`Document::save()` 失败必须保留备份并回报 `RECEIPT{failed}`，不能吞错。

### 7.6 发布回执（D5）

```
pending（已 offer，未回）
  → seen（对方收到通知并判定完）      ← DECISION
  → accepted（开始收正文）
  → overwritten / inboxed / compared / rejected / failed   ← ACK
  → revoked（主设备撤回）
```

- 成员每次状态变化发 `RECEIPT`；离线期间的变化在上线 `HELLO.have[]` 里一次性补报。
- 发布历史界面："#12 初稿 · 已送达 2/3 · 覆盖 1 · 收件箱 1 · 拒绝 0 · 待送达 1"。
- `sync/receiptsEnabled` 关掉后成员不上报状态，主设备只能看到"已送达"。

### 7.7 撤回（D6）

主设备对**最近一次发布**点"撤回" → 向所有收到过的成员发 `REVOKE{docId, rev, at, reason}`，置 `published.json.revoked = true`。
跨组发布时**对所有相关组**都发。

成员端按本地状态处理：

| 本地状态 | 处理 |
| --- | --- |
| 还在收件箱 / 暂存，未转正 | 直接删除 + 提示"「家庭」组撤回了 #12" |
| 已覆盖，本地 `rev == 被撤回 rev`，且**未再编辑 / 未再发布** | 弹窗三选一：**回滚到上一版本**（版本库）/ 保留 / 另存一份 |
| 已覆盖，但本地已在此基础上改过 | **只提示，不动** |
| 已拒绝 / 从未收到 | 记 `received.json.revoked`，同版本不再提示 |
| 离线 | 上线 `HELLO` 时主设备补发 |

硬约束：**只能撤回最近一次发布**；撤回后 `rev` **不回收**；**撤回 ≠ 删除对方副本**（已编辑的内容永不自动回滚）。
`sync/allowRevoke` 关掉后成员端只提示、不提供回滚入口。

### 7.8 成员管理（D14，像好友管理）

| 操作 | 发起方 | 流程 | 对端处理 |
| --- | --- | --- | --- |
| 移除成员（单选 / 多选） | 主设备 | 发 `GROUP_REMOVE` | 删 `groups.json.joined` 里的该组 + 提示"你已被移出「家庭」组"；**已接收文档与收件箱条目保留** |
| 全部清理 | 主设备 | 对所有成员发 `GROUP_REMOVE`，清空成员表 | 同上 |
| 解散组 | 主设备 | 发 `GROUP_DISMISS`，删组 | 同上；主设备端保留发布记录 |
| 主动退组 | 成员 | 发 `GROUP_LEAVE` | 主设备删成员表 + 提示"XX 已退出「家庭」组" |
| 离线设备 | — | 上线 `HELLO` 时主设备回 `GROUP_REMOVED` | 成员自行清理，**不补收** |

**清理只断连接，不删内容**：对方本地已接收的文档、收件箱条目、版本库一律保留（用户可能已经基于它们工作了）。
**重新加入必须重走扫描 + 邀请 + 确认**。

## 8. 对比预览（改动项）

项目里**没有任何 diff 能力**，这块要新建。

### 8.1 算法

- 行级 **Myers diff**（`src/md/LineDiff.{h,cpp}`，纯数据层，可单测）→ hunk 列表。
- 修改行（del + add 相邻）再做**行内字符级对齐**，高亮到底改了哪几个字。
- 按 `\n` 切行，**EOL 不参与比较**（CRLF / LF 混用不该报成满屏改动）。

### 8.2 预算与降级

| 规模 | 策略 |
| --- | --- |
| ≤ 5 MB 且 ≤ 20 万行 | 全量 diff，展示全部改动项 |
| 5–64 MB | 只算**行哈希**（不搬全文），改动项分页（每页 200 hunk） |
| > 64 MB | 不做行级 diff：退化为 1 MiB **块级差异概览**（"第 3、7、12 块有变化"）+ 可只拉某一块做局部对比 |

diff 计算放**工作线程**（照抄 `FileTaskRunner` 的线程 + 40 ms 上报）。

### 8.3 视图

- `qml/ui/DiffView.qml`：改动项列表（"第 120 行：+12 行 / −3 行"，点击跳转）+ 逐行视图。
- 数据由 C++ `DiffModel`（`QAbstractListModel`）提供，角色 `type(add|del|ctx)` / `oldLine` / `newLine` / `text` / `spans`。
- **墨水屏版式**：不靠颜色，用 `+` / `−` 前缀 + 删除线；改动项默认折叠成"共 N 处改动"。
- **不要为 diff 再写一套排版引擎**：按需自绘或用 `ListView + Text`。

## 9. 大文件

### 9.1 分档

| 规模 | 策略 |
| --- | --- |
| ≤ 8 MB | 整块 offer，一次传完 |
| 8–64 MB | 1 MiB 分块 + 断点续传 + **传输前提示体积** |
| 64 MB – 1 GB | 不自动推；需显式确认"整份传输"；块级增量让重复发布依然便宜 |
| > 1 GB | 拒绝自动传输（提示用文件管理器 / U 盘） |

### 9.2 传输

- 分块 1 MiB，每块 SHA-256 截前 **16 字节（128 bit）**；整体 SHA-256（基于规范化文本字节流，或原始传输字节明确记 `hashMode`）收尾校验；不匹配 → 报错重传，**不做半旧半新拼合**。
- 压缩：块级判断，前 64 KB 试压（`qCompress` level 6），压缩率 < 1.1 该块不压（base64 图片块压不动还白烧 CPU）。
- 续传：`staging/<docId>.<rev>.part` + 位图；重连 `FETCH{have:[…]}` 只补缺块；发布侧 `rev` 变了就重来。
- **发布侧快照**：发布那一刻的内存快照（`QString` 隐式共享即可，**不要手动 detach**——实测反而多 1 GB）。

### 9.3 内存

- 接收端**流式落盘**：当前块 + 写缓冲常驻，绝不整篇载入内存；`QSaveFile`（桌面）/ `ContentResolver.openOutputStream`（Android SAF）。
- 哈希用 `QCryptographicHash::addData` 分块喂。
- 完成先原子改名、再清暂存；任何时刻取消都不留半截文件。

### 9.4 覆盖大文件

超过 `kBigEditKeepText`（4M 字符）时撤销栈不存正文 → **这次覆盖不可撤销** → 必须先备份进版本库，
并在确认弹窗里明说"覆盖后无法用撤销恢复，但可在版本库里回滚"。

## 10. 设置项

落在同一个 `AppSettings`（`settings.ini`，与最近文件 / 工作区**共用同一个 QSettings 实例**）。
> 持久化边界：`sync/*` 偏好设置可以走现有 `persist()` + `m_syncTimer`（400 ms 防抖）写 `settings.ini`；但 **`groups.json` / `doc-index.json` / `published.json` / `received.json` 是业务账本，不走 QSettings、不走防抖定时器，每次状态迁移立即原子写**。
遵循项目约定：**有标题就不加描述小字**、同类并成小节、组内 `divider: false`。

| key | 默认 | 说明 |
| --- | --- | --- |
| `sync/enabled` | `false` | 总开关（关 = 不监听、不扫、不收、不发） |
| `sync/deviceName` | 主机名 | 对方看到的名字 |
| `sync/listenPort` | `47650` | TCP 监听端口 |
| `sync/discoverable` | `true` | 允许被扫描到（关掉后不再响应探测包；已加入的组仍能正常推送） |
| `sync/autoScan` | `true` | 前台自动子网扫描（切后台 / 锁屏即停）；关掉后只能"立即搜索" / 手动输入 |
| `sync/acceptInvites` | `ask` | 收到邀请：`ask`（弹窗确认，**默认**）/ `never`（拒绝所有邀请）。**永不自动接受**（D13） |
| `sync/recvPolicy` | `ask` | 接收策略：`ask` / `autoUpgrade`（升级自动覆盖）/ `autoInbox`（自动落收件箱）/ `never` |
| `sync/downgradePolicy` | `ask` | 降级：`ask`（强制询问）/ `inbox` / `reject` |
| `sync/conflictPolicy` | `ask` | 同 rev 不同 hash / 分叉：默认强制询问 |
| `sync/backupBeforeOverwrite` | `true` | 覆盖前备份到版本库（建议不可关） |
| `sync/inboxDir` | `AppData/sync/inbox` | "接收不覆盖"的落点（D4） |
| `sync/maxRecvMB` | `64` | 单文档自动接收上限（0 = 不限） |
| `sync/offlineCatchUp` | `true` | 上线自动补收每个文档的最新一次发布；关掉后只提示"有 N 篇可取" |
| `sync/keepVersions` | `5` | 每个文档保留的历史版本数 |
| `sync/historyQuotaMB` | `512` | 版本库总配额 |
| `sync/receiptsEnabled` | `true` | 是否上报回执（D5） |
| `sync/allowRevoke` | `true` | 是否接受撤回（D6）；关掉后只提示、不提供回滚 |
| `sync/einkQuiet` | `true`（墨水屏） | 收件箱静默、diff 黑白版式、不自动弹窗 |

> 原来的 `allowedDevices` / `blockedDevices` **被组模型取代**（D12 / D14），不再需要黑白名单。

**发布时的临时选项**（弹窗里选，不进设置）：目标文档（只读展示，弹出时锁定的当前激活篇文件名，不可在弹窗里改选其他 Tab）、接收对象（全部成员 / 勾选部分 / 跨组）、备注 `label`、"先保存再发布 / 仅发布内存快照"（dirty 时）。

## 11. 平台适配

| 平台 | 状态 | 要点 |
| --- | --- | --- |
| **Windows 11 / 10** | P0（Qt 6） | 监听 + 系统防火墙放行；只在拿到单实例锁的主进程监听；`fileId` 用 NTFS FileID |
| **Windows 7** | P0（Qt 5.15 同源） | `LITEMARK_USE_QT5=ON`；`src/net/` 与 UI 共用源码，过 Qt5 编译 + Qt5 QML 类型注册 + Win7 真机防火墙/互通验收；`fileId` 用 NTFS FileID |
| **Android 手机** | P0 | 清单只补 `ACCESS_WIFI_STATE` / `CHANGE_WIFI_MULTICAST_STATE`（`INTERNET` / `ACCESS_NETWORK_STATE` 已有）；`MulticastLock` 在 Java `onResume` / `onPause` 随前台 acquire/release；**不做后台常驻**；落盘以真实路径为主（Manifest 已声明 `MANAGE_EXTERNAL_STORAGE`），SAF 走 `Document` 工作副本 |
| **Android 墨水屏** | P1 | `einkMode` 全开；收件箱静默；diff 黑白版式；大文件只做"提示 + 手动接收" |
| **麒麟 / Ubuntu** | P2 | Qt 6 Linux；`ufw` / `firewalld` 放行；`st_ino` 辅助 `fileId`；AppImage / DEB 带同一套 `src/net/` |

> 跨平台一致性：网络与编解码统一用 Qt 的 `QTcpServer` / `QSslSocket` / `QUdpSocket` / `QSslCertificate` / `QCryptographicHash` / `QMessageAuthenticationCode` / `qCompress`；不做中继 → **不需要传输层抽象**。唯一例外是 `TlsIdentity.cpp` 内部用 OpenSSL C API 生成自签证书（Qt 无此 API），对外只暴露 Qt 的 `QSslKey` / `QSslCertificate`。

## 12. 与现有代码的接缝

新增 `src/net/`（与 `src/core`、`src/md` 平级，不侵入现有编辑链路）：

```
src/net/SyncProtocol.{h,cpp}     帧定义 + 编解码 + 版本协商（纯数据，可单测）
src/net/TlsIdentity.{h,cpp}      自签 RSA 证书生成/加载/指纹计算（唯一包含 OpenSSL 头与 C API 的文件）
src/net/SyncServer.{h,cpp}       继承 QTcpServer 包装 QSslSocket 做 TLS 监听 + 握手鉴权 + 会话分发（Qt5/Qt6 通用，不用 Qt6 专属 QSslServer）
src/net/SyncSession.{h,cpp}      一次连接的状态机（邀请 / 发布 / 心跳 / 回执 / 撤回）
src/net/DocRegistry.{h,cpp}      docId / fileId / hash 三级键 + doc-index.json
src/net/VersionModel.{h,cpp}     版本描述 + 比较 + 升降级判定 + rev 分配（纯数据）
src/net/VersionStore.{h,cpp}     版本库（versions/ + 配额 + 淘汰 + 回滚）
src/net/InboxStore.{h,cpp}       收件箱 + staging + received.json
src/net/PublishStore.{h,cpp}     published.json + 回执状态机 + 撤回标记
src/net/PeerStore.{h,cpp}        设备簿 peers.json（deviceId / name / lastHost / lastSeen）
src/net/GroupStore.{h,cpp}       groups.json：建组 / 成员表 / 加入的组 / 待处理邀请
src/net/GroupService.{h,cpp}     邀请 / 加入 / 拒绝 / 移除 / 退组 / 解散 / 心跳 / 在线判定
src/net/Discovery.{h,cpp}        扫描：广播 + 子网单播扫描 + 应答
src/net/PublishService.{h,cpp}   发布：快照 → rev 分配 → 选成员 → 并发 offer（上限 3）→ 回执 → 撤回
src/net/ReceiveService.{h,cpp}   接收：判定 → 策略 → 落盘 → ACK / RECEIPT → 撤回处理
src/md/LineDiff.{h,cpp}          Myers 行级 diff（纯数据）
src/md/DiffModel.{h,cpp}         diff 的 QAbstractListModel 外壳
qml/ui/SyncSheet.qml             设置里的同步分组
qml/ui/GroupPanel.qml            组管理：建组 / 改名 / 扫描邀请 / 成员多选移除 / 解散
qml/ui/DeviceListPanel.qml       成员列表（像聊天工具）：在线状态 / 上次同步 / 快捷推送 / 移除
qml/ui/InviteDialog.qml          被邀请端"是否加入「XX」组"确认框
qml/ui/PublishDialog.qml         发布当前这一篇（弹出即锁定 Document 并显示文件名；选成员 / 备注 / 保存并发布）
qml/ui/PublishHistoryPanel.qml   发布历史 + 回执状态 + 撤回
qml/ui/InboxPanel.qml            收件箱列表 + 投递通知 + 撤回提示
qml/ui/ReceiveDialog.qml         四选一 + 版本判定信息
qml/ui/DiffView.qml              对比预览
```

复用与注意：

- `Qt5::Network` 与 `Qt6::Network` **均已链接**（`CMakeLists.txt` 已确认）；HMAC 用内置 `QMessageAuthenticationCode`、哈希 `QCryptographicHash`、压缩 `qCompress` 内置，**不要为一个哈希引 blake3**。
- **OpenSSL 编译与链接红线（P0 TLS 新增）**：CMake 需找到对应 OpenSSL **动态版**（`set(OPENSSL_USE_STATIC_LIBS FALSE)`）：
  - Win7（Qt 5.15.2）：构建机准备 **OpenSSL 1.1.1 共享 SDK**（头文件 + 对应 `libcrypto-1_1-x64.dll` 的导入 `.lib`，例如 1.1.1w SDK，`-DOPENSSL_ROOT_DIR=...` 传入）；运行时仍加载 `libcrypto-1_1-x64.dll` / `libssl-1_1-x64.dll`，**与 Qt5Network 加载的是同一个 DLL**。禁止链接 `libcrypto_static.lib`（静态库会造成 Qt 动态加载一套、程序静态带一套，产生两套 OpenSSL 全局状态）。
  - Win10/11（Qt 6）：用 OpenSSL 3 共享 SDK 编译 `TlsIdentity.cpp`；打包脚本 `stage-runtime.ps1` 增加 Qt6 OpenSSL 3 DLL（`libssl-3-x64.dll` / `libcrypto-3-x64.dll`）复制与缺失报错，并把 `plugins/tls/` 中除 `qopensslbackend.dll` 外的 `qschannelbackend.dll`、`qcertonlybackend.dll` 从发布包里剔除（保证 TLS 服务端走 OpenSSL 后端）。
  - Android：现有 `QT_ANDROID_EXTRA_LIBS` 只负责把 `libcrypto_3.so`/`libssl_3.so` 装进 APK；要让 `TlsIdentity.cpp` 调用 `libcrypto` 函数，还必须在 CMake 中把 `libcrypto_3.so` **加进 `target_link_libraries`** 并把对应 `include` 目录加进 `target_include_directories`（实现 T52 时先在构建机上确认 `android_openssl` 头文件实际目录）。
  - 不新增任何第三方网络库；OpenSSL 是 Qt Network TLS 本身已在用的底层库，不引 curl / libevent / Botan 等替代品。
- **Win7 / Qt5.15 编码红线**：`src/net/` 禁用 Qt6 专属 API（如 `QByteArrayView` / `QStringView` 重载、`QChronoTimer`、`QHttpHeaders`）；定时器统一 `QTimer`；哈希传 `QByteArray`。在线超时判定用单调时钟 `QElapsedTimer`（防用户改系统时间导致误判离线），界面「上次同步时间」才用 epoch ms。
- **线程模型红线**：socket / server / UDP / `QTimer` 留在所属网络事件循环线程（不要跨线程直接调 `write`）；diff、哈希、编码转换放**独立 `QThreadPool` 任务**，**不得复用 `FileTaskRunner::instance()` 单例线程**——它只有一个 `QThread` 且 `running()` 互斥，占用时既挡用户的另存/PDF/DOCX 导出，也跑不了 3 路并发。
- 分块 + 进度上报照抄 `FileTaskRunner`（1 MiB 块 / 40 ms 上报 / `atomic_bool` 取消）。
- 接收覆盖走 `Document` + `MarkdownLineModel` 现有写入口，**不绕过**。
- 文本读取走带锁入口（`lineText` / `textRange`）。
- 换行风格只认 `MarkdownLineModel::eol()`；编码 / BOM 只认 `Document`。
- Android 落盘若走 SAF，复用 `AppController::importToLibrary` 的思路。
- **构建清单（对照 `CMakeLists.txt`）**：`.cpp/.h` 加进 `LITEMARK_SOURCES`（Qt5/Qt6 共用这一份源列表）；`.qml` 放进 `qml/ui/` 并加进 `LITEMARK_QML_FILES`（Qt5 没有 `qt_add_qml_module`，靠 `LITEMARK_QML_FILES` 生成 qrc/qmldir 并给 `qml/ui/` 注入相对 import；**不要新建未在 `foreach(_dir ...)` 登记的 qml 子目录**）。
- **Qt5 QML 类型注册（极易漏）**：任何新增 `QML_NAMED_ELEMENT` / `QML_SINGLETON` 的 C++ 类（如 `DiffModel`、同步状态单例），除了 Qt6 模块声明，**必须同步加到 `src/compat/Qt5QmlRegistration.cpp` 的 `registerQt5QmlTypes()`**（必要时补 `qRegisterMetaType`），否则 Qt6 正常、Win7 报 `xxx is not a type`。
- **自检入口**：在 `src/main.cpp` 现有参数循环里注册纯命令行开关（`--rev-selftest` 等）并在 `src/dev/SelfTests.h` 声明；**不要加 `LITEMARK_*_TEST=1` 环境变量前缀**（项目现有 `--selftest` 等都没这个门槛，且 `VAR=1 ./exe` 写法在 Windows PowerShell/cmd 直接报错）。自检所有落盘路径必须指向独立临时目录，绝不污染真实 `AppData/sync`。
- **发布入口**（D11）：Windows 在 `qml/ui/AppToolbar.qml` 的 `fileMenu`（"另存为…"之后）；Android 在同文件 `mobileMenu`；菜单项格式 `{ text, icon, enabled, action }`，`enabled` 跟 `bar.hasDoc`；信号在 `qml/Main.qml` 的 `AppToolbar` 上接 `onPublishDoc:`（与 `onSaveFile` 同一处）。
- **同步/成员/收件箱入口（已定）**：统一为一个「同步与设备」面板 `SyncSheet`（页签：成员 / 收件箱 / 记录，外加同步设置子页），挂在 `Main.qml` 顶层（**不嵌在 `SettingsSheet` 里**，避免多个 `SideSheet` 同为 `z:40` 抢遮罩层级）。桌面：顶栏设置齿轮旁加同步图标按钮（已拍板正式纳入，未读时带小圆点）+ `文件` 菜单放「发布…」；手机：不占顶栏按钮，入口放 `mobileMenu` 的 `同步与设备`（菜单项 `text` 固定不变，`triggerMenuAction` 自检稳定；未读角标画在按钮或面板内，不拼进 `text`）。侧栏 `SidePanel` 的分段标签在 210dp 最小宽度下已紧（文件/最近/目录），**不再往里塞第 4 个分段**。
- **UI 收敛**：`GroupPanel` / `DeviceListPanel` / `InboxPanel` / `PublishHistoryPanel` 做成 `SyncSheet` 内部切换的子组件，**不要各自带独立全屏遮罩叠着开**；`InviteDialog` / `ReceiveDialog` / `PublishDialog` / `DiffView` 走 `Main.qml` 顶层 Dialog（参照 `AboutDialog` 模式，收到弹窗时先收起同层抽屉）。

## 13. 分阶段落地

| 阶段 | 范围 | 验收 |
| --- | --- | --- |
| **P0 能用（安全闭环）** | `docId` 注册表（收件箱转正继承 `docId`）、`VersionModel` 七种判定（含基于 `baseHash` 与本地 hash 的冲突/本地改动判定）、组模型与心跳、成员/设备簿、`Discovery`（广播 + 实际掩码单播 + 手动 IP）、**TLS 1.2+ 加密传输与 TlsIdentity、自签名证书指纹固定、SAS 6 位码配对防中间人、token 会话鉴权**、发布（快照 / 选成员 / 并发 ≤3 / 基础分块流式传输）、四选项（含基础 diff 与对比视图）、**覆盖前强制备份 + 最小回滚兜底（P0 必备）**、发布回执（撤回留 P1）、基础设置与统一同步面板、**Qt 5.15 / Win7 同源编译与真机互通** | 扫描邀请、**两端核对 6 位码一致入组**；**抓包只见 TLS 密文**；模拟中间人时两端 6 位码不一致；篡改证书指纹拒连；发布→四选一；覆盖先备份且可回滚，撤销栈不丢（小文件）；拒绝不再弹；回执正确；成员移除后断连且不补收；16 MB 局域网 <5 s（含 TLS 加解密开销仍达标）；**Win7(Qt5) ↔ Win11(Qt6) ↔ Android 三端互通自检通过** |
| **P1 好用** | diff 增强（分页 / 块级概览 / 线程进度）、块级增量与断点续传、大文件分档上限策略（64 MB–1 GB）、版本历史列表 UI、分叉链强化引导（T43 自 P2 前移）、**撤回（T40）**、重连退避、墨水屏适配 | 离线改 3 行再发布只传少量变化块；中断重连只补缺块；200 MB 传输不炸内存；历史列表可回滚；撤回五种状态正确；墨水屏无连续闪屏 |
| **P2 稳用** | 扫描网卡/邻居表调优（T44）、Android SAF 场景完善（T45，复用 Document 工作副本）、麒麟 / Ubuntu（T46）、并发与限额调优（T47）、**二维码兜底**（T48，只生成不识别，仅限 IP 路由可达场景） | 广播被禁但 IP 可达的子网能用 IP/二维码配对；AP 隔离明确报错并指引换网；麒麟 / Ubuntu 全流程通 |

P0 是"能用"，P1 是"好用且完整"，P2 补齐异常路径与平台覆盖。**不做 P3（中继）**。

## 14. 风险

| # | 风险 | 等级 | 缓解 |
| --- | --- | --- | --- |
| R1 | **在线状态的预期落差**（聊天工具式"在线"靠后台常驻） | 高 | D15 已定不做常驻 → 熄屏即离线；列表显式显示"上次同步 xx"；文案写清楚这是省电的代价 |
| R2 | **大文件覆盖不可撤销** | 高 | 强制备份进版本库；弹窗明说；备份失败则禁止覆盖 |
| R3 | **AP 隔离 / 跨网段不可达**（不做中继） | 中 | 扫描 + 手动 IP 覆盖路由可达的情况；真隔离时**明确报错**（D3 的代价） |
| R4 | **主设备并发推大文件**（N 个成员同时收） | 中 | 并发上限 3 + 排队；进度里显示"等待中"；版本库与大文件传输互不阻塞 |
| R5 | **扫描的副作用**（耗电 / 被路由器或杀软当扫描行为） | 中 | 只在前台且总开关打开时跑；60 s 一轮、并发 ≤ 32、超时 200 ms；只扫本机网卡的网段；`sync/autoScan` 可关 |
| R6 | **邀请骚扰**（同一设备反复邀请） | 中 | 成员端 10 s 内只弹一次；已拒绝的同组邀请不再弹；`sync/acceptInvites=never` 可全拒 |
| R7 | **版本号语义被误解** | 中 | 界面用"#12"明确序号；发布历史可查；升降级文案说人话 |
| R8 | **多端分叉**（两端都改了同一份） | 中 | `baseRev` 检测 + 强制询问；**不做自动合并** |
| R9 | **撤回语义被误用**（以为能删掉对方已编辑的内容） | 中 | 只对"未再编辑"的已覆盖文档提供回滚，其余只提示 |
| R10 | **清理连接关系后内容残留的误解** | 低 | 明确"只断连接、不删内容"；被移除方提示里写清楚已收到的文档保留 |
| R11 | **组名 / 设备名重名** | 低 | 列表里带主设备名或 deviceId 后 4 位区分 |

## 15. 验收与自检

```
# 自检全部走纯命令行参数（不依赖 LITEMARK_* 环境变量前缀；目录注入临时目录）
# 协议自检：本机起 server，内置 client 走完整流程
./build/LiteMark --sync-selftest
# 期望：hello=ok invite=ok join=ok decline=ok offer=ok decision=ok chunk=ok ack=ok
#       receipt=ok resume=ok reject=ok inbox=ok overwrite=ok downgrade=ok
#       remove=ok leave=ok dismiss=ok removedOnHello=ok
#       activeOnly=ok tabSwitchNoDrift=ok closedTargetAborts=ok noDocNoOffer=ok

# TLS 与自签证书（T52）
./build/LiteMark --tls-selftest
# 期望：gen=ok pemLoad=ok persist=ok corruptRebuild=ok tls12=ok tlsInterOp=ok sslSupport=1 backendOpenSsl=1

# 组管理自检（纯数据 + 本机回环）
./build/LiteMark --group-selftest
# 期望：create=ok invite=ok sasMatch=ok sasMismatchAbort=ok join=ok dupInvite=ok decline=ok noRepeat=ok
#       remove=ok multiRemove=ok clearAll=ok leave=ok dismiss=ok limits=ok tokenRevoke=ok certPinRevoke=ok

# 版本判定 / diff（纯数据层）
./build/LiteMark --rev-selftest
./build/LiteMark --diff-selftest
# 版本库 / 收件箱 / 回执
./build/LiteMark --sync-store-selftest
```

真机验收清单（人工）：

1. 扫描发现 → 一键邀请 → 两端屏幕核对同一 6 位配对安全码后点确认 → 入组，**全程零打字（只看数字点确认）**；
2. 成员列表在线 / 离线正确；熄屏后 30 s 内变离线；回前台恢复；
3. 发布选"全部"与"勾选部分成员"都正确（一篇发多人正常）；跨组发布接收端不重复处理；同时开 ≥10 个 Tab 时只发当前锁定的那一篇、其余 Tab 零上传；
4. 四选项行为正确；覆盖后 rev 正确；拒绝后同版本不再弹；
5. 回执状态与实际一致；
6. 移除单个 / 多个 / 全部成员后，对方断连、**已收文档保留**、上线不补收；
7. 成员主动退组、主设备解散组；
8. 16 MB 文档 5 s 内落盘；3 个成员同时收不互相拖慢；
9. 设备不可达时**明确报错**；后台无扫描流量。

## 16. 待定问题

| # | 问题 | 建议 |
| --- | --- | --- |
| Q1 | **成员之间是否互相可见？** | 建议**不可见**（星型，隐私 + 简化 UI）；若要可见，需要额外设计成员间推送授权 |
| Q2 | **成员能否向组发布？** | 建议**不能**（保持 D7 单向）；若要，得引入冲突合并，工作量翻倍 |
| Q3 | **限额够不够**（16 组 / 32 成员 / 3 并发）？ | 局域网场景够用；不够再调，都是可配置常量 |
| Q4 | **成员列表入口放哪？（已拍板）** | 统一「同步与设备」抽屉 `SyncSheet`（成员/收件箱/记录三页签）。桌面顶栏齿轮旁同步图标（已拍板纳入）+ 手机「更多」菜单进；不占侧栏第 4 分段、不嵌套在设置抽屉里 |
| Q5 | **离线补收默认自动还是手动？** | 建议默认自动补每个文档的最新一次（可关）；长期离线不补历史 |
| Q6 | **组名能不能改？** | 建议可改（主设备改名后成员端同步显示）；组 `groupId` 不变 |
| Q7 | **被移除的成员能否再次被邀请？** | 建议可以，但必须重走扫描 + 邀请 + 确认 |
| Q8 | **主设备重装 / deviceId 变了怎么办？** | 不支持迁移；成员端组记录失效并提示"主设备已变更，请重新加入" |
