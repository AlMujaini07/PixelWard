import os
import runpy
import subprocess
import tempfile
from pathlib import Path
from PyQt5 import QtWidgets as W, QtCore as Core, QtGui as Gui, QtTest

app = W.QApplication([])
with tempfile.TemporaryDirectory() as tmp:
    os.environ["XDG_CONFIG_HOME"] = tmp
    module = runpy.run_path("/usr/bin/pixelward")
    Settings = module["Settings"]
    s = Settings()
    s.show()
    app.processEvents()
    assert s.idle and s.idle.seconds() is not None
    assert module["VERSION"] != "dev"
    assert subprocess.check_output(["pixelward", "--version"], text=True).strip() == "PixelWard " + module["VERSION"]
    assert Path("/usr/share/icons/hicolor/scalable/apps/pixelward.svg").is_file()
    assert Path("/usr/share/man/man1/pixelward.1.gz").is_file()
    assert not Gui.QPixmap("/usr/share/icons/hicolor/scalable/apps/pixelward.svg").isNull()
    assert set(s.style_actions) == set(module["STYLES"]) and s.style_actions["Black"].isChecked()
    s.tray.activated.emit(s.tray.Trigger)
    assert s.overlays and s.toggle_action.text().startswith("Stop")
    s.tray.activated.emit(s.tray.Trigger)
    assert not s.overlays and s.toggle_action.text().startswith("Start")
    s.timeout.setValue(123)
    s.pick_style("Starfield")
    assert s.store.value("style") == "Starfield" and s.style_actions["Starfield"].isChecked()
    assert s.apply_button.isEnabled() and s.store.value("timeout", type=int) != 123
    s.timeout.setValue(s.saved["timeout"])
    warned = []
    W.QMessageBox.warning = lambda *a: warned.append(a)
    s.pick_style("Custom")  # no saved image: refused
    assert warned
    assert s.saved["style"] == "Starfield"
    s.pick_style("Black")
    s.launch(s.saved, True)
    assert s.overlays
    s.sleeping(True)
    assert not s.overlays
    assert module["parse_streams"]("Sink Input #1\n\tCorked: no\n\tMute: no\n")
    assert not module["parse_streams"]("Sink Input #1\n\tCorked: yes\n\tMute: no\nSink Input #2\n\tCorked: no\n\tMute: yes\n")
    assert not s.apply_button.isEnabled()
    bus = module["Bus"].QDBusConnection.sessionBus()
    commands = module["Commands"](s)
    assert bus.registerService(module["SERVICE"])
    assert bus.registerObject("/PixelWard", commands, bus.ExportAllSlots)
    helper = subprocess.Popen(["pixelward", "--toggle"])
    for _ in range(100):
        QtTest.QTest.qWait(30)
        if helper.poll() is not None:
            break
    assert helper.poll() == 0 and s.overlays
    s.stop()
    assert s.shortcut.binding
    subprocess.run(["xdotool", "key", "ctrl+alt+o"], check=True)
    QtTest.QTest.qWait(150)
    assert s.overlays
    QtTest.QTest.qWait(500)
    subprocess.run(["xdotool", "key", "ctrl+alt+o"], check=True)
    QtTest.QTest.qWait(150)
    assert not s.overlays
    s.startup.setChecked(True)
    s.save()
    assert module["AUTOSTART"].is_file()
    s.startup.setChecked(False)
    s.save()
    assert not module["AUTOSTART"].exists()
    s.timeout.setValue(222)
    assert s.apply_button.isEnabled()
    s.save()
    assert not s.apply_button.isEnabled()
    assert s.store.value("timeout", type=int) == 222
    image = Path(tmp) / "星 ; demo.png"
    pixmap = Gui.QPixmap(50, 50)
    for color, level in [(Core.Qt.white, "High"), (Core.Qt.black, "Low")]:
        pixmap.fill(color)
        assert pixmap.save(str(image))
        assert level in module["estimate"](str(image), 100, False, [1])
    assert not module["playing"]()
    with subprocess.Popen(["/usr/bin/python3", "linux/test_bus.py"], stdout=subprocess.PIPE) as mock:
        try:
            assert mock.stdout.readline().strip() == b"ready"
            assert module["playing"]() and module["mpris_playing"]() and module["inhibited"]()
            assert module["MutterIdle"]().seconds() == 42
            s.saved["timeout"] = 0
            s.tick()
            assert not s.overlays
            s.saved["media"] = False
            s.tick()
            assert s.overlays
            s.saved["media"] = True
            s.tick()
            assert not s.overlays
            s.preview.click()
            s.tick()
            assert s.overlays
            s.stop()
            s.saved["timeout"] = 222
        finally:
            mock.terminate()
    pixmap.fill(Core.Qt.red)
    assert pixmap.save(str(image))
    s.path.setText(str(image))
    for name in ["Black", "Starfield", "Clock", "Custom"]:
        s.style_box.setCurrentText(name)
        s.preview.click()
        QtTest.QTest.qWait(120)
        assert len(s.overlays) == len(app.screens())
        w = s.overlays[0]
        assert w.isFullScreen() and not w.grab().isNull()
        if name == "Custom":
            assert not w.image.isNull()
        QtTest.QTest.keyClick(w, Core.Qt.Key_Escape)
        assert not s.overlays
    gif = Path(tmp) / "demo.gif"
    # Two 1x1 frames alternating white and black, with a 100ms delay.
    gif.write_bytes(bytes.fromhex(
        "474946383961 01000100 800000 000000 ffffff"
        "21f904000a000000 2c000000000100010000 02024c0100"
        "21f904000a000000 2c000000000100010000 0202440100 3b"))
    s.path.setText(str(gif))
    s.preview.click()
    QtTest.QTest.qWait(80)
    assert s.movie and not s.overlays[0].image.isNull()
    assert "25/100" in module["estimate"](str(gif), 100, False, [1])
    QtTest.QTest.qWait(500)
    assert "Estimated burn-in risk" in s.risk.text()
    s.stop()
    s.saved["timeout"] = 0
    s.next_media_check = 0
    s.tick()
    assert s.overlays
    s.stop()
    for box in s.boxes.values():
        box.setChecked(False)
    assert not s.preview.isEnabled()
    s.idle.close()
    s.shortcut.close()
    s.finish_analysis()
    # Updater: serve a newer release locally, then try a good and a corrupted package.
    import hashlib, http.server, threading, functools
    root = Path(tmp) / "releases"
    (root / "latest/download").mkdir(parents=True)
    (root / "download/v99.0.0").mkdir(parents=True)
    deb = b"!<arch>\nfake"
    (root / "download/v99.0.0/pixelward_99.0.0_all.deb").write_bytes(deb)
    sums = root / "latest/download/SHA256SUMS"
    sums.write_text(f"{'0'*64}  pixelward.exe\n{hashlib.sha256(deb).hexdigest()}  pixelward_99.0.0_all.deb\n")
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(root))
    handler.log_message = lambda *a: None
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    os.environ["PIXELWARD_RELEASES"] = f"http://127.0.0.1:{server.server_port}"
    log, installed = [], []
    u = s.updates
    u.notify = log.append
    u.ask = lambda text: log.append(text) or True
    u.install = lambda path, folder: (installed.append(path.read_bytes()), u.done())
    def run_check():
        u.check()
        for _ in range(100):
            QtTest.QTest.qWait(30)
            if not u.busy:
                break
        assert not u.busy
    run_check()
    assert installed == [deb] and "99.0.0" in log[0]
    sums.write_text(f"{'1'*64}  pixelward_99.0.0_all.deb\n")
    log.clear()
    run_check()
    assert installed == [deb] and "checksum" in log[-1]
    sums.write_text(f"{hashlib.sha256(deb).hexdigest()}  pixelward_0.0.1_all.deb\n")
    log.clear()
    run_check()
    assert "up to date" in log[-1]
    sums.unlink()
    log.clear()
    run_check()
    assert "No published release" in log[-1]
    server.shutdown()
    print("Linux GUI smoke tests passed")
