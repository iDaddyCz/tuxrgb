#include <QPointer>
#include "homeassistant.h"
#include "core/config.h"
#include "core/net.h"
#include <QJsonArray>

HaDevice::HaDevice(HomeAssistantDriver *drv, const QString &entity) : Device(drv, entity), m_ha(drv) {}

void HaDevice::service(const QString &name, QJsonObject data, bool coalesce) {
    data["entity_id"] = uid();
    if (coalesce && m_inFlight) { m_nextStream = data; return; }   // keep only the newest frame
    m_inFlight = true;
    QPointer<HaDevice> self(this);
    m_ha->callService(name, data, [self, name, coalesce](bool ok) {
        if (!self) return;
        self->m_inFlight = false;
        if (!ok) self->reportOnline(false);
        if (coalesce && !self->m_nextStream.isEmpty()) {
            const QJsonObject next = self->m_nextStream;
            self->m_nextStream = {};
            self->service(name, next, true);
        }
    });
}

void HaDevice::sendColor(const QColor &c) { service("turn_on", {{"rgb_color", QJsonArray{c.red(), c.green(), c.blue()}}}); }

void HaDevice::streamFrame(const QList<QColor> &colors) {
    const QColor c = average(colors);
    service("turn_on", {{"rgb_color", QJsonArray{c.red(), c.green(), c.blue()}},
                        {"brightness_pct", qBound(1, c.value() * m_streamBrightness / 255, 100)}, {"transition", 0}}, true);
}

void HaDevice::restore(const Snapshot &s) {
    if (!s.known) return;
    if (!s.on) { enqueue("restore", [this] { service("turn_off", {}); }, 400, false); return; }
    QJsonObject d;
    if (canDim()) d["brightness_pct"] = s.brightness;
    if (s.colorTemp > 0 && canTemp()) d["color_temp_kelvin"] = s.colorTemp;
    else if (canColor()) d["rgb_color"] = QJsonArray{s.color.red(), s.color.green(), s.color.blue()};
    enqueue("restore", [this, d] { service("turn_on", d); }, 400, false);
}

void HaDevice::apply(const QJsonObject &st) {
    const QJsonObject a = st.value("attributes").toObject();
    const QStringList modes = a.value("supported_color_modes").toVariant().toStringList();
    int caps = Power;
    for (const QString &m : modes) {
        if (m != "onoff") caps |= Dim;
        if (m == "color_temp") caps |= Temp;
        if (QStringList{"hs", "xy", "rgb", "rgbw", "rgbww"}.contains(m)) caps |= Color | Sync;
    }
    setCaps(caps);
    setKelvinRange(a.value("min_color_temp_kelvin").toInt(2000), a.value("max_color_temp_kelvin").toInt(6500));
    setModel(a.value("friendly_name").toString(uid()), uid());
    const QString state = st.value("state").toString();
    if (state == "unavailable") { reportOnline(false); return; }
    const QJsonArray rgb = a.value("rgb_color").toArray();
    const bool ct = a.value("color_mode").toString() == "color_temp";
    reportState(state == "on", a.contains("brightness") && !a.value("brightness").isNull() ? (a.value("brightness").toInt() * 100 + 127) / 255 : brightness(),
                rgb.size() >= 3 ? QColor(rgb[0].toInt(), rgb[1].toInt(), rgb[2].toInt()) : QColor(),
                ct ? a.value("color_temp_kelvin").toInt() : 0);
}

HomeAssistantDriver::HomeAssistantDriver(DeviceManager *mgr) : Driver(mgr) {}

void HomeAssistantDriver::start() {
    const QJsonObject s = config()->section("homeassistant");
    m_url = s.value("url").toString();
    m_token = s.value("token").toString();
    emit settingsChanged();
    if (hasToken()) fetch(false);
}

void HomeAssistantDriver::connectTo(const QString &url, const QString &token) {
    QString u = url.trimmed();
    while (u.endsWith('/')) u.chop(1);
    if (u.isEmpty()) { setStatus(tr("Enter the address of your Home Assistant.")); return; }
    if (!u.contains("://")) u = "http://" + u;
    m_url = u;
    if (!token.trimmed().isEmpty()) m_token = token.trimmed();
    if (m_token.isEmpty()) { setStatus(tr("Enter a long-lived access token (your profile → Security in Home Assistant).")); return; }
    config()->setSection("homeassistant", {{"url", m_url}, {"token", m_token}});
    emit settingsChanged();
    setStatus(tr("Connecting…"));
    fetch(true);
}

void HomeAssistantDriver::disconnectAll() {
    m_url.clear();
    m_token.clear();
    config()->setSection("homeassistant", {});
    emit settingsChanged();
    setStatus(tr("Not connected."));
}

void HomeAssistantDriver::poll() {
    if (hasToken() && ++m_polls % 2 == 0) fetch(false);   // every 8 s
}

Device *HomeAssistantDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new HaDevice(this, uid);
    d->fromJson(saved);
    return d;
}

void HomeAssistantDriver::fetch(bool report) {
    if (m_fetching || !hasToken()) return;
    m_fetching = true;
    QPointer<HomeAssistantDriver> self(this);
    net::get(nam(), QUrl(m_url + "/api/states"), [self, report](bool ok, int status, const QJsonDocument &doc, const QByteArray &) {
        if (!self) return;
        self->m_fetching = false;
        if (!ok) {
            self->setStatus(status == 401 ? tr("Home Assistant refused the token.") : tr("Can't reach Home Assistant at %1.").arg(self->m_url));
            for (Device *d : self->m_mgr->devices()) if (d->driver() == self) d->reportOnline(false);
            return;
        }
        int n = 0;
        for (const QJsonValue &v : doc.array()) {
            const QJsonObject st = v.toObject();
            const QString id = st.value("entity_id").toString();
            if (!id.startsWith("light.")) continue;
            auto *d = qobject_cast<HaDevice *>(self->findUid(id));
            if (!d) {
                d = new HaDevice(self, id);
                d->setAddress(id);
                d = qobject_cast<HaDevice *>(self->adopt(d));
                if (!d) continue;
            }
            d->apply(st);
            ++n;
        }
        if (report || self->status().isEmpty() || self->status().startsWith(tr("Can't")) || self->status().startsWith(tr("Connecting")))
            self->setStatus(tr("Connected: %n light(s).", "", n));
    }, {{"Authorization", "Bearer " + m_token.toUtf8()}}, 8000);
}

void HomeAssistantDriver::callService(const QString &service, const QJsonObject &data, std::function<void(bool)> done) {
    if (!hasToken()) { if (done) done(false); return; }
    net::request(nam(), "POST", QUrl(m_url + "/api/services/light/" + service), QJsonDocument(data),
                 [done](bool ok, int, const QJsonDocument &, const QByteArray &) { if (done) done(ok); },
                 {{"Authorization", "Bearer " + m_token.toUtf8()}}, 6000);
}
