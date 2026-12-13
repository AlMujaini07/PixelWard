#include "pixelward.h"

#include <cstdio>

int main(int argc, char** argv) {
    QStringList args;
    for (int i = 1; i < argc; ++i) args << QString::fromLocal8Bit(argv[i]);
    if (args.contains(QStringLiteral("--version"))) {
        std::printf("PixelWard %s\n", PIXELWARD_VERSION);
        return 0;
    }
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("PixelWard"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("pixelward"),
                                       QIcon::fromTheme(QStringLiteral("preferences-desktop-screensaver"),
                                                        app.style()->standardIcon(QStyle::SP_ComputerIcon))));
    setupLog(args.contains(QStringLiteral("--debug")) || qEnvironmentVariable("PIXELWARD_DEBUG") == QStringLiteral("1"));
    QDBusConnection bus = QDBusConnection::sessionBus();
    const bool toggle = args.contains(QStringLiteral("--toggle"));
    if (bus.isConnected() && !bus.registerService(kService)) {
        // Another instance owns the service: hand the request over and exit.
        bus.call(QDBusMessage::createMethodCall(kService, QStringLiteral("/PixelWard"), kService,
                                                toggle ? QStringLiteral("toggle") : QStringLiteral("restore")),
                 QDBus::Block, 2000);
        return 0;
    }
    Settings settings;
    auto* commands = new Commands(&settings);
    bus.registerObject(QStringLiteral("/PixelWard"), commands, QDBusConnection::ExportAllSlots);
    if (args.contains(QStringLiteral("--background")) || toggle) {
        if (!settings.tray->isVisible()) settings.showMinimized();
    } else {
        settings.show();
    }
    if (toggle) QTimer::singleShot(0, &settings, &Settings::toggle);
    return app.exec();
}
