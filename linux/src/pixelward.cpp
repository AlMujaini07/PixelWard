#include "pixelward.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <set>

const QString kReleases = QStringLiteral("https://github.com/AlMujaini07/pixelward/releases");
const QString kService = QStringLiteral(PIXELWARD_SERVICE);
const QStringList kStyles = {QStringLiteral("Black"), QStringLiteral("Starfield"), QStringLiteral("Clock"),
                             QStringLiteral("Custom")};
static const QString kVersion = QString::fromLatin1(PIXELWARD_VERSION);

// ------------------------------------------------------------------ logging and paths

static QFile* logFile = nullptr;

void logLine(const QString& text) {
    if (!logFile) return;
    QTextStream out(logFile);
    out.setCodec("UTF-8");
    out << QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss")) << ' ' << text << '\n';
    out.flush();
}

void setupLog(bool enable) {
    if (!enable) return;
    QString base = qEnvironmentVariable("XDG_STATE_HOME");
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.local/state");
    QDir().mkpath(base + QStringLiteral("/pixelward"));
    const QString path = base + QStringLiteral("/pixelward/pixelward.log");
    if (QFileInfo(path).size() > 512 * 1024) {   // keep one rotated copy
        QFile::remove(path + QStringLiteral(".1"));
        QFile::rename(path, path + QStringLiteral(".1"));
    }
    logFile = new QFile(path);
    if (!logFile->open(QIODevice::Append | QIODevice::Text)) {
        delete logFile;
        logFile = nullptr;
        return;
    }
    logLine(QStringLiteral("PixelWard %1 started").arg(kVersion));
}

QString autostartPath() {
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) +
           QStringLiteral("/autostart/pixelward.desktop");
}

// ------------------------------------------------------------------ desktop signals

QVariant dbusQuery(const QString& service, const QString& path, const QString& iface, const QString& method,
                   const QVariantList& args) {
    QDBusMessage message = QDBusMessage::createMethodCall(service, path, iface, method);
    message.setArguments(args);
    message.setAutoStartService(false);
    const QDBusMessage reply = QDBusConnection::sessionBus().call(message, QDBus::Block, 200);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) return {};
    QVariant value = reply.arguments().first();
    if (value.userType() == qMetaTypeId<QDBusVariant>()) value = value.value<QDBusVariant>().variant();
    return value;
}

bool mprisPlaying() {
    const QStringList names = dbusQuery(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                                        QStringLiteral("org.freedesktop.DBus"), QStringLiteral("ListNames"))
                                  .toStringList();
    for (const QString& name : names) {
        if (!name.startsWith(QStringLiteral("org.mpris.MediaPlayer2."))) continue;
        const QVariant state = dbusQuery(name, QStringLiteral("/org/mpris/MediaPlayer2"),
                                         QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"),
                                         {QStringLiteral("org.mpris.MediaPlayer2.Player"), QStringLiteral("PlaybackStatus")});
        if (state.toString() == QStringLiteral("Playing")) return true;
    }
    return false;
}

bool inhibited() {
    return dbusQuery(QStringLiteral("org.gnome.SessionManager"), QStringLiteral("/org/gnome/SessionManager"),
                     QStringLiteral("org.gnome.SessionManager"), QStringLiteral("IsInhibited"),
                     {QVariant::fromValue<quint32>(8)})
        .toBool();
}

AudioInfo parseAudio(const QString& text) {
    AudioInfo info;
    static const QRegularExpression pidPattern(QStringLiteral("application\\.process\\.id\\s*=\\s*\"(\\d+)\""));
    const QStringList blocks = text.split(QStringLiteral("Sink Input #"));
    for (int i = 1; i < blocks.size(); ++i) {
        QMap<QString, QString> fields;
        for (const QString& raw : blocks[i].split('\n')) {
            const QString line = raw.trimmed();
            const int at = line.indexOf(QStringLiteral(": "));
            if (at >= 0) fields[line.left(at)] = line.mid(at + 2);
        }
        if (fields.value(QStringLiteral("Corked")) != QStringLiteral("no") ||
            fields.value(QStringLiteral("Mute")) != QStringLiteral("no"))
            continue;
        info.playing = true;
        const QRegularExpressionMatch found = pidPattern.match(blocks[i]);
        if (!found.hasMatch()) {
            info.unknown = true;
            continue;
        }
        const unsigned pid = found.captured(1).toUInt();
        if (!info.pids.contains(pid)) info.pids << pid;
    }
    return info;
}

bool parseStreams(const QString& text) { return parseAudio(text).playing; }

static QString pactlOutput() {
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    process.setProcessEnvironment(environment);
    process.start(QStringLiteral("pactl"), {QStringLiteral("list"), QStringLiteral("sink-inputs")});
    if (!process.waitForFinished(400) || process.exitCode() != 0) {
        process.kill();
        process.waitForFinished(100);
        return QString();
    }
    return QString::fromUtf8(process.readAllStandardOutput());
}

AudioInfo audioInfo() { return parseAudio(pactlOutput()); }
bool audioPlaying() { return audioInfo().playing; }

QString exeOf(unsigned pid) { return QFile::symLinkTarget(QStringLiteral("/proc/%1/exe").arg(pid)); }

QString screenAtNative(const QPoint& point) {
    for (QScreen* screen : QApplication::screens()) {
        const QRect g = screen->geometry();
        const qreal ratio = screen->devicePixelRatio();
        if (QRect(g.topLeft(), QSize(int(g.width() * ratio), int(g.height() * ratio))).contains(point)) return screen->name();
    }
    return QString();
}

static QVariant dbusProperty(const QDBusConnection& bus, const QString& service, const QString& path, const QString& iface,
                             const QString& name) {
    QDBusMessage message = QDBusMessage::createMethodCall(service, path, QStringLiteral("org.freedesktop.DBus.Properties"),
                                                          QStringLiteral("Get"));
    message.setArguments({iface, name});
    message.setAutoStartService(false);
    const QDBusMessage reply = bus.call(message, QDBus::Block, 200);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) return {};
    QVariant value = reply.arguments().first();
    if (value.userType() == qMetaTypeId<QDBusVariant>()) value = value.value<QDBusVariant>().variant();
    return value;
}

bool sessionLocked() {
    static double checked = -10;
    static bool last = false;
    static QElapsedTimer clock;
    if (!clock.isValid()) clock.start();
    const double now = clock.elapsed() / 1000.0;
    if (now - checked < 2) return last;
    checked = now;
    last = false;
    struct Saver { const char *service, *path; };
    for (const Saver& s : {Saver{"org.gnome.ScreenSaver", "/org/gnome/ScreenSaver"},
                           Saver{"org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver"},
                           Saver{"org.freedesktop.ScreenSaver", "/ScreenSaver"},
                           Saver{"org.cinnamon.ScreenSaver", "/org/cinnamon/ScreenSaver"}}) {
        if (dbusQuery(QString::fromLatin1(s.service), QString::fromLatin1(s.path), QString::fromLatin1(s.service), QStringLiteral("GetActive")).toBool()) {
            last = true;
            return last;
        }
    }
    last = dbusProperty(QDBusConnection::systemBus(), QStringLiteral("org.freedesktop.login1"),
                        QStringLiteral("/org/freedesktop/login1/session/auto"), QStringLiteral("org.freedesktop.login1.Session"),
                        QStringLiteral("LockedHint")).toBool();
    return last;
}

