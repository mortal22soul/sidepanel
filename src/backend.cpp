#include "backend.h"

#include <QClipboard>
#include <QFileInfo>
#include <QFile>
#include <QGuiApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QDir>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <qrencode.h>
#include <algorithm>
#include <cstring>
#include <utility>

namespace {
QString ipadUsbStatus() {
    const QDir usb("/sys/bus/usb/devices");
    const auto entries = usb.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    bool attached = false;
    bool primaryInterface = false;
    bool primaryHasAddress = false;
    for (const auto &device : entries) {
        QFile vendor(usb.filePath(device + "/idVendor"));
        QFile product(usb.filePath(device + "/product"));
        if (!vendor.open(QIODevice::ReadOnly) || vendor.read(8).trimmed() != "05ac" ||
            !product.open(QIODevice::ReadOnly) || !product.read(80).contains("iPad"))
            continue;
        attached = true;
        for (const auto &entry : entries) {
            if (!entry.startsWith(device + ':'))
                continue;
            const auto path = usb.filePath(entry);
            const QFileInfo driver(path + "/driver");
            QFile index(path + "/bInterfaceNumber");
            if (QFileInfo(driver.symLinkTarget()).fileName() != "cdc_ncm" ||
                !index.open(QIODevice::ReadOnly) || index.read(8).trimmed() != "02")
                continue;
            for (const auto &net : QDir(path + "/net").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                primaryInterface = true;
                for (const auto &address : QNetworkInterface::interfaceFromName(net).addressEntries()) {
                    if (address.ip().protocol() == QAbstractSocket::IPv4Protocol)
                        primaryHasAddress = true;
                }
            }
        }
    }
    if (attached && !primaryInterface)
        return QObject::tr("iPad detected on USB. Check device trust, usbmuxd mode 3, and the Linux CDC NCM driver.");
    if (primaryInterface && !primaryHasAddress)
        return QObject::tr("The iPad USB network interface has no IPv4 address. Configure the host address and DHCP.");
    return {};
}

QString hyprlandPosition(const QString &position) {
    if (position == "above")
        return QStringLiteral("auto-up");
    if (position == "below")
        return QStringLiteral("auto-down");
    if (position == "left")
        return QStringLiteral("auto-left");
    if (position == "right")
        return QStringLiteral("auto-right");
    return {};
}
}

Backend::Backend(QObject *parent) : QObject(parent) {
    const auto savedPosition = QSettings().value("displayPosition").toString();
    if (!hyprlandPosition(savedPosition).isEmpty())
        m_displayPosition = savedPosition;

    // FFmpeg must release inherited WebRTC sockets so a reconnect can reuse the video port.
    m_encoder.setUnixProcessParameters({.flags = QProcess::UnixProcessFlag::CloseFileDescriptors,
                                        .lowestFileDescriptorToClose = 3});
    m_tick.setTimerType(Qt::PreciseTimer);
    m_tick.setInterval(33);
    connect(&m_tick, &QTimer::timeout, this, &Backend::tick);
    connect(&m_capture, &Capture::frame, this, [this](QByteArrayView pixels) {
        m_pixels.resize(pixels.size());
        std::memcpy(m_pixels.data(), pixels.data(), pixels.size());
    });
    connect(&m_capture, &Capture::failed, this, [this](const QString &message) {
        if (!m_output.isEmpty())
            fail(message);
    }, Qt::QueuedConnection);
    connect(&m_encoder, &QProcess::readyReadStandardOutput, this, &Backend::readVideo);
    connect(&m_encoder, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        if (m_connected && !m_stopping)
            fail(tr("FFmpeg stopped encoding the display. %1")
                    .arg(QString::fromUtf8(m_encoder.readAllStandardError()).trimmed()));
    });
    connect(&m_encoder, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && !m_stopping)
            fail(tr("Could not start FFmpeg."));
    });
    const QSettings settings;
    m_reference = settings.value("referenceMonitor").toString();
    m_remoteEnabled = settings.value("remoteStarts", true).toBool();
    m_allowTouch = settings.value("allowTouch", false).toBool();
    m_holdSeconds = qBound(0, settings.value("holdSeconds", 45).toInt(), 120);
    refreshNetworks();
}

Backend::~Backend() {
    stop();
}

