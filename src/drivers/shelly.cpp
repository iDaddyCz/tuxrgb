#include <QPointer>
#include "shelly.h"
#include "core/config.h"
#include "core/digestauth.h"
#include "core/mdns.h"
#include <QJsonArray>
#include <QUrlQuery>

ShellyDevice::ShellyDevice(ShellyDriver *drv, const QString &uid) : Device(drv, uid), m_shelly(drv) {}

QString ShellyDevice::rpcName() const {
    if (component == "rgbw") return "RGBW";
    if (component == "rgb") return "RGB";
    if (component == "cct") return "CCT";
    return component.left(1).toUpper() + component.mid(1);   // Switch, Light
}

void ShellyDevice::setup() {
    if (component == "locked") { setCaps(0); setNeedsPassword(true); m_lockedAt.invalidate(); }
    else if (component == "switch") { setCaps(Power); setKind("switch"); }
    else if (component == "light") setCaps(Power | Dim);
    else if (component == "cct") { setCaps(Power | Dim | Temp); setKelvinRange(2700, 6500); }
    else setCaps(Power | Dim | Color | Sync);
}

bool ShellyDevice::hasPassword() const { return m_shelly->hasDevicePassword(macAddress()); }
void ShellyDevice::setPassword(const QString &password) { m_shelly->setDevicePassword(macAddress(), password); }

void ShellyDevice::setNeedsPassword(bool v) {
    if (v) {
        m_lockedAt.restart();
        setNote(m_shelly->passwordFor(macAddress()).isEmpty()
                    ? tr("This Shelly is protected with a password. Enter it below; the user name is always admin.")
                    : tr("The Shelly didn't accept the password. Check it in the Shelly app or on the device's own web page."));
    } else if (m_needsPassword) {
        setNote({});
    }
    if (v == m_needsPassword) return;
    m_needsPassword = v;
    emit changed();
}

void ShellyDevice::rpc(const QString &method, const QList<QPair<QString, QString>> &args) {
    if (component == "locked") return;
    QUrl url = net::hostUrl(address()).resolved(QUrl(QStringLiteral("/rpc/%1.%2").arg(rpcName(), method)));
    QUrlQuery q;
    q.addQueryItem("id", QString::number(index));
    for (const auto &a : args) q.addQueryItem(a.first, a.second);
    url.setQuery(q);
    QPointer<ShellyDevice> self(this);
    m_shelly->get(address(), macAddress(), url, [self, method](bool ok, int status, const QJsonDocument &doc, const QByteArray &) {
        if (!self) return;
        if (status == 401) { self->setNeedsPassword(true); self->reportOnline(false); return; }
        if (!ok) { self->reportOnline(false); return; }
        self->setNeedsPassword(false);
        if (method == "GetStatus") self->apply(doc.object());
    });
}

void ShellyDevice::refresh() {
    // A device that refused us is asked again only every 30 s; a locked stand-in only once there
    // is a password to try (and by every search).
    if (m_needsPassword && m_lockedAt.isValid() && m_lockedAt.elapsed() < 30000) return;
    if (component != "locked") rpc("GetStatus", {});
    else if (!m_shelly->passwordFor(macAddress()).isEmpty()) { m_lockedAt.restart(); m_shelly->reprobe(address()); }
}

void ShellyDevice::apply(const QJsonObject &s) {
    const QJsonArray rgb = s.value("rgb").toArray();
    const QColor c = rgb.size() >= 3 ? QColor(rgb[0].toInt(), rgb[1].toInt(), rgb[2].toInt()) : QColor();
    reportState(s.value("output").toBool(), s.value("brightness").toInt(100), c, component == "cct" ? s.value("ct").toInt() : 0);
}

ShellyDriver::ShellyDriver(DeviceManager *mgr) : Driver(mgr) {
    connect(Mdns::instance(), &Mdns::found, this, [this](const QString &type, const QString &, const QString &address, int, const QStringList &) {
        if (type == "_shelly._tcp") probe(address, false);
    });
}

void ShellyDriver::scan() { Mdns::instance()->browse("_shelly._tcp"); }

Device *ShellyDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new ShellyDevice(this, uid);
    d->fromJson(saved);
    d->setup();
    return d;
}

void ShellyDriver::get(const QString &address, const QString &mac, const QUrl &url, net::Done done) {
    // one challenge cache per device and password, so the default and a device's own password don't mix
    auto &auth = m_auth[address + '|' + mac];
    if (!auth) auth = std::make_shared<DigestAuth>();
    auth->setCredentials("admin", passwordFor(mac));
    net::authGet(nam(), url, auth, std::move(done));
}

QString ShellyDriver::passwordFor(const QString &mac) const {
    const QJsonObject s = config()->section("shelly");
    const QString own = s.value("passwords").toObject().value(mac).toString();
    return own.isEmpty() ? s.value("defaultPassword").toString() : own;
}

bool ShellyDriver::hasDevicePassword(const QString &mac) const {
    return !mac.isEmpty() && !config()->section("shelly").value("passwords").toObject().value(mac).toString().isEmpty();
}

bool ShellyDriver::hasDefaultPassword() const { return !config()->section("shelly").value("defaultPassword").toString().isEmpty(); }

void ShellyDriver::setDevicePassword(const QString &mac, const QString &password) {
    if (mac.isEmpty()) return;
    QJsonObject s = config()->section("shelly");
    QJsonObject pw = s.value("passwords").toObject();
    if (password.isEmpty()) pw.remove(mac);
    else pw[mac] = password;
    s["passwords"] = pw;
    config()->setSection("shelly", s);
    for (Device *x : m_mgr->devices())
        if (auto *d = qobject_cast<ShellyDevice *>(x); d && d->macAddress() == mac) emit d->changed();
    emit passwordsChanged();
    retryLocked(mac);
}

