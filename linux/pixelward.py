#!/usr/bin/python3
"""PixelWard for Linux desktops. The saver is a visual overlay, not a lock."""
import ctypes as C
import hashlib
import logging
import logging.handlers
import os
import random
import re
import shutil
import sys
import tempfile
import time
from pathlib import Path

VERSION = "dev"  # Replaced with the release version by linux/package.sh.
if "--version" in sys.argv:
    print(f"PixelWard {VERSION}")
    sys.exit(0)

from PyQt5 import QtCore as Core, QtGui as Gui, QtWidgets as W, QtDBus as Bus, QtNetwork as Net
from PyQt5.QtCore import Qt

log = logging.getLogger("pixelward")


def setup_log():
    """Write a rotating debug log when started with --debug or PIXELWARD_DEBUG=1."""
    if "--debug" not in sys.argv and os.environ.get("PIXELWARD_DEBUG") != "1":
        return None
    folder = Path(os.environ.get("XDG_STATE_HOME") or Path.home() / ".local/state") / "pixelward"
    folder.mkdir(parents=True, exist_ok=True)
    handler = logging.handlers.RotatingFileHandler(folder / "pixelward.log", maxBytes=512 * 1024,
                                                   backupCount=2, encoding="utf-8")
    handler.setFormatter(logging.Formatter("%(asctime)s %(message)s"))
    log.addHandler(handler)
    log.setLevel(logging.INFO)
    log.info("PixelWard %s started", VERSION)
    return folder / "pixelward.log"

RELEASES = "https://github.com/AlMujaini07/pixelward/releases"
STYLES = ["Black", "Starfield", "Clock", "Custom"]
SERVICE = "io.github.AlMujaini07.PixelWard"
AUTOSTART = Path(Core.QStandardPaths.writableLocation(Core.QStandardPaths.ConfigLocation)) / "autostart/pixelward.desktop"


def query(service, path, interface, method, *args):
    msg = Bus.QDBusMessage.createMethodCall(service, path, interface, method)
    msg.setArguments(list(args))
    msg.setAutoStartService(False)
    reply = Bus.QDBusConnection.sessionBus().call(msg, Bus.QDBus.Block, 200)
    if reply.type() == Bus.QDBusMessage.ReplyMessage and reply.arguments():
        return reply.arguments()[0]


def mpris_playing():
    names = query("org.freedesktop.DBus", "/org/freedesktop/DBus",
                  "org.freedesktop.DBus", "ListNames") or []
    for name in names:
        if name.startswith("org.mpris.MediaPlayer2."):
            state = query(name, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties",
                          "Get", "org.mpris.MediaPlayer2.Player", "PlaybackStatus")
            if state == "Playing":
                return True
    return False


def inhibited():
    """True while an application holds a GNOME session idle inhibitor (video players, browsers, games)."""
    return query("org.gnome.SessionManager", "/org/gnome/SessionManager",
                 "org.gnome.SessionManager", "IsInhibited", 8) is True


def parse_streams(text):
    """True if `pactl list sink-inputs` shows a stream that is neither corked nor muted."""
    for block in text.split("Sink Input #")[1:]:
        fields = dict(line.strip().split(": ", 1) for line in block.splitlines() if ": " in line)
        if fields.get("Corked") == "no" and fields.get("Mute") == "no":
            return True
    return False


def audio_playing():
    """Detect audible PulseAudio/PipeWire playback; absent tools mean no signal."""
    process = Core.QProcess()
    environment = Core.QProcessEnvironment.systemEnvironment()
    environment.insert("LC_ALL", "C")
    process.setProcessEnvironment(environment)
    process.start("pactl", ["list", "sink-inputs"])
    if not process.waitForFinished(400) or process.exitCode() != 0:
        process.kill()
        return False
    return parse_streams(bytes(process.readAllStandardOutput()).decode("utf-8", "replace"))


def playing():
    found = mpris_playing() or inhibited() or audio_playing()
    log.info("media check: %s", found)
    return found


class MutterIdle:
    def seconds(self):
        value = query("org.gnome.Mutter.IdleMonitor", "/org/gnome/Mutter/IdleMonitor/Core",
                      "org.gnome.Mutter.IdleMonitor", "GetIdletime")
        if isinstance(value, int):
            return value / 1000


