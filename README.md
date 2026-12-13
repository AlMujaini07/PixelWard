# PixelWard

An OLED screen saver for Windows and Linux (X11). Pick a black screen, starfield,
bouncing clock, or your own image or GIF, and choose which monitors show it. The saver
is a visual overlay, not a lock screen.

![PixelWard settings](images/settings.png)

## Features

- Savers: black, starfield, bouncing clock, custom image or animated GIF
- Per-monitor selection
- Idle activation with a configurable timeout
- Stays off while audio is playing (Windows: audible output, attributed to the monitor showing the
  playing program; Linux: MPRIS, GNOME idle inhibitors and PulseAudio/PipeWire streams)
- Windows: stays off during fullscreen apps and presentations, while the session is locked, and in
  Remote Desktop sessions; optional independent idle timer for each monitor
- Global hotkey to start or stop the saver (default `Ctrl+Alt+O`)
- Burn-in risk estimate for custom images, with a suggested safer brightness
- Per-style options: brightness for every style; custom images get fill-to-screen, drift and drift
  speed; starfield gets star count and speed; the clock gets 12/24-hour, seconds, date, font, color, size, and a move speed (or stay centered)
- Fade-in time, and edge compensation (extra pixels past the screen edge for panels with pixel shift)
- Tray icon: click to start or stop, right-click for style, settings and updates
- Start with Windows / at login
- Checksum-verified updates from GitHub releases

The burn-in estimate cannot guarantee panel protection, and no setting can.

## Windows

Download `pixelward.exe` from the releases page and run it from a folder you can write to.
The executable is not code signed, so SmartScreen may warn on first run (choose **More info**, then
**Run anyway**). Check the download with `gh attestation verify` (see Releases) before running it.
Settings are stored in `%APPDATA%\PixelWard\settings.ini`. **Check for updates** downloads
the new executable, verifies its SHA-256 checksum, asks before replacing itself, and restarts.
On first run PixelWard adds a Start menu shortcut, so Windows Search finds it by name; the
shortcut follows the executable if you move it. `pixelward.exe --uninstall` removes the shortcut
and the start-with-Windows entry.
Command line: `--tray` (start hidden), `--toggle` (start or stop the saver in the running
instance), `--debug` (log to `%APPDATA%\PixelWard\pixelward.log`).

Idle detection uses `GetLastInputInfo` plus XInput polling, because gamepads do not reset the
system idle timer. The saver also stays off while an app keeps the display awake (video players,
games), which Windows reports through its execution state; both checks can be switched off.

**Independent idle timer for each monitor** (off by default) lets you keep working on one screen while
another goes dark. The mouse counts for the monitor under the cursor; the keyboard, clicks and gamepads
count for the cursor's monitor and the monitor of the focused window. With **Detect audio per monitor**
on, audio only keeps awake the monitors that show the program playing it (matched by executable, so
browser tabs work); audio from a program with no visible window blocks every monitor. An app that keeps
the display awake blocks only the focused monitor, and a fullscreen app blocks its own monitor. Games in
exclusive fullscreen and presentation mode block every monitor.

The saver never starts while the session is locked or disconnected, or inside a Remote Desktop session.
PixelWard checks for updates in the background once a day and shows a tray notification when a newer
version exists; turn this off with **Check for updates automatically**. It only downloads a small
version file from GitHub, and installing still needs your approval.

### Build

Requires Visual Studio 2019 or later with the C++ build tools.

```
build.bat
build\pixelward.exe --selftest build\selftest.txt
```

## Linux (Debian / Ubuntu)

Download the `.deb` from the releases page and run `sudo apt install ./pixelward_1.0.0_amd64.deb`,
then open PixelWard from the applications menu or run `pixelward`. Build it from source with
`bash linux/package.sh` (needs cmake, qtbase5-dev, libx11-dev, libxss-dev and dpkg-dev).
The Linux edition is native C++ with Qt 5 and runs as a single small binary.

Select monitors, adjust the timeout, and click **Preview** to try changes or **Apply** to save.
Leave PixelWard running. On desktops with a system tray, closing Settings hides it there.
**Check for updates** finds the latest release, verifies its SHA-256 checksum, and installs it
with apt after an administrator prompt (needs `pkexec`), then restarts.

**Start PixelWard at login** is optional. On X11, `Ctrl+Alt+O` toggles the saver and can be
changed in Settings. On Wayland, assign `pixelward --toggle` to a shortcut in the desktop
settings. `pixelward --version` prints the version and `pixelward --debug` logs to
`~/.local/state/pixelward/pixelward.log`.

Automatic activation uses the X11 idle timer, or GNOME Mutter's idle monitor on Wayland.
Other Wayland sessions support manual activation only. Independent idle timers for each
monitor are Windows-only.

On other distributions, extract the `.tar.gz` release and run `sudo ./install.sh`
(`sudo ./install.sh uninstall` removes it). It needs Qt 5 (Widgets, DBus, Network, SVG) and libXss; packages are built for x86-64 only.
In-app updates only work with the Debian package.

## Releases

Add a section to [CHANGELOG.md](CHANGELOG.md) and update `src/version.h`, then push a matching stable tag such as `v1.0.1`. The workflow tests the
Linux package, builds the Windows executable, attests build provenance, and creates a draft
release with both builds, the Windows update manifest and SHA-256 checksums. Verify a download
with `gh attestation verify <file> --repo AlMujaini07/pixelward`.

## License

MIT. See [LICENSE](LICENSE).
