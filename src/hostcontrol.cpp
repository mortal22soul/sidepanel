#include "hostcontrol.h"
#include "backend.h"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QProcess>
#include <QTimer>

namespace {
QString socketPath() {
    const auto runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    return runtime.isEmpty() ? QString() : runtime + "/sidepanel-host.sock";
}

QJsonObject exchange(const QJsonObject &request, int timeout = 1000) {
    QLocalSocket socket;
    socket.connectToServer(socketPath());
    if (!socket.waitForConnected(100))
        return {};
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    QElapsedTimer timer;
    timer.start();
    while (!socket.canReadLine() && socket.state() == QLocalSocket::ConnectedState &&
           timer.elapsed() < timeout)
        socket.waitForReadyRead(qMax(1, timeout - int(timer.elapsed())));
    return QJsonDocument::fromJson(socket.readLine(65536)).object();
}

bool dispatch(Backend &backend, const QJsonObject &request) {
    const auto action = request.value("action").toString();
    if (action == "status")
        return true;
    if (action == "start") {
        backend.setTouch(request.value("touch").toBool());
        return backend.start(request.value("address").toString(), request.value("touch").toBool());
    }
    if (action == "stop") {
        backend.setRemoteEnabled(false);
        backend.stop();
        return true;
    }
    if (action == "remote") {
        backend.setRemoteEnabled(request.value("enabled").toBool());
        return true;
    }
    if (action == "touch") {
        backend.setTouch(request.value("enabled").toBool());
        return true;
    }
    if (action == "hold") {
        backend.setHoldSeconds(request.value("seconds").toInt(45));
        return true;
    }
    if (action == "placement")
        return backend.setDisplayPosition(request.value("position").toString());
    if (action == "reference")
        return backend.setReference(request.value("monitor").toString());
    if (action == "approve" || action == "deny")
        return backend.decide(request.value("id").toString().toLatin1(), action == "approve");
    if (action == "revoke")
        return backend.revoke();
    if (action == "refresh") {
        backend.refreshNetworks();
        return true;
    }
    return false;
}
}

bool hostRunning() {
    return exchange({{"action", "status"}}, 250).value("ok").toBool();
}

bool ensureHost() {
    if (socketPath().isEmpty() || qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE"))
        return false;
    if (hostRunning())
        return true;
    QStringList args{"--user", "--quiet", "--collect", "--unit=sidepanel-host.service",
                     "--property=Type=exec", "--property=Restart=on-failure", "--property=RestartSec=2s",
                     "--property=UMask=0077", "--property=TimeoutStopSec=10s",
                     "--setenv=QT_QPA_PLATFORM=offscreen"};
    for (const auto *name : {"WAYLAND_DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE", "XDG_CONFIG_HOME"}) {
        const auto value = qEnvironmentVariable(name);
        if (!value.isEmpty())
            args.append(QStringLiteral("--setenv=%1=%2").arg(QString::fromLatin1(name), value));
    }
    args << QCoreApplication::applicationFilePath() << "--host";
    return QProcess::startDetached("systemd-run", args);
}

int runHost(Backend &backend) {
    const auto path = socketPath();
    if (path.isEmpty() || qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE"))
        return 1;

    QLockFile lock(path + ".lock");
    if (!lock.tryLock())
        return 1;
    QLocalServer control;
    control.setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(path);
    if (!control.listen(path) || !backend.serve())
        return 1;

    QObject::connect(&control, &QLocalServer::newConnection, &control, [&] {
        while (auto *socket = control.nextPendingConnection()) {
            socket->setReadBufferSize(8192);
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(8000, socket, &QLocalSocket::abort);
            const auto read = [&backend, socket] {
                if (!socket->canReadLine()) {
                    if (socket->bytesAvailable() >= 8192)
                        socket->abort();
                    return;
                }
                const auto request = QJsonDocument::fromJson(socket->readLine(8192)).object();
                const auto ok = dispatch(backend, request);
                auto state = backend.snapshot();
                state.insert("ok", ok);
                socket->write(QJsonDocument(state).toJson(QJsonDocument::Compact) + '\n');
                socket->disconnectFromServer();
            };
            QObject::connect(socket, &QLocalSocket::readyRead, socket, read);
            read();
        }
    });
    return QCoreApplication::exec();
}

HostControl::HostControl(QObject *parent) : QObject(parent) {
    ensureHost();
    command("status");
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] { command("status"); });
    timer->start(700);
}

bool HostControl::command(const QString &action, const QVariantMap &options) {
    auto request = QJsonObject::fromVariantMap(options);
    request.insert("action", action);
    const auto response = exchange(request, action == "status" ? 180 : 7000);
    const QJsonObject state = response.isEmpty()
        ? QJsonObject{{"state", "unavailable"}, {"status", tr("Sidepanel host is unavailable.")}}
        : response;
    if (state != m_state) {
        m_state = state;
        emit changed();
    }
    return response.value("ok").toBool();
}

void HostControl::refreshNetworks() {
    if (!command("refresh"))
        ensureHost();
}

void HostControl::copyLink() const {
    QGuiApplication::clipboard()->setText(m_state.value("url").toString());
}

void HostControl::copyDiagnostics() const {
    QGuiApplication::clipboard()->setText(m_state.value("diagnostics").toString());
}
