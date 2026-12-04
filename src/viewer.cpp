#include "viewer.h"
#include "pairing.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <microhttpd.h>
#include <mutex>
#include <rtc/rtc.hpp>
#include <utility>

namespace {
QByteArray randomToken() {
    QByteArray bytes(32, Qt::Uninitialized);
    for (char &byte : bytes)
        byte = static_cast<char>(QRandomGenerator::system()->generate());
    return bytes.toHex();
}

MHD_Result respond(MHD_Connection *connection, unsigned status, QByteArrayView body,
                   const char *type = "text/plain; charset=utf-8") {
    auto *response = MHD_create_response_from_buffer(body.size(), const_cast<char *>(body.data()),
                                                     MHD_RESPMEM_MUST_COPY);
    if (!response)
        return MHD_NO;
    MHD_add_response_header(response, "Content-Type", type);
    MHD_add_response_header(response, "Cache-Control", "no-store");
    MHD_add_response_header(response, "Referrer-Policy", "no-referrer");
    MHD_add_response_header(response, "X-Content-Type-Options", "nosniff");
    MHD_add_response_header(response, "Content-Security-Policy",
        "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; "
        "base-uri 'none'; frame-ancestors 'none'; form-action 'none'");
    const auto result = MHD_queue_response(connection, status, response);
    MHD_destroy_response(response);
    return result;
}

struct Peer {
    QByteArray id = randomToken();
    std::shared_ptr<rtc::PeerConnection> connection;
    std::shared_ptr<rtc::Track> track;
    std::shared_ptr<rtc::DataChannel> touchChannel;
    std::mutex touchMutex;
    std::vector<TouchEvent> touchEvents;
    std::mutex mutex;
    std::condition_variable gathered;
    bool gatheringDone = false;
};

void receiveTouch(Peer &peer, const std::string &message) {
    if (message.size() > 96)
        return;
    const auto data = QJsonDocument::fromJson(QByteArray::fromStdString(message)).array();
    if (data.size() != 4)
        return;
    const auto kind = data.at(0).toString();
    const int x = data.at(1).toInt(-1);
    const int y = data.at(2).toInt(-1);
    const int steps = data.at(3).toInt(9);
    if (x < 0 || y < 0 || x >= static_cast<int>(TouchEvent::Extent) ||
        y >= static_cast<int>(TouchEvent::Extent) || steps < -8 || steps > 8)
        return;

    using Kind = TouchEvent::Kind;
    TouchEvent event{Kind::Cancel, static_cast<quint32>(x), static_cast<quint32>(y), steps};
    if (kind == "down")
        event.kind = Kind::Down;
    else if (kind == "move")
        event.kind = Kind::Move;
    else if (kind == "up")
        event.kind = Kind::Up;
    else if (kind == "scroll")
        event.kind = Kind::Scroll;
    else if (kind != "cancel")
        return;

    std::lock_guard lock(peer.touchMutex);
    auto &events = peer.touchEvents;
    if (event.kind == Kind::Move && !events.empty() && events.back().kind == Kind::Move) {
        events.back() = event;
    } else if (events.size() >= 64) {
        events.assign(1, TouchEvent{Kind::Cancel});
    } else {
        events.push_back(event);
    }
}

struct Upload {
    QByteArray body;
    bool tooLarge = false;
};
}

struct Viewer::Server {
    QString address;
    QByteArray authority;
    QByteArray token = randomToken();
    MHD_Daemon *daemon = nullptr;
    MHD_Daemon *nativeDaemon = nullptr;
    Pairing pairing;
    bool touch = false;
    std::atomic_bool ready = false;
    mutable std::mutex peerMutex;
    std::shared_ptr<Peer> activePeer;

    ~Server() {
        if (nativeDaemon)
            MHD_stop_daemon(nativeDaemon);
        if (daemon)
            MHD_stop_daemon(daemon);
        if (activePeer)
            activePeer->connection->close();
    }

    static MHD_Result dispatch(void *context, MHD_Connection *connection, const char *url,
                               const char *method, const char *, const char *data,
                               size_t *size, void **state) {
        auto &server = *static_cast<Server *>(context);
        if (!*state) {
            *state = new Upload;
            return MHD_YES;
        }
        auto &upload = *static_cast<Upload *>(*state);
        if (*size) {
            if (*size > static_cast<size_t>(64 * 1024 - upload.body.size()))
                upload.tooLarge = true;
            if (!upload.tooLarge)
                upload.body.append(data, *size);
            *size = 0;
            return MHD_YES;
        }
        try {
            return server.handle(connection, url, method, upload);
        } catch (const std::exception &) {
            return respond(connection, MHD_HTTP_BAD_REQUEST, "The WebRTC negotiation failed.");
        }
    }

