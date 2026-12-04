#include <QPointer>
#include "hue.h"
#include "huescenes.h"
#include "core/config.h"
#include "core/mdns.h"
#include "core/net.h"
#include <QHostInfo>
#include <QJsonArray>
#include <cmath>

HueDevice::HueDevice(HueDriver *drv, const QString &uid) : Device(drv, uid), m_hue(drv) {}

void HueDevice::put(QJsonObject state) {
    state["transitiontime"] = 0;
    QPointer<HueDevice> self(this);
    net::request(m_hue->http(), "PUT", m_hue->lightUrl(bridgeId, lightId, "/state"), QJsonDocument(state),
                 [self](bool ok, int, const QJsonDocument &, const QByteArray &) { if (self && !ok) self->reportOnline(false); });
}

void HueDevice::sendColor(const QColor &c) {
    const QPointF xy = HueDriver::rgbToXy(c);
    put({{"xy", QJsonArray{xy.x(), xy.y()}}});
}

void HueDevice::refresh() { m_hue->refreshBridge(bridgeId); }

int HueDevice::maxStreamFps() const { return m_hue->entertainment()->covers(this) ? 25 : 10; }
int HueDevice::streamRepeatMs() const { return m_hue->entertainment()->covers(this) ? 100 : 500; }

void HueDevice::streamBegin(int brightness) {
    m_streamBrightness = brightness;
    enqueue("power", [this] { sendPower(true); });
    m_hue->entertainment()->begin(this);
}

void HueDevice::streamEnd(const Snapshot &restoreTo) {
    QPointer<HueDevice> self(this);
    if (!m_hue->entertainment()->end(this, [self, restoreTo] { if (self) self->restore(restoreTo); })) restore(restoreTo);
}

void HueDevice::streamFrame(const QList<QColor> &colors) {
    if (m_hue->entertainment()->frame(this, colors, m_streamBrightness)) return;
    const QColor c = average(colors);
    const int bri = qBound(1, int(c.valueF() * m_streamBrightness * 2.54), 254);
    QJsonObject st{{"bri", bri}, {"transitiontime", 1}};
    if (canColor()) {
        const QPointF xy = HueDriver::rgbToXy(c);
        st["xy"] = QJsonArray{xy.x(), xy.y()};
    }
    m_hue->submitStream(this, st);
}

void HueDevice::restore(const Snapshot &s) {
    if (!s.known) return;
    QJsonObject st{{"on", s.on}};
    if (s.on) {
        if (canDim()) st["bri"] = qBound(1, s.brightness * 254 / 100, 254);
        if (s.colorTemp > 0 && canTemp()) st["ct"] = qBound(153, 1000000 / s.colorTemp, 500);
        else if (canColor()) { const QPointF xy = HueDriver::rgbToXy(s.color); st["xy"] = QJsonArray{xy.x(), xy.y()}; }
    }
    enqueue("restore", [this, st] { put(st); }, 300, false);
}

void HueDevice::apply(const QJsonObject &l) {
    const QString type = l.value("type").toString().toLower();
    int caps = Power;
    if (type.contains("dimmable") || type.contains("color") || type.contains("colour")) caps |= Dim;
    if (type.contains("extended color") || type == "color light") caps |= Color | Sync;
    if (type.contains("extended color") || type.contains("color temperature")) caps |= Temp;
    const int channels = m_hue->entertainment()->channelCount(this);
    if (channels > 1) caps |= EditBars;   // gradient light: one part per channel
    setCaps(caps);
    // one whole-screen part, so screen sync has a zone to sample (a gradient light gets one per channel)
    setDefaultBars({Bar{"all", false, qMax(1, channels)}});   // no-op once a layout exists
    const QJsonObject ct = l.value("capabilities").toObject().value("control").toObject().value("ct").toObject();
    if (ct.contains("min")) setKelvinRange(1000000 / qMax(1, ct.value("max").toInt(500)), 1000000 / qMax(1, ct.value("min").toInt(153)));
    setModel(l.value("productname").toString(l.value("type").toString()), l.value("modelid").toString());
    if (name() == model() && !l.value("name").toString().isEmpty()) setName(l.value("name").toString());
    const QJsonObject s = l.value("state").toObject();
    if (!s.value("reachable").toBool(true)) { reportOnline(false); return; }
    QColor c;
    int temp = 0;
    const QString mode = s.value("colormode").toString();
    if (mode == "ct") temp = 1000000 / qMax(1, s.value("ct").toInt(366));
    else if (mode == "hs") c = QColor::fromHsv(s.value("hue").toInt() * 359 / 65535, s.value("sat").toInt() * 255 / 254, 255);
    else if (mode == "xy") { const QJsonArray xy = s.value("xy").toArray(); c = HueDriver::xyToRgb(xy[0].toDouble(), xy[1].toDouble()); }
    reportState(s.value("on").toBool(), (s.value("bri").toInt(254) * 100 + 127) / 254, c, temp);
}

