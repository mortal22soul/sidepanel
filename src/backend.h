#pragma once

#include "capture.h"
#include "viewer.h"

#include <QElapsedTimer>
#include <QObject>
#include <QProcess>
#include <QQuickImageProvider>
#include <QTimer>
#include <QVariantList>

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList networks READ networks NOTIFY networksChanged)
    Q_PROPERTY(QString url READ url NOTIFY changed)
    Q_PROPERTY(QString pairingCode READ pairingCode NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString displayPosition READ displayPosition NOTIFY displayPositionChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)

public:
    explicit Backend(QObject *parent = nullptr);
    ~Backend() override;

    QVariantList networks() const { return m_networks; }
    QString url() const { return m_viewer.url(); }
    QString pairingCode() const { return m_viewer.pairingCode(); }
    QString status() const { return m_status; }
    QString displayPosition() const { return m_displayPosition; }
    bool connected() const { return m_connected; }

    bool serve();
    QJsonObject snapshot() const;
    bool remoteEnabled() const { return m_remoteEnabled; }
    void setRemoteEnabled(bool enabled);
    void setHoldSeconds(int seconds);
    void setTouch(bool touch);
    bool setReference(const QString &reference);
    bool decide(const QByteArray &id, bool approve) { return m_viewer.decide(id, approve); }
    bool revoke();
    Q_INVOKABLE void refreshNetworks();
    Q_INVOKABLE bool setDisplayPosition(const QString &position);
    Q_INVOKABLE bool start(const QString &address, bool touch);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void copyLink() const;

signals:
    void networksChanged();
    void displayPositionChanged();
    void changed();
    void sessionFailed();

private:
    void fail(const QString &message);
    void tick();
    void stopEncoder();
    void readVideo();
    bool hyprctl(const QStringList &args) const;
    bool applyDisplayPosition(const QString &position) const;
    void requestDisplay(const QString &address, const QByteArray &credential);
    QVariantList monitors() const;
    QStringList addresses() const;

    Capture m_capture;
    Viewer m_viewer;
    QProcess m_encoder;
    QTimer m_tick;
    QElapsedTimer m_clock;
    QElapsedTimer m_idle;
    QElapsedTimer m_frame;
    QElapsedTimer m_rateWindow;
    QTimer m_maintenance;
    QString m_reference;
    QStringList m_monitorNames;
    bool m_remoteEnabled = true;
    bool m_remoteOutput = false;
    bool m_allowTouch = false;
    int m_holdSeconds = 45;
    int m_frames = 0;
    int m_fps = 0;
    QVariantList m_networks;
    QString m_status;
    QString m_displayPosition = QStringLiteral("right");
    QString m_output;
    QString m_outputMode;
    QByteArray m_pixels;
    QByteArray m_video;
    bool m_connected = false;
    bool m_touchUnavailable = false;
    bool m_stopping = false;
};

class PairingImage : public QQuickImageProvider {
public:
    PairingImage() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};
