#!/usr/bin/env bash
# Regenerates GameLink's host icons from the client's app icon. Needs ImageMagick 7 (`magick`).
#
#   gamelink/icons/make-icons.sh [path/to/AppIcon-1024.png]
#
# Without an argument it reads gamelink/icons/gamelink.png (a copy of the client's
# GameLink/Images.xcassets/Gamelink-AppIcon.appiconset/AppIcon-iOS-Default-1024@1x.png, scaled to 512 px; also the
# CPack and AppImage icon). With one, it refreshes that copy first. Writes:
#   gamelink/icons/gamelink.ico    Windows exe and installer icon (16 to 256 px)
#   gamelink/icons/gamelink.svg    Linux application icon, README and docs logo
#   gamelink/icons/gamelink.icns   macOS bundle icon (only where iconutil exists, i.e. on a Mac)
#   src_assets/common/assets/web/public/images/gamelink-tray*.svg  tray icons: idle, playing, pausing, locked
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
images="$root/src_assets/common/assets/web/public/images"
source_icon="$here/gamelink.png"

if [[ $# -ge 1 ]]; then
  magick "$1" -resize 512x512 -strip "$source_icon"
fi

png_base64() {
  magick "$source_icon" -resize "$1x$1" -strip png:- | base64 | tr -d '\n'
}

magick "$source_icon" -define icon:auto-resize=256,128,64,48,40,32,24,20,16 "$here/gamelink.ico"

cat > "$here/gamelink.svg" <<SVG
<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="256" height="256" viewBox="0 0 256 256">
  <image width="256" height="256" xlink:href="data:image/png;base64,$(png_base64 256)"/>
</svg>
SVG

if command -v iconutil > /dev/null; then
  workdir="$(mktemp -d)"
  iconset="$workdir/gamelink.iconset"
  mkdir "$iconset"
  for size in 16 32 128 256; do
    magick "$source_icon" -resize "${size}x${size}" -strip "$iconset/icon_${size}x${size}.png"
    magick "$source_icon" -resize "$((size * 2))x$((size * 2))" -strip "$iconset/icon_${size}x${size}@2x.png"
  done
  iconutil -c icns -o "$here/gamelink.icns" "$iconset"
  rm -rf "$workdir"
fi

# The tray icons embed a 128 px copy of the app icon and draw the state badge as vectors in the lower right,
# large enough to read at 16 px. Qt (the tray's renderer on every platform) supports embedded PNG data.
tray_png="$(png_base64 128)"

write_tray() {
  local file="$1" badge="$2"
  cat > "$images/$file" <<SVG
<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="128" height="128" viewBox="0 0 128 128">
  <image width="128" height="128" xlink:href="data:image/png;base64,$tray_png"/>
$badge</svg>
SVG
}

write_tray gamelink-tray.svg ''
# Playing: green disc with a white play triangle.
write_tray gamelink-tray-playing.svg '  <circle cx="92" cy="92" r="34" fill="#22c55e" stroke="#ffffff" stroke-width="6"/>
  <path d="M80 72 L110 92 L80 112 Z" fill="#ffffff"/>
'
# Pausing: amber disc with two white pause bars.
write_tray gamelink-tray-pausing.svg '  <circle cx="92" cy="92" r="34" fill="#f59e0b" stroke="#ffffff" stroke-width="6"/>
  <rect x="77" y="74" width="10" height="36" rx="2" fill="#ffffff"/>
  <rect x="97" y="74" width="10" height="36" rx="2" fill="#ffffff"/>
'
# Locked (pairing request): red disc with a white padlock.
write_tray gamelink-tray-locked.svg '  <circle cx="92" cy="92" r="34" fill="#ef4444" stroke="#ffffff" stroke-width="6"/>
  <path d="M82 88 V80 a10 10 0 0 1 20 0 V88" fill="none" stroke="#ffffff" stroke-width="6"/>
  <rect x="74" y="86" width="36" height="26" rx="4" fill="#ffffff"/>
'
