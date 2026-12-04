#include <QPointer>
#include "wled.h"
#include "core/mdns.h"
#include "core/net.h"
#include <QHostAddress>
#include <QJsonArray>

WledDevice::WledDevice(WledDriver *drv, const QString &uid) : Device(drv, uid), m_wled(drv) {
    setCaps(Power | Dim | Color | Sync | Segments | EditBars);
}

void WledDevice::post(const QJsonObject &state) {
    QPointer<WledDevice> self(this);
    net::request(m_wled->http(), "POST", net::hostUrl(address()).resolved(QUrl("/json/state")), QJsonDocument(state),
                 [self](bool ok, int, const QJsonDocument &, const QByteArray &) { if (self && !ok) self->reportOnline(false); });
}

void WledDevice::sendColor(const QColor &c) {
    // fx 0 = solid, so the colour is what shows
    post({{"seg", QJsonArray{QJsonObject{{"id", 0}, {"fx", 0}, {"col", QJsonArray{QJsonArray{c.red(), c.green(), c.blue()}}}}}}});
}

void WledDevice::restore(const Snapshot &s) {
    if (!s.known) return;
    post({{"on", s.on}, {"bri", qBound(1, s.brightness * 255 / 100, 255)}});
}

void WledDevice::refresh() {
    QPointer<WledDevice> self(this);
    net::get(m_wled->http(), net::hostUrl(address()).resolved(QUrl("/json/state")), [self](bool ok, int, const QJsonDocument &doc, const QByteArray &) {
        if (!self) return;
        if (ok) self->applyState(doc.object());
        // lights added by hand are not probed again after a restart, so their effects come here
        if (ok && self->m_effects.isEmpty() && !self->m_presetsAt.isValid())
            net::get(self->m_wled->http(), net::hostUrl(self->address()).resolved(QUrl("/json/effects")),
                     [self](bool ok, int, const QJsonDocument &doc, const QByteArray &) { if (self && ok) self->loadScenes(doc.array()); });
    });
}

void WledDevice::loadScenes(const QJsonArray &effects) {
    QVariantList fx;
    for (int i = 0; i < effects.size(); ++i) {
        const QString n = effects[i].toString();
        if (n.isEmpty() || n == "RSVD" || n == "-") continue;   // reserved slots
        fx << QVariantMap{{"id", "fx:" + QString::number(i)}, {"name", n}, {"category", "Effects"}};
    }
    std::sort(fx.begin(), fx.end(), [](const QVariant &a, const QVariant &b) {
        return QString::localeAwareCompare(a.toMap().value("name").toString(), b.toMap().value("name").toString()) < 0;
    });
    m_effects = fx;
    publishScenes();
    // presets only change when someone saves one in WLED, so they are read every few minutes at most
    if (m_presetsAt.isValid() && m_presetsAt.elapsed() < 300000) return;
    m_presetsAt.start();
    QPointer<WledDevice> self(this);
    net::get(m_wled->http(), net::hostUrl(address()).resolved(QUrl("/presets.json")), [self](bool ok, int, const QJsonDocument &doc, const QByteArray &) {
        if (!self || !ok) return;
        const QJsonObject all = doc.object();
        QList<int> ids;
        for (auto it = all.begin(); it != all.end(); ++it)
            if (it.key().toInt() > 0 && !it.value().toObject().isEmpty()) ids << it.key().toInt();   // "0" is a placeholder
        std::sort(ids.begin(), ids.end());
        QVariantList ps;
        for (int id : ids) {
            const QString n = all.value(QString::number(id)).toObject().value("n").toString();
            ps << QVariantMap{{"id", "ps:" + QString::number(id)}, {"name", n.isEmpty() ? tr("Preset %1").arg(id) : n}, {"category", "Presets"}};
        }
        self->m_presets = ps;
        self->publishScenes();
    });
}

void WledDevice::publishScenes() { setScenes(m_presets + m_effects); }

void WledDevice::applyScene(const QString &id) {
    if (findScene(id) != id) return;
    const int n = id.mid(3).toInt();
    noteSceneStarted();
    if (id.startsWith("ps:")) enqueue("scene", [this, n] { post({{"ps", n}}); });
    else enqueue("scene", [this, n] { post({{"on", true}, {"seg", QJsonArray{QJsonObject{{"id", 0}, {"fx", n}}}}}); });
}

void WledDevice::applyState(const QJsonObject &st) {
    const QJsonArray col = st.value("seg").toArray().first().toObject().value("col").toArray().first().toArray();
    const QColor c = col.size() >= 3 ? QColor(col[0].toInt(), col[1].toInt(), col[2].toInt()) : QColor();
    reportState(st.value("on").toBool(), (st.value("bri").toInt(255) * 100 + 127) / 255, c, 0);
}

void WledDevice::streamFrame(const QList<QColor> &colors) {
    const QHostAddress to(address().section(':', 0, 0));
    if (to.isNull()) return;
    const int total = qMin(int(colors.size()), qMax(1, ledCount() > 0 ? ledCount() : int(colors.size())));
    // DNRGB: [4, timeout s, start hi, start lo, r, g, b, ...], at most 489 LEDs per packet
    for (int start = 0; start < total; start += 489) {
        const int n = qMin(489, total - start);
        QByteArray p;
        p.append(char(4)).append(char(2)).append(char(start >> 8)).append(char(start & 0xFF));
        for (int i = start; i < start + n; ++i) {
            const QColor &c = colors[i];
            p.append(char(c.red() * m_streamBrightness / 100)).append(char(c.green() * m_streamBrightness / 100)).append(char(c.blue() * m_streamBrightness / 100));
        }
        m_wled->udp()->writeDatagram(p, to, 21324);
    }
}

WledDriver::WledDriver(DeviceManager *mgr) : Driver(mgr) {
    m_udp.bind(QHostAddress::AnyIPv4, 0);
    connect(Mdns::instance(), &Mdns::found, this, [this](const QString &type, const QString &, const QString &address, int port, const QStringList &) {
        if (type == "_wled._tcp") probe(port == 80 ? address : address + ":" + QString::number(port), false);
    });
}

void WledDriver::scan() { Mdns::instance()->browse("_wled._tcp"); }

Device *WledDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new WledDevice(this, uid);
    d->fromJson(saved);
    d->setLedCount(saved.value("leds").toInt());
    return d;
}

void WledDriver::probe(const QString &address, bool manual) {
    QPointer<WledDriver> self(this);
    net::get(nam(), net::hostUrl(address).resolved(QUrl("/json")), [self, address, manual](bool ok, int, const QJsonDocument &doc, const QByteArray &) {
        if (!self) return;
        const QJsonObject info = doc.object().value("info").toObject();
        const QString mac = info.value("mac").toString();
        if (!ok || mac.isEmpty()) {
            if (manual) self->setStatus(tr("No WLED controller answered at %1.").arg(address));
            return;
        }
        auto *d = qobject_cast<WledDevice *>(self->findUid(mac));
        if (!d) {
            d = new WledDevice(self, mac);
            d->setModel(info.value("name").toString("WLED"), "WLED " + info.value("ver").toString());
        }
        d->setAddress(address);
        d->setLedCount(info.value("leds").toObject().value("count").toInt());
        d = qobject_cast<WledDevice *>(self->adopt(d));
        if (d) {
            d->applyState(doc.object().value("state").toObject());
            d->loadScenes(doc.object().value("effects").toArray());   // /json carries the effect names too
        }
        if (manual) self->setStatus(tr("Added %1.").arg(info.value("name").toString(address)));
    });
}
