# OpenSSL 1.1.1k（Windows x64）

Qt 5.15 官方 Windows 构建不自带 OpenSSL，`QSslSocket` 在运行时会动态加载
`libssl-1_1-x64.dll` 与 `libcrypto-1_1-x64.dll`。缺少这两个库时，Qt5 轻墨的
HTTPS 远程图片下载会报 `TLS initialization failed`，预览里只剩图片占位。

本目录下的两个 DLL 取自 Qt 工具链 `qt.tools.openssl`（1.1.1k，x64），
仅依赖系统 `KERNEL32/ADVAPI32/USER32/WS2_32/msvcrt`，兼容 Windows 7 SP1 及以上（64 位）。
由 `package/tools/stage-runtime.ps1` 在 Qt5 档位打包时复制到安装目录，供 Qt5
主程序加载；Qt6 档位使用自身的 TLS 后端，不依赖这两个文件。

许可：OpenSSL License + Original SSLeay License，全文见 `LICENSE.txt`。