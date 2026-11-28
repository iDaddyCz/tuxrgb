#pragma once
#include "core/devicemanager.h"

class ShellyDriver;

// Shelly Gen2+ devices (RPC over HTTP). Each output becomes its own light: switch:N (on/off,
// often wired to a ceiling light), light:N (dimmer), rgb:N / rgbw:N, cct:N.
class ShellyDevice : public Device {
    Q_OBJECT
public:
    ShellyDevice(ShellyDriver *drv, const QString &uid);
    QString component;   // "switch", "light", "rgb", "rgbw", "cct"
    int index = 0;
    void setup();
    void refresh() override;
    void apply(const QJsonObject &status);
    int maxStreamFps() const override { return 5; }
protected:
    void sendPower(bool on) override { rpc("Set", {{"on", on ? "true" : "false"}}); }
    void sendBrightness(int v) override { rpc("Set", {{"brightness", QString::number(v)}}); }
    void sendColor(const QColor &c) override { rpc("Set", {{"rgb", QStringLiteral("[%1,%2,%3]").arg(c.red()).arg(c.green()).arg(c.blue())}}); }
    void sendColorTemp(int k) override { rpc("Set", {{"ct", QString::number(k)}}); }
    void saveExtra(QJsonObject &o) const override { o["component"] = component; o["index"] = index; }
    void loadExtra(const QJsonObject &o) override { component = o.value("component").toString("switch"); index = o.value("index").toInt(); }
private:
    void rpc(const QString &method, const QList<QPair<QString, QString>> &args);
    QString rpcName() const;
    ShellyDriver *m_shelly;
};

class ShellyDriver : public Driver {
    Q_OBJECT
public:
    explicit ShellyDriver(DeviceManager *mgr);
    QString brand() const override { return "shelly"; }
    QString title() const override { return "Shelly"; }
    QString manualAddHint() const override { return tr("IP address of the Shelly (Gen2 or newer)"); }
    void scan() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    void addByAddress(const QString &address) override { probe(address, true); }
    QNetworkAccessManager *http() { return nam(); }
private:
    void probe(const QString &address, bool manual);
};
