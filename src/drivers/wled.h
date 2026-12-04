#pragma once
#include "core/devicemanager.h"
#include <QUdpSocket>

class WledDriver;

// WLED (ESP8266/ESP32 LED controllers): JSON API for control, UDP realtime (DNRGB, port 21324)
// for screen sync. WLED goes back to its own state by itself 2 s after the last realtime packet.
class WledDevice : public Device {
    Q_OBJECT
public:
    WledDevice(WledDriver *drv, const QString &uid);
    void refresh() override;
    int maxStreamFps() const override { return 40; }
    void streamBegin(int brightness) override { m_streamBrightness = brightness; }
    void streamFrame(const QList<QColor> &colors) override;
    void streamEnd(const Snapshot &) override {}
    bool canVerifyRestore() const override { return false; }
    void restore(const Snapshot &s) override;
    void applyState(const QJsonObject &state);
    // scenes: the controller's presets and its built-in effects ("ps:<n>", "fx:<n>")
    void loadScenes(const QJsonArray &effects);
    void applyScene(const QString &id) override;
protected:
    void sendPower(bool on) override { post({{"on", on}}); }
    void sendBrightness(int v) override { post({{"bri", qBound(1, v * 255 / 100, 255)}}); }
    void sendColor(const QColor &c) override;
private:
    void post(const QJsonObject &state);
    void publishScenes();
    WledDriver *m_wled;
    QVariantList m_effects, m_presets;
    QElapsedTimer m_presetsAt;
};

class WledDriver : public Driver {
    Q_OBJECT
public:
    explicit WledDriver(DeviceManager *mgr);
    QString brand() const override { return "wled"; }
    QString title() const override { return "WLED"; }
    QString manualAddHint() const override { return tr("IP address or host name of the WLED controller"); }
    void scan() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    void addByAddress(const QString &address) override { probe(address, true); }
    QNetworkAccessManager *http() { return nam(); }
    QUdpSocket *udp() { return &m_udp; }
private:
    void probe(const QString &address, bool manual);
    QUdpSocket m_udp;
};
