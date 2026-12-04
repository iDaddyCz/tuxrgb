#include "goveeble.h"
#include "govee.h"
#include "core/config.h"
#include <QBluetoothDeviceDiscoveryAgent>
#include <QBluetoothLocalDevice>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QLowEnergyController>
#include <QLowEnergyService>
#include <QPointer>
#include <QRegularExpression>
#include <cmath>

namespace {
const QBluetoothUuid kService(QStringLiteral("00010203-0405-0607-0809-0a0b0c0d1910"));
const QBluetoothUuid kWrite(QStringLiteral("00010203-0405-0607-0809-0a0b0c0d2b11"));
const QBluetoothUuid kNotify(QStringLiteral("00010203-0405-0607-0809-0a0b0c0d2b10"));
constexpr int kIdleAfterCommandMs = 30000, kIdleAfterReadMs = 4000, kConnectTimeoutMs = 15000;
// BlueZ forgets a light it has not seen for about 30 s and then cannot connect to it
constexpr qint64 kCachedMs = 25000, kRecentMs = 95000;

QByteArray bytes(std::initializer_list<int> l) {
    QByteArray b;
    for (int x : l) b.append(char(x));
    return b;
}

bool trace() {
    static const bool on = qEnvironmentVariableIsSet("TUXRGB_TRACE_GOVEE");
    return on;
}

// Approximation of a black body's colour (Tanner Helland); lights in white mode want the tint too
QColor kelvinTint(int kelvin) {
    const double t = kelvin / 100.0;
    double r, g, b;
    if (t <= 66) {
        r = 255;
        g = 99.4708025861 * std::log(t) - 161.1195681661;
    } else {
        r = 329.698727446 * std::pow(t - 60, -0.1332047592);
        g = 288.1221695283 * std::pow(t - 60, -0.0755148492);
    }
    b = t >= 66 ? 255 : t <= 19 ? 0 : 138.5177312231 * std::log(t - 10) - 305.0447927307;
    auto c = [](double v) { return qBound(0, int(std::lround(v)), 255); };
    return QColor(c(r), c(g), c(b));
}

// rfkill (airplane mode, a radio switch) leaves the adapter present but unusable
bool rfkillBlocked() {
    const QDir dir("/sys/class/rfkill");
    bool any = false, blocked = true;
    for (const QString &e : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        auto read = [&](const char *f) { QFile file(dir.filePath(e + '/' + f)); return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed() : QByteArray(); };
        if (read("type") != "bluetooth") continue;
        any = true;
        blocked &= read("soft") == "1" || read("hard") == "1";
    }
    return any && blocked;
}
}

// ---------------------------------------------------------------- one light

GoveeBleLink::GoveeBleLink(GoveeBle *ble, const QString &mac, QObject *parent) : QObject(parent), m_ble(ble), m_mac(mac) {
    m_pace.setSingleShot(true);
    connect(&m_pace, &QTimer::timeout, this, &GoveeBleLink::pump);
    // without a packet every few seconds the light drops the connection
    m_keepAlive.setInterval(2000);
    connect(&m_keepAlive, &QTimer::timeout, this, [this] {
        if (m_ready) m_svc->writeCharacteristic(m_write, packet(bytes({0xAA, 0x01})), QLowEnergyService::WriteWithoutResponse);
    });
    m_idle.setSingleShot(true);
    connect(&m_idle, &QTimer::timeout, this, [this] {
        // one last read before letting go: reads right after a command fall into the window in
        // which the shown state is not overwritten, so this is the one that confirms it
        if (!m_finalRead && m_ready) {
            m_finalRead = true;
            queryState();
            return;
        }
        if (!m_ctl) return;
        // from here on new commands wait for the next connection instead of going into this one
        m_ready = false;
        m_keepAlive.stop();
        emit connectedChanged();
        m_ctl->disconnectFromDevice();
    });
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] { fail(QStringLiteral("no connection within %1 s").arg(kConnectTimeoutMs / 1000)); });
    connect(ble, &GoveeBle::seen, this, [this](const QString &mac) { if (m_waitScan && mac == m_mac) connectNow(); });
}

