#!/bin/bash
# Install PixelWard from the release tarball on any distribution. Usage: sudo ./install.sh [uninstall]
set -euo pipefail
cd "$(dirname "$0")"
prefix=${PREFIX:-/usr}
if [[ ${1:-} == uninstall ]]; then
    rm -f "$prefix/bin/pixelward" "$prefix/share/applications/pixelward.desktop" \
          "$prefix/share/icons/hicolor/scalable/apps/pixelward.svg" "$prefix/share/man/man1/pixelward.1.gz"
    echo "PixelWard removed."
    exit 0
fi
install -Dm755 pixelward "$prefix/bin/pixelward"
install -Dm644 pixelward.desktop "$prefix/share/applications/pixelward.desktop"
install -Dm644 pixelward.svg "$prefix/share/icons/hicolor/scalable/apps/pixelward.svg"
install -Dm644 pixelward.1.gz "$prefix/share/man/man1/pixelward.1.gz"
echo "PixelWard installed. Requires Qt 5 (Widgets, DBus, Network, SVG) and libXss."
echo "Update by downloading a newer tarball; in-app updates are for the Debian package only."
