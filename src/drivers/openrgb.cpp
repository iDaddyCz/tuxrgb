#include "openrgb.h"
#include "core/config.h"
#include <QtEndian>

namespace {
enum : quint32 { ReqCount = 0, ReqController = 1, ReqProtocol = 40, SetClientName = 50, ListUpdated = 100,
                 UpdateLeds = 1050, UpdateMode = 1101, SetCustomMode = 1100 };
constexpr quint32 kOurProtocol = 3;

struct Reader {
    const QByteArray &d;
    int o = 0;
    bool ok = true;
    template <typename T> T get() {
        if (o + int(sizeof(T)) > d.size()) { ok = false; return T{}; }
        T v = qFromLittleEndian<T>(d.constData() + o);
        o += sizeof(T);
        return v;
    }
    QString str() {
        const int n = get<quint16>();
        if (o + n > d.size()) { ok = false; return {}; }
        const QString s = QString::fromUtf8(d.constData() + o, qMax(0, n - 1));
        o += n;
        return s;
    }
    void skip(int n) { o += n; if (o > d.size()) ok = false; }
};

QByteArray u32(quint32 v) { QByteArray b(4, 0); qToLittleEndian(v, b.data()); return b; }
QByteArray u16(quint16 v) { QByteArray b(2, 0); qToLittleEndian(v, b.data()); return b; }
}

OpenRgbDevice::OpenRgbDevice(OpenRgbDriver *drv, const QString &uid) : Device(drv, uid), m_rgb(drv) {
    setCaps(Power | Dim | Color | Sync | Segments);
    setKind("pc");
    setNote(tr("Other programs that use OpenRGB can overwrite these colours, and TuxRGB can overwrite theirs."));
}

void OpenRgbDevice::apply(int idx, const QString &name, int mode, int direct, const QByteArray &modeRaw,
                          const QList<QPair<QString, int>> &zones, const QList<QColor> &colors) {
    index = idx;
    activeMode = mode;
    directMode = direct;
    activeModeRaw = modeRaw;
    ledColors = colors;
    setModel(name, "OpenRGB");
    QList<Bar> bars;
    for (const auto &z : zones)
        if (z.second > 0) bars << Bar{"all", false, z.second};
    setDefaultBars(bars);
    setLedCount(int(colors.size()));
    QColor brightest = Qt::black;
    for (const QColor &c : colors) if (c.value() > brightest.value()) brightest = c;
    reportState(brightest.value() > 0, brightness(), brightest.value() > 0 ? brightest : QColor(), 0);
}

void OpenRgbDevice::refresh() { if (index >= 0) m_rgb->requestController(index); }

void OpenRgbDevice::sendLeds(const QList<QColor> &colors) {
    if (index < 0) return;
    QByteArray body = u16(quint16(colors.size()));
    for (const QColor &c : colors) body += char(c.red()), body += char(c.green()), body += char(c.blue()), body += char(0);
    m_rgb->send(index, UpdateLeds, u32(quint32(body.size() + 4)) + body);
}

void OpenRgbDevice::paint() {
    if (index < 0) return;
    if (directMode >= 0 && activeMode != directMode) { m_rgb->send(index, SetCustomMode); activeMode = directMode; }
    const QColor c = on() ? color() : QColor(Qt::black);
    const QColor scaled(c.red() * brightness() / 100, c.green() * brightness() / 100, c.blue() * brightness() / 100);
    sendLeds(QList<QColor>(qMax(1, int(ledColors.size())), scaled));
}

void OpenRgbDevice::sendPower(bool) { paint(); }

void OpenRgbDevice::streamBegin(int brightness) {
    m_streamBrightness = brightness;
    m_savedColors = ledColors;
    m_savedMode = activeMode;
    m_savedModeRaw = activeModeRaw;
    if (index >= 0) m_rgb->send(index, SetCustomMode);
}

void OpenRgbDevice::streamFrame(const QList<QColor> &colors) {
    QList<QColor> out;
    const int n = qMax(1, int(ledColors.size()));
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        const QColor c = colors.value(i, colors.isEmpty() ? QColor(Qt::black) : colors.last());
        out << QColor(c.red() * m_streamBrightness / 100, c.green() * m_streamBrightness / 100, c.blue() * m_streamBrightness / 100);
    }
    sendLeds(out);
}

void OpenRgbDevice::streamEnd(const Snapshot &) {
    if (index < 0) return;
    if (m_savedMode == directMode || m_savedModeRaw.isEmpty()) sendLeds(m_savedColors);
    else m_rgb->send(index, UpdateMode, u32(quint32(8 + m_savedModeRaw.size())) + u32(quint32(m_savedMode)) + m_savedModeRaw);
    QTimer::singleShot(300, this, &OpenRgbDevice::refresh);
}

OpenRgbDriver::OpenRgbDriver(DeviceManager *mgr) : Driver(mgr) {
    connect(&m_sock, &QTcpSocket::readyRead, this, &OpenRgbDriver::onData);
    connect(&m_sock, &QTcpSocket::connected, this, [this] {
        m_buf.clear();
        send(0, ReqProtocol, u32(kOurProtocol));
        send(0, SetClientName, QByteArray("TuxRGB") + char(0));
        send(0, ReqCount);
        setStatus(tr("Connected to the OpenRGB server at %1.").arg(server()));
    });
    connect(&m_sock, &QTcpSocket::errorOccurred, this, [this] {
        setStatus(tr("No OpenRGB server at %1. Start OpenRGB with its SDK server on to control PC lighting.").arg(server()));
        for (Device *d : m_mgr->devices()) if (d->driver() == this) d->reportOnline(false);
    });
}

