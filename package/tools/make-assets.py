#!/usr/bin/env python3
"""Generate installer icons from the app icon.

输出（package/assets，安装器用）：
  app.ico             多尺寸安装器 / 窗口图标（config.xml: InstallerApplicationIcon）
  app.png             窗口图标（config.xml: InstallerWindowIcon）
  tick.png            勾选框对勾（style.qss 的 ::indicator:checked）
  android/res/drawable/icon.png  安卓桌面图标（与 qml/icons/app_icon.png 同源同步）

**安装器图标 = 应用图标，同一枚深墨蓝霓虹 M 标**（2026-12-19 定稿：用户提供
`极简霓虹 Markdown 预览图标.png`，去黑底圆角、重编码后存为 `qml/icons/app_icon.png`）。
桌面安装包、exe、任务栏、标题栏、安卓桌面图标全部用这一张，不再另做变体。安装器**界面**的强调色仍是薄荷绿
（那是主题，不是图标），勾选框的对勾因此继续用深色。

Run from the repository root:  python package/tools/make-assets.py
"""

import shutil
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "package" / "assets"
ICON = ROOT / "qml" / "icons" / "app_icon.png"
ANDROID_ICON = ROOT / "android" / "res" / "drawable" / "icon.png"

SIZES = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]

# 深色主题下压在强调色上的文字色（Tokens.accentInk 深色分支）
ACCENT_INK = (13, 13, 15, 255)


def check_mark(size: int = 32, color: tuple = (255, 255, 255, 255)) -> Image.Image:
    """勾选框的对勾（透明底），给 style.qss 的 ::indicator:checked 用。"""
    im = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    s = size / 16.0
    d.line([(3.4 * s, 8.2 * s), (6.6 * s, 11.6 * s), (12.6 * s, 4.4 * s)],
           fill=color, width=max(2, int(1.6 * s)), joint="curve")
    return im


def main() -> None:
    ASSETS.mkdir(parents=True, exist_ok=True)
    icon = Image.open(ICON).convert("RGBA")

    # 安装器：跟应用本体一模一样的图标
    icon.save(ASSETS / "app.ico", sizes=SIZES)
    icon.save(ASSETS / "app.png")
    # 安装器界面强调色是亮绿，对勾用深色（白勾在 #34D399 上对比度不够）
    check_mark(color=ACCENT_INK).save(ASSETS / "tick.png")
    # Windows executable icon (embedded through src/app.rc)，与窗口图标同源
    icon.save(ROOT / "qml" / "icons" / "app_icon.ico", sizes=SIZES)
    # 安卓桌面图标与应用图标同步，防止两边各改各的漂移。
    ANDROID_ICON.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(ICON, ANDROID_ICON)

    for name in ("app.ico", "app.png", "tick.png"):
        print("wrote", ASSETS / name)
    print("wrote", ROOT / "qml" / "icons" / "app_icon.ico")
    print("wrote", ANDROID_ICON)


if __name__ == "__main__":
    main()
