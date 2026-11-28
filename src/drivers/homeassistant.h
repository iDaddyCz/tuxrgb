#pragma once
#include <QTimer>
#include "core/devicemanager.h"

class HomeAssistantDriver;

// Every light Home Assistant knows (Zigbee, Z-Wave, Matter, Tuya, ...), through its REST API
// with a long-lived access token.
class HaDevice : public Device {
    Q_OBJECT
public:
    HaDevice(HomeAssistantDriver *drv, const QString &entity);
    void apply(const QJsonObject &state);
    void refresh() override {}   // the driver reads all states at once
    void poll() override {}
    int maxStreamFps() const override { return 4; }
    void streamFrame(const QList<QColor> &colors) override;
    void restore(const Snapshot &s) override;
protected:
    void sendPower(bool on) override { service(on ? "turn_on" : "turn_off", {}); }
    void sendBrightness(int v) override { service("turn_on", {{"brightness_pct", v}}); }
    void sendColor(const QColor &c) override;
    void sendColorTemp(int k) override { service("turn_on", {{"color_temp_kelvin", k}}); }
private:
    void service(const QString &name, QJsonObject data, bool coalesce = false);
    HomeAssistantDriver *m_ha;
    bool m_inFlight = false;
    QJsonObject m_nextStream;
};

class HomeAssistantDriver : public Driver {
    Q_OBJECT
    Q_PROPERTY(QString url READ url NOTIFY settingsChanged)
    Q_PROPERTY(bool hasToken READ hasToken NOTIFY settingsChanged)
public:
    explicit HomeAssistantDriver(DeviceManager *mgr);
    QString brand() const override { return "homeassistant"; }
    QString title() const override { return "Home Assistant"; }
    void start() override;
    void poll() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    QString url() const { return m_url; }
    bool hasToken() const { return !m_token.isEmpty(); }
    Q_INVOKABLE void connectTo(const QString &url, const QString &token);   // empty token keeps the saved one
    Q_INVOKABLE void disconnectAll();
    void callService(const QString &service, const QJsonObject &data, std::function<void(bool)> done = {});
signals:
    void settingsChanged();
private:
    struct Entity { QString id, name, device, mac; };
    void fetch(bool report);
    void fetchNames();
    void applyNames();
    Device *directLight(const QString &entity) const;   // the same hardware through its own driver
    QString m_url, m_token;
    bool m_fetching = false, m_fetchingNames = false;
    int m_polls = 0;
    QHash<QString, QList<Entity>> m_byMac;   // MAC -> Home Assistant entities of that device
    QHash<QString, QString> m_macOf;         // entity id -> MAC
    QTimer m_namesTimer;                     // re-applies names when lights are found later
};