bool remoteSession() {
    if (!qEnvironmentVariable("XRDP_SESSION").isEmpty() || !qEnvironmentVariable("SSH_CONNECTION").isEmpty()) return true;
    const QString display = qEnvironmentVariable("DISPLAY");
    return !display.isEmpty() && !display.startsWith(':');   // "host:0" is a remote X display
}

bool mediaPlaying() {
    const bool found = mprisPlaying() || inhibited() || audioPlaying();
    logLine(QStringLiteral("media check: %1").arg(found ? QStringLiteral("true") : QStringLiteral("false")));
    return found;
}

MediaInfo mediaInfo() {
    MediaInfo info;
    const bool mpris = mprisPlaying();
    const AudioInfo audio = audioInfo();
    info.playing = mpris || audio.playing;
    if (!info.playing) return info;
    // MPRIS players have no window we can match, so without an audio stream the answer is "somewhere".
    info.unattributed = audio.playing ? audio.unknown : true;
    if (audio.playing) {
        const std::vector<ClientWindow> windows = x11Windows();
        QHash<unsigned, QString> exes;
        auto exe = [&](unsigned pid) {
            if (!exes.contains(pid)) exes[pid] = exeOf(pid);
            return exes[pid];
        };
        for (unsigned pid : audio.pids) {
            bool found = false;
            const QString program = exe(pid);
            for (const ClientWindow& w : windows) {
                if (program.isEmpty() || exe(w.pid) != program) continue;
                const QString name = screenAtNative(w.rect.center());
                if (name.isEmpty()) continue;
                found = true;
                if (!info.screens.contains(name)) info.screens << name;
            }
            if (!found) info.unattributed = true;
        }
    }
    return info;
}

FullscreenInfo fullscreenInfo() {
    FullscreenInfo info;
    const unsigned self = unsigned(QCoreApplication::applicationPid());
    for (const ClientWindow& w : x11Windows()) {
        if (!w.fullscreen || w.pid == self) continue;   // our own saver windows are fullscreen too
        const QString name = screenAtNative(w.rect.center());
        if (!name.isEmpty() && !info.screens.contains(name)) info.screens << name;
    }
    return info;
}

bool isBlocked(const State& s, const Blockers& b, const QString& screen) {
    if (b.all || b.fullscreen.all) return true;
    const bool each = s.perMonitor;
    if (s.media && b.media.playing && (!(each && s.perMonitorAudio) || b.media.unattributed || b.media.screens.contains(screen))) return true;
    if (s.media && b.wake && (!each || screen == b.foreground)) return true;
    if (!b.fullscreen.screens.isEmpty() && (!each || b.fullscreen.screens.contains(screen))) return true;
    return false;
}

QStringList attributeInput(bool moved, bool typed, const QString& cursor, const QString& focus) {
    QStringList out;
    if (moved || typed) out << cursor;
    if (typed && !moved && !focus.isEmpty() && focus != cursor) out << focus;
    return out;
}

double MutterIdle::seconds() {
    const QVariant value = dbusQuery(QStringLiteral("org.gnome.Mutter.IdleMonitor"),
                                     QStringLiteral("/org/gnome/Mutter/IdleMonitor/Core"),
                                     QStringLiteral("org.gnome.Mutter.IdleMonitor"), QStringLiteral("GetIdletime"));
    return value.isValid() ? value.toULongLong() / 1000.0 : -1;
}

// ------------------------------------------------------------------ burn-in estimate and releases