HueDriver::HueDriver(DeviceManager *mgr) : Driver(mgr), m_entertainment(new HueEntertainment(this)) {
    new HueScenes(this);
    connect(Mdns::instance(), &Mdns::found, this, [this](const QString &type, const QString &, const QString &address, int, const QStringList &txt) {
        if (type != "_hue._tcp") return;
        QString id;
        for (const QString &t : txt) if (t.startsWith("bridgeid=")) id = t.mid(9).toLower();
        if (m_bridges.contains(id)) {
            if (m_bridges[id].host != address) { m_bridges[id].host = address; save(); }
            return;
        }
        if (!m_unpaired.contains(address)) {
            m_unpaired << address;
            emit bridgesChanged();
            setStatus(tr("Found a Hue bridge at %1. Press the button on the bridge, then choose Pair.").arg(address));
        }
    });
}

void HueDriver::start() {
    const QJsonObject s = config()->section("hue").value("bridges").toObject();
    for (auto it = s.begin(); it != s.end(); ++it) {
        const QJsonObject b = it.value().toObject();
        m_bridges[it.key()] = {b.value("host").toString(), b.value("user").toString(), {}, nullptr,
                               b.value("clientkey").toString(), b.value("area").toString(), b.value("appid").toString()};
    }
    if (!m_bridges.isEmpty()) setStatus(tr("%n bridge(s) paired.", "", int(m_bridges.size())));
    emit bridgesChanged();
}

void HueDriver::save() {
    QJsonObject b;
    for (auto it = m_bridges.cbegin(); it != m_bridges.cend(); ++it)
        b[it.key()] = QJsonObject{{"host", it->host}, {"user", it->user}, {"clientkey", it->clientKey}, {"area", it->area}, {"appid", it->appId}};
    config()->setSection("hue", {{"bridges", b}});
    emit bridgesChanged();
}

void HueDriver::scan() { Mdns::instance()->browse("_hue._tcp"); }
void HueDriver::poll() { for (const QString &id : m_bridges.keys()) refreshBridge(id); }

Device *HueDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new HueDevice(this, uid);
    d->fromJson(saved);
    return d;
}

QUrl HueDriver::lightUrl(const QString &bridgeId, const QString &lightId, const QString &tail) const {
    const Bridge b = m_bridges.value(bridgeId);
    return net::hostUrl(b.host).resolved(QUrl(QStringLiteral("/api/%1/lights%2%3").arg(b.user, lightId.isEmpty() ? QString() : "/" + lightId, tail)));
}

void HueDriver::refreshBridge(const QString &bridgeId) {
    if (!m_bridges.contains(bridgeId)) return;
    QPointer<HueDriver> self(this);
    net::get(nam(), lightUrl(bridgeId, {}), [self, bridgeId](bool ok, int, const QJsonDocument &doc, const QByteArray &) {
        if (!self || !ok) return;
        if (doc.isArray()) { self->setStatus(tr("The Hue bridge no longer accepts TuxRGB. Pair it again.")); return; }
        const QJsonObject lights = doc.object();
        for (auto it = lights.begin(); it != lights.end(); ++it) {
            const QJsonObject l = it.value().toObject();
            const QString uid = l.value("uniqueid").toString(bridgeId + "-" + it.key());
            auto *d = qobject_cast<HueDevice *>(self->findUid(uid));
            if (!d) {
                d = new HueDevice(self, uid);
                d->bridgeId = bridgeId;
                d->lightId = it.key();
                d->setAddress(self->m_bridges.value(bridgeId).host);
                d = qobject_cast<HueDevice *>(self->adopt(d));
                if (!d) continue;
            }
            d->lightId = it.key();
            d->apply(l);
        }
    });
}

