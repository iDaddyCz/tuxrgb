#include "hueentertainment.h"
#include "hue.h"
#include "huestream.h"
#include "core/net.h"
#include <QDebug>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <algorithm>

// One running stream to one bridge's entertainment area, shared by all its lights in sync.
class HueSession : public QObject {
public:
    enum State { Idle, Starting, Streaming, Stopping, Failed };
    HueSession(HueEntertainment *ent, const QString &bridgeId) : QObject(ent), m_ent(ent), m_bridge(bridgeId) {
        m_timer.setTimerType(Qt::PreciseTimer);
        // the bridge forwards 25 updates a second to the lights; sending twice as often hides
        // lost UDP packets, and the steady flow keeps the bridge from ending the stream (~10 s idle)
        connect(&m_timer, &QTimer::timeout, this, &HueSession::tick);
        connect(&m_link, &DtlsPskLink::opened, this, [this] {
            qInfo().noquote() << "Hue entertainment: streaming to area" << m_area;
            state = Streaming;
            m_timer.start(20);
            m_ent->setStatus(m_bridge, QObject::tr("Streaming to the lights in the entertainment area."));
        });
        connect(&m_link, &DtlsPskLink::failed, this, [this](const QString &why) {
            if (state != Starting && state != Streaming) return;
            fail(QObject::tr("The stream to the bridge stopped (%1). Using normal updates.").arg(why));
        });
    }

    State state = Idle;
    QList<QPointer<HueDevice>> members;
    QMap<quint8, huestream::Channel> colours;
    QList<std::function<void()>> restores;
    bool restartAfterStop = false;

    void start() {
        const int gen = ++m_gen;
        state = Starting;
        restartAfterStop = false;
        m_area = m_ent->areaId(m_bridge);
        colours.clear();
        m_ent->setStatus(m_bridge, QObject::tr("Starting the entertainment area…"));
        // The DTLS identity is the application id, which the bridge only tells over /auth/v1.
        const auto &b = m_ent->driver()->m_bridges[m_bridge];
        if (b.appId.isEmpty()) {
            m_ent->clip(m_bridge, "GET", "/auth/v1", {}, [this, gen](bool ok, int, const QJsonDocument &, QNetworkReply *r) {
                if (gen != m_gen) return;
                auto &br = m_ent->driver()->m_bridges[m_bridge];
                if (ok && r->hasRawHeader("hue-application-id")) {
                    br.appId = QString::fromLatin1(r->rawHeader("hue-application-id"));
                    m_ent->driver()->save();
                }
                activate(gen);
            });
        } else {
            activate(gen);
        }
    }

    void stop() {
        qInfo().noquote() << "Hue entertainment: stopping area" << m_area;
        ++m_gen;
        m_timer.stop();
        m_link.close();
        state = Stopping;
        m_ent->clip(m_bridge, "PUT", "/clip/v2/resource/entertainment_configuration/" + m_area,
                    QJsonDocument(QJsonObject{{"action", "stop"}}), [this](bool, int, const QJsonDocument &, QNetworkReply *) {
            if (state != Stopping) return;
            state = Idle;
            m_ent->setStatus(m_bridge, {});
            runRestores();
            if (restartAfterStop && !members.isEmpty()) start();
        });
    }

    void runRestores() {
        const auto r = restores;
        restores.clear();
        for (const auto &fn : r) fn();
    }

private:
    void activate(int gen) {
        m_ent->clip(m_bridge, "PUT", "/clip/v2/resource/entertainment_configuration/" + m_area,
                    QJsonDocument(QJsonObject{{"action", "start"}}), [this, gen](bool ok, int status, const QJsonDocument &doc, QNetworkReply *) {
            if (gen != m_gen) return;
            if (!ok) {
                const QString err = doc.object().value("errors").toArray().first().toObject().value("description").toString();
                fail(QObject::tr("The bridge didn't start the entertainment area (%1). Using normal updates.")
                         .arg(err.isEmpty() ? QStringLiteral("HTTP %1").arg(status) : err));
                return;
            }
            const QString host = net::hostUrl(m_ent->driver()->m_bridges.value(m_bridge).host).host();
            const QHostAddress addr(host);
            if (!addr.isNull()) { connectTo(addr, gen); return; }
            QHostInfo::lookupHost(host, this, [this, gen](const QHostInfo &info) {
                if (gen != m_gen) return;
                if (info.addresses().isEmpty()) { fail(QObject::tr("The bridge's address can't be found. Using normal updates.")); return; }
                connectTo(info.addresses().first(), gen);
            });
        });
    }

