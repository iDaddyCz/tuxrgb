#pragma once
#include "device.h"
#include "driver.h"
#include "groups.h"
#include <QAbstractListModel>
#include <QTimer>

class Config;

// All lights from all drivers, as a list model for the interface. Saves and restores them.
class DeviceManager : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int replies READ replies NOTIFY repliesChanged)
    Q_PROPERTY(QVariantList drivers READ driversVariant CONSTANT)
    Q_PROPERTY(GroupManager *groups READ groups CONSTANT)
public:
    enum Roles { DeviceRole = Qt::UserRole + 1 };
    explicit DeviceManager(Config *config, QObject *parent = nullptr);
    void addDriver(Driver *d);
    void start();   // after all drivers are added

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_devices.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override { return {{DeviceRole, "device"}}; }

    int count() const { return int(m_devices.size()); }
    int replies() const { return m_replies; }
    void noteReply() { ++m_replies; emit repliesChanged(); }
    Config *config() const { return m_config; }
    const QList<Device *> &devices() const { return m_devices; }
    const QList<Driver *> &driverList() const { return m_drivers; }
    GroupManager *groups() const { return m_groups; }
    // Lights by id, exact name, IP address, group name, brand, model code, part of a name, or "all".
    QList<Device *> match(const QString &needle) const;
    Device *find(const QString &needle) const { return match(needle).value(0); }
    Device *byId(const QString &id) const;
    QVariantList driversVariant() const;

    Q_INVOKABLE void scan();
    Q_INVOKABLE int brandCount(const QString &brand) const;
    Q_INVOKABLE QObject *deviceAt(int i) const { return m_devices.value(i); }
    Q_INVOKABLE QObject *driver(const QString &brand) const;
    Q_INVOKABLE void addByAddress(const QString &brand, const QString &address);
    Q_INVOKABLE void forget(QObject *device);   // remove and ignore it in future scans

    Device *adopt(Device *d);   // used by drivers
    void remove(Device *d);     // drop a light without remembering to ignore it

signals:
    void countChanged();
    void repliesChanged();
    void deviceAdded(Device *d);
    void deviceRemoved(Device *d);
    void deviceChanged(Device *d);

private:
    void saveDevices();
    Config *m_config;
    QList<Driver *> m_drivers;
    QList<Device *> m_devices;
    GroupManager *m_groups;
    QStringList m_forgotten;
    QTimer m_scanTimer, m_pollTimer, m_saveTimer;
    int m_replies = 0;
};
