#include "lifxcloud.h"
#include "core/config.h"
#include "core/net.h"
#include <QJsonArray>
#include <QPointer>
#include <QtEndian>

namespace {
constexpr int kPollMs = 60000;          // one request reads every light
constexpr int kScenesEveryPolls = 10;
}

LifxCloudDevice::LifxCloudDevice(LifxCloudDriver *drv, const QString &serial) : Device(drv, serial), m_cloud(drv) {
    setCaps(Power | Dim);
}

void LifxCloudDevice::put(QJsonObject state) {
    state["duration"] = 0;
    QPointer<LifxCloudDevice> self(this);
    m_cloud->request("PUT", "/v1/lights/id:" + uid() + "/state", state, [self](bool ok, const QJsonDocument &doc) {
        if (!self || !ok) return;
        // 207: one result per light, "ok", "offline" or "timed_out"
        const QJsonArray results = doc.object().value("results").toArray();
        if (!results.isEmpty()) self->reportOnline(results.first().toObject().value("status").toString() == "ok");
    });
}

void LifxCloudDevice::sendColor(const QColor &c) {
    // hue and saturation only, so the brightness stays as it is
    put({{"color", QStringLiteral("hue:%1 saturation:%2").arg(qMax(0, c.hsvHue())).arg(c.hsvSaturationF(), 0, 'f', 3)}});
}

void LifxCloudDevice::apply(const QJsonObject &l) {
    const QJsonObject product = l.value("product").toObject(), pc = product.value("capabilities").toObject();
    int caps = Power | Dim;
    if (pc.value("has_color").toBool()) caps |= Color;
    if (pc.value("has_variable_color_temp").toBool(true)) caps |= Temp;
    setCaps(caps);
    setKelvinRange(pc.value("min_kelvin").toInt(2500), pc.value("max_kelvin").toInt(9000));
    setModel(product.value("name").toString("LIFX light"), "LIFX");
    if (!l.value("label").toString().isEmpty()) setExternalName(l.value("label").toString(), "LIFX");
    if (!l.value("connected").toBool()) { reportOnline(false); return; }
    const QJsonObject c = l.value("color").toObject();
    const double sat = c.value("saturation").toDouble();
    const bool white = sat < 0.01;
    reportState(l.value("power").toString() == "on", qRound(l.value("brightness").toDouble() * 100),
                white ? QColor() : QColor::fromHsvF(float(qBound(0.0, c.value("hue").toDouble() / 360.0, 1.0)), float(qBound(0.0, sat, 1.0)), 1.0f),
                white ? c.value("kelvin").toInt(3500) : 0);
}

LifxCloudDriver::LifxCloudDriver(DeviceManager *mgr) : Driver(mgr) {
    m_pollTimer.setInterval(kPollMs);
    connect(&m_pollTimer, &QTimer::timeout, this, [this] {
        fetchLights(false);
        if (++m_ticks % kScenesEveryPolls == 0) fetchScenes();
    });
    // a light that turns up on the local network moves from the cloud list to its LAN entry
    connect(mgr, &DeviceManager::deviceAdded, this, [this](Device *d) {
        if (d->brand() != "lifx") return;
        const QString serial = lanSerial(d->uid());
        if (m_lights.contains(serial)) QTimer::singleShot(0, this, [this, serial] { place(m_lights.value(serial)); assignScenes(); });
    });
}

QString LifxCloudDriver::baseUrl() {
    // TUXRGB_LIFX_CLOUD_URL points TuxRGB at a stand-in server; for testing only
    QString u = qEnvironmentVariable("TUXRGB_LIFX_CLOUD_URL", "https://api.lifx.com");
    while (u.endsWith('/')) u.chop(1);
    return u;
}

// The LAN driver's id is the 8-byte target read as a little-endian number; its first six bytes
// on the wire are the serial the cloud uses.
QString LifxCloudDriver::lanSerial(const QString &lanUid) {
    bool ok = false;
    const quint64 target = lanUid.toULongLong(&ok, 16);
    if (!ok) return {};
    QByteArray b(8, 0);
    qToLittleEndian(target, b.data());
    return QString::fromLatin1(b.left(6).toHex());
}

void LifxCloudDriver::start() {
    m_token = config()->section("lifxcloud").value("token").toString();
    emit settingsChanged();
    if (!hasKey()) {
        for (Device *d : m_mgr->devices()) if (d->driver() == this) m_mgr->remove(d);
        return;
    }
    setStatus(tr("Connecting…"));
    m_pollTimer.start();
    // a moment later, so lights on the local network have answered and aren't listed twice
    QTimer::singleShot(3000, this, [this] { fetchLights(true); fetchScenes(); });
}

Device *LifxCloudDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new LifxCloudDevice(this, uid);
    d->fromJson(saved);
    return d;
}

void LifxCloudDriver::connectKey(const QString &token) {
    if (!token.trimmed().isEmpty()) m_token = token.trimmed();
    if (m_token.isEmpty()) { setStatus(tr("Enter a personal access token from cloud.lifx.com.")); return; }
    config()->setSection("lifxcloud", {{"token", m_token}});
    emit settingsChanged();
    m_failing = false;
    m_connected.clear();
    setStatus(tr("Connecting…"));
    m_pollTimer.start();
    fetchLights(true);
    fetchScenes();
}

void LifxCloudDriver::disconnectAll() {
    m_token.clear();
    config()->setSection("lifxcloud", {});
    m_pollTimer.stop();
    m_scenes.clear();
    assignScenes();
    m_lights.clear();
    for (Device *d : m_mgr->devices()) if (d->driver() == this) m_mgr->remove(d);
    emit settingsChanged();
    setStatus(tr("Not connected."));
}