    void connectTo(const QHostAddress &addr, int) {
        const auto &b = m_ent->driver()->m_bridges.value(m_bridge);
        m_link.open(addr, huestream::kPort, (b.appId.isEmpty() ? b.user : b.appId).toUtf8(), QByteArray::fromHex(b.clientKey.toLatin1()));
    }

    void fail(const QString &why) {
        qWarning().noquote() << "Hue entertainment:" << why;
        ++m_gen;
        m_timer.stop();
        m_link.close();
        state = Failed;
        m_ent->setStatus(m_bridge, why);
        // leave the area so the lights take REST commands again
        m_ent->clip(m_bridge, "PUT", "/clip/v2/resource/entertainment_configuration/" + m_area,
                    QJsonDocument(QJsonObject{{"action", "stop"}}), {});
        runRestores();
    }

    void tick() {
        if (state != Streaming || colours.isEmpty()) return;
        m_link.send(huestream::packet(m_seq++, m_area.toLatin1(), colours.values()));
    }

    HueEntertainment *m_ent;
    QString m_bridge, m_area;
    DtlsPskLink m_link;
    QTimer m_timer;
    quint8 m_seq = 0;
    int m_gen = 0;
};

HueEntertainment::HueEntertainment(HueDriver *drv) : QObject(drv), m_hue(drv) {
    connect(drv, &HueDriver::bridgesChanged, this, [this] {
        for (const QString &id : m_hue->m_bridges.keys())
            if (!m_areas.contains(id)) load(id);   // newly paired, or not read yet
        emit changed();
    });
}

QVariantList HueEntertainment::bridges() const {
    QVariantList out;
    for (auto it = m_hue->m_bridges.cbegin(); it != m_hue->m_bridges.cend(); ++it) {
        QVariantList areas;
        for (const Area &a : m_areas.value(it.key())) areas << QVariantMap{{"id", a.id}, {"name", a.name}, {"lights", int(a.channels.size())}};
        out << QVariantMap{{"id", it.key()}, {"host", it->host}, {"hasKey", !it->clientKey.isEmpty()}, {"area", it->area},
                           {"status", m_status.value(it.key())}, {"areas", areas}};
    }
    return out;
}

bool HueEntertainment::needsPairing() const {
    for (const auto &b : m_hue->m_bridges)
        if (b.clientKey.isEmpty()) return true;
    return false;
}

void HueEntertainment::reload() {
    for (const QString &id : m_hue->m_bridges.keys()) load(id);
}

void HueEntertainment::selectArea(const QString &bridgeId, const QString &areaId) {
    if (!m_hue->m_bridges.contains(bridgeId) || m_hue->m_bridges[bridgeId].area == areaId) return;
    m_hue->m_bridges[bridgeId].area = areaId;
    setStatus(bridgeId, areaId.isEmpty() ? QString() : tr("Used from the next start of screen sync."));
    m_hue->save();
}

void HueEntertainment::pairAgain(const QString &bridgeId) {
    if (m_hue->m_bridges.contains(bridgeId)) m_hue->pair(m_hue->m_bridges[bridgeId].host);
}

void HueEntertainment::setStatus(const QString &bridgeId, const QString &status) {
    if (m_status.value(bridgeId) == status) return;
    m_status[bridgeId] = status;
    emit changed();
}

QString HueEntertainment::areaId(const QString &bridgeId) const { return m_hue->m_bridges.value(bridgeId).area; }

QList<quint8> HueEntertainment::channels(const QString &bridgeId, const QString &lightId) const {
    const QString area = areaId(bridgeId);
    for (const Area &a : m_areas.value(bridgeId))
        if (a.id == area) return a.channels.value(lightId);
    return {};
}

int HueEntertainment::channelCount(const HueDevice *d) const { return int(channels(d->bridgeId, d->lightId).size()); }

