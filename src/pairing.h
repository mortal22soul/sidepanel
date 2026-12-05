#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QHash>
#include <QString>
#include <memory>
#include <mutex>

class Pairing {
public:
    static constexpr quint16 Port = 48081;

    Pairing();
    ~Pairing();
    bool initialize();
    void advertise(const QStringList &addresses, int version);
    void resetCode();
    QJsonObject pending() const;
    int requestApproval(const QByteArray &credential, const QString &device, QJsonObject &request);
    int claimApproval(const QByteArray &id, const QByteArray &credential);
    bool decide(const QByteArray &id, bool approve);
    QString pairedDevice() const;
    bool revoke();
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
    mutable std::mutex m_mutex;
    QByteArray m_requestId;
    QByteArray m_requestCredential;
    QString m_requestDevice;
    QElapsedTimer m_requestAge;
    QElapsedTimer m_requestThrottle;
    int m_decision = 0;
    QHash<QString, std::shared_ptr<Advertisement>> m_advertisements;
    bool requestValid() const;
    QJsonObject requestInfo() const;
    int m_attempts = 0;
};