QString estimate(const QString& path, int brightness, bool drift, const std::vector<double>& ratios) {
    QImageReader reader(path);
    if (!reader.canRead()) return QString();
    const int count = std::max(1, reader.imageCount());
    const int samples = std::min(count, 16);
    std::set<int> indices;
    for (int i = 0; i < samples; ++i) indices.insert(i * count / samples);
    std::vector<std::vector<double>> frames;
    double width = 1, height = 1;
    for (int index = 0; index <= *indices.rbegin(); ++index) {
        const QImage frame = reader.read();
        if (frame.isNull()) return QString();
        width = frame.width();
        height = frame.height();
        if (!indices.count(index)) continue;
        // Premultiplied alpha composites transparent pixels against black.
        const QImage small = frame.scaled(96, 96, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                 .convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        std::vector<double> levels;
        levels.reserve(96 * 96);
        for (int y = 0; y < 96; ++y) {
            const uchar* row = small.constScanLine(y);
            for (int x = 0; x < 96; ++x)
                levels.push_back((.2126 * row[x * 4] + .7152 * row[x * 4 + 1] + .0722 * row[x * 4 + 2]) / 255);
        }
        frames.push_back(std::move(levels));
    }
    // Report the highest coverage among the selected monitors, including letterboxing.
    const double ratio = width / height;
    double coverage = 1;
    if (!ratios.empty()) {
        coverage = 0;
        for (double r : ratios) coverage = std::max(coverage, std::min(ratio / r, r / ratio));
    }
    if (drift) coverage *= .9 * .9;
    const size_t pixels = frames[0].size();
    const double factor = coverage / pixels;
    std::vector<double> minimum(pixels, 1e9);
    double total = 0;
    for (const auto& frame : frames)
        for (size_t i = 0; i < pixels; ++i) {
            minimum[i] = std::min(minimum[i], frame[i]);
            total += frame[i];
        }
    double fixedSum = 0;
    for (double v : minimum) fixedSum += v;
    const double fixedLevel = fixedSum * factor;
    const double average = total * factor / frames.size();

    auto score = [&](int level) {
        const double scale = level / 100.0;
        double white = 0;
        for (double v : minimum) white += v * scale > .8 ? 1 : 0;
        white *= factor;
        const double value = (1.5 * fixedLevel * scale + 2 * white) * (drift ? .6 : 1) + .5 * average * scale;
        return std::min(100, int(100 * value + .5));
    };
    const int result = score(brightness);
    const QString level = result < 25 ? QStringLiteral("Low") : result < 50 ? QStringLiteral("Moderate") : QStringLiteral("High");
    QString text = QStringLiteral("Estimated burn-in risk: %1 (%2/100)").arg(level).arg(result);
    if (result >= 25) {
        int suggested = 1;
        for (int b = brightness - 5; b > 0; b -= 5)
            if (score(b) < 25) {
                suggested = b;
                break;
            }
        text += QStringLiteral("\nTry ") + QString::number(suggested) + QStringLiteral("% brightness") +
                (drift ? QStringLiteral(".") : QStringLiteral(" or enable drift."));
    }
    return text;
}

bool parseSums(const QString& text, Sums* out) {
    static const QRegularExpression pattern(QStringLiteral(
        "\\A([0-9a-fA-F]{64})  (pixelward_(\\d{1,5}\\.\\d{1,5}\\.\\d{1,5})_amd64\\.deb)\\z"));
    for (const QString& raw : text.split('\n')) {
        const QRegularExpressionMatch found = pattern.match(raw.trimmed());
        if (found.hasMatch()) {
            out->version = found.captured(3);
            out->digest = found.captured(1).toLower();
            out->name = found.captured(2);
            return true;
        }
    }
    return false;
}

std::vector<int> versionKey(const QString& version) {
    std::vector<int> key;
    for (const QString& part : version.split('.')) {
        bool ok = false;
        const int n = part.toInt(&ok);
        if (!ok) return {0};
        key.push_back(n);
    }
    return key;
}

// ------------------------------------------------------------------ updates

Download::Download(QObject* parent, QNetworkReply* reply, qint64 limit,
                   std::function<void(const QByteArray&, bool, bool)> done)
    : QObject(parent), reply(reply), limit(limit), done(std::move(done)) {
    connect(reply, &QNetworkReply::downloadProgress, this, &Download::progress);
    connect(reply, &QNetworkReply::finished, this, &Download::finished);
}

void Download::progress(qint64 got, qint64) {
    if (got > limit) reply->abort();
}

void Download::finished() {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool ok = reply->error() == QNetworkReply::NoError && status == 200;
    const QByteArray data = ok ? reply->readAll() : QByteArray();
    reply->deleteLater();
    auto callback = std::move(done);
    deleteLater();
    callback(data, ok, status == 404);
}

static QString releasesBase() {
    const QString base = qEnvironmentVariable("PIXELWARD_RELEASES");
    return base.isEmpty() ? kReleases : base;
}

Updater::Updater(QWidget* owner) : QObject(owner), owner(owner), net(new QNetworkAccessManager(this)) {
    notify = [this](const QString& text) { QMessageBox::information(this->owner, "PixelWard", text); };
    ask = [this](const QString& text) {
        return QMessageBox::question(this->owner, "PixelWard", text) == QMessageBox::Yes;
    };
    install = [this](const QString& path, const QString& folder) { installPackage(path, folder); };
    unsaved = [] { return false; };
}

void Updater::get(const QString& url, qint64 limit, std::function<void(const QByteArray&, bool, bool)> done) {
    QNetworkRequest request{QUrl(url)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(20000);
#endif
    new Download(this, net->get(request), limit, std::move(done));
}

void Updater::check() {
    if (busy) return;
    if (!QFile::exists(QStringLiteral("/var/lib/dpkg/info/pixelward.list"))) {
        if (ask(QStringLiteral("PixelWard was not installed from the Debian package, so it cannot update itself.\n"
                               "Open the releases page?")))
            QDesktopServices::openUrl(QUrl(kReleases));
        return;
    }
    busy = true;
    get(releasesBase() + QStringLiteral("/latest/download/SHA256SUMS"), 65536,
        [this](const QByteArray& data, bool ok, bool missing) { listed(data, ok, missing); });
}

void Updater::checkQuiet(std::function<void(const QString&)> found) {
    if (busy || !QFile::exists(QStringLiteral("/var/lib/dpkg/info/pixelward.list"))) return;
    busy = true;
    get(releasesBase() + QStringLiteral("/latest/download/SHA256SUMS"), 65536,
        [this, found](const QByteArray& data, bool ok, bool) {
            busy = false;
            Sums sums;
            if (ok && parseSums(QString::fromUtf8(data), &sums) && versionKey(sums.version) > versionKey(kVersion)) found(sums.version);
        });
}

void Updater::finish(const QString& text) {
    busy = false;
    if (text.isEmpty()) return;
    logLine(QStringLiteral("update: ") + text.split('\n').first());
    notify(text);
}

void Updater::listed(const QByteArray& data, bool ok, bool missing) {
    if (!ok)
        return finish(missing ? QStringLiteral("No published release was found.")
                              : QStringLiteral("Could not check for updates. Check your connection and try again."));
    Sums sums;
    if (!parseSums(QString::fromUtf8(data), &sums)) return finish(QStringLiteral("The release does not contain a Linux package."));
    if (versionKey(sums.version) <= versionKey(kVersion))
        return finish(QStringLiteral("PixelWard %1 is up to date.").arg(kVersion));
    const bool dirty = unsaved && unsaved();
    if (!ask(QStringLiteral("PixelWard %1 is available. Download and install it?\n"
                            "Administrator permission is required and PixelWard will restart.%2")
                 .arg(sums.version, dirty ? QStringLiteral("\nUnsaved settings will be lost.") : QString())))
        return finish();
    get(releasesBase() + QStringLiteral("/download/v") + sums.version + '/' + sums.name, 64 * 1024 * 1024,
        [this, sums](const QByteArray& package, bool downloadOk, bool) {
            downloaded(package, downloadOk, sums.digest, sums.name);
        });
}

void Updater::downloaded(const QByteArray& package, bool ok, const QString& digest, const QString& name) {
    if (!ok) return finish(QStringLiteral("The update could not be downloaded."));
    if (QCryptographicHash::hash(package, QCryptographicHash::Sha256).toHex() != digest.toLatin1())
        return finish(QStringLiteral("The downloaded update failed checksum verification and was discarded."));
    QTemporaryDir folder(QDir::tempPath() + QStringLiteral("/pixelward-XXXXXX"));
    folder.setAutoRemove(false);
    if (!folder.isValid()) return finish(QStringLiteral("The update could not be saved."));
    QFile::setPermissions(folder.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                                             QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                             QFileDevice::ExeOther);
    const QString path = folder.path() + '/' + name;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(package) != package.size()) {
        QDir(folder.path()).removeRecursively();
        return finish(QStringLiteral("The update could not be saved."));
    }
    file.close();
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup |
                                    QFileDevice::ReadOther);
    install(path, folder.path());
}

void Updater::installPackage(const QString& path, const QString& folder) {
    auto* process = new QProcess(this);
    process->setProcessChannelMode(QProcess::MergedChannels);
    auto handled = std::make_shared<bool>(false);
    auto complete = [this, process, folder, handled](int code, QProcess::ExitStatus status) {
        if (*handled) return;
        *handled = true;
        const QString output = QString::fromUtf8(process->readAll()).trimmed().right(600);
        QDir(folder).removeRecursively();
        process->deleteLater();
        if (code == 0 && status == QProcess::NormalExit) {
            finish();
            QProcess::startDetached(QStringLiteral("/bin/sh"),
                                    {QStringLiteral("-c"), QStringLiteral("sleep 2; exec pixelward --background")});
            QApplication::quit();
        } else {
            finish(QStringLiteral("The update was not installed.") +
                   (output.isEmpty() ? QString() : QStringLiteral("\n\n") + output));
        }
    };
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, complete);
    connect(process, &QProcess::errorOccurred, this, [process, complete](QProcess::ProcessError) {
        if (process->state() == QProcess::NotRunning) complete(-1, QProcess::CrashExit);
    });
    process->start(QStringLiteral("pkexec"), {QStringLiteral("apt-get"), QStringLiteral("install"), QStringLiteral("-y"), path});
}

// ------------------------------------------------------------------ saver window

static const QColor kClockColors[] = {QColor(90, 96, 108), QColor(200, 200, 205), QColor(70, 120, 200), QColor(70, 170, 100),
                                      QColor(200, 150, 50), QColor(190, 70, 70), QColor(150, 100, 190)};

