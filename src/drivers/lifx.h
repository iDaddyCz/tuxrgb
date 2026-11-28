#pragma once
#include "core/devicemanager.h"
#include <QHostAddress>
#include <QUdpSocket>

class LifxDriver;

// LIFX LAN protocol (UDP 56700). Whole-light colour; multizone strips show one colour for now.
class LifxDevice : public Device {
    Q_OBJECT
public:
    LifxDevice(LifxDriver *drv, const QString &uid);
    quint64 target = 0;
    void refresh() override;
    int maxStreamFps() const override { return 20; }
    void streamBegin(int brightness) override;
    void streamFrame(const QList<QColor> &colors) override;
protected:
    void sendPower(bool on) override;
    void sendBrightness(int v) override;
    void sendColor(const QColor &c) override;
    void sendColorTemp(int k) override;
private:
    void setHsbk(int hue, int sat, int bri, int kelvin);
    LifxDriver *m_lifx;
};

class LifxDriver : public Driver {
    Q_OBJECT
public:
    explicit LifxDriver(DeviceManager *mgr);
    QString brand() const override { return "lifx"; }
    QString title() const override { return "LIFX"; }
    QString manualAddHint() const override { return tr("IP address of the LIFX light"); }
    void scan() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    void addByAddress(const QString &address) override;
    void send(const QHostAddress &to, quint64 target, quint16 type, const QByteArray &payload, bool tagged = false, bool resRequired = false);
private:
    void readPending();
    QUdpSocket m_sock;
    quint8 m_seq = 0;
    quint32 m_source;
};