void HueDriver::submitStream(HueDevice *d, const QJsonObject &state) {
    if (!m_bridges.contains(d->bridgeId)) return;
    Bridge &b = m_bridges[d->bridgeId];
    bool replaced = false;
    for (auto &p : b.pending)
        if (p.first == d) { p.second = state; replaced = true; }
    if (!replaced) b.pending.append({d, state});
    if (!b.timer) {
        b.timer = new QTimer(this);
        const QString id = d->bridgeId;
        connect(b.timer, &QTimer::timeout, this, [this, id] {
            Bridge &br = m_bridges[id];
            while (!br.pending.isEmpty()) {
                auto p = br.pending.takeFirst();
                if (!p.first) continue;
                net::request(nam(), "PUT", lightUrl(id, p.first->lightId, "/state"), QJsonDocument(p.second));
                return;
            }
            br.timer->stop();
        });
    }
    if (!b.timer->isActive()) b.timer->start(100);
}

void HueDriver::pair(const QString &host) {
    if (host.trimmed().isEmpty()) return;
    setStatus(tr("Waiting for the button on the Hue bridge at %1 (30 s)…").arg(host));
    tryPair(host.trimmed(), 0);
}

void HueDriver::tryPair(const QString &host, int attempt) {
    QPointer<HueDriver> self(this);
    // generateclientkey: the bridge also hands out the key for Entertainment streaming
    const QJsonObject body{{"devicetype", "tuxrgb#" + QHostInfo::localHostName().left(19)}, {"generateclientkey", true}};
    net::request(nam(), "POST", net::hostUrl(host).resolved(QUrl("/api")), QJsonDocument(body),
        [self, host, attempt](bool ok, int, const QJsonDocument &doc, const QByteArray &) {
            if (!self) return;
            const QJsonObject r = doc.array().first().toObject();
            const QString user = r.value("success").toObject().value("username").toString();
            const QString clientKey = r.value("success").toObject().value("clientkey").toString();
            if (ok && !user.isEmpty()) {
                net::get(self->nam(), net::hostUrl(host).resolved(QUrl("/api/config")), [self, host, user, clientKey](bool, int, const QJsonDocument &cfg, const QByteArray &) {
                    if (!self) return;
                    const QString id = cfg.object().value("bridgeid").toString(host).toLower();
                    Bridge &b = self->m_bridges[id];   // pairing again keeps the chosen entertainment area
                    b.host = host;
                    b.user = user;
                    b.clientKey = clientKey;
                    b.appId.clear();
                    self->m_unpaired.removeAll(host);
                    self->save();
                    self->setStatus(tr("Paired with the Hue bridge at %1.").arg(host));
                    self->refreshBridge(id);
                });
                return;
            }
            if (!ok && doc.isNull()) { self->setStatus(tr("No Hue bridge answered at %1.").arg(host)); return; }
            if (attempt >= 15) { self->setStatus(tr("The bridge button wasn't pressed in time. Try again.")); return; }
            QTimer::singleShot(2000, self, [self, host, attempt] { if (self) self->tryPair(host, attempt + 1); });
        });
}

void HueDriver::unpairAll() {
    m_bridges.clear();
    save();
    setStatus(tr("No bridge paired."));
}

QPointF HueDriver::rgbToXy(const QColor &c) {
    auto lin = [](double v) { return v > 0.04045 ? std::pow((v + 0.055) / 1.055, 2.4) : v / 12.92; };
    const double r = lin(c.redF()), g = lin(c.greenF()), b = lin(c.blueF());
    const double X = r * 0.4124 + g * 0.3576 + b * 0.1805;
    const double Y = r * 0.2126 + g * 0.7152 + b * 0.0722;
    const double Z = r * 0.0193 + g * 0.1192 + b * 0.9505;
    const double s = X + Y + Z;
    return s <= 0 ? QPointF(0.3227, 0.329) : QPointF(X / s, Y / s);
}

QColor HueDriver::xyToRgb(double x, double y) {
    if (y <= 0) return Qt::white;
    const double Y = 1.0, X = Y / y * x, Z = Y / y * (1 - x - y);
    double r = X * 3.2406 - Y * 1.5372 - Z * 0.4986;
    double g = -X * 0.9689 + Y * 1.8758 + Z * 0.0415;
    double b = X * 0.0557 - Y * 0.2040 + Z * 1.0570;
    const double m = std::max({r, g, b, 1e-6});
    auto gam = [m](double v) { v = std::max(0.0, v / m); return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055; };
    return QColor::fromRgbF(float(gam(r)), float(gam(g)), float(gam(b)));
}