void GoveeBleLink::configure(const QJsonObject &model) {
    const QString c = model.value("color").toString();
    m_family = c == "segments" ? Segments : c == "alt" ? Alt : c == "plain" ? Plain : Unknown;
    m_familyFixed = m_family != Unknown;
    m_scale = model.value("brightness").toInt(100) > 100 ? 255 : 100;
    m_scaleFixed = model.contains("brightness");
    m_segments = qBound(1, model.value("segments").toInt(15), 56);
}

void GoveeBleLink::setInfo(const QBluetoothDeviceInfo &info) { m_info = info; }

QByteArray GoveeBleLink::packet(QByteArray body) {
    body.resize(19, '\0');
    char x = 0;
    for (char c : body) x ^= c;
    return body.append(x);
}

void GoveeBleLink::power(bool on) { send(bytes({0x33, 0x01, on ? 1 : 0})); }

void GoveeBleLink::brightness(int percent) {
    send(bytes({0x33, 0x04, qBound(1, int(std::lround(percent * m_scale / 100.0)), m_scale)}));
}

void GoveeBleLink::color(const QColor &c) {
    m_wantColor = c;
    m_wantKelvin = m_kelvin = 0;
    m_colorTries = 0;
    sendColor();
}

void GoveeBleLink::colorTemp(int kelvin) {
    m_wantColor = QColor();
    m_wantKelvin = m_kelvin = kelvin;
    m_kelvinTint = QColor();
    m_colorTries = 0;
    sendColor();
}

void GoveeBleLink::sendColor() {
    const QColor c = m_wantKelvin > 0 ? kelvinTint(m_wantKelvin) : m_wantColor;
    const QByteArray rgb = bytes({c.red(), c.green(), c.blue()});
    QByteArray b = bytes({0x33, 0x05});
    if (m_family == Segments) {
        // white: ff ff ff, kelvin (big endian), tint; then one bit per segment, first segment lowest
        b += bytes({0x15, 0x01});
        if (m_wantKelvin > 0) b += bytes({0xFF, 0xFF, 0xFF, (m_wantKelvin >> 8) & 0xFF, m_wantKelvin & 0xFF}) + rgb;
        else b += rgb + QByteArray(5, '\0');
        for (int left = m_segments; left > 0; left -= 8) b.append(char((1 << qMin(left, 8)) - 1));
    } else {
        b.append(char(m_family == Alt ? 0x0D : 0x02));
        if (m_wantKelvin > 0) b += bytes({0xFF, 0xFF, 0xFF, 0x01});
        b += rgb;
    }
    send(b);
}

void GoveeBleLink::queryState() {
    if (m_reading && m_readStarted.isValid() && m_readStarted.elapsed() < 3000) return;
    // reading alone is not worth connecting more than twice a minute: it blocks the phone app
    if (!m_ctl && m_readAt.isValid() && m_readAt.elapsed() < 30000) return;
    if (!m_ctl) m_readAt.restart();
    m_reading = true;
    m_readStarted.restart();
    send(bytes({0xAA, 0x01}), false);
    send(bytes({0xAA, 0x04}), false);
    send(bytes({0xAA, 0x05}), false);
}

void GoveeBleLink::send(const QByteArray &body, bool command) {
    m_out << packet(body);
    if (command) m_attempts = 0;
    if (m_ready) {
        if (!m_pace.isActive()) pump();
    } else if (!m_ctl && !m_waitScan) {
        connectNow();
    }
}

