#include "portalcapture.h"
#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <cmath>
#include <fcntl.h>
#include <pipewire/pipewire.h>
#include <spa/buffer/meta.h>
#include <spa/param/video/format-utils.h>
#include <unistd.h>

namespace {
const QString kService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString kPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString kIface = QStringLiteral("org.freedesktop.portal.ScreenCast");
}

struct PortalCapture::Pw {
    PortalCapture *q = nullptr;
    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_stream *stream = nullptr;
    spa_hook streamListener{};
    spa_video_info_raw format{};
    bool haveFormat = false;
    int fps = 30;

    static void onStateChanged(void *data, pw_stream_state, pw_stream_state state, const char *error) {
        auto *self = static_cast<Pw *>(data);
        if (state == PW_STREAM_STATE_ERROR)
            self->q->streamBroken(QString::fromUtf8(error ? error : "stream error"));
        else if (state == PW_STREAM_STATE_UNCONNECTED && self->haveFormat)
            self->q->streamBroken(QStringLiteral("Screen sharing ended"));
    }

    static void onParamChanged(void *data, uint32_t id, const spa_pod *param) {
        auto *self = static_cast<Pw *>(data);
        if (!param || id != SPA_PARAM_Format) return;
        uint32_t mediaType = 0, mediaSubtype = 0;
        if (spa_format_parse(param, &mediaType, &mediaSubtype) < 0) return;
        if (mediaType != SPA_MEDIA_TYPE_video || mediaSubtype != SPA_MEDIA_SUBTYPE_raw) return;
        if (spa_format_video_raw_parse(param, &self->format) < 0) return;
        self->haveFormat = true;

        // plain memory buffers only: no DMA-BUF import needed for a 320 px average
        uint8_t buffer[512];
        spa_pod_builder b;
        spa_pod_builder_init(&b, buffer, sizeof(buffer));
        const spa_pod *params[2];
        params[0] = static_cast<const spa_pod *>(spa_pod_builder_add_object(&b,
            SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
            SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemPtr) | (1 << SPA_DATA_MemFd))));
        // the header says when a buffer is corrupted (e.g. the compositor had nothing to draw)
        params[1] = static_cast<const spa_pod *>(spa_pod_builder_add_object(&b,
            SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
            SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header),
            SPA_PARAM_META_size, SPA_POD_Int(sizeof(spa_meta_header))));
        pw_stream_update_params(self->stream, params, 2);
    }

    // A buffer the compositor sent without a picture (nothing changed, cursor-only update, or a
    // corrupted frame) holds no image or a stale/blank one: sampling it turned the lights black
    // for a moment. Such buffers are handed straight back and the previous frame stays.
    static bool hasPicture(const pw_buffer *b) {
        const spa_data &d = b->buffer->datas[0];
        if (!d.data || !d.chunk || d.chunk->size == 0 || (d.chunk->flags & SPA_CHUNK_FLAG_CORRUPTED)) return false;
        const auto *hdr = static_cast<const spa_meta_header *>(
            spa_buffer_find_meta_data(b->buffer, SPA_META_Header, sizeof(spa_meta_header)));
        return !(hdr && (hdr->flags & SPA_META_HEADER_FLAG_CORRUPTED));
    }

    static void onProcess(void *data) {
        auto *self = static_cast<Pw *>(data);
        pw_buffer *newest = nullptr;
        while (pw_buffer *b = pw_stream_dequeue_buffer(self->stream)) {
            if (!hasPicture(b)) {
                ++self->q->m_skipped;
                pw_stream_queue_buffer(self->stream, b);
                continue;
            }
            if (newest) pw_stream_queue_buffer(self->stream, newest);
            newest = b;
        }
        if (!newest) return;
        const spa_data &d = newest->buffer->datas[0];
        const int sw = int(self->format.size.width), sh = int(self->format.size.height);
        if (self->haveFormat && d.data && d.chunk && sw > 0 && sh > 0) {
            const int stride = d.chunk->stride > 0 ? d.chunk->stride : sw * 4;
            const quint64 need = quint64(stride) * quint64(sh - 1) + quint64(sw) * 4;
            if (d.chunk->offset + need <= d.maxsize) {
                const auto *src = static_cast<const uchar *>(d.data) + d.chunk->offset;
                const bool swap = self->format.format == SPA_VIDEO_FORMAT_RGBx || self->format.format == SPA_VIDEO_FORMAT_RGBA;
                const int dw = 320, dh = qBound(8, int(std::lround(320.0 * sh / sw)), 640);
                QImage img(dw, dh, QImage::Format_RGB32);
                for (int y = 0; y < dh; ++y) {
                    const int y0 = int(qint64(y) * sh / dh), y1 = int(qint64(y + 1) * sh / dh);
                    const int ys[2] = {y0 + (y1 - y0) / 4, qMin(sh - 1, y0 + 3 * (y1 - y0) / 4)};
                    auto *out = reinterpret_cast<QRgb *>(img.scanLine(y));
                    for (int x = 0; x < dw; ++x) {
                        const int x0 = int(qint64(x) * sw / dw), x1 = int(qint64(x + 1) * sw / dw);
                        const int xs[2] = {x0 + (x1 - x0) / 4, qMin(sw - 1, x0 + 3 * (x1 - x0) / 4)};
                        int c0 = 0, c1 = 0, c2 = 0;
                        for (int yy : ys)
                            for (int xx : xs) {
                                const uchar *p = src + qint64(yy) * stride + qint64(xx) * 4;
                                c0 += p[0]; c1 += p[1]; c2 += p[2];
                            }
                        out[x] = swap ? qRgb(c0 / 4, c1 / 4, c2 / 4) : qRgb(c2 / 4, c1 / 4, c0 / 4);
                    }
                }
                self->q->pushFrame(img, QSize(sw, sh));
            }
        }
        pw_stream_queue_buffer(self->stream, newest);
    }

    bool open(int fd, uint node) {
        static const pw_stream_events events = [] {
            pw_stream_events e{};
            e.version = PW_VERSION_STREAM_EVENTS;
            e.state_changed = &Pw::onStateChanged;
            e.param_changed = &Pw::onParamChanged;
            e.process = &Pw::onProcess;
            return e;
        }();
        pw_init(nullptr, nullptr);
        loop = pw_thread_loop_new("tuxrgb-capture", nullptr);
        if (!loop) return false;
        context = pw_context_new(pw_thread_loop_get_loop(loop), nullptr, 0);
        if (!context || pw_thread_loop_start(loop) < 0) return false;

        pw_thread_loop_lock(loop);
        core = pw_context_connect_fd(context, fd, nullptr, 0);
        bool ok = core != nullptr;
        if (ok) {
            stream = pw_stream_new(core, "TuxRGB screen sync",
                pw_properties_new(PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture",
                                  PW_KEY_MEDIA_ROLE, "Screen", nullptr));
            ok = stream != nullptr;
        }
        if (ok) {
            pw_stream_add_listener(stream, &streamListener, &events, this);
            uint8_t buffer[1024];
            spa_pod_builder b;
            spa_pod_builder_init(&b, buffer, sizeof(buffer));
            spa_rectangle defSize{1920, 1080}, minSize{1, 1}, maxSize{16384, 16384};
            spa_fraction variable{0, 1}, defRate{uint32_t(fps), 1}, minRate{1, 1}, maxRate{uint32_t(fps), 1};
            const spa_pod *params[1];
            // maxFramerate is what keeps the compositor from copying every frame of a 240 Hz screen
            params[0] = static_cast<const spa_pod *>(spa_pod_builder_add_object(&b,
                SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
                SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
                SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
                SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(5, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRx,
                    SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_RGBA),
                SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&defSize, &minSize, &maxSize),
                SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&variable),
                SPA_FORMAT_VIDEO_maxFramerate, SPA_POD_CHOICE_RANGE_Fraction(&defRate, &minRate, &maxRate)));
            ok = pw_stream_connect(stream, PW_DIRECTION_INPUT, node,
                     pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), params, 1) >= 0;
        }
        pw_thread_loop_unlock(loop);
        return ok;
    }

    ~Pw() {
        if (loop) pw_thread_loop_stop(loop);
        if (stream) pw_stream_destroy(stream);
        if (core) pw_core_disconnect(core);
        if (context) pw_context_destroy(context);
        if (loop) pw_thread_loop_destroy(loop);
    }
};