    static void finished(void *, MHD_Connection *, void **state, MHD_RequestTerminationCode) {
        delete static_cast<Upload *>(*state);
        *state = nullptr;
    }

    MHD_Result handle(MHD_Connection *http, QByteArrayView path, QByteArrayView method,
                      const Upload &upload) {
        const auto header = [http](const char *key) {
            const auto *value = MHD_lookup_connection_value(http, MHD_HEADER_KIND, key);
            return QByteArrayView(value);
        };
        if (ready.load() && nativeDaemon == MHD_get_connection_info(http, MHD_CONNECTION_INFO_DAEMON)->daemon)
            return handleNative(http, path, method, upload, header("Host"), header("Origin"), header("Authorization"));
        if (!ready.load() || header("Host") != authority)
            return respond(http, MHD_HTTP_BAD_REQUEST, "Open the IP address shown in Sidepanel.");

        if (method == "GET") {
            if (path == "/discover" && nativeDaemon) {
                const QJsonObject result{{"id", QString::fromLatin1(pairing.fingerprint())}};
                return respond(http, MHD_HTTP_OK, QJsonDocument(result).toJson(QJsonDocument::Compact), "application/json");
            }
            const char *file = nullptr;
            const char *type = nullptr;
            if (path == "/") {
                file = ":/viewer.html";
                type = "text/html; charset=utf-8";
            } else if (path == "/viewer.js") {
                file = ":/viewer.js";
                type = "text/javascript; charset=utf-8";
            } else if (path == "/viewer.css") {
                file = ":/viewer.css";
                type = "text/css; charset=utf-8";
            }
            if (!file)
                return respond(http, MHD_HTTP_NOT_FOUND, "Page not found.");
            QFile resource(QString::fromLatin1(file));
            if (!resource.open(QIODevice::ReadOnly))
                return respond(http, MHD_HTTP_INTERNAL_SERVER_ERROR, "Viewer asset unavailable.");
            return respond(http, MHD_HTTP_OK, resource.readAll(), type);
        }

        if (method != "POST" || (path != "/offer" && path != "/answer"))
            return respond(http, MHD_HTTP_NOT_FOUND, "Page not found.");
        const auto origin = header("Origin");
        if ((!origin.empty() && origin != ("http://" + authority)) ||
            header("Authorization") != ("Bearer " + token))
            return respond(http, MHD_HTTP_UNAUTHORIZED, "Scan the current QR code in Sidepanel.");
        if (upload.tooLarge)
            return respond(http, MHD_HTTP_CONTENT_TOO_LARGE, "The request is too large.");

        if (path == "/offer")
            return offer(http);
        return answer(http, upload.body);
    }

    MHD_Result handleNative(MHD_Connection *http, QByteArrayView path, QByteArrayView method,
                            const Upload &upload, QByteArrayView host, QByteArrayView origin,
                            QByteArrayView authorization) {
        if (host != address.toLatin1() + ':' + QByteArray::number(Pairing::Port) || !origin.empty())
            return respond(http, MHD_HTTP_BAD_REQUEST, "Open Sidepanel from the iPad app.");
        if (upload.tooLarge)
            return respond(http, MHD_HTTP_CONTENT_TOO_LARGE, "The request is too large.");
        if (method != "POST")
            return respond(http, MHD_HTTP_NOT_FOUND, "Page not found.");
        if (path == "/pair") {
            const auto body = QJsonDocument::fromJson(upload.body).object();
            switch (pairing.enroll(body.value("pin").toString().toLatin1(),
                                  body.value("credential").toString().toLatin1())) {
            case Pairing::Result::Accepted: return respond(http, MHD_HTTP_NO_CONTENT, "");
            case Pairing::Result::Rejected: return respond(http, MHD_HTTP_UNAUTHORIZED, "Check the setup code.");
            case Pairing::Result::Unavailable: return respond(http, MHD_HTTP_SERVICE_UNAVAILABLE, "Restart the display to try pairing again.");
            }
        }
        if (!authorization.startsWith("Bearer ") || !pairing.authorizes(authorization.sliced(7).toByteArray()))
            return respond(http, MHD_HTTP_UNAUTHORIZED, "Pair this iPad in the Sidepanel app.");
        if (path == "/offer")
            return offer(http);
        if (path == "/answer")
            return answer(http, upload.body);
        return respond(http, MHD_HTTP_NOT_FOUND, "Page not found.");
    }