void GoveeBleLink::connectNow() {
    if (m_ctl) return;
    if (!m_ble->usable() || !m_ble->mayConnect(m_mac)) {
        m_out.clear();
        m_reading = false;
        return;
    }
    if (!m_info.isValid() || m_ble->seenAgo(m_mac) > kCachedMs) {
        // wait for a short scan to put the light back into BlueZ's list
        if (!m_waitScan) {
            m_waitScan = true;
            m_timeout.start(kConnectTimeoutMs);
            m_ble->scan(true);
        }
        return;
    }
    m_waitScan = false;
    m_timeout.stop();
    // many adapters abort a connection that is set up while they scan
    m_ble->pauseScan();
    ++m_attempts;
    if (trace()) qInfo().noquote() << QDateTime::currentDateTime().toString("hh:mm:ss.zzz") << "govee ble connect" << m_mac << "attempt" << m_attempts;
    m_ctl = QLowEnergyController::createCentral(m_info, this);
    connect(m_ctl, &QLowEnergyController::connected, m_ctl, &QLowEnergyController::discoverServices);
    connect(m_ctl, &QLowEnergyController::discoveryFinished, this, &GoveeBleLink::servicesFound);
    connect(m_ctl, &QLowEnergyController::disconnected, this, [this] {
        if (trace()) qInfo().noquote() << QDateTime::currentDateTime().toString("hh:mm:ss.zzz") << "govee ble disconnected" << m_mac;
        if (!m_ready && !m_write.isValid() && !m_out.isEmpty()) return fail(QStringLiteral("disconnected while connecting"));
        drop();
        // commands that came while it was letting go (or when the light dropped the connection)
        // go out on a new one; right after a disconnect the light needs a moment
        if (!m_out.isEmpty()) QTimer::singleShot(1500, this, [this] { if (!m_out.isEmpty() && !m_ctl && !m_waitScan) connectNow(); });
    });
    connect(m_ctl, &QLowEnergyController::errorOccurred, this,
            [this](QLowEnergyController::Error e) { fail(QStringLiteral("%1 (%2)").arg(m_ctl->errorString()).arg(int(e))); });
    m_timeout.start(kConnectTimeoutMs);
    m_ctl->connectToDevice();
}

void GoveeBleLink::servicesFound() {
    m_svc = m_ctl->createServiceObject(kService, this);
    if (!m_svc) return fail(QStringLiteral("not a Govee light (control service missing)"));
    connect(m_svc, &QLowEnergyService::stateChanged, this, [this](QLowEnergyService::ServiceState s) {
        if (s == QLowEnergyService::RemoteServiceDiscovered) serviceReady();
    });
    connect(m_svc, &QLowEnergyService::characteristicChanged, this,
            [this](const QLowEnergyCharacteristic &, const QByteArray &v) { received(v); });
    connect(m_svc, &QLowEnergyService::descriptorWritten, this, [this] { pump(); });
    m_svc->discoverDetails();
}

void GoveeBleLink::serviceReady() {
    m_write = m_svc->characteristic(kWrite);
    if (!m_write.isValid()) return fail(QStringLiteral("control characteristic missing"));
    const QLowEnergyDescriptor cccd = m_svc->characteristic(kNotify).clientCharacteristicConfiguration();
    m_ready = m_finalRead = true;   // a final read is only worth it after a command
    m_attempts = 0;
    m_timeout.stop();
    m_failedAt.invalidate();
    m_keepAlive.start();
    emit connectedChanged();
    // replies come as notifications: switch them on before the first query goes out
    if (cccd.isValid()) {
        m_svc->writeDescriptor(cccd, QLowEnergyCharacteristic::CCCDEnableNotification);
        m_pace.start(500);   // in case the confirmation never comes
    } else {
        pump();
    }
}

void GoveeBleLink::pump() {
    if (!m_ready || m_out.isEmpty()) return;
    const QByteArray p = m_out.takeFirst();
    const bool noResponse = m_write.properties() & QLowEnergyCharacteristic::WriteNoResponse;
    m_svc->writeCharacteristic(m_write, p, noResponse ? QLowEnergyService::WriteWithoutResponse : QLowEnergyService::WriteWithResponse);
    if (trace()) qInfo().noquote() << QDateTime::currentDateTime().toString("hh:mm:ss.zzz") << "govee ble ->" << m_mac << p.toHex();
    // after a command the light stays connected for a while, so a slider drag does not reconnect
    // every time; reads (also the ones after each poll) only keep it a few seconds longer, so
    // the phone app gets its turn
    const bool command = uchar(p[0]) == 0x33;
    if (command) m_finalRead = false;
    const int idle = command ? kIdleAfterCommandMs : kIdleAfterReadMs;
    if (!m_idle.isActive() || m_idle.remainingTime() < idle) m_idle.start(idle);
    m_pace.stop();
    if (!m_out.isEmpty()) m_pace.start(60);
}

