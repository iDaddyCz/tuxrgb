#pragma once
#include "core/devicemanager.h"
#include <QHostAddress>
#include <QUdpSocket>

class GoveeDriver;

class GoveeDevice : public Device {
    Q_OBJECT
public:
    GoveeDevice(GoveeDriver *drv, const QString &uid);
    QHostAddress host() const { return QHostAddress(address()); }
    void applyModel(const QString &sku, const QJsonObject &models);
    void refresh() override;
    int maxStreamFps() const override { return 30; }
    // DreamView mode expects a steady stream: with frames only every 0.5 s the bars dipped dark
    int streamRepeatMs() const override { return 0; }
    void streamBegin(int brightness) override;
    void streamFrame(const QList<QColor> &colors) override;
    void streamKeepAlive() override;
    void streamEnd(const Snapshot &s) override;
    void restore(const Snapshot &s) override;
protected:
    void sendPower(bool on) override;
    void sendBrightness(int v) override;
    void sendColor(const QColor &c) override;
    void sendColorTemp(int k) override;
    // a brightness command also switches the light on, so later commands need a longer gap
    int commandGap(const QString &key) const override { return key == "brightness" ? 500 : key == "power" ? 250 : 150; }
private:
    void razer(bool on, int gap);
    GoveeDriver *m_govee;
    bool m_keepAlive = true;   // re-send the DreamView switch-on now and then while streaming
};

// Govee LAN API: discovery (multicast 239.255.255.250:4001), commands (UDP 4003),
// replies (UDP 4002, from a random port, so a firewall must allow 4002 in).
class GoveeDriver : public Driver {
    Q_OBJECT
public:
    explicit GoveeDriver(DeviceManager *mgr);
    QString brand() const override { return "govee"; }
    QString title() const override { return "Govee"; }
    QString manualAddHint() const override { return tr("IP address, for example 192.168.1.50"); }
    void scan() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    void addByAddress(const QString &address) override;
    void send(const QHostAddress &to, const QString &cmd, const QJsonObject &data);
    static QString razerPacket(QByteArray body);
    bool listening() const { return m_listening; }
private:
    void readPending();
    QJsonObject m_models;
    QUdpSocket m_rx, m_tx;
    bool m_listening = false;
};