class Shortcut:
    """Grab only the chosen chord, with or without Caps Lock and Num Lock."""
    def __init__(self, toggle):
        from Xlib import display
        self.display = display.Display()
        self.root = self.display.screen().root
        self.toggle = toggle
        self.binding = None
        self.events = Core.QSocketNotifier(self.display.fileno(), Core.QSocketNotifier.Read)
        self.events.activated.connect(self.read)

    def bind(self, text):
        from Xlib import X, XK
        binding = None
        if text:
            parts = text.split("+")
            masks = {"Ctrl": X.ControlMask, "Alt": X.Mod1Mask, "Shift": X.ShiftMask, "Meta": X.Mod4Mask}
            keys = list("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") + [f"F{i}" for i in range(1, 25)]
            if len(parts) < 2 or parts[-1] not in keys or any(p not in masks for p in parts[:-1]):
                return False
            code = self.display.keysym_to_keycode(XK.string_to_keysym(parts[-1]))
            if not code:
                return False
            binding = code, sum(masks[p] for p in set(parts[:-1]))
        if binding == self.binding:
            return True
        locks = (0, X.LockMask, X.Mod2Mask, X.LockMask | X.Mod2Mask)
        if binding:
            errors = []
            for lock in locks:
                self.root.grab_key(code, binding[1] | lock, False, X.GrabModeAsync, X.GrabModeAsync,
                                   onerror=lambda err, req: errors.append(err) or True)
            self.display.sync()
            if errors:
                for lock in locks:
                    self.root.ungrab_key(code, binding[1] | lock)
                self.display.flush()
                return False
        if self.binding:
            for lock in locks:
                self.root.ungrab_key(self.binding[0], self.binding[1] | lock)
        self.binding = binding
        self.display.flush()
        return True

    def read(self):
        from Xlib import X
        while self.display.pending_events():
            event = self.display.next_event()
            if event.type == X.KeyPress:
                self.toggle()

    def close(self):
        self.events.setEnabled(False)
        self.display.close()


def parse_sums(text):
    """Return (version, sha256, filename) of the Debian package listed in SHA256SUMS."""
    for line in text.splitlines():
        found = re.fullmatch(r"([0-9a-fA-F]{64})  (pixelward_(\d{1,5}\.\d{1,5}\.\d{1,5})_all\.deb)", line.strip())
        if found:
            return found.group(3), found.group(1).lower(), found.group(2)


def version_key(text):
    try:
        return tuple(int(part) for part in text.split("."))
    except ValueError:
        return (0,)


class Download(Core.QObject):
    """Owns one reply. Bound-method connections avoid callbacks that outlive the reply."""
    def __init__(self, parent, reply, limit, done):
        super().__init__(parent)
        self.reply, self.limit, self.done = reply, limit, done
        reply.downloadProgress.connect(self.progress)
        reply.finished.connect(self.finished)

    def progress(self, got, total):
        if got > self.limit:
            self.reply.abort()

    def finished(self):
        status = self.reply.attribute(Net.QNetworkRequest.HttpStatusCodeAttribute)
        ok = self.reply.error() == Net.QNetworkReply.NoError and status == 200
        data = bytes(self.reply.readAll()) if ok else None
        self.reply.deleteLater()
        self.deleteLater()
        self.done(data, status == 404)


