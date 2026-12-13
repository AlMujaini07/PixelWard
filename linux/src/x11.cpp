// X11 pieces live in their own file because Xlib's macros clash with Qt's names.
#include "pixelward.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/extensions/scrnsaver.h>

struct XIdle::Impl {
    Display* display = nullptr;
    Window root = 0;
    XScreenSaverInfo* info = nullptr;
};

XIdle::XIdle() : d(new Impl) {
    d->display = XOpenDisplay(nullptr);
    if (!d->display) return;
    int event, error;
    if (!XScreenSaverQueryExtension(d->display, &event, &error)) {
        XCloseDisplay(d->display);
        d->display = nullptr;
        return;
    }
    d->root = DefaultRootWindow(d->display);
    d->info = XScreenSaverAllocInfo();
    if (seconds() < 0) {
        XCloseDisplay(d->display);
        d->display = nullptr;
    }
}

XIdle::~XIdle() {
    if (d->info) XFree(d->info);
    if (d->display) XCloseDisplay(d->display);
    delete d;
}

bool XIdle::ok() const { return d->display != nullptr; }

double XIdle::seconds() {
    if (!d->display || !d->info) return -1;
    return XScreenSaverQueryInfo(d->display, d->root, d->info) ? d->info->idle / 1000.0 : -1;
}

// ------------------------------------------------------------------ global shortcut

static bool grabFailed;
static int grabError(Display*, XErrorEvent*) {
    grabFailed = true;
    return 0;
}

struct Shortcut::Impl {
    Display* display = nullptr;
    Window root = 0;
    QSocketNotifier* notifier = nullptr;
    unsigned code = 0, mods = 0;
    bool bound = false;
};

Shortcut::Shortcut(QObject* parent) : QObject(parent), d(new Impl) {
    d->display = XOpenDisplay(nullptr);
    if (!d->display) return;
    d->root = DefaultRootWindow(d->display);
    d->notifier = new QSocketNotifier(ConnectionNumber(d->display), QSocketNotifier::Read, this);
    connect(d->notifier, &QSocketNotifier::activated, this, &Shortcut::read);
}

Shortcut::~Shortcut() {
    if (d->notifier) d->notifier->setEnabled(false);
    if (d->display) XCloseDisplay(d->display);
    delete d;
}

bool Shortcut::bound() const { return d->bound; }

bool Shortcut::bind(const QString& text) {
    if (!d->display) return text.isEmpty();
    unsigned code = 0, mods = 0;
    bool want = false;
    if (!text.isEmpty()) {
        const QStringList parts = text.split('+');
        const QMap<QString, unsigned> masks{{"Ctrl", ControlMask}, {"Alt", Mod1Mask}, {"Shift", ShiftMask}, {"Meta", Mod4Mask}};
        const QString key = parts.last();
        static const QRegularExpression valid(QStringLiteral("^([A-Z0-9]|F([1-9]|1[0-9]|2[0-4]))$"));
        if (parts.size() < 2 || !valid.match(key).hasMatch()) return false;
        for (int i = 0; i + 1 < parts.size(); ++i) {
            if (!masks.contains(parts[i])) return false;
            mods |= masks[parts[i]];
        }
        code = XKeysymToKeycode(d->display, XStringToKeysym(key.toLatin1().constData()));
        if (!code) return false;
        want = true;
    }
    if (want == d->bound && code == d->code && mods == d->mods) return true;
    static const unsigned locks[4] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
    if (want) {
        grabFailed = false;
        auto previous = XSetErrorHandler(grabError);
        for (unsigned lock : locks)
            XGrabKey(d->display, code, mods | lock, d->root, False, GrabModeAsync, GrabModeAsync);
        XSync(d->display, False);
        XSetErrorHandler(previous);
        if (grabFailed) {
            for (unsigned lock : locks) XUngrabKey(d->display, code, mods | lock, d->root);
            XFlush(d->display);
            return false;
        }
    }
    if (d->bound)
        for (unsigned lock : locks) XUngrabKey(d->display, d->code, d->mods | lock, d->root);
    d->bound = want;
    d->code = code;
    d->mods = mods;
    XFlush(d->display);
    return true;
}

