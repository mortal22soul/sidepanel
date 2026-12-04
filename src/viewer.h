#pragma once

#include "touch.h"

#include <QByteArrayView>
#include <QString>
#include <memory>
#include <vector>

class Viewer {
public:
    static constexpr quint16 Port = 48080;

    Viewer();
    ~Viewer();

    bool start(const QString &address, bool touch);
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