void GoveeBleLink::received(const QByteArray &v) {
    if (trace()) qInfo().noquote() << QDateTime::currentDateTime().toString("hh:mm:ss.zzz") << "govee ble <-" << m_mac << v.toHex();
    if (v.size() < 10) return;
    auto at = [&v](int i) { return int(uchar(v[i])); };
    if (at(0) == 0x33 && at(1) == 0x05) {
        // a colour command answers 0 when done and 1 when the light doesn't take that form
        if (at(2) == 1 && !m_familyFixed && m_colorTries < 2 && (m_wantColor.isValid() || m_wantKelvin > 0)) {
            m_family = m_family == Segments ? Plain : m_family == Alt ? Segments : Alt;
            ++m_colorTries;
            sendColor();
        }
        return;
    }
    if (at(0) != 0xAA) return;
    switch (at(1)) {
    case 0x01: m_read.on = at(2) != 0; break;
    case 0x04:
        if (at(2) > 100 && m_scale == 100 && !m_scaleFixed) m_scale = 255;   // an older light on a 0-255 scale
        m_read.brightness = int(std::lround(at(2) * 100.0 / m_scale));
        break;
    case 0x05:
        if (!m_reading) break;
        if (at(2) == 0x15) {
            if (!m_familyFixed) m_family = Segments;
            m_out.prepend(packet(bytes({0xAA, 0xA5, 0x01})));   // colours of the first segments
            if (!m_pace.isActive()) pump();
        } else if (at(2) == 0x02 || at(2) == 0x0D) {
            if (!m_familyFixed) m_family = at(2) == 0x02 ? Plain : Alt;
            QColor c(at(3), at(4), at(5));
            if (c == Qt::white && at(6) == 0x01) c = QColor(at(7), at(8), at(9));   // white, with its tint
            finishRead(c);
        } else {
            finishRead(QColor());   // a scene, music or DreamView mode: no single colour
        }
        break;
    case 0xA5:
        // per segment: brightness, r, g, b; the first one stands for the light
        if (m_reading && at(2) == 0x01) finishRead(QColor(at(4), at(5), at(6)));
        break;
    }
}

void GoveeBleLink::finishRead(const QColor &c) {
    m_reading = false;
    int kelvin = 0;
    if (m_kelvin > 0 && c.isValid()) {
        if (!m_kelvinTint.isValid()) m_kelvinTint = c;
        if (c == m_kelvinTint) kelvin = m_kelvin;
        else m_kelvin = 0;   // changed elsewhere (the phone app)
    }
    emit stateRead(m_read.on, m_read.brightness, c, kelvin);
}

void GoveeBleLink::drop() {
    const bool was = m_ready;
    m_ready = m_waitScan = m_reading = m_finalRead = false;
    m_keepAlive.stop();
    m_idle.stop();
    m_pace.stop();
    m_timeout.stop();
    if (m_svc) { m_svc->disconnect(this); m_svc->deleteLater(); m_svc = nullptr; }
    if (m_ctl) { m_ctl->disconnect(this); m_ctl->deleteLater(); m_ctl = nullptr; }
    m_write = {};
    if (was) emit connectedChanged();
}

void GoveeBleLink::fail(const QString &why) {
    qInfo().noquote() << "Govee Bluetooth:" << m_mac << why;
    const bool again = !m_out.isEmpty() && m_attempts < 3;
    drop();
    if (!again) {
        m_out.clear();
        m_attempts = 0;
        m_failedAt.restart();   // counts as out of reach for a little while
        return;
    }
    // BlueZ often aborts the first attempt ("le-connection-abort-by-local"); a second one a
    // moment later usually works
    QTimer::singleShot(1500, this, [this] { if (!m_out.isEmpty() && !m_ctl && !m_waitScan) connectNow(); });
}

