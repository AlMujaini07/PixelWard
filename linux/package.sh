#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
version=$(awk -F'"' '/^#define PIXELWARD_VERSION / {print $2}' src/version.h)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
mkdir -p build
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
install -Dm755 linux/pixelward.py "$root/usr/bin/pixelward"
sed -i "s/^VERSION = \"dev\"/VERSION = \"$version\"/" "$root/usr/bin/pixelward"
grep -q "^VERSION = \"$version\"" "$root/usr/bin/pixelward"
install -Dm644 linux/pixelward.desktop "$root/usr/share/applications/pixelward.desktop"
install -Dm644 linux/pixelward.svg "$root/usr/share/icons/hicolor/scalable/apps/pixelward.svg"
install -d "$root/usr/share/man/man1"
gzip -9n -c linux/pixelward.1 > "$root/usr/share/man/man1/pixelward.1.gz"
mkdir -p "$root/DEBIAN"
cat > "$root/DEBIAN/control" <<EOF
Package: pixelward
Version: $version
Section: x11
Priority: optional
Architecture: all
Maintainer: PixelWard <AlMujaini07@users.noreply.github.com>
Depends: python3 (>= 3.8), python3-pyqt5, python3-xlib, libx11-6, libxss1
Recommends: pkexec | policykit-1
Description: Multi-monitor OLED screen saver for Linux
 Select a black screen, starfield, bouncing clock, image or GIF.
 Updates install from verified GitHub releases.
EOF
tar_root=$(mktemp -d)
trap 'rm -rf "$root" "$tar_root"' EXIT
stage="$tar_root/pixelward-$version"
mkdir "$stage"
cp "$root/usr/bin/pixelward" "$root/usr/share/applications/pixelward.desktop" \
   "$root/usr/share/icons/hicolor/scalable/apps/pixelward.svg" "$root/usr/share/man/man1/pixelward.1.gz" \
   linux/install.sh "$stage/"
tar -C "$tar_root" --owner=0 --group=0 -czf "build/pixelward-${version}-linux.tar.gz" "pixelward-$version"
dpkg-deb --root-owner-group -Zxz --build "$root" "build/pixelward_${version}_all.deb"
