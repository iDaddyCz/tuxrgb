#pragma once
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>

class Device;
class DeviceManager;
class Config;

// One brand or protocol. Finds lights, creates Device objects for them, and keeps any
// account or bridge settings it needs in its own config section.
class Driver : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString brand READ brand CONSTANT)
    Q_PROPERTY(QString title READ title CONSTANT)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString manualAddHint READ manualAddHint CONSTANT)
public:
    explicit Driver(DeviceManager *mgr);
    virtual QString brand() const = 0;   // short id used in light ids, e.g. "govee"
    virtual QString title() const = 0;   // shown to people, e.g. "Govee"
    virtual void start() {}              // after saved lights are loaded
    virtual void scan() {}
    virtual void poll() {}               // driver-wide refresh every few seconds
    virtual Device *restoreDevice(const QString &uid, const QJsonObject &saved) = 0;
    virtual QString manualAddHint() const { return {}; }   // empty: cannot add by address
    Q_INVOKABLE virtual void addByAddress(const QString &) {}
    QString status() const { return m_status; }
    DeviceManager *manager() const { return m_mgr; }
    Config *config() const;

signals:
    void statusChanged();

protected:
    void setStatus(const QString &s) { if (s != m_status) { m_status = s; emit statusChanged(); } }
    QNetworkAccessManager *nam();
    Device *adopt(Device *d);            // hand a new light to the manager (returns the kept one)
    Device *findUid(const QString &uid) const;
    DeviceManager *m_mgr;

private:
    QNetworkAccessManager *m_nam = nullptr;
    QString m_status;
};
