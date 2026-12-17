#!/usr/bin/env python3
"""Generates resources/win/app.ico from resources/icons/app.svg (needs Pillow + cairosvg, or Pillow alone
for a procedurally drawn fallback). Alternative to tools/make_icon.sh (ImageMagick)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SVG = os.path.join(HERE, "..", "resources", "icons", "app.svg")
ICO = os.path.join(HERE, "..", "resources", "win", "app.ico")


def main() -> int:
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        print("Pillow not installed; use tools/make_icon.sh (ImageMagick) instead", file=sys.stderr)
        return 1
    img = None
    try:
        import cairosvg  # type: ignore
        import io
        png = cairosvg.svg2png(url=SVG, output_width=256, output_height=256)
        img = Image.open(io.BytesIO(png)).convert("RGBA")
    except Exception:
        # Fallback: procedurally draw the same motif (rounded square + chart line).
        img = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle((16, 16, 240, 240), radius=48, fill=(47, 111, 237, 255))
        pts = [(48, 176), (88, 112), (120, 144), (152, 80), (208, 160)]
        d.line(pts, fill=(255, 255, 255, 255), width=18, joint="curve")
        d.ellipse((138, 66, 166, 94), fill=(255, 179, 71, 255))
        d.line([(48, 200), (208, 200)], fill=(159, 193, 255, 255), width=12)
    img.save(ICO, sizes=[(256, 256), (128, 128), (64, 64), (48, 48), (32, 32), (16, 16)])
    print("wrote", ICO)
    return 0


if __name__ == "__main__":
    sys.exit(main())
