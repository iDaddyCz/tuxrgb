#include "wiz.h"
#include <QJsonDocument>

WizDevice::WizDevice(WizDriver *drv, const QString &uid) : Device(drv, uid), m_wiz(drv) {
    setCaps(Power | Dim | Color | Temp | Sync);
    setKelvinRange(2200, 6500);
}

void WizDevice::pilot(const QJsonObject &params) { m_wiz->send(QHostAddress(address()), "setPilot", params); }
void WizDevice::refresh() { m_wiz->send(QHostAddress(address()), "getPilot"); }

void WizDevice::streamFrame(const QList<QColor> &colors) {
    const QColor c = average(colors);
    pilot({{"r", c.red()}, {"g", c.green()}, {"b", c.blue()}, {"dimming", qBound(10, c.value() * m_streamBrightness / 255, 100)}});
}

WizDriver::WizDriver(DeviceManager *mgr) : Driver(mgr) {
    if (!m_sock.bind(QHostAddress::AnyIPv4, 38900, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) m_sock.bind(QHostAddress::AnyIPv4, 0);
    connect(&m_sock, &QUdpSocket::readyRead, this, &WizDriver::readPending);
}

void WizDriver::send(const QHostAddress &to, const QString &method, const QJsonObject &params) {
    if (to.isNull()) return;
    m_sock.writeDatagram(QJsonDocument(QJsonObject{{"method", method}, {"params", params}}).toJson(QJsonDocument::Compact), to, 38899);
}

void WizDriver::scan() {
    send(QHostAddress::Broadcast, "getPilot");
    for (Device *d : m_mgr->devices())
        if (d->driver() == this) d->refresh();
}

void WizDriver::addByAddress(const QString &address) {
    const QHostAddress a(address);
    if (a.isNull()) { setStatus(tr("“%1” is not an IP address.").arg(address)); return; }
    send(a, "getPilot");
    setStatus(tr("Asked %1 to answer.").arg(address));
}

Device *WizDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new WizDevice(this, uid);
    d->fromJson(saved);
    return d;
}

void WizDriver::readPending() {
    while (m_sock.hasPendingDatagrams()) {
        QByteArray buf(int(m_sock.pendingDatagramSize()), Qt::Uninitialized);
        QHostAddress from;
        m_sock.readDatagram(buf.data(), buf.size(), &from);
        const QJsonObject msg = QJsonDocument::fromJson(buf).object();
        const QJsonObject r = msg.value("result").toObject();
        if (msg.value("method").toString() != "getPilot" || !r.contains("mac")) continue;
        const QString mac = r.value("mac").toString();
        auto *d = qobject_cast<WizDevice *>(findUid(mac));
        if (!d) {
            d = new WizDevice(this, mac);
            d->setModel("WiZ light", "WiZ");
        }
        d->setAddress(QHostAddress(from.toIPv4Address()).toString());
        d = qobject_cast<WizDevice *>(adopt(d));
        if (!d) continue;
        const int temp = r.value("temp").toInt();
        d->reportState(r.value("state").toBool(), r.value("dimming").toInt(100),
                       r.contains("r") ? QColor(r.value("r").toInt(), r.value("g").toInt(), r.value("b").toInt()) : QColor(), temp);
    }
}