Overlay::Overlay(QScreen* screen, const State& look, std::function<void()> stop)
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool), screenName(screen->name()),
      stopFn(std::move(stop)), look(look) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setCursor(Qt::BlankCursor);
    QRect area = screen->geometry();
    if (look.edge > 0) {   // reach past the panel edge for displays with pixel shift
        area.adjust(-look.edge, -look.edge, look.edge, look.edge);
        setWindowFlag(Qt::X11BypassWindowManagerHint);
    }
    setGeometry(area);
    winId();
    windowHandle()->setScreen(screen);
    std::mt19937 random{std::random_device{}()};
    std::uniform_real_distribution<double> unit(0, 1), speed(.015, .09);
    for (int i = 0; i < 600; ++i) stars.push_back({unit(random), unit(random), speed(random)});
    clock.start();
    timer = new QTimer(this);
    const bool animated = look.style == QStringLiteral("Starfield") || look.style == QStringLiteral("Clock") ||
                          (look.style == QStringLiteral("Custom") && look.drift);
    connect(timer, &QTimer::timeout, this, [this] { update(); });
    if (animated || (look.fade > 0 && look.style != QStringLiteral("Black")))
        timer->start(look.style == QStringLiteral("Starfield") ? 40 : (look.fade > 0 && !animated) ? 33 : 100);
}

