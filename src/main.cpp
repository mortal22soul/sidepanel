#include "backend.h"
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
        if (argument == "--listen" || argument.startsWith("--listen="))
            cli = true;
    }
    if (cli && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    std::signal(SIGINT, interrupt);
    std::signal(SIGTERM, interrupt);
    QGuiApplication app(argc, argv);
    app.setApplicationName("sidepanel");
    app.setOrganizationName("Sidepanel");
    app.setApplicationVersion("0.1.0");
    app.setDesktopFileName("sidepanel");
    app.setWindowIcon(QIcon::fromTheme("sidepanel"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QObject::tr("Use an iPad as a second Hyprland display."));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption listen("listen", QObject::tr("Start a session without opening a window."), "IPv4");
    const QCommandLineOption touch("touch", QObject::tr("Allow the paired viewer to use touch input."));
    parser.addOption(listen);
    parser.addOption(touch);
    parser.process(app);

    QTimer signalPoll;
    QObject::connect(&signalPoll, &QTimer::timeout, &app, [&] {
        if (interrupted)
            app.quit();
    });
    signalPoll.start(100);

    Backend backend;
    if (parser.isSet(listen)) {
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

    QQuickStyle::setStyle("Material");
    Theme theme;
    QQmlApplicationEngine engine;
    engine.addImageProvider("pairing", new PairingImage);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("initialTouch", parser.isSet(touch));
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    return app.exec();
}
