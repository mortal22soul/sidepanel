#include "capture.h"
#include "ext-image-capture-source-v1-client.h"
#include "ext-image-copy-capture-v1-client.h"
#include "wlr-virtual-pointer-unstable-v1-client.h"

#include <QSocketNotifier>
#include <chrono>
#include <linux/input-event-codes.h>
#include <optional>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
#include <wayland-client.h>

struct Capture::Connection {
    Capture &owner;
    QByteArray name;
    wl_display *display = nullptr;
    wl_registry *registry = nullptr;
    wl_shm *shm = nullptr;
    wl_output *output = nullptr;
    ext_output_image_capture_source_manager_v1 *sources = nullptr;
    ext_image_copy_capture_manager_v1 *manager = nullptr;
    ext_image_copy_capture_session_v1 *session = nullptr;
    ext_image_copy_capture_frame_v1 *pending = nullptr;
    wl_buffer *buffer = nullptr;
    zwlr_virtual_pointer_manager_v1 *pointerManager = nullptr;
    zwlr_virtual_pointer_v1 *pointer = nullptr;
    bool touchRequested = false;
    bool pressed = false;
    void *pixels = MAP_FAILED;
    size_t bytes = 0;
    QSize size;
    std::optional<uint32_t> format;
    QSize nextSize;
    std::optional<uint32_t> nextFormat;
    bool ready = false;
    bool stopped = false;
    quint32 outputId = 0;
    QSocketNotifier *notifier = nullptr;
    struct Output { quint32 id; wl_output *handle; QByteArray name; };
    std::vector<std::unique_ptr<Output>> outputs;

    Connection(Capture &capture, const QString &outputName, bool touch)
        : owner(capture), name(outputName.toUtf8()), touchRequested(touch) {}

    ~Connection() {
        delete notifier;
        if (pending)
            ext_image_copy_capture_frame_v1_destroy(pending);
        if (session)
            ext_image_copy_capture_session_v1_destroy(session);
        freeBuffer();
        if (pointer) {
            sendTouch({TouchEvent::Kind::Cancel});
            zwlr_virtual_pointer_v1_destroy(pointer);
        }
        if (pointerManager)
            zwlr_virtual_pointer_manager_v1_destroy(pointerManager);
        for (const auto &entry : outputs)
            wl_output_release(entry->handle);
        if (manager)
            ext_image_copy_capture_manager_v1_destroy(manager);
        if (sources)
            ext_output_image_capture_source_manager_v1_destroy(sources);
        if (shm)
            wl_shm_destroy(shm);
        if (registry)
            wl_registry_destroy(registry);
        if (display) {
            wl_display_flush(display);
            wl_display_disconnect(display);
        }
    }

    void sendTouch(const TouchEvent &event) {
        using Kind = TouchEvent::Kind;
        if (!pointer || (stopped && event.kind != Kind::Cancel))
            return;

        const auto tick = std::chrono::steady_clock::now().time_since_epoch();
        const auto time = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(tick).count());
        if (event.kind != Kind::Cancel) {
            zwlr_virtual_pointer_v1_motion_absolute(pointer, time, event.x, event.y,
                                                    TouchEvent::Extent, TouchEvent::Extent);
        }

        if (event.kind == Kind::Down && !pressed) {
            pressed = true;
            zwlr_virtual_pointer_v1_button(pointer, time, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);
        } else if ((event.kind == Kind::Up || event.kind == Kind::Cancel) && pressed) {
            pressed = false;
            zwlr_virtual_pointer_v1_button(pointer, time, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED);
        } else if (event.kind == Kind::Scroll && event.scrollSteps) {
            zwlr_virtual_pointer_v1_axis_discrete(pointer, time, WL_POINTER_AXIS_VERTICAL_SCROLL,
                                                  wl_fixed_from_int(15 * event.scrollSteps), event.scrollSteps);
            zwlr_virtual_pointer_v1_axis_source(pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
        }
        zwlr_virtual_pointer_v1_frame(pointer);
        wl_display_flush(display);
    }

    void freeBuffer() {
        if (buffer)
            wl_buffer_destroy(buffer);
        if (pixels != MAP_FAILED)
            munmap(pixels, bytes);
        pixels = MAP_FAILED;
        buffer = nullptr;
    }

