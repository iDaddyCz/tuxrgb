#pragma once
#include "core/devicemanager.h"
#include <QTcpSocket>
#include <QTimer>

class OpenRgbDriver;

// PC components (RAM, graphics card, fans, keyboards...) through a running OpenRGB server
// (SDK protocol, default 127.0.0.1:6742). Brightness is applied by scaling the colours.
class OpenRgbDevice : public Device {
    Q_OBJECT
public:
    OpenRgbDevice(OpenRgbDriver *drv, const QString &uid);
    int index = -1;                // controller index on the server (can change)
    int activeMode = 0, directMode = -1;
    QByteArray activeModeRaw;      // the active mode, as the server described it
    QList<QColor> ledColors;
    void apply(int index, const QString &name, int activeMode, int directMode, const QByteArray &modeRaw,
               const QList<QPair<QString, int>> &zones, const QList<QColor> &colors);
    void refresh() override;
    int maxStreamFps() const override { return 30; }
    void streamBegin(int brightness) override;
    void streamFrame(const QList<QColor> &colors) override;
    void streamEnd(const Snapshot &) override;
    bool canVerifyRestore() const override { return false; }
protected:
    void sendPower(bool on) override;
    void sendBrightness(int) override { paint(); }
    void sendColor(const QColor &) override { paint(); }
private:
    void paint();
    void sendLeds(const QList<QColor> &colors);
    OpenRgbDriver *m_rgb;
    QList<QColor> m_savedColors;
    int m_savedMode = 0;
    QByteArray m_savedModeRaw;
};

class OpenRgbDriver : public Driver {
    Q_OBJECT
    Q_PROPERTY(QString server READ server NOTIFY settingsChanged)
public:
    explicit OpenRgbDriver(DeviceManager *mgr);
    QString brand() const override { return "openrgb"; }
    QString title() const override { return "OpenRGB"; }
    void start() override;
    void poll() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    QString server() const { return m_host + ":" + QString::number(m_port); }
    Q_INVOKABLE void setServer(const QString &hostPort);
    void send(int dev, quint32 id, const QByteArray &data = {});
    void requestController(int index);
signals:
    void settingsChanged();
private:
    void onData();
    void handle(int dev, quint32 id, const QByteArray &data);
    void parseController(int index, const QByteArray &d);
    QTcpSocket m_sock;
    QByteArray m_buf;
    QString m_host = "127.0.0.1";
    int m_port = 6742;
    quint32 m_protocol = 3;
    bool m_warned = false;
};
