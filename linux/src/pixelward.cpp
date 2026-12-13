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

bool parseStreams(const QString& text) {
    const QStringList blocks = text.split(QStringLiteral("Sink Input #"));
    for (int i = 1; i < blocks.size(); ++i) {
        QMap<QString, QString> fields;
        for (const QString& raw : blocks[i].split('\n')) {
            const QString line = raw.trimmed();
            const int at = line.indexOf(QStringLiteral(": "));
            if (at >= 0) fields[line.left(at)] = line.mid(at + 2);
        }
        if (fields.value(QStringLiteral("Corked")) == QStringLiteral("no") &&
            fields.value(QStringLiteral("Mute")) == QStringLiteral("no"))
            return true;
    }
    return false;
}

bool audioPlaying() {
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    process.setProcessEnvironment(environment);
    process.start(QStringLiteral("pactl"), {QStringLiteral("list"), QStringLiteral("sink-inputs")});
    if (!process.waitForFinished(400) || process.exitCode() != 0) {
        process.kill();
        process.waitForFinished(100);
        return false;
    }
    return parseStreams(QString::fromUtf8(process.readAllStandardOutput()));
}

bool mediaPlaying() {
    const bool found = mprisPlaying() || inhibited() || audioPlaying();
    logLine(QStringLiteral("media check: %1").arg(found ? QStringLiteral("true") : QStringLiteral("false")));
    return found;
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

Overlay::Overlay(QScreen* screen, const QString& style, int brightness, bool drift, std::function<void()> stop)
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool), stopFn(std::move(stop)),
      styleName(style), brightness(brightness), drift(drift) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setCursor(Qt::BlankCursor);
    setGeometry(screen->geometry());
    winId();
    windowHandle()->setScreen(screen);
    std::mt19937 random{std::random_device{}()};
    std::uniform_real_distribution<double> unit(0, 1), speed(.015, .09);
    for (int i = 0; i < 180; ++i) stars.push_back({unit(random), unit(random), speed(random)});
    clock.start();
    timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] { update(); });
    if (style != QStringLiteral("Black") && (style != QStringLiteral("Custom") || drift))
        timer->start(style == QStringLiteral("Starfield") ? 40 : 100);
}

void Overlay::frame(const QPixmap& pixmap) {
    if (pixmap.isNull()) return;
    image = pixmap.scaled(size() * (drift ? .90 : 1.0), Qt::KeepAspectRatio, Qt::SmoothTransformation);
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
    auto bounce = [&](double room, double speed) { return int(room * std::abs(std::fmod(t * speed + .5, 2.0) - 1)); };
    if (styleName == QStringLiteral("Starfield")) {
        for (const Star& star : stars) {
            const int size = star.speed > .06 ? 2 : 1;
            p.fillRect(int(w * star.x), int(h * std::fmod(star.y + star.speed * t, 1.0)), size, size, QColor(75, 90, 110));
        }
    } else if (styleName == QStringLiteral("Clock")) {
        QFont font(QStringLiteral("Sans"));
        font.setPixelSize(std::max(12, std::min(w, h) / 12));
        p.setFont(font);
        p.setPen(QColor(90, 96, 108));
        const QString text = QTime::currentTime().toString(QStringLiteral("HH:mm:ss"));
        const QFontMetrics metrics = p.fontMetrics();
        p.drawText(bounce(w - metrics.horizontalAdvance(text), .04), bounce(h - metrics.height(), .06) + metrics.ascent(), text);
    } else if (styleName == QStringLiteral("Custom")) {
        p.setOpacity(brightness / 100.0);
        const int dx = w - image.width(), dy = h - image.height();
        p.drawPixmap(drift ? bounce(dx, .014) : dx / 2, drift ? bounce(dy, .019) : dy / 2, image);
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
    styleBox = new QComboBox;
    styleBox->addItems(kStyles);
    styleBox->setCurrentText(store.value(QStringLiteral("style"), QStringLiteral("Black")).toString());
    form->addRow(QStringLiteral("Screen saver"), styleBox);
    auto* imageRow = new QHBoxLayout;
    path = new QLineEdit(store.value(QStringLiteral("path"), QString()).toString());
    browse = new QPushButton(QString::fromUtf8("Browse…"));
    connect(browse, &QPushButton::clicked, this, &Settings::choose);
    imageRow->addWidget(path);
    imageRow->addWidget(browse);
    form->addRow(QStringLiteral("Image / GIF"), imageRow);
    light = new QSpinBox;
    light->setRange(1, 100);
    light->setSuffix(QStringLiteral("%"));
    light->setValue(store.value(QStringLiteral("brightness"), 50).toInt());
    form->addRow(QStringLiteral("Brightness"), light);
    drift = new QCheckBox(QStringLiteral("Slowly drift the image"));
    drift->setChecked(store.value(QStringLiteral("drift"), true).toBool());
    form->addRow(drift);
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
    connect(qApp, &QGuiApplication::screenAdded, this, [this] { screens(); });
    connect(qApp, &QGuiApplication::screenRemoved, this, [this] { screens(); });
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { finishAnalysis(); });
    QDBusConnection::systemBus().connect(QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1"),
                                         QStringLiteral("org.freedesktop.login1.Manager"), QStringLiteral("PrepareForSleep"),
                                         this, SLOT(sleeping(bool)));
    poll = new QTimer(this);
    connect(poll, &QTimer::timeout, this, [this] { tick(); });
    poll->start(500);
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
    for (auto it = boxes.cbegin(); it != boxes.cend(); ++it) v.screens[it.key()] = it.value()->isChecked();
    return v;
}

