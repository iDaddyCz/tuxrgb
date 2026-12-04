#pragma once
#include "core/devicemanager.h"
#include "core/net.h"
#include <QElapsedTimer>
#include <memory>

class ShellyDriver;
class DigestAuth;

// Shelly Gen2+ devices (RPC over HTTP). Each output becomes its own light: switch:N (on/off,
// often wired to a ceiling light), light:N (dimmer), rgb:N / rgbw:N, cct:N.
// A password-protected device whose outputs aren't known yet is listed once, as component
// "locked", until its password is entered.
class ShellyDevice : public Device {
    Q_OBJECT
    Q_PROPERTY(bool needsPassword READ needsPassword NOTIFY changed)
    Q_PROPERTY(bool hasPassword READ hasPassword NOTIFY changed)
public:
    ShellyDevice(ShellyDriver *drv, const QString &uid);
    QString component;   // "switch", "light", "rgb", "rgbw", "cct", "locked"
    int index = 0;
    void setup();
    void refresh() override;
    void apply(const QJsonObject &status);
    int maxStreamFps() const override { return 5; }
    bool needsPassword() const { return m_needsPassword; }
    bool hasPassword() const;
    Q_INVOKABLE void setPassword(const QString &password);   // empty: use the default password
    void setNeedsPassword(bool v);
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
    bool m_needsPassword = false;
    QElapsedTimer m_lockedAt;   // when the device last refused us; refused polls back off
};

class ShellyDriver : public Driver {
    Q_OBJECT
    Q_PROPERTY(bool hasDefaultPassword READ hasDefaultPassword NOTIFY passwordsChanged)
public:
    explicit ShellyDriver(DeviceManager *mgr);
    QString brand() const override { return "shelly"; }
    QString title() const override { return "Shelly"; }
    QString manualAddHint() const override { return tr("IP address of the Shelly (Gen2 or newer)"); }
    void scan() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    void addByAddress(const QString &address) override { probe(address, true); }
    void reprobe(const QString &address) { probe(address, false); }

    // A GET to the device at address that answers its password challenge (user "admin", the
    // password saved for that MAC, else the default one).
    void get(const QString &address, const QString &mac, const QUrl &url, net::Done done);
    QString passwordFor(const QString &mac) const;
    bool hasDevicePassword(const QString &mac) const;
    void setDevicePassword(const QString &mac, const QString &password);
    bool hasDefaultPassword() const;
    Q_INVOKABLE void setDefaultPassword(const QString &password);   // empty: none

signals:
    void passwordsChanged();

private:
    void probe(const QString &address, bool manual);
    void locked(const QString &address, const QString &mac, const QJsonObject &info, bool manual);
    void retryLocked(const QString &mac = {});
    QHash<QString, std::shared_ptr<DigestAuth>> m_auth;   // by address: the last challenge
};
