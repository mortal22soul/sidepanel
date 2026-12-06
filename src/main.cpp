#include "backend.h"
#include "hostcontrol.h"
#include "theme.h"

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <csignal>
#include <cstdio>

namespace {
volatile std::sig_atomic_t interrupted = 0;

void interrupt(int) {
    interrupted = 1;
}
}

int main(int argc, char *argv[]) {
    bool cli = false;
    for (int i = 1; i < argc; ++i) {
        const QByteArrayView argument(argv[i]);
        if (argument == "--host" || argument == "--ensure-host" || argument == "--listen" || argument.startsWith("--listen="))
            cli = true;
    }
    if (cli && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    std::signal(SIGINT, interrupt);
    std::signal(SIGTERM, interrupt);
    QGuiApplication app(argc, argv);
    app.setApplicationName("sidepanel");
    app.setOrganizationName("Sidepanel");
    app.setApplicationVersion("0.2.0");
    app.setDesktopFileName("sidepanel");
    app.setWindowIcon(QIcon::fromTheme("sidepanel"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QObject::tr("Use an iPad as a second Hyprland display."));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption listen("listen", QObject::tr("Start a session without opening a window."), "IPv4");
    const QCommandLineOption touch("touch", QObject::tr("Allow the paired viewer to use touch input."));
    const QCommandLineOption host("host", QObject::tr("Run the desktop host service."));
    const QCommandLineOption ensure("ensure-host", QObject::tr("Start the host service for this login."));
    parser.addOption(host);
    parser.addOption(ensure);
    parser.addOption(listen);
    parser.addOption(touch);
    parser.process(app);

    QTimer signalPoll;
    QObject::connect(&signalPoll, &QTimer::timeout, &app, [&] {
        if (interrupted)
            app.quit();
    });
    signalPoll.start(100);

    if (parser.isSet(ensure))
        return ensureHost() ? 0 : 1;
    if (parser.isSet(host)) {
        Backend backend;
        return runHost(backend);
    }
    if (parser.isSet(listen)) {
        if (hostRunning()) {
            std::fprintf(stderr, "%s\n", qPrintable(QObject::tr(
                "Stop the Sidepanel background host before starting a standalone session. "
                "Run ‘systemctl --user stop sidepanel-host.service’ and try again.")));
            return 1;
        }
        Backend backend;
        if (!backend.start(parser.value(listen), parser.isSet(touch))) {
            std::fprintf(stderr, "%s\n", qPrintable(backend.status()));
            return 1;
        }
        std::puts(qPrintable(backend.url()));
        if (!backend.pairingCode().isEmpty())
            std::printf("Setup code: %s\n", qPrintable(backend.pairingCode()));
        std::fflush(stdout);
        QObject::connect(&backend, &Backend::sessionFailed, &app, [&] {
            std::fprintf(stderr, "%s\n", qPrintable(backend.status()));
            app.exit(1);
        });
        return app.exec();
    }

    HostControl backend;
    QQuickStyle::setStyle("Material");
    Theme theme;
    QQmlApplicationEngine engine;
    engine.addImageProvider("pairing", new PairingImage);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("theme", &theme);
    if (parser.isSet(touch))
        backend.command("touch", {{"enabled", true}});
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    return app.exec();
}
