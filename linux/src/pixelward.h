// PixelWard for Linux desktops. The saver is a visual overlay, not a lock.
#pragma once
#include <QtDBus>
#include <QtNetwork>
#include <QtWidgets>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#ifndef PIXELWARD_VERSION
#define PIXELWARD_VERSION "dev"
#endif
#define PIXELWARD_SERVICE "io.github.AlMujaini07.PixelWard"

extern const QString kReleases;
extern const QString kService;
extern const QStringList kStyles;

// ---- logging, paths
void setupLog(bool enable);
void logLine(const QString& text);
QString autostartPath();

// ---- desktop signals: media, idle inhibitors, audio streams
QVariant dbusQuery(const QString& service, const QString& path, const QString& iface, const QString& method,
                   const QVariantList& args = {});
bool mprisPlaying();
bool inhibited();                       // a GNOME session idle inhibitor is held
bool parseStreams(const QString& text); // `pactl list sink-inputs` shows an unmuted, uncorked stream
bool audioPlaying();
bool mediaPlaying();

// ---- burn-in estimate and release metadata
QString estimate(const QString& path, int brightness, bool drift, const std::vector<double>& ratios);
struct Sums { QString version, digest, name; };
bool parseSums(const QString& text, Sums* out);
std::vector<int> versionKey(const QString& version);

// ---- idle sources (seconds, or a negative number when unavailable)
class IdleSource {
public:
    virtual ~IdleSource() = default;
    virtual double seconds() = 0;
};
class MutterIdle : public IdleSource {
public:
    double seconds() override;
};
class XIdle : public IdleSource {
public:
    XIdle();
    ~XIdle() override;
    bool ok() const;
    double seconds() override;
private:
    struct Impl;
    Impl* d;
};

// Grabs only the chosen chord, with or without Caps Lock and Num Lock.
class Shortcut : public QObject {
    Q_OBJECT
public:
    explicit Shortcut(QObject* parent = nullptr);
    ~Shortcut() override;
    bool bind(const QString& text);
    bool bound() const;
signals:
    void triggered();
private slots:
    void read();
private:
    struct Impl;
    Impl* d;
};

// ---- updates: one reply per object, bound-method connections only
class Download : public QObject {
    Q_OBJECT
public:
    Download(QObject* parent, QNetworkReply* reply, qint64 limit, std::function<void(const QByteArray&, bool, bool)> done);
private slots:
    void progress(qint64 got, qint64 total);
    void finished();
private:
    QNetworkReply* reply;
    qint64 limit;
    std::function<void(const QByteArray&, bool, bool)> done;   // data, ok, notFound
};

class Updater : public QObject {
    Q_OBJECT
public:
    explicit Updater(QWidget* owner);
    std::function<void(const QString&)> notify;
    std::function<bool(const QString&)> ask;
    std::function<void(const QString& path, const QString& folder)> install;
    std::function<bool()> unsaved;
    bool busy = false;
    void check();
    void finish(const QString& text = QString());
private:
    void get(const QString& url, qint64 limit, std::function<void(const QByteArray&, bool, bool)> done);
    void listed(const QByteArray& data, bool ok, bool missing);
    void downloaded(const QByteArray& package, bool ok, const QString& digest, const QString& name);
    void installPackage(const QString& path, const QString& folder);
    QWidget* owner;
    QNetworkAccessManager* net;
};

// ---- the saver window
class Overlay : public QWidget {
    Q_OBJECT
public:
    Overlay(QScreen* screen, const QString& style, int brightness, bool drift, std::function<void()> stop);
    void frame(const QPixmap& pixmap);
    QPixmap image;
protected:
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent*) override { stopFn(); }
    void wheelEvent(QWheelEvent*) override { stopFn(); }
    void paintEvent(QPaintEvent*) override;
private:
    struct Star { double x, y, speed; };
    std::function<void()> stopFn;
    QString styleName;
    int brightness;
    bool drift;
    std::vector<Star> stars;
    QElapsedTimer clock;
    QTimer* timer;
};

// ---- settings window and controller
struct State {
    int timeout = 300;
    QString style = QStringLiteral("Black");
    bool media = true, startup = false;
    QString hotkey, path;
    int brightness = 50;
    bool drift = true;
    QMap<QString, bool> screens;
    bool operator==(const State& o) const {
        return timeout == o.timeout && style == o.style && media == o.media && startup == o.startup &&
               hotkey == o.hotkey && path == o.path && brightness == o.brightness && drift == o.drift &&
               screens == o.screens;
    }
    bool operator!=(const State& o) const { return !(*this == o); }
};

struct Inputs {
    QString path;
    int brightness;
    bool drift;
    std::vector<double> ratios;
    bool operator==(const Inputs& o) const {
        return path == o.path && brightness == o.brightness && drift == o.drift && ratios == o.ratios;
    }
    bool operator!=(const Inputs& o) const { return !(*this == o); }
};

class Analysis : public QThread {
public:
    Analysis(const Inputs& in, QObject* parent) : QThread(parent), inputs(in) {}
    Inputs inputs;
    QString result;
protected:
    void run() override { result = estimate(inputs.path, inputs.brightness, inputs.drift, inputs.ratios); }
};

class Settings : public QWidget {
    Q_OBJECT
public:
    Settings();
    ~Settings() override;
    State values() const;
    void launch(const State& v, bool manual);
    void tick();
    void save();
    void pickStyle(const QString& name);
    void screens();
    void finishAnalysis();

    QSettings store{QStringLiteral("PixelWard"), QStringLiteral("PixelWard")};
    State saved;
    QList<Overlay*> overlays;
    QMovie* movie = nullptr;
    std::unique_ptr<IdleSource> idle;
    Shortcut* shortcut = nullptr;
    Updater* updates;
    double nextMediaCheck = 0;
    QSpinBox *timeout, *light;
    QCheckBox *media, *startup, *drift;
    QKeySequenceEdit* hotkey;
    QComboBox* styleBox;
    QLineEdit* path;
    QLabel *risk, *hint = nullptr;
    QPushButton *applyButton, *preview, *browse;
    QSystemTrayIcon* tray;
    QAction* toggleAction;
    QMap<QString, QAction*> styleActions;
    QMap<QString, QCheckBox*> boxes;
    std::function<void(const QString&)> warn;

public slots:
    void toggle();
    void restore();
    void stop();
    void sleeping(bool starting);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void changed();
    void analyze();
    void showAnalysis();
    void choose();
    void indicate();
    void frameChanged();
    double now() const { return clock.elapsed() / 1000.0; }

    QVBoxLayout* monitors;
    QPushButton* quitButton;
    QTimer *poll = nullptr, *debounce = nullptr;
    Analysis* analysis = nullptr;
    std::optional<Inputs> pending;
    QIcon iconIdle, iconActive;
    QElapsedTimer clock;
    bool mediaActive = false, manual = false;
    double started = 0;
    QPoint anchor;
};

// D-Bus entry points for `pixelward --toggle` and a second launch.
class Commands : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.AlMujaini07.PixelWard")
public:
    explicit Commands(Settings* settings) : QObject(settings), settings(settings) {}
public slots:
    void toggle() { settings->toggle(); }
    void restore() { settings->restore(); }
private:
    Settings* settings;
};