void Settings::changed() {
    const State v = values();
    const bool custom = v.style == QStringLiteral("Custom");
    for (QWidget* w : {static_cast<QWidget*>(path), static_cast<QWidget*>(browse), static_cast<QWidget*>(light),
                       static_cast<QWidget*>(drift)})
        w->setEnabled(custom);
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

void Settings::launch(const State& v, bool manualStart) {
    if (!overlays.isEmpty()) return;
    QList<QScreen*> targets;
    for (QScreen* screen : QApplication::screens())
        if (v.screens.value(screen->name())) targets << screen;
    if (targets.isEmpty()) return;
    QPixmap image;
    if (v.style == QStringLiteral("Custom")) {
        QImageReader reader(v.path);
        if (reader.supportsAnimation() && reader.canRead()) {
            movie = new QMovie(v.path, QByteArray(), this);
            connect(movie, &QMovie::frameChanged, this, [this] { frameChanged(); });
            connect(movie, &QMovie::finished, movie, &QMovie::start, Qt::QueuedConnection);
        } else {
            image = QPixmap::fromImage(reader.read());
            if (image.isNull() && manualStart) {
                warn(QStringLiteral("Select a readable image or GIF."));
                return;
            }
        }
    }
    QStringList names;
    for (QScreen* screen : targets) {
        auto* window = new Overlay(screen, v.style, v.brightness, v.drift, [this] { stop(); });
        overlays.append(window);
        window->showFullScreen();
        window->frame(image);
        names << screen->name();
    }
    overlays.first()->activateWindow();
    if (movie) movie->start();
    anchor = QCursor::pos();
    manual = manualStart;
    logLine(QStringLiteral("saver started on %1 (%2)").arg(names.join(QStringLiteral(", ")), manualStart ? QStringLiteral("manual") : QStringLiteral("idle")));
    started = now();
    poll->start(50);
    indicate();
}

void Settings::frameChanged() {
    if (!movie) return;
    for (Overlay* window : overlays) window->frame(movie->currentPixmap());
}

void Settings::stop() {
    if (movie) {
        movie->stop();
        movie->deleteLater();
        movie = nullptr;
    }
    for (Overlay* window : overlays) {
        window->hide();
        window->deleteLater();
    }
    if (!overlays.isEmpty()) {
        logLine(QStringLiteral("saver stopped"));
        poll->start(500);
    }
    overlays.clear();
    indicate();
}

void Settings::tick() {
    const double idleSeconds = idle ? idle->seconds() : -1;
    const bool haveIdle = idleSeconds >= 0;
    const double at = now();
    const bool automatic = !overlays.isEmpty() && !manual;
    const bool overdue = haveIdle && idleSeconds >= saved.timeout;
    if (saved.media && (automatic || (overlays.isEmpty() && overdue))) {
        if (at >= nextMediaCheck) {
            mediaActive = mediaPlaying();
            nextMediaCheck = at + 1;
        }
        if (mediaActive) {
            if (automatic) stop();
            return;
        }
    }
    if (overlays.isEmpty()) {
        if (overdue) launch(saved, false);
        return;
    }
    const QPoint pos = QCursor::pos();
    if (at - started < .5) anchor = pos;
    else if ((pos - anchor).manhattanLength() >= 4 || (haveIdle && idleSeconds < .12 && !QApplication::queryKeyboardModifiers()))
        stop();
}