void Overlay::frame(const QPixmap& pixmap) {
    if (pixmap.isNull()) return;
    image = look.fill ? pixmap.scaled(size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
                      : pixmap.scaled(size() * (look.drift ? .90 : 1.0), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    update();
}

void Overlay::keyPressEvent(QKeyEvent* event) {
    // A modifier can be the first key of the global toggle chord.
    const int key = event->key();
    if (key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Shift || key == Qt::Key_Meta) return;
    stopFn();
}

void Overlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    const double t = clock.elapsed() / 1000.0;
    const int w = width(), h = height();
    const bool black = look.style == QStringLiteral("Black");
    // Brightness applies to every style; the fade ramps it up from black.
    if (!black) p.setOpacity((look.brightness / 100.0) * (look.fade > 0 ? std::min(1.0, t / look.fade) : 1.0));
    auto bounce = [&](double room, double speed) { return int(room * std::abs(std::fmod(t * speed + .5, 2.0) - 1)); };
    if (look.style == QStringLiteral("Starfield")) {
        const double factor = look.starSpeed / 50.0;
        const int count = std::min<int>(look.starCount, int(stars.size()));
        for (int i = 0; i < count; ++i) {
            const Star& star = stars[i];
            const int size = star.speed > .06 ? 2 : 1;
            p.fillRect(int(w * star.x), int(h * std::fmod(star.y + star.speed * factor * t, 1.0)), size, size, QColor(150, 180, 220));
        }
    } else if (look.style == QStringLiteral("Clock")) {
        QFont font(look.clockFont);
        font.setPixelSize(std::max(12, int(std::min(w, h) / 12.0 * look.clockSize / 100.0)));
        p.setFont(font);
        p.setPen(kClockColors[std::clamp(look.clockColor, 0, 6)]);
        const QString format = look.clock24 ? (look.clockSeconds ? QStringLiteral("HH:mm:ss") : QStringLiteral("HH:mm"))
                                            : (look.clockSeconds ? QStringLiteral("h:mm:ss AP") : QStringLiteral("h:mm AP"));
        const QString text = QTime::currentTime().toString(format);
        const QString date = look.clockDate ? QLocale().toString(QDate::currentDate(), QLocale::LongFormat) : QString();
        QFont small = font;
        small.setPixelSize(std::max(10, font.pixelSize() / 3));
        const QFontMetrics big(font), little(small);
        const int boxW = std::max(big.horizontalAdvance(QStringLiteral("00:00:00 PM")), little.horizontalAdvance(date)),
                  boxH = big.height() + (date.isEmpty() ? 0 : little.height());
        const double speed = look.clockSpeed / 30.0;
        const int x = look.clockMove ? bounce(w - boxW, .04 * speed) : (w - boxW) / 2,
                  y = look.clockMove ? bounce(h - boxH, .06 * speed) : (h - boxH) / 2;
        p.drawText(x, y + big.ascent(), text);
        if (!date.isEmpty()) {
            p.setFont(small);
            p.drawText(x, y + big.height() + little.ascent(), date);
        }
    } else if (look.style == QStringLiteral("Custom")) {
        const double speed = look.driftSpeed / 30.0;
        const int dx = w - image.width(), dy = h - image.height();
        p.drawPixmap(look.drift ? bounce(dx, .014 * speed) : dx / 2, look.drift ? bounce(dy, .019 * speed) : dy / 2, image);
    }
}

// ------------------------------------------------------------------ settings window

Settings::Settings() {
    setWindowTitle(QStringLiteral("PixelWard Settings"));
    setMinimumWidth(470);
    clock.start();
    warn = [this](const QString& text) { QMessageBox::warning(this, "PixelWard", text); };
    debounce = new QTimer(this);
    debounce->setSingleShot(true);
    connect(debounce, &QTimer::timeout, this, &Settings::analyze);
    if (QApplication::platformName() == QStringLiteral("xcb") && qgetenv("XDG_SESSION_TYPE") != "wayland") {
        x11 = true;
        shortcut = new Shortcut(this);
        connect(shortcut, &Shortcut::triggered, this, &Settings::toggle);
        auto x = std::make_unique<XIdle>();
        if (x->ok()) idle = std::move(x);
    } else {
        auto monitor = std::make_unique<MutterIdle>();
        if (monitor->seconds() >= 0) idle = std::move(monitor);
    }
    auto* form = new QFormLayout(this);
    form->setContentsMargins(22, 22, 22, 22);
    form->setSpacing(12);
    timeout = new QSpinBox;
    timeout->setRange(5, 86400);
    timeout->setSuffix(QStringLiteral(" seconds"));
    timeout->setValue(store.value(QStringLiteral("timeout"), 300).toInt());
    timeout->setEnabled(bool(idle));
    form->addRow(QStringLiteral("Idle timeout"), timeout);
    if (!idle) form->addRow(new QLabel(QStringLiteral("Desktop idle time unavailable. Use Preview or a shortcut.")));
    media = new QCheckBox(QStringLiteral("Prevent idle activation during media playback"));
    media->setChecked(store.value(QStringLiteral("media"), true).toBool());
    media->setEnabled(bool(idle));
    form->addRow(media);
    skipFullscreen = new QCheckBox(QStringLiteral("Stay off during fullscreen apps"));
    skipFullscreen->setChecked(store.value(QStringLiteral("skipFullscreen"), true).toBool());
    skipFullscreen->setEnabled(x11);
    form->addRow(skipFullscreen);
    perMonitor = new QCheckBox(QStringLiteral("Independent idle timer for each monitor"));
    perMonitor->setChecked(store.value(QStringLiteral("perMonitor"), false).toBool());
    perMonitor->setEnabled(x11 && bool(idle));
    if (!perMonitor->isEnabled()) perMonitor->setToolTip(QStringLiteral("Needs an X11 session."));
    form->addRow(perMonitor);
    perMonitorAudio = new QCheckBox(QStringLiteral("Detect audio per monitor"));
    perMonitorAudio->setChecked(store.value(QStringLiteral("perMonitorAudio"), false).toBool());
    perMonitorAudio->setEnabled(perMonitor->isEnabled() && perMonitor->isChecked());
    connect(perMonitor, &QCheckBox::toggled, perMonitorAudio, [this](bool on) { perMonitorAudio->setEnabled(on && perMonitor->isEnabled()); });
    form->addRow(perMonitorAudio);
    autoUpdate = new QCheckBox(QStringLiteral("Check for updates automatically"));
    autoUpdate->setChecked(store.value(QStringLiteral("autoUpdate"), true).toBool());
    form->addRow(autoUpdate);
    startup = new QCheckBox(QStringLiteral("Start PixelWard at login"));
    startup->setChecked(QFile::exists(autostartPath()));
    form->addRow(startup);
    updates = new Updater(this);
    updates->unsaved = [this] { return values() != saved; };
    hotkey = new QKeySequenceEdit;
    hotkey->setKeySequence(QKeySequence(store.value(QStringLiteral("hotkey"), QStringLiteral("Ctrl+Alt+O")).toString()));
    if (shortcut) {
        auto* row = new QHBoxLayout;
        row->addWidget(hotkey);
        auto* clear = new QPushButton(QStringLiteral("Clear"));
        connect(clear, &QPushButton::clicked, hotkey, &QKeySequenceEdit::clear);
        row->addWidget(clear);
        form->addRow(QStringLiteral("Toggle hotkey"), row);
        hint = new QLabel;
        form->addRow(hint);
        if (!shortcut->bind(hotkey->keySequence().toString())) hint->setText(QStringLiteral("Hotkey unavailable. Choose another shortcut."));
        else hint->hide();
    } else {
        hotkey->setParent(this);
        hotkey->hide();
        auto* label = new QLabel(QStringLiteral("Assign pixelward --toggle in desktop shortcut settings."));
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(label);
    }
    auto spin = [&](const QString& key, int lo, int hi, int fallback, const QString& suffix) {
        auto* box = new QSpinBox;
        box->setRange(lo, hi);
        box->setSuffix(suffix);
        box->setValue(std::clamp(store.value(key, fallback).toInt(), lo, hi));
        return box;
    };
    auto check = [&](const QString& text, const QString& key, bool fallback) {
        auto* box = new QCheckBox(text);
        box->setChecked(store.value(key, fallback).toBool());
        return box;
    };
    styleBox = new QComboBox;
    styleBox->addItems(kStyles);
    styleBox->setCurrentText(store.value(QStringLiteral("style"), QStringLiteral("Black")).toString());
    form->addRow(QStringLiteral("Screen saver"), styleBox);
    light = spin(QStringLiteral("brightness"), 1, 100, 50, QStringLiteral("%"));
    form->addRow(QStringLiteral("Brightness"), light);
    fade = spin(QStringLiteral("fade"), 0, 10, 0, QStringLiteral(" seconds"));
    form->addRow(QStringLiteral("Fade in"), fade);
    edge = spin(QStringLiteral("edge"), 0, 32, 0, QStringLiteral(" px"));
    edge->setToolTip(QStringLiteral("Extra pixels past the screen edge, for panels with pixel shift."));
    form->addRow(QStringLiteral("Edge compensation"), edge);

    starPanel = new QWidget;
    auto* starForm = new QFormLayout(starPanel);
    starForm->setContentsMargins(0, 0, 0, 0);
    starCount = spin(QStringLiteral("starCount"), 20, 600, 180, QString());
    starSpeed = spin(QStringLiteral("starSpeed"), 10, 200, 50, QString());
    starForm->addRow(QStringLiteral("Star count"), starCount);
    starForm->addRow(QStringLiteral("Star speed"), starSpeed);
    form->addRow(starPanel);

    clockPanel = new QWidget;
    auto* clockForm = new QFormLayout(clockPanel);
    clockForm->setContentsMargins(0, 0, 0, 0);
    clock24 = check(QStringLiteral("24-hour clock"), QStringLiteral("clock24"), true);
    clockSeconds = check(QStringLiteral("Show seconds"), QStringLiteral("clockSeconds"), true);
    clockDate = check(QStringLiteral("Show date"), QStringLiteral("clockDate"), false);
    clockMove = check(QStringLiteral("Move around"), QStringLiteral("clockMove"), true);
    clockSize = spin(QStringLiteral("clockSize"), 40, 250, 100, QStringLiteral("%"));
    clockSpeed = spin(QStringLiteral("clockSpeed"), 1, 100, 30, QString());
    clockFont = new QFontComboBox;
    clockFont->setCurrentFont(QFont(store.value(QStringLiteral("clockFont"), QStringLiteral("Sans")).toString()));
    clockColor = new QComboBox;
    clockColor->addItems({QStringLiteral("Soft blue-gray"), QStringLiteral("White"), QStringLiteral("Blue"), QStringLiteral("Green"),
                          QStringLiteral("Amber"), QStringLiteral("Red"), QStringLiteral("Purple")});
    clockColor->setCurrentIndex(std::clamp(store.value(QStringLiteral("clockColor"), 0).toInt(), 0, 6));
    for (QCheckBox* box : {clock24, clockSeconds, clockDate, clockMove}) clockForm->addRow(box);
    clockForm->addRow(QStringLiteral("Clock size"), clockSize);
    clockForm->addRow(QStringLiteral("Move speed"), clockSpeed);
    clockForm->addRow(QStringLiteral("Font"), clockFont);
    clockForm->addRow(QStringLiteral("Color"), clockColor);
    form->addRow(clockPanel);

    customPanel = new QWidget;
    auto* customForm = new QFormLayout(customPanel);
    customForm->setContentsMargins(0, 0, 0, 0);
    auto* imageRow = new QHBoxLayout;
    path = new QLineEdit(store.value(QStringLiteral("path"), QString()).toString());
    path->setAccessibleName(QStringLiteral("Image or GIF file"));
    browse = new QPushButton(QString::fromUtf8("Browse…"));
    browse->setAccessibleName(QStringLiteral("Browse for an image or GIF"));
    connect(browse, &QPushButton::clicked, this, &Settings::choose);
    imageRow->addWidget(path);
    imageRow->addWidget(browse);
    customForm->addRow(QStringLiteral("Image / GIF"), imageRow);
    fill = check(QStringLiteral("Fill the screen (crop to fit)"), QStringLiteral("fill"), false);
    customForm->addRow(fill);
    drift = check(QStringLiteral("Slowly drift the image"), QStringLiteral("drift"), true);
    customForm->addRow(drift);
    driftSpeed = spin(QStringLiteral("driftSpeed"), 1, 100, 30, QString());
    customForm->addRow(QStringLiteral("Drift speed"), driftSpeed);
    form->addRow(customPanel);
    risk = new QLabel;
    risk->setWordWrap(true);
    form->addRow(risk);
    monitors = new QVBoxLayout;
    form->addRow(QStringLiteral("Monitors"), monitors);
    auto* buttons = new QHBoxLayout;
    form->addRow(buttons);
    auto button = [&](const QString& label, std::function<void()> action) {
        auto* b = new QPushButton(label);
        buttons->addWidget(b);
        connect(b, &QPushButton::clicked, this, [action] { action(); });
        return b;
    };
    button(QStringLiteral("Check for updates"), [this] { updates->check(); });
    preview = button(QStringLiteral("Preview"), [this] { launch(values(), true); });
    applyButton = button(QStringLiteral("Apply"), [this] { save(); });
    button(QStringLiteral("Quit"), [] { QApplication::quit(); });

    tray = new QSystemTrayIcon(windowIcon(), this);
    tray->setToolTip(QStringLiteral("PixelWard %1").arg(kVersion));
    auto* menu = new QMenu(this);
    toggleAction = menu->addAction(QStringLiteral("Start screen saver"), this, &Settings::toggle);
    QMenu* styles = menu->addMenu(QStringLiteral("Screen saver style"));
    auto* group = new QActionGroup(styles);
    for (const QString& name : kStyles) {
        QAction* action = styles->addAction(name == QStringLiteral("Custom") ? QStringLiteral("Custom image / GIF") : name);
        action->setCheckable(true);
        action->setActionGroup(group);
        connect(action, &QAction::triggered, this, [this, name] { pickStyle(name); });
        styleActions[name] = action;
    }
    menu->addAction(QStringLiteral("Settings"), this, &Settings::restore);
    menu->addSeparator();
    menu->addAction(QStringLiteral("Quit"), [] { QApplication::quit(); });
    tray->setContextMenu(menu);
    connect(tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) toggle();
    });
    QPixmap base = windowIcon().pixmap(64, 64);
    if (base.isNull()) {   // no icon theme available, e.g. a minimal or headless session
        base = QPixmap(64, 64);
        base.fill(Qt::black);
    }
    QPixmap active = base;
    {
        QPainter painter(&active);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(Qt::black, 3));
        painter.setBrush(QColor(60, 200, 110));
        painter.drawEllipse(36, 36, 24, 24);
    }
    iconIdle = QIcon(base);
    iconActive = QIcon(active);
    tray->setIcon(iconIdle);
    if (QSystemTrayIcon::isSystemTrayAvailable()) {
        tray->show();
        form->addRow(new QLabel(QStringLiteral("Close to keep running in the system tray.")));
    }
    // Name every field explicitly; not every control picks its name up from the label beside it.
    timeout->setAccessibleName(QStringLiteral("Idle timeout"));
    light->setAccessibleName(QStringLiteral("Brightness"));
    styleBox->setAccessibleName(QStringLiteral("Screen saver"));
    fade->setAccessibleName(QStringLiteral("Fade in"));
    edge->setAccessibleName(QStringLiteral("Edge compensation"));
    starCount->setAccessibleName(QStringLiteral("Star count"));
    starSpeed->setAccessibleName(QStringLiteral("Star speed"));
    clockSize->setAccessibleName(QStringLiteral("Clock size"));
    clockSpeed->setAccessibleName(QStringLiteral("Move speed"));
    clockFont->setAccessibleName(QStringLiteral("Font"));
    clockColor->setAccessibleName(QStringLiteral("Color"));
    driftSpeed->setAccessibleName(QStringLiteral("Drift speed"));
    hotkey->setAccessibleName(QStringLiteral("Toggle hotkey"));
    hotkey->setAccessibleDescription(QStringLiteral("Press the key combination that starts or stops the screen saver"));
    risk->setAccessibleName(QStringLiteral("Burn-in risk"));
    saved = values();
    screens();
    auto changedSlot = [this] { changed(); };
    connect(timeout, QOverload<int>::of(&QSpinBox::valueChanged), this, changedSlot);
    connect(media, &QCheckBox::toggled, this, changedSlot);
    connect(startup, &QCheckBox::toggled, this, changedSlot);
    connect(hotkey, &QKeySequenceEdit::keySequenceChanged, this, changedSlot);
    connect(styleBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, changedSlot);
    connect(path, &QLineEdit::textChanged, this, changedSlot);
    connect(light, QOverload<int>::of(&QSpinBox::valueChanged), this, changedSlot);
    connect(drift, &QCheckBox::toggled, this, changedSlot);
    for (QSpinBox* box : {starCount, starSpeed, clockSize, clockSpeed, driftSpeed, fade, edge})
        connect(box, QOverload<int>::of(&QSpinBox::valueChanged), this, changedSlot);
    for (QCheckBox* box : {clock24, clockSeconds, clockDate, clockMove, fill, perMonitor, perMonitorAudio, skipFullscreen, autoUpdate})
        connect(box, &QCheckBox::toggled, this, changedSlot);
    connect(clockFont, &QFontComboBox::currentFontChanged, this, [this](const QFont&) { changed(); });
    connect(clockColor, QOverload<int>::of(&QComboBox::currentIndexChanged), this, changedSlot);
    connect(qApp, &QGuiApplication::screenAdded, this, [this] { screens(); });
    connect(qApp, &QGuiApplication::screenRemoved, this, [this] { screens(); });
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { finishAnalysis(); });
    QDBusConnection::systemBus().connect(QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1"),
                                         QStringLiteral("org.freedesktop.login1.Manager"), QStringLiteral("PrepareForSleep"),
                                         this, SLOT(sleeping(bool)));
    poll = new QTimer(this);
    connect(poll, &QTimer::timeout, this, [this] { tick(); });
    poll->start(500);
    lastPos = QCursor::pos();
    // Look for a newer version a minute after start and then about once a day.
    auto* updateTimer = new QTimer(this);
    connect(updateTimer, &QTimer::timeout, this, [this] { checkForUpdate(); });
    updateTimer->start(3600 * 1000);
    QTimer::singleShot(60 * 1000, this, [this] { checkForUpdate(); });
}

