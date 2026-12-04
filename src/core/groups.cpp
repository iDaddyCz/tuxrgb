#include "groups.h"
#include "config.h"
#include "device.h"
#include "devicemanager.h"
#include <QJsonArray>
#include <QRegularExpression>

LightGroup::LightGroup(GroupManager *mgr, const QString &id, const QString &name, const QStringList &members)
    : QObject(mgr), m_mgr(mgr), m_id(id), m_name(name), m_members(members) {}

QList<Device *> LightGroup::lights() const {
    QList<Device *> out;
    for (const QString &id : m_members)
        if (Device *d = m_mgr->devices()->byId(id)) out << d;
    return out;
}

QList<Device *> LightGroup::usable() const {
    QList<Device *> out;
    for (Device *d : lights())
        if (d->online() && !d->busy()) out << d;
    return out;
}

bool LightGroup::anyCan(int cap) const {
    for (Device *d : lights())
        if (d->caps() & cap) return true;
    return false;
}
bool LightGroup::canDim() const { return anyCan(Device::Dim); }
bool LightGroup::canColor() const { return anyCan(Device::Color); }
bool LightGroup::canTemp() const { return anyCan(Device::Temp); }

bool LightGroup::online() const {
    for (Device *d : lights())
        if (d->online()) return true;
    return false;
}

// busy only when no member is left to control by hand
bool LightGroup::busy() const {
    bool any = false;
    for (Device *d : lights()) {
        if (!d->online()) continue;
        if (!d->busy()) return false;
        any = true;
    }
    return any;
}

bool LightGroup::on() const {
    for (Device *d : lights())
        if (d->online() && d->on()) return true;
    return false;
}

// The summary follows the lights that are on, so a group with one lamp off still shows the
// colour and brightness of the rest.
int LightGroup::brightness() const {
    int best = -1, fallback = -1;
    for (Device *d : lights()) {
        if (!d->canDim()) continue;
        if (fallback < 0) fallback = d->brightness();
        if (d->online() && d->on()) best = qMax(best, d->brightness());
    }
    return best >= 0 ? best : fallback >= 0 ? fallback : 100;
}

QColor LightGroup::color() const {
    QColor fallback;
    for (Device *d : lights()) {
        if (!d->canColor()) continue;
        if (d->online() && d->on() && d->colorTemp() == 0) return d->color();
        if (!fallback.isValid()) fallback = d->color();
    }
    return fallback.isValid() ? fallback : QColor(Qt::white);
}

int LightGroup::colorTemp() const {
    for (Device *d : lights())
        if (d->canTemp() && d->online() && d->on() && d->colorTemp() > 0) return d->colorTemp();
    return 0;
}

int LightGroup::minKelvin() const {
    int k = 0;
    for (Device *d : lights())
        if (d->canTemp()) k = k ? qMin(k, d->minKelvin()) : d->minKelvin();
    return k ? k : 2000;
}

int LightGroup::maxKelvin() const {
    int k = 0;
    for (Device *d : lights())
        if (d->canTemp()) k = qMax(k, d->maxKelvin());
    return k ? k : 9000;
}

void LightGroup::setName(const QString &n) {
    const QString t = n.trimmed();
    if (t.isEmpty() || t == m_name) return;
    m_name = t;
    emit changed();
    emit edited();
}

void LightGroup::setMembers(const QStringList &ids) {
    QStringList clean;
    for (const QString &id : ids)
        if (!id.isEmpty() && !clean.contains(id)) clean << id;
    if (clean == m_members) return;
    m_members = clean;
    emit changed();
    emit edited();
}

void LightGroup::setMember(const QString &deviceId, bool in) {
    QStringList m = m_members;
    if (in && !m.contains(deviceId)) m << deviceId;
    if (!in) m.removeAll(deviceId);
    setMembers(m);
}

void LightGroup::setOn(bool v) {
    for (Device *d : usable()) d->setOn(v);
}

// A light that is off is switched on as well, as with a single light's API change.
void LightGroup::setBrightness(int v) {
    for (Device *d : usable()) {
        if (!d->canDim()) continue;
        d->setBrightness(v);
        if (!d->on()) d->setOn(true);
    }
}

void LightGroup::setColor(const QColor &c) {
    for (Device *d : usable()) {
        if (!d->canColor()) continue;
        d->setColor(c);
        if (!d->on()) d->setOn(true);
    }
}

void LightGroup::setColorTemp(int kelvin) {
    for (Device *d : usable()) {
        if (!d->canTemp()) continue;
        d->setColorTemp(kelvin);   // clamped to each light's own range
        if (!d->on()) d->setOn(true);
    }
}