    MHD_Result offer(MHD_Connection *http) {
        auto peer = std::make_shared<Peer>();
        rtc::Configuration config;
        config.bindAddress = address.toStdString();
        // Pairing and media share a numeric port so the firewall can scope both.
        // ICE mux lets a replacement connection reuse the UDP socket.
        config.enableIceUdpMux = true;
        config.portRangeBegin = Viewer::Port;
        config.portRangeEnd = Viewer::Port;
        config.disableAutoNegotiation = true;
        config.maxMessageSize = 256;
        peer->connection = std::make_shared<rtc::PeerConnection>(config);
        peer->connection->onGatheringStateChange([weak = std::weak_ptr(peer)](auto state) {
            if (state != rtc::PeerConnection::GatheringState::Complete)
                return;
            if (auto current = weak.lock()) {
                {
                    std::lock_guard lock(current->mutex);
                    current->gatheringDone = true;
                }
                current->gathered.notify_one();
            }
        });

        constexpr uint8_t payload = 102;
        const auto ssrc = QRandomGenerator::system()->generate();
        rtc::Description::Video media("video", rtc::Description::Direction::SendOnly);
        media.addH264Codec(payload, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e028");
        media.addSSRC(ssrc, "sidepanel", "desktop", "display");
        peer->track = peer->connection->addTrack(media);

        auto rtpConfig = std::make_shared<rtc::RtpPacketizationConfig>(
            ssrc, "sidepanel", payload, rtc::H264RtpPacketizer::ClockRate);
        auto packetizer = std::make_shared<rtc::H264RtpPacketizer>(
            rtc::NalUnit::Separator::StartSequence, rtpConfig, 1100);
        packetizer->addToChain(std::make_shared<rtc::RtcpSrReporter>(rtpConfig));
        packetizer->addToChain(std::make_shared<rtc::RtcpNackResponder>());
        peer->track->setMediaHandler(packetizer);

        if (touch) {
            peer->touchChannel = peer->connection->createDataChannel("sidepanel-touch");
            peer->touchChannel->onMessage([weak = std::weak_ptr(peer)](rtc::message_variant message) {
                const auto *text = std::get_if<std::string>(&message);
                if (auto current = weak.lock(); current && text)
                    receiveTouch(*current, *text);
            });
        }

        peer->connection->setLocalDescription(rtc::Description::Type::Offer);
        {
            std::unique_lock lock(peer->mutex);
            if (!peer->gathered.wait_for(lock, std::chrono::seconds(2), [&] { return peer->gatheringDone; }))
                return respond(http, MHD_HTTP_SERVICE_UNAVAILABLE, "The host could not gather WebRTC candidates.");
        }
        const auto description = peer->connection->localDescription();
        const auto id = peer->id;
        if (!description)
            return respond(http, MHD_HTTP_SERVICE_UNAVAILABLE, "The host could not create a WebRTC offer.");

        {
            std::lock_guard lock(peerMutex);
            std::swap(activePeer, peer);
        }
        if (peer)
            peer->connection->close();

        const QJsonObject result{{"id", QString::fromLatin1(id)},
                                 {"type", "offer"}, {"sdp", QString::fromStdString(std::string(*description))}};
        return respond(http, MHD_HTTP_OK, QJsonDocument(result).toJson(QJsonDocument::Compact),
                       "application/json");
    }


    MHD_Result answer(MHD_Connection *http, const QByteArray &body) {
        const auto data = QJsonDocument::fromJson(body).object();
        const auto id = data.value("id").toString().toLatin1();
        const auto sdp = data.value("sdp").toString().toStdString();
        std::lock_guard lock(peerMutex);
        if (!activePeer || id != activePeer->id)
            return respond(http, MHD_HTTP_CONFLICT, "This pairing expired. Try connecting again.");
        if (sdp.empty())
            return respond(http, MHD_HTTP_BAD_REQUEST, "The WebRTC answer is missing.");
        activePeer->connection->setRemoteDescription(rtc::Description(sdp, rtc::Description::Type::Answer));
        return respond(http, MHD_HTTP_NO_CONTENT, "");
    }
};

Viewer::Viewer() = default;
Viewer::~Viewer() = default;

bool Viewer::start(const QString &address, bool touch) {
    auto server = std::make_unique<Server>();
    server->address = address;
    server->touch = touch;
    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_port = htons(Port);
    if (inet_pton(AF_INET, address.toLatin1().constData(), &bindAddr.sin_addr) != 1)
        return false;
    server->daemon = MHD_start_daemon(MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_THREAD_PER_CONNECTION,
        Port, nullptr, nullptr, &Server::dispatch, server.get(),
        MHD_OPTION_SOCK_ADDR, reinterpret_cast<sockaddr *>(&bindAddr),
        MHD_OPTION_CONNECTION_LIMIT, 16u, MHD_OPTION_PER_IP_CONNECTION_LIMIT, 6u,
        MHD_OPTION_CONNECTION_MEMORY_LIMIT, size_t(32 * 1024), MHD_OPTION_CONNECTION_TIMEOUT, 8u,
        MHD_OPTION_NOTIFY_COMPLETED, &Server::finished, nullptr, MHD_OPTION_END);
    if (!server->daemon)
        return false;

    if (server->pairing.initialize()) {
        bindAddr.sin_port = htons(Pairing::Port);
        server->nativeDaemon = MHD_start_daemon(MHD_USE_TLS | MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_THREAD_PER_CONNECTION,
            Pairing::Port, nullptr, nullptr, &Server::dispatch, server.get(),
            MHD_OPTION_SOCK_ADDR, reinterpret_cast<sockaddr *>(&bindAddr),
            MHD_OPTION_HTTPS_MEM_KEY, server->pairing.pem.constData(),
            MHD_OPTION_HTTPS_MEM_CERT, server->pairing.pem.constData(),
            MHD_OPTION_HTTPS_PRIORITIES, "NORMAL:-VERS-TLS1.0:-VERS-TLS1.1",
            MHD_OPTION_CONNECTION_LIMIT, 16u, MHD_OPTION_PER_IP_CONNECTION_LIMIT, 6u,
            MHD_OPTION_CONNECTION_MEMORY_LIMIT, size_t(32 * 1024), MHD_OPTION_CONNECTION_TIMEOUT, 8u,
            MHD_OPTION_NOTIFY_COMPLETED, &Server::finished, nullptr, MHD_OPTION_END);
    }

    server->authority = address.toLatin1() + ':' + QByteArray::number(Port);
    server->ready = true;
    if (server->nativeDaemon)
        server->pairing.advertise(address);
    m_server = std::move(server);
    return true;
}

void Viewer::stop() {
    m_server.reset();
    m_touchPeer.clear();
}

QString Viewer::url() const {
    if (!m_server)
        return {};
    return QString::fromLatin1("http://" + m_server->authority + "/#" + m_server->token);
}

QString Viewer::pairingCode() const {
    return m_server && m_server->nativeDaemon ? m_server->pairing.code() : QString();
}

bool Viewer::connected() const {
    if (!m_server)
        return false;
    std::lock_guard lock(m_server->peerMutex);
    return m_server->activePeer && m_server->activePeer->track->isOpen() &&
           m_server->activePeer->connection->state() == rtc::PeerConnection::State::Connected;
}

std::vector<TouchEvent> Viewer::takeTouchEvents() {
    if (!m_server || !m_server->touch)
        return {};

    std::lock_guard peerLock(m_server->peerMutex);
    const auto &peer = m_server->activePeer;
    std::vector<TouchEvent> events;
    QByteArray id;
    if (peer && peer->touchChannel && peer->touchChannel->isOpen() &&
        peer->connection->state() == rtc::PeerConnection::State::Connected) {
        id = peer->id;
        std::lock_guard touchLock(peer->touchMutex);
        events.swap(peer->touchEvents);
    }

    if (!m_touchPeer.isEmpty() && m_touchPeer != id)
        events.insert(events.begin(), {TouchEvent::Kind::Cancel});
    m_touchPeer = id;
    return events;
}

void Viewer::sendFrame(QByteArrayView frame, qint64 elapsedMs) {
    std::shared_ptr<Peer> peer;
    if (m_server) {
        std::lock_guard lock(m_server->peerMutex);
        peer = m_server->activePeer;
    }
    if (!peer || !peer->track->isOpen())
        return;
    try {
        peer->track->sendFrame(reinterpret_cast<const rtc::byte *>(frame.data()), frame.size(),
                               rtc::FrameInfo(std::chrono::duration<double, std::milli>(elapsedMs)));
    } catch (const std::exception &) {
        // A browser can close its track between isOpen() and sendFrame().
    }
}