HueSession *HueEntertainment::session(const QString &bridgeId) {
    HueSession *&s = m_sessions[bridgeId];
    if (!s) s = new HueSession(this, bridgeId);
    return s;
}

bool HueEntertainment::covers(const HueDevice *d) const {
    if (m_hue->m_bridges.value(d->bridgeId).clientKey.isEmpty() || channelCount(d) == 0) return false;
    const HueSession *s = m_sessions.value(d->bridgeId);
    return !s || s->state != HueSession::Failed;
}

void HueEntertainment::begin(HueDevice *d) {
    if (!covers(d)) return;
    HueSession *s = session(d->bridgeId);
    s->members.removeAll(nullptr);
    if (s->members.contains(d)) return;   // sync re-applies brightness by calling begin again
    s->members << d;
    if (s->members.size() > 1) return;
    if (s->state == HueSession::Stopping) s->restartAfterStop = true;
    else if (s->state == HueSession::Idle || s->state == HueSession::Failed) s->start();
}

bool HueEntertainment::frame(HueDevice *d, const QList<QColor> &colors, int brightness) {
    HueSession *s = m_sessions.value(d->bridgeId);
    if (!s || colors.isEmpty() || !s->members.contains(d) || (s->state != HueSession::Starting && s->state != HueSession::Streaming))
        return false;
    const QList<quint8> chans = channels(d->bridgeId, d->lightId);
    const int n = int(chans.size()), m = int(colors.size());
    for (int i = 0; i < n; ++i) {
        // a gradient light has several channels: each shows its share of the light's segments
        const int a = i * m / n, b = qMax(a + 1, (i + 1) * m / n);
        int r = 0, g = 0, bl = 0;
        for (int k = a; k < b; ++k) { r += colors[k].red(); g += colors[k].green(); bl += colors[k].blue(); }
        const int cnt = b - a;
        auto v = [brightness, cnt](int sum) { return quint16(qBound(0, sum * 257 / cnt * brightness / 100, 65535)); };
        s->colours[chans[i]] = {chans[i], v(r), v(g), v(bl)};
    }
    return true;
}

bool HueEntertainment::end(HueDevice *d, std::function<void()> restore) {
    HueSession *s = m_sessions.value(d->bridgeId);
    if (!s || !s->members.contains(d)) return false;
    s->members.removeAll(d);
    s->members.removeAll(nullptr);
    if (s->state == HueSession::Failed || s->state == HueSession::Idle) {
        if (s->members.isEmpty()) s->state = HueSession::Idle;   // the next sync tries the stream again
        return false;
    }
    // While the area streams the bridge ignores REST commands to its lights, so the light is put
    // back once the whole area has stopped.
    s->restores << std::move(restore);
    if (s->members.isEmpty() && s->state != HueSession::Stopping) s->stop();
    return true;
}

void HueEntertainment::clip(const QString &bridgeId, const QByteArray &verb, const QString &path, const QJsonDocument &body, ClipDone done) {
    const auto b = m_hue->m_bridges.value(bridgeId);
    QNetworkRequest req(net::hostUrl(b.host, 443, "https").resolved(QUrl(path)));
    req.setTransferTimeout(5000);
    req.setRawHeader("hue-application-key", b.user.toUtf8());
    if (!body.isNull()) req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    const QByteArray data = body.isNull() ? QByteArray() : body.toJson(QJsonDocument::Compact);
    QNetworkReply *r = verb == "GET" ? m_hue->http()->get(req) : m_hue->http()->sendCustomRequest(req, verb, data);
    // The bridge's certificate is signed by Signify's own CA and names the bridge id; accept it
    // only when it is the one of the bridge we paired with.
    connect(r, &QNetworkReply::sslErrors, r, [r, bridgeId](const QList<QSslError> &errors) {
        const QStringList cn = r->sslConfiguration().peerCertificate().subjectInfo(QSslCertificate::CommonName);
        if (cn.size() == 1 && cn.first().compare(bridgeId, Qt::CaseInsensitive) == 0) r->ignoreSslErrors(errors);
    });
    connect(r, &QNetworkReply::finished, this, [r, done] {
        r->deleteLater();
        if (done) done(r->error() == QNetworkReply::NoError, r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
                       QJsonDocument::fromJson(r->readAll()), r);
    });
}