void OpenRgbDriver::start() {
    const QJsonObject s = config()->section("openrgb");
    m_host = s.value("host").toString("127.0.0.1");
    m_port = s.value("port").toInt(6742);
    emit settingsChanged();
    m_sock.connectToHost(m_host, quint16(m_port));
}

void OpenRgbDriver::setServer(const QString &hostPort) {
    m_host = hostPort.section(':', 0, 0).trimmed();
    if (m_host.isEmpty()) m_host = "127.0.0.1";
    m_port = hostPort.contains(':') ? hostPort.section(':', 1).toInt() : 6742;
    config()->setSection("openrgb", {{"host", m_host}, {"port", m_port}});
    emit settingsChanged();
    m_sock.abort();
    m_sock.connectToHost(m_host, quint16(m_port));
}

void OpenRgbDriver::poll() {
    if (m_sock.state() == QAbstractSocket::UnconnectedState) m_sock.connectToHost(m_host, quint16(m_port));
}

Device *OpenRgbDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new OpenRgbDevice(this, uid);
    d->fromJson(saved);
    return d;
}

void OpenRgbDriver::send(int dev, quint32 id, const QByteArray &data) {
    if (m_sock.state() != QAbstractSocket::ConnectedState) return;
    m_sock.write(QByteArray("ORGB") + u32(quint32(dev)) + u32(id) + u32(quint32(data.size())) + data);
}

void OpenRgbDriver::requestController(int index) { send(index, ReqController, u32(m_protocol)); }

void OpenRgbDriver::onData() {
    m_buf += m_sock.readAll();
    while (m_buf.size() >= 16) {
        if (!m_buf.startsWith("ORGB")) { m_buf.clear(); return; }
        const quint32 len = qFromLittleEndian<quint32>(m_buf.constData() + 12);
        if (quint32(m_buf.size()) < 16 + len) return;
        const int dev = int(qFromLittleEndian<quint32>(m_buf.constData() + 4));
        const quint32 id = qFromLittleEndian<quint32>(m_buf.constData() + 8);
        const QByteArray data = m_buf.mid(16, int(len));
        m_buf.remove(0, int(16 + len));
        handle(dev, id, data);
    }
}

void OpenRgbDriver::handle(int dev, quint32 id, const QByteArray &data) {
    if (id == ReqProtocol && data.size() >= 4) {
        m_protocol = qMin(kOurProtocol, qFromLittleEndian<quint32>(data.constData()));
    } else if (id == ReqCount && data.size() >= 4) {
        const int n = int(qFromLittleEndian<quint32>(data.constData()));
        for (int i = 0; i < n; ++i) requestController(i);
    } else if (id == ListUpdated) {
        send(0, ReqCount);
    } else if (id == ReqController) {
        parseController(dev, data);
    }
}

// Controller description, SDK protocol version 1-3.
void OpenRgbDriver::parseController(int index, const QByteArray &d) {
    Reader r{d};
    r.get<quint32>();   // data size
    r.get<qint32>();    // device type
    const QString name = r.str();
    if (m_protocol >= 1) r.str();   // vendor
    r.str(); r.str();               // description, version
    const QString serial = r.str(), location = r.str();
    const int numModes = r.get<quint16>();
    const int active = r.get<qint32>();
    int direct = -1;
    QByteArray activeRaw;
    for (int m = 0; m < numModes && r.ok; ++m) {
        const int start = r.o;
        const QString modeName = r.str();
        r.skip(4 + 4 + 4 + 4);                   // value, flags, speed min/max
        if (m_protocol >= 3) r.skip(8);          // brightness min/max
        r.skip(4 + 4 + 4);                       // colors min/max, speed
        if (m_protocol >= 3) r.skip(4);          // brightness
        r.skip(4 + 4);                           // direction, color mode
        const int nc = r.get<quint16>();
        r.skip(4 * nc);
        if (direct < 0 && (modeName.compare("Direct", Qt::CaseInsensitive) == 0 || modeName.compare("Custom", Qt::CaseInsensitive) == 0)) direct = m;
        if (m == active) activeRaw = d.mid(start, r.o - start);
    }
    QList<QPair<QString, int>> zones;
    const int numZones = r.get<quint16>();
    for (int z = 0; z < numZones && r.ok; ++z) {
        const QString zname = r.str();
        r.skip(4 + 4 + 4);                       // type, leds min, max
        const int count = int(r.get<quint32>());
        const int matrix = r.get<quint16>();
        if (matrix > 0) r.skip(matrix);
        zones << qMakePair(zname, count);
    }
    const int numLeds = r.get<quint16>();
    for (int l = 0; l < numLeds && r.ok; ++l) { r.str(); r.skip(4); }
    const int numColors = r.get<quint16>();
    QList<QColor> colors;
    for (int c = 0; c < numColors && r.ok; ++c) {
        const quint32 v = r.get<quint32>();
        colors << QColor(v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF);
    }
    if (!r.ok || colors.isEmpty()) return;   // nothing to light (for example empty ARGB headers)
    const QString uid = (serial.isEmpty() ? name + "@" + location : name + "#" + serial).simplified();
    auto *dev = qobject_cast<OpenRgbDevice *>(findUid(uid));
    if (!dev) {
        dev = new OpenRgbDevice(this, uid);
        dev->setAddress(server());
        dev = qobject_cast<OpenRgbDevice *>(adopt(dev));
        if (!dev) return;
    }
    dev->apply(index, name, active, direct, activeRaw, zones, colors);
}
