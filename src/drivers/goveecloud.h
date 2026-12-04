#pragma once
#include "core/devicemanager.h"
#include <QElapsedTimer>
#include <QTimer>

class GoveeCloudDriver;

// A Govee light only the cloud reaches (LAN Control off, or a model without it). Every request
// counts against the account's daily allowance, so the driver reads states, slowly, by itself.
class GoveeCloudDevice : public Device {
    Q_OBJECT
public:
    GoveeCloudDevice(GoveeCloudDriver *drv, const QString &uid);
    void applyDevice(const QJsonObject &device, const QJsonObject &models);   // from the device list
    void applyState(const QJsonArray &capabilities);
    void refresh() override {}
    void poll() override {}
    int paintableSegments() const override { return m_segments; }
    void setSegmentColors(const QList<QColor> &colors) override;
protected:
    void sendPower(bool on) override;
    void sendBrightness(int v) override;
    void sendColor(const QColor &c) override;
    void sendColorTemp(int k) override;
    int commandGap(const QString &) const override { return 600; }
    void saveExtra(QJsonObject &o) const override { o["segments"] = m_segments; o["briMin"] = m_briMin; o["briMax"] = m_briMax; }
    void loadExtra(const QJsonObject &o) override;
private:
    void control(const QString &type, const QString &instance, const QJsonValue &value);
    GoveeCloudDriver *m_cloud;
    int m_briMin = 1, m_briMax = 100, m_segments = 0;
};

// Govee's official cloud API (OpenAPI v2) with the account's API key. It adds the scene
// catalogue (scenes, DIY scenes, snapshots) to Govee lights, and lists lights the LAN API can't
// reach. A light that also answers on the local network is listed once, as the LAN light: it
// keeps its LAN commands and only starts scenes through the cloud.
class GoveeCloudDriver : public Driver {
    Q_OBJECT
    Q_PROPERTY(bool hasKey READ hasKey NOTIFY settingsChanged)
public:
    explicit GoveeCloudDriver(DeviceManager *mgr);
    QString brand() const override { return "goveecloud"; }
    QString title() const override { return "Govee cloud"; }
    void start() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    bool hasKey() const { return !m_key.isEmpty(); }
    Q_INVOKABLE void connectKey(const QString &key);   // empty: keep the saved key and try again
    Q_INVOKABLE void disconnectAll();
    void control(const QString &sku, const QString &device, const QJsonObject &capability, std::function<void(bool)> done = {});
signals:
    void settingsChanged();
private:
    using Reply = std::function<void(bool ok, const QJsonObject &body)>;
    struct Remote { QString device, sku, name; QJsonObject raw; QVariantList snapshots; QHash<QString, QJsonObject> sceneCaps; };
    struct SceneSet { QVariantList scenes, diy; QHash<QString, QJsonObject> caps; QElapsedTimer at; };
    void call(const QString &path, const QJsonObject &payload, Reply done, bool background = true);
    void fetchDevices(bool report);
    void fetchScenes(const QString &sku, const QString &device);
    void readState(GoveeCloudDevice *d);
    void pollStates();
    void place(const QString &key);
    void applyScene(const QString &key, const QString &scene);
    Device *lanTwin(const QString &device) const;
    void problem(const QString &text);
    static QString baseUrl();
    QString m_key, m_connected;
    bool m_failing = false;
    qint64 m_pauseUntil = 0;      // after "too many requests", background reads wait until then
    QJsonObject m_models;
    QMap<QString, Remote> m_remote;          // upper-case device id -> what the account lists
    QHash<QString, SceneSet> m_skuScenes;    // scenes are per model, so one request serves all of a kind
    QTimer m_pollTimer;
    int m_ticks = 0, m_pollNext = 0;
};
