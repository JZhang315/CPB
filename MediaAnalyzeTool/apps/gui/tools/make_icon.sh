#!/usr/bin/env bash
# Generates resources/win/app.ico from resources/icons/app.svg using ImageMagick (or rsvg-convert + convert).
set -eu
HERE="$(cd "$(dirname "$0")/.." && pwd)"
SVG="$HERE/resources/icons/app.svg"
ICO="$HERE/resources/win/app.ico"
if command -v convert >/dev/null 2>&1; then
  convert -background none "$SVG" -define icon:auto-resize=256,128,64,48,32,16 "$ICO"
  echo "wrote $ICO"
else
  echo "ImageMagick 'convert' not found; try: python3 tools/make_icon.py (needs Pillow)" >&2
  exit 1
fi
