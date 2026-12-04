#include "govee.h"
#include "goveeble.h"
#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkInterface>

namespace {
const QHostAddress kGroup(QStringLiteral("239.255.255.250"));
constexpr quint16 kScanPort = 4001, kReplyPort = 4002, kCmdPort = 4003;
// development aid: TUXRGB_GOVEE_LAN=0 keeps a test copy off the LAN, where it would take
// replies meant for the running app and make streaming light bars black out with its searches
const bool kNoLan = qEnvironmentVariable("TUXRGB_GOVEE_LAN") == "0";
}

GoveeDevice::GoveeDevice(GoveeDriver *drv, const QString &uid) : Device(drv, uid), m_govee(drv) {
    setCaps(Power | Dim | Color | Temp | Sync | Segments);
    setInSync(true);
}

void GoveeDevice::applyModel(const QString &sku, const QJsonObject &models) {
    const QJsonObject m = models.contains(sku) ? models.value(sku).toObject() : models.value("default").toObject();
    setModel(models.value(sku).toObject().value("name").toString(), sku);
    if (!m.value("razer").toBool(true)) setCaps(Power | Dim | Color | Temp);
    m_keepAlive = m.value("keepAlive").toBool(true);
    QList<Bar> bars;
    for (const QJsonValue &v : m.value("bars").toArray()) {
        const QJsonObject b = v.toObject();
        bars << Bar{b.value("edge").toString("top"), b.value("reversed").toBool(), qMax(1, b.value("count").toInt(10))};
    }
    if (!bars.isEmpty()) setDefaultBars(bars);
}

void GoveeDevice::refresh() {
    if (!address().isEmpty()) m_govee->send(host(), "devStatus", {});
    if (viaBle()) m_link->queryState();   // connects only if needed, and not more than twice a minute
}
void GoveeDevice::sendPower(bool on) {
    if (viaBle()) return m_link->power(on);
    m_govee->send(host(), "turn", {{"value", on ? 1 : 0}});
}
void GoveeDevice::sendBrightness(int v) {
    if (viaBle()) return m_link->brightness(v);
    m_govee->send(host(), "brightness", {{"value", v}});
}
void GoveeDevice::sendColor(const QColor &c) {
    if (viaBle()) return m_link->color(c);
    m_govee->send(host(), "colorwc", {{"color", QJsonObject{{"r", c.red()}, {"g", c.green()}, {"b", c.blue()}}}, {"colorTemInKelvin", 0}});
}
void GoveeDevice::sendColorTemp(int k) {
    if (viaBle()) return m_link->colorTemp(k);
    m_govee->send(host(), "colorwc", {{"color", QJsonObject{{"r", 0}, {"g", 0}, {"b", 0}}}, {"colorTemInKelvin", k}});
}

void GoveeDevice::razer(bool on, int gap) {
    QByteArray b;
    b.append(char(0xBB)).append(char(0x00)).append(char(0x01)).append(char(0xB1)).append(char(on ? 1 : 0));
    const QJsonObject data{{"pt", GoveeDriver::razerPacket(b)}};
    if (gap < 0) m_govee->send(host(), "razer", data);
    else enqueue("razer", [this, data] { m_govee->send(host(), "razer", data); }, gap, false);
}

void GoveeDevice::streamBegin(int brightness) {
    enqueue("power", [this] { sendPower(true); }, 250);
    enqueue("brightness", [this, brightness] { sendBrightness(brightness); }, 300);
    razer(true, 100);
}

void GoveeDevice::streamFrame(const QList<QColor> &colors) {
    const int n = qMin(int(colors.size()), 80);
    QByteArray b;
    b.append(char(0xBB)).append(char(0x00)).append(char(2 + 3 * n)).append(char(0xB0)).append(char(0x00)).append(char(n));
    for (int i = 0; i < n; ++i) b.append(char(colors[i].red())).append(char(colors[i].green())).append(char(colors[i].blue()));
    m_govee->send(host(), "razer", {{"pt", GoveeDriver::razerPacket(b)}});
}

// A light can drop out of DreamView mode, so the switch-on is repeated now and then, except
// for models that blank for a moment whenever they get it while already streaming.
void GoveeDevice::streamKeepAlive() { if (m_keepAlive) razer(true, -1); }