PortalCapture::PortalCapture(QObject *parent) : QObject(parent) {}

PortalCapture::~PortalCapture() { stop(); }

QString PortalCapture::request(const QString &method, const QVariantList &args, QVariantMap options) {
    auto bus = QDBusConnection::sessionBus();
    const QString token = QStringLiteral("tuxrgb%1_%2").arg(QCoreApplication::applicationPid()).arg(++m_counter);
    QString sender = bus.baseService().mid(1);
    sender.replace('.', '_');
    const QString path = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
    if (!m_requestPath.isEmpty())
        bus.disconnect(kService, m_requestPath, "org.freedesktop.portal.Request", "Response", this, SLOT(onResponse(uint,QVariantMap)));
    m_requestPath = path;
    bus.connect(kService, path, "org.freedesktop.portal.Request", "Response", this, SLOT(onResponse(uint,QVariantMap)));

    options["handle_token"] = token;
    QDBusMessage msg = QDBusMessage::createMethodCall(kService, kPath, kIface, method);
    QVariantList a = args;
    a << options;
    msg.setArguments(a);
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, method](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        if (w->isError()) fail(QStringLiteral("Screen capture portal: %1 failed (%2)").arg(method, w->error().message()));
    });
    return path;
}

void PortalCapture::start(const QString &restoreToken, int maxFps) {
    if (m_step != Idle) return;
    m_fps = qBound(5, maxFps, 60);
    m_restoreToken = restoreToken;
    m_skipped = 0;
    m_step = Creating;
    request("CreateSession", {}, {{"session_handle_token", QStringLiteral("tuxrgb%1").arg(QCoreApplication::applicationPid())}});
}

