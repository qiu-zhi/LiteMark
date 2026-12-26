#!/usr/bin/env python3
"""从母图生成 Markdown 文件类型图标（Windows 资源管理器里 .md 显示的图标）。

母图：package/tools/icon-src/markdown.png（浅色折角纸张 + 青绿→蓝 md 徽标，
2026-12-19 配套深墨蓝霓虹 M 应用图标微调；描边为雾蓝灰、文本线为深墨蓝，
由 `build/brand/final3/markdown_flat_512.png` 定稿，不带任何 AIGC 元数据）。
脚本只做多尺寸缩放，不再用 Pillow 程序化重画，
保证资源管理器里的 .md 图标和设计稿是同一张图。

输出（package/assets）：
  markdown.ico            多尺寸图标（16/24/32/48/64/128/256）
  markdown.png            256px 单图
  markdown-preview.png    几个常用尺寸并排放大，方便肉眼检查

用法： python package/tools/make-file-icon.py
"""

from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "package" / "assets"
SOURCE = ROOT / "package" / "tools" / "icon-src" / "markdown.png"

SIZES = [16, 24, 32, 48, 64, 128, 256]
BASE = 256


def load_master() -> Image.Image:
    """读母图并去掉全部 ancillary info，避免把源图的文本块带进产物。"""
    im = Image.open(SOURCE).convert("RGBA")
    return Image.frombytes("RGBA", im.size, im.tobytes())


def scaled(master: Image.Image, size: int) -> Image.Image:
    return master.resize((size, size), Image.LANCZOS)


def main() -> None:
    ASSETS.mkdir(parents=True, exist_ok=True)
    master = load_master()
    icons = {s: scaled(master, s) for s in SIZES}

    icons[BASE].save(ASSETS / "markdown.ico", sizes=[(s, s) for s in SIZES])
    icons[BASE].save(ASSETS / "markdown.png")

    # 预览：16 / 32 / 48 / 256 并排放大 4 倍，浅暖底
    shown = (16, 32, 48, 256)
    width = sum(s * 4 + 16 for s in shown) + 8
    preview = Image.new("RGBA", (width, 256 * 4 + 40), (247, 246, 243, 255))
    x = 8
    for s in shown:
        ic = icons[s].resize((s * 4, s * 4), Image.NEAREST)
        preview.paste(ic, (x, 20), ic)
        x += s * 4 + 16
    preview.save(ASSETS / "markdown-preview.png")

    for name in ("markdown.ico", "markdown.png", "markdown-preview.png"):
        print("wrote", ASSETS / name)


if __name__ == "__main__":
    main()