void GoveeDevice::streamEnd(const Snapshot &s) {
    // Brightness goes first, while the light is still in DreamView mode: it is accepted more
    // reliably there, and a light that was off does not flash its static colour.
    if (s.known) enqueue("brightness", [this, b = s.brightness] { sendBrightness(b); }, 400);
    razer(false, 350);
    if (s.known) {
        enqueue("power", [this, on = s.on] { sendPower(on); }, 300, false);
        enqueue("power", [this, on = s.on] { sendPower(on); }, 300, false);
    }
}

void GoveeDevice::restore(const Snapshot &s) {
    // used to repeat a restore: brightness switches the light on, so on/off goes last
    if (!s.known) return;
    enqueue("brightness", [this, b = s.brightness] { sendBrightness(b); }, 700);
    enqueue("power", [this, on = s.on] { sendPower(on); }, 300, false);
}

GoveeDriver::GoveeDriver(DeviceManager *mgr) : Driver(mgr) {
    QFile f(":/data/models.json");
    if (f.open(QIODevice::ReadOnly)) m_models = QJsonDocument::fromJson(f.readAll()).object();
    m_ble = new GoveeBle(this, m_models);
    if (kNoLan) return;
    m_listening = m_rx.bind(QHostAddress::AnyIPv4, kReplyPort, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint);
    if (!m_listening) setStatus(tr("Another program is using UDP port 4002, so Govee replies cannot be heard."));
    connect(&m_rx, &QUdpSocket::readyRead, this, &GoveeDriver::readPending);
    m_tx.bind(QHostAddress::AnyIPv4, 0);
}

QObject *GoveeDriver::bluetooth() const { return m_ble; }

QString GoveeDriver::razerPacket(QByteArray body) {
    char x = 0;
    for (char c : body) x ^= c;
    body.append(x);
    return QString::fromLatin1(body.toBase64());
}

void GoveeDriver::send(const QHostAddress &to, const QString &cmd, const QJsonObject &data) {
    if (to.isNull() || kNoLan) return;
    static const bool trace = qEnvironmentVariableIsSet("TUXRGB_TRACE_GOVEE");
    if (trace) {
        QString what = cmd;
        if (cmd == "razer") {
            const QByteArray pt = QByteArray::fromBase64(data.value("pt").toString().toLatin1());
            if (pt.size() > 6 && uchar(pt[3]) == 0xB0) {
                int peak = 0;
                for (int i = 6; i + 2 < pt.size() - 1; i += 3) peak = qMax(peak, int(qMax(uchar(pt[i]), qMax(uchar(pt[i + 1]), uchar(pt[i + 2])))));
                int sum = 0;
                for (int i = 6; i < pt.size() - 1; ++i) sum += uchar(pt[i]);
                what = QStringLiteral("frame n=%1 peak=%2 sum=%3 %4").arg(uchar(pt[5])).arg(peak).arg(sum)
                           .arg(QString::fromLatin1(pt.mid(6, pt.size() - 7).toHex()));
            } else what = QStringLiteral("razer-mode %1").arg(pt.size() > 4 ? int(pt[4]) : -1);
        } else if (!data.isEmpty()) what += ' ' + QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
        qInfo().noquote() << QDateTime::currentDateTime().toString("hh:mm:ss.zzz") << "govee ->" << to.toString() << what;
    }
    m_tx.writeDatagram(QJsonDocument(QJsonObject{{"msg", QJsonObject{{"cmd", cmd}, {"data", data}}}}).toJson(QJsonDocument::Compact), to, kCmdPort);
}

Device *GoveeDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new GoveeDevice(this, uid);
    d->fromJson(saved);
    if (!saved.contains("inSync")) d->setInSync(true);
    d->applyModel(d->modelCode(), m_models);
    m_ble->prepare(d);
    return d;
}

void GoveeDriver::addByAddress(const QString &address) {
    const QHostAddress a(address);
    if (a.isNull()) { setStatus(tr("“%1” is not an IP address.").arg(address)); return; }
    const QByteArray msg = QJsonDocument(QJsonObject{{"msg", QJsonObject{{"cmd", "scan"}, {"data", QJsonObject{{"account_topic", "reserve"}}}}}}).toJson(QJsonDocument::Compact);
    m_tx.writeDatagram(msg, a, kScanPort);
    setStatus(tr("Asked %1 to answer. If it doesn't show up, check that LAN Control is on for it.").arg(address));
}

