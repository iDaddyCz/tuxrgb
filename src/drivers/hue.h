#pragma once
#include <QPointer>
#include "core/devicemanager.h"
#include "hueentertainment.h"
#include <QPointF>
#include <QTimer>

class HueDriver;

// Philips Hue through a bridge (REST API v1 on the local network). A bridge allows about
// 10 commands per second in total, so screen sync sends one colour per light, round-robin,
// unless the light is in the entertainment area chosen for streaming (see HueEntertainment).
class HueDevice : public Device {
    Q_OBJECT
public:
    HueDevice(HueDriver *drv, const QString &uid);
    QString bridgeId, lightId;
    void refresh() override;
    int maxStreamFps() const override;
    int streamRepeatMs() const override;
    void streamBegin(int brightness) override;
    void streamFrame(const QList<QColor> &colors) override;
    void streamEnd(const Snapshot &restoreTo) override;
    void restore(const Snapshot &s) override;
    void apply(const QJsonObject &light);
protected:
    void sendPower(bool on) override { put({{"on", on}}); }
    void sendBrightness(int v) override { put({{"bri", qBound(1, v * 254 / 100, 254)}}); }
    void sendColor(const QColor &c) override;
    void sendColorTemp(int k) override { put({{"ct", qBound(153, 1000000 / qMax(1, k), 500)}}); }
    void saveExtra(QJsonObject &o) const override { o["bridge"] = bridgeId; o["light"] = lightId; }
    void loadExtra(const QJsonObject &o) override { bridgeId = o.value("bridge").toString(); lightId = o.value("light").toString(); }
private:
    void put(QJsonObject state);
    HueDriver *m_hue;
};

class HueDriver : public Driver {
    Q_OBJECT
    Q_PROPERTY(QStringList unpaired READ unpaired NOTIFY bridgesChanged)
    Q_PROPERTY(int bridgeCount READ bridgeCount NOTIFY bridgesChanged)
    Q_PROPERTY(HueEntertainment *entertainment READ entertainment CONSTANT)
public:
    explicit HueDriver(DeviceManager *mgr);
    QString brand() const override { return "hue"; }
    QString title() const override { return "Philips Hue"; }
    void start() override;
    void scan() override;
    void poll() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    QStringList unpaired() const { return m_unpaired; }
    int bridgeCount() const { return int(m_bridges.size()); }
    Q_INVOKABLE void pair(const QString &host);
    Q_INVOKABLE void unpairAll();

    QUrl lightUrl(const QString &bridgeId, const QString &lightId, const QString &tail = {}) const;
    void refreshBridge(const QString &bridgeId);
    void submitStream(HueDevice *d, const QJsonObject &state);   // throttled per bridge
    QNetworkAccessManager *http() { return nam(); }
    static QPointF rgbToXy(const QColor &c);
    static QColor xyToRgb(double x, double y);
    HueEntertainment *entertainment() const { return m_entertainment; }

signals:
    void bridgesChanged();

private:
    friend class HueEntertainment;
    friend class HueSession;
    // clientKey: the pre-shared key for streaming (paired with generateclientkey); area: the chosen
    // entertainment configuration; appId: the DTLS identity, read once from /auth/v1
    struct Bridge { QString host, user; QList<QPair<QPointer<HueDevice>, QJsonObject>> pending; QTimer *timer = nullptr;
                    QString clientKey, area, appId; };
    void save();
    void tryPair(const QString &host, int attempt);
    QHash<QString, Bridge> m_bridges;   // bridge id -> host, user
    QStringList m_unpaired;
    HueEntertainment *m_entertainment;
};
