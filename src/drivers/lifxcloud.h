#pragma once
#include "core/devicemanager.h"
#include <QTimer>

class LifxCloudDriver;

// A LIFX light reached through the LIFX cloud (not seen on the local network). The id is its
// serial number, which is also its MAC address.
class LifxCloudDevice : public Device {
    Q_OBJECT
public:
    LifxCloudDevice(LifxCloudDriver *drv, const QString &serial);
    void apply(const QJsonObject &light);
    void refresh() override {}   // one request reads all lights; the driver does it
    void poll() override {}
protected:
    void sendPower(bool on) override { put({{"power", on ? "on" : "off"}}); }
    void sendBrightness(int v) override { put({{"brightness", v / 100.0}}); }
    void sendColor(const QColor &c) override;
    void sendColorTemp(int k) override { put({{"color", QStringLiteral("kelvin:%1").arg(k)}}); }
    int commandGap(const QString &) const override { return 500; }   // 120 requests a minute per token
private:
    void put(QJsonObject state);
    LifxCloudDriver *m_cloud;
};

// The LIFX HTTP API with a personal access token: lights, their state, and the account's scenes.
// A light that also answers on the local network stays a LAN light (faster, no internet needed)
// and only gets the scenes it is part of from here.
class LifxCloudDriver : public Driver {
    Q_OBJECT
    Q_PROPERTY(bool hasKey READ hasKey NOTIFY settingsChanged)
public:
    explicit LifxCloudDriver(DeviceManager *mgr);
    QString brand() const override { return "lifxcloud"; }
    QString title() const override { return "LIFX cloud"; }
    void start() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    bool hasKey() const { return !m_token.isEmpty(); }
    Q_INVOKABLE void connectKey(const QString &token);   // empty: keep the saved token and try again
    Q_INVOKABLE void disconnectAll();
    void request(const QByteArray &verb, const QString &path, const QJsonObject &body, std::function<void(bool, const QJsonDocument &)> done = {});
    static QString lanSerial(const QString &lanUid);
signals:
    void settingsChanged();
private:
    struct Scene { QString id, name; QStringList selectors; };
    void fetchLights(bool report);
    void fetchScenes();
    void place(const QJsonObject &light);
    void assignScenes();
    Device *lanTwin(const QString &serial) const;
    static QString baseUrl();
    QString m_token, m_connected;
    bool m_failing = false;
    QHash<QString, QJsonObject> m_lights;   // serial -> the light as the cloud lists it
    QList<Scene> m_scenes;
    QTimer m_pollTimer;
    int m_ticks = 0;
};
