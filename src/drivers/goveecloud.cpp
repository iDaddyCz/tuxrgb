#include "goveecloud.h"
#include "core/config.h"
#include "core/net.h"
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QPointer>
#include <QUuid>

namespace {
const QString kOnOff = "devices.capabilities.on_off", kRange = "devices.capabilities.range",
              kColor = "devices.capabilities.color_setting", kSegment = "devices.capabilities.segment_color_setting";
constexpr int kPollMs = 60000;
constexpr int kReadsPerPoll = 4;            // about 5,800 of the 10,000 requests a day, whatever the number of lights
constexpr int kListEveryPolls = 30;         // the device list every 30 minutes
constexpr qint64 kScenesMaxAge = 6 * 3600 * 1000LL;
constexpr qint64 kPauseMs = 5 * 60 * 1000;

QString sceneCategory(const QString &instance) {
    if (instance == "lightScene") return "Scenes";
    if (instance == "diyScene") return "DIY scenes";
    if (instance == "snapshot") return "Snapshots";
    return instance;
}

// Options of a dynamic_scene / diy_color_setting capability. Scene ids carry the instance, so
// they stay unique across the lists: "lightScene:3853-4280", "diyScene:8216930", "snapshot:5".
void parseScenes(const QJsonArray &capabilities, QVariantList *list, QHash<QString, QJsonObject> *caps, const QString &only = {}) {
    for (const QJsonValue &cv : capabilities) {
        const QJsonObject c = cv.toObject();
        const QString instance = c.value("instance").toString();
        if (!only.isEmpty() && instance != only) continue;
        for (const QJsonValue &ov : c.value("parameters").toObject().value("options").toArray()) {
            const QJsonObject o = ov.toObject();
            const QJsonValue v = o.value("value");
            const QString name = o.value("name").toString();
            if (name.isEmpty() || v.isUndefined() || v.isNull()) continue;
            const QString id = v.isObject() ? QStringLiteral("%1:%2-%3").arg(instance).arg(v.toObject().value("id").toVariant().toLongLong())
                                                                           .arg(v.toObject().value("paramId").toVariant().toLongLong())
                                            : QStringLiteral("%1:%2").arg(instance).arg(v.toVariant().toLongLong());
            if (caps->contains(id)) continue;
            *list << QVariantMap{{"id", id}, {"name", name}, {"category", sceneCategory(instance)}};
            caps->insert(id, QJsonObject{{"type", c.value("type").toString()}, {"instance", instance}, {"value", v}});
        }
    }
}
}

GoveeCloudDevice::GoveeCloudDevice(GoveeCloudDriver *drv, const QString &uid) : Device(drv, uid), m_cloud(drv) {}

void GoveeCloudDevice::loadExtra(const QJsonObject &o) {
    m_segments = o.value("segments").toInt();
    m_briMin = o.value("briMin").toInt(1);
    m_briMax = qMax(m_briMin + 1, o.value("briMax").toInt(100));
}

void GoveeCloudDevice::applyDevice(const QJsonObject &dev, const QJsonObject &models) {
    const QString sku = dev.value("sku").toString();
    const QString known = models.value(sku).toObject().value("name").toString();
    setModel(known.isEmpty() ? "Govee " + sku : known, sku);
    // the name given in the Govee Home app
    if (!dev.value("deviceName").toString().isEmpty()) setExternalName(dev.value("deviceName").toString(), "Govee Home");
    setKind(dev.value("type").toString() == "devices.types.socket" ? "switch" : "light");
    int caps = Power, segments = 0;
    for (const QJsonValue &v : dev.value("capabilities").toArray()) {
        const QJsonObject c = v.toObject();
        const QString type = c.value("type").toString(), inst = c.value("instance").toString();
        const QJsonObject p = c.value("parameters").toObject(), range = p.value("range").toObject();
        if (type == kRange && inst == "brightness") {
            caps |= Dim;
            m_briMin = range.value("min").toInt(1);
            m_briMax = qMax(m_briMin + 1, range.value("max").toInt(100));
        } else if (type == kColor && inst == "colorRgb") {
            caps |= Color;
        } else if (type == kColor && inst == "colorTemperatureK") {
            caps |= Temp;
            setKelvinRange(range.value("min").toInt(2000), range.value("max").toInt(9000));
        } else if (type == kSegment && inst == "segmentedColorRgb") {
            for (const QJsonValue &f : p.value("fields").toArray()) {
                const QJsonObject field = f.toObject();
                if (field.value("fieldName").toString() != "segment") continue;
                const QJsonObject er = field.value("elementRange").toObject();
                segments = er.contains("max") ? er.value("max").toInt() + 1
                         : !field.value("options").toArray().isEmpty() ? int(field.value("options").toArray().size())
                         : field.value("size").toObject().value("max").toInt();
            }
        }
    }
    setCaps(caps);
    if (segments != m_segments) {
        m_segments = qBound(0, segments, 255);
        emit changed();
        emit configChanged();
    }
}

