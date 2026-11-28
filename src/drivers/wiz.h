#pragma once
#include "core/devicemanager.h"
#include <QHostAddress>
#include <QUdpSocket>

class WizDriver;

// WiZ (and Philips Smart Wi-Fi bulbs on WiZ): JSON over UDP 38899.
class WizDevice : public Device {
    Q_OBJECT
public:
    WizDevice(WizDriver *drv, const QString &uid);
    void refresh() override;
    int maxStreamFps() const override { return 10; }
    void streamFrame(const QList<QColor> &colors) override;
protected:
    void sendPower(bool on) override { pilot({{"state", on}}); }
    void sendBrightness(int v) override { pilot({{"dimming", qBound(10, v, 100)}}); }
    void sendColor(const QColor &c) override { pilot({{"r", c.red()}, {"g", c.green()}, {"b", c.blue()}}); }
    void sendColorTemp(int k) override { pilot({{"temp", k}}); }
private:
    void pilot(const QJsonObject &params);
    WizDriver *m_wiz;
};

class WizDriver : public Driver {
    Q_OBJECT
public:
    explicit WizDriver(DeviceManager *mgr);
    QString brand() const override { return "wiz"; }
    QString title() const override { return "WiZ"; }
    QString manualAddHint() const override { return tr("IP address of the WiZ light"); }
    void scan() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    void addByAddress(const QString &address) override;
    void send(const QHostAddress &to, const QString &method, const QJsonObject &params = {});
private:
    void readPending();
    QUdpSocket m_sock;
};
