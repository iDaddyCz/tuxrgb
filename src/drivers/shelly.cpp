#include <QPointer>
#include "shelly.h"
#include "core/mdns.h"
#include "core/net.h"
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
    if (component == "switch") { setCaps(Power); setKind("switch"); }
    else if (component == "light") setCaps(Power | Dim);
    else if (component == "cct") { setCaps(Power | Dim | Temp); setKelvinRange(2700, 6500); }
    else setCaps(Power | Dim | Color | Sync);
}

void ShellyDevice::rpc(const QString &method, const QList<QPair<QString, QString>> &args) {
    QUrl url = net::hostUrl(address()).resolved(QUrl(QStringLiteral("/rpc/%1.%2").arg(rpcName(), method)));
    QUrlQuery q;
    q.addQueryItem("id", QString::number(index));
    for (const auto &a : args) q.addQueryItem(a.first, a.second);
    url.setQuery(q);
    QPointer<ShellyDevice> self(this);
    net::get(m_shelly->http(), url, [self, method](bool ok, int status, const QJsonDocument &doc, const QByteArray &) {
        if (!self) return;
        if (status == 401) { self->setNote(tr("This Shelly has a password set. TuxRGB can't use password-protected Shelly devices yet.")); self->reportOnline(false); return; }
        if (!ok) { self->reportOnline(false); return; }
        if (method == "GetStatus") self->apply(doc.object());
    });
}

void ShellyDevice::refresh() { rpc("GetStatus", {}); }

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

void ShellyDriver::probe(const QString &address, bool manual) {
    QPointer<ShellyDriver> self(this);
    const QUrl base = net::hostUrl(address);
    net::get(nam(), base.resolved(QUrl("/rpc/Shelly.GetDeviceInfo")), [self, base, address, manual](bool ok, int status, const QJsonDocument &info, const QByteArray &) {
        if (!self) return;
        const QJsonObject di = info.object();
        if (!ok || !di.contains("mac")) {
            if (manual) self->setStatus(status == 401 ? tr("The Shelly at %1 has a password set; TuxRGB can't use it yet.").arg(address)
                                                     : tr("No Shelly (Gen2 or newer) answered at %1.").arg(address));
            return;
        }
        net::get(self->nam(), base.resolved(QUrl("/rpc/Shelly.GetStatus")), [self, di, address, manual](bool ok, int, const QJsonDocument &st, const QByteArray &) {
            if (!self || !ok) return;
            const QJsonObject all = st.object();
            int added = 0;
            static const QStringList kOutputs{"switch", "light", "rgb", "rgbw", "cct"};
            int outputs = 0;
            for (auto it = all.begin(); it != all.end(); ++it) outputs += kOutputs.contains(it.key().section(':', 0, 0));
            // Shelly devices usually carry no name of their own; the last MAC digits tell them apart
            const QString mac = di.value("mac").toString().toLower();
            const QString base = !di.value("name").toString().isEmpty() ? di.value("name").toString()
                               : QStringLiteral("%1 %2").arg(di.value("app").toString("Shelly"), mac.right(4).toUpper());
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
                d->apply(it.value().toObject());
                ++added;
            }
            if (manual) self->setStatus(added ? tr("Added %n output(s) from the Shelly at %1.", "", added).arg(address)
                                              : tr("The Shelly at %1 has no light or switch outputs.").arg(address));
        });
    });
}