void GoveeCloudDevice::applyState(const QJsonArray &capabilities) {
    bool online = true, on = this->on();
    int bri = brightness(), rgb = -1, kelvin = 0;
    for (const QJsonValue &v : capabilities) {
        const QJsonObject c = v.toObject();
        const QString inst = c.value("instance").toString();
        const QJsonValue val = c.value("state").toObject().value("value");
        if (inst == "online") online = val.isBool() ? val.toBool() : val.toVariant().toString() != "false";
        else if (inst == "powerSwitch") on = val.toInt() != 0;
        else if (inst == "brightness" && val.isDouble()) bri = 1 + qRound((val.toDouble() - m_briMin) * 99.0 / (m_briMax - m_briMin));
        else if (inst == "colorRgb" && val.isDouble()) rgb = val.toInt();
        else if (inst == "colorTemperatureK" && val.isDouble()) kelvin = val.toInt();
    }
    // when offline, Govee sends the last known values, which mean nothing
    if (!online) { reportOnline(false); return; }
    const bool white = kelvin > 0 && rgb <= 0;
    reportState(on, bri, white || rgb < 0 ? QColor() : QColor::fromRgb(QRgb(rgb)), white ? kelvin : rgb >= 0 ? 0 : colorTemp());
}

void GoveeCloudDevice::control(const QString &type, const QString &instance, const QJsonValue &value) {
    QPointer<GoveeCloudDevice> self(this);
    m_cloud->control(modelCode(), uid(), {{"type", type}, {"instance", instance}, {"value", value}},
                     [self](bool ok) { if (self && ok) self->reportOnline(true); });
}

void GoveeCloudDevice::sendPower(bool on) { control(kOnOff, "powerSwitch", on ? 1 : 0); }
void GoveeCloudDevice::sendBrightness(int v) { control(kRange, "brightness", m_briMin + qRound((v - 1) * (m_briMax - m_briMin) / 99.0)); }
void GoveeCloudDevice::sendColor(const QColor &c) { control(kColor, "colorRgb", int(c.rgb() & 0xFFFFFF)); }
void GoveeCloudDevice::sendColorTemp(int k) { control(kColor, "colorTemperatureK", k); }

void GoveeCloudDevice::setSegmentColors(const QList<QColor> &colors) {
    // one request per distinct colour, each naming all segments that get it
    QMap<int, QJsonArray> byColor;
    for (int i = 0; i < qMin(int(colors.size()), m_segments); ++i) byColor[int(colors[i].rgb() & 0xFFFFFF)] << i;
    for (auto it = byColor.cbegin(); it != byColor.cend(); ++it) {
        const QJsonObject value{{"segment", it.value()}, {"rgb", it.key()}};
        enqueue("segments", [this, value] { control(kSegment, "segmentedColorRgb", value); }, 600, false);
    }
}

