#pragma once
#include "core/devicemanager.h"
#include <QTcpSocket>
#include <QUdpSocket>

class YeelightDriver;

// Yeelight (LAN Control switched on in the Yeelight app): JSON lines over TCP 55443.
// Bulbs allow about one command per second, so they don't take part in screen sync.
class YeelightDevice : public Device {
    Q_OBJECT
public:
    YeelightDevice(YeelightDriver *drv, const QString &uid);
    void refresh() override { call("get_prop", {"power", "bright", "rgb", "ct", "color_mode"}); }
    void applySupport(const QString &support);
protected:
    void sendPower(bool on) override { call("set_power", {on ? "on" : "off", "smooth", 300}); }
    void sendBrightness(int v) override { call("set_bright", {qBound(1, v, 100), "smooth", 300}); }
    void sendColor(const QColor &c) override { call("set_rgb", {int((c.red() << 16) | (c.green() << 8) | c.blue()), "smooth", 300}); }
    void sendColorTemp(int k) override { call("set_ct_abx", {qBound(1700, k, 6500), "smooth", 300}); }
    int commandGap(const QString &) const override { return 400; }
private:
    void call(const QString &method, const QVariantList &params);
    void onData();
    void applyProps(const QJsonObject &p);
    QTcpSocket m_tcp;
    QByteArray m_buf;
    int m_nextId = 1, m_getId = -1;
    QList<QByteArray> m_waiting;
};

class YeelightDriver : public Driver {
    Q_OBJECT
public:
    explicit YeelightDriver(DeviceManager *mgr);
    QString brand() const override { return "yeelight"; }
    QString title() const override { return "Yeelight"; }
    void scan() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
private:
    void readPending();
    QUdpSocket m_sock;
};