void PortalCapture::onResponse(uint code, const QVariantMap &results) {
    if (m_step == Idle) return;
    if (code != 0) {
        fail(code == 1 ? QStringLiteral("Screen sharing was declined") : QStringLiteral("Screen sharing request failed"));
        return;
    }
    if (m_step == Creating) {
        m_session = QDBusObjectPath(results.value("session_handle").toString());
        m_step = Selecting;
        QVariantMap opts{{"types", QVariant::fromValue<uint>(1)}, {"multiple", false},
                         {"cursor_mode", QVariant::fromValue<uint>(1)}, {"persist_mode", QVariant::fromValue<uint>(2)}};
        if (!m_restoreToken.isEmpty()) opts["restore_token"] = m_restoreToken;
        request("SelectSources", {QVariant::fromValue(m_session)}, opts);
    } else if (m_step == Selecting) {
        m_step = Starting;
        request("Start", {QVariant::fromValue(m_session), QString()}, {});
    } else if (m_step == Starting) {
        uint node = 0;
        bool found = false;
        const auto arg = results.value("streams").value<QDBusArgument>();
        arg.beginArray();
        while (!arg.atEnd()) {
            uint n = 0;
            QVariantMap props;
            arg.beginStructure();
            arg >> n >> props;
            arg.endStructure();
            if (!found) { node = n; found = true; }
        }
        arg.endArray();
        if (!found) { fail(QStringLiteral("The portal returned no screen to capture")); return; }
        m_restoreToken = results.value("restore_token").toString();
        openStream(node);
    }
}

void PortalCapture::openStream(uint node) {
    QDBusMessage msg = QDBusMessage::createMethodCall(kService, kPath, kIface, "OpenPipeWireRemote");
    msg.setArguments({QVariant::fromValue(m_session), QVariantMap()});
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(msg), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, node](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        QDBusPendingReply<QDBusUnixFileDescriptor> reply = *w;
        if (m_step != Starting) return;
        if (reply.isError() || !reply.value().isValid()) { fail(QStringLiteral("Could not open the PipeWire connection")); return; }
        const int fd = fcntl(reply.value().fileDescriptor(), F_DUPFD_CLOEXEC, 3);
        m_pw = new Pw;
        m_pw->q = this;
        m_pw->fps = m_fps;
        if (fd < 0 || !m_pw->open(fd, node)) { fail(QStringLiteral("Could not start the PipeWire stream")); return; }
        m_step = Streaming;
        emit started(m_restoreToken);
    });
}

void PortalCapture::fail(const QString &message) {
    stop();
    emit failed(message);
}

void PortalCapture::stop() {
    if (m_step == Idle && !m_pw) return;
    m_step = Idle;
    delete m_pw;
    m_pw = nullptr;
    if (!m_session.path().isEmpty()) {
        QDBusConnection::sessionBus().asyncCall(QDBusMessage::createMethodCall(kService, m_session.path(),
            "org.freedesktop.portal.Session", "Close"));
        m_session = QDBusObjectPath();
    }
    QMutexLocker lock(&m_mutex);
    m_image = QImage();
}

void PortalCapture::pushFrame(const QImage &img, const QSize &source) {
    QMutexLocker lock(&m_mutex);
    m_image = img;
    m_source = source;
    ++m_serial;
}

void PortalCapture::streamBroken(const QString &why) {
    QMetaObject::invokeMethod(this, [this, why] { if (m_step == Streaming) fail(why); }, Qt::QueuedConnection);
}

QImage PortalCapture::latest(quint64 *serial) {
    QMutexLocker lock(&m_mutex);
    if (serial) *serial = m_serial;
    return m_image;
}

QSize PortalCapture::sourceSize() {
    QMutexLocker lock(&m_mutex);
    return m_source;
}
