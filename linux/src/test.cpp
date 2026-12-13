// Smoke tests for the installed Linux package. Run from the repository root under xvfb and a session bus.
#include "pixelward.h"

#include <QtTest>
#include <cstdio>
#include <cstdlib>

#define CHECK(condition)                                                                   \
    do {                                                                                   \
        if (!(condition)) {                                                                \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);      \
            std::fflush(stderr);                                                           \
            std::exit(1);                                                                  \
        }                                                                                  \
    } while (0)

// Serves files from a directory over HTTP on localhost, inside the test's own event loop.
class FileServer : public QObject {
public:
    explicit FileServer(const QString& root) : root(root) {
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                    buffers[socket] += socket->readAll();
                    if (!buffers[socket].contains("\r\n\r\n")) return;
                    const QList<QByteArray> line = buffers[socket].split('\r').first().split(' ');
                    QFile file(this->root + QString::fromUtf8(line.value(1)));
                    QByteArray reply;
                    if (file.open(QIODevice::ReadOnly)) {
                        const QByteArray body = file.readAll();
                        reply = "HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                                "\r\nConnection: close\r\n\r\n" + body;
                    } else {
                        reply = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                    }
                    socket->write(reply);
                    socket->disconnectFromHost();
                    buffers.remove(socket);
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        CHECK(server.listen(QHostAddress::LocalHost, 0));
    }
    quint16 port() const { return server.serverPort(); }
private:
    QString root;
    QTcpServer server;
    QMap<QTcpSocket*, QByteArray> buffers;
};

static void run(const QString& program, const QStringList& args, QString* output = nullptr) {
    QProcess p;
    p.start(program, args);
    CHECK(p.waitForFinished(10000) && p.exitCode() == 0);
    if (output) *output = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
}