    bool allocate() {
        freeBuffer();
        if (!format || size.isEmpty() || size.width() > 4096 || size.height() > 4096)
            return false;
        const int stride = size.width() * 4;
        bytes = stride * size.height();
        const int fd = memfd_create("sidepanel-frame", MFD_CLOEXEC);
        if (fd < 0)
            return false;
        if (ftruncate(fd, bytes) == 0)
            pixels = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (pixels != MAP_FAILED) {
            auto *pool = wl_shm_create_pool(shm, fd, bytes);
            buffer = wl_shm_pool_create_buffer(pool, 0, size.width(), size.height(), stride, *format);
            wl_shm_pool_destroy(pool);
        }
        ::close(fd);
        return buffer != nullptr;
    }

    static constexpr wl_output_listener outputListener{
        .geometry = [](void *, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t,
                       const char *, const char *, int32_t) {},
        .mode = [](void *, wl_output *, uint32_t, int32_t, int32_t, int32_t) {},
        .done = [](void *, wl_output *) {},
        .scale = [](void *, wl_output *, int32_t) {},
        .name = [](void *data, wl_output *, const char *name) { static_cast<Output *>(data)->name = name; },
        .description = [](void *, wl_output *, const char *) {},
    };

    static constexpr wl_registry_listener registryListener{
        .global = [](void *data, wl_registry *registry, uint32_t id, const char *interface,
                     uint32_t version) {
            auto &c = *static_cast<Connection *>(data);
            if (qstrcmp(interface, wl_output_interface.name) == 0 && version >= 4) {
                auto *handle = static_cast<wl_output *>(wl_registry_bind(registry, id, &wl_output_interface, 4));
                auto entry = std::make_unique<Output>(Output{id, handle, {}});
                wl_output_add_listener(handle, &outputListener, entry.get());
                c.outputs.push_back(std::move(entry));
            } else if (c.touchRequested && version >= 2 &&
                       qstrcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
                c.pointerManager = static_cast<zwlr_virtual_pointer_manager_v1 *>(
                    wl_registry_bind(registry, id, &zwlr_virtual_pointer_manager_v1_interface, 2));
            } else if (qstrcmp(interface, wl_shm_interface.name) == 0) {
                c.shm = static_cast<wl_shm *>(wl_registry_bind(registry, id, &wl_shm_interface, 1));
            } else if (qstrcmp(interface, ext_output_image_capture_source_manager_v1_interface.name) == 0) {
                c.sources = static_cast<ext_output_image_capture_source_manager_v1 *>(
                    wl_registry_bind(registry, id, &ext_output_image_capture_source_manager_v1_interface, 1));
            } else if (qstrcmp(interface, ext_image_copy_capture_manager_v1_interface.name) == 0) {
                c.manager = static_cast<ext_image_copy_capture_manager_v1 *>(
                    wl_registry_bind(registry, id, &ext_image_copy_capture_manager_v1_interface, 1));
            }
        },
        .global_remove = [](void *data, wl_registry *, uint32_t id) {
            auto &c = *static_cast<Connection *>(data);
            if (id == c.outputId) {
                c.stopped = true;
                emit c.owner.failed(tr("The virtual display was removed."));
            }
        },
    };

    static constexpr ext_image_copy_capture_session_v1_listener sessionListener{
        .buffer_size = [](void *data, auto *, uint32_t width, uint32_t height) {
            static_cast<Connection *>(data)->nextSize = QSize(width, height);
        },
        .shm_format = [](void *data, auto *, uint32_t format) {
            auto &c = *static_cast<Connection *>(data);
            if (format != WL_SHM_FORMAT_XRGB8888 && format != WL_SHM_FORMAT_ARGB8888)
                return;
            if (!c.ready || c.nextFormat != c.format)
                c.nextFormat = format;
        },
        .dmabuf_device = [](void *, auto *, wl_array *) {},
        .dmabuf_format = [](void *, auto *, uint32_t, wl_array *) {},
        .done = [](void *data, auto *) {
            auto &c = *static_cast<Connection *>(data);
            // A refresh-rate change can resend constraints without invalidating the buffer.
            if (!c.ready) {
                c.size = c.nextSize;
                c.format = c.nextFormat;
                c.ready = true;
            } else if (c.nextSize != c.size || c.nextFormat != c.format) {
                c.stopped = true;
                emit c.owner.failed(tr("The virtual display mode changed. Start a new session."));
            }
            c.nextSize = {};
            c.nextFormat.reset();
        },
        .stopped = [](void *data, auto *) {
            auto &c = *static_cast<Connection *>(data);
            c.stopped = true;
            emit c.owner.failed(tr("Hyprland stopped providing display frames."));
        },
    };