void Settings::checkForUpdate() {
    if (!saved.autoUpdate || !qEnvironmentVariableIsEmpty("PIXELWARD_NO_AUTOUPDATE")) return;
    const qint64 last = store.value(QStringLiteral("lastUpdateCheck"), 0).toLongLong();
    const qint64 current = QDateTime::currentSecsSinceEpoch();
    if (current - last < 24 * 3600) return;
    store.setValue(QStringLiteral("lastUpdateCheck"), current);
    store.sync();
    updates->checkQuiet([this](const QString& version) {
        logLine(QStringLiteral("update available: ") + version);
        if (tray->isVisible())
            tray->showMessage(QStringLiteral("PixelWard update"),
                              QStringLiteral("PixelWard %1 is available. Open Settings and choose Check for updates.").arg(version));
    });
}

Settings::~Settings() {
    stop();
    finishAnalysis();
}

void Settings::sleeping(bool starting) {
    // Drop the overlay around suspend so wake-up never shows a stale or stuck saver.
    logLine(starting ? QStringLiteral("system suspending") : QStringLiteral("system resumed"));
    stop();
    nextMediaCheck = 0;
}

void Settings::pickStyle(const QString& name) {
    // Change only the saver style, leaving other unsaved edits pending.
    if (name == QStringLiteral("Custom") && !QImageReader(saved.path).canRead()) {
        warn(QStringLiteral("Choose and apply a readable image or GIF in Settings first."));
    } else {
        store.setValue(QStringLiteral("style"), name);
        store.sync();
        if (store.status() == QSettings::NoError) {
            saved.style = name;
            styleBox->setCurrentText(name);
        }
    }
    changed();
}

void Settings::indicate() {
    const bool active = !overlays.isEmpty();
    tray->setIcon(active ? iconActive : iconIdle);
    toggleAction->setText(active ? QStringLiteral("Stop screen saver") : QStringLiteral("Start screen saver"));
}

void Settings::toggle() {
    if (!overlays.isEmpty()) stop();
    else launch(saved, true);
}

void Settings::restore() {
    stop();
    showNormal();
    raise();
    activateWindow();
}

void Settings::closeEvent(QCloseEvent* event) {
    if (tray->isVisible() && QSystemTrayIcon::isSystemTrayAvailable()) {
        event->ignore();
        hide();
    } else {
        QApplication::quit();
    }
}

