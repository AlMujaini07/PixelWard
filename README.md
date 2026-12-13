# PixelWard

A screen saver for OLED screens on Windows and Linux. When you stop using your computer, it
turns your screen black (or shows a starfield, a clock, or your own picture) so the same pixels
don't stay lit and burn in.

![PixelWard settings](images/settings.png)

## Install

**Windows:** download `pixelward-setup.exe` from the [latest release](../../releases/latest) and run it.
No administrator rights needed. Windows may show a SmartScreen warning because the app isn't code
signed yet: click **More info**, then **Run anyway**.

**Linux (Debian, Ubuntu):** download the `.deb` and run `sudo apt install ./pixelward_*.deb`.
Other distributions: extract the `.tar.gz` and run `sudo ./install.sh` (needs Qt 5 and libXss).

Then open PixelWard from the Start menu or applications menu, pick a saver and a timeout, and
click **Apply**. Leave it running; it lives in the tray.

## What it does

- **Four savers:** black, starfield, clock, or your own image or GIF
- **Starts when you're idle,** after the time you choose, on the monitors you choose
- **Stays off** while sound or video plays, during fullscreen apps and games, while the screen is
  locked, and in remote sessions
- **Per-monitor mode:** work on one screen while another goes dark
- **Hotkey** to start or stop it yourself (default `Ctrl+Alt+O`)
- **Burn-in warning** for custom images, with a safer brightness suggestion
- **Updates itself** after you approve, with checksum verification
- Works with keyboard and screen readers

No setting can fully guarantee protection from burn-in, so also keep your brightness reasonable.

## Good to know

- Settings are in `%APPDATA%\PixelWard` (Windows) or `~/.config` (Linux).
- Start it with Windows or at login from Settings.
- Command line: `pixelward --toggle` starts or stops the saver, `--tray` starts hidden,
  `--debug` writes a log.
- Linux: automatic start needs X11 or GNOME. On other Wayland desktops, assign `pixelward --toggle`
  to a keyboard shortcut. Per-monitor mode, per-monitor audio and the fullscreen rule need X11.
- Updates inside the app work for the Windows build and the Debian package, not the tarball.
- Uninstall from **Apps & features** on Windows, or `sudo apt remove pixelward` on Linux.

## For developers

Build, test and release steps are in [CONTRIBUTING.md](CONTRIBUTING.md). Changes are listed in
[CHANGELOG.md](CHANGELOG.md). Report security problems as described in [SECURITY.md](SECURITY.md).

## License

MIT. See [LICENSE](LICENSE).
