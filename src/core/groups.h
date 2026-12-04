#pragma once
#include <QAbstractListModel>
#include <QColor>
#include <QJsonObject>
#include <QObject>
#include <QStringList>

class Device;
class DeviceManager;
class GroupManager;

// A named set of lights ("Desk" = both bar sets) that is switched, dimmed and coloured as one.
// Members are kept as light ids, so a light that is offline or not found yet stays in the group.
// The shown state is a summary of the members; property names match Device so QML can treat
// a group like a light.
class LightGroup : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY changed)
    Q_PROPERTY(QStringList members READ members NOTIFY changed)
    Q_PROPERTY(int lightCount READ lightCount NOTIFY changed)
    Q_PROPERTY(bool online READ online NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool on READ on WRITE setOn NOTIFY changed)
    Q_PROPERTY(int brightness READ brightness WRITE setBrightness NOTIFY changed)
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY changed)
    Q_PROPERTY(int colorTemp READ colorTemp WRITE setColorTemp NOTIFY changed)
    Q_PROPERTY(int minKelvin READ minKelvin NOTIFY changed)
    Q_PROPERTY(int maxKelvin READ maxKelvin NOTIFY changed)
    Q_PROPERTY(bool canDim READ canDim NOTIFY changed)
    Q_PROPERTY(bool canColor READ canColor NOTIFY changed)
    Q_PROPERTY(bool canTemp READ canTemp NOTIFY changed)
public:
    LightGroup(GroupManager *mgr, const QString &id, const QString &name, const QStringList &members);

    QString id() const { return m_id; }
    QString name() const { return m_name; }
    QStringList members() const { return m_members; }
    QList<Device *> lights() const;   // the members found right now
    int lightCount() const { return int(lights().size()); }
    bool online() const;
    bool busy() const;
    bool on() const;
    int brightness() const;
    QColor color() const;
    int colorTemp() const;
    int minKelvin() const;
    int maxKelvin() const;
    bool canDim() const;
    bool canColor() const;
    bool canTemp() const;

    void setName(const QString &n);
    void setMembers(const QStringList &ids);
    Q_INVOKABLE bool contains(const QString &deviceId) const { return m_members.contains(deviceId); }
    Q_INVOKABLE void setMember(const QString &deviceId, bool in);
    // Each applies to the members that can take it; offline lights and lights busy with screen
    // sync are left alone.
    void setOn(bool v);
    void setBrightness(int v);
    void setColor(const QColor &c);
    void setColorTemp(int kelvin);
    QJsonObject toJson() const;

signals:
    void changed();
    void edited();   // name or members: needs saving

private:
    QList<Device *> usable() const;
    bool anyCan(int cap) const;
    GroupManager *m_mgr;
    QString m_id, m_name;
    QStringList m_members;
};

// All groups, as a list model for the sidebar. Saved under "groups" in the config.
class GroupManager : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
public:
    enum Roles { GroupRole = Qt::UserRole + 1 };
    explicit GroupManager(DeviceManager *devices);
    void load();

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_groups.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override { return {{GroupRole, "group"}}; }

    int count() const { return int(m_groups.size()); }
    DeviceManager *devices() const { return m_devices; }
    const QList<LightGroup *> &groups() const { return m_groups; }
    LightGroup *byId(const QString &id) const;
    LightGroup *find(const QString &needle) const;   // id or name, any case
    QList<LightGroup *> match(const QString &needle) const;   // also part of a name; "all"

    Q_INVOKABLE LightGroup *create(const QString &name, const QStringList &members = {});
    Q_INVOKABLE void remove(QObject *group);
    Q_INVOKABLE QObject *groupAt(int i) const { return m_groups.value(i); }
    void dropLight(const QString &deviceId);   // a forgotten light leaves every group

signals:
    void countChanged();
    void groupAdded(LightGroup *g);
    void groupRemoved(const QString &id, const QString &name);
    void groupChanged(LightGroup *g);

private:
    LightGroup *add(const QString &id, const QString &name, const QStringList &members);
    QString uniqueId(const QString &name) const;
    void save();
    DeviceManager *m_devices;
    QList<LightGroup *> m_groups;
};
