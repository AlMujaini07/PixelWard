# Changelog

## 1.0.0

First release for Windows and Linux (X11).

### Both platforms
- Savers: black, starfield, bouncing clock, custom image or animated GIF.
- Per-style options, fade-in, and edge compensation for panels with pixel shift.
- Burn-in risk estimate for custom images with a suggested safer brightness.
- Per-monitor selection, global toggle hotkey (default `Ctrl+Alt+O`), tray control.
- Checksum-verified updates from GitHub releases.

### Windows
- Idle detection from `GetLastInputInfo` and XInput gamepads.
- Stays off during audible audio and while an app keeps the display awake.
- Start with Windows, Start menu shortcut, `--tray`, `--toggle`, `--debug`, `--uninstall`.
- Optional independent idle timer for each monitor, with input attributed to the monitor in use.
- Per-monitor audio detection that maps audible sessions to the monitors showing the program.
- Fullscreen rule, and no saver while the session is locked, disconnected or remote.
- Daily background update check with a tray notification (can be turned off).
- Built-in `--selftest`, run in CI, covering hotkeys, config, updates and burn-in scoring.
- Update version and manifest parsing is strict and rejects malformed or path-like versions.

### Windows installer, accessibility
- `pixelward-setup.exe` (Inno Setup): per-user install, Start menu entry, optional start at sign-in, uninstall entry, CI-tested silent install and uninstall.
- Version, publisher and copyright in the file properties and in Settings.
- Screen reader roles, states and names on every control; high contrast colors; Esc closes Settings.

### Linux
- Native C++ with Qt 5; Debian package and generic `.tar.gz` with `install.sh`.
- Media awareness through MPRIS, GNOME idle inhibitors and PulseAudio/PipeWire.
- Idle detection on X11 and GNOME Mutter; `pixelward --toggle` elsewhere on Wayland.
- Same per-style options as Windows (starfield count and speed, clock format, font, color, size, date, drift speed, fill, fade-in, edge compensation).
- On X11: independent idle timer per monitor, per-monitor audio attribution, fullscreen rule.
- No saver while the screen is locked or in a remote session; daily quiet update check with a tray message.
- Accessible names on all settings controls, checked in the test suite.
