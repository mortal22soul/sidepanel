#include "pairing.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QLockFile>
#include <QNetworkInterface>
#include <QProcess>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSslCertificate>
#include <QStandardPaths>
#include <QSysInfo>
#include <avahi-client/client.h>
#include <avahi-client/publish.h>
#include <avahi-common/error.h>
#include <avahi-common/thread-watch.h>
#include <atomic>
#include <openssl/crypto.h>

namespace {
QByteArray readLocalFile(const QString &name, qsizetype limit) {
    QFile file(name);
    return file.open(QIODevice::ReadOnly) ? file.read(limit) : QByteArray();
}

bool writePrivateFile(const QString &name, const QByteArray &bytes) {
    QSaveFile file(name);
    return file.open(QIODevice::WriteOnly) && file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) &&
           file.write(bytes) == bytes.size() && file.commit();
}

bool validCredential(const QByteArray &value) {
    if (value.size() != 64)
        return false;
    for (const auto byte : value) {
        if (!(byte >= '0' && byte <= '9') && !(byte >= 'a' && byte <= 'f'))
            return false;
    }
    return true;
}

QString deviceLabel(QString value) {
    value = value.left(48);
    for (auto &character : value) {
        if (!character.isPrint() || character.isSpace())
            character = QLatin1Char(' ');
    }
    return value.simplified();
}

QByteArray digest(const QByteArray &value) {
    return QCryptographicHash::hash(value, QCryptographicHash::Sha256);
}
}

struct Pairing::Advertisement {
    AvahiThreadedPoll *poll = nullptr;
    AvahiClient *client = nullptr;
    AvahiEntryGroup *group = nullptr;
    std::atomic_bool failed = false;
    QByteArray name;
    QByteArray displayName;
    QByteArray address;
    QByteArray fingerprint;
    int index = -1;
    int version = 1;

    ~Advertisement() {
        if (!poll)
            return;
        avahi_threaded_poll_stop(poll);
        if (client)
            avahi_client_free(client);
        avahi_threaded_poll_free(poll);
    }

    static void publish(AvahiClient *client, AvahiClientState state, void *context) {
        auto &advertisement = *static_cast<Advertisement *>(context);
        if (state == AVAHI_CLIENT_FAILURE) {
            advertisement.failed = true;
            return;
        }
        if (state == AVAHI_CLIENT_S_REGISTERING || state == AVAHI_CLIENT_S_COLLISION) {
            if (advertisement.group)
                avahi_entry_group_reset(advertisement.group);
            return;
        }
        if (state != AVAHI_CLIENT_S_RUNNING)
            return;
        if (!advertisement.group)
            advertisement.group = avahi_entry_group_new(client, [](AvahiEntryGroup *, AvahiEntryGroupState, void *) {}, nullptr);
        if (!advertisement.group || !avahi_entry_group_is_empty(advertisement.group))
            return;
        const QByteArray ip = "ip=" + advertisement.address;
        const QByteArray id = "id=" + advertisement.fingerprint;
        const auto version = "v=" + QByteArray::number(advertisement.version);
        const auto displayName = "name=" + advertisement.displayName;
        auto *txt = avahi_string_list_new(ip.constData(), id.constData(), version.constData(), displayName.constData(), nullptr);
        auto result = avahi_entry_group_add_service_strlst(advertisement.group, advertisement.index, AVAHI_PROTO_INET,
            AvahiPublishFlags{}, advertisement.name.constData(), "_sidepanel._tcp", nullptr, nullptr, Port, txt);
        avahi_string_list_free(txt);
        if (result >= 0)
            result = avahi_entry_group_commit(advertisement.group);
        if (result < 0)
            qWarning() << "Sidepanel could not publish its Bonjour service:" << avahi_strerror(result);
    }
};

Pairing::Pairing() = default;
Pairing::~Pairing() = default;