// ---------------------------------------------------------------- devices, Bluetooth side

QString GoveeDevice::bleMac() const {
    const QStringList b = uid().toUpper().split(':');
    return b.size() >= 6 ? b.mid(b.size() - 6).join(':') : QString();
}

void GoveeDevice::setLink(GoveeBleLink *link) {
    m_link = link;
    connect(link, &GoveeBleLink::stateRead, this, [this](bool on, int brightness, const QColor &c, int kelvin) {
        if (viaBle()) reportState(on, brightness, c, kelvin);   // while the LAN answers, its status counts
    });
    connect(link, &GoveeBleLink::connectedChanged, this, &Device::changed);
}

bool GoveeDevice::lanAlive() const { return !address().isEmpty() && m_lanMissed <= 3; }

bool GoveeDevice::bleAlive() const {
    if (!m_link || !m_govee->ble()->usable()) return false;
    return m_link->connected() || (m_govee->ble()->seenRecently(bleMac()) && !m_link->unreachable());
}

bool GoveeDevice::viaBle() const {
    if (!m_link || !m_govee->ble()->usable()) return false;
    if (bluetoothOnly()) return true;
    // screen sync and its restore stay on the LAN: Bluetooth is far too slow for a stream
    return !busy() && !lanAlive() && bleAlive();
}

void GoveeDevice::poll() {
    if (busy()) return Device::poll();
    if (!address().isEmpty() && m_lanMissed < 1000) ++m_lanMissed;
    reportOnline(lanAlive() || bleAlive());
    // the LAN is asked on every poll, also while it is not answering, to notice it coming back
    if (!address().isEmpty()) m_govee->send(host(), "devStatus", {});
    // a light reached over Bluetooth is read now and then (the phone app may have changed it),
    // not on every poll: each read holds the light's only connection for a few seconds
    if (viaBle() && bleAlive() && !m_link->active() && (statusAge() < 0 || statusAge() > 120000)) m_link->queryState();
    updateBleNote();
}

void GoveeDevice::updateBleNote() {
    if (const QString t = transport(); t != m_transport) {   // the LAN went quiet or came back
        m_transport = t;
        emit changed();
    }
    QString n;
    if (bluetoothOnly()) {
        bool lanAny = false;
        for (Device *d : m_govee->manager()->devices())
            if (d->driver() == m_govee && static_cast<GoveeDevice *>(d)->lanAlive()) lanAny = true;
        n = lanAny ? tr("LAN Control is off for this light — turn it on in the Govee Home app. Until then TuxRGB reaches it over Bluetooth, which works for colours but not for screen sync.")
                   : tr("Seen only over Bluetooth. If LAN Control is on for it in the Govee Home app, a firewall may be blocking the replies on UDP port 4002 (Settings → General shows the rule to add).");
    } else if (viaBle()) {
        n = tr("Not answering on the network, so TuxRGB uses Bluetooth for now. Screen sync needs the network.");
    }
    if (n == m_bleNote) return;
    if (note().isEmpty() || note() == m_bleNote) setNote(n);   // leave a note from elsewhere alone
    m_bleNote = n;
}

// ---------------------------------------------------------------- adapter and scanning