void Shortcut::read() {
    while (XPending(d->display)) {
        XEvent event;
        XNextEvent(d->display, &event);
        if (event.type == KeyPress) emit triggered();
    }
}

// ------------------------------------------------------------------ windows (for fullscreen and audio attribution)

static Display* sharedDisplay() {
    static Display* display = XOpenDisplay(nullptr);
    return display;
}
static int ignoreErrors(Display*, XErrorEvent*) { return 0; }

// Reads a 32-bit property into a list of unsigned longs (Xlib stores format-32 data as long).
static bool readProperty(Display* display, Window window, Atom property, Atom type, std::vector<unsigned long>* out) {
    Atom actual = 0;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(display, window, property, 0, 4096, False, type, &actual, &format, &count, &after, &data) != Success || !data)
        return false;
    const bool good = actual == type && format == 32;
    if (good) out->assign(reinterpret_cast<unsigned long*>(data), reinterpret_cast<unsigned long*>(data) + count);
    XFree(data);
    return good;
}

std::vector<ClientWindow> x11Windows() {
    std::vector<ClientWindow> result;
    Display* display = sharedDisplay();
    if (!display) return result;
    auto previous = XSetErrorHandler(ignoreErrors);
    const Window root = DefaultRootWindow(display);
    const Atom list = XInternAtom(display, "_NET_CLIENT_LIST", False), pidAtom = XInternAtom(display, "_NET_WM_PID", False),
               stateAtom = XInternAtom(display, "_NET_WM_STATE", False), fullAtom = XInternAtom(display, "_NET_WM_STATE_FULLSCREEN", False),
               hiddenAtom = XInternAtom(display, "_NET_WM_STATE_HIDDEN", False);
    std::vector<unsigned long> windows, value;
    if (readProperty(display, root, list, XA_WINDOW, &windows)) {
        for (unsigned long id : windows) {
            const Window window = static_cast<Window>(id);
            ClientWindow info;
            if (readProperty(display, window, pidAtom, XA_CARDINAL, &value) && !value.empty()) info.pid = static_cast<unsigned>(value[0]);
            bool hidden = false;
            if (readProperty(display, window, stateAtom, XA_ATOM, &value))
                for (unsigned long state : value) {
                    if (state == fullAtom) info.fullscreen = true;
                    if (state == hiddenAtom) hidden = true;
                }
            XWindowAttributes attributes;
            if (hidden || !XGetWindowAttributes(display, window, &attributes) || attributes.map_state != IsViewable) continue;
            Window child = 0;
            int x = 0, y = 0;
            XTranslateCoordinates(display, window, root, 0, 0, &x, &y, &child);
            info.rect = QRect(x, y, attributes.width, attributes.height);
            result.push_back(info);
        }
    }
    XSync(display, False);
    XSetErrorHandler(previous);
    return result;
}

QPoint x11ActiveCenter(bool* ok) {
    *ok = false;
    Display* display = sharedDisplay();
    if (!display) return QPoint();
    auto previous = XSetErrorHandler(ignoreErrors);
    const Window root = DefaultRootWindow(display);
    std::vector<unsigned long> value;
    QPoint center;
    if (readProperty(display, root, XInternAtom(display, "_NET_ACTIVE_WINDOW", False), XA_WINDOW, &value) && !value.empty() && value[0]) {
        const Window window = static_cast<Window>(value[0]);
        XWindowAttributes attributes;
        Window child = 0;
        int x = 0, y = 0;
        if (XGetWindowAttributes(display, window, &attributes)) {
            XTranslateCoordinates(display, window, root, 0, 0, &x, &y, &child);
            center = QPoint(x + attributes.width / 2, y + attributes.height / 2);
            *ok = true;
        }
    }
    XSync(display, False);
    XSetErrorHandler(previous);
    return center;
}