QJsonObject LightGroup::toJson() const {
    return {{"id", m_id}, {"name", m_name}, {"members", QJsonArray::fromStringList(m_members)}};
}

GroupManager::GroupManager(DeviceManager *devices) : QAbstractListModel(devices), m_devices(devices) {
    auto touch = [this](Device *d) {
        for (LightGroup *g : m_groups)
            if (g->contains(d->id())) { emit g->changed(); emit groupChanged(g); }
    };
    connect(devices, &DeviceManager::deviceChanged, this, touch);
    connect(devices, &DeviceManager::deviceAdded, this, touch);
    connect(devices, &DeviceManager::deviceRemoved, this, touch);
}

void GroupManager::load() {
    for (const QJsonValue &v : m_devices->config()->value("groups").toArray()) {
        const QJsonObject o = v.toObject();
        const QString name = o.value("name").toString().trimmed();
        if (name.isEmpty()) continue;
        QString id = o.value("id").toString();
        if (id.isEmpty() || byId(id)) id = uniqueId(name);
        add(id, name, o.value("members").toVariant().toStringList());
    }
}

QVariant GroupManager::data(const QModelIndex &index, int role) const {
    if (role != GroupRole || index.row() < 0 || index.row() >= m_groups.size()) return {};
    return QVariant::fromValue<QObject *>(m_groups.at(index.row()));
}

LightGroup *GroupManager::byId(const QString &id) const {
    for (LightGroup *g : m_groups)
        if (g->id() == id) return g;
    return nullptr;
}

LightGroup *GroupManager::find(const QString &needle) const {
    const QString n = needle.trimmed();
    for (LightGroup *g : m_groups)
        if (g->id().compare(n, Qt::CaseInsensitive) == 0 || g->name().compare(n, Qt::CaseInsensitive) == 0) return g;
    return nullptr;
}

QList<LightGroup *> GroupManager::match(const QString &needle) const {
    if (needle.compare("all", Qt::CaseInsensitive) == 0) return m_groups;
    if (LightGroup *g = find(needle)) return {g};
    QList<LightGroup *> out;
    for (LightGroup *g : m_groups)
        if (g->name().contains(needle.trimmed(), Qt::CaseInsensitive)) out << g;
    return out;
}

// Ids come from the first name ("Desk" -> "desk") and stay the same when the group is renamed,
// so scripts and webhooks can keep using them.
QString GroupManager::uniqueId(const QString &name) const {
    QString base = name.toLower();
    base.replace(QRegularExpression("[^a-z0-9]+"), "-");
    base.remove(QRegularExpression("^-+|-+$"));
    if (base.isEmpty() || base == "all") base = "group";
    QString id = base;
    for (int i = 2; byId(id); ++i) id = base + "-" + QString::number(i);
    return id;
}

LightGroup *GroupManager::add(const QString &id, const QString &name, const QStringList &members) {
    auto *g = new LightGroup(this, id, name, {});
    g->setMembers(members);
    beginInsertRows({}, int(m_groups.size()), int(m_groups.size()));
    m_groups << g;
    endInsertRows();
    connect(g, &LightGroup::edited, this, [this, g] { save(); emit groupChanged(g); });
    emit countChanged();
    return g;
}

LightGroup *GroupManager::create(const QString &name, const QStringList &members) {
    QString n = name.trimmed();
    if (n.isEmpty()) n = tr("New group");
    // "New group", "New group 2", ... so the sidebar never shows two the same
    const QString base = n;
    for (int i = 2; find(n); ++i) n = QStringLiteral("%1 %2").arg(base).arg(i);
    LightGroup *g = add(uniqueId(n), n, members);
    save();
    emit groupAdded(g);
    return g;
}

void GroupManager::remove(QObject *obj) {
    auto *g = qobject_cast<LightGroup *>(obj);
    const int row = int(m_groups.indexOf(g));
    if (row < 0) return;
    beginRemoveRows({}, row, row);
    m_groups.removeAt(row);
    endRemoveRows();
    save();
    emit countChanged();
    emit groupRemoved(g->id(), g->name());
    g->deleteLater();
}

void GroupManager::dropLight(const QString &deviceId) {
    for (LightGroup *g : m_groups) g->setMember(deviceId, false);
}

void GroupManager::save() {
    QJsonArray arr;
    for (LightGroup *g : m_groups) arr << g->toJson();
    m_devices->config()->setValue("groups", arr);
}