GoveeBle::GoveeBle(GoveeDriver *drv, const QJsonObject &models) : QObject(drv), m_drv(drv), m_models(models) {
    for (const QString &a : qEnvironmentVariable("TUXRGB_BLE_CONNECT").split(',', Qt::SkipEmptyParts)) m_only << a.trimmed().toUpper();
    m_local = new QBluetoothLocalDevice(this);
    connect(m_local, &QBluetoothLocalDevice::hostModeStateChanged, this, &GoveeBle::updateAdapter);
    m_agent = new QBluetoothDeviceDiscoveryAgent(this);
    m_agent->setLowEnergyDiscoveryTimeout(6000);
    connect(m_agent, &QBluetoothDeviceDiscoveryAgent::deviceDiscovered, this, &GoveeBle::found);
    connect(m_agent, &QBluetoothDeviceDiscoveryAgent::deviceUpdated, this,
            [this](const QBluetoothDeviceInfo &info, QBluetoothDeviceInfo::Fields) { found(info); });
    connect(m_agent, &QBluetoothDeviceDiscoveryAgent::errorOccurred, this, [this] {
        m_error = m_agent->errorString();
        updateAdapter();
        emit changed();
    });
    connect(m_agent, &QBluetoothDeviceDiscoveryAgent::finished, this, &GoveeBle::changed);
    updateAdapter();
}

bool GoveeBle::enabled() const { return m_drv->config()->section("govee").value("bluetooth").toBool(true); }

void GoveeBle::setEnabled(bool v) {
    if (v == enabled()) return;
    QJsonObject s = m_drv->config()->section("govee");
    s["bluetooth"] = v;
    m_drv->config()->setSection("govee", s);
    if (!v && m_agent->isActive()) m_agent->stop();
    updateAdapter();
    emit changed();
    if (v) scan(true);
}

void GoveeBle::updateAdapter() {
    QString a;
    if (!enabled()) a = "disabled";
    else if (rfkillBlocked()) a = "blocked";
    else if (QBluetoothLocalDevice::allDevices().isEmpty()) a = "none";
    else {
        if (!m_local->isValid()) {   // an adapter that showed up after the start
            delete m_local;
            m_local = new QBluetoothLocalDevice(this);
            connect(m_local, &QBluetoothLocalDevice::hostModeStateChanged, this, &GoveeBle::updateAdapter);
        }
        a = !m_local->isValid() ? "none" : m_local->hostMode() == QBluetoothLocalDevice::HostPoweredOff ? "off" : "on";
    }
    if (a == m_adapter) return;
    m_adapter = a;
    emit changed();
}

QString GoveeBle::status() const {
    if (m_adapter == "disabled") return tr("Off. Govee lights are reached over the network only.");
    if (m_adapter == "none") return tr("No Bluetooth adapter found.");
    if (m_adapter == "blocked") return tr("Bluetooth is blocked (airplane mode or a radio switch).");
    if (m_adapter == "off") return tr("The Bluetooth adapter is switched off.");
    int inRange = 0;
    for (auto it = m_seen.begin(); it != m_seen.end(); ++it) inRange += it->at.elapsed() < kRecentMs;
    QString s = inRange == 0 ? tr("On. No Govee light in range yet.")
              : inRange == 1 ? tr("On. 1 Govee light in range.") : tr("On. %1 Govee lights in range.").arg(inRange);
    if (!m_error.isEmpty()) s += ' ' + tr("Last search failed: %1").arg(m_error);
    return s;
}

QString GoveeBle::help() const {
    if (m_adapter == "none") return tr("Plug in a Bluetooth adapter, and check that the Bluetooth service runs: systemctl status bluetooth");
    if (m_adapter == "blocked") return tr("Turn off airplane mode, or unblock Bluetooth with: rfkill unblock bluetooth");
    if (m_adapter == "off") return tr("Switch Bluetooth on in the system settings, or with: bluetoothctl power on");
    return {};
}

void GoveeBle::scan(bool force) {
    updateAdapter();
    if (!usable() || m_agent->isActive()) return;
    // the manager asks every 30 s (and a few times at start); a short scan each time is enough
    if (!force && m_lastScan.isValid() && m_lastScan.elapsed() < 20000) return;
    m_lastScan.restart();
    m_error.clear();
    m_agent->start(QBluetoothDeviceDiscoveryAgent::LowEnergyMethod);
}

void GoveeBle::pauseScan() {
    if (m_agent->isActive()) m_agent->stop();
}

qint64 GoveeBle::seenAgo(const QString &mac) const {
    const auto it = m_seen.constFind(mac);
    return it == m_seen.cend() ? std::numeric_limits<qint64>::max() : it->at.elapsed();
}

