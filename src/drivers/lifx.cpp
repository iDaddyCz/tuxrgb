#include "lifx.h"
#include <QRandomGenerator>
#include <QtEndian>

namespace {
constexpr quint16 kPort = 56700;
enum : quint16 { GetService = 2, StateService = 3, LightGet = 101, LightSetColor = 102, LightState = 107, LightSetPower = 117 };
QByteArray le16(quint16 v) { QByteArray b(2, 0); qToLittleEndian(v, b.data()); return b; }
QByteArray le32(quint32 v) { QByteArray b(4, 0); qToLittleEndian(v, b.data()); return b; }
}

LifxDevice::LifxDevice(LifxDriver *drv, const QString &uid) : Device(drv, uid), m_lifx(drv) {
    setCaps(Power | Dim | Color | Temp | Sync);
    setKelvinRange(2500, 9000);
    target = uid.toULongLong(nullptr, 16);
}

void LifxDevice::refresh() { m_lifx->send(QHostAddress(address()), target, LightGet, {}, false, true); }

void LifxDevice::sendPower(bool on) { m_lifx->send(QHostAddress(address()), target, LightSetPower, le16(on ? 65535 : 0) + le32(0)); }

void LifxDevice::setHsbk(int hue, int sat, int bri, int kelvin) {
    QByteArray p(1, 0);
    p += le16(quint16(hue)) + le16(quint16(sat)) + le16(quint16(bri)) + le16(quint16(kelvin)) + le32(0);
    m_lifx->send(QHostAddress(address()), target, LightSetColor, p);
}

void LifxDevice::sendBrightness(int v) {
    const QColor c = color();
    if (colorTemp() > 0) setHsbk(0, 0, v * 65535 / 100, colorTemp());
    else setHsbk(qMax(0, c.hsvHue()) * 65535 / 360, c.hsvSaturation() * 65535 / 255, v * 65535 / 100, 3500);
}

void LifxDevice::sendColor(const QColor &c) {
    setHsbk(qMax(0, c.hsvHue()) * 65535 / 360, c.hsvSaturation() * 65535 / 255, brightness() * 65535 / 100, 3500);
}

void LifxDevice::sendColorTemp(int k) { setHsbk(0, 0, brightness() * 65535 / 100, k); }

void LifxDevice::streamBegin(int brightness) {
    m_streamBrightness = brightness;
    enqueue("power", [this] { sendPower(true); });
}

void LifxDevice::streamFrame(const QList<QColor> &colors) {
    const QColor c = average(colors);
    setHsbk(qMax(0, c.hsvHue()) * 65535 / 360, c.hsvSaturation() * 65535 / 255, c.value() * m_streamBrightness * 65535 / 25500, 3500);
}

LifxDriver::LifxDriver(DeviceManager *mgr) : Driver(mgr), m_source(QRandomGenerator::global()->generate() | 2) {
    // replies to a broadcast come to the sending port, so a fixed one lets a firewall rule allow them
    if (!m_sock.bind(QHostAddress::AnyIPv4, kPort, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) m_sock.bind(QHostAddress::AnyIPv4, 0);
    connect(&m_sock, &QUdpSocket::readyRead, this, &LifxDriver::readPending);
}

void LifxDriver::send(const QHostAddress &to, quint64 target, quint16 type, const QByteArray &payload, bool tagged, bool resRequired) {
    if (to.isNull()) return;
    QByteArray h;
    h += le16(quint16(36 + payload.size()));
    h += le16(quint16(1024 | 0x1000 | (tagged ? 0x2000 : 0)));
    h += le32(m_source);
    QByteArray t(8, 0);
    qToLittleEndian(target, t.data());
    h += t + QByteArray(6, 0);
    h += char(resRequired ? 1 : 0);
    h += char(++m_seq);
    h += QByteArray(8, 0) + le16(type) + QByteArray(2, 0);
    m_sock.writeDatagram(h + payload, to, kPort);
}

void LifxDriver::scan() {
    send(QHostAddress::Broadcast, 0, GetService, {}, true);
    for (Device *d : m_mgr->devices())
        if (d->driver() == this) send(QHostAddress(d->address()), 0, GetService, {}, true);
}

void LifxDriver::addByAddress(const QString &address) {
    const QHostAddress a(address);
    if (a.isNull()) { setStatus(tr("“%1” is not an IP address.").arg(address)); return; }
    send(a, 0, GetService, {}, true);
    setStatus(tr("Asked %1 to answer.").arg(address));
}

Device *LifxDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new LifxDevice(this, uid);
    d->fromJson(saved);
    return d;
}

void LifxDriver::readPending() {
    while (m_sock.hasPendingDatagrams()) {
        QByteArray buf(int(m_sock.pendingDatagramSize()), Qt::Uninitialized);
        QHostAddress from;
        m_sock.readDatagram(buf.data(), buf.size(), &from);
        if (buf.size() < 36) continue;
        const auto *p = reinterpret_cast<const uchar *>(buf.constData());
        const quint64 target = qFromLittleEndian<quint64>(p + 8);
        const quint16 type = qFromLittleEndian<quint16>(p + 32);
        const QString uid = QString::number(target, 16).rightJustified(16, '0');
        const QString ip = QHostAddress(from.toIPv4Address()).toString();
        if (type == StateService) {
            auto *d = qobject_cast<LifxDevice *>(findUid(uid));
            if (!d) {
                d = new LifxDevice(this, uid);
                d->setModel("LIFX light");
            }
            d->setAddress(ip);
            d = qobject_cast<LifxDevice *>(adopt(d));
            if (d) { d->reportOnline(true); d->refresh(); }
        } else if (type == LightState && buf.size() >= 36 + 52) {
            auto *d = qobject_cast<LifxDevice *>(findUid(uid));
            if (!d) continue;
            const uchar *s = p + 36;
            const int hue = qFromLittleEndian<quint16>(s), sat = qFromLittleEndian<quint16>(s + 2);
            const int bri = qFromLittleEndian<quint16>(s + 4), kelvin = qFromLittleEndian<quint16>(s + 6);
            const int power = qFromLittleEndian<quint16>(s + 10);
            const QString label = QString::fromUtf8(reinterpret_cast<const char *>(s + 12), 32).section(QChar(0), 0, 0);
            if (!label.isEmpty() && d->model() == "LIFX light") d->setModel(label, "LIFX");
            const bool white = sat < 655;
            d->reportState(power > 0, (bri * 100 + 32767) / 65535, white ? QColor() : QColor::fromHsv(hue * 359 / 65535, sat * 255 / 65535, 255), white ? kelvin : 0);
        }
    }
}
