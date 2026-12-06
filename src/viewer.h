#pragma once

#include "touch.h"

#include <QByteArrayView>
#include <QStringList>
#include <QJsonObject>
#include <functional>
#include <memory>
#include <vector>

class Viewer {
public:
    static constexpr quint16 Port = 48080;

    Viewer();
    ~Viewer();

    using StartRequest = std::function<void(QString address, QByteArray credential)>;
    bool listen(StartRequest startRequest = {}, const QString &bindAddress = {});
    bool start(const QString &address, bool touch);
    void advertise(const QStringList &addresses);
    void setRemoteEnabled(bool enabled);
    bool authorizes(const QByteArray &credential) const;
    QJsonObject pending() const;
    bool decide(const QByteArray &id, bool approve);
    QString pairedDevice() const;
    bool revoke();
    void expirePeer(bool addressAvailable);
    bool hasPeer() const;
    QString route() const;
    QString address() const;
    void setError(const QString &message);
    void stop();
    QString url() const;
    QString pairingCode() const;
    bool connected() const;
    std::vector<TouchEvent> takeTouchEvents();
    void sendFrame(QByteArrayView frame, qint64 elapsedMs);

private:
    struct Server;
    std::unique_ptr<Server> m_server;
    QByteArray m_touchPeer;
};