void LifxCloudDriver::request(const QByteArray &verb, const QString &path, const QJsonObject &body, std::function<void(bool, const QJsonDocument &)> done) {
    if (m_token.isEmpty()) { if (done) done(false, {}); return; }
    QPointer<LifxCloudDriver> self(this);
    net::request(nam(), verb, QUrl(baseUrl() + path), verb == "GET" ? QJsonDocument() : QJsonDocument(body),
        [self, done](bool ok, int status, const QJsonDocument &doc, const QByteArray &) {
            if (!self) return;
            QString problem;
            if (status == 401 || status == 403) problem = tr("LIFX refused the token. Make a new one at cloud.lifx.com (Settings).");
            else if (status == 429) problem = tr("LIFX's request limit is reached for this minute. TuxRGB tries again shortly.");
            else if (!ok && status == 0) problem = tr("Can't reach the LIFX cloud. Check the internet connection.");
            else if (!ok) problem = tr("The LIFX cloud answered with error %1. %2").arg(status).arg(doc.object().value("error").toString());
            if (!problem.isEmpty()) {
                self->m_failing = true;
                self->setStatus(problem.trimmed());
            } else if (self->m_failing && !self->m_connected.isEmpty()) {
                self->m_failing = false;
                self->setStatus(self->m_connected);
            }
            if (done) done(ok, doc);
        }, {{"Authorization", "Bearer " + m_token.toUtf8()}}, 10000);
}

Device *LifxCloudDriver::lanTwin(const QString &serial) const {
    for (Device *d : m_mgr->devices())
        if (d->brand() == "lifx" && lanSerial(d->uid()) == serial) return d;
    return nullptr;
}

void LifxCloudDriver::fetchLights(bool report) {
    QPointer<LifxCloudDriver> self(this);
    request("GET", "/v1/lights/all", {}, [self, report](bool ok, const QJsonDocument &doc) {
        if (!self) return;
        if (!ok) {
            for (Device *d : self->m_mgr->devices()) if (d->driver() == self) d->reportOnline(false);
            return;
        }
        QHash<QString, QJsonObject> fresh;
        for (const QJsonValue &v : doc.array()) {
            const QJsonObject l = v.toObject();
            if (!l.value("id").toString().isEmpty()) fresh.insert(l.value("id").toString().toLower(), l);
        }
        self->m_lights = fresh;
        for (Device *d : self->m_mgr->devices())
            if (d->driver() == self && !fresh.contains(d->uid())) self->m_mgr->remove(d);
        int lan = 0;
        for (const QJsonObject &l : fresh) {
            self->place(l);
            lan += self->lanTwin(l.value("id").toString().toLower()) != nullptr;
        }
        self->assignScenes();
        self->m_connected = lan == 0 ? tr("Connected: %n light(s) in the account.", "", int(fresh.size()))
                                     : tr("Connected: %n light(s) in the account, %1 of them also on the local network.", "", int(fresh.size())).arg(lan);
        if (report || self->status() != self->m_connected) self->setStatus(self->m_connected);
    });
}

void LifxCloudDriver::place(const QJsonObject &l) {
    const QString serial = l.value("id").toString().toLower();
    if (lanTwin(serial)) {
        if (Device *cloud = findUid(serial)) m_mgr->remove(cloud);   // it answered on the local network after all
        return;
    }
    auto *d = qobject_cast<LifxCloudDevice *>(findUid(serial));
    const bool fresh = !d;
    if (fresh) d = new LifxCloudDevice(this, serial);
    d->apply(l);
    if (fresh) adopt(d);
}

void LifxCloudDriver::fetchScenes() {
    QPointer<LifxCloudDriver> self(this);
    request("GET", "/v1/scenes", {}, [self](bool ok, const QJsonDocument &doc) {
        if (!self || !ok) return;
        QList<Scene> list;
        for (const QJsonValue &v : doc.array()) {
            const QJsonObject s = v.toObject();
            Scene sc{s.value("uuid").toString(), s.value("name").toString(), {}};
            for (const QJsonValue &st : s.value("states").toArray()) sc.selectors << st.toObject().value("selector").toString();
            if (!sc.id.isEmpty()) list << sc;
        }
        std::sort(list.begin(), list.end(), [](const Scene &a, const Scene &b) { return QString::localeAwareCompare(a.name, b.name) < 0; });
        self->m_scenes = list;
        self->assignScenes();
    });
}

// A scene lists light states by selector: one light, a group, a location, a label, or all.
void LifxCloudDriver::assignScenes() {
    QPointer<LifxCloudDriver> self(this);
    auto apply = [self](const QString &scene) {
        if (self) self->request("PUT", "/v1/scenes/scene_id:" + scene + "/activate", {{"duration", 1.0}});
    };
    for (Device *d : m_mgr->devices()) {
        QString serial;
        if (d->driver() == this) serial = d->uid();
        else if (d->brand() == "lifx") serial = lanSerial(d->uid());
        else continue;
        const QJsonObject l = m_lights.value(serial);
        QVariantList list;
        if (!l.isEmpty()) {
            const QStringList mine{"all", "id:" + serial, "group_id:" + l.value("group").toObject().value("id").toString(),
                                   "location_id:" + l.value("location").toObject().value("id").toString(), "label:" + l.value("label").toString()};
            for (const Scene &s : m_scenes) {
                bool in = false;
                for (const QString &sel : s.selectors) in |= mine.contains(sel, Qt::CaseInsensitive);
                if (in) list << QVariantMap{{"id", s.id}, {"name", s.name}, {"category", "Scenes"}};
            }
        }
        d->setScenes(list, apply);
    }
}
