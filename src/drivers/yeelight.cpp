#include "yeelight.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>

YeelightDevice::YeelightDevice(YeelightDriver *drv, const QString &uid) : Device(drv, uid) {
    setCaps(Power | Dim);
    setKelvinRange(1700, 6500);
    connect(&m_tcp, &QTcpSocket::readyRead, this, &YeelightDevice::onData);
    connect(&m_tcp, &QTcpSocket::connected, this, [this] {
        for (const QByteArray &l : m_waiting) m_tcp.write(l);
        m_waiting.clear();
    });
    connect(&m_tcp, &QTcpSocket::errorOccurred, this, [this] { reportOnline(false); m_waiting.clear(); });
}

void YeelightDevice::applySupport(const QString &support) {
    int caps = Power;
    if (support.contains("set_bright")) caps |= Dim;
    if (support.contains("set_rgb")) caps |= Color;
    if (support.contains("set_ct_abx")) caps |= Temp;
    setCaps(caps);
}

void YeelightDevice::call(const QString &method, const QVariantList &params) {
    const int id = m_nextId++;
    if (method == "get_prop") m_getId = id;
    const QByteArray line = QJsonDocument(QJsonObject{{"id", id}, {"method", method}, {"params", QJsonArray::fromVariantList(params)}}).toJson(QJsonDocument::Compact) + "\r\n";
    if (m_tcp.state() == QAbstractSocket::ConnectedState) { m_tcp.write(line); return; }
    m_waiting << line;
    if (m_tcp.state() == QAbstractSocket::UnconnectedState) m_tcp.connectToHost(address(), 55443);
}

void YeelightDevice::onData() {
    m_buf += m_tcp.readAll();
    int nl;
    while ((nl = int(m_buf.indexOf('\n'))) >= 0) {
        const QJsonObject msg = QJsonDocument::fromJson(m_buf.left(nl)).object();
        m_buf.remove(0, nl + 1);
        reportOnline(true);
        if (msg.value("method").toString() == "props") {
            refresh();   // a change was made elsewhere; read everything back
        } else if (msg.value("id").toInt() == m_getId) {
            const QJsonArray r = msg.value("result").toArray();
            if (r.size() >= 5)
                applyProps({{"power", r[0]}, {"bright", r[1]}, {"rgb", r[2]}, {"ct", r[3]}, {"color_mode", r[4]}});
        }
    }
}

void YeelightDevice::applyProps(const QJsonObject &p) {
    const int rgb = p.value("rgb").toString().toInt();
    const bool ctMode = p.value("color_mode").toString() == "2";
    reportState(p.value("power").toString() == "on", p.value("bright").toString().toInt(),
                ctMode ? QColor() : QColor((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF),
                ctMode ? p.value("ct").toString().toInt() : 0);
}

YeelightDriver::YeelightDriver(DeviceManager *mgr) : Driver(mgr) {
    if (!m_sock.bind(QHostAddress::AnyIPv4, 1983, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) m_sock.bind(QHostAddress::AnyIPv4, 0);
    connect(&m_sock, &QUdpSocket::readyRead, this, &YeelightDriver::readPending);
}

void YeelightDriver::scan() {
    m_sock.writeDatagram("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1982\r\nMAN: \"ssdp:discover\"\r\nST: wifi_bulb\r\n",
                         QHostAddress("239.255.255.250"), 1982);
}

Device *YeelightDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new YeelightDevice(this, uid);
    d->fromJson(saved);   // capabilities come back with the saved light
    return d;
}

void YeelightDriver::readPending() {
    while (m_sock.hasPendingDatagrams()) {
        QByteArray buf(int(m_sock.pendingDatagramSize()), Qt::Uninitialized);
        m_sock.readDatagram(buf.data(), buf.size());
        QHash<QString, QString> h;
        for (const QByteArray &line : buf.split('\n')) {
            const int c = int(line.indexOf(':'));
            if (c > 0) h[QString::fromLatin1(line.left(c)).trimmed().toLower()] = QString::fromUtf8(line.mid(c + 1)).trimmed();
        }
        const QString id = h.value("id");
        const QUrl loc(h.value("location"));
        if (id.isEmpty() || loc.host().isEmpty()) continue;
        auto *d = qobject_cast<YeelightDevice *>(findUid(id));
        if (!d) {
            d = new YeelightDevice(this, id);
            d->setModel(h.value("name").isEmpty() ? "Yeelight " + h.value("model") : h.value("name"), h.value("model"));
        }
        d->setAddress(loc.host());
        d->applySupport(h.value("support"));
        d = qobject_cast<YeelightDevice *>(adopt(d));
        if (d) d->refresh();
    }
}
