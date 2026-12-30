#!/usr/bin/env bash
# Draws the start menu theme for GRUB. usage: make-grub-theme.sh OUTPUT_DIR ROOTFS
set -euo pipefail
OUT="${1:?}"; ROOT="${2:?}"; HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
T="$(mktemp -d)"; trap 'rm -rf "${T:?}"' EXIT
mkdir -p "$OUT"
# GRUB reads plain 8-bit RGB pictures; JPEG keeps the 1080p background small
python3 "$HERE/assets/make-silk.py" Silk dark 1920 "$T/bg.png"
cat > "$T/bg.svg" <<X
<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="1920" height="1080">
  <image width="1920" height="1080" xlink:href="bg.png"/>
  <rect width="1920" height="1080" fill="#050814" opacity="0.62"/>
</svg>
X
rsvg-convert "$T/bg.svg" -o "$T/background.png"
cp "$T/background.png" "$OUT/background.png"
rsvg-convert -w 128 "$HERE/assets/logo.svg" -o "$OUT/logo.png"
# the bar behind the chosen line: rounded ends and a middle that stretches
piece() { printf '<svg xmlns="http://www.w3.org/2000/svg" width="%s" height="44" viewBox="%s 0 %s 44"><rect width="100" height="44" rx="10" fill="#3a60f2"/></svg>' "$2" "$1" "$2" | rsvg-convert -o "$OUT/select_$3.png"; }
piece 0 12 w; piece 40 8 c; piece 88 12 e
# Latin letters and punctuation only: some of the wider symbols are too big for the boot menu
font() { grub-mkfont -r 0x20-0x17f,0x2010-0x2027 -s "$2" -o "$OUT/$3.pf2" -n "Windi $4" "$1" 2> >(grep -v "unsupported" >&2 || true); }
inter="$(find "$ROOT/usr/share/fonts" -name 'Inter*Regular*.[ot]tf' -o -name 'Inter.ttc' -o -name 'InterVariable.ttf' | sort | head -1)"
[ -n "$inter" ] || inter="$(find "$ROOT/usr/share/fonts" -name 'NotoSans-Regular.ttf' | head -1)"
font "$inter" 20 windi20 Menu; font "$inter" 14 windi14 Small
cat > "$OUT/theme.txt" <<'X'
# Windi start menu
title-text: ""
desktop-image: "background.png"
desktop-image-scale-method: "crop"
desktop-color: "#050814"
terminal-font: "GNU Unifont Regular 16"
terminal-left: "10%"
terminal-top: "10%"
terminal-width: "80%"
terminal-height: "80%"

+ image { left = 50%-64 top = 14% width = 128 height = 128 file = "logo.png" }

+ boot_menu {
  left = 50%-330
  top = 14%+170
  width = 660
  height = 290
  item_font = "Windi Menu Regular 20"
  selected_item_font = "Windi Menu Regular 20"
  item_color = "#c3cbe0"
  selected_item_color = "#ffffff"
  item_height = 44
  item_padding = 18
  item_spacing = 8
  selected_item_pixmap_style = "select_*.png"
  scrollbar = false
}

+ label {
  id = "__timeout__"
  left = 0
  top = 100%-90
  width = 100%
  align = "center"
  color = "#9aa6c4"
  font = "Windi Small Regular 14"
  text = "Starting in %d seconds"
}
+ label {
  left = 0
  top = 100%-60
  width = 100%
  align = "center"
  color = "#9aa6c4"
  font = "Windi Small Regular 14"
  text = "Arrow keys to choose, Enter to start"
}
X
