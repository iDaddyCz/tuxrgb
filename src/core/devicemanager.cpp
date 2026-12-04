#include "devicemanager.h"
#include "config.h"
#include "groups.h"
#include <QJsonArray>

Driver::Driver(DeviceManager *mgr) : QObject(mgr), m_mgr(mgr) {}
Config *Driver::config() const { return m_mgr->config(); }
QNetworkAccessManager *Driver::nam() {
    if (!m_nam) m_nam = new QNetworkAccessManager(this);
    return m_nam;
}
Device *Driver::adopt(Device *d) { return m_mgr->adopt(d); }
Device *Driver::findUid(const QString &uid) const { return m_mgr->byId(brand() + "/" + uid); }

DeviceManager::DeviceManager(Config *config, QObject *parent)
    : QAbstractListModel(parent), m_config(config), m_groups(new GroupManager(this)) {
    m_groups->load();
    for (const QJsonValue &v : m_config->value("forgotten").toArray()) m_forgotten << v.toString();
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(300);
    connect(&m_saveTimer, &QTimer::timeout, this, &DeviceManager::saveDevices);
}

void DeviceManager::addDriver(Driver *d) {
    // development aid: TUXRGB_DRIVERS=govee,hue keeps a test copy away from the other brands' lights
    static const QStringList only = qEnvironmentVariable("TUXRGB_DRIVERS").split(',', Qt::SkipEmptyParts);
    if (!only.isEmpty() && !only.contains(d->brand())) { delete d; return; }
    m_drivers << d;
}

void DeviceManager::start() {
    const QJsonObject saved = m_config->section("devices");
    for (auto it = saved.begin(); it != saved.end(); ++it) {
        QString key = it.key();
        if (!key.contains('/')) key = "govee/" + key;   // saved before there were other brands
        const QString brand = key.section('/', 0, 0), uid = key.section('/', 1);
        if (auto *drv = qobject_cast<Driver *>(driver(brand)))
            if (Device *d = drv->restoreDevice(uid, it.value().toObject())) adopt(d);
    }
    for (Driver *d : m_drivers) d->start();

    connect(&m_scanTimer, &QTimer::timeout, this, &DeviceManager::scan);
    m_scanTimer.start(30000);
    connect(&m_pollTimer, &QTimer::timeout, this, [this] {
        for (Driver *drv : m_drivers) drv->poll();
        for (Device *d : m_devices) d->poll();
    });
    m_pollTimer.start(4000);
    scan();
    for (Device *d : m_devices) d->refresh();
    QTimer::singleShot(1000, this, &DeviceManager::scan);
    QTimer::singleShot(3000, this, &DeviceManager::scan);
}

QVariant DeviceManager::data(const QModelIndex &index, int role) const {
    if (role != DeviceRole || index.row() < 0 || index.row() >= m_devices.size()) return {};
    return QVariant::fromValue<QObject *>(m_devices.at(index.row()));
}

QVariantList DeviceManager::driversVariant() const {
    QVariantList l;
    for (Driver *d : m_drivers)
        l << QVariantMap{{"brand", d->brand()}, {"title", d->title()}, {"manualAddHint", d->manualAddHint()}};
    return l;
}

QObject *DeviceManager::driver(const QString &brand) const {
    for (Driver *d : m_drivers)
        if (d->brand() == brand) return d;
    return nullptr;
}

Device *DeviceManager::byId(const QString &id) const {
    for (Device *d : m_devices)
        if (d->id() == id) return d;
    return nullptr;
}

Device *DeviceManager::adopt(Device *d) {
    if (Device *existing = byId(d->id())) {
        if (existing != d) d->deleteLater();
        return existing;
    }
    if (m_forgotten.contains(d->id())) {
        d->deleteLater();
        return nullptr;
    }
    beginInsertRows({}, int(m_devices.size()), int(m_devices.size()));
    m_devices << d;
    endInsertRows();
    connect(d, &Device::configChanged, &m_saveTimer, qOverload<>(&QTimer::start));
    connect(d, &Device::layoutChanged, &m_saveTimer, qOverload<>(&QTimer::start));
    connect(d, &Device::changed, this, [this, d] { emit deviceChanged(d); });
    m_saveTimer.start();
    emit countChanged();
    emit deviceAdded(d);
    return d;
}

void DeviceManager::forget(QObject *obj) {
    auto *d = qobject_cast<Device *>(obj);
    if (!d || !m_devices.contains(d)) return;
    if (!m_forgotten.contains(d->id())) m_forgotten << d->id();
    m_config->setValue("forgotten", QJsonArray::fromStringList(m_forgotten));
    m_groups->dropLight(d->id());
    remove(d);
}

void DeviceManager::remove(Device *d) {
    const int row = int(m_devices.indexOf(d));
    if (row < 0) return;
    beginRemoveRows({}, row, row);
    m_devices.removeAt(row);
    endRemoveRows();
    emit deviceRemoved(d);
    emit countChanged();
    saveDevices();
    d->deleteLater();
}

void DeviceManager::addByAddress(const QString &brand, const QString &address) {
    auto *drv = qobject_cast<Driver *>(driver(brand));
    if (!drv || address.trimmed().isEmpty()) return;
    // adding by hand overrides an earlier "forget" for lights of that brand at that address
    m_forgotten.erase(std::remove_if(m_forgotten.begin(), m_forgotten.end(),
                                     [&](const QString &id) { return id.startsWith(brand + "/"); }), m_forgotten.end());
    m_config->setValue("forgotten", QJsonArray::fromStringList(m_forgotten));
    drv->addByAddress(address.trimmed());
}

QList<Device *> DeviceManager::match(const QString &needle) const {
    if (needle.compare("all", Qt::CaseInsensitive) == 0) return m_devices;
    QList<Device *> exact, partial;
    for (Device *d : m_devices) {
        if (d->id().compare(needle, Qt::CaseInsensitive) == 0 || d->uid().compare(needle, Qt::CaseInsensitive) == 0
            || d->address().compare(needle, Qt::CaseInsensitive) == 0 || d->name().compare(needle, Qt::CaseInsensitive) == 0)
            exact << d;
        else if (d->brand().compare(needle, Qt::CaseInsensitive) == 0 || d->modelCode().compare(needle, Qt::CaseInsensitive) == 0
                 || d->name().contains(needle, Qt::CaseInsensitive))
            partial << d;
    }
    if (!exact.isEmpty()) return exact;
    // a group name counts as exact: "desk" is the Desk group, not every light with "desk" in its name
    if (LightGroup *g = m_groups->find(needle)) return g->lights();
    return partial;
}

int DeviceManager::brandCount(const QString &brand) const {
    int n = 0;
    for (Device *d : m_devices) n += d->brand() == brand;
    return n;
}

void DeviceManager::scan() {
    for (Driver *d : m_drivers) d->scan();
}

void DeviceManager::saveDevices() {
    QJsonObject all;
    for (Device *d : m_devices) all[d->id()] = d->toJson();
    m_config->setSection("devices", all);
}