GoveeCloudDriver::GoveeCloudDriver(DeviceManager *mgr) : Driver(mgr) {
    QFile f(":/data/models.json");
    if (f.open(QIODevice::ReadOnly)) m_models = QJsonDocument::fromJson(f.readAll()).object();
    m_pollTimer.setInterval(kPollMs);
    connect(&m_pollTimer, &QTimer::timeout, this, [this] {
        if (++m_ticks % kListEveryPolls == 0) fetchDevices(false);
        else pollStates();
    });
    // a light that turns up on the local network moves from the cloud list to its LAN entry
    connect(mgr, &DeviceManager::deviceAdded, this, [this](Device *d) {
        const QString key = d->uid().toUpper();
        if (d->brand() == "govee" && m_remote.contains(key)) QTimer::singleShot(0, this, [this, key] { place(key); });
    });
}

QString GoveeCloudDriver::baseUrl() {
    // TUXRGB_GOVEE_CLOUD_URL points TuxRGB at a stand-in server; for testing only
    QString u = qEnvironmentVariable("TUXRGB_GOVEE_CLOUD_URL", "https://openapi.api.govee.com");
    while (u.endsWith('/')) u.chop(1);
    return u;
}

void GoveeCloudDriver::start() {
    m_key = config()->section("goveecloud").value("key").toString();
    emit settingsChanged();
    if (!hasKey()) {
        for (Device *d : m_mgr->devices()) if (d->driver() == this) m_mgr->remove(d);
        return;
    }
    setStatus(tr("Connecting…"));
    m_pollTimer.start();
    // a moment later, so lights on the local network have answered and aren't listed twice
    QTimer::singleShot(3000, this, [this] { fetchDevices(true); });
}

Device *GoveeCloudDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new GoveeCloudDevice(this, uid);
    d->fromJson(saved);
    return d;
}

void GoveeCloudDriver::connectKey(const QString &key) {
    if (!key.trimmed().isEmpty()) m_key = key.trimmed();
    if (m_key.isEmpty()) { setStatus(tr("Enter the API key from the Govee Home app.")); return; }
    config()->setSection("goveecloud", {{"key", m_key}});
    emit settingsChanged();
    m_pauseUntil = 0;
    m_skuScenes.clear();
    m_failing = false;
    m_connected.clear();
    setStatus(tr("Connecting…"));
    m_pollTimer.start();
    fetchDevices(true);
}

void GoveeCloudDriver::disconnectAll() {
    m_key.clear();
    config()->setSection("goveecloud", {});
    m_pollTimer.stop();
    for (auto it = m_remote.cbegin(); it != m_remote.cend(); ++it)
        if (Device *twin = lanTwin(it->device)) {
            twin->setScenes({});
            if (twin->nameSource() == "Govee Home") twin->setExternalName({}, {});
        }
    m_remote.clear();
    m_skuScenes.clear();
    for (Device *d : m_mgr->devices()) if (d->driver() == this) m_mgr->remove(d);
    emit settingsChanged();
    setStatus(tr("Not connected."));
}

void GoveeCloudDriver::problem(const QString &text) {
    m_failing = true;
    setStatus(text);
}

void GoveeCloudDriver::call(const QString &path, const QJsonObject &payload, Reply done, bool background) {
    if (m_key.isEmpty() || (background && QDateTime::currentMSecsSinceEpoch() < m_pauseUntil)) { done(false, {}); return; }
    QJsonDocument body;
    if (!payload.isEmpty()) body = QJsonDocument(QJsonObject{{"requestId", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"payload", payload}});
    QPointer<GoveeCloudDriver> self(this);
    net::request(nam(), payload.isEmpty() ? "GET" : "POST", QUrl(baseUrl() + path), body,
        [self, done](bool ok, int status, const QJsonDocument &doc, const QByteArray &) {
            if (!self) return;
            const QJsonObject o = doc.object();
            const int code = o.contains("code") ? o.value("code").toInt() : status;
            if (status == 401 || status == 403 || code == 401 || code == 403) {
                self->problem(tr("Govee refused the API key. Check it, or ask for a new one in the Govee Home app."));
                done(false, o);
            } else if (status == 429 || code == 429) {
                self->m_pauseUntil = QDateTime::currentMSecsSinceEpoch() + kPauseMs;
                self->problem(tr("Govee's request limit is reached. TuxRGB tries again in a few minutes."));
                done(false, o);
            } else if (!ok && status == 0) {
                self->problem(tr("Can't reach the Govee cloud. Check the internet connection."));
                done(false, o);
            } else if (!ok || code != 200) {
                const QString msg = o.value("msg").toString(o.value("message").toString());
                self->problem(msg.isEmpty() ? tr("The Govee cloud answered with error %1.").arg(code)
                                            : tr("The Govee cloud answered: %1 (%2)").arg(msg).arg(code));
                done(false, o);
            } else {
                if (self->m_failing && !self->m_connected.isEmpty()) self->setStatus(self->m_connected);
                self->m_failing = false;
                done(true, o);
            }
        }, {{"Govee-API-Key", m_key.toUtf8()}}, 10000);
}