    static constexpr ext_image_copy_capture_frame_v1_listener frameListener{
        .transform = [](void *, auto *, uint32_t) {},
        .damage = [](void *, auto *, int32_t, int32_t, int32_t, int32_t) {},
        .presentation_time = [](void *, auto *, uint32_t, uint32_t, uint32_t) {},
        .ready = [](void *data, auto *frame) {
            auto &c = *static_cast<Connection *>(data);
            ext_image_copy_capture_frame_v1_destroy(frame);
            c.pending = nullptr;
            if (!c.stopped)
                emit c.owner.frame(QByteArrayView(static_cast<const char *>(c.pixels), c.bytes));
        },
        .failed = [](void *data, auto *frame, uint32_t reason) {
            auto &c = *static_cast<Connection *>(data);
            ext_image_copy_capture_frame_v1_destroy(frame);
            c.pending = nullptr;
            if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS) {
                c.stopped = true;
                emit c.owner.failed(tr("The virtual display buffer changed. Start a new session."));
            }
        },
    };
};

Capture::Capture(QObject *parent) : QObject(parent) {}
Capture::~Capture() = default;

Capture::OpenResult Capture::open(const QString &name, bool touch) {
    close();
    auto c = std::make_unique<Connection>(*this, name, touch);
    c->display = wl_display_connect(nullptr);
    if (!c->display)
        return OpenResult::Unavailable;
    c->registry = wl_display_get_registry(c->display);
    wl_registry_add_listener(c->registry, &Connection::registryListener, c.get());
    if (wl_display_roundtrip(c->display) < 0 || wl_display_roundtrip(c->display) < 0 ||
        !c->shm || !c->sources || !c->manager)
        return OpenResult::Unavailable;
    for (const auto &output : c->outputs) {
        if (output->name == c->name) {
            c->output = output->handle;
            c->outputId = output->id;
            break;
        }
    }
    if (!c->output)
        return OpenResult::OutputPending;
    auto *source = ext_output_image_capture_source_manager_v1_create_source(c->sources, c->output);
    c->session = ext_image_copy_capture_manager_v1_create_session(
        c->manager, source, EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS);
    ext_image_copy_capture_session_v1_add_listener(c->session, &Connection::sessionListener, c.get());
    ext_image_capture_source_v1_destroy(source);
    if (wl_display_roundtrip(c->display) < 0 || !c->ready || c->stopped)
        return OpenResult::Unavailable;
    if (c->size != QSize(1280, 960))
        return OpenResult::OutputPending;
    if (!c->allocate())
        return OpenResult::Unavailable;

    if (c->pointerManager) {
        c->pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer_with_output(
            c->pointerManager, nullptr, c->output);
        wl_display_flush(c->display);
    }

    c->notifier = new QSocketNotifier(wl_display_get_fd(c->display), QSocketNotifier::Read, this);
    connect(c->notifier, &QSocketNotifier::activated, this, [this] {
        if (wl_display_dispatch(m_connection->display) < 0) {
            m_connection->notifier->setEnabled(false);
            emit failed(tr("The Wayland capture connection closed."));
        }
    });
    m_connection = std::move(c);
    return OpenResult::Ready;
}

bool Capture::request() {
    auto &c = *m_connection;
    if (c.stopped || c.pending)
        return false;
    c.pending = ext_image_copy_capture_session_v1_create_frame(c.session);
    ext_image_copy_capture_frame_v1_add_listener(c.pending, &Connection::frameListener, &c);
    ext_image_copy_capture_frame_v1_attach_buffer(c.pending, c.buffer);
    ext_image_copy_capture_frame_v1_damage_buffer(c.pending, 0, 0, c.size.width(), c.size.height());
    ext_image_copy_capture_frame_v1_capture(c.pending);
    wl_display_flush(c.display);
    return true;
}

void Capture::close() {
    m_connection.reset();
}

bool Capture::touchAvailable() const {
    return m_connection && m_connection->pointer;
}

void Capture::sendTouch(const TouchEvent &event) {
    if (m_connection)
        m_connection->sendTouch(event);
}