int main(int argc, char** argv) {
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    qputenv("XDG_CONFIG_HOME", tmp.path().toUtf8());
    qputenv("PIXELWARD_NO_AUTOUPDATE", "1");
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("PixelWard"));
    const QString version = QString::fromLatin1(PIXELWARD_VERSION);

    Settings s;
    s.show();
    app.processEvents();
    CHECK(s.idle && s.idle->seconds() >= 0);
    CHECK(version != QStringLiteral("dev"));
    QString text;
    run(QStringLiteral("pixelward"), {QStringLiteral("--version")}, &text);
    CHECK(text == QStringLiteral("PixelWard ") + version);
    CHECK(QFile::exists(QStringLiteral("/usr/share/icons/hicolor/scalable/apps/pixelward.svg")));
    CHECK(QFile::exists(QStringLiteral("/usr/share/man/man1/pixelward.1.gz")));
    CHECK(!QPixmap(QStringLiteral("/usr/share/icons/hicolor/scalable/apps/pixelward.svg")).isNull());
    QStringList have = s.styleActions.keys(), want = kStyles;
    have.sort();
    want.sort();
    CHECK(have == want);
    CHECK(s.styleActions[QStringLiteral("Black")]->isChecked());

    emit s.tray->activated(QSystemTrayIcon::Trigger);
    CHECK(!s.overlays.isEmpty() && s.toggleAction->text().startsWith(QStringLiteral("Stop")));
    emit s.tray->activated(QSystemTrayIcon::Trigger);
    CHECK(s.overlays.isEmpty() && s.toggleAction->text().startsWith(QStringLiteral("Start")));

    s.timeout->setValue(123);
    s.pickStyle(QStringLiteral("Starfield"));
    CHECK(s.store.value(QStringLiteral("style")).toString() == QStringLiteral("Starfield"));
    CHECK(s.styleActions[QStringLiteral("Starfield")]->isChecked());
    CHECK(s.applyButton->isEnabled() && s.store.value(QStringLiteral("timeout")).toInt() != 123);
    s.timeout->setValue(s.saved.timeout);
    QStringList warned;
    s.warn = [&](const QString& message) { warned << message; };
    s.pickStyle(QStringLiteral("Custom"));   // no saved image: refused
    CHECK(!warned.isEmpty());
    CHECK(s.saved.style == QStringLiteral("Starfield"));
    s.pickStyle(QStringLiteral("Black"));
    s.launch(s.saved, true);
    CHECK(!s.overlays.isEmpty());
    s.sleeping(true);
    CHECK(s.overlays.isEmpty());
    CHECK(parseStreams(QStringLiteral("Sink Input #1\n\tCorked: no\n\tMute: no\n")));
    CHECK(!parseStreams(QStringLiteral("Sink Input #1\n\tCorked: yes\n\tMute: no\nSink Input #2\n\tCorked: no\n\tMute: yes\n")));
    CHECK(!s.applyButton->isEnabled());

    // Per-style options are stored, and only the options of the selected style are shown.
    s.styleBox->setCurrentText(QStringLiteral("Starfield"));
    CHECK(!s.starPanel->isHidden() && s.clockPanel->isHidden() && s.customPanel->isHidden());
    s.styleBox->setCurrentText(QStringLiteral("Clock"));
    CHECK(s.starPanel->isHidden() && !s.clockPanel->isHidden() && s.customPanel->isHidden());
    s.styleBox->setCurrentText(QStringLiteral("Custom"));
    CHECK(s.starPanel->isHidden() && s.clockPanel->isHidden() && !s.customPanel->isHidden());
    s.styleBox->setCurrentText(QStringLiteral("Black"));
    CHECK(!s.light->isEnabled() && !s.fade->isEnabled());
    s.starCount->setValue(222);
    s.clock24->setChecked(false);
    s.fade->setValue(3);
    s.edge->setValue(2);
    s.skipFullscreen->setChecked(false);
    s.save();
    CHECK(s.store.value(QStringLiteral("starCount")).toInt() == 222 && !s.store.value(QStringLiteral("clock24")).toBool() &&
          s.store.value(QStringLiteral("fade")).toInt() == 3 && s.store.value(QStringLiteral("edge")).toInt() == 2 &&
          !s.store.value(QStringLiteral("skipFullscreen")).toBool());
    s.fade->setValue(0);
    s.edge->setValue(0);
    s.skipFullscreen->setChecked(true);
    s.save();

    // Screen readers get a name for every control.
    auto accessibleName = [](QWidget* w) {
        QAccessibleInterface* i = QAccessible::queryAccessibleInterface(w);
        return i ? i->text(QAccessible::Name) : QString();
    };
    CHECK(accessibleName(s.timeout) == QStringLiteral("Idle timeout"));
    CHECK(accessibleName(s.media) == QStringLiteral("Prevent idle activation during media playback"));
    CHECK(accessibleName(s.path) == QStringLiteral("Image or GIF file"));
    CHECK(accessibleName(s.browse).contains(QStringLiteral("Browse")));
    CHECK(accessibleName(s.hotkey) == QStringLiteral("Toggle hotkey"));
    // Combo boxes report their current text through the interface, so check the name they are given instead.
    CHECK(s.styleBox->accessibleName() == QStringLiteral("Screen saver") && s.clockFont->accessibleName() == QStringLiteral("Font") &&
          s.clockColor->accessibleName() == QStringLiteral("Color"));
    CHECK(QAccessible::queryAccessibleInterface(s.styleBox)->role() == QAccessible::ComboBox);
    CHECK(QAccessible::queryAccessibleInterface(s.media)->role() == QAccessible::CheckBox);
    for (QCheckBox* box : s.boxes) CHECK(!accessibleName(box).isEmpty());

    // Audio streams, per-monitor decisions and session checks
    const AudioInfo audio = parseAudio(QStringLiteral(
        "Sink Input #5\n\tCorked: no\n\tMute: no\n\tProperties:\n\t\tapplication.process.id = \"4242\"\n"
        "Sink Input #6\n\tCorked: no\n\tMute: no\n"
        "Sink Input #7\n\tCorked: yes\n\tMute: no\n\t\tapplication.process.id = \"99\"\n"));
    CHECK(audio.playing && audio.unknown && audio.pids == QList<unsigned>{4242});
    CHECK(!parseAudio(QStringLiteral("Sink Input #1\n\tCorked: yes\n\tMute: no\n")).playing);
    {
        State k;
        k.perMonitor = true;
        k.perMonitorAudio = true;
        k.media = true;
        Blockers none;
        CHECK(!isBlocked(k, none, QStringLiteral("A")));
        Blockers playing;
        playing.media.playing = true;
        playing.media.screens = QStringList{QStringLiteral("A")};
        CHECK(isBlocked(k, playing, QStringLiteral("A")) && !isBlocked(k, playing, QStringLiteral("B")));
        playing.media.unattributed = true;
        CHECK(isBlocked(k, playing, QStringLiteral("B")));
        k.perMonitorAudio = false;
        Blockers other;
        other.media.playing = true;
        other.media.screens = QStringList{QStringLiteral("A")};
        CHECK(isBlocked(k, other, QStringLiteral("B")));
        k.perMonitorAudio = true;
        k.perMonitor = false;
        CHECK(isBlocked(k, other, QStringLiteral("B")));
        k.perMonitor = true;
        k.media = false;
        CHECK(!isBlocked(k, other, QStringLiteral("A")));
        k.media = true;
        Blockers awake;
        awake.wake = true;
        awake.foreground = QStringLiteral("A");
        CHECK(isBlocked(k, awake, QStringLiteral("A")) && !isBlocked(k, awake, QStringLiteral("B")));
        Blockers full;
        full.fullscreen.screens = QStringList{QStringLiteral("B")};
        CHECK(isBlocked(k, full, QStringLiteral("B")) && !isBlocked(k, full, QStringLiteral("A")));
        full.fullscreen.all = true;
        CHECK(isBlocked(k, full, QStringLiteral("A")));
        Blockers locked;
        locked.all = true;
        CHECK(isBlocked(k, locked, QStringLiteral("A")));
        CHECK(attributeInput(true, true, QStringLiteral("A"), QStringLiteral("B")) == QStringList{QStringLiteral("A")});
        CHECK(attributeInput(false, true, QStringLiteral("A"), QStringLiteral("B")) == (QStringList{QStringLiteral("A"), QStringLiteral("B")}));
        CHECK(attributeInput(false, false, QStringLiteral("A"), QStringLiteral("B")).isEmpty());
    }
    qputenv("XRDP_SESSION", "1");
    CHECK(remoteSession());
    qunsetenv("XRDP_SESSION");
    CHECK(!remoteSession());
    (void)sessionLocked();
    bool haveActive = false;
    (void)x11ActiveCenter(&haveActive);
    (void)x11Windows();
    CHECK(!screenAtNative(QPoint(1, 1)).isEmpty());

    QDBusConnection bus = QDBusConnection::sessionBus();
    auto* commands = new Commands(&s);
    CHECK(bus.registerService(kService));
    CHECK(bus.registerObject(QStringLiteral("/PixelWard"), commands, QDBusConnection::ExportAllSlots));
    QProcess helper;
    helper.start(QStringLiteral("pixelward"), {QStringLiteral("--toggle")});
    for (int i = 0; i < 200 && helper.state() != QProcess::NotRunning; ++i) QTest::qWait(30);
    CHECK(helper.state() == QProcess::NotRunning && helper.exitCode() == 0 && !s.overlays.isEmpty());
    s.stop();

    CHECK(s.shortcut && s.shortcut->bound());
    run(QStringLiteral("xdotool"), {QStringLiteral("key"), QStringLiteral("ctrl+alt+o")});
    QTest::qWait(150);
    CHECK(!s.overlays.isEmpty());
    QTest::qWait(500);
    run(QStringLiteral("xdotool"), {QStringLiteral("key"), QStringLiteral("ctrl+alt+o")});
    QTest::qWait(150);
    CHECK(s.overlays.isEmpty());

    s.startup->setChecked(true);
    s.save();
    CHECK(QFile::exists(autostartPath()));
    s.startup->setChecked(false);
    s.save();
    CHECK(!QFile::exists(autostartPath()));
    s.timeout->setValue(222);
    CHECK(s.applyButton->isEnabled());
    s.save();
    CHECK(!s.applyButton->isEnabled());
    CHECK(s.store.value(QStringLiteral("timeout")).toInt() == 222);

    const QString image = tmp.path() + QString::fromUtf8("/\xe6\x98\x9f ; demo.png");
    QImage canvas(50, 50, QImage::Format_RGB32);
    canvas.fill(Qt::white);
    CHECK(canvas.save(image));
    CHECK(estimate(image, 100, false, {1.0}).contains(QStringLiteral("High")));
    canvas.fill(Qt::black);
    CHECK(canvas.save(image));
    CHECK(estimate(image, 100, false, {1.0}).contains(QStringLiteral("Low")));
    CHECK(!mediaPlaying());

    {
        QProcess mock;
        mock.start(QStringLiteral("/usr/bin/python3"), {QStringLiteral("linux/test_bus.py")});
        CHECK(mock.waitForStarted() && mock.waitForReadyRead(10000));
        CHECK(mock.readLine().trimmed() == "ready");
        CHECK(mediaPlaying() && mprisPlaying() && inhibited());
        CHECK(MutterIdle().seconds() == 42);
        s.nextMediaCheck = 0;
        s.saved.timeout = 0;
        s.tick();
        CHECK(s.overlays.isEmpty());
        s.saved.media = false;
        s.tick();
        CHECK(!s.overlays.isEmpty());
        s.saved.media = true;
        s.tick();
        CHECK(s.overlays.isEmpty());
        s.preview->click();
        s.tick();
        CHECK(!s.overlays.isEmpty());
        s.stop();
        s.saved.timeout = 222;
        mock.terminate();
        mock.waitForFinished(3000);
    }

    canvas.fill(Qt::red);
    CHECK(canvas.save(image));
    s.path->setText(image);
    for (const QString& name : kStyles) {
        s.styleBox->setCurrentText(name);
        s.preview->click();
        QTest::qWait(120);
        CHECK(s.overlays.size() == QApplication::screens().size());
        Overlay* w = s.overlays.first();
        CHECK(w->isFullScreen() && !w->grab().isNull());
        if (name == QStringLiteral("Custom")) CHECK(!w->image.isNull());
        QTest::keyClick(w, Qt::Key_Escape);
        CHECK(s.overlays.isEmpty());
    }

    // Two 1x1 frames alternating white and black, with a 100 ms delay.
    const QString gif = tmp.path() + QStringLiteral("/demo.gif");
    QFile gifFile(gif);
    CHECK(gifFile.open(QIODevice::WriteOnly));
    gifFile.write(QByteArray::fromHex("474946383961" "01000100" "800000" "000000" "ffffff"
                                      "21f904000a000000" "2c000000000100010000" "02024c0100"
                                      "21f904000a000000" "2c000000000100010000" "0202440100" "3b"));
    gifFile.close();
    s.path->setText(gif);
    s.preview->click();
    QTest::qWait(80);
    CHECK(s.movie && !s.overlays.first()->image.isNull());
    CHECK(estimate(gif, 100, false, {1.0}).contains(QStringLiteral("25/100")));
    QTest::qWait(700);
    CHECK(s.risk->text().contains(QStringLiteral("Estimated burn-in risk")));
    s.stop();
    s.saved.timeout = 0;
    s.nextMediaCheck = 0;
    s.tick();
    CHECK(!s.overlays.isEmpty());
    s.stop();
    for (QCheckBox* box : s.boxes) box->setChecked(false);
    CHECK(!s.preview->isEnabled());
    s.finishAnalysis();

    // Independent idle timers: a screen starts after its own timeout and wakes when the pointer moves onto it.
    s.saved.perMonitor = true;
    s.saved.timeout = 1;
    s.saved.media = false;
    s.nextMediaCheck = 0;
    CHECK(s.eachMonitor());
    s.tick();
    CHECK(s.overlays.isEmpty());
    QTest::qWait(1300);
    s.tick();
    CHECK(!s.overlays.isEmpty());
    QTest::qWait(1100);
    run(QStringLiteral("xdotool"), {QStringLiteral("mousemove"), QStringLiteral("10"), QStringLiteral("10")});
    QTest::qWait(100);
    s.tick();
    CHECK(s.overlays.isEmpty());
    s.saved.perMonitor = false;
    s.saved.media = true;
    s.saved.timeout = 222;
    s.stop();

    // Updater: serve a newer release locally, then try a good and a corrupted package.
    const QString root = tmp.path() + QStringLiteral("/releases");
    CHECK(QDir().mkpath(root + QStringLiteral("/latest/download")));
    CHECK(QDir().mkpath(root + QStringLiteral("/download/v99.0.0")));
    const QByteArray deb = "!<arch>\nfake";
    {
        QFile f(root + QStringLiteral("/download/v99.0.0/pixelward_99.0.0_amd64.deb"));
        CHECK(f.open(QIODevice::WriteOnly) && f.write(deb) == deb.size());
    }
    const QString sums = root + QStringLiteral("/latest/download/SHA256SUMS");
    auto writeSums = [&](const QByteArray& content) {
        QFile f(sums);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(content) == content.size());
    };
    const QByteArray good = QCryptographicHash::hash(deb, QCryptographicHash::Sha256).toHex();
    FileServer server(root);
    qputenv("PIXELWARD_RELEASES", QByteArray("http://127.0.0.1:") + QByteArray::number(server.port()));
    QStringList log;
    QList<QByteArray> installed;
    Updater* u = s.updates;
    u->notify = [&](const QString& message) { log << message; };
    u->ask = [&](const QString& message) { log << message; return true; };
    u->install = [&](const QString& path, const QString&) {
        QFile f(path);
        CHECK(f.open(QIODevice::ReadOnly));
        installed << f.readAll();
        u->finish();
    };
    auto runCheck = [&] {
        u->check();
        for (int i = 0; i < 200 && u->busy; ++i) QTest::qWait(30);
        CHECK(!u->busy);
    };
    writeSums(QByteArray(64, '0') + "  pixelward.exe\n" + good + "  pixelward_99.0.0_amd64.deb\n");
    runCheck();
    CHECK(installed.size() == 1 && installed[0] == deb && log.first().contains(QStringLiteral("99.0.0")));
    writeSums(QByteArray(64, '1') + "  pixelward_99.0.0_amd64.deb\n");
    log.clear();
    runCheck();
    CHECK(installed.size() == 1 && log.last().contains(QStringLiteral("checksum")));
    writeSums(good + "  pixelward_0.0.1_amd64.deb\n");
    log.clear();
    runCheck();
    CHECK(log.last().contains(QStringLiteral("up to date")));
    QFile::remove(sums);
    log.clear();
    runCheck();
    CHECK(log.last().contains(QStringLiteral("No published release")));

    // The background check stays quiet unless a newer version exists.
    writeSums(good + "  pixelward_99.0.0_amd64.deb\n");
    QStringList found;
    u->checkQuiet([&](const QString& version) { found << version; });
    for (int i = 0; i < 200 && u->busy; ++i) QTest::qWait(30);
    CHECK(found == QStringList{QStringLiteral("99.0.0")});
    writeSums(good + "  pixelward_0.0.1_amd64.deb\n");
    found.clear();
    u->checkQuiet([&](const QString& version) { found << version; });
    for (int i = 0; i < 200 && u->busy; ++i) QTest::qWait(30);
    CHECK(found.isEmpty());

    // Version ordering and checksum-list parsing.
    CHECK(versionKey(QStringLiteral("1.10.0")) > versionKey(QStringLiteral("1.9.9")));
    CHECK(versionKey(QStringLiteral("junk")) == std::vector<int>{0});
    Sums parsed;
    CHECK(parseSums(QString::fromLatin1(good + "  pixelward_2.3.4_amd64.deb\n"), &parsed) && parsed.version == QStringLiteral("2.3.4"));
    CHECK(!parseSums(QStringLiteral("not a checksum line\n"), &parsed));
    std::puts("Linux GUI smoke tests passed");
    return 0;
}