bool Backend::serve() {
    if (!m_viewer.listen([this](QString address, QByteArray credential) {
        QMetaObject::invokeMethod(this, [this, address, credential] { requestDisplay(address, credential); },
                                  Qt::QueuedConnection);
    }))
        return false;
    m_viewer.setRemoteEnabled(m_remoteEnabled);
    for (const auto &entry : monitors()) {
        const auto name = entry.toMap().value("name").toString();
        if (QRegularExpression("^sidepanel-host-[a-f0-9]{8}$").match(name).hasMatch())
            hyprctl({"output", "remove", name});
    }
    auto maintain = [this] {
        const auto socket = QStringLiteral("%1/hypr/%2/.socket.sock")
            .arg(qEnvironmentVariable("XDG_RUNTIME_DIR"), qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE"));
        if (!QFileInfo::exists(socket)) {
            QCoreApplication::quit();
            return;
        }
        refreshNetworks();
        const auto available = monitors();
        if (available.isEmpty()) {
            // A compositor killed abruptly can leave its socket pathname behind.
            QLocalSocket compositor;
            compositor.connectToServer(socket);
            if (!compositor.waitForConnected(100) &&
                (compositor.error() == QLocalSocket::ConnectionRefusedError ||
                 compositor.error() == QLocalSocket::ServerNotFoundError)) {
                QCoreApplication::quit();
                return;
            }
        }
        QStringList names;
        for (const auto &entry : available) {
            const auto name = entry.toMap().value("name").toString();
            if (!name.startsWith("sidepanel-"))
                names.append(name);
        }
        m_monitorNames = std::move(names);
        for (const auto &entry : available) {
            const auto monitor = entry.toMap();
            if (monitor.value("name").toString() != m_output)
                continue;
            const auto width = monitor.value("width").toInt();
            const auto height = monitor.value("height").toInt();
            const auto refresh = qRound(monitor.value("refreshRate").toDouble());
            if (width > 0 && height > 0 && refresh > 0)
                m_outputMode = QStringLiteral("%1×%2 @ %3 Hz").arg(width).arg(height).arg(refresh);
            break;
        }
        const auto address = m_viewer.address();
        const bool addressAvailable = address.isEmpty() || QHostAddress(address).isLoopback() ||
            std::any_of(m_networks.cbegin(), m_networks.cend(), [&](const QVariant &entry) {
                return entry.toMap().value("address").toString() == address;
            });
        m_viewer.expirePeer(addressAvailable);
        m_viewer.advertise(addresses());
        if (!m_remoteOutput || m_viewer.hasPeer()) {
            m_idle.invalidate();
        } else if (!m_idle.isValid()) {
            m_idle.start();
        } else if (m_idle.elapsed() >= m_holdSeconds * 1000) {
            stop();
        }
        emit changed();
    };
    connect(&m_maintenance, &QTimer::timeout, this, maintain);
    maintain();
    m_maintenance.start(1000);
    return true;
}

QStringList Backend::addresses() const {
    QStringList result;
    QSet<QString> interfaces;
    for (const auto &entry : m_networks) {
        const auto choice = entry.toMap();
        if (interfaces.contains(choice["name"].toString()))
            continue;
        interfaces.insert(choice["name"].toString());
        result.append(choice["address"].toString());
    }
    return result;
}

void Backend::requestDisplay(const QString &address, const QByteArray &credential) {
    if (!m_remoteEnabled || !m_viewer.authorizes(credential) || m_viewer.hasPeer())
        return;
    if (!m_output.isEmpty()) {
        if (m_viewer.address() != address && !m_viewer.start(address, m_capture.touchAvailable()))
            m_viewer.setError(tr("The viewer could not switch interfaces."));
        return;
    }
    if (start(address, m_allowTouch)) {
        m_remoteOutput = true;
        m_idle.start();
    } else {
        m_viewer.setError(m_status);
    }
}

void Backend::setRemoteEnabled(bool enabled) {
    m_remoteEnabled = enabled;
    m_viewer.setRemoteEnabled(enabled);
    QSettings().setValue("remoteStarts", enabled);
    emit changed();
}

void Backend::setHoldSeconds(int seconds) {
    m_holdSeconds = qBound(0, seconds, 120);
    QSettings().setValue("holdSeconds", m_holdSeconds);
    emit changed();
}

void Backend::setTouch(bool touch) {
    m_allowTouch = touch;
    QSettings().setValue("allowTouch", touch);
    emit changed();
}

bool Backend::revoke() {
    if (!m_viewer.revoke())
        return false;
    if (m_remoteOutput)
        stop();
    emit changed();
    return true;
}

QJsonObject Backend::snapshot() const {
    const auto address = m_viewer.address();
    const auto route = m_viewer.route();
    QString transport;
    for (const auto &entry : m_networks) {
        const auto choice = entry.toMap();
        if (!route.isEmpty() && route == choice["address"].toString())
            transport = choice["usb"].toBool() ? "USB Ethernet" : choice["name"].toString();
    }
    const auto state = m_output.isEmpty() ? (m_status.isEmpty() ? "idle" : "failed") :
        (m_connected ? (m_frame.isValid() ? "playing" : "waiting for frames") :
            (m_viewer.hasPeer() ? "negotiating" : "active"));
    const auto outputMode = m_output.isEmpty() ? tr("none")
        : (m_outputMode.isEmpty() ? QStringLiteral("1280×960 @ 60 Hz") : m_outputMode);
    const auto diagnostics = tr("Host: %1\nInterface: %2\nMedia route: %3\nOutput: %4\nEncoder: %5\nEncoded FPS: %6")
        .arg(state, address, transport, outputMode,
             m_connected ? QStringLiteral("H.264 (x264)") : tr("idle"), QString::number(m_fps));
    const auto usbStatus = ipadUsbStatus();
    const auto pairedDevice = m_viewer.pairedDevice();
    return {{"url", url()}, {"usbStatus", usbStatus}, {"code", pairingCode()}, {"state", state}, {"status", status()},
            {"connected", connected()}, {"position", displayPosition()}, {"reference", m_reference},
            {"networks", QJsonArray::fromVariantList(m_networks)},
            {"paired", !pairedDevice.isEmpty()}, {"pairedDevice", pairedDevice}, {"pending", m_viewer.pending()}, {"remote", m_remoteEnabled},
            {"hold", m_holdSeconds}, {"monitors", QJsonArray::fromStringList(m_monitorNames)}, {"touch", m_allowTouch}, {"diagnostics", diagnostics}};
}

void Backend::refreshNetworks() {
    QVariantList choices;
    QVariantList usbChoices;
    for (const auto &interface : QNetworkInterface::allInterfaces()) {
        const auto flags = interface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack))
            continue;
        for (const auto &entry : interface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol)
                continue;
            const auto address = entry.ip().toString();
            const bool ethernet = interface.type() == QNetworkInterface::Ethernet;
            const auto device = QFileInfo("/sys/class/net/" + interface.name() + "/device").canonicalFilePath();
            const bool usb = ethernet && device.contains("/usb");
            const auto label = usb ? tr("USB Ethernet · %1").arg(address)
                                   : tr("%1 · %2").arg(interface.humanReadableName(), address);
            const QVariantMap choice{{"address", address}, {"label", label}, {"name", interface.name()}, {"usb", usb}};
            if (usb)
                usbChoices.append(choice);
            else if (ethernet || interface.type() == QNetworkInterface::Wifi)
                choices.prepend(choice);
            else
                choices.append(choice);
        }
    }
    const auto all = usbChoices + choices;
    if (m_networks != all) {
        m_networks = all;
        emit networksChanged();
    }
}

