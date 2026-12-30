# Third-Party Components and Licenses

English | [简体中文](THIRD-PARTY-NOTICES.md)

LiteMark is released under the GNU General Public License v3.0 or later (GPL-3.0-or-later); see [LICENSE](../LICENSE) for the full text.

All third-party components used by this project are compatible with GPL-3.0 and retain their own licenses; the project's overall license does not change them.

| Component | Purpose | License | License file |
| --- | --- | --- | --- |
| [Qt](https://www.qt.io/) (Core, Gui, Network, Quick, QuickControls2) | Cross-platform UI and runtime | LGPL-3.0 / GPL-3.0 / commercial | See below |
| [md4c](https://github.com/mity/md4c) | Markdown parsing | MIT | [third_party/md4c/LICENSE.md](../third_party/md4c/LICENSE.md) |
| [OpenSSL](https://www.openssl.org/) 1.1.1k (Qt5 Windows packages only) | HTTPS remote image downloads (loaded dynamically by Qt Network) | OpenSSL License + Original SSLeay License | [package/tools/openssl/LICENSE.txt](../package/tools/openssl/LICENSE.txt) |

## Qt

LiteMark uses Qt through **dynamic linking** and is distributed as GPL-3.0-or-later source under the terms of LGPL-3.0.

- Official Qt source: <https://download.qt.io/official_releases/qt/>
- Qt licensing by version: <https://doc.qt.io/qt-6/licensing.html>
- LGPL-3.0 text: <https://www.gnu.org/licenses/lgpl-3.0.html>
- GPL-3.0 text: <https://www.gnu.org/licenses/gpl-3.0.html>

The Qt dynamic libraries in the Windows and Android packages are unmodified. Users may replace them with same-version Qt libraries they build themselves and rerun or repackage LiteMark. To relink, follow the "Build from source" steps in the [README](../README.md) using the Qt sources above.

## md4c

The source under `third_party/md4c/` comes from [md4c](https://github.com/mity/md4c) under the MIT License, copyright Martin Mitáš. See `LICENSE.md` in that directory for the full notice.

## OpenSSL (Qt5 Windows packages only)

The Qt 5.15 installer includes unmodified `libssl-1_1-x64.dll` and `libcrypto-1_1-x64.dll` (OpenSSL 1.1.1k, x64) in the application directory. Qt Network uses them for HTTPS connections when downloading remote images in Markdown previews. Dynamically loading these libraries does not change how this project uses Qt; the Qt6 packages and Android APK do not include them. OpenSSL is dual-licensed under the OpenSSL License and the Original SSLeay License; see [package/tools/openssl/LICENSE.txt](../package/tools/openssl/LICENSE.txt) for the full text.

## Other Notes

- `third_party/gbk/gbk_table.h` is a pure data table generated from Python's GBK encoding map and contains no third-party code.
- Application and UI icons (such as files under `qml/icons/` and `package/assets/`) are drawn by this project.
- No font files are bundled. The UI prefers fonts installed on the system (such as Microsoft YaHei UI and Noto Sans SC).