void HueEntertainment::load(const QString &bridgeId) {
    if (m_loading.contains(bridgeId)) return;
    m_loading.insert(bridgeId);
    auto failed = [this, bridgeId](int status, QNetworkReply *r) {
        m_loading.remove(bridgeId);
        setStatus(bridgeId, r->error() == QNetworkReply::SslHandshakeFailedError
                                ? tr("The bridge's certificate doesn't carry its id, so TuxRGB doesn't trust it.")
                                : tr("Couldn't read the entertainment areas (%1).").arg(status ? QStringLiteral("HTTP %1").arg(status) : r->errorString()));
    };
    clip(bridgeId, "GET", "/clip/v2/resource/entertainment_configuration", {}, [this, bridgeId, failed](bool ok, int status, const QJsonDocument &configs, QNetworkReply *r) {
        if (!ok) { failed(status, r); return; }
        clip(bridgeId, "GET", "/clip/v2/resource/entertainment", {}, [this, bridgeId, failed, configs](bool ok, int status, const QJsonDocument &ents, QNetworkReply *r) {
            if (!ok) { failed(status, r); return; }
            clip(bridgeId, "GET", "/clip/v2/resource/light", {}, [this, bridgeId, failed, configs, ents](bool ok, int status, const QJsonDocument &lights, QNetworkReply *r) {
                if (!ok) { failed(status, r); return; }
                // channel -> entertainment service -> light (v2 id) -> the v1 id HueDevice uses
                QHash<QString, QString> v1, byOwner;
                for (const QJsonValue &v : lights.object().value("data").toArray()) {
                    const QJsonObject l = v.toObject();
                    const QString id1 = l.value("id_v1").toString().section('/', -1);
                    v1[l.value("id").toString()] = id1;
                    byOwner[l.value("owner").toObject().value("rid").toString()] = id1;
                }
                QHash<QString, QString> entLight;
                for (const QJsonValue &v : ents.object().value("data").toArray()) {
                    const QJsonObject e = v.toObject();
                    const QString viaRenderer = v1.value(e.value("renderer_reference").toObject().value("rid").toString());
                    entLight[e.value("id").toString()] = !viaRenderer.isEmpty() ? viaRenderer : byOwner.value(e.value("owner").toObject().value("rid").toString());
                }
                QList<Area> areas;
                for (const QJsonValue &v : configs.object().value("data").toArray()) {
                    const QJsonObject c = v.toObject();
                    Area a{c.value("id").toString(), c.value("metadata").toObject().value("name").toString(c.value("name").toString()), {}};
                    QHash<QString, QList<QPair<int, quint8>>> order;
                    for (const QJsonValue &ch : c.value("channels").toArray()) {
                        const QJsonObject o = ch.toObject();
                        const QJsonObject m = o.value("members").toArray().first().toObject();
                        const QString light = entLight.value(m.value("service").toObject().value("rid").toString());
                        if (!light.isEmpty()) order[light] << qMakePair(m.value("index").toInt(), quint8(o.value("channel_id").toInt()));
                    }
                    for (auto it = order.begin(); it != order.end(); ++it) {
                        std::sort(it->begin(), it->end());
                        for (const auto &p : *it) a.channels[it.key()] << p.second;
                    }
                    if (!a.id.isEmpty()) areas << a;
                }
                m_areas[bridgeId] = areas;
                m_loading.remove(bridgeId);
                const QString chosen = areaId(bridgeId);
                if (!chosen.isEmpty() && std::none_of(areas.begin(), areas.end(), [&](const Area &a) { return a.id == chosen; }))
                    setStatus(bridgeId, tr("The chosen entertainment area is gone. Pick another one."));
                else if (areas.isEmpty())
                    setStatus(bridgeId, tr("This bridge has no entertainment areas. Make one in the Hue app (Settings → Entertainment areas)."));
                else if (m_status.value(bridgeId).startsWith(tr("Couldn't")))
                    setStatus(bridgeId, {});
                emit changed();
                // lights with several channels (gradient strips) can now be split into parts
                m_hue->refreshBridge(bridgeId);
            });
        });
    });
}