void GoveeDriver::scan() {
    // The search reaches every Govee light, and a light in DreamView mode blacks out for a
    // moment when it answers one. Nothing is searched for while a Govee light is streaming,
    // over the network or over Bluetooth (the same lights answer Bluetooth scans too).
    for (Device *d : m_mgr->devices())
        if (d->driver() == this && d->busy()) return;
    m_ble->scan();
    if (kNoLan) return;
    const QByteArray msg = QJsonDocument(QJsonObject{{"msg", QJsonObject{{"cmd", "scan"}, {"data", QJsonObject{{"account_topic", "reserve"}}}}}}).toJson(QJsonDocument::Compact);
    bool sent = false;
    for (const QNetworkInterface &iface : QNetworkInterface::allInterfaces()) {
        const auto fl = iface.flags();
        if (!(fl & QNetworkInterface::IsUp) || !(fl & QNetworkInterface::CanMulticast) || (fl & QNetworkInterface::IsLoopBack)) continue;
        bool v4 = false;
        for (const QNetworkAddressEntry &e : iface.addressEntries()) v4 |= e.ip().protocol() == QAbstractSocket::IPv4Protocol;
        if (!v4) continue;
        m_tx.setMulticastInterface(iface);
        sent |= m_tx.writeDatagram(msg, kGroup, kScanPort) > 0;
    }
    if (!sent) m_tx.writeDatagram(msg, kGroup, kScanPort);
    // lights whose address is already known are also asked directly (multicast may be filtered)
    for (Device *d : m_mgr->devices())
        if (d->driver() == this && !d->address().isEmpty()) m_tx.writeDatagram(msg, QHostAddress(d->address()), kScanPort);
}

void GoveeDriver::readPending() {
    while (m_rx.hasPendingDatagrams()) {
        QByteArray buf(int(m_rx.pendingDatagramSize()), Qt::Uninitialized);
        QHostAddress from;
        m_rx.readDatagram(buf.data(), buf.size(), &from);
        const QJsonObject msg = QJsonDocument::fromJson(buf).object().value("msg").toObject();
        const QString cmd = msg.value("cmd").toString();
        const QJsonObject data = msg.value("data").toObject();
        if (qEnvironmentVariableIsSet("TUXRGB_TRACE_GOVEE"))
            qInfo().noquote() << QDateTime::currentDateTime().toString("hh:mm:ss.zzz") << "govee <-" << from.toString() << cmd
                              << QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
        if (cmd == "scan") {
            const QString id = data.value("device").toString();
            if (id.isEmpty()) continue;
            auto *d = qobject_cast<GoveeDevice *>(findUid(id));
            const bool fresh = !d;
            if (fresh) {
                d = new GoveeDevice(this, id);
                d->applyModel(data.value("sku").toString(), m_models);
            }
            d->setAddress(data.value("ip").toString(QHostAddress(from.toIPv4Address()).toString()));
            if (fresh) d = qobject_cast<GoveeDevice *>(adopt(d));
            if (!d) continue;
            d->lanReply();
            if (fresh) m_ble->lanFound(d);
            const bool wasOnline = d->online();
            d->reportOnline(true);
            if (fresh || !wasOnline) d->refresh();
            m_mgr->noteReply();
        } else if (cmd == "devStatus") {
            const QString ip = QHostAddress(from.toIPv4Address()).toString();
            for (Device *dev : m_mgr->devices()) {
                if (dev->driver() != this || dev->address() != ip) continue;
                static_cast<GoveeDevice *>(dev)->lanReply();
                const QJsonObject c = data.value("color").toObject();
                dev->reportState(data.value("onOff").toInt() != 0, data.value("brightness").toInt(dev->brightness()),
                                 QColor(c.value("r").toInt(), c.value("g").toInt(), c.value("b").toInt()),
                                 data.value("colorTemInKelvin").toInt());
                m_mgr->noteReply();
            }
        }
    }
}