bool Pairing::initialize() {
    const auto directory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (directory.isEmpty())
        return false;
    m_directory = directory + "/pairing";
    if (!QDir().mkpath(m_directory) ||
        !QFile::setPermissions(m_directory, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
        return false;

    QLockFile lock(m_directory + "/identity.lock");
    if (!lock.tryLock(1500))
        return false;
    const auto identity = m_directory + "/identity.pem";
    const bool exists = QFile::exists(identity);
    if (exists) {
        pem = readLocalFile(identity, 16384);
    } else {
        QProcess generate;
        generate.start("openssl", {"req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
                                   "-noenc", "-days", "3650", "-subj", "/CN=Sidepanel",
                                   "-keyout", "/dev/stdout", "-out", "/dev/stdout"});
        if (!generate.waitForFinished(2000) || generate.exitStatus() != QProcess::NormalExit || generate.exitCode() != 0)
            return false;
        pem = generate.readAllStandardOutput();
    }
    const auto certificates = QSslCertificate::fromData(pem);
    if (certificates.size() != 1)
        return false;
    m_fingerprint = certificates.first().digest(QCryptographicHash::Sha256).toHex();
    const auto fingerprintFile = m_directory + "/identity-fingerprint";
    const auto previousFingerprint = readLocalFile(fingerprintFile, 65);
    // Upgrades keep the existing approval when the identity still exists and has never been recorded.
    const bool identityChanged = !exists || (QFile::exists(fingerprintFile) && previousFingerprint != m_fingerprint);
    if (identityChanged && !revoke())
        return false;
    if ((!exists && !writePrivateFile(identity, pem)) ||
        (previousFingerprint != m_fingerprint && !writePrivateFile(fingerprintFile, m_fingerprint)))
        return false;
    resetCode();
    return true;
}

void Pairing::advertise(const QStringList &addresses, int version) {
    // A disconnected Avahi client must be recreated outside its polling thread.
    for (auto current = m_advertisements.begin(); current != m_advertisements.end();) {
        if (!addresses.contains(current.key()) || current.value()->failed.load())
            current = m_advertisements.erase(current);
        else
            ++current;
    }
    for (const auto &address : addresses) {
        if (m_advertisements.contains(address))
            continue;
        int index = -1;
        for (const auto &interface : QNetworkInterface::allInterfaces()) {
            for (const auto &entry : interface.addressEntries()) {
                if (entry.ip() == QHostAddress(address))
                    index = interface.index();
            }
        }
        if (index == -1)
            continue;
        auto advertisement = std::make_shared<Advertisement>();
        advertisement->index = index;
        advertisement->version = version;
        advertisement->address = address.toLatin1();
        advertisement->fingerprint = m_fingerprint;
        advertisement->displayName = "Sidepanel on " + QSysInfo::machineHostName().toUtf8().left(20) +
                                     " (" + m_fingerprint.right(4) + ')';
        // Bonjour browsers can merge identical service instance names across links.
        // Publish distinct instances and let viewers group them by the full host ID.
        advertisement->name = advertisement->displayName + " " + advertisement->address;
        advertisement->poll = avahi_threaded_poll_new();
        if (!advertisement->poll)
            continue;
        advertisement->client = avahi_client_new(avahi_threaded_poll_get(advertisement->poll), AVAHI_CLIENT_NO_FAIL,
                                                 &Advertisement::publish, advertisement.get(), nullptr);
        if (advertisement->client && avahi_threaded_poll_start(advertisement->poll) == 0)
            m_advertisements.insert(address, std::move(advertisement));
    }
}

void Pairing::resetCode() {
    std::lock_guard lock(m_mutex);
    m_pin = QByteArray::number(QRandomGenerator::system()->bounded(1000000)).rightJustified(6, '0');
    m_attempts = 0;
}

QString Pairing::code() const {
    std::lock_guard lock(m_mutex);
    const auto identity = QString::fromLatin1(m_fingerprint.left(16)).toUpper();
    return QStringLiteral("%1-%2-%3-%4-%5").arg(identity.mid(0, 4), identity.mid(4, 4),
                                                identity.mid(8, 4), identity.mid(12, 4), QString::fromLatin1(m_pin));
}

Pairing::Result Pairing::enroll(const QByteArray &pin, const QByteArray &credential) {
    std::lock_guard lock(m_mutex);
    if (!validCredential(credential) || !m_pin.size() || pin.size() != m_pin.size())
        return Result::Rejected;
    if (m_attempts >= 8)
        return Result::Unavailable;
    if (CRYPTO_memcmp(pin.constData(), m_pin.constData(), m_pin.size()) != 0) {
        ++m_attempts;
        return Result::Rejected;
    }
    if (!writePrivateFile(m_directory + "/viewer", digest(credential)))
        return Result::Unavailable;
    m_attempts = 0;
    return Result::Accepted;
}

bool Pairing::authorizes(const QByteArray &credential) const {
    std::lock_guard lock(m_mutex);
    if (!validCredential(credential))
        return false;
    const auto stored = readLocalFile(m_directory + "/viewer", 33);
    const auto actual = digest(credential);
    return stored.size() == actual.size() && CRYPTO_memcmp(stored.constData(), actual.constData(), actual.size()) == 0;
}

bool Pairing::requestValid() const {
    return m_requestAge.isValid() && m_requestAge.elapsed() < 90000;
}

QJsonObject Pairing::requestInfo() const {
    const auto prefix = QString::fromLatin1(m_fingerprint.left(16)).toUpper();
    const auto code = QStringLiteral("%1-%2-%3-%4").arg(prefix.mid(0, 4), prefix.mid(4, 4),
                                                        prefix.mid(8, 4), prefix.mid(12, 4));
    return {{"id", QString::fromLatin1(m_requestId)}, {"code", code},
            {"reference", QString::fromLatin1(m_requestId.right(6)).toUpper()},
            {"device", m_requestDevice}};
}

QJsonObject Pairing::pending() const {
    std::lock_guard lock(m_mutex);
    return requestValid() && m_decision == 0 ? requestInfo() : QJsonObject{};
}

int Pairing::requestApproval(const QByteArray &credential, const QString &device, QJsonObject &request) {
    std::lock_guard lock(m_mutex);
    if (!validCredential(credential))
        return 400;
    const auto hashed = digest(credential);
    if (requestValid() && m_decision >= 0) {
        if (m_requestCredential != hashed)
            return 409;
        request = requestInfo();
        return 202;
    }
    if (m_requestThrottle.isValid() && m_requestThrottle.elapsed() < 5000)
        return 429;
    QByteArray id(16, Qt::Uninitialized);
    for (char &byte : id)
        byte = static_cast<char>(QRandomGenerator::system()->generate());
    m_requestId = id.toHex();
    m_requestCredential = hashed;
    m_requestDevice = deviceLabel(device);
    m_requestAge.start();
    m_requestThrottle.start();
    m_decision = 0;
    request = requestInfo();
    return 202;
}

int Pairing::claimApproval(const QByteArray &id, const QByteArray &credential) {
    std::lock_guard lock(m_mutex);
    if (!requestValid() || m_requestId != id || !validCredential(credential) ||
        m_requestCredential != digest(credential))
        return 404;
    if (m_decision <= 0)
        return m_decision == 0 ? 202 : 403;
    if (!writePrivateFile(m_directory + "/viewer", m_requestCredential))
        return 503;
    // Keep the legacy credential file unchanged. The label is valid only for its digest.
    if (!m_requestDevice.isEmpty())
        writePrivateFile(m_directory + "/viewer-name", m_requestCredential + m_requestDevice.toUtf8());
    m_requestAge.invalidate();
    m_requestCredential.clear();
    return 204;
}

bool Pairing::decide(const QByteArray &id, bool approve) {
    std::lock_guard lock(m_mutex);
    if (!requestValid() || m_decision != 0 || m_requestId != id)
        return false;
    m_decision = approve ? 1 : -1;
    return true;
}

QString Pairing::pairedDevice() const {
    std::lock_guard lock(m_mutex);
    const auto digest = readLocalFile(m_directory + "/viewer", 33);
    if (digest.size() != 32)
        return {};
    const auto record = readLocalFile(m_directory + "/viewer-name", 224);
    return record.startsWith(digest) && record.size() > 32
        ? deviceLabel(QString::fromUtf8(record.sliced(32))) : QStringLiteral("iPad");
}

bool Pairing::revoke() {
    std::lock_guard lock(m_mutex);
    m_requestAge.invalidate();
    m_requestCredential.clear();
    QFile::remove(m_directory + "/viewer-name");
    const auto path = m_directory + "/viewer";
    return !QFile::exists(path) || QFile::remove(path);
}