void GoveeCloudDriver::control(const QString &sku, const QString &device, const QJsonObject &capability, std::function<void(bool)> done) {
    call("/router/api/v1/device/control", {{"sku", sku}, {"device", device}, {"capability", capability}},
         [done](bool ok, const QJsonObject &) { if (done) done(ok); }, false);
}

Device *GoveeCloudDriver::lanTwin(const QString &device) const {
    for (Device *d : m_mgr->devices())
        if (d->brand() == "govee" && d->uid().compare(device, Qt::CaseInsensitive) == 0) return d;
    return nullptr;
}

void GoveeCloudDriver::fetchDevices(bool report) {
    QPointer<GoveeCloudDriver> self(this);
    call("/router/api/v1/user/devices", {}, [self, report](bool ok, const QJsonObject &o) {
        if (!self || !ok) return;
        QMap<QString, Remote> fresh;
        for (const QJsonValue &v : o.value("data").toArray()) {
            const QJsonObject d = v.toObject();
            const QString type = d.value("type").toString();
            // the account may also hold sensors, heaters, humidifiers...
            if (type != "devices.types.light" && type != "devices.types.socket") continue;
            Remote r{d.value("device").toString(), d.value("sku").toString(), d.value("deviceName").toString(), d, {}, {}};
            if (r.device.isEmpty()) continue;
            QHash<QString, QJsonObject> caps;
            parseScenes(d.value("capabilities").toArray(), &r.snapshots, &caps, "snapshot");
            r.sceneCaps = caps;
            fresh.insert(r.device.toUpper(), r);
        }
        for (auto it = self->m_remote.cbegin(); it != self->m_remote.cend(); ++it)
            if (!fresh.contains(it.key()))
                if (Device *twin = self->lanTwin(it->device)) twin->setScenes({});
        self->m_remote = fresh;
        for (Device *d : self->m_mgr->devices())
            if (d->driver() == self && !fresh.contains(d->uid().toUpper())) self->m_mgr->remove(d);
        int lan = 0, lights = 0;
        for (const QString &key : fresh.keys()) {
            self->place(key);
            lan += self->lanTwin(fresh[key].device) != nullptr;
            ++lights;
        }
        QHash<QString, QString> skus;   // model -> one device of it
        for (const Remote &r : fresh) if (!skus.contains(r.sku)) skus.insert(r.sku, r.device);
        for (auto it = skus.cbegin(); it != skus.cend(); ++it) {
            const SceneSet &s = self->m_skuScenes.value(it.key());
            if (!s.at.isValid() || s.at.elapsed() > kScenesMaxAge) self->fetchScenes(it.key(), it.value());
        }
        self->m_connected = lan == 0 ? tr("Connected: %n light(s) in the account.", "", lights)
                                     : tr("Connected: %n light(s) in the account, %1 of them also on the local network.", "", lights).arg(lan);
        if (report || self->status() != self->m_connected) self->setStatus(self->m_connected);
        self->pollStates();
    });
}