class Updater(Core.QObject):
    """Checks GitHub releases, verifies the package checksum, then installs it with apt."""
    LIMIT = 64 * 1024 * 1024

    def __init__(self, parent):
        super().__init__(parent)
        self.net = Net.QNetworkAccessManager(self)
        self.busy = False

    def notify(self, text):
        W.QMessageBox.information(self.parent(), "PixelWard", text)

    def ask(self, text):
        return W.QMessageBox.question(self.parent(), "PixelWard", text) == W.QMessageBox.Yes

    def get(self, url, limit, done):
        request = Net.QNetworkRequest(Core.QUrl(url))
        request.setAttribute(Net.QNetworkRequest.RedirectPolicyAttribute, Net.QNetworkRequest.NoLessSafeRedirectPolicy)
        if hasattr(request, "setTransferTimeout"):
            request.setTransferTimeout(20000)
        Download(self, self.net.get(request), limit, done)

    def check(self):
        if self.busy:
            return
        if not Path("/var/lib/dpkg/info/pixelward.list").exists():
            if self.ask("PixelWard was not installed from the Debian package, so it cannot update itself.\nOpen the releases page?"):
                Gui.QDesktopServices.openUrl(Core.QUrl(RELEASES))
            return
        self.busy = True
        base = os.environ.get("PIXELWARD_RELEASES", RELEASES)
        self.get(f"{base}/latest/download/SHA256SUMS", 65536, self.listed)

    def done(self, text=None):
        self.busy = False
        if text:
            log.info("update: %s", text.splitlines()[0])
            self.notify(text)

    def listed(self, data, missing):
        if data is None:
            return self.done("No published release was found." if missing else
                             "Could not check for updates. Check your connection and try again.")
        entry = parse_sums(data.decode("utf-8", "replace"))
        if not entry:
            return self.done("The release does not contain a Linux package.")
        version, digest, name = entry
        if version_key(version) <= version_key(VERSION):
            return self.done(f"PixelWard {VERSION} is up to date.")
        unsaved = self.parent().values() != self.parent().saved
        if not self.ask(f"PixelWard {version} is available. Download and install it?\n"
                        "Administrator permission is required and PixelWard will restart." +
                        ("\nUnsaved settings will be lost." if unsaved else "")):
            return self.done()
        base = os.environ.get("PIXELWARD_RELEASES", RELEASES)
        self.get(f"{base}/download/v{version}/{name}", self.LIMIT,
                 lambda package, _: self.downloaded(package, digest, name))

    def downloaded(self, package, digest, name):
        if package is None:
            return self.done("The update could not be downloaded.")
        if hashlib.sha256(package).hexdigest() != digest:
            return self.done("The downloaded update failed checksum verification and was discarded.")
        folder = Path(tempfile.mkdtemp(prefix="pixelward-"))
        folder.chmod(0o755)
        path = folder / name
        path.write_bytes(package)
        path.chmod(0o644)
        self.install(path, folder)

    def install(self, path, folder):
        process = Core.QProcess(self)
        process.setProcessChannelMode(Core.QProcess.MergedChannels)

        def finished(code, status):
            output = bytes(process.readAll()).decode("utf-8", "replace").strip()[-600:]
            shutil.rmtree(folder, ignore_errors=True)
            if code == 0 and status == Core.QProcess.NormalExit:
                self.done()
                Core.QProcess.startDetached("/bin/sh", ["-c", "sleep 2; exec pixelward --background"])
                W.QApplication.quit()
            else:
                self.done("The update was not installed." + (f"\n\n{output}" if output else ""))
        process.finished.connect(finished)
        process.errorOccurred.connect(lambda _: finished(-1, Core.QProcess.CrashExit)
                                      if process.state() == Core.QProcess.NotRunning else None)
        process.start("pkexec", ["apt-get", "install", "-y", str(path)])