void Settings::screens() {
    stop();
    const QMap<QString, bool> old = values().screens;
    for (QCheckBox* box : boxes) {
        monitors->removeWidget(box);
        box->deleteLater();
    }
    boxes.clear();
    for (QScreen* screen : QApplication::screens()) {
        const QString name = screen->name();
        const QSize size = screen->size();
        auto* box = new QCheckBox(QStringLiteral("%1  ·  %2 × %3").arg(name).arg(size.width()).arg(size.height()));
        if (!saved.screens.contains(name))
            saved.screens[name] = store.value(QStringLiteral("screens/") + name, true).toBool();
        box->setChecked(old.contains(name) ? old[name] : saved.screens[name]);
        boxes[name] = box;
        monitors->addWidget(box);
        connect(box, &QCheckBox::toggled, this, [this] { changed(); });
    }
    QMap<QString, bool> kept;
    for (auto it = boxes.cbegin(); it != boxes.cend(); ++it) kept[it.key()] = saved.screens[it.key()];
    saved.screens = kept;
    changed();
}

State Settings::values() const {
    State v;
    v.timeout = timeout->value();
    v.style = styleBox->currentText();
    v.media = media->isChecked();
    v.startup = startup->isChecked();
    v.hotkey = hotkey->keySequence().toString();
    v.path = path->text();
    v.brightness = light->value();
    v.drift = drift->isChecked();
    v.driftSpeed = driftSpeed->value();
    v.starCount = starCount->value();
    v.starSpeed = starSpeed->value();
    v.clockSize = clockSize->value();
    v.clockSpeed = clockSpeed->value();
    v.clockColor = clockColor->currentIndex();
    v.fade = fade->value();
    v.edge = edge->value();
    v.fill = fill->isChecked();
    v.clock24 = clock24->isChecked();
    v.clockSeconds = clockSeconds->isChecked();
    v.clockDate = clockDate->isChecked();
    v.clockMove = clockMove->isChecked();
    v.clockFont = clockFont->currentFont().family();
    v.perMonitor = perMonitor->isChecked();
    v.perMonitorAudio = perMonitorAudio->isChecked();
    v.skipFullscreen = skipFullscreen->isChecked();
    v.autoUpdate = autoUpdate->isChecked();
    for (auto it = boxes.cbegin(); it != boxes.cend(); ++it) v.screens[it.key()] = it.value()->isChecked();
    return v;
}

void Settings::changed() {
    const State v = values();
    const bool custom = v.style == QStringLiteral("Custom");
    for (QWidget* w : {static_cast<QWidget*>(path), static_cast<QWidget*>(browse), static_cast<QWidget*>(drift)})
        w->setEnabled(custom);
    const bool visible = v.style != QStringLiteral("Black");
    light->setEnabled(visible);
    fade->setEnabled(visible);
    const bool wasStar = starPanel->isVisibleTo(this), wasClock = clockPanel->isVisibleTo(this), wasCustom = customPanel->isVisibleTo(this);
    starPanel->setVisible(v.style == QStringLiteral("Starfield"));
    clockPanel->setVisible(v.style == QStringLiteral("Clock"));
    customPanel->setVisible(custom);
    if (isVisible() && (wasStar != starPanel->isVisibleTo(this) || wasClock != clockPanel->isVisibleTo(this) ||
                        wasCustom != customPanel->isVisibleTo(this)))
        QTimer::singleShot(0, this, [this] { adjustSize(); });
    applyButton->setEnabled(v != saved);
    if (styleActions.contains(saved.style)) styleActions[saved.style]->setChecked(true);
    bool any = false;
    for (bool on : v.screens) any = any || on;
    preview->setEnabled(any);
    risk->setVisible(custom);
    std::vector<double> ratios;
    for (QScreen* screen : QApplication::screens())
        if (v.screens.value(screen->name()))
            ratios.push_back(double(screen->size().width()) / std::max(1, screen->size().height()));
    std::optional<Inputs> inputs;
    if (custom) inputs = Inputs{v.path, v.brightness, v.drift, ratios};
    if (pending != inputs) {
        pending = inputs;
        risk->setText(QString::fromUtf8("Checking image…"));
        debounce->start(250);
    }
}

void Settings::analyze() {
    if (!pending || analysis) return;
    analysis = new Analysis(*pending, this);
    connect(analysis, &QThread::finished, this, &Settings::showAnalysis);
    analysis->start();
}

void Settings::showAnalysis() {
    Analysis* job = analysis;
    analysis = nullptr;
    if (pending && *pending == job->inputs)
        risk->setText(job->result.isEmpty() ? QStringLiteral("Choose a readable image or GIF to estimate risk.") : job->result);
    else
        debounce->start(100);
    job->deleteLater();
}

void Settings::finishAnalysis() {
    if (analysis) analysis->wait();
}

void Settings::choose() {
    const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Choose image"), QString(),
                                                      QStringLiteral("Images (*.png *.jpg *.jpeg *.gif *.bmp)"));
    if (!file.isEmpty()) path->setText(file);
}

void Settings::save() {
    const State v = values();
    if (v.style == QStringLiteral("Custom") && !QImageReader(v.path).canRead()) {
        warn(QStringLiteral("Select a readable image or GIF."));
        return;
    }
    if (shortcut && !shortcut->bind(v.hotkey)) {
        warn(QStringLiteral("Shortcut unavailable. Use a modifier and one letter, number or function key."));
        return;
    }
    if (v.startup != saved.startup) {
        const QString file = autostartPath();
        QString error;
        if (v.startup) {
            QDir().mkpath(QFileInfo(file).absolutePath());
            QFile out(file);
            if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text) ||
                out.write("[Desktop Entry]\nType=Application\nName=PixelWard\nExec=/usr/bin/pixelward --background\n") < 0)
                error = out.errorString();
        } else if (QFile::exists(file) && !QFile::remove(file)) {
            error = QStringLiteral("Could not remove the startup entry.");
        }
        if (!error.isEmpty()) {
            if (shortcut) shortcut->bind(saved.hotkey);
            warn(error);
            return;
        }
    }
    store.setValue(QStringLiteral("timeout"), v.timeout);
    store.setValue(QStringLiteral("style"), v.style);
    store.setValue(QStringLiteral("media"), v.media);
    store.setValue(QStringLiteral("startup"), v.startup);
    store.setValue(QStringLiteral("hotkey"), v.hotkey);
    store.setValue(QStringLiteral("path"), v.path);
    store.setValue(QStringLiteral("brightness"), v.brightness);
    store.setValue(QStringLiteral("drift"), v.drift);
    store.setValue(QStringLiteral("driftSpeed"), v.driftSpeed);
    store.setValue(QStringLiteral("starCount"), v.starCount);
    store.setValue(QStringLiteral("starSpeed"), v.starSpeed);
    store.setValue(QStringLiteral("clockSize"), v.clockSize);
    store.setValue(QStringLiteral("clockSpeed"), v.clockSpeed);
    store.setValue(QStringLiteral("clockColor"), v.clockColor);
    store.setValue(QStringLiteral("clockFont"), v.clockFont);
    store.setValue(QStringLiteral("clock24"), v.clock24);
    store.setValue(QStringLiteral("clockSeconds"), v.clockSeconds);
    store.setValue(QStringLiteral("clockDate"), v.clockDate);
    store.setValue(QStringLiteral("clockMove"), v.clockMove);
    store.setValue(QStringLiteral("fade"), v.fade);
    store.setValue(QStringLiteral("edge"), v.edge);
    store.setValue(QStringLiteral("fill"), v.fill);
    store.setValue(QStringLiteral("perMonitor"), v.perMonitor);
    store.setValue(QStringLiteral("perMonitorAudio"), v.perMonitorAudio);
    store.setValue(QStringLiteral("skipFullscreen"), v.skipFullscreen);
    store.setValue(QStringLiteral("autoUpdate"), v.autoUpdate);
    for (auto it = v.screens.cbegin(); it != v.screens.cend(); ++it)
        store.setValue(QStringLiteral("screens/") + it.key(), it.value());
    store.sync();
    if (store.status() != QSettings::NoError) {
        warn(QStringLiteral("Could not save settings."));
        return;
    }
    saved = v;
    if (hint) hint->hide();
    changed();
}

