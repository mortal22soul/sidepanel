#pragma once

#include <QByteArray>
#include <QString>
#include <memory>
#include <mutex>

class Pairing {
public:
    static constexpr quint16 Port = 48081;

    Pairing();
    ~Pairing();
    bool initialize();
    void advertise(const QString &address);
    QString code() const;
    QByteArray fingerprint() const { return m_fingerprint; }
    QByteArray pem;

    enum class Result { Accepted, Rejected, Unavailable };
    Result enroll(const QByteArray &pin, const QByteArray &credential);
    bool authorizes(const QByteArray &credential) const;

private:
    struct Advertisement;
    QString m_directory;
    QByteArray m_fingerprint;
    QByteArray m_pin;
    std::mutex m_mutex;
    int m_attempts = 0;
    std::unique_ptr<Advertisement> m_advertisement;
};