void GoveeCloudDriver::fetchScenes(const QString &sku, const QString &device) {
    m_skuScenes[sku].at.start();   // also when it fails: tried again after kScenesMaxAge, not on every list
    const QJsonObject payload{{"sku", sku}, {"device", device}};
    QPointer<GoveeCloudDriver> self(this);
    auto placeSku = [self, sku] {
        for (auto it = self->m_remote.cbegin(); it != self->m_remote.cend(); ++it)
            if (it->sku == sku) self->place(it.key());
    };
    call("/router/api/v1/device/scenes", payload, [self, sku, payload, placeSku](bool ok, const QJsonObject &o) {
        if (!self) return;
        if (ok) {
            SceneSet &s = self->m_skuScenes[sku];
            s.scenes.clear();
            parseScenes(o.value("payload").toObject().value("capabilities").toArray(), &s.scenes, &s.caps);
            placeSku();
        }
        self->call("/router/api/v1/device/diy-scenes", payload, [self, sku, placeSku](bool ok, const QJsonObject &o) {
            if (!self || !ok) return;
            SceneSet &s = self->m_skuScenes[sku];
            s.diy.clear();
            parseScenes(o.value("payload").toObject().value("capabilities").toArray(), &s.diy, &s.caps);
            placeSku();
        });
    });
}

void GoveeCloudDriver::place(const QString &key) {
    if (!m_remote.contains(key)) return;
    Remote &r = m_remote[key];
    const SceneSet s = m_skuScenes.value(r.sku);
    const QVariantList scenes = s.scenes + s.diy + r.snapshots;
    for (auto it = s.caps.cbegin(); it != s.caps.cend(); ++it) r.sceneCaps.insert(it.key(), it.value());
    QPointer<GoveeCloudDriver> self(this);
    auto apply = [self, key](const QString &scene) { if (self) self->applyScene(key, scene); };
    if (Device *twin = lanTwin(r.device)) {
        if (Device *cloud = findUid(r.device)) m_mgr->remove(cloud);   // it answered on the local network after all
        twin->setScenes(scenes, apply);
        if (twin->externalName().isEmpty() && !r.name.isEmpty()) twin->setExternalName(r.name, "Govee Home");
        return;
    }
    auto *d = qobject_cast<GoveeCloudDevice *>(findUid(r.device));
    const bool fresh = !d;
    if (fresh) d = new GoveeCloudDevice(this, r.device);
    d->applyDevice(r.raw, m_models);
    if (fresh) d = qobject_cast<GoveeCloudDevice *>(adopt(d));
    if (d) d->setScenes(scenes, apply);
}

void GoveeCloudDriver::applyScene(const QString &key, const QString &scene) {
    const Remote r = m_remote.value(key);
    if (!r.sceneCaps.contains(scene)) return;
    control(r.sku, r.device, r.sceneCaps.value(scene));
}

void GoveeCloudDriver::readState(GoveeCloudDevice *d) {
    QPointer<GoveeCloudDevice> dev(d);
    QPointer<GoveeCloudDriver> self(this);
    call("/router/api/v1/device/state", {{"sku", d->modelCode()}, {"device", d->uid()}}, [self, dev](bool ok, const QJsonObject &o) {
        if (!self || !dev) return;
        if (ok) dev->applyState(o.value("payload").toObject().value("capabilities").toArray());
        else if (QDateTime::currentMSecsSinceEpoch() >= self->m_pauseUntil) dev->reportOnline(false);
    });
}

void GoveeCloudDriver::pollStates() {
    QList<GoveeCloudDevice *> cloud;
    for (Device *d : m_mgr->devices())
        if (auto *c = qobject_cast<GoveeCloudDevice *>(d); c && c->driver() == this && !c->busy()) cloud << c;
    if (cloud.isEmpty()) return;
    // a few lights a minute, in turn, so many cloud lights still stay inside the daily allowance
    const int n = qMin(int(cloud.size()), kReadsPerPoll);
    for (int i = 0; i < n; ++i) readState(cloud[(m_pollNext + i) % cloud.size()]);
    m_pollNext = (m_pollNext + n) % int(cloud.size());
}