def estimate(path, brightness, drift, sizes):
    """Sample up to 16 frames, compositing alpha against black before measuring."""
    reader = Gui.QImageReader(path)
    if not reader.canRead():
        return None
    count = max(1, reader.imageCount())
    samples = min(count, 16)
    indices = {i * count // samples for i in range(samples)}
    frames = []
    for index in range(max(indices) + 1):
        frame = reader.read()
        if frame.isNull():
            return None
        if index in indices:
            small = frame.scaled(96, 96, Qt.IgnoreAspectRatio, Qt.SmoothTransformation)
            small = small.convertToFormat(Gui.QImage.Format_RGBA8888_Premultiplied)
            data = small.constBits().asstring(small.sizeInBytes())
            frames.append([(.2126*r + .7152*g + .0722*b) / 255
                           for r, g, b in zip(data[::4], data[1::4], data[2::4])])
    # Report the highest coverage among the selected monitors, including letterboxing.
    ratio = frame.width() / frame.height()
    coverage = max((min(ratio / r, r / ratio) for r in sizes), default=1)
    if drift:
        coverage *= .9 ** 2
    factor = coverage / len(frames[0])
    minimum = list(map(min, zip(*frames)))
    static = sum(minimum) * factor
    average = sum(map(sum, frames)) * factor / len(frames)

    def score(level):
        scale = level / 100
        white = sum(x * scale > .8 for x in minimum) * factor
        value = (1.5 * static * scale + 2 * white) * (.6 if drift else 1) + .5 * average * scale
        return min(100, int(100 * value + .5))

    result = score(brightness)
    level = "Low" if result < 25 else "Moderate" if result < 50 else "High"
    text = f"Estimated burn-in risk: {level} ({result}/100)"
    if result >= 25:
        suggested = next((b for b in range(brightness - 5, 0, -5) if score(b) < 25), 1)
        text += f"\nTry {suggested}% brightness" + ("." if drift else " or enable drift.")
    return text


class Idle:
    class Info(C.Structure):
        _fields_ = [("window", C.c_ulong), ("state", C.c_int), ("kind", C.c_int),
                    ("until", C.c_ulong), ("idle", C.c_ulong), ("mask", C.c_ulong)]

    def __init__(self):
        self.x11 = C.CDLL("libX11.so.6")
        self.xss = C.CDLL("libXss.so.1")
        self.x11.XOpenDisplay.restype = C.c_void_p
        self.display = C.c_void_p(self.x11.XOpenDisplay(None))
        if not self.display:
            raise OSError("Cannot open display")
        self.x11.XDefaultRootWindow.restype = C.c_ulong
        self.root = C.c_ulong(self.x11.XDefaultRootWindow(self.display))
        self.info = self.Info()
        if self.seconds() is None:
            self.close()
            raise OSError("XScreenSaver extension unavailable")

    def seconds(self):
        if self.xss.XScreenSaverQueryInfo(self.display, self.root, C.byref(self.info)):
            return self.info.idle / 1000

    def close(self):
        self.x11.XCloseDisplay(self.display)


class Overlay(W.QWidget):
    def __init__(self, screen, settings, stop):
        super().__init__(None, Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.Tool)
        self.setAttribute(Qt.WA_OpaquePaintEvent)
        self.setCursor(Qt.BlankCursor)
        self.setGeometry(screen.geometry())
        self.winId()
        self.windowHandle().setScreen(screen)
        self.stop = stop
        self.style_name, self.brightness, self.drift = settings
        self.image = Gui.QPixmap()
        self.stars = [(random.random(), random.random(), random.uniform(.015, .09))
                      for _ in range(180)]
        self.start = time.monotonic()
        self.timer = Core.QTimer(self)
        self.timer.timeout.connect(self.update)
        if self.style_name != "Black" and (self.style_name != "Custom" or self.drift):
            self.timer.start(40 if self.style_name == "Starfield" else 100)

    def frame(self, pixmap):
        if not pixmap.isNull():
            self.image = pixmap.scaled(self.size() * (.90 if self.drift else 1.0),
                                       Qt.KeepAspectRatio, Qt.SmoothTransformation)
            self.update()

    def keyPressEvent(self, event):
        # A modifier can be the first key of the global toggle chord.
        if event.type() == Core.QEvent.KeyPress and event.key() in (
                Qt.Key_Control, Qt.Key_Alt, Qt.Key_Shift, Qt.Key_Meta):
            return
        self.stop()

    mousePressEvent = wheelEvent = keyPressEvent

    def paintEvent(self, event):
        p = Gui.QPainter(self)
        p.fillRect(self.rect(), Qt.black)
        t = time.monotonic() - self.start
        w, h = self.width(), self.height()

        def bounce(room, speed):
            return int(room * abs((t * speed + .5) % 2 - 1))

        if self.style_name == "Starfield":
            p.setPen(Qt.NoPen)
            for x, y, speed in self.stars:
                size = 2 if speed > .06 else 1
                p.fillRect(int(w*x), int(h*((y + speed*t) % 1)), size, size,
                           Gui.QColor(75, 90, 110))
        elif self.style_name == "Clock":
            font = Gui.QFont("Sans")
            font.setPixelSize(max(12, min(w, h) // 12))
            p.setFont(font)
            p.setPen(Gui.QColor(90, 96, 108))
            text = time.strftime("%H:%M:%S")
            metrics = p.fontMetrics()
            p.drawText(bounce(w - metrics.horizontalAdvance(text), .04),
                       bounce(h - metrics.height(), .06) + metrics.ascent(), text)
        elif self.style_name == "Custom":
            p.setOpacity(self.brightness / 100)
            dx, dy = w - self.image.width(), h - self.image.height()
            p.drawPixmap(bounce(dx, .014) if self.drift else dx // 2,
                         bounce(dy, .019) if self.drift else dy // 2, self.image)


class Analysis(Core.QThread):
    def __init__(self, inputs, parent):
        super().__init__(parent)
        self.inputs = inputs
        self.result = None

    def run(self):
        self.result = estimate(*self.inputs)


class Commands(Core.QObject):
    Core.Q_CLASSINFO("D-Bus Interface", SERVICE)

    @Core.pyqtSlot()
    def toggle(self):
        self.parent().toggle()

    @Core.pyqtSlot()
    def restore(self):
        self.parent().restore()


class Settings(W.QWidget):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("PixelWard Settings")
        self.setMinimumWidth(470)
        self.store = Core.QSettings("PixelWard", "PixelWard")
        self.overlays = []
        self.movie = None
        self.next_media_check = 0
        self.media_active = False
        self.idle = None
        self.shortcut = None
        self.analysis = None
        self.pending = None
        self.debounce = Core.QTimer(self)
        self.debounce.setSingleShot(True)
        self.debounce.timeout.connect(self.analyze)
        if W.QApplication.platformName() == "xcb" and os.getenv("XDG_SESSION_TYPE") != "wayland":
            self.shortcut = Shortcut(self.toggle)
            try:
                self.idle = Idle()
            except OSError:
                pass
        else:
            monitor = MutterIdle()
            if monitor.seconds() is not None:
                self.idle = monitor
        form = W.QFormLayout(self)
        form.setContentsMargins(22, 22, 22, 22)
        form.setSpacing(12)
        self.timeout = W.QSpinBox()
        self.timeout.setRange(5, 86400)
        self.timeout.setSuffix(" seconds")
        self.timeout.setValue(self.store.value("timeout", 300, int))
        self.timeout.setEnabled(bool(self.idle))
        form.addRow("Idle timeout", self.timeout)
        if not self.idle:
            form.addRow(W.QLabel("Desktop idle time unavailable. Use Preview or a shortcut."))
        self.media = W.QCheckBox("Prevent idle activation during media playback")
        self.media.setChecked(self.store.value("media", True, bool))
        self.media.setEnabled(bool(self.idle))
        form.addRow(self.media)
        self.startup = W.QCheckBox("Start PixelWard at login")
        self.startup.setChecked(AUTOSTART.exists())
        form.addRow(self.startup)
        self.updates = Updater(self)
        self.hotkey = W.QKeySequenceEdit(Gui.QKeySequence(self.store.value("hotkey", "Ctrl+Alt+O")))
        if self.shortcut:
            row = W.QHBoxLayout()
            row.addWidget(self.hotkey)
            clear = W.QPushButton("Clear")
            clear.clicked.connect(self.hotkey.clear)
            row.addWidget(clear)
            form.addRow("Toggle hotkey", row)
            self.hint = W.QLabel()
            form.addRow(self.hint)
            if not self.shortcut.bind(self.hotkey.keySequence().toString()):
                self.hint.setText("Hotkey unavailable. Choose another shortcut.")
            else:
                self.hint.hide()
        else:
            label = W.QLabel("Assign pixelward --toggle in desktop shortcut settings.")
            label.setTextInteractionFlags(Qt.TextSelectableByMouse)
            form.addRow(label)
        self.style_box = W.QComboBox()
        self.style_box.addItems(STYLES)
        self.style_box.setCurrentText(self.store.value("style", "Black"))
        form.addRow("Screen saver", self.style_box)
        row = W.QHBoxLayout()
        self.path = W.QLineEdit(self.store.value("path", ""))
        self.browse = W.QPushButton("Browse…")
        self.browse.clicked.connect(self.choose)
        row.addWidget(self.path)
        row.addWidget(self.browse)
        form.addRow("Image / GIF", row)
        self.light = W.QSpinBox()
        self.light.setRange(1, 100)
        self.light.setSuffix("%")
        self.light.setValue(self.store.value("brightness", 50, int))
        form.addRow("Brightness", self.light)
        self.drift = W.QCheckBox("Slowly drift the image")
        self.drift.setChecked(self.store.value("drift", True, bool))
        form.addRow(self.drift)
        self.risk = W.QLabel()
        self.risk.setWordWrap(True)
        form.addRow(self.risk)
        self.monitors = W.QVBoxLayout()
        form.addRow("Monitors", self.monitors)
        self.boxes = {}
        buttons = W.QHBoxLayout()
        form.addRow(buttons)
        for label, action in [("Check for updates", self.updates.check),
                              ("Preview", lambda: self.launch(self.values(), True)),
                              ("Apply", self.save), ("Quit", W.QApplication.quit)]:
            b = W.QPushButton(label)
            buttons.addWidget(b)
            b.clicked.connect(action)
            if label == "Apply":
                self.apply_button = b
            elif label == "Preview":
                self.preview = b
        self.tray = W.QSystemTrayIcon(self.windowIcon(), self)
        self.tray.setToolTip(f"PixelWard {VERSION}")
        menu = W.QMenu(self)
        self.toggle_action = menu.addAction("Start screen saver", self.toggle)
        styles = menu.addMenu("Screen saver style")
        group = W.QActionGroup(styles)
        self.style_actions = {}
        for name in STYLES:
            action = styles.addAction("Custom image / GIF" if name == "Custom" else name)
            action.setCheckable(True)
            action.setActionGroup(group)
            action.triggered.connect(lambda _, n=name: self.pick_style(n))
            self.style_actions[name] = action
        menu.addAction("Settings", self.restore)
        menu.addSeparator()
        menu.addAction("Quit", W.QApplication.quit)
        self.tray.setContextMenu(menu)
        self.tray.activated.connect(lambda reason: self.toggle() if reason == self.tray.Trigger else None)
        self.icons = self.tray_icons(self.windowIcon())
        self.tray.setIcon(self.icons[False])
        if self.tray.isSystemTrayAvailable():
            self.tray.show()
            form.addRow(W.QLabel("Close to keep running in the system tray."))
        self.saved = self.values()
        self.screens()
        for signal in (self.timeout.valueChanged, self.media.toggled, self.startup.toggled,
                       self.hotkey.keySequenceChanged, self.style_box.currentIndexChanged,
                       self.path.textChanged, self.light.valueChanged, self.drift.toggled):
            signal.connect(self.changed)
        app = W.QApplication.instance()
        app.screenAdded.connect(self.screens)
        app.screenRemoved.connect(self.screens)
        if isinstance(self.idle, Idle):
            app.aboutToQuit.connect(self.idle.close)
        if self.shortcut:
            app.aboutToQuit.connect(self.shortcut.close)
        app.aboutToQuit.connect(self.finish_analysis)
        Bus.QDBusConnection.systemBus().connect("org.freedesktop.login1", "/org/freedesktop/login1",
                                                "org.freedesktop.login1.Manager", "PrepareForSleep",
                                                self.sleeping)
        self.poll = Core.QTimer(self)
        self.poll.timeout.connect(self.tick)
        self.poll.start(500)

    @Core.pyqtSlot(bool)
    def sleeping(self, starting):
        """Drop the overlay around suspend so wake-up never shows a stale or stuck saver."""
        log.info("system %s", "suspending" if starting else "resumed")
        self.stop()
        self.next_media_check = 0

    @staticmethod
    def tray_icons(base):
        """Plain icon while idle and the same icon with a green badge while the saver runs."""
        idle = base.pixmap(64, 64)
        if idle.isNull():   # no icon theme available, e.g. a minimal or headless session
            idle = Gui.QPixmap(64, 64)
            idle.fill(Qt.black)
        active = Gui.QPixmap(idle)
        painter = Gui.QPainter(active)
        painter.setRenderHint(Gui.QPainter.Antialiasing)
        painter.setPen(Gui.QPen(Qt.black, 3))
        painter.setBrush(Gui.QColor(60, 200, 110))
        painter.drawEllipse(36, 36, 24, 24)
        painter.end()
        return {False: Gui.QIcon(idle), True: Gui.QIcon(active)}

    def pick_style(self, name):
        """Change only the saver style, leaving other unsaved edits pending."""
        if name == "Custom" and not Gui.QImageReader(self.saved["path"]).canRead():
            W.QMessageBox.warning(self, "PixelWard", "Choose and apply a readable image or GIF in Settings first.")
        else:
            self.store.setValue("style", name)
            self.store.sync()
            if self.store.status() == Core.QSettings.NoError:
                self.saved["style"] = name
                self.style_box.setCurrentText(name)
        self.changed()

    def indicate(self):
        active = bool(self.overlays)
        self.tray.setIcon(self.icons[active])
        self.toggle_action.setText("Stop screen saver" if active else "Start screen saver")

    @Core.pyqtSlot()
    def toggle(self):
        if self.overlays:
            self.stop()
        else:
            self.launch(self.saved, True)

    @Core.pyqtSlot()
    def restore(self):
        self.stop()
        self.showNormal()
        self.raise_()
        self.activateWindow()

    def closeEvent(self, event):
        if self.tray.isVisible() and self.tray.isSystemTrayAvailable():
            event.ignore()
            self.hide()
        else:
            W.QApplication.quit()

    def screens(self):
        self.stop()
        old = self.values()["screens"]
        for box in self.boxes.values():
            self.monitors.removeWidget(box)
            box.deleteLater()
        self.boxes.clear()
        for screen in W.QApplication.screens():
            name = screen.name()
            size = screen.size()
            box = W.QCheckBox(f"{name}  ·  {size.width()} × {size.height()}")
            enabled = self.store.value("screens/" + name, True, bool)
            self.saved["screens"].setdefault(name, enabled)
            box.setChecked(old.get(name, self.saved["screens"][name]))
            self.boxes[name] = box
            self.monitors.addWidget(box)
            box.toggled.connect(self.changed)
        self.saved["screens"] = {n: self.saved["screens"][n] for n in self.boxes}
        self.changed()

    def values(self):
        return dict(timeout=self.timeout.value(), style=self.style_box.currentText(),
                    media=self.media.isChecked(), startup=self.startup.isChecked(),
                    hotkey=self.hotkey.keySequence().toString(),
                    path=self.path.text(), brightness=self.light.value(), drift=self.drift.isChecked(),
                    screens={n: b.isChecked() for n, b in self.boxes.items()})

    def changed(self):
        v = self.values()
        for w in (self.path, self.browse, self.light, self.drift):
            w.setEnabled(v["style"] == "Custom")
        self.apply_button.setEnabled(v != self.saved)
        self.style_actions[self.saved["style"]].setChecked(True)
        self.preview.setEnabled(any(v["screens"].values()))
        self.risk.setVisible(v["style"] == "Custom")
        ratios = tuple(screen.size().width() / max(1, screen.size().height())
                       for screen in W.QApplication.screens() if v["screens"].get(screen.name()))
        inputs = (v["path"], v["brightness"], v["drift"], ratios) if v["style"] == "Custom" else None
        if self.pending != inputs:
            self.pending = inputs
            self.risk.setText("Checking image…")
            self.debounce.start(250)

    def analyze(self):
        if not self.pending or self.analysis:
            return
        self.analysis = Analysis(self.pending, self)
        self.analysis.finished.connect(self.show_analysis)
        self.analysis.start()

    def show_analysis(self):
        job, self.analysis = self.analysis, None
        if self.pending == job.inputs:
            self.risk.setText(job.result or "Choose a readable image or GIF to estimate risk.")
        else:
            self.debounce.start(100)
        job.deleteLater()

    def finish_analysis(self):
        if self.analysis:
            self.analysis.wait()

    def choose(self):
        path, _ = W.QFileDialog.getOpenFileName(self, "Choose image", "", "Images (*.png *.jpg *.jpeg *.gif *.bmp)")
        if path:
            self.path.setText(path)

    def save(self):
        v = self.values()
        if v["style"] == "Custom" and not Gui.QImageReader(v["path"]).canRead():
            W.QMessageBox.warning(self, "PixelWard", "Select a readable image or GIF.")
            return
        if self.shortcut and not self.shortcut.bind(v["hotkey"]):
            W.QMessageBox.warning(self, "PixelWard", "Shortcut unavailable. Use a modifier and one letter, number or function key.")
            return
        try:
            if v["startup"] != self.saved["startup"]:
                if v["startup"]:
                    AUTOSTART.parent.mkdir(parents=True, exist_ok=True)
                    AUTOSTART.write_text("[Desktop Entry]\nType=Application\nName=PixelWard\nExec=/usr/bin/pixelward --background\n")
                else:
                    AUTOSTART.unlink(missing_ok=True)
        except OSError as error:
            if self.shortcut:
                self.shortcut.bind(self.saved["hotkey"])
            W.QMessageBox.warning(self, "PixelWard", str(error))
            return
        for key, value in v.items():
            if key != "screens":
                self.store.setValue(key, value)
        for name, enabled in v["screens"].items():
            self.store.setValue("screens/" + name, enabled)
        self.store.sync()
        if self.store.status() != Core.QSettings.NoError:
            W.QMessageBox.warning(self, "PixelWard", "Could not save settings.")
            return
        self.saved = v
        if self.shortcut:
            self.hint.hide()
        self.changed()

    def launch(self, v, manual):
        if self.overlays:
            return
        targets = [s for s in W.QApplication.screens() if v["screens"].get(s.name())]
        if not targets:
            return
        image = Gui.QPixmap()
        if v["style"] == "Custom":
            reader = Gui.QImageReader(v["path"])
            if reader.supportsAnimation() and reader.canRead():
                self.movie = Gui.QMovie(v["path"])
                self.movie.frameChanged.connect(self.frame)
                self.movie.finished.connect(self.movie.start, Qt.QueuedConnection)
            else:
                image = Gui.QPixmap.fromImage(reader.read())
                if image.isNull() and manual:
                    W.QMessageBox.warning(self, "PixelWard", "Select a readable image or GIF.")
                    return
        for screen in targets:
            window = Overlay(screen, (v["style"], v["brightness"], v["drift"]), self.stop)
            self.overlays.append(window)
            window.showFullScreen()
            window.frame(image)
        self.overlays[0].activateWindow()
        if self.movie:
            self.movie.start()
        self.anchor = Gui.QCursor.pos()
        self.manual = manual
        log.info("saver started on %s (%s)", [s.name() for s in targets], "manual" if manual else "idle")
        self.started = time.monotonic()
        self.poll.start(50)
        self.indicate()

    def frame(self):
        for window in self.overlays:
            window.frame(self.movie.currentPixmap())

    def stop(self):
        if self.movie:
            self.movie.stop()
            self.movie.deleteLater()
            self.movie = None
        for window in self.overlays:
            window.hide()
            window.deleteLater()
        if self.overlays:
            log.info("saver stopped")
            self.poll.start(500)
        self.overlays.clear()
        self.indicate()

    def tick(self):
        idle = self.idle.seconds() if self.idle else None
        now = time.monotonic()
        automatic = self.overlays and not self.manual
        overdue = idle is not None and idle >= self.saved["timeout"]
        if self.saved["media"] and (automatic or (not self.overlays and overdue)):
            if now >= self.next_media_check:
                self.media_active = playing()
                self.next_media_check = now + 1
            if self.media_active:
                if automatic:
                    self.stop()
                return
        if not self.overlays:
            if overdue:
                self.launch(self.saved, False)
            return
        pos = Gui.QCursor.pos()
        if now - self.started < .5:
            self.anchor = pos
        elif (pos - self.anchor).manhattanLength() >= 4 or (
                idle is not None and idle < .12 and not W.QApplication.queryKeyboardModifiers()):
            self.stop()


if __name__ == "__main__":
    app = W.QApplication(sys.argv)
    app.setApplicationName("PixelWard")
    app.setWindowIcon(Gui.QIcon.fromTheme("pixelward", Gui.QIcon.fromTheme("preferences-desktop-screensaver",
                                          app.style().standardIcon(W.QStyle.SP_ComputerIcon))))
    setup_log()
    bus = Bus.QDBusConnection.sessionBus()
    toggle = "--toggle" in sys.argv
    if bus.isConnected() and not bus.registerService(SERVICE):
        action = "toggle" if toggle else "restore"
        bus.call(Bus.QDBusMessage.createMethodCall(SERVICE, "/PixelWard", SERVICE, action), Bus.QDBus.Block, 2000)
        sys.exit(0)
    settings = Settings()
    commands = Commands(settings)
    bus.registerObject("/PixelWard", commands, Bus.QDBusConnection.ExportAllSlots)
    if "--background" in sys.argv or toggle:
        if not settings.tray.isVisible():
            settings.showMinimized()
    else:
        settings.show()
    if toggle:
        Core.QTimer.singleShot(0, settings.toggle)
    sys.exit(app.exec_())
