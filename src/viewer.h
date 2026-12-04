#pragma once

#include <QByteArrayView>
#include <QString>
#include <memory>

class Viewer {
public:
    static constexpr quint16 Port = 48080;

    Viewer();
    ~Viewer();

    bool start(const QString &address);
    void stop();
    QString url() const;
    bool connected() const;
    void sendFrame(QByteArrayView frame, qint64 elapsedMs);

private:
    struct Server;
    std::unique_ptr<Server> m_server;
};
