#!/bin/bash
# Build PixelWard for Linux and package it as a .deb and a tarball. Needs cmake, qtbase5-dev, libx11-dev,
# libxss-dev and dpkg-dev.
set -euo pipefail
cd "$(dirname "$0")/.."
version=$(awk -F'"' '/^#define PIXELWARD_VERSION / {print $2}' src/version.h)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
[[ $(dpkg --print-architecture) == amd64 ]] || { echo "Packages are built for amd64 only" >&2; exit 1; }
mkdir -p build
cmake -S linux -B build/linux -DCMAKE_BUILD_TYPE=Release -DPIXELWARD_VERSION="$version"
cmake --build build/linux --parallel --target pixelward pixelward-test
root=$(mktemp -d)
work=$(mktemp -d)
tar_root=$(mktemp -d)
trap 'rm -rf "$root" "$work" "$tar_root"' EXIT
install -Dm755 build/linux/pixelward "$root/usr/bin/pixelward"
strip --strip-unneeded "$root/usr/bin/pixelward"
[[ $("$root/usr/bin/pixelward" --version) == "PixelWard $version" ]]
install -Dm644 linux/pixelward.desktop "$root/usr/share/applications/pixelward.desktop"
install -Dm644 linux/pixelward.svg "$root/usr/share/icons/hicolor/scalable/apps/pixelward.svg"
install -d "$root/usr/share/man/man1"
gzip -9n -c linux/pixelward.1 > "$root/usr/share/man/man1/pixelward.1.gz"
# Let dpkg work out the exact library packages for this distribution.
mkdir "$work/debian"
printf 'Source: pixelward\n\nPackage: pixelward\nArchitecture: amd64\n' > "$work/debian/control"
deps=$(cd "$work" && dpkg-shlibdeps -O -e"$root/usr/bin/pixelward" 2>/dev/null | sed -n 's/^shlibs:Depends=//p')
[[ -n $deps ]]
mkdir -p "$root/DEBIAN"
cat > "$root/DEBIAN/control" <<CONTROL
Package: pixelward
Version: $version
Section: x11
Priority: optional
Architecture: amd64
Maintainer: PixelWard <AlMujaini07@users.noreply.github.com>
Depends: $deps, libqt5svg5
Recommends: pkexec | policykit-1
Description: Multi-monitor OLED screen saver for Linux
 Select a black screen, starfield, moving clock, image or GIF.
 Updates install from verified GitHub releases.
CONTROL
stage="$tar_root/pixelward-$version"
mkdir "$stage"
cp "$root/usr/bin/pixelward" "$root/usr/share/applications/pixelward.desktop" \
   "$root/usr/share/icons/hicolor/scalable/apps/pixelward.svg" "$root/usr/share/man/man1/pixelward.1.gz" \
   linux/install.sh "$stage/"
tar -C "$tar_root" --owner=0 --group=0 -czf "build/pixelward-${version}-linux.tar.gz" "pixelward-$version"
dpkg-deb --root-owner-group -Zxz --build "$root" "build/pixelward_${version}_amd64.deb"