bool Backend::hyprctl(const QStringList &args) const {
    QProcess process;
    process.start("hyprctl", args);
    if (!process.waitForFinished(2000)) {
        process.kill();
        process.waitForFinished(500);
        return false;
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0 &&
           process.readAllStandardOutput().trimmed() == "ok";
}

QVariantList Backend::monitors() const {
    QProcess process;
    process.start("hyprctl", {"-j", "monitors"});
    if (!process.waitForFinished(850))
        return {};
    return QJsonDocument::fromJson(process.readAllStandardOutput()).array().toVariantList();
}

bool Backend::applyDisplayPosition(const QString &position) const {
    const auto apply = [this](const QString &offset) {
        const auto rule = QStringLiteral("hl.monitor({output='%1',mode='1280x960@60',position='%2',scale=1})")
                              .arg(m_output, offset);
        return hyprctl({"eval", rule});
    };
    const auto automatic = hyprlandPosition(position);
    if (m_reference.isEmpty())
        return apply(automatic);

    QVariantMap reference;
    qsizetype physicalCount = 0;
    for (const auto &entry : monitors()) {
        const auto monitor = entry.toMap();
        const auto name = monitor["name"].toString();
        if (name.startsWith("sidepanel-"))
            continue;
        ++physicalCount;
        if (name == m_reference)
            reference = monitor;
    }
    // A single reference already anchors Hyprland's automatic layout. An
    // explicit coordinate would move that monitor when it also uses auto.
    if (reference.isEmpty() || physicalCount <= 1)
        return apply(automatic);
    const auto rotation = reference["transform"].toInt() % 2;
    const auto scale = qMax(0.1, reference["scale"].toDouble());
    const auto width = qRound(reference[rotation ? "height" : "width"].toDouble() / scale);
    const auto height = qRound(reference[rotation ? "width" : "height"].toDouble() / scale);
    const auto referenceX = reference["x"].toInt();
    const auto referenceY = reference["y"].toInt();
    const auto x = referenceX + (position == "right" ? width : position == "left" ? -1280 : 0);
    const auto y = referenceY + (position == "below" ? height : position == "above" ? -960 : 0);
    if (!apply(QStringLiteral("%1x%2").arg(x).arg(y)))
        return false;
    // An explicitly placed output can reflow automatically configured
    // monitors. Restore automatic placement if the reference moved.
    for (const auto &entry : monitors()) {
        const auto monitor = entry.toMap();
        if (monitor["name"].toString() == m_reference &&
            (monitor["x"].toInt() != referenceX || monitor["y"].toInt() != referenceY))
            return apply(automatic);
    }
    return true;
}

bool Backend::setReference(const QString &reference) {
    if (reference.size() > 128 || reference.contains(QChar::Null))
        return false;
    const auto previous = std::exchange(m_reference, reference);
    if (!m_output.isEmpty() && !applyDisplayPosition(m_displayPosition)) {
        m_reference = previous;
        return false;
    }
    QSettings().setValue("referenceMonitor", m_reference);
    return true;
}

bool Backend::setDisplayPosition(const QString &position) {
    if (hyprlandPosition(position).isEmpty())
        return false;
    if (!m_output.isEmpty() && !applyDisplayPosition(position)) {
        m_status = tr("Hyprland could not move the iPad display.");
        emit changed();
        return false;
    }
    m_displayPosition = position;
    QSettings().setValue("displayPosition", m_displayPosition);
    emit displayPositionChanged();
    if (!m_output.isEmpty()) {
        m_status = m_touchUnavailable ? tr("Touch input is unavailable in this Hyprland session.") : QString();
        emit changed();
    }
    return true;
}

bool Backend::start(const QString &address, bool touch) {
    if (!url().isEmpty())
        return true;
    if (qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE") ||
        QStandardPaths::findExecutable("hyprctl").isEmpty()) {
        fail(tr("Start Sidepanel inside a Hyprland session."));
        return false;
    }
    if (QStandardPaths::findExecutable("ffmpeg").isEmpty()) {
        fail(tr("Install FFmpeg to stream the display."));
        return false;
    }
    if (address.isEmpty() || !QNetworkInterface::allAddresses().contains(QHostAddress(address))) {
        fail(tr("Select an available network interface."));
        return false;
    }

    const auto name = (m_maintenance.isActive() ? QStringLiteral("sidepanel-host-%1")
                                               : QStringLiteral("sidepanel-%1")).arg(QRandomGenerator::system()->generate(), 8, 16, QLatin1Char('0'));
    if (!hyprctl({"output", "create", "headless", name})) {
        fail(tr("Hyprland could not create a virtual display."));
        return false;
    }
    m_output = name;
    if (!applyDisplayPosition(m_displayPosition)) {
        fail(tr("Hyprland could not configure the virtual display."));
        return false;
    }
    auto capture = m_capture.open(name, touch);
    // The Lua command acknowledges the rule before the compositor publishes the new mode.
    for (int attempt = 0; attempt < 12 && capture == Capture::OpenResult::OutputPending; ++attempt) {
        QThread::msleep(25);
        capture = m_capture.open(name, touch);
    }
    if (capture != Capture::OpenResult::Ready) {
        fail(capture == Capture::OpenResult::OutputPending
                 ? tr("Hyprland did not activate the virtual display mode.")
                 : tr("Could not capture the virtual display. Check Hyprland's screen capture permissions."));
        return false;
    }
    if (!m_viewer.start(address, m_capture.touchAvailable())) {
        fail(tr("Could not open the viewer on %1, port %2.").arg(address).arg(Viewer::Port));
        return false;
    }

    m_touchUnavailable = touch && !m_capture.touchAvailable();
    m_status = m_touchUnavailable ? tr("Touch input is unavailable in this Hyprland session.") : QString();
    m_outputMode = QStringLiteral("1280×960 @ 60 Hz");
    m_tick.start();
    emit changed();
    return true;
}

void Backend::stopEncoder() {
    if (m_encoder.state() != QProcess::NotRunning) {
        m_encoder.kill();
        m_encoder.waitForFinished(1000);
    }
    m_video.clear();
    m_clock.invalidate();
    m_rateWindow.invalidate();
    m_frame.invalidate();
    m_frames = m_fps = 0;
}

void Backend::stop() {
    m_stopping = true;
    m_tick.stop();
    m_capture.sendTouch({TouchEvent::Kind::Cancel});
    m_viewer.stop();
    m_remoteOutput = false;
    m_idle.invalidate();
    m_connected = false;
    stopEncoder();
    m_capture.close();
    m_pixels.clear();
    m_status.clear();
    m_touchUnavailable = false;
    m_outputMode.clear();
    if (!m_output.isEmpty()) {
        if (!hyprctl({"output", "remove", m_output}))
            m_status = tr("Hyprland could not remove %1.").arg(m_output);
        m_output.clear();
    }
    m_stopping = false;
    emit changed();
}

void Backend::fail(const QString &message) {
    stop();
    if (m_status.isEmpty())
        m_status = message;
    else
        m_status = message + " " + m_status;
    emit changed();
    emit sessionFailed();
}

void Backend::copyLink() const {
    QGuiApplication::clipboard()->setText(url());
}

void Backend::tick() {
    for (const auto &event : m_viewer.takeTouchEvents())
        m_capture.sendTouch(event);
    const bool viewerConnected = m_viewer.connected();
    if (viewerConnected != m_connected) {
        m_connected = viewerConnected;
        if (m_connected) {
            m_clock.start();
            m_rateWindow.start();
            m_encoder.start("ffmpeg", {
                "-hide_banner", "-loglevel", "error", "-filter_threads", "1",
                "-f", "rawvideo", "-pix_fmt", "bgra", "-video_size", "1280x960",
                "-framerate", "30", "-i", "pipe:0", "-an",
                "-c:v", "libx264", "-threads", "3", "-preset", "ultrafast",
                "-tune", "zerolatency", "-pix_fmt", "yuv420p", "-profile:v", "baseline",
                "-level:v", "4.0", "-crf", "23", "-maxrate", "5M", "-bufsize", "2M",
                "-g", "30", "-x264-params", "aud=1:repeat-headers=1",
                "-flush_packets", "1", "-f", "h264", "pipe:1"
            });
        } else {
            stopEncoder();
        }
        emit changed();
    }
    if (!m_connected)
        return;

    if ((m_frame.isValid() ? m_frame.elapsed() : m_clock.elapsed()) > 6000) {
        fail(tr("No encoded frames arrived. Check capture permissions and reconnect."));
        m_viewer.setError(m_status);
        return;
    }
    // Keep one raw frame at most in Qt's pipe queue when the encoder is busy.
    if (!m_pixels.isEmpty() && m_encoder.state() == QProcess::Running &&
        m_encoder.bytesToWrite() == 0)
        m_encoder.write(m_pixels);
    m_capture.request();
}

void Backend::readVideo() {
    const auto data = m_encoder.readAllStandardOutput();
    if (m_stopping || !m_clock.isValid())
        return;
    m_video.append(data);

    // x264 places a four-byte Annex B start code and an AUD before each picture.
    static const auto delimiter = QByteArray::fromHex("0000000109");
    auto nextFrame = m_video.indexOf(delimiter, delimiter.size());
    while (nextFrame >= 0) {
        m_viewer.sendFrame(QByteArrayView(m_video).first(nextFrame), m_clock.elapsed());
        m_frame.start();
        ++m_frames;
        if (m_rateWindow.elapsed() >= 1000) {
            m_fps = qRound(1000.0 * m_frames / m_rateWindow.restart());
            m_frames = 0;
        }
        m_video.remove(0, nextFrame);
        nextFrame = m_video.indexOf(delimiter, delimiter.size());
    }
}

QImage PairingImage::requestImage(const QString &id, QSize *size, const QSize &) {
    const auto link = QUrl::fromPercentEncoding(id.toLatin1()).toLatin1();
    const std::unique_ptr<QRcode, decltype(&QRcode_free)> code(
        QRcode_encodeString8bit(link.constData(), 0, QR_ECLEVEL_M), QRcode_free);
    if (!code)
        return {};
    constexpr int border = 4;
    constexpr int pixelsPerModule = 6;
    const int extent = (code->width + 2 * border) * pixelsPerModule;
    QImage image(extent, extent, QImage::Format_RGB32);
    image.fill(Qt::white);
    for (int y = 0; y < code->width; ++y) {
        for (int x = 0; x < code->width; ++x) {
            if (!(code->data[y * code->width + x] & 1))
                continue;
            for (int row = 0; row < pixelsPerModule; ++row) {
                auto *start = reinterpret_cast<QRgb *>(image.scanLine((y + border) * pixelsPerModule + row));
                std::fill_n(start + (x + border) * pixelsPerModule, pixelsPerModule, qRgb(0, 0, 0));
            }
        }
    }
    if (size)
        *size = image.size();
    return image;
}
