# Contributing

Bug reports and pull requests are welcome.

## Build and test

- Windows: `build.bat`, then `build\pixelward.exe --selftest build\selftest.txt`. The report must list no `FAIL`.
  Close a running PixelWard first, because it locks `build\pixelward.exe`.
  Installer: install Inno Setup 6, run `installer\build.ps1`, then `installer\test.ps1`.
- Linux: `bash linux/package.sh` (needs cmake, qtbase5-dev, libx11-dev, libxss-dev, dpkg-dev), then
  `xvfb-run -a dbus-run-session -- build/linux/pixelward-test` after installing the package.

CI runs both on every push and pull request that touches the code.

## Pull requests

- Keep a change to one topic, and add a self-test check for new logic that can be tested without hardware.
- Update `README.md` and add a line to `CHANGELOG.md` for user-visible changes.
- Windows code is a single file, `src/main.cpp`, plain Win32 and GDI+ with no third-party dependencies.
  Keep it that way.
