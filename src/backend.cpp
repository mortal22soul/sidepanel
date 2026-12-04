#include "backend.h"

#include <QClipboard>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <qrencode.h>
#include <algorithm>
#include <cstring>

namespace {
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
    refreshNetworks();
}

Backend::~Backend() {
    stop();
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
            const QVariantMap choice{{"address", address}, {"label", label}};
            if (usb)
                usbChoices.append(choice);
            else if (ethernet || interface.type() == QNetworkInterface::Wifi)
                choices.prepend(choice);
            else
                choices.append(choice);
        }
    }
    m_networks = usbChoices + choices;
    emit networksChanged();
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

bool Backend::applyDisplayPosition(const QString &position) const {
    const auto rule = QStringLiteral("hl.monitor({output='%1',mode='1280x960@60',position='%2',scale=1})")
                          .arg(m_output, hyprlandPosition(position));
    return hyprctl({"eval", rule});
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

    const auto name = QStringLiteral("sidepanel-%1").arg(QRandomGenerator::system()->generate(), 8, 16, QLatin1Char('0'));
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
}

void Backend::stop() {
    m_stopping = true;
    m_tick.stop();
    m_viewer.stop();
    m_connected = false;
    stopEncoder();
    m_capture.close();
    m_pixels.clear();
    m_status.clear();
    m_touchUnavailable = false;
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