// Load the still image or start the animation shared by every saver window.
bool Settings::prepare(const State& v, bool manualStart) {
    still = QPixmap();
    if (v.style != QStringLiteral("Custom")) return true;
    QImageReader reader(v.path);
    if (reader.supportsAnimation() && reader.canRead()) {
        movie = new QMovie(v.path, QByteArray(), this);
        connect(movie, &QMovie::frameChanged, this, [this] { frameChanged(); });
        connect(movie, &QMovie::finished, movie, &QMovie::start, Qt::QueuedConnection);
        return true;
    }
    still = QPixmap::fromImage(reader.read());
    if (still.isNull() && manualStart) {
        warn(QStringLiteral("Select a readable image or GIF."));
        return false;
    }
    return true;
}

Overlay* Settings::addOverlay(QScreen* screen, const State& v) {
    const bool single = eachMonitor() && !manual;
    const QString name = screen->name();
    auto* window = new Overlay(screen, v, single ? std::function<void()>([this, name] { stopScreen(name); })
                                                 : std::function<void()>([this] { stop(); }));
    overlays.append(window);
    if (v.edge > 0) window->show();
    else window->showFullScreen();
    window->shownAt = now();
    if (movie && !movie->currentPixmap().isNull()) window->frame(movie->currentPixmap());
    else window->frame(still);
    return window;
}

Overlay* Settings::overlayOn(const QString& name) const {
    for (Overlay* window : overlays)
        if (window->screenName == name) return window;
    return nullptr;
}

void Settings::launch(const State& v, bool manualStart) {
    if (!overlays.isEmpty()) return;
    QList<QScreen*> targets;
    for (QScreen* screen : QApplication::screens())
        if (v.screens.value(screen->name())) targets << screen;
    if (targets.isEmpty()) return;
    manual = manualStart;
    if (!prepare(v, manualStart)) return;
    QStringList names;
    for (QScreen* screen : targets) {
        addOverlay(screen, v);
        names << screen->name();
    }
    overlays.first()->activateWindow();
    if (movie) movie->start();
    anchor = QCursor::pos();
    logLine(QStringLiteral("saver started on %1 (%2)").arg(names.join(QStringLiteral(", ")), manualStart ? QStringLiteral("manual") : QStringLiteral("idle")));
    started = now();
    poll->start(50);
    indicate();
}

void Settings::frameChanged() {
    if (!movie) return;
    for (Overlay* window : overlays) window->frame(movie->currentPixmap());
}

void Settings::finishStop() {
    if (movie) {
        movie->stop();
        movie->deleteLater();
        movie = nullptr;
    }
    logLine(QStringLiteral("saver stopped"));
    poll->start(500);
}

void Settings::stop() {
    const bool wasActive = !overlays.isEmpty();
    for (Overlay* window : overlays) {
        window->hide();
        window->deleteLater();
    }
    overlays.clear();
    if (wasActive) finishStop();
    else if (movie) finishStop();
    indicate();
}

void Settings::stopScreen(const QString& name) {
    Overlay* window = overlayOn(name);
    if (!window) return;
    window->hide();
    window->deleteLater();
    overlays.removeAll(window);
    logLine(QStringLiteral("saver stopped on ") + name);
    if (overlays.isEmpty()) finishStop();
    indicate();
}

QString Settings::focusScreen() const {
    if (!x11) return QString();
    bool ok = false;
    const QPoint center = x11ActiveCenter(&ok);
    return ok ? screenAtNative(center) : QString();
}

// Independent idle timers: every screen dims and wakes on its own.
void Settings::eachTick(double at, bool moved, bool typed) {
    const QScreen* under = QGuiApplication::screenAt(QCursor::pos());
    const QStringList acted = attributeInput(moved, typed, under ? under->name() : QString(), focusScreen());
    for (const QString& name : acted) lastActive[name] = at;
    if (at >= nextMediaCheck) {
        blockers = Blockers();
        if (sessionLocked() || remoteSession()) blockers.all = true;
        else {
            if (saved.media) {
                blockers.media = mediaInfo();
                blockers.wake = inhibited();
            }
            if (saved.skipFullscreen) blockers.fullscreen = fullscreenInfo();
            blockers.foreground = focusScreen();
        }
        nextMediaCheck = at + 1;
    }
    for (QScreen* screen : QApplication::screens()) {
        const QString name = screen->name();
        if (!saved.screens.value(name)) {
            stopScreen(name);
            continue;
        }
        if (!lastActive.contains(name)) lastActive[name] = at;
        Overlay* window = overlayOn(name);
        const bool blocked = isBlocked(saved, blockers, name);
        if (window) {
            if (blocked || (at - window->shownAt >= 1.0 && acted.contains(name))) stopScreen(name);
        } else if (!blocked && at - lastActive[name] >= saved.timeout) {
            if (overlays.isEmpty()) {
                manual = false;
                if (!prepare(saved, false)) continue;
                started = now();
                poll->start(50);
            }
            addOverlay(screen, saved);
            logLine(QStringLiteral("saver started on %1 (idle)").arg(name));
            if (movie && overlays.size() == 1) movie->start();
            indicate();
        }
    }
}

void Settings::tick() {
    const double idleSeconds = idle ? idle->seconds() : -1;
    const bool haveIdle = idleSeconds >= 0;
    const double at = now();
    const QPoint pos = QCursor::pos();
    const bool moved = pos != lastPos, typed = haveIdle && idleSeconds + .001 < lastIdle;
    lastPos = pos;
    if (haveIdle) lastIdle = idleSeconds;
    if (eachMonitor() && !(manual && !overlays.isEmpty())) {
        eachTick(at, moved, typed);
        return;
    }
    const bool automatic = !overlays.isEmpty() && !manual;
    const bool overdue = haveIdle && idleSeconds >= saved.timeout;
    if (automatic || (overlays.isEmpty() && overdue)) {
        if (at >= nextMediaCheck) {
            blockers = Blockers();
            if (sessionLocked() || remoteSession()) blockers.all = true;
            else {
                if (saved.media) {
                    blockers.media = mediaInfo();
                    blockers.wake = inhibited();
                }
                if (saved.skipFullscreen && x11) blockers.fullscreen = fullscreenInfo();
            }
            logLine(QStringLiteral("blockers: media=%1 wake=%2 all=%3").arg(blockers.media.playing).arg(blockers.wake).arg(blockers.all));
            nextMediaCheck = at + 1;
        }
        if (isBlocked(saved, blockers, QString())) {
            if (automatic) stop();
            return;
        }
    }
    if (overlays.isEmpty()) {
        if (overdue) launch(saved, false);
        return;
    }
    if (at - started < .5) anchor = pos;
    else if ((pos - anchor).manhattanLength() >= 4 || (haveIdle && idleSeconds < .12 && !QApplication::queryKeyboardModifiers()))
        stop();
}