bool GoveeBle::seenRecently(const QString &mac) const { return seenAgo(mac) < kRecentMs; }

void GoveeBle::found(const QBluetoothDeviceInfo &info) {
    // "ihoment_H6099_5B30", "Govee_H6048_580A", "GBK_H6056_2E7E": model and the last address digits
    static const QRegularExpression name("^(?:ihoment|Govee|GBK|Minger)_(H[0-9A-Z]{4})_[0-9A-F]{4}$", QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = name.match(info.name());
    if (!m.hasMatch()) return;
    const QString sku = m.captured(1).toUpper();
    // thermometers (H5xxx) and appliances (H71xx) carry the same kind of name
    if (!sku.startsWith("H6") && !sku.startsWith("H70") && !sku.startsWith("H80") && !m_models.contains(sku)) return;
    const QString mac = info.address().toString().toUpper();
    const bool fresh = !m_seen.contains(mac);
    Seen &s = m_seen[mac];
    s.info = info;
    s.sku = sku;
    s.at.restart();

    GoveeDevice *d = deviceFor(mac);
    if (!d) {
        // a light the person told TuxRGB to forget stays forgotten, under its LAN id too
        for (const QJsonValue &v : m_drv->config()->value("forgotten").toArray())
            if (v.toString().startsWith("govee/") && v.toString().toUpper().endsWith(mac)) return;
        d = new GoveeDevice(m_drv, mac);
        d->applyModel(sku, m_models);
        prepare(d);
        d = qobject_cast<GoveeDevice *>(m_drv->manager()->adopt(d));
        if (!d) return;
    }
    GoveeBleLink *l = linkFor(d);
    l->setInfo(info);
    if (fresh) emit changed();
    emit seen(mac);
    if (d->bluetoothOnly() && d->statusAge() < 0 && !l->active()) l->queryState();
}

GoveeDevice *GoveeBle::deviceFor(const QString &mac) const {
    GoveeDevice *bleOnly = nullptr;
    for (Device *dev : m_drv->manager()->devices()) {
        auto *d = qobject_cast<GoveeDevice *>(dev);
        if (!d || d->bleMac() != mac) continue;
        if (!d->bluetoothOnly()) return d;   // the LAN light wins
        bleOnly = d;
    }
    return bleOnly;
}

GoveeBleLink *GoveeBle::linkFor(GoveeDevice *d) {
    if (d->link()) return d->link();
    auto *l = new GoveeBleLink(this, d->bleMac(), d);
    l->configure(m_models.value(d->modelCode()).toObject().value("ble").toObject());
    d->setLink(l);
    return l;
}

void GoveeBle::prepare(GoveeDevice *d) {
    if (d->bluetoothOnly()) {
        const QJsonObject ble = m_models.value(d->modelCode()).toObject().value("ble").toObject();
        // no Sync: a 30 fps stream needs the LAN
        d->setCaps(Device::Power | Device::Dim | Device::Color | (ble.value("kelvin").toBool(true) ? Device::Temp : 0));
        d->setInSync(false);
    }
    // a light saved both ways (it got LAN Control since) is merged once everything is loaded
    QTimer::singleShot(0, this, [this, p = QPointer<GoveeDevice>(d)] { if (p && !p->bluetoothOnly()) lanFound(p); });
}

void GoveeBle::lanFound(GoveeDevice *lan) {
    const QString mac = lan->bleMac();
    for (Device *dev : m_drv->manager()->devices()) {
        auto *d = qobject_cast<GoveeDevice *>(dev);
        if (!d || d == lan || !d->bluetoothOnly() || d->bleMac() != mac) continue;
        const QString name = d->toJson().value("name").toString();   // a name given while it was Bluetooth-only
        if (!name.isEmpty() && lan->toJson().value("name").toString().isEmpty()) lan->setName(name);
        m_drv->manager()->remove(d);
        break;
    }
    if (m_seen.contains(mac)) linkFor(lan)->setInfo(m_seen.value(mac).info);
}
