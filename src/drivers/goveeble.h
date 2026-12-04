#pragma once
#include <QBluetoothDeviceInfo>
#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QLowEnergyCharacteristic>
#include <QObject>
#include <QTimer>

class GoveeBle;
class GoveeDevice;
class GoveeDriver;
class QBluetoothDeviceDiscoveryAgent;
class QBluetoothLocalDevice;
class QLowEnergyController;
class QLowEnergyService;

// One Govee light over Bluetooth LE. Commands are 20-byte packets (0x33 ..., XOR checksum last);
// status queries start with 0xAA and are answered on the notify characteristic. The link
// connects when there is something to send and lets go after a while, because a Govee light
// takes only one connection and the phone app needs it too.
class GoveeBleLink : public QObject {
    Q_OBJECT
public:
    // How a model takes a colour: 0x33 0x05 0x02 r g b (older), 0x05 0x0D r g b (newer), or as
    // a colour for all segments, 0x05 0x15 0x01 r g b ... mask (RGBIC strips and backlights).
    enum Family { Unknown, Plain, Alt, Segments };

    GoveeBleLink(GoveeBle *ble, const QString &mac, QObject *parent);
    void configure(const QJsonObject &model);   // the "ble" entry from models.json
    void setInfo(const QBluetoothDeviceInfo &info);
    bool connected() const { return m_ready; }
    bool active() const { return m_ctl || m_waitScan; }   // connected, connecting or about to
    bool unreachable() const { return m_failedAt.isValid() && m_failedAt.elapsed() < 20000; }
    void power(bool on);
    void brightness(int percent);
    void color(const QColor &c);
    void colorTemp(int kelvin);
    void queryState();

signals:
    void stateRead(bool on, int brightness, const QColor &color, int kelvin);
    void connectedChanged();

private:
    void send(const QByteArray &body, bool command = true);
    void sendColor();
    void connectNow();
    void servicesFound();
    void serviceReady();
    void pump();
    void received(const QByteArray &v);
    void finishRead(const QColor &c);
    void drop();
    void fail(const QString &why);
    static QByteArray packet(QByteArray body);

    GoveeBle *m_ble;
    QString m_mac;
    QBluetoothDeviceInfo m_info;
    Family m_family = Unknown;
    bool m_familyFixed = false, m_scaleFixed = false;
    int m_scale = 100, m_segments = 15, m_colorTries = 0, m_attempts = 0;
    QLowEnergyController *m_ctl = nullptr;
    QLowEnergyService *m_svc = nullptr;
    QLowEnergyCharacteristic m_write;
    bool m_ready = false, m_waitScan = false, m_reading = false, m_finalRead = false;
    QList<QByteArray> m_out;
    QTimer m_pace, m_keepAlive, m_idle, m_timeout;
    QElapsedTimer m_failedAt, m_readAt, m_readStarted;
    // what the last colour command asked for, so it can be sent again in another family
    QColor m_wantColor;
    int m_wantKelvin = 0;
    // the light reports white as an RGB tint; remember which tint our temperature produced
    int m_kelvin = 0;
    QColor m_kelvinTint;
    struct { bool on = false; int brightness = 100; } m_read;
};

// Bluetooth side of the Govee driver: the adapter, short LE scans, and the merge of lights seen
// over Bluetooth with the ones that answer on the LAN (the last six bytes of the Govee device id
// are the light's Bluetooth address).
class GoveeBle : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    Q_PROPERTY(QString adapter READ adapter NOTIFY changed)   // on | off | blocked | none | disabled
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString help READ help NOTIFY changed)
public:
    GoveeBle(GoveeDriver *drv, const QJsonObject &models);
    bool enabled() const;
    void setEnabled(bool v);
    QString adapter() const { return m_adapter; }
    QString status() const;
    QString help() const;
    bool usable() const { return enabled() && m_adapter == "on"; }

    void scan(bool force = false);
    void pauseScan();
    void prepare(GoveeDevice *d);       // after a light is created or restored
    void lanFound(GoveeDevice *lan);    // a light answered on the LAN for the first time
    bool seenRecently(const QString &mac) const;
    qint64 seenAgo(const QString &mac) const;
    bool mayConnect(const QString &mac) const { return m_only.isEmpty() || m_only.contains(mac); }

signals:
    void changed();
    void seen(const QString &mac);

private:
    void found(const QBluetoothDeviceInfo &info);
    void updateAdapter();
    GoveeDevice *deviceFor(const QString &mac) const;
    GoveeBleLink *linkFor(GoveeDevice *d);
    GoveeDriver *m_drv;
    QJsonObject m_models;
    QBluetoothLocalDevice *m_local = nullptr;
    QBluetoothDeviceDiscoveryAgent *m_agent = nullptr;
    struct Seen { QBluetoothDeviceInfo info; QString sku; QElapsedTimer at; };
    QHash<QString, Seen> m_seen;
    QElapsedTimer m_lastScan;
    QString m_adapter = "none", m_error;
    QStringList m_only;   // development aid: TUXRGB_BLE_CONNECT=<addresses> connects to these only
};