void ShellyDriver::setDefaultPassword(const QString &password) {
    QJsonObject s = config()->section("shelly");
    if (password.isEmpty()) s.remove("defaultPassword");
    else s["defaultPassword"] = password;
    config()->setSection("shelly", s);
    emit passwordsChanged();
    setStatus(password.isEmpty() ? tr("No default password.") : tr("Default password saved."));
    retryLocked();
}

// Asks the locked devices (all, or the one with this MAC) again with the current password.
void ShellyDriver::retryLocked(const QString &mac) {
    QStringList addresses;
    for (Device *x : m_mgr->devices()) {
        auto *d = qobject_cast<ShellyDevice *>(x);
        if (!d || (!mac.isEmpty() && d->macAddress() != mac)) continue;
        if ((d->needsPassword() || !mac.isEmpty()) && !d->address().isEmpty() && !addresses.contains(d->address()))
            addresses << d->address();
    }
    for (const QString &a : addresses) probe(a, false);
}

// Shelly devices usually carry no name of their own; the last MAC digits tell them apart
static QString baseName(const QJsonObject &di) {
    const QString mac = di.value("mac").toString().toLower();
    return !di.value("name").toString().isEmpty() ? di.value("name").toString()
         : QStringLiteral("%1 %2").arg(di.value("app").toString("Shelly"), mac.right(4).toUpper());
}

void ShellyDriver::probe(const QString &address, bool manual) {
    QPointer<ShellyDriver> self(this);
    const QUrl base = net::hostUrl(address);
    // Shelly.GetDeviceInfo stays readable when a password is set; it tells us the MAC
    get(address, {}, base.resolved(QUrl("/rpc/Shelly.GetDeviceInfo")), [self, base, address, manual](bool ok, int status, const QJsonDocument &info, const QByteArray &) {
        if (!self) return;
        const QJsonObject di = info.object();
        if (!ok || !di.contains("mac")) {
            if (manual) self->setStatus(status == 401 ? tr("The Shelly at %1 wants a password even for its device info. Set the default Shelly password below, then add it again.").arg(address)
                                                     : tr("No Shelly (Gen2 or newer) answered at %1.").arg(address));
            return;
        }
        const QString mac = di.value("mac").toString().toLower();
        self->get(address, mac, base.resolved(QUrl("/rpc/Shelly.GetStatus")), [self, di, mac, address, manual](bool ok, int status, const QJsonDocument &st, const QByteArray &) {
            if (!self) return;
            if (status == 401) { self->locked(address, mac, di, manual); return; }
            if (!ok) return;
            const QJsonObject all = st.object();
            int added = 0;
            static const QStringList kOutputs{"switch", "light", "rgb", "rgbw", "cct"};
            int outputs = 0;
            for (auto it = all.begin(); it != all.end(); ++it) outputs += kOutputs.contains(it.key().section(':', 0, 0));
            const QString base = baseName(di);
            for (auto it = all.begin(); it != all.end(); ++it) {
                const QString comp = it.key().section(':', 0, 0);
                if (!kOutputs.contains(comp)) continue;
                const int idx = it.key().section(':', 1).toInt();
                const QString uid = mac + "-" + comp + QString::number(idx);
                auto *d = qobject_cast<ShellyDevice *>(self->findUid(uid));
                if (!d) {
                    d = new ShellyDevice(self, uid);
                    d->component = comp;
                    d->index = idx;
                    d->setup();
                }
                d->setModel(outputs > 1 ? tr("%1, output %2").arg(base).arg(idx + 1) : base, di.value("model").toString());
                d->setAddress(address);
                d = qobject_cast<ShellyDevice *>(self->adopt(d));
                if (!d) continue;
                d->setNeedsPassword(false);
                d->apply(it.value().toObject());
                ++added;
            }
            // the password worked: the stand-in for the locked device makes way for its outputs
            if (Device *placeholder = self->findUid(mac + "-locked")) self->m_mgr->remove(placeholder);
            if (manual) self->setStatus(added ? tr("Added %n output(s) from the Shelly at %1.", "", added).arg(address)
                                              : tr("The Shelly at %1 has no light or switch outputs.").arg(address));
        });
    });
}

// The device wants a password we don't have (or it refused ours). Its outputs can't be listed
// without one, so a device seen for the first time shows up as a single locked entry.
void ShellyDriver::locked(const QString &address, const QString &mac, const QJsonObject &di, bool manual) {
    bool known = false;
    for (Device *x : m_mgr->devices()) {
        auto *d = qobject_cast<ShellyDevice *>(x);
        if (!d || d->component == "locked" || d->macAddress() != mac) continue;
        d->setAddress(address);
        d->setNeedsPassword(true);
        d->reportOnline(false);
        known = true;
    }
    if (!known) {
        auto *d = qobject_cast<ShellyDevice *>(findUid(mac + "-locked"));
        if (!d) {
            d = new ShellyDevice(this, mac + "-locked");
            d->component = "locked";
            d->setup();
        }
        d->setModel(baseName(di), di.value("model").toString());
        d->setAddress(address);
        if ((d = qobject_cast<ShellyDevice *>(adopt(d)))) {
            d->setNeedsPassword(true);
            d->reportOnline(false);
        }
    }
    if (manual) setStatus(tr("The Shelly at %1 has a password. Enter it on its page under Lights.").arg(address));
}
